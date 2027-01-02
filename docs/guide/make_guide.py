#!/usr/bin/env python3
"""Typesets guia.txt as assets/data/guide.man, a strip for the reader in Source/DiabloUI/manual.cpp.

Usage: make_guide.py guia.txt guide.man [preview.png]      (Spanish)
       make_guide.py guide_en.txt guide_en.man [preview.png]  (English)
Needs pycairo, PyGObject (Pango), numpy and Pillow, and the fonts Cinzel and Alegreya (SIL Open Font License).

The strip is 800 pixels wide. Each pixel is ink * 8 (0-15), drawn over the paper.
@picture only reserves the room: the game draws there a picture from the player's own MPQ files.
"""
import html, math, re, struct, sys, zlib
import cairo, gi
import numpy as np
gi.require_version('Pango', '1.0'); gi.require_version('PangoCairo', '1.0')
from gi.repository import Pango, PangoCairo
from PIL import Image

W, ROWS, MARGIN, PAPER_H, LABEL = 400, 80, 18, 480, (112, 18)
PICTURES = {'town': 'gendata\\cuttt', 'cathedral': 'gendata\\cutl1d', 'catacombs': 'gendata\\cut2', 'caves': 'gendata\\cut3',
            'hell': 'gendata\\cut4', 'nest': 'nlevels\\cutl6', 'crypt': 'nlevels\\cutl5'}
PICTURE_SIZE = (640, 200)
PICTURE_TOP = {'cathedral': 80, 'catacombs': 80}  # where the loading bar is above, not below
strip, chapters, pictures, y = [], [], [], 0
EN = '_en' in sys.argv[1]
T = {'subtitle': 'The story of Sanctuary and game guide', 'missing': 'This picture is not in your copy of the game', 'guide': 'GUIDE', 'lr': 'L / R: chapter', 'b': 'B: back',
     'game': 'THE GAME', 'map': 'MAP', 'belt': 'AND BELT', 'move': 'Move', 'use': 'Use', 'item': 'item', 'attack': 'Attack (A)', 'select': 'SELECT: panels', 'start': 'START: menu'} if EN else {
     'subtitle': 'La historia de Santuario y guía de juego', 'missing': 'Este cuadro no está en tu copia del juego', 'guide': 'GUÍA', 'lr': 'L / R: capítulo', 'b': 'B: volver',
     'game': 'LA PARTIDA', 'map': 'MAPA', 'belt': 'Y CINTURÓN', 'move': 'Moverte', 'use': 'Usar', 'item': 'objeto', 'attack': 'Atacar (A)', 'select': 'SELECT: paneles', 'start': 'START: menú'}


def add(a):
    global y
    strip.append(np.asarray(a).astype(np.uint8)); y += strip[-1].shape[0]


def gap(n): add(np.zeros((n, W * 2)))
def ink(cov): return np.clip(np.round(cov * 15), 0, 15).astype(int) * 8


def text(t, font, size, width, pitch, align='left', left=None, markup=False):
    """Ink coverage of a block of text, 0-1, as (rows, 800)."""
    lay = PangoCairo.create_layout(cairo.Context(cairo.ImageSurface(cairo.FORMAT_A8, 8, 8)))
    fo = cairo.FontOptions(); fo.set_antialias(cairo.ANTIALIAS_GRAY); fo.set_hint_style(cairo.HINT_STYLE_SLIGHT); fo.set_hint_metrics(cairo.HINT_METRICS_OFF)
    PangoCairo.context_set_font_options(lay.get_context(), fo); lay.get_context().set_round_glyph_positions(False); lay.context_changed()
    d = Pango.FontDescription.from_string(font); d.set_absolute_size(size * Pango.SCALE); lay.set_font_description(d)
    lay.set_markup(t, -1) if markup else lay.set_text(t, -1)
    lay.set_width(int(width * Pango.SCALE)); lay.set_wrap(Pango.WrapMode.WORD)
    lay.set_alignment({'left': Pango.Alignment.LEFT, 'center': Pango.Alignment.CENTER}[align])
    assert lay.get_unknown_glyphs_count() == 0, t
    h = lay.get_line_count() * pitch + 4
    s = cairo.ImageSurface(cairo.FORMAT_A8, W * 2, h); c = cairo.Context(s); c.scale(2, 1); c.set_font_options(fo)
    left = (W - width) / 2 if left is None else left
    it = lay.get_iter(); n = 0
    while True:
        _, r = it.get_line_extents()
        c.move_to(left + r.x / Pango.SCALE, round(pitch * .76) + n * pitch); PangoCairo.show_layout_line(c, it.get_line_readonly()); n += 1
        if not it.next_line(): break
    s.flush()
    return np.frombuffer(s.get_data(), np.uint8).reshape(h, s.get_stride())[:, :W * 2] / 255.0


