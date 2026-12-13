"""Render the translated text images and write the runtime pack (.act).
For each row of a text table (lang/text.tsv format, column 'english' or 'translation'): take the texture from the
user's disc, clear the row's rectangle on its palette layer, draw the text in the game's font using that layer's own
shades, and store the finished texture keyed by the FNV-1a hash of the original upload.
usage: textpack.py <table.tsv> <out.act> (--disc jp1=<bin> [--disc jp2=<bin>] | --bpb <extracted dir>) [--font hudfont.fnt]
       [--column english|translation|japanese] [--preview dir]"""
import sys, os, struct, argparse, re
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from textfont import load_fnt, render
from collections import Counter, defaultdict
def fnv(b):
    v = 1469598103934665603
    for c in b: v ^= c; v = (v * 1099511628211) & 0xffffffffffffffff
    return v
def parse_tim(d):
    fl = struct.unpack('<I', d[4:8])[0]; pm = fl & 7; p = 8; clut = []
    if fl & 8:
        bl, cx, cy, cw, ch = struct.unpack('<IHHHH', d[p:p + 12]); clut = list(struct.unpack(f'<{cw * ch}H', d[p + 12:p + 12 + cw * ch * 2])); p += bl
    bl, x, y, w, h = struct.unpack('<IHHHH', d[p:p + 12]); px = bytearray(d[p + 12:p + 12 + w * h * 2]); px += bytes(w * h * 2 - len(px))
    return pm, w, h, px, clut
def lum(c): return ((c & 31) * 3 + ((c >> 5) & 31) * 6 + ((c >> 10) & 31)) / 10
def mask_of(pal):
    M = 0
    for b in range(4):
        if any(pal[i] != pal[i ^ (1 << b)] for i in range(16)): M |= 1 << b
    return M
