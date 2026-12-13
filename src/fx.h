// Heist - effect devices and effect chains (6 slots per mixer channel), modelled on the classic effects.
// 9.29: all the devices of the design (chapter 7).
#pragma once
#include "base.h"

// devices built so far (saved by name, so the order may change)
enum {
  FX_NONE, FX_REVERB, FX_DELAY, FX_CHORUS, FX_FLANGER, FX_PHASER, FX_FILTER, FX_DISTORTION, FX_BITCRUSH,
  FX_CHCOMP, FX_GATE, FX_LIMITER, FX_PEQ, FX_GAIN,
  // 9.29
  FX_SHAPEDIST, FX_DRIVER, FX_MAUL, FX_RINGMOD, FX_DIRTYDAC, FX_ANALOGRM,
  FX_WIDTH, FX_BUSCOMP, FX_VCACOMP, FX_ENVSHAPER, FX_DRUMDYN,
  FX_DJEQ, FX_HILO, FX_VARIEQ, FX_ENHANCER,
  FX_MODFILTER, FX_COMB, FX_F303, FX_FHOOVER, FX_FGRANDAD, FX_FFATTY, FX_FGENIUS, FX_FJAPAN, FX_FMORPH,
  FX_FREQSHIFT, FX_AMBER, FX_PHASEMOD, FX_FREEZER, FX_BLOOM,
  FX_HALL, FX_PLATE, FX_ROOM, FX_INVERSE, FX_TINCAN,
  FX_TYPES
};
// value kinds (how a parameter is shown and how its knob moves)
enum {
  FK_PCT,    // 0..1 shown as "50 %"
  FK_DB,     // dB, "-oo dB" at the bottom when mn is the -inf end
  FK_HZ,     // Hz / kHz, log knob
  FK_MS,     // ms / s, log knob
  FK_ST,     // semitones "+36.00 st"
  FK_DEG,    // degrees
  FK_NUM,    // plain number 2 decimals
  FK_Q,      // plain number 4 decimals
  FK_BITS,   // bits (knob up = fewer)
  FK_NOTE,   // tempo-synced note value (index into kFxNotes)
  FK_MENU,   // menu (index into items)
  FK_BOOL,   // button
  FK_BIP,    // -1..1 shown "+50 %" (bipolar knob)
  FK_SHIFT,  // Hz up or down, "+120.0 Hz" (cubic knob, finer near 0)
  FK_RATIO,  // ratio "4.0:1" (log knob)
  FK_STEP,   // 9.75: a knob that steps through named values (index into items, like FK_MENU) - the design's Bus Compressor
};
static const int kFxParams = 12;   // 9.29: 12 (was 8)
enum { FXI_TRIM = kFxParams, FXI_MIX, FXI_LEVEL, FXI_COUNT };   // TransMod offsets after the device's knobs
static const int kFxNotes = 22;   // (9.76: 22, as designed - was 16)
extern const char* const kFxNoteNames[kFxNotes];
extern const double kFxNoteBeats[kFxNotes];
extern const double kFxNoteBeatsOld[16];
extern const double kFreezeBeats[16];   // 9.76: the Audio Freezer's Loop Length values, in beats
constexpr int kFreezeGrains = 101;   // 11.4: the Audio Freezer's Grain Length steps (the knob in 0.01s; the last: the whole loop)
extern const float kFreezeGrainBeats[kFreezeGrains];
int FxNoteFromOld(float oldIdx);

