// 9.91: the Arcade skin's own extra drawing (Col.decor == DECOR_ARCADE) - everything it draws beyond colours is here
// The look: stickers on asphalt - flat loud colour, a near-black outline, a hard shade (no gradients), slanted HUD shapes.
#include "gui.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static const u32 kAWhite = 0xFFD6D6D6;   // (9.96: the skin's white, at 84 % like the paper)
static const u32 kInk = 0xFF14151C;   // the outlines

// a painted area that never changes (the top bar's sky, the empty display's poster) is drawn once and kept: later frames
// copy it back (it would cost a few thousand dots a frame otherwise)
struct Kept { u32 key; int w, h; u32* px; };
static Kept sKept[2];
template <class F> static void KeptDraw(Canvas& cv, Rect r, int slot, u32 key, F draw) {
  Rect p = cv.toPhys(r);
  bool whole = p.x >= cv.clip.x && p.y >= cv.clip.y && p.r() <= cv.clip.r() && p.b() <= cv.clip.b() && p.w > 0 && p.h > 0;
  if (!whole) { draw(); return; }
  Kept& k = sKept[slot];
  key ^= (u32)p.w * 73856093u ^ (u32)p.h * 19349663u ^ (u32)(cv.sc * 4096.f) * 83492791u;
  if (k.px && k.key == key && k.w == p.w && k.h == p.h) {
    for (int y = 0; y < p.h; y++) memcpy(cv.px + (p.y + y) * cv.w + p.x, k.px + y * p.w, (size_t)p.w * 4);
    return;
  }
  draw();
  u32* n = (u32*)realloc(k.px, (size_t)p.w * p.h * 4);
  if (!n) return;
  k.px = n; k.key = key; k.w = p.w; k.h = p.h;
  for (int y = 0; y < p.h; y++) memcpy(k.px + y * p.w, cv.px + (p.y + y) * cv.w + p.x, (size_t)p.w * 4);
}

// a box with its corners cut by two pixels (the stickers' shape: no anti-aliasing to pay for)
static void Cham(Canvas& cv, Rect r, u32 c) {
  if (r.w < 6 || r.h < 6) { cv.fill(r, c); return; }
  cv.fill(Rect(r.x + 2, r.y, r.w - 4, 1), c);
  cv.fill(Rect(r.x + 1, r.y + 1, r.w - 2, 1), c);
  cv.fill(Rect(r.x, r.y + 2, r.w, r.h - 4), c);
  cv.fill(Rect(r.x + 1, r.b() - 2, r.w - 2, 1), c);
  cv.fill(Rect(r.x + 2, r.b() - 1, r.w - 4, 1), c);
}

// a control (button, drop-down, box): an outlined sticker with a hard shade along its foot and a light top edge
void ArcadeBox(Canvas& cv, Rect r, u32 c) {
  if (r.w < 6 || r.h < 6) { cv.fill(r, c); return; }
  cv.fill(Rect(r.x + 1, r.y, r.w - 2, 1), kInk);
  cv.fill(Rect(r.x + 1, r.b() - 1, r.w - 2, 1), kInk);
  cv.fill(Rect(r.x, r.y + 1, 1, r.h - 2), kInk);
  cv.fill(Rect(r.r() - 1, r.y + 1, 1, r.h - 2), kInk);
  cv.fill(Rect(r.x + 1, r.y + 1, r.w - 2, r.h - 2), c);
  if (r.h >= 12) {
    cv.fill(Rect(r.x + 1, r.y + 1, r.w - 2, 1), MixColor(c, kAWhite, 0.25f));
    cv.fill(Rect(r.x + 1, r.b() - 3, r.w - 2, 2), MixColor(c, kInk, 0.30f));
  }
}

// a slanted bar (x0..x1 at the foot, leaning right by k px at the top), anti-aliased
static void Slant(Canvas& cv, float x0, float y0, float x1, float y1, float k, u32 c) {
  cv.tri(x0, y1, x0 + k, y0, x1 + k, y0, c);
  cv.tri(x0, y1, x1 + k, y0, x1, y1, c);
}

