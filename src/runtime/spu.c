/* SPU: 24 ADPCM voices with ADSR, pitch modulation, noise, reverb, plus CD-XA streaming audio.
   Independent implementation from the public hardware documentation (psx-spx). Output: 44.1 kHz stereo,
   produced in step with the emulated clock (spu_run), pulled by the platform layer (spu_pull). */
#include "psx_rt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SPU_RAM 0x80000
static u8  sram[SPU_RAM];
static u16 regs[0x200];                 /* raw register file (0x1F801C00..0x1F801FFF) */
#define R16(o) regs[(o)>>1]

typedef struct {
    u32 addr, start, repeat, counter;   /* addr = current ADPCM block (bytes) */
    s16 buf[28+3]; int idx;             /* decoded block + 3 history samples for interpolation */
    s32 p1, p2;                         /* ADPCM filter history */
    int phase, level, env_ctr;          /* ADSR: 0 off 1 attack 2 decay 3 sustain 4 release */
    int on, block_flags, repeat_set;
    s32 out;                            /* last output, for pitch modulation of the next voice */
} voice_t;
static voice_t V[24];
static u32 xfer_addr, endx, irq_addr;
static int irq_flag;
static u32 rev_addr;                    /* reverb current buffer address (bytes) */
static s32 rev_in_l, rev_in_r, rev_out_l, rev_out_r; static int rev_half;
static u32 noise_lvl=1; static int noise_ctr;

/* output ring (stereo s16 at 44100) */
#define RING (1<<16)
static s16 ring[RING*2]; static volatile u32 ring_w, ring_r;
static FILE* wav; static u32 wav_frames;

/* ---- CD-XA stream ---- */
#define XRING (1<<16)
static s16 xa_l[XRING], xa_r[XRING]; static u32 xa_w, xa_rpos_int; static u32 xa_rate=37800; static u64 xa_phase; /* 32.32 position */
static s32 xa_p1[2], xa_p2[2];
static int cd_muted; u32 xa_underruns, xa_sectors;
void spu_cd_mute(int m){ cd_muted=m; }

static const int K0[5]={0,60,115,98,122}, K1[5]={0,0,-52,-55,-60};
static inline s16 clamp16(s32 v){ return v<-32768?-32768:v>32767?32767:(s16)v; }

void spu_xa_sector(const u8* sec){ xa_sectors++; if(getenv("AC3_XA_LOG")) fprintf(stderr,"[xa] msf %02x:%02x:%02x file %u ch %u sub %02x coding %02x\n",sec[12],sec[13],sec[14],sec[16],sec[17],sec[18],sec[19]);
    /* sec = full 2352-byte raw sector; sub-header at 16..19, audio data at 24 */
    int stereo=sec[19]&1, half=(sec[19]>>2)&1, bits8=(sec[19]>>4)&1;
    if(bits8) return;                                   /* 8-bit XA: not used by this game */
    xa_rate = half?18900:37800;
    const u8* d=sec+24;
    for(int g=0;g<18;g++){ const u8* G=d+g*128;
        s16 tmp[2][224]; int n[2]={0,0};
        for(int u=0;u<8;u++){
            int ch=stereo?(u&1):0, hdr=G[4+u], sh=hdr&15, f=(hdr>>4)&3; if(sh>12) sh=9; if(f>4) f=0;
            for(int j=0;j<28;j++){
                int nib=(G[16+j*4+(u>>1)]>>((u&1)*4))&15; s32 s=(s16)(nib<<12)>>sh;
                s+=(xa_p1[ch]*K0[f]+xa_p2[ch]*K1[f]+32)>>6; s=clamp16(s);
                xa_p2[ch]=xa_p1[ch]; xa_p1[ch]=s; tmp[ch][n[ch]++]=(s16)s;
            }
        }
        int cnt=n[0];
        for(int i=0;i<cnt;i++){ xa_l[xa_w&(XRING-1)]=tmp[0][i]; xa_r[xa_w&(XRING-1)]=stereo?tmp[1][i]:tmp[0][i]; xa_w++; }
    }
}
void spu_xa_reset(void){ xa_p1[0]=xa_p1[1]=xa_p2[0]=xa_p2[1]=0; xa_rpos_int=xa_w; xa_phase=0; }


