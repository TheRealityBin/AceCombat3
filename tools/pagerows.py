"""Merge lang/pages/<dir>_<sub>.txt (line key, japanese, english) into lang/text.tsv as 'text' rows of page textures
(<dir>/<sub>/000.u.tim). 20 px lines; width 250 for briefings (003), 200 for mail/news (001), widened to the Japanese
ink if it is wider. Existing rows of that texture are replaced. Prints lines that would need squeezing."""
import sys, os, glob
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from textslots import decode
from texinv import fnv, tim_blocks
from textfont import load_fnt
from collections import Counter
root = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
font = load_fnt(os.path.join(root, 'assets/font/hudfont.fnt'))
tsv = os.path.join(root, 'lang/text.tsv')
lines = open(tsv, encoding='utf-8').read().split('\n')
head = [l for l in lines if l.startswith('#') or l.startswith('id\t')]; body = [l for l in lines if l and not l.startswith('#') and not l.startswith('id\t')]
n = 0; tight = []
for f in sorted(glob.glob(os.path.join(root, 'lang/pages/*.txt'))):
    parts = os.path.basename(f)[:-4].split('_')
    if len(parts) == 2: d, s = parts; path = f'{d}/{s}/000.u.tim'
    else: d, s = parts[0], parts[1]; path = '/'.join(parts) + '.tim'
    data = open(os.path.join(root, 'bpb/jp', path), 'rb').read(); h = f'{fnv(tim_blocks(data)[1][4]):016x}'
    t = decode(data); W, idx = t['W'], t['idx']
    body = [l for l in body if l.split('\t')[2] != path]
    base = 250 if s in ('003', '004', '005') else 200
    for ln in open(f, encoding='utf-8'):
        if ln.startswith('#') or not ln.strip(): continue
        key, jp, en = ln.rstrip('\n').split('\t')
        mk, L = key.split('.'); M = 3 if mk == '3' else 0xc; L = int(L)
        v = [i & M for i in idx]; bg = Counter(v).most_common(1)[0][0]
        xs = [x for y in range(L * 20, L * 20 + 20) for x in range(W) if v[y * W + x] != bg]
        w = min(W, max(base, (max(xs) + 2) if xs else 0))
        ew = font['text'].width(en)
        if ew > w: tight.append((ew / w, f'{d}/{s} {key}', en))
        body.append('\t'.join([f'{h[:8]}.{mk}.{L:02d}', 'jp1', path, mk, h, f'0,{L * 20},{w},20', 'text', 'l', jp, en])); n += 1
open(tsv, 'w', encoding='utf-8').write('\n'.join(head + body) + '\n')
for r, k, e in sorted(tight, reverse=True): print(f'  {r:.2f} {k}: {e}')
print('page rows', n, '/ table rows', len(body))