// an event in the pattern grid: a straight bar like an energy gauge - outlined, with a light tip at its right end
// (9.94: square with the grid, no longer slanted)
void ArcadeNote(Canvas& cv, Rect r, int vel) {   // (vel -1: a selected event - white; -2: a muted track's - a ghost)
  if (r.w < 3 || r.h < 2) return;
  if (vel == -2) {   // the gauge's empty outline: a grey frame, the grid showing through a pale wash
    cv.fill(r, 0xFF8E8A7C);
    if (r.w > 2 && r.h > 2) cv.fill(r.inset(1), 0xFFC4C0B6);
    return;
  }
  float f = Clamp((127 - vel) / 126.f, 0.f, 1.f);
  u32 c = vel < 0 ? kAWhite : MixColor(Col.note, Col.noteLo, f);
  if (r.w < 10 || r.h < 6) { cv.fill(r, kInk); cv.fill(r.inset(1), c); return; }
  Rect b(r.x, r.y, r.w - 1, r.h);
  cv.fill(Rect(b.x + 1, b.y + 1, b.w, b.h), WithA(kInk, 0x90));   // the hard shadow
  cv.fill(b, kInk);
  Rect in = b.inset(1);
  cv.fill(in, c);
  // the tip: the last fifth lighter (louder events have the brighter tip)
  int tw = Min(Clamp((int)(r.w * 0.22f), 4, 12), in.w - 2);
  cv.fill(Rect(in.r() - tw, in.y, tw, in.h), vel < 0 ? 0xFFFFC400 : MixColor(c, kAWhite, 0.5f));
  // a hard shade along the foot
  int sh = Min(2, in.h - 2);
  if (sh > 0) cv.fill(Rect(in.x, in.b() - sh, in.w - tw, sh), MixColor(c, kInk, 0.28f));
}

// a pad: a sticker in its own colour (ink outline, hard shadow); the layer squares sit in a small ink tray along its
// foot; the selected pad is the dark one in a thick frame of its colour
void ArcadePad(Canvas& cv, Rect r, u32 rowC, bool sel, bool hover, float flash, bool strip) {
  if (r.w < 10 || r.h < 10) { cv.fill(r, sel ? kInk : rowC); return; }
  Rect b(r.x, r.y, r.w - 2, r.h - 1);
  Cham(cv, Rect(b.x + 2, b.y + 1, b.w, b.h), kInk);   // the hard shadow
  Cham(cv, b, kInk);
  u32 face = rowC;
  if (hover && !sel) face = MixColor(face, kAWhite, 0.2f);
  float fl = Clamp(flash, 0.f, 1.f);
  if (fl > 0.02f) face = MixColor(face, kAWhite, fl * 0.7f);
  Rect in = b.inset(1);
  Cham(cv, in, face);
  if (sel) cv.fill(in.inset(3), MixColor(0xFF23252E, rowC, fl > 0.02f ? fl * 0.5f : 0.f));
  else {
    cv.fill(Rect(in.x + 2, in.y, in.w - 4, 1), MixColor(face, kAWhite, 0.4f));   // a light top edge
    cv.fill(Rect(in.x + 1, in.b() - 2, in.w - 2, 1), MixColor(face, kInk, 0.3f));   // a hard shade along the foot
    cv.fill(Rect(in.x + 2, in.b() - 1, in.w - 4, 1), MixColor(face, kInk, 0.3f));
    if (strip) {   // (the same place the squares are drawn at)
      int ls = Clamp((r.w - 8) / 8, 4, 8);
      int sx0 = r.x + Max(5, (r.w - (8 * ls - 1)) / 2);   // (where the squares start)
      int x0 = Min(in.x + 2, sx0 - 1), x1 = Min(in.r(), Max(in.r() - 2, sx0 + 8 * ls));
      cv.fill(Rect(x0, r.b() - ls - 3, x1 - x0, ls + 1), 0xFF23252E);   // (9.96: across the whole pad at any window size - it sat in the middle of a large pad)
    }
  }
}