struct FxParamDef {
  const char* label;    // under the knob
  const char* tip;      // tooltip name ("Delay time")
  int kind;
  float mn, mx, def;
  bool minInf;          // FK_DB: the bottom of the range is -oo
  const char* items;    // FK_MENU / FK_STEP: '|' separated
  // layout in the device panel (9.75: the centre, relative to the panel's left and its header's top, as designed);
  // size: a knob's diameter, a menu's or a button's width (0: the usual); a menu with no label has no caption
  int x, y, size;
  // 9.76: how the knob's travel maps to the value, as designed (0: by its kind - linear, or a log sweep for Hz / ms
  // / ratios; FC_DB3: a gain whose amplitude goes as the travel cubed - mx + 60 log10(travel), mn at the bottom;
  // FC_EXP: a log sweep from mn to mx, either way up; FC_LIN: a straight sweep)
  signed char curve = 0;
  const float* tab = nullptr;   // FC_TABLE: {count, the value at each even step of the travel (0 .. 1) ...}, measured
};
enum { FC_KIND, FC_DB3, FC_EXP, FC_LIN, FC_TABLE };
struct FxDef {
  const char* name;
  int nParams;
  FxParamDef p[kFxParams];
  int width;            // panel width
  int display;          // 0 none, 1 gain-reduction meter, 2 filter / EQ response
  signed char syncP = -1, noteP = -1, msP = -1;   // a Sync button: on, the note-value knob shows; off, the ms knob does (in its place)
  short gx = 0, gy = 0, gw = 0, gh = 0;   // 9.75: where its display is (relative as the controls; 0 wide: the usual place)
};
const FxDef& FxInfo(int type);
int FxTypeByName(const char* name);   // -1 if unknown
void FxFormat(const FxParamDef& d, float v, char* out);   // "18.00 kHz", "-oo dB", "1/8 note" ...
float FxToNorm(const FxParamDef& d, float v);            // knob position 0..1
float FxFromNorm(const FxParamDef& d, float n);

// the device menu: the classic categories and devices; type < 0 = not built yet
struct FxMenuEntry { const char* name; int cat; int type; };
static const int kFxCats = 6;
extern const char* const kFxCatNames[kFxCats];
static const int kFxMenu = 47;
extern const FxMenuEntry kFxMenuList[kFxMenu];
bool FxHasInput(int type);   // 9.31: the slot's Input knob (delays and reverbs)
struct FxSlot;
void FxUpgradeModes(FxSlot& s, int ver);   // a device's values from a project saved before (9.75: the vintage filters' modes; 9.76: units)

// a device's DSP (owned by its slot; created on the main thread, handed to the audio thread)
struct FxDsp {
  int type = FX_NONE;
  double sr = 44100;
  float gr = 0;           // gain reduction for the meter (dB, >= 0)
  float outPeak = 0;      // 9.75: the level after the device (the needle meter), falling back slowly
  virtual ~FxDsp() {}
  virtual void process(float* L, float* R, int n, const float* p, double tempo) { (void)L; (void)R; (void)n; (void)p; (void)tempo; }
  virtual void reset() {}
  // 10.94: a hit on the pad whose chain this is (Pad FX, or the played layer's Layer FX): oscillators start over, as designed
  virtual void retrig() {}
  virtual float response(const float* p, float hz) { (void)p; (void)hz; return 1.f; }   // magnitude (for the display)
  // 11.28: a device of two sections (Parametric EQ: low / high band; Filter: LP / HP) - each one's magnitude, for the display
  virtual int bands() const { return 1; }
  virtual float bandResponse(const float* p, float hz, int band) { return band ? 1.f : response(p, hz); }
  // 10.89: a device that runs at twice the rate shifts its sound's phase a little; the dry signal mixed back with it (the
  // slot's Mix: which 0, the chain's Mix: which 1) goes through the same shift here, in place, so the blend stays in phase
  virtual bool aligns() const { return false; }
  virtual void alignDry(float* L, float* R, int n, int which) { (void)L; (void)R; (void)n; (void)which; }
};
FxDsp* FxCreate(int type, double sr);
const float* FxDspUnits(int type, const float* in, float* out);   // 9.76: the knobs' values in the device's own units
FxDsp* FxCreateDev(int type, double sr);   // 9.29: the devices in fxdev.cpp

