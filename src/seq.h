// Heist - pattern sequencer modelled on classic: 24 patterns, up to 128 steps, one track per pad,
// per-step velocity plus graphs (Pan, Repeats, Shift, Pitch, Filter, Playback and Amp envelope values).
#pragma once
#include "base.h"

// step lengths; the first six keep their old numbers (saved projects), the classic full list is in kResMenu
enum { RES_8, RES_16, RES_32, RES_8T, RES_16T, RES_32T, RES_1, RES_1T, RES_2, RES_2T, RES_4, RES_4T, RES_64, RES_64T, RES_COUNT };
double StepBeats(int res);           // length of one step in quarter notes
extern const char* const kResNames[RES_COUNT];
extern const int kResMenu[RES_COUNT];   // the classic Length menu order: 1, 1T, 1/2, 1/2T ... 1/64T

// graphs (the classic graph types; per step per track)
enum {
  LANE_NONE, LANE_VEL, LANE_PAN, LANE_REPEAT, LANE_SHIFT, LANE_REVERSE, LANE_OCTAVE, LANE_COARSE, LANE_FINE,
  LANE_CUTOFF, LANE_RESO, LANE_FTYPE, LANE_DRIVE,
  LANE_START, LANE_FORCE, LANE_PROB, LANE_LOOPS, LANE_LOOPE,
  LANE_AATK, LANE_ADEC, LANE_ASUS, LANE_AHOLD, LANE_AREL, LANE_AAC, LANE_ADC, LANE_ARC,
  LANE_SEND1, LANE_SEND2, LANE_SEND3, LANE_SEND4,                                             // Sends... (pad sends 1-4)
  LANE_FATK, LANE_FDEC, LANE_FSUS, LANE_FHOLD, LANE_FREL, LANE_FAC, LANE_FDC, LANE_FRC,       // Free Envelope...
  // 9.29: Pad FX 1-6, one graph per device parameter (12 knobs + Mix); kept apart from gx (only the used ones are stored)
  LANE_PFX1,
  LANE_COUNT = LANE_PFX1 + 6 * 13
};
static const int kPfxParams = 13;   // the device's knobs (kFxParams) + Mix
static inline int LanePfx(int slot, int param) { return LANE_PFX1 + slot * kPfxParams + param; }
static inline bool IsPfxLane(int lane) { return lane >= LANE_PFX1 && lane < LANE_COUNT; }
static inline int PfxLaneSlot(int lane) { return (lane - LANE_PFX1) / kPfxParams; }
static inline int PfxLaneParam(int lane) { return (lane - LANE_PFX1) % kPfxParams; }
enum { LK_INT, LK_PAN, LK_SPCT, LK_PCT, LK_SEMI, LK_OCT, LK_CENT, LK_REP, LK_SHIFT, LK_REV, LK_FTYPE, LK_FORCE };
struct LaneInfo { const char* name; const char* key; int mn, mx, def; bool bipolar; int kind; };
extern const LaneInfo kLanes[LANE_COUNT];
void FormatLane(int lane, int v, char* out);   // "127", "L30", "+12 st", "-0.50 step", "Reverse" ...
// 9.21: graphs as MIDI CCs (Send CC and dragged-out .mid files): the CC number of a graph (-1 none) and its value 0..127
int LaneCC(int lane);
int LaneToCC(int lane, int v);
int LaneFromCC(int lane, int cc);
// tempo modifier ratios (classic "Tempo Modifier")
static const int kTempoMods = 11;
extern const char* const kTempoModNames[kTempoMods];
extern const double kTempoModRatio[kTempoMods];

