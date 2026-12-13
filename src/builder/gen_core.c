/* Ace Combat 3 recomp — game-build core, in portable C (no Python needed on the player's PC).
   Reads the player's own disc images and produces, on their machine:
     - the recompiled game code (C sources, identical to recomp/discover.py + recomp/recompile.py),
     - hudfont.fnt (identical to tools/font_from_disc.py),
     - text_en.act, the English text images (identical to tools/textpack.py).
   Nothing from the game is stored in this program. */
#include "gen_core.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>
#include <errno.h>
#ifdef _WIN32
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#define MKDIR(p) mkdir(p, 0755)
#endif

typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32; typedef int s32;
typedef unsigned long long u64;

static gen_log_fn g_log; static void* g_log_ctx; static char g_err[512];
void gen_set_log(gen_log_fn f, void* ctx){ g_log = f; g_log_ctx = ctx; }
const char* gen_error(void){ return g_err; }
static void logf_(const char* fmt, ...){ char b[1024]; va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap); if (g_log) g_log(g_log_ctx, b); }
static int fail(const char* fmt, ...){ va_list ap; va_start(ap, fmt); vsnprintf(g_err, sizeof g_err, fmt, ap); va_end(ap); logf_("ERROR: %s", g_err); return -1; }
static void* xmalloc(size_t n){ void* p = malloc(n ? n : 1); if (!p) { fprintf(stderr, "out of memory\n"); exit(1); } return p; }
static void* xcalloc(size_t n, size_t s){ void* p = calloc(n ? n : 1, s ? s : 1); if (!p) { fprintf(stderr, "out of memory\n"); exit(1); } return p; }
static void* xrealloc(void* p, size_t n){ p = realloc(p, n ? n : 1); if (!p) { fprintf(stderr, "out of memory\n"); exit(1); } return p; }
static u32 rd32(const u8* p){ return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static u16 rd16(const u8* p){ return (u16)(p[0] | p[1] << 8); }

/* ---------------------------------------------------------------- growable text buffer */
typedef struct { char* s; size_t n, cap; } sbuf;
static void sb_put(sbuf* b, const char* s, size_t n){ if (b->n + n + 1 > b->cap) { b->cap = (b->n + n + 1) * 2; b->s = xrealloc(b->s, b->cap); } memcpy(b->s + b->n, s, n); b->n += n; b->s[b->n] = 0; }
static void sb_puts(sbuf* b, const char* s){ sb_put(b, s, strlen(s)); }
static void sb_printf(sbuf* b, const char* fmt, ...){ char t[4096]; va_list ap; va_start(ap, fmt); int n = vsnprintf(t, sizeof t, fmt, ap); va_end(ap);
    if (n < (int)sizeof t) sb_put(b, t, n); else { char* big = xmalloc(n + 1); va_start(ap, fmt); vsnprintf(big, n + 1, fmt, ap); va_end(ap); sb_put(b, big, n); free(big); } }
static int write_file(const char* path, const void* d, size_t n){ FILE* f = fopen(path, "wb"); if (!f) return fail("cannot write %s", path); size_t w = fwrite(d, 1, n, f); fclose(f); return w == n ? 0 : fail("short write %s", path); }
static u8* read_file(const char* path, size_t* n){ FILE* f = fopen(path, "rb"); if (!f) return 0; fseek(f, 0, SEEK_END); long s = ftell(f); fseek(f, 0, SEEK_SET);
    u8* d = xmalloc(s + 1); *n = fread(d, 1, s, f); d[*n] = 0; fclose(f); return d; }
void gen_mkdirs(const char* path){ char t[1024]; snprintf(t, sizeof t, "%s", path);
    for (char* p = t + 1; *p; p++) if (*p == '/' || *p == '\\') { char c = *p; *p = 0; MKDIR(t); *p = c; }
    MKDIR(t); }

/* ---------------------------------------------------------------- disc image (raw MODE2/2352 .bin, or .cue) */
typedef struct { char path[128]; u32 lba, size; } isofile;
struct gen_disc { FILE* f; isofile* files; int nfiles, cap; };
#define SEC 2352
static int sec_data(gen_disc* d, u32 lba, u8* out){
#ifdef _WIN32
    if (_fseeki64(d->f, (long long)lba * SEC + 24, SEEK_SET)) return -1;
#else
    if (fseeko(d->f, (off_t)lba * SEC + 24, SEEK_SET)) return -1;
#endif
    return fread(out, 1, 2048, d->f) == 2048 ? 0 : -1; }
static u8* disc_read(gen_disc* d, u32 lba, u32 size){ u8* o = xcalloc(size + 2048, 1);
    for (u32 i = 0; i * 2048 < size; i++) if (sec_data(d, lba + i, o + i * 2048)) { free(o); return 0; }
    return o; }
static void walk(gen_disc* d, u32 lba, u32 size, const char* path, int depth){
    if (depth > 16) return;
    u8* buf = disc_read(d, lba, size); if (!buf) return;
    u32 i = 0;
    while (i < size) {
        u8 l = buf[i];
        if (!l) { i = (i / 2048 + 1) * 2048; continue; }
        u32 el = rd32(buf + i + 2), es = rd32(buf + i + 10); u8 fl = buf[i + 25], nl = buf[i + 32];
        if (!(nl == 1 && (buf[i + 33] == 0 || buf[i + 33] == 1))) {
            char name[64]; int k = 0; for (; k < nl && k < 63 && buf[i + 33 + k] != ';'; k++) name[k] = buf[i + 33 + k]; name[k] = 0;
            char p[128]; snprintf(p, sizeof p, "%s/%s", path, name);
            if (fl & 2) walk(d, el, es, p, depth + 1);
            else { if (d->nfiles == d->cap) { d->cap = d->cap ? d->cap * 2 : 64; d->files = xrealloc(d->files, d->cap * sizeof(isofile)); }
                isofile* e = &d->files[d->nfiles++]; snprintf(e->path, sizeof e->path, "%s", p + 1); e->lba = el; e->size = es;
                for (char* q = e->path; *q; q++) if (*q >= 'a' && *q <= 'z') *q -= 32; }
        }
        i += l;
    }
    free(buf);
}
/* a .cue sheet points at its .bin (first FILE line) */
int gen_resolve_image(const char* in, char* out, size_t cap){
    size_t n = strlen(in); snprintf(out, cap, "%s", in);
    if (n < 4 || (strcmp(in + n - 4, ".cue") && strcmp(in + n - 4, ".CUE") && strcmp(in + n - 4, ".Cue"))) return 0;
    FILE* f = fopen(in, "r"); if (!f) return -1; char ln[1024]; int ok = -1;
    while (fgets(ln, sizeof ln, f)) { char* q = strstr(ln, "FILE \""); if (!q) continue; q += 6; char* e = strchr(q, '"'); if (!e) continue; *e = 0;
        if (q[0] == '/' || q[0] == '\\' || strchr(q, ':')) snprintf(out, cap, "%s", q);
        else { char dir[1024]; snprintf(dir, sizeof dir, "%s", in); char* s1 = strrchr(dir, '/'); char* s2 = strrchr(dir, '\\'); char* s = s1 > s2 ? s1 : s2;
            if (s) { s[1] = 0; snprintf(out, cap, "%s%s", dir, q); } else snprintf(out, cap, "%s", q); }
        ok = 0; break; }
    fclose(f); return ok;
}
gen_disc* gen_disc_open(const char* path){
    char real[1024]; if (gen_resolve_image(path, real, sizeof real)) { fail("cannot read cue sheet %s", path); return 0; }
    FILE* f = fopen(real, "rb"); if (!f) { fail("cannot open %s", real); return 0; }
    gen_disc* d = xcalloc(1, sizeof *d); d->f = f; u8 pvd[2048];
    if (sec_data(d, 16, pvd) || memcmp(pvd + 1, "CD001", 5)) { fclose(f); free(d); fail("%s is not a raw (2352-byte sector) PlayStation disc image", real); return 0; }
    walk(d, rd32(pvd + 156 + 2), rd32(pvd + 156 + 10), "", 0);
    return d;
}
void gen_disc_close(gen_disc* d){ if (!d) return; fclose(d->f); free(d->files); free(d); }
static isofile* disc_find(gen_disc* d, const char* name){ for (int i = 0; i < d->nfiles; i++) if (!strcmp(d->files[i].path, name)) return &d->files[i]; return 0; }
u8* gen_disc_file(gen_disc* d, const char* name, u32* size){ isofile* e = disc_find(d, name); if (!e) return 0; if (size) *size = e->size; return disc_read(d, e->lba, e->size); }
int gen_disc_file_lba(gen_disc* d, const char* name, u32* lba, u32* size){ isofile* e = disc_find(d, name); if (!e) return -1; if (lba) *lba = e->lba; if (size) *size = e->size; return 0; }
/* n raw 2352-byte sectors from lba (for XA audio); returns how many were read */
int gen_disc_raw(gen_disc* d, u32 lba, u32 n, u8* out){
#ifdef _WIN32
    if (_fseeki64(d->f, (long long)lba * SEC, SEEK_SET)) return 0;
#else
    if (fseeko(d->f, (off_t)lba * SEC, SEEK_SET)) return 0;
#endif
    return (int)(fread(out, SEC, n, d->f)); }
int gen_disc_kind(gen_disc* d){
    if (disc_find(d, "ACE3.BIN")) return disc_find(d, "ACE.BPH") ? GEN_DISC_JP : GEN_DISC_UNKNOWN;
    if (disc_find(d, "ACE.BIN")) return GEN_DISC_USA;
    return GEN_DISC_UNKNOWN;
}
int gen_disc_label(gen_disc* d, char* out, size_t cap){   /* SYSTEM.CNF boot line, e.g. "cdrom:\SLPS_020.20;1" */
    u32 n; u8* s = gen_disc_file(d, "SYSTEM.CNF", &n); out[0] = 0; if (!s) return -1;
    char* b = strstr((char*)s, "BOOT"); if (b) { char* q = strstr(b, "cdrom:"); b = q ? q + 6 : 0; if (b) { while (*b == '\\' || *b == '/') b++; size_t k = 0; while (b[k] && b[k] != ';' && b[k] != '\r' && b[k] != '\n' && k + 1 < cap) { out[k] = b[k]; k++; } out[k] = 0; } }
    free(s); return 0;
}

/* ---------------------------------------------------------------- ACE.BPB archive, ULZ, containers */
static u8* bpb_entry(gen_disc* d, int i, u32* size){
    u32 bn; u8* bph = gen_disc_file(d, "ACE.BPH", &bn); isofile* bpb = disc_find(d, "ACE.BPB");
    if (!bph || !bpb || 20 + 8 * i + 8 > (int)bn) { free(bph); return 0; }
    u32 s = rd32(bph + 20 + 8 * i), o = rd32(bph + 24 + 8 * i); free(bph);
    *size = (s & 0x1fffffff) * 4; return disc_read(d, bpb->lba + o, *size);   /* o is in sectors */
}
static u8* unulz(const u8* d, u32 n, u32* osz_out){
    if (n < 16 || memcmp(d, "Ulz\x1a", 4)) return 0;
    u32 h1 = rd32(d + 4), h2 = rd32(d + 8), h3 = rd32(d + 12);
    u32 osz = h1 & 0xffffff, typ = h1 >> 24, nbits = h2 >> 24, lp = h2 & 0xffffff, cp = h3 & 0xffffff, fp = 16;
    if ((typ != 0 && typ != 2) || nbits < 8 || nbits > 15) return 0;
    u32 mask = (1u << nbits) - 1, fw = 0, fb = 0, o = 0; u8* out = xmalloc(osz + 1);
    while (o < osz) {
        if (fb == 0) { if (fp + 4 > n) break; fw = rd32(d + fp); fp += 4; fb = typ == 0 ? 31 : 32; }
        u32 bit = (fw >> 31) & 1; fw <<= 1; fb--;
        if (bit) { if (lp >= n) break; out[o++] = d[lp++]; }
        else { if (cp + 2 > n) break; u32 v = d[cp] | d[cp + 1] << 8; cp += 2; u32 dist = (v & mask) + 1, ln = (v >> nbits) + 3;
            for (u32 k = 0; k < ln && o < osz; k++) { out[o] = o >= dist ? out[o - dist] : 0; o++; } }
    }
    *osz_out = o; return out;
}
static int container(const u8* d, u32 n, u32** offs_out){
    if (n < 8) return 0; u32 c = rd32(d); if (c < 1 || c > 512 || 4 + 4 * c > n) return 0;
    u32* offs = xmalloc((c + 1) * 4); for (u32 i = 0; i < c; i++) offs[i] = rd32(d + 4 + 4 * i); offs[c] = n;
    if (offs[0] < 4 + 4 * c || offs[0] > 4 + 4 * c + 16) { free(offs); return 0; }
    for (u32 i = 0; i + 1 < c; i++) if (offs[i + 1] < offs[i]) { free(offs); return 0; }
    if (offs[c - 1] > n) { free(offs); return 0; }
    *offs_out = offs; return (int)c;
}
typedef struct { int idx; u8* d; u32 n; } bpbcache;
struct gen_bpb { gen_disc* disc; bpbcache* c; int nc; };
gen_bpb* gen_bpb_open(gen_disc* d){ gen_bpb* b = xcalloc(1, sizeof *b); b->disc = d; return b; }
void gen_bpb_close(gen_bpb* b){ if (!b) return; for (int i = 0; i < b->nc; i++) free(b->c[i].d); free(b->c); free(b); }
/* "112/004.u/235.tim": entry 112 -> item 4 -> ULZ -> item 235 */
u8* gen_bpb_get(gen_bpb* b, const char* path, u32* size){
    int e = atoi(path); u8* cur = 0; u32 n = 0;
    for (int i = 0; i < b->nc; i++) if (b->c[i].idx == e) { n = b->c[i].n; cur = xmalloc(n + 1); memcpy(cur, b->c[i].d, n); }
    if (!cur) { u8* d = bpb_entry(b->disc, e, &n); if (!d) return 0; b->c = xrealloc(b->c, (b->nc + 1) * sizeof(bpbcache)); b->c[b->nc].idx = e; b->c[b->nc].d = d; b->c[b->nc].n = n; b->nc++;
        cur = xmalloc(n + 1); memcpy(cur, d, n); }
    const char* p = strchr(path, '/');
    while (p) {
        p++;
        if (n >= 4 && !memcmp(cur, "Ulz\x1a", 4)) { u32 m; u8* u = unulz(cur, n, &m); free(cur); if (!u) return 0; cur = u; n = m; }
        u32* offs; int c = container(cur, n, &offs); int k = atoi(p);
        if (!c || k < 0 || k >= c) { if (c) free(offs); free(cur); return 0; }
        u32 a = offs[k], z = offs[k + 1]; free(offs); u8* s = xmalloc(z - a + 1); memcpy(s, cur + a, z - a); free(cur); cur = s; n = z - a;
        p = strchr(p, '/');
    }
    if (n >= 4 && !memcmp(cur, "Ulz\x1a", 4)) { u32 m; u8* u = unulz(cur, n, &m); free(cur); if (!u) return 0; cur = u; n = m; }
    *size = n; return cur;
}

/* raw archive access for the model tools */
u8* gen_unulz(const u8* d, u32 n, u32* osz){ return unulz(d, n, osz); }
int gen_container(const u8* d, u32 n, u32** offs){ return container(d, n, offs); }
int gen_bpb_count(gen_bpb* b){ u32 bn; u8* bph = gen_disc_file(b->disc, "ACE.BPH", &bn); if (!bph) return 0; int c = bn > 20 ? (int)((bn - 20) / 8) : 0; free(bph); return c; }
u8* gen_bpb_entry(gen_bpb* b, int i, u32* size){ return bpb_entry(b->disc, i, size); }

/* ---------------------------------------------------------------- USA ACE.BIN "PS-Y" -> PS-X EXE */
static u8* psy_unpack(const u8* b, u32 n, u32* outn){
    if (n < 64 || rd32(b) != 0x592d5350) return 0;
    u32 h[16]; for (int i = 0; i < 16; i++) h[i] = rd32(b + 4 * i);
    u32 usz = h[4], off = h[5] & ~3u, i = off; u8* out = xcalloc(0x800 + usz, 1); u8* o = out + 0x800; u32 k = 0;
    if (i >= n) { free(out); return 0; }
    u32 nb = b[i++], mask = (1u << nb) - 1, maxlen = 1u << (16 - nb);
    for (;;) {
        if (i >= n) { free(out); return 0; }
        u32 f = b[i++]; if (!f) break;
        for (;;) {
            u32 bit = f & 1; f >>= 1; if (!f) break;
            if (bit) { if (k >= usz || i >= n) { free(out); return 0; } o[k++] = b[i++]; }
            else { if (i + 2 > n) { free(out); return 0; } u32 v = b[i] << 8 | b[i + 1]; i += 2; u32 d = (v & mask) ? (v & mask) : mask + 1; u32 l = (v >> nb) ? (v >> nb) : maxlen;
                for (u32 q = 0; q < l; q++) { if (k >= usz || d > k) { free(out); return 0; } o[k] = o[k - d]; k++; } }
        }
    }
    if (k != usz) { free(out); return 0; }
    memcpy(out, "PS-X EXE", 8);
    u32 v[4] = { h[7], h[8], h[9], k }; for (int q = 0; q < 4; q++) { out[0x10 + 4 * q] = v[q]; out[0x11 + 4 * q] = v[q] >> 8; out[0x12 + 4 * q] = v[q] >> 16; out[0x13 + 4 * q] = v[q] >> 24; }
    out[0x30] = h[15]; out[0x31] = h[15] >> 8; out[0x32] = h[15] >> 16; out[0x33] = h[15] >> 24;
    *outn = 0x800 + usz; return out;
}

/* ---------------------------------------------------------------- MIPS image + decoder */
typedef struct { u32 pc, base, size, n; u32* words; } image_t;
typedef struct { u32 a, w, op, rs, rt, rd, sa, fn, imm, tgt; s32 simm; } ins_t;
static u32 img_word(const image_t* m, u32 a){
    s32 i = (s32)(a - m->base) >> 2;             /* Python semantics: negative index counts from the end */
    if (i < 0) i += (s32)m->n;
    if (i < 0 || (u32)i >= m->n) return 0;
    return m->words[i];
}
static ins_t dec(u32 a, u32 w){ ins_t x; x.a = a; x.w = w; x.op = w >> 26; x.rs = (w >> 21) & 31; x.rt = (w >> 16) & 31; x.rd = (w >> 11) & 31; x.sa = (w >> 6) & 31;
    x.fn = w & 63; x.imm = w & 0xffff; x.simm = (x.imm & 0x8000) ? (s32)x.imm - 0x10000 : (s32)x.imm; x.tgt = (a & 0xf0000000u) | ((w & 0x3ffffff) << 2); return x; }
static ins_t img_ins(const image_t* m, u32 a){ return dec(a, img_word(m, a)); }
static int is_branch(const ins_t* x){ return (x->op >= 4 && x->op <= 7) || (x->op >= 0x14 && x->op <= 0x17) || (x->op == 1 && (x->rt == 0 || x->rt == 1 || x->rt == 0x10 || x->rt == 0x11)); }
static u32 btarget(const ins_t* x){ return x->a + 4 + ((u32)x->simm << 2); }
static int is_j(const ins_t* x){ return x->op == 2; }
static int is_jal(const ins_t* x){ return x->op == 3; }
static int is_jr(const ins_t* x){ return x->op == 0 && x->fn == 8; }
static int is_jalr(const ins_t* x){ return x->op == 0 && x->fn == 9; }
static int has_delay(const ins_t* x){ return is_branch(x) || x->op == 2 || x->op == 3 || (x->op == 0 && (x->fn == 8 || x->fn == 9)); }
static int img_load(image_t* m, const u8* d, u32 n, int raw, u32 rawbase){
    memset(m, 0, sizeof *m);
    if (raw) { m->base = rawbase; m->size = n & ~3u; }
    else { if (n < 0x800) return -1; m->pc = rd32(d + 0x10); m->base = rd32(d + 0x18); m->size = rd32(d + 0x1c); d += 0x800; n -= 0x800; if (m->size > n) m->size = n; }
    m->n = m->size / 4; m->words = xmalloc(m->n * 4 + 4); for (u32 i = 0; i < m->n; i++) m->words[i] = rd32(d + 4 * i);
    return 0;
}
static int img_inside(const image_t* m, u32 a){ return m->base <= a && a < m->base + m->size; }

/* ---------------------------------------------------------------- simple hash sets / maps of u32 */
typedef struct { u32* k; u8* used; u32 cap, n; } uset;
static u32 hsh(u32 k){ k ^= k >> 16; k *= 0x7feb352d; k ^= k >> 15; k *= 0x846ca68b; k ^= k >> 16; return k; }
static void us_grow(uset* s);
static int us_has(const uset* s, u32 k){ if (!s->cap) return 0; u32 i = hsh(k) & (s->cap - 1); while (s->used[i]) { if (s->k[i] == k) return 1; i = (i + 1) & (s->cap - 1); } return 0; }
static int us_add(uset* s, u32 k){ if ((s->n + 1) * 2 > s->cap) us_grow(s); u32 i = hsh(k) & (s->cap - 1);
    while (s->used[i]) { if (s->k[i] == k) return 0; i = (i + 1) & (s->cap - 1); } s->used[i] = 1; s->k[i] = k; s->n++; return 1; }
static void us_grow(uset* s){ uset t = { 0 }; t.cap = s->cap ? s->cap * 2 : 64; t.k = xcalloc(t.cap, 4); t.used = xcalloc(t.cap, 1);
    for (u32 i = 0; i < s->cap; i++) if (s->used[i]) us_add(&t, s->k[i]); free(s->k); free(s->used); *s = t; }
static void us_free(uset* s){ free(s->k); free(s->used); memset(s, 0, sizeof *s); }
static void us_clear(uset* s){ if (s->cap) memset(s->used, 0, s->cap); s->n = 0; }
typedef struct { u32* v; int n, cap; } uvec;
static void uv_push(uvec* v, u32 x){ if (v->n == v->cap) { v->cap = v->cap ? v->cap * 2 : 16; v->v = xrealloc(v->v, v->cap * 4); } v->v[v->n++] = x; }
static int cmp_u32(const void* a, const void* b){ u32 x = *(const u32*)a, y = *(const u32*)b; return x < y ? -1 : x > y; }
static void uv_sort_unique(uvec* v){ if (!v->n) return; qsort(v->v, v->n, 4, cmp_u32); int k = 1; for (int i = 1; i < v->n; i++) if (v->v[i] != v->v[k - 1]) v->v[k++] = v->v[i]; v->n = k; }
static void uset_to_sorted(const uset* s, uvec* out){ out->n = 0; for (u32 i = 0; i < s->cap; i++) if (s->used[i]) uv_push(out, s->k[i]); uv_sort_unique(out); }

/* ---------------------------------------------------------------- function discovery (recomp/discover.py) */
typedef struct { u32 a, tab; uvec ents; } jtab_t;
typedef struct { u32 start, end; uvec calls, tails; jtab_t* jt; int njt; int alive; } func_t;
typedef struct {
    image_t* img; u32 lo, hi;
    func_t* f; int nf, capf;      /* in insertion order (Python dict order) */
    uset fset;                    /* starts of functions currently in 'funcs' */
} disc_ctx;
static int intext(disc_ctx* c, u32 a){ return c->lo <= a && a < c->hi && (a & 3) == 0; }
static int valid(disc_ctx* c, u32 a){
    ins_t x = img_ins(c->img, a); if (x.w == 0) return 1;
    static const u8 bad[] = { 0x13,0x16,0x17,0x18,0x19,0x1a,0x1b,0x1c,0x1d,0x1e,0x1f,0x27,0x2c,0x2d,0x2f,0x30,0x31,0x33,0x34,0x35,0x36,0x37,0x38,0x39,0x3b,0x3c,0x3d,0x3e,0x3f };
    for (size_t i = 0; i < sizeof bad; i++) if (x.op == bad[i]) return 0;
    return 1;
}
static int writes(const ins_t* x){
    if (x->op == 0) { switch (x->fn) { case 8: case 9: case 0x18: case 0x19: case 0x1a: case 0x1b: case 0x11: case 0x13: case 0x0c: case 0x0d: return -1; } return x->rd; }
    switch (x->op) { case 8: case 9: case 0xa: case 0xb: case 0xc: case 0xd: case 0xe: case 0xf: case 0x20: case 0x21: case 0x23: case 0x24: case 0x25: return x->rt; }
    if (x->op == 3) return 31;
    return -1;
}
/* returns 1 and *v if known */
static int cnst(disc_ctx* c, u32 reg, u32 a, u32 lo_bound, int depth, u32* v){
    if (reg == 0) { *v = 0; return 1; }
    if (depth > 6) return 0;
    long long k = (long long)a - 4; long long lim = (long long)a - 4 * 200; if (lim < (long long)lo_bound) lim = lo_bound;
    while (k >= lim) {
        ins_t x = img_ins(c->img, (u32)k);
        if (writes(&x) == (int)reg) {
            u32 t;
            if (x.op == 0x0f) { *v = x.imm << 16; return 1; }
            if (x.op == 0x09) { if (!cnst(c, x.rs, (u32)k, lo_bound, depth + 1, &t)) return 0; *v = t + (u32)x.simm; return 1; }
            if (x.op == 0x0d) { if (!cnst(c, x.rs, (u32)k, lo_bound, depth + 1, &t)) return 0; *v = t | x.imm; return 1; }
            if (x.op == 0 && (x.fn == 0x21 || x.fn == 0x20)) {
                u32 rr[2] = { x.rs, x.rt };
                for (int q = 0; q < 2; q++) if (cnst(c, rr[q], (u32)k, lo_bound, depth + 1, &t) && (t >> 24) == 0x80) { *v = t; return 1; }
                return 0;
            }
            return 0;
        }
        k -= 4;
    }
    return 0;
}
static int find_jumptable(disc_ctx* c, u32 a, u32 lo_bound, u32* tab_out, uvec* ents){
    ins_t j = img_ins(c->img, a); u32 reg = j.rs; int have = 0; u32 tab = 0;
    for (int k = 1; k < 16; k++) {
        ins_t x = img_ins(c->img, a - 4 * k);
        if (writes(&x) == (int)reg) {
            if (x.op == 0x23) { u32 v; if (cnst(c, x.rs, x.a, lo_bound, 0, &v)) { tab = v + (u32)x.simm; have = 1; } }
            break;
        }
    }
    if (!have || !img_inside(c->img, tab)) return 0;
    u32 bound = 0;
    for (int k = 1; k < 24; k++) { ins_t x = img_ins(c->img, a - 4 * k); if (x.op == 0x0b) { bound = x.imm; break; } }
    ents->n = 0;
    for (u32 e = 0; e < (bound ? bound : 512); e++) {
        if (!img_inside(c->img, tab + 4 * e)) break;
        u32 t = img_word(c->img, tab + 4 * e);
        if (!intext(c, t) || (t & 3)) break;
        if (!bound && !(lo_bound <= t && t < lo_bound + 0x8000)) break;
        uv_push(ents, t);
    }
    if (!ents->n) return 0;
    *tab_out = tab; return 1;
}
typedef struct { uset seen; uvec calls, tails; jtab_t* jt; int njt; u32 maxseen; int any; } explore_t;
static void ex_free(explore_t* e){ us_free(&e->seen); free(e->calls.v); free(e->tails.v); free(e->jt); memset(e, 0, sizeof *e); }
static void ex_seen(explore_t* e, u32 a){ us_add(&e->seen, a); if (!e->any || a > e->maxseen) e->maxseen = a; e->any = 1; }
static void explore(disc_ctx* c, u32 start, explore_t* e){
    memset(e, 0, sizeof *e); uvec work = { 0 }; uv_push(&work, start); uset calls = { 0 }, tails = { 0 };
    while (work.n) {
        u32 a = work.v[--work.n];
        while (intext(c, a) && !us_has(&e->seen, a)) {
            ex_seen(e, a); ins_t x = img_ins(c->img, a);
            if (!valid(c, a)) break;
            if (is_jal(&x)) { us_add(&calls, x.tgt); a += 4; continue; }
            if (is_branch(&x)) {
                ex_seen(e, a + 4); u32 t = btarget(&x);
                if (intext(c, t)) uv_push(&work, t);
                if (x.op == 4 && x.rs == 0 && x.rt == 0) break;
                a += 8; continue;
            }
            if (is_j(&x)) {
                ex_seen(e, a + 4);
                if (x.tgt >= start && x.tgt - start < 0x4000 && !us_has(&c->fset, x.tgt)) uv_push(&work, x.tgt);
                else us_add(&tails, x.tgt);
                break;
            }
            if (is_jr(&x)) {
                ex_seen(e, a + 4);
                if (x.rs != 31) {
                    u32 tab; uvec ents = { 0 };
                    if (find_jumptable(c, a, start, &tab, &ents)) {
                        e->jt = xrealloc(e->jt, (e->njt + 1) * sizeof(jtab_t)); e->jt[e->njt].a = a; e->jt[e->njt].tab = tab; e->jt[e->njt].ents = ents; e->njt++;
                        for (int q = 0; q < ents.n; q++) uv_push(&work, ents.v[q]);
                    } else free(ents.v);
                }
                break;
            }
            if (x.op == 0 && x.fn == 0x0d) break;
            a += 4;
        }
    }
    uset_to_sorted(&calls, &e->calls); uset_to_sorted(&tails, &e->tails); us_free(&calls); us_free(&tails); free(work.v);
}
static func_t* fn_get(disc_ctx* c, u32 s){ for (int i = 0; i < c->nf; i++) if (c->f[i].alive && c->f[i].start == s) return &c->f[i]; return 0; }
static void fn_set(disc_ctx* c, u32 s, explore_t* e){
    func_t* f = fn_get(c, s);
    if (!f) { if (c->nf == c->capf) { c->capf = c->capf ? c->capf * 2 : 256; c->f = xrealloc(c->f, c->capf * sizeof(func_t)); } f = &c->f[c->nf++]; memset(f, 0, sizeof *f); f->alive = 1; f->start = s; us_add(&c->fset, s); }
    else { free(f->calls.v); free(f->tails.v); for (int q = 0; q < f->njt; q++) free(f->jt[q].ents.v); free(f->jt); }
    f->end = e->any ? e->maxseen + 4 : s + 4;
    f->calls = e->calls; f->tails = e->tails; f->jt = e->jt; f->njt = e->njt;
    e->calls.v = 0; e->tails.v = 0; e->jt = 0; e->njt = 0;
}
static int cmp_func(const void* a, const void* b){ const func_t* x = a; const func_t* y = b; return x->start < y->start ? -1 : x->start > y->start; }
/* -> functions sorted by start in *out (count returned) */
static int discover(image_t* img, u32 lo, u32 hi, const char* extra_path, func_t** out){
    disc_ctx C = { 0 }; disc_ctx* c = &C; c->img = img; c->lo = lo; c->hi = hi;
    uset roots = { 0 }; if (img->pc) us_add(&roots, img->pc);
    if (extra_path) { size_t n; char* t = (char*)read_file(extra_path, &n);
        if (t) { for (char* l = strtok(t, "\n"); l; l = strtok(0, "\n")) { while (*l == ' ' || *l == '\t' || *l == '\r') l++; if (!*l) continue; u32 v = (u32)strtoul(l, 0, 16); if (lo <= v && v < hi) us_add(&roots, v); } free(t); } }
    for (u32 k = 0; k < img->n; k++) { ins_t x = dec(img->base + 4 * k, img->words[k]); if (intext(c, x.a) && is_jal(&x) && intext(c, x.tgt)) us_add(&roots, x.tgt); }
    uset ptrs = { 0 };
    for (u32 k = 0; k < img->n; k++) { u32 a = img->base + 4 * k, wd = img->words[k];
        if (!intext(c, a) && intext(c, wd)) { ins_t y = img_ins(img, wd); if (y.op == 9 && y.rs == 29 && y.rt == 29 && y.simm < 0) us_add(&ptrs, wd); } }
    for (u32 i = 0; i < ptrs.cap; i++) if (ptrs.used[i]) us_add(&roots, ptrs.k[i]);
    for (u32 k = 0; k + 1 < img->n; k++) {
        ins_t x = dec(img->base + 4 * k, img->words[k]);
        if (x.op != 0x0f || !intext(c, x.a)) continue;
        for (u32 kk = 1; kk < 6; kk++) {
            if (k + kk >= img->n) break;
            ins_t y = dec(img->base + 4 * (k + kk), img->words[k + kk]);
            if ((y.op == 9 || y.op == 0xd) && y.rs == x.rt) {
                u32 v = (x.imm << 16) + (y.op == 9 ? (u32)y.simm : y.imm);
                if (intext(c, v)) { ins_t b = img_ins(img, v); if (b.op == 9 && b.rs == 29 && b.simm < 0) us_add(&roots, v); }
                break;
            }
        }
    }
    uvec pending = { 0 }; uset_to_sorted(&roots, &pending); uset done = { 0 };
    while (pending.n) {
        u32 s = pending.v[--pending.n];
        if (us_has(&done, s)) continue;
        us_add(&done, s); explore_t e; explore(c, s, &e);
        uvec cs = { 0 }; for (int q = 0; q < e.calls.n; q++) uv_push(&cs, e.calls.v[q]); for (int q = 0; q < e.tails.n; q++) uv_push(&cs, e.tails.v[q]);
        fn_set(c, s, &e); ex_free(&e);
        for (int q = 0; q < cs.n; q++) if (intext(c, cs.v[q]) && !us_has(&done, cs.v[q])) uv_push(&pending, cs.v[q]);
        free(cs.v);
    }
    /* second pass: prologues inside uncovered gaps */
    for (int it = 0; it < 8; it++) {
        int na = 0; for (int i = 0; i < c->nf; i++) na += c->f[i].alive;
        u32* cs = xmalloc(na * 4 + 4); u32* ce = xmalloc(na * 4 + 4); func_t* tmp = xmalloc(na * sizeof(func_t) + 1); int m = 0;
        for (int i = 0; i < c->nf; i++) if (c->f[i].alive) tmp[m++] = c->f[i];
        qsort(tmp, m, sizeof(func_t), cmp_func);      /* sorted (start,end) pairs; starts are unique */
        for (int i = 0; i < m; i++) { cs[i] = tmp[i].start; ce[i] = tmp[i].end; } free(tmp);
        uvec extra = { 0 };
        for (int i = 0; i + 1 < m; i++) {
            u32 e0 = ce[i], s1 = cs[i + 1], a = e0;
            while (a < s1) {
                ins_t y = img_ins(img, a);
                if (y.op == 9 && y.rs == 29 && y.rt == 29 && y.simm < 0) { uv_push(&extra, a); break; }
                if (a == e0 && y.w != 0 && valid(c, a) && s1 - e0 >= 8) { uv_push(&extra, a); break; }
                a += 4;
            }
        }
        free(cs); free(ce);
        if (!extra.n) { free(extra.v); break; }
        for (int q = 0; q < extra.n; q++) { u32 s0 = extra.v[q]; if (fn_get(c, s0)) continue; explore_t e; explore(c, s0, &e); fn_set(c, s0, &e); ex_free(&e); }
        free(extra.v);
    }
    /* drop 'functions' that are jump-table case labels (not called / pointed to) */
    uset jtt = { 0 }, called = { 0 };
    for (int i = 0; i < c->nf; i++) if (c->f[i].alive) { func_t* f = &c->f[i];
        for (int q = 0; q < f->njt; q++) for (int r = 0; r < f->jt[q].ents.n; r++) us_add(&jtt, f->jt[q].ents.v[r]);
        for (int q = 0; q < f->calls.n; q++) us_add(&called, f->calls.v[q]); }
    for (u32 i = 0; i < ptrs.cap; i++) if (ptrs.used[i]) us_add(&called, ptrs.k[i]);
    for (int i = 0; i < c->nf; i++) if (c->f[i].alive && us_has(&jtt, c->f[i].start) && !us_has(&called, c->f[i].start)) c->f[i].alive = 0;
    us_clear(&c->fset); for (int i = 0; i < c->nf; i++) if (c->f[i].alive) us_add(&c->fset, c->f[i].start);
    for (int i = 0; i < c->nf; i++) if (c->f[i].alive) { explore_t e; explore(c, c->f[i].start, &e); c->f[i].end = e.maxseen + 4; ex_free(&e); }
    int m = 0; func_t* res = xmalloc((c->nf + 1) * sizeof(func_t));
    for (int i = 0; i < c->nf; i++) if (c->f[i].alive) res[m++] = c->f[i]; else { free(c->f[i].calls.v); free(c->f[i].tails.v); for (int q = 0; q < c->f[i].njt; q++) free(c->f[i].jt[q].ents.v); free(c->f[i].jt); }
    qsort(res, m, sizeof(func_t), cmp_func);
    for (int i = 0; i + 1 < m; i++) if (res[i].end > res[i + 1].start) res[i].end = res[i + 1].start;
    u64 cov = 0; int njt = 0; for (int i = 0; i < m; i++) { cov += res[i].end - res[i].start; njt += res[i].njt; }
    logf_("  functions %d, pointer-seeded %u, jump tables %d, coverage %.1f%% of text", m, ptrs.n, njt, 100.0 * cov / (hi - lo));
    free(c->f); us_free(&c->fset); us_free(&roots); us_free(&ptrs); us_free(&done); us_free(&jtt); us_free(&called); free(pending.v);
    *out = res; return m;
}
static void funcs_free(func_t* f, int n){ for (int i = 0; i < n; i++) { free(f[i].calls.v); free(f[i].tails.v); for (int q = 0; q < f[i].njt; q++) free(f[i].jt[q].ents.v); free(f[i].jt); } free(f); }

/* ---------------------------------------------------------------- MIPS -> C (recomp/recompile.py) */
typedef struct { const image_t* img; const char* P; uset fstart; u32* paddr; char** pcode; int npatch; } rc_t;
static char* Rn(u32 n, char* b){ if (n == 0) strcpy(b, "0"); else sprintf(b, "R[%u]", n); return b; }
static void Wn(sbuf* o, u32 n, const char* expr){ if (n == 0) sb_printf(o, "(void)(%s);", expr); else sb_printf(o, "R[%u]=%s;", n, expr); }
/* one non-control-flow instruction -> C statement (appended to o; empty for nop) */
static void simple(const ins_t* x, sbuf* o){
    char a[16], b[16], e[256]; u32 op = x->op, rs = x->rs, rt = x->rt, rd = x->rd, sa = x->sa, fn = x->fn, imm = x->imm; s32 simm = x->simm;
    if (x->w == 0) return;
    Rn(rs, a); Rn(rt, b);
    if (op == 0) {
        switch (fn) {
        case 0x00: sprintf(e, "%s<<%u", b, sa); Wn(o, rd, e); return;
        case 0x02: sprintf(e, "%s>>%u", b, sa); Wn(o, rd, e); return;
        case 0x03: sprintf(e, "(u32)((s32)%s>>%u)", b, sa); Wn(o, rd, e); return;
        case 0x04: sprintf(e, "%s<<(%s&31)", b, a); Wn(o, rd, e); return;
        case 0x06: sprintf(e, "%s>>(%s&31)", b, a); Wn(o, rd, e); return;
        case 0x07: sprintf(e, "(u32)((s32)%s>>(%s&31))", b, a); Wn(o, rd, e); return;
        case 0x0c: sb_printf(o, "psx_syscall(c,0x%08x);", x->a); return;
        case 0x0d: sb_printf(o, "psx_break(c,0x%08x);", x->a); return;
        case 0x10: Wn(o, rd, "c->hi"); return;
        case 0x11: sb_printf(o, "c->hi=%s;", a); return;
        case 0x12: Wn(o, rd, "c->lo"); return;
        case 0x13: sb_printf(o, "c->lo=%s;", a); return;
        case 0x18: sb_printf(o, "{s64 t=(s64)(s32)%s*(s32)%s; c->lo=(u32)t; c->hi=(u32)(t>>32);}", a, b); return;
        case 0x19: sb_printf(o, "{u64 t=(u64)%s*%s; c->lo=(u32)t; c->hi=(u32)(t>>32);}", a, b); return;
        case 0x1a: sb_printf(o, "psx_div(c,%s,%s);", a, b); return;
        case 0x1b: sb_printf(o, "psx_divu(c,%s,%s);", a, b); return;
        case 0x20: case 0x21: sprintf(e, "%s+%s", a, b); Wn(o, rd, e); return;
        case 0x22: case 0x23: sprintf(e, "%s-%s", a, b); Wn(o, rd, e); return;
        case 0x24: sprintf(e, "%s&%s", a, b); Wn(o, rd, e); return;
        case 0x25: sprintf(e, "%s|%s", a, b); Wn(o, rd, e); return;
        case 0x26: sprintf(e, "%s^%s", a, b); Wn(o, rd, e); return;
        case 0x27: sprintf(e, "~(%s|%s)", a, b); Wn(o, rd, e); return;
        case 0x2a: sprintf(e, "(s32)%s<(s32)%s", a, b); Wn(o, rd, e); return;
        case 0x2b: sprintf(e, "%s<%s", a, b); Wn(o, rd, e); return;
        }
        sb_printf(o, "psx_unimpl(c,0x%08x,0x%08x);", x->a, x->w); return;
    }
    switch (op) {
    case 0x08: case 0x09: sprintf(e, "%s+(u32)%d", a, simm); Wn(o, rt, e); return;
    case 0x0a: sprintf(e, "(s32)%s<%d", a, simm); Wn(o, rt, e); return;
    case 0x0b: sprintf(e, "%s<(u32)%d", a, simm); Wn(o, rt, e); return;
    case 0x0c: sprintf(e, "%s&0x%x", a, imm); Wn(o, rt, e); return;
    case 0x0d: sprintf(e, "%s|0x%x", a, imm); Wn(o, rt, e); return;
    case 0x0e: sprintf(e, "%s^0x%x", a, imm); Wn(o, rt, e); return;
    case 0x0f: sprintf(e, "0x%xu", imm << 16); Wn(o, rt, e); return;
    case 0x20: sprintf(e, "(u32)(s8)MR8(%s+(u32)%d)", a, simm); Wn(o, rt, e); return;
    case 0x21: sprintf(e, "(u32)(s16)MR16(%s+(u32)%d)", a, simm); Wn(o, rt, e); return;
    case 0x22: sprintf(e, "psx_lwl(c,%s+(u32)%d,%s)", a, simm, b); Wn(o, rt, e); return;
    case 0x23: sprintf(e, "MR32(%s+(u32)%d)", a, simm); Wn(o, rt, e); return;
    case 0x24: sprintf(e, "MR8(%s+(u32)%d)", a, simm); Wn(o, rt, e); return;
    case 0x25: sprintf(e, "MR16(%s+(u32)%d)", a, simm); Wn(o, rt, e); return;
    case 0x26: sprintf(e, "psx_lwr(c,%s+(u32)%d,%s)", a, simm, b); Wn(o, rt, e); return;
    case 0x28: sb_printf(o, "MW8(%s+(u32)%d,%s);", a, simm, b); return;
    case 0x29: sb_printf(o, "MW16(%s+(u32)%d,%s);", a, simm, b); return;
    case 0x2a: sb_printf(o, "psx_swl(c,%s+(u32)%d,%s);", a, simm, b); return;
    case 0x2b: sb_printf(o, "MW32(%s+(u32)%d,%s);", a, simm, b); return;
    case 0x2e: sb_printf(o, "psx_swr(c,%s+(u32)%d,%s);", a, simm, b); return;
    case 0x32: sb_printf(o, "gte_lwc2(c,%u,MR32(%s+(u32)%d));", rt, a, simm); return;
    case 0x3a: sb_printf(o, "gte_swc2_at(c,%u,%s+(u32)%d);", rt, a, simm); return;
    }
    if (op == 0x10) {
        if (rs == 0) { sprintf(e, "cop0_read(c,%u)", rd); Wn(o, rt, e); return; }
        if (rs == 4) { sb_printf(o, "cop0_write(c,%u,%s);", rd, b); return; }
        if (rs == 0x10 && fn == 0x10) { sb_puts(o, "cop0_rfe(c);"); return; }
    }
    if (op == 0x12) {
        if (x->w & (1u << 25)) { sb_printf(o, "gte_pc=0x%08xu; gte_op(c,0x%07x);", x->a, x->w & 0x1ffffff); return; }
        if (rs == 0) { sprintf(e, "gte_mfc2(c,%u)", rd); Wn(o, rt, e); return; }
        if (rs == 2) { sprintf(e, "gte_cfc2(c,%u)", rd); Wn(o, rt, e); return; }
        if (rs == 4) { sb_printf(o, "gte_mtc2(c,%u,%s);", rd, b); return; }
        if (rs == 6) { sb_printf(o, "gte_ctc2(c,%u,%s);", rd, b); return; }
    }
    sb_printf(o, "psx_unimpl(c,0x%08x,0x%08x);", x->a, x->w);
}
static void cond(const ins_t* x, char* out){
    char a[16], b[16]; Rn(x->rs, a); Rn(x->rt, b);
    if (x->op == 4 || x->op == 0x14) sprintf(out, "%s==%s", a, b);
    else if (x->op == 5 || x->op == 0x15) sprintf(out, "%s!=%s", a, b);
    else if (x->op == 6 || x->op == 0x16) sprintf(out, "(s32)%s<=0", a);
    else if (x->op == 7 || x->op == 0x17) sprintf(out, "(s32)%s>0", a);
    else if (x->rt == 0 || x->rt == 0x10) sprintf(out, "(s32)%s<0", a);
    else sprintf(out, "(s32)%s>=0", a);
}
static void fname(const rc_t* r, u32 a, char* out){ sprintf(out, "%s_%08x", r->P, a); }
static void gen_func(rc_t* r, const func_t* f, sbuf* out){
    const image_t* img = r->img; u32 start = f->start, end = f->end;
#define LOCAL(t) (start <= (t) && (t) < end)
    uset labels = { 0 }, skip = { 0 };
    for (u32 a = start; a < end; a += 4) {
        ins_t x = img_ins(img, a);
        if (is_branch(&x) && LOCAL(btarget(&x))) us_add(&labels, btarget(&x));
        if (is_j(&x) && LOCAL(x.tgt)) us_add(&labels, x.tgt);
        if (is_jr(&x)) { int jq = -1; for (int q = 0; q < f->njt; q++) if (f->jt[q].a == a) jq = q;
            if (jq >= 0) for (int k = 0; k < f->jt[jq].ents.n; k++) if (LOCAL(f->jt[jq].ents.v[k])) us_add(&labels, f->jt[jq].ents.v[k]); }
    }
    /* Python's dict keeps the LAST jump table recorded for an address */
    sbuf body = { 0 }; int first = 1; char fn_[64];
#define LINE_BEGIN() do { if (!first) sb_puts(&body, "\n  "); first = 0; } while (0)
    u32 a = start;
    while (a < end) {
        ins_t x = img_ins(img, a);
        if (us_has(&labels, a)) { LINE_BEGIN(); sb_printf(&body, "L_%08x:;", a); }
        if (us_has(&skip, a)) { a += 4; continue; }
        if (has_delay(&x)) {
            ins_t d = img_ins(img, a + 4); sbuf ds = { 0 };
            if (!has_delay(&d)) simple(&d, &ds); else sb_printf(&ds, "psx_unimpl(c,0x%08x,0x%08x);", d.a, d.w);
            const char* DS = ds.s ? ds.s : "";
            us_add(&skip, a + 4);
            if (is_branch(&x)) {
                int link = x.op == 1 && (x.rt == 0x10 || x.rt == 0x11); u32 t = btarget(&x);
                char lk[64] = "", tgt[160], cd[64]; if (link) sprintf(lk, " R[31]=0x%08xu;", a + 8);
                if (LOCAL(t)) { if (t <= a) sprintf(tgt, "{PSX_TICK(c,0x%08xu); goto L_%08x;}", t, t); else sprintf(tgt, "goto L_%08x;", t); }
                else if (us_has(&r->fstart, t)) { fname(r, t, fn_); sprintf(tgt, "{%s(c); return;}", fn_); }
                else sprintf(tgt, "{psx_dispatch(c,0x%08xu); return;}", t);
                if (link) sprintf(tgt, "{psx_call(c,0x%08xu);}", t);
                cond(&x, cd);
                LINE_BEGIN(); sb_printf(&body, "{ int t_=(%s);%s %s if(t_) %s }", cd, lk, DS, tgt);
                if (us_has(&labels, a + 4)) {
                    us_add(&labels, a + 8);
                    LINE_BEGIN(); sb_printf(&body, "goto L_%08x; L_%08x:; %s", a + 8, a + 4, DS);
                    /* discard a+4 from labels */
                    uset nl = { 0 }; for (u32 i = 0; i < labels.cap; i++) if (labels.used[i] && labels.k[i] != a + 4) us_add(&nl, labels.k[i]); us_free(&labels); labels = nl;
                }
            } else if (is_jal(&x)) {
                u32 t = x.tgt; char call[96];
                if (us_has(&r->fstart, t)) { fname(r, t, fn_); sprintf(call, "%s(c);", fn_); } else sprintf(call, "psx_call(c,0x%08xu);", t);
                LINE_BEGIN(); sb_printf(&body, "%s R[31]=0x%08xu; %s", DS, a + 8, call);
            } else if (is_j(&x)) {
                u32 t = x.tgt; LINE_BEGIN();
                if (LOCAL(t)) { if (t <= a) sb_printf(&body, "%s PSX_TICK(c,0x%08xu); goto L_%08x;", DS, t, t); else sb_printf(&body, "%s goto L_%08x;", DS, t); }
                else if (us_has(&r->fstart, t)) { fname(r, t, fn_); sb_printf(&body, "%s %s(c); return;", DS, fn_); }
                else sb_printf(&body, "%s psx_dispatch(c,0x%08xu); return;", DS, t);
            } else if (is_jr(&x)) {
                char rr[16]; Rn(x.rs, rr); int jq = -1; for (int q = 0; q < f->njt; q++) if (f->jt[q].a == a) jq = q;
                LINE_BEGIN();
                if (x.rs == 31) sb_printf(&body, "%s return;", DS);
                else if (jq >= 0) {
                    uvec es = { 0 }; for (int k = 0; k < f->jt[jq].ents.n; k++) uv_push(&es, f->jt[jq].ents.v[k]); uv_sort_unique(&es);
                    sbuf cs = { 0 }; int firstc = 1;
                    for (int k = 0; k < es.n; k++) if (LOCAL(es.v[k])) { if (!firstc) sb_puts(&cs, " "); firstc = 0; sb_printf(&cs, "case 0x%08xu: goto L_%08x;", es.v[k], es.v[k]); }
                    sb_printf(&body, "{ u32 j_=%s; %s switch(j_){ %s default: psx_dispatch(c,j_); return; } }", rr, DS, cs.s ? cs.s : "");
                    free(cs.s); free(es.v);
                } else sb_printf(&body, "{ u32 j_=%s; %s psx_dispatch(c,j_); return; }", rr, DS);
            } else if (is_jalr(&x)) {
                char rr[16], e2[32]; Rn(x.rs, rr); sbuf w = { 0 }; sprintf(e2, "0x%08xu", a + 8); Wn(&w, x.rd, e2);
                LINE_BEGIN(); sb_printf(&body, "{ u32 j_=%s; %s %s psx_call(c,j_); }", rr, DS, w.s); free(w.s);
            }
            free(ds.s);
            a += 8; continue;
        }
        sbuf s = { 0 }; simple(&x, &s);
        if (s.n) { LINE_BEGIN(); sb_puts(&body, s.s); }
        free(s.s);
        for (int q = 0; q < r->npatch; q++) if (r->paddr[q] == a) { LINE_BEGIN(); sb_printf(&body, "%s  /* patch @%08x */", r->pcode[q], a); }
        a += 4;
    }
    LINE_BEGIN(); sb_printf(&body, "psx_dispatch(c,0x%08xu);", end);
    fname(r, start, fn_);
    sb_printf(out, "void %s(cpu_t* c){\n  u32* R=c->r; PSX_TICK(c,0x%08xu);\n  ", fn_, start);
    sb_puts(out, body.s ? body.s : ""); sb_puts(out, "\n}\n");
    free(body.s); us_free(&labels); us_free(&skip);
#undef LOCAL
#undef LINE_BEGIN
}
static int recompile(const image_t* img, func_t* funcs, int nf, const char* outdir, const char* P, const char* patch_path, int* nfiles){
    rc_t r = { 0 }; r.img = img; r.P = P;
    for (int i = 0; i < nf; i++) us_add(&r.fstart, funcs[i].start);
    if (patch_path) { size_t n; char* t = (char*)read_file(patch_path, &n);
        if (t) { for (char* l = strtok(t, "\n"); l; l = strtok(0, "\n")) {
                char* h = strchr(l, '#'); if (h) *h = 0;
                while (*l == ' ' || *l == '\t') l++; size_t L = strlen(l); while (L && (l[L - 1] == ' ' || l[L - 1] == '\t' || l[L - 1] == '\r')) l[--L] = 0;
                if (!*l) continue; char* sp = l; while (*sp && *sp != ' ' && *sp != '\t') sp++; if (!*sp) continue; *sp++ = 0; while (*sp == ' ' || *sp == '\t') sp++;
                u32 ad = (u32)strtoul(l, 0, 16); int found = -1; for (int q = 0; q < r.npatch; q++) if (r.paddr[q] == ad) found = q;
                if (found < 0) { r.paddr = xrealloc(r.paddr, (r.npatch + 1) * 4); r.pcode = xrealloc(r.pcode, (r.npatch + 1) * sizeof(char*)); found = r.npatch++; } else free(r.pcode[found]);
                r.paddr[found] = ad; r.pcode[found] = strdup(sp); }
            free(t); } }
    char path[1024]; sbuf o = { 0 }; char fn_[64];
    sb_puts(&o, "#pragma once\n#include \"psx_rt.h\"\n"); for (int i = 0; i < nf; i++) { fname(&r, funcs[i].start, fn_); sb_printf(&o, "void %s(cpu_t* c);\n", fn_); }
    snprintf(path, sizeof path, "%s/%s_decls.h", outdir, P); if (write_file(path, o.s, o.n)) return -1; o.n = 0;
    const int CH = 200; int files = 0;
    for (int k = 0; k < nf; k += CH) {
        o.n = 0; sb_printf(&o, "#include \"psx_rt.h\"\n#include \"%s_decls.h\"\n#pragma GCC diagnostic ignored \"-Wunused-label\"\n", P);
        for (int i = k; i < nf && i < k + CH; i++) gen_func(&r, &funcs[i], &o);
        snprintf(path, sizeof path, "%s/%s_funcs_%02d.c", outdir, P, k / CH); if (write_file(path, o.s, o.n)) return -1; files++;
    }
    o.n = 0; sb_printf(&o, "#include \"%s_decls.h\"\nconst psx_func_entry %s_table[]={\n", P, P);
    for (int i = 0; i < nf; i++) { fname(&r, funcs[i].start, fn_); sb_printf(&o, "  {0x%08xu,0x%08xu,%s},\n", funcs[i].start, funcs[i].end, fn_); }
    sb_printf(&o, "};\nconst unsigned %s_table_count=%d;\n", P, nf);
    int step = nf / 8 > 1 ? nf / 8 : 1, np = 0; sb_printf(&o, "const u32 %s_probes[][2]={", P);
    for (int i = 0; i < nf && np < 8; i += step, np++) sb_printf(&o, "%s{0x%08xu,0x%08xu}", np ? "," : "", funcs[i].start, img_word(img, funcs[i].start));
    sb_printf(&o, "};\nconst unsigned %s_probe_count=%d;\n", P, np);
    snprintf(path, sizeof path, "%s/%s_table.c", outdir, P); if (write_file(path, o.s, o.n)) return -1; files++;
    free(o.s); us_free(&r.fstart); for (int q = 0; q < r.npatch; q++) free(r.pcode[q]); free(r.pcode); free(r.paddr);
    if (nfiles) *nfiles = files;
    return 0;
}

/* ---------------------------------------------------------------- hudfont.fnt from the disc's Latin font TIM */
static int fnt_build(const u8* d, u32 n, sbuf* out){
    if (n < 20) return -1;
    u32 fl = rd32(d + 4), pm = fl & 7, p = 8; const u8* cl = 0; u32 ncl = 0;
    if (fl & 8) { u32 bl = rd32(d + p); u32 cw = rd16(d + p + 8), chh = rd16(d + p + 10); cl = d + p + 12; ncl = cw * chh; p += bl; }
    u32 w = rd16(d + p + 8), h = rd16(d + p + 10); const u8* px = d + p + 12;
    u32 W = pm == 0 ? w * 4 : pm == 1 ? w * 2 : w; if (W != 256 || h != 256 || pm > 2) return -1;
    u8* lum = xcalloc(W * h, 1); u8* on = xcalloc(W * h, 1);
    for (u32 i = 0; i < W * h; i++) {
        u32 c;
        if (pm == 0) { u32 k = (px[i / 2] >> (4 * (i & 1))) & 15; c = k < ncl ? rd16(cl + 2 * k) : 0; }
        else if (pm == 1) { u32 k = px[i]; c = k < ncl ? rd16(cl + 2 * k) : 0; }
        else c = rd16(px + 2 * i);
        if (c) { on[i] = 1; u32 r = (c & 31) << 3, g = ((c >> 5) & 31) << 3, b = ((c >> 10) & 31) << 3; lum[i] = r > g ? (r > b ? r : b) : (g > b ? g : b); }
    }
    static const char* names[3] = { "small", "large", "text" }; static const int sets[3][3] = { { 0, 14, 11 }, { 42, 20, 16 }, { 192, 16, 13 } };
    static const u32 rowsb[3] = { 0x21, 0x41, 0x61 };
    sb_put(out, "ACF1", 4); u8 three = 3; sb_put(out, (char*)&three, 1);
    for (int s = 0; s < 3; s++) {
        int y0 = sets[s][0], pitch = sets[s][1], base = sets[s][2];
        struct { int has, x, y, w, lb, adv; } g[128]; memset(g, 0, sizeof g);
        for (int r = 0; r < 3; r++) for (int col = 0; col < 32; col++) {
            u32 cp = rowsb[r] + col; if (cp > 0x7a) break;
            int occ[9] = { 0 };
            for (int xx = 0; xx < 8; xx++) for (int yy = 0; yy < pitch; yy++) if (on[(y0 + r * pitch + yy) * W + col * 8 + xx]) { occ[xx] = 1; break; }
            int runs[8][2], nr = 0, st = -1;
            for (int i = 0; i < 9; i++) { if (occ[i] && st < 0) st = i; if (!occ[i] && st >= 0) { runs[nr][0] = st; runs[nr][1] = i; nr++; st = -1; } }
            if (!nr) continue;
            int bi = 0, bs = -1; for (int i = 0; i < nr; i++) { int cs = 0; for (int yy = 0; yy < pitch; yy++) for (int xx = runs[i][0]; xx < runs[i][1]; xx++) cs += on[(y0 + r * pitch + yy) * W + col * 8 + xx]; if (cs > bs) { bs = cs; bi = i; } }
            int a0 = runs[bi][0], a1 = runs[bi][1];
            for (int i = 0; i < nr; i++) { int r0 = runs[i][0], r1 = runs[i][1]; int cs = 0; for (int yy = 0; yy < pitch; yy++) for (int xx = r0; xx < r1; xx++) cs += on[(y0 + r * pitch + yy) * W + col * 8 + xx];
                if (r1 <= a0 && a0 - r1 <= 1 && cs > 2) a0 = r0;
                if (r0 >= a1 && r0 - a1 <= 1 && cs > 2) a1 = r1; }
            g[cp].has = 1; g[cp].x = col * 8 + a0; g[cp].y = y0 + r * pitch; g[cp].w = a1 - a0;
        }
        g[0x20].has = 1; g[0x20].x = 0; g[0x20].y = 0; g[0x20].w = 0;
        if (s == 2) { g['l'].lb = -1; g['l'].adv = 0; g['r'].lb = 0; g['r'].adv = -1; }
        char nm[8] = { 0 }; strncpy(nm, names[s], 8); sb_put(out, nm, 8);
        u8 hdr[3] = { (u8)pitch, (u8)base, (u8)(s != 1 ? 4 : 5) }; sb_put(out, (char*)hdr, 3);
        for (int c = 0; c < 128; c++) { u8 e[5] = { 0 }; if (g[c].has) { e[0] = g[c].x; e[1] = g[c].y; e[2] = g[c].w; e[3] = (u8)(signed char)g[c].lb; e[4] = (u8)(signed char)g[c].adv; } sb_put(out, (char*)e, 5); }
    }
    sb_put(out, (char*)lum, W * h); free(lum); free(on);
    return 0;
}

/* ---------------------------------------------------------------- text fonts (tools/textfont.py) */
typedef struct { int has, w, lb, adv; u8 rows[20][32]; } glyph_t;
typedef struct { int h, base, space; glyph_t g[128]; } font_t;
typedef struct { font_t text, small, comm10, large; } fonts_t;
static int font_adv(const font_t* f, u32 ch){ if (ch >= 128 || !f->g[ch].has) return f->space; return f->g[ch].w + 1 + f->g[ch].lb + f->g[ch].adv; }
/* UTF-8 -> code points */
static int utf8_decode(const char* s, u32* out, int cap){ int n = 0; const u8* p = (const u8*)s;
    while (*p && n < cap) { u32 c = *p++;
        if (c >= 0xc0) { int extra = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : 1; c &= (0x3f >> extra); while (extra-- && (*p & 0xc0) == 0x80) c = (c << 6) | (*p++ & 0x3f); }
        out[n++] = c; }
    return n; }
static int font_width(const font_t* f, const u32* cs, int n){ int w = 0; for (int i = 0; i < n; i++) w += font_adv(f, cs[i]); return n ? w - 1 : 0; }
static int fonts_load(const u8* d, size_t n, fonts_t* F){
    if (n < 5 || memcmp(d, "ACF1", 4)) return -1;
    int cnt = d[4]; size_t p = 5; const u8* atlas = d + 5 + (size_t)cnt * (11 + 640); if (5 + (size_t)cnt * 651 + 65536 > n) return -1;
    memset(F, 0, sizeof *F);
    for (int i = 0; i < cnt; i++) {
        char name[9] = { 0 }; memcpy(name, d + p, 8); int h = d[p + 8], base = d[p + 9], sp = d[p + 10];
        font_t* f = !strcmp(name, "text") ? &F->text : !strcmp(name, "small") ? &F->small : !strcmp(name, "large") ? &F->large : 0;
        if (f) { f->h = h; f->base = base; f->space = sp;
            for (int c = 0; c < 128; c++) { const u8* e = d + p + 11 + 5 * c; int x = e[0], y = e[1], w = e[2], lb = (signed char)e[3], adv = (signed char)e[4];
                if (!w) continue; glyph_t* g = &f->g[c]; g->has = 1; g->w = w; g->lb = lb; g->adv = adv;
                for (int yy = 0; yy < h && yy < 20; yy++) for (int xx = 0; xx < w && xx < 32; xx++) g->rows[yy][xx] = atlas[(y + yy) * 256 + x + xx]; } }
        p += 11 + 640;
    }
    { font_t* f = &F->small; glyph_t* g = &f->g['.']; memset(g, 0, sizeof *g); g->has = 1; g->w = 2; g->rows[9][0] = g->rows[9][1] = g->rows[10][0] = g->rows[10][1] = 248; }
    /* comm10: drop the same 3 of the 11 body rows from every glyph (least total change), keep 2 descender rows */
    int best = -1, bd[3] = { 0 };
    for (int i0 = 1; i0 < 10; i0++) for (int i1 = i0 + 1; i1 < 10; i1++) for (int i2 = i1 + 1; i2 < 10; i2++) {
        int drop[3] = { i0, i1, i2 }, cost = 0;
        for (int c = 0; c < 128; c++) { glyph_t* g = &F->small.g[c]; if (!g->has) continue;
            for (int q = 0; q < 3; q++) { int i = drop[q]; int pi = (i - 1 == i0 || i - 1 == i1 || i - 1 == i2) ? i - 2 : i - 1;
                for (int xx = 0; xx < g->w; xx++) cost += (g->rows[i][xx] > 0) != (g->rows[pi][xx] > 0); } }
        if (best < 0 || cost < best) { best = cost; bd[0] = i0; bd[1] = i1; bd[2] = i2; }
    }
    font_t* c10 = &F->comm10; c10->h = 10; c10->base = 8; c10->space = F->small.space;
    for (int c = 0; c < 128; c++) { glyph_t* g = &F->small.g[c]; if (!g->has) continue; glyph_t* o = &c10->g[c]; o->has = 1; o->w = g->w; o->lb = g->lb; o->adv = g->adv; int k = 0;
        for (int i = 0; i < 11; i++) { if (i == bd[0] || i == bd[1] || i == bd[2]) continue; memcpy(o->rows[k++], g->rows[i], 32); }
        memcpy(o->rows[k++], g->rows[11], 32); memcpy(o->rows[k++], g->rows[12], 32); }
    return 0;
}
/* -> intensity image (caller frees) */
static u8* font_render(const font_t* f, const u32* cs, int n, double scale_x, int* RW, int* RH){
    int W = font_width(f, cs, n); if (W < 1) W = 1; int H = f->h;
    u8* img = xcalloc(W * H, 1); int x = 0;
    for (int i = 0; i < n; i++) { u32 ch = cs[i];
        if (ch < 128 && f->g[ch].has) { const glyph_t* g = &f->g[ch]; int px = x + g->lb;
            for (int yy = 0; yy < H && yy < 20; yy++) for (int xx = 0; xx < g->w; xx++) { int v = g->rows[yy][xx];
                if (v && px + xx >= 0 && px + xx < W) { int t = v * 255 / 248; if (t > 255) t = 255; if (t > img[yy * W + px + xx]) img[yy * W + px + xx] = t; } } }
        x += font_adv(f, ch); }
    if (scale_x < 1.0) {
        int NW = (int)(W * scale_x + 0.999); if (NW < 1) NW = 1; u8* o = xcalloc(NW * H, 1);
        for (int y = 0; y < H; y++) for (int nx = 0; nx < NW; nx++) {
            double a = nx / scale_x, b = (nx + 1) / scale_x, s = 0.0; int x0 = (int)a;
            while (x0 < b && x0 < W) { double hi = b < x0 + 1 ? b : x0 + 1, lo = a > x0 ? a : x0; s += img[y * W + x0] * (hi - lo); x0++; }
            int v = (int)(s * scale_x + 0.5); o[y * NW + nx] = v > 255 ? 255 : v; }
        free(img); img = o; W = NW;
    }
    *RW = W; *RH = H; return img;
}

/* ---------------------------------------------------------------- text pack (tools/textpack.py) */
static u64 fnv64(const u8* b, size_t n){ u64 v = 1469598103934665603ULL; for (size_t i = 0; i < n; i++) { v ^= b[i]; v *= 1099511628211ULL; } return v; }
static double lum(u32 c){ return (double)((c & 31) * 3 + ((c >> 5) & 31) * 6 + ((c >> 10) & 31)) / 10; }
typedef struct { int* px; int n; int minx, maxx, miny, maxy; } comp_t;
typedef struct {
    u32 pm, wh, h, W; u8* idx; u16* clut; int nclut; u8 orig_hash_ok; u64 hash;
    int ck_M, ck_bg; comp_t* comps; int ncomps;          /* component cache (current) */
    struct { int M, used; int ck_M, ck_bg; comp_t* comps; int ncomps; } saved[16]; int nsaved;
    int bg_of[256]; u8* keep[256];                       /* per mask: draw-phase background, kept pixels */
} tex_t;
static void comps_free(comp_t* c, int n){ for (int i = 0; i < n; i++) free(c[i].px); free(c); }
static int mask_of(const u16* pal){ int M = 0; for (int b = 0; b < 4; b++) for (int i = 0; i < 16; i++) if (pal[i] != pal[i ^ (1 << b)]) { M |= 1 << b; break; } return M; }
static const u16* tex_palette(const tex_t* t, int M){
    static u16 zero[16]; if (!t->nclut) return zero;
    for (int r = 0; r + 16 <= t->nclut; r += 16) if (mask_of(t->clut + r) == M) return t->clut + r;
    return t->clut;   /* rows[0] (may be shorter than 16 - callers only index valid entries) */
}
static void tex_components(tex_t* t, int M, int bg){
    if (t->comps && t->ck_M == M && t->ck_bg == bg) return;
    /* note: the previous cached list may still be referenced by 'saved' - never free it here */
    int W = t->W, H = t->h; u8* seen = xcalloc(W * H, 1); comp_t* comps = 0; int nc = 0, cap = 0; int* stack = xmalloc(W * H * sizeof(int));
    for (int k0 = 0; k0 < W * H; k0++) {
        if (seen[k0] || (t->idx[k0] & M) == bg) continue;
        int sp = 0; stack[sp++] = k0; seen[k0] = 1; comp_t c = { 0 }; int ccap = 0; c.minx = c.miny = 1 << 30; c.maxx = c.maxy = -1;
        while (sp) { int k = stack[--sp]; if (c.n == ccap) { ccap = ccap ? ccap * 2 : 16; c.px = xrealloc(c.px, ccap * sizeof(int)); } c.px[c.n++] = k;
            int x = k % W, y = k / W; if (x < c.minx) c.minx = x; if (x > c.maxx) c.maxx = x; if (y < c.miny) c.miny = y; if (y > c.maxy) c.maxy = y;
            for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) { int X = x + dx, Y = y + dy;
                if (X >= 0 && X < W && Y >= 0 && Y < H) { int kk = Y * W + X; if (!seen[kk] && (t->idx[kk] & M) != bg) { seen[kk] = 1; stack[sp++] = kk; } } } }
        if (nc == cap) { cap = cap ? cap * 2 : 64; comps = xrealloc(comps, cap * sizeof(comp_t)); } comps[nc++] = c;
    }
    free(seen); free(stack);
    t->comps = comps; t->ncomps = nc; t->ck_M = M; t->ck_bg = bg;
}
/* Counter.most_common(1): highest count, ties -> first value seen */
static int most_common(const int* vals, int n){ int cnt[256] = { 0 }, order[256], no = 0;
    for (int i = 0; i < n; i++) { if (!cnt[vals[i]]) order[no++] = vals[i]; cnt[vals[i]]++; }
    int best = order[0]; for (int i = 1; i < no; i++) if (cnt[order[i]] > cnt[best]) best = order[i]; return best; }