// 10.22: a pad of the pad bank, backlit (the sealed mockup): paper (Arcade) or asphalt (Arcade Dark) with a soft glow of its
// colour from inside - brighter when loaded, when hit and when selected; the selected pad framed in its colour; the layer
// squares' tray along its foot as before. rowC is the pad's own colour; empty: no sound on it (a faint glow). Returns the
// ink for its name: dark on a light glow, light on a dark one
u32 ArcadePadLit(Canvas& cv, Rect r, u32 rowC, bool sel, bool hover, float flash, bool strip, bool empty) {
  if (r.w < 10 || r.h < 10) { cv.fill(r, rowC); return Col.decorDark ? 0xFFE9E5D9 : kInk; }
  Rect b(r.x, r.y, r.w - 2, r.h - 1);
  Cham(cv, Rect(b.x + 2, b.y + 1, b.w, b.h), kInk);   // the hard shadow
  Cham(cv, b, kInk);
  u32 base = Col.decorDark ? 0xFF33353F : 0xFFC9C6BC;
  if (hover) base = MixColor(base, kAWhite, 0.12f);
  Rect in = b.inset(1);
  const float fl = Clamp(flash, 0.f, 1.f);
  const int ls = Clamp((r.w - 8) / 8, 4, 8), trayY = r.b() - ls - 3;
  Cham(cv, in, sel ? rowC : base);                                   // (the selected pad: a frame of its colour)
  Rect g = sel ? in.inset(2) : in;
  const int fh = Max(1, (strip ? trayY : in.b()) - in.y), gh = Max(1, fh - (g.y - in.y));   // the glow over the face above the tray
  const float tc = ((empty ? 0.14f : 0.50f) + 0.18f * fl + (sel ? 0.15f : 0.f)) * (Col.decorDark ? 0.95f : 1.f);
  const float te = (empty ? 0.05f : 0.08f) * (Col.decorDark ? 0.95f : 1.f);
  // (its middle where the face's middle is - x, y from g's corner; the size as the mockup's 68 x 33 face: 30 x 15)
  const float cx = (in.w - 1) * 0.5f - (g.x - in.x), cy = fh * 17.f / 33.f - (g.y - in.y), sx = in.w * 30.f / 68.f, sy = fh * 15.f / 33.f;
  float ex[256];   // (the glow's sideways falloff, once per column)
  const int gw = Min(g.w, 256);
  for (int x = 0; x < gw; x++) { float gx = (x - cx) / sx; ex[x] = expf(-gx * gx); }
  for (int y = 0; y < Min(gh, g.h); y++) {
    const float gy = (y - cy) / sy, ey = expf(-gy * gy);
    int x = 0;
    while (x < gw) {   // runs of the same colour in one fill
      auto at = [&](int xx) { return MixColor(base, rowC, te + tc * ey * ex[xx]); };
      u32 c = at(x);
      int x2 = x + 1;
      while (x2 < gw && at(x2) == c) x2++;
      cv.fill(Rect(g.x + x, g.y + y, x2 - x, 1), c);
      x = x2;
    }
  }
  if (!strip) {   // (no tray: a hard shade along the foot, as the stickers)
    if (!sel) {
      cv.fill(Rect(in.x + 1, in.b() - 2, in.w - 2, 1), MixColor(base, kInk, 0.3f));
      cv.fill(Rect(in.x + 2, in.b() - 1, in.w - 4, 1), MixColor(base, kInk, 0.3f));
    }
  } else {   // (the foot's shade, then the tray over it - as the mockup; the selected pad's frame closed under the tray)
    if (!sel) cv.fill(Rect(in.x + 1, in.b() - 2, in.w - 2, 2), MixColor(base, kInk, 0.3f));
    int sx0 = r.x + Max(5, (r.w - (8 * ls - 1)) / 2);
    int x0 = Min(g.x + 2, sx0 - 1), x1 = Min(g.r(), Max(g.r() - 2, sx0 + 8 * ls));
    cv.fill(Rect(x0, trayY, x1 - x0, Min(ls + 1, (sel ? g.b() : in.b()) - trayY)), 0xFF23252E);
  }
  const u32 mid = MixColor(base, rowC, te + tc);   // (the name sits on the glow's middle)
  const float lum = (0.2126f * ((mid >> 16) & 255) + 0.7152f * ((mid >> 8) & 255) + 0.0722f * (mid & 255)) / 255.f;
  return lum < (Col.decorDark ? 0.5f : 0.42f) ? 0xFFE9E5D9 : kInk;   // (Arcade Dark: dark names only on the brightest glows - the glow fades at the sides)
}

