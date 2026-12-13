/* Core runtime for recompiled PS1 code: memory, dispatch, BIOS HLE, CPU helpers.
   Hardware (GPU/CD/SPU/DMA/timers/IRQ) lives in hw.c. */
#include "psx_rt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

u8 psx_ram[0x200000];
u8 psx_scratch[0x400];
int rt_verbose = 1;

/* ---------- function tables (main exe + overlays registered at runtime) ---------- */
#define MAX_TABLES 16
static struct { const psx_func_entry* t; unsigned n; const u32 (*probe)[2]; unsigned np; } tables[MAX_TABLES]; static int ntables;
void rt_register_table(const psx_func_entry* t, unsigned n){ if(ntables<MAX_TABLES){ tables[ntables].t=t; tables[ntables].n=n; tables[ntables].probe=0; tables[ntables].np=0; ntables++; } }
/* overlay code shares address space with other overlays: only valid while its probe words are resident in RAM */
void rt_register_overlay(const psx_func_entry* t, unsigned n, const u32 (*probe)[2], unsigned np){
    if(ntables<MAX_TABLES){ tables[ntables].t=t; tables[ntables].n=n; tables[ntables].probe=probe; tables[ntables].np=np; ntables++; } }
static int resident(int k){ for(unsigned i=0;i<tables[k].np;i++) if(MR32(tables[k].probe[i][0])!=tables[k].probe[i][1]) return 0; return 1; }
static psx_fn lookup(u32 a){
    for(int k=0;k<ntables;k++){
        const psx_func_entry* t=tables[k].t; int lo=0, hi=(int)tables[k].n-1;
        if(tables[k].np && (a<t[0].start || a>=t[tables[k].n-1].end || !resident(k))) continue;
        while(lo<=hi){ int m=(lo+hi)/2; if(t[m].start==a) return t[m].fn; if(t[m].start<a) lo=m+1; else hi=m-1; }
    }
    return 0;
}

/* ---------- BIOS HLE ---------- */
void bios_call(cpu_t* c, u32 vec);          /* bios.c */
void interp_run(cpu_t* c, u32 pc);          /* interp.c: fallback until return to c->r[31] at entry */

static u64 unknown_hits;
int rt_trace;
void psx_call(cpu_t* c, u32 t){
    if(rt_trace){ fprintf(stderr,"[trace] call %08x ra=%08x a0=%08x\n",t,c->r[31],c->r[4]); if(--rt_trace==0) fprintf(stderr,"[trace] end\n"); }
    u32 p = t & 0x1fffffff;
    if(p==0xa0 || p==0xb0 || p==0xc0){ bios_call(c,p); return; }
    psx_fn f = lookup(t | 0x80000000u);
    if(!f) f = lookup(t);
    if(f){ f(c); return; }
    unknown_hits++;
    { static u32 seen[4096]; static int ns; int dup=0; for(int i=0;i<ns;i++) if(seen[i]==t){dup=1;break;}
        if(!dup && ns<4096){ seen[ns++]=t; FILE* f=fopen("missing_funcs.txt","a"); if(f){ fprintf(f,"%08x %08x\n",t,c->r[31]); fclose(f);} if(rt_verbose) fprintf(stderr,"[rt] no compiled function at %08x (ra=%08x) -> interpreter\n", t, c->r[31]); } }
    interp_run(c, t);
}
void psx_dispatch(cpu_t* c, u32 t){ psx_call(c,t); }
psx_fn rt_lookup(u32 a){ psx_fn f=lookup(a|0x80000000u); return f?f:lookup(a); }