static int parse_tim(const u8* d, u32 n, tex_t* t){
    memset(t, 0, sizeof *t); if (n < 20) return -1;
    u32 fl = rd32(d + 4), p = 8; t->pm = fl & 7;
    if (fl & 8) { u32 bl = rd32(d + p), cw = rd16(d + p + 8), ch = rd16(d + p + 10); t->nclut = cw * ch; t->clut = xmalloc(t->nclut * 2 + 2); for (int i = 0; i < t->nclut; i++) t->clut[i] = rd16(d + p + 12 + 2 * i); p += bl; }
    u32 w = rd16(d + p + 8), h = rd16(d + p + 10); t->wh = w; t->h = h;
    u8* px = xcalloc(w * h * 2 + 1, 1); u32 avail = n > p + 12 ? n - p - 12 : 0; memcpy(px, d + p + 12, avail < w * h * 2 ? avail : w * h * 2);
    t->hash = fnv64(px, w * h * 2);
    if (t->pm == 0) { t->W = w * 4; t->idx = xmalloc(t->W * h); for (u32 i = 0; i < t->W * h; i++) t->idx[i] = (px[i / 2] >> (4 * (i & 1))) & 15; }
    else if (t->pm == 1) { t->W = w * 2; t->idx = xmalloc(t->W * h); memcpy(t->idx, px, t->W * h); }
    else { free(px); return -2; }
    free(px); return 0;
}
static void tex_free(tex_t* t){ free(t->idx); free(t->clut); for (int i = 0; i < 256; i++) free(t->keep[i]);
    /* comps lists: saved ones + current (dedupe) */
    comp_t* fr[17]; int nfr = 0; int nn[17];
    for (int i = 0; i < t->nsaved; i++) { int dup = 0; for (int q = 0; q < nfr; q++) if (fr[q] == t->saved[i].comps) dup = 1; if (!dup) { fr[nfr] = t->saved[i].comps; nn[nfr++] = t->saved[i].ncomps; } }
    { int dup = 0; for (int q = 0; q < nfr; q++) if (fr[q] == t->comps) dup = 1; if (!dup && t->comps) { fr[nfr] = t->comps; nn[nfr++] = t->ncomps; } }
    for (int q = 0; q < nfr; q++) comps_free(fr[q], nn[q]);
}
static const font_t* font_by(const fonts_t* F, const char* s){ return !strcmp(s, "text") ? &F->text : !strcmp(s, "small") ? &F->small : &F->comm10; }
static int draw_row(tex_t* t, const fonts_t* F, int M, int x0, int y0, int w, int h, const char* style, const char* align, const char* text, int draw_phase, int* note){
    int W = t->W; const u16* pal = tex_palette(t, M); int palN = t->nclut ? (t->nclut < 16 ? t->nclut : 16) : 16;
    int* vals = xmalloc(sizeof(int) * (w * h + 1)); int nv = 0;
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) if (x0 + i < W && y0 + j < (int)t->h) vals[nv++] = t->idx[(y0 + j) * W + x0 + i] & M;
    int bg = nv ? most_common(vals, nv) : 0; free(vals);
    int layer[256], nl = 0; for (int v = 0; v < (t->pm == 0 ? 16 : 256); v++) if ((v & ~M) == 0) layer[nl++] = v;
