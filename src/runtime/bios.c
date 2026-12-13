/* High-level emulation of the PS1 BIOS calls used by Ace Combat 3 (A0/B0/C0 tables). */
#include "psx_rt.h"
#include <stdio.h>
#include <string.h>
#include <setjmp.h>

extern int rt_verbose;
static u32 heap_base, heap_size;

/* ---- events ---- */
typedef struct { u32 cls, spec, mode, func, status; } event_t;
static event_t events[32];
#define EV_FREE 0
#define EV_DISABLED 0x1000
#define EV_ENABLED  0x2000
#define EV_READY    0x4000

/* ---- interrupt hooks ---- */
u32 bios_hook_buf;                 /* HookEntryInt jmp_buf address (game exception handler) */
u32 bios_intrp[4];                 /* SysEnqIntRP chains by priority */
u32 bios_pad_buf[2], bios_pad_len[2]; int bios_pad_started;
jmp_buf bios_exc_jb; int bios_in_exc;

static u32 ret(cpu_t* c,u32 v){ c->r[2]=v; return v; }
static const char* cstr(u32 a){ static char b[256]; int i=0; for(;i<255;i++){ b[i]=(char)MR8(a+i); if(!b[i]) break; } b[i]=0; return b; }

void bios_deliver_event(u32 cls, u32 spec){
    for(int i=0;i<32;i++) if(events[i].status==EV_ENABLED && events[i].cls==cls && events[i].spec==spec)
        events[i].status = EV_READY;   /* mode 0x2000 (callback) handled by caller polling TestEvent */
}

/* memory card: file-level HLE in card.c */
void card_info(u32 chan); int card_sector(u32 chan,u32 sector,u32 buf,int wr);
int card_open(const char* path,u32 mode); int card_is_fd(u32 fd); int card_close(u32 fd);
int card_lseek(u32 fd,s32 off,int whence); int card_rw(u32 fd,u32 addr,u32 len,int wr);
u32 card_firstfile(const char* path,u32 de); u32 card_nextfile(u32 de);
int card_delete(const char* path); int card_format_slot(const char* path);

static void A0(cpu_t* c, u32 n){
    u32 a0=c->r[4], a1=c->r[5], a2=c->r[6];
    switch(n){
    case 0x39: heap_base=a0; heap_size=a1; ret(c,0); return;                    /* InitHeap */
    case 0x44: ret(c,0); return;                                                /* FlushCache */
    case 0x49: ret(c,0); return;                                                /* GPU_cw: unused by libgpu path */
    case 0x70: case 0x71: case 0x72: ret(c,1); return;                          /* _bu_init, CdInit, CdRemove */
    case 0xab: case 0xac: card_info(a0); ret(c,1); return;                      /* _card_info / _card_load */
    case 0xaf: ret(c,1); return;                                                /* card_write_test */
    case 0x2a: for(u32 i=0;i<a2;i++) MW8(a0+i,MR8(a1+i)); ret(c,a0); return;    /* memcpy */
    case 0x2b: for(u32 i=0;i<a2;i++) MW8(a0+i,a1); ret(c,a0); return;           /* memset */
    case 0x3f: if(rt_verbose) fprintf(stderr,"[printf] %s",cstr(a0)); ret(c,0); return;
    }
    if(rt_verbose) fprintf(stderr,"[bios] unhandled A0:%02x a0=%08x a1=%08x\n",n,a0,a1);
    ret(c,0);
}

static void B0(cpu_t* c, u32 n){
    u32 a0=c->r[4], a1=c->r[5], a2=c->r[6], a3=c->r[7];
    switch(n){
    case 0x07: bios_deliver_event(a0,a1); ret(c,1); return;                     /* DeliverEvent */
    case 0x08: for(int i=0;i<32;i++) if(events[i].status==EV_FREE){             /* OpenEvent */
                   events[i]=(event_t){a0,a1,a2,a3,EV_DISABLED}; ret(c,0xf1000000u|i); return; }
               ret(c,0xffffffffu); return;
    case 0x09: events[a0&31].status=EV_FREE; ret(c,1); return;                  /* CloseEvent */
    case 0x0a:                                                                   /* WaitEvent */
    case 0x0b: { event_t* e=&events[a0&31];                                      /* TestEvent */
                 if(e->status==EV_READY){ e->status=EV_ENABLED; ret(c,1); } else ret(c, n==0x0a); return; }
    case 0x0c: if(events[a0&31].status!=EV_FREE) events[a0&31].status=EV_ENABLED; ret(c,1); return;
    case 0x0d: if(events[a0&31].status!=EV_FREE) events[a0&31].status=EV_DISABLED; ret(c,1); return;
    case 0x20: if(events[a0&31].status==EV_READY) events[a0&31].status=EV_ENABLED; ret(c,1); return;
    case 0x17: if(bios_in_exc) longjmp(bios_exc_jb,1); ret(c,0); return;        /* ReturnFromException */
    case 0x18: bios_hook_buf=0; ret(c,0); return;                               /* ResetEntryInt */
    case 0x19: bios_hook_buf=a0; ret(c,0); return;                              /* HookEntryInt */
    case 0x12: bios_pad_buf[0]=a0; bios_pad_len[0]=a1; bios_pad_buf[1]=a2; bios_pad_len[1]=a3; ret(c,2); return; /* InitPAD */
    case 0x13: bios_pad_started=1; ret(c,1); return;                            /* StartPAD */
    case 0x14: bios_pad_started=0; ret(c,1); return;                            /* StopPAD */
    case 0x15: ret(c,1); return;                                                /* PAD_init */
    case 0x5b: ret(c,0); return;                                                /* ChangeClearPad */
    case 0x56: ret(c,0x80000674u); return;                                      /* GetC0Table: fake table in kernel RAM */
    case 0x57: ret(c,0x80000874u); return;                                      /* GetB0Table */
    case 0x4a: case 0x4b: case 0x4c: case 0x50: case 0x51: ret(c,1); return;   /* InitCARD/StartCARD/StopCARD/_new_card */
    case 0x4e: ret(c,card_sector(a0,a1,a2,1)); return;                          /* _card_write */
    case 0x4f: ret(c,card_sector(a0,a1,a2,0)); return;                          /* _card_read */
    case 0x5c: ret(c,0x11); return;                                             /* _card_status: ready */
    case 0x32: ret(c,(u32)card_open(cstr(a0),a1)); return;                      /* open */
    case 0x33: ret(c,(u32)card_lseek(a0,(s32)a1,a2)); return;                   /* lseek */
    case 0x34: ret(c,(u32)card_rw(a0,a1,a2,0)); return;                         /* read */
    case 0x36: ret(c,(u32)card_close(a0)); return;                              /* close */
    case 0x41: ret(c,(u32)card_format_slot(cstr(a0))); return;                  /* format */
    case 0x45: ret(c,(u32)card_delete(cstr(a0))); return;                       /* delete */
    case 0x35: if(card_is_fd(a0)){ ret(c,(u32)card_rw(a0,a1,a2,1)); return; }
               if(a0==1){ char b[512]; u32 n2=a2<511?a2:511; for(u32 i=0;i<n2;i++) b[i]=(char)MR8(a1+i); b[n2]=0; fprintf(stderr,"[tty] %s",b); ret(c,a2); return; } ret(c,0xffffffffu); return;
    case 0x42: { char p[64]; strncpy(p,cstr(a0),63); p[63]=0; ret(c,card_firstfile(p,a1)); return; }
    case 0x43: ret(c,card_nextfile(a0)); return;
    }
    if(rt_verbose) fprintf(stderr,"[bios] unhandled B0:%02x a0=%08x\n",n,a0);
    ret(c,0);
}

