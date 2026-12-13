/* Runtime interface for recompiled PS1 code (Ace Combat 3 recomp). */
#pragma once
#include <stdint.h>
typedef uint8_t u8; typedef int8_t s8; typedef uint16_t u16; typedef int16_t s16;
typedef uint32_t u32; typedef int32_t s32; typedef uint64_t u64; typedef int64_t s64;

typedef struct cpu_t {
    u32 r[32]; u32 hi, lo; u32 pc;
    u32 cop0[32];
    u32 gte_d[32], gte_c[32];
    u64 cycles; s32 budget; u32 in_irq;
} cpu_t;
void psx_service(cpu_t*, u32 pc);
#define PSX_TICK(c,pc) do{ if(--(c)->budget<=0) psx_service((c),(pc)); }while(0)

typedef void (*psx_fn)(cpu_t*);
typedef struct { u32 start, end; psx_fn fn; } psx_func_entry;

extern u8 psx_ram[0x200000];
extern u8 psx_scratch[0x400];

/* memory: RAM / scratchpad fast path, everything else through the HW layer */
u32 hw_read(u32 a, int size); void hw_write(u32 a, u32 v, int size);
static inline u32 phys(u32 a){ return a & 0x1fffffff; }
static inline int  in_ram(u32 p){ return p < 0x800000; }          /* 2 MB mirrored x4 */
static inline u32 MR8 (u32 a){ u32 p=phys(a); if(in_ram(p)) return psx_ram[p&0x1fffff]; if((p&0xfffffc00)==0x1f800000) return psx_scratch[p&0x3ff]; return hw_read(a,1); }
static inline u32 MR16(u32 a){ u32 p=phys(a); if(in_ram(p)) return *(u16*)&psx_ram[p&0x1ffffe]; if((p&0xfffffc00)==0x1f800000) return *(u16*)&psx_scratch[p&0x3fe]; return hw_read(a,2); }
static inline u32 MR32(u32 a){ u32 p=phys(a); if(in_ram(p)) return *(u32*)&psx_ram[p&0x1ffffc]; if((p&0xfffffc00)==0x1f800000) return *(u32*)&psx_scratch[p&0x3fc]; return hw_read(a,4); }
static inline void MW8 (u32 a,u32 v){ u32 p=phys(a); if(in_ram(p)){ psx_ram[p&0x1fffff]=(u8)v; return;} if((p&0xfffffc00)==0x1f800000){ psx_scratch[p&0x3ff]=(u8)v; return;} hw_write(a,v,1); }
static inline void MW16(u32 a,u32 v){ u32 p=phys(a); if(in_ram(p)){ *(u16*)&psx_ram[p&0x1ffffe]=(u16)v; return;} if((p&0xfffffc00)==0x1f800000){ *(u16*)&psx_scratch[p&0x3fe]=(u16)v; return;} hw_write(a,v,2); }
static inline void MW32(u32 a,u32 v){ u32 p=phys(a); if(in_ram(p)){ *(u32*)&psx_ram[p&0x1ffffc]=v; return;} if((p&0xfffffc00)==0x1f800000){ *(u32*)&psx_scratch[p&0x3fc]=v; return;} hw_write(a,v,4); }

u32 psx_lwl(cpu_t*,u32 a,u32 rt); u32 psx_lwr(cpu_t*,u32 a,u32 rt);
void psx_swl(cpu_t*,u32 a,u32 rt); void psx_swr(cpu_t*,u32 a,u32 rt);
void psx_div(cpu_t*,u32 a,u32 b); void psx_divu(cpu_t*,u32 a,u32 b);

/* control flow */
void psx_call(cpu_t*, u32 target);      /* call: known function, BIOS vector, overlay, or interpreter */
void psx_dispatch(cpu_t*, u32 target);  /* tail jump: same as call (callee returns to our caller) */
void psx_syscall(cpu_t*, u32 pc); void psx_break(cpu_t*, u32 pc);
void psx_unimpl(cpu_t*, u32 pc, u32 w);

/* COP0 / GTE */
u32 cop0_read(cpu_t*, int r); void cop0_write(cpu_t*, int r, u32 v); void cop0_rfe(cpu_t*);
void gte_op(cpu_t*, u32 cmd);
u32 gte_mfc2(cpu_t*, int r); u32 gte_cfc2(cpu_t*, int r);
void gte_mtc2(cpu_t*, int r, u32 v); void gte_ctc2(cpu_t*, int r, u32 v);
void gte_lwc2(cpu_t*, int r, u32 v); u32 gte_swc2(cpu_t*, int r); void gte_swc2_at(cpu_t*, int r, u32 addr);
typedef struct { u32 val; float x, y, z, cx; u32 tag; } pgxp_t;   /* z = view depth (SZ units), 0 = unknown; cx = projection centre X (OFX) */   /* tagged when val still equals the RAM word */
extern pgxp_t pgxp_mem[0x80000]; extern u32 gte_pc;
/* widescreen: un-squeeze a GTE screen x (OFX = 160) for 2D elements placed at projected positions */
extern s32 gte_ws_scale;
static inline s32 WS_X(s32 x){ return gte_ws_scale==0x10000 ? x : 160 + (s32)(((s64)(x-160)*65536)/gte_ws_scale); }
typedef struct { u32 val; float x, y, z, cx; u32 epoch, site; } pgxp_hash_t;
extern pgxp_hash_t pgxp_hash[1<<16]; extern u32 pgxp_epoch;   /* epoch = frame counter */ extern s32 gte_ws_scale;