static int xa_playing;
static void xa_next(s32* l, s32* r){
    /* linear resample xa_rate -> 44100; start only with ~2 sectors buffered, pause (not click) on underrun */
    u32 avail=xa_w-xa_rpos_int;
    if(!xa_playing){ if(avail>=4032){ xa_playing=1; } else { *l=*r=0; return; } }
    if(avail<2){ xa_playing=0; xa_underruns++; *l=*r=0; return; }
    u32 i=xa_rpos_int; u32 fr=(u32)(xa_phase>>16)&0xffff;
    s32 l0=xa_l[i&(XRING-1)], l1=xa_l[(i+1)&(XRING-1)], r0=xa_r[i&(XRING-1)], r1=xa_r[(i+1)&(XRING-1)];
    *l=l0+(((l1-l0)*(s32)fr)>>16); *r=r0+(((r1-r0)*(s32)fr)>>16);
    xa_phase += ((u64)xa_rate<<32)/44100;
    { u32 adv=(u32)(xa_phase>>32); xa_rpos_int += adv; xa_phase&=0xffffffffu;
      static u32 acc; acc+=adv; if(acc>=512){ extern void subs_on_xa_samples(u32,u32); subs_on_xa_samples(acc,xa_rate); acc=0; } }
    if(xa_w-xa_rpos_int > XRING/2) xa_rpos_int=xa_w-4096;      /* fell far behind: resync */
}
/* ---- ADSR ---- */
static void env_step(voice_t* v, int exp_mode, int decrease, int shift, int step){
    int cyc = 1 << (shift>11 ? shift-11 : 0);
    int st  = step << (11-shift>0 ? 11-shift : 0);
    if(exp_mode && !decrease && v->level>0x6000) cyc*=4;
    if(exp_mode && decrease) st = (st*v->level)>>15;
    if(++v->env_ctr < cyc) return;
    v->env_ctr=0;
    int l=v->level+st; v->level = l<0?0:l>0x7fff?0x7fff:l;
}
static void env_tick(int n){
    voice_t* v=&V[n]; u16 lo=R16(n*16+8), hi=R16(n*16+10);
    switch(v->phase){
    case 1: env_step(v,lo>>15,0,(lo>>10)&31,7-((lo>>8)&3)); if(v->level>=0x7fff){ v->phase=2; v->env_ctr=0; } break;
    case 2: { int sl=((lo&15)+1)*0x800; env_step(v,1,1,((lo>>4)&15)<<2,-8); if(v->level<=sl){ v->phase=3; v->env_ctr=0; } } break;
    case 3: { int dec=(hi>>14)&1, st=(hi>>6)&3; env_step(v,hi>>15,dec,(hi>>8)&31, dec? -8+st : 7-st); } break;
    case 4: env_step(v,(hi>>5)&1,1,(hi&31)<<2,-8); if(v->level<=0){ v->phase=0; v->on=0; } break;
    }
}

/* ---- ADPCM ---- */
static void check_irq(u32 a){
    if((R16(0x1aa)&0x40) && !irq_flag && (a&~15u)==(irq_addr&~15u)){ irq_flag=1; extern void hw_irq(int); hw_irq(9); }
}
static void decode_block(voice_t* v){
    const u8* b=&sram[v->addr&(SPU_RAM-1)];
    check_irq(v->addr);
    int sh=b[0]&15, f=(b[0]>>4)&7; if(sh>12) sh=9; if(f>4) f=0;
    v->block_flags=b[1];
    if(b[1]&4){ v->repeat=v->addr; v->repeat_set=1; }
    v->buf[0]=v->buf[28]; v->buf[1]=v->buf[29]; v->buf[2]=v->buf[30];
    for(int j=0;j<28;j++){
        int nib=(b[2+j/2]>>((j&1)*4))&15; s32 s=(s16)(nib<<12)>>sh;
        s+=(v->p1*K0[f]+v->p2*K1[f]+32)>>6; s=clamp16(s);
        v->p2=v->p1; v->p1=s; v->buf[3+j]=(s16)s;
    }
}
static void block_end(int n){
    voice_t* v=&V[n];
    if(v->block_flags&1){
        endx|=1u<<n;
        v->addr = v->repeat;
        if(!(v->block_flags&2)){ v->phase=4; v->level=0; v->on=0; }   /* end without repeat: silence */
    } else v->addr+=16;
}

