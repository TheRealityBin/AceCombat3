/* PS1 hardware layer for the AC3 recomp: IRQ, DMA, GPU (command processing + VRAM), CD-ROM controller,
   timers, SPU registers, VBlank scheduling. Rendering/audio back-ends hook in later via gpu_* / spu_* calls. */
#include "psx_rt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern int rt_verbose;
void bios_raise_interrupt(cpu_t* c);
extern u32 bios_pad_buf[2], bios_pad_len[2]; extern int bios_pad_started;

/* ---------- virtual time ---------- */
#define CPU_HZ        33868800ull
#define TICK_CYCLES   96          /* cycles charged per PSX_TICK (function entry / loop back-edge) */
#define TICK_BATCH    64
#define VBLANK_CYCLES (CPU_HZ/60)
static u64 now, next_vblank = VBLANK_CYCLES; u64 hw_frames; u64 hw_frame_limit = 0; u64 hw_shot_every = 60;
static u32 i_stat, i_mask;
static void irq(int bit){ i_stat |= 1u<<bit; }
void hw_irq(int bit){ irq(bit); }
u16 spu_read(u32); void spu_write(u32,u16); void spu_dma_write(u32); u32 spu_dma_read(void); void spu_run(u64); void spu_init(void);
void spu_xa_sector(const u8*); void spu_xa_reset(void); void spu_cd_mute(int);

/* ---------- stats ---------- */
static u64 gp0_count[256], gp1_count[64]; static u64 hw_unknown;
u16 vram[512][1024];

/* ---------- GPU ---------- */
static u32 gpustat = 0x14802000u, gp0_buf[16]; static int gp0_n, gp0_need;
u32 gp0_src[16]; static u32 gp0_cur_src;   /* RAM address each packet word came from (0 = CPU port write) */
void gpu_hd_gp0(const u32*,int); void gpu_hd_vram_changed(int,int,int,int,int); void gpu_hd_pre(const u32*); void gpu_hd_sync(void);
int gpu_hd_present32_to(u32,u32,int,int,int,u32*,size_t,u32**,int*,int*);
int gpu_hd_present(u32,u32,int,int,int,u8**,int*,int*); void gpu_hd_init(void);
static int xfer_words, xfer_x, xfer_y, xfer_w, xfer_h, xfer_i;          /* CPU->VRAM */
static int rd_words, rd_x, rd_y, rd_w, rd_h, rd_i;                      /* VRAM->CPU */
static u32 disp_x, disp_y, dma_dir, disp_w=320, disp_h=240, disp_24;
u64 gpu_prims;
static int gp0_len(u32 cmd){
    u32 op=cmd>>24;
    switch(op>>5){
    case 1: { int verts=(op&8)?4:3, tex=(op&4)?1:0, gour=(op&0x10)?1:0; return 1 + verts*(1+tex) + (gour?verts-1:0); }
    case 2: { if(op&8) return -1; int gour=(op&0x10)?1:0; return gour?4:3; }               /* polyline: until terminator */
    case 3: { int tex=(op&4)?1:0; int sz=(op>>3)&3; return 2 + tex + (sz==0?1:0); }
    case 4: return 4; case 5: return 3; case 6: return 3;
    }
    if(op==0x02) return 3;
    return 1;
}
static void vram_put(u16 px){ int x=(xfer_x + xfer_i % xfer_w)&1023, y=(xfer_y + xfer_i / xfer_w)&511; vram[y][x]=px; xfer_i++; }
void gpu_soft_draw(const u32* w,int n);
static void gp0_exec(void){
    u32 op=gp0_buf[0]>>24; gp0_count[op]++;
    if((op>=0x20&&op<0x80)||op==0x80||(op>=0xe1&&op<=0xe6)){ gpu_hd_pre(gp0_buf); gpu_soft_draw(gp0_buf,gp0_n); }
    if((op>=0x20&&op<0x80)||(op>=0xe1&&op<=0xe6)) gpu_hd_gp0(gp0_buf,gp0_n);
    if(op==0x80){ int tx=gp0_buf[2]&1023, ty=(gp0_buf[2]>>16)&511, cw=gp0_buf[3]&0xffff, ch=gp0_buf[3]>>16; gpu_hd_vram_changed(tx,ty,cw?cw:1024,ch?ch:512,0); }
    if((op>>5)==5){ gpu_hd_sync(); xfer_x=gp0_buf[1]&0x3ff; xfer_y=(gp0_buf[1]>>16)&0x1ff; xfer_w=gp0_buf[2]&0xffff; xfer_h=gp0_buf[2]>>16;
        if(!xfer_w) xfer_w=1024; if(!xfer_h) xfer_h=512; xfer_i=0; xfer_words=(xfer_w*xfer_h+1)/2; return; }
    if((op>>5)==6){ rd_x=gp0_buf[1]&0x3ff; rd_y=(gp0_buf[1]>>16)&0x1ff; rd_w=gp0_buf[2]&0xffff; rd_h=gp0_buf[2]>>16;
        if(!rd_w) rd_w=1024; if(!rd_h) rd_h=512; rd_i=0; rd_words=(rd_w*rd_h+1)/2; return; }
    if(op==0x02){ int x=gp0_buf[1]&0x3f0, y=(gp0_buf[1]>>16)&0x1ff, w=((gp0_buf[2]&0x3ff)+15)&~15, h=(gp0_buf[2]>>16)&0x1ff;
        u32 c=gp0_buf[0]; u16 p=(u16)(((c>>3)&31)|(((c>>11)&31)<<5)|(((c>>19)&31)<<10)); gpu_hd_sync();
        for(int j=0;j<h;j++) for(int i=0;i<w;i++) vram[(y+j)&511][(x+i)&1023]=p; gpu_hd_vram_changed(x,y,w,h,1); return; }
    if((op>>5)>=1 && (op>>5)<=4) gpu_prims++;
}
static void gp0_write(u32 v){
    if(xfer_words){ vram_put((u16)v); if(xfer_i < xfer_w*xfer_h) vram_put((u16)(v>>16)); if(--xfer_words==0){ void tex_upload_done(int,int,int,int); tex_upload_done(xfer_x,xfer_y,xfer_w,xfer_h); gpu_hd_vram_changed(xfer_x,xfer_y,xfer_w,xfer_h,0); } return; }
    if(gp0_need==-1){ if((v&0xf000f000u)==0x50005000u){ gp0_need=0; gp0_n=0; } return; }   /* polyline terminator */
    if(gp0_n==0){ gp0_need=gp0_len(v); if(gp0_need==-1){ gp0_count[v>>24]++; gpu_prims++; return; } }
    gp0_src[gp0_n]=gp0_cur_src; gp0_buf[gp0_n++]=v;
    if(gp0_n>=gp0_need){ gp0_exec(); gp0_n=0; }
}
static u32 gpuread(void){
    if(!rd_words) return 0;
    u32 lo, hi; int x,y;
    x=(rd_x+rd_i%rd_w)&1023; y=(rd_y+rd_i/rd_w)&511; lo=vram[y][x]; rd_i++;
    x=(rd_x+rd_i%rd_w)&1023; y=(rd_y+rd_i/rd_w)&511; hi=vram[y][x]; rd_i++;
    rd_words--; return lo|(hi<<16);
}
static void gp1_write(u32 v){
    u32 op=(v>>24)&0x3f; gp1_count[op]++;
    switch(op){
    case 0x00: gpustat=0x14802000u; gp0_n=0; xfer_words=rd_words=0; break;
    case 0x01: gp0_n=0; xfer_words=0; break;
    case 0x03: gpustat=(gpustat&~(1u<<23))|((v&1)<<23); break;
    case 0x04: dma_dir=v&3; gpustat=(gpustat&~(3u<<29))|(dma_dir<<29); break;
    case 0x05: disp_x=v&0x3ff; disp_y=(v>>10)&0x1ff; { void gpu_hd_display(u32,u32,int,int,int); gpu_hd_display(disp_x,disp_y,disp_w,disp_h,disp_24); } break;
    case 0x08: gpustat=(gpustat&~0x7f4000u)|((v&0x3f)<<17)|((v&0x40)<<10);
               { static const u32 hw[4]={256,320,512,640}; disp_w=(v&0x40)?368:hw[v&3]; disp_h=((v&4)&&(v&0x20))?480:240; disp_24=(v>>4)&1; } break;
    }
}
static u32 gpustat_read(void){
    u32 s=gpustat|0x1c000000u;
    if((hw_frames)&1) s|=0x80000000u;
    if(dma_dir==2) s|=1u<<25; if(dma_dir==3 && rd_words) s|=1u<<25;
    return s;
}