#define PAL(v) ((v) < palN ? pal[v] : 0)
    int ink = layer[0]; double bestd = -1; for (int q = 0; q < nl; q++) { double d = fabs(lum(PAL(layer[q])) - lum(PAL(bg))); if (d > bestd) { bestd = d; ink = layer[q]; } }
    double lb = lum(PAL(bg)), li = lum(PAL(ink)); double mn = lb < li ? lb : li, mx = lb > li ? lb : li;
    int shades[256], ns = 0; for (int q = 0; q < nl; q++) { double L = lum(PAL(layer[q])); if (mn <= L && L <= mx) shades[ns++] = layer[q]; }
    if (draw_phase) bg = t->bg_of[M]; else t->bg_of[M] = bg;
    tex_components(t, M, bg);
    if (!draw_phase) {
        for (int ci = 0; ci < t->ncomps; ci++) { comp_t* c = &t->comps[ci];
            double cx = (c->minx + c->maxx) / 2.0, cy = (c->miny + c->maxy) / 2.0;
            if (x0 - 1 <= cx && cx < x0 + w + 1 && y0 - 1 <= cy && cy < y0 + h + 1)
                for (int q = 0; q < c->n; q++) { int k = c->px[q]; if (t->keep[M] && t->keep[M][k]) continue; t->idx[k] = (t->idx[k] & ~M & 0xff) | bg; } }
        return 0;
    }
    if (!text[0]) return 0;
    char st[16]; snprintf(st, sizeof st, "%s", style);
    if (!strcmp(st, "auto")) strcpy(st, h <= 12 ? "comm10" : h <= 17 ? "small" : "text");
    u32 cs[512]; int n = utf8_decode(text, cs, 512);
    const font_t* f = font_by(F, st); int tw = font_width(f, cs, n);
    if (!strcmp(st, "text") && tw > w) { f = &F->small; tw = font_width(f, cs, n); }
    double scale = 1.0; if (tw > w) { scale = (double)w / tw; *note = 1; }
    int RW, RH; u8* img = font_render(f, cs, n, scale, &RW, &RH);
    int ox = align[0] == 'l' ? x0 : align[0] == 'c' ? x0 + (int)floor((w - RW) / 2.0) : x0 + w - RW;
    int oy = y0 + (h - RH > 0 ? (h - RH) / 2 : 0);
    for (int j = 0; j < (RH < h ? RH : h); j++) for (int i = 0; i < RW; i++) {
        int a = img[j * RW + i]; if (a < 48) continue;
        double target = lb + (li - lb) * a / 255; int v = shades[0]; double bd = -1;
        for (int q = 0; q < ns; q++) { double d = fabs(lum(PAL(shades[q])) - target); if (bd < 0 || d < bd) { bd = d; v = shades[q]; } }
        int X = ox + i, Y = oy + j;
        if (x0 <= X && X < x0 + w && 0 <= X && X < W && Y < (int)t->h) { int k = Y * W + X; t->idx[k] = (t->idx[k] & ~M & 0xff) | v; }
    }
