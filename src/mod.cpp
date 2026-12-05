#include "mod.h"
#include "fx.h"

// 10.46 (measured: 50 LFOs recorded side by side): the list goes in groups of the same note - plain, triplet,
// dotted (1/2, 1/2 T, 1/2 D, 1/4 ...). Before, each group's third entry was the next smaller dotted note (1/4 D after 1/2 T),
// so every dotted rate ran twice as fast as designed.
const char* const kModRateNames[kModRates] = {"256 note", "256 T note", "256 D note", "128 note", "128 T note", "128 D note", "64 note", "64 T note", "64 D note", "32 note", "32 T note", "32 D note", "16 note", "16 T note", "16 D note", "8 note", "8 T note", "8 D note", "4 note", "4 T note", "4 D note", "2 note", "2 T note", "2 D note", "1 note", "1 T note", "1 D note", "1/2 note", "1/2 T note", "1/2 D note", "1/4 note", "1/4 T note", "1/4 D note", "1/8 note", "1/8 T note", "1/8 D note", "1/16 note", "1/16 T note", "1/16 D note", "1/32 note", "1/32 T note", "1/32 D note", "1/64 note", "1/64 T note", "1/64 D note", "1/128 note", "1/128 T note", "1/128 D note", "1/256 note", "1/256 T note"};
const double kModRateBeats[kModRates] = {1024.0, 682.6666666666666, 1536.0, 512.0, 341.3333333333333, 768.0, 256.0, 170.66666666666666, 384.0, 128.0, 85.33333333333333, 192.0, 64.0, 42.666666666666664, 96.0, 32.0, 21.333333333333332, 48.0, 16.0, 10.666666666666666, 24.0, 8.0, 5.333333333333333, 12.0, 4.0, 2.6666666666666665, 6.0, 2.0, 1.3333333333333333, 3.0, 1.0, 0.6666666666666666, 1.5, 0.5, 0.3333333333333333, 0.75, 0.25, 0.16666666666666666, 0.375, 0.125, 0.08333333333333333, 0.1875, 0.0625, 0.041666666666666664, 0.09375, 0.03125, 0.020833333333333332, 0.046875, 0.015625, 0.010416666666666666};
// (the list 9.64 - 10.45 saved its rates in: projects saved then keep their speed - ModRateFromV964)
static const double kModRateBeatsV964[kModRates] = {1024.0, 682.6666666666666, 768.0, 512.0, 341.3333333333333, 384.0, 256.0, 170.66666666666666, 192.0, 128.0, 85.33333333333333, 96.0, 64.0, 42.666666666666664, 48.0, 32.0, 21.333333333333332, 24.0, 16.0, 10.666666666666666, 12.0, 8.0, 5.333333333333333, 6.0, 4.0, 2.6666666666666665, 3.0, 2.0, 1.3333333333333333, 1.5, 1.0, 0.6666666666666666, 0.75, 0.5, 0.3333333333333333, 0.375, 0.25, 0.16666666666666666, 0.1875, 0.125, 0.08333333333333333, 0.09375, 0.0625, 0.041666666666666664, 0.046875, 0.03125, 0.020833333333333332, 0.0234375, 0.015625, 0.010416666666666666};
const int kModRateDef = 33;
int ModRateFromOld(float oldIdx) {
  double b = kFxNoteBeatsOld[Clamp((int)lroundf(oldIdx), 0, 15)];   // (the note list before 9.76)
  int best = kModRateDef;
  for (int i = 0; i < kModRates; i++) if (fabs(kModRateBeats[i] - b) < fabs(kModRateBeats[best] - b)) best = i;
  return best;
}
// 10.46 (measured: free LFOs at 0.3 / 0.5 / 0.655 / 0.8 of the knob ran at 0.61 / 7.8 / 30.1 / 81.9 Hz): the
// free rate is 250 Hz x travel^5 (its display's "0.24415 Hz" at a quarter of the knob). 9.64 - 10.45 used 39.1 Hz x travel^3.
double ModFreeHz(float v) {
  double n = Clamp(v, 0.f, (float)(kModRates - 1)) / (double)(kModRates - 1);
  return Max(0.00001, 250.0 * n * n * n * n * n);
}
// the free-rate travel (0 .. 49) for a frequency
float ModFreeTravel(double hz) { return (float)(pow(Clamp(hz, 0.00001, 250.0) / 250.0, 0.2) * (kModRates - 1)); }
// a rate saved by 9.64 - 10.45 (their list and free law) -> today's, at the same speed
float ModRateFromV964(float v, bool sync) {
  if (!sync) { double n = Clamp(v, 0.f, (float)(kModRates - 1)) / (double)(kModRates - 1); return ModFreeTravel(Max(0.00001, 39.1 * n * n * n)); }
  double b = kModRateBeatsV964[Clamp((int)lroundf(v), 0, kModRates - 1)];
  int best = 0;
  for (int i = 0; i < kModRates; i++) if (fabs(kModRateBeats[i] - b) < fabs(kModRateBeats[best] - b)) best = i;
  return (float)best;
}

