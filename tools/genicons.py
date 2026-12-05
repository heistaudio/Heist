# Builds src/icons3d.h: the 3D-looking die and padlock pictures (10.64). Drawn here from shapes, 16x supersampled,
# stored at 1x and 3x (the canvas picks one by the UI size). Run: python3 tools/genicons.py
from PIL import Image, ImageDraw, ImageFilter
import numpy as np, os
D = os.path.dirname(os.path.abspath(__file__))
SS = 16
OUTLINE = (22, 24, 30)

def grad(size, mask, c0, c1, vertical=True):
    w, h = size
    t = np.linspace(0, 1, h if vertical else w)
    g = np.zeros((h, w, 4), np.uint8)
    for k in range(3):
        v = c0[k] + (c1[k] - c0[k]) * t
        g[:, :, k] = (v[:, None] if vertical else v[None, :]).astype(np.uint8)
    g[:, :, 3] = np.array(mask)
    return Image.fromarray(g, 'RGBA')

PIPS = {1: [(0, 0)], 2: [(-1, -1), (1, 1)], 3: [(-1, -1), (0, 0), (1, 1)], 4: [(-1, -1), (1, -1), (-1, 1), (1, 1)],
        5: [(0, 0), (-1, -1), (1, -1), (-1, 1), (1, 1)], 6: [(-1, -1), (1, -1), (-1, 0), (1, 0), (-1, 1), (1, 1)]}

def die_master(px, face, sides):
    """the die at px * SS, the front face showing `face`, a three-quarter view (top and right faces)"""
    S = px * SS
    im = Image.new('RGBA', (S, S), (0, 0, 0, 0))
    o = 0.24; d = o * 0.75
    fx0, fy0, fx1, fy1 = 0.06, 0.06 + d, 0.94 - d, 0.94
    F = [(fx0 * S, fy0 * S), (fx1 * S, fy0 * S), (fx1 * S, fy1 * S), (fx0 * S, fy1 * S)]
    T = [(fx0 * S, fy0 * S), ((fx0 + d) * S, (fy0 - d) * S), ((fx1 + d) * S, (fy0 - d) * S), (fx1 * S, fy0 * S)]
    R = [(fx1 * S, fy0 * S), ((fx1 + d) * S, (fy0 - d) * S), ((fx1 + d) * S, (fy1 - d) * S), (fx1 * S, fy1 * S)]
    sil = Image.new('L', (S, S), 0); ds = ImageDraw.Draw(sil)
    for poly in (F, T, R): ds.polygon(poly, fill=255)
    sil = sil.filter(ImageFilter.GaussianBlur(0.08 * S)).point(lambda v: 255 if v > 120 else 0)   # rounded corners
    out = sil.filter(ImageFilter.MaxFilter(2 * int(SS * 0.45) + 1))
    im.paste(Image.new('RGBA', (S, S), OUTLINE + (255,)), (0, 0), out)
    def face_(poly, c0, c1, vert=True):
        m = Image.new('L', (S, S), 0); ImageDraw.Draw(m).polygon(poly, fill=255)
        m = Image.fromarray((np.array(m) & np.array(sil)).astype(np.uint8))
        im.alpha_composite(grad((S, S), m, c0, c1, vert))
    face_(F, (252, 250, 244), (214, 208, 194))
    face_(T, (255, 255, 255), (236, 233, 225))
    face_(R, (205, 199, 186), (168, 162, 150), False)
    dr = ImageDraw.Draw(im)
    dr.line([F[0], F[1], F[2]], fill=(120, 114, 104, 255), width=int(SS * 0.35))
    pc = (18, 19, 24, 255)
    cx, cy = (fx0 + fx1) / 2 * S, (fy0 + fy1) / 2 * S
    fw = (fx1 - fx0) * S
    pr = fw * (0.12 if face <= 3 else 0.105)
    sp = fw * 0.27
    for a, b in PIPS[face]:
        dr.ellipse((cx + a * sp - pr, cy + b * sp - pr, cx + a * sp + pr, cy + b * sp + pr), fill=pc)
    if sides:   # a hint of the top and right faces' pips
        tx, ty = cx + d * S / 2, (fy0 - d / 2) * S
        dr.ellipse((tx - pr * 0.9, ty - pr * 0.45, tx + pr * 0.9, ty + pr * 0.45), fill=(60, 60, 66, 255))
        rx = (fx1 + d / 2) * S
        for k in (-1, 1):
            ry = cy - d * S / 2 + k * fw * 0.22
            dr.ellipse((rx - pr * 0.42, ry - pr * 0.8, rx + pr * 0.42, ry + pr * 0.8), fill=(70, 68, 66, 255))
    return im