/* ---------- CD-ROM ---------- */
static FILE* disc; static u32 disc_sectors;
static u64 cd_lid_until;   /* disc swap: shell reported open until this time */
int hw_swap_disc(const char* bin){
    FILE* f=fopen(bin,"rb"); if(!f) return -1;
    if(disc) fclose(disc); disc=f; fseek(disc,0,SEEK_END); disc_sectors=(u32)(ftell(disc)/2352);
    cd_lid_until=now+CPU_HZ;               /* one second of "shell open", then the new disc spins up */
    return 0;
}
void mdec_init(void);
int hw_open_disc(const char* bin){ mdec_init(); disc=fopen(bin,"rb"); if(!disc) return -1; fseek(disc,0,SEEK_END); disc_sectors=(u32)(ftell(disc)/2352); return 0; }
static u8 cd_index, cd_ie=0x1f, cd_if, cd_stat=0x02, cd_mode, cd_param[16], cd_resp[16], cd_resp_n, cd_resp_i, cd_pn;
static u8 cd_data[2352]; static int cd_data_n, cd_data_i; static u8 cd_sector[2352]; static int cd_sector_ready;
static u32 cd_loc, cd_read_lba; static int cd_reading; static u64 cd_next_read; static u8 cd_filt_file, cd_filt_ch;
typedef struct { u64 at; u8 irq; u8 n; u8 b[10]; } cd_ev; static cd_ev cd_q[8]; static int cd_qn;
void subs_on_xa_start(u32 lba,u8 channel);
static void cd_push(u64 delay,u8 irqn,int n,const u8* b){ if(cd_qn<8){ cd_ev* e=&cd_q[cd_qn++]; e->at=now+delay; e->irq=irqn; e->n=(u8)n; memcpy(e->b,b,n);} }
static u8 bcd(u8 v){ return (u8)(((v/10)<<4)|(v%10)); } static u8 unbcd(u8 v){ return (u8)((v>>4)*10+(v&15)); }
int cd_log=40;
static void cd_command(u8 cmd){
    u8 st=cd_stat; u8 b[10];
    if(now<cd_lid_until){ st=0x10; cd_reading=0; }   /* shell open during a disc swap */
    if(cd_log>0){ cd_log--; fprintf(stderr,"[cd] cmd %02x params %d [%02x %02x %02x]\n",cmd,cd_pn,cd_param[0],cd_param[1],cd_param[2]); }
    #define R1(x) do{ b[0]=(x); cd_push(20000,3,1,b);}while(0)
    switch(cmd){
    case 0x01: R1(st); break;                                                           /* Getstat */
    case 0x02: cd_loc=(unbcd(cd_param[0])*60+unbcd(cd_param[1]))*75+unbcd(cd_param[2]); cd_loc = cd_loc>=150? cd_loc-150:0; R1(st); break;
    case 0x06: case 0x1b: R1(st|0x02); cd_read_lba=cd_loc; cd_reading=1; cd_stat=0x22; cd_next_read=now+ (CPU_HZ/((cd_mode&0x80)?150:75)); break;
    case 0x08: case 0x09: R1(st); cd_reading=0; cd_stat=0x02; b[0]=cd_stat; cd_push(200000,2,1,b); break;   /* Stop/Pause */
    case 0x0a: R1(st); cd_mode=0; cd_reading=0; cd_stat=0x02; b[0]=cd_stat; cd_push(200000,2,1,b); break;  /* Init */
    case 0x0b: case 0x0c: spu_cd_mute(cmd==0x0b); R1(st); break;                        /* Mute/Demute */
    case 0x0d: cd_filt_file=cd_param[0]; cd_filt_ch=cd_param[1]; R1(st); break;         /* Setfilter */
    case 0x0e: cd_mode=cd_param[0]; R1(st); break;                                      /* Setmode */
    case 0x10: { u8 r[8]; memcpy(r,cd_sector+12,8); cd_push(20000,3,8,r); break; }      /* GetlocL */
    case 0x11: { u32 l=cd_read_lba+150; u8 r[8]={1,1,bcd(l/75/60),bcd(l/75%60),bcd(l%75),bcd(l/75/60),bcd(l/75%60),bcd(l%75)}; cd_push(20000,3,8,r); break; }
    case 0x13: { u8 r[3]={st,1,1}; cd_push(20000,3,3,r); break; }                       /* GetTN */
    case 0x14: { u32 l=disc_sectors+150; u8 r[3]={st,bcd(l/75/60),bcd(l/75%60)}; if(cd_param[0]){ r[1]=0; r[2]=2; } cd_push(20000,3,3,r); break; }
    case 0x15: case 0x16: R1(st|0x40); cd_read_lba=cd_loc; b[0]=0x02; cd_push(100000,2,1,b); break;        /* SeekL/P */
    case 0x19: { u8 r[4]={0x97,0x01,0x10,0xc2}; cd_push(20000,3,4,r); break; }          /* Test 0x20: version */
    case 0x1a: { R1(st); u8 r[8]={0x02,0x00,0x20,0x00,'S','C','E','I'}; cd_push(60000,2,8,r); break; } /* GetID */
    case 0x1e: R1(st); b[0]=st; cd_push(300000,2,1,b); break;                           /* ReadTOC */
    default: if(rt_verbose) fprintf(stderr,"[cd] unhandled command %02x\n",cmd); R1(st);
    }
    cd_pn=0;
}
static void cd_update(void){
    if(!cd_if && cd_qn && now>=cd_q[0].at){
        cd_ev e=cd_q[0]; memmove(cd_q,cd_q+1,sizeof(cd_ev)*(--cd_qn));
        memcpy(cd_resp,e.b,e.n); cd_resp_n=e.n; cd_resp_i=0; cd_if=e.irq;
        if(cd_log>0){ cd_log--; fprintf(stderr,"[cd] INT%d resp %d bytes (ie=%02x)\n",e.irq,e.n,cd_ie); }
        if(cd_if & cd_ie) irq(2);
    }
    if(cd_reading && now>=cd_next_read && !cd_if && disc){
        cd_next_read = now + CPU_HZ/((cd_mode&0x80)?150:75);
        fseek(disc,(long)(cd_read_lba)*2352,SEEK_SET);
        if(fread(cd_sector,1,2352,disc)==2352){
            int audio = (cd_sector[18]&0x04) && (cd_sector[18]&0x20);
            if(audio && (cd_mode&0x40)){   /* XA-ADPCM streaming: the SPU plays it, CPU never sees it */
                static u32 last_lba=0xffffffff, last_ch=0xff;
                if(cd_sector[17]==cd_filt_ch){      /* a clip starts when the channel's interleaved run breaks */
                    if(last_ch!=cd_filt_ch || cd_read_lba<=last_lba || cd_read_lba>last_lba+64) subs_on_xa_start(cd_read_lba, cd_filt_ch);
                    last_lba=cd_read_lba; last_ch=cd_filt_ch; }
                if(!(cd_mode&0x08) || (cd_sector[16]==cd_filt_file && cd_sector[17]==cd_filt_ch)) spu_xa_sector(cd_sector);
                cd_read_lba++; return;
            }
            cd_sector_ready=1; cd_read_lba++;
            u8 b=cd_stat; memcpy(cd_resp,&b,1); cd_resp_n=1; cd_resp_i=0; cd_if=1; if(cd_if&cd_ie) irq(2);
        }
    }
}
static u32 cd_read(u32 reg){
    switch(reg){
    case 0: return cd_index | 0x18 | (cd_resp_i<cd_resp_n?0x20:0) | (cd_data_i<cd_data_n?0x40:0);
    case 1: return cd_resp_i<cd_resp_n ? cd_resp[cd_resp_i++] : 0;
    case 2: return cd_data_i<cd_data_n ? cd_data[cd_data_i++] : 0;
    case 3: return (cd_index&1) ? (cd_if|0xe0) : (cd_ie|0xe0);
    }
    return 0;
}
static void cd_write(u32 reg,u8 v){
    if(cd_log>0 && !(reg==0) ){ static int n; if(n++<30) fprintf(stderr,"[cd] w idx%d reg%d = %02x\n",cd_index,reg,v); }
    if(reg==0){ cd_index=v&3; return; }
    switch(cd_index*4+reg){
    case 1: cd_command(v); break;
    case 2: if(cd_pn<16) cd_param[cd_pn++]=v; break;
    case 3: if(v&0x80){ if(cd_sector_ready){ if(cd_mode&0x20){ memcpy(cd_data,cd_sector+12,0x924); cd_data_n=0x924; } else { memcpy(cd_data,cd_sector+24,0x800); cd_data_n=0x800; } cd_data_i=0; cd_sector_ready=0; } }
            else { cd_data_n=cd_data_i=0; } break;
    case 6: cd_ie=v&0x1f; break;
    case 7: cd_if&=~(v&0x1f); if(v&0x40) cd_pn=0; break;
    default: break;
    }
}

