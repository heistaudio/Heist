#include "engine.h"

// 9.90 (measured): an envelope time graph moves its knob - g (-1..1) of the knob's whole travel on the
// knob's 4th-power law (A D H R: travel n = (t / max)^(1/4)), from where the knob is
static double EnvGraphT(double secs, double mx, float g) {
  if (g == 0.f) return secs;
  double n = pow(Clamp(secs / mx, 0.0, 1.0), 0.25) + Clamp((double)g, -1.0, 1.0);
  n = Clamp(n, 0.0, 1.0);
  return mx * n * n * n * n;
}

// the envelope curves' hyperbola (see EnvHyp below): its constant a = 6.49^c - 1, and the shape with a worked out once
static inline float EnvHypK(float c) { return c == 0.f ? 0.f : exp2f(c * 2.6982f) - 1.f; }
static inline float EnvHypA(float x, float a) { return a == 0.f ? x : (1.f + a) * x / (1.f + a * x); }

void Engine::init() {
  if (!lbuf) {
    lbuf = (float*)calloc((size_t)kPads * Pad::kLayers * 2 * kMixChunk, sizeof(float));
    pbuf = (float*)calloc((size_t)kPads * 2 * kMixChunk, sizeof(float));
    scratch = (float*)calloc(4 * kMixChunk, sizeof(float));
    ownBus = (MixBus*)calloc(1, sizeof(MixBus));
  }
  for (int i = 0; i < kPads; i++) {
    pads[i].p = PadParams();
    pads[i].p.note = 36 + i;            // pad 1 = C1 (MIDI 36), one pad per semitone upwards
  }
  for (int i = 0; i < kVoices; i++) voices[i] = Voice();
}

int Engine::padForNote(int note) const {
  for (int i = 0; i < kPads; i++)
    if (pads[i].p.note == note) return i;
  return -1;
}

bool Engine::post(int type, int a, int b) {
  int t = AtomicLoad(&qTail);
  int nt = (t + 1) & 255;
  if (nt == AtomicLoad(&qHead)) return false;   // full
  q[t] = {type, a, b};
  AtomicStore(&qTail, nt);
  return true;
}

Voice* Engine::allocVoice() {
  for (int i = 0; i < kVoices; i++)
    if (!voices[i].active) return &voices[i];
  // steal the oldest
  Voice* best = &voices[0];
  for (int i = 1; i < kVoices; i++)
    if (voices[i].age > best->age) best = &voices[i];
  if (best->s) best->s->users--;
  best->active = false;
  AtomicStore(&stolen, stolen + 1);
  return best;
}

static float CutoffHz(float c) { return 6.875f * powf(4096.f, Clamp(c, 0.f, 1.f)); }   // 9.69 (measured): 6.875 Hz .. 28.16 kHz, 12 octaves, 440 Hz in the middle

double AutoBpm(double seconds, double* barsOut) {
  if (seconds <= 0.01) { if (barsOut) *barsOut = 1; return 120; }
  static const double bars[] = {0.25, 0.5, 1, 2, 4, 8, 16, 32, 64};
  double best = 1, bestErr = 1e9;
  for (double b : bars) {
    double bpm = b * 4 * 60 / seconds;
    if (bpm >= 75 && bpm < 150) { best = b; bestErr = 0; break; }
    double err = fabs(log(bpm / 112.0));
    if (err < bestErr) { bestErr = err; best = b; }
  }
  if (barsOut) *barsOut = best;
  return best * 4 * 60 / seconds;
}

