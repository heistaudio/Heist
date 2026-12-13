// Heist - VST2 plug-in object
#pragma once
#include "vst2.h"
#include "engine.h"
#include "seq.h"
#include "mixer.h"
#include "song.h"
#include "sampler.h"

#define PLUG_NAME "Heist"
#define PLUG_VENDOR "Heist"
#define HEIST_VER_MAJOR 11
#define HEIST_VER_MINOR 26
#define PLUG_VERSION (HEIST_VER_MAJOR * 1000 + (HEIST_VER_MINOR < 10 ? HEIST_VER_MINOR * 100 : 900 + HEIST_VER_MINOR))   // 9.1 -> 9100, 9.10 -> 9910
#define PLUG_ID 0x52775068     // kept from the first builds so saved DAW projects still open

struct Editor;
struct Settings;

// 10.27: the host doorway - every plug-in format (VST2, CLAP) answers the same few calls; the rest of Heist only talks
// to the host through these
struct HostIf {
  virtual ~HostIf() {}
  virtual VstTimeInfo* time(VstInt32 flags) = 0;   // (audio thread) this block's position, tempo and time signature, or null
  virtual void midiOut(VstEvents* ev) = 0;          // (audio thread) MAPPING: Send Note / Send CC
  virtual void beginEdit(int i) = 0;                // a host parameter is being moved from the editor ...
  virtual void endEdit(int i) = 0;                  // ... and let go
  virtual void automate(int i, float v) = 0;        // its new value (the host records it as automation)
  virtual void paramsChanged() = 0;                 // a host parameter's name changed (a control bound / unbound)
  virtual void sizeWindow(int w, int h) = 0;        // the editor changed its size
  virtual void names(char* prod, char* vend) = 0;   // the host's name (for the log), 256 bytes each
};

// 9.27: a pool of host automation parameters that Learn / "Bind to Host" can tie to any mappable control.
// 9.57 (as designed): the pool comes first, so "Host N" is the host's parameter N; Master and the Macros follow it
enum { PARAM_HOST1 = 0, kHostParams = 128, PARAM_MASTER = PARAM_HOST1 + kHostParams, PARAM_MACRO1, PARAM_TOTAL = PARAM_MACRO1 + 4,
       PARAM_COUNT = PARAM_TOTAL };
// mapping types
enum { MAPTYPE_CONT, MAPTYPE_MOMENTARY, MAPTYPE_LATCHING, MAPTYPE_TRIGGER, MAPTYPE_GATED, MAPTYPE_FLIPFLOP, MAPTYPE_COUNT };   // (9.53: Flip Flop)
// how a preset is loaded: a host session restores everything; a preset honours Lock mappings and the Restore outputs
// preference; Reset (and Open Mappings) always replaces the mappings
enum { LOAD_SESSION, LOAD_PRESET, LOAD_RESET };

