import sys,struct
def score(d,base):
    n=len(d)//4; w=struct.unpack(f'<{n}I',d[:n*4]); s=0;t=0
    for x in w:
        if x>>26==3:
            tgt=(base&0xf0000000)|((x&0x3ffffff)<<2); o=tgt-base
            if 0<=o<len(d)-4:
                t+=1; y=w[o//4]
                if y>>16==0x27bd and (y&0x8000): s+=1
    return s,t
for p in sys.argv[1:]:
    d=open(p,'rb').read(); best=max(((score(d,b),b) for b in range(0x80010000,0x80200000,0x800)),key=lambda x:x[0][0])
    print(p,hex(best[1]),best[0],'end',hex(best[1]+len(d)))
