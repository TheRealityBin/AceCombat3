"""Minimal R3000A decoder for analysis + code generation."""
import struct
def s16(x): return x-0x10000 if x&0x8000 else x
class I:
    __slots__=('a','w','op','rs','rt','rd','sa','fn','imm','simm','tgt')
    def __init__(s,a,w):
        s.a=a; s.w=w; s.op=w>>26; s.rs=(w>>21)&31; s.rt=(w>>16)&31; s.rd=(w>>11)&31; s.sa=(w>>6)&31
        s.fn=w&63; s.imm=w&0xffff; s.simm=s16(s.imm); s.tgt=(a&0xf0000000)|((w&0x3ffffff)<<2)
    # classification
    def is_branch(s):  # conditional, has delay slot
        return s.op in (4,5,6,7,0x14,0x15,0x16,0x17) or (s.op==1 and s.rt in (0,1,0x10,0x11))
    def btarget(s): return (s.a+4+(s.simm<<2))&0xffffffff
    def is_j(s): return s.op==2
    def is_jal(s): return s.op==3
    def is_jr(s): return s.op==0 and s.fn==8
    def is_jalr(s): return s.op==0 and s.fn==9
    def has_delay(s): return s.is_branch() or s.op in (2,3) or (s.op==0 and s.fn in (8,9))
class Image:
    def __init__(s,path):
        if '@' in path:                       # raw overlay blob: "file@hexbase"
            f,b=path.split('@'); d=open(f,'rb').read()
            s.pc=0; s.gp=0; s.base=int(b,16); s.size=len(d)&~3; s.data=d[:s.size]
        else:
            d=open(path,'rb').read()
            s.pc,s.gp,s.base,s.size=struct.unpack('<4I',d[0x10:0x20]); s.data=d[0x800:0x800+s.size]
        s.n=len(s.data)//4; s.words=struct.unpack(f'<{s.n}I',s.data[:s.n*4])
    def inside(s,a): return s.base<=a<s.base+s.size
    def word(s,a): return s.words[(a-s.base)>>2]
    def ins(s,a): return I(a,s.word(a))