// an envelope slider: a dark slot, the level as a gauge in the pad's colour with a light tip, a white sticker handle
void ArcadeSlider(Canvas& cv, Rect r, float n, bool lit, u32 c) {
  cv.fill(r, kInk);
  cv.fill(r.inset(1), 0xFF23252E);
  if (n < 0) return;
  float fhy = r.b() - 7 - n * (r.h - 14);
  int hy = (int)floorf(fhy + 0.5f);
  if (hy + 3 < r.b() - 1) {
    cv.fill(Rect(r.x + 1, hy + 3, r.w - 2, r.b() - 1 - (hy + 3)), c);
    cv.fill(Rect(r.x + 1, hy + 3, r.w - 2, Min(5, r.b() - 1 - (hy + 3))), MixColor(c, kAWhite, 0.5f));
    cv.fill(Rect(r.x + 1, hy + 3, 2, r.b() - 1 - (hy + 3)), MixColor(c, kAWhite, 0.25f));
  }
  Rect h(r.x - 1, hy - 3, r.w + 2, 7);
  cv.fill(Rect(h.x + 1, h.y + 1, h.w, h.h), kInk);
  cv.fill(h, kInk);
  cv.fill(h.inset(1), lit ? kAWhite : 0xFFCDCAC1);
  cv.fill(Rect(h.x + 1, h.b() - 3, h.w - 2, 2), lit ? 0xFFFFC400 : 0xFFA9A59B);
}

// a section header: a HUD tag - two slanted yellow flashes at its left end and its right end cut on the slant
void ArcadeHead(Canvas& cv, Rect r) {
  u32 bg = Col.panel;
  cv.tri((float)r.r() - 9, (float)r.y, (float)r.r(), (float)r.y, (float)r.r(), (float)r.b(), bg);
  cv.fill(Rect(r.x, r.b() - 2, r.w - 1, 2), MixColor(Col.sectionHead, kInk, 0.35f));
  if (r.w >= 60) {
    Slant(cv, r.x + 4.f, (float)r.y + 3, r.x + 8.f, (float)r.b() - 4, 5.f, 0xFFFFC400);
    Slant(cv, r.x + 11.f, (float)r.y + 3, r.x + 13.f, (float)r.b() - 4, 5.f, 0xFFFFC400);
  }
}

// the selected tab: its ends cut on the slant
void ArcadeTab(Canvas& cv, Rect r) {
  u32 bg = Col.tabBg;
  cv.tri((float)r.x, (float)r.y, r.x + 7.f, (float)r.y, (float)r.x, (float)r.b(), bg);
  cv.tri((float)r.r(), (float)r.b(), r.r() - 7.f, (float)r.b(), (float)r.r(), (float)r.y, bg);
}

// a menu / pop-up panel: an ink frame and a hard shadow
void ArcadePop(Canvas& cv, Rect r) {
  cv.fill(Rect(r.r(), r.y + 4, 4, r.h), kInk);
  cv.fill(Rect(r.x + 4, r.b(), r.w - 4, 4), kInk);
  cv.frame(r, kInk);
  cv.frame(r.inset(1), kInk);
}

// a fixed halftone: dots on a 45-degree screen that shrink away from (ox, oy) over 'reach' px
static void Halftone(Canvas& cv, Rect area, float ox, float oy, float reach, float pitch, u32 c) {
  cv.pushClip(area);
  int row = 0;
  for (float y = area.y - pitch; y < area.b() + pitch; y += pitch * 0.5f, row++)
    for (float x = area.x - pitch + (row & 1 ? pitch * 0.5f : 0.f); x < area.r() + pitch; x += pitch) {
      float dx = x - ox, dy = (y - oy) * 1.6f;
      float d = sqrtf(dx * dx + dy * dy) / reach;
      if (d >= 1.f) continue;
      float rad = pitch * 0.36f * (1.f - d);
      if (rad > 0.45f) cv.circle(x, y, rad, c);
    }
  cv.popClip();
}

