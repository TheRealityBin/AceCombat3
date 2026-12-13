"""Function discovery: recursive descent + jal targets + code pointers in data + jump tables."""
import sys,json,os; sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
from mips import Image,I
img=Image(sys.argv[1]); TEXT=(int(sys.argv[2],16),int(sys.argv[3],16)); out=sys.argv[4]
EXTRA=set()
if len(sys.argv)>5 and os.path.exists(sys.argv[5]):
    EXTRA={int(l.split()[0],16) for l in open(sys.argv[5]) if l.strip()}
def intext(a): return TEXT[0]<=a<TEXT[1] and a%4==0
def valid(a):
    x=img.ins(a)
    # reject obvious non-code: undefined primary opcodes on R3000
    return x.op not in (0x13,0x16,0x17,0x18,0x19,0x1a,0x1b,0x1c,0x1d,0x1e,0x1f,0x27,0x2c,0x2d,0x2f,0x30,0x31,0x33,0x34,0x35,0x36,0x37,0x38,0x39,0x3b,0x3c,0x3d,0x3e,0x3f) or x.w==0
roots={img.pc} if img.pc else set(); jtabs={}
def _writes(x):
    if x.op==0 and x.fn not in (8,9,0x18,0x19,0x1a,0x1b,0x11,0x13,0x0c,0x0d): return x.rd
    if x.op in (8,9,0xa,0xb,0xc,0xd,0xe,0xf,0x20,0x21,0x23,0x24,0x25): return x.rt
    if x.op==3: return 31
    return None
def _const(reg,a,lo_bound,depth=0):
    """constant value of reg just before instruction a (linear backward scan, heuristic)"""
    if reg==0: return 0
    if depth>6: return None
    k=a-4
    while k>=max(lo_bound,a-4*200):
        x=img.ins(k)
        if _writes(x)==reg:
            if x.op==0x0f: return (x.imm<<16)&0xffffffff
            if x.op==0x09:
                v=_const(x.rs,k,lo_bound,depth+1); return None if v is None else (v+x.simm)&0xffffffff
            if x.op==0x0d:
                v=_const(x.rs,k,lo_bound,depth+1); return None if v is None else v|x.imm
            if x.op==0 and x.fn in (0x21,0x20):
                for r in (x.rs,x.rt):
                    v=_const(r,k,lo_bound,depth+1)
                    if v is not None and (v>>24)==0x80: return v
                return None
            return None
        k-=4
    return None
def find_jumptable(a,lo_bound):
    """jr rX at a: find lw rX,off(rY) before it and resolve the table base held (directly or via addu) in rY."""
    j=img.ins(a); reg=j.rs; tab=None
    for k in range(1,16):
        x=img.ins(a-4*k)
        if _writes(x)==reg:
            if x.op==0x23:
                v=_const(x.rs,x.a,lo_bound)
                if v is not None: tab=(v+x.simm)&0xffffffff
            break
    if tab is None or not img.inside(tab): return None
    bound=None
    for k in range(1,24):
        x=img.ins(a-4*k)
        if x.op==0x0b: bound=x.imm; break
    ents=[]
    for e in range(bound if bound else 512):
        if not img.inside(tab+4*e): break
        t=img.word(tab+4*e)
        if not intext(t) or t&3: break
        if not bound and not (lo_bound<=t<lo_bound+0x8000): break
        ents.append(t)
    return (tab,ents) if ents else None
funcs={}
def explore(start):
    """walk a function body; returns set of instruction addrs, calls, tail jumps"""
    seen=set(); work=[start]; calls=set(); tails=set(); jt=[]
    while work:
        a=work.pop()
        while intext(a) and a not in seen:
            seen.add(a); x=img.ins(a)
            if not valid(a): break
            if x.is_jal(): calls.add(x.tgt); a+=4; continue
            if x.is_branch():
                seen.add(a+4); t=x.btarget()
                if intext(t): work.append(t)
                # beq $0,$0 = unconditional
                if x.op==4 and x.rs==0 and x.rt==0: break
                a+=8; continue
            if x.is_j():
                seen.add(a+4)
                if x.tgt>=start and x.tgt-start<0x4000 and not (x.tgt in funcs): work.append(x.tgt)
                else: tails.add(x.tgt)
                break
            if x.is_jr():
                seen.add(a+4)
                if x.rs!=31:
                    r=find_jumptable(a,start)
                    if r: jt.append((a,r[0],r[1])); work.extend(r[1])
                break
            if x.op==0 and x.fn==0x0d: break   # break
            a+=4
    return seen,calls,tails,jt
