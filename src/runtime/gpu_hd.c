/* High-resolution, widescreen renderer (CPU rasterizer; the window layer only blits its output).

   It runs beside the native reference rasterizer (gpu_soft.c), which keeps maintaining the 1024x512 VRAM
   so texture pages, CLUTs, render-to-texture and VRAM readback stay exact. Every primitive that targets a
   display-sized drawing area is drawn again here into a hi-res "target" bound to that VRAM region:

     - resolution: 240-line screens x HD_K (240 -> 240*K lines; 480-line menus get the same output height),
       width from the aspect ratio
     - widescreen: the GTE squeezes 3D X by 3/4 (gte_ws_scale), so the game itself culls and clips for the
       wider view. Vertices that came from the GTE (PGXP-style RAM shadow, see gte_swc2_at) are un-squeezed
       around the screen centre, using their precise sub-pixel position; 2D (HUD, menus) stays 4:3 and centred.
     - textures, CLUTs, texture windows and blending use exactly the native rules; sampling is affine, like
       the PS1, so the original pixel look is kept, just sharper geometry.
   Uploads, copies and fills into a target region are mirrored (nearest-upscaled), so FMV frames and
   pre-drawn screens still appear.

   Threading: when a primitive arrives its geometry is resolved at once (vertex lookup, widescreen mapping,
   clip, texture state), and the finished command is queued. The queue is rasterized by a pool of threads,
   each owning interleaved 8-row stripes of every target, so commands are applied in submission order on
   every row and the result is identical to drawing them one by one. The queue is flushed before anything
   that would change what a queued command reads (VRAM uploads, copies, fills, native draws outside the
   display buffers), before presenting, and when a primitive samples a texture inside a display buffer.
   AC3_THREADS=N overrides the thread count (1 = no threads). */
#include "psx_rt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#include <unistd.h>
#endif

extern u16 vram[512][1024];
extern u32 gp0_src[16];

int   hd_enabled = 0;
int   hd_show2d = 0;                /* debug view (F4 / AC3_HD_SHOW2D=1) */
int   hd_persp = 1;                 /* perspective-correct textures on 3D polygons (AC3_HD_PERSP=0: affine like the PS1) */
int   HD_K = 3;                 /* vertical scale (240 -> 720) */
float hd_aspect = 16.0f/9.0f;   /* output aspect; 4/3 = original framing */

typedef struct { int used, ox, oy, aw, ah, W, H, k; float ext; u16* px; } hd_target;   /* k = pixels per native pixel */
static hd_target tg[4];

/* GPU state mirrored from GP0 E1..E6 (same as gpu_soft.c) */
static int dx1, dy1, dx2=1023, dy2=511, offx, offy;
static int tp_x, tp_y, tp_mode, tp_abr, tex_disable;
static int tw_mask_x, tw_mask_y, tw_off_x, tw_off_y, rect_flip_x, rect_flip_y;

u64 hd_vtx_tagged, hd_vtx_untagged, hd_prims, hd_flushes, hd_immediate;
u32 site_pc[64], site_op[64], site_tp[64]; u64 site_n[64];
void gpu_hd_sites(void){ for(int i=0;i<64&&site_pc[i];i++) fprintf(stderr,"  gte site %08x: %llu prims (op %02x tpage %04x)\n",site_pc[i],(unsigned long long)site_n[i],site_op[i],site_tp[i]); }

/* pixels per native pixel for a buffer of height h: K for 240-line screens; 480-line (interlaced menu) screens
   get about the same output height instead of twice it */
static int kscale(int h){ if(h<=256) return HD_K; int k=(HD_K*240+h/2)/h; return k<1?1:k; }
static hd_target* target_for(int x,int y,int w,int h){
    for(int i=0;i<4;i++) if(tg[i].used && tg[i].ox==x && tg[i].oy==y && tg[i].aw==w && tg[i].ah==h) return &tg[i];
    int k=0; for(int i=0;i<4;i++) if(!tg[i].used){ k=i; break; }
    hd_target* t=&tg[k]; free(t->px);
    t->used=1; t->ox=x; t->oy=y; t->aw=w; t->ah=h;
    t->k=kscale(h);
    t->H=h*t->k; t->W=(int)(t->H*hd_aspect+0.5f)&~1; if(t->W<w*t->k) t->W=w*t->k;
    t->ext=(t->W/(float)t->k - w)*0.5f;
    t->px=calloc((size_t)t->W*t->H,2);
    return t;
}
static hd_target* target_at(int x,int y){ for(int i=0;i<4;i++) if(tg[i].used && tg[i].ox==x && tg[i].oy==y) return &tg[i]; return 0; }

/* ---- pixel ops (identical rules to the native path) ---- */
static inline u16 blend(u16 b, u16 c, int abr){
    int br=b&31, bg=(b>>5)&31, bb=(b>>10)&31, fr=c&31, fg=(c>>5)&31, fb=(c>>10)&31, r,g,bl;
    switch(abr){ case 0: r=(br+fr)/2; g=(bg+fg)/2; bl=(bb+fb)/2; break;
                 case 1: r=br+fr; g=bg+fg; bl=bb+fb; break;
                 case 2: r=br-fr; g=bg-fg; bl=bb-fb; break;
                 default: r=br+fr/4; g=bg+fg/4; bl=bb+fb/4; }
    r=r<0?0:r>31?31:r; g=g<0?0:g>31?31:g; bl=bl<0?0:bl>31?31:bl; return (u16)(r|(g<<5)|(bl<<10)|(c&0x8000));
}
static inline u16 shade(u16 t, int r, int g, int b){
    int tr=(t&31)*r/128, tg_=((t>>5)&31)*g/128, tb=((t>>10)&31)*b/128;
    tr=tr>31?31:tr; tg_=tg_>31?31:tg_; tb=tb>31?31:tb; return (u16)(tr|(tg_<<5)|(tb<<10)|(t&0x8000));
}

typedef struct { float x, y, r, g, b, u, v, w; } hv;   /* w = 1/depth for perspective texturing, 0 = none */

/* ---- queued commands: everything needed to rasterize, resolved at submission ---- */
enum { C_POLY=1, C_RECT, C_LINE };
typedef struct {
    u8 kind, tgt, tex, gour, raw, semi, mode, abr, quad, persp;
    u8 twmx, twmy, twox, twoy, flipx, flipy;
    s16 cx0, cy0, cx1, cy1;             /* clip, target pixels */
    s16 clut_x, clut_y, tpx, tpy;
    hv v[4];                            /* poly: vertices; line: v[0], v[1] */
    /* rect */
    int X0, X1, Y0, Y1, u0, v0, r, g, b; float xb;   /* xb = (x0+ext)*K */
    u32 c0, c1;                         /* line colours */
} hd_cmd;

