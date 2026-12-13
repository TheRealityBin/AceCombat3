/* USA ACE.BIN "PS-Y" executable unpacker (mirrors SLUS_009.72 @801641d0). */
#include <stdint.h>
#include <stddef.h>
size_t psy_decompress(const uint8_t*in,size_t n,uint8_t*out,size_t cap){
    size_t i=0,o=0; if(n<1)return 0;
    int nb=in[i++]; uint32_t mask=(1u<<nb)-1, maxlen=1u<<(16-nb);
    for(;;){
        if(i>=n)return 0; uint32_t f=in[i++]; if(!f)return o;
        for(;;){ int b=f&1; f>>=1; if(!f)break;
            if(b){ if(i>=n||o>=cap)return 0; out[o++]=in[i++]; }
            else{ if(i+2>n)return 0; uint32_t v=in[i]<<8|in[i+1]; i+=2;
                uint32_t d=v&mask; if(!d)d=mask+1; uint32_t l=v>>nb; if(!l)l=maxlen;
                if(d>o||o+l>cap)return 0; while(l--){out[o]=out[o-d];o++;} } }
    }
}
#ifdef PSY_MAIN
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int c,char**v){FILE*f=fopen(v[1],"rb");fseek(f,0,2);long n=ftell(f);rewind(f);uint8_t*b=malloc(n);if(fread(b,1,n,f)!=(size_t)n)return 1;fclose(f);
 uint32_t*h=(uint32_t*)b; if(h[0]!=0x592d5350){puts("not PS-Y");return 1;}
 size_t usz=h[4], off=h[5]&~3u; uint8_t*o=calloc(1,usz+0x800);
 size_t r=psy_decompress(b+off,n-off,o+0x800,usz); printf("out %zx expect %zx\n",r,usz);
 /* emit as standard PS-X EXE: pc0 at hdr+0x1c, t_addr +0x24, t_size +0x28, sp +0x38 */
 memcpy(o,"PS-X EXE",8); uint32_t*x=(uint32_t*)o; x[4]=h[7]; x[5]=h[8]; x[6]=h[9]; x[7]=(uint32_t)r; x[12]=h[15];
 strcpy((char*)o+0x4c,"Sony Computer Entertainment Inc. for North America area");
 f=fopen(v[2],"wb");fwrite(o,1,0x800+r,f);fclose(f);return r!=usz;}
#endif