void Engine::startVoice(Voice& v, int pad, int layer, Sample* s, float vel01, int key, const HitMods* mods) {
  HitMods none;
  if (!mods) mods = &none;
  const PadParams& base = pads[pad].layerP(layer);
  const PadParams& pp = pads[pad].p;   // pad-level settings
  v = Voice();
  v.vel = Clamp(vel01, 0.f, 1.f);
  rng ^= rng << 13;
  rng ^= rng >> 17;
  rng ^= rng << 5;
  v.rnd = (rng % 20001) / 10000.f - 1.f;
  // free envelope (a modulation source)
  v.fA = Clamp(base.feA, 0.f, 10.f) * (float)sr;
  v.fD = Clamp(base.feD, 0.f, 10.f) * (float)sr;
  v.fH = base.feHoldAuto ? 0.f : Clamp(base.feH, 0.f, 60.f) * (float)sr;   // (9.69: following the sound: added below)
  v.fS = Clamp(base.feS, 0.f, 1.f);
  v.fR = Clamp(base.feR, 0.f, 15.f);
  v.fAc = base.feAc; v.fDc = base.feDc; v.fRc = base.feRc;
  {   // Free Envelope graphs: as the amp envelope's (EnvGraphT: they move the knob by the graph's share of its travel)
    v.fA = (float)(EnvGraphT(v.fA / sr, 10.0, mods->fenv[0]) * sr);
    v.fD = (float)(EnvGraphT(v.fD / sr, 10.0, mods->fenv[1]) * sr);
    if (!base.feHoldAuto) v.fH = (float)(EnvGraphT(v.fH / sr, 60.0, mods->fenv[3]) * sr);   // (following the sound: below)
    v.fR = (float)EnvGraphT(v.fR, 15.0, mods->fenv[4]);
    v.fS = Clamp(v.fS + mods->fenv[2], 0.f, 1.f);
    v.fAc = Clamp(v.fAc + 2.f * mods->fenv[5], -1.f, 1.f);
    v.fDc = Clamp(v.fDc + 2.f * mods->fenv[6], -1.f, 1.f);
    v.fRc = Clamp(v.fRc + 2.f * mods->fenv[7], -1.f, 1.f);
  }
  v.fVal = v.fA < 1 ? (v.fD < 1 ? v.fS : 1.f) : 0.f;
  // TransMod: settings read once at the start of the note take their modulation now
  PadParams p = base;
  for (int k = 0; k < kModRoutes; k++) {
    const ModRoute& r = base.mod[k];
    if (r.src <= MS_NONE || r.src >= MS_COUNT || r.dst < 0 || r.dst >= MD_COUNT || r.depth == 0) continue;
    if (kModDests[(int)r.dst].live) { v.modded = true; continue; }
    float sv = srcValue(v, r.src);
    float amt = r.depth * kModDests[(int)r.dst].range * sv;
    // 10.50 (measured, Velocity -> Attack / Decay at velocity 64): an envelope time moves along its knob's
    // 4th-power travel - the route's full depth is where the knob ends up at a full source, a half source goes half the
    // travel (before: half the seconds, so at velocity 64 the times were far longer than the design's)
    auto travel = [&](float secs, float mx) {
      float full = r.depth * kModDests[(int)r.dst].range;
      float n0 = powf(Clamp(secs / mx, 0.f, 1.f), 0.25f), n1 = powf(Clamp((secs + full) / mx, 0.f, 1.f), 0.25f);
      float n = Clamp(n0 + (n1 - n0) * sv, 0.f, 1.f);
      return mx * n * n * n * n;
    };
    switch (r.dst) {
      case MD_AATK: p.attack = travel(p.attack, 10.f); continue;
      case MD_ADEC: p.decay = travel(p.decay, 10.f); continue;
      case MD_AHOLD: p.hold = travel(p.hold, 60.f); continue;
      case MD_AREL: p.release = travel(p.release, 15.f); continue;
      case MD_FATK: v.fA = travel(v.fA / (float)sr, 10.f) * (float)sr; continue;
      case MD_FDEC: v.fD = travel(v.fD / (float)sr, 10.f) * (float)sr; continue;
      case MD_FHOLD: v.fH = travel(v.fH / (float)sr, 60.f) * (float)sr; continue;
      case MD_FREL: v.fR = travel(v.fR, 15.f); continue;
      default: break;
    }
    switch (r.dst) {
      case MD_PREDELAY: p.preDelay = Clamp(p.preDelay + amt, 0.f, 1.f); break;
      case MD_START: p.startOff = Clamp(p.startOff + amt, 0.f, 1.f); break;
      case MD_END: p.endOff = Clamp(p.endOff + amt, 0.f, 1.f); break;
      case MD_LOOPS: p.loopStart = Clamp(p.loopStart + amt, 0.f, 1.f); break;
      case MD_LOOPE: p.loopEnd = Clamp(p.loopEnd + amt, 0.f, 1.f); break;
      case MD_XFADE: p.xfade = Clamp(p.xfade + amt, 0.f, 1.f); break;
      case MD_TSAMT: p.tsAmount = Clamp(p.tsAmount + amt, 0.f, 8.f); break;
      case MD_AATK: p.attack = Clamp(p.attack + amt, 0.f, 10.f); break;
      case MD_ADEC: p.decay = Clamp(p.decay + amt, 0.f, 10.f); break;
      case MD_AHOLD: p.hold = Clamp(p.hold + amt, 0.f, 60.f); break;
      case MD_ASUS: p.sustain = Clamp(p.sustain + amt, 0.f, 1.f); break;
      case MD_AREL: p.release = Clamp(p.release + amt, 0.f, 15.f); break;
      case MD_LOOPC: p.xcurve = Clamp(p.xcurve + amt, -1.f, 1.f); break;
      case MD_ACURVE: p.aCurve = Clamp(p.aCurve + amt, -1.f, 1.f); break;
      case MD_DCURVE: p.dCurve = Clamp(p.dCurve + amt, -1.f, 1.f); break;
      case MD_RCURVE: p.rCurve = Clamp(p.rCurve + amt, -1.f, 1.f); break;
      case MD_FATK: v.fA = Clamp(v.fA + amt * (float)sr, 0.f, 40.f * (float)sr); break;
      case MD_FDEC: v.fD = Clamp(v.fD + amt * (float)sr, 0.f, 40.f * (float)sr); break;
      case MD_FHOLD: v.fH = Clamp(v.fH + amt * (float)sr, 0.f, 240.f * (float)sr); break;
      case MD_FSUS: v.fS = Clamp(v.fS + amt, 0.f, 1.f); break;
      case MD_FREL: v.fR = Clamp(v.fR + amt, 0.f, 15.f); break;
      case MD_FACURVE: v.fAc = Clamp(v.fAc + amt, -1.f, 1.f); break;
      case MD_FDCURVE: v.fDc = Clamp(v.fDc + amt, -1.f, 1.f); break;
      case MD_FRCURVE: v.fRc = Clamp(v.fRc + amt, -1.f, 1.f); break;
      default: break;
    }
  }
  v.active = true;
  v.pad = pad;
  v.layer = layer;
  v.key = key;
  v.s = s;
  v.mode = Clamp(p.mode, 0, MODE_COUNT - 1);
  v.choke = Clamp(p.choke, 0, CHOKE_COUNT - 1);
  s->users++;
  double last = Max(1, s->frames - 1);
  // markers, then the Start / End Offset knobs (0.5 = at the marker, cubic, measured in the region length)
  double m0 = Clamp((double)Min(p.start, p.end), 0.0, 1.0) * last, m1 = Clamp((double)Max(p.start, p.end), 0.0, 1.0) * last;
  double len = Max(1.0, m1 - m0);
  v.startPos = Clamp(m0 + len * OffsetStart(p.startOff), 0.0, last);
  v.endPos = Clamp(m0 + len * OffsetEnd(p.endOff), 0.0, last);
  if (v.endPos < v.startPos) v.endPos = v.startPos;
  // the Start Point graph (9.24: around the layer's start): later inside the region, or earlier towards the sample's start
  if (mods->start >= 0) v.startPos += (v.endPos - v.startPos) * Clamp(mods->start, 0.f, 0.99f);
  else v.startPos = Max(0.0, v.startPos * (1.0 + Max(mods->start, -1.f)));
  v.reverse = (p.reverse != 0) != (mods->reverse != 0);   // the Reverse graph flips the layer's direction
  v.dir = v.reverse ? -1 : 1;
  v.pos = v.reverse ? v.endPos : v.startPos;
  v.fadeIn = v.mode == MODE_LENGTH ? 3 : 0;   // 9.55: the start fade (10.58, measured: none in Length Bound)
  double semis = Clamp(p.tune, -12.f, 12.f) + 12.0 * p.octave + p.fine / 100.0 + mods->pitch;
  v.inc = (s->rate / sr) * PitchRatio(semis);   // (10.61: the design's pitch law)
  v.baseSemis = semis;
  v.busSemis = 0;
  // level: V-to-A (pad), phase; the Pan graph as a balance. The layer's Gain and Pan are applied by its mixer channel.
  float vta = Clamp(pp.velsens, 0.f, 1.f);
  // 9.53 / 9.55 (measured): linear in velocity from 1 (silent) to 127 (-0.07 dB): (vel - 1) / 126
  // 10.61 (measured, a pattern's steps at 25, 60, 75 and 100%): a step's velocity counts on a scale of 128,
  // not 127 - a full step is 0.07 dB louder than a note at 127, a 75% step 0.09 dB louder than Heist had it
  float velN = mods->fromStep ? (float)lroundf(vel01 * 128.f) : vel01 * 127.f;
  float velGain = 1.f - vta * (1.f - Clamp((velN - 1.f) / 126.f * (127.f / 128.f), 0.f, 1.f));
  v.gain = velGain * (p.phase ? -1.f : 1.f);
  v.mpan = Clamp(mods->pan, -1.f, 1.f);
  BalancePan(v.mpan, &v.gl, &v.gr);
  v.gl *= v.gain;
  v.gr *= v.gain;
  v.delay = (int)(Clamp(p.preDelay, 0.f, 1.f) * sr);
  // envelope; with Track Pitch the times follow the pitch like the sample length does
  // (10.58, measured: by the real playback speed - the pitch AND the sample's rate against the host's: a
  //  48 kHz sample an octave up falls over 32 / (2 x 48 / 44.1) samples; it was the pitch only)
  double scale = (p.envTrack && !p.ts) ? 1.0 / Max(1e-9, v.inc) : 1.0;
  // Amp envelope graphs (9.90, measured): a graph moves the knob by its share of the knob's whole travel,
  // from where the knob is - A D H R on their 4th-power law (+50 % on a 0 s Attack: 0.6 s; -10 % on a one-shot's Hold
  // that follows its 1 s sound: 0.3 s), Sustain by the amount, the curves by twice it (+50 % is a full curve)
  // (before: times / 4 .. x 4, which left a 0 s Attack / Decay / Release at 0 whatever the graph said)
  const float dk = Clamp(mods->decay, 0.01f, 1.f);
  v.eA = (float)(EnvGraphT(Clamp(p.attack, 0.f, 10.f), 10.0, mods->env[0]) * sr * scale);
  v.eD = (float)(EnvGraphT(Clamp(p.decay, 0.f, 10.f), 10.0, mods->env[1]) * dk * sr * scale);
  v.eH = (float)(EnvGraphT(Clamp(p.hold, 0.f, 60.f), 60.0, mods->env[3]) * dk * sr * scale);
  v.eS = Clamp(p.sustain + mods->env[2], 0.f, 1.f);
  v.eAc = Clamp(p.aCurve + 2.f * mods->env[5], -1.f, 1.f);
  v.eDc = Clamp(p.dCurve + 2.f * mods->env[6], -1.f, 1.f);
  v.relScale = dk;
  const float relS = (float)EnvGraphT(Clamp(p.release, 0.f, 15.f), 15.0, mods->env[4]);
  // release: note-offs fade over at least ~2.5 ms (9.69, measured in Gated and Looping); the end of a one-shot's hold over at least 1 ms
  // (10.58, measured with a level sample: a note-off with Release at 0 falls over exactly 32 samples, as the
  //  end of a hold - the 2.5 ms of 9.69 was read with a test tone; Release 66 samples: 66, Heist took 111)
  v.eRel = (float)(Max(32.0 / sr, (double)(relS * v.relScale)) * scale);
  // 10.58 (measured, every pad of two probe kits fitted sample by sample): with Release at 0 the end of
  //   a one-shot's hold is a straight fall over exactly 32 samples (was 1 ms = 44)
  v.eRelHold = (float)(Max(32.0 / sr, (double)(relS * v.relScale)) * scale);
  // 10.52 (measured sample by sample, a 1 kHz tone): the Attack and Decay last whole samples (5.7 -> 5),
  // and the decay starts a sample after the attack ends, at the 4th sample at the soonest (with no Attack the level is
  // full from the first sample) - so an Attack of a few samples is as good as none, as designed
  v.eA = floorf(v.eA);
  v.eD = floorf(v.eD);
  v.eDS = Max(v.eA + 1.f, 4.f);
  if (v.mode == MODE_ONESHOT && p.holdAuto) {   // 9.25: the default Hold lasts to the End marker
    double frames = fabs(v.endPos - v.startPos) / Max(1e-9, (double)(p.ts ? (s->rate / sr) / Max(0.01, (double)Clamp(p.tsAmount, 0.01f, 8.f)) : v.inc));
    double h = Max(0.0, frames - v.eDS - v.eD);
    if (mods->env[3] != 0) v.eH = (float)(EnvGraphT(h / sr, 60.0, mods->env[3]) * sr);   // (9.90: the Hold graph from there)
    else v.eH = (float)h + 64;
  }
  if (p.feHoldAuto) {   // 9.69 (as designed): so does the free envelope's
    double frames = fabs(v.endPos - v.startPos) / Max(1e-9, (double)(p.ts ? (s->rate / sr) / Max(0.01, (double)Clamp(p.tsAmount, 0.01f, 8.f)) : v.inc));
    double h = Max(0.0, frames - v.fA - v.fD);
    v.fH = Max(0.f, v.fH + (float)(EnvGraphT(h / sr, 60.0, mods->fenv[3]) * sr));   // (v.fH: what TransMod added)
  }
  if (v.mode == MODE_LENGTH) {   // 9.25: Length Bound - an AHR envelope scaled to the sample's length
    double frames = fabs(v.endPos - v.startPos) / Max(1e-9, (double)(p.ts ? (s->rate / sr) / Max(0.01, (double)Clamp(p.tsAmount, 0.01f, 8.f)) : v.inc));
    float L = (float)Max(1.0, frames);
    // (9.90: the Attack / Hold / Release graphs move these knobs by their share of the travel, as the other modes')
    float A = Clamp(p.lbA + 0.5f * mods->env[0], 0.f, 0.5f) * L, R = Clamp(p.lbR + 0.5f * mods->env[4], 0.f, 0.5f) * L;
    v.eA = A;
    v.eD = 0;
    v.eS = 1;
    v.eH = Clamp(p.lbH + mods->env[3], 0.f, 1.f) * Max(0.f, L - A - R);
    v.eRelHold = Max(1.f, R) / (float)sr;   // (10.58, measured: Release at 0 cuts in one sample - was 1 ms)
    v.eDS = v.eA;   // (Length Bound: as before 10.52 - no decay)
  }
  v.eRelC = Clamp(p.rCurve + 2.f * mods->env[7], -1.f, 1.f);
  v.eAk = EnvHypK(v.eAc);
  v.eDk = EnvHypK(-v.eDc);
  // a one-shot's Hold: 10.58 (measured, 20 pads fitted sample by sample - Hold 2 to 265 samples): its
  // release starts 2 samples later than 10.52 had it (10.52's "a sample before" came from a reading that drew straight
  // lines over the test tone's zero crossings); Length Bound as before
  //   10.58 (the review, measured): with an Attack the hold ends at max(Attack, 4) + Hold + 1 (a sample
  //   sooner than from the decay's start), and with Track Pitch those few samples are scaled too, as the times
  //   Length Bound (10.58, measured): its hold ends 2 samples after Attack + Hold
  v.eEnd = v.mode == MODE_LENGTH ? (double)v.eA + v.eD + v.eH + 2.0 : Max((double)v.eA, 4.0 * scale) + v.eD + v.eH + scale;
  v.et = 0;
  v.eRelT = -1;
  v.env = v.eA < 1 ? 1.f : 0.f;
  // 9.55 (measured): Drive is the filter's input gain, only while the filter is on
  v.driveG = FilterDriveGain(Clamp(p.drive + mods->drive, 0.f, 1.f));
  // filter (9.25: the layer's algorithm and type; the Filter Type graph switches it on as its 2-pole LP / HP / BP)
  v.fOn = p.filter != 0 || mods->ftype > 0;
  if (v.fOn) {
    int alg = Clamp(p.filterAlg, 0, FALG_COUNT - 1);
    int ty = mods->ftype > 0 ? FilterLegacyType(alg, Clamp(mods->ftype, 1, 3)) : p.filterType;
    v.vf.buf = combBuf[&v - voices];
    v.vf.setType(alg, ty);
    v.vf.set(Min(CutoffHz(p.cutoff + mods->cutoff), (float)sr * 0.45f), p.reso + mods->reso, (float)sr);
    v.vf.reset();
  }
  v.vintage = p.vintage != 0;
  v.hitSemis = mods->pitch;
  v.hitCut = mods->cutoff;
  v.hitRes = mods->reso;
  v.hitDrive = mods->drive;
  v.hitFtype = (signed char)Clamp(mods->ftype, 0, 3);
  v.liveAlg = (unsigned char)Clamp(base.filterAlg, 0, FALG_COUNT - 1);
  v.liveType = (unsigned char)Clamp(base.filterType, 0, 255);
  v.baseCut = p.cutoff + mods->cutoff;
  v.baseRes = p.reso + mods->reso;
  v.baseDrive = p.drive + mods->drive;
  // looping: loop points from the markers like the start / end offsets
  if (v.mode == MODE_LOOP) {
    // 9.25: the Loop Start / End markers (the Start / End markers until they are moved), plus the offset knobs
    double l0 = p.lmS >= 0 ? Clamp((double)p.lmS, 0.0, 1.0) * last : m0, l1 = p.lmE >= 0 ? Clamp((double)p.lmE, 0.0, 1.0) * last : m1;
    double llen = Max(1.0, fabs(l1 - l0));
    double la = Clamp(l0 + llen * OffsetStart(Clamp(p.loopStart + mods->loopS, 0.f, 1.f)), 0.0, last);
    // 10.46 (measured, a ramp sample): the Loop End knob works over what is left after the loop start
    //       (from it to the end marker), not the whole marker region - a later loop start makes the loop end later too
    double lspan = Max(1.0, fabs(l1 - la));
    double lb = Clamp(la + lspan * (OffsetEnd(Clamp(p.loopEnd + mods->loopE, 0.f, 1.f)) - 1.0) + (l1 - la), 0.0, last);
    // 10.46 (measured, a ramp sample): the loop points are whole frames - the start rounded, the end down
    //       (a loop of 6293 frames repeats every 6293; with fractions every pass slid a little and the sound smeared)
    la = floor(la + 0.5);
    lb = floor(lb);
    if (lb < la + 32) lb = Min(la + 32, last);   // 10.46 (measured): the shortest loop is 33 frames (End fully down)
    if (lb - la >= 16) {
      v.looping = true;
      v.loopA = la;
      v.loopB = lb;
      v.loopAlt = p.loopAlt != 0;
      v.loopRel = p.loopRel != 0;
      // 10.46 (measured): a loop that ends on the sample's last frame stops looping once the note is
      //       released (Loop In Release or not) - the sound plays to its end; held, it loops as before
      //       (only when the sound itself plays to there: a loop pushed past an earlier End point keeps looping, or the
      //       playhead, already past that End point, would cut the voice off with a click)
      v.loopToEnd = !v.reverse && !v.loopAlt && lb >= last - 0.5 && v.endPos >= last - 0.5;
      // crossfade: half the knob x the loop length, blending in the audio before the loop start (as much as there is)
      double room = v.reverse ? last - lb : la;
      v.xf = v.loopAlt ? 0 : Min(Clamp(p.xfade, 0.f, 1.f) * 0.5 * (lb - la), room);
      // 10.46 (measured): with X-Fade at 0 (or a very short one) the jump is still smoothed over 8 frames,
      //       the same curve, when there are 8 frames before the loop start to blend in
      if (!v.loopAlt && v.xf < 8 && room >= 8 && lb - la >= 16) v.xf = 8;
      v.xcurve = Clamp(p.xcurve, -1.f, 1.f);
    }
  }
  // time-stretch
  if (p.ts) {
    double amount = Clamp((double)p.tsAmount, 0.01, 8.0);
    if (p.tsTrack) {
      double srcBpm = AutoBpm(len / s->rate, nullptr);
      amount *= srcBpm / Max(20.0, tempo);
    }
    v.ts = true;
    v.pitchInc = v.inc;
    v.srcInc = (s->rate / sr) / amount;
    v.gLen = Max(64, (int)((p.tsFast ? 0.025 : 0.07) * sr)) & ~1;
    v.gHop = v.gLen / 2;
    v.gCtr = v.gHop + 1;
    v.gPos[0] = v.pos;
    v.gAge[0] = 0;
    v.gLoop[0] = v.looping;
    v.gRd[0] = v.gRd[1] = 0;
    v.gDir[0] = v.dir;
    v.gAge[1] = -1;   // not started
    v.gFirst = true;
  }
}

