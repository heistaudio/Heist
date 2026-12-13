// 9.95: the Heat skin's own extra drawing (Col.decor == DECOR_HEAT) - "the harder the hit, the hotter it glows".
// Matte black hardware in a dark room: nothing is coloured by name, only by HEAT (level, velocity, activity). A thing that is
// on is lit from underneath; a thing that is loud burns from a dark ember at its foot to white-hot at its top.
// Paint only: nothing here moves or sizes a control, and nothing animates on its own.
#include "gui.h"
#include <string.h>

static const float kPiH = 3.14159265f;
static const u32 kHBlack = 0xFF000000, kHSteel = 0xFF3A3A3F, kHBone = 0xFFF2EFEB, kHHot = 0xFFFFF0C8, kHOrange = 0xFFFF8A1F;
static inline bool IsEmber(u32 c) { return ((c >> 16) & 255) > 150 && ((c >> 8) & 255) < 110 && (c & 255) < 110; }

// ---------------------------------------------------------------------------------------------------------------------
// the heat scale, events, lane bars, pads and knobs
static u32 FB(float f) { u32 u; memcpy(&u, &f, 4); return u; }

u32 HeatCol(float t) {   // 0 = a dark ember .. 1 = white-hot
  static const u32 st[5] = {0xFF3A0C08, 0xFF8A160E, 0xFFE0281C, 0xFFFF8A1F, 0xFFFFF0C8};
  if (!(t > 0.f)) t = 0.f;   // (NaN too)
  t = Clamp(t, 0.f, 1.f) * 4.f;
  int i = Min(3, (int)t);
  return MixColor(st[i], st[i + 1], t - i);
}
void HeatNote(Canvas& cv, Rect r, int vel) {   // (vel < 0: selected)
  if (r.w < 3 || r.h < 2) return;
  float t = vel < 0 ? 1.f : powf(Clamp((vel - 1) / 126.f, 0.f, 1.f), 1.3f);
  u32 c = vel < 0 ? 0xFFFFFFFF : HeatCol(t);
  if (t > 0.4f) {   // the glow
    float g = (t - 0.4f) / 0.6f;
    u32 gc = vel < 0 ? 0xFFFF6A5A : HeatCol(t * 0.8f);
    cv.rrect(r.inset(-3), 4, WithA(gc, (int)(34 * g)));
    cv.rrect(r.inset(-2), 3, WithA(gc, (int)(60 * g)));
    cv.rrect(r.inset(-1), 3, WithA(gc, (int)(110 * g)));
  }
  cv.rrect(r, 2, c);
  if (r.h >= 5) cv.fill(Rect(r.x + 2, r.y + 1, r.w - 4, 1), MixColor(c, 0xFFFFFFFF, 0.35f));
}
void HeatPad(Canvas& cv, Rect r, bool sel, bool hover, float flash, bool loaded) {
  u32 base = sel ? 0xFF2A0C0A : hover ? 0xFF222225 : 0xFF19191B;
  cv.rrect(r, 4, 0xFF000000);
  cv.rrect(r.inset(1), 3, base);
  cv.fill(Rect(r.x + 3, r.y + 1, r.w - 6, 1), 0xFF333338);   // a matte top edge
  float glow = Max(sel ? 1.f : loaded ? 0.6f : 0.f, Clamp(flash, 0.f, 1.f));
  if (glow > 0.f) {   // light bleeding up from under the pad
    int gh = Min(r.h - 3, 8 + (int)(glow * (r.h - 6)));
    for (int k = 0; k < gh; k++) {
      float f = 1.f - (float)k / gh;
      cv.fill(Rect(r.x + 2, r.b() - 2 - k, r.w - 4, 1), WithA(HeatCol(0.35f + 0.6f * glow * f), (int)(255 * f * sqrtf(f) * Min(1.f, glow + 0.25f))));
    }
    cv.fill(Rect(r.x + 2, r.b() - 3, r.w - 4, 2), HeatCol(0.45f + 0.55f * glow));
  }
}
struct HKnob { int size; float an, af; float hv; bool arc, quiet; };
static void HKnobPaint(Canvas& cv, float cx, float cy, void* ud) {
  const HKnob& a = *(const HKnob*)ud;
  float R = a.size * 0.5f;
  bool big = a.size >= 24;
  float rc = big ? R * 0.70f : R - 0.5f;
  if (big) {
    cv.ring(cx, cy, R - 2.f, 3.f, 0xFF000000);
    if (a.arc) { cv.arc(cx, cy, R - 2.f, 5.f, Min(a.af, a.an), Max(a.af, a.an), 0x50E0281C); cv.arc(cx, cy, R - 2.f, 2.4f, Min(a.af, a.an), Max(a.af, a.an), 0xFFFF4A2A); }
  } else if (a.arc) cv.arc(cx, cy, R + 1.5f, 1.6f, Min(a.af, a.an), Max(a.af, a.an) + 0.02f, 0xFFFF4A2A);
  cv.circle(cx, cy + 1.2f, rc, 0xFF000000);
  for (int k = 0; k < 6; k++)   // machined metal: light from above
    cv.circle(cx, cy - k * 0.25f, rc - k * (rc * 0.07f), MixColor(0xFF2E2E32, 0xFF8E8E96, (k / 5.f) * (0.55f + 0.45f * a.hv)));
  cv.circle(cx, cy, rc * 0.62f, 0xFF3A3A3F);
  if (a.quiet) return;
  float ux = sinf(a.an), uy = -cosf(a.an);
  cv.line(cx + ux * rc * 0.25f, cy + uy * rc * 0.25f, cx + ux * (rc - 1.f), cy + uy * (rc - 1.f), big ? 2.2f : 1.8f, 0xFFFF5A3A);
}
void HeatKnob(Canvas& cv, float cx, float cy, int size, float n, float from, float hv, bool arcOn, bool quiet) {
  const float a0 = -3.14159265f * 0.75f, a1 = 3.14159265f * 0.75f;
  HKnob a; a.size = size; a.an = a0 + (a1 - a0) * n; a.af = a0 + (a1 - a0) * from; a.hv = hv; a.quiet = quiet;
  a.arc = arcOn && !quiet && fabsf(a.an - a.af) > 0.01f;
  u32 key[9] = {(u32)size | (a.arc ? 0x10000u : 0) | (quiet ? 0x20000u : 0) | 0x48000000u, quiet ? 0 : FB(a.an), a.arc ? FB(a.af) : 0, FB(hv), 0, 0, 0, 0, 0};
  PicCached(cv, cx, cy, size * 0.5f + 4.f, key, HKnobPaint, &a);
}
void HeatBar(Canvas& cv, Rect r, int full) {   // a level bar: a burn - dark at the foot, hot at the top (full: the lane's height)
  for (int y = r.y; y < r.b(); y++) {
    float t = 1.f - (float)(y - (r.b() - full)) / Max(1, full);
    cv.fill(Rect(r.x, y, r.w, 1), HeatCol(0.12f + 0.88f * t * t));
  }
  if (r.h > 2) cv.fill(Rect(r.x, r.y, r.w, 1), MixColor(HeatCol(1.f - (float)(r.y - (r.b() - full)) / Max(1, full)), 0xFFFFFFFF, 0.5f));
}


