// Heist - effect devices (own DSP)
#include "fxdsp.h"

// 9.76: the design's 22 note values (1/64 to 2 notes, with triplets and dotted values), in its order
const char* const kFxNoteNames[kFxNotes] = {"1/64 note", "1/32t note", "1/64d note", "1/32 note", "1/16t note", "1/32d note", "1/16 note",
                                           "1/8t note", "1/16d note", "1/8 note", "1/4t note", "1/8d note", "1/4 note", "1/2t note",
                                           "1/4d note", "1/2 note", "1t note", "1/2d note", "1 note", "2t note", "1d note", "2 note"};
const double kFxNoteBeats[kFxNotes] = {1.0 / 16, 1.0 / 12, 3.0 / 32, 1.0 / 8, 1.0 / 6, 3.0 / 16, 1.0 / 4, 1.0 / 3, 3.0 / 8, 1.0 / 2, 2.0 / 3,
                                       3.0 / 4, 1, 4.0 / 3, 3.0 / 2, 2, 8.0 / 3, 3, 4, 16.0 / 3, 6, 8};
// (the 16 values before 9.76: projects saved then are moved to the same note)
const double kFxNoteBeatsOld[16] = {1.0 / 16, 1.0 / 12, 1.0 / 8, 1.0 / 6, 1.0 / 4, 1.0 / 3, 3.0 / 8, 1.0 / 2,
                                    2.0 / 3, 3.0 / 4, 1, 4.0 / 3, 3.0 / 2, 2, 4, 8};
// the Audio Freezer's Loop Length (9.76: the design's 16 note lengths, in beats)
const double kFreezeBeats[16] = {1.0 / 24, 1.0 / 16, 1.0 / 12, 1.0 / 8, 1.0 / 6, 1.0 / 4, 1.0 / 3, 1.0 / 2, 2.0 / 3, 1, 2, 4, 8, 12, 16, 32};
static float FreezeLenFromOld(float v) {   // (it was 1 - 16 beats: the nearest length now)
  double b = Clamp((int)lroundf(v), 0, 15) + 1;
  int best = 0;
  for (int i = 1; i < 16; i++) if (fabs(log(kFreezeBeats[i] / b)) < fabs(log(kFreezeBeats[best] / b)) - 1e-9) best = i;
  return (float)best;
}
int FxNoteFromOld(float oldIdx) {
  double b = kFxNoteBeatsOld[Clamp((int)lroundf(oldIdx), 0, 15)];
  for (int i = 0; i < kFxNotes; i++) if (fabs(kFxNoteBeats[i] - b) < 1e-9) return i;
  return 6;
}

const char* const kFxCatNames[kFxCats] = {"Distortion", "Dynamics", "EQ", "Filters", "FX", "Reverbs"};   // (9.50: "Reverbs", as designed)
const FxMenuEntry kFxMenuList[kFxMenu] = {   // in the design's order (chapter 7)
    {"Distortion", 0, FX_DISTORTION}, {"Shaped Distortion", 0, FX_SHAPEDIST}, {"Driver", 0, FX_DRIVER}, {"Maul", 0, FX_MAUL},
    {"Bit Crusher", 0, FX_BITCRUSH}, {"Ring Mod", 0, FX_RINGMOD}, {"Dirty DAC", 0, FX_DIRTYDAC}, {"Analog Ring Mod", 0, FX_ANALOGRM},
    {"Gain", 1, FX_GAIN}, {"Stereo Width", 1, FX_WIDTH}, {"Channel Compressor", 1, FX_CHCOMP}, {"Bus Compressor", 1, FX_BUSCOMP},
    {"VCA Compressor", 1, FX_VCACOMP}, {"Noise Gate", 1, FX_GATE}, {"Envelope Shaper", 1, FX_ENVSHAPER}, {"Drum Dynamics", 1, FX_DRUMDYN},
    {"Limiter", 1, FX_LIMITER},
    {"Parametric EQ", 2, FX_PEQ}, {"DJ EQ", 2, FX_DJEQ}, {"Vari-EQ", 2, FX_VARIEQ}, {"Hi-Lo Balance", 2, FX_HILO}, {"Enhancer", 2, FX_ENHANCER},
    {"Filter", 3, FX_FILTER}, {"Modulated Filter", 3, FX_MODFILTER}, {"Comb Filter", 3, FX_COMB}, {"Three Oh! Three Filter", 3, FX_F303},
    {"Hoover Filter", 3, FX_FHOOVER}, {"Grandad Filter", 3, FX_FGRANDAD}, {"Little Fatty Filter", 3, FX_FFATTY},
    {"Child Genius Filter", 3, FX_FGENIUS}, {"Japan Filter", 3, FX_FJAPAN}, {"Morph Filter", 3, FX_FMORPH},
    {"Delay", 4, FX_DELAY}, {"Flanger", 4, FX_FLANGER}, {"Chorus", 4, FX_CHORUS}, {"Phaser", 4, FX_PHASER},
    {"Frequency Shifter", 4, FX_FREQSHIFT}, {"Amber Chorus", 4, FX_AMBER}, {"PhaseMod Array", 4, FX_PHASEMOD},
    {"Audio Freezer", 4, FX_FREEZER}, {"Bloom", 4, FX_BLOOM},
    {"Hall Reverb", 5, FX_HALL}, {"Plate Reverb", 5, FX_PLATE}, {"Room Reverb", 5, FX_ROOM}, {"Inverse Reverb", 5, FX_INVERSE},
    {"Tin Can Verb", 5, FX_TINCAN}, {"Reverb", 5, FX_REVERB},
};

// 9.31: the Input control is "for certain devices such as delays and reverbs" (it keeps their tails)
// 9.50: the design shows Input on every device now (its default, 100 %, changes nothing)
bool FxHasInput(int type) { return type != FX_NONE; }

// ---------------------------------------------------------------- device definitions
// the vintage filters' responses: N = the resonant low-pass core poles, L / H = extra low / high-pass poles, A = all-pass poles,
// P = band-pass pairs (the digit = the order); SEP = the extra poles sit an octave away from the core (not inside its loop)
// 9.75: the design's mode lists (L / H / N = low / high pass / core poles, B / P = band pass, A = all pass; the digit = the order)
static constexpr const char* kModesA = "L1|L2|L3|L4|B2|B4|H1|H2|H3|H4|H2+L1|H3+L1|N2|N2+L1|N2+L2|H1+N2|H1+N2+L1|A3|A3+L1|N2+L1 SEP|N2+L2 SEP|H1+N2 SEP|H1+N2+L1 SEP|P2";
static constexpr const char* kModes303 = "L1|L2|L3|L4|B2|B4|H1|H2|H3|H4|H2+L1|H3+L1|N2|N2+L1|N2+L2|H1+N2|H1+N2+L1|A3|A3+L1|N2+L1 SEP|N2+L2 SEP|N2+H1 SEP|N2+H1+L1 SEP|P2";
static constexpr const char* kModesB = "L2|L4|B2|B4|H2|H4|P2|N+P2|N2+P2 T|N2+L2 T|N2+H1+L1 T|P2+N2 T|H2+N2 T|H1+L1+N2 T|N2+P2+N2 T|N2|N4|N2+L2|H2+N2|H1+N2+L1|N2+N2A T|N2+N2B T";
static constexpr const char* kModesG = "L2|L4|B2|B4|H2|H4|P2|NP2|N2+P2 T|N2+L2 T|N2+H1+L1 T|P2+N2 T|H2+N2 T|H1+L1+N2 T|N2+P2+N2 T|N2|N4|N2+L2|H2+N2|H1+N2+L1|N2+N2A T|N2+N2B T";
static constexpr const char* kModesFatty = "Low Pass|High Pass|Band Pass|Notch";
// the lists before 9.75 (a project saved with them gets the same name in the new list, else the device's first mode)
static const char* const kOldModes[6] = {
    "N2+L2|N2+L2 T|N+P2|N2+P2 T|P2+N2 T|N2+H1+L1 T|H2+N2 T|H1+L1+N2 T|N2+P2+N2 T|H2+N2|H1+N2+L1|N2+N2A T|N2+N2B T",
    "N2+L2|N2+L1|A+L1|H2+L1|H3+L1|H1+N2|H1+N2+L1|A3+L1|N2+L1 SEP|N2+L2 SEP|H1+N2 SEP|H1+N2+L1 SEP",
    "N2+L2|N2+L1|H2+L1|H3+L1|H1+N2|H1+N2+L1|A3+L1|N2+L1 SEP|N2+L2 SEP|H1+N2 SEP|H1+N2+L1 SEP",
    "N2+L2 T|N2+P2 T|N2+H1+L1 T|P2+N2 T|H2+N2 T|H1+L1+N2 T|N2+L2|H2+N2|H1+N2+L1",
    "N2+L2|N2+L1|H1+N2|H1+N2+L1|H2+L1|N2+L1 SEP|N2+L2 SEP",
    "N2|N2+L1|H1+N2|H1+N2+L1|H2+N2|N2+L1 SEP|H1+N2 SEP|H1+N2+L1 SEP"};
