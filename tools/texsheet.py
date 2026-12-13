"""Contact sheets of remaining JP-only textures (not yet in lang/text.tsv), for triage.
usage: texsheet.py <outdir> [mode,w,h | file of hashes] -> numbered sheets + index.tsv (sheet, cell, path, hash)"""
import sys, os, csv
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from textslots import decode
from PIL import Image, ImageDraw
root = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'); os.chdir(root)
out = sys.argv[1]; arg = sys.argv[2] if len(sys.argv) > 2 else None
only = set(l.split()[0] for l in open(arg)) if arg and os.path.exists(arg) else None
flt = tuple(arg.split(',')) if arg and only is None else None
os.makedirs(out, exist_ok=True)
inv = list(csv.DictReader(open('work/texinv.tsv'), delimiter='\t'))
done = {r['hash'] for r in csv.DictReader([l for l in open('lang/text.tsv', encoding='utf-8') if not l.startswith('#')], delimiter='\t')}
seen = set(); rem = []
for r in inv:
    if r['jp_only'] == '1' and r['hash'] not in done and r['hash'] not in seen and (not flt or (r['mode'], r['w'], r['h']) == flt) and (only is None or r['hash'] in only):
        seen.add(r['hash']); rem.append(r)
def rgb(c): return ((c & 31) * 8, ((c >> 5) & 31) * 8, ((c >> 10) & 31) * 8)
ims = []
for r in rem:
    try: t = decode(open('bpb/jp/' + r['path'], 'rb').read())
    except Exception: continue
    im = Image.new('RGB', (t['W'], t['H']))
    pal = t['clut'] or [i * 0x421 * (2 if t['mode'] == 0 else 0) for i in range(256)]
    if t['mode'] == 0 and t['clut'] is None: pal = [(i * 2) * 0x421 for i in range(16)]
    im.putdata([rgb(pal[i] if i < len(pal) else 0) for i in t['idx']])
    ims.append((r, im))
CW, CH = 270, 270; cols = 4; rows = 4; k = 0; idx = open(os.path.join(out, 'index.tsv'), 'w')
for i in range(0, len(ims), cols * rows):
    S = Image.new('RGB', (CW * cols, CH * rows), (40, 40, 60)); d = ImageDraw.Draw(S)
    for j, (r, im) in enumerate(ims[i:i + cols * rows]):
        cx, cy = (j % cols) * CW, (j // cols) * CH
        sc = min((CW - 6) / im.width, (CH - 18) / im.height, 4); sc = max(1, int(sc)) if sc >= 1 else sc
        th = im.resize((max(1, int(im.width * sc)), max(1, int(im.height * sc))), Image.NEAREST)
        S.paste(th, (cx + 3, cy + 16)); d.text((cx + 3, cy + 2), f"{j}: {r['path']}", fill=(255, 255, 0))
        idx.write(f"{k}\t{j}\t{r['path']}\t{r['hash']}\n")
    S.save(os.path.join(out, f's{k:03d}.png')); k += 1
print(len(ims), 'textures,', k, 'sheets')