// a control's tile (button, drop-down, number box): matte, corners cut by a pixel, a faint lit top edge. A tile that is ON
// (ember red) is lit from underneath: a hot line along its foot
void HeatTile(Canvas& cv, Rect r, u32 c) {
  if (r.w < 3 || r.h < 3) { cv.fill(r, c); return; }
  cv.fill(Rect(r.x + 1, r.y, r.w - 2, 1), MixColor(c, 0xFFFFFFFF, IsEmber(c) ? 0.16f : 0.07f));
  cv.fill(Rect(r.x, r.y + 1, r.w, r.h - 2), c);
  cv.fill(Rect(r.x + 1, r.b() - 1, r.w - 2, 1), IsEmber(c) ? kHOrange : MixColor(c, kHBlack, 0.3f));
  if (IsEmber(c) && r.h >= 12) cv.fill(Rect(r.x, r.b() - 2, r.w, 1), MixColor(c, kHOrange, 0.45f));
}

// a floating plate (menus, drop-down lists): near black, a steel edge, an ember line across its top
void HeatPop(Canvas& cv, Rect r) {
  cv.frame(r, kHSteel);
  cv.fill(Rect(r.x + 1, r.y + 1, r.w - 2, 1), 0xFFD2281E);
}

// an event that makes no sound (its track muted, or another soloed): gone cold - a dark ash block with a grey edge, no glow
void HeatGhost(Canvas& cv, Rect r) {
  if (r.w < 3 || r.h < 2) return;
  cv.rrect(r, 2, 0xFF4A4A50);
  if (r.w > 4 && r.h > 2) cv.fill(Rect(r.x + 1, r.y + 1, r.w - 2, r.h - 2), 0xFF151517);
}
// a selected event keeps its heat and stands in a bone-white box (a black gap between the two)
void HeatSelNote(Canvas& cv, Rect r, int vel) {
  if (r.w < 3 || r.h < 2) return;
  cv.rrect(r.inset(-2), 3, kHBone);
  cv.rrect(r.inset(-1), 2, kHBlack);
  float t = powf(Clamp((vel - 1) / 126.f, 0.f, 1.f), 1.3f);
  u32 c = HeatCol(t);
  cv.rrect(r, 2, c);
  if (r.h >= 5) cv.fill(Rect(r.x + 2, r.y + 1, r.w - 4, 1), MixColor(c, 0xFFFFFFFF, 0.35f));
}