void Engine::releaseVoice(Voice& v, float seconds, float curve, bool freeToo) {
  if (!v.active || v.eRelT >= 0) return;
  if (freeToo) {   // (10.50: not at the end of a one-shot's Hold - the free envelope keeps its own hold, as designed)
    v.fRelT = v.et;
    v.fRelLvl = v.fVal;
  }
  v.eRelT = v.et;
  v.eRelLvl = v.env;
  v.eRelLen = Max(1.f, floorf(seconds * (float)sr + 1e-3f));   // (10.58: whole samples, as designed - 66.15 -> 66)
  v.eRelC = Clamp(curve, -1.f, 1.f);
  v.eRk = EnvHypK(-v.eRelC);
  if (!v.loopRel || v.loopToEnd) v.looping = false;   // "Loop In Release" off: play on past the loop (10.46: and a loop to the sample's end)
}

void Engine::cutVoice(Voice& v) {
  if (!v.active) return;
  if (v.eRelT >= 0 && v.eRelLen <= 0.0055f * sr) return;
  v.eRelT = -1;
  v.loopRel = false;
  releaseVoice(v, 0.0055f, 0.f);
}

// 9.55 (fitted to the design's envelopes): the curves are hyperbolic, y = (1 + a) x / (1 + a x) with a = 6.49^c - 1
// (c = +1: a fast start, 6.49 times steeper than a line; -1 the mirror image). Attack: c > 0 rises fast; decay /
// release: c > 0 bows upwards (falls slowly at first), c < 0 drops fast
static inline float EnvHyp(float x, float c) { return EnvHypA(x, EnvHypK(c)); }
float EnvShapeUp(float x, float curve) {
  x = Clamp(x, 0.f, 1.f);
  return EnvHyp(x, Clamp(curve, -1.f, 1.f));
}
float EnvShapeDown(float x, float curve) {   // 1 -> 0
  x = Clamp(x, 0.f, 1.f);
  return 1.f - EnvHyp(x, -Clamp(curve, -1.f, 1.f));
}
// 10.46 (measured, a ramp sample against a level one): the loop X-Fade's audio from before the loop
// start comes in in a straight line, whatever the Curve; the Curve shapes only the loop's end going out, as (1 - t) to
// the power 0.5 + k (Curve k = 0 .. 0.5: 0.5 .. 1) or 1 + 4 (k - 0.5) (k = 0.5 .. 1: 1 .. 3) - curve here is 2 k - 1
float XfLoopOut(float t, float curve) {   // t 0 -> 1 across the crossfade: 1 -> 0
  float k = (Clamp(curve, -1.f, 1.f) + 1.f) * 0.5f;
  float e = k <= 0.5f ? 0.5f + k : 1.f + 4.f * (k - 0.5f);
  float x = Clamp(1.f - t, 0.f, 1.f);
  return e == 1.f ? x : powf(x, e);
}

// level at time t (samples): attack, decay to the sustain level, sustain; release once released
float Engine::envAt(Voice& v, double t, bool* done) {
  *done = false;
  if (v.eRelT >= 0) {
    double x = (t - v.eRelT) / v.eRelLen;
    if (x >= 1) { *done = true; return 0.f; }
    return v.eRelLvl * (1.f - EnvHypA(Clamp((float)x, 0.f, 1.f), v.eRk));
  }
  if (t < v.eA) return EnvHypA(Clamp((float)(t / v.eA), 0.f, 1.f), v.eAk);
  if (t < v.eDS) return 1.f;   // (10.52: between the attack and the decay)
  t -= v.eDS;
  if (t < v.eD) return v.eS + (1.f - v.eS) * (1.f - EnvHypA(Clamp((float)(t / v.eD), 0.f, 1.f), v.eDk));
  if (v.eS <= 0.f) *done = true;
  return v.eS;
}

// the free envelope at time t (samples): attack, decay to sustain, (one shot: hold), release once the note is released
float Engine::freeEnvAt(Voice& v, double t) {
  if (v.fRelT >= 0) {
    double x = (t - v.fRelT) / Max(0.001 * sr, (double)v.fR * sr);   // (10.50: at least 1 ms, as the amp's - measured)
    if (x >= 1) return 0.f;
    return v.fRelLvl * EnvShapeDown((float)x, v.fRc);
  }
  if (t < v.fA) return EnvShapeUp((float)(t / v.fA), v.fAc);
  t -= v.fA;
  if (t < v.fD) return v.fS + (1.f - v.fS) * EnvShapeDown((float)(t / v.fD), v.fDc);
  if ((v.mode == MODE_ONESHOT || v.mode == MODE_LENGTH) && t - v.fD >= v.fH) {
    double x = (t - v.fD - v.fH) / Max(0.001 * sr, (double)v.fR * sr);
    return x >= 1 ? 0.f : v.fS * EnvShapeDown((float)x, v.fRc);
  }
  return v.fS;
}

// slots whose own output swings -1..1 (LFO, Morphing LFO, Sample And Hold, Maths); the rest give 0..1
bool Engine::nativeBip(int src) const {
  if (src < MS_SLOT1 || src >= MS_SLOT1 + 16) return false;
  int t = bank->s[src - MS_SLOT1].type;
  return t == MT_LFO || t == MT_MLFO || t == MT_SH || t == MT_MATHS;
}
// 9.29: every source is unipolar (0..1) unless the strip's "Unipolar" is turned off (srcBip set): then -1..1
bool Engine::srcBipolar(int src) const {
  if (src == MS_PITCHBEND) return true;
  return srcBip && src > 0 && src < MS_COUNT && srcBip[src];
}
float Engine::srcShape(int src, float u) const {
  if (src == MS_PITCHBEND) return u;   // the wheel is -1..1 already
  bool flag = srcBip && src > 0 && src < MS_COUNT && srcBip[src];
  if (nativeBip(src)) {   // a -1..1 slot; unipolar: Gain x (wave + 1) / 2 - its Gain scales from zero (9.64, as designed)
    if (flag) return u;
    if (bank && src >= MS_SLOT1 && src < MS_SLOT1 + 16) return bank->s[src - MS_SLOT1].uni;
    return (u + 1.f) * 0.5f;
  }
  return flag ? u * 2.f - 1.f : u;
}

float Engine::srcValue(const Voice& v, int src) { return srcShape(src, srcValueUni(v, src)); }

float Engine::srcValueUni(const Voice& v, int src) {
  if (src >= MS_SLOT1 && src < MS_SLOT1 + 16) return bank->s[src - MS_SLOT1].out;
  if (src >= MS_MACRO1 && src < MS_MACRO1 + 4) return macro[src - MS_MACRO1];
  switch (src) {
    case MS_AENV: return v.env;
    case MS_FENV: return v.fVal;
    case MS_VEL: return v.vel;
    case MS_RND: return (v.rnd + 1.f) * 0.5f;   // 0..1 (bipolar: -1..1)
    case MS_MODWHEEL: return midiMod;
    case MS_PITCHBEND: return midiBend;
    case MS_PRESSURE: return midiPres;
    case MS_TRANSPORT: return beatNow >= 0 ? 1.f : 0.f;   // 9.29: 1 while the transport runs
    default: return 0.f;
  }
}

bool Engine::liveSrc(int pad, int layer, int src, float* out) const {
  float u;
  if (src >= MS_SLOT1 && src < MS_SLOT1 + 16) u = bank->s[src - MS_SLOT1].out;
  else if (src >= MS_MACRO1 && src < MS_MACRO1 + 4) u = macro[src - MS_MACRO1];
  else if (src == MS_MODWHEEL) u = midiMod;
  else if (src == MS_PITCHBEND) { *out = midiBend; return true; }
  else if (src == MS_PRESSURE) u = midiPres;
  else if (src == MS_TRANSPORT) u = beatNow >= 0 ? 1.f : 0.f;
  else if (src == MS_AENV || src == MS_FENV || src == MS_VEL || src == MS_RND) {
    if (pad < 0 || pad >= kPads || layer < 0 || layer >= Pad::kLayers) return false;
    const ModMon& m = mon[pad][layer];
    unsigned b = blockNo;
    if (m.stamp != b && m.stamp + 1 != b) return false;   // no voice of this layer in the last block
    u = src == MS_AENV ? m.env : src == MS_FENV ? m.fenv : src == MS_VEL ? m.vel : (m.rnd + 1.f) * 0.5f;
  } else return false;
  *out = srcShape(src, u);
  return true;
}

bool Engine::xSrc(int kind, int a, int b, int src, float* out) const {
  bool voiceSrc = src == MS_AENV || src == MS_FENV || src == MS_VEL || src == MS_RND;
  if (!voiceSrc) return liveSrc(-1, -1, src, out);
  if (kind == XK_LAYER) return liveSrc(a, b, src, out);
  return false;   // 9.29: the voice sources modulate layer-level controls only
}