#undef PAL
    free(img); return 0;
}
/* simple TSV table */
typedef struct { char** cell; int ncell; } trow;
typedef struct { trow* r; int n; int ix_id, ix_disc, ix_path, ix_mask, ix_hash, ix_rect, ix_style, ix_align, ix_col, ix_eref; char* buf; } table_t;
static const char* cellv(const table_t* T, int r, int c){ return c >= 0 && c < T->r[r].ncell ? T->r[r].cell[c] : ""; }
static int col_index(char** h, int n, const char* name){ int i_ = -1; for (int q = 0; q < n; q++) if (!strcmp(h[q], name)) i_ = q; return i_; }
static int table_load(const char* path, const char* column, table_t* T){
    memset(T, 0, sizeof *T); size_t n; char* b = (char*)read_file(path, &n); if (!b) return fail("cannot read %s", path); T->buf = b;
    char* p = b; int hdr = 1; char** hcells = 0; int nh = 0;
    while (*p) {
        char* e = strchr(p, '\n'); if (e) *e = 0; char* line = p; p = e ? e + 1 : p + strlen(p);
        size_t L = strlen(line); if (L && line[L - 1] == '\r') line[--L] = 0;
        int blank = 1; for (char* q = line; *q; q++) if (*q != ' ' && *q != '\t') { blank = 0; break; }
        if (blank || line[0] == '#') continue;
        trow r = { 0 }; int cap = 0; char* s = line;
        for (;;) { char* t = strchr(s, '\t'); if (r.ncell == cap) { cap = cap ? cap * 2 : 16; r.cell = xrealloc(r.cell, cap * sizeof(char*)); } r.cell[r.ncell++] = s; if (!t) break; *t = 0; s = t + 1; }
        if (hdr) { hcells = r.cell; nh = r.ncell; hdr = 0; continue; }
        T->r = xrealloc(T->r, (T->n + 1) * sizeof(trow)); T->r[T->n++] = r;
    }
#define IX(name) col_index(hcells, nh, name)
    T->ix_id = IX("id"); T->ix_disc = IX("disc"); T->ix_path = IX("path"); T->ix_mask = IX("mask"); T->ix_hash = IX("hash"); T->ix_rect = IX("rect");
    T->ix_style = IX("style"); T->ix_align = IX("align"); T->ix_eref = IX("english_reference");
    const char* col = column ? column : (IX("translation") >= 0 ? "translation" : "english"); T->ix_col = IX(col);
#undef IX
    free(hcells);
    if (T->ix_path < 0 || T->ix_hash < 0 || T->ix_rect < 0 || T->ix_mask < 0 || T->ix_col < 0) return fail("%s: missing columns", path);
    return 0;
}
static void table_free(table_t* T){ for (int i = 0; i < T->n; i++) free(T->r[i].cell); free(T->r); free(T->buf); }
static const char* row_text(const table_t* T, int r){
    const char* t = cellv(T, r, T->ix_col);
    if (!t[0] && T->ix_eref >= 0) { /* untranslated -> English (only when the column is 'translation') */ return cellv(T, r, T->ix_eref); }
    return t;
}
static int is_dialogue_path(const char* p){
    size_t n = strlen(p);
    if (n >= 14 && (!strcmp(p + n - 14, "/001/000.u.tim") || !strcmp(p + n - 14, "/003/000.u.tim"))) return 1;
    if (n >= 14 && !strcmp(p + n - 14, "/015.u/001.tim")) return 1;
    return 0;
}
static int tex24(const u8* data, u32 dn, const table_t* T, int* rows, int nr, const fonts_t* F, sbuf* act, int* count, int* problems){
    u32 p = 8; u32 w = rd16(data + p + 8), h = rd16(data + p + 10); u32 W = w * 2 / 3;
    u8* px = xcalloc(w * h * 2 + 1, 1); u32 avail = dn > p + 12 ? dn - p - 12 : 0; memcpy(px, data + p + 12, avail < w * h * 2 ? avail : w * h * 2);
    /* most common colour (ties -> first seen), ink = colour farthest from it (first max) */
    u32* cols = xmalloc(W * h * 4); for (u32 i = 0; i < W * h; i++) cols[i] = px[3 * i] | px[3 * i + 1] << 8 | px[3 * i + 2] << 16;
    u32* uk = xmalloc(W * h * 4); int* ucnt = xcalloc(W * h, sizeof(int)); int nu = 0;
    uset seenc = { 0 };
    for (u32 i = 0; i < W * h; i++) { if (us_add(&seenc, cols[i])) { uk[nu] = cols[i]; ucnt[nu++] = 0; } }
    for (u32 i = 0; i < W * h; i++) for (int q = 0; q < nu; q++) if (uk[q] == cols[i]) { ucnt[q]++; break; }
    int bi = 0; for (int q = 1; q < nu; q++) if (ucnt[q] > ucnt[bi]) bi = q;
    u32 bg = uk[bi]; u32 ink = uk[0]; int bd = -1;
    for (int q = 0; q < nu; q++) { int d = abs((int)(uk[q] & 255) - (int)(bg & 255)) + abs((int)((uk[q] >> 8) & 255) - (int)((bg >> 8) & 255)) + abs((int)((uk[q] >> 16) & 255) - (int)((bg >> 16) & 255)); if (d > bd) { bd = d; ink = uk[q]; } }
    free(cols); free(uk); free(ucnt); us_free(&seenc);
    u8 B[3] = { bg & 255, (bg >> 8) & 255, (bg >> 16) & 255 }, I[3] = { ink & 255, (ink >> 8) & 255, (ink >> 16) & 255 };
    for (int q = 0; q < nr; q++) { int r = rows[q]; const char* text = row_text(T, r);
        if (!text[0] || !strcmp(text, "=")) continue; if (!strcmp(text, "~")) text = "";
        int x0, y0, rw, rh; if (sscanf(cellv(T, r, T->ix_rect), "%d,%d,%d,%d", &x0, &y0, &rw, &rh) != 4) continue;
        for (int Y = y0; Y < (int)h && Y < y0 + rh; Y++) for (int X = x0; X < (int)W && X < x0 + rw; X++) memcpy(px + (Y * W + X) * 3, B, 3);
        if (!text[0]) continue;
        const char* stv = cellv(T, r, T->ix_style); const font_t* f = !strcmp(stv, "small") ? &F->small : &F->comm10;
        u32 cs[512]; int n = utf8_decode(text, cs, 512); int tw = font_width(f, cs, n); double sc = 1.0; if (tw > rw) { sc = (double)rw / tw; (*problems)++; }
        int RW, RH; u8* img = font_render(f, cs, n, sc, &RW, &RH);
        for (int j = 0; j < RH && j < rh; j++) for (int i = 0; i < RW && i < rw; i++) { int a_ = img[j * RW + i]; if (a_ < 24) continue;
            u8* o = px + ((y0 + j) * W + x0 + i) * 3; for (int k = 0; k < 3; k++) o[k] = (u8)(int)(B[k] + (I[k] - B[k]) * a_ / 255.0); }
        free(img);
    }
    u64 hv = fnv64(data + p + 12, avail < w * h * 2 ? avail : w * h * 2);
    u8 hdr[14]; for (int k = 0; k < 8; k++) hdr[k] = (u8)(hv >> (8 * k)); hdr[8] = w; hdr[9] = w >> 8; hdr[10] = h; hdr[11] = h >> 8; hdr[12] = 1; hdr[13] = 0;
    sb_put(act, (char*)hdr, 14); sb_put(act, (char*)px, w * h * 2); (*count)++;
    free(px); return 0;
}
int gen_textpack(const char* table_path, const char* column, gen_bpb* jp1, gen_bpb* jp2, const u8* fnt, size_t fntn, const char* out_path, int* problems_out){
    fonts_t* F = xcalloc(1, sizeof *F); if (fonts_load(fnt, fntn, F)) { free(F); return fail("bad font"); }
    table_t T; if (table_load(table_path, column, &T)) { free(F); return -1; }
    int is_jap = column && !strcmp(column, "japanese");
    /* group rows by (disc, path, hash) in order of first appearance */
    int* grp = xmalloc(T.n * sizeof(int)); int ng = 0; int* gid = xmalloc(T.n * sizeof(int));
    for (int r = 0; r < T.n; r++) { int g = -1;
        for (int q = ng - 1; q >= 0; q--) { int r0 = grp[q]; if (!strcmp(cellv(&T, r0, T.ix_disc), cellv(&T, r, T.ix_disc)) && !strcmp(cellv(&T, r0, T.ix_path), cellv(&T, r, T.ix_path)) && !strcmp(cellv(&T, r0, T.ix_hash), cellv(&T, r, T.ix_hash))) { g = q; break; } }
        if (g < 0) { g = ng; grp[ng++] = r; } gid[r] = g; }
    sbuf act = { 0 }; sb_put(&act, "ACT2\0\0\0\0", 8); int count = 0, problems = 0;
    int* rows = xmalloc(T.n * sizeof(int));
    for (int g = 0; g < ng; g++) {
        int nr = 0; for (int r = grp[g]; r < T.n; r++) if (gid[r] == g) rows[nr++] = r;
        const char* disc = cellv(&T, grp[g], T.ix_disc), * path = cellv(&T, grp[g], T.ix_path), * hs = cellv(&T, grp[g], T.ix_hash);
        gen_bpb* B = (!strcmp(disc, "jp2") && jp2) ? jp2 : jp1; u32 dn; u8* data = gen_bpb_get(B, path, &dn);
        if (!data) { logf_("  missing %s", path); continue; }
        if ((rd32(data + 4) & 7) == 3) {
            u32 p = 8; u32 w = rd16(data + p + 8), h = rd16(data + p + 10); u32 avail = dn > p + 12 ? dn - p - 12 : 0;
            char hx[17]; snprintf(hx, sizeof hx, "%016llx", (unsigned long long)fnv64(data + p + 12, avail < w * h * 2 ? avail : w * h * 2));
            if (strcmp(hx, hs)) logf_("  hash mismatch %s", path); else tex24(data, dn, &T, rows, nr, F, &act, &count, &problems);
            free(data); continue;
        }
        tex_t t; int pr = parse_tim(data, dn, &t); free(data);
        if (pr) { tex_free(&t); continue; }
        char hx[17]; snprintf(hx, sizeof hx, "%016llx", (unsigned long long)t.hash);
        if (strcmp(hx, hs)) { logf_("  hash mismatch %s", path); tex_free(&t); continue; }
        int changed = 0;
        for (int q = 0; q < nr; q++) { int r = rows[q]; if (strcmp(cellv(&T, r, T.ix_col), "=")) continue;
            int M = (int)strtol(cellv(&T, r, T.ix_mask), 0, 16) & 255, x0, y0, w, hh; if (sscanf(cellv(&T, r, T.ix_rect), "%d,%d,%d,%d", &x0, &y0, &w, &hh) != 4) continue;
            if (!t.keep[M]) t.keep[M] = xcalloc(t.W * t.h, 1);
            for (int j = 0; j < hh; j++) for (int i = 0; i < w; i++) { long k = (long)(y0 + j) * t.W + x0 + i; if (k >= 0 && k < (long)(t.W * t.h)) t.keep[M][k] = 1; } }
        /* glyph components of the untouched original, per layer (Python set order: ascending small ints) */
        int masks[16], nm = 0; for (int q = 0; q < nr; q++) { int M = (int)strtol(cellv(&T, rows[q], T.ix_mask), 0, 16) & 255; int d = 0; for (int k = 0; k < nm; k++) if (masks[k] == M) d = 1; if (!d && nm < 16) masks[nm++] = M; }
        for (int a = 0; a < nm; a++) for (int b = a + 1; b < nm; b++) if (masks[b] < masks[a]) { int s = masks[a]; masks[a] = masks[b]; masks[b] = s; }
        for (int k = 0; k < nm; k++) { int M = masks[k]; int* v = xmalloc(t.W * t.h * sizeof(int)); for (u32 i = 0; i < t.W * t.h; i++) v[i] = t.idx[i] & M;
            int bg = most_common(v, t.W * t.h); free(v); tex_components(&t, M, bg);
            t.saved[t.nsaved].M = M; t.saved[t.nsaved].ck_M = t.ck_M; t.saved[t.nsaved].ck_bg = t.ck_bg; t.saved[t.nsaved].comps = t.comps; t.saved[t.nsaved].ncomps = t.ncomps; t.nsaved++; }
        for (int phase = 0; phase < 2; phase++) for (int q = 0; q < nr; q++) { int r = rows[q];
            int M = (int)strtol(cellv(&T, r, T.ix_mask), 0, 16) & 255;
            for (int k = 0; k < t.nsaved; k++) if (t.saved[k].M == M) { t.ck_M = t.saved[k].ck_M; t.ck_bg = t.saved[k].ck_bg; t.comps = t.saved[k].comps; t.ncomps = t.saved[k].ncomps; }
            const char* text = row_text(&T, r);
            if (is_jap || !text[0] || !strcmp(text, "=")) continue;
            int x0, y0, w, hh; if (sscanf(cellv(&T, r, T.ix_rect), "%d,%d,%d,%d", &x0, &y0, &w, &hh) != 4) continue;
            if (!strcmp(text, "~")) text = "";
            int note = 0;
            /* comps computed during the clear phase with a different background must be kept for tex_free */
            comp_t* before = t.comps;
            draw_row(&t, F, M, x0, y0, w, hh, cellv(&T, r, T.ix_style), cellv(&T, r, T.ix_align), text, phase, &note); changed = 1;
            if (t.comps != before && t.nsaved < 16) { /* remember for freeing */ t.saved[t.nsaved].M = -1; t.saved[t.nsaved].comps = t.comps; t.saved[t.nsaved].ncomps = t.ncomps; t.nsaved++; }
            if (note) problems++;
        }
        if (changed) {
            u32 bytes = t.wh * 2 * t.h; u8* px = xcalloc(bytes + 1, 1);
            if (t.pm == 0) for (u32 i = 0; i + 1 < t.W * t.h; i += 2) px[i / 2] = t.idx[i] | (t.idx[i + 1] << 4);
            else memcpy(px, t.idx, t.W * t.h);
            u8 hdr[14]; for (int k = 0; k < 8; k++) hdr[k] = (u8)(t.hash >> (8 * k)); hdr[8] = t.wh; hdr[9] = t.wh >> 8; hdr[10] = t.h; hdr[11] = t.h >> 8;
            int dlg = is_dialogue_path(path); hdr[12] = dlg; hdr[13] = 0;
            sb_put(&act, (char*)hdr, 14); sb_put(&act, (char*)px, bytes); free(px); count++;
        }
        tex_free(&t);
    }
    act.s[4] = count; act.s[5] = count >> 8; act.s[6] = count >> 16; act.s[7] = count >> 24;
    int rc = write_file(out_path, act.s, act.n);
    logf_("  %d text textures, %d rows, %d squeezed", count, T.n, problems);
    if (problems_out) *problems_out = problems;
    free(act.s); free(rows); free(grp); free(gid); table_free(&T); free(F);
    return rc;
}