// the padlock: cold steel on a black badge. Locked = closed, bone white, an ember keyhole (the one warm point: "sealed").
// Open (the shackle swung up to the right, a grey outline body) = the offer to lock, shown on a pad under the mouse.
//   (cx, cy): the middle of the body's top edge;  s: 1 = 11 x 8 body (pads), 0 = 9 x 7 (grid rows, layer rows);  badge: a black tile behind it
void HeatLock(Canvas& cv, float cx, float cy, int s, bool on, float alpha, bool badge) {
  const float bw = s ? 11.f : 9.f, bh = s ? 8.f : 7.f, sr = s ? 3.3f : 2.6f, th = s ? 2.f : 1.7f;
  if (badge) {
    Rect bd((int)lroundf(cx - bw * 0.5f) - 4 - (on ? 0 : 3), (int)lroundf(cy - sr * 2.f) - 3, (int)bw + 8 + (on ? 0 : 3), (int)(bh + sr * 2.f) + 7);   // (open: 3 px wider for the swung shackle, grown to the left so it stays on the pad)
    cv.rrect(bd, 3.f, WithA(kHBlack, (u8)((on ? 235 : 190) * alpha)));
    if (on) cv.fill(Rect(bd.x + 2, bd.b() - 1, bd.w - 4, 1), 0xFFD2281E);
  }
  const u32 ink = WithA(on ? kHBone : 0xFFB4B1AD, (u8)(255 * alpha));
  float sx = on ? cx : cx + sr, sy = on ? cy : cy - 1.5f;
  cv.arc(sx, sy - sr + 0.5f, sr, th, -kPiH * 0.5f, kPiH * 0.5f, ink);
  cv.fill(Rect((int)lroundf(sx - sr - th * 0.5f), (int)lroundf(sy - sr + 0.5f), (int)th, (int)(sr + (on ? 0.f : 1.5f))), ink);
  if (on) cv.fill(Rect((int)lroundf(sx + sr - th * 0.5f), (int)lroundf(sy - sr + 0.5f), (int)th, (int)sr), ink);
  Rect b((int)lroundf(cx - bw * 0.5f), (int)cy, (int)bw, (int)bh);
  if (on) {
    cv.rrect(b, 1.f, ink);
    cv.fill(Rect(b.x + b.w / 2 - 1, b.y + 2, 2, s ? 4 : 3), 0xFFE0281C);   // the keyhole: an ember
  } else {
    cv.rrect(b, 1.f, ink);
    cv.fill(Rect(b.x + 1, b.y + 1, b.w - 2, b.h - 2), WithA(kHBlack, (u8)(255 * alpha)));
  }
}