const char* const kModSrcNames[MS_COUNT] = {
    "Src", "A-En", "F-En", "Vel", "Rnd", "S 1", "S 2", "S 3", "S 4", "S 5", "S 6", "S 7", "S 8", "S 9", "S 10", "S 11", "S 12",
    "S 13", "S 14", "S 15", "S 16", "M 1", "M 2", "M 3", "M 4", "Mod", "Pch", "Pres", "Tpt"};

// ranges in the knob's units: dB, pan (-1..1), semitones, octaves, cents, cutoff (0..1), 0..1, seconds ...
const ModDestInfo kModDests[MD_COUNT] = {
    {"Gain", 72, true},           {"Pan", 2, true},           {"Tune", 48, true},          {"Octave", 8, true},
    {"Fine", 200, true},          {"Cutoff", 1, true},        {"Res", 1, true},            {"Drive", 1, true},
    {"Pre delay", 1, false},      {"Start Offset", 1, false}, {"End Offset", 1, false},    {"Loop Start", 1, false},
    {"Loop End", 1, false},       {"X-Fade", 1, false},       {"Amount", 8, false},        {"Amp Env Attack", 10, false},
    {"Amp Env Decay", 10, false}, {"Amp Env Hold", 60, false}, {"Amp Env Sustain", 1, false}, {"Amp Env Release", 15, false},
    {"X Fade Loop Curve", 2, false}, {"Amp Env Attack Curve", 2, false}, {"Amp Env Decay Curve", 2, false}, {"Amp Env Release Curve", 2, false},
    {"Free Env Attack", 10, false}, {"Free Env Decay", 10, false}, {"Free Env Hold", 60, false}, {"Free Env Sustain", 1, false},
    {"Free Env Release", 15, false}, {"Free Env Attack Curve", 2, false}, {"Free Env Decay Curve", 2, false}, {"Free Env Release Curve", 2, false}};

const char* const kModTypeNames[MT_COUNT] = {"", "LFO", "Morphing LFO", "Sample And Hold", "AD Envelope", "Mini Sequencer", "Maths", "Constant", "Bouncing Ball"};
const char* const kModTypeTitle[MT_COUNT] = {"", "LFO", "MORPHING LFO", "SAMPLE AND HOLD", "AD ENVELOPE", "MINI SEQUENCER", "MATHS", "CONSTANT", "BOUNCING BALL"};
const char* const kModTypeTip[MT_COUNT] = {"", "LFO", "MorphingLFO", "SampleAndHold", "ADEnvelope", "MiniSequencer", "Maths", "Constant", "BouncingBall"};
const char* const kModTypeShort[MT_COUNT] = {"", "LFO", "MLFO", "S&H", "AD Env", "Seq", "Maths", "Constant", "Bounce"};
const char* const kLfoWaves[9] = {"Sin", "Cos", "Triangle", "Saw Up", "Saw Down", "Square", "Arc Sin", "Arc Cos", "Noise"};
const char* const kMathsOpNames[kMathsOps] = {
    "Sum", "Subtract", "Multiply", "Scale", "Divide", "Sum Div2", "A Div2 Plus B", "A Div4 Plus B Div2", "A Plus2 B Div3",
    "Minus A Mult B", "A Multi10 Pow B", "Abs A Plus B", "Abs A Minus B", "Minimum", "Maximum", "Quantize", "B Div One Minus A",
    "A Plus B Power2", "Sin A Plus B", "Sin A Minus B", "Sin A Multiply B", "Sin A Divide B", "Cos A Plus B", "Cos A Minus B",
    "Cos A Multiply B", "Cos A Divide B", "A And B", "A Or B", "AX Or B", "Flip Flop", "Invert", "Sample A On B", "Sample A On Not B",
    "Track A While B", "Track A While Not B"};