/* ---------- MDEC ---------- */
void mdec_cmd_write(u32 v); u32 mdec_data_read(void); u32 mdec_out_available(void); void mdec_ctrl_write(u32 v); u32 mdec_status(void); void mdec_init(void);
static int dma1_pending; static u32 dma1_madr, dma1_words;

/* ---------- DMA ---------- */
static u32 dma_madr[7], dma_bcr[7], dma_chcr[7], dpcr=0x07654321u, dicr;
static void dma_done(int ch){
    dma_chcr[ch] &= ~0x01000000u;
    if(dicr & (1u<<(16+ch))){ dicr |= 1u<<(24+ch); if(dicr&0x00800000u) { dicr|=0x80000000u; irq(3);} }
}
static void dma_run(int ch){
    u32 madr=dma_madr[ch]&0x1ffffc, chcr=dma_chcr[ch], mode=(chcr>>9)&3, to_dev=chcr&1;
    u32 words = mode==0 ? (dma_bcr[ch]&0xffff ? dma_bcr[ch]&0xffff : 0x10000) : (dma_bcr[ch]&0xffff)*(dma_bcr[ch]>>16);
    if(ch==6){ for(u32 i=0;i<words;i++){ u32 a=(madr-4*i)&0x1ffffc; MW32(0x80000000u|a, i==words-1?0x00ffffffu:((a-4)&0x1fffff)); } dma_done(6); return; }
    if(ch==2 && mode==2){ u32 a=madr; int guard=0x100000;
        while(guard--){ u32 h=MR32(0x80000000u|a); u32 n=h>>24; for(u32 i=0;i<n;i++){ gp0_cur_src=0x80000000u|((a+4+4*i)&0x1ffffc); gp0_write(MR32(gp0_cur_src)); } gp0_cur_src=0;
            if(h&0x800000u) break; a=h&0x1ffffc; }
        dma_done(2); return; }
    if(ch==2){ for(u32 i=0;i<words;i++){ u32 a=0x80000000u|((madr+4*i)&0x1ffffc); if(to_dev){ gp0_cur_src=a; gp0_write(MR32(a)); gp0_cur_src=0; } else MW32(a,gpuread()); } dma_done(2); return; }
    if(ch==3){ for(u32 i=0;i<words;i++){ u32 w=0; for(int k=0;k<4;k++) w|=(u32)(cd_data_i<cd_data_n?cd_data[cd_data_i++]:0)<<(8*k); MW32(0x80000000u|((madr+4*i)&0x1ffffc),w);} dma_done(3); return; }
    if(ch==4){ for(u32 i=0;i<words;i++){ u32 a=0x80000000u|((madr+4*i)&0x1ffffc); if(to_dev) spu_dma_write(MR32(a)); else MW32(a,spu_dma_read()); } dma_done(4); return; }
    if(ch==0){ for(u32 i=0;i<words;i++) mdec_cmd_write(MR32(0x80000000u|((madr+4*i)&0x1ffffc))); dma_done(0);
               if(dma1_pending && mdec_out_available()>=dma1_words){ for(u32 i=0;i<dma1_words;i++) MW32(0x80000000u|((dma1_madr+4*i)&0x1ffffc),mdec_data_read()); dma1_pending=0; dma_done(1); }
               return; }
    if(ch==1){ if(mdec_out_available()>=words){ for(u32 i=0;i<words;i++) MW32(0x80000000u|((madr+4*i)&0x1ffffc),mdec_data_read()); dma_done(1); }
               else { dma1_pending=1; dma1_madr=madr; dma1_words=words; }   /* completes when the decode finishes */
               return; }       /* SPU: accepted, audio back-end later */
    dma_done(ch);
}

