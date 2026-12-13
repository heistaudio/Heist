// The looks. Every colour the editor draws comes from here.
//   HEIST Dark - the palette below
//   HEIST      - the same, with the colour swaps in stylemaps.h (see SetStyleMap in gui.cpp)
//   Bricks, Bricks Dark (10.21), Arcade (9.91; 10.24: the night cabinet, once Arcade Dark - the only Arcade) - the playful skins (SoftSkin below with their own touches, and decor_*.cpp)
//   Heat (9.95) - the dark skin: matte black, the heat scale (SoftSkin with its own touches, and decor_heat.cpp)
//   (9.92: Graphite, Blue Current, Nightfall, Rhythm Machine, Coral Night and Blue Matrix removed)
//   Midnight (10.43; was Blue Matrix - 9.32, back in 10.41, its colours as they were) - black grid, grey steps, a deep-blue selected row, navy top (SoftSkin with its own touches)
#include "gui.h"
#include "stylemaps.h"

Theme Col;   // plain data, filled by SetTheme (no constructor runs in the DLL)
const char* const kThemeNames[THEME_COUNT] = {"HEIST", "HEIST Dark", "Bricks", "Arcade", "Heat", "Midnight"};   // (10.43: Blue Matrix is shown as Midnight)

static u32 C(u32 rgb) { return 0xFF000000u | rgb; }

static void HeistDark(Theme& t) {
  // #1A1A1A frame, #262626 bars, #999999 panels, #868686 alternate beats, #4D4D4D controls, #737373 selection,
  // #86C8FF blue, #DAE6EB light text
  t.bg = C(0x1A1A1A); t.panel = C(0x999999); t.panel2 = C(0x262626); t.raised = C(0x4D4D4D); t.raisedHi = C(0x5A5A5A);
  t.line = C(0x262626); t.lineHi = C(0x4D4D4D); t.text = C(0xDAE6EB); t.textDim = C(0x999999); t.textFaint = C(0x737373);
  t.accent = C(0x86C8FF); t.accentDim = C(0x3A4E5E); t.accentHi = C(0xB0DBFF); t.accentText = C(0x1A1A1A);
  t.good = C(0x55C35A); t.warn = C(0xE0B040); t.bad = C(0xA01818);
  t.knobTrack = C(0x7C7C7C); t.knobBody = C(0x363636); t.knobBodyHi = C(0x404040); t.knobValue = C(0x86C8FF);
  t.menuBg = C(0x999999); t.menuEdge = C(0x4D4D4D); t.sliderFill = C(0x363636); t.sliderFillActive = C(0x86C8FF); t.meterBg = C(0x4A4E4E);
  t.topBg = C(0x1A1A1A); t.infoBg = C(0x242424); t.tabBg = C(0x262626); t.tabActive = C(0x999999); t.tabText = C(0x999999);
  t.tabTextActive = C(0x262626); t.toolbarBg = C(0x999999); t.caption = C(0x262626); t.headerBg = C(0x262626); t.headerText = C(0x999999);
  t.sectionBg = C(0x999999); t.sectionHead = C(0x4D4D4D); t.sectionHeadText = C(0xDAE6EB); t.modBg = C(0x1A1A1A); t.modBtn = C(0x242424);
  t.engineBg = C(0x3A4E5E); t.engineRing = C(0x1A1A1A); t.engineText = C(0xDAE6EB); t.playOn = C(0x3A4E5E); t.recBtn = C(0x571212);
  t.listBg = C(0x999999); t.listSel = C(0x737373); t.listSelText = C(0xDAE6EB); t.listHover = C(0x8C8C8C); t.listText = C(0x1A1A1A);
  t.iconDim = C(0x262626); t.iconFolder = C(0x262626); t.treeText = C(0x1A1A1A);
  t.padBg = C(0x4A4E4E); t.padHover = C(0x545858); t.padText = C(0x999999); t.padSel = C(0x86C8FF); t.padSelText = C(0xDAE6EB);
  t.layerDot = C(0x424647); t.layerDotOn = C(0x86C8FF);
  t.waveBg = C(0x00BFFE); t.waveFg = C(0x1A1A1A); t.waveOut = C(0x262626); t.rulerBg = C(0x262626); t.rulerText = C(0x999999);
  t.gridBackdrop = C(0x999999); t.cellEdge = C(0x7F7F7F); t.cell = C(0x999999); t.cellNow = C(0x8D9EAC);
  t.hitLow = C(0x5A5A5A); t.hitHigh = C(0x1A1A1A); t.hitNow = C(0x1A1A1A);
  t.rowLabel = C(0x999999); t.rowLabelHover = C(0x8C8C8C); t.rowLabelSel = C(0x737373); t.rowText = C(0xDAE6EB);
  t.velBar = C(0x262626); t.velBarTop = C(0x262626); t.velText = C(0xDAE6EB);
  t.gLight = C(0x999999); t.gDark = C(0x868686); t.gLineL = C(0x7F7F7F); t.gLineD = C(0x727272); t.gVLineL = C(0x898989);
  t.gVLineD = C(0x7A7A7A); t.gMajor = C(0x4D4D4D); t.gEdge = C(0x2D2D2D); t.labBg = C(0x999999); t.labLine = C(0x828282);
  t.labText = C(0xDAE6EB); t.selRow = C(0x737373); t.playTint = C(0x73A9D5); t.note = C(0x1A1A1A); t.noteLo = C(0x6A6A6A);
  t.noteTick = C(0xD0103A); t.gRulerBg = C(0x262626); t.gRulerText = C(0x999999); t.rulerLine = C(0x4D4D4D); t.laneEmpty = C(0xA6A6A6);
  t.navBg = C(0x262626); t.navBtn = C(0x4D4D4D); t.navThumb = C(0x4D4D4D); t.marker = C(0x1A1A1A); t.frame = C(0x1A1A1A);
  t.tipBg = C(0x999999); t.tipEdge = C(0x262626); t.tipText = C(0x1A1A1A);
  t.hstyle = 1;
  t.soft = 0;
}