static bool ItemAt(const char* list, int k, char* out, int cap) {
  const char* q = list;
  for (int i = 0; i < k && q && *q; i++) { const char* bar = strchr(q, '|'); q = bar ? bar + 1 : q + strlen(q); }
  if (!q || !*q) return false;
  int n = 0;
  while (q[n] && q[n] != '|' && n < cap - 1) { out[n] = q[n]; n++; }
  out[n] = 0;
  return true;
}
static void FxUpgradeUnits(FxSlot& s);
void FxUpgradeModes(FxSlot& s, int ver) {
  if (ver >= 9976) return;
  if (ver < 9975 && s.type >= FX_F303 && s.type <= FX_FJAPAN) {   // 9.75: the vintage filters' mode lists
    const FxParamDef& d = FxInfo(s.type).p[0];
    char old[32], cur[32];
    int found = (int)d.def;
    if (ItemAt(kOldModes[s.type - FX_F303], (int)lroundf(s.p[0]), old, sizeof old))
      for (int k = 0; k <= (int)d.mx; k++)
        if (ItemAt(d.items, k, cur, sizeof cur) && !strcmp(cur, old)) { found = k; break; }
    s.p[0] = (float)found;
  }
  FxUpgradeUnits(s);   // 9.76: the knobs in the design's units and ranges
}
// 9.76: a knob's value as saved before 9.76 (in its old units) -> today's (the design's units)
static float StFromHz(float hz) { return 12.f * log2f(Max(hz, 0.001f) / 440.f); }
static float NormLog(float v, float lo, float ratio) { return Clamp(logf(Max(v, lo) / lo) / logf(ratio), 0.f, 1.f); }
float FxUnitFromOld(int type, int i, float v) {
  static const int sh[24] = {SH_TANH, SH_DIODE, SH_OPAMP, SH_JFET, SH_TRANS, SH_OTA, SH_TUBE, SH_DIFF, SH_HALFR, SH_TRI, SH_POLY1, SH_POLY2,
                             SH_POLY3, SH_POLY4, SH_ODASYM, SH_ODSOFT, SH_ODSHRED, SH_ODTANNIN, SH_CLIPHARD, SH_CLIPHALF, SH_CLIPHALFR,
                             SH_CLIPFULLR, SH_BITREDUX, SH_SRREDUX};   // (the 24 models before 9.76, in their old order)
  static const int drv[8] = {SH_ODASYM, SH_ODSOFT, SH_ODSHRED, SH_ODTANNIN, SH_TUBE, SH_JFET, SH_TRANS, SH_DIODE};   // (Driver's 8)
  // the gains whose bottom was -oo (at -40 dB; -30 dB for these two): -oo stays -oo
  if (((type == FX_PHASER && i == 4) || (type == FX_BITCRUSH && i == 0)) && v <= -29.99f) return -1e9f;
  if (((type == FX_DISTORTION && i == 2) || (type == FX_LIMITER && i == 2) || (type == FX_GAIN && i == 0) ||
       (type == FX_SHAPEDIST && i == 3) || (type == FX_DRIVER && i == 3) || (type == FX_MAUL && (i == 4 || i == 8)) ||
       (type == FX_WIDTH && i == 1) || (type == FX_ENVSHAPER && i == 3) || (type >= FX_F303 && type <= FX_FJAPAN && i == 3)) && v <= -39.99f)
    return -1e9f;
  switch (type) {
    case FX_ANALOGRM:   // Tone was a low pass 0 .. 1 (now the dark half of -100 .. +100 %); Drive was in dB (12 dB = full)
      if (i == 1) return -Clamp(v, 0.f, 1.f);
      if (i == 3) return Clamp(v / 12.f, 0.f, 1.f);
      break;
    case FX_SHAPEDIST:   // Drive was 0 .. 48 dB, Post Freq 200 Hz .. 20 kHz, Restore -1 .. 1: now 0 .. 100 %
      if (i == 0) return (float)sh[Clamp((int)lroundf(v), 0, 23)];
      if (i == 1) return Clamp(v / 48.f, 0.f, 1.f);
      if (i == 2) return NormLog(v, 20.f, 1000.f);   // (9.78: the knob is 20 Hz - 20 kHz, as designed: the same Hz)
      if (i == 4) return Clamp((v + 1) * 0.5f, 0.f, 1.f);
      break;
    case FX_MAUL:   // Freq Low / Freq High in Hz, Drives 0 .. 48 dB: now 0 .. 100 % (10.93: both Freqs 20 Hz .. 20 kHz, as designed)
      if (i == 0) return (float)sh[Clamp((int)lroundf(v), 0, 23)];
      if (i == 1 || i == 5) return NormLog(v, 20.f, 1000.f);
      if (i == 3 || i == 7) return Clamp(v / 48.f, 0.f, 1.f);
      break;
    case FX_DRIVER:
      if (i == 0) return (float)drv[Clamp((int)lroundf(v), 0, 7)];
      break;
    case FX_RINGMOD:   // Parabola now follows Square; Pitch was in Hz
      if (i == 0) return v >= 3.5f ? v + 1 : v;
      if (i == 1) return StFromHz(v);
      break;
    case FX_F303: case FX_FHOOVER: case FX_FFATTY: case FX_FGENIUS: case FX_FJAPAN:   // Cutoff was in Hz; Rez 0 .. 1
      if (i == 1) return StFromHz(v);
      if (i == 2) return v * (type == FX_FJAPAN ? 1.3f : 1.2f);
      break;
    case FX_FGRANDAD:
      if (i == 2) return v * 1.2f;
      break;
    case FX_MODFILTER:
      if (i == 0) return StFromHz(v);
      if (i == 1) return v * 1.2f;
      break;
    case FX_COMB:
      if (i == 1) return StFromHz(v);
      break;
    case FX_FMORPH:   // Cutoff was 20 Hz .. 20 kHz: now 0 .. 1
      if (i == 0) return NormLog(v, 20.f, 1000.f);
      break;
    case FX_FREQSHIFT:   // Pitch was a shift in Hz, Amp 0 .. 1: now semitones and dB
      if (i == 0) return v <= -439.f ? -1e9f : StFromHz(440.f + v);
      if (i == 1) return v <= 1e-5f ? -1e9f : 20.f * log10f(v);
      break;
    case FX_PHASER:   // Resonance was 0 .. 0.4
      if (i == 5) return v / 0.4f;
      break;
    case FX_VARIEQ:   // Q was the filters' own (0.707 is the design's 1.414)
      if (i == 3) return v * 2;
      break;
    case FX_PHASEMOD:   // Stack was a step 0 .. 3: now 1 .. 4
      if (i == 1) return v + 1;
      break;
    case FX_DRUMDYN:   // Attack and Sustain were -1 .. 1: now 0 .. 100 %
      if (i == 0 || i == 1) return (Clamp(v, -1.f, 1.f) + 1) * 0.5f;
      break;
    case FX_GATE:   // Hysteresis was 0 .. 12 dB: now on (6 dB) or off
      if (i == 4) return v >= 3.f ? 1.f : 0.f;
      break;
    case FX_DELAY:
      if (i == 0) return (float)FxNoteFromOld(v);
      break;
    case FX_BLOOM:
      if (i == 2) return (float)FxNoteFromOld(v);
      break;
    case FX_ENHANCER:
      if (i == 2) return FxEnhancerDepthFromOld(v);
      break;
    case FX_FREEZER:
      if (i == 1) return FreezeLenFromOld(v);
      break;
    case FX_HILO:   // Balance was -1 .. 1: now 0 .. 100 % (50 % level)
      if (i == 1) return (Clamp(v, -1.f, 1.f) + 1) * 0.5f;
      break;
    default: break;
  }
  return v;
}
#include "fxtables.inc"   // 9.76: knob tables measured
static const FxDef kDefs[FX_TYPES] = {
    {"", 0, {}, 0, 0},
    {"Reverb", 8,   // (9.75: the design's six in its grid; Early and Late in a fourth column)
     {{"Room Size", "Room Size", FK_PCT, 0, 1, 0.715f, false, nullptr, 82, 50, 50},
      {"Density", "Density", FK_PCT, 0, 1, 0.695f, false, nullptr, 145, 50, 50},
      {"Decay", "Decay", FK_PCT, 0, 1, 0.675f, false, nullptr, 207, 50, 50},
      {"Damp Gain", "Damping Gain", FK_PCT, 0, 1, 0.555f, false, nullptr, 82, 117, 50},
      {"Damp Freq", "Damping Freq", FK_PCT, 0, 1, 0.245f, false, nullptr, 145, 117, 50},
      {"Pre Delay", "Predelay", FK_PCT, 0, 1, 0, false, nullptr, 207, 117, 50},
      {"Early", "Early", FK_PCT, 0, 1, 1, false, nullptr, 269, 50, 50},     // 9.29
      {"Late", "Late", FK_PCT, 0, 1, 1, false, nullptr, 269, 117, 50}},
     310, 0},
    {"Delay", 7,   // (9.75: the design's grid; Sync between Time and F-back)
     {{"Time", "Delay time", FK_NOTE, 0, kFxNotes - 1, 6, false, nullptr, 82, 50, 50},   // (9.55: 1/16 note, as designed)
      {"Sync", "Sync To Host Tempo", FK_BOOL, 0, 1, 1, false, nullptr, 145, 50, 40},
      {"F-back", "Feedback", FK_PCT, 0, 0.99f, 0.2517f, false, nullptr, 207, 50, 50},
      {"Low Cut", "Low cut", FK_HZ, 20, 18000, 20, false, nullptr, 82, 115, 40},   // (9.75: the design's bottom row is 40 px)
      {"Swing", "Swing", FK_BIP, -1, 1, 0, false, nullptr, 145, 116, 40},
      {"High Cut", "Hi cut", FK_HZ, 20, 18000, 18000, false, nullptr, 207, 115, 40},
      {"Time", "Delay time", FK_MS, 31.25f, 4000, 128.5f, false, nullptr, -1, -1, 0}},   // used when Sync is off (in the note knob's place)
     250, 0, 1, 0, 6},
    {"Chorus", 3,
     {{"Depth", "Depth", FK_PCT, 0, 1, 0.5f, false, nullptr, 82, 83, 50},
      {"Frequency", "Frequency", FK_HZ, 0, 5, 2.45f, false, nullptr, 145, 83, 50, FC_LIN},
      {"Spread", "Spread", FK_PCT, 0, 1, 0.5f, false, nullptr, 207, 83, 50}},
     250, 0},
    {"Flanger", 6,
     {{"Frequency", "Frequency", FK_HZ, 0, 5, 0.3f, false, nullptr, 82, 50, 50, FC_LIN},
      {"Feedback", "Feedback", FK_PCT, 0, 1, 0.1f, false, nullptr, 145, 50, 50},
      {"Depth", "Depth", FK_PCT, 0, 1, 0.05f, false, nullptr, 207, 50, 50},
      {"Phase", "Phase", FK_DEG, 0, 360, 0, false, nullptr, 82, 117, 50},
      {"Spread", "Spread", FK_PCT, 0, 1, 0, false, nullptr, 145, 117, 50},
      {"Pos", "Position", FK_MS, 0, 10, 0.9f, false, nullptr, 207, 117, 50, FC_LIN}},
     250, 0},
    {"Phaser", 6,
     {{"Pitch", "Pitch", FK_ST, -36, 36, -7.2f, false, nullptr, 82, 50, 50},
      {"", "Number of stages", FK_MENU, 0, 7, 6, false, "P2+|P2-|P4+|P4-|P6+|P6-|P8+|P8-", 145, 50, 50},
      {"Frequency", "Frequency", FK_HZ, 0, 5, 0.099f, false, nullptr, 207, 50, 50, FC_LIN},
      {"Depth", "Depth", FK_PCT, 0, 1, 0.75f, false, nullptr, 82, 117, 50},
      {"Drive", "Drive", FK_DB, -100, 28.63f, 0, true, nullptr, 145, 117, 50, FC_DB3},
      {"Resonance", "Resonance", FK_NUM, 0, 1, 0, false, nullptr, 207, 117, 50}},
     250, 0},
    {"Filter", 4,
     {{"L Freq", "LP freq", FK_HZ, 500, 18000, 18000, false, nullptr, 75, 46, 40},   // (9.55: the design's names)
      {"H Freq", "HP freq", FK_HZ, 20, 1000, 20, false, nullptr, 135, 46, 40},
      {"HP Active", "High Pass Filter", FK_BOOL, 0, 1, 1, false, nullptr, 205, 35, 60},
      {"LP Active", "Low Pass Filter", FK_BOOL, 0, 1, 1, false, nullptr, 205, 59, 60}},
     250, 2},
    {"Distortion", 6,   // (9.75: measured - the places are centres, from the header's top)
     {{"Tone", "Tone", FK_HZ, 20, 18000, 18000, false, nullptr, 74, 55, 40},
      {"Drive", "Drive", FK_DB, 0, 50, 0, false, nullptr, 145, 55, 60, FC_TABLE, kTab_Distortion_1},
      {"Clean", "Clean", FK_DB, -100, 0, -100, true, nullptr, 219, 55, 40, FC_DB3},
      {"", "Type", FK_MENU, 0, 3, 0, false, "Diode|OTA|Op-amp|Half-rect", 145, 113, 75},
      {"Low Cut", "Low Cut", FK_HZ, 20, 18000, 20, false, nullptr, 74, 120, 40},
      {"Hi Cut", "Hi Cut", FK_HZ, 20, 18000, 18000, false, nullptr, 219, 120, 40}},
     250, 0},
    {"Bit Crusher", 6,
     {{"Drive", "Drive", FK_DB, -100, 50, 0, true, nullptr, 82, 50, 50, FC_DB3},
      {"High Cut", "Hi Cut", FK_HZ, 20, 18000, 18000, false, nullptr, 145, 50, 50},
      {"Freq", "Frequency", FK_HZ, 20, 18000, 18000, false, nullptr, 207, 50, 50},
      {"Tone", "Tone", FK_HZ, 20, 18000, 18000, false, nullptr, 82, 117, 50},
      {"Low Cut", "Low Cut", FK_HZ, 20, 18000, 20, false, nullptr, 145, 117, 50},
      {"Bits", "Bits", FK_BITS, 1, 16, 16, false, nullptr, 207, 117, 50}},
     250, 0},
    {"Channel Compressor", 5,
     {{"Input", "Input", FK_DB, -20, 40, 0, false, nullptr, 70, 45, 40},
      {"Output", "Output", FK_DB, -40, 20, 0, false, nullptr, 220, 45, 40},
      {"Ratio", "Ratio", FK_MENU, 0, 4, 0, false, "4|8|12|20|Nuke!", 145, 79, 60},
      {"Attack", "Attack", FK_MS, 0.02f, 1.2f, 0.1029f, false, nullptr, 100, 117, 40},
      {"Release", "Release", FK_MS, 50, 1200, 400.9f, false, nullptr, 190, 117, 40}},
     250, 1, -1, -1, -1, 100, 25, 90, 40},
    {"Noise Gate", 6,
     {{"Attack", "Attack", FK_MS, 0.1f, 1000, 1, false, nullptr, 82, 50, 50},
      {"Threshold", "Threshold", FK_DB, -95, 0, -40.06f, false, nullptr, 145, 50, 50, FC_TABLE, kTab_NoiseGate_1},
      {"Hold", "Hold", FK_MS, 0.1f, 1000, 0.1f, false, nullptr, 207, 50, 50},
      {"LPF", "LPF", FK_PCT, 0, 1, 1, false, nullptr, 82, 118, 50},
      {"Hysteresis", "Hysteresis", FK_STEP, 0, 1, 0, false, "off|on", 145, 118, 50},   // (10.93: kept for presets; no effect, as designed)
      {"Release", "Release", FK_MS, 1, 10000, 100, false, nullptr, 207, 118, 50}},
     250, 0},
    {"Limiter", 3,
     {{"Pre Gain", "Pre-Gain", FK_DB, -100, 18, 0, true, nullptr, 82, 105, 50, FC_DB3},   // (9.55: the design's names)
      {"Hardness", "Hardness", FK_PCT, 0, 1, 0.5f, false, nullptr, 145, 105, 50},
      {"Post Gain", "Post-Gain", FK_DB, -100, 0, 0, true, nullptr, 207, 105, 50, FC_DB3}},
     250, 1, -1, -1, -1, 100, 25, 90, 40},
    {"Parametric EQ", 6,   // (9.75: the design's sizes and places)
     {{"L Freq", "Low freq", FK_HZ, 20, 8000, 351, false, nullptr, 55, 40, 28},
      {"L Gain", "Low gain", FK_DB, -20, 20, 0, false, nullptr, 89, 40, 28, FC_TABLE, kTab_ParametricEQ_1},
      {"L Q", "Low Q", FK_NUM, 2.5f, 0.5f, 0.9987f, false, nullptr, 122, 40, 28, FC_EXP},
      {"H Freq", "High freq", FK_HZ, 600, 14000, 7994, false, nullptr, 158, 40, 28},
      {"H Gain", "High gain", FK_DB, -20, 20, 0, false, nullptr, 194, 40, 28, FC_TABLE, kTab_ParametricEQ_4},
      {"H Q", "High Q", FK_NUM, 2.5f, 0.5f, 0.999f, false, nullptr, 229, 40, 28, FC_EXP}},
     250, 2, -1, -1, -1, 40, 72, 205, 0},
    {"Gain", 1, {{"Gain", "Gain", FK_DB, -100, 36, 0, true, nullptr, 145, 87, 90, FC_TABLE, kTab_Gain_0}}, 250, 0},   // 9.29: up to +36 dB
    // ---- 9.29
    {"Shaped Distortion", 6,   // (9.75: Tube and Saturate as designed starts)
     {{"", "Model", FK_MENU, 0, SH_COUNT - 1, 7, false, kShapeModels, 178, 44, 88},
      {"Drive", "Drive", FK_PCT, 0, 1, 0.5f, false, nullptr, 80, 55, 60},
      {"Post Freq", "Post Freq", FK_PCT, 0, 1, 1, false, nullptr, 80, 121, 40},
      {"Out Gain", "Gain", FK_DB, -100, 18, -20, true, nullptr, 210, 121, 40, FC_DB3},
      {"Restore", "Restore", FK_PCT, 0, 1, 0.5f, false, nullptr, 145, 121, 40},
      {"Saturate", "Analog Overdrive", FK_BOOL, 0, 1, 1, false, nullptr, 177, 67, 75}},
     250, 0},
    {"Driver", 6,
     {{"", "Model", FK_MENU, 0, SH_COUNT - 1, 7, false, kShapeModels, 181, 44, 102},
      {"Drive", "Drive", FK_PCT, 0, 1, 0.535f, false, nullptr, 80, 55, 60},
      {"In Gain", "In Gain", FK_DB, -100, 18, 0, true, nullptr, 79, 121, 40, FC_DB3},
      {"Out Gain", "Out Gain", FK_DB, -100, 18, 0, true, nullptr, 145, 121, 40, FC_DB3},
      {"Saturate", "Analog Overdrive", FK_BOOL, 0, 1, 1, false, nullptr, 155, 67, 50},
      {"Limit", "Analog Limiting", FK_BOOL, 0, 1, 0, false, nullptr, 207, 67, 50}},
     250, 0},
    {"Maul", 9,
     {{"", "Model", FK_MENU, 0, SH_COUNT - 1, 6, false, kShapeModels, 146, 35, 88},
      {"L Freq", "Freq Low", FK_PCT, 0, 1, 0.39f, false, nullptr, 68, 70, 40},
      {"L Rez", "Rez Low", FK_PCT, 0, 1, 0.27f, false, nullptr, 118, 70, 40},
      {"L Drive", "Drive Low", FK_PCT, 0, 1, 0.435f, false, nullptr, 68, 124, 40},
      {"L Gain", "Gain Low", FK_DB, -100, 18, 6.77f, true, nullptr, 118, 124, 40, FC_DB3},
      {"H Freq", "Freq High", FK_PCT, 0, 1, 0.47f, false, nullptr, 168, 70, 40},
      {"H Rez", "Rez High", FK_PCT, 0, 1, 0.18f, false, nullptr, 219, 70, 40},
      {"H Drive", "Drive High", FK_PCT, 0, 1, 0.525f, false, nullptr, 168, 124, 40},
      {"H Gain", "Gain High", FK_DB, -100, 18, 5.54f, true, nullptr, 219, 124, 40, FC_DB3}},
     250, 0},
    {"Ring Mod", 3,
     {{"", "Mode", FK_MENU, 0, 6, 0, false, "Sine|Triangle|Sawtooth|Square|Parabola|White noise|Pink noise", 145, 113, 80},
      {"Pitch", "Pitch", FK_ST, -72, 72, 3.59f, false, nullptr, 197, 57, 50},
      {"Drive", "Drive", FK_DB, -100, 28.63f, 2.99f, true, nullptr, 92, 57, 50, FC_DB3}},
     250, 0},
    {"Dirty DAC", 2,
     {{"Frequency", "Frequency", FK_HZ, 1000, 10000, 5950, false, nullptr, 92, 80, 60, FC_LIN},
      {"Anti Alias", "AntiAlias", FK_PCT, 0, 1, 0.365f, false, nullptr, 196, 80, 60}},
     250, 0},
    {"Analog Ring Mod", 4,   // (9.75: the design's Drive, Tone, Pitch and Mode - Drive is new, last)
     {{"Pitch", "Pitch", FK_ST, -72, 72, 0, false, nullptr, 207, 57, 50},
      {"Tone", "Tone", FK_BIP, -1, 1, 0, false, nullptr, 145, 57, 50},   // (9.76: -100 % .. +100 %, as designed)
      {"", "Mode", FK_MENU, 0, 3, 2, false, "Sin|Tri|Saw|Square", 145, 113, 80},   // (the design's four, as it names them)
      {"Drive", "Drive", FK_PCT, 0, 1, 1, false, nullptr, 82, 57, 50}},   // (9.76: 0 - 100 %, full to start, as designed)
     250, 0},
    {"Stereo Width", 2,   // (9.50: the design's layout - Gain, then Width, both big)
     {{"Width", "Width", FK_NUM, 0, 1, 1, false, nullptr, 198, 80, 60},
      {"Gain", "Gain", FK_DB, -100, 18, 0, true, nullptr, 92, 80, 60, FC_TABLE, kTab_StereoWidth_1}},
     250, 0},
    {"Bus Compressor", 6,   // (9.75: Attack, Ratio and Release are stepped knobs, as designed)
     {{"Threshold", "Threshold", FK_DB, -30, 20, 0, false, nullptr, 70, 45, 40},
      {"Ratio", "Ratio", FK_STEP, 0, 2, 0, false, "2|4|10", 145, 117, 40},   // (9.76: as designed shows them)
      {"Attack", "Attack", FK_STEP, 0, 5, 2, false, "0.1 ms|0.3 ms|1 ms|3 ms|10 ms|30 ms", 70, 117, 40},
      {"Release", "Release", FK_STEP, 0, 4, 2, false, "0.15|0.35|0.65|1.25|Auto", 220, 117, 40},   // (9.76: as designed shows them)
      {"Makeup", "Makeup", FK_DB, -10, 30, 0, false, nullptr, 220, 45, 40},
      {"Limit", "Analog Limiting", FK_BOOL, 0, 1, 0, false, nullptr, 145, 80, 40}},
     250, 1, -1, -1, -1, 100, 25, 90, 40},
    {"VCA Compressor", 6,
     {{"SC In", "In Gain", FK_DB, -24, 24, 0, false, nullptr, 70, 45, 40},
      {"Threshold", "Threshold", FK_DB, -60, 0, -20, false, nullptr, 220, 112, 40},
      {"Ratio", "Ratio", FK_RATIO, 1, 50, 4, false, nullptr, 170, 112, 40},
      {"Attack", "Attack", FK_MS, 0.1f, 100, 1, false, nullptr, 70, 112, 40},
      {"Release", "Release", FK_MS, 10, 2000, 55.95f, false, nullptr, 120, 112, 40},
      {"Output", "Out Gain", FK_DB, -24, 24, 0, false, nullptr, 220, 45, 40}},
     250, 1, -1, -1, -1, 100, 28, 90, 40},
    {"Envelope Shaper", 5,   // (9.50: the design's row of four)
     {{"Sensitivity", "Sensitivity", FK_PCT, 0, 1, 0, false, nullptr, 169, 50, 40},
      {"Attack", "Attack", FK_BIP, -1, 1, 0, false, nullptr, 69, 50, 40},
      {"Sustain", "Sustain", FK_BIP, -1, 1, 0, false, nullptr, 119, 50, 40},
      {"Gain", "Gain", FK_DB, -12, 12, 0, false, nullptr, 219, 50, 40},   // (10.92: -12 .. +12 dB, as designed (measured))
      {"Linked", "Mono Link Left And Right", FK_BOOL, 0, 1, 1, false, nullptr, 145, 110, 50}},
     250, 0},
    {"Drum Dynamics", 4,   // (9.75: the design's SChain button - new, last)
     {{"Attack", "Attack", FK_PCT, 0, 1, 0.27f, false, nullptr, 92, 57, 50},
      {"Sustain", "Sustain", FK_PCT, 0, 1, 0.72f, false, nullptr, 197, 57, 50},
      {"Fast", "Enable Faster Envelopes", FK_BOOL, 0, 1, 0, false, nullptr, 145, 138, 50},
      {"SChain", "Use A Merged Mono Sidechain For Each Channel", FK_BOOL, 0, 1, 0, false, nullptr, 145, 113, 50}},
     250, 0},
    {"DJ EQ", 4,
     {{"Low Gain", "Low gain", FK_DB, -16.5f, 16.5f, 0, false, nullptr, 69, 45, 40, FC_TABLE, kTab_DJEQ_0},
      {"Mid Gain", "Mid gain", FK_DB, -20, 20, 0, false, nullptr, 119, 45, 40, FC_TABLE, kTab_DJEQ_1},
      {"Mid Freq", "Mid freq", FK_HZ, 600, 14000, 2907, false, nullptr, 169, 45, 40},
      {"High Gain", "High gain", FK_DB, -20, 20, 0, false, nullptr, 219, 45, 40, FC_TABLE, kTab_DJEQ_3}},
     250, 2},
    {"Hi-Lo Balance", 2,
     {{"Crossover", "Crossover", FK_HZ, 20, 20000, 632.5f, false, nullptr, 177, 45, 40},
      {"Balance", "Balance", FK_PCT, 0, 1, 0.495f, false, nullptr, 114, 45, 40}},
     250, 2},
    {"Vari-EQ", 4,   // (9.75: the design's name, and its Frequency, Q, Gain and type - Low Shelf at first)
     {{"", "Type", FK_MENU, 0, 8, 1, false, "Bell|Low Shelf|High Shelf|LPF|BPF|BPF (0 dB)|HPF|Notch|Allpass", 209, 45, 78},
      {"Frequency", "Frequency", FK_HZ, 50, 18100, 962.6f, false, nullptr, 64, 45, 40},
      {"Gain", "Gain", FK_DB, -15, 15, 0, false, nullptr, 148, 45, 40},
      {"Q", "Q", FK_NUM, 1.414f, 16, 4.7565f, false, nullptr, 106, 45, 40, FC_EXP}},
     250, 2},
    {"Enhancer", 3,
     {{"Frequency", "Frequency", FK_HZ, 1000, 10000, 5410, false, nullptr, 92, 57, 50, FC_LIN},
      {"", "Mode", FK_MENU, 0, 3, 0, false, "I|II|III|IV", 145, 113, 80},
      {"Depth", "Depth", FK_DB, -24, 24, 1.59f, false, nullptr, 197, 57, 50, FC_TABLE, kTab_Enhancer_2}},
     250, 0},
    {"Modulated Filter", 6,   // (9.50: the design's layout - Depth, Cutoff, Resonance over Attack, Mode, Decay; no graph)
     {{"Cutoff", "Cutoff", FK_ST, -72, 72, 72, false, nullptr, 145, 50, 50},
      {"Resonance", "Resonance", FK_NUM, 0, 1.2f, 0, false, nullptr, 217, 50, 50},
      {"", "Mode", FK_MENU, 0, 4, 0, false, "Low|Band|High|Peak|Notch", 146, 110, 75},
      {"Attack", "Attack", FK_MS, 0.1f, 1000, 0.1f, false, nullptr, 72, 120, 40},
      {"Decay", "Decay", FK_MS, 1, 10000, 29.59f, false, nullptr, 217, 121, 40},
      {"Depth", "Env depth", FK_BIP, -1, 1, 0, false, nullptr, 72, 50, 50}},
     250, 0},
    {"Comb Filter", 4,
     {{"Drive", "Drive", FK_DB, -100, 28.63f, 0, true, nullptr, 82, 57, 50, FC_DB3},
      {"Pitch", "Pitch", FK_ST, -48, 72, 0, false, nullptr, 145, 57, 50},
      {"Rez", "Resonance", FK_NUM, 0, 1, 0, false, nullptr, 207, 57, 50},
      {"Negative", "Direction", FK_BOOL, 0, 1, 1, false, nullptr, 145, 113, 80}},
     250, 0},
    // the vintage filters (9.75: the design's names, modes and places - Drive, Cutoff, Rez over the Mode menu)
    {"Three Oh! Three Filter", 4,
     {{"", "Filter Type", FK_MENU, 0, 23, 2, false, kModes303, 145, 113, 98},
      {"Cutoff", "Pitch", FK_ST, -72, 72, 72, false, nullptr, 145, 57, 50},
      {"Rez", "Resonance", FK_NUM, 0, 1.2f, 0, false, nullptr, 207, 57, 50},
      {"Drive", "Drive", FK_DB, -100, 28.63f, 0, true, nullptr, 82, 57, 50, FC_DB3}},
     250, 0},
    {"Hoover Filter", 4,
     {{"", "Filter Type", FK_MENU, 0, 23, 3, false, kModesA, 145, 113, 98},
      {"Cutoff", "Pitch", FK_ST, -72, 72, 72, false, nullptr, 145, 57, 50},
      {"Rez", "Resonance", FK_NUM, 0, 1.2f, 0, false, nullptr, 207, 57, 50},
      {"Drive", "Drive", FK_DB, -18.1f, 18.1f, 0, false, nullptr, 82, 57, 50, FC_TABLE, kTab_HooverFilter_3}},
     250, 0},
    {"Grandad Filter", 4,
     {{"", "Filter Type", FK_MENU, 0, 21, 0, false, kModesG, 145, 113, 98},
      {"Cutoff", "Pitch", FK_HZ, 40, 16000, 16000, false, nullptr, 145, 57, 50},
      {"Rez", "Resonance", FK_NUM, 0, 1.2f, 0, false, nullptr, 207, 57, 50},
      {"Drive", "Drive", FK_DB, -100, 24, 0, true, nullptr, 82, 57, 50, FC_TABLE, kTab_GrandadFilter_3}},
     250, 0},
    {"Little Fatty Filter", 4,
     {{"", "Filter Type", FK_MENU, 0, 3, 0, false, kModesFatty, 145, 113, 80},
      {"Cutoff", "Pitch", FK_ST, -72, 72, 72, false, nullptr, 145, 57, 50},
      {"Rez", "Resonance", FK_NUM, 0, 1.2f, 0, false, nullptr, 207, 57, 50},
      {"Drive", "Drive", FK_DB, -18.1f, 18.1f, 0, false, nullptr, 82, 57, 50, FC_TABLE, kTab_LittleFattyFilter_3}},
     250, 0},
    {"Child Genius Filter", 4,
     {{"", "Filter Type", FK_MENU, 0, 23, 0, false, kModesA, 145, 113, 98},
      {"Cutoff", "Pitch", FK_ST, -72, 72, 72, false, nullptr, 145, 57, 50},
      {"Rez", "Resonance", FK_NUM, 0, 1.2f, 0, false, nullptr, 207, 57, 50},
      {"Drive", "Drive", FK_DB, -18.1f, 18.1f, 0, false, nullptr, 82, 57, 50, FC_TABLE, kTab_ChildGeniusFilter_3}},
     250, 0},
    {"Japan Filter", 4,
     {{"", "Filter Type", FK_MENU, 0, 21, 0, false, kModesB, 145, 113, 98},
      {"Cutoff", "Pitch", FK_ST, -72, 72, 72, false, nullptr, 145, 57, 50},
      {"Rez", "Resonance", FK_PCT, 0, 1.3f, 0, false, nullptr, 207, 57, 50},
      {"Drive", "Drive", FK_DB, -100, 24, 0, true, nullptr, 82, 57, 50, FC_TABLE, kTab_JapanFilter_3}},
     250, 0},
    {"Morph Filter", 3,   // (9.75: the design's Mode, Cutoff, Rez - no graph)
     {{"Cutoff", "Cutoff", FK_NUM, 0, 1, 0.725f, false, nullptr, 145, 57, 50},
      {"Rez", "Resonance", FK_NUM, 0, 1, 0.455f, false, nullptr, 207, 57, 50},
      {"Mode", "Mode (0 % low pass, 50 % band pass, 100 % high pass)", FK_NUM, 0, 1, 0, false, nullptr, 82, 57, 50}},
     250, 0},
    {"Frequency Shifter", 2,
     {{"Pitch", "Pitch", FK_ST, -36, 36, 0, false, nullptr, 92, 80, 60},
      {"Amp", "Drive", FK_DB, -100, 0, 0, true, nullptr, 198, 80, 60, FC_DB3}},
     250, 0},
    {"Amber Chorus", 4,   // (9.75: the design's mode names - the years - and its layout; Bright starts on)
     {{"", "Mode", FK_MENU, 0, 5, 5, false, "1975|1977|1981|1984|1985|1986", 145, 113, 80},
      {"Speed", "Speed", FK_PCT, 0, 1, 1, false, nullptr, 92, 57, 50},
      {"Spread", "Spread", FK_PCT, 0, 1, 0.16f, false, nullptr, 197, 57, 50},
      {"Bright", "Bright Mode", FK_BOOL, 0, 1, 1, false, nullptr, 145, 138, 80}},
     250, 0},
    {"PhaseMod Array", 6,   // (9.75: Stack is a stepped knob, as designed)
     {{"Pitch", "Pitch", FK_ST, -36, 36, -12, false, nullptr, 145, 117, 50},
      {"Stack", "Stack", FK_NUM, 1, 4, 2.4f, false, "1|2|3|4", 82, 50, 50},
      {"Spread", "Spread", FK_PCT, 0, 1, 0.4f, false, nullptr, 207, 50, 50},
      {"", "Mode", FK_MENU, 0, 2, 0, false, "A|B|C", 145, 50, 50},
      {"Width", "Width", FK_PCT, 0, 1, 0.55f, false, nullptr, 207, 117, 50},
      {"Depth", "Depth", FK_PCT, 0, 1, 0.38f, false, nullptr, 82, 117, 50}},
     250, 0},
    {"Audio Freezer", 6,   // (9.75: Gate and Loop Length are stepped knobs, as designed)
     {{"Gate", "Gate", FK_STEP, 0, 1, 0, false, "off|on", 82, 50, 50},   // (9.76: as designed writes them)
      {"Loop Length", "Loop Length", FK_STEP, 0, 15, 0, false, "1/64T|1/64|1/32T|1/32|1/16T|1/16|1/8T|1/8|1/4T|1/4|1/2|1|2|3|4|8", 207, 50, 50},
      {"Grain Length", "Grain Length", FK_MS, 2, 2000, 36.39f, false, nullptr, 207, 117, 50},
      {"Speed", "Speed", FK_PCT, 0, 1, 1, false, nullptr, 82, 117, 50},
      {"Smoothing", "Smooth", FK_PCT, 0, 1, 0, false, nullptr, 145, 50, 50},
      {"Scratch", "Scratch", FK_NUM, -1, 1, 1, false, nullptr, 145, 117, 50}},
     250, 0},
    {"Bloom", 9,   // (9.75: the design's layout - Feedback, Delay Time, Tone over the Model menu and Freeze, Sync, Pong, Rev)
     {{"", "Model", FK_MENU, 0, 2, 2, false, "Digital|B.B.D|Tape", 145, 113, 85},   // (9.76: named as designed)
      {"Tone", "Model Tone", FK_PCT, 0, 1, 0.56f, false, nullptr, 207, 57, 50},
      {"Delay Time", "Delay Time", FK_NOTE, 0, kFxNotes - 1, 9, false, nullptr, 145, 57, 50},
      {"Sync", "Sync To Host Tempo", FK_BOOL, 0, 1, 1, false, nullptr, 124, 138, 40},
      {"Feedback", "Feedback", FK_PCT, 0, 1, 0.345f, false, nullptr, 82, 57, 50},
      {"Freeze", "Freeze", FK_BOOL, 0, 1, 0, false, nullptr, 79, 138, 40},
      {"Rev", "Reversed Delay Mode", FK_BOOL, 0, 1, 0, false, nullptr, 214, 138, 40},
      {"Pong", "Ping Pong Mode", FK_BOOL, 0, 1, 0, false, nullptr, 169, 138, 40},
      {"Delay Time", "Delay Time", FK_MS, 31.25f, 4000, 245.7f, false, nullptr, -1, -1, 0}},   // used when Sync is off (in the note knob's place)
     250, 0, 3, 2, 8},
    {"Hall Reverb", 6,   // (9.55: the design's defaults and places - Predelay top right, Diffusion bottom right)
     {{"Time", "Reverb Time", FK_MS, 200, 10070, 3462, false, nullptr, 82, 50, 50, FC_LIN},
      {"Size", "Size", FK_PCT, 0, 1, 0.4944f, false, nullptr, 145, 50, 50},
      {"Diffusion", "Diffusion", FK_PCT, 0, 1, 0.5745f, false, nullptr, 207, 117, 50},
      {"Shape", "Shape", FK_PCT, 0, 1, 0.2882f, false, nullptr, 82, 117, 50},
      {"Spread", "Spread", FK_PCT, 0, 1, 0.1379f, false, nullptr, 145, 117, 50},
      {"Predelay", "Pre Delay", FK_MS, 0, 500, 0, false, nullptr, 207, 50, 50}},
     250, 0},
    {"Plate Reverb", 5,
     {{"Time", "Reverb Time", FK_MS, 200, 11580, 3158, false, nullptr, 82, 50, 50, FC_LIN},
      {"Size", "Size", FK_PCT, 0, 1, 0.31f, false, nullptr, 145, 50, 50},
      {"Diffusion", "Diffusion", FK_PCT, 0, 1, 0.5571f, false, nullptr, 176, 117, 50},
      {"Predelay", "Pre Delay", FK_MS, 0, 500, 0, false, nullptr, 207, 50, 50},
      {"Spread", "Spread", FK_PCT, 0, 1, 0.5153f, false, nullptr, 109, 117, 50}},   // (9.75: named Spread, as designed)
     250, 0},
    {"Room Reverb", 5,
     {{"Time", "Reverb Time", FK_MS, 100, 2540, 950.6f, false, nullptr, 82, 50, 50, FC_LIN},   // (9.50: the design's places)
      {"Size", "Size", FK_PCT, 0, 1, 0.31f, false, nullptr, 145, 50, 50},
      {"Diffusion", "Diffusion", FK_PCT, 0, 1, 0.2593f, false, nullptr, 176, 117, 50},
      {"Spread", "Spread (the reverb's stereo width)", FK_PCT, 0, 1, 0.7055f, false, nullptr, 109, 117, 50},   // 9.52: as designed
      {"Predelay", "Pre Delay", FK_MS, 0, 500, 0, false, nullptr, 207, 50, 50}},
     250, 0},
    {"Inverse Reverb", 3,
     {{"Time", "Reverb Time", FK_MS, 50, 1630, 389.4f, false, nullptr, 82, 57, 50, FC_LIN},
      {"Predelay", "Pre Delay", FK_MS, 0, 500, 0, false, nullptr, 145, 57, 50},
      {"Diffusion", "Diffusion", FK_PCT, 0, 1, 0.2664f, false, nullptr, 207, 57, 50}},
     250, 0},
    {"Tin Can Verb", 5,
     {{"Size", "Size", FK_PCT, 0, 1, 0.9f, false, nullptr, 207, 50, 50},
      {"Decay", "Decay", FK_PCT, 0, 1, 0.72f, false, nullptr, 82, 50, 50},
      {"Damp", "Damping", FK_PCT, 0, 1, 0.5019f, false, nullptr, 177, 117, 50},
      {"Pinch", "Pinch", FK_PCT, 0, 1, 0.2485f, false, nullptr, 145, 50, 50},
      {"Squeeze", "Squeeze", FK_PCT, 0, 1, 0.3991f, false, nullptr, 109, 117, 50}},
     250, 0},
};

