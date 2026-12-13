// Software-rendered GUI: canvas with anti-aliased shapes and text, input state, immediate-mode widgets.
#pragma once
#include "base.h"
#include "fontdata.h"
static inline const FontInfo& Fnt(int f) { return kFonts[f]; }
// 10.62 (Windows, editor_win.cpp): the faces drawn with the system's Tahoma (Direct2D / DirectWrite, grey edges), for one
// UI size: px sizes, bold or not, the bundled ascent (glyphs are placed on its baseline) for each face; nGlyphs code points.
// Fills out[nFaces][nGlyphs] and a glyph sheet (8-bit coverage, width *sheetW); false: keep the bundled faces.
struct SysGlyph { short x, y, w, h, ox, oy; float adv = 0; };   // (11.12: adv > 0 - the hinted face's own advance, px)
bool DrawSysFaces(const float* px, const bool* bold, const int* asc, int nFaces, int nGlyphs, const unsigned* cps,
                  SysGlyph* out, u8** sheet, int* sheetW);

// the classic other UI styles: everything is drawn in Equivalent Dark's colours, then each colour is swapped for the one
// the style shows in the same place (tables measured from the demo). Mixed colours (hover, disabled) are mixed from the
// swapped ends, so they follow the style too.
struct StyleMapEntry { unsigned from, to; };
extern int gStyleOn;
struct StyleCache { u32 in, out; };
extern StyleCache gStyleLast;
extern StyleCache gStyleCache[1024];   // 9.37: a small hash cache instead of the last colour only
u32 StyleMapSlow(u32 rgb);
static inline u32 StyleMap(u32 c) {
  if (!gStyleOn) return c;
  u32 rgb = c & 0xFFFFFF;
  StyleCache& e = gStyleCache[(rgb * 2654435761u) >> 22];
  if (e.in != rgb) { e.out = StyleMapSlow(rgb); e.in = rgb; }
  return (c & 0xFF000000u) | e.out;
}
// a colour that looks the same in Equivalent Dark but can take its own colour in the other styles (k = 1, 2, 3)
#define StyleTag(c, k) (Col.hstyle ? ((c) ^ (u32)(k)) : (c))
bool StyleIsSwap(u32 c);
u32 StyleFixed(u32 darkC, u32 styled);
bool StyleLight();   // 9.91: the light HEIST skin's colour swaps are on (not a soft skin's own small table)
// 9.91: a skin colour that is its own measured colour in the light skin only (in a soft skin with a swap table of its own,
// StyleFixed gave it the light skin's colour - parts of Coral Night / Rhythm Machine / Blue Matrix turned light)
static inline u32 StyleLightFixed(u32 darkC, u32 styled) { return StyleLight() ? StyleFixed(darkC, styled) : darkC; }
// 9.83: a mix for a fade between two colours: in every style it runs between the two colours as that style shows them
// (a plain MixColor can land on a colour the style swaps for an unrelated one - a hover fade then flashes)
u32 MixStyled(u32 a, u32 b, float t);
u32 StyleLike(u32 c, u32 like);   // 9.69: c, unless it is a swapped colour: then a near one that swaps like 'like'
u32 StyleUnmap(u32 c);   // a colour read back from the canvas -> the Equivalent Dark colour it was drawn as
void SetStyleMap(const StyleMapEntry* t, int n, bool exactOnly = false);   // null = off; exactOnly: other colours stay as they are
// 10.21: every colour drawn goes through fn instead of a table (Bricks / Bricks Dark: their soft finish); null = off
void SetStyleFn(u32 (*fn)(u32 rgb));

inline u32 Rgb(u32 c) { return 0xFF000000u | c; }
inline u32 WithA(u32 c, int a) { return (c & 0xFFFFFF) | ((u32)Clamp(a, 0, 255) << 24); }
u32 MixColor(u32 a, u32 b, float t);   // a..b

struct Rect {
  int x = 0, y = 0, w = 0, h = 0;
  Rect() {}
  Rect(int x_, int y_, int w_, int h_) : x(x_), y(y_), w(w_), h(h_) {}
  bool contains(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; }
  Rect inset(int d) const { return Rect(x + d, y + d, w - 2 * d, h - 2 * d); }
  Rect inset(int dx, int dy) const { return Rect(x + dx, y + dy, w - 2 * dx, h - 2 * dy); }
  int r() const { return x + w; }
  int b() const { return y + h; }
  Rect intersect(const Rect& o) const;
};

enum { ALIGN_LEFT = 0, ALIGN_CENTER = 1, ALIGN_RIGHT = 2 };
enum { CURSOR_ARROW = 0, CURSOR_WE, CURSOR_NS, CURSOR_IBEAM, CURSOR_NWSE, CURSOR_PENCIL, CURSOR_ERASER,
       CURSOR_NONE,       // 9.50: hidden, the mouse moves relatively (a knob being dragged: no screen edge stops it)
       CURSOR_MODVAL,     // 9.83 (as designed): a source is picked, over a control's middle - the arrow with up / down
                          //   arrows and a dot between them: dragging sets the control's value
       CURSOR_MODDEPTH,   //   over its outer ring (a slider's right-hand side) - the same without the dot: the depth
       CURSOR_GRIDPEN,    // 9.88 (as designed): over the pattern grid's tracks - a pencil with a small plus
       CURSOR_COUNT };