float* Engine::xTarget(int kind, int a, int b, int par) {
  ChanRun* run;
  FxChain* fx;
  if (kind == XK_SLOT) return a >= 0 && a < ModBank::kSlots && par >= 0 && par < kModSlotParams ? &bank->s[a].xm[par] : nullptr;   // 9.29
  if (kind == XK_LAYER && a >= 0 && a < kPads && b >= 0 && b < Pad::kLayers) { run = &pads[a].layerRun(b); fx = &pads[a].layerFx(b); }
  else if (kind == XK_PAD && a >= 0 && a < kPads) { run = &pads[a].prun; fx = &pads[a].pfx; }
  else if (kind == XK_ENGINE && ownRun && ownFx) { run = ownRun; fx = ownFx; }
  else if (kind == XK_AUX && a >= 0 && a < kAuxes && auxRun[a] && auxFx[a]) { run = auxRun[a]; fx = auxFx[a]; }   // 10.8
  else if (kind == XK_MASTER && masterRun && masterFx) { run = masterRun; fx = masterFx; }
  else return nullptr;
  if (par < 0) return nullptr;
  if (par == XP_CHMIX) return &fx->xmix;
  static_assert(kXFxPars == FXI_COUNT, "TransMod effect destinations follow the slot's knobs");
  if (par < XP_FX0) return &run->xm[par];
  int k = (par - XP_FX0) / kXFxPars, i = (par - XP_FX0) % kXFxPars;
  if (k >= FxChain::kSlots || i >= FXI_COUNT) return nullptr;
  return &fx->s[k].xm[i];
}

// once per block: every channel / effect route adds depth x source to its target (offsets of the last block are cleared first)
void Engine::applyXRoutes() {
  for (int i = 0; i < nxLast; i++) *xLast[i] = 0;
  nxLast = 0;
  for (int k = 0; k < kXRoutes; k++) {
    const XRoute& r = xr[k];
    if (r.src <= MS_NONE || r.src >= MS_COUNT || r.kind == XK_NONE || r.depth == 0) continue;
    float* t = xTarget(r.kind, r.a, r.b, r.par);
    if (!t) continue;
    float sv;
    if (!xSrc(r.kind, r.a, r.b, r.src, &sv)) continue;
    *t += r.depth * sv;
    if (r.kind != XK_SLOT && nxLast < kXRoutes) xLast[nxLast++] = t;   // (9.64: slot knobs are cleared once per piece for all engines - they summed wrong)
  }
  for (int i = 0; i < ngLast; i++) *gLast[i] = 0;   // 10.8: the Aux / Master routes (one engine applies them)
  ngLast = 0;
  if (gxr)
    for (int k = 0; k < kXRoutes; k++) {
      const XRoute& r = gxr[k];
      if (r.src <= MS_NONE || r.src >= MS_COUNT || (r.kind != XK_AUX && r.kind != XK_MASTER) || r.depth == 0) continue;
      float* t = xTarget(r.kind, r.a, r.b, r.par);
      float sv;
      if (!t || !xSrc(r.kind, r.a, r.b, r.src, &sv)) continue;
      *t += r.depth * sv;
      gLast[ngLast++] = t;
    }
}

// 9.61: a playing voice follows its layer's knobs (once per block - blocks are at most 32 samples): the pitch, the filter
// (on / off, algorithm, type, Cutoff, Res) and Drive, each on top of what the hit brought; modulation goes on top of that
void Engine::liveVoice(Voice& v) {
  if (v.preview || v.pad < 0 || v.layer < 0 || v.layer >= Pad::kLayers || !v.s) return;
  const PadParams& b = pads[v.pad].layerP(v.layer);
  v.baseSemis = Clamp(b.tune, -12.f, 12.f) + 12.0 * b.octave + b.fine / 100.0 + v.hitSemis;
  v.baseCut = b.cutoff + v.hitCut;
  v.baseRes = b.reso + v.hitRes;
  v.baseDrive = b.drive + v.hitDrive;
  bool on = b.filter != 0 || v.hitFtype > 0;
  int alg = Clamp(b.filterAlg, 0, FALG_COUNT - 1);
  int ty = v.hitFtype > 0 ? FilterLegacyType(alg, v.hitFtype) : b.filterType;
  if (on && (!v.fOn || alg != v.liveAlg || ty != v.liveType)) {
    bool fresh = !v.fOn || alg != v.liveAlg;
    v.vf.buf = combBuf[&v - voices];
    v.vf.setType(alg, ty);
    if (fresh) v.vf.reset();
    v.liveAlg = (unsigned char)alg;
    v.liveType = (unsigned char)Clamp(ty, 0, 255);
  }
  v.fOn = on;
}

// 10.46 (measured, an LFO on a layer's Gain): modulation moves the Gain knob's travel, and the knob's own law
// (2 x travel^3, -60 .. +6 dB) gives the level - a straight sweep of the travel, not of the dB. A route keeps its depth as the
// dB at full modulation; the voice moves along the travel between the two ends.
// (Heist's level goes on to +12 dB: the same law past the design's +6 dB end, travel 1.26)
static float GainTravelOf(float db) { return db <= -60.f ? 0.f : cbrtf(powf(10.f, Min(db, 12.f) / 20.f) * 0.5f); }
static float GainDbOf(float t) { return t <= 0.0005f ? -60.f : Clamp(20.f * log10f(2.f * t * t * t), -60.f, 12.f); }

// live modulation of a playing voice (once per block): pitch, gain, pan and the filter
void Engine::modulateVoice(Voice& v) {
  const PadParams& base = pads[v.pad].layerP(v.layer);
  float gdb = 0, pan = 0, semis = 0, cut = 0, res = 0, drv = 0;
  float gt = 0, t0 = -1;   // (Gain: the travel moved, the knob's own travel)
  for (int k = 0; k < kModRoutes; k++) {
    const ModRoute& r = base.mod[k];
    if (r.src <= MS_NONE || r.src >= MS_COUNT || r.dst < 0 || r.dst >= MD_COUNT || r.depth == 0 || !kModDests[(int)r.dst].live) continue;
    if (r.dst == MD_GAIN) {
      if (t0 < 0) t0 = GainTravelOf(base.level);
      gt += (GainTravelOf(Clamp(base.level + r.depth * kModDests[MD_GAIN].range, -60.f, 12.f)) - t0) * srcValue(v, r.src);
      continue;
    }
    float a = r.depth * kModDests[(int)r.dst].range * srcValue(v, r.src);
    switch (r.dst) {
      case MD_PAN: pan += a; break;
      case MD_TUNE: semis += a; break;
      case MD_OCT: semis += a * 12.f; break;
      case MD_FINE: semis += a / 100.f; break;
      case MD_CUTOFF: cut += a; break;
      case MD_RESO: res += a; break;
      case MD_DRIVE: drv += a; break;
      default: break;
    }
  }
  if (gt != 0) gdb = GainDbOf(Clamp(t0 + gt, 0.f, GainTravelOf(12.f))) - GainDbOf(t0);
  float bl, br;
  BalancePan(Clamp(v.mpan + pan, -1.f, 1.f), &bl, &br);
  float g = v.gain * (gdb != 0 ? powf(10.f, Clamp(gdb, -96.f, 72.f) / 20.f) : 1.f);   // (10.46: a route can lift -60 dB to +12)
  v.gl = g * bl;
  v.gr = g * br;
  // 10.61 (measured): the layer's, the hit's, the pad / engine / master Pitch and modulation are summed, then
  // the design's pitch law (PitchRatio) - not three exact ratios multiplied
  double r = (v.s->rate / sr) * PitchRatio(v.baseSemis + v.busSemis + semis);
  v.inc = r;
  if (v.ts) v.pitchInc = r;
  v.cutHz = Min(CutoffHz(v.baseCut + cut), (float)sr * 0.45f);
  v.resNow = v.baseRes + res;
  if (v.fOn) v.vf.set(v.cutHz, v.resNow, (float)sr);   // (9.61: always - the
  v.driveG = FilterDriveGain(Clamp(v.baseDrive + drv, 0.f, 1.f));                                         //  knobs move live too)
}

void Engine::patternRestart() {
  for (int i = 0; i < kPads; i++)
    if (pads[i].p.layerMode == LAYERS_RR_RESET) pads[i].cycle = 0;
}