const FxDef& FxInfo(int type) { return kDefs[(type > 0 && type < FX_TYPES) ? type : 0]; }
int FxTypeByName(const char* name) {
  for (int t = 1; t < FX_TYPES; t++)
    if (!strcmp(kDefs[t].name, name)) return t;
  const char* sp = strrchr(name, ' ');
  if (sp && sp != name && !strcmp(sp, " Reverb")) return FX_REVERB;   // the reverb's old name (projects before 9.18)
  if (!strcmp(name, "Vari EQ")) return FX_VARIEQ;   // (its name before 9.75)
  return -1;
}

void FxFormat(const FxParamDef& d, float v, char* o) {
  switch (d.kind) {
    case FK_PCT: sprintf(o, "%d %%", (int)lroundf(v * 100)); break;
    case FK_DB:
      if (d.minInf && v <= d.mn + 1e-4f) strcpy(o, "-oo dB");
      else sprintf(o, "%.1f dB", fabsf(v) < 0.05f ? 0.f : v);
      break;
    case FK_HZ: if (v >= 1000) sprintf(o, "%.2f kHz", v / 1000); else sprintf(o, "%.2f Hz", v); break;
    case FK_MS:   // (9.76: the reverbs' times always in seconds, as designed)
      if (v >= 1000 || !strcmp(d.tip, "Reverb Time")) sprintf(o, "%.2f s", v / 1000); else sprintf(o, "%.2f ms", v);
      break;
    case FK_ST: sprintf(o, "%+.2f st", v); break;
    case FK_DEG: sprintf(o, "%d deg", (int)lroundf(v)); break;
    case FK_NUM: sprintf(o, "%.2f", v); break;
    case FK_Q: sprintf(o, "%.2f", v); break;   // (9.76: as designed)
    case FK_BITS: sprintf(o, "%.2f", v); break;
    case FK_NOTE: strcpy(o, kFxNoteNames[Clamp((int)lroundf(v), 0, kFxNotes - 1)]); break;
    case FK_MENU:
    case FK_STEP: {
      int k = (int)lroundf(v);
      const char* s = d.items ? d.items : "";
      for (int i = 0; i < k && *s; i++) { const char* bar = strchr(s, '|'); s = bar ? bar + 1 : s + strlen(s); }
      int n = 0;
      while (s[n] && s[n] != '|' && n < 30) { o[n] = s[n]; n++; }
      o[n] = 0;
      break;
    }
    case FK_BOOL: strcpy(o, v > 0.5f ? "On" : "Off"); break;
    case FK_BIP: sprintf(o, "%+d %%", (int)lroundf(v * 100)); break;
    case FK_SHIFT:
      if (fabsf(v) >= 1000) sprintf(o, "%+.2f kHz", v / 1000);
      else sprintf(o, "%+.1f Hz", fabsf(v) < 0.05f ? 0.f : v);
      break;
    case FK_RATIO: sprintf(o, "%.2f", v); break;   // (9.76: "4.00", as designed)
    default: sprintf(o, "%.2f", v);
  }
}
static bool LogKnob(const FxParamDef& d) { return (d.kind == FK_HZ || d.kind == FK_MS || d.kind == FK_RATIO) && d.mn > 0; }
// FC_TABLE: {N, the values at N even steps} or {-N, N positions (0 .. 1, rising), then the N values}
static int TabPoints(const float* tab, const float** xs, const float** vs) {
  int N = (int)tab[0];
  if (N < 0) { N = -N; *xs = tab + 1; *vs = tab + 1 + N; }
  else { *xs = nullptr; *vs = tab + 1; }
  return N;
}
static float TabX(const float* xs, int i, int N) { return xs ? xs[i] : i / (float)(N - 1); }
float FxToNorm(const FxParamDef& d, float v) {
  if (d.mx == d.mn) return 0;
  if (d.curve == FC_DB3) {
    if (v <= d.mn + 1e-4f) return d.minInf ? 0.f : powf(10.f, (d.mn - d.mx) / 60.f);
    return Clamp(powf(10.f, (Min(v, d.mx) - d.mx) / 60.f), 0.f, 1.f);
  }
  if (d.curve == FC_EXP) return Clamp(logf(Clamp(v, Min(d.mn, d.mx), Max(d.mn, d.mx)) / d.mn) / logf(d.mx / d.mn), 0.f, 1.f);
  if (d.curve == FC_TABLE && d.tab) {   // (monotonic either way: find the step, then within it)
    const float *xs, *t;
    int N = TabPoints(d.tab, &xs, &t);
    bool up = t[N - 1] >= t[0];
    if (up ? v <= t[0] : v >= t[0]) return 0.f;
    if (up ? v >= t[N - 1] : v <= t[N - 1]) return 1.f;
    const bool geo = (d.kind == FK_HZ || d.kind == FK_MS);   // (frequencies and times: geometric between the steps)
    for (int i = 0; i < N - 1; i++) {
      float a = t[i], b = t[i + 1];
      if (up ? (v >= a && v <= b) : (v <= a && v >= b)) {
        float f = b == a ? 0.f : geo && a > 0 && b > 0 ? logf(v / a) / logf(b / a) : (v - a) / (b - a);
        float x0 = TabX(xs, i, N), x1 = TabX(xs, i + 1, N);
        return x0 + f * (x1 - x0);
      }
    }
    return 1.f;
  }
  if (d.curve == FC_LIN) return Clamp((v - d.mn) / (d.mx - d.mn), 0.f, 1.f);
  if (d.kind == FK_SHIFT) return 0.5f + 0.5f * cbrtf(Clamp(v / d.mx, -1.f, 1.f));
  float n;
  if (LogKnob(d)) n = logf(Clamp(v, d.mn, d.mx) / d.mn) / logf(d.mx / d.mn);
  else n = (Clamp(v, d.mn, d.mx) - d.mn) / (d.mx - d.mn);
  if (d.kind == FK_HZ && d.mn == 0) n = sqrtf(Max(0.f, n));   // 0..5 Hz rates: finer at the bottom
  if (d.kind == FK_BITS) n = 1 - n;
  return n;
}
float FxFromNorm(const FxParamDef& d, float n) {
  n = Clamp(n, 0.f, 1.f);
  if (d.curve == FC_DB3) return n <= 1e-6f ? d.mn : Clamp(d.mx + 60.f * log10f(n), d.mn, d.mx);
  if (d.curve == FC_EXP) return d.mn * powf(d.mx / d.mn, n);
  if (d.curve == FC_LIN) return d.mn + n * (d.mx - d.mn);
  if (d.curve == FC_TABLE && d.tab) {
    const float *xs, *t;
    int N = TabPoints(d.tab, &xs, &t);
    int i = 0;
    if (xs) while (i < N - 2 && n > xs[i + 1]) i++;
    else i = Clamp((int)(n * (N - 1)), 0, N - 2);
    float x0 = TabX(xs, i, N), x1 = TabX(xs, i + 1, N), f = x1 > x0 ? Clamp((n - x0) / (x1 - x0), 0.f, 1.f) : 0.f;
    float a = t[i], b = t[i + 1];
    if ((d.kind == FK_HZ || d.kind == FK_MS) && a > 0 && b > 0) return a * powf(b / a, f);
    return a + (b - a) * f;
  }
  if (d.kind == FK_SHIFT) { float u = 2 * n - 1; return d.mx * u * u * u; }
  if (d.kind == FK_BITS) n = 1 - n;
  if (d.kind == FK_HZ && d.mn == 0) n = n * n;
  float v = LogKnob(d) ? d.mn * powf(d.mx / d.mn, n) : d.mn + n * (d.mx - d.mn);
  if (d.kind == FK_NOTE || d.kind == FK_MENU || d.kind == FK_BOOL || d.kind == FK_STEP) v = roundf(v);
  return v;
}

