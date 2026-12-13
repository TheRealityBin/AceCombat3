/* Geometry Transformation Engine (COP2), full command set.
   Follows the documented hardware behaviour (saturation/overflow flags, UNR division, register quirks).
   Widescreen: gte_ws_scale (16.16) scales the projected X offset from OFX in RTPS/RTPT; 1.0 = original 4:3. */
#include "psx_rt.h"
#include <string.h>

s32 gte_ws_scale = 0x10000;
u64 gte_ops;

/* data registers */
#define D c->gte_d
#define C c->gte_c
static s16 VX(cpu_t* c,int i){ return (s16)D[i*2]; } static s16 VY(cpu_t* c,int i){ return (s16)(D[i*2]>>16); } static s16 VZ(cpu_t* c,int i){ return (s16)D[i*2+1]; }
#define IR0 (*(s32*)&D[8])
#define IR1 (*(s32*)&D[9])
#define IR2 (*(s32*)&D[10])
#define IR3 (*(s32*)&D[11])
#define MAC0 (*(s32*)&D[24])
#define MAC1 (*(s32*)&D[25])
#define MAC2 (*(s32*)&D[26])
#define MAC3 (*(s32*)&D[27])
#define FLAG C[31]
/* control */
static s16 M(cpu_t* c,int base,int i){ int idx=base+i/2; u32 w=C[idx]; return (s16)((i&1)? (w>>16) : w); } /* 3x3 matrix as 9 halfwords from C[base] */
#define TRX ((s32)C[5])
#define TRY ((s32)C[6])
#define TRZ ((s32)C[7])
#define RBK ((s32)C[13])
#define GBK ((s32)C[14])
#define BBK ((s32)C[15])
#define RFC ((s32)C[21])
#define GFC ((s32)C[22])
#define BFC ((s32)C[23])
#define OFX ((s32)C[24])
#define OFY ((s32)C[25])
#define H   ((u16)C[26])
#define DQA ((s16)C[27])
#define DQB ((s32)C[28])
#define ZSF3 ((s16)C[29])
#define ZSF4 ((s16)C[30])

static u8 unr[0x101];
static int unr_init;
static void init_unr(void){ for(int i=0;i<0x101;i++){ int v=(0x40000/(i+0x100)+1)/2-0x101; unr[i]=(u8)(v<0?0:v);} unr_init=1; }

/* ---- saturation helpers ---- */
static s64 mac_chk(cpu_t* c,int n,s64 v){   /* 44-bit overflow flags for MAC1..3 */
    if(v > 0x7ffffffffffLL) FLAG |= 1u<<(31-n);
    else if(v < -0x80000000000LL) FLAG |= 1u<<(28-n);
    return (v<<20)>>20;                       /* sign-extend 44 bits */
}
static s32 set_mac(cpu_t* c,int n,s64 v,int shift){ mac_chk(c,n,v); s32 r=(s32)(v>>shift); D[24+n]=(u32)r; return r; }
static s32 lim_ir(cpu_t* c,int n,s32 v,int lm){
    s32 lo = lm?0:-0x8000;
    if(v<lo){ FLAG|=1u<<(25-n); return lo; } if(v>0x7fff){ FLAG|=1u<<(25-n); return 0x7fff; } return v;
}
static void set_ir(cpu_t* c,int n,s32 v,int lm){ D[8+n]=(u32)lim_ir(c,n,v,lm); }
static u8 lim_col(cpu_t* c,int n,s32 v){ if(v<0){ FLAG|=1u<<(22-n); return 0; } if(v>255){ FLAG|=1u<<(22-n); return 255; } return (u8)v; }
static s32 mac0_chk(cpu_t* c,s64 v){ if(v>0x7fffffffLL) FLAG|=1u<<16; else if(v< -0x80000000LL) FLAG|=1u<<15; return (s32)v; }
static u16 lim_sz(cpu_t* c,s64 v){ if(v<0){ FLAG|=1u<<18; return 0; } if(v>0xffff){ FLAG|=1u<<18; return 0xffff; } return (u16)v; }
static s16 lim_sxy(cpu_t* c,s32 v,int bit){ if(v<-0x400){ FLAG|=1u<<bit; return -0x400; } if(v>0x3ff){ FLAG|=1u<<bit; return 0x3ff; } return (s16)v; }
static s16 lim_ir0(cpu_t* c,s32 v){ if(v<0){ FLAG|=1u<<12; return 0; } if(v>0x1000){ FLAG|=1u<<12; return 0x1000; } return (s16)v; }

