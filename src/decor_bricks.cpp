// 9.91: the Bricks skin's own extra drawing (Col.decor == DECOR_BRICKS) - everything it draws beyond colours is here
// A box of plastic building bricks: moulded edges (a lighter top, a darker foot), round studs, a studded baseplate.
// Paint only: nothing here moves or sizes a control, and nothing animates on its own.
#include "gui.h"

static inline float Lum(u32 c) { return (0.2126f * ((c >> 16) & 255) + 0.7152f * ((c >> 8) & 255) + 0.0722f * (c & 255)) / 255.f; }
static const u32 kBWhite = 0xFFD6D6D6;   // (9.96: the skin's white, at 84 % like every other light surface; text stays pure white - 10.21: then
                                          //  eased like every colour by the soft finish, themes.cpp)
static inline u32 Lite(u32 c, float k) { return MixColor(c, kBWhite, k); }
static inline u32 Dark(u32 c, float k) { return MixColor(c, 0xFF000000, k); }

// the ink that reads on a brick of this colour
u32 BricksInk(u32 c) { return Lum(c) > 0.5f ? 0xFF1B2A34 : 0xFFFFFFFF; }

// a moulded block: the face, a lighter top edge, a darker foot and right edge, corners cut by a pixel
static void Block(Canvas& cv, Rect r, u32 c, int foot) {
  if (r.w < 3 || r.h < 3) { cv.fill(r, c); return; }
  cv.fill(Rect(r.x + 1, r.y, r.w - 2, 1), Lite(c, 0.45f));
  cv.fill(Rect(r.x, r.y + 1, r.w, r.h - 1 - foot), c);
  cv.fill(Rect(r.x, r.y + 1, 1, r.h - 1 - foot), Lite(c, 0.2f));
  cv.fill(Rect(r.r() - 1, r.y + 1, 1, r.h - 1 - foot), Dark(c, 0.14f));
  if (foot > 1) cv.fill(Rect(r.x, r.b() - foot, r.w, foot - 1), Dark(c, 0.22f));
  cv.fill(Rect(r.x + 1, r.b() - 1, r.w - 2, 1), Dark(c, foot > 1 ? 0.34f : 0.26f));
}

// a stud seen from the side, standing on the row y (its foot): w wide, h tall
static void SideStud(Canvas& cv, int x, int y, int w, int h, u32 c) {
  cv.fill(Rect(x + 1, y - h, w - 2, 1), Lite(c, 0.5f));
  if (h > 1) cv.fill(Rect(x, y - h + 1, w, h - 1), c);
  if (h > 1) cv.fill(Rect(x + w - 1, y - h + 1, 1, h - 1), Dark(c, 0.16f));
}

// a button / drop-down / box face (the classic GBox): a flat tile with a moulded edge and a hard foot
void BricksTile(Canvas& cv, Rect r, u32 c) {
  Block(cv, r, c, r.h >= 14 ? 2 : 1);
}

// 10.47: round studs seen from above on a brick's face (a lit dot with a dark rim), one about every 14 px, across its middle
static void FaceStuds(Canvas& cv, Rect r, u32 c) {
  if (r.h < 8 || r.w < 10) return;
  int n = Max(1, r.w / 14);
  float cy = r.y + r.h * 0.5f, rs = Min(2.6f, r.h * 0.22f);
  for (int k = 0; k < n; k++) {
    float cx = r.x + r.w * (k + 0.5f) / n;
    cv.circle(cx, cy + 0.6f, rs + 0.6f, Dark(c, 0.38f));
    cv.circle(cx, cy, rs, Lite(c, 0.45f));
  }
}

// an event in the pattern grid: a brick filling its step, a dark edge, studs on its face (10.47, the navy baseplate
// mockup; it had studs along its top)
void BricksNote(Canvas& cv, Rect r, u32 c) {
  Block(cv, r, c, r.h >= 8 ? 2 : 1);
  if (r.w >= 5 && r.h >= 8) cv.frame(r, Dark(c, 0.45f));   // (not on Single view's 6 px events: the moulded edge stays)
  FaceStuds(cv, r, c);
}

