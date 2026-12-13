/* Reference software rasterizer for GP0 primitives (boot testing / screenshots).
   The PC renderer (hi-res, widescreen) replaces this; it stays as the accuracy reference. */
#include "psx_rt.h"
#include <string.h>
extern u16 vram[512][1024];
static int dx1, dy1, dx2=1023, dy2=511, offx, offy;     /* drawing area + offset (E3/E4/E5) */
static int tp_x, tp_y, tp_mode, tp_abr, dither, tex_disable; /* E1 */
static int tw_mask_x, tw_mask_y, tw_off_x, tw_off_y;     /* E2 */
static int rect_flip_x, rect_flip_y;
typedef struct { int x, y, r, g, b, u, v; } vtx;

static inline u16 texel(int u, int v, int clut_x, int clut_y, int tpx, int tpy, int mode){
    u = (u & ~(tw_mask_x*8)) | ((tw_off_x & tw_mask_x)*8); v = (v & ~(tw_mask_y*8)) | ((tw_off_y & tw_mask_y)*8);
    u &= 255; v &= 255;
    if(mode==0){ u16 w=vram[(tpy+v)&511][(tpx+u/4)&1023]; int idx=(w>>((u&3)*4))&15; return vram[clut_y&511][(clut_x+idx)&1023]; }
    if(mode==1){ u16 w=vram[(tpy+v)&511][(tpx+u/2)&1023]; int idx=(w>>((u&1)*8))&255; return vram[clut_y&511][(clut_x+idx)&1023]; }
    return vram[(tpy+v)&511][(tpx+u)&1023];
}
static inline void plot(int x, int y, u16 c, int semi, int abr){
    if(x<dx1||x>dx2||y<dy1||y>dy2) return;
    if(semi){
        u16 b=vram[y][x]; int br=b&31, bg=(b>>5)&31, bb=(b>>10)&31, fr=c&31, fg=(c>>5)&31, fb=(c>>10)&31, r,g,bl;
        switch(abr){ case 0: r=(br+fr)/2; g=(bg+fg)/2; bl=(bb+fb)/2; break;
                     case 1: r=br+fr; g=bg+fg; bl=bb+fb; break;
                     case 2: r=br-fr; g=bg-fg; bl=bb-fb; break;
                     default: r=br+fr/4; g=bg+fg/4; bl=bb+fb/4; }
        r=r<0?0:r>31?31:r; g=g<0?0:g>31?31:g; bl=bl<0?0:bl>31?31:bl; c=(u16)(r|(g<<5)|(bl<<10)|(c&0x8000));
    }
    vram[y][x]=c;
}
static inline u16 shade(u16 t, int r, int g, int b){  /* texture * vertex colour / 128 */
    int tr=(t&31)*r/128, tg=((t>>5)&31)*g/128, tb=((t>>10)&31)*b/128;
    tr=tr>31?31:tr; tg=tg>31?31:tg; tb=tb>31?31:tb; return (u16)(tr|(tg<<5)|(tb<<10)|(t&0x8000));
}
static long edge(const vtx*a,const vtx*b,int x,int y){ return (long)(b->x-a->x)*(y-a->y)-(long)(b->y-a->y)*(x-a->x); }
static void tri(vtx a, vtx b, vtx c, int textured, int gouraud, int raw, int semi, int clut_x, int clut_y, int tpx, int tpy, int mode, int abr){
    long area=edge(&a,&b,c.x,c.y); if(area==0) return;
    if(area<0){ vtx t=b; b=c; c=t; area=-area; }
    int minx=a.x, maxx=a.x, miny=a.y, maxy=a.y;
    #define MM(v) do{ if(v.x<minx)minx=v.x; if(v.x>maxx)maxx=v.x; if(v.y<miny)miny=v.y; if(v.y>maxy)maxy=v.y; }while(0)
    MM(b); MM(c);
    if(maxx-minx>1023||maxy-miny>511) return;   /* hardware rejects oversized polys */
    if(minx<dx1)minx=dx1; if(maxx>dx2)maxx=dx2; if(miny<dy1)miny=dy1; if(maxy>dy2)maxy=dy2;
    for(int y=miny;y<=maxy;y++) for(int x=minx;x<=maxx;x++){
        long w0=edge(&b,&c,x,y), w1=edge(&c,&a,x,y), w2=edge(&a,&b,x,y);
        if(w0<0||w1<0||w2<0) continue;
        if((w0==0&&!(c.y>b.y||(c.y==b.y&&c.x<b.x)))||(w1==0&&!(a.y>c.y||(a.y==c.y&&a.x<c.x)))||(w2==0&&!(b.y>a.y||(b.y==a.y&&b.x<a.x)))) continue; /* top-left rule */
        int r=a.r,g=a.g,bl=a.b;
        if(gouraud){ r=(int)((a.r*w0+b.r*w1+c.r*w2)/area); g=(int)((a.g*w0+b.g*w1+c.g*w2)/area); bl=(int)((a.b*w0+b.b*w1+c.b*w2)/area); }
        u16 px;
        if(textured){
            int u=(int)((a.u*w0+b.u*w1+c.u*w2)/area), v=(int)((a.v*w0+b.v*w1+c.v*w2)/area);
            u16 t=texel(u,v,clut_x,clut_y,tpx,tpy,mode); if(t==0) continue;
            px = raw ? t : shade(t,r,g,bl);
            plot(x,y,px, semi && (t&0x8000), abr);
        } else { px=(u16)((r>>3)|((g>>3)<<5)|((bl>>3)<<10)); plot(x,y,px,semi,abr); }
    }
}
static int sx11(u32 v){ return (int)((s32)(v<<21)>>21); }
void gpu_soft_draw(const u32* w, int n){
    u32 op=w[0]>>24;
    if(op>=0xe1 && op<=0xe6){
        u32 v=w[0];
        switch(op){
        case 0xe1: tp_x=(v&15)*64; tp_y=((v>>4)&1)*256; tp_abr=(v>>5)&3; tp_mode=(v>>7)&3; dither=(v>>9)&1; tex_disable=(v>>11)&1; rect_flip_x=(v>>12)&1; rect_flip_y=(v>>13)&1; break;
        case 0xe2: tw_mask_x=v&31; tw_mask_y=(v>>5)&31; tw_off_x=(v>>10)&31; tw_off_y=(v>>15)&31; break;
        case 0xe3: dx1=v&1023; dy1=(v>>10)&511; break;
        case 0xe4: dx2=v&1023; dy2=(v>>10)&511; break;
        case 0xe5: offx=sx11(v); offy=sx11(v>>11); break;
        }
        return;
    }
    if(op==0x80 && n>=4){   /* VRAM->VRAM copy */
        int sx=w[1]&1023, sy=(w[1]>>16)&511, tx=w[2]&1023, ty=(w[2]>>16)&511, cw=w[3]&0xffff, ch=w[3]>>16; if(!cw)cw=1024; if(!ch)ch=512;
        for(int j=0;j<ch;j++) for(int i=0;i<cw;i++) vram[(ty+j)&511][(tx+i)&1023]=vram[(sy+j)&511][(sx+i)&1023];
        return;
    }
    int kind=op>>5;
    if(kind==1){
        int quad=(op&8)!=0, tex=(op&4)!=0, gour=(op&0x10)!=0, semi=(op&2)!=0, raw=(op&1)!=0, nv=quad?4:3;
        vtx v[4]; int k=0; u32 col=w[k++]&0xffffff; int clut_x=0,clut_y=0,tpx=tp_x,tpy=tp_y,mode=tp_mode,abr=tp_abr;
        for(int i=0;i<nv;i++){
            if(i>0 && gour) col=w[k++]&0xffffff;
            u32 xy=w[k++]; v[i].x=sx11(xy)+offx; v[i].y=sx11(xy>>16)+offy; v[i].r=col&255; v[i].g=(col>>8)&255; v[i].b=(col>>16)&255;
            if(tex){ u32 uv=w[k++]; v[i].u=uv&255; v[i].v=(uv>>8)&255;
                if(i==0){ clut_x=((uv>>16)&63)*16; clut_y=(uv>>22)&511; }
                if(i==1){ u32 tp=uv>>16; tpx=(tp&15)*64; tpy=((tp>>4)&1)*256; abr=(tp>>5)&3; mode=(tp>>7)&3; } }
            else { v[i].u=v[i].v=0; }
        }
        if(!gour) for(int i=1;i<nv;i++){ v[i].r=v[0].r; v[i].g=v[0].g; v[i].b=v[0].b; }
        if(tex){ extern int tex_sampling_log, tex_dialogue_n; if(tex_sampling_log||tex_dialogue_n){ int u0=255,v0=255,u1=0,v1=0; for(int i=0;i<nv;i++){ if(v[i].u<u0)u0=v[i].u; if(v[i].u>u1)u1=v[i].u; if(v[i].v<v0)v0=v[i].v; if(v[i].v>v1)v1=v[i].v; }
            void tex_note_sample(int,int,int,int,int,int,int,int,int); tex_note_sample(clut_x,clut_y,tpx,tpy,mode,u0,v0,u1,v1); } }
        tri(v[0],v[1],v[2],tex,gour,raw,semi,clut_x,clut_y,tpx,tpy,mode,abr);
        if(quad) tri(v[1],v[2],v[3],tex,gour,raw,semi,clut_x,clut_y,tpx,tpy,mode,abr);
        return;
    }
    if(kind==3){
        int tex=(op&4)!=0, semi=(op&2)!=0, raw=(op&1)!=0, sz=(op>>3)&3; int k=1;
        u32 col=w[0]; int r=col&255,g=(col>>8)&255,b=(col>>16)&255;
        u32 xy=w[k++]; int x0=sx11(xy)+offx, y0=sx11(xy>>16)+offy; int u0=0,v0=0,clut_x=0,clut_y=0;
        if(tex){ u32 uv=w[k++]; u0=uv&255; v0=(uv>>8)&255; clut_x=((uv>>16)&63)*16; clut_y=(uv>>22)&511; }
        int rw,rh; if(sz==0){ u32 wh=w[k++]; rw=wh&0x3ff; rh=(wh>>16)&0x1ff; } else if(sz==1){ rw=rh=1; } else if(sz==2){ rw=rh=8; } else { rw=rh=16; }
        if(tex){ extern int tex_sampling_log, tex_dialogue_n; if(tex_sampling_log||tex_dialogue_n){ void tex_note_sample(int,int,int,int,int,int,int,int,int);
            tex_note_sample(clut_x,clut_y,tp_x,tp_y,tp_mode,u0,v0,u0+rw-1,v0+rh-1); } }
        for(int j=0;j<rh;j++) for(int i=0;i<rw;i++){
            int x=x0+i, y=y0+j; if(x<dx1||x>dx2||y<dy1||y>dy2) continue;
            if(tex){ int uu=u0+(rect_flip_x?-i:i), vv=v0+(rect_flip_y?-j:j); u16 t=texel(uu,vv,clut_x,clut_y,tp_x,tp_y,tp_mode); if(!t) continue;
                plot(x,y, raw?t:shade(t,r,g,b), semi&&(t&0x8000), tp_abr); }
            else plot(x,y,(u16)((r>>3)|((g>>3)<<5)|((b>>3)<<10)),semi,tp_abr);
        }
        return;
    }
}