// 9.40: drawn pointers - up to 24 x 24 pictures ('#' black, 'o' white, ' ' clear; rows end early or with nullptr) and the
// hot spot: the Song page's pencil and eraser, 9.83: the two modulation pointers
struct CursorArt { const char* rows[24]; int hx, hy; };
extern const CursorArt kCursorArt[5];   // CURSOR_PENCIL, CURSOR_ERASER, CURSOR_MODVAL, CURSOR_MODDEPTH, CURSOR_GRIDPEN
inline int CursorArtIndex(int c) {
  return c == CURSOR_PENCIL ? 0 : c == CURSOR_ERASER ? 1 : c == CURSOR_MODVAL ? 2 : c == CURSOR_MODDEPTH ? 3 : c == CURSOR_GRIDPEN ? 4 : -1;
}
// 9.88: a pointer in full colour with soft edges (w x h pixels 0xAARRGGBB, straight alpha); where the system can't show one,
// the two-colour picture above stands in
struct CursorArgb { int w, h, hx, hy; const u32* px; };
const CursorArgb* CursorArgbOf(int c);   // nullptr: this pointer has none

struct Canvas;
void KnobLook(Canvas& cv, float cx, float cy, int size, float n, float from, bool hot, bool act, bool moved);
extern bool gKnobArc;     // 10.11: a quiet knob that still shows its value arc
extern bool gKnobQuiet;   // 9.68: knobs draw without their value arc (an empty layer; a setting not in use)
extern float gKnobHov;    // 9.83: the next KnobLook's hover light, 0..1 (fading); -1: from its hot / act
extern bool gKnobDark;    // 9.75: a small dark knob without a halo (the effects chain's Mix, as designed)
extern bool gKnobMix;     // 9.80: the mixer strips' knobs (as designed): a black body and a mark where the travel starts
extern bool gKnobFx;      // 11.28: the effects' knobs in HEIST / HEIST Dark (as designed): the value filled dark on the body, a dot at it
extern float gKnobFrom;   // 11.28: where such a knob's fill starts, when not at its start or centre (< 0: as usual)
void ModKnobLook(Canvas& cv, float cx, float cy, int size, float n, float from, float target, float hot);   // (9.83: hot 0..1, fading)
// The editor lays everything out in logical pixels (1400 x 851); the canvas draws them at the UI size (100 % .. 200 %):
// every primitive scales its coordinates, text uses faces rasterised at the scaled size. px / w / h / clip / plot are
// physical pixels.
struct Canvas {
  u32* px = nullptr;   // 0x00RRGGBB rows, top-down
  int w = 0, h = 0;    // physical size
  int lw = 0, lh = 0;  // logical size
  float sc = 1.f;      // physical pixels per logical pixel
  int si = 0;          // which font set (kUiScales index; 0 = 100 %)
  int siUi = -1;       // 11.27: while a part draws in a bigger text set (the browser's rows), the UI's own (menus measure in it)
  inline int P(float v) const { return (int)floorf(v * sc + 0.5f); }
  int tx = 0;          // 9.15: logical x translation (a panel drawn somewhere else: the main panel beside a narrower browser)
  int ty = 0;          // 9.18: logical y translation (the pad editor below a taller pattern area)
  inline Rect toPhys(Rect r) const { int x0 = P((float)(r.x + tx)), y0 = P((float)(r.y + ty)); return Rect(x0, y0, P((float)(r.r() + tx)) - x0, P((float)(r.b() + ty)) - y0); }
  inline u32 pixelAt(int lx, int ly) const {   // logical point -> what's drawn there
    int x = (int)((lx + tx) * sc), y = (int)((ly + ty) * sc);
    return x < 0 || y < 0 || x >= w || y >= h ? 0xFF000000 : 0xFF000000 | px[y * w + x];
  }
  Rect clip;
  Rect clipStack[16];
  int nclip = 0;
  u32* prev = nullptr; // last frame shown (to find what changed)
  ~Canvas() { free(px); free(prev); }
  Rect takeDirty();     // bounding box of pixels changed since the last call (empty if none)
  int takeDirtyBands(Rect* out, int max);   // changed areas as horizontal strips (blit only those)
  float advOf(int font, int gi) const;   // 11.12: a glyph's advance in px (the system face's, where it is drawn)
  void resize(int logicalW, int logicalH, int scaleIndex = 0, float exactScale = 0);   // exactScale > 0: any size from 100 % (full screen), text from the nearest smaller font set
  void pushClip(Rect r);
  void popClip();
  inline void plot(int x, int y, u32 c, int cover) { plotRaw(x, y, StyleMap(c), cover); }   // cover 0..255 (times the colour's own alpha)
  inline void plotRaw(int x, int y, u32 c, int cover) {   // 9.37: c already style-mapped (once per shape, not per pixel)
    int a = ((c >> 24) * cover + 127) / 255;
    if (a <= 0) return;
    u32& d = px[y * w + x];
    if (a >= 255) { d = c & 0xFFFFFF; return; }
    int ia = 255 - a;
    u32 r = (((c >> 16) & 255) * a + ((d >> 16) & 255) * ia) / 255;
    u32 g = (((c >> 8) & 255) * a + ((d >> 8) & 255) * ia) / 255;
    u32 b = ((c & 255) * a + (d & 255) * ia) / 255;
    d = (r << 16) | (g << 8) | b;
  }
  void fill(Rect r, u32 c);
  void hline(int x0, int x1, int y, u32 c) { fill(Rect(x0, y, x1 - x0, 1), c); }
  void vline(int x, int y0, int y1, u32 c) { fill(Rect(x, y0, 1, y1 - y0), c); }
  void frame(Rect r, u32 c);   // 1 px outline
  void hair(Rect r, u32 c, bool atStart = false);    // 11.21: a 1 px line (r.w or r.h 1): between sizes always whole device pixels thick, at its end
  void fillPhys(Rect r, u32 c);   // device pixels
  void gear(float cx, float cy, float rHole, float rBody, float rOut, float halfW, int teeth, u32 c);   // 11.22: a smooth gear (its hole left)
  void pbar(float x, float y, float w, float h, u32 c);   // 11.22: a bar on whole device pixels, its size the same wherever it sits (placed by its centre)
  void poly(const float* xy, int n, u32 c);   // 11.22: a filled polygon (logical points x, y ...), 16 samples a pixel - no seams
  bool between() const { return fabsf(sc - roundf(sc)) > 1e-3f; }   // 11.22: a size between whole multiples
  void pixmap(int lx, int ly, int pw, int ph, const char* px, u32 c);   // 11.21: a little picture of alphas '0'-'9', resampled by area between sizes
  void rrect(float x, float y, float w, float h, float rad, u32 c);
  void rrect(Rect r, float rad, u32 c) { rrect((float)r.x, (float)r.y, (float)r.w, (float)r.h, rad, c); }
  void rrectStroke(float x, float y, float w, float h, float rad, float t, u32 c);
  void rrectStroke(Rect r, float rad, float t, u32 c) { rrectStroke(r.x + .5f, r.y + .5f, r.w - 1.f, r.h - 1.f, rad, t, c); }
  void line(float x0, float y0, float x1, float y1, float t, u32 c);
  void circle(float cx, float cy, float r, u32 c);
  // 10.64: a picture (ARGB, alpha in the top byte) drawn into x, y, w, h (logical); src1 at its own size, src3 at 3x (picked by the
  // UI size); alpha 0..1 fades it. Not style-mapped: the picture looks the same in every skin
  void image(float x, float y, float w, float h, const u32* src1, int w1, int h1, const u32* src3, float alpha = 1.f);
  void ring(float cx, float cy, float r, float t, u32 c);
  void arc(float cx, float cy, float r, float t, float a0, float a1, u32 c);   // angles in radians, clockwise from 12 o'clock
  void tri(float x0, float y0, float x1, float y1, float x2, float y2, u32 c);
  // text: y is the top of the line box (font ascent below it)
  float text(int font, float x, int y, const char* s, u32 c);
  float textWidth(int font, const char* s);
  void textBox(int font, Rect r, const char* s, u32 c, int align = ALIGN_LEFT);   // vertically centred, ellipsised
  static int lineHeight(int font) { return Fnt(font).asc + Fnt(font).desc; }
};

