"""Build hudfont.fnt (runtime subtitle font) from the game's own Latin font TIM (BPB entry 112, item 6 on the
Japanese disc). Pure standard library, same result as mkfont.py + fontbin.py.
usage: font_from_disc.py <tim file> <out.fnt>     (or import build_fnt(tim_bytes) -> bytes)"""
import struct, sys
KERN = {'l': (-1, 0), 'r': (0, -1)}
SETS = {'small': (0, 14, 11), 'large': (42, 20, 16), 'text': (192, 16, 13)}
ROWS = [0x21, 0x41, 0x61]
def decode_tim(d):
    fl = struct.unpack('<I', d[4:8])[0]; pm = fl & 7; p = 8; cl = None
    if fl & 8:
        bl, cx, cy, cw, ch = struct.unpack('<IHHHH', d[p:p + 12]); cl = struct.unpack(f'<{cw * ch}H', d[p + 12:p + 12 + cw * ch * 2]); p += bl
    bl, x, y, w, h = struct.unpack('<IHHHH', d[p:p + 12]); px = d[p + 12:p + bl]
    if pm == 0:
        W = w * 4; cols = [cl[(px[i // 2] >> (4 * (i & 1))) & 15] for i in range(W * h)]
    elif pm == 1:
        W = w * 2; cols = [cl[px[i]] for i in range(W * h)]
    elif pm == 2:
        W = w; cols = list(struct.unpack(f'<{w * h}H', px[:w * h * 2]))
    else: raise ValueError('24-bit TIM not supported for the font')
    lum = [0] * (W * h); on = [False] * (W * h)
    for i, c in enumerate(cols):
        if c:   # colour 0 is transparent
            on[i] = True; lum[i] = max((c & 31) << 3, ((c >> 5) & 31) << 3, ((c >> 10) & 31) << 3)
    return W, h, lum, on
def extract(W, on, y0, pitch):
    g = {}
    for r, b in enumerate(ROWS):
        for c in range(32):
            cp = b + c
            if cp > 0x7a: break
            def col_sum(x0, x1): return sum(on[(y0 + r * pitch + yy) * W + c * 8 + xx] for yy in range(pitch) for xx in range(x0, x1))
            occ = [any(on[(y0 + r * pitch + yy) * W + c * 8 + xx] for yy in range(pitch)) for xx in range(8)]
            runs = []; st = None
            for i, v in enumerate(occ + [False]):
                if v and st is None: st = i
                if not v and st is not None: runs.append((st, i)); st = None
            if not runs: continue
            best = max(runs, key=lambda rr: col_sum(*rr)); a0, a1 = best
            for r0, r1 in runs:
                if r1 <= a0 and a0 - r1 <= 1 and col_sum(r0, r1) > 2: a0 = r0
                if r0 >= a1 and r0 - a1 <= 1 and col_sum(r0, r1) > 2: a1 = r1
            g[cp] = dict(x=c * 8 + a0, y=y0 + r * pitch, w=a1 - a0)
    g[0x20] = dict(x=0, y=0, w=0)
    return g
def build_fnt(tim):
    W, H, lum, on = decode_tim(tim); assert (W, H) == (256, 256), (W, H)
    out = bytearray(b'ACF1'); out.append(3)
    for k in ('small', 'large', 'text'):
        y0, p, base = SETS[k]; g = extract(W, on, y0, p)
        if k == 'text':
            for ch, (lb, ad) in KERN.items(): g[ord(ch)]['lb'] = lb; g[ord(ch)]['adv'] = ad
        out += k.encode().ljust(8, b'\0') + bytes([p, base, 4 if k != 'large' else 5])
        for c in range(128):
            gl = g.get(c)
            out += struct.pack('<BBBbb', gl['x'], gl['y'], gl['w'], gl.get('lb', 0), gl.get('adv', 0)) if gl else b'\0\0\0\0\0'
    out += bytes(lum)
    return bytes(out)
if __name__ == '__main__':
    open(sys.argv[2], 'wb').write(build_fnt(open(sys.argv[1], 'rb').read()))
