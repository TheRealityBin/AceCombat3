/* Memory card: BIOS file-level HLE over standard 128 KB card images (.mcr, the raw format most
   emulators import/export). Slot 1 = "bu00:", slot 2 = "bu10:". Images live in AC3_SAVEDIR
   (default "saves") as card1.mcr / card2.mcr and are created pre-formatted when missing.

   Card layout: 16 blocks x 8 KB; block 0 = header frame + 15 directory frames (128 bytes each):
     u32 state (0x51 first, 0x52 middle, 0x53 last, 0xA0 free), u32 size, u16 next block (0xFFFF),
     char name[21] at +0x0A, checksum at +0x7F = xor of bytes 0..0x7E. */
#include "psx_rt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#endif

#define CARD_SIZE 0x20000
#define BLK 0x2000
extern int rt_verbose;
void bios_deliver_event(u32 cls, u32 spec);

static u8 card[2][CARD_SIZE];
static int card_loaded[2], card_present[2]={1,0};
static char card_path[2][512];

static const char* savedir(void){ const char* d=getenv("AC3_SAVEDIR"); return d&&*d?d:"saves"; }

static void frame_ck(u8* f){ u8 x=0; for(int i=0;i<0x7f;i++) x^=f[i]; f[0x7f]=x; }
static void card_format(u8* m){
    memset(m,0,CARD_SIZE);
    m[0]='M'; m[1]='C'; frame_ck(m);
    for(int i=1;i<16;i++){ u8* f=m+i*0x80; f[0]=0xa0; f[8]=0xff; f[9]=0xff; frame_ck(f); }
    for(int i=16;i<36;i++){ u8* f=m+i*0x80; f[0]=f[1]=f[2]=f[3]=0xff; f[8]=0xff; f[9]=0xff; frame_ck(f); }
    m[63*0x80]='M'; m[63*0x80+1]='C'; frame_ck(m+63*0x80);   /* write-test frame copy of the header */
}
static void card_save(int s){
    FILE* f=fopen(card_path[s],"wb"); if(!f){ fprintf(stderr,"[card] cannot write %s\n",card_path[s]); return; }
    fwrite(card[s],1,CARD_SIZE,f); fclose(f);
}
static void card_load(int s){
    if(card_loaded[s]) return; card_loaded[s]=1;
    const char* env=getenv("AC3_CARD2"); if(s==1 && env && *env) card_present[1]=1;
    const char* d=savedir();
#ifdef _WIN32
    _mkdir(d);
#else
    mkdir(d,0755);
#endif
    snprintf(card_path[s],sizeof card_path[s],"%s/card%d.mcr",d,s+1);
    FILE* f=fopen(card_path[s],"rb");
    if(f && fread(card[s],1,CARD_SIZE,f)==CARD_SIZE && card[s][0]=='M' && card[s][1]=='C'){ fclose(f); return; }
    if(f) fclose(f);
    card_format(card[s]); if(card_present[s]) card_save(s);
}

static u8* dir(int s,int b){ return card[s]+b*0x80; }
static const char* dname(int s,int b){ return (const char*)dir(s,b)+0x0a; }

/* "bu00:NAME" -> slot, name */
static int parse(const char* p,const char** name){
    if(strncmp(p,"bu",2)||!p[2]||!p[3]||p[4]!=':') return -1;
    int s=(p[2]=='1'); *name=p+5; return s;
}
static int wild(const char* pat,const char* s){
    for(;*pat;pat++,s++){
        if(*pat=='*') return 1;
        if(!*s) return 0;
        if(*pat!='?' && *pat!=*s) return 0;
    }
    return *s==0;
}
static int find(int s,const char* name){
    for(int b=1;b<16;b++) if((dir(s,b)[0]&0xf0)==0x50 && dir(s,b)[0]==0x51 && !strncmp(dname(s,b),name,20)) return b;
    return -1;
}

/* open file table */
typedef struct { int used,slot,first,pos,size,async; } cfd_t;
static cfd_t fds[16];
#define FD_BASE 2   /* 0/1 are stdin/tty */

static void ev_done(void){ bios_deliver_event(0xf4000001u,0x0004); bios_deliver_event(0xf0000011u,0x0004); }

/* map file offset -> card offset following the block chain */
static int chain_off(int s,int first,int pos){
    int b=first, k=pos/BLK;
    while(k-- > 0){ int nx=dir(s,b)[8]|(dir(s,b)[9]<<8); if(nx==0xffff) return -1; b=nx+1; }
    return b*BLK + pos%BLK;
}