// a pad: a fat brick seen from the front, four studs along its top. Returns the face colour (for what is drawn on it)
u32 BricksPad(Canvas& cv, Rect r, u32 c, bool sel, bool hover, float flash) {
  if (sel) c = Lite(c, 0.18f);
  else if (hover) c = Lite(c, 0.26f);
  if (flash > 0.f) c = Lite(c, Clamp(flash, 0.f, 1.f) * 0.55f);
  if (r.h < 30 || r.w < 40) {   // the small pads of the All view: plain blocks
    Block(cv, r, c, 1);
    if (sel) cv.frame(r, kBWhite);
    return c;
  }
  const int sh = 5;
  int sw = Clamp(r.w / 7, 8, 12);
  for (int k = 0; k < 4; k++) {
    int cx = r.x + (int)lroundf(r.w * (k + 0.5f) / 4.f);
    SideStud(cv, cx - sw / 2, r.y + sh, sw, sh, c);
  }
  Rect b(r.x, r.y + sh, r.w, r.h - sh);
  Block(cv, b, c, 4);
  if (sel) {   // the selected pad: a white band round the body
    cv.frame(b, kBWhite);
    cv.frame(b.inset(1), kBWhite);
  }
  return c;
}

// an empty grid cell: the baseplate's studs, faint (a lighter dot with a shadow under it)
void BricksCell(Canvas& cv, int x, int y, int w, int h, u32 bg) {
  if (h < 9 || w < 9) return;
  int n = 1;   // (10.47: one stud in the middle of each step, the navy baseplate mockup - it was one every 14 px)
  u32 hi = Lite(bg, 0.13f), lo = Dark(bg, 0.10f);   // (10.25: faint on the mid baseplate, as the sealed mockup)
  int cy = y + h / 2;
  for (int k = 0; k < n; k++) {
    int cx = x + (int)((k + 0.5f) * w / n);
    cv.fill(Rect(cx - 1, cy - 1, 4, 4), lo);
    cv.fill(Rect(cx - 2, cy, 6, 2), lo);
    cv.fill(Rect(cx - 1, cy - 2, 3, 5), hi);
    cv.fill(Rect(cx - 2, cy - 1, 5, 3), hi);
  }
}

// a knob: a round brick seen from above - a disc with a moulded rim and a stud in its middle, a dot near the rim for
// the pointer; the large ones sit in a grey track ring that fills with the value
//   hv: the hover light 0..1;  arc: show the value arc;  kind: 1 a knob on a dark box, 2 a mixer knob, 4 a knob that is
//   switched off (grey)
static void BricksKnobPaint(Canvas& cv, float cx, float cy, int size, float n, float from, float hv, bool act, bool arc, int kind) {
  const bool dark = kind & 1, mix = kind & 2, off = kind & 4;
  const float kPi = 3.14159265f;
  const float R = size * 0.5f, a0 = -kPi * 0.75f, a1 = kPi * 0.75f;
  float an = a0 + (a1 - a0) * n, af = a0 + (a1 - a0) * from;
  const bool big = size >= 24 && !dark;
  u32 c = dark ? 0xFF5F6A73 : big ? (off ? 0xFFB4BABF : Col.accent) : Col.raised;
  if (hv > 0.f) c = Lite(c, 0.14f * hv);
  u32 ink = BricksInk(c);
  float rb = big ? R * 0.72f : R - 0.5f;
  if (big) {   // the track, and the value on it
    u32 track = Dark(Col.panel, 0.16f);
    cv.arc(cx, cy, R - 1.6f, 3.2f, a0, a1, track);
    if (arc && fabsf(an - af) > 0.01f) cv.arc(cx, cy, R - 1.6f, 3.2f, Min(af, an), Max(af, an), act ? Dark(c, 0.12f) : c);
    if (mix) {   // where the travel starts
      float mx = cx + sinf(af) * (R - 1.6f), my = cy - cosf(af) * (R - 1.6f);
      cv.circle(mx, my, 1.4f, Dark(Col.panel, 0.55f));
    }
  } else if (arc && fabsf(an - af) > 0.01f) cv.arc(cx, cy, R + 1.5f, 1.5f, Min(af, an), Max(af, an) + 0.02f, act ? Col.accentHi : Col.accent);
  cv.circle(cx, cy + (big ? 1.f : 0.6f), rb, Dark(c, 0.38f));   // the foot (a hard shadow under it)
  cv.circle(cx, cy, rb, Dark(c, 0.2f));                        // the rim
  cv.circle(cx, cy, rb - 1.f, c);
  if (rb >= 7.f) {   // the stud
    float rs = rb * 0.46f;
    cv.circle(cx, cy + 0.7f, rs, Dark(c, 0.22f));
    cv.circle(cx, cy, rs, Lite(c, 0.16f));
    cv.arc(cx, cy, rs - 0.9f, 1.f, -kPi * 0.9f, -kPi * 0.15f, Lite(c, 0.6f));
  }
  float pr = rb >= 7.f ? rb * 0.74f : rb * 0.52f;
  cv.circle(cx + sinf(an) * pr, cy - cosf(an) * pr, rb >= 9.f ? 1.9f : 1.5f, ink);
}