void Engine::triggerPad(int pad, float vel01, int gateSamples, const HitMods* mods, int key, int onlyLayer, bool linked) {
  if (pad < 0 || pad >= kPads) return;
  Pad& pd = pads[pad];
  pd.flash = 1.f;
  // played by hand while the transport runs: remembered for recording (9.97: in the last half step of the pre-roll too - a
  // first hit played a hair early is on the first step, as it was meant)
  if (key != -1 && (beatNow >= 0 || countBeat <= 0) && onlyLayer < 0) {
    RecHit& rh = recHits[recHead % kRecHits];
    rh.beat = beatNow >= 0 ? beatNow : countBeat;
    rh.pad = pad;
    rh.vel = Clamp((int)lroundf(vel01 * 127), 1, 127);
    rh.pitch = mods && !mods->seq ? (int)lroundf(mods->pitch) : -999;   // Chromatic: written into the pitch graphs
    recHead++;
  }
  if (mods && mods->seq) {   // Sends / Pad FX graphs: this hit sets the pad's offsets
    for (int k = 0; k < 4; k++) pd.sendMod[k] = mods->send[k];
    static_assert(kPfxParams == kFxParams + 1, "a Pad FX graph per knob, plus Mix");
    float v[6][kPfxParams];
    if (mods->pfxPat) mods->pfxPat->pfxValues(mods->pfxRow, mods->pfxStep, v, mods->pfxRng);   // 9.29: every parameter
    else memset(v, 0, sizeof v);
    for (int k = 0; k < FxChain::kSlots; k++) {
      FxSlot& fs = pd.pfx.s[k];
      bool any = false;
      for (int i = 0; i <= kFxParams; i++) { fs.pmod[i] = v[k][i]; any |= v[k][i] != 0; }
      fs.pmodOn = any;
    }
  }
  vel01 = Clamp(vel01, 0.f, 1.f);
  {
    u32 r = rng ^ 0x9E3779B9u;
    r ^= r << 13; r ^= r >> 17; r ^= r << 5;
    bank->hit(myIndex, pad, vel01, (r % 20001) / 10000.f - 1.f);   // 9.29: Reset on Pad(s)
  }
  // playable layers (mute / solo are audio mutes on the mixer channels, like the classic mixers)
  int loaded[Pad::kLayers], n = 0;
  for (int l = 0; l < Pad::kLayers; l++) {
    if (!AtomicLoad(&pd.layerSample(l))) continue;
    if (onlyLayer >= 0 && l != onlyLayer) continue;
    loaded[n++] = l;
  }
  if (onlyLayer < 0 && mods && mods->force > 0 && !(forceFall && !AtomicLoad(&pd.layerSample(Clamp(mods->force - 1, 0, Pad::kLayers - 1))))) {
    // Force Layer graph: this step plays just that layer (9.27: with the preference, an empty one falls through)
    int fl = Clamp(mods->force - 1, 0, Pad::kLayers - 1);
    n = 0;
    if (AtomicLoad(&pd.layerSample(fl))) loaded[n++] = fl;
    onlyLayer = fl;
  }
  // which of them this hit plays
  int play[Pad::kLayers];
  float gain[Pad::kLayers];
  int np = 0;
  if (onlyLayer >= 0 || n <= 1 || pd.p.layerMode == LAYERS_ALL) {
    for (int k = 0; k < n; k++) { play[np] = loaded[k]; gain[np++] = 1.f; }
  } else if (pd.p.layerMode == LAYERS_VELOCITY) {
    int vel = (int)lroundf(vel01 * 127.f);
    for (int k = 0; k < n; k++) {
      const PadParams& lp = pd.layerP(loaded[k]);
      int lo = Clamp(lp.velLo, 0, 127), hi = Clamp(lp.velHi, lo, 127);
      if (vel < lo || vel > hi) continue;
      float g = 1.f;
      if (lp.fadeLo > 0 && vel < lo + lp.fadeLo) g = Min(g, (float)(vel - lo + 1) / (lp.fadeLo + 1));
      if (lp.fadeHi > 0 && vel > hi - lp.fadeHi) g = Min(g, (float)(hi - vel + 1) / (lp.fadeHi + 1));
      play[np] = loaded[k];
      gain[np++] = g;
    }
  } else if (pd.p.layerMode == LAYERS_RANDOM) {
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    play[np] = loaded[rng % (u32)n];
    gain[np++] = 1.f;
  } else {   // round robin (reset or not)
    play[np] = loaded[pd.cycle++ % n];
    gain[np++] = 1.f;
  }
  // 10.94: the pad's own chains hear the hit (a ring modulator's or frequency shifter's oscillator starts over, as designed)
  if (np > 0) {
    for (int k = 0; k < FxChain::kSlots; k++) if (FxDsp* d = AtomicLoad(&pd.pfx.s[k].dsp)) d->retrig();
    for (int j = 0; j < np; j++)
      for (int k = 0; k < FxChain::kSlots; k++) if (FxDsp* d = AtomicLoad(&pd.layerFx(play[j]).s[k].dsp)) d->retrig();
  }
  // choke: what this hit cuts off
  for (int i = 0; i < kVoices; i++) {
    Voice& v = voices[i];
    if (!v.active || v.preview || v.pad < 0) continue;
    bool samePad = v.pad == pad;
    bool cut = false;
    switch (v.choke) {
      case CHOKE_SELF:
        for (int k = 0; k < np && !cut; k++) cut = samePad && v.layer == play[k];
        break;
      case CHOKE_PAD: cut = samePad && np > 0; break;
      case CHOKE_OTHERS: cut = !samePad && np > 0; break;
      case CHOKE_SELF_OTHERS:
        cut = !samePad && np > 0;
        for (int k = 0; k < np && !cut; k++) cut = samePad && v.layer == play[k];
        break;
      case CHOKE_PADTYPE: cut = v.pad / 4 == pad / 4 && np > 0; break;   // pads in the same row of the bank
      default:
        if (v.choke >= CHOKE_ENGINE1)
          for (int k = 0; k < np && !cut; k++) cut = pd.layerP(play[k]).choke == v.choke;
        break;
    }
    if (cut) cutVoice(v);
  }
  // 9.25: a global group also cuts that group in the other engines (at their next block)
  if (peers)
    for (int k = 0; k < np; k++) {
      int c = pd.layerP(play[k]).choke;
      if (c >= CHOKE_GLOBAL1 && c <= CHOKE_GLOBAL8)
        for (int o = 0; o < 8; o++)
          if (o != myIndex) peers[o].gChokeIn |= 1 << (c - CHOKE_GLOBAL1);
    }
  for (int k = 0; k < np; k++) {
    int l = play[k];
    Sample* s = AtomicLoad(&pd.layerSample(l));
    Voice* v = allocVoice();
    startVoice(*v, pad, l, s, vel01, key, mods);
    v->gain *= gain[k];
    v->gl *= gain[k];
    v->gr *= gain[k];
    pd.layerFlash[l] = 1.f;
    int m = v->mode;
    if (gateSamples > 0 && (m == MODE_GATE || m == MODE_LOOP)) v->gateLeft = gateSamples;
  }
  // Pad Linking: linked pads play along (once - links don't chain)
  if (!linked && (pd.p.linkLo || pd.p.linkHi))
    for (int j = 0; j < kPads; j++)
      if (j != pad && pd.linked(j)) triggerPad(j, vel01, gateSamples, mods, key, -1, true);
}

// 10.75: the one-shot export's render without the hit makes the same modulator hits as the hit (the same draw)
void Engine::modHitOnly(int pad, float vel01) {
  if (pad < 0 || pad >= kPads) return;
  vel01 = Clamp(vel01, 0.f, 1.f);
  u32 r = rng ^ 0x9E3779B9u;
  r ^= r << 13; r ^= r >> 17; r ^= r << 5;
  bank->hit(myIndex, pad, vel01, (r % 20001) / 10000.f - 1.f);
  const Pad& pd = pads[pad];
  if (pd.p.linkLo || pd.p.linkHi)
    for (int j = 0; j < kPads; j++)
      if (j != pad && pd.linked(j)) bank->hit(myIndex, j, vel01, (r % 20001) / 10000.f - 1.f);   // (linked pads: as near as it can)
}

void Engine::noteOn(int note, int vel, int) {
  if (vel <= 0) { noteOff(note); return; }
  int lp = AtomicLoad(&learnPad);
  if (lp >= 0 && lp < kPads) {
    pads[lp].p.note = note;
    AtomicStore(&learnedNote, note);
    AtomicStore(&learnPad, -1);
  }
  if (fullLevel) vel = fullVel;   // pad bank gear menu: Full Level
  // every pad mapped to this note plays
  for (int pad = 0; pad < kPads; pad++)
    if (pads[pad].p.note == note) {
      if (!repDefer && !noteSkip[pad]) triggerPad(pad, vel / 127.f, -1, noteMods[pad], note);
      hold(pad, vel, note);
      AtomicStore(&lastNotePad, pad);
    }
}

// note-off ends gated and looping voices (one shot and length bound play on)
void Engine::noteOff(int note) {
  unhold(note);
  for (int i = 0; i < kVoices; i++) {
    Voice& v = voices[i];
    if (v.active && v.key == note && v.pad >= 0 && (v.mode == MODE_GATE || v.mode == MODE_LOOP))
      releaseVoice(v, v.eRel, v.eRelC);
  }
}

// 10.75 (the one-shot export): the held (gated) voices of v's pad released with it at sample i of this block - one not
// rendered yet this block (after index vi) at that sample, one already rendered at once (its next block)
void Engine::releasePadWith(const Voice& v, int vi, int i) {
  for (int u = 0; u < kVoices; u++) {
    Voice& w = voices[u];
    if (&w == &v || !w.active || w.pad != v.pad || w.gateLeft < 0) continue;
    if (u > vi) w.gateLeft = i;
    else { w.gateLeft = -1; releaseVoice(w, w.eRel, w.eRelC); }
  }
}

void Engine::allNotesOff() {
  for (int i = 0; i < kVoices; i++) cutVoice(voices[i]);
}

// 10.75: what process() works out at a block's start for each voice, now - TransMod (the pad channel's Pitch), the layer's
// knobs, its own modulation (velocity, random, macros ...). The routes are applied again each block anyway; the global
// slots' own knobs are summed over a piece by every engine, so they are kept as they were
void Engine::voicesNow() {
  float keepXm[ModBank::kSlots][kModSlotParams];
  for (int k = 0; k < ModBank::kSlots; k++) memcpy(keepXm[k], bank->s[k].xm, sizeof keepXm[k]);
  applyXRoutes();
  for (int k = 0; k < ModBank::kSlots; k++) memcpy(bank->s[k].xm, keepXm[k], sizeof keepXm[k]);
  for (int i = 0; i < kVoices; i++) {
    Voice& v = voices[i];
    if (!v.active || v.pad < 0 || v.pad >= kPads || v.preview || !v.s) continue;
    v.busSemis = Clamp(pads[v.pad].p.padPitch + pads[v.pad].prun.xm[XP_PITCH] * 24.f, -12.f, 12.f) + busPitch;
    liveVoice(v);
    modulateVoice(v);
  }
}

static inline float Hermite(const float* d, int frames, double pos) {
  int i = (int)pos;
  if (i < 0) i = 0;
  if (i > frames - 1) i = frames - 1;
  float t = (float)(pos - i);
  float xm1 = d[i > 0 ? i - 1 : 0];
  float x0 = d[i];
  float x1 = d[i + 1 < frames ? i + 1 : frames - 1];
  float x2 = d[i + 2 < frames ? i + 2 : frames - 1];
  float c = (x1 - xm1) * 0.5f;
  float v = x0 - x1;
  float w = c + v;
  float a = w + v + (x2 - x0) * 0.5f;
  float b = w + a;
  return ((a * t - b) * t + c) * t + x0;
}

// time-stretch (WSOLA): start a new grain near the nominal source position, at the offset whose waveform best matches
// what the fading grain plays next, so the two overlap in phase instead of cancelling
static double AlignGrain(const Sample* s, double nominal, double ref, int dir, double inc, int gLen) {
  const int N = 96;                                    // compare ~2 ms
  int maxShift = Min(gLen / 4, (int)(0.006 * s->rate));
  const float* d = s->ch[0];
  int last = s->frames - 1;
  double step = dir * inc;
  if (ref < 0 || ref > last) return nominal;
  float rb[N];
  for (int j = 0; j < N; j++) {
    int k = (int)(ref + j * step);
    rb[j] = d[Clamp(k, 0, last)];
  }
  double best = nominal, bestScore = -1e30;
  for (int sh = -maxShift; sh <= maxShift; sh += 2) {
    double c = nominal + sh;
    if (c < 0 || c > last) continue;
    float dot = 0, en = 1e-9f;
    for (int j = 0; j < N; j += 2) {
      float x = d[Clamp((int)(c + j * step), 0, last)];
      dot += x * rb[j];
      en += x * x;
    }
    double score = dot / sqrtf(en) - fabs((double)sh) * 1e-6;   // ties: stay close to the nominal position
    if (score > bestScore) { bestScore = score; best = c; }
  }
  return best;
}

static inline float Vintage12(float x) { return roundf(Clamp(x, -1.f, 1.f) * 2047.f) * (1.f / 2047.f); }

