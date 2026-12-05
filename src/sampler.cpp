// 9.30: the Sampler's recorder (see sampler.h)
#include "sampler.h"

static const double kLookback = 0.010;   // Threshold: how far back a take may start before the level crossed Start (the attack)
static const double kStopHold = 0.025;   // ... and ends once the level has stayed under Stop this long (low notes dip under it
                                         //     every cycle) -
static const double kStopTail = 0.00393; // ... cut this long after it went under (9.53: measured - 173 frames at
                                         //     44.1 kHz after the last sample above 87 % of Stop, two decays and an abrupt end)
static const int kImmExtra = 44;         // 9.53 (measured): an Immediate take that follows another runs 44
                                         //      frames (44.1 kHz) past the set length - its faded edges (9.55: the first one is
                                         //      the plain set length)

bool SamplerRec::put(float l, float r) {
  i64 c = w / kChunk;
  int slot = (int)(c % kSlots);
  if (AtomicLoad(&owner[slot]) != c || !buf[slot]) return false;
  float* d = buf[slot] + (w % kChunk) * 2;
  d[0] = l;
  d[1] = r;
  AtomicStore(&w, w + 1);
  return true;
}

void SamplerRec::begin(const SmpCtx& c, int pad, int eng, bool level, bool host, i64 len) {
  takeA = w;
  takeLen = len;
  takePad = pad;
  takeEng = eng;
  takeMono = channels != SMP_CH_STEREO;
  byLevel = level;
  byHost = host;
  rate = c.sr;
  belowAt = -1;
  takeFades = 0;
  takeSeq = 0;
  takePk = 0;
  AtomicStore(&recording, 1);
}

void SamplerRec::end(i64 at, int fades) {
  if (!recording) return;
  at = Clamp(at, takeA, w);
  AtomicStore(&recording, 0);
  if (at - takeA < 64) return;   // (nothing worth keeping)
  int h = AtomicLoad(&tHead), t = AtomicLoad(&tTail);
  if (h - t >= kTakes) return;   // the editor is far behind: drop it
  Take& k = takes[h % kTakes];
  k.a = takeA;
  k.b = at;
  k.engine = takeEng;
  k.pad = takePad;
  k.mono = takeMono;
  k.fades = takeFades | fades;
  k.rate = rate;
  k.seq = takeSeq;
  AtomicStore(&tHead, h + 1);
}