// keys passed to the GUI
enum { KEY_UP = 1, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_ENTER, KEY_ESC, KEY_BACKSPACE, KEY_DELETE, KEY_TAB, KEY_HOME, KEY_END,
       KEY_PGUP, KEY_PGDN, KEY_SPACE, KEY_SELALL, KEY_COPY, KEY_CUT, KEY_PASTE,   // the last four: Ctrl+A / C / X / V
       KEY_F11 };

struct Input {
  int mx = -10000, my = -10000;               // logical pixels
  float scale = 1.f;                          // window pixels per logical pixel (the UI size)
  int offX = 0, offY = 0;                     // where the picture starts in the window (full screen centres it)
  void setMouse(int wx, int wy) { mx = (int)floorf((wx - offX) / scale); my = (int)floorf((wy - offY) / scale); }   // from window pixels
  bool down[3] = {false, false, false};       // left, right, middle
  bool pressed[3] = {false, false, false};    // went down since last frame
  bool released[3] = {false, false, false};
  bool dbl = false;                           // left double-click this frame
  float wheel = 0;                            // notches, + = up
  float hwheel = 0;                           // 9.50: sideways notches (a touchpad swipe, a tilt wheel), + = right
  bool shift = false, ctrl = false, alt = false;
  int keys[32];
  int nkeys = 0;
  char text[32] = {0};                        // printable characters typed this frame
  int ntext = 0;
  void type(char c) { if (ntext < 31) { text[ntext++] = c; text[ntext] = 0; } any = true; }
  Vec<Str> drops;                             // files dropped from the OS
  int dropX = 0, dropY = 0;
  int osDragCount = 1;                        // 9.21: how many files the OS drag carries (pads light up that many)
  Str osDragPath;                             // 10.41: the first file the OS drag carries (a .mid shows on the grid where it lands)
  bool osDrag = false;                        // files from the OS / a DAW are being dragged over the window
  bool osDropLate = false;                    // 10.42: dropped with no drag messages first (osDrag is on for its one frame)
  bool any = false;                           // something happened (forces a redraw)
  void key(int k) { if (nkeys < 32) keys[nkeys++] = k; any = true; }
  void endFrame() {
    for (int i = 0; i < 3; i++) pressed[i] = released[i] = false;
    dbl = false;
    wheel = 0;
    hwheel = 0;
    nkeys = 0;
    ntext = 0;
    text[0] = 0;
    drops.clear();
    any = false;
  }
};

