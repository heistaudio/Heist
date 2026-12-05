// Heist - modulation (the classic TransMod): sources, destinations, routes and the 16 modulator slots (9.29: global)
#pragma once
#include "base.h"

// sources: the buttons of the strip along the bottom
enum {
  MS_NONE,        // "Src": the knobs edit their own values
  MS_AENV, MS_FENV, MS_VEL, MS_RND,
  MS_SLOT1,       // S 1 .. S 16 (TransMod slots)
  MS_MACRO1 = MS_SLOT1 + 16,
  MS_MODWHEEL = MS_MACRO1 + 4, MS_PITCHBEND, MS_PRESSURE, MS_TRANSPORT,
  MS_COUNT
};
extern const char* const kModSrcNames[MS_COUNT];   // "A-En", "S 1", "M 1", "Mod" ...
// destinations: layer settings a source can move
enum {
  MD_GAIN, MD_PAN, MD_TUNE, MD_OCT, MD_FINE, MD_CUTOFF, MD_RESO, MD_DRIVE, MD_PREDELAY, MD_START, MD_END, MD_LOOPS, MD_LOOPE,
  MD_XFADE, MD_TSAMT, MD_AATK, MD_ADEC, MD_AHOLD, MD_ASUS, MD_AREL,
  // 9.9: every knob / slider of the pad editor is a destination, as in classic
  MD_LOOPC, MD_ACURVE, MD_DCURVE, MD_RCURVE, MD_FATK, MD_FDEC, MD_FHOLD, MD_FSUS, MD_FREL, MD_FACURVE, MD_FDCURVE, MD_FRCURVE, MD_COUNT
};
// range = what depth 100 % moves (in the knob's own units); live = follows during the note, else read when the note starts
struct ModDestInfo { const char* name; float range; bool live; };
extern const ModDestInfo kModDests[MD_COUNT];

struct ModRoute { signed char src = 0, dst = 0; short unused = 0; float depth = 0; };   // depth -1..1 (of the range)
static const int kModRoutes = 16;
// 9.14: mixer channels and effects as destinations (as in modern DAWs, depth is in the control's own travel: 1 = all the way)
enum { XK_NONE, XK_LAYER, XK_PAD, XK_ENGINE, XK_SLOT, XK_AUX, XK_MASTER };   // a layer channel (a = pad, b = layer), a pad channel (a), the engine's Global Mixer channel,
                                                          // 9.29: a TransMod slot's knob (a = slot, par = its parameter;)
                                                          // 10.8: an Aux channel (a) / the Master channel - their level and effects (kept with engine 1)
enum { XP_LEVEL, XP_PAN, XP_PITCH, XP_SEND1, XP_CHMIX = XP_SEND1 + 4, XP_FX0 };   // XP_FX0 + slot * 15 + i: i 0-11 device knobs, 12 Input, 13 Mix, 14 Output
static const int kXChanPars = XP_FX0, kXFxPars = 15;   // 9.29: 15 (was 12: 8 knobs, then Input / Mix / Output at 8-10; saved as "xr2" now)
struct XRoute { signed char src = 0, kind = 0; unsigned char a = 0, b = 0; short par = 0; short unused = 0; float depth = 0; };
static const int kXRoutes = 64;
const char* XParName(int par, char* buf);   // "Send 2", "FX 3 Mix" ...

// TransMod slot types (the classic "+" menu)
enum { MT_NONE, MT_LFO, MT_MLFO, MT_SH, MT_ADENV, MT_SEQ, MT_MATHS, MT_CONST, MT_BALL, MT_COUNT };
extern const char* const kModTypeNames[MT_COUNT];    // "LFO", "Morphing LFO" ... (menu)
extern const char* const kModTypeTitle[MT_COUNT];    // "LFO", "MORPHING LFO" ... (panel header)
extern const char* const kModTypeTip[MT_COUNT];      // "LFO", "SampleAndHold" ... (tooltips)
extern const char* const kModTypeShort[MT_COUNT];    // strip labels: "LFO", "MLFO", "S&H", "AD Env" ...
static const int kModSlotParams = 24;
// 9.64 (as designed): the synced rates, slowest first - 256 note .. 1/256 T note, with dotted and triplet values
// (the knob goes up = faster); the free rate uses the same travel (0.02 .. 40 Hz, continuous)
static const int kModRates = 50;
extern const char* const kModRateNames[kModRates];
extern const double kModRateBeats[kModRates];
extern const int kModRateDef;   // 1/8 note
int ModRateFromOld(float oldIdx);   // a rate index saved before 9.64 (the effects' 16 note values) -> today's
double ModFreeHz(float v);
float ModFreeTravel(double hz);                  // 10.46: the free-rate travel (0 .. 49) for a frequency
float ModRateFromV964(float v, bool sync);       // 10.46: a rate saved by 9.64 - 10.45 -> today's, the same speed
// kinds: 0 % (0..1), 1 rate (note when synced, else Hz), 2 degrees, 3 menu, 4 seconds, 5 signed %, 6 count, 7 rate (note, short)
struct ModParamDef { const char* label; const char* tip; float mn, mx, def; int kind; };
struct ModTypeInfo { int n; ModParamDef p[6]; const char* menu; };   // n knobs / menus shown; menu: items of the first kind-3 parameter
const ModTypeInfo& ModType(int t);
extern const char* const kLfoWaves[9];
static const int kMathsOps = 35;
extern const char* const kMathsOpNames[kMathsOps];
static const int kMathsSrcs = 26;                    // Velocity, Random, slots 1-16, Macro 1-4, Mod Wheel, Pitch Wheel, Channel Press, Transport
// Mini Sequencer: parameters 0-3 knobs, 4 Drunk, 5 Reverse, 8.. 23 the 16 steps (0..1)
static const int kSeqSteps = 16, kSeqStep0 = 8, kSeqTR = 6;   // p[6]: TR (a step per hit)
void SeqShape(float* steps, int n, int shape, u32* rng);     // Mini Sequencer gear menu: RampUp ... Randomise