struct Plugin {
  // 10.45: made from zeroed memory with nothing written up front (the 8 engines' patterns are most of its ~100 MB: only
  // what is used takes memory, and a new copy opens without clearing it all - replace / undo in a host were slow)
  Plugin() {}
  static void* operator new(size_t n) noexcept { return calloc(1, n); }
  static void operator delete(void* q) noexcept { free(q); }
  AEffect fx;
  audioMasterCallback host = nullptr;   // (VST2 only)
  HostIf* hif = nullptr;                // 10.27: the host, whichever the format
  static const int kEngines = kEngineCount;
  Engine engs[kEngines];     // the classic 8 engines (kits); each has its own pads, patterns and sequencer
  Sequencer seqs[kEngines];
  int cur = 0;               // engine shown in the editor
  Engine* ce = &engs[0];     // engine / sequencer that save, load and pad loading work on
  Sequencer* cs = &seqs[0];
  Engine& E() { return engs[cur]; }
  Sequencer& S() { return seqs[cur]; }
  void setContext(int e) { e = Clamp(e, 0, kEngines - 1); ce = &engs[e]; cs = &seqs[e]; }
  char engName[kEngines][32] = {};   // "" = "Engine N"
  char macroName[4][24] = {};        // "" = "Macro N"
  char slotName[16][24] = {};        // 9.64 (as designed): a TransMod slot renamed on the strip ("" = its type)
  char auxName[kAuxes][24] = {};     // 10.8: an aux channel's name (the classic files give theirs: "Reverb"); "" = "Aux N"
  XRoute gxr[kXRoutes];              // 10.8: TransMod on the Aux and Master channels (their faders and effects); applied by engine 1
  char presetLabel[64] = {};         // 9.27: the info box: the last preset loaded, the last kit loaded per engine
  char kitLabel[kEngines][64] = {};
  unsigned char srcBip[64] = {};     // modulation sources set to bipolar (the strip's right-click "Unipolar" off): value 0..1 -> -1..1
  const char* engineName(int e, char* buf) const;
  Mixer mix;                 // Global Mixer (engine channels, Aux 1-4, Master)
  MixBus* bus = nullptr;
  // transport (shared by every engine)
  bool internalPlay = false;
  bool loopSong = false;
  double internalBeat = 0, lastEnd = 0, internalPrev = 0;
  double lastHostEnd = 0;     // 9.86: where the host's own position (the song may loop it) ended last block
  double hostSubBeats = 0;    // 9.86: a block split where the loop comes round: how far into the host's block this part starts
  // 10.77: the host's loop (its cycle), as last seen: Heist's song loop follows it when the host changes it (-1: not seen yet)
  int hostCycOn = -1;
  bool hostRender = false;   // the host renders (its own position is used as it is: it plays straight on)
  double hostCycA = 0, hostCycB = 0;
  int hostLoopSerial = 0;   // 10.79: counts the song loop changes made by following the host (the editor redraws at once)
  void followHostLoop(const VstTimeInfo* ti);
  bool hostLoopIsOurs() const {   // the song's loop is the host's own: the host's position already comes round in it
    return hostCycOn == 1 && loopSong && fabs(song.loopA - hostCycA) < 1e-6 && fabs(song.loopB - hostCycB) < 1e-6;
  }
  double loopPos(double h, double spb) const;   // a position on the song with Loop on: past the loop's end, back inside it
  int loopSplitAt(int n, double* spbOut);       // where in this block the song's loop comes round (0: it doesn't)
  int countSplitAt(int n, double* spbOut);      // 9.97: where in this block the pre-roll ends (0: it doesn't)
  double songStartBeat = 0;
  volatile int stateSerial = 0;   // bumped by every state / preset / part load (the editor's undo history starts over)   // where the play button starts the song (the SONG ruler's marker)
  volatile int loadSerial = 0;    // 9.27: an engine / kit / pad / pattern load (the editor makes it an undo step)
  // pad bank gear menu: Repeat (held pads retrigger every division), Pad Repeat Timing, Sync to next division, Full Level
  bool padRepeat = false, repeatSync = true, fullLevel = false;
  int repeatDiv = 8;          // index into kRepeatDivs: 1, 1T, 1/2, 1/2T ... 1/64T (8 = 1/16)
  float fullLevelVel = 1.f;
  double freeBeat = 0;        // the repeat clock while the transport is stopped
  bool repWasRunning = false;
  bool lastRunning = false, hostRunning = false;
  double saltBeat = -1e18;   // 10.30: where the last play stopped (a play resumed right there keeps its Variance draws)
  double tempo = 120;
  double songBeat = -1;      // playhead in beats (-1 stopped), for the GUI
  // recording (the classic transport): Record, Retro record, Quantize incoming MIDI, Metronome
  bool recOn = false, recQuant = false, metronome = false;
  bool autoCC = true;
  // 9.24: graphs recorded in real time: a graph (engine, track, type) learns a MIDI CC; while recording, the
  // controller's moves are written into the graph at the steps being played
  struct GraphMap { int ch = -1, cc = -1, e = 0, pad = 0, lane = 0; int val = -1; bool fresh = false; };
  static const int kGraphMaps = 64;
  GraphMap gmaps[kGraphMaps];
  int nGmaps = 0;
  int graphLearn = -1;       // GUI: (engine * 64 + pad) * 64 + lane waits for the next CC
  int graphMapOf(int e, int pad, int lane) const {
    for (int k = 0; k < nGmaps; k++) if (gmaps[k].e == e && gmaps[k].pad == pad && gmaps[k].lane == lane) return k;
    return -1;
  }
  void recordGraphs(double beat);
  bool gateKey[8] = {};       // 9.24: a pattern key / note of the engine is held (a Gated pattern doesn't start on its own)        // 9.24 Preferences: graphs without a CC get one when a pattern goes out as MIDI
  int retroReq = 0;          // GUI: write the last pattern-length of played hits into the patterns
  int recRead[kEngines] = {};
  int runHead[kEngines] = {};   // 9.53: each engine's recHead when the transport last started (Retro)
  float graphRec = 0.5f;     // Graph Rec: a live input knob; moved while recording, it writes the playing step (classic)
  double clickT = 1e9, clickHz = 1000;   // metronome click state (audio thread)
  bool clickBar = false;
  // 9.27: what the Preferences and the Transport options set (the editor keeps them in Heist.cfg)
  struct Prefs {
    bool fallThrough = false, auxPre = false, resetLayer = false, sensing = false, restoreOuts = true;
    int preRoll = 0;              // bars of count-in on Heist's own transport
    bool preRollRecOnly = true, metroRecOnly = false, waitMidi = false;   // (9.53: Wait for MIDI input when recording)
    float metroVol = 0.77f;
    int metroOut = 0;             // 0 Master, k = sub-output k
    bool sendNote = true, sendCC = true;   // Send Note / Send CC for a new instance
    bool lockMaps = true;                  // 9.79: Lock mappings for a new instance (its last state, as designed)
  } prefs;
  void prefsFrom(const struct Settings& st);   // (the editor calls it every frame; init reads Heist.cfg)
  Str metroName;                  // the metronome loaded into metroBar / metroBeat
  int metroSynth = 0;             // the built-in sound when there is no folder: 0 Click, 1 Beep, 2 Woodblock
  void loadMetronome(const char* name);   // main thread
  Sample* metroBar = nullptr;     // 9.27: a metronome from Documents/Heist/Metronomes (bar.wav / beat.wav); null = the click
  Sample* metroBeat = nullptr;
  const Sample* clickS = nullptr;
  double clickPos = 1e9;
  bool counting = false, lastInternal = false;   // the pre-roll (count-in)
  int hostPlayOff = 0;          // 9.97 (as designed): Play switched off while the DAW plays - Heist's patterns stop, the DAW runs on
  bool countedIn = false;       // 9.97: Heist's own transport has just counted in (no Wait for MIDI input after a pre-roll)
  int panicFx = 0;              // 9.97: Panic: every effect's tail is cleared too (the audio thread takes it)
  double countPos = 0, countLen = 0;
  double sensingT = 0;
  int midiInFlash = 0;            // 9.27: incoming MIDI (the status display's indicator)
  // 9.87 (as designed Help > Show MIDI Console): the MIDI that comes in, for the console (status | d1 << 8 | d2 << 16)
  enum { kMidiLog = 1024 };
  u32 midiLog[kMidiLog];
  int midiLogHead = 0;          // (written by the audio thread; the GUI reads up to it)
  int audioCalls = 0;             // process calls (the Audio indicator: red when it stops)
  void recordHits(double beatEnd);
  // MIDI mapping (the MAPPING page): CCs drive macros, the master and the Global Mixer faders; MIDI Learn makes them
  // 9.18: and any knob of a pad / layer (MAPT_PARAM + ((engine * 64 + pad) * 8 + layer) * 256 + field)
  // 9.27: and effect parameters (chain, slot, parameter), Global Mixer channel knobs and modulator knobs
  static const int kFxChains = kEngines * 64 * 8 + kEngines * 64 + kEngines + kAuxes + 1;   // layers, pads, engines, auxes, master
  // 9.28: the Browser's Previous / Next file and Enter folder buttons (17 - 19)
  enum { MAPT_MACRO1 = 0, MAPT_MASTER = 4, MAPT_ENGINE1 = 5, MAPT_AUX1 = 13, MAPT_BROWSE_PREV = 17, MAPT_BROWSE_NEXT = 18, MAPT_BROWSE_ENTER = 19,
         MAPT_EMUTE1 = 20, MAPT_ESOLO1 = 28,   // 9.53: the Global Mixer's engine Mute / Solo (as designed: "Engine 1" / "Mute")
         MAPT_COUNT = 36, MAPT_PARAM = 1000,
         MAPT_PARAM_END = MAPT_PARAM + kEngines * 64 * 8 * 256, MAPT_FXOLD = MAPT_PARAM_END, MAPT_FXOLD_END = MAPT_FXOLD + kFxChains * 96,
         MAPT_GCH = MAPT_FXOLD_END, MAPT_GCH_END = MAPT_GCH + 13 * 8, MAPT_MOD = MAPT_GCH_END, MAPT_MOD_END = MAPT_MOD + kEngines * 16 * 32,
         // 9.29: effect slots have 12 knobs: chain * 96 + slot * 16 + (0-11 knobs, 12 Input, 13 Mix, 14 Output, 15 the chain's Mix);
         // MAPT_FXOLD (8 knobs, then 8-11) is only read from older projects and converted
         MAPT_FX = MAPT_MOD_END, MAPT_FX_END = MAPT_FX + kFxChains * 96,
         // 9.53: any button can be learned - MAPT_BTN + (the button's id & 0xFFFFFF)
         MAPT_BTN = MAPT_FX_END, MAPT_BTN_END = MAPT_BTN + (1 << 24),
         // 9.79 (as designed): any other setting on screen (a drop-down, a stepper, the toolbar's knobs) - MAPT_GVAL + (its
         // id & 0xFFFFFF); the controller's value goes to the GUI, which sets it as a click would
         MAPT_GVAL = MAPT_BTN_END, MAPT_GVAL_END = MAPT_GVAL + (1 << 24),
         // 9.79 (as designed): an engine's own settings - MAPT_ESET + engine * 128 + ESET_*, 64 + track = that track's
         // length in the engine's current pattern; set by the plug-in itself (the editor may be closed), Focus-able
         MAPT_ESET = MAPT_GVAL_END, MAPT_ESET_END = MAPT_ESET + kEngines * 128 };
  enum { ESET_STEPS, ESET_RES, ESET_TMNUM, ESET_TMDEN, ESET_SWING, ESET_PADMODE, ESET_COUNT, ESET_TRACKLEN = 64 };
  // type: MAPTYPE_*; mn / mx: the part of the control's travel the controller covers (0..1)
  // lo / hi / curve / law: a knob's range (its value = lo + (hi - lo) * x ^ curve; law 1 = a fader in dB)
  // focus: acts on the focused engine / pad / layer instead of the one it was learned on
  // host >= 0: bound to host automation parameter PARAM_HOST1 + host instead of a MIDI CC
  struct MidiMap {
    int ch = 0, cc = 0, target = 0, type = 0;
    float mn = 0, mx = 1, lo = 0, hi = 1, curve = 1;
    int focus = 0, host = -1, law = 0;
    char name[40] = {0};
    char path[72] = {0};   // 9.79: where the control is, as the table shows it ("Transport", "Engine 1" ...); empty: worked out
    bool high = false, latch = false;   // (running) the button state for Latching / Gated
    float gv = 0;          // (running) 9.79: the value last sent to a GUI setting (what Send CC / the host read back)
  };
  static bool ValidMapTarget(int t) { return (t >= 0 && t < MAPT_COUNT) || (t >= MAPT_PARAM && t < MAPT_ESET_END && !(t >= MAPT_FXOLD && t < MAPT_FXOLD_END)); }   // (9.53: learned buttons too; 9.79: GUI values, engine settings)
  static bool PtrTarget(int t) { return t >= MAPT_PARAM && t < MAPT_FX_END; }
  // the target for a knob: v points into a pad's layer settings, an effect slot, a Global Mixer channel or a modulator
  // (engine e is looked at first); -1 if it isn't a mappable value
  int paramTarget(int e, const float* v);
  float* paramPtr(int target) const;
  const struct FxParamDef* fxKnobDef(int target) const;   // 10.19: an effect's own knob's definition (null: not one)
  // 9.79 (as designed): a layer's drop-downs (Playback, Choke, the filter's algorithm and type) can be learned: the
  // controller picks an item (0 the first, 127 the last)
  int intParamTarget(int e, const int* v);
  int* intParamPtr(int target) const;
  int intFieldCount(int target) const;   // its number of items
  float esetNorm(int target) const;      // 9.79: an engine setting's value 0..1
  void esetSet(int target, float v);
  static const char* ParamFieldKey(int target);   // 9.79: a layer setting's key ("level" ...), null if it isn't one
  static int FieldTarget(int e, int pad, int l, const char* key);   // 10.19: a layer setting's target by its key (-1: none)
  static int FxTarget(int kind, int e, int pad, int l, int slot, int k);   // 10.19: an effect's knob (kind 0 layer 1 pad 2 engine 3 aux 4 master)
  int focusTarget(int t) const;      // the same control on the focused engine / pad / layer
  bool focusable(int t) const { return FocusableTarget(t); }   // engine / pad / layer controls (not global ones)
  static bool FocusableTarget(int t);
  int focusLayer = 0;                // GUI: the layer being edited (Focus mappings)
  int browseReq[3] = {0, 0, 0};      // 9.28: Previous / Next file, Enter folder pressed from a controller (the GUI takes them)
  static const int kBtnReq = 64;     // 9.53: buttons pressed from a controller (audio pushes, the GUI takes them)
  int btnReq[kBtnReq] = {}; int btnReqHead = 0;
  int gvalReq[kBtnReq] = {}; float gvalReqV[kBtnReq] = {}; int gvalReqHead = 0;   // 9.79: GUI values set from a controller
  float learnLo = 0, learnHi = 1, learnCurve = 1;   // GUI: the clicked knob's range (set before learnTarget)
  int learnLaw = 0;
  char learnName[40] = {0};
  char learnPath[72] = {0};   // 9.79: GUI: the clicked control's path, and the type a new mapping of it starts as (-1: the usual)
  int learnType = -1;
  float hostVal[kHostParams] = {};   // host parameters nothing is bound to
  int mapOfTarget(int t, int from = 0) const;   // the mapping of a control (-1 none)
  float mapNorm(const MidiMap& m) const;        // the control's position 0..1 (the inverse of applyMap)
  void setTargetNorm(const MidiMap& m, int t, float v);
  void bindMap(int target, int ch, int cc, int host);   // GUI / Learn: (re)bind a control
  void hostParamChanged(int k, float v);
  static const int kMaps = 256;
  MidiMap maps[kMaps];
  int nMaps = 0;
  bool learnOn = false;
  // MAPPING page switches: Send Note (pattern hits go out as MIDI notes, engine N on channel N), Send CC (mapped controls
  // send their CC back when they move - controller feedback), Lock (no new mappings / edits), Auto select (the row of the
  // controller you move is selected)
  bool midiOutNote = false, midiOutCC = false, mapLock = true, mapAuto = true;   // (9.79: Lock: its last state, on at first)
  // 9.22 (as classic): a graph can be given a MIDI CC (per engine). Send CC sends only those graphs; a dragged-out .mid
  // uses them, and gives every other graph with data a free CC of its own
  signed char laneCC[kEngines][LANE_COUNT];
  void midiCCMap(int e, int pat, int* ccOfLane);   // the CCs a .mid of this pattern uses (-1 = not exported)
  // 10.39: a graph's CC coming in on its engine's
  // channel is held and shapes that engine's next notes from the host as the graph would (sample and hold)
  signed char liveCC[kEngines][LANE_COUNT];
  Pattern livePat[kEngines];    // the held values as a one-step pattern (the Pad FX graphs read it)
  struct LiveHit { long long at; int e, pad, vel, gate, key; HitMods mods; };
  LiveHit liveHits[256];        // Shift / Repeats: hits from a host note that come later
  int nLiveHits = 0;
  long long clockSamples = 0;   // samples processed (for the hits above)
  u32 liveRng = 0x9E3779B9u;
  HitMods liveMods[Engine::kPads];   // (one per pad; a member, not shared between copies of the plug-in)
  // a Shift-ed note: its hit plays under a key of its own, released when the host's note-off comes, as late as the hit
  int liveOffKey[kEngines][128], liveOffDelay[kEngines][128], liveOffGate[kEngines][128];
  static const int kLiveTok0 = 1024;   // (above the MIDI notes and the channel-10 keys, 512 + note)
  int liveTok = kLiveTok0;           // the next such key
  int liveResetReq = 0;              // a load (another thread): the audio thread clears the held CCs and queued hits at its next block
  void liveRelease(int e, int n, long long when);
  void liveClear();                  // (audio thread)
  bool liveNote(int e, int note, int vel, long long at, double spb);
  int lastMapHit = -1;       // audio thread -> GUI: the mapping a controller just moved
  struct OutNote { int left; unsigned char ch, note; };
  OutNote outNotes[256];
  int nOutNotes = 0;
  int mapSent[kMaps];        // last CC value sent per mapping (-1 none)
  VstMidiEvent outEv[512];
  int nOut = 0;
  int midiOutBase = 0;   // 10.27: where this part starts in the host's block (a block played as two parts)
  bool ready = false;    // 10.27: init is done (before it, the host hasn't got the plug-in yet: nothing is sent to it)
  struct { VstInt32 numEvents; VstIntPtr reserved; VstEvent* events[512]; } outList;
  void midiOut(int delta, int st, int d1, int d2);
  float mapValue(int target) const;   // a mapping target's value, 0..1 (the inverse of applyMap)
  int lastHostSent[kHostParams];      // GUI: host parameters last reported with audioMasterAutomate (x 10000)
  int learnTarget = -1;      // GUI: the control clicked while MIDI Learn is on (the next CC maps it)
  void mapTargetName(int t, char* name, char* path) const;
  void applyMap(MidiMap& m, int value) { applyMapX(m, value / 127.f); }
  void applyMapX(MidiMap& m, float x);   // x: the controller 0..1 (127 / host 1.0 = the top)
  // scenes
  Scene scenes[kScenes];
  int sceneBank = 0, sceneSel = 0;   // (9.53: the first slot is selected, as designed)
  int sceneStartOld = START_IMMEDIATE;   // 9.85: a state saved before the Start mode was per scene: the one mode for all
  int scenePending = -1;     // GUI / MIDI: switch to this scene (applied by the audio thread)
  int sceneActive = -1;
  double sceneAt = -1;
  double sceneWait = -1;     // 9.85 (as designed): samples from this block's start until a waiting scene starts - it
                             // counts down in time, so a stop or a jump of the transport doesn't strand or move it
  // 9.23: song recording / Retro into the song: the audio thread logs every pattern / scene switch it
  // performs, with the pattern's phase, plus the start and end of each playback pass; the GUI turns them into parts
  struct Trig { double beat, phase; signed char kind, engine, pattern, power; bool rec, songOn, wrapped = false; };   // (10.19: wrapped - a switch due at the loop's end, recorded at its start)
  enum { TRIG_SWITCH, TRIG_STATE, TRIG_START, TRIG_END };
  static const int kTrigs = 4096;
  Trig trigs[kTrigs];
  int trigHead = 0;          // written by the audio thread; the GUI reads up to it
  bool recLive[kEngines] = {};   // song recording: this lane plays what is performed, not the song
  int logPat[kEngines], logPow[kEngines];
  int keyReq[kEngines];      // GUI: a pattern key clicked while the song decides (taken by the audio thread)
  double jumpTo = -1;        // GUI: Return to start (Heist's own transport)
  double barBeats = 4;       // beats per bar (the host's time signature)
  void pushTrig(int kind, int e, double beat, bool rec, bool wrapped = false);
  int sceneKey = -1;         // 9.23: the scene slot / note held down right now (Gated patterns play while it is)
  bool sceneUp = false;      // GUI: the scene slot was let go
  void releaseScene(int i, double beat = -1, bool rec = false);
  void snapshotScene(int i);
  void copyEngine(Engine& d, Sequencer& dq, Engine& s, Sequencer& sq);
  void resetEngine(int e);
  void applyScene(int i, double beat);
  Song song;
  int page = 0;              // pattern view: 1 Single (one graph under the grid), 0 a graph per track (10.41: a new instance: Single off - HeistAudio's choice; 10.19-10.40 had it on, as designed)
  int rowLane[64] = {0};     // lane open under each pad's grid row (LANE_NONE = closed)
  int rowLaneX[64][3] = {};  // 9.24: more graph lanes under a track (0 = none)
  int splitLane = LANE_VEL;  // graph shown in Single view
  int dragLane = LANE_VEL;   // "Drag Edits": the graph a vertical drag on a step changes
  Editor* editor = nullptr;
  float params[PARAM_COUNT];
  double sr = 44100;
  int blockSize = 512;
  Str chunk;                 // buffer handed to the host by effGetChunk
  Str lastFolder;            // browser location (saved with the project)
  int selPad = 0;            // selected pad (GUI)
  int bank = 0;              // visible bank of 16 pads (GUI)
  int padMode = 0;           // pad bank mode (GUI): 0 Normal, 1 Chromatic, 2 Velocity, 3 Engine M+S, 4 Sampler, 5 x0x
  // 9.27: Erase mode (the eraser on, or G#6 held on channels 1-9) clears the held pads' events as the playhead
  // passes them; Rpt (the Repeat button, or F#6 held) repeats held pads, and the repeats are recorded
  int eraseGui = 0;
  unsigned eraseMidi = 0;    // engines whose G#6 is held
  int rptMidi = 0;           // F#6 keys held
  Str status;                // last message for the GUI status line
  double statusTime = 0;