static void push_color(cpu_t* c){
    D[20]=D[21]; D[21]=D[22];
    u32 code=D[6]>>24;
    D[22]= (u32)lim_col(c,1,MAC1>>4) | (u32)lim_col(c,2,MAC2>>4)<<8 | (u32)lim_col(c,3,MAC3>>4)<<16 | code<<24;
}
static void push_sz(cpu_t* c,u16 z){ D[16]=D[17]; D[17]=D[18]; D[18]=D[19]; D[19]=z; }
/* precise (sub-pixel, un-squeezed) screen coordinates beside the SXY FIFO, PGXP-style */
static float pf_x[4], pf_y[4], pf_z[4], pf_cx[4]; static int pf_ok[4]; static u32 pf_pc[4]; u32 gte_pc;
static void push_sxy(cpu_t* c,s16 x,s16 y){ D[12]=D[13]; D[13]=D[14]; D[14]=(u16)x|((u32)(u16)y<<16);
    pf_z[0]=pf_z[1]; pf_z[1]=pf_z[2]; pf_cx[0]=pf_cx[1]; pf_cx[1]=pf_cx[2]; pf_x[0]=pf_x[1]; pf_y[0]=pf_y[1]; pf_ok[0]=pf_ok[1]; pf_x[1]=pf_x[2]; pf_y[1]=pf_y[2]; pf_ok[1]=pf_ok[2]; pf_ok[2]=0; pf_pc[0]=pf_pc[1]; pf_pc[1]=pf_pc[2]; pf_pc[2]=gte_pc; }
/* value-keyed cache of recent projections: packet words equal to a recent GTE output are 3D vertices,
   whatever path (scratchpad, register copies) they took into the GPU packet */
pgxp_hash_t pgxp_hash[1<<16]; u32 pgxp_epoch;
static void push_sxy_p(cpu_t* c,s16 x,s16 y,float fx,float fy,float fz){ push_sxy(c,x,y); pf_x[2]=fx; pf_y[2]=fy; pf_z[2]=fz; pf_cx[2]=(float)(OFX/65536.0); pf_ok[2]=1;
    u32 v=D[14], h=(v*0x9E3779B1u)>>16; pgxp_hash_t* e=&pgxp_hash[h];
    e->val=v; e->x=fx; e->y=fy; e->z=fz; e->cx=(float)(OFX/65536.0); e->epoch=pgxp_epoch; e->site=gte_pc; }

static u32 divide(cpu_t* c,u16 h,u16 sz){
    if(!unr_init) init_unr();
    if(h < sz*2){
        int z=0; while(z<16 && !(sz & (0x8000>>z))) z++;
        u64 n=(u64)h<<z; u32 d=(u32)sz<<z;
        u32 u=unr[(d-0x7fc0)>>7]+0x101;
        d=(0x2000080-(d*u))>>8; d=(0x0000080+(d*u))>>8;
        u64 r=((n*d)+0x8000)>>16; return r>0x1ffff?0x1ffff:(u32)r;
    }
    FLAG|=1u<<17; return 0x1ffff;
}

