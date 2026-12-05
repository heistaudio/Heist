#include "seq.h"

const char* const kResNames[RES_COUNT] = {"1/8", "1/16", "1/32", "1/8T", "1/16T", "1/32T", "1", "1T", "1/2", "1/2T", "1/4", "1/4T", "1/64", "1/64T"};
const int kResMenu[RES_COUNT] = {RES_1, RES_1T, RES_2, RES_2T, RES_4, RES_4T, RES_8, RES_8T, RES_16, RES_16T, RES_32, RES_32T, RES_64, RES_64T};

const char* const kTempoModNames[kTempoMods] = {"1 / 4", "1 / 3", "1 / 2", "2 / 3", "3 / 4", "1 / 1", "4 / 3", "3 / 2", "2 / 1", "3 / 1", "4 / 1"};
const double kTempoModRatio[kTempoMods] = {0.25, 1.0 / 3, 0.5, 2.0 / 3, 0.75, 1, 4.0 / 3, 1.5, 2, 3, 4};

// the classic graph types, ranges as measured in the demo (pitch, shift, repeats...) or its tooltips
const LaneInfo kLanes[LANE_COUNT] = {
    {"No graph", "", 0, 0, 0, false, LK_INT},
    {"Velocity", "v", 1, 127, 127, false, LK_INT},
    {"Pan", "n", -100, 100, 0, true, LK_PAN},
    {"Repeats", "r", 1, 8, 1, false, LK_REP},
    {"Shift", "sh", -100, 100, 0, true, LK_SHIFT},
    {"Reverse", "rv", 0, 1, 0, false, LK_REV},
    {"Octave", "oc", -4, 4, 0, true, LK_OCT},
    {"Coarse Pitch", "cp", -12, 12, 0, true, LK_SEMI},
    {"Fine Pitch", "fp", -100, 100, 0, true, LK_CENT},
    {"Filter Cutoff", "fc", -100, 100, 0, true, LK_SPCT},
    {"Filter Resonance", "fr", -100, 100, 0, true, LK_SPCT},
    {"Filter Type", "ft", 0, 3, 0, false, LK_FTYPE},
    {"Filter Drive", "fd", -100, 100, 0, true, LK_SPCT},
    {"Start Point", "s", -100, 100, 0, true, LK_SPCT},
    {"Force Layer", "fl", 0, 8, 0, false, LK_FORCE},
    {"Probability", "b", 0, 100, 100, false, LK_PCT},
    {"Loop Start", "ls", -100, 100, 0, true, LK_SPCT},
    {"Loop End", "le", -100, 100, 0, true, LK_SPCT},
    {"Amp Env Attack", "aa", -100, 100, 0, true, LK_SPCT},
    {"Amp Env Decay", "ad", -100, 100, 0, true, LK_SPCT},
    {"Amp Env Sustain", "as", -100, 100, 0, true, LK_SPCT},
    {"Amp Env Hold", "ah", -100, 100, 0, true, LK_SPCT},
    {"Amp Env Release", "ar", -100, 100, 0, true, LK_SPCT},
    {"Amp Env Attack Curve", "aac", -100, 100, 0, true, LK_SPCT},
    {"Amp Env Decay Curve", "adc", -100, 100, 0, true, LK_SPCT},
    {"Amp Env Release Curve", "arc", -100, 100, 0, true, LK_SPCT},
    {"Send 1", "sd1", -100, 100, 0, true, LK_SPCT},
    {"Send 2", "sd2", -100, 100, 0, true, LK_SPCT},
    {"Send 3", "sd3", -100, 100, 0, true, LK_SPCT},
    {"Send 4", "sd4", -100, 100, 0, true, LK_SPCT},
    {"Free Env Attack", "fea", -100, 100, 0, true, LK_SPCT},
    {"Free Env Decay", "fed", -100, 100, 0, true, LK_SPCT},
    {"Free Env Sustain", "fes", -100, 100, 0, true, LK_SPCT},
    {"Free Env Hold", "feh", -100, 100, 0, true, LK_SPCT},
    {"Free Env Release", "fer", -100, 100, 0, true, LK_SPCT},
    {"Free Env Attack Curve", "feac", -100, 100, 0, true, LK_SPCT},
    {"Free Env Decay Curve", "fedc", -100, 100, 0, true, LK_SPCT},
    {"Free Env Release Curve", "ferc", -100, 100, 0, true, LK_SPCT},
    // 9.29: Pad FX 1-6, a graph per parameter (keys x<slot><a..l = knobs 1-12, m = Mix>; before 9.29 "px1".."px6", one each)
#define PFXL(n, c) {"Pad FX " #n, "x" #n #c, -100, 100, 0, true, LK_SPCT}
#define PFXS(n) PFXL(n, a), PFXL(n, b), PFXL(n, c), PFXL(n, d), PFXL(n, e), PFXL(n, f), PFXL(n, g), PFXL(n, h), PFXL(n, i), PFXL(n, j), \
                PFXL(n, k), PFXL(n, l), PFXL(n, m)
    PFXS(1), PFXS(2), PFXS(3), PFXS(4), PFXS(5), PFXS(6),
#undef PFXS
#undef PFXL
};

