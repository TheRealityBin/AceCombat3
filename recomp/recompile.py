"""MIPS R3000A -> C static recompiler for the Ace Combat 3 recomp.
usage: recompile.py <funcs.json> <outdir> <prefix>
Generates <prefix>_funcs_N.c chunks + <prefix>_table.c (address -> function table)."""
import sys, os, json
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mips import Image, I

info = json.load(open(sys.argv[1])); outdir = sys.argv[2]; P = sys.argv[3]
img = Image(info['image']); funcs = info['functions']
FSTART = {f['start'] for f in funcs}
os.makedirs(outdir, exist_ok=True)

R = lambda n: '0' if n == 0 else f'R[{n}]'          # $zero reads as constant 0
def W(n, expr):                                      # writes to $zero are dropped
    return f'(void)({expr});' if n == 0 else f'R[{n}]={expr};'
def fname(a): return f'{P}_{a:08x}'

class Ctx:
    def __init__(s, f):
        s.f = f; s.start = f['start']; s.end = f['end']; s.labels = set(); s.jt = {j[0]: (j[1], j[2]) for j in f['jumptables']}
    def local(s, a): return s.start <= a < s.end

def simple(x, ctx):
    """translate one non-control-flow instruction -> C statement"""
    op, rs, rt, rd, sa, fn = x.op, x.rs, x.rt, x.rd, x.sa, x.fn
    imm, simm = x.imm, x.simm
    if x.w == 0: return ''
    if op == 0:
        S = {0x00: lambda: W(rd, f'{R(rt)}<<{sa}'),
             0x02: lambda: W(rd, f'{R(rt)}>>{sa}'),
             0x03: lambda: W(rd, f'(u32)((s32){R(rt)}>>{sa})'),
             0x04: lambda: W(rd, f'{R(rt)}<<({R(rs)}&31)'),
             0x06: lambda: W(rd, f'{R(rt)}>>({R(rs)}&31)'),
             0x07: lambda: W(rd, f'(u32)((s32){R(rt)}>>({R(rs)}&31))'),
             0x0c: lambda: f'psx_syscall(c,0x{x.a:08x});',
             0x0d: lambda: f'psx_break(c,0x{x.a:08x});',
             0x10: lambda: W(rd, 'c->hi'), 0x11: lambda: f'c->hi={R(rs)};',
             0x12: lambda: W(rd, 'c->lo'), 0x13: lambda: f'c->lo={R(rs)};',
             0x18: lambda: f'{{s64 t=(s64)(s32){R(rs)}*(s32){R(rt)}; c->lo=(u32)t; c->hi=(u32)(t>>32);}}',
             0x19: lambda: f'{{u64 t=(u64){R(rs)}*{R(rt)}; c->lo=(u32)t; c->hi=(u32)(t>>32);}}',
             0x1a: lambda: f'psx_div(c,{R(rs)},{R(rt)});',
             0x1b: lambda: f'psx_divu(c,{R(rs)},{R(rt)});',
             0x20: lambda: W(rd, f'{R(rs)}+{R(rt)}'), 0x21: lambda: W(rd, f'{R(rs)}+{R(rt)}'),
             0x22: lambda: W(rd, f'{R(rs)}-{R(rt)}'), 0x23: lambda: W(rd, f'{R(rs)}-{R(rt)}'),
             0x24: lambda: W(rd, f'{R(rs)}&{R(rt)}'), 0x25: lambda: W(rd, f'{R(rs)}|{R(rt)}'),
             0x26: lambda: W(rd, f'{R(rs)}^{R(rt)}'), 0x27: lambda: W(rd, f'~({R(rs)}|{R(rt)})'),
             0x2a: lambda: W(rd, f'(s32){R(rs)}<(s32){R(rt)}'), 0x2b: lambda: W(rd, f'{R(rs)}<{R(rt)}'),
             }
        if fn in S: return S[fn]()
        return f'psx_unimpl(c,0x{x.a:08x},0x{x.w:08x});'
    I_ = {0x08: lambda: W(rt, f'{R(rs)}+(u32){simm}'), 0x09: lambda: W(rt, f'{R(rs)}+(u32){simm}'),
          0x0a: lambda: W(rt, f'(s32){R(rs)}<{simm}'), 0x0b: lambda: W(rt, f'{R(rs)}<(u32){simm}'),
          0x0c: lambda: W(rt, f'{R(rs)}&0x{imm:x}'), 0x0d: lambda: W(rt, f'{R(rs)}|0x{imm:x}'),
          0x0e: lambda: W(rt, f'{R(rs)}^0x{imm:x}'), 0x0f: lambda: W(rt, f'0x{imm << 16:x}u'),
          0x20: lambda: W(rt, f'(u32)(s8)MR8({R(rs)}+(u32){simm})'),
          0x21: lambda: W(rt, f'(u32)(s16)MR16({R(rs)}+(u32){simm})'),
          0x22: lambda: W(rt, f'psx_lwl(c,{R(rs)}+(u32){simm},{R(rt)})'),
          0x23: lambda: W(rt, f'MR32({R(rs)}+(u32){simm})'),
          0x24: lambda: W(rt, f'MR8({R(rs)}+(u32){simm})'),
          0x25: lambda: W(rt, f'MR16({R(rs)}+(u32){simm})'),
          0x26: lambda: W(rt, f'psx_lwr(c,{R(rs)}+(u32){simm},{R(rt)})'),
          0x28: lambda: f'MW8({R(rs)}+(u32){simm},{R(rt)});',
          0x29: lambda: f'MW16({R(rs)}+(u32){simm},{R(rt)});',
          0x2a: lambda: f'psx_swl(c,{R(rs)}+(u32){simm},{R(rt)});',
          0x2b: lambda: f'MW32({R(rs)}+(u32){simm},{R(rt)});',
          0x2e: lambda: f'psx_swr(c,{R(rs)}+(u32){simm},{R(rt)});',
          0x32: lambda: f'gte_lwc2(c,{rt},MR32({R(rs)}+(u32){simm}));',
          0x3a: lambda: f'gte_swc2_at(c,{rt},{R(rs)}+(u32){simm});',
          }
    if op in I_: return I_[op]()
    if op == 0x10:   # COP0
        if rs == 0: return W(rt, f'cop0_read(c,{rd})')
        if rs == 4: return f'cop0_write(c,{rd},{R(rt)});'
        if rs == 0x10 and fn == 0x10: return 'cop0_rfe(c);'
    if op == 0x12:   # COP2 / GTE
        if x.w & (1 << 25): return f'gte_pc=0x{x.a:08x}u; gte_op(c,0x{x.w & 0x1ffffff:07x});'
        if rs == 0: return W(rt, f'gte_mfc2(c,{rd})')
        if rs == 2: return W(rt, f'gte_cfc2(c,{rd})')
        if rs == 4: return f'gte_mtc2(c,{rd},{R(rt)});'
        if rs == 6: return f'gte_ctc2(c,{rd},{R(rt)});'
    return f'psx_unimpl(c,0x{x.a:08x},0x{x.w:08x});'