static hd_cmd* q; static int qn, qcap;

/* rows owned by one rasterizer thread: stripe s = y>>3 belongs to thread s % n */
typedef struct { int id, n; } band;
static inline int band_first(const band* bd, int y){         /* first owned row >= y */
    if(bd->n==1) return y;
    int s=y>>3, m=s%bd->n;
    if(m==bd->id) return y;
    int d=(bd->id-m+bd->n)%bd->n; return (s+d)<<3;
}
#define FOR_ROWS(y,from,to,bd) for(int y=band_first(bd,from); y<=(to); y=((y&7)==7)?band_first(bd,y+1):y+1)

static void tri(hd_target* t, const hd_cmd* c, hv a, hv b, hv cc, const band* bd){
    float area=(b.x-a.x)*(cc.y-a.y)-(b.y-a.y)*(cc.x-a.x);
    if(fabsf(area)<1e-6f) return;
    if(area<0){ hv tmp=b; b=cc; cc=tmp; area=-area; }
    float miny=fminf(a.y,fminf(b.y,cc.y)), maxy=fmaxf(a.y,fmaxf(b.y,cc.y));
    int y0=(int)ceilf(miny-0.5f), y1=(int)ceilf(maxy-0.5f)-1;      /* rows whose centre lies inside */
    if(y0<c->cy0)y0=c->cy0; if(y1>c->cy1)y1=c->cy1; if(y0>y1) return;
    /* edges as E(x,y)=A*x+B*y+C >= 0 inside (CCW after the swap above) */
    const hv* P[3]={&a,&b,&cc}; float A[3],B[3],C[3]; int tl[3];
    for(int i=0;i<3;i++){ const hv* p=P[(i+1)%3]; const hv* qv=P[(i+2)%3];
        A[i]=-(qv->y-p->y); B[i]=(qv->x-p->x); C[i]=-(A[i]*p->x+B[i]*p->y);
        tl[i]= (qv->y>p->y) || (qv->y==p->y && qv->x<p->x); }
    /* attribute planes: f(x,y)=f0+fx*x+fy*y */
    float inv=1.0f/area;
    #define PLANE(F,fa,fb,fc) float F##x=((fb-fa)*(cc.y-a.y)-(fc-fa)*(b.y-a.y))*inv, F##y=((fc-fa)*(b.x-a.x)-(fb-fa)*(cc.x-a.x))*inv, F##0=fa-F##x*a.x-F##y*a.y
    PLANE(R,a.r,b.r,cc.r); PLANE(G,a.g,b.g,cc.g); PLANE(Bc,a.b,b.b,cc.b); PLANE(U,a.u,b.u,cc.u); PLANE(V,a.v,b.v,cc.v);
    const int persp=c->persp;
    float Wx=0,Wy=0,W0=0,QUx=0,QUy=0,QU0=0,QVx=0,QVy=0,QV0=0;
    if(persp){ PLANE(Wp,a.w,b.w,cc.w); PLANE(Qu,a.u*a.w,b.u*b.w,cc.u*cc.w); PLANE(Qv,a.v*a.w,b.v*b.w,cc.v*cc.w);
        Wx=Wpx; Wy=Wpy; W0=Wp0; QUx=Qux; QUy=Quy; QU0=Qu0; QVx=Qvx; QVy=Qvy; QV0=Qv0; }
    #undef PLANE
    const int textured=c->tex, gouraud=c->gour, raw=c->raw, semi=c->semi, mode=c->mode, abr=c->abr;
    const int clut_x=c->clut_x, tpx=c->tpx, tpy=c->tpy, cx0=c->cx0, cx1=c->cx1;
    u16 flat=(u16)(((int)a.r>>3)|(((int)a.g>>3)<<5)|(((int)a.b>>3)<<10));
    int twin = c->twmx|c->twmy;
    int ux_and=~(c->twmx*8), ux_or=(c->twox&c->twmx)*8, vy_and=~(c->twmy*8), vy_or=(c->twoy&c->twmy)*8;
    const u16* clut=&vram[c->clut_y&511][0];
    int fr=(int)a.r, fg=(int)a.g, fb=(int)a.b;
    u16 lr[32], lg[32], lb[32];
    if(textured && !gouraud && !raw) for(int i=0;i<32;i++){ int vr=i*fr/128, vg=i*fg/128, vb=i*fb/128;
        lr[i]=(u16)(vr>31?31:vr); lg[i]=(u16)((vg>31?31:vg)<<5); lb[i]=(u16)((vb>31?31:vb)<<10); }
    FOR_ROWS(y,y0,y1,bd){
        float py=y+0.5f, lo=-1e30f, hi=1e30f;
        for(int i=0;i<3;i++){
            float K=B[i]*py+C[i];
            if(A[i]>0){ float x=-K/A[i]; if(x>lo) lo=x; }        /* inside for x >= x */
            else if(A[i]<0){ float x=-K/A[i]; if(x<hi) hi=x; }
            else if(K<0 || (K==0 && !tl[i])) { lo=1e30f; break; }
        }
        int x0=(int)ceilf(lo-0.5f), x1=(int)ceilf(hi-0.5f)-1;
        if(x0<cx0)x0=cx0; if(x1>cx1)x1=cx1; if(x0>x1) continue;
        u16* row=t->px+(size_t)y*t->W;
        float fx=x0+0.5f;
        float r=R0+Rx*fx+Ry*py, g=G0+Gx*fx+Gy*py, bl=Bc0+Bcx*fx+Bcy*py, u=U0+Ux*fx+Uy*py, v=V0+Vx*fx+Vy*py;
        if(!textured){
            if(!gouraud && !semi){ for(int x=x0;x<=x1;x++) row[x]=flat; continue; }
            for(int x=x0;x<=x1;x++, r+=Rx, g+=Gx, bl+=Bcx){
                u16 out = gouraud ? (u16)(((int)r>>3)|(((int)g>>3)<<5)|(((int)bl>>3)<<10)) : flat;
                row[x] = semi ? blend(row[x],out,abr) : out;
            }
            continue;
        }
        if(persp){
            /* perspective-correct: u/z, v/z, 1/z are linear in screen space */
            float qw=W0+Wx*fx+Wy*py, qu=QU0+QUx*fx+QUy*py, qv=QV0+QVx*fx+QVy*py;
            for(int x=x0;x<=x1;x++, qw+=Wx, qu+=QUx, qv+=QVx, r+=Rx, g+=Gx, bl+=Bcx){
                float iw=1.0f/qw;
                int tu=(int)(qu*iw+1024.0f)-1024, tv=(int)(qv*iw+1024.0f)-1024;
                if(twin){ tu=(tu&ux_and)|ux_or; tv=(tv&vy_and)|vy_or; }
                tu&=255; tv&=255;
                u16 tx; const u16* trow=&vram[(tpy+tv)&511][0];
                if(mode==0){ u16 ww=trow[(tpx+(tu>>2))&1023]; tx=clut[(clut_x+((ww>>((tu&3)*4))&15))&1023]; }
                else if(mode==1){ u16 ww=trow[(tpx+(tu>>1))&1023]; tx=clut[(clut_x+((ww>>((tu&1)*8))&255))&1023]; }
                else tx=trow[(tpx+tu)&1023];
                if(!tx) continue;
                u16 out = raw ? tx : gouraud ? shade(tx,(int)r,(int)g,(int)bl) : (u16)(lr[tx&31]|lg[(tx>>5)&31]|lb[(tx>>10)&31]|(tx&0x8000));
                if(semi && (tx&0x8000)) out=blend(row[x],out,abr);
                row[x]=out;
            }
            continue;
        }
        /* textured: 8.16 fixed-point UV stepping, texture window applied only when set; one loop per texture
           mode, flat shading through per-channel tables (same results as shade()) */
        int ui=(int)(u*65536.0f), vi=(int)(v*65536.0f), dui=(int)(Ux*65536.0f), dvi=(int)(Vx*65536.0f);
        if(gouraud && !raw){
            /* gouraud: colour stepped in float exactly as before */
            for(int x=x0;x<=x1;x++, ui+=dui, vi+=dvi, r+=Rx, g+=Gx, bl+=Bcx){
                int tu=(ui>>16), tv=(vi>>16);
                if(twin){ tu=(tu&ux_and)|ux_or; tv=(tv&vy_and)|vy_or; }
                tu&=255; tv&=255;
                u16 tx; const u16* trow=&vram[(tpy+tv)&511][0];
                if(mode==0){ u16 w=trow[(tpx+(tu>>2))&1023]; tx=clut[(clut_x+((w>>((tu&3)*4))&15))&1023]; }
                else if(mode==1){ u16 w=trow[(tpx+(tu>>1))&1023]; tx=clut[(clut_x+((w>>((tu&1)*8))&255))&1023]; }
                else tx=trow[(tpx+tu)&1023];
                if(!tx) continue;
                u16 out=shade(tx,(int)r,(int)g,(int)bl);
                if(semi && (tx&0x8000)) out=blend(row[x],out,abr);
                row[x]=out;
            }
            continue;
        }
        #define FLATLOOP(FETCH) for(int x=x0;x<=x1;x++, ui+=dui, vi+=dvi){ \
            int tu=(ui>>16), tv=(vi>>16); \
            if(twin){ tu=(tu&ux_and)|ux_or; tv=(tv&vy_and)|vy_or; } \
            tu&=255; tv&=255; \
            const u16* trow=&vram[(tpy+tv)&511][0]; u16 tx; FETCH; \
            if(!tx) continue; \
            u16 out= raw ? tx : (u16)(lr[tx&31]|lg[(tx>>5)&31]|lb[(tx>>10)&31]|(tx&0x8000)); \
            if(semi && (tx&0x8000)) out=blend(row[x],out,abr); \
            row[x]=out; }
        if(mode==0)      FLATLOOP({ u16 w=trow[(tpx+(tu>>2))&1023]; tx=clut[(clut_x+((w>>((tu&3)*4))&15))&1023]; })
        else if(mode==1) FLATLOOP({ u16 w=trow[(tpx+(tu>>1))&1023]; tx=clut[(clut_x+((w>>((tu&1)*8))&255))&1023]; })
        else             FLATLOOP({ tx=trow[(tpx+tu)&1023]; })
        #undef FLATLOOP
    }
}