/* ---------------------------------------------------------------- top level: extract + recompile one version */
typedef struct { const char* main; int packed; const char* pfx; const char* ovl[2]; u32 base, lo, hi, ovl_hi[2]; const char* roots[3]; } ver_t;
static const ver_t VERS[2] = {
    { "ACE3.BIN", 0, "jp", { "jpo1", "jpo2" }, 0x800cc018, 0x80025000, 0x800b0200, { 0x800ddaa0, 0x80112ed8 }, { "jp_extra_roots.txt", "ovl1_extra.txt", "ovl2_extra.txt" } },
    { "ACE.BIN", 1, "us", { "uso1", "uso2" }, 0x800ca908, 0x80025000, 0x800ae9f0, { 0, 0 }, { "us_extra_roots.txt", "uso1_extra.txt", "uso2_extra.txt" } },
};
int gen_recompile(gen_disc* d, int ver, const char* datadir, const char* gendir){
    const ver_t* V = &VERS[ver == GEN_DISC_USA ? 1 : 0]; char path[1024], ppath[1024];
    gen_mkdirs(gendir);
    u32 n; u8* m = gen_disc_file(d, V->main, &n); if (!m) return fail("%s not found on the disc - is this the right disc?", V->main);
    if (V->packed) { u32 un; u8* u = psy_unpack(m, n, &un); free(m); if (!u) return fail("%s: unexpected format", V->main); m = u; n = un; }
    image_t img; img_load(&img, m, n, 0, 0); free(m);
    func_t* fs; snprintf(path, sizeof path, "%s/%s", datadir, V->roots[0]);
    logf_("recompiling %s main program (%u bytes)", V->pfx, n);
    int nf = discover(&img, V->lo, V->hi, path, &fs);
    snprintf(ppath, sizeof ppath, "%s/patches_%s.txt", datadir, V->pfx);
    if (recompile(&img, fs, nf, gendir, V->pfx, ppath, 0)) return -1;
    funcs_free(fs, nf); free(img.words);
    for (int k = 1; k <= 2; k++) {
        u32 on; u8* o = bpb_entry(d, k, &on); if (!o) return fail("overlay %d missing", k);
        image_t oi; img_load(&oi, o, on, 1, V->base); free(o);
        u32 ohi = V->ovl_hi[k - 1] ? V->ovl_hi[k - 1] : V->base + on;
        snprintf(path, sizeof path, "%s/%s", datadir, V->roots[k]);
        logf_("recompiling %s overlay %d", V->pfx, k);
        int no = discover(&oi, V->base, ohi, path, &fs);
        snprintf(ppath, sizeof ppath, "%s/patches_%s.txt", datadir, V->ovl[k - 1]);
        if (recompile(&oi, fs, no, gendir, V->ovl[k - 1], ppath, 0)) return -1;
        funcs_free(fs, no); free(oi.words);
    }
    return 0;
}
int gen_font(gen_disc* d, const char* out_path, u8** fnt, size_t* fntn){
    u32 n; u8* cont = bpb_entry(d, 112, &n); if (!cont) return fail("font archive missing");
    u32* offs; int c = container(cont, n, &offs); if (c < 7) { free(cont); return fail("font archive format"); }
    sbuf o = { 0 }; int r = fnt_build(cont + offs[6], offs[7] - offs[6], &o); free(offs); free(cont);
    if (r) { free(o.s); return fail("font image format"); }
    if (out_path && write_file(out_path, o.s, o.n)) { free(o.s); return -1; }
    if (fnt) { *fnt = (u8*)o.s; *fntn = o.n; } else free(o.s);
    return 0;
}