void SamplerRec::block(const float* L, const float* R, int n, const SmpCtx& c) {
  float pk[2] = {0, 0};
  for (int i = 0; i < n; i++) { pk[0] = Max(pk[0], fabsf(L[i])); pk[1] = Max(pk[1], fabsf(R[i])); }
  peak[0] = Max(peak[0], pk[0]);   // 10.33: the largest since the editor last read it (it reads once a frame, blocks come
  peak[1] = Max(peak[1], pk[1]);   //        far more often - a drum hit's peak was missed)
  bool arm = AtomicLoad(&armed) != 0;
  int cm = __atomic_exchange_n(&cmd, SMP_CMD_NONE, __ATOMIC_ACQ_REL);
  i64 len = lenSeconds ? (i64)(Clamp(secs, 0.01f, 600.f) * c.sr)
                       : (i64)(Max(1.0 / 64, Max(0, bars) * c.barBeats + Max(0, beats)) * c.spb);
  len = Clamp(len, (i64)64, maxTake());
  // 9.70: the editor ran out of layers / pads to put takes on (as designed, the recording stops there): the take
  //      that has just started is dropped
  if (cm == SMP_CMD_ABORT) {
    AtomicStore(&recording, 0);
    AtomicStore(&armed, 0);
    arm = false;
    cm = SMP_CMD_NONE;
  }
  // the take ends: disarmed (keeps what it has), Stop clicked, the transport stopped (Host)
  if (recording && (!arm || cm == SMP_CMD_STOP || (byHost && !c.running))) {
    end(w, byLevel ? 8 : 0);   // (9.53: a manual Threshold take stopped by hand: the Immediate fall, as designed)
    AtomicStore(&armed, 0);   // 9.52 (as designed): a stopped take disarms the Sampler
    arm = false;
  }
  if (cm == SMP_CMD_STOP) { quiet = true; AtomicStore(&armed, 0); arm = false; }
  // where a take starts in this block (-1 none); Rec does nothing unless the Sampler is armed (9.53, as designed)
  int startAt = -1, sPad = c.selPad, sEng = c.curEngine;
  bool sHost = false;
  if (arm && !recording) {
    if (cm == SMP_CMD_REC) startAt = 0;   // Rec: a take now, whatever the trigger
    else if (trigger == SMP_TRIG_IMMEDIATE && !lastArmed) startAt = 0;
    else if (trigger == SMP_TRIG_HOST && c.started) { startAt = 0; sHost = true; }
    else if (trigger == SMP_TRIG_HOST && c.running) {
      // 9.70 (measured): armed while the transport already runs - the take starts on the next bar line
      double bb = Max(1e-6, c.barBeats), b1 = c.beat0 + n / c.spb;
      double nb = ceil(c.beat0 / bb - 1e-9) * bb;
      if (nb < b1) { startAt = Clamp((int)lround((nb - c.beat0) * c.spb), 0, Max(0, n - 1)); sHost = true; }
    }
    else if ((trigger == SMP_TRIG_MIDI || trigger == SMP_TRIG_TIMEDMIDI) && c.midiAt >= 0) {
      startAt = Clamp(c.midiAt, 0, Max(0, n - 1));
      if (followMidi && c.midiPad >= 0) { sPad = c.midiPad; sEng = c.midiEngine; }
    }
  }
  if (arm && !lastArmed && trigger == SMP_TRIG_THRESHOLD && env >= DbToGain(stopDb)) quiet = true;   // 9.53: armed during a sound:
                                                                                                    // the next one starts the take
  if (arm && !lastArmed) nextSeq = 0;   // (a new Arm: the first take of it)
  lastArmed = arm;
  bool manual = cm == SMP_CMD_REC;
  float startLin = startDb <= -95.f ? 0.f : DbToGain(startDb), stopLin = stopDb <= -95.f ? 0.f : DbToGain(stopDb);
  float rel = (float)exp(-1.0 / (0.002 * c.sr));   // the level follower's fall (2 ms)
  i64 hold = Max((i64)1, (i64)(kStopHold * c.sr)), tail = (i64)(kStopTail * c.sr);
  // 9.53 (measured): MIDI runs until Stop; Immediate, Timed MIDI and Host take the set length
  bool fixedLen = trigger == SMP_TRIG_IMMEDIATE || trigger == SMP_TRIG_TIMEDMIDI || trigger == SMP_TRIG_HOST;
  i64 immLen = Min(len + (i64)lround(kImmExtra * c.sr / 44100.0), maxTake());
  for (int i = 0; i < n; i++) {
    float l = L[i], r = R[i];
    float a = Max(fabsf(l), fabsf(r));
    env = Max(a, env * rel);
    if (env < stopLin || stopLin <= 0) quiet = false;   // (10.33: Stop at -inf: nothing is quiet enough - it never waits)
    if (!recording && arm) {
      bool go = i == startAt;
      bool level = false;
      if (!go && startAt < 0 && trigger == SMP_TRIG_THRESHOLD && !quiet && a >= startLin && startLin > 0) { go = true; level = true; }
      if (go) {
        bool lv = level || (manual && trigger == SMP_TRIG_THRESHOLD);   // Threshold: a manual take still ends at Stop
        i64 tl = lv || !fixedLen ? 0 : len;
        begin(c, sPad, sEng, lv, sHost || (trigger == SMP_TRIG_HOST && c.running && manual), tl);
        if (level && !manual) takeSeq = nextSeq;   // (10.51: a take after a take, still armed)
        if (manual && trigger == SMP_TRIG_THRESHOLD) takeFades = 1;    // (the same rise; the end: by the level or Stop)
        if (level) {   // the attack: back to the last quiet sample before the crossing (9.52: the take starts at the onset)
          int lb = Min(hfill, Min(1023, (int)(kLookback * c.sr)));
          float q = Max(1e-5f, stopLin * 0.5f);
          int from = lb;   // (no quiet sample: the whole window)
          for (int k = 1; k <= lb; k++) {
            int hp = (hpos - k + 1024) % 1024;
            if (Max(fabsf(hist[0][hp]), fabsf(hist[1][hp])) <= q) { from = k; break; }
          }
          for (int k = from; k > 0; k--) {
            int hp = (hpos - k + 1024) % 1024;
            if (!put(hist[0][hp], hist[1][hp])) break;
          }
        }
      }
    }
    hist[0][hpos] = l;
    hist[1][hpos] = r;
    hpos = (hpos + 1) % 1024;
    hfill = Min(hfill + 1, 1024);
    if (!recording) continue;
    if (!put(l, r)) { AtomicStore(&overflow, 1); end(w); continue; }
    takePk = Max(takePk, a);
    i64 got = w - takeA;
    if (byLevel) {
      if (a < Max(stopLin * 0.873f, 1e-7f)) {
        if (belowAt < 0) belowAt = w;
        if (w - belowAt >= hold) {
          // 9.70 (measured): a take started by Rec that never rose above Stop is dropped and the
          //      Sampler stays armed (it used to keep a few milliseconds of silence and disarm)
          if (takePk < Max(stopLin, 1e-7f)) AtomicStore(&recording, 0);
          else {
            int seq = takeSeq;
            end(belowAt + tail, 2);
            // 10.51 (measured): Next Layer, Next Pad and Next Layer And Pad stay armed - the next sound is
            //       the next take, on the next layer / pad; Single and the others: one take per Arm, faded out
            if (assign == SMP_AS_NEXTLAYER || assign == SMP_AS_NEXTPAD || assign == SMP_AS_LAYERPAD) nextSeq = seq + 1;
            else { AtomicStore(&armed, 0); arm = false; }
          }
        }
      } else belowAt = -1;
      if (recording && got >= maxTake()) { end(w); AtomicStore(&armed, 0); arm = false; }
    } else if (takeLen > 0 && got >= takeLen && fixedLen && got < maxTake() &&
               (assign == SMP_AS_NEXTLAYER || assign == SMP_AS_NEXTPAD || assign == SMP_AS_LAYERPAD)) {
      // 9.55 (measured): Immediate, Timed MIDI and Host go on, take after take, until disarmed; an
      // Immediate one that follows another has the faded edges (and is 44 frames longer)
      // 9.70 (measured): only when the Assign mode moves each take on (Next Layer, Next Pad, Next Layer And
      //      Pad); Single, Slice and No Auto Allocation make one take and disarm
      int seq = takeSeq, pad = takePad, eng = takeEng;
      bool host = byHost;
      end(w);
      if (arm) {
        begin(c, pad, eng, false, host, trigger == SMP_TRIG_IMMEDIATE ? immLen : len);
        takeSeq = seq + 1;
        if (trigger == SMP_TRIG_IMMEDIATE) takeFades = 1 | 8;
      }
    } else if ((takeLen > 0 && got >= takeLen) || got >= maxTake()) {
      end(w);
      AtomicStore(&armed, 0);
      arm = false;
    }
  }
}