// a pattern key: a matte key; empty = a dim socket, a pattern with events = an ember burning in it, the current pattern = the
// key lit ember red with a white-hot point
void HeatKey(Canvas& cv, Rect r, u32 c, int state) {
  HeatTile(cv, r, c);
  float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
  if (state == 2) { cv.circle(cx, cy, 3.4f, 0x60FFF0C8); cv.circle(cx, cy, 2.4f, kHHot); }
  else if (state == 1) { cv.circle(cx, cy, 3.8f, 0x50E0281C); cv.circle(cx, cy, 2.6f, kHOrange); }
  else { cv.circle(cx, cy, 2.6f, 0xFF0B0B0C); cv.ring(cx, cy, 2.6f, 1.f, 0xFF55555C); }
}

// a level meter's bar: every row has the heat of its height - a dark ember at the foot, red, orange, white-hot at 0 dB
//   (x, y): the bar's top;  foot: the meter's foot;  full: the meter's whole height
void HeatMeter(Canvas& cv, int x, int y, int w, int foot, int full) {
  for (int yy = y; yy < foot; yy++) {
    float t = (float)(foot - yy) / Max(1, full);
    cv.fill(Rect(x, yy, w, 1), HeatCol(0.14f + 0.86f * t * sqrtf(t)));
  }
}
// the same lying down (the pad editor's pad / layer level bars):  full: the bar's whole width
void HeatMeterH(Canvas& cv, Rect r, int full) {
  for (int xx = r.x; xx < r.r(); xx++) {
    float t = (float)(xx - r.x) / Max(1, full);
    cv.fill(Rect(xx, r.y, 1, r.h), HeatCol(0.14f + 0.86f * t * sqrtf(t)));
  }
}

// a fader's slot: a black channel cut into the panel; under the handle the level burns - a dark ember at the foot, hotter the
// higher the fader stands (the top of the travel is white-hot); thin = the 5 px aux / master one
void HeatFaderSlot(Canvas& cv, Rect slot, int hy, bool enabled, bool thin) {
  if (thin) {
    Rect s(slot.x - 1, slot.y, slot.w + 2, slot.h);
    cv.fill(s, kHBlack); cv.frame(s, 0xFF2A2A2E);
    if (enabled && hy < s.b() - 1) HeatMeter(cv, s.x + 1, hy, s.w - 2, s.b() - 1, s.h - 2);
    return;
  }
  Rect track(slot.x, slot.y, slot.w - 6, slot.h), rail(slot.r() - 5, slot.y, 5, slot.h);
  if (!enabled) { cv.fill(track, 0xFF111113); cv.frame(track, 0xFF1E1E21); return; }   // an empty layer: a blank channel, no handle
  cv.fill(track, kHBlack); cv.frame(track, 0xFF2A2A2E);
  if (hy < track.b() - 1) HeatMeter(cv, track.x + 3, hy, track.w - 6, track.b() - 1, track.h - 2);
  cv.fill(Rect(rail.x + 1, rail.y + 2, 3, rail.h - 4), 0xFF0B0B0C);   // the rail the depth marks ride on
}
// its handle: a machined-metal cap with an ember line across it (under the mouse / held: the line white-hot)
void HeatFaderHandle(Canvas& cv, Rect slot, int hy, bool lit, bool thin) {
  Rect h = thin ? Rect(slot.x - 5, hy - 4, slot.w + 10, 9) : Rect(slot.x - 2, hy - 5, slot.w - 6 + 4, 11);
  cv.rrect(Rect(h.x - 1, h.y - 1, h.w + 2, h.h + 3), 2.f, 0xC0000000);
  for (int k = 0; k < h.h; k++) {
    float f = fabsf((k + 0.5f) / h.h - 0.38f) * 1.6f;
    cv.fill(Rect(h.x + (k == 0 || k == h.h - 1 ? 1 : 0), h.y + k, h.w - (k == 0 || k == h.h - 1 ? 2 : 0), 1), MixColor(lit ? 0xFFA6A6AE : 0xFF8E8E96, 0xFF2E2E32, Clamp(f, 0.f, 1.f)));
  }
  cv.fill(Rect(h.x + 1, h.y + h.h / 2, h.w - 2, 1), lit ? kHHot : 0xFFFF4A2A);
}

