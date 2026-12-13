#include "subtitles.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct { uint32_t lba; uint8_t ch,kind; uint16_t clip; } clip_ref;
static sub_cue*cues; static int ncues; static char*pool;
static clip_ref clips[1024]; static int nclips;
static subs_mode mode=SUBS_RADIO; static int cur=-1; static uint64_t clock_us;
enum { KIND_RADIO=5 };
void subs_set_mode(subs_mode m){mode=m;}
static int show_names=1;
void subs_set_show_names(int on){show_names=on;}
int  subs_show_names(void){return show_names;}
void subs_clear_clips(void){ nclips=0; cur=-1; }
void subs_register_clip(uint16_t clip,uint32_t lba,uint8_t ch,uint8_t kind){
    if(nclips<1024) clips[nclips++]=(clip_ref){lba,ch,kind,clip}; }
/* TSV columns: id clip start end speaker japanese english custom  (times "s.ss") */
static char*field(char**p){ char*s=*p; if(!s)return ""; char*t=strchr(s,'\t');
    if(t){*t=0;*p=t+1;}else{char*n=strpbrk(s,"\r\n"); if(n)*n=0; *p=NULL;} return s; }
int subs_load_pack(const char*path,int lang){
    FILE*f=fopen(path,"rb"); if(!f)return -1; fseek(f,0,SEEK_END); long n=ftell(f); rewind(f);
    pool=malloc(n+1); if(fread(pool,1,n,f)!=(size_t)n){fclose(f);return -1;} pool[n]=0; fclose(f);
    int cap=4096; cues=malloc(cap*sizeof*cues); ncues=0;
    for(char*line=pool,*next;line&&*line;line=next){
        next=strchr(line,'\n'); if(next)*next++=0;
        if(line[0]=='#'||!strncmp(line,"id\t",3))continue;
        char*p=line; char*col[8]; for(int i=0;i<8;i++)col[i]=field(&p);
        const char*txt=col[5+lang]; if(!*txt)txt=col[6]; if(!*txt)continue;  /* fall back to English */
        /* hide translator review markers "[?]" */
        for(char*q;(q=strstr((char*)txt,"[?]"));){ size_t k=strlen(q+3); memmove(q,q+3,k+1); }
        { char*t=(char*)txt; size_t k=strlen(t); while(k&&t[k-1]==' ')t[--k]=0; if(!k)continue; }
        if(ncues==cap){cap*=2;cues=realloc(cues,cap*sizeof*cues);}
        cues[ncues++]=(sub_cue){(uint16_t)atoi(col[1]),(uint32_t)(atof(col[2])*1000),(uint32_t)(atof(col[3])*1000),col[4],txt,(uint32_t)atoi(col[0])};
    }
    return ncues;
}
int subs_apply_pack(const char*path){
    FILE*f=fopen(path,"rb"); if(!f) return -1; fseek(f,0,SEEK_END); long n=ftell(f); rewind(f);
    char*buf=malloc(n+1); if(fread(buf,1,n,f)!=(size_t)n){ fclose(f); free(buf); return -1; } buf[n]=0; fclose(f);
    int applied=0;
    for(char*line=buf,*next;line&&*line;line=next){
        next=strchr(line,'\n'); if(next)*next++=0;
        if(line[0]=='#'||!strncmp(line,"id\t",3)) continue;
        char*p=line; char*id=field(&p); field(&p); char*tr=field(&p);
        { size_t k=strlen(tr); while(k&&(tr[k-1]=='\r'||tr[k-1]==' ')) tr[--k]=0; }
        if(!*id||!*tr) continue;
        uint32_t want=(uint32_t)atoi(id);
        for(int i=0;i<ncues;i++) if(cues[i].id==want){ cues[i].text=tr; applied++; break; }
    }
    return applied;   /* buf stays alive: cues point into it */
}
void subs_on_xa_start(uint32_t lba,uint8_t ch){
    cur=-1; clock_us=0;
    if(getenv("AC3_SUBS_LOG")) fprintf(stderr,"[subs] xa start lba %u ch %u\n",lba,ch);
    if(mode==SUBS_OFF)return;
    /* the stream may begin a few sectors before the clip's first sector for this channel */
    for(int i=0;i<nclips;i++) if(clips[i].ch==ch && lba>=clips[i].lba && lba<clips[i].lba+32){
        if(mode==SUBS_RADIO && clips[i].kind!=KIND_RADIO) return;
        cur=clips[i].clip; if(getenv("AC3_SUBS_LOG")) fprintf(stderr,"[subs]  -> clip %d\n",cur); return; }
}
void subs_on_xa_samples(uint32_t s,uint32_t rate){ if(cur>=0&&rate) clock_us+=(uint64_t)s*1000000/rate; }
void subs_on_xa_stop(void){cur=-1;}
int subs_active(const sub_cue**out,int max){
    if(cur<0) return 0;
    int k=0; uint32_t t=(uint32_t)(clock_us/1000);
    for(int i=0;i<ncues&&k<max;i++) if(cues[i].clip==cur && t>=cues[i].start_ms && t<cues[i].end_ms+250) out[k++]=&cues[i];
    return k;
}