// 9.53 (measured, at 44.1 kHz): Immediate - 14 silent frames, then a 16-frame rise; at the end a 20-frame
// fall and 12 silent frames. Ended by the level - a quarter-cosine fall over 72 frames, then 88 silent ones. A manual start
// in Threshold - a 12-frame rise
void SamplerRec::applyFades(int f, double rate, float* L, float* R, int n) {
  double k = rate / 44100.0;
  auto mul = [&](int i, float g) { if (i >= 0 && i < n) { L[i] *= g; if (R) R[i] *= g; } };
  auto fadeIn = [&](int z, int r) {
    for (int i = 0; i < z; i++) mul(i, 0.f);
    for (int i = 0; i < r; i++) { float x = (i + 0.5f) / r; float s = sinf(1.5707963f * x); mul(z + i, s * s); }
  };
  auto fadeOut = [&](int z, int r, bool quarter) {
    for (int i = 0; i < z; i++) mul(n - 1 - i, 0.f);
    for (int i = 0; i < r; i++) {   // i = 0 next to the silent part
      float x = (i + 0.5f) / r;     // 0 .. 1 going back into the take
      float s = sinf(1.5707963f * x);
      mul(n - 1 - z - i, quarter ? s : s * s);
    }
  };
  if (f & 1) fadeIn((int)lround(14 * k), (int)lround(16 * k));
  if (f & 8) fadeOut((int)lround(12 * k), (int)lround(20 * k), false);
  if (f & 2) fadeOut((int)lround(88 * k), (int)lround(72 * k), true);
}

