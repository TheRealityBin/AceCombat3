/* Ace Combat 3 recomp — game-build core (see gen_core.c). */
#pragma once
#include <stddef.h>
typedef struct gen_disc gen_disc;
typedef struct gen_bpb gen_bpb;
typedef void (*gen_log_fn)(void* ctx, const char* line);
enum { GEN_DISC_UNKNOWN = 0, GEN_DISC_JP = 1, GEN_DISC_USA = 2 };

void gen_set_log(gen_log_fn f, void* ctx);
const char* gen_error(void);
void gen_mkdirs(const char* path);

int gen_resolve_image(const char* in, char* out, size_t cap);    /* .cue -> its .bin; anything else unchanged */
gen_disc* gen_disc_open(const char* path);                       /* raw 2352-byte-sector image (.bin/.img, or .cue) */
void gen_disc_close(gen_disc* d);
int gen_disc_kind(gen_disc* d);                                  /* GEN_DISC_JP / GEN_DISC_USA / unknown */
int gen_disc_label(gen_disc* d, char* out, size_t cap);          /* boot file from SYSTEM.CNF, e.g. SLPS_020.20 */
unsigned char* gen_disc_file(gen_disc* d, const char* name, unsigned* size);
int gen_disc_file_lba(gen_disc* d, const char* name, unsigned* lba, unsigned* size);   /* where a file starts (sector) */
int gen_disc_raw(gen_disc* d, unsigned lba, unsigned n, unsigned char* out);          /* n raw 2352-byte sectors; returns count read */

gen_bpb* gen_bpb_open(gen_disc* d);
void gen_bpb_close(gen_bpb* b);
unsigned char* gen_bpb_get(gen_bpb* b, const char* path, unsigned* size);

/* recompile one version's main program + overlays into gendir (C sources). datadir holds the root/patch lists. */
int gen_recompile(gen_disc* d, int ver, const char* datadir, const char* gendir);
/* hudfont.fnt from the Japanese disc (optionally also returned in memory) */
int gen_font(gen_disc* d, const char* out_path, unsigned char** fnt, size_t* fntn);
/* English text images: table (lang/text.tsv format) -> .act pack. column NULL = translation/english */
int gen_textpack(const char* table, const char* column, gen_bpb* jp1, gen_bpb* jp2, const unsigned char* fnt, size_t fntn, const char* out, int* problems);
int gen_disc_ident(gen_disc* d, int* kind, int* discno, int* known);
unsigned long long gen_disc_fingerprint(gen_disc* d);

/* raw archive access (model viewer) */
unsigned char* gen_unulz(const unsigned char* d, unsigned n, unsigned* osz);         /* NULL if not ULZ */
int gen_container(const unsigned char* d, unsigned n, unsigned** offs);             /* item count (offs has count+1), 0 if not a container */
int gen_bpb_count(gen_bpb* b);
unsigned char* gen_bpb_entry(gen_bpb* b, int i, unsigned* size);                   /* raw entry i (caller frees) */
