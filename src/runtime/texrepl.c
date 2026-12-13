/* Texture replacement for translated text: every completed VRAM upload is hashed (FNV-1a 64 over its 16-bit
   words, row by row); a matching entry in the active language's image pack replaces the uploaded pixels in VRAM
   with the translated picture (same size and palette indices, so the original pixel style is kept).
   AC3_TEXLOG=file logs each distinct upload (for building the inventory). */
#include "psx_rt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
extern u16 vram[512][1024];
extern u64 hw_frames;

typedef struct { u64 hash; u16 w, h, flags; u16* px; } repl_t;
static repl_t* R; static int nR; static FILE* texlog; static int inited;
int tex_sampling_log; static FILE* samplog;
u64 tex_hash_rect(int x,int y,int w,int h){
    u64 v=1469598103934665603ull;
    for(int j=0;j<h;j++) for(int i=0;i<w;i++){ u16 p=vram[(y+j)&511][(x+i)&1023]; v^=(u8)p; v*=1099511628211ull; v^=(u8)(p>>8); v*=1099511628211ull; }
    return v;
}
static int cmp(const void* a,const void* b){ u64 x=((const repl_t*)a)->hash, y=((const repl_t*)b)->hash; return x<y?-1:x>y; }
/* pack file "ACT1": u32 count, then per entry: u64 hash, u16 w, u16 h, w*h u16 pixels */
static void load_pack(const char* path){
    FILE* f=fopen(path,"rb"); if(!f) return; char m[4]; u32 n;
    if(fread(m,1,4,f)!=4||(memcmp(m,"ACT1",4)&&memcmp(m,"ACT2",4))||fread(&n,4,1,f)!=1){ fclose(f); return; }
    int v2=!memcmp(m,"ACT2",4);
    R=calloc(n,sizeof *R);
    for(u32 i=0;i<n;i++){ repl_t* r=&R[nR]; if(fread(&r->hash,8,1,f)!=1||fread(&r->w,2,1,f)!=1||fread(&r->h,2,1,f)!=1) break;
        r->flags=0; if(v2 && fread(&r->flags,2,1,f)!=1) break;
        r->px=malloc((size_t)r->w*r->h*2); if(fread(r->px,2,(size_t)r->w*r->h,f)!=(size_t)r->w*r->h) break; nR++; }
    fclose(f); qsort(R,nR,sizeof *R,cmp);
    fprintf(stderr,"[tex] %d translated images from %s\n",nR,path);
}
static void init(void){
    inited=1;
    const char* lg=getenv("AC3_LANG"); const char* d=getenv("AC3_DATA"); if(!d||!*d) d="..";
    if(!lg||strcmp(lg,"jp")){ char p[512];
        /* custom pack "name.tsv" (subtitles) may come with "name_text.act" (text images, built by tools/textpack.py);
           lines a custom pack leaves out fall back to English */
        const char* pk=getenv("AC3_PACK");
        if(lg && !strcmp(lg,"custom") && pk && *pk){ snprintf(p,sizeof p,"%s",pk); char* dot=strrchr(p,'.'); if(dot) *dot=0;
            strncat(p,"_text.act",sizeof p-strlen(p)-1); load_pack(p); }
        if(!nR){ snprintf(p,sizeof p,"%s/lang/text_en.act",d); load_pack(p); } }
    const char* l=getenv("AC3_TEXLOG"); if(l&&*l) texlog=fopen(l,"w");
    const char* sl=getenv("AC3_SAMPLOG"); if(sl&&*sl){ samplog=fopen(sl,"w"); tex_sampling_log=1; }
}
u64 tex_replaced;
/* translated dialogue on screen: VRAM rects of replaced dialogue textures; drawing from one marks the frame */
int tex_dialogue_n; u64 tex_dialogue_frame; static struct { int x,y,w,h; } dlg[16];
static void dlg_drop_overlaps(int x,int y,int w,int h){
    for(int i=0;i<tex_dialogue_n;i++) if(x<dlg[i].x+dlg[i].w && dlg[i].x<x+w && y<dlg[i].y+dlg[i].h && dlg[i].y<y+h){ dlg[i]=dlg[--tex_dialogue_n]; i--; } }