// ---- editor side
void SamplerRec::service(bool prepare) {
  i64 wn = AtomicLoad(&w);
  i64 keep = wn;   // the oldest frame still needed
  if (AtomicLoad(&recording)) keep = Min(keep, takeA);
  for (int t = AtomicLoad(&tTail), h = AtomicLoad(&tHead); t < h; t++) keep = Min(keep, takes[t % kTakes].a);
  i64 c0 = keep / kChunk, cw = wn / kChunk;
  for (int s = 0; s < kSlots; s++) {   // free what lies behind
    i64 o = owner[s];
    if (o >= 0 && o < c0) {
      AtomicStore(&owner[s], (i64)-1);
      free(buf[s]);
      buf[s] = nullptr;
    }
  }
  if (!prepare && !AtomicLoad(&armed) && !AtomicLoad(&recording)) {
    // idle: let the chunks go once it has stayed idle a while (an audio block that saw Arm may still be starting a take)
    if (AtomicLoad(&tTail) == AtomicLoad(&tHead) && ++idleCalls > 30) freeAll();
    return;
  }
  idleCalls = 0;
  for (i64 c = cw; c < cw + kAhead; c++) {   // keep the chunks ahead ready
    int s = (int)(c % kSlots);
    if (owner[s] == c) continue;
    if (owner[s] >= 0) break;   // (still held by an old take)
    float* b = (float*)malloc(sizeof(float) * 2 * kChunk);
    if (!b) break;
    buf[s] = b;
    AtomicStore(&owner[s], c);
  }
}

bool SamplerRec::popTake(Take* t) {
  int tl = AtomicLoad(&tTail);
  if (tl == AtomicLoad(&tHead)) return false;
  *t = takes[tl % kTakes];
  AtomicStore(&tTail, tl + 1);
  return true;
}

void SamplerRec::readTake(const Take& t, float* L, float* R) const {
  for (i64 f = t.a; f < t.b; f++) {
    i64 c = f / kChunk;
    int s = (int)(c % kSlots);
    const float* d = owner[s] == c && buf[s] ? buf[s] + (f % kChunk) * 2 : nullptr;
    L[f - t.a] = d ? d[0] : 0.f;
    R[f - t.a] = d ? d[1] : 0.f;
  }
}

bool SamplerRec::busy() const {
  return AtomicLoad(&armed) || AtomicLoad(&recording) || AtomicLoad(&tTail) != AtomicLoad(&tHead);
}

void SamplerRec::freeAll() {
  for (int s = 0; s < kSlots; s++) {
    if (owner[s] >= 0) AtomicStore(&owner[s], (i64)-1);
    free(buf[s]);
    buf[s] = nullptr;
  }
}
