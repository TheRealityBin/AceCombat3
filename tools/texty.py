import sys,os,csv,collections
sys.path.insert(0,'tools')
from textslots import decode
inv=list(csv.DictReader(open('work/texinv.tsv'),delimiter='\t'))
done={r['hash'] for r in csv.DictReader([l for l in open('lang/text.tsv',encoding='utf-8') if not l.startswith('#')],delimiter='\t')}
seen=set();out=[]
for r in inv:
    if r['jp_only']!='1' or r['hash'] in done or r['hash'] in seen: continue
    seen.add(r['hash'])
    try: t=decode(open('bpb/jp/'+r['path'],'rb').read())
    except Exception: continue
    W,H,idx=t['W'],t['H'],t['idx']
    if W<16 or H<8: out.append((r,0,'tiny')); continue
    best=0
    for M in ((3,12,15) if t['mode']==0 else (255,)):
        v=[i&M for i in idx]; bg=collections.Counter(v).most_common(1)[0][0]
        rows=[any(v[y*W+x]!=bg for x in range(W)) for y in range(H)]
        empty=rows.count(False)/H
        bands=[];st=None
        for y,b in enumerate(rows+[False]):
            if b and st is None: st=y
            if not b and st is not None: bands.append(y-st); st=None
        if not bands: continue
        good=sum(1 for b in bands if 6<=b<=18)/len(bands)
        inkfrac=sum(1 for i in v if i!=bg)/len(v)
        sc=good*(0.2<empty<0.9)*(0.01<inkfrac<0.35)
        best=max(best,sc)
    out.append((r,best,''))
with open('work/texty.tsv','w') as f:
    for r,s,n in out: f.write(f"{r['path']}\t{r['hash']}\t{r['mode']}\t{r['w']}\t{r['h']}\t{s:.2f}\n")
import collections
print(len(out), sum(1 for _,s,_ in out if s>=0.5))