def lock_master(w, h, closed):
    W, H = w * SS, h * SS
    im = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    bx0, bx1 = 0.10 * W, 0.90 * W
    by0, by1 = 0.46 * H, 0.96 * H
    sw = 0.17 * W
    scx = W * 0.5 if closed else W * 0.62
    lift = 0 if closed else 0.17 * H
    sr = 0.26 * W
    top = by0 - 0.30 * H - lift
    def shackle(img, col, grow=0):
        dd = ImageDraw.Draw(img)
        dd.arc((scx - sr - grow, top - grow, scx + sr + grow, top + 2 * sr + grow), 180, 360, fill=col, width=int(sw + 2 * grow))
        legs = [(scx - sr - grow, scx - sr + sw + grow), (scx + sr - sw - grow, scx + sr + grow)]
        for i, (a, b) in enumerate(legs):
            yb = by0 + 0.05 * H if (closed or i == 0) else top + sr + 0.12 * H
            dd.rectangle((a, top + sr, b, yb), fill=col)
    g = 0.9 * SS
    ol = Image.new('RGBA', (W, H), (0, 0, 0, 0)); shackle(ol, OUTLINE + (255,), grow=g)
    ImageDraw.Draw(ol).rounded_rectangle((bx0 - g, by0 - g, bx1 + g, by1 + g), radius=0.16 * W + g, fill=OUTLINE + (255,))
    im.alpha_composite(ol)
    sh = Image.new('RGBA', (W, H), (0, 0, 0, 0)); shackle(sh, (255, 255, 255, 255))
    im.alpha_composite(grad((W, H), Image.fromarray(np.array(sh)[:, :, 3]), (236, 240, 246), (128, 136, 150), False))
    bm = Image.new('L', (W, H), 0); ImageDraw.Draw(bm).rounded_rectangle((bx0, by0, bx1, by1), radius=0.16 * W, fill=255)
    c0, c1 = ((255, 214, 92), (196, 132, 18)) if closed else ((220, 226, 234), (140, 148, 160))
    im.alpha_composite(grad((W, H), bm, c0, c1))
    dr = ImageDraw.Draw(im)
    dr.rectangle((bx0 + 0.10 * W, by0 + 0.05 * H, bx1 - 0.10 * W, by0 + 0.10 * H), fill=(255, 255, 255, 120))
    kx, ky = W * 0.5, (by0 + by1) / 2
    dr.ellipse((kx - 0.09 * W, ky - 0.10 * H, kx + 0.09 * W, ky + 0.02 * H), fill=(40, 30, 20, 255))
    dr.polygon([(kx - 0.05 * W, ky), (kx + 0.05 * W, ky), (kx, ky + 0.13 * H)], fill=(40, 30, 20, 255))
    return im

ROLL = [(2, 35), (6, 80), (3, 140), (5, 200), (1, 265), (4, 330)]   # the tumble: (face, turn in degrees)
def die_set(px, sides):
    out = []
    for f in range(1, 7): out.append(die_master(px, f, sides))
    for f, a in ROLL:
        m = die_master(px, f, sides)
        out.append(m.rotate(a, resample=Image.BICUBIC, expand=False))
    return out

def emit(name, masters, w, h):
    lines = []
    for scale in (1, 3):
        rows = []
        for m in masters:
            a = np.array(m.resize((w * scale, h * scale), Image.LANCZOS)).astype(np.uint32)
            px = (a[:, :, 3] << 24) | (a[:, :, 0] << 16) | (a[:, :, 1] << 8) | a[:, :, 2]
            rows.append(','.join('0x%X' % v for v in px.flatten()))
        lines.append('static const u32 %s_%dx[%d][%d] = {\n{%s}};' % (name, scale, len(masters), w * scale * h * scale, '},\n{'.join(rows)))
    return '\n'.join(lines)

parts = ['// Generated by tools/genicons.py - do not edit. The 3D die and padlock pictures, ARGB (alpha in the top byte),',
         '// 1x and 3x. Dice: faces 1..6, then the six tumble frames. Locks: [0] open, [1] closed.',
         '#pragma once', '#include "base.h"',
         'static const int kDieRowPx = 13, kDieBarPx = 17, kLockW = 11, kLockH = 14, kDieFrames = 12;',
         emit('kDieRow', die_set(13, False), 13, 13),
         emit('kDieBar', die_set(17, True), 17, 17),
         emit('kLockImg', [lock_master(11, 14, False), lock_master(11, 14, True)], 11, 14)]
open(os.path.join(D, '..', 'src', 'icons3d.h'), 'w').write('\n'.join(parts) + '\n')