// the classic defaults, read from its tooltips (new slots): rates 1/8 note, phase 000 deg, slew 000 %, gain 100 %,
// AD 0.28 s / 2.75 s, Mini Sequencer 16 steps, Constant 050 %, Bouncing Ball gravity 050 %
static const int kModRateDefC = 33;
static const ModTypeInfo kTypes[MT_COUNT] = {
    {0, {}, nullptr},
    {4, {{"Freq", "Rate", 0, kModRates - 1, (float)kModRateDefC, 1}, {"Phase", "Phase", 0, 360, 0, 2}, {"Gain", "Gain", 0, 1, 1, 0}, {"Wave", "Waveform", 0, 8, 0, 3}},
     "Sin|Cos|Triangle|Saw Up|Saw Down|Square|Arc Sin|Arc Cos|Noise"},
    {5, {{"Freq", "Rate", 0, kModRates - 1, (float)kModRateDefC, 1}, {"Phase", "Phase", 0, 360, 0, 2}, {"Shape", "Shape", 0, 1, 0.5f, 0}, {"Swing", "Swing", 0, 1, 0.5f, 0},
         {"Gain", "Gain", 0, 1, 1, 0}},
     nullptr},
    {4, {{"Freq", "Rate", 0, kModRates - 1, (float)kModRateDefC, 1}, {"Phase", "Phase", 0, 360, 0, 2}, {"Slew", "Slew", 0, 1, 0, 0}, {"Gain", "Gain", 0, 1, 1, 0}}, nullptr},
    // 9.29: the curves run 0 % inverse exponential, 50 % linear, 100 % exponential
    {5, {{"Attack", "Attack", 0, 10, 0.28f, 4}, {"A Curve", "AttackCurve", 0, 1, 0.5f, 0}, {"Decay", "Decay", 0, 10, 2.75f, 4},
         {"D Curve", "DecayCurve", 0, 1, 0.5f, 0}, {"Gain", "Gain", 0, 1, 1, 0}},
     nullptr},
    {4, {{"Steps", "Steps", 1, 16, 16, 6}, {"Rate", "Rate", 0, kModRates - 1, (float)kModRateDefC, 7}, {"Slew", "Slew", 0, 1, 0, 0}, {"Gain", "Gain", 0, 1, 1, 0}}, nullptr},
    {4, {{"Op", "Operation", 0, kMathsOps - 1, 0, 3}, {"A", "Source A", 0, kMathsSrcs - 1, 0, 3}, {"B", "Source B", 0, kMathsSrcs - 1, 0, 3},
         {"Gain", "Gain", 0, 1, 1, 0}},
     nullptr},
    {2, {{"Constant", "Constant", 0, 1, 0.5f, 0}, {"Gain", "Gain", 0, 1, 1, 0}}, nullptr},
    {3, {{"Gravity", "Gravity", 0, 1, 0.5f, 0}, {"Speed", "Speed", 0, 1, 0.5f, 0}, {"Gain", "Gain", 0, 1, 1, 0}}, nullptr},
};
const ModTypeInfo& ModType(int t) { return kTypes[(t > 0 && t < MT_COUNT) ? t : 0]; }

