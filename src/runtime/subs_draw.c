/* Subtitle overlay in the game's own Latin font (extracted from the user's disc at build time),
   drawn at the game's pixel scale so it matches the original look: warm white text with a dark drop
   shadow, light-blue speaker name. Composited onto the presented RGB frame. */
#include "psx_rt.h"
int subs_px_bytes=3;   /* bytes per pixel of the frame handed to subs_overlay */
#include "subtitles.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { u8 x, y, w; s8 lb, adv; } fglyph;
static int sub_bottom=202, sub_maxw=200;   /* above the in-flight instrument row; AC3_SUB_POS=bottom moves it down */
typedef struct { char name[8]; u8 h, base, space; fglyph g[128]; } fstyle;
static fstyle st[3]; static int nst; static u8 atlas[256*256]; static int font_ok;
static const fstyle* F;

static int load_font(const char* path){
    FILE* f=fopen(path,"rb"); if(!f) return 0;
    u8 hdr[5]; if(fread(hdr,1,5,f)!=5 || memcmp(hdr,"ACF1",4)){ fclose(f); return 0; }
    nst=hdr[4]>3?3:hdr[4];
    for(int i=0;i<nst;i++){ if(fread(st[i].name,1,8,f)!=8 || fread(&st[i].h,1,3,f)!=3 || fread(st[i].g,5,128,f)!=128){ fclose(f); return 0; } }
    int ok=fread(atlas,1,sizeof atlas,f)==sizeof atlas; fclose(f);
    F=&st[nst-1]; for(int i=0;i<nst;i++) if(!strcmp(st[i].name,"text")) F=&st[i];
    return ok;
}
static int adv(char c){ unsigned o=(u8)c; if(c==' '||o>=128||!F->g[o].w) return F->space; return F->g[o].w+1+F->g[o].lb+F->g[o].adv; }
static int width(const char* s,int n){ int w=0; for(int i=0;i<n;i++) w+=adv(s[i]); return w; }

/* draw one glyph string at logical (x,y) scaled by k into rgb (W x H), colour c */
static void draw_str(u8* rgb,int W,int H,int k,float ox,int x,int y,const char* s,int n,const u8 c[3],const u8 sh[3]){
    for(int pass=0;pass<2;pass++){
        int cx=x;
        for(int i=0;i<n;i++){
            unsigned o=(u8)s[i];
            if(s[i]==' '||o>=128||!F->g[o].w){ cx+=F->space; continue; }
            const fglyph* g=&F->g[o]; int px=cx+g->lb;
            for(int gy=0;gy<F->h;gy++) for(int gx=0;gx<g->w;gx++){
                int a=atlas[(g->y+gy)*256+g->x+gx]; if(!a) continue;
                const u8* col= pass==0? sh : c; int dx= pass==0?1:0, dy= pass==0?1:0;
                for(int yy=0;yy<k;yy++) for(int xx=0;xx<k;xx++){
                    int X=(int)((px+gx+dx+ox)*k)+xx, Y=(y+gy+dy)*k+yy;
                    if(X<0||Y<0||X>=W||Y>=H) continue;
                    u8* p=rgb+((size_t)Y*W+X)*subs_px_bytes; int R=subs_px_bytes==4?2:0, B=2-R;   /* RGB888 or 0x00RRGGBB */
                    if(pass==0){ p[R]=(u8)(p[R]*(255-a)/255 + sh[0]*a/255); p[1]=(u8)(p[1]*(255-a)/255 + sh[1]*a/255); p[B]=(u8)(p[B]*(255-a)/255 + sh[2]*a/255); }
                    else { int aa=a>248?255:a*255/248; p[R]=(u8)(p[R]*(255-aa)/255 + col[0]*aa/255); p[1]=(u8)(p[1]*(255-aa)/255 + col[1]*aa/255); p[B]=(u8)(p[B]*(255-aa)/255 + col[2]*aa/255); }
                }
            }
            cx+=adv(s[i]);
        }
    }
}

static int is_role_hidden(const char* sp){
    static const char* hide[]={"News","Briefing","Debrief","Ad","Global Way",0};
    for(int i=0;hide[i];i++) if(!strcmp(sp,hide[i])) return 1;
    return 0;
}