/* ---- commands ---- */
static void rtp(cpu_t* c,int v,int sf,int lm,int last){
    int sh=sf*12; s64 x=VX(c,v), y=VY(c,v), z=VZ(c,v);
    s64 m1=((s64)TRX<<12) + M(c,0,0)*x + M(c,0,1)*y + M(c,0,2)*z;
    s64 m2=((s64)TRY<<12) + M(c,0,3)*x + M(c,0,4)*y + M(c,0,5)*z;
    s64 m3=((s64)TRZ<<12) + M(c,0,6)*x + M(c,0,7)*y + M(c,0,8)*z;
    set_mac(c,1,m1,sh); set_mac(c,2,m2,sh); set_mac(c,3,m3,sh);
    set_ir(c,1,MAC1,lm); set_ir(c,2,MAC2,lm);
    /* IR3 quirk: flag from (m3>>12), value from MAC3 */
    { s32 v3=MAC3; s32 lo=lm?0:-0x8000; s32 f=(s32)(m3>>12); if(f<-0x8000||f>0x7fff) FLAG|=1u<<22; IR3 = v3<lo?lo:v3>0x7fff?0x7fff:v3; }
    push_sz(c,lim_sz(c,m3>>12));
    u32 q=divide(c,H,(u16)D[19]);
    s64 px=(s64)q*IR1; if(gte_ws_scale!=0x10000) px=(px*gte_ws_scale)>>16;
    s64 sx=mac0_chk(c,px+OFX), sy=mac0_chk(c,(s64)q*IR2+OFY);
    MAC0=(s32)sy;
    push_sxy_p(c,lim_sxy(c,(s32)(sx>>16),14),lim_sxy(c,(s32)(sy>>16),13),
               (float)(((double)q*IR1+OFX)/65536.0),(float)(((double)q*IR2+OFY)/65536.0),(float)(m3/4096.0));
    if(last){ s64 dq=(s64)DQA*q+DQB; MAC0=mac0_chk(c,dq); IR0=lim_ir0(c,(s32)(dq>>12)); }
}
static void mvmva_core(cpu_t* c,int sf,int lm,int mx,int vv,int cv){
    int sh=sf*12; s64 vx,vy,vz;
    if(vv<3){ vx=VX(c,vv); vy=VY(c,vv); vz=VZ(c,vv); } else { vx=(s16)IR1; vy=(s16)IR2; vz=(s16)IR3; }
    int mb = mx==0?0: mx==1?8: 16;
    s64 t[3]={0,0,0};
    if(cv==0){ t[0]=TRX; t[1]=TRY; t[2]=TRZ; } else if(cv==1){ t[0]=RBK; t[1]=GBK; t[2]=BBK; } else if(cv==2){ t[0]=RFC; t[1]=GFC; t[2]=BFC; }
    for(int r=0;r<3;r++){
        s64 m;
        if(mx==3){ /* garbage matrix */ s16 a=(s16)(-(s32)((D[6]&255)<<4)), b=(s16)((D[6]&255)<<4), cc=(s16)IR0, d2=M(c,0,2), d3=M(c,0,4);
            s16 row[3][3]={{a,b,cc},{d2,d2,d2},{d3,d3,d3}}; m=row[r][0]*vx+row[r][1]*vy+row[r][2]*vz; }
        else m=M(c,mb,r*3)*vx+M(c,mb,r*3+1)*vy+M(c,mb,r*3+2)*vz;
        s64 acc;
        if(cv==2){ /* hardware bug: FC vector result is lost except flags */ s64 tmp=(t[r]<<12)+M(c,mb,r*3)*vx; mac_chk(c,r+1,tmp); lim_ir(c,r+1,(s32)(tmp>>sh),0);
                   acc=M(c,mb,r*3+1)*vy+M(c,mb,r*3+2)*vz; }
        else acc=(t[r]<<12)+m;
        set_mac(c,r+1,acc,sh);
    }
    set_ir(c,1,MAC1,lm); set_ir(c,2,MAC2,lm); set_ir(c,3,MAC3,lm);
}
static void interp_color(cpu_t* c,s64 m1,s64 m2,s64 m3,int sf,int lm){   /* MAC = m; IR = lim((FC<<12 - MAC)>>sf); MAC = IR*IR0 + MAC */
    int sh=sf*12;
    s32 i1=lim_ir(c,1,(s32)(mac_chk(c,1,((s64)RFC<<12)-m1)>>sh),0);
    s32 i2=lim_ir(c,2,(s32)(mac_chk(c,2,((s64)GFC<<12)-m2)>>sh),0);
    s32 i3=lim_ir(c,3,(s32)(mac_chk(c,3,((s64)BFC<<12)-m3)>>sh),0);
    set_mac(c,1,(s64)i1*(s16)IR0+m1,sh); set_mac(c,2,(s64)i2*(s16)IR0+m2,sh); set_mac(c,3,(s64)i3*(s16)IR0+m3,sh);
    set_ir(c,1,MAC1,lm); set_ir(c,2,MAC2,lm); set_ir(c,3,MAC3,lm);
    push_color(c);
}
/* lighting: IR = (LLM*V)>>sf ; IR = (BK<<12 + LCM*IR)>>sf */
static void light(cpu_t* c,int v,int sf,int lm){
    mvmva_core(c,sf,lm,1,v,3);
    mvmva_core(c,sf,lm,2,3,1);
}
static void color_mul(cpu_t* c,int sf,int lm,int depth){
    u32 rgb=D[6]; s64 r=rgb&255, g=(rgb>>8)&255, b=(rgb>>16)&255;
    s64 m1=(r*(s16)IR1)<<4, m2=(g*(s16)IR2)<<4, m3=(b*(s16)IR3)<<4;
    if(depth){ interp_color(c,m1,m2,m3,sf,lm); return; }
    int sh=sf*12; set_mac(c,1,m1,sh); set_mac(c,2,m2,sh); set_mac(c,3,m3,sh);
    set_ir(c,1,MAC1,lm); set_ir(c,2,MAC2,lm); set_ir(c,3,MAC3,lm); push_color(c);
}