  void init();
  void setParam(int i, float v);
  void applyParams();
  // every effect chain (layers, pads, engines, auxes, master) - for saving, rate changes and freeing
  template <class F> void forEachChain(F f);
  void rebuildFx();
  Str save();
  bool load(const char* text, int mode = LOAD_SESSION);
  // 9.27: audio export. source 0 every engine's current pattern, 1 one engine's pattern, 2 the song;
  // files 0 the stereo mixdown, 1 one sub-output (single), 2 the master and every assigned sub-output
  struct RenderReq { int source = 1, engine = 0, pattern = -1, files = 0, single = 1; double tail = 2; bool loop = false;
                     bool (*tick)(void* ctx, float done) = nullptr; void* tickCtx = nullptr; };   // 10.75: now and then - true stops it
  struct RenderOut {
    static void* operator new(size_t n) noexcept { return malloc(n); }   // 10.75: no memory -> nullptr (the caller says so)
    static void operator delete(void* q) noexcept { free(q); }
    Vec<float> ch[64]; int frames = 0, playFrames = 0, rate = 44100; u32 wanted = 0;
    int why = 0; };   // 10.74: why it failed - 1 nothing plays, 2 over 30 minutes, 3 too big for the memory, 4 the host is busy, 5 stopped
  bool renderOffline(const RenderReq& rq, RenderOut& out);   // the editor's thread; stops playback
  // 10.74: one hit of a pad (one-shot export): every output summed, only that pad sounding; fx = through the pad's and its
  //   layers' effects, sends = with the auxes
  struct ShotReq { int engine = 0, pad = 0, vel = 127, norm = 0; bool fx = true, sends = false, crop = true; double tail = 2;
                   bool (*tick)(void* ctx) = nullptr; void* tickCtx = nullptr;   // 10.75: tick: now and then while it renders - true stops it
                   float* part = nullptr; };   // 10.75: how far into this one it is (0..1, an estimate), set before each tick
  int renderShot(const ShotReq& rq, Vec<float>& L, Vec<float>& R, int* rate, float* peak = nullptr);   // (normalized and cropped; -3 stopped)   // 1 heard, 0 silent, -1 the host is busy, -2 no memory
  // (the export's clean start and its way back - renderOffline, renderShot)
  struct OfflineKeep {
    int current[8]; bool power[8], held[8], active[8]; double origin[8]; u32 salt[8], dice[8];
    int sceneActive = -1, scenePending = -1; double sceneAt = -1, sceneWait = -1; bool sceneUp = false;   // 10.75
    double saltBeat, start; bool song, loopSong, rec, metro;
    ModBank mods;   // 10.75: the TransMod slots' running state (an export starts them fresh; the play after goes on as it was)
  };
  bool offlineBegin(OfflineKeep& k, double tempo);
  void freshRuns();   // 10.75: effects and glides as from a fresh start (exports)
  // 10.75: several exports in a row (the one-shots) keep the host's blocks silent from the first to the last - between two
  //   of them the host's play doesn't come through in bits
  int offlineBatch = 0;
  bool batchBegin();
  void batchEnd();
  float offScratch[64][512] = {}, offSilent[2][512] = {};   // (the export's blocks; 10.74: each plug-in its own - two editors can export at once)   // false: the host's audio thread didn't let go (nothing changed)
  void offlineEnd(const OfflineKeep& k);
  int offline = 0, inProcess = 0;   // (the host's process calls get silence while it renders)
  // 10.74: the host's parameter moves during an export wait here (the host's audio thread) and are applied by its next block
  float parkPar[PARAM_TOTAL] = {};
  u8 parkOn[PARAM_TOTAL] = {};
  int parked = 0;
  void hostParam(int id, float v);   // the host's audio thread: setParam now, or parked while an export renders
  int dirtyReq = 0;                 // 10.45: Heist's own change (an edit, its undo / redo, a load from its browser): the host
  int hostLoadSerial = -1;          //   is told on its main thread; a load the host made itself (stateSerial) is not told back
  bool hostLoading = false;         // 10.45: inside a load the host asked for (HostLoad)
  // 10.56 (as designed): the editor's "Loading preset" bar - called after each sample line of a load (file / lfile)
  void (*loadProgress)(void* ctx, float done) = nullptr;
  void* loadProgressCtx = nullptr;
  int progDone = 0, progTotal = 0;
  void progStep() { if (loadProgress && progTotal > 0) loadProgress(loadProgressCtx, (float)++progDone / progTotal); }
  int loadPause = 0;                // 10.45: ... and while a preset / kit / state loads (a count: loads inside loads)
  struct AudioPause {               // 10.45: held for a load - the audio thread never plays a half-loaded kit
    Plugin* p;
    explicit AudioPause(Plugin* q) : p(q) {
      if (__atomic_add_fetch(&p->loadPause, 1, __ATOMIC_SEQ_CST) == 1) {   // (the outermost waits for a block in flight)
        __atomic_thread_fence(__ATOMIC_SEQ_CST);   // (pairs with hostProcess's fence, as the export's)
        double t0 = NowSeconds();
        while (AtomicLoad(&p->inProcess) && NowSeconds() - t0 < 0.4) SleepMs(1);
      }
    }
    ~AudioPause() { __atomic_sub_fetch(&p->loadPause, 1, __ATOMIC_SEQ_CST); }
  };
  void pausedMidi();                // 10.45: a block played as silence while a load runs keeps its note-offs for the next
  bool offlineClock = false;
  double renderTempo = 120;
  struct LoadCtx;
  void loadLine(const char* c, LoadCtx& x);
  void finishOldPfx(LoadCtx& x);
  void finishOldSlots(LoadCtx& x);
  void slotsUsed(int e, int pad, bool* used);
  // 9.29: the 16 TransMod slots are global (every engine reads them)
  ModBank modBank;
  int bankPat[8] = {-1, -1, -1, -1, -1, -1, -1, -1};   // each engine's pattern last block (Reset on Engine Pattern Change)
  float gMidiMod = 0, gMidiBend = 0, gMidiPres = 0;     // the MIDI controllers as Maths sources (any channel)
  void fxSlotsSwapped(const FxChain* ch, int xkind, int e, int ca, int cb, int s1, int s2);   // 9.29
  bool loadEngineText(int e, const char* text, bool kitOnly);
  bool loadEngineTextRaw(int e, const char* text, bool kitOnly);   // (without keeping the locked parts)
  Str saveEngineText(int e, bool kitOnly);
  // File > Open / Save others: one pad, one pattern, an engine's patterns, the MIDI mappings
  enum { PART_PAD = 4, PART_PATTERN = 5, PART_PATBANK = 6, PART_MAPS = 7 };
  Str savePart(int kind, int e, int idx);
  bool loadPart(int kind, int e, int idx, const char* text);
  // Save Pattern As MIDI / Open Pattern From MIDI (standard MIDI files, the pads' notes)
  void patternToMidi(int e, int pat, Vec<u8>& out);
  // rowBase >= 0 (10.41, a .mid dropped on the grid): the file's notes keep their spacing, its lowest note (noteLo) on pad
  // rowBase; otherwise each note goes to the pad set to that MIDI note
  bool midiToPattern(int e, int pat, const u8* d, int n, int rowBase = -1, int noteLo = 0);
  static bool MidiNoteSpan(const u8* d, int n, int& lo, int& hi);   // 10.41: the lowest and highest note-on in a .mid
  bool fileRestore = false;   // 10.8: a saved file's sample lines are being restored (no new-sample defaults)
  bool loadPadFile(int pad, const char* path, int layer = 0);
  bool shareLoaded = false;   // while restoring: reuse a file already loaded on another pad
  void setStatus(const char* s) { status = s; statusTime = NowSeconds(); }
  VstIntPtr dispatch(VstInt32 op, VstInt32 idx, VstIntPtr val, void* ptr, float opt);
  void process(float** in, float** out, int n);
  void processBlock(float** in, float** out, int n);
  void beginEdit(int i) { if (hif) hif->beginEdit(i); }
  void endEdit(int i) { if (hif) hif->endEdit(i); }
  void automate(int i, float v) { setParam(i, v); if (hif) hif->automate(i, v); }
  // 10.27: shared by every format
  void hostProcess(float** in, float** out, int nOuts, int n);    // a block, or silence while an export renders
  void midiIn(int delta, u8 st, u8 d1, u8 d2);                   // one incoming MIDI message (call sortMidiIn after a block's)
  void sortMidiIn();
  void paramName(int idx, char* out, int max);
  void paramLabel(int idx, char* out, int max);
  void paramDisplay(int idx, char* out, int max);
  void setRate(double rate);
  void stopVoices();
  void editorIdle();                                             // the editor's and the engines' housekeeping (main thread)
  void destroy();                                                // everything shut down and freed (the object itself too)

