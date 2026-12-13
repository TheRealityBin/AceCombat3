/* Radio / voiced-message subtitles for the AC3 recomp.
   Cues are keyed by SPH clip index; playback is detected in the CD-ROM HLE when the
   game starts an XA stream (sector LBA + channel filter), so no game-code hooks are needed. */
#pragma once
#include <stdint.h>
typedef enum { SUBS_OFF=0, SUBS_RADIO=1, SUBS_ALL_VOICE=2 } subs_mode;
typedef struct { uint16_t clip; uint32_t start_ms,end_ms; const char*speaker; const char*text; uint32_t id; } sub_cue;
int  subs_load_pack(const char*tsv_path, int lang_column);      /* returns cue count, <0 on error */
/* custom language pack: TSV "id<TAB>japanese<TAB>translation" (the original line beside its translation);
   replaces the text of matching cues, untranslated lines keep English. returns lines applied */
int  subs_apply_pack(const char*pack_path);
void subs_register_clip(uint16_t clip,uint32_t lba,uint8_t channel,uint8_t kind); /* from SPH at boot */
void subs_set_mode(subs_mode m);
void subs_set_show_names(int on);   /* launcher 'Speaker names'; renderer draws speaker in accent colour + ':' */
int  subs_show_names(void);
/* CD HLE notifications */
void subs_on_xa_start(uint32_t lba,uint8_t channel);
void subs_on_xa_samples(uint32_t samples,uint32_t rate);   /* advances the clip clock */
void subs_on_xa_stop(void);
/* renderer pulls the active cues each frame; each cue word-wraps to at most 3 lines
   (300 px on the 320-wide grid, game font 'text' style, 16 px line height) */
int  subs_active(const sub_cue**out,int max);