// 9.21: graphs as MIDI CCs. The sound controllers where there is one (pan 10, cutoff 74, resonance 71, attack 73,
// release 72), the rest on CC numbers the MIDI spec leaves undefined (20-31, 102-119, 85-90, 14, 15, 3, 9)
int LaneCC(int lane) {
  static int table[LANE_COUNT];
  static bool built = false;
  if (!built) {
    static const int freeCC[] = {20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 102, 103, 104, 105, 106, 107, 108, 109, 110,
                                 111, 112, 113, 114, 115, 116, 117, 118, 119, 85, 86, 87, 89, 90, 14, 15, 3, 9};
    int k = 0;
    for (int l = 0; l < LANE_COUNT; l++) {
      int cc = -1;
      if (l == LANE_PAN) cc = 10;
      else if (l == LANE_CUTOFF) cc = 74;
      else if (l == LANE_RESO) cc = 71;
      else if (l == LANE_AATK) cc = 73;
      else if (l == LANE_AREL) cc = 72;
      else if (l > LANE_VEL && k < (int)(sizeof freeCC / sizeof freeCC[0])) cc = freeCC[k++];
      table[l] = cc;
    }
    built = true;
  }
  return lane > LANE_VEL && lane < LANE_COUNT ? table[lane] : -1;
}
int LaneToCC(int lane, int v) {
  const LaneInfo& L = kLanes[Clamp(lane, 0, LANE_COUNT - 1)];
  if (L.mx <= L.mn) return 0;
  if (L.bipolar && L.mn == -L.mx) return Clamp((int)lround(64 + v * (v > 0 ? 63.0 : 64.0) / L.mx), 0, 127);   // the middle is 64
  return Clamp((int)lround((v - L.mn) * 127.0 / (L.mx - L.mn)), 0, 127);
}
int LaneFromCC(int lane, int cc) {
  const LaneInfo& L = kLanes[Clamp(lane, 0, LANE_COUNT - 1)];
  if (L.mx <= L.mn) return L.def;
  if (L.bipolar && L.mn == -L.mx) return Clamp((int)lround((cc - 64) * L.mx / (cc > 64 ? 63.0 : 64.0)), L.mn, L.mx);
  return Clamp((int)lround(L.mn + cc * (L.mx - L.mn) / 127.0), L.mn, L.mx);
}