  // pending MIDI (sample-accurate within the block)
  struct Ev { int delta; u8 st, d1, d2; };
  Ev evs[1024];
  Ev evsSplit[1024];   // 9.86: a block's events while it is played as two parts
  int nev = 0;
  static const int kMaxHits = 2048;
  SeqHit hits[kEngines][kMaxHits];   // sequencer hits of the current block, per engine
  int nhits[kEngines];
  // 9.30: the Sampler. The input is copied first (hosts may hand the same buffers in and out)
  SamplerRec smp;
  static const int kSmpMax = 16384;
  float smpIn[2][kSmpMax], smpSrc[2][kSmpMax];
  void samplerBlock(float** out, int n, const SmpCtx& c);
  bool loadPadFileTo(int engine, int pad, const char* path, int layer);
  // 9.34: a synth drum kit preset: its sounds rendered onto pads 1-8, its patterns into patterns 1-12 (locks kept)
  bool importSynthKit(int e, const struct SynthKit& k, Str* msg);   // loadPadFile on another engine
  // 9.31: locked pads, layers, patterns and tracks come through a kit / engine / pad / pattern load
  struct LockKeep;
  LockKeep* keepLocks(int e, bool pads, bool pats, int onlyPad = -1);
  void restoreLocks(int e, LockKeep* k);
  bool lockRestoring = false;
  // where a take goes by the Assign mode (Single / Next Layer / Next Pad / Next Layer and Pad); false = nowhere (full / locked)
  bool samplerTarget(int assign, int engine, int pad, int selLayer, int* outPad, int* outLayer);
};

