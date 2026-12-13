"""Pack the extracted game font (hudfont.png + hudfont.json, made by mkfont.py from the user's disc)
into hudfont.fnt for the runtime: 'ACF1', u8 nstyles, then per style:
  char name[8], u8 height, u8 baseline, u8 space, then 128 x (u8 x, u8 y, u8 w, s8 lb, s8 adv) for codes 0..127,
followed by the 256x256 8-bit atlas."""
import sys, json, struct
from PIL import Image
d = sys.argv[1]; m = json.load(open(f'{d}/hudfont.json')); atlas = Image.open(f'{d}/hudfont.png').convert('L')
assert atlas.size == (256, 256)
out = bytearray(b'ACF1'); styles = [k for k in ('small', 'large', 'text') if k in m]; out.append(len(styles))
for k in styles:
    s = m[k]; out += k.encode().ljust(8, b'\0') + bytes([s['height'], s['baseline'], s['space']])
    for c in range(128):
        g = s['glyphs'].get(str(c))
        out += struct.pack('<BBBbb', g['x'], g['y'], g['w'], g.get('lb', 0), g.get('adv', 0)) if g else b'\0\0\0\0\0'
out += atlas.tobytes()
open(f'{d}/hudfont.fnt', 'wb').write(out); print(len(out), 'bytes', styles)
