import sys, struct, os
SEC=2352
class Disc:
    def __init__(s,path): s.f=open(path,'rb'); s.n=os.path.getsize(path)//SEC
    def raw(s,lba): s.f.seek(lba*SEC); return s.f.read(SEC)
    def user(s,lba):
        r=s.raw(lba); form2 = r[18]&0x20
        return r[24:24+(2324 if form2 else 2048)], r[16:24]
    def data(s,lba): return s.raw(lba)[24:24+2048]
    def read(s,lba,size): return b''.join(s.data(lba+i) for i in range((size+2047)//2048))[:size]
    def walk(s):
        pvd=s.data(16); assert pvd[1:6]==b'CD001'
        root=pvd[156:156+34]; out=[]
        def rec(lba,size,path):
            buf=s.read(lba,size); i=0
            while i<len(buf):
                l=buf[i]
                if l==0: i=(i//2048+1)*2048; continue
                e=buf[i:i+l]; el=struct.unpack('<I',e[2:6])[0]; es=struct.unpack('<I',e[10:14])[0]
                fl=e[25]; nl=e[32]; nm=e[33:33+nl]
                if nm not in (b'\0',b'\1'):
                    name=nm.decode('latin1').split(';')[0]; p=path+'/'+name
                    if fl&2: rec(el,es,p)
                    else: out.append((p,el,es))
                i+=l
        rec(*struct.unpack('<I',root[2:6]),struct.unpack('<I',root[10:14])[0],'')
        return out
if __name__=='__main__':
    d=Disc(sys.argv[1]); print('sectors',d.n)
    for p,l,sz in d.walk(): print(f'{l:8d} {sz:10d} {p}')
