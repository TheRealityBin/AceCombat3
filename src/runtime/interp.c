/* MIPS R3000A interpreter: fallback for code with no compiled function (heap overlays, missed code).
   Runs from pc until execution returns to the caller's return address. Calls into compiled code natively. */
#include "psx_rt.h"
#include <stdio.h>
#include <stdlib.h>
extern int rt_verbose;
u64 interp_steps;
static u32 ring_from[16], ring_to[16]; static unsigned ring_i;
void interp_dump_ring(void){ static int done; if(done++) return; fprintf(stderr,"[interp] last transfers:\n"); for(unsigned k=0;k<16;k++){ unsigned j=(ring_i+k)&15; fprintf(stderr,"   %08x -> %08x\n",ring_from[j],ring_to[j]); } }
static inline s32 sx16(u32 v){ return (s32)(s16)(u16)v; }
static int exec1(cpu_t* c, u32* pc, u32* npc);
void interp_run_until(cpu_t* c, u32 pc, u32 stop, u32 sp0);
void interp_run(cpu_t* c, u32 pc){ interp_run_until(c,pc,c->r[31],c->r[29]); }
void interp_run_until(cpu_t* c, u32 pc, u32 stop, u32 sp0){
    for(u64 n=0;;n++){
        if(pc==stop && c->r[29]>=sp0) return;
        { u32 ph=pc&0x1fffffff; if(ph==0xa0||ph==0xb0||ph==0xc0){ void bios_call(cpu_t*,u32); bios_call(c,ph); pc=c->r[31]; continue; } }
        if((n&63)==63) PSX_TICK(c,pc);
        u32 cur=pc, nx=pc+4;
        if(exec1(c,&cur,&nx)==2){ ring_from[ring_i&15]=pc; ring_to[ring_i&15]=nx; ring_i++; pc=nx; } else pc=pc+4;
        interp_steps++;
    }
}
/* executes instruction at *pc; on control transfer executes the delay slot and sets *npc to the target */
static void run_delay(cpu_t* c,u32 at){ u32 p=at, q=at+4; exec1(c,&p,&q); }
static int exec1(cpu_t* c, u32* pcp, u32* npc){
    u32 pc=*pcp, w=MR32(pc), op=w>>26, rs=(w>>21)&31, rt=(w>>16)&31, rd=(w>>11)&31, sa=(w>>6)&31, fn=w&63;
    u32* R=c->r; u32 imm=w&0xffff; s32 si=sx16(imm); u32 A=R[rs], B=R[rt], v=0; int wr=-1;
    #define SET(r,x) do{ wr=(r); v=(x); }while(0)
    #define BR(cond) do{ int t_=(cond); u32 tg=pc+4+((u32)si<<2); run_delay(c,pc+4); *npc = t_? tg : pc+8; return 2; }while(0)
    switch(op){
    case 0: switch(fn){
        case 0x00: SET(rd,B<<sa); break; case 0x02: SET(rd,B>>sa); break; case 0x03: SET(rd,(u32)((s32)B>>sa)); break;
        case 0x04: SET(rd,B<<(A&31)); break; case 0x06: SET(rd,B>>(A&31)); break; case 0x07: SET(rd,(u32)((s32)B>>(A&31))); break;
        case 0x08: { u32 t=A; run_delay(c,pc+4); *npc=t; return 2; }
        case 0x09: { u32 t=A; R[rd]=pc+8; run_delay(c,pc+4); psx_call(c,t); *npc=pc+8; return 2; }
        case 0x0c: psx_syscall(c,pc); break; case 0x0d: psx_break(c,pc); break;
        case 0x10: SET(rd,c->hi); break; case 0x11: c->hi=A; break; case 0x12: SET(rd,c->lo); break; case 0x13: c->lo=A; break;
        case 0x18: { s64 t=(s64)(s32)A*(s32)B; c->lo=(u32)t; c->hi=(u32)(t>>32); } break;
        case 0x19: { u64 t=(u64)A*B; c->lo=(u32)t; c->hi=(u32)(t>>32); } break;
        case 0x1a: psx_div(c,A,B); break; case 0x1b: psx_divu(c,A,B); break;
        case 0x20: case 0x21: SET(rd,A+B); break; case 0x22: case 0x23: SET(rd,A-B); break;
        case 0x24: SET(rd,A&B); break; case 0x25: SET(rd,A|B); break; case 0x26: SET(rd,A^B); break; case 0x27: SET(rd,~(A|B)); break;
        case 0x2a: SET(rd,(s32)A<(s32)B); break; case 0x2b: SET(rd,A<B); break;
        default: psx_unimpl(c,pc,w);
        } break;
    case 1: { int link=(rt&0x1e)==0x10; int cond=(rt&1)?((s32)A>=0):((s32)A<0); if(link) R[31]=pc+8;
              u32 tg=pc+4+((u32)si<<2); run_delay(c,pc+4);
              if(cond){ if(link){ psx_call(c,tg); *npc=pc+8; return 2; } *npc=tg; return 2; } *npc=pc+8; return 2; }
    case 2: { u32 tg=(pc&0xf0000000)|((w&0x3ffffff)<<2); run_delay(c,pc+4); *npc=tg; return 2; }
    case 3: { u32 tg=(pc&0xf0000000)|((w&0x3ffffff)<<2); R[31]=pc+8; run_delay(c,pc+4); psx_call(c,tg); *npc=pc+8; return 2; }
    case 4: BR(A==B); case 5: BR(A!=B); case 6: BR((s32)A<=0); case 7: BR((s32)A>0);
    case 8: case 9: SET(rt,A+(u32)si); break; case 0x0a: SET(rt,(s32)A<si); break; case 0x0b: SET(rt,A<(u32)si); break;
    case 0x0c: SET(rt,A&imm); break; case 0x0d: SET(rt,A|imm); break; case 0x0e: SET(rt,A^imm); break; case 0x0f: SET(rt,imm<<16); break;
    case 0x10: if(rs==0) SET(rt,cop0_read(c,rd)); else if(rs==4) cop0_write(c,rd,B); else if(fn==0x10) cop0_rfe(c); break;
    case 0x12: if(w&(1u<<25)) gte_op(c,w&0x1ffffff); else if(rs==0) SET(rt,gte_mfc2(c,rd)); else if(rs==2) SET(rt,gte_cfc2(c,rd));
               else if(rs==4) gte_mtc2(c,rd,B); else if(rs==6) gte_ctc2(c,rd,B); break;
    case 0x20: SET(rt,(u32)(s8)MR8(A+si)); break; case 0x21: SET(rt,(u32)(s16)MR16(A+si)); break;
    case 0x22: SET(rt,psx_lwl(c,A+si,B)); break; case 0x23: SET(rt,MR32(A+si)); break;
    case 0x24: SET(rt,MR8(A+si)); break; case 0x25: SET(rt,MR16(A+si)); break; case 0x26: SET(rt,psx_lwr(c,A+si,B)); break;
    case 0x28: MW8(A+si,B); break; case 0x29: MW16(A+si,B); break; case 0x2a: psx_swl(c,A+si,B); break;
    case 0x2b: MW32(A+si,B); break; case 0x2e: psx_swr(c,A+si,B); break;
    case 0x32: gte_lwc2(c,rt,MR32(A+si)); break; case 0x3a: gte_swc2_at(c,rt,A+si); break;
    default: psx_unimpl(c,pc,w);
    }
    if(wr>0) R[wr]=v;
    return 0;
}