// colours: one Theme is active at a time (Col); SetTheme switches. Filled in themes.cpp.
struct Theme {
  const char* name;
  // general
  u32 bg, panel, panel2, raised, raisedHi, line, lineHi, text, textDim, textFaint, accent, accentDim, accentHi, accentText,
      good, warn, bad;
  // widgets
  u32 knobTrack, knobBody, knobBodyHi, knobValue, menuBg, menuEdge, sliderFill, sliderFillActive, meterBg;
  // frame (classic layout)
  u32 topBg, infoBg, tabBg, tabActive, tabText, tabTextActive, toolbarBg, caption, headerBg, headerText, sectionBg, sectionHead,
      sectionHeadText, modBg, modBtn;
  // engines and transport
  u32 engineBg, engineRing, engineText, playOn, recBtn;
  // browser
  u32 listBg, listSel, listSelText, listHover, listText, iconDim, iconFolder, treeText;
  // pads
  u32 padBg, padHover, padText, padSel, padSelText, layerDot, layerDotOn;
  // waveform
  u32 waveBg, waveFg, waveOut, rulerBg, rulerText;
  // grid (DAW style)
  u32 gridSel;   // 10.25: the selected track's cells in the grid (0: selRow)
  u32 gridBackdrop, cellEdge, cell, cellNow, hitLow, hitHigh, hitNow, rowLabel, rowLabelHover, rowLabelSel, rowText, velBar, velBarTop,
      velText;
  // per-row colours: when rowTint is set, each pad's row, hits, lane and waveform use its own colour
  int rowTint;
  u32 rowPal[8];
  // classic grid and frame (8.2): set by the classic theme, derived from the colours above for the others
  u32 gLight, gDark, gLineL, gLineD, gVLineL, gVLineD, gMajor, gEdge, labBg, labLine, labText, selRow, playTint, note, noteLo,
      noteTick, gRulerBg, gRulerText, rulerLine, laneEmpty, navBg, navBtn, navThumb, marker, frame, tipBg, tipEdge, tipText;
  u32 icon, onAccent;   // icons on the dark boxes, and text / icons on an accent-lit box (8.6: readable in every theme)
  int hstyle;   // 1 = the classic own widget drawing (knobs, buttons, menus)
  int soft;     // 9.20: the soft-grey skins (dark panels with light text)
  u32 bigKnobText;   // 9.32: the large knobs' captions (light skins need dark ones)
  u32 btnInk;        // 9.61: text on a raised (button / dropdown) face - Col.text unless that is too close to the face
  u32 boxInk;        // 9.61: text on boxBg - dark or light, whichever reads on it
  u32 boxBg;         // 9.32: the editor's own boxes (Preferences, Export, popups) - the menus' colour except where text needs a darker one
  u32 panelInk;      // 9.32: names written straight on the panel colour (Song lanes, empty TransMod slots)
  u32 knobHalo;      // 9.32: the large knobs' outer ring (0 = a shade of the panel)
  int knobArcAlways; // 9.32: the value arc shows all the time, not only once moved or under the mouse
  u32 menuInk, menuInkHover;   // 10.48: File / Tools / Help on the top bar (0 = the usual colours) - Midnight
  u32 treeHoverInk;            // 10.48: a name under the mouse (the browser's tree, path and column headings; 10.49: a
                               //  dragged handle too) - 0 = accentDim; Midnight
  int decor;         // 9.91: DECOR_* - the playful skins' own extra drawing (studs, outlines ...); 0 in every other skin
  int decorDark;     // 10.21: the dark one of a playful skin's pair (Bricks Dark, 10.22: Arcade Dark)
  int readGuard;     // 10.23: text too close to what is behind it is drawn readable (Bricks, Arcade - Canvas::text)
  u32 inkDark, inkLight;   // 10.23: the skin's own dark and light ink (the guard's, and InkOn's)
};
// the skins: HEIST, HEIST Dark (the default), Bricks (10.25: the only Bricks), Arcade (10.24: the night cabinet, once Arcade Dark), Heat, Midnight (10.41 as Blue Matrix, renamed in 10.43)
enum { THEME_HEIST, THEME_HEIST_DARK, THEME_BRICKS, THEME_ARCADE, THEME_HEAT, THEME_BLUE_MATRIX, THEME_COUNT };   // 9.91: Bricks, Arcade; 9.92: the six soft / machine skins removed; 9.95: Heat; 10.24: one Arcade - the night cabinet; 10.25: one Bricks (the skins are saved by name); 10.41: Blue Matrix back
enum { DECOR_NONE, DECOR_BRICKS, DECOR_ARCADE, DECOR_HEAT };   // 9.91 (9.95: Heat): a skin's own extra drawing (Theme::decor)
u32 RowColor(int pad);   // the pad's own colour (rowTint themes) or the accent
extern Theme Col;
extern const char* const kThemeNames[THEME_COUNT];
void SetTheme(int i);

// FNV-1a of a name (+ an index). constexpr: ids at file scope are constants (the Windows DLL runs no static initializers)
constexpr inline u32 HashId(const char* s, int i = 0) {
  u32 h = 2166136261u;
  for (; *s; s++) h = (h ^ (u8)*s) * 16777619u;
  h = (h ^ (u32)i) * 16777619u;
  return h ? h : 1;
}