// ---------------------------------------------------------------- devices
struct FxGain : FxDsp {
  float g = -1;   // (10.72: -1 = not started: the first block starts at the knob's gain, not at 0 dB)
  void process(float* L, float* R, int n, const float* p, double) override {
    float t = p[0] <= -199.f ? 0.f : DbG(p[0]);
    if (g < 0) g = t;
    for (int i = 0; i < n; i++) { g += (t - g) * 0.01f; L[i] *= g; R[i] *= g; }
  }
  void reset() override { g = -1; }   // 10.75: (an export starts at the knob's gain, not where the last glide was)
};

// 10.91: the Delay as designed (measured): one line per side; what goes in = Low cut / Hi cut (one-pole each: the high
// pass is x - low pass) of the input plus the repeat, fed back through a soft limit (tanh(0.75 r) / 0.75: quiet repeats come
// back at 0.987 x the knob travel (0..1), loud ones a little lower); the output is the line at the delay time.
// Swing makes one side's repeats come earlier by |Swing| x half the time (left below the middle, right above).
struct FxDelay : FxDsp {
  DelayLine dl[2];
  OnePole lo, hi;
  float fLo = -1, fHi = -1;
  // 10.72: a new delay time crossfades from the old read points to the new ones over 20 ms (a jump clicked; a glide
  // sped the line up into a chirp when Time stepped through its note values)
  double Tcur = -1, Tnew = 0;
  float swCur = 0, swNew = 0;
  int xf = 0;
  FxDelay(double s) { sr = s; dl[0].init((int)(s * 4.2)); dl[1].init((int)(s * 4.2)); }   // (up to 4 s)
  void process(float* L, float* R, int n, const float* p, double tempo) override {
    // p[0] = note index (Sync on), p[6] = ms (Sync off), p[2] = Feedback as shown (0..0.99, the knob x 0.99)
    double T = p[1] > 0.5f ? kFxNoteBeats[Clamp((int)lroundf(p[0]), 0, kFxNotes - 1)] * 60.0 / Max(20.0, tempo) * sr : p[6] * 0.001 * sr;
    T = nearbyint(Clamp(T, 2.0, sr * 4.0));   // (whole samples, as designed: a repeat stays one clean copy)
    float sw = Clamp(p[4], -1.f, 1.f);
    if (p[3] != fLo) { fLo = p[3]; lo.set(sr, fLo); }
    if (p[5] != fHi) { fHi = p[5]; hi.set(sr, fHi); }
    float g = Clamp(p[2], 0.f, 0.99f) * (0.987f / 0.99f);   // (small signals: 0.987 x the knob travel 0..1; at the top g = 0.987)
    const float SK = 0.75f;
    float* io[2] = {L, R};
    const int xfLen = Max(1, (int)(0.02 * sr));
    if (Tcur < 0) { Tcur = T; swCur = sw; }
    for (int i = 0; i < n; i++) {
      if (xf == 0 && (fabs(T - Tcur) > 0.5 || sw != swCur)) { Tnew = T; swNew = sw; xf = xfLen; }
      const float a = xf > 0 ? (xfLen > 1 ? 1.f - (float)(xf - 1) / (xfLen - 1) : 1.f) : 0.f;   // (0 .. 1 exactly)
      for (int c = 0; c < 2; c++) {
        auto tapAt = [&](double t, float s) { return Max(1.0, nearbyint(t * (1 - 0.5 * Max(0.f, c ? s : -s)))); };
        float back = dl[c].at(Tcur), out = dl[c].at(tapAt(Tcur, swCur));
        if (xf > 0) {
          back += a * (dl[c].at(Tnew) - back);
          out += a * (dl[c].at(tapAt(Tnew, swNew)) - out);
        }
        float v = hi.lp(io[c][i] + g * tanhf(SK * back) / SK, c);
        v -= lo.lp(v, c);
        dl[c].push(Flush(v));
        io[c][i] = out;
      }
      if (xf > 0 && --xf == 0) { Tcur = Tnew; swCur = swNew; }
    }
  }
  void reset() override { dl[0].clear(); dl[1].clear(); lo.clear(); hi.clear(); Tcur = -1; xf = 0; }
};