// 9.20 the soft-grey skins: one recipe, a few colours each. The pattern grid is dark in all of them with soft grey notes.
struct SoftPal {
  u32 frame, top, info, bar, panel, ink, panelText, raised, list, listText, accent, accentDim, grid, gridDark, gridLine, gridMajor,
      lab, labText, note, wave, waveFg, sect, sectHead, sectHeadText, pad, padText, knob, tip, tipText, engine;
};
static u32 Mx(u32 a, u32 b, float k) { return MixColor(a, b, k); }
static void SoftSkin(Theme& t, const SoftPal& p) {
  HeistDark(t);
  auto c = [](u32 rgb) { return C(rgb); };
  u32 frame = c(p.frame), top = c(p.top), info = c(p.info), bar = c(p.bar), panel = c(p.panel), ink = c(p.ink), pt = c(p.panelText);
  u32 raised = c(p.raised), list = c(p.list), lt = c(p.listText), acc = c(p.accent), accD = c(p.accentDim);
  u32 grid = c(p.grid), gridD = c(p.gridDark), gl = c(p.gridLine), gmaj = c(p.gridMajor), lab = c(p.lab), labT = c(p.labText);
  t.bg = frame; t.panel = panel; t.panel2 = bar; t.raised = raised; t.raisedHi = Mx(raised, 0xFFFFFFFF, 0.08f);
  t.line = bar; t.lineHi = raised; t.text = ink; t.textDim = Mx(ink, frame, 0.35f); t.textFaint = Mx(ink, frame, 0.55f);
  t.accent = acc; t.accentDim = accD; t.accentHi = Mx(acc, 0xFFFFFFFF, 0.3f); t.accentText = C(0x15181B);
  t.knobTrack = Mx(panel, 0xFF000000, 0.25f); t.knobBody = c(p.knob); t.knobBodyHi = Mx(c(p.knob), 0xFFFFFFFF, 0.08f); t.knobValue = acc;
  t.menuBg = Mx(panel, ink, 0.12f); t.menuEdge = bar; t.sliderFill = c(p.knob); t.sliderFillActive = acc; t.meterBg = Mx(info, 0xFF000000, 0.2f);
  t.topBg = top; t.infoBg = info; t.tabBg = bar; t.tabActive = panel; t.tabText = Mx(ink, bar, 0.3f); t.tabTextActive = pt;
  t.toolbarBg = panel; t.caption = pt; t.headerBg = bar; t.headerText = Mx(ink, bar, 0.3f);
  t.sectionBg = c(p.sect); t.sectionHead = c(p.sectHead); t.sectionHeadText = c(p.sectHeadText); t.modBg = frame; t.modBtn = info;
  t.engineBg = c(p.engine); t.engineRing = frame; t.engineText = ink; t.playOn = accD;
  t.listBg = list; t.listSel = acc; t.listSelText = C(0x15181B); t.listHover = Mx(list, ink, 0.1f); t.listText = lt;
  t.iconDim = lt; t.iconFolder = lt; t.treeText = lt;
  t.padBg = c(p.pad); t.padHover = Mx(c(p.pad), 0xFFFFFFFF, 0.06f); t.padText = c(p.padText); t.padSel = acc; t.padSelText = C(0x15181B);
  t.layerDot = Mx(c(p.pad), 0xFF000000, 0.15f); t.layerDotOn = acc;
  t.waveBg = c(p.wave); t.waveFg = c(p.waveFg); t.waveOut = Mx(c(p.wave), 0xFF000000, 0.3f); t.rulerBg = bar; t.rulerText = Mx(ink, bar, 0.3f);
  t.gridBackdrop = grid; t.cellEdge = gl; t.cell = grid; t.cellNow = Mx(grid, acc, 0.25f);
  t.rowLabel = lab; t.rowLabelHover = Mx(lab, 0xFFFFFFFF, 0.06f); t.rowLabelSel = Mx(lab, acc, 0.3f); t.rowText = labT;
  t.velBar = c(p.note); t.velBarTop = c(p.note); t.velText = labT;
  t.gLight = grid; t.gDark = gridD; t.gLineL = gl; t.gLineD = Mx(gl, 0xFF000000, 0.08f); t.gVLineL = Mx(gl, grid, 0.4f); t.gVLineD = Mx(gl, gridD, 0.4f);
  t.gMajor = gmaj; t.gEdge = frame; t.labBg = lab; t.labLine = Mx(lab, 0xFF000000, 0.18f); t.labText = labT;
  t.selRow = Mx(lab, acc, 0.28f); t.playTint = acc; t.note = c(p.note); t.noteLo = Mx(c(p.note), grid, 0.55f);
  t.gRulerBg = bar; t.gRulerText = Mx(ink, bar, 0.3f); t.rulerLine = gmaj; t.laneEmpty = Mx(grid, 0xFFFFFFFF, 0.06f);
  t.navBg = bar; t.navBtn = raised; t.navThumb = raised; t.marker = Mx(ink, frame, 0.2f); t.frame = frame;
  t.tipBg = c(p.tip); t.tipEdge = bar; t.tipText = c(p.tipText);
  t.hstyle = 1;
  t.soft = 1;
}
// ---- 9.91: Bricks (a box of toy building bricks) ------------------------------------------------------------------
// BRICKS-BEGIN (everything of the Bricks skin in this file goes between these two marks)
// 10.21: two skins, Bricks (light) and Bricks Dark, the sealed mockups of 18 Nov 2026 - each a palette below with its own
// touches, then a soft finish over everything drawn (BricksSoft: calmer, a little less bright and less loud, made for
// long sessions), and a thin groove between every step and row of the grid and down the lane (the baseplate's bricks).
//   Bricks - the navy lid and bars, soft green-grey panels, a mid green baseplate grid (10.25: darker, so the bricks on it
//            stand out - the sealed "D3" mockup, 19 Nov 2026), turquoise lights   (10.25: Bricks Dark removed)
// The studs and moulded edges are drawn by decor_bricks.cpp.
//                              frame     top       info      bar       panel     ink       panelText raised    list      listText  accent    accentDim
//                              grid      gridDark  gridLine  gridMajor lab       labText   note      wave      waveFg    sect      sectHead  sectHeadText
//                              pad       padText   knob      tip       tipText   engine
static const SoftPal kBricks = {0xA9ADA8, 0x47526B, 0x2E3648, 0x65718C, 0xBABEB7, 0xFFFFFF, 0x2B2D36, 0xB0B4AD, 0xC1C5BE, 0x2B2D36, 0x35C2AE, 0x1E8577,
                                0x64775E, 0x5F715A, 0x88A27F, 0x485944, 0xBABEB7, 0x2B2D36, 0x2B2D36, 0x2E3648, 0x35C2AE, 0xC1C5BE, 0xACC9C4, 0x2B2D36,
                                0x9AA09A, 0x2B2D36, 0x2B2D36, 0xCFD0CB, 0x2B2D36, 0x8089A3};