// the top bar: a comic-book sky - halftone clouds of a lighter blue rising from its foot, an ink and yellow kerb under it
// (Heat uses it too: its own dark top colour gives a dark halftone strip, and the kerb line is its ember accent)
void ArcadeTopBar(Canvas& cv, Rect r) {
  KeptDraw(cv, r, 0, Col.topBg, [&]() {
    u32 hi = MixColor(Col.topBg, 0xFFFFFFFF, 0.28f), lo = MixColor(Col.topBg, kInk, 0.22f);
    cv.fill(r, Col.topBg);
    Halftone(cv, r, r.x + r.w * 0.26f, (float)r.b() + 6, 210.f, 9.f, hi);
    Halftone(cv, r, r.x + r.w * 0.74f, (float)r.b() + 6, 260.f, 9.f, hi);
    Halftone(cv, r, (float)r.x - 10, (float)r.y - 6, 150.f, 9.f, lo);
    Halftone(cv, r, (float)r.r() + 10, (float)r.y - 6, 190.f, 9.f, lo);
    cv.fill(Rect(r.x, r.b() - 4, r.w, 2), Col.decor == DECOR_HEAT ? Col.accent : 0xFFFFC400);
    cv.fill(Rect(r.x, r.b() - 2, r.w, 2), kInk);
  });
}

// the play position on the ruler: a tomato arrow pointing down at the step
void ArcadePlayArrow(Canvas& cv, int cx, int y0, int y1, int xMin, int xMax) {
  if (cx < xMin + 6 || cx > xMax - 6) return;
  float x = (float)cx, t = (float)y0 + 1, b = (float)y1 - 1, m = b - 6.5f;
  u32 red = 0xFFFF4B3A;
  cv.fill(Rect(cx - 4, y0 + 1, 8, (int)(m - t) + 1), kInk);
  cv.tri(x - 8.f, m - 1, x + 8.f, m - 1, x, b + 1.5f, kInk);
  cv.fill(Rect(cx - 2, y0 + 2, 4, (int)(m - t)), red);
  cv.tri(x - 5.2f, m + 0.2f, x + 5.2f, m + 0.2f, x, b - 0.6f, red);
}