// 9.81: one animation for all of Heist (every page, every section): these times, in seconds, and nothing else
namespace Anim {
// (9.82: a little quicker - 0.2 / 0.15 / 0.3 s felt slow, the instant menus before 9.81 felt abrupt: in between)
const double PopIn = 0.15;     // a pop-up panel fades in (a divider slides open; menus and tooltips: MenuIn below)
const double PopOut = 0.11;    // and fades out as it closes (a divider slides shut)
const double SubDelay = 0.15;  // a sub-menu opens once its row has been pointed at this long (at once on a click)
// 10.0 (asked for): every menu, drop-down and sub-menu, and every tooltip, opens and closes 25 % faster than the rest
const double MenuIn = PopIn * 0.75, MenuOut = PopOut * 0.75;
const float Hover = 0.06f;     // a hover light fades in / out
const float Toggle = 0.07f;    // a button fades between off and on
const float Value = 0.05f;     // a knob / slider shown easing to a value set by the wheel, a reset or the host
const float DragPx = 200.f;    // a drag over a knob, slider or fader: at least this many pixels from end to end (10.2: not the
                               //   Sampler's In fader - its own 48 px, as designed)
const float FineX = 10.f;      // Shift: this many times finer
}
inline float EaseOut(float t) { t = t < 0 ? 0 : t > 1 ? 1 : t; return 1.f - (1.f - t) * (1.f - t) * (1.f - t); }
inline float Smooth01(float t) { t = t < 0 ? 0 : t > 1 ? 1 : t; return t * t * (3 - 2 * t); }
// 9.81: a copy of part of what is drawn (physical pixels): what was under a pop-up (it fades in over it) or the pop-up
// itself (it fades out over what comes next)
struct PixSnap {
  Rect pr;
  Vec<u32> px;
  void grab(Canvas* cv, Rect logical);
  bool grabPhys(const u32* src, int sw, int sh, Rect phys);   // from a whole picture (false: it holds no frame there)
  // keepNew of what is drawn now, the rest the copy (1: what is drawn now; 0: the copy)
  void mix(Canvas* cv, float keepNew) const;
};

struct Menu {
  bool open = false;
  int x = 0, y = 0, w = 180;
  u32 owner = 0;            // id of what opened it
  int tag = 0;              // caller data (e.g. pad index)
  Vec<Str> items;           // "-" = separator, leading '!' = disabled
  int result = -1;          // set for one frame after a choice
  u32 resultOwner = 0;
  int sub = -1, subY = 0;   // open sub-menu (index of its ">Name" item)
  int sub2 = -1, sub2Y = 0; // 9.76: the open sub-menu's own open sub-menu
  int pend[2] = {-1, -1};   // 9.81: a sub-menu row being pointed at (it opens after Anim::SubDelay), per level
  double pendT[2] = {0, 0};
  int checked = -1;         // item shown with a tick (the current choice of a drop-down)
  // an item "~" is a slider row (0..1, e.g. the classic Full Level); items starting "\x02" show a tick of their own
  float slider = 0;
  bool sliderDrag = false, sliderMoved = false;
  int fixedW = 0;           // >0: the top level is exactly this wide (the classic fixed-width menus); "=" is a tall separator
  int minW = 0;             // 9.74: the top level is at least this wide (a drop-down's menu: its box)
  bool tickRoom = false;    // 9.75: the top level keeps room for a tick even with none ticked
  Vec<int> itemW;           // 9.74: each item's own width (a level is as wide as its widest item)
  double t0 = 0;            // 9.18: when it opened (it unfolds over a moment)
  int openMx = 0, openMy = 0;   // 9.21: where the mouse was when it opened
  unsigned openFrame = 0;
  double openT = 0;             // 9.48: when it opened (a release picks once it has been open a moment)
  bool armed = false;           // 9.21: a release picks only after the mouse moved or pressed again (not the opening click's)
  // 9.74 (as designed): an item "\x04" "X.X." draws a row of step cells (X filled); an item "\x05" is a grid of
  // colour swatches (gMenuColours) - its pick is the item, with the cell in gridPick (0 = none, 1.. a colour)
  int gridPick = -1, gridMark = -1;
  bool smooth = true;       // 9.77: it unfolds as it opens and fades out as it closes (9.81: every menu, on every page)
  // 9.79: a level taller than the window shows part of its rows and scrolls with the wheel (the Learn menu's CC list)
  int scrollL[3] = {0, 0, 0}, scrollMax[3] = {0, 0, 0}, scrollOf[3] = {-1, -1, -1};
};
extern const u32 gMenuColours[64];   // 9.74: the colour-label grid, 8 x 8 (cell 0 is "none")
// pictures beside menu items: an item "\x01" "A..." draws icon 'A' (set by the editor)
extern void (*gMenuIcon)(Canvas* cv, int icon, Rect r, u32 c);