static void C0(cpu_t* c, u32 n){
    u32 a0=c->r[4], a1=c->r[5];
    switch(n){
    case 0x02: { /* SysEnqIntRP(prio, struct{next,func2,func1,?}) : push front */
        MW32(a1, bios_intrp[a0&3]); bios_intrp[a0&3]=a1; ret(c,0); return; }
    case 0x03: { /* SysDeqIntRP: unlink a1 from chain a0 */
        u32 prev=0, e=bios_intrp[a0&3];
        while(e){ if(e==a1){ u32 nx=MR32(e); if(prev) MW32(prev,nx); else bios_intrp[a0&3]=nx; break; } prev=e; e=MR32(e); }
        ret(c,0); return; }
    case 0x0a: ret(c,1); return;                                                /* ChangeClearRCnt */
    }
    if(rt_verbose) fprintf(stderr,"[bios] unhandled C0:%02x\n",n);
    ret(c,0);
}

void bios_call(cpu_t* c, u32 vec){
    u32 n=c->r[9]&0xff;
    { extern int rt_trace; if(rt_trace) fprintf(stderr,"[trace] bios %02x:%02x a0=%08x a1=%08x ra=%08x\n",vec,n,c->r[4],c->r[5],c->r[31]); }
    if(vec==0xa0) A0(c,n); else if(vec==0xb0) B0(c,n); else C0(c,n);
}

/* Run the game's exception handler (HookEntryInt buffer) the way the BIOS would.
   jmp_buf layout: ra, sp, fp, s0..s7, gp. Returns when the handler calls ReturnFromException. */
/* SysEnqIntRP chains: struct {next, func2, func1, pad}. For each entry v=func1(); if v then func2(v). */
static void run_chains(cpu_t* c){
    for(int p=0;p<4;p++){
        for(u32 e=bios_intrp[p]; e; e=MR32(e)){
            u32 f1=MR32(e+8), f2=MR32(e+4);
            if(f1){ c->r[31]=0xfffffff0u; psx_call(c,f1); }
            else c->r[2]=1;
            if(c->r[2] && f2){ c->r[4]=c->r[2]; c->r[31]=0xfffffff0u; psx_call(c,f2); }
        }
    }
}
void bios_raise_interrupt(cpu_t* c){
    if(bios_in_exc) return;
    cpu_t save=*c;
    c->r[29]=0x8000f000u;                    /* BIOS exception stack in kernel RAM (below the game image) */
    bios_in_exc=1;                           /* interrupts are disabled for the whole exception: no nesting */
    run_chains(c);
    bios_in_exc=0;
    if(!bios_hook_buf){ s32 bg=c->budget; *c=save; c->budget=bg; return; }
    u32 b=bios_hook_buf;
    c->r[31]=MR32(b); c->r[29]=MR32(b+4); c->r[30]=MR32(b+8);
    for(int i=0;i<8;i++) c->r[16+i]=MR32(b+12+4*i);
    c->r[28]=MR32(b+44); c->r[2]=1;   /* setjmp() "returns" 1 at the hook point */
    bios_in_exc=1;
    { extern int rt_trace; static int once; if(++once==5){ fprintf(stderr,"[bios] IRQ#5 -> handler %08x sp=%08x vsync_ctr=%08x\n",c->r[31],c->r[29],MR32(0x800b61a0)); rt_trace=30; } }
    { extern void interp_run_until(cpu_t*,u32,u32,u32); extern psx_fn rt_lookup(u32);
      u32 h=c->r[31]; psx_fn f=rt_lookup(h);
      if(!setjmp(bios_exc_jb)){ if(f) f(c); else interp_run_until(c,h,0xfffffff0u,0); } }
    bios_in_exc=0;
    s32 budget=c->budget; *c=save; c->budget=budget;
}