struct FxChorusDsp : FxDsp {   // chorus and flanger: modulated delay, dry + wet; Spread pans the two wet voices
  DelayLine dl[2];
  double ph = 0;
  bool flanger;
  FxChorusDsp(double s, bool fl) : flanger(fl) { sr = s; dl[0].init((int)(s * 0.06)); dl[1].init((int)(s * 0.06)); }
  void process(float* L, float* R, int n, const float* p, double) override {
    float rate = p[flanger ? 0 : 1];
    float spread = Clamp(p[flanger ? 4 : 2], 0.f, 1.f);
    double inc = rate / sr;
    float* io[2] = {L, R};
    float gs = 0.5f + 0.5f * spread, go = 0.5f - 0.5f * spread;
    for (int i = 0; i < n; i++) {
      ph += inc;
      if (ph >= 1) ph -= 1;
      float wet[2], dry[2];
      for (int c = 0; c < 2; c++) {
        double off = flanger ? (c ? p[3] / 360.0 : 0) : (c ? 0.25 : 0);
        double lfo = sin(kTwoPi * (ph + off));
        double ms;
        float fb = 0;
        if (flanger) { ms = Max(0.05, p[5] + p[2] * p[5] * 0.95 * lfo); fb = Clamp(p[1], 0.f, 1.f) * 0.95f; }
        else ms = 12 + 8 * p[0] * lfo;
        float x = io[c][i];
        float w = dl[c].at(ms * 0.001 * sr);
        dl[c].push(Flush(x + fb * w));
        wet[c] = w;
        dry[c] = x;
      }
      L[i] = (dry[0] + wet[0] * gs + wet[1] * go) * 0.6f;
      R[i] = (dry[1] + wet[1] * gs + wet[0] * go) * 0.6f;
    }
  }
  void reset() override { dl[0].clear(); dl[1].clear(); ph = 0; }   // (10.74: the LFO from its start - an export is the same each time)
};

struct FxPhaser : FxDsp {
  float st[2][8] = {}, fb[2] = {0, 0};
  double ph = 0;
  FxPhaser(double s) { sr = s; }
  void process(float* L, float* R, int n, const float* p, double) override {
    int mode = Clamp((int)lroundf(p[1]), 0, 7);
    int stages = 2 + 2 * (mode / 2);
    float sign = (mode & 1) ? -1.f : 1.f;
    float drive = p[4] <= -199.f ? 0.f : DbG(p[4]);
    double centre = 1000.0 * pow(2.0, p[0] / 12.0);
    double inc = p[2] / sr;
    float* io[2] = {L, R};
    for (int i = 0; i < n; i++) {
      ph += inc;
      if (ph >= 1) ph -= 1;
      for (int c = 0; c < 2; c++) {
        double lfo = sin(2 * 3.14159265358979 * (ph + (c ? 0.25 : 0)));
        double f = Clamp(centre * pow(2.0, 2.0 * p[3] * lfo), 20.0, sr * 0.45);
        double t = tan(3.14159265358979 * f / sr);
        float a = (float)((t - 1) / (t + 1));
        float x = io[c][i];
        float y = tanhf(x * drive) + sign * fb[c] * p[5] * 2;   // 9.29: the +/- is the feedback's polarity
        for (int k = 0; k < stages; k++) {
          float o = a * y + st[c][k];
          st[c][k] = Flush(y - a * o);
          y = o;
        }
        fb[c] = Flush(y);
        io[c][i] = (x + y) * 0.5f;
      }
    }
  }
  void reset() override { memset(st, 0, sizeof(st)); fb[0] = fb[1] = 0; ph = 0; }   // (10.74: and the LFO)
};

struct FxFilterDsp : FxDsp {   // 10.90: as designed - HP 3-pole (a 2-pole state-variable HP, q 1, and a 1-pole HP), LP 2-pole Butterworth
  Svf2 sv;
  double p1 = 0, hx[2] = {0, 0}, hy[2] = {0, 0};
  BiquadT<double> lp;
  float fl = -1, fh = -1;
  FxFilterDsp(double s) { sr = s; }
  static void hpCoefs(double sr, double hz, double* f, double* p) {
    hz = fmin(hz, sr * 0.15);   // (the knob stops at 1 kHz; this keeps the q 1 state-variable stage stable at any rate: f^2 + 2f < 4)
    *f = 2 * sin(0.5 * kTwoPi * hz / sr); *p = exp(-kTwoPi * hz / sr);
  }
  void update(const float* p) {
    if (p[0] != fl) { fl = p[0]; lp.set(0, sr, fl, 0.7071067811865476); }
    if (p[1] != fh) { fh = p[1]; hpCoefs(sr, fh, &sv.f, &p1); sv.q = 1; }
  }
  void process(float* L, float* R, int n, const float* p, double) override {
    update(p);
    bool on_h = p[2] > 0.5f, on_l = p[3] > 0.5f;
    float* io[2] = {L, R};
    for (int c = 0; c < 2; c++)
      for (int i = 0; i < n; i++) {
        double x = io[c][i];
        if (on_h) {
          double l, b, h;
          sv.run(x, c, &l, &b, &h);
          double y = h - hx[c] + p1 * hy[c];   // 1-pole HP: (1 - z^-1) / (1 - p z^-1)
          hx[c] = h; hy[c] = Flush(y); x = y;
        }
        if (on_l) x = lp.run((float)x, c);
        io[c][i] = (float)x;
      }
  }
  float response(const float* p, float hz) override {
    double m = 1, w = kTwoPi * hz / sr;
    if (p[2] > 0.5f) {
      double f, pp, re, im;
      hpCoefs(sr, p[1], &f, &pp);
      Svf2::resp(f, 1, w, 0, 0, 1, &re, &im);
      double c = cos(w), s = sin(w), dr = 1 - pp * c, di = pp * s;   // 1-pole: |1 - z^-1| / |1 - p z^-1|
      m *= sqrt(re * re + im * im) * sqrt((1 - c) * (1 - c) + s * s) / sqrt(dr * dr + di * di);
    }
    if (p[3] > 0.5f) { BiquadT<double> t; t.set(0, sr, p[0], 0.7071067811865476); m *= t.mag(sr, hz); }
    return (float)m;
  }
  void reset() override { sv.clear(); lp.clear(); hx[0] = hx[1] = hy[0] = hy[1] = 0; }
};

static inline float Shape(int algo, float x) {
  switch (algo) {
    case 0: return x >= 0 ? 1.f - expf(-x) : -(1.f - expf(x * 1.3f)) / 1.3f * 1.15f;   // diode: soft, asymmetric
    case 1: return tanhf(x);                                                          // OTA
    case 2: return Clamp(x * (1.5f - 0.5f * x * x / (1 + fabsf(x) * fabsf(x) * 0.5f)), -1.f, 1.f);   // op-amp: harder
    default: return x > 0 ? tanhf(x) : 0.f;                                          // half-rect
  }
}
// 10.93: the Distortion as designed (measured): Low Cut (a one-pole high pass) and Hi Cut (a one-pole low pass) before the
// stage, Drive (0 .. +50 dB, as measured on its knob), the Type's curve (tabled on log10(1 + |v|), each side), Tone (a
// one-pole low pass) after it; Clean adds back what Low Cut / Hi Cut took away, at its level. The one-poles are the simple
// kind (y += a (x - y)).
static const float kDistDiodeP[105] = {0, 0.060777, 0.12502, 0.19246, 0.26309, 0.33589, 0.41037, 0.48063, 0.53923, 0.58381, 0.61685, 0.6425, 0.66346, 0.67869, 0.69294, 0.70525, 0.71681, 0.72691, 0.73442, 0.74268, 0.75139, 0.75966, 0.76729, 0.77493, 0.78169, 0.78891, 0.79539, 0.80203, 0.80813, 0.81406, 0.8201, 0.82582, 0.83116, 0.8366, 0.8402, 0.84555, 0.85067, 0.85631, 0.86093, 0.86553, 0.87081, 0.87543, 0.87949, 0.8849, 0.88911, 0.89414, 0.89868, 0.90349, 0.90742, 0.91194, 0.91629, 0.92097, 0.92523, 0.92921, 0.93411, 0.93817, 0.94253, 0.94667, 0.9509, 0.95509, 0.95918, 0.96239, 0.96214, 0.96218, 0.9622, 0.96204, 0.9621, 0.96201, 0.96224, 0.96201, 0.96221, 0.9622, 0.96232, 0.96189, 0.96189, 0.96212, 0.96189, 0.96211, 0.96179, 0.96182, 0.96181, 0.9618, 0.96205, 0.96201, 0.96201, 0.96174, 0.96186, 0.96199, 0.96198, 0.96197, 0.96146, 0.9617, 0.96172, 0.96197, 0.96195, 0.9617, 0.96199, 0.96198, 0.96185, 0.96185, 0.96185, 0.96185, 0.96185, 0.96185, 0.96185};
static const float kDistDiodeN[105] = {0, 0.059786, 0.12298, 0.18979, 0.25992, 0.33261, 0.40691, 0.47916, 0.54268, 0.59339, 0.62883, 0.65337, 0.67271, 0.68663, 0.69883, 0.71041, 0.72054, 0.73064, 0.73801, 0.74578, 0.75416, 0.76257, 0.76972, 0.77689, 0.78376, 0.79063, 0.79697, 0.80351, 0.80954, 0.8155, 0.82111, 0.8265, 0.8319, 0.83711, 0.84099, 0.84598, 0.85103, 0.85613, 0.86112, 0.86625, 0.87075, 0.87559, 0.88039, 0.88518, 0.88966, 0.8939, 0.89895, 0.90333, 0.90739, 0.91178, 0.91597, 0.92017, 0.92473, 0.9289, 0.93297, 0.93775, 0.94199, 0.94619, 0.95008, 0.95379, 0.95867, 0.96158, 0.9616, 0.96172, 0.9614, 0.96164, 0.96171, 0.96172, 0.96175, 0.96177, 0.96176, 0.9615, 0.96179, 0.96179, 0.96171, 0.96186, 0.96186, 0.96162, 0.9619, 0.96163, 0.96189, 0.96189, 0.96178, 0.96192, 0.96193, 0.96195, 0.96196, 0.96167, 0.9618, 0.96166, 0.96222, 0.96207, 0.96194, 0.9619, 0.96163, 0.96193, 0.96177, 0.96188, 0.96187, 0.96187, 0.96187, 0.96187, 0.96187, 0.96187, 0.96187};
static const float kDistOtaP[105] = {0, 0.065936, 0.13412, 0.204, 0.27494, 0.34598, 0.41796, 0.48867, 0.55267, 0.61553, 0.67361, 0.72642, 0.77321, 0.81423, 0.84933, 0.87906, 0.90372, 0.92363, 0.93907, 0.94878, 0.9594, 0.96715, 0.97312, 0.97734, 0.98051, 0.98275, 0.98469, 0.98618, 0.98727, 0.98975, 0.99119, 0.99248, 0.99349, 0.99429, 0.99556, 0.9964, 0.99729, 0.9985, 0.99877, 0.99956, 1.0001, 0.99432, 0.99465, 0.99683, 0.99644, 0.99872, 0.99897, 1.001, 0.99947, 1.0002, 1.0003, 1.0017, 1.0021, 1.0022, 1.0035, 1.004, 1.0042, 1.004, 1.0042, 1.0044, 1.0045, 1.0055, 1.0053, 1.0058, 1.006, 1.0059, 1.006, 1.0064, 1.0065, 1.0065, 1.0066, 1.0057, 1.0063, 1.0057, 1.0058, 1.0069, 1.0071, 1.0075, 1.0067, 1.0067, 1.0069, 1.0072, 1.0077, 1.0075, 1.0076, 1.0074, 1.0075, 1.0077, 1.0077, 1.0077, 1.0071, 1.0074, 1.0074, 1.0077, 1.0078, 1.0075, 1.0078, 1.0078, 1.0077, 1.0077, 1.0077, 1.0077, 1.0077, 1.0077, 1.0077};
static const float kDistOtaN[105] = {0, 0.060079, 0.12306, 0.19147, 0.26079, 0.33217, 0.40584, 0.47884, 0.55374, 0.62425, 0.68969, 0.751, 0.80703, 0.85287, 0.89337, 0.92561, 0.95285, 0.97473, 0.98162, 0.99026, 1.0021, 1.0119, 1.0178, 1.0221, 1.0253, 1.0265, 1.0275, 1.0273, 1.0259, 1.0252, 1.0239, 1.0231, 1.0215, 1.021, 1.0199, 1.0195, 1.0186, 1.0181, 1.0174, 1.0169, 1.0161, 1.0222, 1.0208, 1.0203, 1.0199, 1.0179, 1.0182, 1.0174, 1.016, 1.015, 1.0143, 1.0135, 1.0142, 1.0129, 1.0125, 1.0132, 1.0129, 1.0122, 1.012, 1.011, 1.0117, 1.0113, 1.0112, 1.0111, 1.0104, 1.0106, 1.0103, 1.0101, 1.0098, 1.0097, 1.0097, 1.01, 1.0107, 1.0096, 1.0095, 1.0095, 1.0097, 1.0084, 1.0093, 1.0088, 1.0092, 1.0091, 1.0089, 1.0089, 1.0088, 1.0088, 1.0088, 1.0085, 1.0086, 1.0084, 1.009, 1.0088, 1.0087, 1.0087, 1.0084, 1.0086, 1.0085, 1.0086, 1.0086, 1.0086, 1.0086, 1.0086, 1.0086, 1.0086, 1.0086};
static const float kDistOpP[105] = {0, 0.062361, 0.12999, 0.20148, 0.27565, 0.35424, 0.44095, 0.53085, 0.62525, 0.72684, 0.83396, 0.94803, 0.99057, 0.99453, 0.99438, 0.99475, 0.99481, 0.99481, 0.99509, 0.99479, 0.99409, 0.9948, 0.9948, 0.99508, 0.99381, 0.99452, 0.99452, 0.99466, 0.9948, 0.99437, 0.99494, 0.9948, 0.99452, 0.99466, 0.99494, 0.9948, 0.9948, 0.99508, 0.99508, 0.9948, 0.9948, 0.99437, 0.99409, 0.9948, 0.9948, 0.99594, 0.99437, 0.99622, 0.99484, 0.99488, 0.9947, 0.99554, 0.99536, 0.99482, 0.99536, 0.99522, 0.99579, 0.99509, 0.99509, 0.99496, 0.9948, 0.99522, 0.99508, 0.99508, 0.99507, 0.99464, 0.99507, 0.99508, 0.99509, 0.99509, 0.9951, 0.99496, 0.99524, 0.99438, 0.99424, 0.99509, 0.99509, 0.99537, 0.99452, 0.99437, 0.99451, 0.99479, 0.99522, 0.99493, 0.99507, 0.99478, 0.99492, 0.99506, 0.99506, 0.99505, 0.99448, 0.99476, 0.99476, 0.99503, 0.99503, 0.99474, 0.99502, 0.99501, 0.99487, 0.99487, 0.99487, 0.99487, 0.99487, 0.99487, 0.99487};
static const float kDistOpN[105] = {0, 0.062985, 0.13044, 0.20105, 0.2756, 0.35554, 0.43908, 0.5298, 0.6266, 0.7277, 0.83445, 0.94792, 0.99142, 0.99453, 0.99453, 0.99509, 0.99481, 0.9948, 0.9948, 0.99437, 0.99508, 0.99494, 0.99409, 0.99395, 0.99395, 0.99536, 0.9947, 0.99423, 0.99451, 0.99423, 0.9948, 0.99451, 0.99423, 0.9948, 0.99451, 0.99451, 0.9948, 0.99479, 0.99508, 0.99508, 0.99479, 0.99352, 0.9948, 0.99437, 0.99664, 0.99508, 0.99475, 0.99593, 0.99493, 0.99508, 0.99494, 0.99437, 0.99565, 0.99423, 0.99479, 0.99475, 0.99508, 0.99508, 0.9948, 0.99451, 0.99508, 0.99479, 0.99506, 0.99507, 0.99479, 0.99507, 0.99507, 0.99508, 0.99508, 0.99509, 0.99509, 0.99438, 0.99537, 0.99466, 0.9948, 0.99508, 0.99537, 0.99423, 0.99522, 0.99479, 0.99522, 0.99522, 0.99507, 0.99507, 0.99507, 0.99506, 0.99506, 0.99477, 0.99491, 0.99477, 0.99533, 0.99519, 0.99504, 0.99504, 0.99475, 0.99503, 0.99488, 0.99502, 0.99501, 0.99501, 0.99501, 0.99501, 0.99501, 0.99501, 0.99501};
static inline float DistTab(const float* P, const float* N, float v) {
  float a = log10f(1.f + fabsf(v)) * (104.f / 2.6f);
  const float* T = v >= 0 ? P : N;
  if (!(a < 104.f)) return v != v ? 0.f : copysignf(T[104], v);
  int i = (int)a;
  if (i == 0) {   // (below the first point: slope 1 up to |v| = 0.02, as the small-signal gain measures, then on to it)
    const float v1 = 0.05925373f;   // (10^(2.6 / 104) - 1)
    float u = fabsf(v);
    return copysignf(u <= 0.02f ? u : 0.02f + (u - 0.02f) * (T[1] - 0.02f) / (v1 - 0.02f), v);
  }
  return copysignf(T[i] + (a - (float)i) * (T[i + 1] - T[i]), v);
}
struct FxDistortion : FxDsp {
  float zl[2] = {0, 0}, zh[2] = {0, 0}, zt[2] = {0, 0}, zr[2] = {0, 0};
  FxDistortion(double s) { sr = s; }
  float Coef(float f) const { return (float)(1.0 - exp(-kTwoPi * f / sr)); }
  void process(float* L, float* R, int n, const float* p, double) override {
    float aT = Coef(p[0]), aH = Coef(p[5]), aL = Coef(p[4]);   // (the knobs' Hz, 20 .. 18000 on a log travel - as measured)
    float g = DbG(p[1]);   // (Drive's dB, as its knob shows - measured: 0, 11.9, 20.1 ... 49.9 dB small-signal gain)
    float cl = p[2] <= -199.f ? 0.f : DbG(p[2]);
    int type = Clamp((int)lroundf(p[3]), 0, 3);
    float aR = Coef(2.5f);   // (Half-rect: its own 2.5 Hz DC block)
    float* io[2] = {L, R};
    for (int i = 0; i < n; i++)
      for (int c = 0; c < 2; c++) {
        float x = io[c][i];
        if (!(fabsf(x) <= 1e6f)) x = 0.f;   // (a stray inf / NaN must not stick in a filter)
        zl[c] = Flush(zl[c] + aL * (x - zl[c]));
        float b = x - zl[c];                               // Low Cut
        zh[c] = Flush(zh[c] + aH * (b - zh[c]));           // Hi Cut
        float v = zh[c] * g, w;
        // (Half-rect: the Op-amp's half x 1.1; below 0 it stops at -0.01. Its DC block runs on every Type, so a switch
        // back to Half-rect has no stale offset - it thumped)
        float r = v > 0 ? 1.1f * DistTab(kDistOpP, kDistOpN, v) : Max(v, -0.01f);
        zr[c] = Flush(zr[c] + aR * (r - zr[c]));
        switch (type) {
          case 0: w = DistTab(kDistDiodeP, kDistDiodeN, v); break;
          case 1: w = DistTab(kDistOtaP, kDistOtaN, v); break;
          case 2: w = DistTab(kDistOpP, kDistOpN, v); break;
          default: w = r - zr[c];
        }
        zt[c] = Flush(zt[c] + aT * (w - zt[c]));           // Tone
        io[c][i] = zt[c] + cl * (x - zh[c]);              // Clean: what Low Cut / Hi Cut took away
      }
  }
  void reset() override { for (int c = 0; c < 2; c++) zl[c] = zh[c] = zt[c] = zr[c] = 0; }
};

