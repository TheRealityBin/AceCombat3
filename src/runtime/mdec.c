/* MDEC (motion decoder) for STR movies: RLE -> dequant -> IDCT -> YUV->RGB.
   Command/data port 0x1F801820, control/status 0x1F801824, DMA0 in, DMA1 out. */
#include "psx_rt.h"
#include <string.h>
#include <stdlib.h>

static u8  qt_y[64], qt_c[64];
static s16 scale[64];
static u32 cmd, params_left, depth, sign, bit15;
static u16* in_buf; static u32 in_n, in_cap;          /* halfwords of the current decode command */
static u32* out_buf; static u32 out_n, out_i, out_cap; /* output words */
static int  qt_mode, qt_i, sc_i; static int busy;
static const u8 zigzag[64]={0,1,5,6,14,15,27,28,2,4,7,13,16,26,29,42,3,8,12,17,25,30,41,43,9,11,18,24,31,40,44,53,
                            10,19,23,32,39,45,52,54,20,22,33,38,46,51,55,60,21,34,37,47,50,56,59,61,35,36,48,49,57,58,62,63};
static u8 zagzig[64];

static void out_push(u32 w){ if(out_n>=out_cap){ out_cap=out_cap?out_cap*2:4096; out_buf=realloc(out_buf,out_cap*4);} out_buf[out_n++]=w; }
static s32 s10(u32 v){ return (s32)(v<<22)>>22; }