/* ---------- timers ---------- */
static u32 tmr_mode[3], tmr_target[3]; static u64 tmr_base[3];
static u64 tmr_last_ticks[3];
static u64 timer_ticks(int t){   /* counter ticks since base, by clock source */
    u64 el=now-tmr_base[t];
    if(t==1 && (tmr_mode[1]&0x100)) return el/2150;           /* hblank */
    if(t==2 && (tmr_mode[2]&0x200)) return el/8;              /* sysclk/8 */
    if(t==0 && (tmr_mode[0]&0x100)) return el*2/11;           /* dotclock approx */
    return el;
}
static void timers_update(void){
    for(int t=0;t<3;t++){
        u32 m=tmr_mode[t]; if(!(m&0x30)) continue;              /* no IRQ requested */
        u64 ticks=timer_ticks(t), prev=tmr_last_ticks[t]; tmr_last_ticks[t]=ticks;
        u32 tg = (m&0x10) && tmr_target[t] ? tmr_target[t] : 0x10000;
        if(ticks/ (tg+(tg!=0x10000)) > prev/(tg+(tg!=0x10000))){ tmr_mode[t]|= (tg==0x10000)?0x1000:0x800; irq(4+t); }
    }
}
static u32 timer_value(int t){
    u64 el=now-tmr_base[t]; u32 v;
    if(t==1 && (tmr_mode[1]&0x100)) v=(u32)(el/2150);            /* hblank source */
    else if(t==2 && (tmr_mode[2]&0x200)) v=(u32)(el/8);
    else v=(u32)el;
    if((tmr_mode[t]&8) && tmr_target[t]) v%= (tmr_target[t]+1);
    return v&0xffff;
}

