import sys,struct,capstone
def load(path):
    d=open(path,'rb').read(); pc,gp,ta,ts=struct.unpack('<4I',d[0x10:0x20]); return d[0x800:0x800+ts],ta,pc
md=capstone.Cs(capstone.CS_ARCH_MIPS,capstone.CS_MODE_MIPS32+capstone.CS_MODE_LITTLE_ENDIAN)
md.skipdata=True
GTE={1:'RTPS',0x30:'RTPT',6:'NCLIP',0x13:'NCDS',0x2d:'AVSZ3',0x2e:'AVSZ4',0x12:'MVMVA',0x28:'SQR',0x3d:'GPF',0x3e:'GPL',0x10:'DPCS',0x1b:'NCCS',0x3f:'NCCT',0x0c:'OP',0x20:'NCT',0x16:'NCDT',0x1e:'NCS',0x11:'INTPL',0x2a:'DPCT',0x14:'CDP',0x1c:'CC'}
def cop2(x):
    if x>>26!=0x12: return None
    if x&(1<<25): return 'GTE '+GTE.get(x&0x3f,hex(x&0x3f))+f' sf={(x>>19)&1} lm={(x>>10)&1}'
    rs=(x>>21)&31; rt=(x>>16)&31; rd=(x>>11)&31
    return {0:'mfc2',2:'cfc2',4:'mtc2',6:'ctc2'}.get(rs,'cop2?')+f' r{rt}, gte{rd}'
def dis(code,base,addr,n):
    o=addr-base
    for k in range(n):
        a=addr+4*k; w=struct.unpack('<I',code[o+4*k:o+4*k+4])[0]; c=cop2(w)
        if c: print(f'{a:08x}: {c}'); continue
        if w>>26 in (0x32,0x3a):
            print(f'{a:08x}: {"lwc2" if w>>26==0x32 else "swc2"} gte{(w>>16)&31}, {w&0xffff:#x}(r{(w>>21)&31})'); continue
        ins=list(md.disasm(code[o+4*k:o+4*k+4],a))
        print(f'{a:08x}: '+(f'{ins[0].mnemonic} {ins[0].op_str}' if ins else f'.word {w:08x}'))
if __name__=='__main__':
    code,base,pc=load(sys.argv[1]); a=int(sys.argv[2],16) if len(sys.argv)>2 else pc
    dis(code,base,a,int(sys.argv[3]) if len(sys.argv)>3 else 60)