static s32 voice_sample(int n, s32 prev_out){
    voice_t* v=&V[n];
    if(!v->on && v->phase==0) return 0;
    u32 pitch=R16(n*16+4); if(pitch>0x4000) pitch=0x4000;
    if(n>0 && (R16(0x190)|(R16(0x192)<<16))&(1u<<n)){ s32 f=(s16)prev_out+0x8000; pitch=(u32)(((s32)pitch*f)>>15)&0xffff; if(pitch>0x3fff) pitch=0x3fff; }
    /* 4-point cubic interpolation over buf[idx..idx+3] (history + current) */
    int i=v->idx; u32 fr=v->counter&0xfff;
    s32 s;
    if((R16(0x194)|(R16(0x196)<<16))&(1u<<n)) s=(s16)noise_lvl;
    else {
        s32 p0=v->buf[i], p1=v->buf[i+1], p2=v->buf[i+2], p3=v->buf[i+3];
        float t=fr/4096.0f;
        float a=-0.5f*p0+1.5f*p1-1.5f*p2+0.5f*p3, b=p0-2.5f*p1+2.0f*p2-0.5f*p3, c=-0.5f*p0+0.5f*p2;
        s=(s32)(((a*t+b)*t+c)*t+p1); s=clamp16(s);
    }
    s = (s*v->level)>>15;
    v->counter+=pitch;
    while(v->counter>=0x1000){
        v->counter-=0x1000; v->idx++;
        if(v->idx>=28){ v->idx=0; block_end(n); if(v->on||v->phase) decode_block(v); }
    }
    env_tick(n);
    v->out=s;
    return s;
}
static void key_on(int n){
    voice_t* v=&V[n];
    v->addr=v->start=(u32)R16(n*16+6)*8; v->repeat_set=0;
    v->counter=0; v->idx=0; v->p1=v->p2=0; memset(v->buf,0,sizeof v->buf);
    v->phase=1; v->level=0; v->env_ctr=0; v->on=1; endx&=~(1u<<n);
    decode_block(v);
}
static void key_off(int n){ if(V[n].phase) { V[n].phase=4; V[n].env_ctr=0; } }

static inline s32 vol(u16 r){ return (r&0x8000) ? 0x7fff /* sweep mode: approximated as full */ : (s32)(s16)(u16)(r<<1); }   /* 15-bit volume, x2 */

/* ---- reverb (22.05 kHz, operates on SPU RAM work area) ---- */
static inline s16 rr(u32 off){ u32 a=rev_addr+off; u32 base=(u32)R16(0x1a2)*8; if(a>=SPU_RAM) a=base+(a-SPU_RAM)%(SPU_RAM-base); return *(s16*)&sram[a&(SPU_RAM-2)]; }
static inline void rw(u32 off,s32 v){ u32 a=rev_addr+off; u32 base=(u32)R16(0x1a2)*8; if(a>=SPU_RAM) a=base+(a-SPU_RAM)%(SPU_RAM-base); *(s16*)&sram[a&(SPU_RAM-2)]=clamp16(v); }
#define RV(i) ((s32)(s16)regs[(0x1c0>>1)+(i)])
#define RA(i) ((u32)regs[(0x1c0>>1)+(i)]*8)
static void reverb(s32 inl, s32 inr, s32* outl, s32* outr){
    if(!(R16(0x1aa)&0x80)){ *outl=*outr=0; return; }
    u32 dAPF1=RA(0), dAPF2=RA(1); s32 vIIR=RV(2), vC1=RV(3), vC2=RV(4), vC3=RV(5), vC4=RV(6), vWALL=RV(7), vAPF1=RV(8), vAPF2=RV(9);
    u32 mLS=RA(10), mRS=RA(11), mLC1=RA(12), mRC1=RA(13), mLC2=RA(14), mRC2=RA(15), dLS=RA(16), dRS=RA(17), mLD=RA(18), mRD=RA(19);
    u32 mLC3=RA(20), mRC3=RA(21), mLC4=RA(22), mRC4=RA(23), dLD=RA(24), dRD=RA(25), mLA1=RA(26), mRA1=RA(27), mLA2=RA(28), mRA2=RA(29);
    s32 vLIN=RV(30), vRIN=RV(31);
    s32 Lin=(vLIN*inl)>>15, Rin=(vRIN*inr)>>15;
    rw(mLS, (((Lin + ((rr(dLS)*vWALL)>>15) - rr(mLS-2))*vIIR)>>15) + rr(mLS-2));
    rw(mRS, (((Rin + ((rr(dRS)*vWALL)>>15) - rr(mRS-2))*vIIR)>>15) + rr(mRS-2));
    rw(mLD, (((Lin + ((rr(dRD)*vWALL)>>15) - rr(mLD-2))*vIIR)>>15) + rr(mLD-2));
    rw(mRD, (((Rin + ((rr(dLD)*vWALL)>>15) - rr(mRD-2))*vIIR)>>15) + rr(mRD-2));
    s32 L=((vC1*rr(mLC1))>>15)+((vC2*rr(mLC2))>>15)+((vC3*rr(mLC3))>>15)+((vC4*rr(mLC4))>>15);
    s32 R=((vC1*rr(mRC1))>>15)+((vC2*rr(mRC2))>>15)+((vC3*rr(mRC3))>>15)+((vC4*rr(mRC4))>>15);
    L=L-((vAPF1*rr(mLA1-dAPF1))>>15); rw(mLA1,L); L=((L*vAPF1)>>15)+rr(mLA1-dAPF1);
    R=R-((vAPF1*rr(mRA1-dAPF1))>>15); rw(mRA1,R); R=((R*vAPF1)>>15)+rr(mRA1-dAPF1);
    L=L-((vAPF2*rr(mLA2-dAPF2))>>15); rw(mLA2,L); L=((L*vAPF2)>>15)+rr(mLA2-dAPF2);
    R=R-((vAPF2*rr(mRA2-dAPF2))>>15); rw(mRA2,R); R=((R*vAPF2)>>15)+rr(mRA2-dAPF2);
    *outl=(clamp16(L)*(s32)(s16)R16(0x184))>>15; *outr=(clamp16(R)*(s32)(s16)R16(0x186))>>15;
    u32 base=(u32)R16(0x1a2)*8; rev_addr+=2; if(rev_addr>=SPU_RAM) rev_addr=base; if(rev_addr<base) rev_addr=base;
}

