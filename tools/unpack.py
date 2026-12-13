import sys,os,struct
sys.path.insert(0,os.path.dirname(__file__)); from arc import bph
def is_container(d):
    if len(d)<8: return None
    n=struct.unpack('<I',d[:4])[0]
    if not 1<=n<=512 or 4+4*n>len(d): return None
    offs=list(struct.unpack(f'<{n}I',d[4:4+4*n]))
    if offs[0]<4+4*n or offs[0]>4+4*n+16: return None
    if any(b<a for a,b in zip(offs,offs[1:])) or offs[-1]>len(d): return None
    return offs+[len(d)]
def kind(d):
    if d[:4]==b'\x10\0\0\0' and len(d)>8 and d[4] in (0,1,2,3,8,9): return 'tim'
    if d[:4]==b'Ulz\x1a': return 'ulz'
    if d[:4]==b'pBAV' or d[:4]==b'VABp': return 'vab'
    if d[:3]==b'SEQ' or d[:4]==b'pQES': return 'seq'
    if d[:8]==b'PS-X EXE': return 'exe'
    return 'bin'
import subprocess,tempfile
def unulz(d):
    with tempfile.NamedTemporaryFile(delete=False) as t: t.write(d)
    r=subprocess.run([os.path.join(os.path.dirname(__file__),'ulz'),t.name,t.name+'.o'],capture_output=True)
    os.unlink(t.name)
    if r.returncode: return None
    o=open(t.name+'.o','rb').read(); os.unlink(t.name+'.o'); return o
STATS={'ulz':0,'ulzfail':0}
def walk(d,path,depth,out):
    if d[:4]==b'Ulz\x1a':
        u=unulz(d)
        if u is not None: STATS['ulz']+=1; return walk(u,path+'.u',depth,out)
        STATS['ulzfail']+=1
    offs=is_container(d) if depth<4 else None
    if offs:
        os.makedirs(path,exist_ok=True)
        for i in range(len(offs)-1):
            walk(d[offs[i]:offs[i+1]],f'{path}/{i:03d}',depth+1,out)
    else:
        k=kind(d); open(f'{path}.{k}','wb').write(d); out.append((path,k,len(d)))
if __name__=='__main__':
    v=sys.argv[1]; root=sys.argv[2]
    e=bph(f'fs/{v}/ACE.BPH'); b=open(f'fs/{v}/ACE.BPB','rb'); out=[]
    for i,(fl,sz,o) in enumerate(e):
        b.seek(o*2048); walk(b.read(sz),f'{root}/{i:03d}',0,out)
    from collections import Counter
    print(STATS);print(v,len(out),Counter(k for _,k,_ in out))