static void run_rect(hd_target* t, const hd_cmd* c, const band* bd){
    int K=t->k, X0=c->X0, X1=c->X1, Y0=c->Y0, Y1=c->Y1;
    int xa=X0<c->cx0?c->cx0:X0, xe=X1-1<c->cx1?X1-1:c->cx1; if(xa>xe) return;
    int ya=Y0<c->cy0?c->cy0:Y0, ye=Y1-1<c->cy1?Y1-1:c->cy1; if(ya>ye) return;
    if(!c->tex){
        u16 out=(u16)((c->r>>3)|((c->g>>3)<<5)|((c->b>>3)<<10));
        FOR_ROWS(Y,ya,ye,bd){ u16* row=t->px+(size_t)Y*t->W;
            if(c->semi) for(int X=xa;X<=xe;X++) row[X]=blend(row[X],out,c->abr);
            else for(int X=xa;X<=xe;X++) row[X]=out; }
        return;
    }
    /* texel column per target column, same expression as per pixel */
    static int ucols[16][8192]; int* ucol=ucols[bd->id];   /* one per rasterizer thread */
    int nw=xe-xa+1; if(nw>8192) nw=8192, xe=xa+8191;
    for(int X=xa;X<=xe;X++){ int i=(int)floorf((X-c->xb)/(float)K); ucol[X-xa]=c->u0+(c->flipx?-i:i); }
    int twin=c->twmx|c->twmy, mode=c->mode, raw=c->raw, semi=c->semi, abr=c->abr;
    int ux_and=~(c->twmx*8), ux_or=(c->twox&c->twmx)*8;
    if(twin) for(int X=xa;X<=xe;X++) ucol[X-xa]=(ucol[X-xa]&ux_and)|ux_or;
    for(int X=xa;X<=xe;X++) ucol[X-xa]&=255;
    const u16* clut=&vram[c->clut_y&511][0]; int clut_x=c->clut_x, tpx=c->tpx;
    u16 lr[32], lg[32], lb[32];
    if(!raw) for(int i=0;i<32;i++){ int vr=i*c->r/128, vg=i*c->g/128, vb=i*c->b/128;
        lr[i]=(u16)(vr>31?31:vr); lg[i]=(u16)((vg>31?31:vg)<<5); lb[i]=(u16)((vb>31?31:vb)<<10); }
    FOR_ROWS(Y,ya,ye,bd){
        u16* row=t->px+(size_t)Y*t->W; int j=(Y-Y0)/K; int v=c->v0+(c->flipy?-j:j);
        if(twin) v=(v & ~(c->twmy*8)) | ((c->twoy & c->twmy)*8);
        v&=255; const u16* trow=&vram[(c->tpy+v)&511][0];
        #define RLOOP(FETCH) for(int X=xa;X<=xe;X++){ int u=ucol[X-xa]; u16 tx; FETCH; if(!tx) continue; \
            u16 out= raw?tx:(u16)(lr[tx&31]|lg[(tx>>5)&31]|lb[(tx>>10)&31]|(tx&0x8000)); \
            if(semi&&(tx&0x8000)) out=blend(row[X],out,abr); row[X]=out; }
        if(mode==0)      RLOOP({ u16 w=trow[(tpx+u/4)&1023]; tx=clut[(clut_x+((w>>((u&3)*4))&15))&1023]; })
        else if(mode==1) RLOOP({ u16 w=trow[(tpx+u/2)&1023]; tx=clut[(clut_x+((w>>((u&1)*8))&255))&1023]; })
        else             RLOOP({ tx=trow[(tpx+u)&1023]; })
        #undef RLOOP
    }
}