static const u32 kBrSlab = 0x47526B;
// the soft finish: the hue kept, lightness and saturation through two small curves fitted to the sealed mockups (light:
// the bright end eased down, the colours a little calmer; dark: the black lifted to slate, the navy greyed)
static u32 BricksSoftCore(u32 rgb, const float* cl, const float* cs) {
  float r = ((rgb >> 16) & 255) / 255.f, g = ((rgb >> 8) & 255) / 255.f, b = (rgb & 255) / 255.f;
  float mx = Max(r, Max(g, b)), mn = Min(r, Min(g, b)), L = (mx + mn) * 0.5f, d = mx - mn, S = 0.f, H = 0.f;
  if (d > 1e-6f) {
    S = L < 0.5f ? d / (mx + mn) : d / (2.f - mx - mn);
    if (mx == r) H = fmodf((g - b) / d + 6.f, 6.f); else if (mx == g) H = (b - r) / d + 2.f; else H = (r - g) / d + 4.f;
    H /= 6.f;
  }
  float L2 = Clamp(cl[0] + L * (cl[1] + L * (cl[2] + L * cl[3])), 0.f, 1.f);
  float S2 = Clamp(cs[0] + cs[1] * L + cs[2] * S + cs[3] * L * S + cs[4] * L * L + cs[5] * S * S, 0.f, S);
  float q = L2 < 0.5f ? L2 * (1.f + S2) : L2 + S2 - L2 * S2, p = 2.f * L2 - q;
  auto hue = [&](float t) {
    t -= floorf(t);
    if (t < 1.f / 6.f) return p + (q - p) * 6.f * t;
    if (t < 0.5f) return q;
    if (t < 2.f / 3.f) return p + (q - p) * (2.f / 3.f - t) * 6.f;
    return p;
  };
  auto ch = [](float v) { return (u32)Clamp((int)lroundf(v * 255.f), 0, 255); };
  return (ch(hue(H + 1.f / 3.f)) << 16) | (ch(hue(H)) << 8) | ch(hue(H - 1.f / 3.f));
}
static u32 BricksSoftLight(u32 rgb) {
  static const float cl[4] = {-0.03534f, 1.31559f, -0.53978f, 0.07488f}, cs[6] = {-0.02525f, 0.19879f, 0.94011f, -0.31997f, -0.23529f, -0.17563f};
  return BricksSoftCore(rgb, cl, cs);
}
static void BricksTouches(Theme& t, bool dark) {
  t.decor = DECOR_BRICKS;
  t.decorDark = dark ? 1 : 0;
  t.readGuard = 1; t.inkDark = dark ? C(0x11141C) : C(0x2B2D36); t.inkLight = dark ? C(0xE4E8EE) : C(0xFFFFFF);   // (10.23)
  // the bricks: the same hues in both, a little less shine on the dark table
  const u32 palL[8] = {C(0xE9705F), C(0xF29A4E), C(0xF2C94A), C(0x8BC653), C(0x3DBBA8), C(0x4E9FD9), C(0x957DD6), C(0xE98DAC)};
  const u32 palD[8] = {C(0xD9685A), C(0xE59650), C(0xE3BE4C), C(0x86BC55), C(0x41B3A2), C(0x5096CE), C(0x8E78CB), C(0xD889A4)};
  t.rowTint = 2;
  for (int k = 0; k < 8; k++) t.rowPal[k] = dark ? palD[k] : palL[k];
  t.accentText = t.caption;
  t.listSelText = t.caption;
  t.panel2 = C(kBrSlab);
  if (!dark) {   // the light table: the bars and buttons a shade softer, the play column a mint wash on the green
    t.navBtn = C(0xE6E8E4); t.navThumb = C(0xB0B4AD);   // (10.23: the strip's marks light on the bar)
    t.playTint = C(0xB9DCC2);
    t.selRow = MixColor(t.labBg, C(0x7EDCCD), 0.35f); t.rowLabelSel = MixColor(t.labBg, C(0x7EDCCD), 0.4f);
    t.cellNow = MixColor(t.gLight, C(0xCDEBD3), 0.45f);
    // the grooves between the baseplate's bricks: the grid's own lines a fifth darker (as shown, after the soft finish);
    // the beat lines stay as they are
    t.gLineL = C(0x4B5C47); t.gLineD = C(0x465441); t.gVLineL = C(0x50604B); t.gVLineD = C(0x4E604A);   // (10.25: the mid baseplate's grooves)
    t.gridSel = C(0x61807A);   // (10.25: the selected track's row, a teal wash on the darker plate)
    // 10.47: a navy baseplate (HeistAudio's pick of two mockups, 25 Nov 2026 - "I can't see anything" on the green): the
    // bricks stand out on it; every other beat a shade darker, the beat lines light, faint grooves between the steps
    t.gLight = C(0x2C3446); t.gDark = C(0x242B3B);
    t.gLineL = C(0x363E50); t.gLineD = C(0x313949); t.gVLineL = C(0x3E475A); t.gVLineD = C(0x3A4356);
    t.gMajor = C(0x768298);
    t.gridSel = C(0x375C68);   // (the selected track: a teal wash on the navy - 10.60: lighter, seen at a glance as in Midnight)
    t.selRow = MixColor(t.labBg, C(0x7EDCCD), 0.65f);   // (10.60: its name the same, stronger)
    t.playTint = C(0x3F8C86);   // (the play column: teal on the navy)
    t.laneEmpty = C(0x2A3142);
    t.cellEdge = t.gVLineL;     // (the slicer's pattern view: the same grooves on the same navy)
  } else {       // the dark table: a teal play column, dark ink on the lit tiles
    const u32 play = 0x2E5A5A;
    t.navBtn = C(0xAEB6C4); t.navThumb = C(0x5A6680);   // (10.23: light marks, a seen scrollbar)
    t.sectionHead = C(0x3A4558); t.sectionHeadText = C(0xE4E8EE);   // (10.23: a slate header - the teal one was the selected strip's too)
    t.playTint = C(play);
    t.selRow = MixColor(t.labBg, C(play), 0.5f); t.rowLabelSel = MixColor(t.labBg, C(play), 0.6f);
    t.cellNow = MixColor(t.gLight, C(play), 0.45f);
    t.panel2 = t.topBg;
    t.listSelText = C(0x11141C); t.accentText = C(0x11141C);
    t.gLineL = t.gVLineL = t.gLineD = t.gVLineD = t.gMajor = C(0x131821);   // the grooves - the beat lines too (a dark slate line, as shown)
  }
}
// (after SetTheme's own last touches: dark ink on a lit tile, dark names under the large knobs)
static void BricksLast(Theme& t, bool dark) {
  t.onAccent = dark ? C(0x11141C) : t.caption;
  t.bigKnobText = dark ? t.text : t.caption;
  (void)dark;
  SetStyleFn(BricksSoftLight);
}
// BRICKS-END
// ---- 9.91: Arcade (a cel-shaded street-art arcade game) ---------------------------------------------------------------
// ARCADE-BEGIN (everything of the Arcade skin in this file goes between these two marks)
// (9.96: the paper surfaces are at 84 % of the first design - it was too bright to work in; the hues are unchanged)
// 10.22: Arcade Dark, the sealed "night cabinet" (17 Nov 2026) - the asphalt everywhere, a dusk-blue top bar, the same HUD
// (10.24: the only Arcade - the daylight one removed; the extra drawing is in decor_arcade.cpp)
static const SoftPal kArcadeDark = {0x1C1E25, 0x24476A, 0x16171D, 0x26282F, 0x2C2E36, 0xE9E5D9, 0xE9E5D9, 0x3A3D48, 0x22242B, 0xD9D5C9, 0xFF9A1F, 0x9A5200,
                                    0x292B33, 0x25272E, 0x33363F, 0x4A4E5B, 0x23252E, 0xE9E5D9, 0xFF8A00, 0x16171D, 0x22D3C5, 0x2C2E36, 0x16171D, 0xE9E5D9,
                                    0x3A3D48, 0xE9E5D9, 0x22D3C5, 0x3A3D48, 0xE9E5D9, 0x26282F};