static void gen_sample(void){
    s32 L=0, Rr=0, revL=0, revR=0, prev=0;
    u16 cnt=R16(0x1aa);
    u32 eon=R16(0x198)|(R16(0x19a)<<16);
    /* noise generator */
    { int sh=(cnt>>10)&15, st=((cnt>>8)&3)+4; noise_ctr+=st; if(noise_ctr>=(0x20000>>sh)){ noise_ctr=0; u32 b=((noise_lvl>>15)^(noise_lvl>>12)^(noise_lvl>>11)^(noise_lvl>>10)^1)&1; noise_lvl=((noise_lvl<<1)|b)&0xffff; } }
    for(int n=0;n<24;n++){
        s32 s=voice_sample(n,prev); prev=s;
        s32 l=(s*vol(R16(n*16)))>>15, r=(s*vol(R16(n*16+2)))>>15;
        L+=l; Rr+=r; if(eon&(1u<<n)){ revL+=l; revR+=r; }
    }
    if(!(cnt&0x4000)) L=Rr=0;                          /* mute bit clear = muted */
    { static int dbg=-1; if(dbg<0){ const char* e=getenv("AC3_SPU_SOLO"); dbg=e?atoi(e):0; }   /* 1 = voices only, 2 = XA only */
      if(dbg==2){ L=Rr=revL=revR=0; } if(dbg==1){ s32 a,b; xa_next(&a,&b); goto skip_xa; } }
    s32 xl=0,xr=0; xa_next(&xl,&xr);
    if(!(cnt&1) || cd_muted) xl=xr=0;                  /* CD audio enable */
    xl=(xl*(s32)(s16)R16(0x1b0))>>15; xr=(xr*(s32)(s16)R16(0x1b2))>>15;
    L+=xl; Rr+=xr; if(cnt&4){ revL+=xl; revR+=xr; }
    skip_xa:
    if(!(cnt&0x8000)){ L=Rr=0; }                       /* SPU disabled */
    /* reverb at half rate */
    if(rev_half^=1){ reverb(clamp16(revL),clamp16(revR),&rev_out_l,&rev_out_r); }
    L=(clamp16(L)*vol(R16(0x180)))>>15; Rr=(clamp16(Rr)*vol(R16(0x182)))>>15;
    L+=rev_out_l; Rr+=rev_out_r;
    s16 o[2]={clamp16(L),clamp16(Rr)};
    u32 w=ring_w; ring[(w&(RING-1))*2]=o[0]; ring[(w&(RING-1))*2+1]=o[1]; ring_w=w+1;
    if(wav){ fwrite(o,2,2,wav); wav_frames++; }
}