void gte_op(cpu_t* c,u32 cmd){
    gte_ops++;
    int sf=(cmd>>19)&1, lm=(cmd>>10)&1, op=cmd&0x3f, sh=sf*12;
    FLAG=0;
    switch(op){
    case 0x01: rtp(c,0,sf,lm,1); break;                                        /* RTPS */
    case 0x30: rtp(c,0,sf,lm,0); rtp(c,1,sf,lm,0); rtp(c,2,sf,lm,1); break;    /* RTPT */
    case 0x06: { s64 x0=(s16)D[12], y0=(s16)(D[12]>>16), x1=(s16)D[13], y1=(s16)(D[13]>>16), x2=(s16)D[14], y2=(s16)(D[14]>>16);
                 MAC0=mac0_chk(c,x0*y1+x1*y2+x2*y0-x0*y2-x1*y0-x2*y1); } break;   /* NCLIP */
    case 0x0c: { s64 d1=M(c,0,0), d2=M(c,0,4), d3=M(c,0,8);                    /* OP */
                 set_mac(c,1,(s64)(s16)IR3*d2-(s64)(s16)IR2*d3,sh); set_mac(c,2,(s64)(s16)IR1*d3-(s64)(s16)IR3*d1,sh); set_mac(c,3,(s64)(s16)IR2*d1-(s64)(s16)IR1*d2,sh);
                 set_ir(c,1,MAC1,lm); set_ir(c,2,MAC2,lm); set_ir(c,3,MAC3,lm); } break;
    case 0x10: { u32 rgb=D[6]; interp_color(c,(s64)(rgb&255)<<16,(s64)((rgb>>8)&255)<<16,(s64)((rgb>>16)&255)<<16,sf,lm); } break; /* DPCS */
    case 0x11: interp_color(c,(s64)(s16)IR1<<12,(s64)(s16)IR2<<12,(s64)(s16)IR3<<12,sf,lm); break;                                  /* INTPL */
    case 0x12: mvmva_core(c,sf,lm,(cmd>>17)&3,(cmd>>15)&3,(cmd>>13)&3); break;  /* MVMVA */
    case 0x13: light(c,0,sf,lm); color_mul(c,sf,lm,1); break;                  /* NCDS */
    case 0x14: mvmva_core(c,sf,lm,2,3,1); color_mul(c,sf,lm,1); break;        /* CDP: (BK + LCM*IR) then depth */
    case 0x16: for(int v=0;v<3;v++){ light(c,v,sf,lm); color_mul(c,sf,lm,1); } break;   /* NCDT */
    case 0x1b: light(c,0,sf,lm); color_mul(c,sf,lm,0); break;                  /* NCCS */
    case 0x1c: mvmva_core(c,sf,lm,2,3,1); color_mul(c,sf,lm,0); break;        /* CC */
    case 0x1e: light(c,0,sf,lm); push_color(c); break;                         /* NCS */
    case 0x20: for(int v=0;v<3;v++){ light(c,v,sf,lm); push_color(c); } break; /* NCT */
    case 0x28: set_mac(c,1,(s64)(s16)IR1*(s16)IR1,sh); set_mac(c,2,(s64)(s16)IR2*(s16)IR2,sh); set_mac(c,3,(s64)(s16)IR3*(s16)IR3,sh);
               set_ir(c,1,MAC1,lm); set_ir(c,2,MAC2,lm); set_ir(c,3,MAC3,lm); break;   /* SQR */
    case 0x29: color_mul(c,sf,lm,1); break;                                    /* DCPL */
    case 0x2a: for(int k=0;k<3;k++){ u32 rgb=D[20]; interp_color(c,(s64)(rgb&255)<<16,(s64)((rgb>>8)&255)<<16,(s64)((rgb>>16)&255)<<16,sf,lm); } break; /* DPCT */
    case 0x2d: { s64 v=(s64)ZSF3*((u16)D[17]+(u16)D[18]+(u16)D[19]); MAC0=mac0_chk(c,v); D[7]=lim_sz(c,v>>12); } break;            /* AVSZ3 */
    case 0x2e: { s64 v=(s64)ZSF4*((u16)D[16]+(u16)D[17]+(u16)D[18]+(u16)D[19]); MAC0=mac0_chk(c,v); D[7]=lim_sz(c,v>>12); } break; /* AVSZ4 */
    case 0x3d: set_mac(c,1,(s64)(s16)IR1*(s16)IR0,sh); set_mac(c,2,(s64)(s16)IR2*(s16)IR0,sh); set_mac(c,3,(s64)(s16)IR3*(s16)IR0,sh);
               set_ir(c,1,MAC1,lm); set_ir(c,2,MAC2,lm); set_ir(c,3,MAC3,lm); push_color(c); break;                                   /* GPF */
    case 0x3e: set_mac(c,1,((s64)MAC1<<sh)+(s64)(s16)IR1*(s16)IR0,sh); set_mac(c,2,((s64)MAC2<<sh)+(s64)(s16)IR2*(s16)IR0,sh);
               set_mac(c,3,((s64)MAC3<<sh)+(s64)(s16)IR3*(s16)IR0,sh);
               set_ir(c,1,MAC1,lm); set_ir(c,2,MAC2,lm); set_ir(c,3,MAC3,lm); push_color(c); break;                                   /* GPL */
    case 0x3f: for(int v=0;v<3;v++){ light(c,v,sf,lm); color_mul(c,sf,lm,0); } break;   /* NCCT */
    default: break;
    }
    if(FLAG & 0x7f87e000u) FLAG|=0x80000000u;
}