struct FxSlot {
  int type = FX_NONE;
  int active = 1;
  float trim = 1, mix = 1, level = 1;   // Input / Mix / Output, 0..1
  float p[kFxParams] = {};
  float pmod[kFxParams + 1] = {};        // Pad FX graphs: added to the knob positions (0..1 scale; [kFxParams] = Mix), audio thread
  int pmodOn = 0;
  float xmRun[kFxParams] = {};           // 9.64: last block's knob offsets - TransMod on a device's knobs glides (8-sample steps)
  bool xmRunOk = false;
  float trimRun = -1, mixRun = -1;       // 9.64: last block's Input / Mix (they glide)
  float xm[FXI_COUNT] = {};              // TransMod (9.14): offsets on the knobs' 0..1 travel, then [FXI_TRIM] Input [FXI_MIX] Mix [FXI_LEVEL] Output; audio thread
  float lvRun = -1;                       // the Output gain last block (ramped)
  FxDsp* dsp = nullptr;                  // published with AtomicStore
  short preset = -1;                     // 9.29: the preset last chosen (for < >; not saved)
  char pname[32] = {};                   // 9.75: the preset's name, shown in the header as designed ("Delay (Tape Delay)"); saved
  void setDefaults();                    // the device's defaults (the user's, after Save as default), Input / Mix / Output 100 %
};
// 10.5: bumped whenever a slot is given a device (FxSetType / FxLoadSlot / a swap): the audio thread rescans which
// chains have one only then (scanning every layer's chain every block cost a quarter of a core with nothing playing)
extern int gFxGen;

struct FxChain {
  static const int kSlots = 6;
  FxSlot s[kSlots];
  int power = 1;
  short preset = -1;                     // 9.29: the chain preset last chosen (for < >; not saved)
  float mix = 1;                         // chain wet / dry
  float cmRun = -1;                      // 9.64: last block's chain Mix (it glides)
  float xmix = 0;                        // TransMod offset on the chain Mix (audio thread)
  bool any() const;
  bool lit(int i) const { return s[i].type != FX_NONE && s[i].active && power; }
  // audio thread: process in place (scratch: 2 x n floats)
  void process(float* L, float* R, int n, double tempo, float* scratch);
};

// effects whose DSP is replaced while the audio thread may still use it; freed later (main thread)
struct FxGraveyard {
  struct Dead { FxDsp* d; int epoch; };
  Vec<Dead> list;
  void add(FxDsp* d, int epoch) { if (d) list.push({d, epoch}); }
  void collect(int epoch);
  void freeAll();
};
// main thread: change a slot's device (new DSP, old one to the graveyard)
void FxSetType(FxSlot& s, int type, double sr, FxGraveyard& gy, int epoch);
// text form for saving: "type active trim mix level p0 .. p11" (older projects have 8 values; the rest keep their defaults)
void FxSaveSlot(const FxSlot& s, Str& out);
bool FxLoadSlot(FxSlot& s, const char* text, double sr, FxGraveyard& gy, int epoch, int ver = 1 << 30);   // (ver: the saving version, for old units)
void FxFreezerUpgrade(FxSlot& s, int ver);   // (11.4: the Audio Freezer's older units)
int FxFileVer(const char* firstLine, const char* tag);   // ("HEIST FX 2" / "HEIST CHAIN 2" [version])

// ---- 9.29: presets
// Save as default: the user's defaults for a device (read at start from Documents/Heist/Effects/<device>/.default.phfx)
struct FxUserDefault { bool set; float trim, mix, level; float p[kFxParams]; };
extern FxUserDefault gFxUserDef[FX_TYPES];
// a slot's values from FxSaveSlot text (the device must match; the DSP is kept, so no click): false if it is another device
bool FxApplyText(FxSlot& s, const char* text, int ver = 1 << 30);
// factory presets of a device / of a chain
int FxFactoryCount(int type);
const char* FxFactoryName(int type, int k);
const char* FxFactoryCat(int type, int k);   // 9.76: its folder in the device menu ("" none)
void FxApplyFactory(FxSlot& s, int k);
void FxApplyValues(FxSlot& s, const char* vals, const char* name, bool oldUnits = false);   // 9.76: factory values ("i:v", t / m / o, a) and the header's name
float FxUnitFromOld(int type, int i, float v);   // 9.76: a value saved in a knob's units before 9.76 -> today's
float FxEnhancerDepthFromOld(float v);
int FxChainFactoryCount();
const char* FxChainFactoryName(int k);
const char* FxChainFactoryCat(int k);   // 9.75: its folder in the chain menu
// the k-th factory chain, per slot: the device, and its preset (-1 none) or its own values (vals: valsLen chars, not
// 0-terminated) with the name its header shows; returns the slot count
struct FxChainSlotDef { int type; int preset; const char* vals; int valsLen; char pname[32]; };
int FxChainFactory(int k, FxChainSlotDef* out);