// immediate-mode widgets
struct Ui {
  Canvas* cv = nullptr;
  Input* in = nullptr;
  u32 hot = 0, active = 0;
  bool knobTight = false;   // 9.18: the next knobs answer only over the knob itself (toolbar knobs)
  bool knobNoMenu = false, knobNoDbl = false;   // 9.98 (as designed): no right-click menu / no double-click reset
  bool knobNoRel = false;   // 10.0 (as designed): the next knobs keep the pointer shown and moving while dragged
  // 10.0: only this part of the window takes the mouse (w < 0: all of it) - a scrolled view's controls that are out of
  // sight (under the bar below the grid) no longer catch the clicks meant for what is drawn over them
  Rect hitClip = Rect(0, 0, -1, -1);
  int knobLabDy = 0;        // 9.88: the next knobs' captions this many px lower (the graph lanes' knobs: -1, as designed)
  float dragY0 = 0, dragV0 = 0;
  bool blocked = false;         // a menu is open; widgets underneath ignore the mouse
  Menu menu;
  double now = 0;
  unsigned frameNo = 0;
  int ox = 0;                   // 9.15: the x translation of what is being drawn (menus opened from it land in the right place)
  int oy = 0;                   // 9.18: the y translation
  // 9.18: menus unfold (and fade in) when they open and fade out when they close, over a moment
  bool animating = false;       // a menu is opening / closing: draw the next frame soon
  bool wasOpen = false;
  int fadeSub = -1;             // 9.72: the sub-menu being faded in, and since when
  double subT0 = 0;
  int fadeSub2 = -1;            // 9.81: and its own sub-menu
  double sub2T0 = 0;
  double closeT0 = -1;          // 9.77: a smooth menu fading out since then (-1 none)
  int nClose = 0;               // its levels as last drawn (physical pixels): what fades out
  Rect closeR[3];
  Vec<u32> closePx[3];
  bool closeSmooth = false;     // the menu drawn last frame was a smooth one
  // 9.77: smooth moves: knobs glide to their value, buttons fade between their looks, menus unfold (9.81: on every page)
  bool smooth = true;
  bool glideMoving = false;     // something is still gliding: draw the next frame soon
  double prevNow = 0;
  float frameDt = 0;            // seconds since the last frame drawn
  struct Glide { u32 key = 0; float v = 0; unsigned frame = 0; };
  static const int kGlides = 2048;   // 9.81: a hashed table (every page's buttons and knobs glide now)
  Glide glides[kGlides];
  float glide(u32 key, float target, float tau);   // the shown value easing to target (tau: seconds); target when not smooth
  // 9.81: pop-ups (tooltips, panels, boxes) fade in over Anim::PopIn as they appear and out over Anim::PopOut as they go (quick: MenuIn / MenuOut):
  // popBegin(id, the box) before drawing one, popEnd after (fade = false: it shows at once - a drag's value tip)
  // (a big one - a dialog dimming the window - isn't copied every frame: when it goes, its last look is taken from the
  // frame last shown, Canvas::prev)
  struct Pop { u32 id = 0; unsigned frame = 0; double t0 = 0, closeT0 = -1; PixSnap last; bool fromPrev = false; Rect lastPR;
               double inS = Anim::PopIn, outS = Anim::PopOut; };   // (10.0: a tooltip's are quicker - Anim::MenuIn / MenuOut)
  static const int kPops = 8;
  Pop pops[kPops];
  struct PopOpen { int slot = -1; Rect r; float t = 1; PixSnap under; };
  PopOpen popStk[4];
  int popN = 0, popOver = 0;
  void popBegin(u32 id, Rect r, bool fade = true, bool quick = false);   // (quick: in / out over Anim::MenuIn / MenuOut)
  void popEnd();
  void popFadeOuts();           // the pop-ups gone since the last frame fade out (call once everything else is drawn)
  bool popFading() const;       // one is fading in or out: draw the next frame soon
  // 9.81 (the DAW model, the same for every slider and fader - 10.2: but the Sampler's In fader): a drag moves the value from where it was (no jump when
  // pressed), Anim::DragPx at least from end to end (a longer slider: its own travel, so the handle never runs ahead of
  // the mouse), Shift Anim::FineX finer
  bool dragShift = false;
  void dragStart(u32 id, float coord, float n) { active = id; dragY0 = coord; dragV0 = n; dragShift = in->shift; }
  // 10.78: exact = the handle keeps step with the mouse over a short slider too (without it a slider shorter than
  //   Anim::DragPx takes a longer mouse move than its own length to cross, which drags heavily)
  float dragN(float cur, float coord, float travel, bool vertical, bool exact = false);   // the new 0..1 position

  void begin(Canvas* c, Input* i);
  void menuClickOutside();      // a click outside the open menu closes it (and is swallowed)
  void end();                   // draws the menu on top
  void menuFadeOut();           // 9.77: a smooth menu just closed, fading out
  bool mouseIn(Rect r) const {
    bool h = !blocked && r.contains(in->mx, in->my) && (hitClip.w < 0 || hitClip.contains(in->mx, in->my));
    if (h) { lastHit = r; lastHitOk = true; }
    return h;
  }
  u32 relId = 0;                 // 9.50: the knob being dragged (the pointer hides and moves relatively while it is)
  mutable Rect lastHit;          // the last rect the mouse was found in this frame (tooltips sit under their control)
  mutable bool lastHitOk = false;
  bool clicked(Rect r, int button = 0) const { return mouseIn(r) && in->pressed[button]; }