static void run_line(hd_target* t, const hd_cmd* c, const band* bd){
    hv a=c->v[0], b=c->v[1]; u32 c0=c->c0, c1=c->c1;
    float dx=b.x-a.x, dy=b.y-a.y; int steps=(int)(fmaxf(fabsf(dx),fabsf(dy)))+1;
    for(int s=0;s<=steps;s++){
        float f=steps?s/(float)steps:0; float fx=a.x+dx*f, fy=a.y+dy*f;
        int r=(int)((c0&255)*(1-f)+(c1&255)*f), g=(int)(((c0>>8)&255)*(1-f)+((c1>>8)&255)*f), bl=(int)(((c0>>16)&255)*(1-f)+((c1>>16)&255)*f);
        u16 out=(u16)((r>>3)|((g>>3)<<5)|((bl>>3)<<10));
        for(int oy=0;oy<t->k;oy++){
            int Y=(int)fy+oy-t->k/2;
            if(Y<c->cy0||Y>c->cy1) continue;
            if(bd->n>1 && ((Y>>3)%bd->n)!=bd->id) continue;
            for(int ox=0;ox<t->k;ox++){
                int X=(int)fx+ox-t->k/2;
                if(X<c->cx0||X>c->cx1) continue;
                u16* p=&t->px[(size_t)Y*t->W+X]; *p= c->semi?blend(*p,out,c->abr):out;
            }
        }
    }
}

static void run_cmds(const band* bd){
    for(int i=0;i<qn;i++){ const hd_cmd* c=&q[i]; hd_target* t=&tg[c->tgt];
        if(c->kind==C_POLY){ tri(t,c,c->v[0],c->v[1],c->v[2],bd); if(c->quad) tri(t,c,c->v[1],c->v[2],c->v[3],bd); }
        else if(c->kind==C_RECT) run_rect(t,c,bd);
        else run_line(t,c,bd);
    }
}

/* ---- thread pool: run job(id) on n participants (the caller is id 0) ---- */
static int pool_n=1;
static void (*pool_job)(int id, int n);
#ifdef _WIN32
static SRWLOCK pl=SRWLOCK_INIT; static CONDITION_VARIABLE pcv_go=CONDITION_VARIABLE_INIT, pcv_done=CONDITION_VARIABLE_INIT;
#define PL_LOCK() AcquireSRWLockExclusive(&pl)
#define PL_UNLOCK() ReleaseSRWLockExclusive(&pl)
#define PL_WAIT(cv) SleepConditionVariableSRW(&cv,&pl,INFINITE,0)
#define PL_WAKEALL(cv) WakeAllConditionVariable(&cv)
#define PL_WAKE(cv) WakeConditionVariable(&cv)
#else
static pthread_mutex_t pl=PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t pcv_go=PTHREAD_COND_INITIALIZER, pcv_done=PTHREAD_COND_INITIALIZER;
#define PL_LOCK() pthread_mutex_lock(&pl)
#define PL_UNLOCK() pthread_mutex_unlock(&pl)
#define PL_WAIT(cv) pthread_cond_wait(&cv,&pl)
#define PL_WAKEALL(cv) pthread_cond_broadcast(&cv)
#define PL_WAKE(cv) pthread_cond_signal(&cv)
#endif
static volatile long pool_gen; static int pool_pending;
#ifdef _WIN32
static DWORD WINAPI pool_worker(LPVOID arg)
#else
static void* pool_worker(void* arg)
#endif
{
    int id=(int)(size_t)arg; long seen=0;
    for(;;){
        /* short spin first: flushes come in bursts within a frame */
        for(int s=0;s<4000 && pool_gen==seen;s++){
#if defined(__x86_64__)||defined(__i386__)
            __builtin_ia32_pause();
#endif
        }
        PL_LOCK(); while(pool_gen==seen) PL_WAIT(pcv_go); seen=pool_gen; PL_UNLOCK();
        pool_job(id,pool_n);
        PL_LOCK(); if(--pool_pending==0) PL_WAKE(pcv_done); PL_UNLOCK();
    }
    return 0;
}
static void pool_init(void){
    int n=0; const char* e=getenv("AC3_THREADS"); if(e&&*e) n=atoi(e);
    if(n<=0){
#ifdef _WIN32
        SYSTEM_INFO si; GetSystemInfo(&si); n=(int)si.dwNumberOfProcessors;
#else
        n=(int)sysconf(_SC_NPROCESSORS_ONLN);
#endif
        if(n>8) n=8;
    }
    if(n<1) n=1; if(n>16) n=16;
    pool_n=n;
    for(int i=1;i<n;i++){
#ifdef _WIN32
        HANDLE h=CreateThread(NULL,0,pool_worker,(LPVOID)(size_t)i,0,NULL); if(!h){ pool_n=i; break; } CloseHandle(h);
#else
        pthread_t th; if(pthread_create(&th,NULL,pool_worker,(void*)(size_t)i)){ pool_n=i; break; } pthread_detach(th);
#endif
    }
}
static void pool_run(void (*job)(int,int)){
    if(pool_n<=1){ job(0,1); return; }
    PL_LOCK(); pool_job=job; pool_pending=pool_n-1; pool_gen++; PL_WAKEALL(pcv_go); PL_UNLOCK();
    job(0,pool_n);
    PL_LOCK(); while(pool_pending) PL_WAIT(pcv_done); PL_UNLOCK();
}

double hd_draw_ms;   /* time spent rasterizing / mirroring / converting (F3 readout) */
static double now_ms(void){
#ifdef _WIN32
    static LARGE_INTEGER f; LARGE_INTEGER c; if(!f.QuadPart) QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c); return (double)c.QuadPart*1000.0/f.QuadPart;
#else
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC,&ts); return ts.tv_sec*1000.0+ts.tv_nsec/1e6;
#endif
}
static void job_cmds(int id,int n){ band bd={id,n}; run_cmds(&bd); }
static void hd_flush(void){
    if(!qn) return;
    hd_flushes++; double t0=now_ms();
    if(pool_n>1 && qn>0) pool_run(job_cmds); else { band bd={0,1}; run_cmds(&bd); }
    qn=0; hd_draw_ms+=now_ms()-t0;
}
void gpu_hd_sync(void){ if(hd_enabled) hd_flush(); }
int hd_threads(void){ return hd_enabled?pool_n:0; }