struct Pattern {
  static const int kRows = 64, kMaxSteps = 128;   // (10.15: 128 steps, as designed - was 64)
  int length = 16;                   // steps, 1..128
  int res = RES_16;
  bool gated = false;                // plays only while its key / MIDI note is held
  bool restart = false;              // selecting it starts it from the beginning
  bool remix = false;                // monophonic: a new hit takes its step from the other tracks (an editing rule)
  int tempoMod = 5;                  // (before 9.24 the tempo modifier was per pattern: only read from old saves)
  char name[32] = {0};               // "" = "Pattern N"
  u32 muteLo = 0, muteHi = 0, soloLo = 0, soloHi = 0;   // track step mute / solo (not audio)
  u8 vel[kRows][kMaxSteps];          // [track][step], 0 = no hit
  // graph values (LANE_VEL unused here; Pad FX graphs: pfxg). 10.45: kept XOR the lane's default, so all-zero memory is a
  // pattern at its defaults - a new pattern needs no writing (and no memory until it is used); read / write with gv / gs
  signed char gx[LANE_PFX1][kRows][kMaxSteps];
  signed char variance[kRows][LANE_COUNT];       // random +- per playback, % of the range
  struct PfxGraph { u8 row, lane; signed char v[kMaxSteps]; };   // lane: 1 + (lane - LANE_PFX1), 0 = a free entry
  static const int kPfxGraphs = 96;
  PfxGraph pfxg[kPfxGraphs];                     // 9.29: the Pad FX graphs that have data
  u8 trackLen[kRows];                // 9.24: a track's own length in steps (polymeter), 0 = the pattern's length
  u16 dur[kRows][kMaxSteps];         // 9.24: Gated / Looping pads: an event's length in 1/16 steps, 0 = one step
  bool locked = false;               // 9.24: Lock pattern (nothing in it can be changed)
  u32 lockLo = 0, lockHi = 0;        // 9.24: locked tracks
  // 10.45: a pattern starts from zeroed memory (its arrays all-zero = empty, at the defaults): every Pattern is made by the
  // new below (or static, or inside a Sequencer / the plug-in, made the same way) - nothing is written until it is used
  Pattern() {}
  static void* operator new(size_t n) noexcept { return calloc(1, n); }
  static void* operator new[](size_t n) noexcept { return calloc(1, n); }
  static void operator delete(void* q) noexcept { free(q); }
  static void operator delete[](void* q) noexcept { free(q); }
  signed char gv(int ln, int r, int s) const { return (signed char)(gx[ln][r][s] ^ (signed char)kLanes[ln].def); }
  void gs(int ln, int r, int s, int v) { gx[ln][r][s] = (signed char)((signed char)v ^ (signed char)kLanes[ln].def); }
  int tlen(int r) const { return trackLen[r] ? (int)trackLen[r] : (length < 1 ? 1 : length > kMaxSteps ? kMaxSteps : length); }
  // 10.63 (HeistAudio: "I reduce the pattern to 32, it still plays 64"): Steps set by hand - a track with a length of its own
  // longer than the new length follows the pattern's (a shorter one keeps its own loop)
  void setSteps(int n) {
    length = n < 1 ? 1 : n > kMaxSteps ? kMaxSteps : n;
    for (int r = 0; r < kRows; r++) if (trackLen[r] > length) trackLen[r] = 0;
  }
  bool trackLocked(int r) const { return locked || (r < 32 ? (lockLo >> r) & 1 : (lockHi >> (r - 32)) & 1); }
  void clear();
  void clearRow(int r);
  void copyRowFrom(const Pattern& o, int r);   // 9.31: a locked track kept through a load
  int get(int lane, int r, int s) const;
  void set(int lane, int r, int s, int v);
  void swapRows(int a, int b);
  void copyStep(int r, int from, int to);
  bool empty() const;
  bool rowEmpty(int row) const;
  bool laneDefault(int lane, int r) const;
  // 9.29: Pad FX graphs
  signed char* pfxRow(int lane, int r, bool make);
  const signed char* pfxRow(int lane, int r) const;
  void clearPfx(int r, int slot);   // a pad effect removed or replaced: its graphs go (slot -1: all)
  void remixClaim(int pad, int s);   // 9.98: Remix - a new hit at step s takes the step from the other tracks
  void pfxValues(int r, int s, float out[6][kPfxParams], u32 rng) const;   // -1..1 (with Variance)
  bool muted(int r) const { return r < 32 ? (muteLo >> r) & 1 : (muteHi >> (r - 32)) & 1; }
  bool soloed(int r) const { return r < 32 ? (soloLo >> r) & 1 : (soloHi >> (r - 32)) & 1; }
  bool anySolo() const { return soloLo || soloHi; }
};

struct HitMods {
  float pitch = 0;     // semitones (octave + coarse + fine)
  float pan = 0;       // -1..1 added
  float decay = 1;     // (old) scale of decay / release
  float start = 0;     // 0..1 of the region
  int reverse = 0;     // 1 = play backwards (flips the layer's direction)
  float cutoff = 0, reso = 0, drive = 0;   // -1..1 added (of the full range)
  int ftype = 0;       // 0 = the layer's, 1 LPF, 2 HPF, 3 BPF
  int force = 0;       // 0 = layer play mode, 1..8 = only that layer
  float loopS = 0, loopE = 0;   // -1..1 added to the loop offset knobs (of their range)
  float env[8] = {0, 0, 0, 0, 0, 0, 0, 0};   // attack, decay, sustain, hold, release, a-curve, d-curve, r-curve: -1..1
  float fenv[8] = {0, 0, 0, 0, 0, 0, 0, 0};  // the same for the free envelope
  float send[4] = {0, 0, 0, 0};              // -1..1 added to the pad's sends (from this hit on)
  const Pattern* pfxPat = nullptr;           // 9.29: the Pad FX graphs of this hit (pattern, track, step) set the pad effects' offsets
  short pfxRow = 0, pfxStep = 0;
  u32 pfxRng = 0;
  bool seq = false;                          // a sequencer hit (sets the pad's send / effect offsets)
  bool fromStep = false;                     // 10.61: played by a pattern's step (not a note from the host)
};

