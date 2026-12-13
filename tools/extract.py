import sys,os
sys.path.insert(0,os.path.dirname(__file__)); from iso import Disc
d=Disc(sys.argv[1]); out=sys.argv[2]; skip=set(sys.argv[3:])
os.makedirs(out,exist_ok=True)
for p,l,sz in d.walk():
    n=p.strip('/')
    if n in skip: continue
    open(os.path.join(out,n),'wb').write(d.read(l,sz))
