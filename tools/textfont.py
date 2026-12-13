"""Fonts for translated text images, built from the game's own Latin font sheet (hudfont.fnt):
'text' (16 px pitch, for 20 px page/menu lines), 'small' (14 px), and 'comm10', a 10 px variant of 'small' for the
10 px radio comm lines: per glyph the two most redundant rows of the 11-row body are dropped and one descender row kept."""
import struct
class Font:
    def __init__(self, glyphs, height, base, space, kern=None):
        self.g = glyphs; self.h = height; self.base = base; self.space = space
    def adv(self, ch):
        g = self.g.get(ch)
        return self.space if not g else g['w'] + 1 + g.get('lb', 0) + g.get('adv', 0)
    def width(self, s): return sum(self.adv(c) for c in s) - (1 if s else 0)
def load_fnt(path):
    d = open(path, 'rb').read(); n = d[4]; p = 5; st = {}
    raw = []
    for i in range(n):
        name = d[p:p + 8].rstrip(b'\0').decode(); h, base, sp = d[p + 8:p + 11]
        gl = [struct.unpack_from('<BBBbb', d, p + 11 + 5 * c) for c in range(128)]; p += 11 + 640; raw.append((name, h, base, sp, gl))
    atlas = d[p:p + 65536]
    for name, h, base, sp, gl in raw:
        glyphs = {}
        for c in range(128):
            x, y, w, lb, adv = gl[c]
            if not w: continue
            rows = [[atlas[(y + yy) * 256 + x + xx] for xx in range(w)] for yy in range(h)]
            glyphs[chr(c)] = dict(w=w, lb=lb, adv=adv, rows=rows)
        st[name] = Font(glyphs, h, base, sp)
    # the extracted small-font period is a 1 px sliver: use a 2x2 dot on the baseline
    for nm in ('small',):
        f = st[nm]; h = f.h; dot = [[0, 0] for _ in range(h)]
        for yy in (9, 10): dot[yy] = [248, 248]
        f.g['.'] = dict(w=2, lb=0, adv=0, rows=dot)
    st['comm10'] = derive_comm10(st['small'])
    return st
def derive_comm10(small):
    """10 px rows: 8 body rows + 2 descender rows. The same 3 body rows are dropped from every glyph (chosen to lose
    the least over the whole font), so stems and proportions stay consistent."""
    import itertools
    best = None
    for drop in itertools.combinations(range(1, 10), 3):
        cost = 0
        for g in small.g.values():
            body = g['rows'][0:11]
            for i in drop:
                prev = body[i - 1] if i - 1 not in drop else body[i - 2]
                cost += sum(1 for a, b in zip(body[i], prev) if (a > 0) != (b > 0))
        if best is None or cost < best[0]: best = (cost, drop)
    drop = best[1]; g2 = {}
    for ch, g in small.g.items():
        rows = [r for i, r in enumerate(g['rows'][0:11]) if i not in drop] + g['rows'][11:13]
        g2[ch] = dict(w=g['w'], lb=g['lb'], adv=g['adv'], rows=rows)
    return Font(g2, 10, 8, small.space)
def render(font, text, scale_x=1.0):
    """-> (width, height, intensity rows 0..255)"""
    W = max(1, font.width(text)); H = font.h
    img = [[0] * W for _ in range(H)]; x = 0
    for c in text:
        g = font.g.get(c)
        if g:
            px = x + g['lb']
            for yy, row in enumerate(g['rows'][:H]):
                for xx, v in enumerate(row):
                    if v and 0 <= px + xx < W: img[yy][px + xx] = max(img[yy][px + xx], min(255, v * 255 // 248))
        x += font.adv(c)
    if scale_x < 1.0:   # horizontal squeeze by area averaging (keeps shading), used only when a line must fit
        NW = max(1, int(W * scale_x + 0.999)); out = [[0] * NW for _ in range(H)]
        for y in range(H):
            for nx in range(NW):
                a = nx / scale_x; b = (nx + 1) / scale_x; s = 0.0; x0 = int(a)
                while x0 < b and x0 < W:
                    cov = min(b, x0 + 1) - max(a, x0); s += img[y][x0] * cov; x0 += 1
                out[y][nx] = min(255, int(s * scale_x + 0.5))
        img = out; W = NW
    return W, H, img