void FillHitMods(const Pattern& P, int pad, int s, u32& rng, HitMods& m);   // a step's graphs -> its hit (10.38)

struct SeqHit {
  int offset;      // sample within the block
  int pad, vel;
  int gate;        // samples until a gated pad is released (one step / repeat)
  HitMods mods;
  short step = -1;          // 9.21: the pattern step it comes from (graph CCs for the MIDI out)
  signed char pat = -1;     // and its pattern
  bool rep = false;         // 9.27: a Pad Repeat hit (recorded like a played one)
};

struct Sequencer {
  Sequencer() {}   // 10.45: (its patterns from zeroed memory - see Pattern)
  static void* operator new(size_t n) noexcept { return calloc(1, n); }
  static void operator delete(void* q) noexcept { free(q); }
  static const int kPatterns = 24;
  static const int kPatternNoteLow = 12;   // classic: MIDI notes 12..35 (C-1..B0) pick patterns 1..24
  Pattern pats[kPatterns];
  int current = 0;           // pattern being edited and played (GUI and pattern notes change it)
  bool internalPlay = false; // play button (used while the host is stopped)
  bool power = true;         // the engine's "Pattern Power" (off: the sequencer plays nothing)
  int tmNum = 1, tmDen = 1;  // 9.24: the engine's Tempo Modifier (classic): patterns play at num / den of the tempo, 1/16 .. 16/1
  bool tmLegacy = false;     // loading: no tm= yet, so an old per-pattern tempo modifier sets it
  double tmRatio() const { return (double)(tmNum < 1 ? 1 : tmNum > 16 ? 16 : tmNum) / (tmDen < 1 ? 1 : tmDen > 16 ? 16 : tmDen); }
  float swingT[16] = {0, .5f, 0, .5f, 0, .5f, 0, .5f, 0, .5f, 0, .5f, 0, .5f, 0, .5f};   // 9.24: the template's offsets (steps)
  char swingName[40] = {0};  // 9.24: a template made by Extract timing / Import MIDI template ("" = a built-in one)
  u8 trackCol[64] = {};      // 9.24: Set colour label (0 = the automatic colour)
  bool swingOn = true;       // classic: swing is an engine setting shared by all patterns (9.15: always on; the depth decides)
  float swingDepth = 0;      // 0..1 (1 = the off-beat step late by half a step)
  int swingTpl = 0;          // 9.15: the classic swing menu: 0 Default, 1 Slightly Looser, 2 Slower Faster, 3 Triplet Feel
  // audio thread state
  double internalBeat = 0;
  double lastEnd = 0;
  bool lastRunning = false;
  double origin = 0;         // beat where the current pattern (re)started (Restart)
  bool held = true;          // a Gated pattern sounds only while held
  bool active = true;        // song mode: false in the gaps between clips
  bool restartReq = false;   // GUI: start the pattern from its beginning (Restart)
  // published for the GUI
  int playStep = -1;         // step under the playhead, -1 when stopped
  int playPattern = -1;
  double playAbs = -1;       // 9.24: steps since the pattern's origin (polymeter tracks find their own step from it)
  double tempo = 120;
  bool hostRunning = false;
  u32 rng = FreshSeed();     // probability dice (audio thread); 10.30: a new start in each copy (was a fixed number)
  u32 playSalt = FreshSeed(); // 10.30: Variance's draws change with every press of play (new at each transport start)
  // 10.74: a pattern export (beats since the origin): the steps from exEnd on are the next pass - not played; and a hit
  //   moved before the start (Shift) plays at its first frame (0: off, not exporting)
  double exEnd = 0;
  bool exStart = false;

  // Hits of the current pattern whose time falls in [beat0, beat0 + n / spb) (spb = samples per beat).
  int collect(double beat0, int n, double spb, int offsetBase, SeqHit* out, int maxOut);
  void updatePlayhead(double beat);
  double stepBeats() const;  // with the tempo modifier
  double patternBeats(int pat) const;   // length of a pattern in beats
  void setTemplate(int k);   // a built-in swing template (0 Default, 1 Slightly Looser, 2 Slower Faster, 3 Triplet Feel)
};
extern const float kSwingTpl[4][16];
static const int kSwingTpls = 4;
extern const char* const kSwingTplNames[kSwingTpls];