void Engine::render(MixBus& bus, int off, int n) {
  if (gChokeIn) {   // 9.25: another engine played a global choke group
    int bits = gChokeIn;
    gChokeIn = 0;
    for (int i = 0; i < kVoices; i++) {
      Voice& v = voices[i];
      if (v.active && !v.preview && v.pad >= 0 && (v.choke >= CHOKE_GLOBAL1 && v.choke <= CHOKE_GLOBAL8) && (bits >> (v.choke - CHOKE_GLOBAL1) & 1))
        cutVoice(v);
    }
  }
  // GUI messages
  while (AtomicLoad(&qHead) != AtomicLoad(&qTail)) {
    EngineMsg m = q[qHead];
    AtomicStore(&qHead, (qHead + 1) & 255);
    if (m.type == MSG_TRIGGER) { if (!repDefer) triggerPad(m.a, m.b / 127.f, -1, nullptr, KEY_GUI); hold(m.a, m.b, KEY_GUI); }
    else if (m.type == MSG_TRIGGER_LAYER) triggerPad(m.a / Pad::kLayers, m.b / 127.f, -1, nullptr, KEY_GUI, m.a % Pad::kLayers);
    else if (m.type == MSG_RELEASE_GUI) noteOff(KEY_GUI);
    else if (m.type == MSG_PANIC) allNotesOff();
    else if (m.type == MSG_PAD_AUDITION && m.a >= 0 && m.a / Pad::kLayers < kPads) {   // 10.71: Preview through the pad
      // the pad's sound before (and its linked pads') cut short, even one already fading out - as a preview replaces the
      // last; then the layer the file landed on played once, through the pad - its effects, tuning, envelope (whatever
      // the layer mode would pick); not recorded (no key); a Gated / Looping layer plays its length once
      const int pad = m.a / Pad::kLayers, layer = m.a % Pad::kLayers;
      Pad& pd = pads[pad];
      for (int i = 0; i < kVoices; i++) {
        Voice& v = voices[i];
        if (v.active && !v.preview && v.pad >= 0 && (v.pad == pad || pd.linked(v.pad))) cutVoice(v);
      }
      if (m.b > 0) {
        Sample* s = AtomicLoad(&pd.layerSample(layer));
        const double secs = s ? s->frames / Max(1.0, (double)s->rate) : 0;
        triggerPad(pad, m.b / 127.f, 1 + (int)(Min(secs, 30.0) * sr), nullptr, -1, layer);
      }
    }
    else if (m.type == MSG_TRIGGER_PITCH) {   // Chromatic pads: the selected pad, transposed
      HitMods hm;
      hm.pitch = (float)((m.b >> 8) - 64);
      triggerPad(m.a, (m.b & 255) / 127.f, -1, &hm, KEY_GUI);
    }
    else if (m.type == MSG_PREVIEW || m.type == MSG_STOP_PREVIEW) {
      for (int i = 0; i < kVoices; i++)
        if (voices[i].active && voices[i].preview) releaseVoice(voices[i], 0.01f);
      previewPos = -1;
      Sample* ps = AtomicLoad(&previewSample);
      if (m.type == MSG_PREVIEW && ps) {
        Voice* v = allocVoice();
        *v = Voice();
        v->active = true;
        v->preview = true;
        v->pad = -1;
        v->s = ps;
        ps->users++;
        double last = Max(1, ps->frames - 1);
        double a = Clamp(previewFrom, 0.0, last), b = previewTo < 0 ? last : Clamp(previewTo, 0.0, last);
        if (b < a + 2) b = Min(last, a + 2);
        v->startPos = a;
        v->endPos = b;
        v->pos = a;
        v->inc = ps->rate / sr;
        v->gl = v->gr = previewGain;
        v->eA = 0;
        v->eD = 0;
        v->eS = 1;
        v->env = 1;
        v->mode = MODE_LENGTH;
        if (previewLoop && b - a > 64) { v->looping = true; v->loopA = a; v->loopB = b; v->loopRel = true; }
      }
    }
  }

  memset(lused, 0, sizeof(lused));
  memset(pused, 0, sizeof(pused));
  if (!bankShared) {   // a stand-alone engine runs its own slots (the plug-in runs the global ones)
    for (int m = 0; m < 4; m++) ownBank.extra[m] = macro[m];
    ownBank.extra[4] = midiMod;
    ownBank.extra[5] = midiBend;
    ownBank.extra[6] = midiPres;
    ownBank.extra[7] = beatNow >= 0 ? 1.f : 0.f;
    if (beatNow >= 0 && !bankWasRunning) ownBank.resetTransport();
    bankWasRunning = beatNow >= 0;
    ownBank.run(n, sr, tempo, beatNow);
  }
  if (beatNow >= 0) beatNow += n * tempo / 60.0 / sr;
  unsigned bno = blockNo + 1;
  AtomicStore(&blockNo, bno);
  applyXRoutes();
  int count = 0;
  for (int vi = 0; vi < kVoices; vi++) {
    Voice& v = voices[vi];
    if (!v.active) continue;
    count++;
    v.age++;
    Sample* s = v.s;
    float *outL, *outR;
    if ((v.preview || v.pad < 0) && previewOut > 0 && previewOut <= kSubOuts) {   // 9.28: previews on a sub-output (cueing)
      int k = previewOut - 1;
      if (!(bus.subUsed >> k & 1)) { memset(bus.sub[k], 0, sizeof(bus.sub[k])); bus.subUsed |= 1u << k; }
      outL = bus.sub[k][0] + off; outR = bus.sub[k][1] + off;
    } else if (v.preview || v.pad < 0) { outL = bus.master[0] + off; outR = bus.master[1] + off; }
    else {
      outL = lb(v.pad, v.layer, 0);
      outR = lb(v.pad, v.layer, 1);
      if (!(lused[v.pad] >> v.layer & 1)) {
        memset(outL, 0, n * sizeof(float));
        memset(outR, 0, n * sizeof(float));
        lused[v.pad] |= (u8)(1 << v.layer);
      }
      // pad / engine / master Pitch
      v.busSemis = Clamp(pads[v.pad].p.padPitch + pads[v.pad].prun.xm[XP_PITCH] * 24.f, -12.f, 12.f) + busPitch;
      liveVoice(v);       // 9.61: the knobs, live (and pad / engine / master Pitch)
      // 10.50 (fitted to the design, the free envelope on Gain at low Attack / Decay): its modulation glides in from
      // none over the note's first block, and each block glides to the envelope at the block's middle (it was read at the
      // block's start and applied in full at once: ~1 ms late against the design, and a step at the note's start)
      if (v.glPrev < 0) {
        v.fVal = 0.f;
        modulateVoice(v);
        v.glPrev = v.gl; v.grPrev = v.gr;
        v.driveGPrev = v.driveG;
        if (v.fOn) { v.cutPrev = v.cutHz; v.resPrev = v.resNow; }
        v.incPrev = v.inc;
        if (v.ts) v.pitchIncPrev = v.pitchInc;
      }
      v.fVal = freeEnvAt(v, v.et + 0.5 * n);
      modulateVoice(v);   // (every voice: a depth set while it plays takes at once)
      if (v.layer >= 0 && v.layer < Pad::kLayers) {   // for the GUI's moving modulation
        ModMon& m = mon[v.pad][v.layer];
        if (m.stamp != bno || v.age <= m.age) { m.env = v.env; m.fenv = v.fVal; m.vel = v.vel; m.rnd = v.rnd; m.age = v.age; m.stamp = bno; }
      }
    }
    const float* dl = s->ch[0];
    const float* dr = s->ch[1];
    // gains moved by modulation glide over the block (no steps every block)
    bool ramp = v.glPrev >= 0 && (v.glPrev != v.gl || v.grPrev != v.gr);
    float rgl = ramp ? v.glPrev : v.gl, rgr = ramp ? v.grPrev : v.gr;
    float dgl = ramp ? (v.gl - v.glPrev) / n : 0.f, dgr = ramp ? (v.gr - v.grPrev) / n : 0.f;
    float rdg = v.driveGPrev >= 0 ? v.driveGPrev : v.driveG, ddg = (v.driveG - rdg) / n;   // 9.61: Drive glides too
    v.driveGPrev = v.driveG;
    // 9.62: pitch glides too - the playback rate goes from last block's to this block's sample by sample, so an LFO on
    // Tune is a smooth sweep instead of a staircase of 32-sample steps (time-stretched voices keep their grain pitch)
    double incT = v.inc, dinc = 0;
    if (!v.ts && v.incPrev > 0 && v.incPrev != v.inc) { dinc = (v.inc - v.incPrev) / n; v.inc = v.incPrev; }
    v.incPrev = incT;
    double pincT = v.pitchInc, dpinc = 0;   // 9.64: a time-stretched voice's pitch glides the same way
    if (v.ts && v.pitchIncPrev > 0 && v.pitchIncPrev != v.pitchInc) { dpinc = (v.pitchInc - v.pitchIncPrev) / n; v.pitchInc = v.pitchIncPrev; }
    v.pitchIncPrev = pincT;
    // 9.62: a cutoff / Res that moved since the last block glides there in steps of 8 samples (log steps for the cutoff)
    bool fGlide = v.fOn && v.cutPrev > 0 && v.cutHz > 0 && (v.cutPrev != v.cutHz || v.resPrev != v.resNow);
    float fc0 = v.cutPrev, fr0 = v.resPrev, fc1 = v.cutHz, fr1 = v.resNow;
    v.cutPrev = v.cutHz; v.resPrev = v.resNow;
    double lo = v.looping ? Min(v.startPos, v.loopA - 1.0) : v.startPos;
    double hi = v.looping ? Max(v.endPos, v.loopB + 1.0) : v.endPos;
    for (int i = 0; i < n; i++) {
      if (v.delay > 0) { v.delay--; continue; }   // pre delay
      if (v.gateLeft >= 0 && --v.gateLeft < 0 && v.pad >= 0) releaseVoice(v, v.eRel, v.eRelC);
      // one shot: the sustain level lasts Hold, then the release
      if ((v.mode == MODE_ONESHOT || (v.mode == MODE_LENGTH && v.pad >= 0)) && v.eRelT < 0 && !v.preview && v.et >= v.eEnd) {
        bool d;
        v.env = Max(0.f, envAt(v, v.et + 1, &d));   // (10.52: from this sample's level - a decay that just ended releases from 0, as designed)
        releaseVoice(v, v.eRelHold, v.eRelC, false);
      }
      // envelope: worked out every sample (10.52, as designed - every 16 samples with a straight line between
      // smeared an Attack or Decay of a few samples over 16, and a one-shot's release started from that late level)
      {
        bool done;
        float e = envAt(v, v.et + 1, &done);
        if (done && e < 0.0005f) { v.active = false; break; }
        v.env = Max(0.f, e);
      }
      v.et += 1;
      // playhead
      if (v.looping) { lo = Min(v.startPos, v.loopA - 1.0); hi = Max(v.endPos, v.loopB + 1.0); }
      else { lo = v.startPos; hi = v.endPos; }
      if (v.pos < lo - 1e-6 || v.pos > hi + 1e-6) { v.active = false; break; }
      // 9.55 (as designed): click removal at the end of the sample (or the End Offset / the start, reversed) -
      // a straight fade over the last 30 samples, the voice ending 3 samples short of the end
      float edgeG = 1.f;
      if (!v.looping || v.wrapFade) {
        double rem = (v.dir > 0 ? hi - v.pos : v.pos - lo) / Max(1e-9, v.ts ? v.srcInc : v.inc);
        if (v.wrapFade) {   // 10.75 (the one-shot export): to the loop's wrap - the loop and its crossfade play on to there
          const double wa = v.dir > 0 ? (v.loopAlt ? v.loopB : v.loopB + 1.0) : (v.loopAlt ? v.loopA : v.loopA - 1.0);
          rem = (v.dir > 0 ? wa - v.pos : v.pos - wa) / Max(1e-9, v.ts ? v.srcInc : v.inc);
        }
        if (rem < 32.0) {
          edgeG = (float)((rem - 2.0) / 30.0);
          if (edgeG < 0.05f) { v.active = false; break; }
          if (edgeG > 1.f) edgeG = 1.f;
        }
      }
      float l, r;
      if (v.ts) {
        // two grains, Hann windows half a grain apart (they add up to 1)
        if (--v.gCtr <= 0) {
          int g = v.gAge[1] < 0 ? 1 : (v.gAge[0] >= v.gAge[1] ? 0 : 1);   // start the second, then always restart the older one
          v.gPos[g] = AlignGrain(s, v.pos, v.gPos[1 - g] + v.gRd[1 - g], v.dir, v.pitchInc, v.gLen);
          v.gAge[g] = 0;
          v.gLoop[g] = v.looping && !v.onePass;
          v.gRd[g] = 0;
          v.gDir[g] = v.dir;
          v.gCtr = v.gHop;
        }
        l = r = 0;
        for (int g = 0; g < 2; g++) {
          if (v.gAge[g] < 0 || v.gAge[g] >= v.gLen) continue;
          float x = (float)v.gAge[g] / v.gLen;
          float w = (v.gFirst && g == 0 && x < 0.5f) ? 1.f : sinf(kPi * x) * sinf(kPi * x);
          double gp = v.gPos[g] + v.gRd[g];
          // 10.75: a looping voice's grain that runs off the sample goes round the loop as the playhead does (it fell
          // silent until the next grain - a gap on every pass of a loop to the sample's end or start)
          //   (past the loop's end and the sample's last frame - where the playhead wraps; ping-pong: where it turns).
          //   Not in the one-shot export's one pass (Voice::onePass): its grains would bring in the next pass early.
          //   Decided as the grain starts: one that was going round when the loop stopped (a release) goes on to its end
          //   (switching mid-grain jumped)
          const bool gWrap = v.gLoop[g];
          // (only at an edge the loop reaches - less than its length away: a grain leaving by the other edge, far from the
          //  loop, fades as a sound's end does; wrapped there, it landed outside the loop and buzzed)
          const double Lw = v.loopB - v.loopA + 1.0;
          const bool wHi = gWrap && s->frames - (v.loopB + 1.0) < Lw, wLo = gWrap && v.loopA < Lw;
          if (gWrap) {
            const double L = v.loopB - v.loopA + 1.0;
            if (v.loopAlt) {
              // (turned back at the edge it crossed - about the loop point it jumped by twice the distance between: a click)
              if (wHi && gp > s->frames - 1) { v.gPos[g] = 2.0 * (s->frames - 1) - gp - v.gRd[g]; v.gDir[g] = -v.gDir[g]; }
              else if (wLo && gp < 0) { v.gPos[g] = -gp - v.gRd[g]; v.gDir[g] = -v.gDir[g]; }
            } else {
              if (wHi) while (v.gPos[g] + v.gRd[g] >= s->frames) v.gPos[g] -= L;   // (as the playhead: a grain faster than
              if (wLo) while (v.gPos[g] + v.gRd[g] <= -1.0) v.gPos[g] += L;        //  a loop's length a sample, more than once)
            }
            gp = v.gPos[g] + v.gRd[g];
          }
          if ((wLo ? gp > -1.0 : gp >= 0) && (wHi ? gp < s->frames : gp <= s->frames - 1)) {   // (a loop reads to its wrap)
            // 10.75: a grain reaching the sample's edge it moves towards (and doesn't wrap there) fades out over its last 30
            // samples (stretched, the grains read ahead of the playhead and ran off the end at full level - a click)
            if (v.gDir[g] > 0 ? !wHi : !wLo) {
              const double toEdge = (v.gDir[g] > 0 ? (s->frames - 1) - gp : gp) / Max(1e-9, v.pitchInc);
              const double fl = Min(30.0, (double)v.gAge[g] + 1.0);   // (a grain just started keeps its attack - a very short sample)
              if (toEdge < fl) w *= (float)(toEdge / fl);
            }
            float gl = Hermite(dl, s->frames, gp);
            float gr = dr == dl ? gl : Hermite(dr, s->frames, gp);
            // 10.75: a grain about to wrap at the sample's edge blends into where it lands over the last 32 frames (as the
            // playhead's loop crossfade; it jumped - a click every pass). A whole-sample loop has no room: its seam as unstretched
            if (!v.loopAlt && (v.gDir[g] > 0 ? wHi : wLo)) {
              const double X = Min(Min(32.0, Lw), s->frames - Lw);   // (no longer than the loop: it would blend again after the wrap)
              const double into = v.gDir[g] > 0 ? gp - (s->frames - X) : (-1.0 + X) - gp;
              if (X >= 1.0 && into > 0) {
                const double q = gp - v.gDir[g] * Lw;
                const float t = (float)(into / X);
                const float ql = Hermite(dl, s->frames, q), qr = dr == dl ? ql : Hermite(dr, s->frames, q);
                gl += (ql - gl) * t; gr += (qr - gr) * t;
              }
            }
            l += w * gl;
            r += w * gr;
          }
          v.gRd[g] += v.gDir[g] * v.pitchInc;
          if (++v.gAge[g] >= v.gLen && g == 0) v.gFirst = false;
        }
        v.pos += v.dir * v.srcInc;
        v.pitchInc += dpinc;
      } else {
        l = Hermite(dl, s->frames, v.pos);
        r = dr == dl ? l : Hermite(dr, s->frames, v.pos);
        if (v.looping && v.xf > 0) {
          // the last stretch before the loop end blends into the audio before the loop start (10.46, measured on the
          // design: read at the playhead minus the loop's length plus one - the loop start is heard again at the wrap)
          double L = v.loopB - v.loopA + 1.0;   // (9.55: the loop's length includes its last sample)
          double d = v.dir > 0 ? v.pos - (v.loopB + 1.0 - v.xf) : (v.loopA - 1.0 + v.xf) - v.pos;
          if (d >= 0 && d < v.xf) {
            double q = v.dir > 0 ? v.pos - L + 1.0 : v.pos + L - 1.0;   // (10.46: measured - the blended-in audio a frame later)
            float t = (float)(d / v.xf);
            float gIn = Clamp(t, 0.f, 1.f), gOut = XfLoopOut(t, v.xcurve);   // (10.46: as designed)
            float l2 = Hermite(dl, s->frames, q);
            float r2 = dr == dl ? l2 : Hermite(dr, s->frames, q);
            l = l * gOut + l2 * gIn;
            r = r * gOut + r2 * gIn;
          }
        }
        v.pos += v.dir * v.inc;
        v.inc += dinc;
      }
      if (v.looping) {
        // 9.55 (measured): the loop end is the last sample played, so a whole-sample loop repeats
        // every sample's length (it was one sample short)
        double L = v.loopB - v.loopA + 1.0;
        // 10.75 (the one-shot export): one pass - released where the loop would wrap (whatever moved its pitch), with
        // its pad's other held voices (at the same sample); past it only if the loop plays on in the release (Loop In
        // Release) or the sound goes on after it. A loop with nothing after its wrap (it ends at or past the End point):
        // released 32 samples before, still looping (its crossfade too), and faded out to the wrap as a sound's end is
        // (it stopped dead there - or at once, past the End point)
        if (v.wrapRel && v.eRelT < 0) {
          const double wrapAt = v.dir > 0 ? (v.loopAlt ? v.loopB : v.loopB + 1.0) : (v.loopAlt ? v.loopA : v.loopA - 1.0);
          // (nothing after it: less than the fade's length left past the wrap - a ping-pong turn a fraction of a frame
          //  short of the End point too)
          const double rate = v.ts ? v.srcInc : v.inc;
          const bool endsThere = (!v.loopRel || v.loopToEnd) && (v.dir > 0 ? v.endPos - wrapAt : wrapAt - v.startPos) < 32.0 * rate;
          const double ahead = endsThere ? 32.0 * rate : 0.0;
          if (v.dir > 0 ? v.pos >= wrapAt - ahead : v.pos <= wrapAt + ahead) {
            v.wrapRel = false;
            releasePadWith(v, vi, i);
            v.gateLeft = -1;
            if (endsThere) { v.loopRel = true; v.loopToEnd = false; v.wrapFade = true; }   // (keeps looping in the release)
            releaseVoice(v, v.eRel, v.eRelC);
          }
        }
        if (v.looping && v.dir > 0 && v.pos >= (v.loopAlt ? v.loopB : v.loopB + 1.0)) {
          if (v.loopAlt) { v.pos = 2 * v.loopB - v.pos; v.dir = -1; }
          else while (v.pos >= v.loopB + 1.0) v.pos -= L;
        } else if (v.looping && v.dir < 0 && v.pos <= (v.loopAlt ? v.loopA : v.loopA - 1.0)) {
          if (v.loopAlt) { v.pos = 2 * v.loopA - v.pos; v.dir = 1; }
          else while (v.pos <= v.loopA - 1.0) v.pos += L;
        }
      }
      if (v.vintage) {   // 26.04 kHz sample-and-hold at 12 bits, then a soft clip
        v.vPh += 26040.0 / sr;
        if (v.vPh >= 1) {
          v.vPh -= floor(v.vPh);
          v.vL = Vintage12(l);
          v.vR = Vintage12(r);
        }
        l = tanhf(v.vL * 0.92f) * 1.14f;
        r = tanhf(v.vR * 0.92f) * 1.14f;
      }
      // filter (9.55: Drive is its input gain; the design's peaks bend over a little above full scale)
      if (fGlide && (i & 7) == 0) {
        float t = (float)(i + 8) / (float)n;
        if (t > 1.f) t = 1.f;
        v.vf.set(fc0 * powf(fc1 / fc0, t), fr0 + (fr1 - fr0) * t, (float)sr);
      }
      if (v.fOn) {
        rdg += ddg;
        l *= rdg;
        r *= rdg;
        if (fabsf(l) > 1.f) l = l > 0 ? 1.f + 0.9f * tanhf((l - 1.f) / 0.9f) : -1.f - 0.9f * tanhf((-l - 1.f) / 0.9f);
        if (fabsf(r) > 1.f) r = r > 0 ? 1.f + 0.9f * tanhf((r - 1.f) / 0.9f) : -1.f - 0.9f * tanhf((-r - 1.f) / 0.9f);
        v.vf.run(l, r);
      }
      // 9.55 (as designed): click removal - the first three samples of every hit fade in (1/4, 2/4, 3/4)
      float fg = 1.f;
      if (v.fadeIn < 3) fg = (float)(++v.fadeIn) * 0.25f;
      fg *= edgeG;
      if (ramp) { rgl += dgl; rgr += dgr; }
      outL[i] += l * v.env * rgl * fg;
      outR[i] += r * v.env * rgr * fg;
    }
    v.inc = incT;
    v.pitchInc = pincT;
    v.glPrev = v.gl;
    v.grPrev = v.gr;
    if (v.preview) previewPos = v.active ? v.pos : -1;
    if (!v.active && s) s->users--;
  }
  // 10.75 (the one-shot export): a voice that was to end its pad's pass at its loop's wrap but ended (Sustain 0) or was
  // released (a choke) before it: the pad's held voices go with it
  for (int vi = 0; vi < kVoices; vi++) {
    Voice& v = voices[vi];
    if (v.wrapRel && (!v.active || v.eRelT >= 0)) { v.wrapRel = false; releasePadWith(v, kVoices, 0); }
  }
  voiceCount = count;
  // ---- layer and pad mixer channels
  bool anyPadSolo = false;
  for (int pad = 0; pad < kPads; pad++) anyPadSolo |= pads[pad].p.solo != 0;
  {   // 10.5: which chains have a device - rescanned only when one was given or swapped somewhere
    const int g = AtomicLoad(&gFxGen);
    if (g != fxScanGen) {
      fxScanGen = g;
      for (int pad = 0; pad < kPads; pad++) {
        u8 m = 0;
        for (int l = 0; l < Pad::kLayers; l++)
          for (int k = 0; k < FxChain::kSlots; k++)
            if (AtomicLoad(&pads[pad].layerFx(l).s[k].dsp)) { m |= (u8)(1u << l); break; }
        fxLayerHas[pad] = m;
        u8 pm = 0;
        for (int k = 0; k < FxChain::kSlots; k++)
          if (AtomicLoad(&pads[pad].pfx.s[k].dsp)) { pm = 1; break; }
        fxPadHas[pad] = pm;
      }
    }
  }
  for (int pad = 0; pad < kPads; pad++) {
    Pad& pd = pads[pad];
    bool layerSolo = false;
    if (lused[pad] || fxLayerHas[pad])   // 10.5: (only a pad with something to run reads its layers' solos)
      for (int l = 0; l < Pad::kLayers; l++) layerSolo |= pd.layerP(l).lsolo != 0;
    // 9.53 (measured): a muted pad (or one silenced by another's solo) mutes its layers too, and a muted
    // engine everything on it - outputs routed past the parent included
    bool padMuted = pd.p.mute || (anyPadSolo && !pd.p.solo) || chanMuted;
    float* pL = pb(pad, 0);
    float* pR = pb(pad, 1);
    // 10.5: a pad with nothing playing, no devices and no channel left to settle skips its layers outright (touching
    //   every layer of every pad each block cost more than all the rest with nothing playing)
    if (lused[pad] || fxLayerHas[pad] || runLive[pad]) {
      for (int l = 0; l < Pad::kLayers; l++) {
        bool used = (lused[pad] >> l) & 1;
        FxChain& fx = pd.layerFx(l);
        if (!used && !(((fxLayerHas[pad] >> l) & 1) && fx.any())) {
          // (9.53: idle - the next note starts at the channel's gain, no ramp from an old one)
          if ((runLive[pad] >> l) & 1) { pd.layerRun(l).init = false; runLive[pad] &= (u8)~(1u << l); }
          continue;
        }
        runLive[pad] |= (u8)(1u << l);
        float* L = lb(pad, l, 0);
        float* R = lb(pad, l, 1);
        if (!used) { memset(L, 0, n * sizeof(float)); memset(R, 0, n * sizeof(float)); }
        const PadParams& lp = pd.layerP(l);
        bool muted = lp.lmute || (layerSolo && !lp.lsolo) || padMuted;
        float g = lp.level <= -59.9f ? 0.f : DbToGain(lp.level);
        if (Clamp(lp.lout, 0, OUT_COUNT - 1) == OUT_PARENT && !pused[pad]) {
          memset(pL, 0, n * sizeof(float));
          memset(pR, 0, n * sizeof(float));
          pused[pad] = true;
        }
        const float* xm = pd.layerRun(l).xm;
        float ls[4];
        for (int k = 0; k < 4; k++) ls[k] = Clamp(lp.lsend[k] + xm[XP_SEND1 + k], 0.f, 1.f);
        runChannel(L, R, n, fx, pd.layerRun(l), g, lp.pan, muted, ls, lp.lout, bus, off, pL, pR, true);
      }
    }
    if (!pused[pad] && !(fxPadHas[pad] && pd.pfx.any())) {
      if (padLive[pad]) { pd.prun.init = false; padLive[pad] = 0; }
      continue;
    }
    padLive[pad] = 1;
    if (!pused[pad]) { memset(pL, 0, n * sizeof(float)); memset(pR, 0, n * sizeof(float)); }
    const PadParams& pp = pd.p;
    bool muted = padMuted;
    float ps[4];
    const float* xm = pd.prun.xm;
    for (int k = 0; k < 4; k++) ps[k] = Clamp(pp.psend[k] + pd.sendMod[k] + xm[XP_SEND1 + k], 0.f, 1.f);
    float plev = xm[XP_LEVEL] != 0 ? XFaderDb(pp.padLevel, xm[XP_LEVEL], 2.f) : pp.padLevel;
    runChannel(pL, pR, n, pd.pfx, pd.prun, FaderGain(plev), Clamp(pp.padPan + xm[XP_PAN] * 2.f, -1.f, 1.f), muted, ps, pp.padOut, bus, off,
               bus.engIn[index][0] + off, bus.engIn[index][1] + off, false);
  }
  AtomicAdd(&epoch, 1);
}