// 10.94: the Bit Crusher as designed (measured): Low Cut / Hi Cut (simple one-poles, as the Distortion's) before it, Drive
// (dB), a soft curve (L tanh((|v| / L)^p)^(1 / p), L 1.0011, p 1.338, fitted -31.6 dB), a sample-and-hold at twice the
// Frequency knob's Hz, Bits as a rounding step of 2^-bits (continuous, 16 .. 1), then Tone (a simple one-pole low pass).
struct FxBitCrush : FxDsp {
  float zl[2] = {0, 0}, zh[2] = {0, 0}, zt[2] = {0, 0}, hold[2] = {0, 0};
  double ph = 1;
  FxBitCrush(double s) { sr = s; }
  float Coef(float f) const { return (float)(1.0 - exp(-kTwoPi * Min((double)f, sr * 0.49) / sr)); }
  void process(float* L, float* R, int n, const float* p, double) override {
    float aH = Coef(p[1]), aT = Coef(p[3]), aL = Coef(p[4]);
    float drive = p[0] <= -199.f ? 0.f : DbG(p[0]);
    double rate = Min(2.0 * p[2] / sr, 1.0);
    float q = powf(2.f, Clamp(p[5], 1.f, 16.f));
    float* io[2] = {L, R};
    for (int i = 0; i < n; i++) {
      ph += rate;
      bool take = ph >= 1.0;
      if (take) ph -= floor(ph);
      for (int c = 0; c < 2; c++) {
        float x = io[c][i];
        if (!(fabsf(x) <= 1e6f)) x = 0.f;
        zl[c] = Flush(zl[c] + aL * (x - zl[c]));
        float b = x - zl[c];
        zh[c] = Flush(zh[c] + aH * (b - zh[c]));
        float u = fabsf(zh[c] * drive) * (1.f / 1.0011f);
        float w = copysignf(1.0011f * powf(tanhf(powf(u, 1.338f)), 1.f / 1.338f), zh[c]);
        if (take) hold[c] = roundf(w * q) / q;
        zt[c] = Flush(zt[c] + aT * (hold[c] - zt[c]));
        io[c][i] = zt[c];
      }
    }
  }
  void reset() override { for (int c = 0; c < 2; c++) zl[c] = zh[c] = zt[c] = hold[c] = 0; ph = 1; }
  void retrig() override { ph = 1; }   // 10.94: (the sampling clock starts over on a hit)
};

// 10.92: the Channel Compressor as designed (measured, fitted to the reference within about 0.5 dB): a feed-forward
// compressor on the CompCore. Per Ratio button: threshold (dB, after Input), slope, soft knee and the gain it adds; a
// one-pole 35 Hz high pass in the path (15 Hz on Nuke!). Attack 0..1 = 0 .. 1.57 ms, Release 0..1 = 31 ms .. 2.3 s
// (on Release^0.846, log-spaced); a quick 0.5 ms RMS detector.
// (The Ratio buttons are nominal: the measured ratios are about 3.1, 4.2, 5.3, 8.6 and 7.7 : 1.)
struct FxComp : FxDsp {
  CompCore cc;
  float key[3] = {-1, -1, -1};
  FxComp(double s) { sr = s; cc.sr = s; }
  void process(float* L, float* R, int n, const float* p, double) override {
    static const float kSt[5][4] = {{-14.827f, 0.680f, -2.709f, 0.818f}, {-15.478f, 0.761f, 1.216f, 0.644f}, {-14.852f, 0.812f, 2.753f, 0.357f},
                                    {-11.803f, 0.884f, 2.867f, 0.379f}, {-26.826f, 0.870f, -2.701f, 12.301f}};
    int rk = Clamp((int)lroundf(p[2]), 0, 4);
    // (the knobs' travel 0..1, back from their shown times: Attack 0.02 .. 1.2 ms, Release 50 .. 1200 ms, both log)
    float a = Clamp(logf(Max(p[3], 1e-4f) / 0.02f) / logf(60.f), 0.f, 1.f), r = Clamp(logf(Max(p[4], 1e-3f) / 50.f) / logf(24.f), 0.f, 1.f);
    if (key[0] != rk || key[1] != a || key[2] != r) {
      key[0] = (float)rk; key[1] = a; key[2] = r;
      double ta = exp(-57.44 + (-6.455 + 57.44) * a), tr = exp(-3.4567 + (0.8364 + 3.4567) * pow(r, 0.846));
      cc.setTimes(ta, tr, ta * exp(14.4992), exp(-11.0591), 0.0492f, exp(-7.5919));
      cc.thr = kSt[rk][0]; cc.slope = kSt[rk][1]; cc.knee = kSt[rk][2];
      cc.setHp(rk == 4 ? 15.0 : 35.0);
    }
    float inG = DbG(p[0]), outG = DbG(p[1] + kSt[rk][3]), maxGr = 0;
    for (int i = 0; i < n; i++) {
      float l = cc.hpRun(L[i] * inG, 0), r2 = cc.hpRun(R[i] * inG, 1);
      float g = cc.gain(l, r2) * outG;
      L[i] = l * g;
      R[i] = r2 * g;
      maxGr = Max(maxGr, cc.grDb());
    }
    gr = maxGr;
  }
  void reset() override { cc.clear(); }
};

// 10.92: the Noise Gate as designed (measured): it opens while the signal's peaks reach the threshold - the knob's
// Threshold reads -95 .. 0 dB, but the level it opens at is (measured, sine peaks) -38.6 dB at 0, -22.5 at 0.05, -18.5 at
// 0.1, -13.5 at 0.2, -9.5 at 0.3, -5.5 at 0.5, -2.5 at 0.7, -0.5 at 0.9 and +0.5 at the top; Hysteresis changes
// nothing (as designed: every value measured gives the same output, sample for sample). The gain glides open with 0.169 x Attack and shut with 0.236 x Release (as time constants),
// after Hold x 5.44; LPF sets how far it shuts: the closed gain is 1 - LPF (at 100 % silence).
struct FxGateDsp : FxDsp {
  float g = 0;
  int holdLeft = 0;
  bool open = false;
  FxGateDsp(double s) { sr = s; }
  static float OpenDb(float k) {
    static const float kk[10] = {0, 0.025f, 0.05f, 0.1f, 0.2f, 0.3f, 0.5f, 0.7f, 0.9f, 1};
    static const float vv[10] = {-38.6f, -27.4f, -22.5f, -18.5f, -13.5f, -9.5f, -5.5f, -2.5f, -0.5f, 0.54f};
    k = Clamp(k, 0.f, 1.f);
    int i = 0;
    while (i < 8 && k > kk[i + 1]) i++;
    return vv[i] + (vv[i + 1] - vv[i]) * (k - kk[i]) / (kk[i + 1] - kk[i]) - 0.37f;
  }
  static float KnobOf(float shownDb);   // (the Threshold knob's travel, back from its shown dB)
  void process(float* L, float* R, int n, const float* p, double) override {
    float thO = DbG(OpenDb(KnobOf(p[1]))), thC = thO;   // (Hysteresis p[4]: no effect, as designed)
    float at = TimeCoef(sr, p[0] * 0.1693), rt = TimeCoef(sr, p[5] * 0.2359);
    int hold = (int)(p[2] * 5.44 * 0.001 * sr);
    float floorG = 1.f - Clamp(p[3], 0.f, 1.f);
    for (int i = 0; i < n; i++) {
      float k = Max(fabsf(L[i]), fabsf(R[i]));
      if (!open && k >= thO) { open = true; holdLeft = hold; }
      else if (open) {
        if (k >= thC) holdLeft = hold;
        else if (--holdLeft <= 0) open = false;
        holdLeft = Min(holdLeft, hold);   // (a shorter Hold takes effect at once)
      }
      float t = open ? 1.f : floorG;
      g += (t > g ? at : rt) * (t - g);
      L[i] *= g;
      R[i] *= g;
    }
    gr = g < 1e-5f ? 100.f : -GainDb(g);
  }
  void reset() override { g = 0; open = false; holdLeft = 0; }
};

float FxGateDsp::KnobOf(float shownDb) { return FxToNorm(FxInfo(FX_GATE).p[1], shownDb); }

// 10.92: the Limiter as designed (measured): a clipper with no memory, y = Post x shape(Pre x x). Hardness sets where the
// curve leaves the straight line: the knee k = 1 - 1 / (1 + (Hardness / 0.1)^3.17); under k the signal passes untouched,
// above it a tanh rounds it into the ceiling (1.0): y = k + (1 - k) tanh((|x| - k) / (1 - k)). Hardness 0 is a plain tanh,
// from about 0.4 up it is a hard clip at 0 dBFS.
struct FxLimiterDsp : FxDsp {
  FxLimiterDsp(double s) { sr = s; }
  static float Knee(float h) { h = Clamp(h, 0.f, 1.f); return 1.f - 1.f / (1.f + powf(h / 0.1f, 3.17f)); }
  static float Shape(float v, float k) {
    float a = fabsf(v);
    if (a <= k) return v;
    float r = k >= 0.99999f ? 1.f : k + (1 - k) * tanhf((a - k) / (1 - k));
    return copysignf(r, v);
  }
  void process(float* L, float* R, int n, const float* p, double) override {
    float pre = DbG(p[0]), post = p[2] <= -199.f ? 0.f : DbG(p[2]);
    float k = Knee(p[1]), inPk = 0, outPk = 0;
    for (int i = 0; i < n; i++) {
      float l = L[i] * pre, r = R[i] * pre, yl = Shape(l, k), yr = Shape(r, k);
      inPk = Max(inPk, Max(fabsf(l), fabsf(r)));
      outPk = Max(outPk, Max(fabsf(yl), fabsf(yr)));
      L[i] = yl * post;
      R[i] = yr * post;
    }
    gr = inPk > 1e-6f && outPk > 1e-9f ? Max(0.f, GainDb(inPk / outPk)) : 0.f;   // (the meter: how far the peaks were rounded)
  }
};

