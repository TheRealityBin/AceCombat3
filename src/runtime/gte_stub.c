/* GTE register file only (boot test). Full GTE arithmetic replaces this in gte.c. */
#include "psx_rt.h"
u64 gte_ops;
void gte_op(cpu_t* c,u32 cmd){ (void)c;(void)cmd; gte_ops++; }
u32 gte_mfc2(cpu_t* c,int r){ return c->gte_d[r]; } u32 gte_cfc2(cpu_t* c,int r){ return c->gte_c[r]; }
void gte_mtc2(cpu_t* c,int r,u32 v){ c->gte_d[r]=v; } void gte_ctc2(cpu_t* c,int r,u32 v){ c->gte_c[r]=v; }
void gte_lwc2(cpu_t* c,int r,u32 v){ c->gte_d[r]=v; } u32 gte_swc2(cpu_t* c,int r){ return c->gte_d[r]; }