void FormatLane(int lane, int v, char* o) {
  switch (lane > 0 && lane < LANE_COUNT ? kLanes[lane].kind : LK_INT) {
    case LK_PAN: if (v == 0) strcpy(o, "C"); else sprintf(o, "%d%% %s", v < 0 ? -v : v, v < 0 ? "L" : "R"); break;
    case LK_SPCT: sprintf(o, "%c%d%%", v < 0 ? '-' : '+', v < 0 ? -v : v); break;
    case LK_PCT: sprintf(o, "%d%%", v); break;
    case LK_SEMI: sprintf(o, "%c%d st", v < 0 ? '-' : '+', v < 0 ? -v : v); break;
    case LK_OCT: sprintf(o, "%c%d oct", v < 0 ? '-' : '+', v < 0 ? -v : v); break;
    case LK_CENT: sprintf(o, "%c%d cents", v < 0 ? '-' : '+', v < 0 ? -v : v); break;
    case LK_REP: sprintf(o, "%d repeats", v); break;
    case LK_SHIFT: sprintf(o, "%c%d.%02d step", v < 0 ? '-' : '+', (v < 0 ? -v : v) / 100, (v < 0 ? -v : v) % 100); break;
    case LK_REV: strcpy(o, v ? "Reverse" : "Forward"); break;
    case LK_FTYPE: { static const char* t[4] = {"As layer", "LPF 2 pole", "HPF 2 pole", "BPF 2 pole"}; strcpy(o, t[Clamp(v, 0, 3)]); } break;
    case LK_FORCE: if (v <= 0) strcpy(o, "Off"); else sprintf(o, "Layer %d", v); break;
    default: sprintf(o, "%d", v); break;
  }
}

void Pattern::clear() {
  memset(pfxg, 0, sizeof pfxg);
  for (int r = 0; r < kRows; r++) clearRow(r), trackLen[r] = 0;
  muteLo = muteHi = soloLo = soloHi = 0;
  locked = false;
  lockLo = lockHi = 0;
  name[0] = 0;
}

void Pattern::clearRow(int r) {
  for (int s = 0; s < kMaxSteps; s++) vel[r][s] = 0, dur[r][s] = 0;
  for (int ln = LANE_VEL + 1; ln < LANE_PFX1; ln++) memset(gx[ln][r], 0, kMaxSteps);   // (the defaults)
  for (int ln = 0; ln < LANE_COUNT; ln++) variance[r][ln] = 0;
  for (PfxGraph& q : pfxg) if (q.lane && q.row == r) q.lane = 0;
}

void Pattern::copyRowFrom(const Pattern& o, int r) {
  clearRow(r);
  for (int st = 0; st < kMaxSteps; st++) { vel[r][st] = o.vel[r][st]; dur[r][st] = o.dur[r][st]; }
  for (int ln = LANE_VEL + 1; ln < LANE_PFX1; ln++)
    for (int st = 0; st < kMaxSteps; st++) gx[ln][r][st] = o.gx[ln][r][st];
  for (int ln = 0; ln < LANE_COUNT; ln++) variance[r][ln] = o.variance[r][ln];
  trackLen[r] = o.trackLen[r];
  for (const PfxGraph& q : o.pfxg)
    if (q.lane && q.row == r)
      for (PfxGraph& f : pfxg) if (!f.lane) { f = q; break; }
  if (r < 32) lockLo = (lockLo & ~(1u << r)) | (o.lockLo & (1u << r));
  else lockHi = (lockHi & ~(1u << (r - 32))) | (o.lockHi & (1u << (r - 32)));
}

// 9.29: the Pad FX graphs (only the ones with data are stored)
const signed char* Pattern::pfxRow(int lane, int r) const {
  if (!IsPfxLane(lane)) return nullptr;
  u8 key = (u8)(1 + lane - LANE_PFX1);
  for (const PfxGraph& q : pfxg) if (q.lane == key && q.row == r) return q.v;
  return nullptr;
}
signed char* Pattern::pfxRow(int lane, int r, bool make) {
  signed char* v = (signed char*)((const Pattern*)this)->pfxRow(lane, r);
  if (v || !make || !IsPfxLane(lane)) return v;
  for (PfxGraph& q : pfxg)
    if (!q.lane) { q.lane = (u8)(1 + lane - LANE_PFX1); q.row = (u8)r; memset(q.v, 0, sizeof q.v); return q.v; }
  return nullptr;   // full: 96 Pad FX graphs with data in one pattern
}
// 9.74 (as designed): Remix mode keeps one pad per step while editing - a new event at step s takes it from the other
// tracks (an event starting there is cleared, or starts a step later when it is long; a long one running over it ends
// there). 9.98: here, so recording and the pad mode's steps follow it too (the playback no longer filters)
void Pattern::remixClaim(int pad, int s) {
  if (!remix || s < 0 || s >= kMaxSteps) return;
  for (int r = 0; r < kRows; r++) {
    if (r == pad || trackLocked(r)) continue;
    if (vel[r][s]) {
      int d = dur[r][s];
      if (d > 16 && s + 1 < kMaxSteps && !vel[r][s + 1]) {
        vel[r][s + 1] = vel[r][s];
        dur[r][s + 1] = (u16)(d - 16 == 16 ? 0 : d - 16);
      }
      vel[r][s] = 0;
      dur[r][s] = 0;
      for (int ln = LANE_VEL + 1; ln < LANE_PFX1; ln++) gx[ln][r][s] = 0;   // (the default)
      for (PfxGraph& q : pfxg) if (q.lane && q.row == r) q.v[s] = 0;
    }
    for (int k = s - 1; k >= 0; k--) {
      if (!vel[r][k]) continue;
      if (dur[r][k] && k * 16 + dur[r][k] > s * 16) dur[r][k] = (u16)((s - k) * 16 == 16 ? 0 : (s - k) * 16);
      break;
    }
  }
}
void Pattern::clearPfx(int r, int slot) {
  for (PfxGraph& q : pfxg)
    if (q.lane && q.row == r && (slot < 0 || PfxLaneSlot(LANE_PFX1 + q.lane - 1) == slot)) q.lane = 0;
}