// editor (implemented per platform)
struct Editor {
  virtual ~Editor() {}
  virtual bool open(void* parent) = 0;
  virtual void close() = 0;
  virtual void idle() = 0;
  virtual bool isOpen() = 0;
  virtual bool key(int ch, int vkey, int mods, bool down) = 0;   // 9.42: a key the host passes on (true: taken)
  // 10.45: the host's own loads / saves keep the window's drawing out (Linux: the window may draw on a thread of its own
  // while a long load runs on the host's thread)
  virtual void hold(bool on) { (void)on; }
  int w = 1100, h = 700;
};
struct UiHold {   // 10.45: held for a host's load / save (see Editor::hold)
  Editor* e;
  explicit UiHold(Editor* ed) : e(ed) { if (e) e->hold(true); }
  ~UiHold() { if (e) e->hold(false); }
};
struct HostLoad {   // 10.45: a state the host loads (a project, its undo / redo, a replaced copy): the audio paused, the
  Plugin* p;        //   window held, not reported back as Heist's own change
  UiHold hold;
  Plugin::AudioPause pause;
  explicit HostLoad(Plugin* q) : p(q), hold(q->editor), pause(q) { p->hostLoading = true; AtomicStore(&p->dirtyReq, 0); }
  ~HostLoad() { p->hostLoading = false; }
};
Editor* CreateEditor(Plugin* p);
Str FxPresetFolder(int type, bool create);   // 9.29: Documents/Heist/Effects/<device> (type 0: Chains)
void LoadFxUserDefaults();