static const u32 kArSel = 0x353741, kArPlay = 0x7CC8FF, kArNow = 0xBFE3FF;   // the selected track's row, the play column, the playing step
static void ArcadeTouches(Theme& t, bool dark) {
  t.decor = DECOR_ARCADE;
  t.decorDark = dark ? 1 : 0;
  t.readGuard = 1; t.inkDark = C(0x14151C); t.inkLight = dark ? C(0xE9E5D9) : C(0xF4F1E6);   // (10.23)
  // each pad its own paint: orange, teal, pink, lime, yellow, sky blue, violet, tomato (pads 9-16 again)
  const u32 pal[8] = {C(0xFF8A3D), C(0x2CCFC0), C(0xFF6FA8), C(0xB5E83A), C(0xFFCE3A), C(0x4DB1FF), C(0xA682FF), C(0xFF6B5B)};
  for (int k = 0; k < 8; k++) t.rowPal[k] = pal[k];
  t.rowTint = 2;                                       // events in their pad's colour
  t.knobBody = C(0xCDCAC1); t.knobBodyHi = C(0xD6D6D6); t.knobTrack = C(0x23252E);   // white caps in dark tracks
  t.knobArcAlways = 1;
  t.padBg = C(0x23252E); t.padHover = C(0x2E3039); t.padText = C(0x14151C);   // (the layer squares' tray; names in ink on the colour)
  t.padSel = C(0x23252E); t.padSelText = C(0xF4F1E6);
  t.tabActive = C(0xFFC400); t.tabTextActive = C(0x14151C);   // the selected tab: a yellow tag
  t.selRow = C(kArSel); t.rowLabelSel = C(0x1C1D26);
  t.playTint = C(kArPlay); t.cellNow = C(kArNow);
  t.noteTick = C(0xFFFFFF);
  t.listSel = C(0x22D3C5); t.listSelText = C(0x14151C);       // a list's selection: teal
  t.tipEdge = C(0x14151C);
  t.menuBg = C(0xCDCAC1); t.menuEdge = C(0x14151C);           // menus: paper stickers
  t.bad = C(0xFF4B3A); t.good = C(0xA6F02A); t.warn = C(0xFFC400);
  t.recBtn = C(0x8C2A1E); t.playOn = C(0x2C7A1E);
  t.meterBg = C(0x14151C);
  t.engineRing = C(0x14151C);
  t.layerDotOn = C(0xFFC400);
  t.waveOut = C(0x0E5F59);
  t.rulerText = C(0xB9BCC6);
  t.navBtn = C(0xB9BCC6); t.navThumb = C(dark ? 0x5E6270 : 0x6A6E7C);   // (10.23: the strip's marks and the scrollbars seen on the bar)
  // 10.22 (the sealed mockups): a calmer sky, the pads backlit (decor_arcade.cpp ArcadePadLit)
  t.topBg = C(dark ? 0x24476A : 0x3C8CC8);
  if (dark) {   // the night cabinet: light names, paper knob caps, asphalt menus, dusk rows
    t.padText = C(0xE9E5D9);
    t.knobBody = C(0xB9B6AC); t.knobBodyHi = C(0xCDCAC1); t.knobTrack = C(0x14151C);
    t.menuBg = C(0x2C2E36); t.menuEdge = C(0x14151C); t.tipEdge = C(0x14151C);
    t.selRow = C(0x24476A); t.rowLabelSel = C(0x3A3D48); t.cellNow = C(0x2E3A48); t.playTint = C(0x3A5F84);
    t.gridSel = C(0x3E4256);   // 10.60: the selected track seen at a glance - its name on the dusk blue, its row a lit slate
    t.tabActive = C(0xFFC400);
  }
}
static void ArcadeLast(Theme& t, bool dark) {   // (after the shared recipe's derived inks)
  t.bigKnobText = dark ? t.text : t.caption;   // the large knobs' captions sit on paper (Arcade Dark: on the asphalt)
}
// ARCADE-END