// a knob: a cel-shaded cap (flat face, a hard crescent of shade, ink outline, a hard shadow) with a fat pointer; large
// knobs sit in a dark track ring that carries the value arc
static void KnobPaint(Canvas& cv, float cx, float cy, int size, float an, float af, u32 face, u32 shade, u32 arcC, u32 track, bool arcOn, bool quiet) {
  float R = size * 0.5f;
  bool big = size >= 24;
  float rc = big ? R * 0.70f : R - 0.5f;   // the cap
  if (big) {
    cv.ring(cx, cy, R - 2.f, 3.f, track);
    if (arcOn && !quiet && fabsf(an - af) > 0.01f) cv.arc(cx, cy, R - 2.f, 3.f, Min(af, an), Max(af, an), arcC);
  } else if (arcOn && !quiet && fabsf(an - af) > 0.01f) cv.arc(cx, cy, R + 1.5f, 1.5f, Min(af, an), Max(af, an) + 0.02f, arcC);
  if (big) cv.circle(cx + 1.2f, cy + 1.6f, rc, kInk);   // the hard shadow
  cv.circle(cx, cy, rc, kInk);
  float rf = rc - (big ? 1.4f : 1.2f);
  cv.circle(cx, cy, rf, shade);
  cv.circle(cx - rf * 0.12f, cy - rf * 0.14f, rf * 0.86f, face);
  if (quiet) { cv.circle(cx, cy, Max(1.5f, rf * 0.28f), kInk); return; }
  float ux = sinf(an), uy = -cosf(an);
  float t = big ? Max(2.2f, size * 0.075f) : 2.f;
  cv.line(cx + ux * rf * 0.18f, cy + uy * rf * 0.18f, cx + ux * (rf - 0.5f), cy + uy * (rf - 0.5f), t, kInk);
}
// knobs are painted once per look and kept as small pictures (PicCached in gui.cpp): a frame then only copies them
static u32 FB(float f) { u32 u; memcpy(&u, &f, 4); return u; }
struct AKnob { int size; float an, af; u32 face, shade, arcC, track; bool arcOn, quiet; };
static void AKnobPaint(Canvas& t, float cx, float cy, void* ud) {
  const AKnob& a = *(const AKnob*)ud;
  KnobPaint(t, cx, cy, a.size, a.an, a.af, a.face, a.shade, a.arcC, a.track, a.arcOn, a.quiet);
}
void ArcadeKnob(Canvas& cv, float cx, float cy, int size, float n, float from, float hv, bool act, bool arcOn, bool quiet) {
  const float kPiA = 3.14159265f;
  const float a0 = -kPiA * 0.75f, a1 = kPiA * 0.75f;
  AKnob a;
  a.size = size; a.an = a0 + (a1 - a0) * n; a.af = a0 + (a1 - a0) * from;
  a.face = Col.knobBody;
  if (hv > 0.f) a.face = MixColor(a.face, kAWhite, 0.5f * hv);
  a.shade = MixColor(Col.knobBody, kInk, 0.26f);
  a.arcC = act ? Col.accentHi : Col.accent;
  a.track = Col.knobTrack; a.arcOn = arcOn; a.quiet = quiet;
  bool arc = arcOn && !quiet && fabsf(a.an - a.af) > 0.01f;
  u32 key[9] = {(u32)size | (arc ? 0x10000u : 0) | (quiet ? 0x20000u : 0) | 0x41000000u, quiet ? 0 : FB(a.an), arc ? FB(a.af) : 0, a.face, arc ? a.arcC : 0,
                a.track, a.shade, 0, 0};
  PicCached(cv, cx, cy, size * 0.5f + 4.f, key, AKnobPaint, &a);
}

// a graph lane's bar: outlined, with a light tip
void ArcadeLaneBar(Canvas& cv, Rect r, u32 c) {
  if (r.w < 5 || r.h < 4) { cv.fill(r, c); return; }
  cv.fill(r, kInk);
  Rect in = r.inset(1);
  cv.fill(in, c);
  cv.fill(Rect(in.x, in.y, in.w, Min(4, in.h)), MixColor(c, kAWhite, 0.5f));
  cv.fill(Rect(in.x, in.y, 2, in.h), MixColor(c, kAWhite, 0.25f));
}

// a stepped graph's block (Octave, Coarse Pitch, Repeats, Force Layer): a small outlined chip with a light top row; the
// chips of a stack share their ink lines
void ArcadeLaneBlock(Canvas& cv, Rect r, u32 c) {
  if (r.w < 5 || r.h < 3) { cv.fill(r, c); return; }
  cv.fill(Rect(r.x, r.y - 1, r.w, r.h + 2), kInk);
  cv.fill(Rect(r.x + 1, r.y, r.w - 2, r.h), c);
  cv.fill(Rect(r.x + 1, r.y, r.w - 2, 1), MixColor(c, kAWhite, 0.5f));
  cv.fill(Rect(r.x + 1, r.y, 2, r.h), MixColor(c, kAWhite, 0.25f));
}
// Reverse: an arrow head pointing left - outlined, with a hard shadow (an empty step's: flat)
void ArcadeRevTri(Canvas& cv, int xl, int xr, int mid, int half, u32 c, bool hit) {
  float l = (float)xl, r = (float)xr + 1, m = mid + 0.5f, h = (float)half + 0.5f;
  if (!hit) { cv.tri(l, m, r, m - h, r, m + h, c); return; }
  cv.tri(l + 2, m + 2, r + 2, m - h + 2, r + 2, m + h + 2, WithA(kInk, 0x90));
  cv.tri(l - 2.5f, m, r + 1.2f, m - h - 2.2f, r + 1.2f, m + h + 2.2f, kInk);
  cv.tri(l, m, r, m - h, r, m + h, c);
  const float e = Min(9.f, (r - l) * 0.24f);   // (10.3: the triangle narrows with the step)
  cv.tri(l + e, m, r, m - h + 4.5f, r, m - h, MixColor(c, kAWhite, 0.5f));   // a light upper edge
  cv.tri(l, m, l + e, m, r, m - h, MixColor(c, kAWhite, 0.5f));
}

