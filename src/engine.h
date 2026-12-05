// Heist - sampler engine: 64 pads x 8 layers, voices, envelopes, filter, choke, looping, time-stretch.
// Behaviour modelled on classic (measured from the demo; see classic_SPEC_STAGE3.md).
#pragma once
#include "base.h"
#include "seq.h"
#include "fx.h"
#include "mod.h"
#include "filter.h"

// mixer channel outputs (the classic Output menu): Parent, Master, S 1..32, Aux 1..4
enum { OUT_PARENT, OUT_MASTER, OUT_SUB1, OUT_AUX1 = OUT_SUB1 + 32, OUT_COUNT = OUT_AUX1 + 4 };
static const int kSubOuts = 32, kAuxes = 4;
// faders (measured): layer fader gain = 4 x^3 (+12 dB top), pad / engine / aux / master = 2 x^3 (+6 dB top); -inf at the bottom.
// Values are kept in dB; at or below kDbOff the channel is silent.
static const float kDbOff = -99.f;
inline float FaderGain(float db) { return db <= kDbOff ? 0.f : powf(10.f, db / 20.f); }
inline float FaderPosToDb(float x, float k) { float g = k * x * x * x; return g <= 1e-5f ? kDbOff - 1 : 20.f * log10f(g); }
inline float FaderDbToPos(float db, float k) { return db <= kDbOff ? 0.f : cbrtf(powf(10.f, db / 20.f) / k); }
// a fader level moved by modulation: off is added on the fader's travel (0..1)
inline float XFaderDb(float db, float off, float k) {
  float x = Clamp((db <= kDbOff ? 0.f : FaderDbToPos(db, k)) + off, 0.f, 1.f);
  return x <= 0.0005f ? kDbOff - 1 : FaderPosToDb(x, k);
}
// balance pan (measured): centre = unity both sides
inline void BalancePan(float pan, float* l, float* r) { *l = Min(1.f, 1.f - pan); *r = Min(1.f, 1.f + pan); }
// audio-thread state of a mixer channel
struct ChanRun { float gl = 1, gr = 1; float meter[2] = {0, 0}; bool init = false; float disp[2] = {0, 0}; unsigned gframe = 0;
                 float hold[2] = {0, 0}; double holdT[2] = {0, 0}; bool clip = false;   // clip: 9.25, latched until clicked
                 float sendRun[4] = {-1, -1, -1, -1};   // 9.64: last block's send levels (sends glide, no steps)
                 float xm[XP_FX0] = {};   // TransMod offsets (audio thread): level / pan / pitch / sends on their 0..1 travel (pan, pitch: whole range = 1)
               };   // disp, gframe, hold: GUI only (hold = peak-hold level, holdT = when)
// everything below the engine channel sums into these (one block piece at a time)
static const int kMixChunk = 64;   // 9.64: was 256 - the Global Mixer's modulated Level / Pan / sends moved in 256-sample segments
static const int kModBlock = 32;   // 9.61: the most samples between two modulation / live-knob updates
static const int kMaxEngines = 8;
struct MixBus {
  float engIn[kMaxEngines][2][kMixChunk];   // each engine's pads (Output = Parent) sum here
  float aux[kAuxes][2][kMixChunk];
  float sub[kSubOuts][2][kMixChunk];
  float master[2][kMixChunk];
  u32 subUsed = 0;
  int auxPre[kAuxes] = {0, 0, 0, 0};   // the Aux's "Pre" button (sends taken before the fader)
  void clear();
};
// mix one stereo block into a routing target
void BusAdd(MixBus& b, int out, int off, const float* L, const float* R, int n, float* parentL, float* parentR);