/* ---------- SPU ---------- */
static u16 spu_regs[0x200];

/* ---------- bus ---------- */
static u32 sio_read(u32 p,int size); static void sio_write(u32 p,u32 v); static void sio_update(void);
u32 hw_read(u32 a,int size){
    u32 p=a&0x1fffffff;
    /* polling loops read these: let time pass at register-access granularity so busy-waits and timeouts behave */
    if(p==0x1f801070 || (p>=0x1f801040 && p<0x1f801050) || (p>=0x1f801100 && p<0x1f801130)){ now+=12; sio_update(); }
    if(p>=0x1fc00000 && p<0x1fc80000) return 0;                       /* BIOS ROM not present (HLE) */
    switch(p){
    case 0x1f801070: return i_stat; case 0x1f801074: return i_mask;
    case 0x1f801810: return gpuread(); case 0x1f801814: return gpustat_read();
    case 0x1f801820: return mdec_data_read(); case 0x1f801824: return mdec_status();
    case 0x1f8010f0: return dpcr; case 0x1f8010f4: return dicr;
    }
    if(p>=0x1f801800 && p<0x1f801804) return cd_read(p&3);
    if(p>=0x1f801080 && p<0x1f8010f0){ int ch=(p>>4)&7, r=(p>>2)&3; return r==0?dma_madr[ch]:r==1?dma_bcr[ch]:dma_chcr[ch]; }
    if(p>=0x1f801100 && p<0x1f801130){ int t=(p>>4)&3, r=(p>>2)&3; if(r==1){ u32 m=tmr_mode[t]; tmr_mode[t]&=~0x1800u; return m; } return r==0?timer_value(t):tmr_target[t]; }
    if(p>=0x1f801c00 && p<0x1f802000){ u32 v=spu_read(p-0x1f801c00); if(size==4) v|=(u32)spu_read(p-0x1f801c00+2)<<16; return v; }
    if(p>=0x1f801040 && p<0x1f801050) return sio_read(p,size);
    if(rt_verbose && hw_unknown++<20) fprintf(stderr,"[hw] read%d %08x\n",size*8,a);
    return 0;
}
void hw_write(u32 a,u32 v,int size){
    u32 p=a&0x1fffffff;
    switch(p){
    case 0x1f801070: i_stat&=v; return; case 0x1f801074: i_mask=v; return;
    case 0x1f801810: gp0_write(v); return; case 0x1f801814: gp1_write(v); return;
    case 0x1f801820: mdec_cmd_write(v); return; case 0x1f801824: mdec_ctrl_write(v); return;
    case 0x1f8010f0: dpcr=v; return;
    case 0x1f8010f4: dicr=(dicr&0xff000000u&~(v&0x7f000000u))|(v&0x00ffffffu); if(!(dicr&0x7f000000u)) dicr&=~0x80000000u; return;
    }
    if(p>=0x1f801800 && p<0x1f801804){ cd_write(p&3,(u8)v); return; }
    if(p>=0x1f801080 && p<0x1f8010f0){ int ch=(p>>4)&7, r=(p>>2)&3;
        if(r==0) dma_madr[ch]=v; else if(r==1) dma_bcr[ch]=v; else { dma_chcr[ch]=v; if(v&0x01000000u) dma_run(ch); } return; }
    if(p>=0x1f801100 && p<0x1f801130){ int t=(p>>4)&3, r=(p>>2)&3; if(r==0) tmr_base[t]=now; else if(r==1){ tmr_mode[t]=(v&0x3ff)|0x400; tmr_base[t]=now; tmr_last_ticks[t]=0; } else tmr_target[t]=v&0xffff; return; }
    if(p>=0x1f801c00 && p<0x1f802000){ spu_write(p-0x1f801c00,(u16)v); if(size==4) spu_write(p-0x1f801c00+2,(u16)(v>>16)); return; }
    if(p>=0x1f801040 && p<0x1f801050){ sio_write(p,v); return; }
    if(p>=0x1f801000 && p<0x1f801070) return;                          /* memory control: ignore */
    if(p==0x1ffe0130) return;                                           /* cache control */
    if(rt_verbose && hw_unknown++<20) fprintf(stderr,"[hw] write%d %08x = %08x\n",size*8,a,v);
}