// a large tile (a scene): a sticker - ink outline, hard shadow, a light top edge; 'foot': a coloured bar along its foot
void ArcadeTile(Canvas& cv, Rect r, u32 c, u32 foot) {
  Rect b(r.x, r.y, r.w - 2, r.h - 2);
  Cham(cv, Rect(b.x + 2, b.y + 2, b.w, b.h), kInk);
  Cham(cv, b, kInk);
  Rect in = b.inset(1);
  Cham(cv, in, c);
  cv.fill(Rect(in.x + 2, in.y, in.w - 4, 1), MixColor(c, kAWhite, 0.4f));
  if (foot) cv.fill(Rect(in.x + 1, in.b() - 5, in.w - 2, 4), foot);
  else { cv.fill(Rect(in.x + 1, in.b() - 2, in.w - 2, 1), MixColor(c, kInk, 0.3f)); cv.fill(Rect(in.x + 2, in.b() - 1, in.w - 4, 1), MixColor(c, kInk, 0.3f)); }
}

// a bar of the HUD: slanted, outlined, with a lighter tip
static void HudBar(Canvas& cv, float x, float y, float w, float h, u32 c, u32 tip) {
  float k = h * 0.45f;
  Slant(cv, x + 3, y + 3, x + w + 3, y + h + 3, k, WithA(kInk, 0xB0));
  Slant(cv, x, y, x + w, y + h, k, kInk);
  float ik = k * (h - 4) / h;
  Slant(cv, x + 3.f, y + 2, x + w - 2.4f, y + h - 2, ik, c);
  Slant(cv, x + w - 2.4f - w * 0.16f, y + 2, x + w - 2.4f, y + h - 2, ik, tip);
}

// the empty sound display: a poster - halftone bursts in two corners and three gauge bars across the middle
void ArcadeEmptyWave(Canvas& cv, Rect r) {
  KeptDraw(cv, r, 1, 0x57415646u, [&]() {
  cv.fill(r, 0xFF23252E);
  Halftone(cv, r, (float)r.x - 20, (float)r.b() + 10, 420.f, 12.f, 0xFF34363F);
  Halftone(cv, r, (float)r.r() + 20, (float)r.y - 10, 480.f, 12.f, 0xFF15706B);
  cv.pushClip(r);
  float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f, u = Clamp(r.h / 146.f, 0.7f, 1.6f);
  HudBar(cv, cx - 230 * u, cy - 36 * u, 300 * u, 18 * u, 0xFF22D3C5, 0xFF9AF0E8);
  HudBar(cv, cx - 190 * u, cy - 9 * u, 420 * u, 22 * u, 0xFFFF9A1F, 0xFFFFC400);
  HudBar(cv, cx - 120 * u, cy + 22 * u, 250 * u, 14 * u, 0xFFCDCAC1, kAWhite);
  cv.popClip();
  });
}