int Pattern::get(int lane, int r, int s) const {
  if (lane == LANE_VEL) return vel[r][s];
  if (lane <= LANE_NONE || lane >= LANE_COUNT) return 0;
  if (IsPfxLane(lane)) { const signed char* v = pfxRow(lane, r); return v ? v[s] : 0; }
  return gv(lane, r, s);
}

void Pattern::set(int lane, int r, int s, int v) {
  if (lane <= LANE_NONE || lane >= LANE_COUNT) return;
  v = Clamp(v, kLanes[lane].mn, kLanes[lane].mx);
  if (lane == LANE_VEL) vel[r][s] = (u8)v;
  else if (IsPfxLane(lane)) {
    signed char* row = pfxRow(lane, r, v != 0);
    if (!row) return;
    row[s] = (signed char)v;
    if (!v) {   // all back at 0: the entry is freed
      bool any = false;
      for (int k = 0; k < kMaxSteps; k++) any |= row[k] != 0;
      if (!any) for (PfxGraph& q : pfxg) if (q.v == row) q.lane = 0;
    }
  } else gs(lane, r, s, v);
}

void Pattern::swapRows(int a, int b) {
  for (int s = 0; s < kMaxSteps; s++) {
    Swap(vel[a][s], vel[b][s]);
    Swap(dur[a][s], dur[b][s]);
    for (int ln = LANE_VEL + 1; ln < LANE_PFX1; ln++) Swap(gx[ln][a][s], gx[ln][b][s]);
  }
  for (PfxGraph& q : pfxg)
    if (q.lane && (q.row == a || q.row == b)) q.row = (u8)(q.row == a ? b : a);
  for (int ln = 0; ln < LANE_COUNT; ln++) Swap(variance[a][ln], variance[b][ln]);
  Swap(trackLen[a], trackLen[b]);
  auto swapBit = [&](u32& lo, u32& hi) {
    bool ba = a < 32 ? (lo >> a) & 1 : (hi >> (a - 32)) & 1, bb = b < 32 ? (lo >> b) & 1 : (hi >> (b - 32)) & 1;
    auto setb = [&](int k, bool v) { u32& w = k < 32 ? lo : hi; u32 m = 1u << (k & 31); w = v ? (w | m) : (w & ~m); };
    setb(a, bb);
    setb(b, ba);
  };
  swapBit(muteLo, muteHi);
  swapBit(soloLo, soloHi);
  swapBit(lockLo, lockHi);
}

void Pattern::copyStep(int r, int from, int to) {
  vel[r][to] = vel[r][from];
  dur[r][to] = dur[r][from];
  for (int ln = LANE_VEL + 1; ln < LANE_PFX1; ln++) gx[ln][r][to] = gx[ln][r][from];
  for (PfxGraph& q : pfxg) if (q.lane && q.row == r) q.v[to] = q.v[from];
}