// 10.89: both bells run at twice the sample rate (Os2), as designed (the top bells widen like that)
struct FxPeq : FxDsp {
  BiquadT<double> lo, hi;   // (double: at twice the rate a low bell's float coefficients drift)
  Os2 os[2];
  DryAlign dry;
  float k[6] = {-1, -1, -1, -1, -1, -1};
  FxPeq(double s) { sr = s; }
  static void design(BiquadT<double>& lo, BiquadT<double>& hi, double sr, const float* p) {
    lo.set(9, sr * 2, p[0], p[2], p[1]);
    hi.set(9, sr * 2, p[3], p[5], p[4]);
  }
  void update(const float* p) {
    if (memcmp(k, p, sizeof k)) { memcpy(k, p, sizeof k); design(lo, hi, sr, p); }
  }
  void process(float* L, float* R, int n, const float* p, double) override {
    update(p);
    float* io[2] = {L, R};
    for (int c = 0; c < 2; c++)
      for (int i = 0; i < n; i++) {
        float a, b;
        os[c].up(io[c][i], a, b);
        a = hi.run(lo.run(a, c), c);
        b = hi.run(lo.run(b, c), c);
        io[c][i] = os[c].down(a, b);
      }
  }
  // (designed into its own filters: the display must not touch the ones the audio thread is running)
  float response(const float* p, float hz) override { BiquadT<double> a, b; design(a, b, sr, p); return a.mag(sr * 2, hz) * b.mag(sr * 2, hz); }
  bool aligns() const override { return true; }
  void alignDry(float* L, float* R, int n, int which) override { dry.run(L, R, n, which); }
  void reset() override { lo.clear(); hi.clear(); os[0].clear(); os[1].clear(); dry.clear(); }
};

// 8-line feedback delay network with input diffusion
struct FxReverbDsp : FxDsp {
  static const int N = 8;
  DelayLine line[N], pre[2], ap[4];
  float lp[N] = {};
  float apg = 0.6f;
  float dC[N] = {-1, -1, -1, -1, -1, -1, -1, -1};   // 10.72: Room Size / Pre Delay glide (see GlideK)
  double erC[8] = {-1, -1, -1, -1, -1, -1, -1, -1}, preC = -1;
  FxReverbDsp(double s) {
    sr = s;
    for (int i = 0; i < N; i++) line[i].init((int)(s * 0.25));
    pre[0].init((int)(s * 0.36)); pre[1].init((int)(s * 0.36));
    for (int i = 0; i < 4; i++) ap[i].init((int)(s * 0.03));
  }
  void process(float* L, float* R, int n, const float* p, double) override {
    static const float base[N] = {0.0297f, 0.0371f, 0.0411f, 0.0437f, 0.0503f, 0.0571f, 0.0617f, 0.0683f};
    // 9.29: Early = the early reflections (taps after the predelay), Late = the tail
    static const float erT[8] = {0.0043f, 0.0087f, 0.0131f, 0.0179f, 0.0223f, 0.0271f, 0.0337f, 0.0419f};
    static const float erG[8] = {0.85f, -0.72f, 0.64f, 0.55f, -0.47f, 0.40f, 0.33f, -0.27f};
    float early = Clamp(p[6], 0.f, 1.f), late = Clamp(p[7], 0.f, 1.f);
    static const float apl[4] = {0.0047f, 0.0036f, 0.0127f, 0.0093f};
    float size = 0.35f + 1.9f * p[0];
    float rt60 = 0.25f * powf(48.f, p[2]);   // 0.25 .. 12 s
    float dampHz = 20000.f * powf(0.05f, p[4]);
    float dampAmt = p[3];
    float lc = OnePoleCoef(sr, dampHz);
    float diff = 0.25f + 0.5f * p[1];
    double preS = Max(1.0, (double)p[5] * 0.25 * sr);
    float d[N], g[N];
    for (int i = 0; i < N; i++) {
      d[i] = Min((float)(line[i].mask - 4), (float)(base[i] * size * sr));
      g[i] = powf(10.f, -3.f * d[i] / (float)sr / rt60);
    }
    double erS[8];
    for (int k = 0; k < 8; k++) erS[k] = Min((double)(pre[0].mask - 4), preS + erT[k] * size * sr);
    const double gk = GlideK(sr);
    const float gkf = (float)gk;
    for (int i = 0; i < n; i++) {
      for (int k = 0; k < 8; k++) GlideTo(erC[k], erS[k], gk);
      for (int k = 0; k < N; k++) GlideTo(dC[k], d[k], gkf);
      GlideTo(preC, preS, gk);
      pre[0].push(L[i]); pre[1].push(R[i]);
      float eL = 0, eR = 0;
      if (early > 0)
        for (int k = 0; k < 8; k++) {
          float a = pre[0].at(erC[k]), b = pre[1].at(erC[k]);
          if (k & 1) { eL += erG[k] * b; eR += erG[k] * a; } else { eL += erG[k] * a; eR += erG[k] * b; }
        }
      float x = (pre[0].at(preC) + pre[1].at(preC)) * 0.5f;
      for (int a = 0; a < 4; a++) {   // diffusion
        float dd = ap[a].at(apl[a] * sr);
        float v = x + diff * dd;
        ap[a].push(Flush(v));
        x = dd - diff * v;
      }
      float o[N], s = 0;
      for (int k = 0; k < N; k++) { o[k] = line[k].at(dC[k]); s += o[k]; }
      s *= 2.f / N;   // Householder feedback
      float outL = 0, outR = 0;
      for (int k = 0; k < N; k++) {
        float v = (o[k] - s) * g[k];
        lp[k] += lc * (v - lp[k]);
        v = v + dampAmt * (lp[k] - v);
        line[k].push(Flush(v + (k & 1 ? x : -x) * 0.35f));
        if (k & 1) outR += o[k]; else outL += o[k];
      }
      L[i] = outL * 0.35f * late + eL * 0.3f * early;
      R[i] = outR * 0.35f * late + eR * 0.3f * early;
    }
  }
  void reset() override {
    for (int i = 0; i < N; i++) { line[i].clear(); lp[i] = 0; }
    pre[0].clear(); pre[1].clear();
    for (int i = 0; i < 4; i++) ap[i].clear();
    for (int i = 0; i < N; i++) dC[i] = -1;
    for (int i = 0; i < 8; i++) erC[i] = -1;
    preC = -1;
  }
};

FxDsp* FxCreate(int type, double sr) {
  FxDsp* d = nullptr;
  switch (type) {
    case FX_GAIN: d = new FxGain(); break;
    case FX_DELAY: d = new FxDelay(sr); break;
    case FX_CHORUS: d = new FxChorusDsp(sr, false); break;
    case FX_FLANGER: d = new FxChorusDsp(sr, true); break;
    case FX_PHASER: d = new FxPhaser(sr); break;
    case FX_FILTER: d = new FxFilterDsp(sr); break;
    case FX_DISTORTION: d = new FxDistortion(sr); break;
    case FX_BITCRUSH: d = new FxBitCrush(sr); break;
    case FX_CHCOMP: d = new FxComp(sr); break;
    case FX_GATE: d = new FxGateDsp(sr); break;
    case FX_LIMITER: d = new FxLimiterDsp(sr); break;
    case FX_PEQ: d = new FxPeq(sr); break;
    case FX_REVERB: d = new FxReverbDsp(sr); break;
    default: d = FxCreateDev(type, sr); break;   // 9.29: the rest (fxdev.cpp)
  }
  if (!d) return nullptr;
  d->type = type;
  d->sr = sr;
  return d;
}

// ---------------------------------------------------------------- slots and chains
FxUserDefault gFxUserDef[FX_TYPES];

// 9.76: a new device's Mix as designed own defaults (9.55: a new Delay mixes 30 % in, a Hall Reverb 20 %)
static float FxDefaultMix(int type) {
  switch (type) {
    case FX_AMBER: return 0.235f;
    case FX_ANALOGRM: return 0.335f;
    case FX_BLOOM: return 0.34f;
    case FX_HALL: return 0.2097f;
    case FX_INVERSE: return 0.11f;
    case FX_PLATE: return 0.1698f;
    case FX_ROOM: return 0.2097f;
    case FX_BUSCOMP: case FX_FMORPH: case FX_DRUMDYN: case FX_ENHANCER: case FX_FLANGER: case FX_HILO: case FX_PHASEMOD: case FX_PHASER:
      return 0.5f;
    case FX_DELAY: return 0.3f;
    case FX_REVERB: return 0.285f;
    case FX_TINCAN: return 0.15f;
    default: return 1.f;
  }
}
void FxSlot::setDefaults() {
  const FxDef& d = FxInfo(type);
  pname[0] = 0;
  const FxUserDefault& u = gFxUserDef[(type > 0 && type < FX_TYPES) ? type : 0];
  if (type > 0 && u.set) {   // 9.29: Save as default
    for (int i = 0; i < kFxParams; i++) p[i] = i < d.nParams ? u.p[i] : 0;
    trim = u.trim; mix = u.mix; level = u.level;
    return;
  }
  for (int i = 0; i < kFxParams; i++) p[i] = i < d.nParams ? d.p[i].def : 0;
  trim = level = 1;
  mix = FxDefaultMix(type);
}

// ---- 9.29: factory presets ("k:v": t / m / o = Input / Mix / Output, a digit = the knob, a:0 = not active)
struct FxFactory { int type; const char* cat; const char* name; const char* vals; };
struct FxChainFactoryDef { const char* cat; const char* name; const char* slots; };
#include "fxpresets.inc"
static const int kNumFactory = (int)(sizeof kFactory / sizeof kFactory[0]);
static const FxFactory* FactoryAt(int type, int k) {
  for (int i = 0; i < kNumFactory; i++)
    if (kFactory[i].type == type && k-- == 0) return &kFactory[i];
  return nullptr;
}
int FxFactoryCount(int type) { int n = 0; for (int i = 0; i < kNumFactory; i++) n += kFactory[i].type == type; return n; }
const char* FxFactoryName(int type, int k) { const FxFactory* f = FactoryAt(type, k); return f ? f->name : ""; }
const char* FxFactoryCat(int type, int k) { const FxFactory* f = FactoryAt(type, k); return f ? f->cat : ""; }
static float FxClampParam(const FxParamDef& p, float v) {
  if (v <= -1e8f) return p.minInf ? p.mn : Min(p.mn, p.mx);
  return Clamp(v, Min(p.mn, p.mx), Max(p.mn, p.mx));
}
static void FxUpgradeUnits(FxSlot& s) {
  if (s.type <= 0 || s.type >= FX_TYPES) return;
  const FxDef& d = FxInfo(s.type);
  for (int i = 0; i < d.nParams; i++) s.p[i] = FxClampParam(d.p[i], FxUnitFromOld(s.type, i, s.p[i]));
}
void FxApplyValues(FxSlot& s, const char* vals, const char* name, bool oldUnits) {
  const FxDef& d = FxInfo(s.type);
  for (int i = 0; i < kFxParams; i++) s.p[i] = i < d.nParams ? d.p[i].def : 0;   // from the factory settings, not the user's defaults
  s.trim = s.level = 1;
  s.mix = FxDefaultMix(s.type);
  s.active = 1;
  for (const char* q = vals ? vals : ""; *q;) {
    while (*q == ' ') q++;
    if (!*q) break;
    char key = *q;
    const char* colon = strchr(q, ':');
    if (!colon) break;
    float v = (float)atof(colon + 1);
    if (key == 't') s.trim = Clamp(v, 0.f, 1.f);
    else if (key == 'm') s.mix = Clamp(v, 0.f, 1.f);
    else if (key == 'o') s.level = Clamp(v, 0.f, 1.f);
    else if (key == 'a') s.active = v > 0.5f;
    else {
      int i = atoi(q);
      if (i >= 0 && i < d.nParams) s.p[i] = FxClampParam(d.p[i], oldUnits ? FxUnitFromOld(s.type, i, v) : v);
    }
    q = strchr(colon, ' ');
    if (!q) break;
  }
  snprintf(s.pname, sizeof s.pname, "%s", name ? name : "");   // 9.75: shown in the header
}
void FxApplyFactory(FxSlot& s, int k) {
  const FxFactory* f = FactoryAt(s.type, k);
  if (f) FxApplyValues(s, f->vals, f->name);
}
int FxChainFactoryCount() { return (int)(sizeof kChainFactory / sizeof kChainFactory[0]); }
const char* FxChainFactoryName(int k) { return k >= 0 && k < FxChainFactoryCount() ? kChainFactory[k].name : ""; }
const char* FxChainFactoryCat(int k) { return k >= 0 && k < FxChainFactoryCount() ? kChainFactory[k].cat : ""; }
int FxChainFactory(int k, FxChainSlotDef* out) {
  if (k < 0 || k >= FxChainFactoryCount()) return 0;
  const bool own = !strcmp(kChainFactory[k].cat, "Heist");
  int n = 0;
  for (const char* q = kChainFactory[k].slots; *q && n < FxChain::kSlots;) {
    const char* bar = strchr(q, '|');
    int len = bar ? (int)(bar - q) : (int)strlen(q);
    char item[160];
    snprintf(item, sizeof item, "%.*s", Min(len, 159), q);
    char* eq = strchr(item, '=');
    char* semi = strchr(item, ';');
    const char* pre = "";
    if (eq) { *eq = 0; pre = eq + 1; }
    if (semi) *semi = 0;
    FxChainSlotDef& o = out[n];
    o.type = FxTypeByName(item);
    o.preset = -1;
    o.vals = nullptr;
    o.valsLen = 0;
    snprintf(o.pname, sizeof o.pname, "%s", pre);
    if (semi) {   // (the values follow the ';' - in the table itself, past the copy's end)
      const char* sq = (const char*)memchr(q, ';', len);
      o.vals = sq ? sq + 1 : nullptr;
      o.valsLen = sq ? (int)(q + len - (sq + 1)) : 0;
    } else {
      // a preset by name (Heist's own chains: Heist's own presets first)
      for (int pass = 0; pass < 2 && o.preset < 0; pass++)
        for (int i = 0; pre[0] && i < FxFactoryCount(o.type) && o.preset < 0; i++)
          if (!strcmp(FxFactoryName(o.type, i), pre) && (pass == 1 || !strcmp(FxFactoryCat(o.type, i), own ? "Heist" : "")))
            o.preset = i;
    }
    n++;
    q = bar ? bar + 1 : q + len;
  }
  return n;
}

int gFxGen = 0;

bool FxChain::any() const {
  if (!power) return false;
  for (int i = 0; i < kSlots; i++)
    if (s[i].active && AtomicLoad(&((FxSlot&)s[i]).dsp)) return true;
  return false;
}

