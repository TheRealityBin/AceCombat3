/* Namco ULZ decompressor (Ace Combat 3). Independent implementation.
   Header: "Ulz\x1A", u24 out_size | u8 type(0/2), u24 lit_off | u8 nbits, u24 copy_off | u8 pad.
   Flag words (LE u32) from 0x10, consumed MSB first; type 0 uses only bits 31..1.
   flag bit 1 = literal byte from lit stream, 0 = u16 from copy stream:
   dist = (v & ((1<<nbits)-1)) + 1, len = (v >> nbits) + 3. */
#include <stdint.h>
#include <stddef.h>
#include <string.h>
static uint32_t rd32(const uint8_t*p){return p[0]|p[1]<<8|p[2]<<16|(uint32_t)p[3]<<24;}
size_t ulz_size(const uint8_t*in,size_t n){ if(n<16||memcmp(in,"Ulz\x1a",4))return 0; return rd32(in+4)&0xffffff; }
/* returns bytes written or 0 on error */
size_t ulz_decompress(const uint8_t*in,size_t n,uint8_t*out,size_t cap){
    if(n<16||memcmp(in,"Ulz\x1a",4))return 0;
    uint32_t h1=rd32(in+4),h2=rd32(in+8),h3=rd32(in+12);
    size_t osz=h1&0xffffff; int type=h1>>24, nbits=h2>>24;
    size_t lp=h2&0xffffff, cp=h3&0xffffff, fp=16, o=0;
    if(osz>cap||(type!=0&&type!=2)||nbits<8||nbits>15)return 0;
    uint32_t mask=(1u<<nbits)-1, fw=0; int fb=0;
    while(o<osz){
        if(fb==0){ if(fp+4>n)return 0; fw=rd32(in+fp); fp+=4; fb=(type==0)?31:32; }
        int bit=(fw>>31)&1; fw<<=1; fb--;
        if(bit){ if(lp>=n)return 0; out[o++]=in[lp++]; }
        else{
            if(cp+2>n)return 0;
            uint32_t v=in[cp]|in[cp+1]<<8; cp+=2;
            size_t d=(v&mask)+1, l=(v>>nbits)+3;
            if(d>o)return 0;
            while(l--&&o<osz){ out[o]=out[o-d]; o++; }
        }
    }
    return o;
}
#ifdef ULZ_MAIN
#include <stdio.h>
#include <stdlib.h>
int main(int c,char**v){ FILE*f=fopen(v[1],"rb"); fseek(f,0,2); long n=ftell(f); rewind(f);
  uint8_t*b=malloc(n); fread(b,1,n,f); fclose(f); size_t s=ulz_size(b,n); if(!s){fprintf(stderr,"not ulz\n");return 1;}
  uint8_t*o=malloc(s); size_t r=ulz_decompress(b,n,o,s); if(r!=s){fprintf(stderr,"fail %zu/%zu\n",r,s);return 2;}
  f=fopen(v[2],"wb"); fwrite(o,1,s,f); fclose(f); return 0; }
#endif