bool Pattern::laneDefault(int lane, int r) const {
  if (IsPfxLane(lane) && !pfxRow(lane, r)) return true;
  for (int s = 0; s < kMaxSteps; s++)
    if (get(lane, r, s) != kLanes[lane].def) return false;
  return true;
}

double StepBeats(int res) {
  switch (res) {
    case RES_1: return 4.0;
    case RES_1T: return 8.0 / 3.0;
    case RES_2: return 2.0;
    case RES_2T: return 4.0 / 3.0;
    case RES_4: return 1.0;
    case RES_4T: return 2.0 / 3.0;
    case RES_8: return 0.5;
    case RES_8T: return 1.0 / 3.0;
    case RES_32: return 0.125;
    case RES_32T: return 1.0 / 12.0;
    case RES_64: return 0.0625;
    case RES_64T: return 1.0 / 24.0;
    case RES_16T: return 1.0 / 6.0;
    default: return 0.25;
  }
}

double Sequencer::stepBeats() const {
  const Pattern& P = pats[Clamp(current, 0, kPatterns - 1)];
  return StepBeats(P.res) / tmRatio();
}

bool Pattern::empty() const {   // 9.37: eight steps at a time
  const u8* v = &vel[0][0];
  for (size_t i = 0; i < sizeof vel; i += 8) {   // (10.45: read with memcpy - vel need not sit on 8 bytes)
    uint64_t w;
    memcpy(&w, v + i, 8);
    if (w) return false;
  }
  return true;
}

bool Pattern::rowEmpty(int row) const {
  for (int s = 0; s < kMaxSteps; s++)
    if (vel[row][s]) return false;
  return true;
}

// a graph value with this track's Variance applied (a random amount per playback)
// 9.90 (measured, by ear and meter): the Variance knob goes -100 .. +100 %: above 0 a step's value only
// goes up, below 0 only down, by a random amount up to that share of the graph's range
static int Vary(const Pattern& P, int lane, int r, int s, u32& rng) {
  int v = P.get(lane, r, s);
  int va = P.variance[r][lane];
  if (va) {
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    const LaneInfo& li = kLanes[lane];
    float span = (float)(li.mx - li.mn) * va / 100.f;
    float d = (rng % 1001) / 1000.f * span;
    v = Clamp((int)lroundf(v + d), li.mn, li.mx);
  }
  return v;
}

// a step's graphs as what they do to its hit (shared by the sequencer and by MIDI from the host - 10.38)
void FillHitMods(const Pattern& P, int pad, int s, u32& vr, HitMods& m) {
  m.pitch = (float)(Vary(P, LANE_OCTAVE, pad, s, vr) * 12 + Vary(P, LANE_COARSE, pad, s, vr) + Vary(P, LANE_FINE, pad, s, vr) / 100.0);
  m.pan = Vary(P, LANE_PAN, pad, s, vr) / 100.f;
  m.start = Vary(P, LANE_START, pad, s, vr) / 100.f;
  m.reverse = Vary(P, LANE_REVERSE, pad, s, vr);
  m.cutoff = Vary(P, LANE_CUTOFF, pad, s, vr) / 100.f;
  m.reso = Vary(P, LANE_RESO, pad, s, vr) / 100.f;
  m.drive = Vary(P, LANE_DRIVE, pad, s, vr) / 100.f;
  m.ftype = Vary(P, LANE_FTYPE, pad, s, vr);
  m.force = Vary(P, LANE_FORCE, pad, s, vr);
  m.loopS = Vary(P, LANE_LOOPS, pad, s, vr) / 100.f;
  m.loopE = Vary(P, LANE_LOOPE, pad, s, vr) / 100.f;
  for (int e = 0; e < 8; e++) m.env[e] = Vary(P, LANE_AATK + e, pad, s, vr) / 100.f;
  for (int e = 0; e < 8; e++) m.fenv[e] = Vary(P, LANE_FATK + e, pad, s, vr) / 100.f;
  for (int e = 0; e < 4; e++) m.send[e] = Vary(P, LANE_SEND1 + e, pad, s, vr) / 100.f;
  m.pfxPat = &P; m.pfxRow = (short)pad; m.pfxStep = (short)s; m.pfxRng = vr;   // 9.29: read by the engine (every parameter)
  m.seq = true;
}

