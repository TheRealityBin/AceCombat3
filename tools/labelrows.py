"""Merge lang/labels/<set>.txt into lang/text.tsv: one full-texture label row per texture (mask f, rect = whole
texture). Each file's header names the path pattern with NNN for the key: '# 122/000/NNN.u.tim - ...'."""
import sys, os, glob
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from textslots import decode
from texinv import fnv, tim_blocks
from textfont import load_fnt
root = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
font = load_fnt(os.path.join(root, 'assets/font/hudfont.fnt'))
tsv = os.path.join(root, 'lang/text.tsv')
lines = open(tsv, encoding='utf-8').read().split('\n')
head = [l for l in lines if l.startswith('#') or l.startswith('id\t')]; body = [l for l in lines if l and not l.startswith('#') and not l.startswith('id\t')]
n = 0
for f in sorted(glob.glob(os.path.join(root, 'lang/labels/*.txt'))):
    src = open(f, encoding='utf-8').read().split('\n'); pat = src[0][2:].split()[0]
    ents = [ln.split('\t') for ln in src[1:] if ln.strip() and not ln.startswith('#')]
    nper = {}
    for key, jp, en in ents: nper[key.split('.')[0]] = nper.get(key.split('.')[0], 0) + 1
    for key, jp, en in ents:
        k0, ln_ = (key.split('.') + ['0'])[:2]; path = pat.replace('NNN', k0)   # 'NNN.i' = line i of an N-line label
        data = open(os.path.join(root, 'bpb/jp', path), 'rb').read(); h = f'{fnv(tim_blocks(data)[1][4]):016x}'
        t = decode(data); W, H = t['W'], t['H']
        if ln_ == '0': body = [l for l in body if l.split('\t')[2] != path]
        N = nper[k0]; bh = H // N; y0 = int(ln_) * bh
        st = 'text' if bh >= 18 else 'small' if bh >= 14 else 'comm10'
        if font[st].width(en) > W and font['small'].width(en) > W: print(f'  tight {path}: {en} ({font["small"].width(en)}/{W})')
        body.append('\t'.join([f'{h[:8]}.f.{int(ln_):02d}', 'jp1', path, 'f', h, f'0,{y0},{W},{bh}', st, 'l', jp, en])); n += 1
open(tsv, 'w', encoding='utf-8').write('\n'.join(head + body) + '\n')
print('label rows', n, '/ table rows', len(body))