// an envelope slider (pad editor): a black slot, the level burning under a small metal cap. n < 0: no handle (nothing loaded)
void HeatSlider(Canvas& cv, Rect r, float n, bool lit) {
  cv.fill(r, kHBlack); cv.frame(r, 0xFF2A2A2E);
  if (n < 0) return;
  float fhy = r.b() - 7 - n * (r.h - 14);
  int hy = (int)floorf(fhy + 0.5f);
  if (hy + 3 < r.b() - 1) HeatMeter(cv, r.x + 5, hy + 3, r.w - 10, r.b() - 1, r.h - 2);
  Rect h(r.x - 1, hy - 4, r.w + 2, 9);
  cv.rrect(Rect(h.x - 1, h.y - 1, h.w + 2, h.h + 3), 2.f, 0xC0000000);
  for (int k = 0; k < h.h; k++) {
    float f = fabsf((k + 0.5f) / h.h - 0.38f) * 1.6f;
    cv.fill(Rect(h.x + (k == 0 || k == h.h - 1 ? 1 : 0), h.y + k, h.w - (k == 0 || k == h.h - 1 ? 2 : 0), 1), MixColor(lit ? 0xFFA6A6AE : 0xFF8E8E96, 0xFF2E2E32, Clamp(f, 0.f, 1.f)));
  }
  cv.fill(Rect(h.x + 1, h.y + h.h / 2, h.w - 2, 1), lit ? kHHot : 0xFFFF4A2A);
}

// light bleeding up from under a thing (a loaded pad, a stored scene, a lit header): glow 0 .. 1, over the lowest 'reach' rows
void HeatUnderGlow(Canvas& cv, Rect r, float glow, int reach) {
  if (glow <= 0.f) return;
  int gh = Min(r.h, reach);
  for (int k = 0; k < gh; k++) {
    float f = 1.f - (float)k / gh;
    cv.fill(Rect(r.x, r.b() - 1 - k, r.w, 1), WithA(HeatCol(0.35f + 0.6f * glow * f), (int)(255 * f * sqrtf(f) * Min(1.f, glow + 0.25f))));
  }
  cv.fill(Rect(r.x, r.b() - 2, r.w, 2), HeatCol(0.45f + 0.55f * glow));
}

// a tile of the Scenes page. Empty: a dead black slot. Stored: a matte slab lit from underneath (as a loaded pad).
// Selected (sel 0 .. 1): it burns - the whole face ember red over a white-hot foot. hv: under the mouse
void HeatSceneTile(Canvas& cv, Rect r, bool used, float sel, float hv) {
  cv.rrect(r, 4, kHBlack);
  Rect in = r.inset(1);
  if (!used) {
    cv.rrect(in, 3, MixColor(0xFF0C0C0D, 0xFF1E1E21, hv));
    cv.rrectStroke(r, 4, 1.f, sel > 0.5f ? 0xFFE0281C : 0xFF232326);
    return;
  }
  cv.rrect(in, 3, MixColor(MixColor(0xFF19191B, 0xFF26262A, hv), 0xFF8A160E, sel));
  cv.fill(Rect(r.x + 3, r.y + 1, r.w - 6, 1), MixColor(0xFF333338, 0xFFFF6A2A, sel));
  if (sel > 0.f) for (int k = 0; k < in.h - 2; k++) {   // the burn: red above, running to orange at the foot
    float t = (float)k / (in.h - 2);
    cv.fill(Rect(in.x + 1, in.y + 1 + k, in.w - 2, 1), WithA(HeatCol(0.34f + 0.3f * t * t * t), (int)(255 * sel)));
  }
  HeatUnderGlow(cv, Rect(r.x + 2, r.y + 2, r.w - 4, r.h - 3), 0.55f + 0.45f * sel, sel > 0.5f ? 14 : 22);
}