// (painted once per look and kept as a small picture - PicCached in gui.cpp - so a frame only copies it)
struct BKnob { int size; float n, from, hv; bool act, arc; int kind; };
static void BKnobPaint(Canvas& t, float cx, float cy, void* ud) {
  const BKnob& b = *(const BKnob*)ud;
  BricksKnobPaint(t, cx, cy, b.size, b.n, b.from, b.hv, b.act, b.arc, b.kind);
}
void BricksKnob(Canvas& cv, float cx, float cy, int size, float n, float from, float hv, bool act, bool arc, int kind) {
  BKnob b = {size, n, from, hv, act, arc, kind};
  auto fb = [](float f) { u32 u; memcpy(&u, &f, 4); return u; };
  u32 key[9] = {(u32)size | ((u32)kind << 16) | (arc ? 0x100000u : 0) | (act ? 0x200000u : 0) | 0x42000000u, fb(n), arc || (kind & 2) ? fb(from) : 0, fb(hv),
                Col.accent, Col.raised, Col.panel, Col.accentHi, 0};
  PicCached(cv, cx, cy, size * 0.5f + 4.f, key, BKnobPaint, &b);
}

// the top bar: the lid of the box - a row of long bricks (seams), a lit top edge and a hard foot
void BricksLid(Canvas& cv, Rect r, u32 c) {
  cv.fill(Rect(r.x, r.y, r.w, 1), Lite(c, 0.3f));
  cv.fill(Rect(r.x, r.b() - 3, r.w, 3), Dark(c, 0.22f));
  for (int x = r.x + 96; x < r.r() - 8; x += 192) {
    cv.fill(Rect(x, r.y + 1, 1, r.h - 4), Dark(c, 0.2f));
    cv.fill(Rect(x + 1, r.y + 1, 1, r.h - 4), Lite(c, 0.14f));
  }
}

// a 1 x 1 brick beside a track's name, in the pad's colour
void BricksChip(Canvas& cv, int x, int y, u32 c) {
  Block(cv, Rect(x, y + 2, 9, 8), c, 2);
  SideStud(cv, x + 2, y + 2, 5, 2, c);
}