static void idct(s32* blk){
    s32 tmp[64]; s32* src=blk; s32* dst=tmp;
    for(int pass=0;pass<2;pass++){
        for(int x=0;x<8;x++) for(int y=0;y<8;y++){
            s64 sum=0; for(int z=0;z<8;z++) sum += (s64)src[y+z*8]*(scale[x+z*8]/8);
            dst[x+y*8]=(s32)((sum+0xfff)/0x2000);
        }
        s32* t=src; src=dst; dst=t;
    }
    /* after two passes the result is back in blk */
}
/* decode one 8x8 block; returns 0 at end of data */
static int rl_block(s32* blk, const u8* qt, u32* pos){
    memset(blk,0,64*4);
    while(*pos<in_n && in_buf[*pos]==0xfe00) (*pos)++;
    if(*pos>=in_n) return 0;
    u32 n=in_buf[(*pos)++]; u32 q=(n>>10)&63; s32 val=s10(n)*qt[0]; int k=0;
    for(;;){
        if(q==0) val=s10(n)*2;
        if(val<-0x400) val=-0x400; if(val>0x3ff) val=0x3ff;
        if(q>0) blk[zagzig[k]]=val; else blk[k]=val;
        if(*pos>=in_n) break;
        n=in_buf[(*pos)++]; k += ((n>>10)&63)+1;
        if(k>63) break;
        val=(s10(n)*qt[k]*(s32)q+4)/8;
    }
    idct(blk); return 1;
}
static inline int clamp8(int v){ return v<-128?-128:v>127?127:v; }
static void yuv_out(s32* cr, s32* cb, s32 (*y)[64]){
    u32 px[256];
    for(int b=0;b<4;b++){ int ox=(b&1)*8, oy=(b>>1)*8;
        for(int j=0;j<8;j++) for(int i=0;i<8;i++){
            int xx=ox+i, yy=oy+j; int ci=(xx>>1)+(yy>>1)*8;
            int Y=y[b][i+j*8], R=cr[ci], B=cb[ci];
            int r=clamp8(Y+((1435*R)>>10)), g=clamp8(Y-((352*B+731*R)>>10)), bl=clamp8(Y+((1814*B)>>10));
            if(!sign){ r^=0x80; g^=0x80; bl^=0x80; }
            px[xx+yy*16]=((u32)(r&255))|((u32)(g&255)<<8)|((u32)(bl&255)<<16);
        } }
    if(depth==3){ for(int k=0;k<256;k+=2){ u32 a=px[k], b=px[k+1];
            u32 ha=((a&255)>>3)|(((a>>8)&255)>>3)<<5|(((a>>16)&255)>>3)<<10|(bit15<<15);
            u32 hb=((b&255)>>3)|(((b>>8)&255)>>3)<<5|(((b>>16)&255)>>3)<<10|(bit15<<15);
            out_push(ha|(hb<<16)); } }
    else { u8 bytes[768]; for(int k=0;k<256;k++){ bytes[k*3]=(u8)px[k]; bytes[k*3+1]=(u8)(px[k]>>8); bytes[k*3+2]=(u8)(px[k]>>16); }
           for(int k=0;k<768;k+=4) out_push(bytes[k]|bytes[k+1]<<8|bytes[k+2]<<16|(u32)bytes[k+3]<<24); }
}
static void decode_all(void){
    u32 pos=0; s32 cr[64], cb[64], y[4][64];
    if(depth>=2){
        for(;;){ if(!rl_block(cr,qt_c,&pos)||!rl_block(cb,qt_c,&pos)) break;
                 int ok=1; for(int b=0;b<4;b++) if(!rl_block(y[b],qt_y,&pos)){ ok=0; break; }
                 if(!ok) break; yuv_out(cr,cb,y); }
    } else {      /* monochrome 4/8-bit */
        s32 blk[64];
        while(rl_block(blk,qt_y,&pos)){
            u8 o[64]; for(int k=0;k<64;k++){ int v=clamp8(blk[k]); if(!sign) v^=0x80; o[k]=(u8)v; }
            if(depth==1) for(int k=0;k<64;k+=4) out_push(o[k]|o[k+1]<<8|o[k+2]<<16|(u32)o[k+3]<<24);
            else for(int k=0;k<64;k+=8){ u32 w=0; for(int t=0;t<8;t++) w|=(u32)(o[k+t]>>4)<<(4*t); out_push(w); }
        }
    }
}
void mdec_cmd_write(u32 v){
    if(params_left){
        if(cmd==1){ if(in_n+2>in_cap){ in_cap=in_cap?in_cap*2:8192; in_buf=realloc(in_buf,in_cap*2);} in_buf[in_n++]=(u16)v; in_buf[in_n++]=(u16)(v>>16);
                    if(--params_left==0){ decode_all(); busy=0; } return; }
        if(cmd==2){ u8* t = qt_i<64 ? qt_y : qt_c; for(int k=0;k<4;k++){ t[(qt_i+k)&63]=(u8)(v>>(8*k)); } qt_i+=4; if(--params_left==0) busy=0; return; }
        if(cmd==3){ scale[sc_i++]=(s16)v; scale[sc_i++]=(s16)(v>>16); if(--params_left==0) busy=0; return; }
    }
    cmd=v>>29; busy=1;
    switch(cmd){
    case 1: depth=(v>>27)&3; sign=(v>>26)&1; bit15=(v>>25)&1; params_left=v&0xffff; in_n=0; out_n=out_i=0; if(!params_left){ busy=0; } break;
    case 2: qt_mode=v&1; params_left=qt_mode?32:16; qt_i=0; break;
    case 3: params_left=32; sc_i=0; break;
    default: busy=0; params_left=0;
    }
}
u32 mdec_data_read(void){ return out_i<out_n ? out_buf[out_i++] : 0; }
u32 mdec_out_available(void){ return out_n-out_i; }
void mdec_ctrl_write(u32 v){ if(v&0x80000000u){ params_left=0; busy=0; in_n=out_n=out_i=0; cmd=0; } }
u32 mdec_status(void){
    u32 s=0;
    if(out_i>=out_n) s|=1u<<31;
    if(busy) s|=1u<<29;
    if(params_left) s|=1u<<28;
    if(out_i<out_n) s|=1u<<27;
    s|=depth<<25 | sign<<24 | bit15<<23 | ((params_left-1)&0xffff);
    return s;
}
void mdec_init(void){ for(int i=0;i<64;i++) zagzig[zigzag[i]]=(u8)i; }