def ornament():
    a = np.zeros((9, W * 2)); d = np.abs(np.arange(W * 2) - W) / 2
    for r in range(9): a[r] = np.where((np.abs(r - 4) + d < 4.6) | ((r == 4) & (d < 130) & (d > 8)), np.clip((132 - d) / 60, .15, 1), 0)
    return ink(a)


def drawing(h, draw):
    """A line drawing in points (400 wide), with the same ink as the text."""
    s = cairo.ImageSurface(cairo.FORMAT_A8, W * 2, h); c = cairo.Context(s); c.scale(2, 1); c.set_line_width(1.5); draw(c); s.flush()
    return ink(np.frombuffer(s.get_data(), np.uint8).reshape(h, s.get_stride())[:, :W * 2] / 255.0)


def console(c):
    def box(x, yy, w, h, r=6):
        c.new_path()
        for cx, cy, a in ((x + w - r, yy + r, -90), (x + w - r, yy + h - r, 0), (x + r, yy + h - r, 90), (x + r, yy + r, 180)): c.arc(cx, cy, r, math.radians(a), math.radians(a + 90))
        c.close_path(); c.stroke()
    def ring(x, yy, r): c.new_path(); c.arc(x, yy, r, 0, 7); c.stroke()
    def tag(t, x, yy, size=11, center=True):
        c.select_font_face('Alegreya', 0, 1); c.set_font_size(size); e = c.text_extents(t)
        c.move_to(x - e.width / 2 - e.x_bearing if center else x, yy); c.show_text(t)
    box(80, 16, 240, 104, 9); box(112, 26, 176, 84, 2); tag(T['game'], 200, 72, 13)
    box(80, 124, 240, 120, 9); box(138, 134, 124, 84, 2); tag(T['map'], 200, 168, 12); tag(T['belt'], 200, 184, 12)
    ring(108, 156, 14); ring(108, 156, 9)
    for a, b in ((-5, -15), (5, -15), (5, -5), (15, -5), (15, 5), (5, 5), (5, 15), (-5, 15), (-5, 5), (-15, 5), (-15, -5), (-5, -5)): c.line_to(108 + a, 200 + b)
    c.close_path(); c.stroke()
    for n, dx, dy in (('X', 0, -13), ('A', 13, 0), ('B', 0, 13), ('Y', -13, 0)): ring(292 + dx, 158 + dy, 7.5); tag(n, 292 + dx, 161.5 + dy, 9.5)
    box(160, 225, 30, 9, 3); box(210, 225, 30, 9, 3)
    c.set_line_width(1)
    for (x0, y0, x1, y1), t, tx, ty in (((92, 156, 66, 156), T['move'], 38, 160), ((92, 200, 66, 200), T['use'], 44, 198), ((66, 200, 66, 200), T['item'], 44, 211), ((314, 158, 334, 158), T['attack'], 364, 162),
                                       ((80, 128, 66, 128), 'L', 56, 132), ((320, 128, 334, 128), 'R', 344, 132), ((175, 236, 175, 250), T['select'], 140, 262), ((225, 236, 225, 250), T['start'], 262, 262)):
        c.move_to(x0, y0); c.line_to(x1, y1); c.stroke(); tag(t, tx, ty)


def span(t): return re.sub(r'\*(.+?)\*', r'<span weight="800">\1</span>', html.escape(t, quote=False))