// An audio file in memory. Immutable once published to the audio thread.
struct Sample {
  float* ch[2] = {nullptr, nullptr};   // planar float; ch[1] == ch[0] for mono
  int frames = 0;
  int channels = 0;
  double rate = 44100;
  Str path, name;
  // waveform overview for the display: min/max pairs over the whole file
  static const int kPeaks = 512;
  float peakMin[kPeaks], peakMax[kPeaks];
  int users = 0;                        // voices playing it (audio thread only)
  int refs = 0;                         // pad layers holding it (main thread; slices share one file)
  int serial = 0;                       // unique per load (GUI caches)
  // 10.73: a REX loop (.rx2 / .rex / .rcy): its loop region, length in quarter notes, tempo and slice points (frames)
  bool rex = false;
  int rexA = 0, rexB = 0;
  double rexBeats = 0, rexBpm = 0;
  Vec<int> rexSlices;
  Vec<u16> rexPoints;                   //   (each slice point's strength: the slicer keeps the strongest when there are too many)
  ~Sample();
};
Sample* LoadSampleFile(const char* path, Str* err);
bool WriteWav24(const char* path, const float* L, const float* R, int frames, int rate);   // 9.27: audio export

enum { FILT_OFF, FILT_LP, FILT_HP, FILT_BP, FILT_COUNT };   // (old projects and the Filter Type graph: 1 LP, 2 HP, 3 BP)
// Playback (layer setting, classic order): One shot, Length bound, Gated, Looping
enum { MODE_ONESHOT, MODE_LENGTH, MODE_GATE, MODE_LOOP, MODE_COUNT };
// Choke (layer setting, classic menu order)
enum {
  CHOKE_NONE, CHOKE_SELF, CHOKE_PAD, CHOKE_OTHERS, CHOKE_SELF_OTHERS, CHOKE_PADTYPE,
  CHOKE_ENGINE1, CHOKE_ENGINE2, CHOKE_GLOBAL1, CHOKE_GLOBAL2,   // 9.25: 2 engine and 2 global groups
  CHOKE_GLOBAL3, CHOKE_GLOBAL4, CHOKE_GLOBAL5, CHOKE_GLOBAL6, CHOKE_GLOBAL7, CHOKE_GLOBAL8,   // 9.69: the design lists 8 global groups
  CHOKE_COUNT
};
// Layer play mode (pad setting, classic order)
enum { LAYERS_ALL, LAYERS_VELOCITY, LAYERS_RR, LAYERS_RR_RESET, LAYERS_RANDOM, LAYERS_COUNT };

// the knob mapping classic uses for the start / end / loop offsets: 0..1 knob, 0.5 = at the marker, cubic
inline double OffsetStart(double k) { double x = 2 * k - 1; return x * x * x; }   // -1..1 of the region length, from the start marker
inline double OffsetEnd(double k) { double x = 2 * k; return x * x * x; }         // 0..8 of the region length, from the start marker