void Pattern::pfxValues(int r, int s, float out[6][kPfxParams], u32 rng) const {
  memset(out, 0, sizeof(float) * 6 * kPfxParams);
  bool done[6][kPfxParams] = {};
  for (const PfxGraph& q : pfxg) {
    if (!q.lane || q.row != r) continue;
    int lane = LANE_PFX1 + q.lane - 1;
    out[PfxLaneSlot(lane)][PfxLaneParam(lane)] = Vary(*this, lane, r, s, rng) / 100.f;
    done[PfxLaneSlot(lane)][PfxLaneParam(lane)] = true;
  }
  // 9.90: Variance on a Pad FX graph with no values yet (all at 0) varies it too
  for (int lane = LANE_PFX1; lane < LANE_COUNT; lane++)
    if (variance[r][lane] && !done[PfxLaneSlot(lane)][PfxLaneParam(lane)])
      out[PfxLaneSlot(lane)][PfxLaneParam(lane)] = Vary(*this, lane, r, s, rng) / 100.f;
}

// 9.90: Variance draws once per step and pass of the pattern - the same in every audio block that looks at the step (a
// varied Shift or Repeats must not move a hit from one block into the next and play it twice or not at all)
// (10.30: salt - new at each transport start, so a replay from the top varies differently; the same all through one play)
static inline u32 StepSeed(long gi, int pad, u32 salt) {
  u32 h = (u32)gi * 2654435761u ^ (u32)(pad + 1) * 0x9E3779B9u ^ 0x5BD1E995u ^ salt;
  h ^= h >> 16;
  h *= 0x7FEB352Du;
  h ^= h >> 15;
  h *= 0x846CA68Bu;
  h ^= h >> 16;
  return h ? h : 0x1234567u;
}

// swing templates: offsets per step over 16 steps, in steps, at depth 100 %, measured from classic at 120 BPM
// (16th = 125 ms); depth scales them linearly
const float kSwingTpl[4][16] = {
    {0, .5f, 0, .5f, 0, .5f, 0, .5f, 0, .5f, 0, .5f, 0, .5f, 0, .5f},                                            // Default
    {0, .5104f, .0304f, .56f, .1f, .6504f, .2104f, .78f, .28f, .7104f, .1504f, .6f, .06f, .5304f, .0104f, .5f},  // Slightly Looser
    {0, .02f, .06f, .12f, .2f, .3f, .42f, .56f, .56f, .42f, .3f, .2f, .12f, .06f, .02f, 0},                     // Slower Faster
    {0, .3f, .6f, .3f, 0, .3f, .6f, .3f, 0, .3f, .6f, .3f, 0, .3f, .6f, .3f}};                                  // Triplet Feel
const char* const kSwingTplNames[kSwingTpls] = {"Default", "Slightly Looser", "Slower Faster", "Triplet Feel"};
void Sequencer::setTemplate(int k) {
  k = Clamp(k, 0, kSwingTpls - 1);
  swingTpl = k;
  for (int i = 0; i < 16; i++) swingT[i] = kSwingTpl[k][i];
  swingName[0] = 0;
}

static inline int PosMod(long a, int m) { long r = a % m; return (int)(r < 0 ? r + m : r); }

