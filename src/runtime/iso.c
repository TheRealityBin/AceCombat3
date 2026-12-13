/* ISO9660 reader over a raw MODE2/2352 disc image: find a file by name and read it (used to load the
   game's main program straight from the user's disc, so no extracted files are needed). */
#include "psx_rt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
static int rd(FILE* f,u32 lba,u8* out){ if(fseek(f,(long)lba*2352+24,SEEK_SET)) return -1; return fread(out,1,2048,f)==2048?0:-1; }
static int rd_ext(FILE* f,u32 lba,u32 size,u8* out){ for(u32 o=0;o<size;o+=2048){ u8 b[2048]; if(rd(f,lba+o/2048,b)) return -1; memcpy(out+o,b,size-o<2048?size-o:2048); } return 0; }
static int name_eq(const u8* n,int nl,const char* want){
    int i=0; for(;i<nl && n[i]!=';';i++){ if(!want[i] || toupper(n[i])!=toupper((u8)want[i])) return 0; }
    return want[i]==0;
}
/* path like "ACE3.BIN" or "DIR/FILE.EXT" */
int iso_find(FILE* f,const char* path,u32* lba,u32* size){
    u8 pvd[2048]; if(rd(f,16,pvd)||memcmp(pvd+1,"CD001",5)) return -1;
    u32 dl=*(u32*)(pvd+156+2), ds=*(u32*)(pvd+156+10);
    char part[64];
    while(*path){
        const char* sl=strchr(path,'/'); int n= sl? (int)(sl-path) : (int)strlen(path); if(n>63) return -1;
        memcpy(part,path,n); part[n]=0; path+= sl? n+1 : n;
        u8* dir=malloc(ds); if(rd_ext(f,dl,ds,dir)){ free(dir); return -1; }
        int found=0;
        for(u32 i=0;i<ds;){
            u8 l=dir[i]; if(!l){ i=(i/2048+1)*2048; continue; }
            u8 nl=dir[i+32];
            if(name_eq(dir+i+33,nl,part)){ dl=*(u32*)(dir+i+2); ds=*(u32*)(dir+i+10); found=1; break; }
            i+=l;
        }
        free(dir); if(!found) return -1;
    }
    *lba=dl; *size=ds; return 0;
}
u8* iso_read(FILE* f,const char* path,u32* size){
    u32 lba,sz; if(iso_find(f,path,&lba,&sz)) return 0;
    u8* b=malloc(sz+2048); if(rd_ext(f,lba,sz,b)){ free(b); return 0; }
    *size=sz; return b;
}

/* USA ACE.BIN is "PS-Y" compressed: unpack it into a standard PS-X EXE in memory (mirrors the SLUS loader) */
size_t psy_decompress(const uint8_t*in,size_t n,uint8_t*out,size_t cap);
u8* psy_to_exe(const u8* b,u32 n,u32* outlen){
    const u32* h=(const u32*)b; if(n<0x40 || h[0]!=0x592d5350) return 0;
    size_t usz=h[4], off=h[5]&~3u; u8* o=calloc(1,usz+0x800); if(!o) return 0;
    size_t r=psy_decompress(b+off,n-off,o+0x800,usz); if(r!=usz){ free(o); return 0; }
    memcpy(o,"PS-X EXE",8); u32* x=(u32*)o; x[4]=h[7]; x[5]=h[8]; x[6]=h[9]; x[7]=(u32)r; x[12]=h[15];
    *outlen=(u32)(0x800+r); return o;
}