// everything about a layer that is saved and edited (plain values; the audio thread reads, the GUI writes).
// Layer 1's PadParams also holds the pad-level settings (marked "pad").
struct PadParams {
  // SETUP
  int mode = MODE_ONESHOT;
  int choke = CHOKE_NONE;
  int envTrack = 0;      // Env Mode "Track Pitch": envelope times follow the pitch
  // MIX
  float level = 0;       // dB, -60..+12
  float pan = 0;         // -1..+1
  int vintage = 0;       // Vintage mode (26 kHz / 12-bit / soft clip)
  int reverse = 0;
  int phase = 0;         // phase invert
  // TUNING
  float tune = 0;        // semitones, -12..+12 (9.25)
  float octave = 0;      // whole octaves, -4..+4
  float fine = 0;        // cents, -100..+100
  // FILTER
  int filter = 0;        // 9.25: the filter on (1) / off (0)
  int filterType = 0;    // 9.25: the response, in the algorithm's Type list (FilterTypeName)
  int filterAlg = FALG_SVF;   // 9.25: Japan, SVF, MS20, Comb
  float drive = 0.3f;    // 0..1, the filter's input drive (9.55: 30 % by default, as designed)
  float cutoff = 1;      // 0..1 -> 20 Hz..20 kHz
  float reso = 0;        // 0..1
  // PLAY
  float preDelay = 0;    // seconds 0..1
  float start = 0;       // start marker, 0..1 of the file
  float end = 1;         // end marker
  float startOff = 0.5f; // Start Offset knob (0.5 = at the marker)
  float endOff = 0.5f;   // End Offset knob
  // LOOPING
  float loopStart = 0.5f; // Loop Start Offset knob (0.5 = at the Loop Start marker)
  float loopEnd = 0.5f;   // Loop End Offset knob (0.5 = at the Loop End marker)
  float lmS = -1, lmE = -1;   // 9.25: the Loop Start / End markers, 0..1 of the file (-1 = the Start / End marker)
  float xfade = 0;        // 0..1: crossfade = half this x the loop length
  float xcurve = 0;       // -1..1
  int loopRel = 0;        // "Loop In Release": keep looping while the note releases
  int loopAlt = 0;        // "Alt Loop Mode": ping-pong
  // TS
  int ts = 0;
  float tsAmount = 1;    // length, 0.01..8 of the original (9.69: as designed 0 .. 800 %) (9.25: 10 % .. 400 %, the knob's centre = 1)
  int tsFast = 0;        // constant-CPU mode (short grains)
  int tsTrack = 0;       // length follows the host tempo
  // AMP ENVELOPE: attack, decay (to sustain), hold (sustain time in one-shot), sustain, release
  // Length Bound (9.25): attack and release as parts of the sample's length (0..0.5 each), hold as a part of
  // what is left (0..1)
  float lbA = 0, lbH = 1, lbR = 0;
  int vlockD = 0, vlockH = 0;   // 9.25: right-click the Decay / Hold handle: dragging it doesn't change the sustain
  int llock = 0;         // 9.25: Lock layer: Load operations leave it alone (layer setting)
    float attack = 0;      // 0..10 s
  float decay = 0;       // 0..10 s
  float hold = 4;        // 0..60 s
  int holdAuto = 1;      // 9.25: Hold follows the time between the Start and End markers until it is set
  float sustain = 1;     // 0..1
  float release = 0;     // 0..15 s (0 still fades over ~18 ms)
  float aCurve = 0, dCurve = 0, rCurve = 0;   // -1..1
  // FREE ENVELOPE (a modulation source): same shape as the amp envelope
  float feA = 0, feD = 0, feH = 4, feS = 1, feR = 0, feAc = 0, feDc = 0, feRc = 0;
  int feHoldAuto = 1;    // 9.69 (as designed): the free envelope's Hold also follows the sound until it is set
  float pfxTarget[6] = {8, 8, 8, 8, 8, 8};   // before 9.29: which parameter the one Pad FX graph moved (0-7, 8 Mix); only read to convert old projects
  int dlock = 0;          // 9.17 dice / 9.25 Lock pad: its settings and samples can't be changed (pad setting)
  int pcol = 0;           // 9.25: Set colour label (pad setting; 0 = none)
  int dtype = -1;         // 9.17 dice: the type set by hand (ST_*), -1 = from the sound's name / the Library
  // TransMod: what moves this layer's settings
  ModRoute mod[kModRoutes];
  // layer
  int lmute = 0, lsolo = 0;
  int velLo = 0, velHi = 127, fadeLo = 0, fadeHi = 0;   // velocity split (used in Velocity split mode)
  int lout = OUT_PARENT;                    // Layer Mixer: output
  float lsend[kAuxes] = {0, 0, 0, 0};       // Layer Mixer: sends 1-4 (0..1)
  // pad
  int note = -1;         // MIDI note that plays it
  int mute = 0, solo = 0;
  int layerMode = LAYERS_ALL;
  float velsens = 1;     // V-to-A: velocity to amplitude 0..1
  u32 linkLo = 0, linkHi = 0;   // Pad Linking: pads 1-32 / 33-64 that play along
  // Pad Mixer channel
  float padLevel = 0;    // dB (fader), kDbOff = -inf
  float padPan = 0;      // -1..1
  float padPitch = 0;    // semitones -12..12
  int padOut = OUT_PARENT;
  float psend[kAuxes] = {0, 0, 0, 0};
};