// a mixer fader: a dark slot with an ink frame; under the handle the level as a gauge in the channel's colour (a light
// tip under the handle); the 6 px rail at its right (where a modulation depth is drawn) a paler slot
void ArcadeFaderSlot(Canvas& cv, Rect slot, int hy, bool enabled, bool thin, u32 c) {
  if (thin) {   // the aux / master fader: a 5 px slot
    Rect s(slot.x - 1, slot.y, slot.w + 2, slot.h);
    cv.fill(s, kInk);
    cv.fill(s.inset(1), 0xFF23252E);
    if (enabled && hy < s.b() - 1) { cv.fill(Rect(s.x + 1, hy, s.w - 2, s.b() - 1 - hy), c); cv.fill(Rect(s.x + 1, hy, s.w - 2, Min(6, s.b() - 1 - hy)), MixColor(c, kAWhite, 0.5f)); }
    return;
  }
  Rect track(slot.x, slot.y, slot.w - 6, slot.h), rail(slot.r() - 6, slot.y, 6, slot.h);
  cv.fill(slot, kInk);
  if (!enabled) { cv.fill(slot.inset(1), 0xFF4B4E5B); return; }   // an empty layer's fader: one flat slot, no handle
  cv.fill(Rect(track.x + 1, track.y + 1, track.w - 1, track.h - 2), 0xFF23252E);
  cv.fill(Rect(rail.x + 1, rail.y + 1, rail.w - 2, rail.h - 2), 0xFF4B4E5B);
  if (hy < track.b() - 1) {
    Rect f(track.x + 1, hy, track.w - 1, track.b() - 1 - hy);
    cv.fill(f, c);
    cv.fill(Rect(f.x, f.y, f.w, Min(6, f.h)), MixColor(c, kAWhite, 0.5f));
    cv.fill(Rect(f.x, f.y, 2, f.h), MixColor(c, kAWhite, 0.25f));
    cv.fill(Rect(f.r() - 2, f.y, 2, f.h), MixColor(c, kInk, 0.28f));
  }
}
// its handle: a white sticker cap with an ink grip line (yellow foot while held / under the mouse)
void ArcadeFaderHandle(Canvas& cv, Rect slot, int hy, bool lit, bool thin) {
  Rect h = thin ? Rect(slot.x - 5, hy - 4, slot.w + 10, 9) : Rect(slot.x - 2, hy - 5, slot.w - 6 + 4, 11);
  cv.fill(Rect(h.x + 1, h.y + 2, h.w, h.h), kInk);   // the hard shadow
  cv.fill(h, kInk);
  cv.fill(h.inset(1), lit ? kAWhite : 0xFFCDCAC1);
  cv.fill(Rect(h.x + 1, h.b() - 3, h.w - 2, 2), lit ? 0xFFFFC400 : 0xFFA9A59B);
  cv.fill(Rect(h.x + 3, h.y + h.h / 2 - 1, h.w - 6, 1), kInk);
}

// the sheet hanging from the window's top edge (Preferences, About): paper with an ink frame, a hard shadow and the top
// bar's yellow kerb along its foot
void ArcadeSheet(Canvas& cv, Rect pr) {
  cv.fill(Rect(pr.x + 5, pr.y - 20, pr.w, pr.h + 25), 0xB014151C);   // the hard shadow
  cv.fill(Rect(pr.x, pr.y - 20, pr.w, pr.h + 20), kInk);
  cv.fill(Rect(pr.x + 2, pr.y - 20, pr.w - 4, pr.h + 18), ArDk(0xFFCDCAC1, 0xFF2C2E36));   // (10.22, Arcade Dark: asphalt)
  cv.fill(Rect(pr.x + 2, pr.b() - 7, pr.w - 4, 3), 0xFFFFC400);
  cv.fill(Rect(pr.x + 2, pr.b() - 4, pr.w - 4, 2), kInk);
}
// a dialog box: a paper sticker - ink frame, hard shadow; with a title: an ink title tag across its top
void ArcadeDialog(Canvas& cv, Rect box, bool title) {
  cv.fill(Rect(box.x + 5, box.y + 5, box.w, box.h), 0xB014151C);
  cv.fill(box, kInk);
  cv.fill(box.inset(2), ArDk(0xFFCDCAC1, 0xFF2C2E36));   // (10.22, Arcade Dark: asphalt)
  if (title) {   // the title: an ink tag across the top with the section tags' two yellow slashes
    cv.fill(Rect(box.x + 2, box.y + 2, box.w - 4, 28), 0xFF23252E);
    cv.fill(Rect(box.x + 2, box.y + 30, box.w - 4, 2), kInk);
    Slant(cv, box.x + 10.f, box.y + 8.f, box.x + 14.f, box.y + 24.f, 5.f, 0xFFFFC400);
    Slant(cv, box.x + 17.f, box.y + 8.f, box.x + 19.f, box.y + 24.f, 5.f, 0xFFFFC400);
  }
}