static hd_cmd* new_cmd(hd_target* t, int kind){
    if(qn==qcap){ qcap=qcap?qcap*2:1024; q=realloc(q,(size_t)qcap*sizeof *q); }
    hd_cmd* c=&q[qn++]; memset(c,0,sizeof *c);
    c->kind=(u8)kind; c->tgt=(u8)(t-tg);
    return c;
}

/* clip rectangle in target pixels for the current drawing area */
static void set_clip(hd_target* t, hd_cmd* c){
    int full = dx1<=t->ox && dx2>=t->ox+t->aw-1;   /* drawing area spans the whole buffer: the wide sides are drawable */
    int cx0 = full ? 0 : (int)((dx1-t->ox + t->ext)*t->k);
    int cx1 = full ? t->W-1 : (int)((dx2-t->ox+1 + t->ext)*t->k)-1;
    int cy0 = (dy1-t->oy)*t->k, cy1=(dy2-t->oy+1)*t->k-1;
    if(cx0<0)cx0=0; if(cy0<0)cy0=0; if(cx1>t->W-1)cx1=t->W-1; if(cy1>t->H-1)cy1=t->H-1;
    c->cx0=(s16)cx0; c->cy0=(s16)cy0; c->cx1=(s16)cx1; c->cy1=(s16)cy1;
    c->twmx=(u8)tw_mask_x; c->twmy=(u8)tw_mask_y; c->twox=(u8)tw_off_x; c->twoy=(u8)tw_off_y;
}

/* does a VRAM rectangle overlap any display buffer? (texture read from a buffer that is being drawn) */
static int overlaps_target(int x,int y,int w,int h){
    for(int i=0;i<4;i++){ const hd_target* t=&tg[i]; if(!t->used) continue;
        if(x<t->ox+t->aw && x+w>t->ox && y<t->oy+t->ah && y+h>t->oy) return 1; }
    return 0;
}
static int tex_overlaps(int tpx,int tpy,int mode,int clut_x,int clut_y){
    int tw = mode==0?64:mode==1?128:256;
    if(overlaps_target(tpx,tpy,tw,256)) return 1;
    if(mode<2 && overlaps_target(clut_x,clut_y,mode==0?16:256,1)) return 1;
    return 0;
}

static int sx11(u32 v){ return (int)((s32)(v<<21)>>21); }

static pgxp_hash_t* hash_hit(u32 xy){ pgxp_hash_t* e=&pgxp_hash[(xy*0x9E3779B1u)>>16]; return (e->val==xy && pgxp_epoch-e->epoch<=2)?e:0; }
static int vtx_addr_tagged(u32 xy,u32 src){ if(!src) return 0; pgxp_t* p=&pgxp_mem[(src&0x1ffffc)>>2]; return p->tag && p->val==xy; }

/* native packet vertex -> target pixel coordinates; 3D (GTE) vertices are un-squeezed around the centre */
static float poly_cx = -1e9f;   /* projection centre (GTE OFX, packet space) of the polygon being prepared, if known */
static void map_vtx(hd_target* t, u32 xy, u32 src, int force3d, hv* o){
    float x=(float)sx11(xy), y=(float)sx11(xy>>16);
    int tagged=0;
    float z=0;
    if(src){ pgxp_t* p=&pgxp_mem[(src&0x1ffffc)>>2]; if(p->tag && p->val==xy){ x=p->x; y=p->y; z=p->z; tagged=1; } }
    if(!tagged && force3d==2){ pgxp_hash_t* e=hash_hit(xy); if(e && (poly_cx<-1e8f || fabsf(e->cx-poly_cx)<0.5f)){ x=e->x; y=e->y; z=e->z; tagged=1; } }
    o->w = (tagged && z>=1.0f) ? 1.0f/z : 0.0f;
    if(tagged) hd_vtx_tagged++; else hd_vtx_untagged++;
    float lx=x+offx-t->ox, ly=y+offy-t->oy;
    if(tagged||force3d){
        /* centre of the squeeze: the GTE projection centre the polygon's known vertices were made with (menus draw
           3D models in panels off the screen centre); the screen centre when none is known */
        float cxl = poly_cx > -1e8f ? poly_cx + offx - t->ox : t->aw*0.5f;
        if(!tagged && gte_ws_scale!=0x10000) lx = cxl + (lx-cxl)*(65536.0f/gte_ws_scale);
    }
    o->x=(lx+t->ext)*t->k; o->y=ly*t->k;
}