struct ModSlot {
  int type = MT_NONE;
  int sync = 1;                // rates follow the tempo (note values)
  int retrig = 0;              // (before 9.29: restart on every hit of the slot's engine; read from old projects only)
  // 9.29: Trigger options: what resets the modulator (an LFO's phase restarts, the Mini Sequencer goes back to step 1,
  // the AD Envelope starts, the Bouncing Ball is dropped). With TR on, a Reset on Pad hit moves the Mini Sequencer one step.
  int rsTransport = 0;         // Reset at transport start
  int rsPat = 0;               // Reset on Engine Pattern Change (bit per engine)
  int rsEngine = 0;            // Reset on Pad(s): this engine's ...
  unsigned long long rsPads = 0;   // ... pads
  float p[kModSlotParams] = {};
  float xm[kModSlotParams] = {};   // 9.29: TransMod on the slot's own knobs (offsets on their 0..1 travel; audio thread)
  // running state (audio thread)
  double ph = 0, origin = 0;   // origin: the transport position of the last reset (synced rates count from it)
  float out = 0, held = 0, env = 0, vel = 0, prevB = 0, prevA = 0;
  float uni = 0;   // 9.64: the unipolar output - Gain x (wave + 1) / 2, so Gain scales from zero (as designed)
  int step = 0, drunk = 0, adv = 0;
  int nzCount = 0;             // 10.58: samples since the Noise wave's last value (a new one every kNoiseBlock)
  bool seqLive = false;        // 9.49: the Mini Sequencer is moving (transport running, or TR): the editor lights its step
  bool trig = false, released = false;
  u32 rng = FreshSeed();   // (10.30: was a fixed number, the same for every slot)
  void setDefaults();
  bool sameSettings(const ModSlot& o) const;   // type, sync, knobs and trigger options alike
  // 10.75: the running state as at a fresh start (an export: every modulator from its beginning, the same each time)
  void freshRun(u32 seed) {
    ph = origin = 0; out = held = env = vel = prevB = prevA = uni = 0;
    step = drunk = adv = nzCount = 0; seqLive = false; released = false; trig = false; rng = seed;   // (not triggered: an AD Envelope / Ball waits for its reset, as from a stop)
  }
};
struct ModBank {
  static const int kSlots = 16;
  ModSlot s[kSlots];
  float hitVel = 0, hitRnd = 0;        // the last hit (Maths' Velocity / Random sources)
  float extra[8] = {};                 // Maths: macros 1-4, mod wheel, pitch wheel, pressure, transport (set by the plug-in)
  double beatNow = -1;
  // advance every slot by n samples (tempo for synced rates, beat = transport position or -1)
  void run(int n, double sr, double tempo, double beat);
  void hit(int engine, int pad, float vel, float rnd);   // a pad was hit (Reset on Pad(s); TR steps)
  void resetTransport();                                  // the transport started
  void resetPattern(int engine);                          // an engine's pattern changed
  void freshRun() {   // 10.75: every slot from its start (exports)
    for (int i = 0; i < kSlots; i++) s[i].freshRun(0x9E3779B9u * (u32)(i + 1) ^ 0x5BD1E995u);
    hitVel = hitRnd = 0; beatNow = -1;
  }
};
// a slot knob's value with its TransMod offset (on the knob's travel)
float ModParam(const ModSlot& m, int i);
float ModWave(int wave, double phase);                 // one LFO waveform value (not Noise)
float ModMorph(double x, float shape, float swing);     // the Morphing LFO
void FormatModParam(const ModParamDef& d, int sync, float v, char* out);