// the pad-level part of layer 1's settings, kept when a layer's settings are reset
inline void PadKeepPadFields(PadParams& to, const PadParams& from) {
  to.note = from.note; to.mute = from.mute; to.solo = from.solo; to.layerMode = from.layerMode; to.velsens = from.velsens;
  to.linkLo = from.linkLo; to.linkHi = from.linkHi; to.padLevel = from.padLevel; to.padPan = from.padPan; to.padPitch = from.padPitch;
  to.padOut = from.padOut; memcpy(to.psend, from.psend, sizeof to.psend); to.dlock = from.dlock; to.pcol = from.pcol; to.dtype = from.dtype;
  memcpy(to.pfxTarget, from.pfxTarget, sizeof to.pfxTarget);
}

// layers 2-8 of a pad (layer 1 is the pad's own sample and settings)
struct Layer {
  PadParams p;               // sound settings of this layer
  Sample* sample = nullptr;  // published with AtomicStore
  Str missing;
  FxChain fx;                // Layer Mixer effects
  ChanRun run;
};

struct Pad {
  static const int kLayers = 8;
  PadParams p;                // pad settings + the sound of layer 1
  Sample* sample = nullptr;   // layer 1, published with AtomicStore
  float flash = 0;            // trigger light for the GUI (set by audio, faded by GUI)
  Str missing;                // file that couldn't be loaded (kept so saving doesn't lose it)
  Layer extra[kLayers - 1];   // layers 2-8
  FxChain fx0;                // layer 1's effects
  ChanRun run0;               // layer 1's mixer state
  FxChain pfx;                // Pad Mixer effects
  ChanRun prun;               // pad channel state
  float sendMod[4] = {0, 0, 0, 0};   // Sends graphs: added to the pad's sends by the last sequencer hit (audio thread)
  int cycle = 0;              // round-robin position (audio thread)
  float layerFlash[kLayers] = {0, 0, 0, 0, 0, 0, 0, 0};
  char name[32] = {0};             // 9.25: Rename pad ("" = the first sample's name)
  char lname[kLayers][32] = {};    // 9.25: layer names ("" = the sample's file name)
  // 10.16 (as designed): a missing layer's markers in frames of its file (start, end, loop start, loop end; -1 none),
  //   so a found file gets them where they were, whatever its length; [l][0] < -1.5: none kept
  float missMk[kLayers][4] = {{-2, -2, -2, -2}, {-2, -2, -2, -2}, {-2, -2, -2, -2}, {-2, -2, -2, -2}, {-2, -2, -2, -2}, {-2, -2, -2, -2}, {-2, -2, -2, -2}, {-2, -2, -2, -2}};
  // uniform access to layer l (0..7)
  Sample*& layerSample(int l) { return l == 0 ? sample : extra[l - 1].sample; }
  PadParams& layerP(int l) { return l == 0 ? p : extra[l - 1].p; }
  Str& layerMissing(int l) { return l == 0 ? missing : extra[l - 1].missing; }
  FxChain& layerFx(int l) { return l == 0 ? fx0 : extra[l - 1].fx; }
  ChanRun& layerRun(int l) { return l == 0 ? run0 : extra[l - 1].run; }
  int layerCount() { int n = 0; for (int l = 0; l < kLayers; l++) n += layerSample(l) != nullptr; return n; }
  bool linked(int other) const { return other < 32 ? (p.linkLo >> other) & 1 : (p.linkHi >> (other - 32)) & 1; }
};

// envelope shapes (shared by the engine and the waveform display)
float EnvShapeUp(float x, float curve);
float XfLoopOut(float t, float curve);   // the loop X-Fade: the loop end's level going out (10.46: as designed)
float EnvShapeDown(float x, float curve);
// a loop's tempo guess: bars (1, 2, 4 ...) that put it between 75 and 150 BPM
double AutoBpm(double seconds, double* bars);

