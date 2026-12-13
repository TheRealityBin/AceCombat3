"""Candidate translation rows for text textures: per palette row (layer) of the TIM, find message slots on the
layer's bits; widen slots to rectangles the game was seen sampling (AC3_SAMPLOG logs). Writes a TSV plus review
crops (each slot shown through its own palette, numbered).
usage: textcand.py <bpb root> <list.tsv: hash path> <samplog,...> <out.tsv> <crop dir> [--pages]"""
import sys, os, struct
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from textslots import decode, line_pitch
from collections import Counter
def mask_of(pal, present):
    M = 0
    for b in range(4):
        if any(pal[i] != pal[i ^ (1 << b)] for i in present): M |= 1 << b
    return M
def slots_on(vals, W, H, bg, pitch_hint=None):
    prof = [sum(1 for x in range(W) if vals[y * W + x] != bg) for y in range(H)]
    bands = []; st = None
    for y, v in enumerate(prof + [0]):
        if v and st is None: st = y
        if not v and st is not None: bands.append((st, y)); st = None
    P = pitch_hint or line_pitch(prof); out = []
    for y0, y1 in bands:
        if P and y1 - y0 > P * 1.4:
            cuts = [y0]; y = y0
            while y + P < y1 - P * 0.4:
                c = min(range(y + P - 3, min(y + P + 4, y1)), key=lambda r: prof[r]); cuts.append(c); y = c
            cuts.append(y1); out += [(a, b) for a, b in zip(cuts, cuts[1:]) if b > a]
        else: out.append((y0, y1))
    slots = []
    for y0, y1 in out:
        cols = [any(vals[y * W + x] != bg for y in range(y0, y1)) for x in range(W)]
        st = None; gap = 0; last = 0
        for x, c in enumerate(cols + [False] * 20):
            if c:
                if st is None: st = x
                last = x; gap = 0
            elif st is not None:
                gap += 1
                if gap >= 14: slots.append((st, y0, last + 1 - st, y1 - y0)); st = None
    return slots
if __name__ == '__main__':
    root, lst, logs, out, crops = sys.argv[1:6]; os.makedirs(crops, exist_ok=True)
    samp = {}
    for f in logs.split(','):
        for l in open(f):
            r = l.rstrip('\n').split('\t')
            if len(r) < 10: continue
            samp.setdefault(r[1], set()).add((int(r[3]), int(r[4]), int(r[5]), int(r[6]), r[9][:64]))
    from PIL import Image, ImageDraw
    rows = []
    for ln in open(lst):
        h, p = ln.split('\t')[:2]; p = p.strip()
        t = decode(open(os.path.join(root, p), 'rb').read()); W, H, idx = t['W'], t['H'], t['idx']
        pals = []
        clut = t['clut'] or []
        for r0 in range(0, len(clut), 16): pals.append(clut[r0:r0 + 16])
        for sx0, sy0, sx1, sy1, ph in samp.get(h, ()):
            pal = [int(ph[i:i + 4], 16) for i in range(0, 64, 4)]
            if pal not in pals: pals.append(pal)
        present = set(idx); seen_masks = set()
        for pal in pals:
            M = mask_of(pal, present)
            if not M or M in seen_masks: continue
            seen_masks.add(M)
            vals = [i & M for i in idx]; bg = Counter(vals).most_common(1)[0][0]
            sl = slots_on(vals, W, H, bg)
            # widen with sampled rectangles drawn through a palette with the same mask
            for sx0, sy0, sx1, sy1, ph in samp.get(h, ()):
                sp = [int(ph[i:i + 4], 16) for i in range(0, 64, 4)]
                if mask_of(sp, present) != M: continue
                for k, (x, y, w, hh) in enumerate(sl):
                    if x < sx1 + 1 and sx0 < x + w and y < sy1 + 1 and sy0 < y + hh:
                        nx0 = min(x, sx0); ny0 = min(y, sy0); nx1 = max(x + w, sx1 + 1); ny1 = max(y + hh, sy1 + 1)
                        sl[k] = (nx0, ny0, nx1 - nx0, ny1 - ny0)
            sl = [(x, y, min(w, W - x), min(hh, H - y)) for x, y, w, hh in sl if x < W and y < H]
            palhex = ''.join(f'{c:04x}' for c in pal)
            for k, (x, y, w, hh) in enumerate(sl):
                rid = f'{h[:8]}.{M:x}.{k:02d}'
                rows.append((rid, p, h, f'{x},{y},{w},{hh}', palhex))
                # crop through the palette
                im = Image.new('RGB', (w, hh))
                def rgb(c): return ((c & 31) << 3, ((c >> 5) & 31) << 3, ((c >> 10) & 31) << 3)
                im.putdata([rgb(pal[(idx[(y + j) * W + x + i] & M) | 0]) if True else 0 for j in range(hh) for i in range(w)])
                im.save(os.path.join(crops, rid + '.png'))
    with open(out, 'w', encoding='utf-8') as o:
        o.write('id\tpath\thash\trect\tclut\n')
        for r in rows: o.write('\t'.join(r) + '\n')
    print(len(rows), 'candidate rows')
