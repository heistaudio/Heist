// The editor screen (classic layout), independent of the window system. A platform window feeds Input and blits Canvas.
#pragma once
#include "plugin.h"
#include "slice.h"
#include "gui.h"
#include "files.h"
#include "library.h"

struct WaveCache {
  int serial = -1, width = 0;
  double a = 0, b = 1;     // view the columns were made for
  float mn[2048], mx[2048];
};

struct SlMark { int pos; bool locked; signed char type = -1; };   // 10.33 type: the slice starting here, set by hand (-1: as heard)
struct SlicerState {
  bool open = false;
  Str path;
  Sample* s = nullptr;
  int a = 0, b = 0;                 // start / end markers (frames)
  Vec<SlMark> marks;                // slice points after the start, ascending
  SliceCache flux;                  // 10.38: the detector's analysis of this sample (Sensitivity drags and markers reuse it)
  bool transient = true;            // off = Divide
  float sens = 0.75f;
  int divisions = 16;
  bool autoTempo = true;
  double bpm = 120, bars = 1, beats = 0;
  bool useLayers = false;
  bool classify = false;            // 10.33 (the classic slicer's Classify): kicks to pads 1-4, snares 5-8, hihats 9-12, percussion 13-16
  signed char type0 = -1;           // 10.33: the first slice's type set by hand (-1: as heard)
  Vec<signed char> heard;           // 10.33: each slice's type as heard (0 kick, 1 snare, 2 hihat, 3 percussion, 10.67: 4 melodic)
  Vec<int> heardA, heardB;          //        and the slice it was heard for (a slice not changed isn't heard again)
  u32 heardKey = 0;                 //        for these slices
  Vec<int> same;                    // 10.67: per slice, the earlier slice of its type it is the same sound as (-1: none)
  Vec<int> lead;                    // 10.76: per slice that others are the same sound as, the one of them that goes on the pad
  u32 sameKey = 0;
  int leftOut = 0;                  // 10.67: slices Classify found no pad for
  int hoverA = -1, hoverB = -1;     // 10.33: without Classify, the slice pointed at, heard
  signed char hoverType = 3;
  int tool = 0;                     // 0 insert, 1 remove, 2 lock, 3 drag
  bool loopPreview = false;
  double viewA = 0, viewB = 1;
  int dragMark = -1, dragSlice = -1;
  bool patDirty = false, changed = false;
  Str snapshot;                     // project before slicing (Cancel restores it)
  Str savedPath0, savedEngine[8], savedKit[8];   // 10.17: File > Save's files then (Cancel puts them back with the project)
  int session = -1;                 // 10.17: the project the snapshot is (a save of another one doesn't change those)
  int undoPushes0 = 0;              // 10.19: the undo steps made before it opened (Cancel drops the ones made since)
  bool histTouched = false;         // 10.19: Undo / Redo pressed while it was open
};

// a one-line text being edited (caret and selection are byte offsets; Heist's text is plain ASCII)
struct TextEdit {
  Str text;
  int caret = 0, anchor = 0;   // the selection runs between anchor and caret
  bool active = false;         // has the keyboard
  int scrollX = 0;             // pixels the text is shifted left so the caret stays in view
  int selA() const { return caret < anchor ? caret : anchor; }
  int selB() const { return caret < anchor ? anchor : caret; }
  bool hasSel() const { return caret != anchor; }
  void selectAll() { anchor = 0; caret = text.len; }
  void setText(const char* t) { text = t; caret = anchor = text.len; scrollX = 0; }
  void replaceSel(const char* ins, int n) {
    int a = selA(), b = selB();
    Str t;
    t.set(text.c(), a);
    t.append(ins, n);
    t.append(text.c() + b);
    text = t;
    caret = anchor = a + n;
  }
};
enum { TEXT_NONE = 0, TEXT_ENTER, TEXT_ESC, TEXT_CHANGED };

// a modulation destination as the editor sees it: a layer setting (routes on the layer) or a mixer channel / effect setting
struct ModT {
  PadParams* pp = nullptr;
  int dst = -1;                                // MD_* (with pp)
  int kind = XK_NONE, a = 0, b = 0, par = 0;   // XK_* / XP_* (routes on the engine eng)
  int eng = -1;
  float range = 1;                             // value units a depth of 100 % moves
  bool ok() const { return pp ? dst >= 0 : kind != XK_NONE; }
};

static const int kUtilMin = 272, kUtilMax = 600;   // the classic browser column: 272 - 600 px wide, or closed (the design: 250 - Heist's extra pad bank buttons need the 22 px)

struct DieRoll { double t = -1; u8 face = 3, from = 3; };   // 10.64: a die picture: the face it shows, when it last rolled
struct App {
  // 10.45: from zeroed memory (its Patterns - clipboards - start empty that way: see Pattern)
  static void* operator new(size_t n) noexcept { return calloc(1, n); }
  static void operator delete(void* q) noexcept { free(q); }
  static const int BW = 1400, BH = 851;   // 9.18: the layout as designed (the default size); bigger windows stretch it
  static const int MINW = 1160, MINH = 665;   // 10.41: the smallest window, as designed (measured): the grid and browser shorter, the right side cut off
  int W = BW, H = BH;                      // the window now (logical pixels)
  // the window's size in pixels (the saved logical size times the UI scaling)
  static void SavedSize(int* w, int* h) {
    Settings s;
    s.load();
    float sc = kUiScales[ScaleIndex(Clamp(s.uiPct, 100, 300))];   // (11.10: rounded as the canvas rounds - the host's frame fits it exactly)
    *w = (int)floorf(Max((int)MINW, s.winW) * sc + 0.5f);
    *h = (int)floorf(Max((int)MINH, s.winH) * sc + 0.5f);
  }
  static int ScaleIndex(int pct) { int si = 0; for (int i = 0; i < UI_SCALES; i++) if (kUiScales[i] * 100 <= pct + 0.5f) si = i; return si; }
  Plugin* p;
  ~App();
  Canvas cv;
  Input in;
  Ui ui;
  Settings settings;
  // browser
  Str folder;              // "" = Places
  Vec<DirEntry> entries;
  Vec<DirEntry> places;    // left tree
  Vec<Str> back, fwd;      // browser history
  int sel = -1;            // selected entry
  float scroll = 0;        // rows (what is shown: glides to scrollT)
  float scrollT = 0;       // where the list is going (the wheel and the selection move this; smooth scrolling)
  int listVisible = 10;    // whole rows the list shows (set while drawing)
  bool animNext = false, animLast = false;   // something is moving: draw the next frame soon (smooth scrolling, menus)
  int visPos(int entry);   // the entry's row in the filtered list (-1: filtered out)
  void selectStep(int d);  // the next / previous row of the filtered list
  void padsTrackFrame();   // 9.72: Pads track browser location
  int padsTrackPad = -1;
  void loadRandomToPads(); // 9.72: Load random sounds to pads
  void scrollShow(int row);
  bool searchOn = false;   // the browser's search field has the keyboard
  TextEdit stepsEdit;      // the pattern's Steps box, typed into after a click
  TextEdit tmEdit;         // 9.24: a Tempo Modifier number being typed
  int tmEditWhich = -1;
  bool gateKeyGui = false;
  int graphLearnWas = -1;
  void clearPfxGraph(int pad, int slot);
  // 9.24 pattern keys: where they are (drops and drags), the drag, the menu, Convert timing
  Rect keyR[24];
  unsigned keyRFrame = 0;
  bool keyDragMoved = false;
  int convertPat = -1, convertSteps = 16, convertRes = 1;
  bool convertAll = false;
  int keyAt(int x, int y) const;
  bool dropOnKey(int key, const char* path);
  void keyMenu(int pat, int x, int y);
  void keyMenuResult();
  void drawConvert();

