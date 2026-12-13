"""Map functions of one build to another by masked instruction signatures (relocations masked):
jal/j targets, lui immediates, the low halves that pair with them, and $gp-relative offsets are ignored.
usage: sigmap.py <src_img@base|exe> <src_funcs.json> <dst_img> <dst_lo> <dst_hi> <out.json>"""
import sys, json, struct
sys.path.insert(0, __import__('os').path.dirname(__import__('os').path.abspath(__file__)))
from mips import Image
src = Image(sys.argv[1]); F = json.load(open(sys.argv[2]))['functions']; dst = Image(sys.argv[3])
lo, hi = int(sys.argv[4], 16), int(sys.argv[5], 16)
def masked(img, a, n):
    out = []; hi_regs = set()
    for k in range(n):
        w = img.word(a + 4 * k); op = w >> 26; rs = (w >> 21) & 31; rt = (w >> 16) & 31
        if op in (2, 3): w &= 0xfc000000
        elif op == 0x0f: w &= 0xffff0000; hi_regs.add(rt)
        elif op in (0x08, 0x09, 0x0d, 0x20, 0x21, 0x23, 0x24, 0x25, 0x28, 0x29, 0x2b, 0x22, 0x26, 0x2a, 0x2e, 0x32, 0x3a) and (rs in hi_regs or rs == 28):
            w &= 0xffff0000
        out.append(w)
    return tuple(out)
# index destination by first 6 masked words
idx = {}
for a in range(lo, hi - 24, 4):
    idx.setdefault(masked(dst, a, 6), []).append(a)
res = {}; amb = 0
for f in F:
    n = (f['end'] - f['start']) // 4
    if n < 6: continue
    key = masked(src, f['start'], 6); cands = idx.get(key, [])
    full = masked(src, f['start'], n)
    ok = [c for c in cands if c + 4 * n <= hi and masked(dst, c, n) == full]
    if len(ok) == 1: res[f['start']] = ok[0]
    elif len(ok) > 1: amb += 1
json.dump({f'{k:08x}': f'{v:08x}' for k, v in sorted(res.items())}, open(sys.argv[6], 'w'), indent=0)
print('mapped', len(res), 'of', len(F), 'ambiguous', amb)
