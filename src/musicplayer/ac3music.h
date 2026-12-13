/* Ace Combat 3 music library: finds the game's music streams on the player's own disc images and decodes them.

   All of AC3's music is CD-XA ADPCM audio in ACE.SPB, indexed by ACE.SPH (20-byte header "AC3E", u32 count at
   +16, then 8-byte entries: u32 (flags<<24 | channel<<21 | sectors), u32 sector offset into ACE.SPB).
   flags & 0x0f is the stream type; 0x80 / 0x40 say whether the stream is on Japan disc 1 / disc 2.
     type 3  in-mission music. Seven songs run side by side as XA channels 4, 8, ... 28 (channel field * 4) of
             one long interleaved region; a song lasts until the next type-3 entry on the same channel.
     type 8  movies (STR video with an XA soundtrack on channel 0); the sector field is the movie's length.
   (5 = radio, 9/10/11 = narration and voice, 4 = misc; not music.) */
#pragma once
#include <stdint.h>
#include <stddef.h>

typedef struct gen_disc gen_disc;
typedef struct gen_bpb gen_bpb;

enum { AC3M_MUSIC = 0, AC3M_MOVIE = 1 };

typedef struct {
    int kind;                 /* AC3M_MUSIC / AC3M_MOVIE */
    int disc;                 /* index into ac3_music.disc[] */
    int sph;                  /* entry number in ACE.SPH */
    int number;               /* 1-based number within its kind and version ("BGM 07") */
    int usa;                  /* from the USA disc */
    uint32_t lba, end;        /* raw sector range on the disc */
    int chbyte;               /* XA sub-header channel byte */
    int rate, chans;          /* from the first audio sector */
    double secs;              /* estimate until decoded, then exact (after trimming) */
    int decoded;
    char name[48];            /* "BGM 07" */
    char tag[16];             /* "JP" / "US" */
} ac3_track;

typedef struct {
    gen_disc* disc[4]; gen_bpb* bpb[4]; int ndisc; int usa[4]; char disc_name[4][32];
    ac3_track* t; int nt;
} ac3_music;

typedef void (*ac3m_progress_fn)(void* ctx, int done, int total);

ac3_music* ac3m_open(const char** disc_paths, int n);
void ac3m_close(ac3_music* m);

/* decode a whole track: interleaved int16, *frames per channel; trailing silence trimmed. Caller frees. */
int16_t* ac3m_decode(ac3_music* m, int track, int* frames, int* rate, int* chans, ac3m_progress_fn prog, void* ctx);

/* writers: 0 on success */
int ac3m_write_wav(const char* path, const int16_t* pcm, int frames, int rate, int chans);
typedef struct { const char* title; const char* album; const char* artist; int tracknumber; const char* comment; } ac3m_tags;
int ac3m_write_flac(const char* path, const int16_t* pcm, int frames, int rate, int chans, const ac3m_tags* tags);

/* art from the disc (RGBA8, caller frees): the HUD atlas (256x128) and the big title font (196x88) */
uint8_t* ac3m_load_tim(ac3_music* m, const char* bpb_path, int* w, int* h);              /* first disc that has it */
uint8_t* ac3m_load_tim_disc(ac3_music* m, int disc, const char* bpb_path, int* w, int* h);