// ---- 9.95: Heat - "the harder the hit, the hotter it glows" ------------------------------------------------------------
// HEAT-BEGIN (everything of the Heat skin in this file goes between these two marks)
// "The harder the hit, the hotter it glows": matte black hardware in a dark room. One hue family only - black, greys,
// bone white and the heat scale (dark ember -> red -> orange -> white-hot, HeatCol in decor_heat.cpp). Nothing is
// coloured by name: events, bars, meters and faders burn by level; a thing that is on is lit from underneath.
//                       frame     top       info      bar       panel     ink       panelText raised    list      listText  accent    accentDim
//                       grid      gridDark  gridLine  gridMajor lab       labText   note      wave      waveFg    sect      sectHead  sectHeadText
//                       pad       padText   knob      tip       tipText   engine
static const SoftPal kHeat = {0x050505, 0x0B0B0C, 0x000000, 0x111113, 0x19191B, 0xEDEAE6, 0xF2EFEB, 0x2E2E32, 0x0C0C0D, 0xD2CFCB, 0xD2281E, 0x4A0E0A,
  0x0B0B0C, 0x070707, 0x1E1E21, 0x34343A, 0x131315, 0xC9C6C2, 0xE0281C, 0x000000, 0xE0281C, 0x131315, 0x0B0B0C, 0xE5392C,
  0x19191B, 0xEDEAE6, 0x0B0B0C, 0x2E2E32, 0xEDEAE6, 0x232326};
