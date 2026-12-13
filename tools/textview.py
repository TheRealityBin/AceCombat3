"""Annotated view of one texture layer: 3x zoom, 10 px grid ticks, candidate rects with ids."""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from textslots import decode
from PIL import Image, ImageDraw
def view(tim_path, M, rects, out, scale=3):
    t = decode(open(tim_path, 'rb').read()); W, H, idx = t['W'], t['H'], t['idx']
    vals = [i & M for i in idx]
    from collections import Counter
    bg = Counter(vals).most_common(1)[0][0]
    im = Image.new('L', (W, H)); im.putdata([40 if v == bg else 255 for v in vals])
    im = im.convert('RGB').resize((W * scale, H * scale), 0); d = ImageDraw.Draw(im)
    for y in range(0, H, 10):
        d.line((0, y * scale, 6, y * scale), fill=(255, 255, 0)); d.text((8, y * scale - 5), str(y), fill=(255, 255, 0)) if y % 20 == 0 else None
    for name, (x, y, w, h) in rects:
        d.rectangle((x * scale, y * scale, (x + w) * scale - 1, (y + h) * scale - 1), outline=(255, 0, 0)); d.text((x * scale + 2, y * scale + 1), name, fill=(0, 255, 0))
    im.save(out)
if __name__ == '__main__':
    import csv
    path, M, cand, prefix, out = sys.argv[1], int(sys.argv[2], 16), sys.argv[3], sys.argv[4], sys.argv[5]
    rows = [l.rstrip('\n').split('\t') for l in open(cand, encoding='utf-8')][1:]
    rects = [(r[0].split('.')[-1], tuple(map(int, r[3].split(',')))) for r in rows if r[0].startswith(prefix)]
    view(path, M, rects, out)