void MixBus::clear() {
  memset(engIn, 0, sizeof(engIn));
  memset(aux, 0, sizeof(aux));
  memset(master, 0, sizeof(master));
  for (int k = 0; k < kSubOuts; k++)
    if (subUsed >> k & 1) memset(sub[k], 0, sizeof(sub[k]));
  subUsed = 0;
}

void BusAdd(MixBus& b, int out, int off, const float* L, const float* R, int n, float* parentL, float* parentR) {
  float *dL, *dR;
  out = Clamp(out, 0, OUT_COUNT - 1);
  if (out == OUT_PARENT) { dL = parentL; dR = parentR; }
  else if (out == OUT_MASTER) { dL = b.master[0] + off; dR = b.master[1] + off; }
  else if (out < OUT_AUX1) {
    int k = out - OUT_SUB1;
    if (!(b.subUsed >> k & 1)) { memset(b.sub[k], 0, sizeof(b.sub[k])); b.subUsed |= 1u << k; }
    dL = b.sub[k][0] + off; dR = b.sub[k][1] + off;
  } else { int k = out - OUT_AUX1; dL = b.aux[k][0] + off; dR = b.aux[k][1] + off; }
  if (!dL) return;
  for (int i = 0; i < n; i++) { dL[i] += L[i]; dR[i] += R[i]; }
}