/* ---------- pad input ---------- */
/* PS1 digital pad: 16 active-low bits. Script: AC3_INPUT="600=START;606=;700=CIRCLE;704=" (held until next entry) */
u16 pad_buttons;             /* active-high bitmask, set by the platform layer or the script */
void (*hw_plat_vblank)(void);   /* platform layer: present + input + pacing, called once per VBlank */
/* the picture the TV would show now, RGB888: hi-res/widescreen when enabled, else native resolution */
int hw_present_frame(u8** rgb,int* w,int* h){
    if(gpu_hd_present(disp_x,disp_y,(int)disp_w,(int)disp_h,(int)disp_24,rgb,w,h)) return 1;
    static u8 buf[640*480*3]; int W=(int)disp_w, H=(int)disp_h; if(W>640) W=640; if(H>480) H=480;
    for(int y=0;y<H;y++) for(int x=0;x<W;x++){ u8* o=buf+((size_t)y*W+x)*3;
        if(disp_24){ const u8* row=(const u8*)&vram[(disp_y+y)&511][0]; u32 off=disp_x*2+x*3; o[0]=row[off%2048]; o[1]=row[(off+1)%2048]; o[2]=row[(off+2)%2048]; }
        else { u16 v=vram[(disp_y+y)&511][(disp_x+x)&1023]; o[0]=(u8)((v&31)<<3|(v&31)>>2); o[1]=(u8)(((v>>5)&31)<<3|((v>>5)&31)>>2); o[2]=(u8)(((v>>10)&31)<<3|((v>>10)&31)>>2); } }
    { void subs_overlay(u8*,int,int,int,float); subs_overlay(buf,W,H,1,0); }
    *rgb=buf; *w=W; *h=H; return 1;
}
void hw_disp_info(u32* x,u32* y,int* w,int* h,int* d24){ *x=disp_x; *y=disp_y; *w=(int)disp_w; *h=(int)disp_h; *d24=(int)disp_24; }
/* same, as 0x00RRGGBB pixels written into dst (the Windows presenter); -1 = dst too small (w/h set) */
int hw_present_frame32_to(u32* dst,size_t cap_px,int* w,int* h){
    u32* px;
    int r=gpu_hd_present32_to(disp_x,disp_y,(int)disp_w,(int)disp_h,(int)disp_24,dst,cap_px,&px,w,h);
    if(r) return r;
    u8* rgb; int W,H; hw_present_frame(&rgb,&W,&H); *w=W; *h=H;
    if(!dst || (size_t)W*H>cap_px) return -1;
    for(int i=0;i<W*H;i++) dst[i]=((u32)rgb[i*3]<<16)|((u32)rgb[i*3+1]<<8)|rgb[i*3+2];
    return 1;
}
static struct { u64 frame; u16 bits; } pad_script[256]; static int pad_script_n, pad_script_i;
static u16 pad_name(const char* s,int n){
    static const char* names[16]={"SELECT","L3","R3","START","UP","RIGHT","DOWN","LEFT","L2","R2","L1","R1","TRIANGLE","CIRCLE","CROSS","SQUARE"};
    for(int i=0;i<16;i++) if((int)strlen(names[i])==n && !strncmp(names[i],s,n)) return (u16)(1u<<i);
    return 0;
}
void pad_load_script(const char* sc){
    pad_script_n=0; if(!sc) return;
    while(*sc && pad_script_n<256){
        char* e; u64 f=strtoull(sc,&e,10); if(*e!='=') break; sc=e+1; u16 bits=0;
        while(*sc && *sc!=';'){ const char* t=sc; while(*sc && *sc!='+' && *sc!=';') sc++; bits|=pad_name(t,(int)(sc-t)); if(*sc=='+') sc++; }
        pad_script[pad_script_n].frame=f; pad_script[pad_script_n].bits=bits; pad_script_n++;
        if(*sc==';') sc++;
    }
}
static void pad_update(void){
    while(pad_script_i<pad_script_n && hw_frames>=pad_script[pad_script_i].frame){ pad_buttons=pad_script[pad_script_i].bits; pad_script_i++; }
}