/* untagged 3D-looking vertex in a primitive that also has GTE vertices: treat it as squeezed too */
static int prep_poly(hd_target* t, const u32* w){
    u32 op=w[0]>>24;
    int quad=(op&8)!=0, tex=(op&4)!=0, gour=(op&0x10)!=0, semi=(op&2)!=0, raw=(op&1)!=0, nv=quad?4:3;
    int k=0, anytag=0; u32 col[4];
    col[0]=w[k++]&0xffffff;
    int xyk[4], uvk[4];
    for(int i=0;i<nv;i++){
        if(i>0){ col[i]= gour ? (w[k++]&0xffffff) : col[0]; }
        xyk[i]=k++; if(tex) uvk[i]=k++;
    }
    /* projection centre of the polygon: vertices tagged by address are certain; hash hits are matched by screen value
       only and can belong to another object drawn with a different centre (a model in a menu panel and the
       background behind it), so the centre is the one most of the polygon's vertices agree on, and hash hits with a
       different centre are not used */
    float cxs[4]; int cxw[4], ncx=0;
    for(int i=0;i<nv;i++){ u32 xy=w[xyk[i]], src=gp0_src[xyk[i]]; float cx; int wt;
        if(vtx_addr_tagged(xy,src)){ cx=pgxp_mem[(src&0x1ffffc)>>2].cx; wt=3; }
        else { pgxp_hash_t* e=hash_hit(xy); if(!e) continue; cx=e->cx; wt=1; }
        int k; for(k=0;k<ncx;k++) if(fabsf(cxs[k]-cx)<0.5f){ cxw[k]+=wt; break; }
        if(k==ncx){ cxs[ncx]=cx; cxw[ncx]=wt; ncx++; } }
    poly_cx=-1e9f; { int best=0; for(int k=0;k<ncx;k++) if(cxw[k]>best){ best=cxw[k]; poly_cx=cxs[k]; } }
    int hits=0; for(int i=0;i<nv;i++){ anytag|=vtx_addr_tagged(w[xyk[i]],gp0_src[xyk[i]]); pgxp_hash_t* e=hash_hit(w[xyk[i]]); if(e && fabsf(e->cx-poly_cx)<0.5f) hits++; }
    /* texture (page+CLUT) recently used by 3D polygons */
    extern u64 hw_frames; static u64 key3d[4096];
    u32 tkey = tex ? (((w[uvk[1]]>>16)&0x1ff)*0x9E37u ^ (w[uvk[0]]>>16))&4095 : 4095;
    static int strict=-1; if(strict<0) strict=getenv("AC3_HD_STRICT3D")!=0;   /* old rule, for comparisons */
    if(!anytag && strict){ if(hits==nv) anytag=2; }
    else if(!anytag){
        if(hits==nv) anytag=2;
        /* polygons the game clipped or subdivided on the CPU keep most of their GTE vertices: one unknown vertex,
           or two when the texture is one the 3D scene is using */
        else if(hits>=2 && hits>=nv-1) anytag=2;
        else if(hits>=2 && tex && key3d[tkey]+2>=hw_frames && key3d[tkey]) anytag=2;
    }
    if(anytag && tex) key3d[tkey]=hw_frames;
    if(anytag){ u32 site=0; for(int i=0;i<nv;i++){ if(vtx_addr_tagged(w[xyk[i]],gp0_src[xyk[i]])){ site=pgxp_mem[(gp0_src[xyk[i]]&0x1ffffc)>>2].tag&~1u; break; } pgxp_hash_t* e=hash_hit(w[xyk[i]]); if(e){ site=e->site; break; } }
        for(int i=0;i<64;i++){ if(site_pc[i]==site||!site_pc[i]){ site_pc[i]=site; site_n[i]++; site_op[i]=op; if(tex) site_tp[i]=w[uvk[1]]>>16; break; } } }
    hd_cmd* c=new_cmd(t,C_POLY); set_clip(t,c);
    hv* v=c->v; int clut_x=0,clut_y=0,tpx=tp_x,tpy=tp_y,mode=tp_mode,abr=tp_abr;
    for(int i=0;i<nv;i++){
        map_vtx(t,w[xyk[i]],gp0_src[xyk[i]],anytag,&v[i]);
        v[i].r=(float)(col[i]&255); v[i].g=(float)((col[i]>>8)&255); v[i].b=(float)((col[i]>>16)&255);
        if(tex){ u32 uv=w[uvk[i]]; v[i].u=(float)(uv&255)+0.5f; v[i].v=(float)((uv>>8)&255)+0.5f;
            if(i==0){ clut_x=((uv>>16)&63)*16; clut_y=(uv>>22)&511; }
            if(i==1){ u32 tp=uv>>16; tpx=(tp&15)*64; tpy=((tp>>4)&1)*256; abr=(tp>>5)&3; mode=(tp>>7)&3; } }
        else v[i].u=v[i].v=0;
    }
    /* 2D backdrops (sky/ground gradients, screen tints): untextured polygons touching the screen edges are
       extended into the wide sides; full-width ones of any kind are stretched */
    if(!anytag){
        float mn=1e9f,mx=-1e9f; for(int i=0;i<nv;i++){ float lx=(float)(sx11(w[xyk[i]])+offx-t->ox); if(lx<mn)mn=lx; if(lx>mx)mx=lx; }
        int full = mn<=0 && mx>=t->aw;
        if(full || !tex) for(int i=0;i<nv;i++){ float lx=(float)(sx11(w[xyk[i]])+offx-t->ox);
            if(lx<=0) v[i].x=lx*t->k;                       /* logical x - ext, i.e. the wide left edge */
            else if(lx>=t->aw-1) v[i].x=(lx+1+2*t->ext)*t->k; }
    }
    c->tex=(u8)tex; c->gour=(u8)gour; c->raw=(u8)raw; c->semi=(u8)semi; c->quad=(u8)quad;
    if(hd_persp && tex && anytag){ int ok=1; float wmin=1e30f, wmax=0; for(int i=0;i<nv;i++){ if(v[i].w<=0) ok=0; if(v[i].w<wmin) wmin=v[i].w; if(v[i].w>wmax) wmax=v[i].w; }
        /* only where depth actually varies across the polygon (saves the divide on flat-on polygons) */
        if(ok && wmax > wmin*1.02f) c->persp=1; }
    if(hd_show2d){   /* debug view: polygons drawn as 2D get a red tint, 3D ones blue */
        c->raw=0; c->gour=0;
        for(int i=0;i<nv;i++){ if(!anytag){ v[i].r=255; v[i].g=v[i].b=tex?70:40; } else { v[i].r=tex?100:40; v[i].g=tex?110:40; v[i].b=tex?170:255; } } }
    c->clut_x=(s16)clut_x; c->clut_y=(s16)clut_y; c->tpx=(s16)tpx; c->tpy=(s16)tpy; c->mode=(u8)mode; c->abr=(u8)abr;
    return tex && tex_overlaps(tpx,tpy,mode,clut_x,clut_y);
}

static int prep_rect(hd_target* t, const u32* w){
    u32 op=w[0]>>24;
    int tex=(op&4)!=0, semi=(op&2)!=0, raw=(op&1)!=0, sz=(op>>3)&3, k=1;
    u32 col=w[0]; int r=col&255,g=(col>>8)&255,b=(col>>16)&255;
    u32 xy=w[k++]; int x0=sx11(xy)+offx-t->ox, y0=sx11(xy>>16)+offy-t->oy; int u0=0,v0=0,clut_x=0,clut_y=0;
    if(tex){ u32 uv=w[k++]; u0=uv&255; v0=(uv>>8)&255; clut_x=((uv>>16)&63)*16; clut_y=(uv>>22)&511; }
    int rw,rh; if(sz==0){ u32 wh=w[k++]; rw=wh&0x3ff; rh=(wh>>16)&0x1ff; } else if(sz==1){ rw=rh=1; } else if(sz==2){ rw=rh=8; } else { rw=rh=16; }
    hd_cmd* c=new_cmd(t,C_RECT); set_clip(t,c);
    c->X0=(int)((x0+t->ext)*t->k); c->X1=(int)((x0+rw+t->ext)*t->k); c->Y0=y0*t->k; c->Y1=(y0+rh)*t->k;
    if(!tex && x0<=0 && x0+rw>=t->aw){ c->X0=0; c->X1=t->W; }           /* full-width plain fills cover the wide sides */
    c->xb=(x0+t->ext)*t->k;
    c->tex=(u8)tex; c->semi=(u8)semi; c->raw=(u8)raw; c->r=r; c->g=g; c->b=b; c->u0=u0; c->v0=v0;
    c->clut_x=(s16)clut_x; c->clut_y=(s16)clut_y; c->tpx=(s16)tp_x; c->tpy=(s16)tp_y; c->mode=(u8)tp_mode; c->abr=(u8)tp_abr;
    c->flipx=(u8)rect_flip_x; c->flipy=(u8)rect_flip_y;
    return tex && tex_overlaps(tp_x,tp_y,tp_mode,clut_x,clut_y);
}