static void HeatTouches(Theme& t) {
  t.decor = DECOR_HEAT;
  t.knobBody = C(0x5C5C62); t.knobBodyHi = C(0x7A7A82); t.knobTrack = C(0x000000); t.knobValue = C(0xE5392C);
  t.hitLow = C(0x5E120C); t.hitHigh = C(0xFF8A1F); t.hitNow = C(0xFFF0C8); t.noteLo = C(0x5E120C);
  t.playTint = C(0xFF6A2A);
  t.velBar = C(0x8A160E); t.velBarTop = C(0xFF8A1F); t.knobArcAlways = 1; t.knobHalo = C(0x0A0A0B);
  t.listSelText = C(0xFFFFFF); t.padSel = C(0x19191B); t.padSelText = C(0xFFFFFF); t.padBg = C(0x19191B); t.padText = C(0xD2CFCB);
  t.layerDotOn = C(0xFF8A1F); t.meterBg = C(0x000000); t.noteTick = C(0xFFF0C8);
  t.selRow = C(0x5A1410); t.rowLabelSel = C(0x3A0E0A); t.cellNow = C(0x2A1210);
  t.gridSel = C(0x2A2A2E);   // 10.60: the selected track seen at a glance - its name lit ember, its row raised steel (its hits still burn on it)
  t.textDim = C(0xB4B1AD); t.textFaint = C(0x8E8B87); t.tabText = C(0xB4B1AD); t.headerText = C(0xB4B1AD);
  t.sliderFill = C(0x2A2A2E);
  // what the other pages need
  t.accentText = C(0xF2EFEB);                       // menu text, and text on an ember-lit face: bone white
  t.menuBg = C(0x0E0E0F); t.menuEdge = C(0x3A3A3F); // menus, drop-down lists, dialogs: near-black plates with a steel edge
  t.tipBg = C(0x000000); t.tipEdge = C(0x7A1A14); t.tipText = C(0xF2EFEB);
  t.good = C(0xE0281C); t.warn = C(0xFF8A1F); t.bad = C(0xFF5A3A);   // levels: red, orange; trouble (missing, clip): hot red
  t.recBtn = C(0x4A0E0A); t.playOn = C(0x4A0E0A);
  t.listHover = C(0x2A1210);
  t.accentDim = C(0xFF5A3A);   // (the browser's text under the mouse: hot, readable on black)
  t.rulerText = C(0xB4B1AD); t.gRulerText = C(0xB4B1AD);
  t.navBtn = C(0x2E2E32); t.navThumb = C(0x3A3A3F);
  t.waveOut = C(0x5E120C);
  // the drawing code's own colours (blue / pink / yellow / green in the other skins) -> the heat family. Sorted by source.
  static const StyleMapEntry m[] = {
    {0x00A7DF, 0xF2EFEB}, {0x2E4655, 0x3A1512}, {0x30485C, 0x5E1410}, {0x35C45A, 0xFF8A1F}, {0x39566D, 0x4A2622}, {0x3B5E7C, 0x5E1410},
    {0x41627D, 0x7A1A14}, {0x435767, 0x4A2622}, {0x484C4E, 0x3A3836}, {0x4D212F, 0x2A0A08}, {0x4FA8D8, 0xD2281E}, {0x577B96, 0x2E2E32}, {0x5BC236, 0xFF8A1F},
    {0x5F8EB6, 0xD2281E}, {0x660000, 0x2A0A08}, {0x6AAEE8, 0xD2281E}, {0x708090, 0x8A8783}, {0x73ACDB, 0xD2281E}, {0x7B8C98, 0x8A8783}, {0x7DB2E2, 0xFF6A5A},
    {0x808A94, 0x96938F}, {0x86C8FE, 0xD2281E}, {0x86C8FF, 0xD2281E}, {0x87C8FE, 0xFF6A5A}, {0x8F2345, 0x4A0E0A}, {0x93A7B7, 0xAAA7A3},
    {0x9FE0FF, 0xFF6A5A}, {0xA4BCD2, 0xFF6A5A}, {0xE0403A, 0xFFF0C8}, {0xE8205D, 0xE9E5DF}, {0xE8A33A, 0xFF8A1F}, {0xE8D120, 0xFF8A1F}, {0xF6195C, 0xFF3B1F}, {0xFF2020, 0xFFF0C8},
  };
  SetStyleMap(m, (int)(sizeof(m) / sizeof(m[0])), true);
}
static void HeatLast(Theme& t) {   // (after the shared recipe's derived inks)
  t.onAccent = C(0xFFFFFF);        // text / icons on an ember-lit box: white
  t.icon = C(0xEDEAE6);
}
// HEAT-END

