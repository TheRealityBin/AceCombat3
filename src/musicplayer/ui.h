/* AC3 music player UI: a software-drawn HUD-style screen (480x300 logical pixels) using the game's own HUD
   atlas font and title font, loaded from the player's disc. Platform code only blits the framebuffer, feeds
   input and plays audio, so the same drawing can be rendered headlessly for testing. */
#pragma once
#include <stdint.h>
#include "ac3music.h"

#define UI_W 480
#define UI_H 300

enum { UI_STOPPED = 0, UI_PLAYING = 1, UI_PAUSED = 2 };
enum { HIT_NONE = 0, HIT_ROW = 1000, HIT_PREV = 1, HIT_PLAY, HIT_STOP, HIT_NEXT, HIT_LOOP, HIT_SEEK, HIT_VOL,
       HIT_WAV, HIT_FLAC, HIT_ALLWAV, HIT_ALLFLAC, HIT_TAB_ALL, HIT_TAB_BGM, HIT_TAB_MOVIE, HIT_SCROLL, HIT_FOLDER };

typedef struct { int x, y, w, h, id; } ui_rect;

typedef struct {
    uint32_t px[UI_W * UI_H];          /* 0x00RRGGBB */
    /* art from the disc */
    uint8_t* atlas; int aw, ah;        /* HUD atlas: 8x8 HUD font + shapes */
    uint8_t* big; int bw, bh;          /* title font (red, outlined) */
    struct { int x, y, w; } bg[128];   /* title-font glyph boxes */
    uint8_t* tf; int tw, th;           /* menu text font (Japan: BPB 112/6 'text' set; USA: BPB 0/3/5) */
    int tf_y0, tf_pitch, tf_top, tf_base[3];
    struct { int x, y, w; } tg[128];
    /* content */
    ac3_music* m;
    int view[512], nview;              /* track indices shown under the current tab */
    int tab;                           /* 0 all, 1 bgm, 2 movies */
    int sel, playing, scroll;          /* sel/playing are track indices (-1 none) */
    int state, loop; float vol;
    double pos, len;                   /* seconds */
    float spec[24], peak[24]; float lv[2];
    double t;                          /* animation clock (s) */
    char status[160]; float busy;      /* busy < 0: idle; else 0..1 progress of a load/export */
    char outdir[260];
    int hover;
    ui_rect hits[96]; int nhits;
} ui_t;

int  ui_init(ui_t* u, ac3_music* m);                  /* loads the art; 0 on success */
void ui_free(ui_t* u);
void ui_set_tab(ui_t* u, int tab);
void ui_draw(ui_t* u);
int  ui_hit(ui_t* u, int x, int y, int* row);         /* logical coords -> HIT_*; row = track index for HIT_ROW */
int  ui_rows_visible(void);
int  ui_hit_rect(ui_t* u, int id, ui_rect* out);       /* rectangle of a control from the last draw */
/* spectrum from a block of interleaved samples around the play position */
void ui_feed(ui_t* u, const int16_t* pcm, int frames, int chans, double dt);