static void prep_line(hd_target* t, const u32* w){
    u32 op=w[0]>>24; int gour=(op&0x10)!=0, semi=(op&2)!=0;
    u32 c0=w[0]&0xffffff, c1=c0; u32 p0=w[1], p1;
    if(gour){ c1=w[2]&0xffffff; p1=w[3]; } else p1=w[2];
    hd_cmd* c=new_cmd(t,C_LINE); set_clip(t,c);
    poly_cx=-1e9f; map_vtx(t,p0,0,0,&c->v[0]); map_vtx(t,p1,0,0,&c->v[1]);
    c->c0=c0; c->c1=c1; c->semi=(u8)semi; c->abr=(u8)tp_abr;
}

/* ---- hooks from hw.c ---- */
static hd_target* bound_target(void){
    for(int i=0;i<4;i++) if(tg[i].used && dx1>=tg[i].ox && dx1<tg[i].ox+tg[i].aw && dy1>=tg[i].oy && dy1<tg[i].oy+tg[i].ah) return &tg[i];
    return 0;
}
/* called before the native rasterizer handles a GP0 drawing / copy command: anything that will write VRAM
   outside the display buffers must wait for the queued commands that might read it */
void gpu_hd_pre(const u32* w){
    if(!hd_enabled || !qn) return;
    u32 op=w[0]>>24;
    if(op==0x80){ hd_flush(); return; }
    if(op>=0xe1) return;
    int kind=op>>5; if(kind<1||kind>3) return;
    for(int i=0;i<4;i++){ const hd_target* t=&tg[i];
        if(t->used && dx1>=t->ox && dy1>=t->oy && dx2<t->ox+t->aw && dy2<t->oy+t->ah) return; }   /* draws stay inside a display buffer */
    hd_flush();
}
void gpu_hd_gp0(const u32* w, int n){
    if(!hd_enabled) return;
    u32 op=w[0]>>24;
    if(op>=0xe1 && op<=0xe6){
        u32 v=w[0];
        switch(op){
        case 0xe1: tp_x=(v&15)*64; tp_y=((v>>4)&1)*256; tp_abr=(v>>5)&3; tp_mode=(v>>7)&3; tex_disable=(v>>11)&1; rect_flip_x=(v>>12)&1; rect_flip_y=(v>>13)&1; break;
        case 0xe2: tw_mask_x=v&31; tw_mask_y=(v>>5)&31; tw_off_x=(v>>10)&31; tw_off_y=(v>>15)&31; break;
        case 0xe3: dx1=v&1023; dy1=(v>>10)&511; break;
        case 0xe4: dx2=v&1023; dy2=(v>>10)&511; break;
        case 0xe5: offx=sx11(v); offy=sx11(v>>11); break;
        }
        return;
    }
    int kind=op>>5; if(kind<1||kind>3) return;
    /* bind to the display buffer that contains the drawing-area origin */
    hd_target* t=bound_target();
    if(!t) return;
    hd_prims++;
    { static long df=-2; extern u64 hw_frames; if(df==-2){ const char* e=getenv("AC3_HD_DUMP"); df=e?atol(e):-1; if(df>=0) fprintf(stderr,"[hd] dump frame %ld (now %llu)\n",df,(unsigned long long)hw_frames); }
      if(df>=0 && (long)hw_frames>=df && (long)hw_frames<df+4){ fprintf(stderr,"[hdprim] f%llu op",(unsigned long long)hw_frames); fprintf(stderr," %02x n %d",op,n); for(int i=0;i<n;i++) fprintf(stderr," %08x@%x",w[i],gp0_src[i]); fprintf(stderr,"\n"); } }
    int now=0;
    if(kind==1) now=prep_poly(t,w); else if(kind==3) now=prep_rect(t,w); else prep_line(t,w);
    if(now){ hd_immediate++; hd_flush(); }   /* samples a display buffer: draw it against the current VRAM */
}

/* a native rectangle of VRAM changed outside the primitive path (upload / copy / fill); the queue was
   flushed before the change (gpu_hd_sync / gpu_hd_pre) */
static struct { int x,y,w,h,is_fill; } vc;
static void job_mirror(int id,int n){
    band bd={id,n};
    for(int i=0;i<4;i++){ hd_target* t=&tg[i]; if(!t->used) continue;
        int x=vc.x,y=vc.y,w=vc.w,h=vc.h;
        int ix0=x>t->ox?x:t->ox, iy0=y>t->oy?y:t->oy, ix1=(x+w<t->ox+t->aw?x+w:t->ox+t->aw), iy1=(y+h<t->oy+t->ah?y+h:t->oy+t->ah);
        if(ix0>=ix1||iy0>=iy1) continue;
        int fullw = ix0==t->ox && ix1==t->ox+t->aw;
        int X0=(int)((ix0-t->ox+t->ext)*t->k), X1=(int)((ix1-t->ox+t->ext)*t->k);
        int yb=(iy0-t->oy)*t->k, ye=(iy1-t->oy)*t->k-1;
        static int colss[16][8192]; int* cols=colss[id]; int colsok=0;   /* native column per target column */
        FOR_ROWS(Y,yb,ye,&bd){
            u16* row=t->px+(size_t)Y*t->W; int ny=t->oy+Y/t->k;
            if(fullw && vc.is_fill){ u16 c=vram[ny][ix0]; for(int X=0;X<t->W;X++) row[X]=c; continue; }
            if(fullw){ for(int X=0;X<X0;X++) row[X]=0; for(int X=X1;X<t->W;X++) row[X]=0; }   /* pillarbox the wide sides of a full-width picture */
            const u16* src=vram[ny];
            if(!colsok){ for(int X=X0;X<X1&&X-X0<8192;X++) cols[X-X0]=(t->ox+(int)(X/(float)t->k - t->ext))&1023; colsok=1; }
            for(int X=X0;X<X1&&X-X0<8192;X++) row[X]=src[cols[X-X0]];
        }
    }
}
void gpu_hd_vram_changed(int x,int y,int w,int h,int is_fill){
    if(!hd_enabled) return;
    hd_flush();
    int any=0;
    for(int i=0;i<4;i++){ const hd_target* t=&tg[i]; if(t->used && x<t->ox+t->aw && x+w>t->ox && y<t->oy+t->ah && y+h>t->oy) any=1; }
    if(!any) return;
    vc.x=x; vc.y=y; vc.w=w; vc.h=h; vc.is_fill=is_fill;
    double t0=now_ms(); pool_run(job_mirror); hd_draw_ms+=now_ms()-t0;
}