/* ---------- CPU helpers ---------- */
void psx_div(cpu_t* c,u32 a,u32 b){
    s32 n=(s32)a, d=(s32)b;
    if(d==0){ c->hi=a; c->lo = n>=0 ? 0xffffffffu : 1; }
    else if((u32)n==0x80000000u && d==-1){ c->lo=0x80000000u; c->hi=0; }
    else { c->lo=(u32)(n/d); c->hi=(u32)(n%d); }
}
void psx_divu(cpu_t* c,u32 a,u32 b){ if(!b){ c->lo=0xffffffffu; c->hi=a; } else { c->lo=a/b; c->hi=a%b; } }
u32 psx_lwl(cpu_t* c,u32 a,u32 rt){ (void)c; u32 w=MR32(a&~3u); switch(a&3){ case 0: return (rt&0x00ffffff)|(w<<24); case 1: return (rt&0x0000ffff)|(w<<16); case 2: return (rt&0x000000ff)|(w<<8); default: return w; } }
u32 psx_lwr(cpu_t* c,u32 a,u32 rt){ (void)c; u32 w=MR32(a&~3u); switch(a&3){ case 0: return w; case 1: return (rt&0xff000000)|(w>>8); case 2: return (rt&0xffff0000)|(w>>16); default: return (rt&0xffffff00)|(w>>24); } }
void psx_swl(cpu_t* c,u32 a,u32 rt){ (void)c; u32 b=a&~3u, w=MR32(b); switch(a&3){ case 0: w=(w&0xffffff00)|(rt>>24); break; case 1: w=(w&0xffff0000)|(rt>>16); break; case 2: w=(w&0xff000000)|(rt>>8); break; default: w=rt; } MW32(b,w); }
void psx_swr(cpu_t* c,u32 a,u32 rt){ (void)c; u32 b=a&~3u, w=MR32(b); switch(a&3){ case 0: w=rt; break; case 1: w=(w&0x000000ff)|(rt<<8); break; case 2: w=(w&0x0000ffff)|(rt<<16); break; default: w=(w&0x00ffffff)|(rt<<24); } MW32(b,w); }

void psx_syscall(cpu_t* c,u32 pc){
    /* PsyQ: a0=1 EnterCriticalSection, a0=2 ExitCriticalSection, a0=0 NoFunction */
    switch(c->r[4]){
        case 1: c->r[2] = (c->cop0[12]&0x401)==0x401; c->cop0[12] &= ~0x401u; break;   /* EnterCriticalSection */
        case 2: c->cop0[12] |= 0x401u; break;                                          /* ExitCriticalSection */
        default: if(rt_verbose) fprintf(stderr,"[rt] syscall a0=%u at %08x\n", c->r[4], pc);
    }
}
void interp_dump_ring(void);
void psx_break(cpu_t* c,u32 pc){ interp_dump_ring(); fprintf(stderr,"[rt] BREAK at %08x (ra=%08x)\n",pc,c->r[31]); }
void interp_dump_ring(void);
void psx_unimpl(cpu_t* c,u32 pc,u32 w){ interp_dump_ring(); fprintf(stderr,"[rt] unimplemented %08x at %08x\n",w,pc); (void)c; }
u32 cop0_read(cpu_t* c,int r){ return c->cop0[r]; }
void cop0_write(cpu_t* c,int r,u32 v){ c->cop0[r]=v; }
void cop0_rfe(cpu_t* c){ u32 sr=c->cop0[12]; c->cop0[12]=(sr&~0xfu)|((sr>>2)&0xf); }

/* ---------- loader ---------- */
int rt_load_exe_mem(cpu_t* c, const u8* h, u32 len){
    if(len<0x800 || memcmp(h,"PS-X EXE",8)) return -1;
    u32 pc=*(u32*)(h+0x10), gp=*(u32*)(h+0x14), ta=*(u32*)(h+0x18), ts=*(u32*)(h+0x1c), sp=*(u32*)(h+0x30);
    if(0x800+ts>len) ts=len-0x800;
    memcpy(&psx_ram[ta&0x1fffff],h+0x800,ts);
    memset(c,0,sizeof *c); c->pc=pc; c->r[28]=gp; c->r[29]=c->r[30]= sp? sp : 0x801ffff0u;
    c->cop0[12]=0x10900000u; c->cop0[15]=2; c->budget=4096;
    return 0;
}
int rt_load_exe(cpu_t* c, const char* path){
    FILE* f=fopen(path,"rb"); if(!f) return -1;
    u8 h[0x800]; if(fread(h,1,0x800,f)!=0x800){ fclose(f); return -1; }
    u32 pc=*(u32*)(h+0x10), gp=*(u32*)(h+0x14), ta=*(u32*)(h+0x18), ts=*(u32*)(h+0x1c), sp=*(u32*)(h+0x30);
    if(fread(&psx_ram[ta&0x1fffff],1,ts,f)!=ts){ fclose(f); return -1; } fclose(f);
    memset(c,0,sizeof *c); c->pc=pc; c->r[28]=gp; c->r[29]=c->r[30]= sp? sp : 0x801ffff0u;
    c->cop0[12]=0x10900000u; c->cop0[15]=2; c->budget=4096;
    if(rt_verbose) fprintf(stderr,"[rt] loaded %s: pc=%08x gp=%08x text=%08x+%x sp=%08x\n",path,pc,gp,ta,ts,c->r[29]);
    return 0;
}
