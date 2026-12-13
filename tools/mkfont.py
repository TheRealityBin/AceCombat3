"""Extract the Japanese build's own HUD/text Latin fonts from ACE.BPB entry 112/006 (a TIM).
Fonts are regenerated from the user's disc at build time; nothing is redistributed.
Usage: mkfont.py <112/006.tim> <outdir>"""
import sys,json,os; sys.path.insert(0,os.path.dirname(__file__)); from tim import tim2img
import numpy as np
from PIL import Image
KERN={'l':(-1,0),'r':(0,-1)}  # (left bearing, advance tweak) per char for the 'text' style
SETS={ # name: (top y, row pitch, baseline offset)
 'small':(0,14,11), 'large':(42,20,16), 'text':(192,16,13)}
ROWS=[0x21,0x41,0x61]
def extract(a,y0,pitch,base):
    lum=a[:,:,:3].max(2); on=a[:,:,3]>0; g={}
    for r,b in enumerate(ROWS):
        for c in range(32):
            cp=b+c
            if cp>0x7a: break
            cell=on[y0+r*pitch:y0+(r+1)*pitch, c*8:c*8+8]; occ=cell.any(0)
            runs=[];st=None
            for i,v in enumerate(list(occ)+[False]):
                if v and st is None: st=i
                if not v and st is not None: runs.append((st,i)); st=None
            if not runs: continue
            # glyph = runs within 1px of each other around the heaviest run; drop stray edge columns of neighbours
            best=max(runs,key=lambda r:cell[:,r[0]:r[1]].sum()); a0,a1=best
            for r0,r1 in runs:
                if r1<=a0 and a0-r1<=1 and cell[:,r0:r1].sum()>2: a0=r0
                if r0>=a1 and r0-a1<=1 and cell[:,r0:r1].sum()>2: a1=r1
            g[cp]=dict(x=c*8+a0,y=y0+r*pitch,w=a1-a0)
    g[0x20]=dict(x=0,y=0,w=0)
    return g
if __name__=='__main__':
    im,_=tim2img(open(sys.argv[1],'rb').read()); a=np.array(im); out=sys.argv[2]; os.makedirs(out,exist_ok=True)
    # grayscale coverage atlas: intensity from palette luminance, 0 where transparent
    lum=np.where(a[:,:,3]>0,a[:,:,:3].max(2),0).astype(np.uint8)
    Image.fromarray(lum,'L').save(f'{out}/hudfont.png')
    meta={}
    for k,(y0,p,b) in SETS.items():
        g=extract(a,y0,p,b)
        if k=='text':
            for ch,(lb,ad) in KERN.items(): g[ord(ch)]['lb']=lb; g[ord(ch)]['adv']=ad
        meta[k]=dict(height=p,baseline=b,space=4 if k!='large' else 5,glyphs=g)
        print(k,len(g),'glyphs; missing:',''.join(chr(c) for c in range(0x21,0x7b) if c not in g))
    json.dump(meta,open(f'{out}/hudfont.json','w'))
