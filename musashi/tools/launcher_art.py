#!/usr/bin/env python3
"""The pictures of the downloadable launcher, all drawn here: launcher_art.py <out folder>. Nothing of it comes from the game.
Letters: Comic Relief Bold (SIL Open Font License 1.1). The same files in textures/menu made from the player's disc take their place."""
import json, math, os, sys
import cairocffi as C, cv2, numpy as np
from scipy.ndimage import distance_transform_edt as edt
out = sys.argv[1]; os.makedirs(out, exist_ok=True)
FONT = 'Comic Relief'
def surface(w, h): s = C.ImageSurface(C.FORMAT_ARGB32, w, h); return s, C.Context(s)
def pixels(s):   # straight alpha, BGRA
    s.flush(); a = np.frombuffer(s.get_data(), np.uint8).reshape(s.get_height(), s.get_stride() // 4, 4)[:, :s.get_width()].astype(np.float32); k = np.maximum(a[..., 3:], 1) / 255
    return np.dstack([np.clip(a[..., :3] / k, 0, 255), a[..., 3]]).astype(np.uint8)
def rgb(h, a=1.0): return [int(h[i:i + 2], 16) / 255 for i in (0, 2, 4)] + [a]
def grad(x0, y0, x1, y1, *stops):
    g = C.LinearGradient(x0, y0, x1, y1)
    for t, c in stops: g.add_color_stop_rgba(t, *(rgb(c) if isinstance(c, str) else c))
    return g
def rounded(c, x, y, w, h, r):
    c.new_sub_path(); c.arc(x + w - r, y + r, r, -math.pi / 2, 0); c.arc(x + w - r, y + h - r, r, 0, math.pi / 2); c.arc(x + r, y + h - r, r, math.pi / 2, math.pi); c.arc(x + r, y + r, r, math.pi, 1.5 * math.pi); c.close_path()

# ---- sheet.png: frames laid along edges (512 pixels long, they repeat; the outer edge is at the top), plates
s, c = surface(1024, 1024)
def rope(y0, y1, light, mid, dark, n):   # twisted straw rope
    h = y1 - y0; c.save(); c.rectangle(0, y0 + 2, 512, h - 4); c.clip(); c.set_source_rgba(*rgb(dark)); c.paint(); step = 512 / n
    for i in range(-2, n + 2):
        x = i * step; c.move_to(x, y1); c.curve_to(x + step * .1, y0 + h * .55, x + step * .75, y0 + h * .5, x + step * 1.05, y0); c.line_to(x + step * 1.95, y0); c.curve_to(x + step * 1.65, y0 + h * .5, x + step, y0 + h * .55, x + step * .9, y1); c.close_path()
        c.set_source(grad(0, y0, 0, y1, (0, mid), (.3, light), (.65, mid), (1, dark))); c.fill_preserve(); c.set_source_rgba(*rgb('4a1f0e')); c.set_line_width(3); c.stroke()
    c.restore()
rope(770, 829, 'ffd9a0', 'e08a45', '9a4a22', 16)
c.rectangle(0, 324, 512, 54); c.set_source(grad(0, 324, 0, 378, (0, '7a3416'), (.18, 'f3b070'), (.45, 'd97a3a'), (.8, 'a34c20'), (1, '5c240f'))); c.fill()   # thin rim
c.rectangle(0, 390, 512, 54); c.set_source(grad(0, 390, 0, 444, (0, '5c240f'), (.12, 'c4602a'), (.35, 'f2a35c'), (.6, 'cf6c30'), (.9, '8a3c18'), (1, '4a1c0c'))); c.fill()   # bamboo pole with joints
for i in range(4):
    x = 64 + 128 * i; rounded(c, x - 12, 387, 24, 60, 9); c.set_source(grad(0, 387, 0, 447, (0, '7a3416'), (.35, 'ffd9a0'), (.7, 'd97a3a'), (1, '5c240f'))); c.fill_preserve(); c.set_source_rgba(*rgb('4a1c0c')); c.set_line_width(3); c.stroke()
    c.rectangle(x + 40, 405, 46, 3); c.set_source_rgba(1, .9, .7, .5); c.fill()
def lacquer(x, y, w, h, r, m):   # a dark tray with a copper rim
    rounded(c, x + 3, y + 3, w - 6, h - 6, r); c.set_source(grad(x, y, x, y + h, (0, 'ffcf94'), (.3, 'd97a3a'), (.75, '9a4a22'), (1, '6a2c12'))); c.fill_preserve(); c.set_source_rgba(*rgb('3a160a')); c.set_line_width(4); c.stroke()
    rounded(c, x + m[0], y + m[1], w - m[0] - m[2], h - m[1] - m[3], max(4, r - m[1] * .7)); c.set_source(grad(x, y, x, y + h, (0, '120a0c'), (1, '33262c'))); c.fill_preserve(); c.set_source_rgba(*rgb('3a160a')); c.set_line_width(4); c.stroke()
lacquer(512, 319, 256, 98, 44, (42, 13, 40, 13))
for x in (512 + 24, 768 - 24): c.arc(x, 368, 7, 0, 7); c.set_source_rgba(*rgb('ffe6bd')); c.fill_preserve(); c.set_source_rgba(*rgb('4a1c0c')); c.set_line_width(2.5); c.stroke()
lacquer(512, 928, 256, 96, 24, (50, 10, 50, 10))
for x in (512 + 27, 768 - 27):
    c.arc(x, 976, 13, 0, 7); c.set_source_rgba(*rgb('b8261e')); c.fill_preserve(); c.set_source_rgba(*rgb('4a1c0c')); c.set_line_width(3); c.stroke()
    for k in range(5): a = k * 1.2566 - 1.57; c.arc(x + 6.5 * math.cos(a), 976 + 6.5 * math.sin(a), 3.4, 0, 7); c.set_source_rgba(*rgb('ffe6bd')); c.fill()
c.move_to(520, 790); c.line_to(716, 782); c.line_to(734, 832); c.line_to(716, 884); c.line_to(520, 876); c.close_path(); c.set_line_join(C.LINE_JOIN_ROUND)   # paper tag
c.set_source(grad(512, 780, 512, 884, (0, 'a9d3e6'), (1, '5f9fc4'))); c.fill_preserve(); c.set_source_rgba(*rgb('2c4a63')); c.set_line_width(7); c.stroke(); c.arc(712, 832, 7, 0, 7); c.set_source_rgba(*rgb('2c4a63')); c.fill()
cv2.imwrite(out + '/sheet.png', pixels(s))

# ---- icons.png: the pointer (a brush, its tip on the right) and the two arrows
s, c = surface(1024, 512); c.set_line_join(C.LINE_JOIN_ROUND)
c.save(); c.translate(643, 392 + 112 * .46); c.rotate(.0)
rounded(c, 4, -13, 62, 26, 10); c.set_source(grad(0, -13, 0, 13, (0, 'ff8a5a'), (.4, 'd8362a'), (1, '7a1512'))); c.fill_preserve(); c.set_source_rgba(*rgb('2a0c0a')); c.set_line_width(5); c.stroke()
c.rectangle(60, -16, 14, 32); c.set_source(grad(0, -16, 0, 16, (0, 'ffe6bd'), (.5, 'e0a050'), (1, '8a4a1c'))); c.fill_preserve(); c.stroke_preserve(); c.set_source_rgba(*rgb('2a0c0a')); c.stroke()
c.move_to(74, -17); c.curve_to(92, -24, 104, -8, 119, 1); c.curve_to(104, 8, 92, 24, 74, 17); c.close_path(); c.set_source(grad(74, 0, 119, 0, (0, 'fff6e4'), (.55, 'fff6e4'), (.7, '3a2a30'), (1, '18101a'))); c.fill_preserve(); c.set_source_rgba(*rgb('2a0c0a')); c.stroke(); c.restore()
for x, w, d in ((774, 90, -1), (904, 104, 1)):
    m = x + w / 2; t = w / 2 - 8; c.move_to(m + d * t, 447); c.line_to(m - d * t * .75, 447 - 50); c.curve_to(m - d * t * .3, 447 - 20, m - d * t * .3, 447 + 20, m - d * t * .75, 447 + 50); c.close_path()
    c.set_source(grad(0, 397, 0, 497, (0, 'ff9a6a'), (.5, 'e0402c'), (1, '9a1a16'))); c.fill_preserve(); c.set_source_rgba(*rgb('ffe6bd')); c.set_line_width(9); c.stroke_preserve(); c.set_source_rgba(*rgb('3a120c')); c.set_line_width(3); c.stroke()
cv2.imwrite(out + '/icons.png', pixels(s))

# ---- letters as distance fields
def field(mask, spread): m = mask > 127; return np.clip((np.where(m, edt(m) - .5, -(edt(~m) - .5)) / (2 * spread) + .5) * 255, 0, 255).astype(np.uint8)
S = 128; PAD = 16; CELL = 160; W = 12; UP = 4
chars = [ch for ch in range(32, 127)] + [0xA1, 0xA9, 0xAB, 0xB0, 0xBB, 0xBF] + [ch for ch in range(0xC0, 0x100) if ch not in (0xD7, 0xF7)]
atlas = np.zeros(((len(chars) + W - 1) // W * CELL, W * CELL), np.uint8); lines = ['%d sdf 32' % S]
for k, ch in enumerate(chars):
    s, c = surface(CELL * UP, CELL * UP); c.scale(UP, UP); c.select_font_face(FONT, C.FONT_SLANT_NORMAL, C.FONT_WEIGHT_BOLD); c.set_font_size(104); c.set_source_rgba(1, 1, 1, 1)
    ext = c.text_extents(chr(ch)); c.move_to(PAD, PAD + 97); c.show_text(chr(ch)); f = field(pixels(s)[..., 3], 16 * UP); x, y = k % W * CELL, k // W * CELL
    atlas[y:y + CELL, x:x + CELL] = cv2.resize(f, (CELL, CELL), interpolation=cv2.INTER_AREA); lines.append('%d %d %d %d %d %d %d %d' % (ch, x, y, CELL, CELL, -PAD, -PAD, round(ext[4])))
cv2.imwrite(out + '/font.png', np.dstack([np.full(atlas.shape, 255, np.uint8)] * 3 + [atlas])); open(out + '/font.txt', 'w').write('\n'.join(lines) + '\n')

# ---- loading.png: a swordsman running in nine poses (tied-back hair, two swords, wide trousers) and two words, as distance
# fields. After the historical Miyamoto Musashi of the old prints, not after the game's character.
def runner(p):
    U = 3; s, c = surface(576 * U, 352 * U); c.scale(U, U); c.set_source_rgba(1, 1, 1, 1); c.set_line_cap(C.LINE_CAP_ROUND); c.set_line_join(C.LINE_JOIN_ROUND); a = p / 9 * 2 * math.pi; bob = 7 * abs(math.sin(a)); X, Y = 320, 172 - bob
    def gap(w, *pts): c.set_operator(C.OPERATOR_CLEAR); c.set_line_width(w); c.move_to(*pts[0]); [c.line_to(*q) for q in pts[1:]]; c.stroke(); c.set_operator(C.OPERATOR_OVER)
    def joint(x, y, l1, a1, l2, a2): kx, ky = x - l1 * math.sin(a1), y + l1 * math.cos(a1); return kx, ky, kx - l2 * math.sin(a2), ky + l2 * math.cos(a2)
    def arm(ph):
        ar = -.1 - 1.05 * math.sin(a + ph); kx, ky, ex, ey = joint(X - 12, Y - 34, 40, ar, 38, ar + 1.35)
        c.set_line_width(30); c.move_to(X - 12, Y - 34); c.line_to(kx, ky); c.stroke(); c.set_line_width(15); c.move_to(kx, ky); c.line_to(ex, ey); c.stroke(); c.arc(ex, ey, 10, 0, 7); c.fill()
    def leg(ph):   # a wide trouser leg down to the calf, then shin and sandal
        q = a + ph; th = .25 + .95 * math.sin(q); kn = th - (.35 + .95 * max(0, math.cos(q + .5))); kx, ky, ex, ey = joint(X + 6, Y + 40, 56, th, 60, kn); mx, my = kx + (ex - kx) * .45, ky + (ey - ky) * .45; nx, ny = math.cos(kn), math.sin(kn)
        c.set_line_width(38); c.move_to(X + 6, Y + 40); c.line_to(kx, ky); c.stroke(); c.move_to(kx - 19 * nx, ky - 19 * ny); c.line_to(mx - 27 * nx, my - 27 * ny); c.line_to(mx + 27 * nx, my + 27 * ny); c.line_to(kx + 19 * nx, ky + 19 * ny); c.close_path(); c.fill()
        c.set_line_width(15); c.move_to(mx, my); c.line_to(ex, ey); c.stroke(); c.set_line_width(13); c.move_to(ex + 7, ey + 2); c.line_to(ex - 22 * math.cos(kn), ey - 9 * math.sin(kn) + 4); c.stroke()
    arm(math.pi); leg(math.pi)
    sw = 5 * math.sin(a * 2)   # both swords in the belt, pointing back
    for x0, y0, x1, y1, w in ((X - 58, Y + 6, X + 142, Y + 58 + sw, 10), (X - 38, Y + 26, X + 88, Y + 78 + sw, 9)):
        c.set_line_width(w); c.move_to(x0, y0); c.curve_to(x0 + (x1 - x0) * .4, y0 + (y1 - y0) * .5, x0 + (x1 - x0) * .7, y0 + (y1 - y0) * .72, x1, y1); c.stroke(); gx, gy = x0 + (x1 - x0) * .2, y0 + (y1 - y0) * .24; c.set_line_width(6); c.move_to(gx + 4, gy - 13); c.line_to(gx - 4, gy + 13); c.stroke()
    c.move_to(X - 38, Y - 50); c.curve_to(X - 46, Y, X - 24, Y + 30, X - 20, Y + 50); c.line_to(X + 32, Y + 48); c.curve_to(X + 38, Y + 8, X + 18, Y - 36, X + 4, Y - 56); c.close_path(); c.fill()
    gap(5, (X - 42, Y + 14), (X + 40, Y + 26)); leg(0); gap(4, (X - 30, Y - 48), (X - 12, Y - 18), (X - 30, Y + 8))
    c.set_line_width(20); c.move_to(X - 18, Y - 54); c.line_to(X - 24, Y - 72); c.stroke(); c.save(); c.translate(X - 32, Y - 86); c.rotate(-.12); c.scale(1, 1.12); c.arc(0, 0, 23, 0, 7); c.restore(); c.fill()
    c.move_to(X - 54, Y - 92); c.curve_to(X - 58, Y - 122, X - 16, Y - 128, X - 6, Y - 104); c.curve_to(X + 2, Y - 92, X - 6, Y - 74, X - 14, Y - 70); c.close_path(); c.fill()   # hair
    c.arc(X - 6, Y - 112, 11, 0, 7); c.fill()   # the knot, and the long tail behind it
    w = lambda k: 13 * math.sin(a * 2 + k); c.move_to(X - 8, Y - 122); c.curve_to(X + 40, Y - 140 + w(0), X + 74, Y - 104 + w(1), X + 138, Y - 122 + w(2)); c.curve_to(X + 104, Y - 98 + w(1.6), X + 116, Y - 92 + w(2), X + 122, Y - 84 + w(2.2)); c.curve_to(X + 74, Y - 74 + w(1), X + 36, Y - 100 + w(0), X - 4, Y - 100); c.close_path(); c.fill()
    c.set_line_width(5); c.move_to(X - 52, Y - 96); c.line_to(X - 8, Y - 96); gap(4, (X - 56, Y - 99), (X - 6, Y - 95))   # headband and its ends
    c.new_path(); c.set_line_width(6); c.move_to(X - 6, Y - 94); c.curve_to(X + 22, Y - 86 + w(.5), X + 34, Y - 72 + w(1.2), X + 62, Y - 66 + w(2)); c.stroke()
    arm(0)
    return cv2.resize(field(pixels(s)[..., 3], 16 * U), (576, 352), interpolation=cv2.INTER_AREA)
A = np.zeros((1280, 1728), np.uint8)
for p in range(9): A[p // 3 * 352:p // 3 * 352 + 352, p % 3 * 576:p % 3 * 576 + 576] = runner(p)
s, c = surface(1728, 224); c.select_font_face(FONT, C.FONT_SLANT_ITALIC, C.FONT_WEIGHT_BOLD); c.set_font_size(170); c.set_source_rgba(1, 1, 1, 1); e = c.text_extents('Please wait...'); c.move_to(864 - e[2] / 2 - e[0], 165); c.show_text('Please wait...'); A[1056:] = field(pixels(s)[..., 3], 16)
cv2.imwrite(out + '/loading.png', np.dstack([np.full(A.shape, 255, np.uint8)] * 3 + [A]))

# ---- title.png: a rock wall in the light of a lantern, on it the name in English and in Japanese, written with a brush.
# Letters: Kaushan Script and Yuji Boku (both SIL Open Font License 1.1), their outlines in ps2xRuntime/launcher/brush_letters.json; the dry strokes are ours.
Wt, Ht = 2560, 1440; rng = np.random.default_rng(12)
def noise(first, octaves, fall=.55, w=Wt, h=Ht, tall=1.0):
    o = np.zeros((h, w), np.float32); a = 1.0
    for q in range(octaves): n = first * 2 ** q; o += a * cv2.resize(rng.standard_normal((max(3, int(n * h / w * tall) + 2), n + 2)).astype(np.float32), (w, h), interpolation=cv2.INTER_CUBIC); a *= fall
    return o
yy, xx = np.mgrid[0:Ht, 0:Wt].astype(np.float32)
LETTERS = json.load(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), '../../ps2xRuntime/launcher/brush_letters.json'), encoding='utf-8'))
def written(rows):
    s, c = surface(Wt, Ht); c.set_source_rgba(1, 1, 1, 1)
    for text, size, mid, y, track in rows:
        x = mid - (sum(LETTERS[q]['adv'] * size + track for q in text) - track) / 2
        for q in text:
            c.save(); c.translate(x, y); c.scale(size, -size); c.new_path(); at = (0, 0)
            for op, *a in LETTERS[q]['path']:
                if op == 'moveTo': c.move_to(*a); at = a
                elif op == 'lineTo': c.line_to(*a); at = a
                elif op == 'curveTo': c.curve_to(*a); at = a[-2:]
                elif op == 'qCurveTo':
                    p = [a[i:i + 2] for i in range(0, len(a), 2)]
                    for i in range(len(p) - 1):
                        e = p[-1] if i == len(p) - 2 else [(p[i][0] + p[i + 1][0]) / 2, (p[i][1] + p[i + 1][1]) / 2]; g = p[i]
                        c.curve_to(at[0] + (g[0] - at[0]) * 2 / 3, at[1] + (g[1] - at[1]) * 2 / 3, e[0] + (g[0] - e[0]) * 2 / 3, e[1] + (g[1] - e[1]) * 2 / 3, *e); at = e
                else: c.close_path()
            c.fill(); c.restore(); x += LETTERS[q]['adv'] * size + track
    return pixels(s)[..., 3].astype(np.float32) / 255
ink = written((('Musashi: Samurai Legend', 206, 1280, 372, 0), ('武蔵', 400, 1280, 772, 40), ('侍伝説', 130, 1280, 925, 64)))
rock = noise(5, 8, .58); crack = np.clip(.075 - np.abs(noise(3, 6, .52)), 0, .075) / .075 * np.clip(1 - 3 * cv2.GaussianBlur(ink, (0, 0), 60), .0, 1); h = rock * 9 + (1 - np.abs(noise(4, 5, .5))) * 7 - crack * 15
gx = cv2.Sobel(h, cv2.CV_32F, 1, 0, ksize=3) / 8; gy = cv2.Sobel(h, cv2.CV_32F, 0, 1, ksize=3) / 8; k = 1 / np.sqrt(gx * gx + gy * gy + 1); nx, ny, nz = -gx * k, -gy * k, k
lx, ly, lz = 560 - xx, 60 - yy, np.float32(620); ln = np.sqrt(lx * lx + ly * ly + lz * lz); fall = 1 / (1 + (ln / 1150) ** 2.1); dif = np.clip((nx * lx + ny * ly + nz * lz) / ln, 0, None); half = np.clip((nx * lx / ln + ny * ly / ln + nz * (lz / ln + 1)) / np.sqrt(2 + 2 * lz / ln), 0, 1)
stone = np.stack([np.float32(v) + rock * w for v, w in ((74, 5), (76, 6), (84, 4))], -1) * (1 - .55 * crack[..., None]); lamp = np.array([.58, .84, 1.2], np.float32); cool = np.array([.40, .30, .22], np.float32)
light = lambda alb: alb * (dif * fall * 2.7)[..., None] * lamp + alb * np.clip(.45 + nx * .35 + ny * .5, 0, 1)[..., None] * cool
mx, my = xx + noise(24, 4) * 5, yy + noise(24, 4) * 5; ink = cv2.remap(ink, mx, my, cv2.INTER_LINEAR)   # the brush's uneven edge
fat = cv2.addWeighted(cv2.warpAffine(ink, np.float32([[1, 0, 3], [0, 1, 2]]), (Wt, Ht)), .5, ink, .5, 0)
M = cv2.getRotationMatrix2D((Wt / 2, Ht / 2), 24, 1.5); hairs = cv2.warpAffine(noise(14, 4, .6, tall=26), M, (Wt, Ht), borderMode=cv2.BORDER_REFLECT)   # bristles that ran dry, along the stroke
dry = np.clip((noise(6, 3) + .15) * 1.1, 0, 1); a = np.clip((fat - .42) * 6, 0, 1) * (1 - np.clip((hairs * .5 + dry * .8 - 1.12) * 2.6, 0, .8)) * (1 - .5 * crack)
halo = cv2.GaussianBlur(ink, (0, 0), 26) * .75; wall = light(stone) + (half ** 60 * fall * 26)[..., None] * lamp; wall *= (1 - .62 * np.clip(halo, 0, 1))[..., None]
paint = light(np.stack([np.float32(v) + rock * 6 for v in (190, 214, 232)], -1)) * 1.15 + 46; im = wall * (1 - a[..., None]) + paint * a[..., None]
im *= (1 - .55 * np.clip(np.hypot((xx - 1280) / 1500, (yy - 640) / 1000) - .45, 0, 1))[..., None]; im = 255 * (1 - np.exp(-np.clip(im, 0, None) / 170))
cv2.imwrite(out + '/title.png', np.clip(im, 0, 255).astype(np.uint8), [cv2.IMWRITE_PNG_COMPRESSION, 9])

# ---- icon.png: a sword before the sun
s, c = surface(256, 256); rounded(c, 8, 8, 240, 240, 52); c.set_source(grad(0, 0, 0, 256, (0, '3a1c30'), (1, '8a3430'))); c.fill(); c.arc(128, 128, 76, 0, 7); c.set_source(grad(0, 50, 0, 200, (0, 'e23a2a'), (1, 'ff9a4a'))); c.fill()
c.translate(128, 128); c.rotate(-.72); c.set_line_join(C.LINE_JOIN_ROUND)
c.move_to(-34, -9); c.line_to(92, -9); c.line_to(108, 4); c.line_to(-34, 8); c.close_path(); c.set_source(grad(0, -9, 0, 8, (0, 'ffffff'), (.55, 'dfe6f2'), (1, '8a94ac'))); c.fill_preserve(); c.set_source_rgba(*rgb('241018')); c.set_line_width(6); c.stroke()
rounded(c, -106, -10, 64, 19, 7); c.set_source_rgba(*rgb('b8261e')); c.fill_preserve(); c.set_source_rgba(*rgb('241018')); c.stroke(); rounded(c, -44, -24, 14, 47, 6); c.set_source_rgba(*rgb('f2b468')); c.fill_preserve(); c.set_source_rgba(*rgb('241018')); c.stroke()
cv2.imwrite(out + '/icon.png', pixels(s))