def cond(x):
    rs, rt = R(x.rs), R(x.rt)
    if x.op in (4, 0x14): return f'{rs}=={rt}'
    if x.op in (5, 0x15): return f'{rs}!={rt}'
    if x.op in (6, 0x16): return f'(s32){rs}<=0'
    if x.op in (7, 0x17): return f'(s32){rs}>0'
    if x.op == 1:
        return {0: f'(s32){rs}<0', 1: f'(s32){rs}>=0', 0x10: f'(s32){rs}<0', 0x11: f'(s32){rs}>=0'}[x.rt]
    raise ValueError

# source patches: "<hexaddr> <C statement>" lines in patches_<prefix>.txt, inserted after that (non-delay-slot) instruction
import os as _os
PATCH = {}
_pf = _os.path.join(_os.path.dirname(_os.path.abspath(__file__)), f'patches_{P}.txt')
if _os.path.exists(_pf):
    for ln in open(_pf):
        ln = ln.split('#', 1)[0].strip()
        if ln: ad, code = ln.split(None, 1); PATCH[int(ad, 16)] = code
def gen(f):
    ctx = Ctx(f); body = []
    # collect local branch targets as labels
    a = ctx.start
    while a < ctx.end:
        x = img.ins(a)
        if x.is_branch() and ctx.local(x.btarget()): ctx.labels.add(x.btarget())
        if x.is_j() and ctx.local(x.tgt): ctx.labels.add(x.tgt)
        if x.is_jr() and a in ctx.jt:
            for t in ctx.jt[a][1]:
                if ctx.local(t): ctx.labels.add(t)
        a += 4
    a = ctx.start; skip = set()
    while a < ctx.end:
        x = img.ins(a)
        if a in ctx.labels: body.append(f'L_{a:08x}:;')
        if a in skip: a += 4; continue
        if x.has_delay():
            d = img.ins(a + 4); ds = simple(d, ctx) if not d.has_delay() else f'psx_unimpl(c,0x{d.a:08x},0x{d.w:08x});'
            # delay slot is also a label target? then it is emitted again standalone after
            skip.add(a + 4)
            if x.is_branch():
                link = x.op == 1 and x.rt in (0x10, 0x11)
                t = x.btarget(); likely = x.op >= 0x14
                lk = f' R[31]=0x{a + 8:08x}u;' if link else ''
                if ctx.local(t): tgt = (f'{{PSX_TICK(c,0x{t:08x}u); goto L_{t:08x};}}' if t <= a else f'goto L_{t:08x};')
                elif t in FSTART: tgt = f'{{{fname(t)}(c); return;}}'
                else: tgt = f'{{psx_dispatch(c,0x{t:08x}u); return;}}'
                if link:
                    tgt = f'{{psx_call(c,0x{t:08x}u);}}'
                body.append(f'{{ int t_=({cond(x)});{lk} {ds} if(t_) {tgt} }}')
                if a + 4 in ctx.labels:   # delay slot is itself a branch target: emit a standalone copy, skipped on fall-through
                    ctx.labels.add(a + 8)
                    body.append(f'goto L_{a + 8:08x}; L_{a + 4:08x}:; {ds}')
                    ctx.labels.discard(a + 4)
            elif x.is_jal():
                t = x.tgt
                call = f'{fname(t)}(c);' if t in FSTART else f'psx_call(c,0x{t:08x}u);'
                body.append(f'{ds} R[31]=0x{a + 8:08x}u; {call}')
            elif x.is_j():
                t = x.tgt
                if ctx.local(t): body.append(f'{ds} ' + (f'PSX_TICK(c,0x{t:08x}u); ' if t <= a else '') + f'goto L_{t:08x};')
                elif t in FSTART: body.append(f'{ds} {fname(t)}(c); return;')
                else: body.append(f'{ds} psx_dispatch(c,0x{t:08x}u); return;')
            elif x.is_jr():
                if x.rs == 31: body.append(f'{ds} return;')
                elif a in ctx.jt:
                    tab, ents = ctx.jt[a]
                    cases = ' '.join(f'case 0x{t:08x}u: goto L_{t:08x};' for t in sorted(set(ents)) if ctx.local(t))
                    body.append(f'{{ u32 j_={R(x.rs)}; {ds} switch(j_){{ {cases} default: psx_dispatch(c,j_); return; }} }}')
                else:
                    body.append(f'{{ u32 j_={R(x.rs)}; {ds} psx_dispatch(c,j_); return; }}')
            elif x.is_jalr():
                body.append(f'{{ u32 j_={R(x.rs)}; {ds} {W(x.rd, f"0x{a + 8:08x}u")} psx_call(c,j_); }}')
            a += 8; continue
        s = simple(x, ctx)
        if s: body.append(s)
        if a in PATCH: body.append(PATCH[a] + f'  /* patch @{a:08x} */')
        a += 4
    body.append(f'psx_dispatch(c,0x{ctx.end:08x}u);')   # fell off the end: continue into next code
    return f'void {fname(f["start"])}(cpu_t* c){{\n  u32* R=c->r; PSX_TICK(c,0x{ctx.start:08x}u);\n  ' + '\n  '.join(body) + '\n}\n'

