/* Headless boot harness: load the JP main program, attach the disc image, run N virtual frames. */
#include "psx_rt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef GAME_US
#define T(x) us##x
#define O1(x) uso1##x
#define O2(x) uso2##x
#define DISC_TAG "usa"
#else
#define T(x) jp##x
#define O1(x) jpo1##x
#define O2(x) jpo2##x
#define DISC_TAG "jp1"
#endif
extern const psx_func_entry T(_table)[]; extern const unsigned T(_table_count);
extern const psx_func_entry O1(_table)[]; extern const unsigned O1(_table_count); extern const u32 O1(_probes)[][2]; extern const unsigned O1(_probe_count);
extern const psx_func_entry O2(_table)[]; extern const unsigned O2(_table_count); extern const u32 O2(_probes)[][2]; extern const unsigned O2(_probe_count);
void rt_register_overlay(const psx_func_entry*,unsigned,const u32 (*)[2],unsigned);
void rt_register_table(const psx_func_entry*,unsigned); int rt_load_exe(cpu_t*,const char*); int hw_open_disc(const char*);
extern u64 hw_frame_limit; void hw_report(void); extern u64 interp_steps, gte_ops;
static cpu_t cpu;
int main(int argc,char**argv){
    if(argc<3){ fprintf(stderr,"usage: %s ACE3.BIN disc.bin [frames]\n",argv[0]); return 1; }
    hw_frame_limit = argc>3 ? strtoull(argv[3],0,0) : 300;
    { void pad_load_script(const char*); pad_load_script(getenv("AC3_INPUT")); }
    rt_register_table(T(_table),T(_table_count));
    rt_register_overlay(O1(_table),O1(_table_count),O1(_probes),O1(_probe_count));
    rt_register_overlay(O2(_table),O2(_table_count),O2(_probes),O2(_probe_count));
    if(!strcmp(argv[1],"-")){   /* load the main program straight from the disc image, as the PC build does */
        u8* iso_read(FILE*,const char*,u32*); u8* psy_to_exe(const u8*,u32,u32*); int rt_load_exe_mem(cpu_t*,const u8*,u32);
        FILE* f=fopen(argv[2],"rb"); u32 sz=0;
#ifdef GAME_US
        u8* p= f? iso_read(f,"ACE.BIN",&sz) : 0; u8* e= p? psy_to_exe(p,sz,&sz) : 0;
#else
        u8* e= f? iso_read(f,"ACE3.BIN",&sz) : 0;
#endif
        if(f) fclose(f);
        if(!e || rt_load_exe_mem(&cpu,e,sz) || hw_open_disc(argv[2])){ fprintf(stderr,"load from disc failed\n"); return 1; }
        fprintf(stderr,"[boot] main program loaded from disc (%u bytes)\n",sz);
    } else
    if(rt_load_exe(&cpu,argv[1])||hw_open_disc(argv[2])){ fprintf(stderr,"load failed\n"); return 1; }
    { void subs_runtime_init(const char*); subs_runtime_init(DISC_TAG); }
    cpu.r[31]=0xdeadbeef;
    psx_call(&cpu,cpu.pc);
    fprintf(stderr,"main returned. interp steps %llu gte ops %llu\n",(unsigned long long)interp_steps,(unsigned long long)gte_ops);
    hw_report(); return 0;
}