void ModSlot::setDefaults() {
  const ModTypeInfo& ti = ModType(type);
  for (int i = 0; i < kModSlotParams; i++) p[i] = i < ti.n ? ti.p[i].def : 0;
  if (type == MT_SEQ)
    for (int k = 0; k < kSeqSteps; k++) p[kSeqStep0 + k] = k / 16.f;   // the classic new sequencer: a ramp (step 15 = 87 %)
  sync = 1;
  retrig = 0;
  // 9.29: what resets it by default: the transport start (the editor adds the current engine's pads for the AD Envelope)
  rsTransport = 1;
  rsPat = 0;
  rsPads = 0;
  ph = origin = 0;
  out = held = env = vel = prevA = prevB = 0;
  step = drunk = adv = 0;
  released = false;
  for (int i = 0; i < kModSlotParams; i++) xm[i] = 0;
}
bool ModSlot::sameSettings(const ModSlot& o) const {
  if (type != o.type || sync != o.sync || rsTransport != o.rsTransport || rsPat != o.rsPat || rsEngine != o.rsEngine || rsPads != o.rsPads) return false;
  for (int i = 0; i < kModSlotParams; i++) if (p[i] != o.p[i]) return false;
  return true;
}
float ModParam(const ModSlot& m, int i) {
  const ModTypeInfo& ti = ModType(m.type);
  if (i >= ti.n || m.xm[i] == 0 || ti.p[i].kind == 3) return m.p[i];
  const ModParamDef& d = ti.p[i];
  return Clamp(m.p[i] + m.xm[i] * (d.mx - d.mn), Min(d.mn, d.mx), Max(d.mn, d.mx));
}

static double RateHz(const ModSlot& s, float v, double tempo) {
  if (s.sync) {
    double beats = kModRateBeats[Clamp((int)lroundf(v), 0, kModRates - 1)];
    return tempo / 60.0 / beats;
  }
  return ModFreeHz(v);   // free: 0.00001 .. 250 Hz along the knob, continuous (10.46)
}
static float Rand(u32& r) { r ^= r << 13; r ^= r >> 17; r ^= r << 5; return (r % 20001) / 10000.f - 1.f; }
static const double kTau = 6.283185307179586;
// 10.58: the LFO's Noise wave, measured (its pitch moved by Noise, a 1 kHz tone, every cycle read; and
//   its volume, sample by sample): a new value every 32 samples whatever the rate (the voices glide to it, as to every
//   modulation), each just under +1 - 1 minus an exponential spread averaging 0.062 (read through pitch, which takes the
//   unipolar (value + 1) / 2: mean 0.969, 99 % above 0.88, as designed to the measurement).
//   It was a new value once a cycle anywhere in -1 .. +1 (a slow random step - not the design's)
static const int kNoiseBlock = 32;
static float NoiseValue(u32& r) {
  r ^= r << 13; r ^= r >> 17; r ^= r << 5;
  double u = (r % 1000000) / 1000000.0;   // 0 .. 0.999999
  return (float)(1.0 + 0.062 * log(1.0 - u));
}

