/* PS1 CD-XA ADPCM decoder (4-bit), independent implementation. */
#include <stdint.h>
static const int K0[5]={0,60,115,98,122}, K1[5]={0,0,-52,-55,-60};
typedef struct { int32_t p1[2],p2[2]; } xa_state;
static int16_t clamp16(int v){return v<-32768?-32768:v>32767?32767:v;}
/* data = 2304 bytes of sound groups (18*128). stereo: interleave L/R. returns samples per channel */
int xa_decode_sector(xa_state*st,const uint8_t*data,int stereo,int16_t*out){
    int n=0;
    for(int g=0;g<18;g++){ const uint8_t*G=data+g*128;
        for(int u=0;u<8;u++){
            int ch=stereo?(u&1):0, hdr=G[4+u], sh=hdr&15, f=(hdr>>4)&7; if(f>4)f=0; if(sh>12)sh=9;
            int16_t*o=out+(stereo? ((n+(u>>1)*28)*2+ch) : (n+u*28));
            for(int j=0;j<28;j++){
                int nib=(G[16+j*4+(u>>1)]>>((u&1)*4))&15; int s=(int16_t)(nib<<12)>>sh;
                s+=(st->p1[ch]*K0[f]+st->p2[ch]*K1[f]+32)>>6; s=clamp16(s);
                st->p2[ch]=st->p1[ch]; st->p1[ch]=s; *o=(int16_t)s; o+=stereo?2:1; }
        }
        n+=stereo?112:224;
    }
    return n;
}
#ifdef XA_MAIN
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* xa <bin> <startLBA> <spanSectors> <channelByte> <out.wav> */
static void w32(FILE*f,uint32_t v){fwrite(&v,4,1,f);} static void w16(FILE*f,uint16_t v){fwrite(&v,2,1,f);}
int main(int c,char**v){
    FILE*f=fopen(v[1],"rb"); long lba=atol(v[2]),span=atol(v[3]); int chb=atoi(v[4]); long stride=1, want=c>6?atol(v[6]):0, got=0;
    int16_t*pcm=malloc((want?want:span)*4032*2+64); long ns=0; xa_state st; memset(&st,0,sizeof st);
    int rate=0,stereo=0; uint8_t r[2352];
    for(long s=0;s<span;s++){ fseek(f,(lba+s*stride)*2352L,SEEK_SET); if(fread(r,1,2352,f)!=2352)break;
        if(chb<0)chb=r[17];
        if(r[17]!=chb||!(r[18]&4)||!(r[18]&0x20))continue;
        stereo=r[19]&1; rate=(r[19]&4)?18900:37800;
        ns+=xa_decode_sector(&st,r+24,stereo,pcm+ns*(stereo?2:1)) ;
        if(want&&++got>=want)break;
        if(r[18]&0x80)break; }
    int chn=stereo?2:1; FILE*o=fopen(v[5],"wb"); fwrite("RIFF",1,4,o); w32(o,36+ns*2*chn); fwrite("WAVEfmt ",1,8,o);
    w32(o,16);w16(o,1);w16(o,chn);w32(o,rate);w32(o,rate*2*chn);w16(o,2*chn);w16(o,16);
    fwrite("data",1,4,o); w32(o,ns*2*chn); fwrite(pcm,2,ns*chn,o); fclose(o);
    printf("%ld %d %d\n",ns,rate,chn); return 0; }
#endif