struct Voice {
  bool active = false;
  int pad = -1;
  int key = -1;          // MIDI note that started it (for gated notes)
  int mode = MODE_ONESHOT;
  int choke = CHOKE_NONE;
  Sample* s = nullptr;
  double pos = 0, inc = 1;
  double startPos = 0, endPos = 0;
  bool reverse = false;
  float gl = 1, gr = 1;  // velocity x graph pan (x phase); the layer's own gain and pan are its mixer channel
  float gain = 1, mpan = 0;
  // modulation
  float vel = 0, rnd = 0;          // velocity 0..1, a random value -1..1 per hit
  bool modded = false;             // the layer has live routes
  float fA = 0, fD = 0, fH = 0, fS = 1, fR = 0, fAc = 0, fDc = 0, fRc = 0;   // free envelope (samples / level / curves)
  double fRelT = -1;
  float fRelLvl = 0, fVal = 0;
  float glPrev = -1, grPrev = -1;  // last block's gains (smooth ramps)
  float baseCut = 0, baseRes = 0, baseDrive = 0;

  double baseSemis = 0, busSemis = 0;   // the layer's pitch (with the hit's), pad / engine / master Pitch (10.61: semitones)
  int delay = 0;         // pre-delay samples left
  // envelope (10.52: worked out every sample, as designed - it was every 16 samples with a straight line between)
  double et = 0;         // samples since the start
  float eA = 0, eD = 0, eH = 0, eS = 1, eAc = 0, eDc = 0, eRelLen = 1, eRelC = 0, eRelLvl = 0, eRel = 0, eRelHold = 0;
  float eDS = 0;         // when the decay starts (on envAt's clock)
  double eEnd = 0;       // a one-shot's Hold ends here (et)
  float eAk = 0, eDk = 0, eRk = 0;   // the curves' constants (EnvHyp), worked out once
  double eRelT = -1;     // when the release started (-1 = not released)
  float env = 0;
  // filter (9.25: four algorithms)
  bool fOn = false;
  VFilter vf;
  float driveG = 1;      // 9.55: the filter's input gain (Drive)
  float driveGPrev = -1; // 9.61: glides to driveG over each block
  float cutHz = -1, resNow = 0, cutPrev = -1, resPrev = 0;   // 9.62: the filter glides from last block's cutoff / Res (every 8 samples)
  double incPrev = -1;   // 9.62: last block's playback rate - pitch modulation glides over each block (no 32-sample steps)
  // 9.61 (as designed / modern DAWs): a playing voice follows its layer's knobs - Tune / Octave / Fine, Cutoff, Res, Drive,
  // the filter's on / type - on top of what its hit brought (graph lanes, chromatic pitch)
  float hitSemis = 0, hitCut = 0, hitRes = 0, hitDrive = 0;
  signed char hitFtype = 0;
  unsigned char liveAlg = 255, liveType = 255;
  int fadeIn = 0;        // 9.55: samples of the start fade done (3 = none left)
  float relScale = 1;    // per-step decay lane also scales the release
  bool preview = false;
  int age = 0;
  int layer = 0;         // which layer of the pad it plays
  int gateLeft = -1;     // samples until release (sequencer hits on gated pads), -1 = none
  bool wrapRel = false;  // 10.75 (the one-shot export): released as its loop first wraps - its pad's held voices with it
  bool wrapFade = false; // 10.75 (the same, a loop with nothing after its wrap): fades out over 30 samples to the wrap
  bool onePass = false;  // 10.75 (the same): every voice of a pad held for one pass - no Time-stretch grain goes round the loop
  // looping
  bool looping = false, loopAlt = false, loopRel = false;
  bool loopToEnd = false;   // 10.46: the loop ends on the sample's last frame (see releaseVoice)
  double loopA = 0, loopB = 0, xf = 0;   // loop points (frames) and crossfade length
  float xcurve = 0;
  int dir = 1;           // +1 forwards, -1 backwards
  // time-stretch: pos is the source position; two overlapping grains read from it at the pitch rate
  bool ts = false;
  double srcInc = 0, pitchInc = 0;
  int gLen = 0, gHop = 0, gCtr = 0;
  double gPos[2] = {0, 0};
  int gAge[2] = {0, 0}, gDir[2] = {1, 1};
  bool gLoop[2] = {false, false};   // 10.75: the grain started while the voice looped - it goes round the loop to its end
  double gRd[2] = {0, 0};   // 9.64: each grain's read offset, summed sample by sample (so its pitch can glide)
  double pitchIncPrev = -1;
  bool gFirst = false;   // the first grain starts at full level so the attack isn't faded in
  // vintage: 26.04 kHz sample-and-hold, 12-bit
  bool vintage = false;
  double vPh = 1;
  float vL = 0, vR = 0;
};