static float Wave(int w, double ph, u32& rng, float& held, bool wrapped) {
  double x = ph - floor(ph);
  switch (w) {
    case 0: return (float)sin(kTau * x);
    case 1: return (float)cos(kTau * x);
    case 2: return (float)(x < 0.25 ? 4 * x : (x < 0.75 ? 2 - 4 * x : 4 * x - 4));
    case 3: return (float)(2 * x - 1);
    case 4: return (float)(1 - 2 * x);
    case 5: return x < 0.5 ? 1.f : -1.f;
    case 6: { double t = x < 0.25 ? 4 * x : (x < 0.75 ? 2 - 4 * x : 4 * x - 4); return (float)(asin(t) * 2 / 3.14159265358979); }   // arcsine of a triangle
    case 7: { double t = x < 0.5 ? 1 - 4 * x : 4 * x - 3; return (float)(asin(t) * 2 / 3.14159265358979); }                          // (cosine phase)
    default:
      if (wrapped) held = Rand(rng);
      return held;
  }
}
// Morphing LFO: Shape morphs Saw (0) -> Square (25 %) -> Sine (50 %) -> Triangle (75 %) -> Arcsine (100 %);
// x is the phase over a PAIR of cycles (0..2): Swing away from 50 % makes the two cycles different lengths (same total)
float ModMorph(double x, float shape, float swing) {
  x = fmod(x, 2.0);
  if (x < 0) x += 2;
  double first = 2 * (0.5 + (Clamp(swing, 0.f, 1.f) - 0.5) * 0.8);   // the first cycle's length: 0.2 .. 1.8
  double u = x < first ? x / first : (x - first) / (2 - first);
  float saw = (float)(2 * u - 1);
  float sq = u < 0.5 ? 1.f : -1.f;
  float sn = (float)sin(kTau * u);
  double tr = u < 0.25 ? 4 * u : (u < 0.75 ? 2 - 4 * u : 4 * u - 4);
  float tri = (float)tr;
  float arc = (float)(asin(tr) * 2 / 3.14159265358979);
  float s = Clamp(shape, 0.f, 1.f) * 4;
  int a = Min(3, (int)s);
  float f = s - a;
  float va = a == 0 ? saw : a == 1 ? sq : a == 2 ? sn : tri;
  float vb = a == 0 ? sq : a == 1 ? sn : a == 2 ? tri : arc;
  return va * (1 - f) + vb * f;
}
float ModWave(int w, double ph) {
  u32 r = 1;
  float h = 0;
  return Wave(w, ph, r, h, false);
}
static float Curve(float x, float c) { return c == 0 ? x : powf(Clamp(x, 0.f, 1.f), exp2f(-2.f * c)); }
// 9.29: an AD curve knob (0 inverse exponential, 0.5 linear, 1 exponential) as Curve's bend
static float AdBend(float k) { return 2.f * (0.5f - Clamp(k, 0.f, 1.f)); }

// 9.29: the Trigger options
void ModBank::hit(int engine, int pad, float vel, float rnd) {
  hitVel = vel;
  hitRnd = rnd;
  for (int i = 0; i < kSlots; i++) {
    ModSlot& m = s[i];
    if (m.type == MT_NONE || m.rsEngine != engine || pad < 0 || pad > 63 || !(m.rsPads >> pad & 1)) continue;
    if (m.type == MT_SEQ && m.p[kSeqTR] > 0.5f) m.adv++;   // TR: a step per hit
    else m.trig = true;
  }
}
void ModBank::resetTransport() { for (int i = 0; i < kSlots; i++) if (s[i].type != MT_NONE && s[i].rsTransport) s[i].trig = true; }
void ModBank::resetPattern(int engine) {
  for (int i = 0; i < kSlots; i++) if (s[i].type != MT_NONE && (s[i].rsPat >> engine & 1)) s[i].trig = true;
}

static float MathsSrc(const ModBank& b, int src, int self) {
  if (src == 0) return b.hitVel;
  if (src == 1) return b.hitRnd;
  if (src >= 2 && src < 18) return src - 2 == self ? 0.f : b.s[src - 2].out;
  if (src >= 18 && src < kMathsSrcs) return b.extra[src - 18];
  return 0;
}

