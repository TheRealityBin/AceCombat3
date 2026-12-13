"""Texture inventory: hash every TIM (pixel block) in the extracted JP archive the same way the runtime hashes
VRAM uploads (FNV-1a 64 over the 16-bit words), and mark JP-only images (absent from the USA archive).
usage: texinv.py <bpb/jp> <bpb/usa> <out.tsv>"""
import os, sys, struct, hashlib
def fnv(b):
    v = 1469598103934665603
    for c in b: v ^= c; v = (v * 1099511628211) & 0xffffffffffffffff
    return v
def tim_blocks(d):
    fl = struct.unpack('<I', d[4:8])[0]; pm = fl & 7; p = 8; clut = None
    if fl & 8:
        bl, cx, cy, cw, ch = struct.unpack('<IHHHH', d[p:p + 12]); clut = (cx, cy, cw, ch, d[p + 12:p + bl]); p += bl
    bl, x, y, w, h = struct.unpack('<IHHHH', d[p:p + 12])
    return pm, (x, y, w, h, d[p + 12:p + 12 + w * h * 2]), clut
def walk(root):
    for r, ds, fs in os.walk(root):
        for f in sorted(fs):
            if f.endswith('.tim'): yield os.path.join(r, f)
if __name__ == '__main__':
    jp, us, out = sys.argv[1:4]
    us_md5 = set()
    for p in walk(us):
        try: us_md5.add(hashlib.md5(tim_blocks(open(p, 'rb').read())[1][4]).hexdigest())
        except Exception: pass
    with open(out, 'w') as o:
        o.write('path\tmode\tx\ty\tw\th\thash\tjp_only\tclut_x\tclut_y\n')
        for p in walk(jp):
            try: pm, (x, y, w, h, px), cl = tim_blocks(open(p, 'rb').read())
            except Exception: continue
            o.write(f"{os.path.relpath(p, jp)}\t{pm}\t{x}\t{y}\t{w}\t{h}\t{fnv(px):016x}\t{int(hashlib.md5(px).hexdigest() not in us_md5)}\t{cl[0] if cl else -1}\t{cl[1] if cl else -1}\n")
