"""Reading sheets for untranslated page textures (*/001|003/000.u.tim): every used 20 px line of each layer,
2x zoom, labelled '<dir>/<layer>.<line>', two columns per sheet -> work/pages/pNNN.png + index.tsv."""
import sys, os, csv, re
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from textslots import decode
from PIL import Image, ImageDraw
from collections import Counter
PAT = sys.argv[1] if len(sys.argv) > 1 else r'/0(01|03)/000\.u\.tim$'
OUT = sys.argv[2] if len(sys.argv) > 2 else 'work/pages'
root = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'); os.chdir(root)
inv = list(csv.DictReader(open('work/texinv.tsv'), delimiter='\t'))
done = {r['hash'] for r in csv.DictReader([l for l in open('lang/text.tsv', encoding='utf-8') if not l.startswith('#')], delimiter='\t')}
pg = sorted([r for r in inv if r['jp_only'] == '1' and re.search(PAT, r['path']) and r['hash'] not in done and r['w'] == '64'], key=lambda r: r['path'])
items = []; idxf = open(OUT + '/index.tsv', 'w')
for r in pg:
    t = decode(open('bpb/jp/' + r['path'], 'rb').read()); W, idx = t['W'], t['idx']
    for M, name, sh in ((3, '3', 0), (12, 'c', 2)):
        vv = [i & M for i in idx]; bg = Counter(vv).most_common(1)[0][0]
        for L in range(12):
            xs = [x for y in range(L * 20, L * 20 + 20) for x in range(W) if vv[y * W + x] != bg]
            if not xs: continue
            im = Image.new('L', (W, 20), 255); px = im.load()
            for y in range(20):
                for x in range(W):
                    v = vv[(L * 20 + y) * W + x]
                    if v != bg: px[x, y] = 0 if (v >> sh) >= 2 or (bg >> sh) >= 2 and (v >> sh) == 0 else 120
            items.append((f"{r['path'].split('/')[0]}{r['path'][3:].replace('/000.u.tim','').replace('.u.tim','')[:9]} {name}.{L:02d}", im))
            idxf.write(f"{r['path']}\t{r['hash']}\t{name}.{L:02d}\t{max(xs)}\n")
per = 34; k = 0
for i in range(0, len(items), per * 2):
    chunk = items[i:i + per * 2]; S = Image.new('RGB', (1280, per * 40 + 4), (255, 255, 255)); d = ImageDraw.Draw(S)
    for j, (lab, im) in enumerate(chunk):
        cx = (j // per) * 580; cy = (j % per) * 40 + 2
        d.text((cx + 2, cy + 14), lab, fill=(200, 0, 0)); S.paste(im.resize((512, 40), 0).convert('RGB'), (cx + 120, cy))
    S.save(f'{OUT}/p{k:03d}.png'); k += 1
print(len(items), 'lines,', k, 'sheets')