// one channel: effects, then (pre-fader sends), fader + balance pan (smoothed), mute, meter, post-fader sends, output
void Engine::runChannel(float* L, float* R, int n, FxChain& fx, ChanRun& run, float gain, float pan, bool muted, const float* send,
                        int out, MixBus& b, int off, float* parentL, float* parentR, bool layer) {
  (void)layer;
  fx.process(L, R, n, fxTempo, scratch);
  float bl, br;
  BalancePan(Clamp(pan, -1.f, 1.f), &bl, &br);
  float tl = muted ? 0.f : gain * bl, tr = muted ? 0.f : gain * br;
  // 9.64: each send glides from last block's level to this one's (TransMod on a send moved it in steps)
  float s0[kAuxes];
  for (int s = 0; s < kAuxes; s++) { s0[s] = run.sendRun[s] < 0 ? send[s] : run.sendRun[s]; run.sendRun[s] = send[s]; }
  for (int s = 0; s < kAuxes; s++)
    if ((send[s] > 0 || s0[s] > 0) && b.auxPre[s] && !muted) {
      float* aL = b.aux[s][0] + off;
      float* aR = b.aux[s][1] + off;
      float g = s0[s], dg = (send[s] - s0[s]) / n;
      for (int i = 0; i < n; i++) { g += dg; aL[i] += L[i] * g; aR[i] += R[i] * g; }
    }
  if (!run.init) { run.gl = tl; run.gr = tr; run.init = true; }
  float gl = run.gl, gr = run.gr, dl = (tl - gl) / n, dr = (tr - gr) / n;
  float ml = run.meter[0], mr = run.meter[1];
  for (int i = 0; i < n; i++) {
    gl += dl;
    gr += dr;
    L[i] *= gl;
    R[i] *= gr;
    ml = Max(ml, fabsf(L[i]));
    mr = Max(mr, fabsf(R[i]));
  }
  run.gl = tl;
  run.gr = tr;
  run.meter[0] = ml;
  run.meter[1] = mr;
  for (int s = 0; s < kAuxes; s++)
    if ((send[s] > 0 || s0[s] > 0) && !b.auxPre[s]) {
      float* aL = b.aux[s][0] + off;
      float* aR = b.aux[s][1] + off;
      float g = s0[s], dg = (send[s] - s0[s]) / n;
      for (int i = 0; i < n; i++) { g += dg; aL[i] += L[i] * g; aR[i] += R[i] * g; }
    }
  BusAdd(b, out, off, L, R, n, parentL, parentR);
}

// stand-alone render (tests, no plug-in mixer): engine channel, auxes and master at unity, x master
void Engine::render(float* outL, float* outR, int n) {
  for (int pos = 0; pos < n;) {
    int c = Min(kMixChunk, n - pos);
    ownBus->clear();
    render(*ownBus, 0, c);
    float pl = peak[0], pr = peak[1];
    for (int i = 0; i < c; i++) {
      float l = ownBus->engIn[index][0][i] + ownBus->master[0][i], r = ownBus->engIn[index][1][i] + ownBus->master[1][i];
      for (int a = 0; a < kAuxes; a++) { l += ownBus->aux[a][0][i]; r += ownBus->aux[a][1][i]; }
      for (int k = 0; k < kSubOuts; k++)
        if (ownBus->subUsed >> k & 1) { l += ownBus->sub[k][0][i]; r += ownBus->sub[k][1][i]; }
      outL[pos + i] = l * master;
      outR[pos + i] = r * master;
      pl = Max(pl, fabsf(outL[pos + i]));
      pr = Max(pr, fabsf(outR[pos + i]));
    }
    peak[0] = pl;
    peak[1] = pr;
    pos += c;
  }
}

// main thread: replace a layer's sample; the old one is freed once no layer holds it and no voice plays it
void Engine::setLayerSample(int pad, int layer, Sample* s) {
  if (pad < 0 || pad >= kPads || layer < 0 || layer >= Pad::kLayers) return;
  Sample*& slot = pads[pad].layerSample(layer);
  Sample* old = slot;
  if (old == s) return;
  if (s) s->refs++;
  AtomicStore(&slot, s);
  if (old && --old->refs <= 0) graveyard.push({old, AtomicLoad(&epoch)});
}

void Engine::clearPad(int pad) {
  for (int l = 0; l < Pad::kLayers; l++) {
    setLayerSample(pad, l, nullptr);
    pads[pad].layerMissing(l) = "";
    pads[pad].missMk[l][0] = -2;
  }
}

void Engine::setPreview(Sample* s) {
  Sample* old = previewSample;
  post(MSG_STOP_PREVIEW, 0, 0);
  AtomicStore(&previewSample, s);
  if (old && old != s && old->refs <= 0) graveyard.push({old, AtomicLoad(&epoch)});   // pads / the slicer may still hold it
  if (s) post(MSG_PREVIEW, 0, 0);
}

void Engine::idle() {
  int now = AtomicLoad(&epoch);
  fxGy.collect(now);
  for (int i = graveyard.n - 1; i >= 0; i--) {
    Dead& g = graveyard[i];
    // two audio blocks later nothing can still be reading the pointer it had loaded; and no voice plays it
    if (now - g.epoch >= 2 && AtomicLoad(&g.s->users) <= 0) {
      delete g.s;
      graveyard.removeAt(i);
    }
  }
}

void Engine::shutdown() {
  if (previewSample && previewSample->refs <= 0) delete previewSample;   // otherwise a pad holds it and it goes below
  previewSample = nullptr;
  for (int i = 0; i < kPads; i++)
    for (int l = 0; l < Pad::kLayers; l++) {
      Sample*& sl = pads[i].layerSample(l);
      if (sl && --sl->refs <= 0) delete sl;
      sl = nullptr;
    }
  for (int i = 0; i < graveyard.n; i++) delete graveyard[i].s;
  graveyard.clear();
  for (int i = 0; i < kPads; i++) {
    for (int l = 0; l < Pad::kLayers; l++)
      for (int k = 0; k < FxChain::kSlots; k++) { delete pads[i].layerFx(l).s[k].dsp; pads[i].layerFx(l).s[k].dsp = nullptr; }
    for (int k = 0; k < FxChain::kSlots; k++) { delete pads[i].pfx.s[k].dsp; pads[i].pfx.s[k].dsp = nullptr; }
  }
  fxGy.freeAll();
  free(lbuf); free(pbuf); free(scratch); free(ownBus);
  lbuf = pbuf = scratch = nullptr;
  ownBus = nullptr;
}