static void dlg_add(int x,int y,int w,int h){ dlg_drop_overlaps(x,y,w,h); if(tex_dialogue_n<16){ dlg[tex_dialogue_n].x=x; dlg[tex_dialogue_n].y=y; dlg[tex_dialogue_n].w=w; dlg[tex_dialogue_n].h=h; tex_dialogue_n++; } }
/* sampling log: which rectangles (and palettes) the game actually draws from each uploaded texture */
typedef struct { int x,y,w,h; u64 hash; } live_t; static live_t live[4096]; static int nlive;
static void live_add(int x,int y,int w,int h,u64 hv){
    for(int i=0;i<nlive;i++){ live_t* l=&live[i];   /* drop records the new upload overwrites */
        if(x<l->x+l->w && l->x<x+w && y<l->y+l->h && l->y<y+h){ live[i]=live[--nlive]; i--; } }
    if(nlive==4096){ memmove(live,live+1024,sizeof(live_t)*3072); nlive=3072; }
    live[nlive++]=(live_t){x,y,w,h,hv};
}
void tex_note_sample(int cx,int cy,int tpx,int tpy,int mode,int u0,int v0,int u1,int v1){
    int ppw = mode==0?4:mode==1?2:1;
    { int vx=tpx+u0/ppw, vy=tpy+v0;
      for(int i=0;i<tex_dialogue_n;i++) if(vx>=dlg[i].x && vx<dlg[i].x+dlg[i].w && vy>=dlg[i].y && vy<dlg[i].y+dlg[i].h){ tex_dialogue_frame=hw_frames; break; } }
    if(!samplog) return;
    int vx=tpx+u0/ppw, vy=tpy+v0;
    if(getenv("AC3_SAMPDBG") && tpx>=512 && tpx<704 && tpy==256){ static int n; if(n++<40) fprintf(stderr,"[samp] f%llu tp %d,%d mode %d uv %d,%d-%d,%d clut %d,%d live %d\n",(unsigned long long)hw_frames,tpx,tpy,mode,u0,v0,u1,v1,cx,cy,nlive); }
    for(int i=0;i<nlive;i++){ live_t* l=&live[i];
        if(vx>=l->x && vx<l->x+l->w && vy>=l->y && vy<l->y+l->h){
            int px0=(tpx-l->x)*ppw+u0, py0=vy-l->y, px1=(tpx-l->x)*ppw+u1, py1=tpy+v1-l->y;
            static u64* seen; static int ns,cap; u64 key=l->hash ^ ((u64)px0<<1) ^ ((u64)py0<<12) ^ ((u64)px1<<23) ^ ((u64)py1<<34) ^ ((u64)cx<<45) ^ ((u64)cy<<52);
            for(int k=0;k<ns;k++) if(seen[k]==key) return;
            if(ns==cap){ cap=cap?cap*2:4096; seen=realloc(seen,cap*8); } seen[ns++]=key;
            fprintf(samplog,"%llu\t%016llx\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t",(unsigned long long)hw_frames,(unsigned long long)l->hash,mode,px0,py0,px1,py1,cx,cy);
            int nc= mode==0?16:mode==1?256:0; for(int k=0;k<nc;k++) fprintf(samplog,"%04x",vram[cy&511][(cx+k)&1023]);
            fprintf(samplog,"\n"); fflush(samplog); return; }
    }
}
void tex_upload_done(int x,int y,int w,int h){
    if(!inited) init();
    if(!nR && !texlog && !samplog) return;
    if(tex_dialogue_n) dlg_drop_overlaps(x,y,w,h);
    u64 hv=tex_hash_rect(x,y,w,h);
    if(samplog) live_add(x,y,w,h,hv);
    if(texlog){ static u64* seen; static int ns, cap; int dup=0;
        for(int i=0;i<ns;i++) if(seen[i]==hv){ dup=1; break; }
        if(!dup){ if(ns==cap){ cap=cap?cap*2:4096; seen=realloc(seen,cap*8); } seen[ns++]=hv;
            fprintf(texlog,"%llu\t%d\t%d\t%d\t%d\t%016llx\n",(unsigned long long)hw_frames,x,y,w,h,(unsigned long long)hv); fflush(texlog); } }
    if(!nR) return;
    int lo=0,hi=nR-1;
    while(lo<=hi){ int m=(lo+hi)/2; if(R[m].hash==hv){ repl_t* r=&R[m]; if(r->w==w && r->h==h){
                for(int j=0;j<h;j++) memcpy(&vram[(y+j)&511][x],&r->px[j*w],(size_t)w*2); tex_replaced++;
                if(r->flags&1) dlg_add(x,y,w,h); } return; }
        if(R[m].hash<hv) lo=m+1; else hi=m-1; }
}