/* ---- register access with hardware quirks ---- */
static u32 lzcr(u32 v){ u32 x = (v&0x80000000u)? ~v : v; int n=0; while(n<32 && !(x&(0x80000000u>>n))) n++; return (u32)n; }
u32 gte_mfc2(cpu_t* c,int r){
    switch(r){
    case 1: case 3: case 5: case 8: case 9: case 10: case 11: return (u32)(s32)(s16)D[r];
    case 7: case 16: case 17: case 18: case 19: return D[r]&0xffff;
    case 15: return D[14];
    case 28: case 29: { s32 r1=(s16)IR1>>7, g1=(s16)IR2>>7, b1=(s16)IR3>>7;
        r1=r1<0?0:r1>31?31:r1; g1=g1<0?0:g1>31?31:g1; b1=b1<0?0:b1>31?31:b1; return (u32)(r1|(g1<<5)|(b1<<10)); }
    }
    return D[r];
}
void gte_mtc2(cpu_t* c,int r,u32 v){
    switch(r){
    case 15: push_sxy(c,(s16)v,(s16)(v>>16)); return;
    case 12: case 13: case 14: pf_ok[r-12]=0; D[r]=v; return;
    case 28: D[28]=v&0x7fff; IR1=(s32)((v&31)<<7); IR2=(s32)(((v>>5)&31)<<7); IR3=(s32)(((v>>10)&31)<<7); return;
    case 29: return;
    case 30: D[30]=v; D[31]=lzcr(v); return;
    case 31: return;
    case 1: case 3: case 5: case 8: case 9: case 10: case 11: D[r]=(u32)(s32)(s16)v; return;
    case 7: case 16: case 17: case 18: case 19: D[r]=v&0xffff; return;
    }
    D[r]=v;
}
u32 gte_cfc2(cpu_t* c,int r){ return C[r]; }
void gte_ctc2(cpu_t* c,int r,u32 v){
    switch(r){
    case 4: case 12: case 20: case 26: case 27: case 29: case 30: v=(u32)(s32)(s16)v; break;
    case 31: v&=0x7ffff000u; if(v&0x7f87e000u) v|=0x80000000u; break;
    }
    C[r]=v;
}
void gte_lwc2(cpu_t* c,int r,u32 v){ gte_mtc2(c,r,v); }
u32 gte_swc2(cpu_t* c,int r){ return gte_mfc2(c,r); }
/* shadow of RAM words that hold GTE-projected screen coordinates: value + precise un-squeezed x/y */
pgxp_t pgxp_mem[0x80000];
void gte_swc2_at(cpu_t* c,int r,u32 a){
    u32 v=gte_mfc2(c,r); MW32(a,v);
    if(r>=12 && r<=15 && (a&0x1fe00000u)==0){
        int k = r==15?2:r-12;
        pgxp_t* p=&pgxp_mem[(a&0x1ffffc)>>2];
        if(pf_ok[k]){ p->val=v; p->x=pf_x[k]; p->y=pf_y[k]; p->z=pf_z[k]; p->cx=pf_cx[k]; p->tag=pf_pc[k]|1; } else p->tag=0;
    }
}