// 9.76: some knobs read as designed (semitones, percent, a plain number) while their device works in its own units
// (Hz, dB ...): the values the device gets. Returns `in` when nothing changes, else `out`.
static inline float StHz(float st) { return 440.f * powf(2.f, st / 12.f); }
float FxEnhancerDepthFromOld(float v) {   // (Depth was 0 .. 100 %: the dB that gives the device the same amount)
  const FxParamDef& d = FxInfo(FX_ENHANCER).p[2];
  return v > 1e-5f ? d.mx + 20.f * log10f(Min(v, 1.f)) : d.mn;
}
// 10.89: the design's Q at five knob positions (0, 1/4, 1/2, 3/4, 1), in between geometrically
static const float kQPeq[5] = {1.72f, 1.17f, 0.80f, 0.55f, 0.39f};
static const float kQVariBell[5] = {0.50f, 1.37f, 2.19f, 2.96f, 3.68f};
static float MeasuredQ(const float* q, float t) {
  t = Clamp(t, 0.f, 1.f) * 4;
  int i = Min((int)t, 3);
  return q[i] * powf(q[i + 1] / q[i], t - i);
}
const float* FxDspUnits(int type, const float* in, float* out) {
  // a gain knob at its -oo end reaches the devices as -1000 dB (they test for <= -199 dB: silent)
  bool copied = false;
  auto copy = [&]() { if (!copied) memcpy(out, in, sizeof(float) * kFxParams); copied = true; };
  const FxDef& fd = FxInfo(type);
  for (int i = 0; i < fd.nParams; i++)
    if (fd.p[i].minInf && in[i] <= fd.p[i].mn + 1e-3f) { copy(); out[i] = -1000.f; }
  if (copied) in = out;
  switch (type) {
    case FX_RINGMOD: copy(); out[1] = StHz(in[1]); return out;
    case FX_F303: case FX_FHOOVER: case FX_FFATTY: case FX_FGENIUS: case FX_FJAPAN: case FX_FGRANDAD: {
      // (Rez: the design's 0 .. 1.2 - 1.3 for Japan; 10.95: Drive as a gain, from the knob's position as designed)
      copy();
      if (type != FX_FGRANDAD) out[1] = Clamp(StHz(in[1]), 6.875f, 28160.f);
      out[2] = in[2] / (type == FX_FJAPAN ? 1.3f : 1.2f);
      float d = Clamp(FxToNorm(fd.p[3], in[3]), 0.f, 1.f);
      out[3] = type == FX_F303 ? 27.135f * d * d * d
             : type == FX_FGRANDAD || type == FX_FJAPAN ? 0.0168f * (expf(6.877f * d) - 1)
             : type == FX_FGENIUS ? 3.9094f * powf(d + 0.2884f, 2.848f)
             : type == FX_FFATTY ? 3.517f * powf(d + 0.3306f, 2.987f) : 3.4507f * powf(d + 0.3325f, 2.996f);
      return out;
    }
    case FX_MODFILTER: copy(); out[0] = Clamp(StHz(in[0]), 6.875f, 28160.f); out[1] = in[1] / 1.2f; return out;
    case FX_PHASER: copy(); out[5] = in[5] * 0.4f; return out;   // (Resonance 0 .. 1 on the device's 0 .. 0.4)
    case FX_PEQ:   // 10.89: the design's bell Q, from the knob's position (1.72 at the left .. 0.39 at the right)
      copy(); out[2] = MeasuredQ(kQPeq, FxToNorm(fd.p[2], in[2])); out[5] = MeasuredQ(kQPeq, FxToNorm(fd.p[5], in[5])); return out;
    case FX_VARIEQ: {   // 10.89: Q as measured: 0.5 + 3.46 x the knob (the bell a little lower at the top)
      copy();
      float t = Clamp(FxToNorm(fd.p[3], in[3]), 0.f, 1.f);
      out[3] = lroundf(in[0]) == 0 ? MeasuredQ(kQVariBell, t) : 0.5f + 3.46f * t;
      return out;
    }
    case FX_ENHANCER:   // 10.89: Depth in dB is the gain of the added high pass (as designed)
      copy(); out[2] = DbG(in[2]); return out;
    case FX_HILO: copy(); out[1] = Clamp(in[1], 0.f, 1.f) * 2 - 1; return out;   // (Balance 0 .. 100 %, 50 % level)
    case FX_DRUMDYN: copy(); out[0] = Clamp(in[0], 0.f, 1.f) * 2 - 1; out[1] = Clamp(in[1], 0.f, 1.f) * 2 - 1; return out;
    case FX_COMB: copy(); out[1] = Clamp(StHz(in[1]), 5.f, 28160.f); return out;
    case FX_FREQSHIFT: copy(); out[0] = 440.f * (powf(2.f, in[0] / 12.f) - 1.f); out[1] = DbG(in[1]); return out;
    case FX_SHAPEDIST: return in;   // (9.78: the device takes Drive, Post Freq and Restore as 0 .. 1, as designed knobs)
    case FX_FMORPH: copy(); out[0] = 27.5f * powf(1000.f, Clamp(in[0], 0.f, 1.f)); return out;   // (10.95: as measured)
    case FX_GATE: copy(); out[4] = in[4] > 0.5f ? 6.f : 0.f; return out;
    case FX_PHASEMOD: copy(); out[1] = Clamp(in[1] - 1, 0.f, 3.f); return out;   // (Stack 1 .. 4, smooth)
    default: return in;
  }
}
void FxChain::process(float* L, float* R, int n, double tempo, float* scratch) {
  if (!any()) return;
  float* dryL = scratch;
  float* dryR = scratch + n;
  float cm = Clamp(mix + xmix, 0.f, 1.f);
  float cm0 = cmRun < 0 ? cm : cmRun;
  cmRun = cm;
  // 10.89: with a 2x device in the chain its dry aligner keeps running at 100 % too (turned down later, it starts in phase)
  bool aligning = false;
  for (int k = 0; k < kSlots && !aligning; k++) { FxDsp* d = AtomicLoad(&s[k].dsp); aligning = d && s[k].active && d->aligns(); }
  const bool keepDry = cm < 1 || cm0 < 1 || aligning;
  if (keepDry) { memcpy(dryL, L, n * sizeof(float)); memcpy(dryR, R, n * sizeof(float)); }
  for (int k = 0; k < kSlots; k++) {
    FxSlot& sl = s[k];
    FxDsp* d = AtomicLoad(&sl.dsp);
    if (!d || !sl.active) continue;
    float trim = FxHasInput(sl.type) ? Clamp(sl.trim + sl.xm[FXI_TRIM], 0.f, 1.f) : 1.f, m = Clamp(sl.mix + sl.xm[FXI_MIX], 0.f, 1.f), lv = Clamp(sl.level + sl.xm[FXI_LEVEL], 0.f, 1.f);
    const float* pv = sl.p;
    float pm[kFxParams];
    bool xmod = false;   // TransMod moves some of the device's knobs
    for (int i = 0; i < kFxParams; i++) xmod |= sl.xm[i] != 0;
    if (sl.pmodOn || xmod) {   // a Pad FX graph / TransMod moves knobs (on their 0..1 travel)
      const FxDef& fd = FxInfo(sl.type);
      for (int i = 0; i < kFxParams; i++) {
        float o = (sl.pmodOn ? sl.pmod[i] : 0.f) + sl.xm[i];
        pm[i] = i < fd.nParams && o != 0 ? FxFromNorm(fd.p[i], Clamp(FxToNorm(fd.p[i], sl.p[i]) + o, 0.f, 1.f)) : sl.p[i];
      }
      pv = pm;
      if (sl.pmodOn) m = Clamp(m + sl.pmod[kFxParams], 0.f, 1.f);
    }
    // 9.64: knobs moved by TransMod glide from last block's offsets in steps of 8 samples (they jumped once per block: zipper)
    float trim0 = sl.trimRun < 0 ? trim : sl.trimRun, m0 = sl.mixRun < 0 ? m : sl.mixRun;
    sl.trimRun = trim; sl.mixRun = m;
    bool glide = !sl.pmodOn && sl.xmRunOk && memcmp(sl.xmRun, sl.xm, sizeof(sl.xmRun)) != 0;
    const FxDef& gfd = FxInfo(sl.type);
    const int SB = glide ? 8 : Max(1, n);
    for (int o0 = 0; o0 < n; o0 += SB) {
      int c0 = Min(SB, n - o0);
      float* bL = L + o0;
      float* bR = R + o0;
      float pg[kFxParams];
      const float* pvs = pv;
      if (glide) {
        float t = (float)(o0 + c0) / (float)n;
        for (int i = 0; i < kFxParams; i++) {
          float o = sl.xmRun[i] + (sl.xm[i] - sl.xmRun[i]) * t;
          pg[i] = i < gfd.nParams && o != 0 ? FxFromNorm(gfd.p[i], Clamp(FxToNorm(gfd.p[i], sl.p[i]) + o, 0.f, 1.f)) : sl.p[i];
        }
        pvs = pg;
      }
      float pu[kFxParams];
      pvs = FxDspUnits(sl.type, pvs, pu);   // (9.76)
      if (m >= 1 && trim == 1 && m0 >= 1 && trim0 == 1) {
        if (d->aligns())   // 10.89: keep the dry aligner running (so a Mix turned down later starts in phase)
          for (int o = 0; o < c0; o += 256) {
            float tL[256], tR[256];
            int c = Min(256, c0 - o);
            memcpy(tL, bL + o, c * sizeof(float));
            memcpy(tR, bR + o, c * sizeof(float));
            d->alignDry(tL, tR, c, 0);
          }
        d->process(bL, bR, c0, pvs, tempo);
      } else {
        // keep the slot's input for its own Mix (reusing the chain's dry buffer would lose it, so use the stack in pieces)
        float inL[256], inR[256];
        for (int o = 0; o < c0; o += 256) {
          int c = Min(256, c0 - o);
          memcpy(inL, bL + o, c * sizeof(float));
          memcpy(inR, bR + o, c * sizeof(float));
          if (d->aligns()) d->alignDry(inL, inR, c, 0);   // 10.89: (the dry in phase with a 2x device)
          for (int i = 0; i < c; i++) {   // (9.64: Input glides from last block's)
            float u = (float)(o0 + o + i + 1) / (float)n, tg = trim0 + (trim - trim0) * u;
            bL[o + i] *= tg; bR[o + i] *= tg;
          }
          d->process(bL + o, bR + o, c, pvs, tempo);
          for (int i = 0; i < c; i++) {   // (Mix too)
            float u = (float)(o0 + o + i + 1) / (float)n, mg = m0 + (m - m0) * u;
            bL[o + i] = inL[i] * (1 - mg) + bL[o + i] * mg; bR[o + i] = inR[i] * (1 - mg) + bR[o + i] * mg;
          }
        }
      }
    }
    memcpy(sl.xmRun, sl.xm, sizeof(sl.xmRun));
    sl.xmRunOk = true;
    if (keepDry && d->aligns()) d->alignDry(dryL, dryR, n, 1);   // 10.89: the chain's dry in phase too
    float lv0 = sl.lvRun < 0 ? lv : sl.lvRun;   // ramp Output changes over the block (modulation without zipper noise)
    sl.lvRun = lv;
    if (lv != 1 || lv0 != 1) {
      float g = lv0, dg = (lv - lv0) / Max(1, n);
      for (int i = 0; i < n; i++) { g += dg; L[i] *= g; R[i] *= g; }
    }
    if (gfd.display == 1) {   // 9.75: the needle meter's level (after the device, falling back over about 300 ms)
      float pk = 0;
      for (int i = 0; i < n; i++) pk = Max(pk, Max(fabsf(L[i]), fabsf(R[i])));
      d->outPeak = Max(pk, d->outPeak * expf(-(float)n / (float)(d->sr * 0.3)));
    }
  }
  if (cm < 1 || cm0 < 1) {   // (9.64: the chain Mix glides from last block's)
    float g = cm0, dg = (cm - cm0) / Max(1, n);
    for (int i = 0; i < n; i++) { g += dg; L[i] = dryL[i] * (1 - g) + L[i] * g; R[i] = dryR[i] * (1 - g) + R[i] * g; }
  }
}

void FxGraveyard::collect(int epoch) {
  for (int i = list.n - 1; i >= 0; i--)
    if (epoch - list[i].epoch >= 2) { delete list[i].d; list.removeAt(i); }
}
void FxGraveyard::freeAll() {
  for (int i = 0; i < list.n; i++) delete list[i].d;
  list.clear();
}

void FxSetType(FxSlot& s, int type, double sr, FxGraveyard& gy, int epoch) {
  FxDsp* old = s.dsp;
  FxDsp* nd = type > 0 ? FxCreate(type, sr) : nullptr;
  AtomicStore(&s.dsp, (FxDsp*)nullptr);   // (the audio thread skips the slot while its values change)
  s.type = nd ? type : FX_NONE;
  s.setDefaults();
  s.preset = -1;
  AtomicStore(&s.dsp, nd);
  AtomicAdd(&gFxGen, 1);
  gy.add(old, epoch);
}

void FxSaveSlot(const FxSlot& s, Str& out) {
  out += Str::fmt("\"%s\" %d %g %g %g", FxInfo(s.type).name, s.active, s.trim, s.mix, s.level).c();
  for (int i = 0; i < kFxParams; i++) out += Str::fmt(" %g", s.p[i]).c();
  if (s.pname[0]) out += Str::fmt(" \"%s\"", s.pname).c();   // 9.75: its preset's name (older builds stop reading before it)
}

static int ParseSlotName(const char*& t) {
  while (*t == ' ') t++;
  if (*t != '"') return -1;
  const char* e = strchr(t + 1, '"');
  if (!e) return -1;
  char name[64];
  int len = Min((int)(e - t - 1), 63);
  memcpy(name, t + 1, len);
  name[len] = 0;
  t = e + 1;
  return FxTypeByName(name);
}
static void ParseSlotValues(FxSlot& s, const char* q) {
  float v[3 + kFxParams];
  int act = 1, pos = 0;
  if (sscanf(q, "%d%n", &act, &pos) < 1) return;
  q += pos;
  for (int i = 0; i < 3 + kFxParams; i++) {
    if (sscanf(q, "%f%n", &v[i], &pos) < 1) break;
    q += pos;
    if (i == 0) s.trim = Clamp(v[i], 0.f, 1.f);
    else if (i == 1) s.mix = Clamp(v[i], 0.f, 1.f);
    else if (i == 2) s.level = Clamp(v[i], 0.f, 1.f);
    else s.p[i - 3] = v[i];
  }
  s.active = act != 0;
  while (*q == ' ') q++;
  if (*q == '"') {   // 9.75: the preset's name
    const char* e = strchr(q + 1, '"');
    if (e) { int n = Min((int)(e - q - 1), (int)sizeof s.pname - 1); memcpy(s.pname, q + 1, n); s.pname[n] = 0; }
  }
}
// 10.92: saved values held to each knob's range (a range that changed would otherwise play a value the knob can't show)
static void FxClampSlot(FxSlot& s) {
  if (s.type <= 0 || s.type >= FX_TYPES) return;
  const FxDef& d = FxInfo(s.type);
  for (int i = 0; i < d.nParams; i++) s.p[i] = FxClampParam(d.p[i], s.p[i]);
}
// (9.76: the values are read - and brought up from an older version's units - before the running device sees them)
bool FxApplyText(FxSlot& s, const char* t, int ver) {
  int type = ParseSlotName(t);
  if (type <= 0 || type != s.type) return false;
  FxSlot tmp;
  tmp.type = type;
  tmp.setDefaults();
  ParseSlotValues(tmp, t);
  if (ver < 9976) FxUpgradeModes(tmp, ver);
  FxClampSlot(tmp);
  memcpy(s.p, tmp.p, sizeof s.p);
  s.trim = tmp.trim; s.mix = tmp.mix; s.level = tmp.level; s.active = tmp.active;
  memcpy(s.pname, tmp.pname, sizeof s.pname);
  return true;
}

bool FxLoadSlot(FxSlot& s, const char* t, double sr, FxGraveyard& gy, int epoch, int ver) {
  int type = ParseSlotName(t);
  if (type <= 0) return false;
  FxDsp* old = s.dsp;
  FxDsp* nd = FxCreate(type, sr);
  AtomicStore(&s.dsp, (FxDsp*)nullptr);   // (the audio thread skips the slot while its values change)
  s.type = nd ? type : FX_NONE;
  s.setDefaults();
  s.preset = -1;
  ParseSlotValues(s, t);
  if (ver < 9976) FxUpgradeModes(s, ver);
  FxClampSlot(s);
  AtomicStore(&s.dsp, nd);
  AtomicAdd(&gFxGen, 1);
  gy.add(old, epoch);
  return true;
}