class Tex:
    def __init__(self, data):
        self.pm, self.wh, self.h, px, self.clut = parse_tim(data)
        self.orig = bytes(px); self.hash = fnv(px)
        if self.pm == 0: self.W = self.wh * 4; self.idx = [(px[i // 2] >> (4 * (i & 1))) & 15 for i in range(self.W * self.h)]
        elif self.pm == 1: self.W = self.wh * 2; self.idx = list(px[:self.W * self.h])
        else: raise ValueError('only paletted textures carry translatable text')
    def palette(self, M):
        rows = [self.clut[r:r + 16] for r in range(0, len(self.clut), 16)] or [[0] * 16]
        for r in rows:
            if len(r) == 16 and mask_of(r) == M: return r
        return rows[0]
    def components(self, M, bg):
        key = (M, bg)
        if getattr(self, '_ckey', None) == key: return self._comps
        W, H = self.W, self.h; seen = bytearray(W * H); comps = []
        for k0 in range(W * H):
            if seen[k0] or (self.idx[k0] & M) == bg: continue
            stack = [k0]; seen[k0] = 1; comp = []
            while stack:
                k = stack.pop(); comp.append(k); x, y = k % W, k // W
                for dy in (-1, 0, 1):
                    for dx in (-1, 0, 1):
                        X, Y = x + dx, y + dy
                        if 0 <= X < W and 0 <= Y < H:
                            kk = Y * W + X
                            if not seen[kk] and (self.idx[kk] & M) != bg: seen[kk] = 1; stack.append(kk)
            comps.append(comp)
        self._ckey = key; self._comps = comps; return comps
    def encode(self):
        if self.pm == 0:
            out = bytearray(self.wh * 2 * self.h)
            for i in range(0, len(self.idx), 2): out[i // 2] = self.idx[i] | (self.idx[i + 1] << 4)
            return bytes(out)
        return bytes(self.idx)
def draw_row(t, fonts, M, rect, style, align, text, phase):
    x0, y0, w, h = rect; W = t.W; pal = t.palette(M)
    vals = Counter(t.idx[(y0 + j) * W + x0 + i] & M for j in range(h) for i in range(w) if x0 + i < W and y0 + j < t.h)
    bg = vals.most_common(1)[0][0]
    layer_vals = [v for v in range(16 if t.pm == 0 else 256) if v & ~M == 0]
    ink = max(layer_vals, key=lambda v: abs(lum(pal[v]) - lum(pal[bg])))
    lb, li = lum(pal[bg]), lum(pal[ink])
    shades = [v for v in layer_vals if min(lb, li) <= lum(pal[v]) <= max(lb, li)]
    if phase == 'draw': bg = t._bg[M]
    else: t.__dict__.setdefault('_bg', {})[M] = bg
    # clear the original glyphs: every ink component (8-connected, on this layer) whose centre lies in the rect,
    # so strokes that spill outside the rect go too and neighbouring messages/digits stay untouched
    for comp in t.components(M, bg):
        xs = [k % W for k in comp]; ys = [k // W for k in comp]
        cx = (min(xs) + max(xs)) / 2; cy = (min(ys) + max(ys)) / 2
        if phase == 'clear' and x0 - 1 <= cx < x0 + w + 1 and y0 - 1 <= cy < y0 + h + 1:
            for k in comp:
                if k in t.keep.get(M, ()): continue
                t.idx[k] = (t.idx[k] & ~M & 0xff) | bg
    if phase == 'clear' or not text: return None
    if style == 'auto': style = 'comm10' if h <= 12 else 'small' if h <= 17 else 'text'
    order = {'text': ['text', 'small'], 'small': ['small'], 'comm10': ['comm10']}[style]
    note = None
    for st in order:
        f = fonts[st]; tw = f.width(text)
        if tw <= w: break
    scale = 1.0
    if tw > w:
        scale = w / tw; note = f'squeezed to {scale:.2f}' + (' (too long)' if scale < 0.75 else '')
    if f.h > h: note = (note or '') + f' font {f.h}px > slot {h}px'
    RW, RH, img = render(f, text, scale)
    ox = x0 if align == 'l' else x0 + (w - RW) // 2 if align == 'c' else x0 + w - RW
    oy = y0 + max(0, (h - RH) // 2)
    for j in range(min(RH, h)):
        for i in range(RW):
            a = img[j][i]
            if a < 48: continue
            target = lb + (li - lb) * a / 255
            v = min(shades, key=lambda s: abs(lum(pal[s]) - target))
            X, Y = ox + i, oy + j
            if x0 <= X < x0 + w and 0 <= X < W and Y < t.h: k = Y * W + X; t.idx[k] = (t.idx[k] & ~M & 0xff) | v
    return note
def tex24(data, rs, ix, col, fonts):
    """24-bit TIM (e.g. the news still 103/000/000): clear each row's rect to the background and draw the text in
    the image's own ink colour. Returns (w_halfwords, h, pixel bytes, notes)."""
    p = 8; bl, x, y, w, h = struct.unpack('<IHHHH', data[p:p + 12]); px = bytearray(data[p + 12:p + 12 + w * h * 2])
    W = w * 2 // 3; notes = []
    def at(X, Y): k = (Y * W + X) * 3; return tuple(px[k:k + 3])
    allc = Counter(at(X, Y) for Y in range(h) for X in range(W))
    bg = allc.most_common(1)[0][0]; ink = max(allc, key=lambda c: sum(abs(a - b) for a, b in zip(c, bg)))
    for r in rs:
        text = r[ix[col]] if ix[col] < len(r) else ''
        if not text and col == 'translation' and 'english_reference' in ix: text = r[ix['english_reference']]
        if not text or text == '=': continue
        if text == '~': text = ''
        x0, y0, rw, rh = (int(v) for v in r[ix['rect']].split(','))
        for Y in range(y0, min(h, y0 + rh)):
            for X in range(x0, min(W, x0 + rw)): k = (Y * W + X) * 3; px[k:k + 3] = bytes(bg)
        if not text: continue
        f = fonts[{'comm10': 'comm10', 'small': 'small'}.get(r[ix['style']], 'comm10')]; tw = f.width(text); sc = 1.0
        if tw > rw: sc = rw / tw; notes.append(f"  {r[ix['id']]}: squeezed to {sc:.2f}: {text}")
        RW, RH, img = render(f, text, sc)
        for j in range(min(RH, rh)):
            for i in range(min(RW, rw)):
                a_ = img[j][i]
                if a_ < 24: continue
                k = ((y0 + j) * W + x0 + i) * 3; px[k:k + 3] = bytes(int(b + (c - b) * a_ / 255) for b, c in zip(bg, ink))
    return w, h, bytes(px), notes
def main():
    ap = argparse.ArgumentParser(); ap.add_argument('table'); ap.add_argument('out')
    ap.add_argument('--disc', action='append', default=[]); ap.add_argument('--bpb'); ap.add_argument('--font', default=os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'assets', 'font', 'hudfont.fnt'))
    ap.add_argument('--column', default=None); ap.add_argument('--preview')
    a = ap.parse_args(); fonts = load_fnt(a.font)
    rows = [l.rstrip('\n').split('\t') for l in open(a.table, encoding='utf-8') if l.strip() and not l.startswith('#')]
    hdr = rows[0]; ix = {k: i for i, k in enumerate(hdr)}; rows = rows[1:]
    col = a.column or ('translation' if 'translation' in ix else 'english')
    discs = {}
    for d in a.disc:
        k, v = d.split('=', 1)
        from bpbfs import BPB; discs[k] = BPB(v)
    def get(disc, path):
        if a.bpb: return open(os.path.join(a.bpb, path), 'rb').read()
        b = discs.get(disc) or discs.get('jp1'); return b.get(path)
    by_tex = defaultdict(list)
    for r in rows: by_tex[(r[ix['disc']], r[ix['path']], r[ix['hash']])].append(r)
    out = []; problems = 0
    for (disc, path, h), rs in by_tex.items():
        data = get(disc, path)
        if struct.unpack('<I', data[4:8])[0] & 7 == 3:
            from texinv import fnv, tim_blocks
            hv = fnv(tim_blocks(data)[1][4])
            if f'{hv:016x}' != h: print('hash mismatch', path); continue
            w, hh, px, notes = tex24(data, rs, ix, col, fonts)
            for n_ in notes: print(n_)
            problems += len(notes); out.append((hv, w, hh, px, 1))
            if a.preview:
                from PIL import Image
                os.makedirs(a.preview, exist_ok=True)
                Image.frombytes('RGB', (w * 2 // 3, hh), px).resize((w * 4 // 3, hh * 2), 0).save(os.path.join(a.preview, f'{h[:8]}_24.png'))
            continue
        try: t = Tex(data)
        except Exception as e: print('skip', path, e); continue
        if f'{t.hash:016x}' != h: print('hash mismatch', path, f'{t.hash:016x}', h); continue
        changed = False
        t.keep = {}
        for r in rs:   # rows whose text is '=' keep their pixels (e.g. digits the game cuts out for numbers)
            if (r[ix[col]] if ix[col] < len(r) else '') == '=':
                x0, y0, w, hh = (int(v) for v in r[ix['rect']].split(','))
                t.keep.setdefault(int(r[ix['mask']], 16), set()).update((y0 + j) * t.W + x0 + i for j in range(hh) for i in range(w))
        for M in set(int(r[ix['mask']], 16) for r in rs):   # glyph components of the untouched original, per layer
            vals = Counter(v & M for v in t.idx); t.components(M, vals.most_common(1)[0][0]); t.__dict__.setdefault('_saved', {})[M] = (t._ckey, t._comps)
        for phase in ('clear', 'draw'):
            for r in rs:
                M_ = int(r[ix['mask']], 16)
                if M_ in t._saved: t._ckey, t._comps = t._saved[M_]
                text = r[ix[col]] if ix[col] < len(r) else ''
                if not text and col == 'translation' and 'english_reference' in ix: text = r[ix['english_reference']]   # untranslated -> English
                if col == 'japanese' or not text or text == '=': continue
                rect = tuple(int(v) for v in r[ix['rect']].split(','))
                if text == '~': text = ''   # '~' = clear the Japanese, draw nothing
                note = draw_row(t, fonts, M_, rect, r[ix['style']], r[ix['align']], text, phase); changed = True
                if note: problems += 1; print(f"  {r[ix['id']]}: {note}: {text}")
        if changed:
            px = t.encode()
            # dialogue textures (mail/news/briefing pages, radio comm lines): voice subtitles yield to them on screen
            dlg = 1 if re.search(r'/0(01|03)/000\.u\.tim$|/015\.u/001\.tim$', path) else 0
            out.append((int(h, 16), t.wh, t.h, px, dlg))
            if a.preview:
                from PIL import Image
                os.makedirs(a.preview, exist_ok=True)
                for M in sorted(set(int(r[ix['mask']], 16) for r in rs)):
                    pal = t.palette(M); im = Image.new('RGB', (t.W, t.h))
                    def rgb(c): return ((c & 31) << 3, ((c >> 5) & 31) << 3, ((c >> 10) & 31) << 3)
                    im.putdata([rgb(pal[i & M]) for i in t.idx]); im.resize((t.W * 2, t.h * 2), 0).save(os.path.join(a.preview, f'{h[:8]}_{M:x}.png'))
    with open(a.out, 'wb') as f:
        f.write(b'ACT2' + struct.pack('<I', len(out)))
        for hv, w, hh, px, dlg in out: f.write(struct.pack('<QHHH', hv, w, hh, dlg) + px)
    print(f'{len(out)} textures, {len(rows)} rows, {problems} rows needing attention -> {a.out}')
if __name__ == '__main__': main()