int card_open(const char* path,u32 mode){
    const char* name; int s=parse(path,&name); if(s<0) return -1;
    card_load(s); if(!card_present[s]) return -1;
    int b=find(s,name);
    if(mode&0x200){                                 /* FCREAT: block count in mode>>16 */
        if(b>=0) return -1;
        int nb=(mode>>16)?(int)(mode>>16):1, got[15], n=0;
        for(int i=1;i<16 && n<nb;i++) if(dir(s,i)[0]==0xa0 || (dir(s,i)[0]&0xf0)==0xa0) got[n++]=i;
        if(n<nb) return -1;
        for(int k=0;k<nb;k++){
            u8* f=dir(s,got[k]); memset(f,0,0x80);
            f[0]= nb==1?0x51 : k==0?0x51 : k==nb-1?0x53 : 0x52;
            if(k==0){ u32 sz=nb*BLK; f[4]=sz; f[5]=sz>>8; f[6]=sz>>16; strncpy((char*)f+0x0a,name,20); }
            int nx= k==nb-1?0xffff:got[k+1]-1; f[8]=nx; f[9]=nx>>8;
            frame_ck(f);
            memset(card[s]+got[k]*BLK,0,BLK);
        }
        card_save(s);
        if(rt_verbose) fprintf(stderr,"[card] create %s (%d blocks)\n",path,nb);
        b=got[0];   /* FileOpen with FCREAT returns an open handle to the new file */
    }
    if(b<0){ if(rt_verbose) fprintf(stderr,"[card] open %s: not found\n",path); return -1; }
    for(int i=0;i<16;i++) if(!fds[i].used){
        u8* f=dir(s,b);
        fds[i]=(cfd_t){1,s,b,0,(int)(f[4]|(f[5]<<8)|(f[6]<<16)),(mode&0x8000)!=0};
        if(rt_verbose) fprintf(stderr,"[card] open %s mode %x -> fd %d\n",path,mode,i+FD_BASE);
        return i+FD_BASE;
    }
    return -1;
}
static cfd_t* getfd(u32 fd){ if(fd<FD_BASE||fd>=FD_BASE+16) return 0; cfd_t* f=&fds[fd-FD_BASE]; return f->used?f:0; }
int card_is_fd(u32 fd){ return getfd(fd)!=0; }
int card_close(u32 fd){ cfd_t* f=getfd(fd); if(!f) return -1; f->used=0; return fd; }
int card_lseek(u32 fd,s32 off,int whence){ cfd_t* f=getfd(fd); if(!f) return -1; f->pos= whence==0?off : whence==1?f->pos+off : f->size+off; return f->pos; }
int card_rw(u32 fd,u32 addr,u32 len,int wr){
    cfd_t* f=getfd(fd); if(!f) return -1;
    u32 n=0;
    while(n<len && f->pos<f->size){
        int o=chain_off(f->slot,f->first,f->pos); if(o<0) break;
        if(wr) card[f->slot][o]=MR8(addr+n); else MW8(addr+n,card[f->slot][o]);
        n++; f->pos++;
    }
    if(wr) card_save(f->slot);
    if(f->async) ev_done();
    if(rt_verbose) fprintf(stderr,"[card] %s fd %d %u bytes\n",wr?"write":"read",fd,n);
    return n;
}

/* firstfile/nextfile: struct DIRENTRY { char name[20]; s32 attr; s32 size; DIRENTRY* next; s32 head; char system[4]; } */
static int ff_slot, ff_next; static char ff_pat[64];
static u32 ff_fill(u32 de){
    for(;ff_next<16;ff_next++){
        u8* f=dir(ff_slot,ff_next);
        if(f[0]!=0x51 || !wild(ff_pat,dname(ff_slot,ff_next))) continue;
        for(int i=0;i<20;i++) MW8(de+i,f[0x0a+i]);
        MW32(de+20,0x50); MW32(de+24,f[4]|(f[5]<<8)|(f[6]<<16)); MW32(de+28,0); MW32(de+32,ff_next); MW32(de+36,0);
        ff_next++; return de;
    }
    return 0;
}
u32 card_firstfile(const char* path,u32 de){
    const char* name; int s=parse(path,&name); if(s<0) return 0;
    card_load(s); if(!card_present[s]) return 0;
    ff_slot=s; ff_next=1; strncpy(ff_pat,name,63); ff_pat[63]=0; if(!*ff_pat) strcpy(ff_pat,"*");
    return ff_fill(de);
}
u32 card_nextfile(u32 de){ return ff_fill(de); }
int card_delete(const char* path){
    const char* name; int s=parse(path,&name); if(s<0) return 0;
    card_load(s); int b=find(s,name); if(b<0) return 0;
    for(;;){ u8* f=dir(s,b); int nx=f[8]|(f[9]<<8); f[0]=0xa0|(f[0]&0x0f); frame_ck(f); if(nx==0xffff) break; b=nx+1; }
    card_save(s); return 1;
}
int card_format_slot(const char* path){ const char* name; int s=parse(path,&name); if(s<0) return 0; card_load(s); card_format(card[s]); card_save(s); return 1; }

/* low-level libcard calls: _card_info / _card_load / _card_read / _card_write (port = chan>>4) */
void card_info(u32 chan){
    int s=(chan>>4)&1; card_load(s);
    if(card_present[s]) ev_done();
    else { bios_deliver_event(0xf4000001u,0x0100); bios_deliver_event(0xf0000011u,0x0100); }
}
int card_sector(u32 chan,u32 sector,u32 buf,int wr){
    int s=(chan>>4)&1; card_load(s);
    if(!card_present[s] || sector>=1024){ bios_deliver_event(0xf4000001u,0x0100); bios_deliver_event(0xf0000011u,0x0100); return 1; }
    u8* p=card[s]+sector*128;
    for(int i=0;i<128;i++){ if(wr) p[i]=MR8(buf+i); else MW8(buf+i,p[i]); }
    if(wr) card_save(s);
    ev_done(); return 1;
}