/* identify a disc: kind (JP/USA), disc number (1/2) and whether its main program is the exact one the
   recompiler's root/patch lists were made for (Japan SLPS-02020/02021, USA SLUS-00972) */
int gen_disc_ident(gen_disc* d, int* kind, int* discno, int* known){
    *kind = gen_disc_kind(d); *discno = 1; *known = 0; if (!*kind) return -1;
    char lab[64]; gen_disc_label(d, lab, sizeof lab);
    if (!strcmp(lab, "SLPS_020.21")) *discno = 2;
    u32 n; u8* m = gen_disc_file(d, *kind == GEN_DISC_USA ? "ACE.BIN" : "ACE3.BIN", &n); if (!m) return -1;
    u64 h = fnv64(m, n); free(m);
    *known = *kind == GEN_DISC_USA ? (h == 0x0df2e762734457b0ULL && n == 415532) : (h == 0xfaa566f5fbc0c568ULL && n == 710656);
    return 0;
}
/* a short fingerprint of the disc's main program (used to tell whether a cached build still matches) */
unsigned long long gen_disc_fingerprint(gen_disc* d){
    int k = gen_disc_kind(d); u32 n; u8* m = gen_disc_file(d, k == GEN_DISC_USA ? "ACE.BIN" : "ACE3.BIN", &n); if (!m) return 0;
    u64 h = fnv64(m, n); free(m); return h;
}
