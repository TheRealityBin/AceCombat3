"""Merge lang/comm/<mission>.txt (line key, japanese, english) into lang/text.tsv as comm10 rows.
Rect width = max(180, the Japanese ink width), 10 px lines; existing rows of that texture are replaced."""
import sys, os, glob, struct
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from textslots import decode
from texinv import fnv, tim_blocks
from collections import Counter
root = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
tsv = os.path.join(root, 'lang/text.tsv')
lines = open(tsv, encoding='utf-8').read().split('\n')
head = [l for l in lines if l.startswith('#') or l.startswith('id\t')]; body = [l for l in lines if l and not l.startswith('#') and not l.startswith('id\t')]
for f in sorted(glob.glob(os.path.join(root, 'lang/comm/*.txt'))):
    m = os.path.basename(f)[:-4]; path = f'{m}/015.u/001.tim'
    data = open(os.path.join(root, 'bpb/jp', path), 'rb').read(); h = f'{fnv(tim_blocks(data)[1][4]):016x}'
    t = decode(data); W, idx = t['W'], t['idx']
    body = [l for l in body if l.split('\t')[2] != path]
    for ln in open(f, encoding='utf-8'):
        if ln.startswith('#') or not ln.strip(): continue
        key, jp, en = ln.rstrip('\n').split('\t')
        mk, L = key.split('.'); M = 3 if mk == '3' else 0xc; L = int(L)
        v = [i & M for i in idx]; bg = Counter(v).most_common(1)[0][0]
        xs = [x for y in range(L * 10, L * 10 + 10) for x in range(W) if v[y * W + x] != bg]
        w = max(180, (max(xs) + 2) if xs else 0); w = min(w, W)
        body.append('\t'.join([f'{h[:8]}.{mk}.{L:02d}', 'jp1', path, mk, h, f'0,{L * 10},{w},10', 'comm10', 'l', jp, en]))
open(tsv, 'w', encoding='utf-8').write('\n'.join(head + body) + '\n')
print('rows', len(body))
