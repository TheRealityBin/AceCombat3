"""Merge lang/ency/<dir>[_1].txt (English prose; blank line = paragraph break) into lang/text.tsv for the Data
Swallow encyclopedia textures <dir>/000.u/000.tim (or 001.tim for '_1'): 144x198, two 2-bit layers, 11 lines of
18 px each (layer 3 first, then layer c). Text is word-wrapped with the 'small' font into the 22 slots; a paragraph
break costs a blank slot only while there is room. Every slot holding Japanese ink gets a row ('~' = clear only, if unused)."""
import sys, os, glob
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from textslots import decode
from texinv import fnv, tim_blocks
from textfont import load_fnt
from collections import Counter
root = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
font = load_fnt(os.path.join(root, 'assets/font/hudfont.fnt'))['small']
tsv = os.path.join(root, 'lang/text.tsv')
lines = open(tsv, encoding='utf-8').read().split('\n')
head = [l for l in lines if l.startswith('#') or l.startswith('id\t')]; body = [l for l in lines if l and not l.startswith('#') and not l.startswith('id\t')]
def wrap(par, W):
    out = []; cur = ''
    for w in par.split():
        t = (cur + ' ' + w).strip()
        if font.width(t) <= W or not cur: cur = t
        else: out.append(cur); cur = w
    if cur: out.append(cur)
    return out
n = 0
for f in sorted(glob.glob(os.path.join(root, 'lang/ency/*.txt'))):
    b = os.path.basename(f)[:-4]; d, sub = (b.split('_') + ['0'])[:2]
    path = f'{d}/001/000.u.tim' if sub == '001' else f'{d}/000.u/00{sub}.tim'   # '<dir>_001' = 36x198 news panel
    data = open(os.path.join(root, 'bpb/jp', path), 'rb').read(); h = f'{fnv(tim_blocks(data)[1][4]):016x}'
    t = decode(data); W, H, idx = t['W'], t['H'], t['idx']
    NL = H // 18; TW = min(W, 146); SL = [(m, L) for m in ('3', 'c') for L in range(NL)]
    used = set()
    for m in ('3', 'c'):
        M = 3 if m == '3' else 12; v = [i & M for i in idx]; bg = Counter(v).most_common(1)[0][0]
        for L in range(NL):
            if any(v[y * W + x] != bg for y in range(L * 18, min(H, L * 18 + 18)) for x in range(W)): used.add((m, L))
    pars = [p for p in open(f, encoding='utf-8').read().split('\n\n') if p.strip() and not p.startswith('#')]
    wr = [wrap(' '.join(p.split()), TW - 2) for p in pars]
    total = sum(len(w) for w in wr)
    gaps = max(0, min(len(wr) - 1, len(SL) - total))
    seq = []
    for i, w in enumerate(wr):
        seq += w
        if i < len(wr) - 1 and gaps > 0: seq.append(''); gaps -= 1
    if len(seq) > len(SL): print(f'  OVERFLOW {path}: {len(seq)} lines > {len(SL)}'); seq = seq[:len(SL)]
    body = [l for l in body if l.split('\t')[2] != path]
    for k, (m, L) in enumerate(SL):
        en = (seq[k] if k < len(seq) else '') or '~'
        if en == '~' and (m, L) not in used: continue
        body.append('\t'.join([f'{h[:8]}.{m}.{L:02d}', 'jp1', path, m, h, f'0,{L * 18},{TW},18', 'small', 'l', '(encyclopedia text)' if (m, L) in used else '', en])); n += 1
    print(f'  {path}: {len(seq)}/{len(SL)} lines')
open(tsv, 'w', encoding='utf-8').write('\n'.join(head + body) + '\n')
print('ency rows', n, '/ table rows', len(body))