/* ---------- SIO0: controller port (digital pad on port 1) ---------- */
static u16 sio_ctrl, sio_mode, sio_baud; static u32 sio_stat=0x5; static u8 sio_rx; static int sio_rx_full, sio_step, sio_dev; static u64 sio_ack_at; static int sio_ack_pending;
u64 sio_bytes;
static void sio_tx(u8 v){
    u8 r=0xff; int ack=0; sio_bytes++;
    int port=(sio_ctrl>>13)&1;
    if(!(sio_ctrl&2) || port==1){ r=0xff; ack=0; }
    else {
        if(sio_step==0){ sio_dev = v; }
        if(sio_dev==0x01){                    /* controller */
            u16 bits=(u16)~pad_buttons;
            switch(sio_step){ case 0: r=0xff; ack=1; break; case 1: r=0x41; ack=(v==0x42); break; case 2: r=0x5a; ack=1; break;
                              case 3: r=(u8)bits; ack=1; break; case 4: r=(u8)(bits>>8); ack=0; break; default: r=0xff; ack=0; }
        } else { r=0xff; ack=0; }             /* memory card (0x81) / nothing: no device */
        sio_step++;
    }
    sio_rx=r; sio_rx_full=1;
    if(ack){ sio_ack_pending=1; sio_ack_at=now+ 340; }        /* /ACK pulse ~10us after the byte */
}
static int sio_log=0;
int sio_log_set(int n){ sio_log=n; return 0; }
static u32 sio_read(u32 p,int size){
    if(sio_log>0){ sio_log--; fprintf(stderr,"[sio] r%d %08x\n",size*8,p); }
    switch(p){
    case 0x1f801040: { u32 v=sio_rx_full?sio_rx:0xff; sio_rx_full=0; if(size>1) v|=0xffffff00u; return v; }
    case 0x1f801044: return sio_stat | (sio_rx_full?2:0) | 5;
    case 0x1f801048: return sio_mode; case 0x1f80104a: return sio_ctrl; case 0x1f80104e: return sio_baud;
    }
    return 0;
}
static void sio_write(u32 p,u32 v){
    if(sio_log>0){ sio_log--; fprintf(stderr,"[sio] w %08x = %04x (step %d)\n",p,v,sio_step); }
    switch(p){
    case 0x1f801040: sio_tx((u8)v); break;
    case 0x1f801048: sio_mode=(u16)v; break;
    case 0x1f80104a: sio_ctrl=(u16)v;
        if(v&0x10) sio_stat&=~(1u<<9);                       /* acknowledge IRQ */
        if(v&0x40){ sio_ctrl=0; sio_stat=0x5; sio_step=0; sio_rx_full=0; }
        if(!(v&2)){ sio_step=0; }                             /* deselect ends the transaction */
        break;
    case 0x1f80104e: sio_baud=(u16)v; break;
    }
}
static void sio_update(void){
    if(sio_ack_pending && now>=sio_ack_at){ sio_ack_pending=0; sio_stat|=1u<<9; if(sio_ctrl&0x1000) irq(7); }
}

/* ---------- scheduler ---------- */
void hw_report(void);
#define PROF 4096
u64 irq_delivered;
static u32 prof_pc[PROF]; static u64 prof_n[PROF];
void psx_service(cpu_t* c,u32 pc){
    { u32 h=(pc>>2)&(PROF-1); prof_pc[h]=pc; prof_n[h]++; }
    c->budget=TICK_BATCH; now += (u64)TICK_BATCH*TICK_CYCLES; c->cycles=now;
    cd_update(); sio_update(); timers_update(); spu_run(now);
    if(now>=next_vblank){
        next_vblank += VBLANK_CYCLES; hw_frames++; pgxp_epoch++; irq(0);
        pad_update();
        { static int armed=0; extern u64 hw_frames; if(hw_frames==650 && !armed){ armed=1; extern int sio_log_set(int); sio_log_set(80); } }
        { static long tf=-2; extern int rt_trace; if(tf==-2){ const char* e=getenv("AC3_TRACE_FRAME"); tf=e?atol(e):-1; } if(tf>=0 && hw_frames==(u64)tf) rt_trace=4000; }
        if(bios_pad_started) for(int p=0;p<2;p++) if(bios_pad_buf[p]){ u16 bits = p? 0 : (u16)~pad_buttons; MW8(bios_pad_buf[p],p?0xff:0x00); MW8(bios_pad_buf[p]+1,0x41); MW8(bios_pad_buf[p]+2,(u8)bits); MW8(bios_pad_buf[p]+3,(u8)(bits>>8)); }
        { static int hdi; if(!hdi){ hdi=1; gpu_hd_init(); spu_init(); const char* e=getenv("AC3_SHOT_EVERY"); if(e) hw_shot_every=strtoull(e,0,10); } }
        { static long sf=-2; if(sf==-2){ const char* e=getenv("AC3_SHOT_FROM"); sf=e?atol(e):0; if(sf) hw_shot_every=0; } if(sf>0 && (long)hw_frames==sf){ const char* e=getenv("AC3_SHOT_EVERY"); hw_shot_every=e?strtoull(e,0,10):1; } }
        { extern void (*hw_plat_vblank)(void); if(hw_plat_vblank) hw_plat_vblank(); }
        if(hw_shot_every && hw_frames%hw_shot_every==0){ u8* hrgb; int hw_,hh_; if(gpu_hd_present(disp_x,disp_y,disp_w,disp_h,disp_24,&hrgb,&hw_,&hh_)){
            char fn[64]; snprintf(fn,sizeof fn,"hd_%05llu.ppm",(unsigned long long)hw_frames); FILE* f=fopen(fn,"wb"); if(f){ fprintf(f,"P6 %d %d 255\n",hw_,hh_); fwrite(hrgb,1,(size_t)hw_*hh_*3,f); fclose(f);} } }
        if(hw_shot_every && hw_frames%hw_shot_every==0){ char fn[64]; snprintf(fn,sizeof fn,"shot_%05llu.ppm",(unsigned long long)hw_frames); FILE* f=fopen(fn,"wb");
            if(f){ fprintf(f,"P6 %u %u 255\n",disp_w,disp_h); for(u32 y=0;y<disp_h;y++) for(u32 x=0;x<disp_w;x++){ u8 rgb[3];
                if(disp_24){ const u8* row=(const u8*)&vram[(disp_y+y)&511][0]; u32 o=disp_x*2+x*3; rgb[0]=row[o%2048]; rgb[1]=row[(o+1)%2048]; rgb[2]=row[(o+2)%2048]; }
                else { u16 v=vram[(disp_y+y)&511][(disp_x+x)&1023]; rgb[0]=(u8)((v&31)<<3); rgb[1]=(u8)(((v>>5)&31)<<3); rgb[2]=(u8)(((v>>10)&31)<<3); }
                fwrite(rgb,1,3,f);} fclose(f);} }
        { static long de=-2; if(de==-2){ const char* e=getenv("AC3_DUMP_EVERY"); de=e?atol(e):0; }
          if(de>0 && hw_frames%de==0){ char fn[64]; snprintf(fn,sizeof fn,"ram_%05llu.bin",(unsigned long long)hw_frames); FILE* f=fopen(fn,"wb"); if(f){ fwrite(psx_ram,1,0x200000,f); fclose(f);} } }
        if(hw_frame_limit && hw_frames>=hw_frame_limit){ hw_report(); exit(0); }
    }
    if((i_stat&i_mask) && (c->cop0[12]&0x401)==0x401){ irq_delivered++; bios_raise_interrupt(c); }
}