/* rgb: presented frame W x H; k = pixels per original pixel; ext = logical width of each widescreen side */
void subs_overlay(u8* rgb,int W,int H,int k,float ext){
    if(!font_ok) return;
    /* the same words are already on screen as translated dialogue text (mail/news pages, radio comm window) */
    { extern u64 tex_dialogue_frame, hw_frames; if(tex_dialogue_frame && hw_frames-tex_dialogue_frame<10) return; }
    const sub_cue* cue[2]; int n=subs_active(cue,2); if(!n) return;
    const sub_cue* c=cue[n-1];
    static const u8 white[3]={240,236,218}, blue[3]={150,192,236}, shadow[3]={8,10,16};
    char name[48]=""; if(subs_show_names() && c->speaker && *c->speaker && !is_role_hidden(c->speaker)) snprintf(name,sizeof name,"%s: ",c->speaker);
    const char* t=c->text; int maxw=sub_maxw;
    /* word-wrap into at most 3 lines; the name prefixes the first line */
    const char* lines[3]; int lens[3]; int nl=0; const char* p=t; int first=1;
    while(*p && nl<3){
        int avail=maxw-(first?width(name,(int)strlen(name)):0), best=0, i=0, w=0;
        while(p[i]){ w+=adv(p[i]); if(w>avail) break; i++; if(!p[i]||p[i]==' ') best=i; }
        if(!p[i]) best=i; if(!best) best=i?i:1;
        lines[nl]=p; lens[nl]=best; nl++; p+=best; while(*p==' ') p++; first=0;
    }
    int lh=F->h+1, y0=sub_bottom-nl*lh;
    for(int l=0;l<nl;l++){
        int nw= l==0 ? width(name,(int)strlen(name)) : 0;
        int w=nw+width(lines[l],lens[l]); int x=(320-w)/2;
        if(nw) draw_str(rgb,W,H,k,ext,x,y0+l*lh,name,(int)strlen(name),blue,shadow);
        draw_str(rgb,W,H,k,ext,x+nw,y0+l*lh,lines[l],lens[l],white,shadow);
    }
}

static char data_dir[400];
void subs_clear_clips(void);
/* register the subtitle clips of the inserted disc ("jp1"/"jp2") */
int subs_select_disc(const char* disc_tag){
    char path[512]; snprintf(path,sizeof path,"%s/lang/clips_jp.tsv",data_dir); FILE* f=fopen(path,"r"); int nr=0;
    subs_clear_clips();
    if(f){ char ln[256]; while(fgets(ln,sizeof ln,f)){ unsigned clip,lba,ch,kind; char disc[8];
            if(sscanf(ln,"%u\t%7s\t%u\t%u\t%u",&clip,disc,&lba,&ch,&kind)==5 && !strcmp(disc,disc_tag)){ subs_register_clip((uint16_t)clip,lba,(uint8_t)ch,(uint8_t)kind); nr++; } }
        fclose(f); }
    return nr;
}
/* launcher/env configuration: AC3_SUBS=off|radio|all, AC3_LANG=jp|en|custom, AC3_SUB_NAMES=0|1, AC3_DATA=dir */
void subs_runtime_init(const char* disc_tag){
    const char* d=getenv("AC3_DATA"); if(!d||!*d) d="..";
    char path[512];
    snprintf(path,sizeof path,"%s/assets/font/hudfont.fnt",d); font_ok=load_font(path);
    const char* m=getenv("AC3_SUBS"); subs_set_mode(!m?SUBS_RADIO: !strcmp(m,"off")?SUBS_OFF: !strcmp(m,"all")?SUBS_ALL_VOICE:SUBS_RADIO);
    const char* sp=getenv("AC3_SUB_POS"); if(sp && !strcmp(sp,"bottom")){ sub_bottom=226; sub_maxw=300; }
    const char* nm=getenv("AC3_SUB_NAMES"); subs_set_show_names(!nm||atoi(nm)!=0);
    const char* lg=getenv("AC3_LANG"); int lang= !lg?1: !strcmp(lg,"jp")?0: !strcmp(lg,"custom")?2:1;
    snprintf(path,sizeof path,"%s/lang/subtitles.tsv",d); int nc=subs_load_pack(path,1);   /* English (the Latin game font has no kana); custom packs override below */
    if(lang==2){ const char* pk=getenv("AC3_PACK"); if(pk&&*pk){ int a=subs_apply_pack(pk); fprintf(stderr,"[subs] custom pack %s: %d lines\n",pk,a); } }
    snprintf(data_dir,sizeof data_dir,"%s",d); int nr=subs_select_disc(disc_tag);
    fprintf(stderr,"[subs] font %s, %d cues, %d clips for %s\n",font_ok?"ok":"missing",nc,nr,disc_tag);
}