/* ---- clocking: one sample per 768 CPU cycles (33.8688 MHz / 44100) ---- */
static u64 spu_clock;
void spu_run(u64 now_cycles){
    if(!spu_clock) spu_clock=now_cycles;
    while(now_cycles-spu_clock>=768){ spu_clock+=768; gen_sample(); }
}
int spu_pull(s16* out, int frames){
    int n=0; while(n<frames && ring_r!=ring_w){ u32 r=ring_r; out[n*2]=ring[(r&(RING-1))*2]; out[n*2+1]=ring[(r&(RING-1))*2+1]; ring_r=r+1; n++; }
    return n;
}

/* ---- registers ---- */
u16 spu_read(u32 off){
    off&=0x3fe;
    if(off<0x180 && (off&15)==0xc) return (u16)V[off>>4].level;
    switch(off){
    case 0x19c: return (u16)endx; case 0x19e: return (u16)(endx>>16);
    case 0x1a8: return 0;
    case 0x1ae: { u16 c=R16(0x1aa); return (u16)((c&0x3f)|(irq_flag?0x40:0)|((c&0x20)?0x80:0)); }   /* never busy */
    case 0x1b8: return R16(0x180); case 0x1ba: return R16(0x182);
    }
    if(off>=0x200 && off<0x260){ int n=(off-0x200)>>2; return (off&2)? (u16)(V[n].out) : (u16)V[n].level; }
    return R16(off);
}
void spu_write(u32 off, u16 v){
    off&=0x3fe; R16(off)=v;
    switch(off){
    case 0x188: for(int n=0;n<16;n++) if(v&(1u<<n)) key_on(n); break;
    case 0x18a: for(int n=0;n<8;n++)  if(v&(1u<<n)) key_on(n+16); break;
    case 0x18c: for(int n=0;n<16;n++) if(v&(1u<<n)) key_off(n); break;
    case 0x18e: for(int n=0;n<8;n++)  if(v&(1u<<n)) key_off(n+16); break;
    case 0x19c: case 0x19e: break;
    case 0x1a2: rev_addr=(u32)v*8; break;
    case 0x1a4: irq_addr=(u32)v*8; break;
    case 0x1a6: xfer_addr=(u32)v*8; break;
    case 0x1a8: check_irq(xfer_addr); *(u16*)&sram[xfer_addr&(SPU_RAM-2)]=v; xfer_addr=(xfer_addr+2)&(SPU_RAM-1); break;
    case 0x1aa: if(!(v&0x40)) irq_flag=0; break;
    }
}
void spu_dma_write(u32 word){ for(int k=0;k<2;k++){ u16 h=(u16)(word>>(16*k)); check_irq(xfer_addr); *(u16*)&sram[xfer_addr&(SPU_RAM-2)]=h; xfer_addr=(xfer_addr+2)&(SPU_RAM-1); } }
u32  spu_dma_read(void){ u32 w=*(u16*)&sram[xfer_addr&(SPU_RAM-2)]; xfer_addr=(xfer_addr+2)&(SPU_RAM-1); w|=(u32)*(u16*)&sram[xfer_addr&(SPU_RAM-2)]<<16; xfer_addr=(xfer_addr+2)&(SPU_RAM-1); return w; }

static void wav_close(void){
    if(!wav) return; u32 bytes=wav_frames*4; fseek(wav,4,SEEK_SET); u32 v=36+bytes; fwrite(&v,4,1,wav); fseek(wav,40,SEEK_SET); fwrite(&bytes,4,1,wav); fclose(wav); wav=0;
}
void spu_init(void){
    const char* w=getenv("AC3_WAV");
    if(w&&*w){ wav=fopen(w,"wb"); if(wav){ u8 h[44]={'R','I','F','F',0,0,0,0,'W','A','V','E','f','m','t',' ',16,0,0,0,1,0,2,0,0x44,0xac,0,0,0x10,0xb1,2,0,4,0,16,0,'d','a','t','a',0,0,0,0}; fwrite(h,1,44,wav); atexit(wav_close); } }
}