void ModBank::run(int n, double sr, double tempo, double beat) {
  double dt = n / sr;
  beatNow = beat;
  for (int i = 0; i < kSlots; i++) {
    ModSlot& m = s[i];
    bool trig = m.trig;
    int adv = m.adv;
    m.trig = false;
    m.adv = 0;
    if (trig) m.origin = beat >= 0 ? beat : 0;
    float P[6];
    for (int k = 0; k < 6; k++) P[k] = ModParam(m, k);   // the knobs, with TransMod on them
    switch (m.type) {
      case MT_LFO:
      case MT_MLFO:
      case MT_SH: {
        double hz = RateHz(m, P[0], tempo);
        double old = m.ph;
        if (trig) m.ph = old = 0;
        if (m.sync && beat >= 0) m.ph = (beat - m.origin) * hz * 60.0 / Max(1.0, tempo);   // locked to the song position (from the last reset)
        else if (!m.sync) m.ph += hz * dt;
        // (10.7: synced, with the transport stopped it waits where it is - as designed - instead of running on its own;
        //  the mini sequencer already did since 9.49)
        double ofs = P[1] / 360.0;   // Phase
        bool wrapped = floor(m.ph + ofs) != floor(old + ofs) || trig;   // (S&H: sampled where Phase falls in the clock's cycle)
        double x = m.ph + ofs;
        if (m.type == MT_LFO) {
          float w;
          if ((int)m.p[3] == 8) {   // 10.58: Noise, as designed (measured: see NoiseValue)
            m.nzCount += n;
            if (trig || m.nzCount >= kNoiseBlock) { m.nzCount = trig ? 0 : m.nzCount % kNoiseBlock; m.held = NoiseValue(m.rng); }
            w = m.held;
          } else w = Wave((int)m.p[3], x, m.rng, m.held, wrapped);
          m.out = w * P[2];
          m.uni = P[2] * (w + 1.f) * 0.5f;
        }
        else if (m.type == MT_MLFO) { float w = ModMorph(fmod(m.ph, 2.0) + ofs, P[2], P[3]); m.out = w * P[4]; m.uni = P[4] * (w + 1.f) * 0.5f; }
        else {
          if (wrapped) m.held = Rand(m.rng);
          float k = P[2] <= 0 ? 1.f : (float)Min(1.0, dt / (0.001 + P[2] * P[2] * 0.5));
          m.env += (m.held - m.env) * k;
          m.out = m.env * P[3];
          m.uni = P[3] * (m.env + 1.f) * 0.5f;
        }
        break;
      }
      case MT_ADENV: {
        if (trig) { m.ph = 0; m.released = true; }
        if (!m.released) { m.out = 0; break; }   // not reset yet
        double a = Max(0.0005, (double)P[0]), d = Max(0.0005, (double)P[2]);
        m.ph += dt;
        double t = m.ph;
        float v;
        if (t < a) v = Curve((float)(t / a), AdBend(P[1]));
        else if (t < a + d) v = Curve(1 - (float)((t - a) / d), AdBend(P[3]));
        else v = 0;
        m.out = v * P[4];
        break;
      }
      case MT_SEQ: {
        double hz = RateHz(m, P[1], tempo);
        int steps = Clamp((int)lroundf(P[0]), 1, kSeqSteps);
        double old = m.ph;
        if (m.p[kSeqTR] > 0.5f) {   // TR: one step per Reset on Pad hit (time doesn't move it); other resets go back to step 1
          if (trig) m.ph = old = 0;
          m.ph = floor(m.ph) + adv;
        } else {
          if (trig) m.ph = old = 0;
          if (m.sync && beat >= 0) m.ph = (beat - m.origin) * hz * 60.0 / Max(1.0, tempo);
          else if (beat >= 0) m.ph += hz * dt;   // 9.49: the transport stopped: it waits on its step
        }
        m.seqLive = beat >= 0 || m.p[kSeqTR] > 0.5f;
        long cur = (long)floor(m.ph);
        if (trig) m.drunk = 0;
        if (m.p[4] > 0.5f) {   // Drunk: a random walk, one step either way each time
          if (cur != (long)floor(old)) m.drunk = (m.drunk + (Rand(m.rng) < 0 ? steps - 1 : 1)) % steps;
          m.step = m.drunk % steps;
        } else {
          int k = (int)(((cur % steps) + steps) % steps);
          m.step = m.p[5] > 0.5f ? steps - 1 - k : k;
        }
        float target = Clamp(m.p[kSeqStep0 + m.step], 0.f, 1.f);
        float k = P[2] <= 0 ? 1.f : (float)Min(1.0, dt / (0.001 + P[2] * P[2] * 0.5));
        m.env += (target - m.env) * k;
        m.out = m.env * P[3];
        break;
      }
      case MT_MATHS: {
        float a = MathsSrc(*this, (int)m.p[1], i), b = MathsSrc(*this, (int)m.p[2], i), r = 0;
        bool A = a > 0.5f, B = b > 0.5f, pB = m.prevB > 0.5f, pA = m.prevA > 0.5f;
        const float pi = 3.14159265f;
        switch ((int)m.p[0]) {
          case 0: r = a + b; break;
          case 1: r = a - b; break;
          case 2: r = a * b; break;
          case 3: r = a * (b + 1) * 0.5f; break;
          case 4: r = fabsf(b) < 1e-3f ? 0 : a / b; break;
          case 5: r = (a + b) * 0.5f; break;
          case 6: r = a * 0.5f + b; break;
          case 7: r = a * 0.25f + b * 0.5f; break;
          case 8: r = (a + 2 * b) / 3; break;
          case 9: r = -a * b; break;
          case 10: r = a * powf(10.f, Clamp(b, -1.f, 1.f)) * 0.1f; break;
          case 11: r = fabsf(a + b); break;
          case 12: r = fabsf(a - b); break;
          case 13: r = Min(a, b); break;
          case 14: r = Max(a, b); break;
          case 15: { float q = 1 + floorf(Clamp(fabsf(b), 0.f, 1.f) * 15); r = roundf(a * q) / q; break; }
          case 16: r = fabsf(1 - a) < 1e-3f ? 1 : b / (1 - a); break;
          case 17: r = (a + b) * (a + b); break;
          case 18: r = sinf(pi * (a + b)); break;
          case 19: r = sinf(pi * (a - b)); break;
          case 20: r = sinf(pi * a * b); break;
          case 21: r = fabsf(b) < 1e-3f ? 0 : sinf(pi * a / b); break;
          case 22: r = cosf(pi * (a + b)); break;
          case 23: r = cosf(pi * (a - b)); break;
          case 24: r = cosf(pi * a * b); break;
          case 25: r = fabsf(b) < 1e-3f ? 1 : cosf(pi * a / b); break;
          case 26: r = (A && B) ? 1.f : 0.f; break;
          case 27: r = (A || B) ? 1.f : 0.f; break;
          case 28: r = (A != B) ? 1.f : 0.f; break;
          case 29: if (A && !pA) m.held = m.held > 0.5f ? 0.f : 1.f; r = m.held; break;   // Flip Flop: toggles on each rise of A
          case 30: r = 1 - a; break;
          case 31: if (B && !pB) m.held = a; r = m.held; break;
          case 32: if (!B && pB) m.held = a; r = m.held; break;
          case 33: if (B) m.held = a; r = m.held; break;
          default: if (!B) m.held = a; r = m.held; break;
        }
        m.prevA = a;
        m.prevB = b;
        m.out = Clamp(r, -1.f, 1.f) * P[3];
        m.uni = P[3] * (Clamp(r, -1.f, 1.f) + 1.f) * 0.5f;
        break;
      }
      case MT_CONST: m.out = P[0] * P[1]; break;
      case MT_BALL: {
        // 9.64 (measured): from height 1 at a reset it falls in a straight line to 0 over one period
        // (2.7 s at the default Gravity and Speed), then jumps back to 74 % of the last height and falls again, the same
        // period each time, until it comes to rest
        double T = 2.7 / pow(16.0, P[1] - 0.5) * sqrt(0.5 / Max(0.02, (double)P[0]));
        if (trig) { m.held = 1; m.ph = 0; }
        if (m.held > 0.001f) {
          m.ph += dt / T;
          while (m.ph >= 1) { m.ph -= 1; m.held *= 0.74f; }
          if (m.held <= 0.001f) m.held = 0;
        }
        m.env = m.held * (float)(1.0 - m.ph);
        m.out = Clamp(m.env, 0.f, 1.f) * P[2];
        break;
      }
      default: m.out = 0;
    }
    if (m.type != MT_LFO && m.type != MT_MLFO && m.type != MT_SH && m.type != MT_MATHS) m.uni = m.out;
  }
}