// a mixer meter's bar: a stack of 1 x 1 bricks - green, yellow near the top, red at the very top
//   (x, y, w, h): the lit part of the bar, standing on the row `foot`;  full: the whole bar's height;  bg: between bricks
void BricksMeter(Canvas& cv, int x, int y, int w, int foot, int full, u32 bg) {
  const int pitch = 5;
  for (int b = foot; b > y; b -= pitch) {
    int t = Max(b - pitch, y);
    float f = full > 0 ? (float)(foot - t) / full : 0.f;
    u32 c = f > 0.93f ? 0xFFF26D5B : f > 0.74f ? 0xFFFFD23F : 0xFF5CC98B;
    cv.fill(Rect(x, t, w, b - t), c);
    if (b - t >= 3) cv.fill(Rect(x, t, w, 1), b - t == pitch ? bg : Lite(c, 0.4f));
    if (b - t == pitch) cv.fill(Rect(x, t + 1, w, 1), Lite(c, 0.4f));
  }
}

// a graph lane's bar: a tower of bricks (a seam every few rows, a moulded edge)
void BricksStack(Canvas& cv, Rect r, u32 c) {
  if (r.w < 5 || r.h < 3) { cv.fill(r, c); return; }
  cv.fill(r, c);
  cv.fill(Rect(r.x, r.y, 1, r.h), Lite(c, 0.22f));
  cv.fill(Rect(r.r() - 1, r.y, 1, r.h), Dark(c, 0.16f));
  const int pitch = 7;
  for (int y = r.b() - pitch; y > r.y + 1; y -= pitch) {
    cv.fill(Rect(r.x, y, r.w, 1), Dark(c, 0.2f));
    cv.fill(Rect(r.x + 1, y + 1, r.w - 2, 1), Lite(c, 0.3f));
  }
  cv.fill(Rect(r.x + 1, r.y, r.w - 2, 1), Lite(c, 0.45f));
  if (!Col.decorDark) cv.frame(r, Dark(c, 0.62f));   // (10.23, Bricks: a dark edge - the bars were faint on the green)
}

// 10.47: a bar of a graph lane under the pattern grid (the navy baseplate mockup): one brick with studs on its face
void BricksLaneBar(Canvas& cv, Rect r, u32 c) {
  if (r.w < 5 || r.h < 3) { cv.fill(r, c); return; }
  cv.fill(r, c);
  cv.fill(Rect(r.x, r.y, 1, r.h), Lite(c, 0.22f));
  cv.fill(Rect(r.r() - 1, r.y, 1, r.h), Dark(c, 0.16f));
  cv.fill(Rect(r.x + 1, r.y, r.w - 2, 1), Lite(c, 0.45f));
  cv.frame(r, Dark(c, 0.62f));
  FaceStuds(cv, r, c);
}

// ---------------------------------------------------------------------------------------------------------------------
// 9.93: every other section of the editor in the Bricks look (all paint only)
static const float kPiB = 3.14159265f;
static const u32 kBNavy = 0xFF2E3648, kBSlab = 0xFF47526B, kBBar = 0xFF65718C;

// a stud seen from above (on a plate / tile): a disc with a lit upper rim and a shadow under it
static void TopStud(Canvas& cv, float cx, float cy, float r, u32 c) {
  cv.circle(cx, cy + 1.f, r, Dark(c, 0.3f));
  cv.circle(cx, cy, r, c);
  if (r >= 2.5f) cv.arc(cx, cy, r - 0.8f, 1.f, -kPiB * 0.9f, -kPiB * 0.1f, Lite(c, 0.55f));
}