int Sequencer::collect(double beat0, int n, double spb, int offsetBase, SeqHit* out, int maxOut) {
  if (n <= 0 || spb <= 0) return 0;
  const Pattern& P = pats[Clamp(current, 0, kPatterns - 1)];
  int L = Clamp(P.length, 1, Pattern::kMaxSteps);
  double sb = stepBeats();
  double swAmt = Clamp(swingDepth, 0.f, 1.f) * sb;
  int gate = Max(1, (int)(sb * spb));
  int count = 0;
  if (!held || !power || !active) return 0;
  double rel0 = beat0 - origin;   // pattern time (Restart moves the origin)
  double end = rel0 + n / spb;
  bool solo = P.anySolo();
  // 9.24: every step since the origin (g); the pattern step is g mod the pattern length, and a track with its own
  // length (polymeter) plays its step g mod that length. Shift moves hits by up to a step, so look a little wider.
  long g0 = (long)floor(rel0 / sb) - 2, g1 = (long)ceil(end / sb) + 1;
  for (long gi = g0; gi <= g1; gi++) {
    if (exEnd > 0 && gi * sb >= exEnd - 1e-9) break;   // 10.74: an export - the next pass isn't in it
    int ps = PosMod(gi, L);
    double t = gi * sb + swingT[ps & 15] * swAmt;
    // pattern (re)start marker for "Round robin reset"
    double x0 = (t - rel0) * spb + 1e-4;
    if (ps == 0 && x0 >= 0 && x0 < n && count < maxOut) out[count++] = {offsetBase + (int)x0, -1, 0, 0, HitMods()};
    // 9.98 (as designed, checked live): Remix is an editing rule only (RemixClaim) - every hit already there plays
    for (int pad = 0; pad < Pattern::kRows && count < maxOut; pad++) {
      int s = P.trackLen[pad] ? PosMod(gi, P.tlen(pad)) : ps;
      int v = P.vel[pad][s];
      if (!v) continue;
      if (P.muted(pad) || (solo && !P.soloed(pad))) continue;
      // 9.90: every graph through Variance (Shift, Repeats, Reverse, Filter Type and Force Layer too - the design: "for
      // each graph lane"), drawn from the step's own seed
      u32 vr = StepSeed(gi, pad, playSalt);
      double tt = t + Vary(P, LANE_SHIFT, pad, s, vr) / 100.0 * sb;
      // 10.74: an export's first step moved before its start: the whole step (its ratchets too) starts at the export's start
      //   (10.75: in every block - its later ratchets fall in the next ones; the export's origin is 0)
      if (exStart && gi >= 0 && tt < 0) tt = 0;
      if (tt >= end || tt + sb < rel0) continue;
      int reps = Clamp(Vary(P, LANE_REPEAT, pad, s, vr), 1, 8);
      HitMods m;
      FillHitMods(P, pad, s, vr, m);
      m.fromStep = true;
      int vel = Clamp(Vary(P, LANE_VEL, pad, s, vr), 1, 127);
      int prob = Vary(P, LANE_PROB, pad, s, vr);
      // 9.24: a long event (Gated / Looping pads) holds for its own length
      int g = P.dur[pad][s] ? Max(1, (int)(P.dur[pad][s] / 16.0 * sb * spb)) : 0;
      // ratchets: 'reps' evenly spaced hits inside the step; the first one is the step itself
      for (int j = 0; j < reps && count < maxOut; j++) {
        double tk = tt + j * sb / reps;
        double xk = (tk - rel0) * spb + 1e-4;
        if (xk < 0 || xk >= n) continue;
        if (prob < 100) {   // each hit rolls its own dice
          rng ^= rng << 13;
          rng ^= rng >> 17;
          rng ^= rng << 5;
          if ((int)(rng % 100) >= prob) continue;
        }
        out[count] = {offsetBase + (int)xk, pad, vel, g ? g : Max(1, gate / reps), m};
        out[count].step = (short)s;
        out[count].pat = (signed char)Clamp(current, 0, kPatterns - 1);
        count++;
      }
    }
  }
  // hits sorted by time (shift can reorder them)
  for (int i = 1; i < count; i++)
    for (int j = i; j > 0 && out[j].offset < out[j - 1].offset; j--) Swap(out[j], out[j - 1]);
  return count;
}

double Sequencer::patternBeats(int pat) const {
  const Pattern& P = pats[Clamp(pat, 0, kPatterns - 1)];
  return Clamp(P.length, 1, Pattern::kMaxSteps) * StepBeats(P.res) / tmRatio();
}

void Sequencer::updatePlayhead(double beat) {
  const Pattern& P = pats[Clamp(current, 0, kPatterns - 1)];
  int L = Clamp(P.length, 1, Pattern::kMaxSteps);
  double sb = stepBeats();
  double patBeats = L * sb;
  double rel = beat - origin;
  double pos = rel - floor(rel / patBeats) * patBeats;
  playStep = held && power && active ? Clamp((int)(pos / sb), 0, L - 1) : -1;
  playAbs = playStep >= 0 ? floor(rel / sb + 1e-9) : -1;
  playPattern = current;
}
