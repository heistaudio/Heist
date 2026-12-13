// File system helpers for the sample browser (UTF-8 paths on both platforms).
#pragma once
#include "base.h"

struct DirEntry {
  Str name;    // shown
  Str path;    // full path
  bool dir = false;
  int icon = 0;   // 0 file/folder, 1 drive, 2 home
  int type = -1;  // 9.17 Library lists: the sound's type (ST_*), -1 elsewhere
  Str sub;        // 9.17 Library lists: the folders between the pack and the file ("Drums/Kicks")
  int tsrc = 0, tconf = 0;   // 9.17: where the type came from (TS_*), how sure the sound guess is (0..100)
  long long size = -1;       // 9.28: bytes (files), for the Size column / sorting / search
};

#ifdef _WIN32
static const char kSep = '\\';
#else
static const char kSep = '/';
#endif

// lists folders, audio files (.wav .aif .aiff) and Heist files, folders first, natural order
bool ListFolder(const char* path, Vec<DirEntry>& out, const char* onlyExt = nullptr);   // 9.29: onlyExt: just those files (".phfx")
// "Places" root: drives / home / common folders / favourites
void ListPlaces(Vec<DirEntry>& out, const Vec<Str>& favourites);
Str ParentFolder(const char* path);   // "" means the Places root
Str JoinPath(const char* dir, const char* name);
bool IsAudioFile(const char* name);
bool IsMidiFile(const char* name);   // 9.28: .mid / .midi (listed in the Browser, opened as patterns)
// 9.28: the Browser's file kinds (View menu bits, Type column): 0 folder, 1 audio, 2 preset, 3 engine, 4 kit, 5 pad, 6 pattern,
// 7 pattern bank, 8 mappings, 9 MIDI
enum { FK_FOLDER, FK_AUDIO, FK_PRESET, FK_ENGINE, FK_KIT, FK_PADF, FK_PATTERN, FK_BANK, FK_MAPS, FK_MIDI, FK_KINDS };
int EntryKind(const DirEntry& e);
const char* EntryKindName(int k);
bool AudioLength(const char* path, double* seconds, double* rate = nullptr);   // from the file's header (WAV / AIFF)
int HeistFileKind(const char* name);     // 1 .phpreset, 2 .phengine, 3 .phkit, 0 other (10.8: and imported preset / kit)
int ForeignFileKind(const char* name);   // 10.8: 1 imported preset, 3 its kit, 0 other
// 10.8 (xmlimport.cpp): such a file's XML -> Heist's own text (a preset's or a kit's); note: what didn't come across
bool ConvertForeignText(const char* xml, const char* path, int kind, Str* out, Str* note);
Str HeistFolder(const char* sub, bool create = true);   // Documents/Heist[/sub] ("" if no home folder)
bool FolderExists(const char* path);
void MakeFolder(const char* path);   // 9.27
bool FileExists(const char* path);
int NaturalCompare(const char* a, const char* b);