// a part on the Song page (its body, inside the black rim): a matte slab with an ember line along its top; selected: a
// bone-white box round a dark-red face; burning (the song is playing through it): red running to orange at its foot
void HeatPart(Canvas& cv, Rect r, bool sel, bool burn) {
  if (r.w < 2 || r.h < 3) return;
  if (burn) for (int k = 0; k < r.h; k++) { float t = (float)k / r.h; cv.fill(Rect(r.x, r.y + k, r.w, 1), HeatCol(0.30f + 0.36f * t * t)); }
  cv.fill(Rect(r.x, r.y, r.w, 2), burn ? kHHot : sel ? kHOrange : 0xFFD2281E);
  if (sel) cv.frame(r, kHBone);
}
// the play position on a ruler: a white-hot line in an orange haze, a small hot arrow on the ruler's top
void HeatPlayHead(Canvas& cv, int x, int y0, int yr, int y1) {
  cv.fill(Rect(x - 2, yr, 5, y1 - yr), 0x30FF6A2A);
  cv.fill(Rect(x - 1, yr, 3, y1 - yr), 0x60FF8A1F);
  cv.fill(Rect(x, y0 + 4, 1, y1 - y0 - 4), kHHot);
  if (cv.sc == 1.f) for (int k = 0; k < 5; k++) cv.fill(Rect(x - 5 + k, y0 + k, 11 - 2 * k, 1), k < 1 ? kHHot : kHOrange);
  else { cv.tri(x - 5.f, (float)y0, x + 6.f, (float)y0, x + 0.5f, y0 + 5.5f, kHOrange); cv.fill(Rect(x - 5, y0, 11, 1), kHHot); }
}

// a button of the pad modes (Chromatic, Velocity, Engine M+S, x0x): the pad's matte body, lit from underneath by 'glow'
//   kind: 0 = plain, 1 = the lit / selected one (a dark-red face), 2 = dead (nothing on it: outside the pattern, a blank
//   Engine M+S button), 3 = a shaded row (darker), 4 = cold (Mute on: ash white), 5 = burning alone (Solo on: orange)
void HeatModePad(Canvas& cv, Rect r, int kind, bool hover, float glow) {
  cv.rrect(r, 4, kHBlack);
  if (kind == 2) { cv.rrect(r.inset(1), 3, 0xFF0C0C0D); return; }
  if (kind == 4 || kind == 5) {
    u32 c = kind == 4 ? 0xFFE9E5DF : kHOrange;
    cv.rrect(r.inset(1), 3, hover ? MixColor(c, 0xFFFFFFFF, 0.25f) : c);
    cv.fill(Rect(r.x + 3, r.b() - 3, r.w - 6, 2), kind == 4 ? 0xFF8E8B87 : kHHot);
    return;
  }
  u32 base = kind == 1 ? 0xFF2A0C0A : kind == 3 ? 0xFF121214 : 0xFF19191B;
  if (hover) base = MixColor(base, 0xFFFFFFFF, 0.05f);
  cv.rrect(r.inset(1), 3, base);
  cv.fill(Rect(r.x + 3, r.y + 1, r.w - 6, 1), kind == 3 ? 0xFF26262A : 0xFF333338);
  if (kind == 1) glow = 1.f;
  if (glow > 0.f) {
    int gh = Min(r.h - 3, 8 + (int)(glow * (r.h - 6)));
    for (int k = 0; k < gh; k++) {
      float f = 1.f - (float)k / gh;
      cv.fill(Rect(r.x + 2, r.b() - 2 - k, r.w - 4, 1), WithA(HeatCol(0.35f + 0.6f * glow * f), (int)(255 * f * sqrtf(f) * Min(1.f, glow + 0.25f))));
    }
    cv.fill(Rect(r.x + 2, r.b() - 3, r.w - 4, 2), HeatCol(0.45f + 0.55f * glow));
  }
}