/* ---- presentation: 0x00RRGGBB image of what the TV would show, at target resolution ---- */
static u32 lut15[32768];
static struct { hd_target* t; u32 dx,dy; int dw,d24,ow,oh,k; u32* buf; } pr;
static void job_present(int id,int n){
    band bd={id,n}; hd_target* t=pr.t; int ow=pr.ow, oh=pr.oh;
    if(t){
        FOR_ROWS(y,0,oh-1,&bd){ u32* o=pr.buf+(size_t)y*ow;
            if(y>=t->H){ memset(o,0,(size_t)ow*4); continue; }
            const u16* s=t->px+(size_t)y*t->W; int m=ow<t->W?ow:t->W;
            for(int x=0;x<m;x++) o[x]=lut15[s[x]&0x7fff];
            for(int x=m;x<ow;x++) o[x]=0; }
    } else {   /* native picture (FMV, unbound buffers): nearest upscale, centred, pillarboxed */
        float ext=(ow/(float)pr.k - pr.dw)*0.5f;
        FOR_ROWS(y,0,oh-1,&bd){ u32* o=pr.buf+(size_t)y*ow; int ly=y/pr.k;
            for(int x=0;x<ow;x++){
                int lx=(int)floorf(x/(float)pr.k - ext);
                if(lx<0||lx>=pr.dw){ o[x]=0; continue; }
                if(pr.d24){ const u8* row=(const u8*)&vram[(pr.dy+ly)&511][0]; u32 off=pr.dx*2+lx*3; o[x]=((u32)row[off%2048]<<16)|((u32)row[(off+1)%2048]<<8)|row[(off+2)%2048]; }
                else { u16 v=vram[(pr.dy+ly)&511][(pr.dx+lx)&1023]; o[x]=((u32)((v&31)<<3)<<16)|((u32)(((v>>5)&31)<<3)<<8)|(u32)(((v>>10)&31)<<3); }
            }
        }
    }
}
/* writes into dst (cap pixels); dst=NULL with cap=(size_t)-1 means an internal buffer. Returns 1, -1 when dst
   is missing or too small (W/H still set), 0 when the HD renderer is off */
int gpu_hd_present32_to(u32 disp_x,u32 disp_y,int disp_w,int disp_h,int disp_24,u32* dst,size_t cap_px,u32** px,int* W,int* H){
    if(!hd_enabled) return 0;
    hd_flush();
    hd_target* t = disp_24 ? 0 : target_at((int)disp_x,(int)disp_y);
    if(t && t->ah!=disp_h) t=0;   /* video mode just changed; the buffer's target is rebuilt at the next flip */
    int pk = t ? t->k : kscale(disp_h);
    int oh=disp_h*pk, ow=(int)(oh*hd_aspect+0.5f)&~1;
    *W=ow; *H=oh;
    u32* buf=dst;
    if(!dst && cap_px==(size_t)-1){ static u32* ibuf; static size_t icap; if((size_t)ow*oh>icap){ icap=(size_t)ow*oh; ibuf=realloc(ibuf,icap*4); } buf=ibuf; }
    else if(!dst || (size_t)ow*oh>cap_px) return -1;   /* caller (re)allocates and calls again */
    pr.t=t; pr.k=pk; pr.dx=disp_x; pr.dy=disp_y; pr.dw=disp_w; pr.d24=disp_24; pr.ow=ow; pr.oh=oh; pr.buf=buf;
    double t0=now_ms(); pool_run(job_present); hd_draw_ms+=now_ms()-t0;
    { extern int subs_px_bytes; void subs_overlay(u8*,int,int,int,float); int sk=oh/240; if(sk<1) sk=1;
      subs_px_bytes=4; subs_overlay((u8*)buf,ow,oh,sk,(ow/(float)sk - 320)*0.5f); subs_px_bytes=3; }
    *px=buf; return 1;
}
int gpu_hd_present32(u32 disp_x,u32 disp_y,int disp_w,int disp_h,int disp_24,u32** px,int* W,int* H){
    return gpu_hd_present32_to(disp_x,disp_y,disp_w,disp_h,disp_24,0,(size_t)-1,px,W,H);   /* internal buffer */
}
/* RGB888 copy (screenshots / tools) */
int gpu_hd_present(u32 disp_x,u32 disp_y,int disp_w,int disp_h,int disp_24,u8** rgb,int* W,int* H){
    u32* p; int w,h; if(!gpu_hd_present32(disp_x,disp_y,disp_w,disp_h,disp_24,&p,&w,&h)) return 0;
    static u8* buf; static size_t cap; if((size_t)w*h*3>cap){ cap=(size_t)w*h*3; buf=realloc(buf,cap); }
    for(size_t i=0;i<(size_t)w*h;i++){ buf[i*3]=(u8)(p[i]>>16); buf[i*3+1]=(u8)(p[i]>>8); buf[i*3+2]=(u8)p[i]; }
    *rgb=buf; *W=w; *H=h; return 1;
}
/* display start / mode changed: make sure a target exists for the shown buffer (double buffers get one each) */
void gpu_hd_display(u32 x,u32 y,int w,int h,int d24){
    if(!hd_enabled || d24 || w<256 || h<200) return;
    if(target_at((int)x,(int)y)) { hd_target* t=target_at((int)x,(int)y); if(t->aw==w && t->ah==h) return; hd_flush(); t->used=0; }
    hd_flush();
    target_for((int)x,(int)y,w,h);
}
void gpu_hd_init(void){
    const char* e=getenv("AC3_HD"); if(!e||!*e) return;            /* AC3_HD=K[,aspect]  e.g. "3,16:9" */
    hd_enabled=1; HD_K=atoi(e); if(HD_K<1)HD_K=1; if(HD_K>9)HD_K=9;
    const char* a=strchr(e,','); if(a){ int n=0,d=0; if(sscanf(a+1,"%d:%d",&n,&d)==2 && d) hd_aspect=(float)n/d; }
    if(hd_aspect>4.0f/3.0f+0.01f) gte_ws_scale=(s32)(65536.0f*(4.0f/3.0f)/hd_aspect+0.5f);
    for(int v=0;v<32768;v++){ int r=v&31,g=(v>>5)&31,b=(v>>10)&31; lut15[v]=((u32)(r<<3|r>>2)<<16)|((u32)(g<<3|g>>2)<<8)|(u32)(b<<3|b>>2); }
    pool_init();
    if(getenv("AC3_HD_SHOW2D")) hd_show2d=1;
    { const char* pe=getenv("AC3_HD_PERSP"); if(pe && *pe=='0') hd_persp=0; }
    fprintf(stderr,"[hd] scale x%d, aspect %.3f, gte x-scale %.4f, %d render threads\n",HD_K,hd_aspect,gte_ws_scale/65536.0,pool_n);
}