// settings shared by every instance (favourites, last folder, auto-preview)
struct Settings {
  Vec<Str> favourites;
  Vec<Str> favSounds;     // 9.21: sounds marked as favourites (right-click a sound)
  Str lastFolder;
  bool autoPreview = true;
  int theme = 1;         // THEME_* (9.38: HEIST Dark by default; 10.81: Midnight; 11.26: HEIST Dark again - THEME_HEIST_DARK - for a first run)
  int uiScale = 0;        // (before 9.18: the zoom; not used any more)
  int winW = 1400, winH = 851;   // 9.18: the window size (the grip at the bottom right)
  int treeW = 115;       // the browser's tree column (0 .. 172)
  int utilW = 300;       // 9.15: the browser column's width (0 = closed, else 250 .. 600)
  int padSplit = 587;    // the browser / pad bank divider (134 .. 805)
  bool autoLoad = true;  // browser "A Load": clicking a sound loads it into the selected pad / layer; the slicer sends slices as you slice
  bool sliceMode = false; // browser "Slice": opening a file opens the slicer (always off when Heist starts)
  bool previewPad = false; // 10.71: with A Load, a file clicked is heard from the pad it lands on (its effects, tuning, envelope)
  static const int kRecent = 5;   // 10.19 (as designed): the last 5 presets
  Vec<Str> recent;        // File > Open Recent (newest first)
  int tmKeepTrig = 0;      // 9.29: TransMod: keep a slot's Trigger options when its modulator is replaced
  int followSong = 0;     // 9.23: Transport options: Follow playback cursor (the Song page scrolls with the playhead)
  int playHost = 1;       // 9.18: Heist's Play button starts / stops the DAW (Space in the host); 0 = Heist plays on its own
  float diceSimilar = 0;
  // 10.59 Generate (the pattern toolbar's Generate... panel): genre, Original / Varied / Mixed, what a click changes, where
  //   the sounds come from ("" = All sounds, else a Library folder's path)
  Str genGenre;
  int genMode = 1;
  bool genPat = true, genSnd = true, genSwing = false;
  Str genRoot;
  // 9.24 Preferences and the swing templates made by Extract timing / Import MIDI template
  bool swapAddDelete = false;   // the pattern editor: right-click adds, left-click deletes
  bool rightClickMenu = false;  // the pattern editor: a plain right-click opens the event / graph menu
  bool followMidi = true;       // 9.25: Pad selection follows MIDI (9.53: on by default, as designed)
  bool engFollowMidi = false;   // 9.52: Engine selection follows MIDI
  bool autoCC = true;           // graphs without a MIDI CC get one when a pattern goes out as MIDI
  Vec<Str> swingTpls;           // "name|v0,v1,...,v15" (offsets in steps)
  // 9.27: the Preferences panel
  bool forceFallThrough = false;   // a Force Layer step on an empty layer plays the layer mode's choice instead
  bool quantizeLoops = false;      // loops extracted from the slicer leave out their Shift values
  bool auxPreDefault = false;      // new projects: the aux sends are pre-fade
  bool resetLayerOnLoad = false;   // a sample loaded into a layer resets the layer's settings
  bool activeSensing = false;      // MIDI out: active sensing every 300 ms
  bool restoreOutputs = true;      // presets set the output selectors
  bool hidePtr = true;             // 9.50: a knob being dragged hides the pointer (it moves on past the screen's edge)
  int browserText = 0;             // 11.27: the browser's text size - 0 Normal, 1 Large, 2 Larger
  bool showTips = true;            // 11.27: tooltips on (off: only the value tip while a knob / slider is turned)
  bool keyControls = true;         // 9.87 (as designed): Respond to keyboard controls - Heist's own shortcut keys
  bool extKeys = false;           // 10.37 (as designed): Respond to extended keyboard controls - Space plays, Return plays the pad
  bool yVelPads = false;           // 9.87 (as designed): Use Y-axis pad velocity mode - a pad click's height sets its velocity
  int midiOctave = -2;             // the lowest octave's number: -2, -1 or 0 (MIDI numbering)
  int undoStages = 20;             // 8 .. 128 (9.87: 20 by default, as designed)
  Str metronome;                   // "" = the built-in click, else a folder name under Documents/Heist/Metronomes
  int shading = 1;                 // pattern shading: 0 Fixed, 1 Adaptive, 2 Cyclic, 3 Off
  int modRemove = 0;               // removing a modulator: 0 ask, 1 always remove its depths, 2 never, 3 ALT decides
  Str docsPath;                    // "" = Documents/Heist
  bool saveSamples = false;        // Tools: Save samples with presets
  int uiPct = 100;                 // UI scaling: 100, 110, 120, 125, 135, 150 .. 250, 300 % (11.10, as designed)
  // 9.28: the Browser - View options, columns, sorting; search options and recent / saved searches; shortlists;
  // favourite names and colour labels; folders whose files don't open in the slicer; the preview output; hidden dividers
  int viewMask = 0x3FF;            // the FK_* kinds shown (bit per kind; FK_FOLDER = folders)
  bool colType = false, colSize = false;
  int sortBy = 0;                  // 0 name, 1 type, 2 size
  bool sortDesc = false;
  bool searchSub = false, searchFav = false;
  Vec<Str> recentSearches;         // newest first
  Vec<Str> savedSearches;          // "name\tcolour\tfrom\tsub\tfav\tadvanced\tmatchAll\tterm\t(attr\tcond\tterm) x 3"
  Vec<Str> shortlists;             // "name\tcolour\tpath\tpath..."
  Vec<Str> favMeta;                // "path\tname\tcolour" (a favourite's own name / colour label)
  Vec<Str> noSlice;                // folders: Disallow slicing of files in this folder
  int previewOut = 0;              // 0 Master, k = sub-output k
  bool padsTrack = false;          // 9.72 (the design's browser options): selecting a pad shows its sound's folder
  int treeWLast = 115, padSplitLast = 587, utilWLast = 300;   // what a double-click on a divider brings back
  // 9.27: the Audio Export panel
  int exSource = 0, exFiles = 0, exSingle = 0, exNorm = 0;   // (10.57: All Engine Patterns, as designed panel)   // source: all engines / current engine / song / (10.74) one-shots; normalization: prompt / if clipping / always
  float exTail = 0.f;              // seconds (10.35: 0, as designed measured - its default export is the pattern alone)
  bool exLoop = false, exCrop = false;   // (10.57: AutoCrop off, as designed panel)
  // 10.74: Source 3, One-shots (pads): each hit's velocity, through the pad's effects, with its sends, its tail and AutoCrop
  int exShotVel = 127;
  bool exShotFx = true, exShotSends = false, exShotCrop = true;
  float exShotTail = 2.f;
  Str defaultPreset;               // Tools: Save as default preset (loaded at launch and by Reset); "" = none
  // 9.27: Transport options
  int preRoll = 0;                 // bars: 0, 1, 2, 4
  bool preRollRecOnly = true;
  bool metroRecOnly = false, waitMidi = false;
  float metroVol = 0.77f;          // 0..1 (9.53: the design's default)
  int metroOut = 0;                // 0 Master, 1.. the sub-outputs
  // 9.27: Send Note / Send CC keep their last state for the next launch
  bool sendNote = true, sendCC = true;
  bool lockMaps = true;   // 9.79 (as designed): Lock mappings' last state, the default for the next launch
  // 9.30: the Sampler's controls (the Thru level is the Browser's Preview Volume); the slicer's ruler units
  int smpSource = 1, smpChan = 0, smpTrig = 3, smpAssign = 1;   // Master (9.52, as designed), Stereo, Threshold, Single
  float smpGain = 0, smpStart = -19.18f, smpStop = -43.41f, smpSecs = 1, smpThru = 0;   // (9.53: the design's thresholds)
  bool smpMonitor = false, smpLenSecs = false;
  int smpBars = 1, smpBeats = 0;
  bool slClassify = false;         // 10.33: the slicer's Classify (as the classic slicer: it stays on for the next loop)
  bool slBeats = false;            // the slicer's ruler in Beats (else seconds)  // 9.17 the dice's Similar knob: 0 any sound of the type .. 1 only the closest few
  void addRecent(const char* path);
  void load();
  void save();
};
Str ConfigPath();
extern Str gDocsPath;   // 9.27: Preferences > Documents path ("" = Documents/Heist)
Str DragTempDir();   // 9.21: the temp folder dragged-out .mid files go to

// a small text log next to Heist.cfg (heist-log.txt): what A Load and file loading did, for bug reports
void HeistLog(const char* fmt, ...);