void FormatModParam(const ModParamDef& d, int sync, float v, char* o) {
  switch (d.kind) {
    case 0: sprintf(o, "%03d %%", (int)lroundf(v * 100)); break;   // 9.64 (as designed): "050 %", "100 %"
    case 1:
    case 7:
      if (sync) {
        strcpy(o, kModRateNames[Clamp((int)lroundf(v), 0, kModRates - 1)]);
        if (d.kind == 7) { char* sp = strstr(o, " note"); if (sp) *sp = 0; }   // the Mini Sequencer shows "1/8", "1/16 D"
      } else { double hz = ModFreeHz(v); sprintf(o, hz < 1 ? "%.5f Hz" : "%.2f Hz", hz); }   // ("0.24415 Hz", "4.12 Hz")
      break;
    case 2: sprintf(o, "%03d \xc2\xb0", (int)lroundf(v)); break;   // ("000 \xc2\xb0")
    case 4: sprintf(o, "%.2f secs", v); break;
    case 5: sprintf(o, "%+d%%", (int)lroundf(v * 100)); break;
    case 6: sprintf(o, "%d", (int)lroundf(v)); break;
    default: sprintf(o, "%+.2f", v);
  }
}

// the Mini Sequencer's gear menu: fill the first n steps with a shape
void SeqShape(float* v, int n, int shape, u32* rng) {
  n = Clamp(n, 1, kSeqSteps);
  const float pi = 3.14159265f;
  for (int i = 0; i < n; i++) {
    float x = n > 1 ? (float)i / (n - 1) : 0.f, t = (float)i / n, r = 0;
    switch (shape) {
      case 0: r = x; break;                                       // RampUp
      case 1: r = 1 - x; break;                                   // RampDown
      case 2: r = 0.5f + 0.5f * sinf(2 * pi * t); break;          // Sine
      case 3: r = 0.5f + 0.5f * cosf(2 * pi * t); break;          // Cosine
      case 4: r = 1 - fabsf(2 * t - 1); break;                    // Triangle
      case 5: r = i < n / 2 ? 0.f : 1.f; break;                   // SquareUp
      case 6: r = i < n / 2 ? 1.f : 0.f; break;                   // SquareDown
      case 7: r = (i & 1) ? 0.f : 1.f; break;                     // Alternate
      case 8: r = (i & 1) ? 1.f : 0.f; break;                     // EvenOn (steps 2, 4, 6 ...)
      case 9: r = (i & 1) ? 0.f : 1.f; break;                     // EvenOff
      case 10: r = logf(1 + 9 * x) / logf(10.f); break;           // LogCurve
      case 11: r = (powf(10.f, x) - 1) / 9; break;                // ExpCurve
      case 12: r = x * x; break;                                  // Pow2
      case 13: r = x * x * x; break;                              // Pow3
      default: *rng = *rng * 1664525u + 1013904223u; r = (*rng >> 8) / 16777216.f; break;   // Randomise
    }
    v[i] = Clamp(r, 0.f, 1.f);
  }
}

const char* XParName(int par, char* buf) {
  static const char* ch[XP_FX0] = {"Level", "Pan", "Pitch", "Send 1", "Send 2", "Send 3", "Send 4", "FX Mix"};
  if (par >= 0 && par < XP_FX0) { strcpy(buf, ch[par]); return buf; }
  int k = (par - XP_FX0) / kXFxPars, i = (par - XP_FX0) % kXFxPars;
  static const char* io[3] = {"Input", "Mix", "Output"};
  if (i >= 12) sprintf(buf, "FX %d %s", k + 1, io[Clamp(i - 12, 0, 2)]);
  else sprintf(buf, "FX %d knob %d", k + 1, i + 1);
  return buf;
}