  int swingIdx[256] = {}, swingCount = 0, swingBase = 0;   // 9.24: the swing menu's user templates (9.74: from swingBase)
  int swingRenAt = -1, swingDelAt = -1, swingKnobAt = 0;   // 10.68: the Rename / Delete sub-menus, then the knob's Reset / Edit
  void swingMenu(int x, int y, bool knob = false);
  void swingMenuResult();
  void addSwingTemplate(const char* base, const float* v);
  void renameSwingTemplate(int i, const char* name);   // 10.68: one of your own templates renamed / deleted
  void deleteSwingTemplate(int i);
  void extractGroove(int pat);
  bool importSwingMidi(const char* path);
  Str searchStr;           // filters the list (names containing it) - applied with Enter, like classic
  TextEdit searchEdit;     // the text being typed in the search field
  // ---- 9.28: the Browser
  int treeDropKind = -1, treeDropIdx = -1;   // the sidebar row a dragged file / folder would drop on (3 Favourites, 6 a shortlist)
  Vec<u8> selMark;         // multiple selection (SHIFT-click a run, CTRL-click to add), aligned with entries
  int selAnchor = -1;
  bool isSel(int i) const { return i == sel || (i >= 0 && i < selMark.n && selMark[i]); }
  void clearMarks() { selMark.clear(); selAnchor = -1; }
  int selectedPaths(Vec<Str>& out, bool audioOnly, int maxN);
  int nextFreeLayer(int pad);
  void loadNextFree(int pad, const char* path);   // ALT: the pad's next free layer
  void loadIntoPad(int pad, const Vec<Str>& files, bool alt);   // a drop: layer 1 on (all layers replaced), or the free layers
  Vec<Str> dragFiles;      // what a Browser drag carries (up to 8 files, or one folder)
  bool dragDir = false;
  void applySort();        // View options: Sort by name / type / size, ascending / descending
  // searches: simple or advanced (3 conditions), in the folder, its sub-folders, the favourites
  struct SearchCond { int attr = 0, cond = 0; Str term; };
  struct SearchDef { Str name; int colour = 0; Str from; bool sub = false, fav = false, adv = false, all = true; Str term; SearchCond c[3]; };
  SearchDef curSearch;     // the search the results list shows
  Vec<DirEntry> searchRes;
  Str searchFrom;          // the location the search was made from (Navigate to parent goes back there)
  Str searchKeep;          // 10.13: the last search's text, still shown in the box in other folders (as designed)
  bool searchCleared = false;   // 10.12: the x cleared the text of a sub-folder / favourites search; its results stay (as designed)
  Str treeSel;             // 10.12: the sidebar place last clicked - it stays lit wherever the list goes (as designed)
  bool treeSelSet = false;
  bool advOpen = false;    // the Advanced search controls are shown
  SearchCond advCond[3];
  bool advAll = false;   // 9.73: off by default, as designed
  TextEdit advEdit[3];
  void runSearch(SearchDef d, const char* listPath);
  bool searchMatch(const SearchDef& d, const DirEntry& e);
  void searchWalk(const SearchDef& d, const char* dir, int depth, int* budget);
  static Str EncodeSearch(const SearchDef& d);
  static bool DecodeSearch(const char* s, SearchDef& d);
  void drawAdvSearch(int x, int y, int w);
  Str parentOf(const char* f);
  static bool IsVirt(const char* f) { return f && f[0] == '\x02'; }   // search results, a shortlist, a saved search
  // shortlists (name, colour, files) and favourites' names / colours (settings)
  static void SplitTabs(const char* s, Vec<Str>& out);
  static Str JoinTabs(const Vec<Str>& v);
  int shortlistNew(const char* name, const Vec<Str>* files);
  void shortlistAdd(int k, const Vec<Str>& files);
  void shortlistExport(int k, bool asFav);
  int favMetaIndex(const char* path) const;
  void setFavMeta(const char* path, const char* name, int colour);
  Str favName(const char* path) const;
  int favColour(const char* path) const;
  bool sliceAllowed(const char* filePath) const;
  void deleteSliceInfo(const char* filePath);
  void pathMenu(const char* dir, const char* name, int x, int y);   // 10.12
  void pathMenuResult();
  Vec<Str> pendingAddPaths;   // files waiting for the name of a new shortlist
  // menus: files (right-click in the list), sidebar items, view options (right-click the column headings), browser options
  int menuSideKind = -1, menuSideIdx = -1;
  int menuSideX = 0, menuSideY = 0;   // 10.81: where that right-click was (its Library... follow-up opens there)
  Str menuSidePath;
  void filesMenu(int entry, int x, int y);
  void filesMenuResult();
  void sideMenu(int kind, int idx, const char* path, int x, int y);
  void sideMenuResult();
  void viewMenu(int x, int y);
  void viewMenuResult();
  void browserOptions(int x, int y);
  int padHolds(int pad, int layer, const char* path);   // 10.71: the layer of the pad this file is on (Preview through the pad), -1 none
  void togglePreviewPad();
  void browserOptionsResult();
  void previewToggle();
  void browserRemote();       // Previous / Next / Enter from a MIDI controller or host parameter
  int treeScrollX = 0, listScrollX = 0, treeScrollY = 0;
  bool treeShut[8] = {};   // the browser tree's closed sections (Content, Places, Drives, Favourites, ...)
  // 9.17 Library views (folder = kLibAll or one pack): the flat list follows the index, a type filter, a cached search
  int libVer = -1;         // the index version the list was built from
  int libType = -1;        // show only this type (-1 all)
  int entriesGen = 0;      // bumped whenever entries change
  Vec<int> visRows;        // the list rows after the search / type filter
  int visGen = -1, visType = -2, visMask = -1;
  Str visSearch;
  void libList(const char* path, Vec<DirEntry>& out);
  void libRefresh();
  void libMenus();
  Str TypeWhy(const DirEntry& en);
  void soundMenu(int entry, int x, int y);
  void sortBySimilar(int entry);
  int menuEntry = -1;      // the sound the right-click menu is about
  int menuEntryX = 0, menuEntryY = 0;   // 10.81: where that right-click was (a follow-up menu opens there, by the folder)
  Str simName;             // the list is ordered by likeness to this sound ("" = by name)
  // 9.17 dice: unlocked pads get a random sound of the same type from the Library; back undoes a roll
  struct DiceStep { int eng = 0, n = 0; int pad[64]; Str path[64]; float st[64], en[64]; };
  Vec<DiceStep*> diceHist;
  u32 diceRng = 0;
  // 9.70: what each pad (per engine) got from the last few rolls, so the dice doesn't keep coming back to the same sounds
  static const int kDiceRecent = 8;
  u32 diceRecent[8][64][kDiceRecent] = {};
  u8 diceRecentPos[8][64] = {};
  int padDiceType(int pad, int* src = nullptr);   // ST_* (src: TS_USER set by hand, TS_NAME / TS_SOUND from the Library or the name)
  int diceScopeRoot();
  bool soundOf(Sample* s, float* f);              // its measurements (sound.h)                            // the pack the dice takes from (-1 all): the one open in the browser
  int dice(bool onlySel);                         // pads changed
  void diceBack();
  void diceButtons(int x, int xBack, int xSim);
  void diceTypeMenu(int pad, int x, int y);
  // 10.59 Generate (the mock-up B): a panel under the pattern toolbar's Generate... button - genre, Original /
  //   Varied / Mixed, what a click changes (patterns, sounds, swing), where the sounds come from; each track's Ptn / Snd
  //   locks (the track's own lock and its pad's lock) keep what they lock
  bool genOpen = false;
  Rect genBtn;                 // the button, in window coordinates (the panel hangs from it)
  Rect genGear;                // the pattern toolbar's gear (when the button is in its menu)
  bool genPress = false;       // a mouse press started on the panel (it keeps the mouse till it's let go)
  u32 genRng = 0;
  int genRecent[8] = {-1, -1, -1, -1, -1, -1, -1, -1}, genRecentPos = 0;   // the last patterns used (not again so soon)
  Rect genRect() const;
  void generateButton(int x, int y, int w, int h);
  void drawGenerate();
  int generate();              // tracks changed
  int genPickSound(int pad, int role, int genre, u32 srcHash, int root, Vec<u32>& taken, Vec<Str>& folders, Vec<int>& folderN);
  void genRow(int pad);         // 10.60: a track row's dice
  u8 genRowRole[8][64] = {};   // the kind of sound each track's generated pattern was made for (per engine)
  int genRowFlashPad = -1;
  DieRoll dieRow[64], dieBar{-1, 5, 5};   // 10.64: the 3D dice - the face showing and the last roll
  double genRowFlashT = 0;
  void buildVis(bool libView);       // the index changed: rebuild the open Library list, keeping the selection
  void folderMenu(const char* path, int x, int y);   // right-click on a folder: Add to Library ...
  Str menuFolder;          // the folder that menu is about
  int libMenuRoot = -1;    // the pack the Library right-click menu is about (-1 all)
  Str previewPath;
  Str pendingOpen;
  bool pendingNoHistory = false;
  Str previewInfo;
  // drag and drop inside the editor
  enum { DRAG_NONE, DRAG_FILE, DRAG_PAD, DRAG_START, DRAG_END, DRAG_LOOPS, DRAG_LOOPE };
  int drag = DRAG_NONE;
  bool dragging() const { return ui.active || stepDraw || drag != DRAG_NONE || songDrag != SD_NONE; }   // 10.0: something follows the held mouse (10.80: the song page's drags too - parts, the box, the loop and marker drew only on the display's next tick)
  Str dragPath;
  int dragPad = -1;
  int pressX = 0, pressY = 0;
  bool dragMoved = false;
  // 9.25 pads: the clipboard (a pad part, and its pattern tracks), the pad menu, locks
  Str padClipText;
  bool haveRowClip = false;
  struct RowClip { u8 vel[Pattern::kMaxSteps]; signed char g[LANE_COUNT][Pattern::kMaxSteps]; signed char var[LANE_COUNT]; u16 dur[Pattern::kMaxSteps]; u8 tl; } rowClip[24];
  int padAct[170] = {};
  bool padLocked(int pad, bool say);
  void padCopy(int pad, bool withPattern);
  void padPaste(int pad, bool withPattern);
  void padClear(int pad);
  void padClone(int pad, int how);
  bool saveLayerSample(int pad, int l);
  void padMenu(int pad, int x, int y);
  void padMenuResult();
  void padAction(int pad, int act);   // 9.74
  void layerClear(int pad, int l);
  bool loadBlocked(int pad, int layer);
  bool (*revealFile)(void* platform, const char* path) = nullptr;   // 9.25: show a file in the system's file window
  // pad clipboard
  bool haveClip = false;
  PadParams clip[8];
  Str clipPath[8];
  WaveCache wave;
  // pattern editing
  // (9.88: hits drawn / erased with the mouse show and go at once, as designed - 9.82's grow / shrink is gone)
  int stepDraw = 0;        // 0 none, 1 drawing (left), 2 erasing (right), 3 dragging in a lane, 10 resetting in a lane (right); 4-9 grid modes
  int drawRow = -1, drawLast = -1, velLastX = -1;
  int eraseX = 0, eraseY = 0;   // 9.89: where the erasing mouse was last frame (the cells under its path go, as designed)
  int rowScroll = 99999;   // grid scroll in pixels (clamped; large = bottom, pad 1)
  int laneDrawPad = -1, laneDrawType = 0;   // lane being dragged
  int revealPad = -1;      // scroll this pad's row (and lane) into view
  int selLayer[64] = {0};  // layer being edited, per pad
  u8 layerMask[64] = {};
  unsigned long long padMask = 0;   // 9.25: the selected Pad Mixer channels
  int gSeenCur = -1;
  unsigned gMask = 1;               // 9.29: the selected Global Mixer channels (0-7 engines, 8-11 auxes, 12 master)
  struct GSnap {                    // a Global Mixer channel's mix values (to copy an edit to the selection)
    float level, pan, pitch, send[4];
    int mute, solo, out, pre;
    void take(const GlobalChan& g) { level = g.level; pan = g.pan; pitch = g.pitch; for (int k = 0; k < 4; k++) send[k] = g.send[k]; mute = g.mute; solo = g.solo; out = g.out; pre = g.pre; }
  };
  void globalPropagate(const GSnap* snap);
  bool engMuteAny(int e) const;
  bool engSoloAny(int e) const;
  float engLvl[8] = {};             // 9.29: the Engine Select buttons as level meters (0..1, falling)
  int mixSeenPad = -1;
  bool pageFull = false, pageExtOn = false;
  int pageExtDelta = 0;
  int waveGrow = 0;                   // 9.35: the waveform made taller by dragging the divider up (px)
  bool editorFull = false;            // 9.50 (as designed): the divider pulled up past the page's smallest size: the editor fills it all
  int waveGrowMax() const;   // 9.25: the page stretched over the Pad Editor (the divider)
  void pageExtend(bool on);
  int fxBot = 0;                              // 9.25: the effects view's bottom when it sits above the mixer (0 = the page's)
  void mixerPropagate(int page, PadParams (*snap)[8]);   // 9.25: the selected layers per pad (SHIFT / CTRL-click; the edited one is always in it)
  PadParams layerClipP;    // 9.25: the layer clipboard
  Str layerClipPath;
  char layerClipName[32] = {0};
  bool haveLayerClip = false;
  int layerMenuPad = 0;
  void layerMenu(int pad, int l, int x, int y);
  void layerMenuResult();
  int curLayer() const { return selLayer[p->selPad & 63]; }
  int layerAt(int x, int y);   // layer row of the pad editor under the mouse, -1 if none
  bool havePatClip = false;
  Pattern patClip;
  // step selection and moving (Shift-click / box; drag moves, Alt-drag copies)
  u8 stepSel[64][Pattern::kMaxSteps] = {};
  u8 moveSel[64][Pattern::kMaxSteps] = {};
  Pattern moveSnap;
  int moveRow0 = 0, moveStep0 = 0, moveDRow = 0;
  bool boxAdd = false;      // 9.24: CTRL + SHIFT box adds to the selection
  // 9.24: the paint stroke (then up / down for velocity, ALT fades, right-clicks cycle the Insert patterns),
  // long events, the step clipboard, the event and graph menus
  int addButton = 0, delButton = 1;
  int paintFrom = 0, paintTo = 0, paintCycle = 0, paintBase = 127;
  int paintStart = 0;   // 11.25: the step a stroke began on (its velocity becomes the last one set)
  bool paintMoved = false;   // 9.88: the stroke has gone up / down
  // 9.89 (measured): a stroke starts on an empty step or an event alike; its Drag Edits graph values as the
  // press found them (the steps keep theirs when their events are erased) and how far up / down it has gone (in the
  // graph's units, SHIFT ten times finer)
  int paintG0[Pattern::kMaxSteps] = {};
  float paintDelta = 0;
  u8 paintOrig[Pattern::kMaxSteps] = {}, paintNew[Pattern::kMaxSteps] = {};
  int selAxis = 0;          // dragging the selection: 0 not yet, 1 its values, 2 a move
  int longRow = 0, longStep = 0;
  int tlStart = 0; double tlPress = 0;   // 9.77: a track length drag: the length and the step under the mouse at the press
  double gridWheelT = -1;               // 9.77: when the wheel last scrolled the grid (a scroll carries on over a knob)
  int menuPad = 0, menuStep = 0, menuLane = 0;
  bool haveStepClip = false;
  Pattern stepClip;
  u8 stepClipMask[64][Pattern::kMaxSteps] = {};
  int stepClipRow = 0, stepClipStep = 0;
  bool haveGraphClip = false;
  int graphClip[Pattern::kMaxSteps] = {};
  u8 graphClipMask[Pattern::kMaxSteps] = {};
  int graphClipType = 0;
  float vZoom = 1;          // 9.24: the grid's vertical zoom
  int colXf(double s, int L) const;
  double stepAtXf(int x, int L) const;
  void duplicateSteps(Pattern& P, int cur);
  void eventMenu(int pad, int step, int x, int y, bool fromName = false);
  void eventMenuResult();
  void graphMenu(int pad, int type, int step, int x, int y);
  void graphMenuResult();
  float dragVal0 = 0;        // value of the Drag Edits graph when a hit drag started (9.81: and as it is dragged)
  float selAcc = 0;          // 9.81: how far the selection's values have been dragged (step by step: SHIFT mid-drag no jump)
  int sdLastY = 0;           // 9.81: the mouse's y at the last step of those drags
  int lastSelPattern = -1;
  int keyHeld = -1;          // pattern key held down with the mouse (gated patterns)
  int keyDragPat = -1, keyDragX = 0, keyDragY = 0;   // 9.21: a pattern key pressed: dragged out it becomes a .mid file
  Str dragOutPath;           // the file the editor should drag out to the host / desktop now (it clears it)
  int laneMem[64] = {0};     // graph type last shown under each track
  float laneOpen[64] = {0};  // 9.18: how far each track's graph is open (10.0: 0 or 1 - it opens at once)
  bool laneInit = false;
  int laneH(int pad) const;
  void laneAnimate();
  int laneAltValue = 0;
  int laneY0 = 0, laneStep0 = -1, laneV0 = 0;   // 9.24: SHIFT fine graph drawing
  // graph header Offset / Comp / Rand: values while a knob is held (they spring back)
  u32 ghDragId = 0;
  float ghDragVal = 0, ghMean = 0;
  u32 ghRetId = 0;        // 9.82: an Offset / Comp / Rand knob let go, springing back to 0 (from ghRetVal, since ghRetT0)
  float ghRetVal = 0;
  double ghRetT0 = 0;
  int ghSnap[Pattern::kMaxSteps];
  float ghRand[Pattern::kMaxSteps];       // Rand: 0..1 per step, drawn again whenever the knob's value changes (9.90)
  int ghRandPct = 0;
  u32 ghSeed = 0;
  float meter[2] = {0, 0};
  // pad editor
  bool padOptions = false;            // "Pad options..." panel shown instead of the waveform and sections
  bool faderThin = false;  // classic aux / master faders
  int mixShift = 0;        // classic: strips are 10 px shorter when the page scrolls sideways
  bool tallMix = false;    // 9.50 (as designed): the page over the editor: tall strips (meter on top with a dB scale, the fader under it)
  int stripB = 437;        // 9.50: the strips' bottom (the page's coordinates under the effects)
  bool compactMix = false; // 9.80 (as designed): a short page: the compact strips (fader left, M S and knobs right)
  bool secLoaded = true;   // the selected layer has a sound (classic hides slider handles otherwise)
  Scene sceneClip;            // scene Cut / Copy
  bool haveSceneClip = false;
  int sceneRowSel = -1;       // the row picked in the scene's engine table
  int sceneRow0 = -1;         // 9.85: the Scenes page's bottom row of tiles (rows of 4: a bank is 4 rows)
  int sceneSelSeen = -1, sceneSerialSeen = -1;   // 9.85: the selection the view last followed
  bool sceneArrowLit[2] = {false, false};        // 9.85 (as designed): the arrows light / go out each time they play
  bool padErase = false;   // the classic "Pads Erase Mode": clicking a pad clears it
  bool applyAllPads = false, applyAllLayers = false;   // header "Pad" / "Layer": edits go to every pad / layer
  bool showAmpEnv = true, showFreeEnv = true;          // waveform A / F
  enum { EN_ATTACK, EN_ACURVE, EN_DECAY, EN_DCURVE, EN_SUSTAIN, EN_HOLD, EN_RELEASE, EN_RCURVE };
  int envHover = -1, envDrag = -1;                       // waveform envelope node: lane * 16 + EN_*
  static constexpr u32 idEnvDrag = 0x456E7644u;
  double viewA = 0, viewB = 1;        // waveform view (0..1 of the file)
  int autoZoom = 0, waveSerial = -1;
  bool rulerBeats = false;   // 9.25: the waveform ruler in bars and beats
  bool zoomNow = false;
  double envExt = 1, viewMaxPrev = 1;   // 9.68: the whole view reaches the end of a long envelope (as designed)
  double zoomWinS = -1, zoomWinE = -1;   // 9.68 (as designed): Snap To Start / End Marker - the window shown, in seconds
  // 9.69: what a waveform drag moves follows the mouse's movement from where it was grabbed (no jump on the press), at a
  // tenth of the speed while Shift is held
  float wvDragX = 0, wvDragY = 0, envHoverX = 0, envHoverY = 0;
  int wvLastMx = 0, wvLastMy = 0;
  void wvDragBegin(float x, float y) { wvDragX = x; wvDragY = y; wvLastMx = in.mx; wvLastMy = in.my; }
  void wvDragStep() {
    float k = in.shift ? 0.1f : 1.f;
    wvDragX += (in.mx - wvLastMx) * k; wvDragY += (in.my - wvLastMy) * k;
    wvLastMx = in.mx; wvLastMy = in.my;
  }
  double zoomFromA = 0, zoomFromB = 1, zoomToA = 0, zoomToB = 1, zoomT0 = -1;   // 9.68: the view eases to a new zoom
  void zoomTo(double a, double b, bool ease = true);
  float padOptAnim = 0;   // 9.68: Pad options slides in / out (0 = editor .. 1 = options)
  double padOptT = -1;
  bool padOptLit = false;
  struct WavePk { int serial = -1, nch = 0, frames = 0; static const int kBlk = 64; float* mn[2] = {nullptr, nullptr}; float* mx[2] = {nullptr, nullptr}; int nb = 0; } wpk;
  int secScroll = 0;      // the pad editor's sections scrolled (a wide browser column)   // apply the auto zoom mode (picked, a marker let go, a new sound)
  int velDragLayer = -1, velDragKind = 0;
  double lastDraw = 0;
  bool firstFrame = true;
  int rightTab = 0;                   // 0 pattern, 1 layer mixer, 2 pad mixer, 3 global mixer
  int mixView[4] = {0, 0, 0, 0};      // per page: 0 Mix, 1 Sends, 2 Effects
  int mixScroll[4] = {0, 0, 0, 0};    // horizontal scroll (pixels)
  int fxScroll[4] = {0, 0, 0, 0};     // 11.16: the effects slots' own horizontal scroll (pixels)
  int gfxChan = 0;
  int mapSel = -1;          // MAPPING: the selected row
  int mapScroll = 0;        // 9.27: the first row shown
  Str savedPath[1], savedEngine[8], savedKit[8];   // 9.27: File > Save writes over these (the last opened / saved)
  int pathSerial = -1;   // 10.17: the load savedPath[0] belongs to (any other preset / project load forgets it)
  int learnHostFree = 0;    // 9.27: the Learn menu's first free host parameter
  static const int kLearnMenuN = 1 + 16 * 130 + 4 + 1 + 128 + 4 + 2;   // 9.79: the Learn menu's items
  bool padsAll = false;     // pad bank "All": the 64 pads as an 8 x 8 grid
  // stage 5: engines, scenes, song
  Engine* clipEng = nullptr;          // engine cut / copy
  Sequencer* clipSeq = nullptr;
  bool haveEngClip = false;
  int renameTarget = -1;              // 100 + engine, 200 + pattern, 300 + scene: a text field is open
  Str renameBuf;
  Rect renameField;                    // 9.35: a field that edits in place (the scene name): where it is
  u32 renameInlineFrame = 0;
  Rect nameFieldRect;                  // 10.14: the sidebar's in-place name field (a new shortlist / saved search)
  u32 nameFieldFrame = 0;
  bool renameSelAll = false;
  int renameSelFor = -1;               // (the field the selection belongs to)
  bool nameStart = false;              // 10.14: a sidebar name has just been asked for (open / scroll to it once)           // 10.14: the name is selected - the first key typed replaces it (as designed)
  // the info box (classic: PRESET / KIT): 9.27 kept by the plug-in (saved with the project), a kit name per engine
  char (&presetLabel)[64] = p->presetLabel;
  float engFlash[8] = {};                         // engine selector press animation (1 = just pressed)
  int tipMx = -1, tipMy = -1;                     // tooltips: where the mouse rests, since when
  double tipRest = 0;
  bool tipHadHint = false, tipShown = false;
  // 9.33: smoother tooltips - a tip belongs to its control (or its text): it waits a moment, then stays put while the mouse
  // moves over the same control; the next control's tip comes quickly while one was just showing
  Str tipKey;                                    // the control the tip is for
  double tipCandT = 0, tipHideT = -10, tipDueAt = 0;
  bool tipOn = false;
  bool tipHeld = false;               // 10.0 (as designed): a click on the control keeps its tip showing, still
  int popSig = 0;                     // 9.81: which pop-ups were open last frame (one shutting: draw the next frame soon)
  int tipAX = 0, tipAY = 0;                      // where it showed (tips without a control: under the mouse there)
  static constexpr double kTipDelay = 0.15;   // 9.33: a short rest first (then the next control's tip comes at once; 10.0: 25 % quicker)
  void drawRename();
  void drawScenes();
  void sceneFollow();
  void drawSong();
  int songScroll = 0;
  float songZoom = 16;                // pixels per beat
  int songDragX0r = 0;                // 9.52: where a ruler drag began
  double songEdgeAcc = 0, songEdgeT = 0;   // 10.77: a drag past the lanes' edge scrolls the song (the sub-pixel rest, the last frame's time)
  bool songEdgeOn = false;            // 10.77: the drag has gone far enough from where it began to scroll at the edge
  int songReach = 0;                  // 10.77: how far a drag scrolled (the view may stay there after it)
  int hostLoopSeen = 0;               // 10.79: the plug-in's hostLoopSerial last drawn
  int songPat[8] = {0, 0, 0, 0, 0, 0, 0, 0};   // pattern painted per lane
  // 9.23 the Song page
  enum { SD_NONE = -1, SD_MARKER = 100, SD_LOOP, SD_LOOPA, SD_LOOPB, SD_BOX, SD_MOVE, SD_START, SD_END, SD_PHASE, SD_NEW, SD_ERASE };
  int songDrag = SD_NONE;             // what the mouse is dragging
  double songDragBeat0 = 0, songDragStart0 = 0, songDragLen0 = 0, songDragPhase0 = 0;
  int songDragX0 = 0, songDragY0 = 0, songDragPart = -1;
  bool songMoveCopy = false;
  Vec<SongClip> songSeen;             // the parts as last drawn (a change draws again at once)
  int songDragSeen = SD_NONE;
  Vec<SongClip> songMoveSrc;          // the parts being moved / copied
  Vec<SongClip> songClipboard;        // Cut / Copy parts (start relative to the first)
  int songQuantMode = 2;              // Quantize Mode: 0 Maintain start phase, 1 Maintain sync, 2 Auto
  float padModeFlash[64] = {};        // 9.42: the pad modes light only the button played
  bool songEraseHeld = false;
  int songEraseX = 0, songEraseY = 0;   // 9.40: where the eraser was last frame (it rubs out along the way)
  double eraseFrom = -1;
  int trigRead = 0;                   // the plug-in's pattern / scene switch log, read up to here
  Vec<Plugin::Trig> passCur, passLast;   // this and the last playback pass (Retro)
  struct RecPart { bool open = false, wrapWait = false; SongClip c{0, 0, 0, 0}; double grown = 0, waitFrom = 0; } recPart[8];   // (10.19: grown - where it reached; wrapWait - opened at the loop's start, play not round yet)
  void songPlace(const Vec<SongClip>& parts, bool select);
  double songPhaseOf(const SongClip& c);
  void songTriggers();
  void songRetro();
  bool sceneDown = false;            // 9.23: a scene slot is held with the mouse
  int songPick = -1;                  // 9.21: the pattern keys popup: for that clip, -2 the insert pattern, -1 shut
  int songPickX = 0, songPickY = 0;
  unsigned songPickFrame = 0;
  int songSel = -1;                   // Global Mixer channel whose effects are shown (0-7 engines, 8-11 auxes, 12 master)
  // stage 6: TransMod, modulation depths, files
  int leftTab = 0;                    // 0 browser, 1 TransMod
  int modSel = 0;                     // mod strip source (MS_*), 0 = Src
  int tmScroll = 0;
  float tmScope[16][160] = {};
  int tmScopePos[16] = {};
  PadParams* modPP = nullptr;         // layer whose routes the pad editor's knobs edit (while drawing the sections)
  void drawTransMod();
  void drawTmSlot(int k, int y);
  int tmSlotHeight(int type) const;
  int tmSlotH(int k) const;
  bool tmFolded[16] = {};
  float tmOpenAmt[16] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};   // 9.64: 0 folded .. 1 open (animated, as designed)
  double tmAnimT = 0;   // 9.61: TransMod slots folded to their header (double-click)
  void tmPickType(int k, int type);
  const char* srcLabel(int src, bool strip);
  float* routeDepth(PadParams& pp, int src, int dst, bool create);
  // 9.14: any destination (layer setting / mixer channel / effect), live display that eases and fades, source highlighting
  ModT layerT(PadParams& pp, int dst);
  ModT chanT(int kind, int a, int b, int par, float range, int eng = -1);
  float* tDepth(const ModT& t, int src, bool create);
  XRoute* xrList(const ModT& t);   // 10.8: the route list t lives in
  void tSpan(const ModT& t, float* lo, float* hi, int src, bool* hasSrc);
  bool tLive(const ModT& t, float* amt);
  bool tDrag(u32 id, Rect hit, const ModT& t);
  Str tipMuteKey;                    // 9.52: the control whose tip stays hidden after its drag
  bool tipNowLast = false, tipMutePend = false;
  double tipMuteT = 0;
  int tmAsk = -1;
  // 9.53: learned buttons pressed from a controller
  bool btnRemote(u32 id, Rect r, const char* name, bool enabled, int on = -1);
  static const char* btnNameOf(u32 id24, const char* set = nullptr);
  static int engBtnIndex(u32 id24);
  void remoteBtnFrame();
  // 9.79 (as designed): other settings on screen can be learned too - a drop-down, a stepper, a toolbar knob. A
  // controller's value (0..1) waits here until the control is drawn, which sets it as a click would
  bool valRemote(u32 id, Rect r, const char* name, float* v, float lo = 0.f, float hi = 1.f);
  bool valTake(u32 id, float* v);   // (the value a controller sent this control, without registering it for Learn)
  void remoteValFrame();
  struct RemoteVal { u32 id; float v; int age; };
  RemoteVal remoteVal[32]; int nRemoteVal = 0, remoteValSeen = 0;
  const char* ddLearn = nullptr;      // 9.79: the next drop-down can be learned, under this name
  const int* ddLearnInt = nullptr;    // 9.79: ... and it is this layer setting
  u32 remoteBtn[32] = {}; int nRemoteBtn = 0, remoteBtnSeen = 0, remoteBtnFrames = 0;                    // 9.52: the slot whose removal is being asked about
  void drawTmAsk();
  float kDepthV = 0, kDepthMn = 0, kDepthMx = 1, kDepthCurve = 1;   // 9.64: the knob's value / law while tDrag runs
  float kDepthSpan = 0;                   // 9.52: the knob's span while tDrag runs (the depth moves at its rate)
  void tKnobArc(const ModT& t, int cx, int cy, int size, float v, float mn, float mx, float curve);
  void tHint(const char* tip, const ModT& t);
  int srcTargets(int src, char* out, int cap);
  ModT knobT;        // set by the mixer / effect views just before a gknob: the knob's channel destination
  ModT faderT;       // the same for a fader (level)
  int hoverSrc = 0, hoverSrcNext = 0;
  // 9.29: a hovered control lights the sources that have depths on it; its right-click menu removes them all
  unsigned long long hoverDst = 0, hoverDstNext = 0;
  int tmTrigSlot = -1, tmTrigY = 0;
  unsigned tmTrigFrame = 0;   // 9.29: the slot whose Trigger options are open
  Rect tmTrigRect() const;
  void drawTmTrigger();
  ModT ctxT;
  unsigned long long tSources(const ModT& t);
  void tRemoveAll(const ModT& t);
  bool tContext(Rect hit, const ModT& t);   // right-click: "Remove all modulation from this parameter" (true = opened)
  void tContextResult();
  bool splitZone(Rect valueArea, Rect depthArea, bool* inDepth);   // mod mode: which part of a control the mouse is on
  unsigned long long srcUsed = 0;
  double tickPeriod = 0.0156;           // 9.80: how often the window's ticks come (the display's refresh when they follow it)
  double drawCost = 0.005;              // seconds a frame takes to draw (smoothed): paces the frame rate       // bit per source: it has a destination in this engine   // the source under the mouse (strip / TransMod): its destinations light up
  struct LiveFade { u32 id = 0; float amt = 0, a = 0; };
  static const int kLiveFades = 512;
  LiveFade lfade[kLiveFades];
  LiveFade& fadeFor(u32 id);
  bool modDrag(u32 id, Rect hit, PadParams& pp, int dst);
  bool tCanDepth(const ModT& t) const;   // 9.83: whether the picked source can be given a depth on this control
  bool ppLoaded(const PadParams* pp);   // 9.83: the layer these settings are for has a sound
  // 9.83 (as designed): an envelope slider while a source is picked - the slider sets its value, its right-hand
  // side the source's depth
  void modVSlider(u32 id, Rect sr, float* v, float mx, float def, float curve, const char* lab, const char* tip,
                  void (*fmt)(float, char*), PadParams& pp, int dst);
  void modKnobArc(int cx, int cy, int size, PadParams& pp, int dst, float v, float mn, float mx, float curve);
  void modSliderBar(Rect r, PadParams& pp, int dst, float v, float mn, float mx, float curve, bool liveOnly = false);
  // live modulation (moves with the sources, like classic): the pad / layer being drawn, a signature of what was shown
  int modPad = -1, modLayer = 0;
  double liveSig = 0, liveSigPrev = 0;
  bool liveMoving = false;
  bool liveMod(PadParams& pp, int dst, float* amt);
  void liveKnobArc(u32 id, const ModT& t, int cx, int cy, int size, float v, float mn, float mx, float curve);
  void modHint(const char* tip, PadParams& pp, int dst);
  void modHintV(u32 id, const char* tip, PadParams& pp, int dst, float v, float mn, float mx, void (*fmt)(float, char*));
  void saveFile(int kind, const char* name);   // 0 preset, 1 engine, 2 kit, 3 pad, 4 pattern, 5 pattern bank, 6 mappings, 7 MIDI
  bool writeKind(int kind, const char* path);
  bool openHeistFile(const char* path);
  // 10.56 (as designed): while a preset / engine / kit loads, the editor is dimmed with "Loading preset" and a bar
  u32* ovSnap = nullptr;
  const char* ovTitle = nullptr;    // 10.75: the panel's words ("Loading preset" when none)
  double ovLastT = 0;
  float ovFrac = 0;
  double ovT0 = 0;          // 10.58: when the open began - the panel shows only once a load has run this long:
  static constexpr double kOvDelay = 0.35;  // (the design, filmed: kits loaded in 0.2 - 0.33 s showed nothing; a preset's panel
                                            //  was up 0.30 - 0.48 s after its file window closed)
  static void LoadTickCb(void* ctx);
  void loadOverlayBegin();
  void loadOverlayDraw(float frac, bool force);
  void loadOverlayEnd();
  static void LoadProgressCb(void* ctx, float done);
  bool openSynthKit(const char* path);   // 9.34
  bool openMidiFile(const char* path, int rowBase = -1);   // (10.41: rowBase >= 0: dropped on the grid - its lowest note on that pad)
  // File menu (classic): Open Preset / Recent / Engine / Kit / others..., Save Preset / Engine / Kit / others...
  void openFileMenu(int x, int y);
  void openThemeMenu(u32 id, int x, int y);   // 9.27: the Tools menu
  void themeMenuResult(u32 id);
  // 9.18 resizing: the grip at the bottom right asks for a size (the editor resizes its window and tells the host)
  int wantW = 0, wantH = 0;                   // 0 = no change asked
  int maxW = 4000, maxH = 3000;               // the screen (set by the editor)
  bool sizing = false;                        // the grip is being dragged
  void setSize(int w, int h);                 // the editor: the window is this size now
  void drawResizeGrip();
  bool textFocus = false, textFocusLast = false;   // a text field has the keyboard (this frame / the last one)
  bool wantsKeys() const { return textFocusLast || renameTarget >= 0 || ui.menu.open || convertPat >= 0 || panel != PANEL_NONE; }
  bool hostKey(int ch, int vkey, int mods, bool down);   // 9.42: a key the host passed on (effEditKeyDown / Up)
  // 10.37 (measured, at the Windows level): who gets a key. Typing in a box: Heist, every key (the box is
  // a real text box for the host). Otherwise Heist keeps the arrows (Respond to keyboard controls) and Space / Return /
  // Delete (Respond to extended keyboard controls); every other key goes on to the host, after Heist has used it if it has
  // a use for it (Enter in the browser, Return / Space closing Preferences ...) - in menus and panels too
  enum { KEYS_HOST, KEYS_BOTH, KEYS_HEIST };
  bool typingNow() const { return textFocus || textFocusLast || renameTarget >= 0; }   // (between frames textFocus is the last frame's)
  int keyRoute(int key) const;   // key: a KEY_ code, 0 for a character / anything else
  static int KeyOfVst(int ch, int vkey);
  int hostActedKey = 0;   // 10.37: the key hostKey last used (the window may get the same key right after it)
  bool extPlayKey = false;       // Space with extended keyboard controls: the Play button
  double allUpSince = 0;              // 9.42: since when no mouse button is down (a lost release must not leave a drag)
  // 9.27: modal panels (Tools menu): Preferences, Find missing files, Export as audio
  enum { PANEL_NONE, PANEL_PREFS, PANEL_MISSING, PANEL_EXPORT, PANEL_ABOUT };   // (9.87: Help > About)
  int panel = PANEL_NONE;
  // 9.87 (as designed): Preferences: Cancel puts back what the panel had when it opened; UI scaling asks to keep it
  struct PrefsKeep {
    bool rightClickMenu, swapAddDelete, forceFallThrough, autoCC, quantizeLoops, auxPreDefault, resetLayerOnLoad, activeSensing,
        restoreOutputs, hidePtr, keyControls, extKeys, yVelPads, showTips;
    int midiOctave, undoStages, shading, uiPct, theme, modRemove, browserText;
    Str metronome, docsPath;
  } prefsKeep;
  int prefsKeptAt = -1;              // the panelSerial it was taken at
  double prefsOpenT = 0, prefsCloseT = -1;   // 9.88: when the panel began to slide down / back up (-1: not closing)
  // 10.56: the Audio export panel (as designed - the same sheet as the Preferences); Cancel puts these back
  int exKeptAt = -1;
  double exOpenT = 0, exCloseT = -1;
  int exKeep[4] = {};
  float exKeepTail = 0;
  bool exKeepLoop = false, exKeepCrop = true;
  int exKeepShot[4] = {};                   // 10.74: the one-shot settings (Velocity, fx, sends, AutoCrop) and Tail
  float exKeepShotTail = 2;
  double scaleAskT0 = 0;             // 11.11: when the step was chosen - the system box asks once the list has faded
  int scaleAskFrom = -1;             // UI scaling changed from this % - "Do you want to keep this UI scaling ratio?"
  void prefsTake();
  void prefsPutBack();
  void drawAbout();
  void openHelpMenu(u32 id, int x, int y);
  void helpMenuResult(u32 id);
  double aboutT0 = 0;
  int aboutShown = -1;               // the credits' phase last drawn (10.53: AboutPhase)
  // 9.87 (as designed Help > Show MIDI Console): a window over Heist listing the MIDI that comes in
  bool midiCon = false;
  int mcX = -1, mcY = -1, mcRead = 0, mcScroll = 0;
  bool mcNotes = true, mcCCs = true, mcOther = false, mcDrag = false;
  int mcDX = 0, mcDY = 0;
  Vec<u32> mcLog;                    // newest last
  Rect midiConRect() const;
  void drawMidiConsole();
  void midiConsoleRead();
  int panelWas = PANEL_NONE, panelSerial = 0;   // (a panel just opened: its lists are read again)
  void drawPanel();
  void drawPrefs();
  void drawMissing();
  void drawExport();
  bool checkRow(u32 id, int x, int y, int w, const char* label, bool* v, const char* tip);
  bool missSel[8][64][8] = {};
  int missScroll = 0;
  void drawMissingRef();   // 10.16: the classic style's Find missing files
  int countMissing() const;
  void findMissingIn(const char* folder, bool onlySelected, int depth, int* found);
  bool relinkMissing(int e, int pad, int l, const char* path);
  void resetHeist();
  // 9.27: audio export
  Plugin::RenderOut* exPending = nullptr;   // rendered, waiting for the clipping question
  Str exBase;                               // where it goes ("" = the drag area)
  bool exForDrag = false;
  bool exCropOn = false;                    // 10.74: AutoCrop for the export waiting (applied in exportFinish)
  int exPendFiles = 0;                      // 10.74: its Files choice (the names)
  Str exDragPath;                           // the drag-out area shows while this is set
  int exDragX = 0, exDragY = 0;
  int keyMenuX = 0, keyMenuY = 0;   // 10.35: where the pattern key menu was opened (the audio drag box goes under it)
  bool exportAudio(int source, int pattern, const char* basePath, bool forDrag);
  bool exportFinish(bool normalize);
  // 10.74: Source 3, One-shots (pads) - a file per ticked pad. exPick: the ticked pads (a bit per pad, per engine); the grid
  //   shows engine exShotEng; exFromPad: the panel was opened from a pad's menu (only that pad ticked; Source kept after)
  unsigned long long exPick[8] = {};
  int exShotEng = 0, exFromPad = -1;
  bool exFromPadOpen = false;
  Vec<int> exShotClip;                      // e * 64 + pad of the files that clipped, waiting for the question
  Vec<Str> exShotClipPath;
  int exportShots(const char* dir);         // the files written
  void exportShotsFinish(bool normalize);
  void drawExportDrag();
  void toolsMenuResult(u32 id);

  void layoutSplits();
  int padSnapY();   // 9.33: the lowest the pad bank divider goes with the pads still readable (further down: closed)
  void splitters();
  // 9.81: the browser's dividers (the column's edge, the tree's, the pads') snap shut and open like magnets: dragged towards
  // shut, the divider holds at its narrowest (giving a little) until pulled a little further, then jumps shut; pulled from
  // shut it holds (giving a little) until pulled apart, then jumps open. Each jump, a double-click and a let-go held one
  // slide over the one animation's times (Anim::PopIn open, Anim::PopOut shut)
  struct Magnet { float from = 0, hold = 0; double t0 = -1, dur = 0.15; bool held = false; };
  Magnet magUtil, magTree, magPads;
  float magShow(const Magnet& m, float stored);   // where it is shown now
  bool magMoving(const Magnet& m) const;
  void magSlide(Magnet& m, float fromShown, bool opening);
  float magDrag(Magnet& m, float stored, float raw, float closedV, float lo, float hi, int sign, float coord);
  void magLetGo(Magnet& m, float stored);
  int cursor = 0;        // the mouse pointer this frame (CURSOR_*), set by the platform window   // tree width and the browser / pad bank divider, from the settings
  void fileMenuResult();
  void fileOpen(int kind);
  void fileSave(int kind);
  int fileAct[64];
  void drawPadModes(int mode);
  // 9.30: the Sampler (Pad modes > Sampler)
  static const int SMP_H = 84;   // 9.52: as tall as designed
  void samplerFrame();
  void samplerTake(const SamplerRec::Take& t);
  int smpCurEng = 0, smpCurPad = -1, smpCurLayer = 0;   // 9.55: where the last take of a back-to-back run went
  int smpRunPad = -1;   // 10.51: the pad the run started from (a new Arm on it goes on with the run, as designed)
  bool hostEditOpen[kHostParams] = {};   // 9.57: host parameters inside a begin / end edit
  void drawSampler();
  int smpTakeNo = 0;
  int ddFont = FONT_NORMAL;   // the classic drop-downs' text
  u32 btnOnC = 0;             // 9.53: btn's lit colour for the next buttons (0 = the accent)
  bool btnNoLearn = false;    // 9.53: the next buttons don't register as plain learnable buttons
  // 9.31: the control context menu
  u32 tCtlId = 0;          // the control tContext belongs to (its right-click opens the control menu instead)
  bool ctlMod = false;     // ... which then offers Remove all modulation
  u32 ctlTarget = 0;
  bool ctlEditStart = false;
  int ctlEditMiss = 0;
  TextEdit ctlTE;
  void ctlResult();
  void ctlFrame();
  // 9.31: loading a preset over unsaved work asks first
  uint64_t cleanHash = 0;
  int engDropHover = -1, engDropNext = -1;
  // 10.41: a .mid dragged over the pattern grid - a box as tall as the file's notes (their spacing kept) shows where they
  //   land and follows the mouse up and down; let go, and its lowest note goes to the bottom row of the box
  Str midiSpanPath;                  // the file the span below was read from
  int midiSpanLo = 0, midiSpanN = 0; // its lowest note, and how many pads its notes cover (0: not a .mid with notes)
  int midiDropBase = -1;             // this frame: the pad the lowest note would go to (-1: not over the grid)
  float midiBoxT = -1, midiBoxB = -1, midiBoxA = 0;   // the box as drawn (it glides to where it should be, and fades in)
  double midiBoxNow = 0;
  bool midiDragSpan(const char* path);   // reads (once per file) the span of a .mid being dragged
  int midiDropFrame = 0;             // the frame the box was last worked out (a drop uses it only just after)
  double midiLandAt = -10;           // 10.42: when a .mid last landed where its box showed
  int midiDropAt(const char* path) const;
  float padDropGlow[64] = {};        // 10.41: a pad a file will land on glows in and out (it switched on and off)
  double padGlowNow = 0;
  struct HoldState { bool down = false, was = false; double t0 = 0; };
  HoldState eraseHold, rptHold;
  void holdButton(bool hover, bool* on, HoldState* hs);
  bool cleanSet = false, presetNoAsk = false, keepCleanOnce = false;
  double sceneTrigT[kScenes] = {};   // 10.20: when each scene was clicked to play (its play arrow)
  int undoPushes = 0;          // 10.19: undo steps made so far (counted)
  int undoMoves = 0;           // 10.45: Heist's own undo / redo done (counted)
  int dirtySig = 0, dirtySerial = 0;   // 10.45: what the host was last told about (Plugin::dirtyReq)
  bool dirtyInit = false;
  int keepHistoryDrop = -1;    // 10.19: the slicer's Cancel: the history stays, less this many of its newest steps
  Str pendingPreset;
  void markClean();
  void presetAskResult();
  float smpMeter[2] = {0, 0};
  bool smpMoving = false;            // 9.97: the Sampler is recording or its meters move (drawn at the animation rate)
  bool meterMoving = false, meterMovingNext = false;   // 9.97: a meter drawn last frame is still moving (the animation rate)
  void drawMapping();
  void graphRecord(float v);
  // help text for the control under the mouse (this frame); remembers that control's rect (classic puts the tip under it)
  struct HintStr : Str {
    const Ui* u = nullptr;
    Rect at;
    bool has = false;
    bool noFlip = false;   // at the bottom of the window: stay low (clamped) instead of going above the control
    bool above = false;    // 9.70: show it over the control
    bool whole = false;    // 9.74: shown whole (not shortened to its first part)
    int ox = 0, oy = 0;    // the translation of the panel it was set in (9.15, 9.18)
    HintStr& operator=(const char* c) { Str::operator=(c); grab(); return *this; }
    HintStr& operator=(const Str& o) { Str::operator=(o); grab(); return *this; }
    void grab() { whole = false; ox = u ? u->ox : 0; oy = u ? u->oy : 0; if (u && u->lastHitOk) { at = u->lastHit; has = true; } else has = false; }
  };
  HintStr hint;
  char editTip[48] = "";   // the setting the current edit started on (undo history)
  // platform services
  void* platform = nullptr;
  bool (*openFileDialog)(void* platform, Str* out) = nullptr;
  bool (*askYesNo)(void* platform, const char* title, const char* text) = nullptr;   // 10.19: the system's Yes / No box
  bool (*askOkCancel)(void* platform, const char* title, const char* text) = nullptr;   // 10.56: the system's OK / Cancel box (as designed "Confirm")
  void (*presentNow)(void* platform) = nullptr;   // 10.56: put the canvas's changed parts on the screen now (inside a load)
  Str openTitle;   // 10.16: the next openFileDialog's own title ("" = the system's)
  bool (*folderDialog)(void* platform, const char* title, const char* start, Str* out) = nullptr;   // 9.27: pick a folder
  // the system's file picker: save = a Save As box; ext without the dot ("heistpreset"); dir / defName may be ""
  bool (*fileDialog)(void* platform, bool save, const char* what, const char* ext, const char* dir, const char* defName, Str* out) = nullptr;
  bool (*clipGet)(void* platform, Str* out) = nullptr;   // the system clipboard (text); without it Heist keeps its own
  void (*clipSet)(void* platform, const char* text) = nullptr;
  // 9.18: presses Space in the host's window (its play / stop); false if there is no host window to send it to
  bool (*hostSpace)(void* platform) = nullptr;
  bool (*escHeld)(void* platform) = nullptr;   // 10.75: Esc is down (a long export can be stopped)
  void (*dropKeys)(void* platform) = nullptr;  // 10.75: after an export stopped with Esc: the keys pressed meanwhile go nowhere
  float shotFrac = 0, shotStep = 0, shotPart = 0;   // 10.75: the one-shot export's progress: done, one file's share, into this one
  int countBarShown = 0;         // 9.97: the pre-roll bar the status line shows
  const char* paramTip[256] = {};
  void knobName(int target, char* name);
  int learnWas = -1;
  // 9.27: Learn mode: every mappable control is outlined in yellow and shows its binding; a click learns it,
  // a right-click offers Bind to MIDI / Bind to Host / Clear current binding
  struct LearnSpot { Rect r, clip; int target; char name[40]; };
  Vec<LearnSpot> learnSpots;
  bool learnBlock = false;           // 10.19: nothing drawn now can be learned (TransMod, an empty layer's strip)
  bool knobNoLearn = false;          // 10.19: knobs drawn now can't be learned (the effects' chain and slot controls, TransMod)
  bool learnSkip = false;            // gknob registered the knob already (knob leaves it)
  bool learnSpot(Rect r, int target, const char* name, float lo = 0, float hi = 1, float curve = 1, int law = 0);
  void drawLearnSpots();
  int learnFrame = -1;      // 9.79: the control last picked in Learn mode (framed, as designed)
  struct LearnPick { int target = -1; float lo = 0, hi = 1, curve = 1; int law = 0; char name[40] = {0}; char path[72] = {0}; int type = -1; } learnPick;
  // 9.79 (as designed): the next learnable control's name in the mapping table, its path ("E": the selected engine, "T"
  // Transport, "B" Browser, "S" Scenes, "P" Panels, "G" Global, or the text itself) and the type a new mapping of it starts as
  const char* raName = nullptr; const char* raPath = nullptr; int raType = -1;
  void refLearn(const char* name, const char* path = nullptr, int type = -1) { raName = name; raPath = path; raType = type; }
  void raClear() { raName = raPath = nullptr; raType = -1; }
  // 9.79 (as designed): the next button is a layer setting (Vintage, Reverse, Filter Active ...): it learns as that
  // setting ("Engine 1 | Pad 1 | Layer 1", 0 - 1) instead of as a plain button
  bool btnSkipOnce = false;
  void learnIntBtn(Rect r, const int* field, const char* name) {
    if (p->learnOn) learnSpot(r, p->intParamTarget(p->cur, field), name);
    btnSkipOnce = true;
  }
  void setLearnInfo(const LearnPick& lp);
  void learnMenuResult();
  void mapRowMenuResult();
  void hostAutomateSync();
  void tmRemoveDepths(int slot);
  void tmRemoveResult();           // GUI changes of host-bound controls go to the host's automation
  void mapUnits(const Plugin::MidiMap& m, float n, char* out);   // a Min / Max in the control's own units
  bool mapFromUnits(const Plugin::MidiMap& m, const char* text, float* n);
  bool sndMenuLib = false;
  int favIndex(const char* path) const;
  void toggleFavSound(int entry);   // 9.18: the knob names of mappable pad settings (MAPPING page)
  // a one-line text field: click places the caret, drag / Shift selects, double-click picks a word, Ctrl+A all,
  // Ctrl+C / X / V, Home / End, Backspace / Delete remove the selection. Returns TEXT_* for this frame.
  int textField(u32 id, TextEdit& te, Rect r, int font, u32 textC, int maxLen = 200);
  int textFieldDraw(u32 id, TextEdit& te, Rect r, int font, u32 textC, int maxLen);
  void typingStarts() { textFocus = true; firstFrame = true; }   // 10.37: a field opened for typing (keys are its at once)
  void searchField(Rect r, u32 iconC);

  explicit App(Plugin* plug);
  bool frame();            // returns true when something was drawn; then cv.takeDirty says where
  void openFolder(const char* path, const char* selectName = nullptr, bool history = true);

 private:
  // frame parts
  // undo / redo (the classic transport): the current pattern and the pad settings of an engine, taken when an edit ends
  static const int kUndoDepth = 128;   // (room; Preferences > Number of undo stages sets how many are kept)
  // (9.9: also the pads' sounds, the engine's swing / pattern power and TransMod slots, the scenes and the song)
  struct UndoState {
    int eng = -1, pat = -1;
    Pattern* P = nullptr;
    PadParams* pp = nullptr;
    Sample** smp = nullptr;          // each pad layer's sound (a reference is held while the state is kept)
    Str* miss = nullptr;
    ModSlot* slots = nullptr;
    Scene* scenes = nullptr;
    Vec<SongClip>* clips = nullptr;
    Pattern* all = nullptr;          // 9.27: every pattern of the engine (kept for loads: engine / kit / pattern bank ...)
    bool power = true, swingOn = false;
    float swingDepth = 0;
    char what[64] = "";
    // 10.16: what pad / engine loads now change too - the engine's routes, Global Mixer channel, name and kit name, and
    //   the missing layers' markers
    XRoute xr[kXRoutes];
    float chLevel = 0, chPan = 0, chPitch = 0, chSend[4] = {0, 0, 0, 0};
    int chMute = 0, chSolo = 0;
    char engName[32] = "", kitLabel[64] = "";
    float (*missMk)[4] = nullptr;    // [pad * 8 + layer][4]
    char (*padName)[32] = nullptr;   // 10.17: [64] pad names and [64 * 8] layer names (a load's step brings them back)
    char (*layName)[32] = nullptr;
    bool load = false;               // a load's step: the routes, channel and names come back too (an edit's don't touch them)
  };
  UndoState undoS[kUndoDepth], redoS[kUndoDepth], undoBase;
  int nUndo = 0, nRedo = 0;
  int undoSerial = -1;   // the plug-in's stateSerial the history belongs to
  int undoLoadSerial = -1;   // 9.27: the plug-in's loadSerial (an engine / kit / pad / pattern load: an undo step)
  Str loadWhat;              // its name in the history
  void undoTake(UndoState& u);
  void undoTakeLoose(UndoState& u);   // 10.17: what edits don't make an undo step of (routes, channel, names, missing markers)
  void forgetMissing(int e, const Str& path);   // 10.17: a removed missing file leaves the history
  void slicerPreviewOff();   // 10.17: the slicer's sample stops previewing on every engine
  void undoFree(UndoState& u);
  void undoApply(const UndoState& u);
  const char* undoWhat(const UndoState& u);
  void undoCheck();                      // after an edit gesture: push the old state if anything changed
  void undoTrim(UndoState* a, int& n, int keep);
  int undoLimit() const { return Clamp(settings.undoStages, 8, kUndoDepth); }
  bool canUndo() const { return nUndo > 0; }
  bool canRedo() const { return nRedo > 0; }
  void undo();
  void redo();
  int historyItems(bool redoList, char (*lines)[64], int max);
  void drawTop();
  void drawBrowserMain();
  void drawWaveMain();
  void drawPadEditorLeftMain();
  void drawTopLeftMain();
  // 9.36: the classic skins' mark is a small globe with HEIST round its middle: drag it to spin it (it keeps turning
  // and slows down), double-click to set it straight
  void globeMark();
  float globeRot[9] = {};             // its rotation (rows)
  float globeSpin[3] = {};            // spin axis * radians a second
  float globeX = 0, globeY = 0;       // the mouse at the last frame of a drag
  double globeT = 0, globeMoveT = 0;  // that frame's time; the last time the mouse moved
  void drawTransportMain();
  void drawLeftTabs();
  void drawBrowser();
  void drawPadBank();
  void drawPadBankIn();
  void drawRightTabs();
  void drawUtilSplitter();   // 9.15: the bar between the browser column and the main panel (drag: 250 - 600 px, or closed)
  struct Shift {             // draw (and hit-test) something moved right by dx, for the scope of this object
    App& a; int dx;
    Shift(App& a_, int d) : a(a_), dx(d) { a.cv.tx += dx; a.in.mx -= dx; a.ui.ox += dx; }
    ~Shift() { a.cv.tx -= dx; a.in.mx += dx; a.ui.ox -= dx; }
  };
  struct ShiftY {            // 9.18: the same, moved down by dy (the pad editor below a taller pattern area)
    App& a; int dy;
    ShiftY(App& a_, int d) : a(a_), dy(d) { a.cv.ty += dy; a.in.my -= dy; a.ui.oy += dy; }
    ~ShiftY() { a.cv.ty -= dy; a.in.my += dy; a.ui.oy -= dy; }
  };
  void drawPatternToolbar();
  void drawPatKeys(int x0, int y0);
  void drawGrid();
  void drawFooter();
  void drawPadEditor();
  void drawWave(Rect r);
  void drawSections();
  void drawPadOptions();
  int waveX(Rect wv, double f) const;
  bool gknob(const char* id, int cx, int cy, int size, const char* label, const char* tip, float* v, float mn, float mx, float def,
             bool bipolar, void (*fmt)(float, char*), float curve = 1.f, bool enabled = true, const char* why = nullptr);
  void drawModStrip();
  void drawDragGhost();
  // helpers
  bool btn(u32 id, Rect r, const char* label, bool on = false, bool enabled = true, const char* why = nullptr, int font = FONT_SMALL);
  bool iconBtn(u32 id, Rect r, int icon, bool on = false, bool enabled = true, const char* why = nullptr);
  int dropdown(u32 id, Rect r, const char* label, const char* const* items, int n, bool enabled = true, const char* why = nullptr);
  void caption(int x0, int x1, int y, const char* t);
  void section(int x0, int x1, const char* title, bool enabled = true);
  bool knob(u32 id, int cx, int cy, int size, const char* label, float* v, float mn, float mx, float def, bool bipolar,
            void (*fmt)(float, char*), float curve = 1.f, bool enabled = true, const char* why = nullptr);
  bool vslider(u32 id, Rect r, float* v, float mn, float mx, float def, float curve, const char* label, void (*fmt)(float, char*),
               bool enabled = true);
  void dimmed(Rect r, const char* why);   // greys out an area for a feature that isn't built yet
  void swapPadRows(int a, int b);
  void browserKeys();
  void selectEntry(int i, bool preview, bool user = false);
  void loadToPad(int pad, const char* path, int layer = 0);
  void swapPads(int a, int b);
  // mixers (stage 4)
  struct Strip {
    int kind = 0, a = 0, b = 0;   // MIXK_*, index (pad / engine / aux), layer
  };
  void stripMSLearn(const Strip& st, Rect m, Rect s, const int* mute = nullptr, const int* solo = nullptr);   // 9.53
  void drawMixer();
  void drawStrip(int x, const Strip& st, int view);
  ModT stripT(const Strip& st, int par, float range);   // a channel setting as a modulation destination (aux / master: none)
  void drawFxView(const Strip& st);
  bool fader(u32 id, Rect track, float* db, float k, float minDb, bool enabled, const char* why);
  void faderMod(u32 id, const ModT& ft, Rect tr, float db, float k, float minDb, int hy, bool modMode);
  void chanMeter(Rect r, ChanRun& run);
  const char* srcTipName(int src);   // "Velocity", "Slot1", "Macro1" ... (the classic tooltips)
  bool stripEnabled(const Strip& st, const char** why);
  void stripName(const Strip& st, char* out);
  FxChain* stripFx(const Strip& st);
  ChanRun* stripRun(const Strip& st);
  void fxMenu(u32 id, int x, int y, const FxSlot* sl);   // sl null / empty: the "+" menu
  int fxMenuPick(u32 id);
  // 9.29: presets, Save as default, the clipboard, reordering
  struct FxPresetRef { Str name; int factory = -1; Str path; Str cat; };   // (9.75: cat - its folder)
  Vec<int> fxMenuAct;
  Vec<FxPresetRef> fxMenuPresets, fxChainPresets;
  Str fxClip;
  FxSlot* fxPendSlot = nullptr;
  FxChain* fxPendChain = nullptr;
  int fxCtxSlot = -1;
  int fxDragSlot = -1, fxDragX0 = 0, fxDragMenuX = 0;
  int fxReveal = -1;                    // 9.50: a slot just given an effect: scrolled into view next frame
  const void* fxRevealChain = nullptr;
  bool fxDragging = false;
  FxChain* fxDragChain = nullptr;
  void fxPresets(int type, Vec<FxPresetRef>& out);   // type 0: chain presets
  bool fxApplyPreset(FxSlot& sl, const FxPresetRef& r);
  void fxStepPreset(FxSlot& sl, int dir, const Strip& st);
  void fxApplyChainPreset(FxChain& ch, const Strip& st, const FxPresetRef& r);
  void fxStepChain(FxChain& ch, const Strip& st, int dir);
  void fxSaveNamed(int what, const char* name);
  void fxSaveDefault(FxSlot& sl);
  void fxSwapSlots(FxChain& ch, const Strip& st, int a, int b);
  // slicer
  SlicerState sl;
  double numDrag0 = 0;
  u32 numEditId = 0;   // 9.30: the number box being typed into
  TextEdit numEdit;
  bool numMoved = false;
  void openSlicer(const char* path);
  void closeSlicer(bool done);
  void slicerTempo();
  void slicerDetect();
  void slicerSlice(int k, int* a, int* b) const;
  int slicerType(int k);
  void slicerSame();
  float slicerLevel(int a, int b);
  Str slicerFullNote();
  int slicerPlan(int* pad, int* layer, bool* audio, int* layersOn);
  void slicerExtract(bool audio, bool pattern);
  void drawSlicer();
  bool numBox(u32 id, Rect r, double* v, double step, double mn, double mx, const char* fmt, int font = FONT_SMALL);
  int padAt(int x, int y);
  Rect padRect(int slot);
  // 9.70 (as designed): All shows the 64 pads 8 x 8 in every mode but Engine M+S (the Sampler: under its panel)
  bool all8() const { return padsAll && p->padMode != 3; }
  void padGearMenu(int x, int y);
  void padGearResult();
  int gridRows() const;
  int laneCount(int pad) const;
  int rowPad(int r) const;   // 9.24: the pad of a grid row (row 0 at the top)
  int padRow(int pad) const; // and back (-1 when the pad isn't in the grid)
  int gridBottom() const;
  int rowTop(int r) const;
  void drawLane(Rect lane, int pad, int type, int L, bool nowCol, int playStep, bool showLabel);
  int rowH() const;
  int gridFullW(int L) const;   // 10.15
  int colX(int s, int L) const;
  int stepAtX(int x, int L) const;
  float hZoom = 1;          // grid zoom (1 = the pattern fills the width)
  int hScroll = 0;
  int lastVel = 127;   // 11.25: new events take the velocity last set (by the velocity lane or a Drag Edits velocity drag), as designed
  bool tipNow = false;      // show the tooltip at once (values while dragging)
  bool ghKnobHot = false;   // 9.77: the mouse was over a graph lane's knob (the wheel turns it rather than scrolling the grid)
  bool tipSoon = false;     // 9.77: show this frame's tooltip at once (a knob turned with the wheel)
  void knobValueTip(u32 id, Rect at, const char* text, bool wheelTip = true);   // 9.77: a knob's value under it, and all the time while it turns
  void mouseTip() { hint.at = Rect(in.mx, in.my, 1, 21); hint.has = true; hint.ox = ui.ox; hint.oy = ui.oy; }   // 9.77: the tip just under the mouse (a drag's)
  void drawGraphHeader(Rect r, int pad, int* type, int slot);
  int selCount() const;
  void clearSel();
  void moveSelection(Pattern& P, int dRow, int dStep, bool copy);
  void nudge(int dir, int onlyRow);
};