// messages from the GUI to the audio thread (single producer, single consumer)
struct EngineMsg { int type, a, b; };
enum { MSG_TRIGGER = 1, MSG_STOP_PREVIEW = 2, MSG_PREVIEW = 3, MSG_TRIGGER_LAYER = 4, MSG_RELEASE_GUI = 5, MSG_TRIGGER_PITCH = 6, MSG_PANIC = 7,
       MSG_PAD_AUDITION = 8 };   // 10.71: a = pad * Pad::kLayers + layer, b = vel (0: only stop it) - the browser's preview through the pad   // PITCH: b = vel + 256 * (semitones + 64)
const int KEY_REPEAT = -3;   // 9.27: Pad Repeat hits (recorded like hand-played ones)
const int KEY_GUI = -2;   // voices started by a click: released when the mouse button goes up

struct Engine {
  static const int kPads = 64;
  static const int kVoices = 64;
  Pad pads[kPads];
  Voice voices[kVoices];
  float combBuf[kVoices][2 * VFilter::kCombMax];   // 9.25: the Comb filter's delay lines, one per voice
  // 9.25: global choke groups cut across engines: another engine's hit sets a bit here, this engine cuts at its next block
  int gChokeIn = 0;
  Engine* peers = nullptr;   // the 8 engines (set by the plug-in)
  int myIndex = 0;
  double sr = 44100;
  double tempo = 120;    // host / sequencer tempo (for time-stretch Track)
  float master = 1.f;    // linear gain (only used by the stand-alone render below)
  float busPitch = 0;    // engine + master Pitch (semitones), set by the plug-in
  int index = 0;         // which of the 8 engines this is
  // modulation sources shared by the engine
  ModBank ownBank;                 // TransMod slots S 1..16 of a stand-alone engine
  ModBank* bank = &ownBank;        // 9.29: the plug-in's global slots (it runs them; set with bankShared)
  bool bankShared = false, bankWasRunning = false;
  float macro[4] = {0, 0, 0, 0};   // M 1..4 (0..1), set by the plug-in
  const unsigned char* srcBip = nullptr;   // per source: 1 = bipolar (set by the plug-in)
  float midiMod = 0, midiBend = 0, midiPres = 0;   // its MIDI channel's mod wheel, pitch bend, pressure
  double beatNow = -1;             // transport position (beats), -1 stopped
  double countBeat = 1;            // 9.97: the last half step of the pre-roll, recording: where it is (<= 0, 0 = the downbeat); else 1
  // played hits (MIDI and pad clicks) for pattern recording: a ring the plug-in reads after each block
  struct RecHit { double beat; int pad, vel; int pitch = -999; };   // 9.24: pitch: Chromatic pads (semitones), -999 none
  static const int kRecHits = 512;
  RecHit recHits[kRecHits];
  int recHead = 0;                 // total written (audio thread)
  int voiceCount = 0;    // for the GUI
  // live modulation for the GUI: the newest voice of each pad layer leaves its per-voice sources here every block
  struct ModMon { float env = 0, fenv = 0, vel = 0, rnd = 0; int age = 0; unsigned stamp = 0; };
  ModMon mon[kPads][Pad::kLayers];
  unsigned blockNo = 5;  // incremented every audio block (starts past the monitors' 0 stamps)
  // the GUI's view of a source on a pad layer (bipolar mapped like srcValue); false = no value now (voice source, no voice)
  bool liveSrc(int pad, int layer, int src, float* out) const;
  bool nativeBip(int src) const;            // the source swings -1..1 by itself
  bool srcBipolar(int src) const;           // as set on the strip (Unipolar off)
  float srcShape(int src, float u) const;   // the strip's Unipolar / bipolar setting applied to a raw value
  // 9.14: TransMod on mixer channels and effects (saved with the engine); ownRun / ownFx = its Global Mixer channel (set by the plug-in)
  XRoute xr[kXRoutes];
  ChanRun* ownRun = nullptr;
  FxChain* ownFx = nullptr;
  ChanRun* auxRun[kAuxes] = {};   // 10.8: the Aux and Master channels (XK_AUX / XK_MASTER routes)
  FxChain* auxFx[kAuxes] = {};
  ChanRun* masterRun = nullptr;
  FxChain* masterFx = nullptr;
  XRoute* gxr = nullptr;            // 10.8: the plug-in's Aux / Master routes (engine 1 only applies them)
  float* gLast[kXRoutes];
  int ngLast = 0;
  // a source as a channel destination sees it (voice sources: the layer's / pad's newest voice, the engine: the last hit)
  bool xSrc(int kind, int a, int b, int src, float* out) const;
  float* xTarget(int kind, int a, int b, int par);   // where a route's offset goes (nullptr = nowhere)
  int epoch = 0;         // incremented every audio block (for safe freeing)
  // 10.5 (audio thread): which pads' layer / pad chains have a device, rescanned when gFxGen moves
  static_assert(Pad::kLayers <= 8, "u8 layer masks");
  int fxScanGen = -1;
  u8 fxLayerHas[kPads] = {};   // bit l: layer l's chain has a device
  u8 fxPadHas[kPads] = {};     // the pad's own chain has one
  u8 runLive[kPads] = {};      // bit l: layer l's channel ran (its run.init may still be set)
  u8 padLive[kPads] = {};      // the pad's own channel ran
  float peak[2] = {0, 0};  // output peak since the GUI last looked
  int learnPad = -1;     // next MIDI note is assigned to this pad (MIDI learn)
  // pads held down (MIDI note or mouse): Pad Repeat retriggers them; Full Level plays MIDI notes at one velocity
  unsigned char heldVel[kPads] = {};
  int heldKey[kPads] = {};
  double heldAt[kPads] = {};   // repeat clock (beats) when pressed, -1 = stamped next block
  bool fullLevel = false;
  bool repDefer = false;   // 9.70 (measured): Pad Repeat with Sync to next division while the transport runs -
                           //      a pad pressed now first plays on the next division (the repeat's own first hit)
  int fullVel = 127;
  // 10.38: the host's graph CCs for the note being handed to noteOn (per pad; null = none), and pads it must not sound now
  // (a probability miss, or a hit that comes later - Shift / Repeats)
  const HitMods* noteMods[kPads] = {};
  bool noteSkip[kPads] = {};
  void hold(int pad, int vel, int key) { if (pad >= 0 && pad < kPads) { heldVel[pad] = (unsigned char)Clamp(vel, 1, 127); heldKey[pad] = key; heldAt[pad] = -1; } }
  void unhold(int key) { for (int p = 0; p < kPads; p++) if (heldVel[p] && heldKey[p] == key) heldVel[p] = 0; }
  int learnedNote = -1;  // set by the audio thread when learning finished
  int lastNotePad = -1;
  bool forceFall = false;   // 9.27 Preferences: a Force Layer step on an empty layer falls through to the layer mode
  int stolen = 0;           // 9.27: voices stolen (the status display's voice steal light)  // 9.25: the pad a MIDI note played last (Follow MIDI selects it)