// a padlock, drawn large and plain: a brass-yellow body with a dark outline and keyhole, a dark shackle. Closed = locked;
// open (the shackle swung up to the right, a white body) = the offer to lock, shown under the mouse
//   (cx, cy): the middle of the body's top edge;  s: 1 = 11 x 8 body (pads), 0 = 9 x 6 (grid rows, layer rows)
void BricksLock(Canvas& cv, float cx, float cy, int s, bool on, float alpha, bool onGrid) {
  const u32 ink = WithA(kBNavy, (u8)(255 * alpha)), shk = onGrid ? WithA(0xFFE4E8EE, (u8)(255 * alpha)) : ink, body = on ? 0xFFFFD23F : WithA(kBWhite, (u8)(255 * alpha));
  const float bw = s ? 11.f : 9.f, bh = s ? 8.f : 7.f, sr = s ? 3.3f : 2.6f, th = s ? 2.f : 1.7f;
  float sx = on ? cx : cx + sr, sy = on ? cy : cy - 1.5f;
  // the shackle: an arch on two legs (open: only the left leg reaches the body)
  //  (10.47 onGrid: the shackle light - it stands on the navy grid; the body's outline and keyhole stay dark on the yellow)
  cv.arc(sx, sy - sr + 0.5f, sr, th, -kPiB * 0.5f, kPiB * 0.5f, shk);
  cv.fill(Rect((int)lroundf(sx - sr - th * 0.5f), (int)lroundf(sy - sr + 0.5f), (int)th, (int)(sr + (on ? 0.f : 1.5f))), shk);
  if (on) cv.fill(Rect((int)lroundf(sx + sr - th * 0.5f), (int)lroundf(sy - sr + 0.5f), (int)th, (int)sr), shk);
  Rect b((int)lroundf(cx - bw * 0.5f), (int)cy, (int)bw, (int)bh);
  cv.rrect(Rect(b.x - 1, b.y - 1, b.w + 2, b.h + 2), 2.f, ink);
  cv.rrect(b, 1.f, body);
  if (on) cv.fill(Rect(b.x + 1, b.y, b.w - 2, 1), 0xFFFFE89A);
  if (on) cv.fill(Rect(b.x, b.b() - 2, b.w, 2), 0xFFE0B020);
  cv.fill(Rect(b.x + b.w / 2 - 1, b.y + (s ? 2 : 2), 2, s ? 4 : 3), ink);   // the keyhole
}

// a muted / not-soloed track's event: the brick taken off the plate - its pale print with a dashed edge
void BricksGhost(Canvas& cv, Rect r, u32 c, u32 bg) {
  u32 wash = MixColor(c, bg, 0.78f), edge = MixColor(c, 0xFF2E3648, 0.35f);
  cv.fill(r, wash);
  for (int x = r.x; x < r.r(); x += 4) { cv.fill(Rect(x, r.y, Min(2, r.r() - x), 1), edge); cv.fill(Rect(x, r.b() - 1, Min(2, r.r() - x), 1), edge); }
  for (int y = r.y; y < r.b(); y += 4) { cv.fill(Rect(r.x, y, 1, Min(2, r.b() - y)), edge); cv.fill(Rect(r.r() - 1, y, 1, Min(2, r.b() - y)), edge); }
}

// a pattern key: a 1 x 1 plate with its stud - moulded only (empty), a dark round tile clicked on (has events), white on
// the lit key (the current pattern)
void BricksKey(Canvas& cv, Rect r, u32 c, int state) {
  Block(cv, r, c, 2);
  float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f - 1.f;
  if (state == 2) TopStud(cv, cx, cy, 3.4f, kBWhite);
  else if (state == 1) TopStud(cv, cx, cy, 3.4f, BrDk(kBNavy, 0xFFB4BCC8));   // (10.21, Bricks Dark: a light stud - navy was lost on the slate)
  else { cv.circle(cx, cy + 1.f, 3.2f, Dark(c, 0.26f)); cv.circle(cx, cy, 3.2f, Lite(c, 0.25f)); cv.circle(cx, cy + 0.5f, 2.2f, Dark(c, 0.06f)); }
}

// a menu / drop-down list: a white plate with a bar-blue rim and a moulded foot
void BricksPop(Canvas& cv, Rect r) {
  cv.frame(r, kBBar);
  cv.fill(Rect(r.x + 1, r.b() - 3, r.w - 2, 2), Dark(Col.menuBg, 0.1f));
  cv.fill(Rect(r.x + 1, r.y + 1, r.w - 2, 1), kBWhite);
}