extern u32 bios_hook_buf, bios_intrp[4];
void hw_report(void){
    { extern u64 hd_flushes, hd_immediate; extern int hd_enabled; if(hd_enabled){ extern double hd_draw_ms; fprintf(stderr,"[hd] flushes %llu, immediate %llu, drawing %.0f ms\n",(unsigned long long)hd_flushes,(unsigned long long)hd_immediate,hd_draw_ms); } }
    { extern u32 xa_underruns, xa_sectors; fprintf(stderr,"[spu] xa sectors %u, underruns %u\n",xa_sectors,xa_underruns); }
    { extern u64 hd_vtx_tagged, hd_vtx_untagged, hd_prims; extern int hd_enabled; if(hd_enabled) fprintf(stderr,"[hd] prims %llu, vertices from GTE %llu, 2D %llu\n",(unsigned long long)hd_prims,(unsigned long long)hd_vtx_tagged,(unsigned long long)hd_vtx_untagged); { extern void gpu_hd_sites(void); if(hd_enabled) gpu_hd_sites(); } }
    fprintf(stderr,"\n=== hw report: %llu frames, %.2f s virtual, %llu primitives ===\n",(unsigned long long)hw_frames,(double)now/CPU_HZ,(unsigned long long)gpu_prims);
    fprintf(stderr,"GP0:"); for(int i=0;i<256;i++) if(gp0_count[i]) fprintf(stderr," %02x:%llu",i,(unsigned long long)gp0_count[i]); fprintf(stderr,"\n");
    { int idx[8]={0}; for(int k=0;k<8;k++){ u64 best=0; for(int i=0;i<PROF;i++){ int used=0; for(int j=0;j<k;j++) if(idx[j]==i) used=1; if(!used && prof_n[i]>best){best=prof_n[i]; idx[k]=i;} } }
      fprintf(stderr,"hot:"); for(int k=0;k<8;k++) fprintf(stderr," %08x(%llu)",prof_pc[idx[k]],(unsigned long long)prof_n[idx[k]]); fprintf(stderr,"\n"); }
    fprintf(stderr,"sio bytes %llu\n",(unsigned long long)sio_bytes);
    fprintf(stderr,"pad: started=%d buf0=%08x len=%u buf1=%08x bytes=%02x %02x %02x %02x\n",bios_pad_started,bios_pad_buf[0],bios_pad_len[0],bios_pad_buf[1],bios_pad_buf[0]?MR8(bios_pad_buf[0]):0,bios_pad_buf[0]?MR8(bios_pad_buf[0]+1):0,bios_pad_buf[0]?MR8(bios_pad_buf[0]+2):0,bios_pad_buf[0]?MR8(bios_pad_buf[0]+3):0);
    fprintf(stderr,"irq: i_stat=%03x i_mask=%03x hook=%08x intrp=%08x/%08x/%08x/%08x delivered=%llu\n",i_stat,i_mask,bios_hook_buf,bios_intrp[0],bios_intrp[1],bios_intrp[2],bios_intrp[3],(unsigned long long)irq_delivered);
    fprintf(stderr,"display %ux%u start %u,%u  cd lba %u reading=%d mode=%02x\n",disp_w,disp_h,disp_x,disp_y,cd_read_lba,cd_reading,cd_mode);
    { extern u8 psx_ram[]; FILE* r=fopen("ram.bin","wb"); if(r){ fwrite(psx_ram,1,0x200000,r); fclose(r);} }
    FILE* f=fopen("vram.ppm","wb"); if(f){ fprintf(f,"P6 1024 512 255\n"); for(int y=0;y<512;y++) for(int x=0;x<1024;x++){ u16 v=vram[y][x]; u8 rgb[3]={(u8)((v&31)<<3),(u8)(((v>>5)&31)<<3),(u8)(((v>>10)&31)<<3)}; fwrite(rgb,1,3,f);} fclose(f); fprintf(stderr,"wrote vram.ppm\n"); }
}