  // GUI -> audio queue
  EngineMsg q[256];
  int qHead = 0, qTail = 0;
  bool post(int type, int a, int b);

  // browser / slicer preview: plays previewSample from previewFrom to previewTo (frames), looping if asked
  Sample* previewSample = nullptr;
  float previewGain = 0.8f;
  int previewOut = 0;       // 9.28: Browser Options > Preview output: 0 Master, k = sub-output k (cueing)
  double previewFrom = 0, previewTo = -1;
  bool previewLoop = false;
  double previewPos = -1;   // playhead of the preview voice (for the slicer display)

  // samples replaced while the audio thread may still read them; freed in idle
  struct Dead { Sample* s; int epoch; };
  Vec<Dead> graveyard;

  void init();
  void setRate(double r) { sr = r; }
  void noteOn(int note, int vel, int delta);
  void noteOff(int note);
  void triggerPad(int pad, float vel01, int gateSamples = -1, const HitMods* mods = nullptr, int key = -1, int onlyLayer = -1,
                  bool linked = false);
  void patternRestart();   // pattern looped: "Round robin reset" pads start again at layer 1
  void allNotesOff();
  void voicesNow();   // 10.75 (the one-shot export): the playing voices' rate, gain, filter as their next block sets them
  void releasePadWith(const Voice& v, int vi, int i);   // 10.75 (the one-shot export): see Voice::wrapRel
  void render(float* outL, float* outR, int n);   // stand-alone: everything summed at unity (tests)
  void render(MixBus& b, int off, int n);          // into the mixer buses (off + n <= kMixChunk)
  bool chanMuted = false;                           // 9.53: the engine's mixer channel is muted (or another engine soloed)
  FxGraveyard fxGy;      // replaced effect DSPs (freed in idle)
  double fxTempo = 120;
  // main thread
  void setPadSample(int pad, Sample* s) { setLayerSample(pad, 0, s); }
  void setLayerSample(int pad, int layer, Sample* s);
  void clearPad(int pad);
  void setPreview(Sample* s);
  void idle();
  void shutdown();
  int padForNote(int note) const;