// the sheet hanging from the window's top edge (Preferences, About): a big off-white plate with a navy rim and foot
void BricksSheet(Canvas& cv, Rect pr) {
  for (int k = 5; k >= 1; k--) cv.fill(Rect(pr.x + k, pr.y - 20, pr.w, pr.h + 20 + k), 0x14000000);
  cv.fill(Rect(pr.x, pr.y - 20, pr.w, pr.h + 20), kBSlab);
  const u32 plate = BrDk(0xFFCECFCF, Col.panel);   // (10.21, Bricks Dark: the table's own slate)
  cv.fill(Rect(pr.x + 2, pr.y - 20, pr.w - 4, pr.h + 14), plate);
  cv.fill(Rect(pr.x + 2, pr.b() - 7, pr.w - 4, 1), Dark(plate, 0.12f));
}

// a dialog box: an off-white plate; with a title: a navy title brick across its top, two turquoise studs at its left
void BricksDialog(Canvas& cv, Rect box, bool title) {
  for (int k = 5; k >= 1; k--) cv.fill(Rect(box.x + k, box.y + k, box.w, box.h), 0x14000000);
  cv.fill(box, kBSlab);
  cv.fill(Rect(box.x + 2, box.y + 2, box.w - 4, box.h - 5), BrDk(0xFFCECFCF, Col.panel));
  if (title) {
    Rect t(box.x + 2, box.y + 2, box.w - 4, 28);
    cv.fill(t, kBSlab);
    cv.fill(Rect(t.x, t.y, t.w, 1), Lite(kBSlab, 0.3f));
    cv.fill(Rect(t.x, t.b() - 2, t.w, 2), Dark(kBSlab, 0.25f));
    TopStud(cv, box.x + 13.f, box.y + 15.f, 3.6f, 0xFF35C2AE);
    TopStud(cv, box.x + 23.f, box.y + 15.f, 3.6f, 0xFF35C2AE);
  }
}

// a check box: a white tile with a navy rim; ticked: a turquoise tile (the tick is the caller's)
void BricksCheck(Canvas& cv, Rect b, bool on, bool hover) {
  cv.rrect(Rect(b.x - 1, b.y - 1, b.w + 2, b.h + 2), 2.f, hover ? kBNavy : kBBar);
  Block(cv, b, on ? (hover ? 0xFF55D2C0 : 0xFF35C2AE) : kBWhite, 1);
}

// a dark display (effect responses, modulator shapes): the sound display's navy screen, corners cut
void BricksScreen(Canvas& cv, Rect r) {
  cv.rrect(r, 3.f, kBNavy);
  cv.fill(Rect(r.x + 2, r.y + 1, r.w - 4, 1), Dark(kBNavy, 0.35f));
  cv.fill(Rect(r.x + 2, r.b() - 1, r.w - 4, 1), Lite(kBNavy, 0.18f));
}

// a fader's slot: a navy channel; under the handle a tower of bricks in the channel's colour; thin = the 5 px aux / master one
void BricksFaderSlot(Canvas& cv, Rect slot, int hy, bool enabled, bool thin, u32 c) {
  if (thin) {
    Rect s(slot.x - 1, slot.y, slot.w + 2, slot.h);
    cv.rrect(s, 2.f, kBNavy);
    if (enabled && hy < s.b() - 1) BricksStack(cv, Rect(s.x + 1, hy, s.w - 2, s.b() - 1 - hy), c);
    return;
  }
  Rect track(slot.x, slot.y, slot.w - 6, slot.h), rail(slot.r() - 5, slot.y, 5, slot.h);
  if (!enabled) { cv.rrect(track, 2.f, MixColor(Col.panel, kBNavy, 0.16f)); return; }   // an empty layer: a blank channel, no handle
  cv.rrect(track, 2.f, kBNavy);
  cv.fill(Rect(track.x + 1, track.y + 1, track.w - 2, 1), Dark(kBNavy, 0.35f));
  if (hy < track.b() - 1) BricksStack(cv, Rect(track.x + 1, hy, track.w - 2, track.b() - 1 - hy), c);
  cv.fill(Rect(rail.x + 1, rail.y + 2, 3, rail.h - 4), MixColor(Col.panel, kBNavy, 0.14f));   // the rail the depth marks ride on
}
// its handle: a white 2 x 1 plate with a dark rim (lit: a turquoise foot)
void BricksFaderHandle(Canvas& cv, Rect slot, int hy, bool lit, bool thin) {
  Rect h = thin ? Rect(slot.x - 5, hy - 4, slot.w + 10, 9) : Rect(slot.x - 2, hy - 5, slot.w - 6 + 4, 11);
  cv.rrect(Rect(h.x - 1, h.y - 1, h.w + 2, h.h + 3), 2.f, WithA(kBNavy, 0x50));
  cv.rrect(h, 2.f, kBNavy);
  Rect in = h.inset(1);
  cv.fill(in, kBWhite);
  cv.fill(Rect(in.x, in.b() - 2, in.w, 2), lit ? 0xFF35C2AE : 0xFFA4A9B0);
  cv.fill(Rect(in.x + 2, in.y + in.h / 2 - 1, in.w - 4, 1), kBNavy);
}