  // 9.31: the control context menu (right-click a knob / slider): Reset to default value, Edit the value
  // with the computer keyboard. A right-click names the control (ctlMenuId; the editor opens the menu); the chosen action
  // waits (ctlPend*) until that control is drawn again, which applies it through its own value pointer
  u32 ctlMenuId = 0;
  u32 ctlPendId = 0;
  int ctlPendAct = 0;           // 1 reset, 3 set ctlPendVal
  float ctlPendVal = 0;
  u32 ctlEditId = 0;            // being typed into (the editor draws the field over ctlEdit.r)
  struct CtlEdit { Rect r; float v = 0, mn = 0, mx = 1, curve = 1; void (*fmt)(float, char*) = nullptr; const void* ctx = nullptr; unsigned frame = 0; } ctlEdit;
  const void* fmtCtx = nullptr;   // 9.55: what a context-dependent formatter formats (an effect's parameter), kept with the edit
  bool ctlHook(u32 id, Rect hit, float* v, float mn, float mx, float def, float curve, void (*fmt)(float, char*));
  // widgets (return true when the value changed / the button fired)
  bool button(u32 id, Rect r, const char* label, bool on = false, int font = FONT_SMALL);
  bool iconButton(u32 id, Rect r, int icon, bool on = false, const char* tip = nullptr);
  bool segmented(u32 id, Rect r, const char* const* labels, int n, int* sel, int font = FONT_SMALL);
  // knob: v in [mn,mx]; def = double-click value; bipolar draws from the centre; fmt formats the value
  bool knob(u32 id, int cx, int cy, const char* label, float* v, float mn, float mx, float def, bool bipolar,
            void (*fmt)(float, char*), float curve = 1.f, int size = 34);
  // stepper: integer value with drag / wheel / arrows; fmt names the value
  bool stepper(u32 id, Rect r, int* v, int mn, int mx, void (*fmt)(int, char*));
  // horizontal slider with the value written inside
  bool hslider(u32 id, Rect r, float* v, float mn, float mx, float def, void (*fmt)(float, char*));
  void openMenu(u32 owner, int x, int y, const char* const* items, int n, int tag = 0);
  int menuResult(u32 owner) { if (menu.result >= 0 && menu.resultOwner == owner) { int r = menu.result; menu.result = -1; return r; } return -1; }
};

// small vector icons
enum { ICON_UP, ICON_FOLDER, ICON_WAVE, ICON_STAR, ICON_STAR_ON, ICON_PLAY, ICON_SPEAKER, ICON_PLACES, ICON_DRIVE, ICON_HOME,
       ICON_REVERSE, ICON_LEARN, ICON_CHEVRON_DOWN, ICON_CHEVRON_RIGHT, ICON_STOP, ICON_MORE, ICON_TRI_UP, ICON_TRI_DOWN, ICON_REFRESH, ICON_GEAR, ICON_POWER, ICON_CHEVRON_LEFT };
void DrawIcon(Canvas* cv, int icon, float x, float y, float s, u32 c);   // s = box size