  void modHitOnly(int pad, float vel01);   // 10.75: what a hit does to the TransMod slots (Reset on Pad), without a sound
  u32 randState() const { return rng; }   // 10.74: the random draws, kept around a one-shot export
  void setRandState(u32 r) { rng = r; }
 private:
  float* lbuf = nullptr;   // [pad][layer][2][kMixChunk]
  float* pbuf = nullptr;   // [pad][2][kMixChunk]
  float* scratch = nullptr;
  MixBus* ownBus = nullptr;
  u8 lused[kPads];
  bool pused[kPads];
  float* lb(int pad, int layer, int ch) { return lbuf + ((pad * Pad::kLayers + layer) * 2 + ch) * kMixChunk; }
  float* pb(int pad, int ch) { return pbuf + (pad * 2 + ch) * kMixChunk; }
  void runChannel(float* L, float* R, int n, FxChain& fx, ChanRun& run, float gain, float pan, bool muted, const float* send,
                  int out, MixBus& b, int off, float* parentL, float* parentR, bool layer);
  Voice* allocVoice();
  void startVoice(Voice& v, int pad, int layer, Sample* s, float vel01, int key, const HitMods* mods);
  u32 rng = FreshSeed();   // (10.30: was a fixed number - the Random source / Random layer order were the same in every copy)
  void releaseVoice(Voice& v, float seconds, float curve = 0.f, bool freeToo = true);
  void cutVoice(Voice& v);
  float envAt(Voice& v, double t, bool* done);
  float freeEnvAt(Voice& v, double t);
  float srcValue(const Voice& v, int src);
  float srcValueUni(const Voice& v, int src);
  void modulateVoice(Voice& v);
  void liveVoice(Voice& v);   // 9.61: follow the layer's knobs
  void applyXRoutes();
  float* xLast[kXRoutes];   // offsets written last block (cleared before the next)
  int nxLast = 0;
};