// ---- Blue Matrix (9.32, removed in 9.92, back in 10.41 as it was; shown as Midnight since 10.43) - black grid with grey steps, a deep-blue selected row, navy top
//                            frame     top       info      bar       panel     ink       panelText raised    list      listText  accent    accentDim
//                            grid      gridDark  gridLine  gridMajor lab       labText   note      wave      waveFg    sect      sectHead  sectHeadText
//                            pad       padText   knob      tip       tipText   engine
static const SoftPal kBlueMatrix = {0x2B2B2A, 0x1F2B3E, 0x060606, 0x353534, 0x414140, 0xE4E4E4, 0xE4E4E4, 0x555555, 0x3B3B3A, 0xD0D0D0, 0x3395DC, 0x1B4F75,
                                    0x000000, 0x070707, 0x1D1D1D, 0x363636, 0x2A2A2A, 0xD0D0D0, 0x858585, 0x111111, 0xC8C8C8, 0x414140, 0x353534, 0xD8D8D8,
                                    0x5B5B5B, 0xF0F0F0, 0x4A4A4A, 0xFFFFFF, 0x000000, 0x3A3A3A};
static const StyleMapEntry kStyle_BLUEMATRIX[] = {   // the meters' low band: the deep level-bar blue
  {0x41627D, 0x015B8D},
};
static void BlueMatrixTouches(Theme& t) {
  t.menuBg = C(0xBEC1C5); t.menuEdge = C(0x6E7176);   // soft light-grey menus with a blue highlight (dark text: accentText)
  t.tipBg = C(0xBEC1C5); t.tipText = C(0x15181B);
  t.selRow = C(0x003452); t.rowLabelSel = C(0x1B4F75);   // the selected pad's row: deep blue across the black grid
  t.noteLo = C(0x565656);                               // quiet steps: darker grey
  t.velBar = C(0x015B8D); t.velBarTop = C(0x0092D2);    // level bars: blue
  t.playTint = C(0x0077BB);
  t.cellNow = C(0x0A1A26);
  t.noteTick = C(0x3395DC);
  t.hitLow = C(0x565656); t.hitHigh = C(0x858585); t.hitNow = C(0xC8C8C8);
  t.knobTrack = C(0x2B2B2A);
  t.meterBg = C(0x060606);
  t.playOn = C(0x0B5A14);                               // "on" lights: green
  t.good = C(0x3395DC);
  t.engineRing = C(0x101010);
  t.padSel = C(0x3395DC); t.padSelText = C(0xFFFFFF);
  t.listSel = C(0x3395DC); t.listSelText = C(0xFFFFFF);
  t.layerDotOn = C(0x3395DC);
  t.waveOut = C(0x0B2A3E);
  t.tabActive = C(0x414140);
  t.knobHalo = C(0x1E1E1E);                             // knobs: a dark track ring with the blue value arc always on it
  t.knobArcAlways = 1;
  t.knobBodyHi = C(0x555555);
  // 10.48 (HeistAudio: hard to see): File / Tools / Help light on the navy top bar (white under the mouse), and a browser tree
  // name under the mouse light blue (it took the dark blue accentDim, on the dark grey)
  t.menuInk = C(0xD0D4DA); t.menuInkHover = C(0xFFFFFF);
  t.treeHoverInk = C(0x7CC4F5);
}