// an envelope slider (pad editor): the navy slot, the level as a tower of bricks in the pad's colour, a white stud handle
void BricksSlider(Canvas& cv, Rect r, float n, bool lit, u32 c) {
  cv.rrect(r, 2.f, kBNavy);
  cv.fill(Rect(r.x + 1, r.y + 1, r.w - 2, 1), Dark(kBNavy, 0.35f));
  if (n < 0) return;
  float fhy = r.b() - 7 - n * (r.h - 14);
  int hy = (int)floorf(fhy + 0.5f);
  if (hy + 4 < r.b() - 1) BricksStack(cv, Rect(r.x + 2, hy + 4, r.w - 4, r.b() - 1 - (hy + 4)), c);
  float cx = r.x + r.w * 0.5f;
  cv.circle(cx, fhy + 1.5f, 6.5f, 0x60000000);
  cv.circle(cx, fhy + 0.5f, 6.5f, lit ? 0xFF35C2AE : kBWhite);
  cv.circle(cx, fhy + 0.5f, 5.f, lit ? kBWhite : 0xFFC0C3C6);
  cv.circle(cx, fhy + 0.5f, 2.f, kBNavy);
}

// a large tile of the Scenes page: empty = a flat pale plate; stored = a brick with studs along its top
// 10.54 (the owner's mock-up): the scene grid is a grey baseplate. An empty scene is a slot sunk in it (a dark lip along
// its top, four flat studs); a stored one a brick sitting in its slot (its studs stand on its top edge, inside the
// slot - no lift, no shadow); the selected one has a white outline (an empty one selected: a yellow brick)
void BricksSceneTile(Canvas& cv, Rect r, u32 c, bool brick, bool sel) {
  if (!brick) {
    cv.rrect(r, 3.f, c);
    cv.fill(Rect(r.x + 2, r.y, r.w - 4, 2), Dark(c, 0.25f));
    for (int k = 0; k < 4; k++) {
      float cx = r.x + 24.f + k * (r.w - 48) / 3.f, cy = r.y + 18.f;
      cv.circle(cx, cy, 6.f, Dark(c, 0.18f));
      cv.circle(cx, cy - 1.f, 6.f, Lite(c, 0.12f));
    }
  } else {
    const int sy = r.y + 6;
    cv.rrect(Rect(r.x, sy, r.w, r.b() - sy), 3.f, Dark(c, 0.28f));   // the foot
    cv.rrect(Rect(r.x, sy, r.w, r.b() - 5 - sy), 3.f, c);
    cv.fill(Rect(r.x + 3, sy, r.w - 6, 1), Lite(c, 0.35f));
    for (int k = 0; k < 4; k++) {   // the studs, seen from the side
      int sx = r.x + 16 + (int)lroundf(k * (r.w - 48) / 3.f);
      cv.rrect(Rect(sx, r.y, 16, 7), 2.f, Dark(c, 0.18f));
      cv.rrect(Rect(sx, r.y, 16, 5), 2.f, c);
      cv.fill(Rect(sx + 2, r.y, 12, 1), Lite(c, 0.45f));
    }
  }
  if (sel) cv.rrectStroke(Rect(r.x, r.y - 1, r.w, r.h + 1), 5.f, 3.f, 0xFFFFFFFF);
}
// 10.54: the scene grid's baseplate - grey, its studs showing between the slots (a tile x0 + k * pitch, w wide; rows alike)
void BricksScenePlate(Canvas& cv, Rect a, int x0, int y0, int pitchX, int w, int pitchY, int h) {
  const u32 pc = 0xFF7A828C;
  cv.fill(a, pc);
  for (int y = a.y + 3; y < a.b(); y += 8)
    for (int x = a.x + 3; x < a.r(); x += 8) {
      bool inX = x >= x0 - 2 && (x - x0 + 2) % pitchX < w + 4, inY = y >= y0 - 2 && (y - y0 + 2) % pitchY < h + 4;
      if (inX && inY) continue;   // under a slot
      cv.circle((float)x, (float)y, 1.6f, Lite(pc, 0.12f));
    }
}

