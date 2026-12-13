"""Read files from the game's ACE.BPB archive straight from a disc image, by the inventory paths used in
lang/text.tsv (e.g. "112/004.u/235.tim": BPB entry 112 -> container item 4 -> ULZ -> container item 235 -> TIM).
Pure Python (ULZ decompressor included)."""
import struct
def unulz(d):
    if d[:4] != b'Ulz\x1a': return None
    h1, h2, h3 = struct.unpack_from('<III', d, 4)
    osz = h1 & 0xffffff; typ = h1 >> 24; nbits = h2 >> 24; lp = h2 & 0xffffff; cp = h3 & 0xffffff; fp = 16
    if typ not in (0, 2) or not 8 <= nbits <= 15: return None
    mask = (1 << nbits) - 1; out = bytearray(); fw = 0; fb = 0
    while len(out) < osz:
        if fb == 0: fw = struct.unpack_from('<I', d, fp)[0]; fp += 4; fb = 31 if typ == 0 else 32
        bit = (fw >> 31) & 1; fw = (fw << 1) & 0xffffffff; fb -= 1
        if bit: out.append(d[lp]); lp += 1
        else:
            v = d[cp] | d[cp + 1] << 8; cp += 2; dist = (v & mask) + 1; ln = (v >> nbits) + 3
            for _ in range(ln):
                if len(out) >= osz: break
                out.append(out[-dist])
    return bytes(out)
def container(d):
    if len(d) < 8: return None
    n = struct.unpack_from('<I', d, 0)[0]
    if not 1 <= n <= 512 or 4 + 4 * n > len(d): return None
    offs = list(struct.unpack_from(f'<{n}I', d, 4))
    if offs[0] < 4 + 4 * n or offs[0] > 4 + 4 * n + 16: return None
    if any(b < a for a, b in zip(offs, offs[1:])) or offs[-1] > len(d): return None
    return offs + [len(d)]
class BPB:
    def __init__(self, disc):
        from iso import Disc
        self.d = Disc(disc); self.files = {p.strip('/').upper(): (l, s) for p, l, s in self.d.walk()}
        bl, bs = self.files['ACE.BPH']; self.bph = self.d.read(bl, bs); self.cache = {}
    def entry(self, i):
        if i in self.cache: return self.cache[i]
        s, o = struct.unpack_from('<II', self.bph, 20 + 8 * i); size = (s & 0x1fffffff) * 4
        pl, _ = self.files['ACE.BPB']; d = self.d.read(pl + o, size); self.cache[i] = d; return d
    def get(self, path):
        parts = path.split('/'); d = self.entry(int(parts[0]))
        for part in parts[1:]:
            if d[:4] == b'Ulz\x1a': d = unulz(d)
            offs = container(d); k = int(part.split('.')[0])
            d = d[offs[k]:offs[k + 1]]
        if d[:4] == b'Ulz\x1a': d = unulz(d)
        return d