// 9.91: a small round widget painted by a callback and kept as a picture (the decor skins' knobs): a frame only copies it.
// key: 9 words that say everything the painting depends on (the place's sub-pixel part and the scale are added here)
typedef void (*PicPaint)(Canvas& t, float cx, float cy, void* ud);
void PicCached(Canvas& cv, float cx, float cy, float rad, const u32 key[9], PicPaint fn, void* ud);
// Arcade (9.91): the skin's own drawing (decor_arcade.cpp)
void ArcadeBox(Canvas& cv, Rect r, u32 c);
void ArcadeNote(Canvas& cv, Rect r, int vel);
void ArcadePad(Canvas& cv, Rect r, u32 rowC, bool sel, bool hover, float flash, bool strip);
u32 ArcadePadLit(Canvas& cv, Rect r, u32 rowC, bool sel, bool hover, float flash, bool strip, bool empty);   // 10.22: the pad bank's backlit pads (returns the name's ink)
void ArcadeSlider(Canvas& cv, Rect r, float n, bool lit, u32 c);
void ArcadeHead(Canvas& cv, Rect r);
void ArcadeTab(Canvas& cv, Rect r);
void ArcadePop(Canvas& cv, Rect r);
void ArcadeTopBar(Canvas& cv, Rect r);
void ArcadePlayArrow(Canvas& cv, int cx, int y0, int y1, int xMin, int xMax);
void ArcadeKnob(Canvas& cv, float cx, float cy, int size, float n, float from, float hv, bool act, bool arcOn, bool quiet);
void ArcadeLaneBar(Canvas& cv, Rect r, u32 c);
void ArcadeEmptyWave(Canvas& cv, Rect r);
void ArcadeFaderSlot(Canvas& cv, Rect slot, int hy, bool enabled, bool thin, u32 c);
void ArcadeFaderHandle(Canvas& cv, Rect slot, int hy, bool lit, bool thin);
void ArcadeSheet(Canvas& cv, Rect pr);
void ArcadeTile(Canvas& cv, Rect r, u32 c, u32 foot);
void ArcadeLaneBlock(Canvas& cv, Rect r, u32 c);
void ArcadeRevTri(Canvas& cv, int xl, int xr, int mid, int half, u32 c, bool hit);
void ArcadeDialog(Canvas& cv, Rect box, bool title);
// 9.91: the Bricks skin's own drawing (decor_bricks.cpp)
u32 BricksInk(u32 c);
static inline u32 BrDk(u32 light, u32 dark) { return Col.decorDark ? dark : light; }   // 10.21: a Bricks colour - the light table's, or the dark one's
float ShownContrast(u32 a, u32 b);   // 10.23: two shown colours' contrast (WCAG, 1..21)
u32 InkOn(u32 bg);
extern int gTextDim;   // 10.23: set while drawing a disabled label (the readability guard lifts it only to about 3.2:1)
u32 InkOnShown(u32 shown);   // 10.23: the same for a colour already on the canvas (Canvas::pixelAt)   // 10.23: the skin's dark or light ink (Col.inkDark / inkLight), whichever reads better on bg
static inline u32 ArDk(u32 light, u32 dark) { return Col.decorDark ? dark : light; }   // 10.22: an Arcade colour - the paper's, or the night cabinet's
static inline u32 HoverInk() { return Col.treeHoverInk ? Col.treeHoverInk : Col.accentDim; }   // 10.49
static inline u32 BricksSelNote() { return 0xFFE4E8EE; }   // 10.21: a selected event's brick (10.47: white - the grid is a navy plate now; black was lost on it)   // 10.21: a selected event's brick (black on the light plate, white on the dark one)
void BricksTile(Canvas& cv, Rect r, u32 c);
void BricksNote(Canvas& cv, Rect r, u32 c);
u32 BricksPad(Canvas& cv, Rect r, u32 c, bool sel, bool hover, float flash);
void BricksCell(Canvas& cv, int x, int y, int w, int h, u32 bg);
void BricksKnob(Canvas& cv, float cx, float cy, int size, float n, float from, float hv, bool act, bool arc, int kind);
void BricksLid(Canvas& cv, Rect r, u32 c);
void BricksChip(Canvas& cv, int x, int y, u32 c);
void BricksMeter(Canvas& cv, int x, int y, int w, int foot, int full, u32 bg);
void BricksStack(Canvas& cv, Rect r, u32 c);
void BricksLaneBar(Canvas& cv, Rect r, u32 c);   // 10.47
void BricksLock(Canvas& cv, float cx, float cy, int s, bool on, float alpha, bool onGrid = false);   // (10.47 onGrid: a light shackle on the navy grid)
void BricksGhost(Canvas& cv, Rect r, u32 c, u32 bg);
void BricksKey(Canvas& cv, Rect r, u32 c, int state);
void BricksPop(Canvas& cv, Rect r);
void BricksSheet(Canvas& cv, Rect pr);
void BricksDialog(Canvas& cv, Rect box, bool title);
void BricksCheck(Canvas& cv, Rect b, bool on, bool hover);
void BricksScreen(Canvas& cv, Rect r);
void BricksFaderSlot(Canvas& cv, Rect slot, int hy, bool enabled, bool thin, u32 c);
void BricksFaderHandle(Canvas& cv, Rect slot, int hy, bool lit, bool thin);
void BricksSlider(Canvas& cv, Rect r, float n, bool lit, u32 c);
void BricksSceneTile(Canvas& cv, Rect r, u32 c, bool brick, bool sel);
void BricksScenePlate(Canvas& cv, Rect a, int x0, int y0, int pitchX, int w, int pitchY, int h);   // 10.54
void BricksPlayHead(Canvas& cv, int cx, int y0, int y1);
void BricksLaneBlock(Canvas& cv, Rect r, u32 c);
void BricksEmptyWave(Canvas& cv, Rect r);

// 9.95: Heat (decor_heat.cpp)
u32 HeatCol(float t);
void HeatTile(Canvas& cv, Rect r, u32 c);
void HeatPop(Canvas& cv, Rect r);
void HeatGhost(Canvas& cv, Rect r);
void HeatSelNote(Canvas& cv, Rect r, int vel);
void HeatLock(Canvas& cv, float cx, float cy, int s, bool on, float alpha, bool badge);
void HeatKey(Canvas& cv, Rect r, u32 c, int state);
void HeatMeter(Canvas& cv, int x, int y, int w, int foot, int full);
void HeatMeterH(Canvas& cv, Rect r, int full);
void HeatFaderSlot(Canvas& cv, Rect slot, int hy, bool enabled, bool thin);
void HeatFaderHandle(Canvas& cv, Rect slot, int hy, bool lit, bool thin);
void HeatSlider(Canvas& cv, Rect r, float n, bool lit);
void HeatUnderGlow(Canvas& cv, Rect r, float glow, int reach);
void HeatSceneTile(Canvas& cv, Rect r, bool used, float sel, float hv);
void HeatPart(Canvas& cv, Rect r, bool sel, bool burn);
void HeatPlayHead(Canvas& cv, int x, int y0, int yr, int y1);
void HeatModePad(Canvas& cv, Rect r, int kind, bool hover, float glow);
void HeatSheet(Canvas& cv, Rect pr);
void HeatEmptyWave(Canvas& cv, Rect r);
void HeatDialog(Canvas& cv, Rect box, bool title);
void HeatCheck(Canvas& cv, Rect b, bool on, bool hover);
void HeatModKnob(Canvas& cv, float cx, float cy, int size, float n, float target, float hot);
void HeatNote(Canvas& cv, Rect r, int vel);
void HeatPad(Canvas& cv, Rect r, bool sel, bool hover, float flash, bool loaded);
void HeatKnob(Canvas& cv, float cx, float cy, int size, float n, float from, float hv, bool arcOn, bool quiet);
void HeatBar(Canvas& cv, Rect r, int full);