# seed: entry + all jal targets in text + code pointers in data words
for k,wd in enumerate(img.words):
    x=I(img.base+4*k,wd)
    if intext(x.a) and x.is_jal() and intext(x.tgt): roots.add(x.tgt)
ptrs=set()
for k,wd in enumerate(img.words):
    a=img.base+4*k
    if not intext(a) and intext(wd):
        y=img.ins(wd)
        if y.op==9 and y.rs==29 and y.rt==29 and y.simm<0: ptrs.add(wd)   # addiu sp,sp,-N prologue
roots|=ptrs
roots|={a for a in EXTRA if TEXT[0]<=a<TEXT[1]}
# code-built pointers: lui rX,hi ; addiu rY,rX,lo  -> address in text
built=set()
for k in range(img.n-1):
    x=I(img.base+4*k,img.words[k])
    if x.op!=0x0f or not intext(x.a): continue
    for kk in range(1,6):
        if k+kk>=img.n: break
        y=I(img.base+4*(k+kk),img.words[k+kk])
        if y.op in (9,0xd) and y.rs==x.rt:
            v=((x.imm<<16)+(y.simm if y.op==9 else y.imm))&0xffffffff
            if intext(v): built.add(v)
            break
roots|={b for b in built if img.ins(b).op==9 and img.ins(b).rs==29 and img.ins(b).simm<0}
pending=sorted(roots); done=set()
allins={}
while pending:
    s=pending.pop()
    if s in done: continue
    done.add(s); seen,calls,tails,jt=explore(s)
    funcs[s]=dict(start=s,end=max(seen)+4 if seen else s+4,calls=sorted(calls),tails=sorted(tails),jumptables=[[a,t,e] for a,t,e in jt])
    for c in list(calls)+list(tails):
        if intext(c) and c not in done: pending.append(c)
# second pass: prologues inside uncovered gaps
def covered():
    c=sorted((f['start'],f['end']) for f in funcs.values()); return c
for _ in range(8):
    cov=covered(); extra=[]
    for (s0,e0),(s1,e1) in zip(cov,cov[1:]):
        a=e0
        while a<s1:
            y=img.ins(a)
            if y.op==9 and y.rs==29 and y.rt==29 and y.simm<0: extra.append(a); break
            if a==e0 and y.w!=0 and valid(a) and s1-e0>=8: extra.append(a); break   # frameless leaf right after previous function
            a+=4
    if not extra: break
    for s0 in extra:
        if s0 in funcs: continue
        seen,calls,tails,jt=explore(s0)
        funcs[s0]=dict(start=s0,end=max(seen)+4,calls=sorted(calls),tails=sorted(tails),jumptables=[[a,t,e] for a,t,e in jt])
# drop 'functions' that are really jump-table case labels or loop heads inside another function (seeded from runtime misses)
jtt=set(t for f in funcs.values() for a,tab,es in f['jumptables'] for t in es)
called=set(t for f in funcs.values() for t in f['calls'])|set(ptrs)
for s_ in [s_ for s_ in funcs if s_ in jtt and s_ not in called]: del funcs[s_]
# recompute ends for functions that were cut by removed entries
for s_,f in funcs.items():
    seen,calls,tails,jt=explore(s_); f['end']=max(seen)+4
# trim overlaps: a function ends where next function starts
st=sorted(funcs)
for i,s in enumerate(st):
    if i+1<len(st) and funcs[s]['end']>st[i+1]: funcs[s]['end']=st[i+1]
cov=sum(f['end']-f['start'] for f in funcs.values())
print('functions',len(funcs),'pointer-seeded',len(ptrs),'jumptables',sum(len(f['jumptables']) for f in funcs.values()),'coverage %.1f%% of text'%(100*cov/(TEXT[1]-TEXT[0])))
json.dump({'image':sys.argv[1],'text':TEXT,'entry':img.pc,'functions':[funcs[s] for s in st]},open(out,'w'))
