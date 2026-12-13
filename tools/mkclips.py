"""Build lang/clips_jp.tsv: clip id -> disc, absolute LBA, XA channel, kind (SPH type).
The runtime uses it to start the right subtitle track when the CD begins streaming a clip.
usage: mkclips.py <audio/jp/index.json> <disc1.bin> <disc2.bin> <out.tsv>"""
import sys, os, json
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from iso import Disc
idx = json.load(open(sys.argv[1])); discs = {'jp1': Disc(sys.argv[2]), 'jp2': Disc(sys.argv[3])}
spb = {}
for k, d in discs.items():
    for p, l, sz in d.walk():
        if p.upper().endswith('.SPB'): spb[k] = l
out = open(sys.argv[4], 'w'); out.write('clip\tdisc\tlba\tch\tkind\n'); n = 0
for e in idx:
    d = discs[e['disc']]; base = spb[e['disc']] + e['off']
    if e['type'] == 5: ch = e['ch']; lba = base
    else:
        # first XA audio sector of the clip carries its channel
        lba = base; ch = None
        for k in range(0, 64):
            r = d.raw(base + k)
            if (r[18] & 0x24) == 0x24: ch = r[17]; lba = base + k; break
        if ch is None: continue
    # first sector of this channel at/after the clip start
    for k in range(0, 64):
        r = d.raw(lba + k)
        if (r[18] & 0x24) == 0x24 and r[17] == ch: lba = lba + k; break
    out.write(f"{e['i']}\t{e['disc']}\t{lba}\t{ch}\t{e['type']}\n"); n += 1
print(n, 'clips', spb)