// a knob while a modulation source is armed: its own value arc goes out (the pointer still shows the value) and it wears a
// ring of ember dashes - "drop a depth here". A depth: an orange arc on that ring from the value to where the source takes
// it, a white-hot bead at its end
void HeatModKnob(Canvas& cv, float cx, float cy, int size, float n, float target, float hot) {
  const bool small = size < 24;
  HeatKnob(cv, cx, cy, size, n, n, hot, false, false);
  const float a0 = -kPiH * 0.75f, a1 = kPiH * 0.75f, mr = size * 0.5f + (small ? 3.5f : 3.f);
  const int nd = small ? 9 : 15;
  for (int k = 0; k < nd; k++) {
    float a = a0 + (a1 - a0) * k / (nd - 1);
    cv.arc(cx, cy, mr, small ? 1.4f : 1.6f, a - (small ? 0.09f : 0.055f), a + (small ? 0.09f : 0.055f), 0xFFA02A1E);
  }
  if (target >= 0.f && fabsf(target - n) > 0.002f) {
    float an = a0 + (a1 - a0) * n, at = a0 + (a1 - a0) * target;
    cv.arc(cx, cy, mr, small ? 4.6f : 5.4f, Min(an, at), Max(an, at), 0x48FF6A2A);
    cv.arc(cx, cy, mr, small ? 2.4f : 3.f, Min(an, at), Max(an, at), kHOrange);
    cv.circle(cx + sinf(at) * mr, cy - cosf(at) * mr, small ? 3.f : 3.6f, kHOrange);
    cv.circle(cx + sinf(at) * mr, cy - cosf(at) * mr, small ? 1.6f : 2.f, kHHot);
  }
}

// the sheet hanging from the window's top edge (Preferences, About): black glass over the darkened window - nearly opaque,
// a steel edge at its sides, an ember line along its foot (the top strip's own line, lower down)
void HeatSheet(Canvas& cv, Rect pr) {
  for (int k = 6; k >= 1; k--) cv.fill(Rect(pr.x - k, pr.y - 20, pr.w + 2 * k, pr.h + 20 + k), 0x18000000);
  cv.fill(Rect(pr.x, pr.y - 20, pr.w, pr.h + 20), 0xF2080809);
  cv.fill(Rect(pr.x, pr.y - 20, 1, pr.h + 20), kHSteel);
  cv.fill(Rect(pr.r() - 1, pr.y - 20, 1, pr.h + 20), kHSteel);
  cv.fill(Rect(pr.x, pr.b() - 2, pr.w, 2), 0xFFD2281E);
}
// a dialog box: a black plate with a steel edge; with a title: the title bar under an ember line, a hot point at its left
void HeatDialog(Canvas& cv, Rect box, bool title) {
  for (int k = 6; k >= 1; k--) cv.fill(Rect(box.x - k, box.y - k + 3, box.w + 2 * k, box.h + 2 * k), 0x16000000);
  cv.fill(box, 0xFF0C0C0D);
  cv.frame(box, kHSteel);
  if (title) {
    cv.fill(Rect(box.x + 1, box.y + 1, box.w - 2, 29), 0xFF19191B);
    cv.fill(Rect(box.x + 1, box.y + 1, box.w - 2, 2), 0xFFD2281E);
    cv.fill(Rect(box.x + 1, box.y + 30, box.w - 2, 1), kHBlack);
    cv.circle(box.x + 14.f, box.y + 16.f, 4.5f, 0x50E0281C);
    cv.circle(box.x + 14.f, box.y + 16.f, 2.8f, kHOrange);
  }
}
// a check box: a black socket with a steel rim; ticked: lit ember red (the tick, bone white, is the caller's)
void HeatCheck(Canvas& cv, Rect b, bool on, bool hover) {
  cv.rrect(b, 2.5f, on ? (hover ? 0xFFFF4A2A : 0xFFD2281E) : hover ? 0xFF7A1A14 : 0xFF55555C);
  if (!on) cv.rrect(b.inset(1), 2.f, kHBlack);
  else cv.fill(Rect(b.x + 2, b.b() - 2, b.w - 4, 1), kHOrange);
}

// the empty pad's display: the void - a cold trace across the middle (dashes of dead ember), nothing else
void HeatEmptyWave(Canvas& cv, Rect r) {
  int cy = r.y + r.h / 2;
  for (int x = r.x + 12; x < r.r() - 12; x += 10) cv.fill(Rect(x, cy, 5, 1), 0xFF3A0C08);
  cv.fill(Rect(r.x + r.w / 2 - 40, cy, 80, 1), 0xFF8A160E);
  cv.fill(Rect(r.x + r.w / 2 - 12, cy - 1, 24, 3), 0x40E0281C);
}
