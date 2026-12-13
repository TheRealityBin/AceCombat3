/* Ace Combat 3 model library (see ac3model.h). */
#include "ac3model.h"
#include "../builder/gen_core.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdarg.h>

typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef int16_t s16; typedef uint64_t u64;
static u32 rd32(const u8* p){ return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static u16 rd16(const u8* p){ return (u16)(p[0] | p[1] << 8); }
static u64 fnv64(const u8* d, size_t n){ u64 h = 0xcbf29ce484222325ull; for (size_t i = 0; i < n; i++) { h ^= d[i]; h *= 0x100000001b3ull; } return h; }

/* ---------------------------------------------------------------- format detection */
static u32 blocksz(u32 n){ return 4 + 20 * ((n + 2) / 3); }
/* returns vertex count, sets lods; 0 if not a model */
static int model_check(const u8* d, u32 n, int* lods, u32* tri_off, u32* quad_off){
    if (n < 0x40) return 0;
    u32 a = rd32(d + 4), b = rd32(d + 8), c = rd32(d + 12), z = rd32(d + 16), t = rd32(d + 20), q = rd32(d + 24);
    if (a != 0x1c || z != 0 || t >= n || q >= n) return 0;
    u32 nv = rd32(d + a); if (nv < 3 || nv > 256) return 0;           /* indices are bytes */
    u32 s[3] = { a, b, c }, u[3]; int k = 0;
    for (int i = 0; i < 3; i++) { int dup = 0; for (int j = 0; j < k; j++) if (u[j] == s[i]) dup = 1; if (!dup) u[k++] = s[i]; }
    for (int i = 0; i < k; i++) for (int j = i + 1; j < k; j++) if (u[j] < u[i]) { u32 x = u[i]; u[i] = u[j]; u[j] = x; }
    u32 bs = blocksz(nv);
    for (int i = 0; i < k; i++) if (u[i] != a + i * bs || u[i] + bs > n) return 0;
    for (int i = 1; i < k; i++) if (rd32(d + u[i]) != nv) return 0;
    if (t != u[k - 1] + bs) return 0;
    u32 nt = rd32(d + t); if (nt > 4096 || q != t + 4 + 32 * nt) return 0;
    u32 nq = rd32(d + q); if (nq > 4096 || q + 4 + 36 * nq > n) return 0;
    if (nt + nq == 0) return 0;
    /* indices must stay inside the vertex list */
    for (u32 i = 0; i < nt; i++) { const u8* r = d + t + 4 + 32 * i; for (int j = 0; j < 3; j++) if (r[4 + j] >= nv) return 0; }
    for (u32 i = 0; i < nq; i++) { const u8* r = d + q + 4 + 36 * i; for (int j = 0; j < 4; j++) if (r[4 + j] >= nv) return 0; }
    *lods = k; *tri_off = t; *quad_off = q; return (int)nv;
}

/* ---------------------------------------------------------------- archive walking */
typedef void (*leaf_fn)(void* ctx, const u8* d, u32 n, const char* path);
static void walk(const u8* d, u32 n, char* path, int depth, leaf_fn fn, void* ctx){
    size_t pl = strlen(path);
    if (n >= 16 && !memcmp(d, "Ulz\x1a", 4)) {
        u32 m; u8* u = gen_unulz(d, n, &m);
        if (u) { strcat(path, ".u"); walk(u, m, path, depth, fn, ctx); path[pl] = 0; free(u); return; }
    }
    int lods; u32 t, q;
    if (model_check(d, n, &lods, &t, &q) || (n >= 8 && rd32(d) == 0x10)) { fn(ctx, d, n, path); return; }
    unsigned* offs; int c = depth < 5 ? gen_container(d, n, &offs) : 0;
    if (c) {
        for (int i = 0; i < c; i++) { if (pl + 8 >= 60) break; sprintf(path + pl, "/%03d", i); walk(d + offs[i], offs[i + 1] - offs[i], path, depth + 1, fn, ctx); }
        path[pl] = 0; free(offs);
    }
}

/* ---------------------------------------------------------------- catalog */
static void category(int usa, int entry, char* group, size_t gn, int* order){
    if (usa) {                 /* USA archive: overlays 1-5, mission packages 6-45, hangar aircraft 47-68 */
        if (entry >= 47 && entry <= 68) { snprintf(group, gn, "Player aircraft (USA hangar)"); *order = 0; }
        else if (entry >= 6 && entry <= 45) { snprintf(group, gn, "USA mission package %02d", entry - 5); *order = 8; }
        else { snprintf(group, gn, "USA other"); *order = 9; }
        return;
    }
    if (entry == 117) { snprintf(group, gn, "Player aircraft (hangar)"); *order = 0; }
    else if (entry >= 416) { snprintf(group, gn, "Encyclopedia"); *order = 1; }
    else if (entry >= 5 && entry <= 65) { snprintf(group, gn, "Mission package %02d", entry - 4); *order = 2; }
    else if (entry >= 66 && entry <= 102) { snprintf(group, gn, "Cutscene sets"); *order = 3; }
    else if (entry >= 112 && entry <= 125) { snprintf(group, gn, "Menus & UI"); *order = 4; }
    else if (entry >= 126 && entry <= 185) { snprintf(group, gn, "Briefings"); *order = 5; }
    else if (entry >= 186 && entry <= 247) { snprintf(group, gn, "Story scenes"); *order = 6; }
    else { snprintf(group, gn, "Other"); *order = 7; }
}
typedef struct { ac3_catalog* c; int disc; int entry; int usa; } scan_ctx;
static void scan_leaf(void* vctx, const u8* d, u32 n, const char* path){
    scan_ctx* s = vctx; int lods; u32 t, q; int nv = model_check(d, n, &lods, &t, &q); if (!nv) return;
    u64 h = fnv64(d, n); ac3_catalog* c = s->c;
    for (int i = 0; i < c->n; i++) if (c->e[i].hash == h && c->e[i].size == n) { c->e[i].nrefs++; return; }
    if ((c->n & 255) == 0) c->e = realloc(c->e, (c->n + 256) * sizeof(ac3_entry));
    ac3_entry* e = &c->e[c->n++]; memset(e, 0, sizeof *e);
    e->hash = h; e->size = n; e->nrefs = 1; e->first.disc = s->disc; snprintf(e->first.path, sizeof e->first.path, "%s", path);
    e->nv = nv; e->lods = lods; e->np = (int)(rd32(d + t) + rd32(d + q));
    int order; category(s->usa, s->entry, e->group, sizeof e->group, &order); e->order = order * 100000 + s->entry * 100 + (c->n % 100);
    /* name: group + item path below the entry */
    const char* sub = strchr(path, '/');
    char item[48]; snprintf(item, sizeof item, "%s", sub ? sub + 1 : "");
    for (char* p = item; *p; p++) if (*p == '.' && p[1] == 'u') memmove(p, p + 2, strlen(p + 2) + 1);
    if (s->entry >= 416) snprintf(e->name, sizeof e->name, "Entry %03d  %s  (%d verts, %d polys)", s->entry - 415, item, nv, e->np);
    else if (s->usa) snprintf(e->name, sizeof e->name, "USA %03d %s  (%d verts, %d polys%s)", s->entry, item, nv, e->np, lods > 1 ? ", hi" : "");
    else snprintf(e->name, sizeof e->name, "%03d %s  (%d verts, %d polys%s)", s->entry, item, nv, e->np, lods > 1 ? ", hi" : "");
}
static int cmp_entry(const void* a, const void* b){ const ac3_entry* x = a; const ac3_entry* y = b; return x->order - y->order; }
ac3_catalog* ac3_catalog_build(const char** disc_paths, int ndisc, ac3_progress_fn prog, void* ctx){
    ac3_catalog* c = calloc(1, sizeof *c);
    int total = 0, done = 0, counts[4] = { 0 };
    for (int i = 0; i < ndisc && c->ndisc < 4; i++) {
        char img[1024]; gen_resolve_image(disc_paths[i], img, sizeof img);
        gen_disc* d = gen_disc_open(img); if (!d) continue;
        gen_bpb* b = gen_bpb_open(d); int nb = gen_bpb_count(b); if (nb <= 0) { gen_bpb_close(b); gen_disc_close(d); continue; }
        int k = c->ndisc++; c->disc[k] = d; c->bpb[k] = b; counts[k] = nb; total += nb;
        int kind = 0, no = 0, known = 0; gen_disc_ident(d, &kind, &no, &known);
        snprintf(c->disc_name[k], sizeof c->disc_name[k], "%s", kind == 2 ? "USA" : no == 2 ? "Japan disc 2" : "Japan disc 1"); c->usa[k] = kind == 2;
    }
    for (int k = 0; k < c->ndisc; k++) {
        for (int i = 0; i < counts[k]; i++) {
            unsigned n; u8* raw = gen_bpb_entry(c->bpb[k], i, &n);
            if (raw) { char path[64]; snprintf(path, sizeof path, "%03d", i); scan_ctx s = { c, k, i, c->usa[k] }; walk(raw, n, path, 0, scan_leaf, &s); free(raw); }
            done++; if (prog && (done % 16 == 0 || done == total)) prog(ctx, done, total, c->disc_name[k]);
        }
    }
    qsort(c->e, c->n, sizeof *c->e, cmp_entry);
    return c;
}
void ac3_catalog_free(ac3_catalog* c){
    if (!c) return;
    for (int k = 0; k < c->ndisc; k++) { gen_bpb_close(c->bpb[k]); gen_disc_close(c->disc[k]); }
    free(c->e); free(c);
}

/* ---------------------------------------------------------------- mesh */
static int mesh_parse(const u8* d, u32 n, ac3_mesh* m){
    memset(m, 0, sizeof *m);
    int lods; u32 t, q; int nv = model_check(d, n, &lods, &t, &q); if (!nv) return 0;
    m->flags = rd32(d); m->lods = lods; m->nv = nv; m->v = calloc(nv + 3, sizeof *m->v);
    const u8* b = d + rd32(d + 12) + 4;                   /* full-precision block */
    for (int g = 0; g < (nv + 2) / 3; g++, b += 20) {
        for (int j = 0; j < 3; j++) { int k = g * 3 + j; if (k >= nv) break;
            m->v[k][0] = (s16)rd16(b + 4 * j); m->v[k][1] = (s16)rd16(b + 4 * j + 2); m->v[k][2] = (s16)rd16(b + 12 + 2 * j); }
    }
    u32 nt = rd32(d + t), nq = rd32(d + q);
    m->p = calloc(nt + nq + 1, sizeof *m->p);
    for (u32 i = 0; i < nt; i++) {
        const u8* r = d + t + 4 + 32 * i; ac3_poly* p = &m->p[m->np++]; p->n = 3;
        for (int j = 0; j < 3; j++) { p->idx[j] = r[4 + j]; memcpy(p->col[j], r + 8 + 4 * j, 3); memcpy(p->uv[j], r + 20 + 4 * j, 2); }
        p->code = r[11]; p->clut = rd16(r + 22); p->tpage = rd16(r + 26);
    }
    for (u32 i = 0; i < nq; i++) {
        const u8* r = d + q + 4 + 36 * i; ac3_poly* p = &m->p[m->np++]; p->n = 4;
        for (int j = 0; j < 4; j++) { p->idx[j] = r[4 + j]; memcpy(p->col[j], r + 8 + 4 * j, 3); }
        memcpy(p->uv[0], r + 24, 2); memcpy(p->uv[1], r + 28, 2); memcpy(p->uv[2], r + 32, 2); memcpy(p->uv[3], r + 34, 2);
        p->code = r[11]; p->clut = rd16(r + 26); p->tpage = rd16(r + 30);
    }
    return 1;
}
int ac3_mesh_load(ac3_catalog* c, const ac3_entry* e, ac3_mesh* m){
    unsigned n; u8* d = gen_bpb_get(c->bpb[e->first.disc], e->first.path, &n); if (!d) return 0;
    int ok = mesh_parse(d, n, m); free(d); return ok;
}
void ac3_mesh_free(ac3_mesh* m){ free(m->v); free(m->p); memset(m, 0, sizeof *m); }

/* ---------------------------------------------------------------- VRAM from the TIMs around a model */
typedef struct { char path[64]; u8* d; u32 n; } timref;
typedef struct { timref* t; int n; } timlist;
static void tim_leaf(void* vctx, const u8* d, u32 n, const char* path){
    timlist* l = vctx; if (n < 20 || rd32(d) != 0x10 || rd32(d + 4) > 0xb) return;
    l->t = realloc(l->t, (l->n + 1) * sizeof(timref)); timref* r = &l->t[l->n++];
    snprintf(r->path, sizeof r->path, "%s", path); r->d = malloc(n); memcpy(r->d, d, n); r->n = n;
}
static void tim_upload(u16* vram, const u8* d, u32 n){
    u32 flags = rd32(d + 4), p = 8;
    if (flags & 8) { if (p + 12 > n) return; u32 bl = rd32(d + p); u16 x = rd16(d + p + 4), y = rd16(d + p + 6), w = rd16(d + p + 8), h = rd16(d + p + 10);
        for (u32 j = 0; j < h; j++) for (u32 i = 0; i < w; i++) { u32 o = p + 12 + 2 * (j * w + i); if (o + 2 > n) break; if (x + i < 1024 && y + j < 512) vram[(y + j) * 1024 + x + i] = rd16(d + o); }
        p += bl; }
    if (p + 12 > n) return;
    u16 x = rd16(d + p + 4), y = rd16(d + p + 6), w = rd16(d + p + 8), h = rd16(d + p + 10);
    for (u32 j = 0; j < h; j++) for (u32 i = 0; i < w; i++) { u32 o = p + 12 + 2 * (j * w + i); if (o + 2 > n) break; if (x + i < 1024 && y + j < 512) vram[(y + j) * 1024 + x + i] = rd16(d + o); }
}
static int shared_parts(const char* a, const char* b){
    int k = 0; while (*a && *b) { const char* x = strchr(a, '/'), *y = strchr(b, '/'); size_t la = x ? (size_t)(x - a) : strlen(a), lb = y ? (size_t)(y - b) : strlen(b);
        if (la != lb || memcmp(a, b, la)) break; k++; if (!x || !y) break; a = x + 1; b = y + 1; }
    return k;
}
static void tims_of_entry(ac3_catalog* c, int disc, int entry, timlist* l){
    unsigned n; u8* raw = gen_bpb_entry(c->bpb[disc], entry, &n); if (!raw) return;
    char path[64]; snprintf(path, sizeof path, "%03d", entry); walk(raw, n, path, 0, tim_leaf, l); free(raw);
}
static u16* build_vram(ac3_catalog* c, const ac3_entry* e){
    u16* vram = calloc(1024 * 512, 2); int entry = atoi(e->first.path);
    timlist base = { 0 }, own = { 0 };
    tims_of_entry(c, e->first.disc, 0, &base);                 /* shared effects/globals as the bottom layer */
    for (int i = 0; i < base.n; i++) tim_upload(vram, base.t[i].d, base.t[i].n);
    tims_of_entry(c, e->first.disc, entry, &own);
    /* farthest first, so the TIMs packed closest to the model win where positions overlap */
    int maxs = 0; for (int i = 0; i < own.n; i++) { int s = shared_parts(own.t[i].path, e->first.path); if (s > maxs) maxs = s; }
    for (int s = 0; s <= maxs; s++) for (int i = 0; i < own.n; i++) if (shared_parts(own.t[i].path, e->first.path) == s) tim_upload(vram, own.t[i].d, own.t[i].n);
    for (int i = 0; i < base.n; i++) free(base.t[i].d); for (int i = 0; i < own.n; i++) free(own.t[i].d);
    free(base.t); free(own.t); return vram;
}

/* ---------------------------------------------------------------- textures */
static int mat_key_eq(const ac3_tex* t, const ac3_poly* p){
    int textured = (p->code & 4) != 0, semi = (p->code & 2) != 0;
    if (t->textured != textured) return 0;
    if (!textured) return 1;
    return (t->tpage & 0x19f) == (p->tpage & 0x19f) && t->clut == p->clut && t->semi == semi;
}
int ac3_poly_material(const ac3_tex* t, int nt, const ac3_poly* p){ for (int i = 0; i < nt; i++) if (mat_key_eq(&t[i], p)) return i; return 0; }
static u16 texel(const u16* vram, u16 tpage, u16 clut, int u, int v){
    int mode = (tpage >> 7) & 3, tx = (tpage & 15) * 64, ty = ((tpage >> 4) & 1) * 256, cx = (clut & 63) * 16, cy = (clut >> 6) & 511;
    const u16* row = vram + ((ty + v) & 511) * 1024;
    if (mode == 0) { u16 w = row[(tx + (u >> 2)) & 1023]; return vram[cy * 1024 + ((cx + ((w >> ((u & 3) * 4)) & 15)) & 1023)]; }
    if (mode == 1) { u16 w = row[(tx + (u >> 1)) & 1023]; return vram[cy * 1024 + ((cx + ((w >> ((u & 1) * 8)) & 255)) & 1023)]; }
    return row[(tx + u) & 1023];
}
int ac3_mesh_textures(ac3_catalog* c, const ac3_entry* e, const ac3_mesh* m, ac3_tex** out){
    ac3_tex* t = 0; int nt = 0;
    for (int i = 0; i < m->np; i++) {
        const ac3_poly* p = &m->p[i]; int k;
        for (k = 0; k < nt; k++) if (mat_key_eq(&t[k], p)) break;
        if (k == nt) { t = realloc(t, (nt + 1) * sizeof *t); memset(&t[nt], 0, sizeof *t); t[nt].textured = (p->code & 4) != 0; t[nt].semi = (p->code & 2) != 0;
            t[nt].tpage = p->tpage; t[nt].clut = p->clut; t[nt].u0 = 255; t[nt].v0 = 255; t[nt].w = 0; t[nt].h = 0; nt++; }
        ac3_tex* m2 = &t[k];
        for (int j = 0; j < p->n; j++) { int u = p->uv[j][0], v = p->uv[j][1];
            if (u < m2->u0) m2->u0 = u; if (v < m2->v0) m2->v0 = v; if (u + 1 > m2->w) m2->w = u + 1; if (v + 1 > m2->h) m2->h = v + 1; }   /* w/h hold max+1 for now */
    }
    u16* vram = build_vram(c, e);
    for (int k = 0; k < nt; k++) {
        ac3_tex* x = &t[k];
        if (!x->textured) { x->u0 = x->v0 = 0; x->w = x->h = 1; x->rgba = malloc(4); memset(x->rgba, 255, 4); continue; }
        x->w -= x->u0; x->h -= x->v0; if (x->w < 1) x->w = 1; if (x->h < 1) x->h = 1;
        x->rgba = malloc((size_t)x->w * x->h * 4);
        for (int j = 0; j < x->h; j++) for (int i = 0; i < x->w; i++) {
            u16 v = texel(vram, x->tpage, x->clut, (x->u0 + i) & 255, (x->v0 + j) & 255); u8* o = x->rgba + 4 * (j * x->w + i);
            int r = v & 31, g = (v >> 5) & 31, b = (v >> 10) & 31;
            o[0] = (u8)(r << 3 | r >> 2); o[1] = (u8)(g << 3 | g >> 2); o[2] = (u8)(b << 3 | b >> 2);
            o[3] = v == 0 ? 0 : (x->semi && (v & 0x8000)) ? 128 : 255;
        }
    }
    free(vram); *out = t; return nt;
}
void ac3_textures_free(ac3_tex* t, int n){ for (int i = 0; i < n; i++) free(t[i].rgba); free(t); }

/* ---------------------------------------------------------------- PNG (deflate: LZ77 + fixed Huffman) */
static u32 crc_tab[256];
static u32 crc32b(u32 c, const u8* d, size_t n){
    if (!crc_tab[1]) for (u32 i = 0; i < 256; i++) { u32 x = i; for (int k = 0; k < 8; k++) x = x & 1 ? 0xedb88320u ^ (x >> 1) : x >> 1; crc_tab[i] = x; }
    c = ~c; for (size_t i = 0; i < n; i++) c = crc_tab[(c ^ d[i]) & 255] ^ (c >> 8); return ~c;
}
typedef struct { u8* d; size_t n, cap; u32 bits; int nb; } bw;
static void bw_byte(bw* w, u8 b){ if (w->n == w->cap) { w->cap = w->cap ? w->cap * 2 : 65536; w->d = realloc(w->d, w->cap); } w->d[w->n++] = b; }
static void bw_put(bw* w, u32 v, int n){ w->bits |= v << w->nb; w->nb += n; while (w->nb >= 8) { bw_byte(w, (u8)w->bits); w->bits >>= 8; w->nb -= 8; } }
static void bw_huff(bw* w, u32 code, int len){ u32 r = 0; for (int i = 0; i < len; i++) r |= ((code >> i) & 1) << (len - 1 - i); bw_put(w, r, len); }
static void lit(bw* w, int v){
    if (v < 144) bw_huff(w, 0x30 + v, 8); else if (v < 256) bw_huff(w, 0x190 + v - 144, 9);
    else if (v < 280) bw_huff(w, v - 256, 7); else bw_huff(w, 0xc0 + v - 280, 8);
}
static const u16 lbase[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
static const u8 lext[29] = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
static const u16 dbase[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
static const u8 dext[30] = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };
static void deflate_fixed(bw* w, const u8* d, size_t n){
    bw_put(w, 1, 1); bw_put(w, 1, 2);                         /* final block, fixed Huffman */
    enum { HB = 15, WIN = 32768 }; int* head = malloc(sizeof(int) << HB); int* prev = malloc(sizeof(int) * WIN);
    for (int i = 0; i < (1 << HB); i++) head[i] = -1;
    size_t i = 0;
    while (i < n) {
        int best = 0, bd = 0;
        if (i + 3 <= n) {
            u32 h = ((d[i] << 10) ^ (d[i + 1] << 5) ^ d[i + 2]) & ((1 << HB) - 1); int cand = head[h], tries = 32;
            while (cand >= 0 && i - (size_t)cand <= WIN && tries--) {
                int l = 0; size_t mx = n - i < 258 ? n - i : 258; while ((size_t)l < mx && d[cand + l] == d[i + l]) l++;
                if (l > best) { best = l; bd = (int)(i - cand); if (l == 258) break; }
                cand = prev[cand % WIN];
            }
            prev[i % WIN] = head[h]; head[h] = (int)i;
        }
        if (best >= 3) {
            int li = 28; while (lbase[li] > best) li--; lit(w, 257 + li); bw_put(w, best - lbase[li], lext[li]);
            int di = 29; while (dbase[di] > bd) di--; bw_huff(w, di, 5); bw_put(w, bd - dbase[di], dext[di]);
            for (int k = 1; k < best; k++) { size_t p = i + k; if (p + 3 <= n) { u32 h = ((d[p] << 10) ^ (d[p + 1] << 5) ^ d[p + 2]) & ((1 << HB) - 1); prev[p % WIN] = head[h]; head[h] = (int)p; } }
            i += best;
        } else { lit(w, d[i]); i++; }
    }
    lit(w, 256); if (w->nb) bw_put(w, 0, 8 - w->nb);
    free(head); free(prev);
}
static void be32(u8* p, u32 v){ p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static void chunk(bw* o, const char* type, const u8* d, u32 n){
    u8 h[8]; be32(h, n); memcpy(h + 4, type, 4); for (int i = 0; i < 8; i++) bw_byte(o, h[i]);
    for (u32 i = 0; i < n; i++) bw_byte(o, d[i]);
    u32 c = crc32b(0, (const u8*)type, 4); c = crc32b(c, d, n); u8 t[4]; be32(t, c); for (int i = 0; i < 4; i++) bw_byte(o, t[i]);
}
unsigned char* ac3_png_encode(const uint8_t* px, int w, int h, int ch, size_t* outn){
    size_t rn = (size_t)w * ch + 1, rawn = rn * h; u8* raw = malloc(rawn);
    for (int y = 0; y < h; y++) {          /* filter: Sub (1) on every row, cheap and helps flat areas */
        u8* r = raw + y * rn; const u8* s = px + (size_t)y * w * ch; r[0] = 1;
        for (int x = 0; x < w * ch; x++) r[1 + x] = (u8)(s[x] - (x >= ch ? s[x - ch] : 0));
    }
    bw z = { 0 }; bw_byte(&z, 0x78); bw_byte(&z, 0x01); deflate_fixed(&z, raw, rawn);
    u32 a = 1, b = 0; for (size_t i = 0; i < rawn; i++) { a = (a + raw[i]) % 65521; b = (b + a) % 65521; }
    u8 ad[4]; be32(ad, b << 16 | a); for (int i = 0; i < 4; i++) bw_byte(&z, ad[i]);
    free(raw);
    bw o = { 0 }; static const u8 sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 }; for (int i = 0; i < 8; i++) bw_byte(&o, sig[i]);
    u8 ih[13]; be32(ih, (u32)w); be32(ih + 4, (u32)h); ih[8] = 8; ih[9] = ch == 4 ? 6 : 2; ih[10] = ih[11] = ih[12] = 0;
    chunk(&o, "IHDR", ih, 13); chunk(&o, "IDAT", z.d, (u32)z.n); chunk(&o, "IEND", 0, 0); free(z.d);
    *outn = o.n; return o.d;
}
int ac3_write_png(const char* path, const uint8_t* px, int w, int h, int ch){
    size_t n; u8* d = ac3_png_encode(px, w, h, ch, &n); FILE* f = fopen(path, "wb"); if (!f) { free(d); return 0; }
    fwrite(d, 1, n, f); fclose(f); free(d); return 1;
}

/* ---------------------------------------------------------------- glTF binary */
typedef struct { char* s; size_t n, cap; } sb;
static void sbf(sb* b, const char* fmt, ...){
    va_list ap; char tmp[1024]; va_start(ap, fmt); int k = vsnprintf(tmp, sizeof tmp, fmt, ap); va_end(ap);
    if (k < 0) return; if (b->n + k + 1 > b->cap) { b->cap = (b->n + k + 1) * 2; b->s = realloc(b->s, b->cap); }
    memcpy(b->s + b->n, tmp, k + 1); b->n += k;
}
static void blob(bw* b, const void* d, size_t n){ const u8* p = d; for (size_t i = 0; i < n; i++) bw_byte(b, p[i]); while (b->n & 3) bw_byte(b, 0); }
/* corner order of the triangles of a polygon, counter-clockwise in output space (the game's own order is
   clockwise there: its front faces are the ones with a positive NCLIP in y-down screen space) */
static void tri_corners(const ac3_poly* p, int t, int* c){ (void)p; if (t == 0) { c[0] = 0; c[1] = 2; c[2] = 1; } else { c[0] = 1; c[1] = 2; c[2] = 3; } }
/* triangle tt of polygon p exists (quads with a repeated corner are triangles) */
static int tri_ok(const ac3_poly* p, int tt){ int c[3]; if (tt >= (p->n == 4 ? 2 : 1)) return 0; tri_corners(p, tt, c);
    return p->idx[c[0]] != p->idx[c[1]] && p->idx[c[1]] != p->idx[c[2]] && p->idx[c[0]] != p->idx[c[2]]; }
int ac3_export_glb(const ac3_mesh* m, const ac3_tex* t, int nt, const char* name, float scale, int nearest, const char* out_path){
    bw bin = { 0 }; sb js = { 0 };
    typedef struct { size_t off, len; } view; view* views = 0; int nviews = 0;
    #define ADDVIEW(o, l) do { views = realloc(views, (nviews + 1) * sizeof(view)); views[nviews].off = (o); views[nviews].len = (l); nviews++; } while (0)
    sb acc = { 0 }, prims = { 0 }; int nacc = 0, nprim = 0;
    for (int k = 0; k < nt; k++) {
        /* count triangles of this material */
        int ntri = 0;
        for (int i = 0; i < m->np; i++) { const ac3_poly* p = &m->p[i]; if (ac3_poly_material(t, nt, p) != k) continue; ntri += tri_ok(p, 0) + tri_ok(p, 1); }
        if (!ntri) continue;
        float* pos = malloc(sizeof(float) * 9 * ntri), *nrm = malloc(sizeof(float) * 9 * ntri), *uv = malloc(sizeof(float) * 6 * ntri), *col = malloc(sizeof(float) * 9 * ntri);
        int q = 0; float mn[3] = { 1e30f, 1e30f, 1e30f }, mx[3] = { -1e30f, -1e30f, -1e30f };
        for (int i = 0; i < m->np; i++) {
            const ac3_poly* p = &m->p[i]; if (ac3_poly_material(t, nt, p) != k) continue;
            for (int tt = 0; tt < 2; tt++) {
                if (!tri_ok(p, tt)) continue;
                int c[3]; tri_corners(p, tt, c); float P[3][3];
                for (int j = 0; j < 3; j++) ac3_vertex_pos(m->v[p->idx[c[j]]], scale, P[j]);
                float ax = P[1][0] - P[0][0], ay = P[1][1] - P[0][1], az = P[1][2] - P[0][2], bx = P[2][0] - P[0][0], by = P[2][1] - P[0][1], bz = P[2][2] - P[0][2];
                float nx = ay * bz - az * by, ny = az * bx - ax * bz, nz = ax * by - ay * bx, l = sqrtf(nx * nx + ny * ny + nz * nz);
                if (l > 0) { nx /= l; ny /= l; nz /= l; } else { nx = 0; ny = 1; nz = 0; }
                for (int j = 0; j < 3; j++) {
                    for (int a = 0; a < 3; a++) { pos[q * 3 + a] = P[j][a]; if (P[j][a] < mn[a]) mn[a] = P[j][a]; if (P[j][a] > mx[a]) mx[a] = P[j][a]; }
                    nrm[q * 3] = nx; nrm[q * 3 + 1] = ny; nrm[q * 3 + 2] = nz;
                    const ac3_tex* x = &t[k];
                    uv[q * 2] = x->textured ? (p->uv[c[j]][0] - x->u0 + 0.5f) / x->w : 0.5f;
                    uv[q * 2 + 1] = x->textured ? (p->uv[c[j]][1] - x->v0 + 0.5f) / x->h : 0.5f;
                    for (int a = 0; a < 3; a++) { float v = (p->code & 1) && x->textured ? 1.0f : p->col[c[j]][a] / (x->textured ? 128.0f : 255.0f); col[q * 3 + a] = v > 1 ? 1 : v; }
                    q++;
                }
            }
        }
        size_t o;
        o = bin.n; blob(&bin, pos, sizeof(float) * 9 * ntri); ADDVIEW(o, sizeof(float) * 9 * ntri);
        sbf(&acc, "%s{\"bufferView\":%d,\"componentType\":5126,\"count\":%d,\"type\":\"VEC3\",\"min\":[%.9g,%.9g,%.9g],\"max\":[%.9g,%.9g,%.9g]}", nacc ? "," : "", nviews - 1, ntri * 3, mn[0], mn[1], mn[2], mx[0], mx[1], mx[2]); int apos = nacc++;
        o = bin.n; blob(&bin, nrm, sizeof(float) * 9 * ntri); ADDVIEW(o, sizeof(float) * 9 * ntri);
        sbf(&acc, ",{\"bufferView\":%d,\"componentType\":5126,\"count\":%d,\"type\":\"VEC3\"}", nviews - 1, ntri * 3); int anrm = nacc++;
        o = bin.n; blob(&bin, uv, sizeof(float) * 6 * ntri); ADDVIEW(o, sizeof(float) * 6 * ntri);
        sbf(&acc, ",{\"bufferView\":%d,\"componentType\":5126,\"count\":%d,\"type\":\"VEC2\"}", nviews - 1, ntri * 3); int auv = nacc++;
        o = bin.n; blob(&bin, col, sizeof(float) * 9 * ntri); ADDVIEW(o, sizeof(float) * 9 * ntri);
        sbf(&acc, ",{\"bufferView\":%d,\"componentType\":5126,\"count\":%d,\"type\":\"VEC3\"}", nviews - 1, ntri * 3); int acol = nacc++;
        sbf(&prims, "%s{\"attributes\":{\"POSITION\":%d,\"NORMAL\":%d,\"TEXCOORD_0\":%d,\"COLOR_0\":%d},\"material\":%d}", nprim ? "," : "", apos, anrm, auv, acol, k); nprim++;
        free(pos); free(nrm); free(uv); free(col);
    }
    if (!nprim) { free(bin.d); free(js.s); free(acc.s); free(prims.s); free(views); return 0; }
    /* images */
    int* img_view = malloc(sizeof(int) * (nt + 1));
    for (int k = 0; k < nt; k++) {
        size_t pn; u8* png = ac3_png_encode(t[k].rgba, t[k].w, t[k].h, 4, &pn);
        size_t o = bin.n; blob(&bin, png, pn); ADDVIEW(o, pn); img_view[k] = nviews - 1; free(png);
    }
    sbf(&js, "{\"asset\":{\"version\":\"2.0\",\"generator\":\"AC3 recomp model tool\"},\"extensionsUsed\":[\"KHR_materials_unlit\"],\"scene\":0,\"scenes\":[{\"nodes\":[0]}],");
    sbf(&js, "\"nodes\":[{\"mesh\":0,\"name\":\"%s\"}],\"meshes\":[{\"name\":\"%s\",\"primitives\":[", name, name);
    if (prims.s) sbf(&js, "%s", "");
    { size_t need = js.n + prims.n + 1; if (need > js.cap) { js.cap = need * 2; js.s = realloc(js.s, js.cap); } memcpy(js.s + js.n, prims.s, prims.n + 1); js.n += prims.n; }
    sbf(&js, "]}],\"accessors\":[");
    { size_t need = js.n + acc.n + 1; if (need > js.cap) { js.cap = need * 2; js.s = realloc(js.s, js.cap); } memcpy(js.s + js.n, acc.s, acc.n + 1); js.n += acc.n; }
    sbf(&js, "],\"bufferViews\":[");
    for (int i = 0; i < nviews; i++) sbf(&js, "%s{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu}", i ? "," : "", views[i].off, views[i].len);
    sbf(&js, "],\"buffers\":[{\"byteLength\":%zu}],", bin.n);
    sbf(&js, "\"samplers\":[{\"magFilter\":%d,\"minFilter\":%d,\"wrapS\":33071,\"wrapT\":33071}],", nearest ? 9728 : 9729, nearest ? 9728 : 9729);
    sbf(&js, "\"images\":["); for (int k = 0; k < nt; k++) sbf(&js, "%s{\"bufferView\":%d,\"mimeType\":\"image/png\"}", k ? "," : "", img_view[k]);
    sbf(&js, "],\"textures\":["); for (int k = 0; k < nt; k++) sbf(&js, "%s{\"sampler\":0,\"source\":%d}", k ? "," : "", k);
    sbf(&js, "],\"materials\":[");
    for (int k = 0; k < nt; k++) {
        const char* mode = t[k].semi ? "BLEND" : "MASK";
        sbf(&js, "%s{\"name\":\"tp%03x_clut%04x%s\",\"pbrMetallicRoughness\":{\"baseColorTexture\":{\"index\":%d},\"metallicFactor\":0,\"roughnessFactor\":1},\"alphaMode\":\"%s\"%s,\"doubleSided\":false,\"extensions\":{\"KHR_materials_unlit\":{}}}",
            k ? "," : "", t[k].tpage & 0x1ff, t[k].clut, t[k].semi ? "_semi" : "", k, mode, t[k].semi ? "" : ",\"alphaCutoff\":0.5");
    }
    sbf(&js, "]}");
    while (js.n & 3) sbf(&js, " ");
    FILE* f = fopen(out_path, "wb");
    int ok = 0;
    if (f) {
        u32 total = 12 + 8 + (u32)js.n + 8 + (u32)bin.n;
        u32 h[3] = { 0x46546c67, 2, total }; fwrite(h, 4, 3, f);
        u32 c1[2] = { (u32)js.n, 0x4e4f534a }; fwrite(c1, 4, 2, f); fwrite(js.s, 1, js.n, f);
        u32 c2[2] = { (u32)bin.n, 0x004e4942 }; fwrite(c2, 4, 2, f); fwrite(bin.d, 1, bin.n, f);
        ok = !ferror(f); fclose(f);
    }
    free(img_view); free(bin.d); free(js.s); free(acc.s); free(prims.s); free(views);
    return ok;
}

/* ---------------------------------------------------------------- software preview */
uint8_t* ac3_render(const ac3_mesh* m, const ac3_tex* t, int nt, int W, int H, float yaw, float pitch, int textured, int wire){
    u8* img = malloc((size_t)W * H * 3); float* zb = malloc(sizeof(float) * W * H);
    for (int i = 0; i < W * H; i++) { img[i * 3] = 40; img[i * 3 + 1] = 44; img[i * 3 + 2] = 52; zb[i] = 1e30f; }
    float mn[3] = { 1e30f, 1e30f, 1e30f }, mx[3] = { -1e30f, -1e30f, -1e30f };
    for (int i = 0; i < m->nv; i++) { float p[3]; ac3_vertex_pos(m->v[i], 1, p); for (int a = 0; a < 3; a++) { if (p[a] < mn[a]) mn[a] = p[a]; if (p[a] > mx[a]) mx[a] = p[a]; } }
    float ctr[3] = { (mn[0] + mx[0]) / 2, (mn[1] + mx[1]) / 2, (mn[2] + mx[2]) / 2 }, rad = 0;
    for (int a = 0; a < 3; a++) if (mx[a] - mn[a] > rad) rad = mx[a] - mn[a];
    float cy = cosf(yaw * 3.14159265f / 180), sy = sinf(yaw * 3.14159265f / 180), cp = cosf(pitch * 3.14159265f / 180), spp = sinf(pitch * 3.14159265f / 180);
    float dist = rad * 1.6f + 1, f = H * 1.2f;
    for (int i = 0; i < m->np; i++) {
        const ac3_poly* p = &m->p[i]; int k = ac3_poly_material(t, nt, p); const ac3_tex* x = &t[k];
        for (int tt = 0; tt < 2; tt++) {
            if (!tri_ok(p, tt)) continue;
            int c[3]; tri_corners(p, tt, c); float S[3][3], U[3][2], Cc[3][3];
            for (int j = 0; j < 3; j++) {
                float q[3]; ac3_vertex_pos(m->v[p->idx[c[j]]], 1, q); for (int a = 0; a < 3; a++) q[a] -= ctr[a];
                float x1 = q[0] * cy + q[2] * sy, z1 = -q[0] * sy + q[2] * cy;        /* yaw about y */
                float y2 = q[1] * cp - z1 * spp, z2 = q[1] * spp + z1 * cp;          /* pitch about x */
                float zc = dist - z2;                                                /* camera on +z looking -z */
                S[j][0] = W / 2 + x1 * f / zc; S[j][1] = H / 2 - y2 * f / zc; S[j][2] = zc;
                U[j][0] = (float)p->uv[c[j]][0]; U[j][1] = (float)p->uv[c[j]][1];
                for (int a = 0; a < 3; a++) Cc[j][a] = p->col[c[j]][a];
            }
            float area = (S[1][0] - S[0][0]) * (S[2][1] - S[0][1]) - (S[2][0] - S[0][0]) * (S[1][1] - S[0][1]);
            if (area >= 0) continue;                       /* back face (screen y down: front faces are counter-clockwise -> negative) */
            int x0 = (int)floorf(fminf(S[0][0], fminf(S[1][0], S[2][0]))), x1 = (int)ceilf(fmaxf(S[0][0], fmaxf(S[1][0], S[2][0])));
            int y0 = (int)floorf(fminf(S[0][1], fminf(S[1][1], S[2][1]))), y1 = (int)ceilf(fmaxf(S[0][1], fmaxf(S[1][1], S[2][1])));
            if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 >= W) x1 = W - 1; if (y1 >= H) y1 = H - 1;
            for (int yy = y0; yy <= y1; yy++) for (int xx = x0; xx <= x1; xx++) {
                float px = xx + 0.5f, py = yy + 0.5f;
                float w0 = ((S[1][0] - px) * (S[2][1] - py) - (S[2][0] - px) * (S[1][1] - py)) / area;
                float w1 = ((S[2][0] - px) * (S[0][1] - py) - (S[0][0] - px) * (S[2][1] - py)) / area;
                float w2 = 1 - w0 - w1;
                if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                if (wire && w0 > 0.03f && w1 > 0.03f && w2 > 0.03f) continue;
                float iz = w0 / S[0][2] + w1 / S[1][2] + w2 / S[2][2], z = 1 / iz;
                if (z >= zb[yy * W + xx]) continue;
                float r = 255, g = 255, b = 255, cr = (w0 * Cc[0][0] / S[0][2] + w1 * Cc[1][0] / S[1][2] + w2 * Cc[2][0] / S[2][2]) * z,
                      cg = (w0 * Cc[0][1] / S[0][2] + w1 * Cc[1][1] / S[1][2] + w2 * Cc[2][1] / S[2][2]) * z, cb = (w0 * Cc[0][2] / S[0][2] + w1 * Cc[1][2] / S[1][2] + w2 * Cc[2][2] / S[2][2]) * z;
                if (textured && x->textured) {
                    float u = (w0 * U[0][0] / S[0][2] + w1 * U[1][0] / S[1][2] + w2 * U[2][0] / S[2][2]) * z, v = (w0 * U[0][1] / S[0][2] + w1 * U[1][1] / S[1][2] + w2 * U[2][1] / S[2][2]) * z;
                    int iu = (int)u - x->u0, iv = (int)v - x->v0; if (iu < 0) iu = 0; if (iv < 0) iv = 0; if (iu >= x->w) iu = x->w - 1; if (iv >= x->h) iv = x->h - 1;
                    const u8* tx = x->rgba + 4 * (iv * x->w + iu); if (tx[3] == 0) continue;
                    float s = (p->code & 1) ? 1.0f : 1.0f / 128; if (p->code & 1) { cr = cg = cb = 1; }
                    r = tx[0] * cr * s; g = tx[1] * cg * s; b = tx[2] * cb * s;
                } else if (x->textured) { r = cr * 1.6f; g = cg * 1.6f; b = cb * 1.6f; } else { r = cr; g = cg; b = cb; }
                if (wire) { r = g = b = 230; }
                zb[yy * W + xx] = z; u8* o = img + 3 * (yy * W + xx);
                o[0] = (u8)(r > 255 ? 255 : r); o[1] = (u8)(g > 255 ? 255 : g); o[2] = (u8)(b > 255 ? 255 : b);
            }
        }
    }
    free(zb); return img;
}