src, out = sys.argv[1:3]
gap(26); add(ink(text('DIABLO 3DS', 'Cinzel 900', 38, W - 20, 46, 'center'))); add(ornament()); gap(4)
add(ink(text(T['subtitle'], 'Alegreya Italic 600', 17, W - 20, 24, 'center')))
for l in open(src, encoding='utf-8').read().split('\n'):
    l = l.strip()
    if not l: continue
    if l.startswith('# '):
        name, short = l[2:].split('|'); gap(34); chapters.append((max(0, y - 14), short))
        add(ink(text(name.upper(), 'Cinzel 800', 22, W - 2 * MARGIN, 27, 'center'))); gap(2); add(ornament()); gap(8)
    elif l.startswith('## '): gap(12); add(ink(text(l[3:].upper(), 'Cinzel 800', 15, W - 2 * MARGIN, 20, left=MARGIN))); gap(1)
    elif l.startswith('> '):
        parts = [text(p, 'Alegreya Italic 700', 16, W - 2 * MARGIN, 20, 'center')[:-4] for p in l[2:].split(' / ')]
        gap(6); add(120 - ink(np.concatenate([np.zeros((9, W * 2))] + parts + [np.zeros((9, W * 2))]))); gap(9)
    elif l.startswith('@picture '):
        w, h = PICTURE_SIZE; gap(8); x = W - w // 2; a = np.zeros((h + 8, W * 2), int); a[:, x - 8:x + w + 8] = 120
        n = text(T['missing'], 'Alegreya Italic 600', 15, 300, 20, 'center'); a[h // 2 - 8:h // 2 - 8 + len(n)] -= ink(n)
        pictures.append((y + 4, x, h, PICTURES[l[9:]], PICTURE_TOP.get(l[9:], 0))); add(a); gap(8)
    elif l == '@console': gap(4); add(drawing(270, console)); gap(4)
    else: add(ink(text(span(l), 'Alegreya 600', 17, W - 2 * MARGIN, 20, markup=True))); gap(5)
gap(40)
full = np.concatenate(strip); full = np.concatenate([full, np.zeros((-len(full) % ROWS, W * 2), np.uint8)])

# Paper: smooth noise that repeats without a seam every 480 rows, in 8 tones, darker at the sides.
rng = np.random.default_rng(3); fy, fx = np.fft.fftfreq(PAPER_H)[:, None], np.fft.fftfreq(W)[None]; f = np.hypot(fy, fx); f[0, 0] = 1
p = np.fft.ifft2(np.fft.fft2(rng.standard_normal((PAPER_H, W))) / (f ** 1.35)).real; p = np.clip((p - np.percentile(p, 3)) / np.ptp(np.percentile(p, (3, 97))), 0, 1)
edge = np.minimum(np.arange(W), np.arange(W)[::-1]); p = p * .7 + .3 - np.clip(1 - edge / 16, 0, 1) * .45
paper = np.clip(np.round((1 - p) * 7 + rng.uniform(-.45, .45, p.shape)), 0, 7).astype(np.uint8)

pal = np.zeros((256, 3)); light, dark, black = np.array((233, 222, 194)), np.array((203, 187, 150)), np.array((16, 10, 7))
for i in range(16):
    for j in range(8): pal[i * 8 + j] = (light + (dark - light) * j / 7) * (1 - i / 15) + black * i / 15
    for base, bg, fg in ((128, (20, 15, 12), (214, 176, 104)), (144, (110, 16, 10), (255, 244, 214))): pal[base + i] = np.array(bg) + (np.array(fg) - bg) * i / 15


def label(t, font='Alegreya 700', size=13, align='left'):
    while True:
        s = text(t, font, size, LABEL[0] - 6 if align == 'left' else LABEL[0], LABEL[1] - 4, align, left=3 if align == 'left' else 0)
        if len(s) == LABEL[1]: break
        size -= .5
    assert size > 9, t
    return np.round(s[:, :LABEL[0] * 2].reshape(LABEL[1], LABEL[0], 2).mean(2) * 15).astype(np.uint8)


labels = [label(T['guide'], 'Cinzel 900', 14, 'center'), label(T['lr'], align='center'), label(T['b'], align='center')] + [label(s) for _, s in chapters]
chunks = [zlib.compress(full[i:i + ROWS].tobytes(), 9) for i in range(0, len(full), ROWS)]
pz, lz = zlib.compress(paper.tobytes(), 9), zlib.compress(np.stack(labels).tobytes(), 9)
head = struct.pack('<4sIHHII', b'MAN2', len(full), len(chunks), len(chapters), len(pz), len(lz)) + pal.round().astype(np.uint8).tobytes()
head += b''.join(struct.pack('<I', c) for c, _ in chapters) + b''.join(struct.pack('<I', len(c)) for c in chunks)
table = struct.pack('<I', len(pictures)) + b''.join(struct.pack('<IHH22sH', *p[:3], p[3].encode(), p[4]) for p in pictures)
open(out, 'wb').write(head + pz + lz + table + b''.join(chunks))
print(out, 'rows', len(full), 'KB', (len(head) + sum(map(len, chunks))) // 1024, 'chapters', len(chapters), 'pictures', len(pictures))
if len(sys.argv) > 3:
    idx = np.where(full < 128, full | np.repeat(paper[np.arange(len(full)) % PAPER_H], 2, 1), full); Image.fromarray(pal.round().astype(np.uint8)[idx]).save(sys.argv[3])