# emit
hdr = f'#include "psx_rt.h"\n'
decls = ''.join(f'void {fname(f["start"])}(cpu_t* c);\n' for f in funcs)
open(f'{outdir}/{P}_decls.h', 'w').write('#pragma once\n#include "psx_rt.h"\n' + decls)
CH = 200
for k in range(0, len(funcs), CH):
    with open(f'{outdir}/{P}_funcs_{k // CH:02d}.c', 'w') as o:
        o.write(hdr + f'#include "{P}_decls.h"\n#pragma GCC diagnostic ignored "-Wunused-label"\n')
        for f in funcs[k:k + CH]: o.write(gen(f))
with open(f'{outdir}/{P}_table.c', 'w') as o:
    o.write(f'#include "{P}_decls.h"\nconst psx_func_entry {P}_table[]={{\n')
    for f in funcs: o.write(f'  {{0x{f["start"]:08x}u,0x{f["end"]:08x}u,{fname(f["start"])}}},\n')
    o.write(f'}};\nconst unsigned {P}_table_count={len(funcs)};\n')
    # probe words (code only) so the runtime can verify this overlay is the one resident in RAM
    probes=[]
    for f in funcs[::max(1,len(funcs)//8)][:8]:
        probes.append((f['start'], img.word(f['start'])))
    o.write(f'const u32 {P}_probes[][2]={{' + ','.join(f'{{0x{a:08x}u,0x{w:08x}u}}' for a,w in probes) + f'}};\nconst unsigned {P}_probe_count={len(probes)};\n')
print('generated', len(funcs), 'functions into', (len(funcs) + CH - 1) // CH, 'chunks')