// the play position on a ruler: a turquoise 1 x 1 brick riding the ruler, a line down from it
void BricksPlayHead(Canvas& cv, int cx, int y0, int y1) {
  cv.fill(Rect(cx - 5, y0 + 2, 11, y1 - y0 - 3), 0xFF1E8577);
  cv.fill(Rect(cx - 4, y0 + 2, 9, y1 - y0 - 5), 0xFF35C2AE);
  cv.fill(Rect(cx - 3, y0 + 2, 7, 1), 0xFF9BE3D8);
  cv.fill(Rect(cx - 2, y0, 5, 2), 0xFF35C2AE);
}

// a stepped lane's block (Octave, Repeats ...): a little plate
void BricksLaneBlock(Canvas& cv, Rect r, u32 c) {
  if (r.h < 3) { cv.fill(r, c); return; }
  cv.fill(r, c);
  cv.fill(Rect(r.x + 1, r.y, r.w - 2, 1), Lite(c, 0.45f));
  cv.fill(Rect(r.x, r.b() - 1, r.w, 1), Dark(c, 0.24f));
  cv.fill(Rect(r.r() - 1, r.y, 1, r.h), Dark(c, 0.14f));
  if (!Col.decorDark) cv.frame(r, Dark(c, 0.62f));   // (10.23, Bricks: a dark edge on the green)
}

// the empty pad's display: a navy baseplate of studs, three loose bricks resting on it
void BricksEmptyWave(Canvas& cv, Rect r) {
  cv.pushClip(r);
  u32 bg = kBNavy;
  for (int y = r.y + 14; y < r.b(); y += 22)
    for (int x = r.x + 14; x < r.r(); x += 22) { cv.circle((float)x, y + 1.f, 5.f, Dark(bg, 0.3f)); cv.circle((float)x, (float)y, 5.f, Lite(bg, 0.07f)); cv.arc((float)x, (float)y, 4.f, 1.f, -kPiB * 0.9f, -kPiB * 0.1f, Lite(bg, 0.16f)); }
  const u32 cs[3] = {0xFF3CC6B0, 0xFFFFD23F, 0xFFF26D5B};
  int mx = r.x + r.w / 2, base = r.y + r.h / 2 + 30;
  const Rect bs[3] = {Rect(mx - 121, base - 30, 110, 30), Rect(mx - 77, base - 60, 66, 30), Rect(mx + 33, base - 30, 88, 30)};
  for (int k = 0; k < 3; k++) {
    for (int s = bs[k].x + 5; s + 12 <= bs[k].r() - 4; s += 22) SideStud(cv, s, bs[k].y, 12, 5, cs[k]);
    Block(cv, bs[k], cs[k], 4);
  }
  cv.popClip();
}