u32 RowColor(int pad) { return Col.rowTint ? Col.rowPal[((pad % 16) + 16) % 16 % 8] : Col.accent; }

void SetTheme(int i) {
  i = Clamp(i, 0, THEME_COUNT - 1);
  Col.rowTint = 0;
  Col.gridSel = 0;
  Col.knobHalo = 0;
  Col.knobArcAlways = 0;
  Col.menuInk = Col.menuInkHover = Col.treeHoverInk = 0;
  Col.decor = DECOR_NONE;
  Col.decorDark = 0;
  Col.readGuard = 0; Col.inkDark = 0xFF1A1A1A; Col.inkLight = 0xFFFFFFFF;
  SetStyleMap(nullptr, 0);
  HeistDark(Col);
  if (i == THEME_HEIST) SetStyleMap(kStyle_HEIST, (int)(sizeof(kStyle_HEIST) / sizeof(kStyle_HEIST[0])));
  Col.icon = Col.panel;
  Col.onAccent = 0xFF24282B;
  if (i >= THEME_BRICKS) {
    const bool bricks = i == THEME_BRICKS;
    SoftSkin(Col, i == THEME_BRICKS ? kBricks : i == THEME_ARCADE ? kArcadeDark : i == THEME_BLUE_MATRIX ? kBlueMatrix : kHeat);
    if (bricks) BricksTouches(Col, false);
    if (i == THEME_HEAT) HeatTouches(Col);
    if (i == THEME_ARCADE) ArcadeTouches(Col, true);
    if (i == THEME_BLUE_MATRIX) { BlueMatrixTouches(Col); SetStyleMap(kStyle_BLUEMATRIX, (int)(sizeof(kStyle_BLUEMATRIX) / sizeof(kStyle_BLUEMATRIX[0])), true); }
    Col.icon = Col.text;   // light glyphs on the dark boxes
    Col.onAccent = 0xFF15181B;
  }
  Col.bigKnobText = Col.text;
  Col.boxBg = i == THEME_BLUE_MATRIX ? 0xFF353534 : Col.menuBg;
  // 9.61: text written straight on a panel / box picks dark or light ink by how light that colour is (the HEIST themes'
  // light-grey panels and popups had near-white text on them)
  auto lum = [](u32 c) { return (0.2126f * ((c >> 16) & 255) + 0.7152f * ((c >> 8) & 255) + 0.0722f * (c & 255)) / 255.f; };
  u32 darkInk = lum(Col.caption) < 0.35f ? Col.caption : 0xFF1A1A1A;
  u32 lightInk = lum(Col.text) > 0.6f ? Col.text : 0xFFE6E6E6;
  Col.panelInk = lum(Col.panel) > 0.45f ? darkInk : lightInk;
  Col.boxInk = lum(Col.boxBg) > 0.45f ? darkInk : lightInk;
  Col.btnInk = fabsf(lum(Col.text) - lum(Col.raised)) >= 0.35f ? Col.text : (lum(Col.raised) > 0.45f ? darkInk : lightInk);
  if (i == THEME_BRICKS) BricksLast(Col, false);
  if (i == THEME_ARCADE) ArcadeLast(Col, true);
  if (i == THEME_HEAT) HeatLast(Col);
  Col.name = kThemeNames[i];
}
