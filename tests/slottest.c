/* Harness check of the Windows frame hand-off (post_frame in win32_main.c): three slots that start empty,
   filled through hw_present_frame32_to with grow-and-retry; each posted slot must hold exactly the frame the
   renderer produces. Linked into the Linux harness; runs on every VBlank. */
#include "psx_rt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int hw_present_frame32_to(u32*,size_t,int*,int*);
int gpu_hd_present32(u32,u32,int,int,int,u32**,int*,int*);
extern void (*hw_plat_vblank)(void);
typedef struct { u32* px; size_t cap; int w, h; } slot_t;
static slot_t slots[3]; static int mb_ready=-1, mb_show=-1; static long checked, bad;
static void post_frame_test(void){
    int i=0; while(i==mb_ready || i==mb_show) i++;
    int w,h, r=hw_present_frame32_to(slots[i].px,slots[i].cap,&w,&h);
    if(r<0){ free(slots[i].px); slots[i].cap=(size_t)w*h; slots[i].px=malloc(slots[i].cap*4); r=hw_present_frame32_to(slots[i].px,slots[i].cap,&w,&h); }
    if(r<=0){ bad++; return; }
    slots[i].w=w; slots[i].h=h;
    /* compare with a fresh render into the internal buffer (same state, same output) */
    u32* ref; int rw,rh;
    extern int hd_enabled;
    if(hd_enabled && slots[i].px){ u32 dx,dy; int dw,dh,d24; void hw_disp_info(u32*,u32*,int*,int*,int*); hw_disp_info(&dx,&dy,&dw,&dh,&d24);
        if(gpu_hd_present32(dx,dy,dw,dh,d24,&ref,&rw,&rh)!=1 || rw!=w || rh!=h || memcmp(ref,slots[i].px,(size_t)w*h*4)) bad++; }
    if(!slots[i].px) bad++;
    checked++;
    mb_show=mb_ready; mb_ready=i;   /* presenter takes the previous one */
}
static void report(void){ fprintf(stderr,"[slottest] %ld frames posted, %ld bad\n",checked,bad); }
__attribute__((constructor)) static void init(void){ if(getenv("AC3_SLOTTEST")){ hw_plat_vblank=post_frame_test; atexit(report); } }
