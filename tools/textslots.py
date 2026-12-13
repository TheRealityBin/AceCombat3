"""Text slots in a 4bpp/8bpp text texture: background index, ink shades, and the message rectangles
(rows of ink grouped into lines, split into separate messages at wide horizontal gaps)."""
import struct
def decode(d):
    fl = struct.unpack('<I', d[4:8])[0]; pm = fl & 7; p = 8; clut = None; cxy = None
    if fl & 8:
        bl, cx, cy, cw, ch = struct.unpack('<IHHHH', d[p:p + 12]); clut = list(struct.unpack(f'<{cw * ch}H', d[p + 12:p + 12 + cw * ch * 2])); cxy = (cx, cy, cw, ch); p += bl
    bl, x, y, w, h = struct.unpack('<IHHHH', d[p:p + 12]); px = d[p + 12:p + 12 + w * h * 2]
    px = px + bytes(w * h * 2 - len(px))
    if pm == 0: W = w * 4; idx = [(px[i // 2] >> (4 * (i & 1))) & 15 for i in range(W * h)]
    elif pm == 1: W = w * 2; idx = list(px[:W * h])
    else: raise ValueError('not paletted')
    return dict(mode=pm, W=W, H=h, idx=idx, clut=clut, vram=(x, y, w, h), clut_vram=cxy)
def lum(c): return ((c & 31) * 3 + ((c >> 5) & 31) * 6 + ((c >> 10) & 31)) / 10 * 8
def line_pitch(prof):
    best = None
    for P in range(12, 30):
        for o in range(P):
            cut = [prof[y] for y in range(o, len(prof), P)]
            if len(cut) < 3: continue
            sc = sum(cut) / len(cut)
            if best is None or sc < best[0] - 0.01: best = (sc, P, o)
    return best[1] if best else None
def analyse(t):
    from collections import Counter
    W, H, idx, clut = t['W'], t['H'], t['idx'], t['clut']
    cnt = Counter(idx); bg = cnt.most_common(1)[0][0]
    ink = [i for i in cnt if i != bg]
    prof = [sum(1 for x in range(W) if idx[y * W + x] != bg) for y in range(H)]
    rows = [v > 0 for v in prof]
    bands = []; st = None
    for y, r in enumerate(rows + [False]):
        if r and st is None: st = y
        if not r and st is not None: bands.append((st, y)); st = None
    # tall bands are several touching lines: cut them at the line pitch, at the quietest rows
    pitch = line_pitch(prof)
    out = []
    for y0, y1 in bands:
        if pitch and y1 - y0 > pitch * 1.4:
            cuts = [y0]; y = y0
            while y + pitch < y1 - pitch * 0.4:
                c = min(range(y + pitch - 3, min(y + pitch + 4, y1)), key=lambda r: prof[r]); cuts.append(c); y = c
            cuts.append(y1)
            out += [(a, b) for a, b in zip(cuts, cuts[1:]) if b > a]
        else: out.append((y0, y1))
    bands = out
    slots = []
    for y0, y1 in bands:
        cols = [any(idx[y * W + x] != bg for y in range(y0, y1)) for x in range(W)]
        segs = []; st = None; gap = 0
        for x, c in enumerate(cols + [False] * 20):
            if c:
                if st is None: st = x
                last = x; gap = 0
            elif st is not None:
                gap += 1
                if gap >= 14: segs.append((st, last + 1)); st = None
        for x0, x1 in segs: slots.append((x0, y0, x1 - x0, y1 - y0))
    return bg, ink, slots
