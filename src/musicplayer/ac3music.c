/* Ace Combat 3 music library (see ac3music.h). Reads the player's own disc images; nothing from the game ships. */
#include "ac3music.h"
#include "../builder/gen_core.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { int32_t p1[2], p2[2]; } xa_state;
int xa_decode_sector(xa_state* st, const uint8_t* data, int stereo, int16_t* out);   /* src/formats/xa.c */

#define RAW 2352
static uint32_t rd32(const uint8_t* p){ return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static int is_audio(const uint8_t* s, int ch){ return s[17] == ch && (s[18] & 0x04) && (s[18] & 0x20) && !(s[19] & 0x10); }
static int sec_rate(const uint8_t* s){ return (s[19] & 0x04) ? 18900 : 37800; }
static int sec_chans(const uint8_t* s){ return (s[19] & 0x01) ? 2 : 1; }
static uint64_t fnv(const uint8_t* d, size_t n, uint64_t h){ for (size_t i = 0; i < n; i++) { h ^= d[i]; h *= 0x100000001b3ULL; } return h; }

typedef struct { uint32_t w, off; } sph_ent;

/* first audio sector of a stream: rate/channels, a fingerprint of its opening, and the share of sectors that are
   this channel's audio (to estimate the length without decoding) */
static int probe(gen_disc* d, ac3_track* t, uint64_t* fp){
    enum { N = 96 }; uint8_t* buf = malloc((size_t)N * RAW); int got = gen_disc_raw(d, t->lba, N, buf);
    int first = -1, hits = 0; uint64_t h = 0xcbf29ce484222325ULL; int hashed = 0;
    for (int i = 0; i < got; i++) { const uint8_t* s = buf + (size_t)i * RAW; if (!is_audio(s, t->chbyte)) continue;
        if (first < 0) { first = i; t->rate = sec_rate(s); t->chans = sec_chans(s); }
        hits++; if (hashed < 6) { h = fnv(s + 24, 2304, h); hashed++; } }
    free(buf); if (first < 0) return -1;
    *fp = h;
    double frac = (double)hits / (got - first > 0 ? got - first : 1);
    double fps = t->chans == 2 ? 2016.0 : 4032.0;             /* frames per sector */
    t->secs = t->end > t->lba ? (t->end - t->lba) * frac * fps / t->rate : 0;
    return 0;
}

ac3_music* ac3m_open(const char** paths, int n){
    ac3_music* m = calloc(1, sizeof *m);
    /* open discs; Japan disc 1 before disc 2, Japan before USA */
    struct { gen_disc* d; int kind, no; } dd[8]; int nd = 0;
    for (int i = 0; i < n && nd < 8; i++) {
        char img[1024]; gen_resolve_image(paths[i], img, sizeof img);
        gen_disc* d = gen_disc_open(img); if (!d) continue;
        int kind = 0, no = 1, known = 0; gen_disc_ident(d, &kind, &no, &known);
        unsigned lb, sz; if (!kind || gen_disc_file_lba(d, "ACE.SPH", &lb, &sz) || gen_disc_file_lba(d, "ACE.SPB", &lb, &sz)) { gen_disc_close(d); continue; }
        int dup = 0; for (int k = 0; k < nd; k++) if (dd[k].kind == kind && dd[k].no == no) dup = 1;
        if (dup) { gen_disc_close(d); continue; }
        dd[nd].d = d; dd[nd].kind = kind; dd[nd].no = no; nd++;
    }
    for (int a = 0; a < nd; a++) for (int b = a + 1; b < nd; b++) {
        int ka = dd[a].kind * 10 + dd[a].no, kb = dd[b].kind * 10 + dd[b].no;
        if (kb < ka) { __typeof__(dd[0]) t = dd[a]; dd[a] = dd[b]; dd[b] = t; } }
    uint64_t* fps = 0; int cap = 0;
    int jp_seen[1024] = { 0 };                                     /* Japan entries already taken from disc 1 */
    int counter[2][2] = { { 0 } };                                 /* [usa][kind] */
    for (int k = 0; k < nd && m->ndisc < 4; k++) {
        gen_disc* d = dd[k].d; int usa = dd[k].kind == GEN_DISC_USA, no = dd[k].no; int di = m->ndisc++;
        m->disc[di] = d; m->bpb[di] = gen_bpb_open(d); m->usa[di] = usa;
        snprintf(m->disc_name[di], sizeof m->disc_name[di], "%s", usa ? "USA" : no == 2 ? "Japan disc 2" : "Japan disc 1");
        unsigned spb, sz; gen_disc_file_lba(d, "ACE.SPB", &spb, &sz);
        unsigned sn; uint8_t* sph = gen_disc_file(d, "ACE.SPH", &sn); if (!sph || sn < 20) { free(sph); continue; }
        int ne = (int)rd32(sph + 16); if (20 + 8 * ne > (int)sn) ne = (sn - 20) / 8; if (ne > 1024) ne = 1024;
        sph_ent* e = malloc(sizeof(sph_ent) * (ne + 1));
        for (int i = 0; i < ne; i++) { e[i].w = rd32(sph + 20 + 8 * i); e[i].off = rd32(sph + 24 + 8 * i); }
        free(sph);
        uint32_t onbit = usa ? 0 : no == 2 ? 0x40 : 0x80;
        for (int i = 0; i < ne; i++) {
            uint32_t fl = e[i].w >> 24, type = fl & 15; if (type != 3 && type != 8) continue;
            if (onbit && !(fl & onbit)) continue;
            if (!usa && jp_seen[i]) continue;
            ac3_track t; memset(&t, 0, sizeof t);
            t.kind = type == 3 ? AC3M_MUSIC : AC3M_MOVIE; t.disc = di; t.sph = i; t.usa = usa;
            t.chbyte = (int)((e[i].w >> 21) & 7) * 4; t.lba = spb + e[i].off;
            if (type == 8) t.end = t.lba + (e[i].w & 0x1fffff);
            else {                                                     /* until the next song on this channel */
                uint32_t best = 0;
                for (int j = 0; j < ne; j++) { uint32_t f2 = e[j].w >> 24; if ((f2 & 15) != 3 || (onbit && !(f2 & onbit))) continue;
                    if ((int)((e[j].w >> 21) & 7) * 4 != t.chbyte || e[j].off <= e[i].off) continue;
                    if (!best || spb + e[j].off < best) best = spb + e[j].off; }
                t.end = best ? best : 0;                               /* 0: open-ended, stops where the channel does */
            }
            uint64_t fp; uint32_t save_end = t.end; if (!t.end) t.end = t.lba + 24000;
            if (probe(d, &t, &fp)) continue;
            if (!save_end) { t.end = 0; t.secs = 0; }
            /* the same audio already listed (Japan + USA share most music)? */
            int dup = 0; for (int q = 0; q < m->nt; q++) if (fps[q] == fp && m->t[q].kind == t.kind) dup = 1;
            if (dup) continue;
            if (!usa) jp_seen[i] = 1;
            t.number = ++counter[usa][t.kind];
            snprintf(t.name, sizeof t.name, "%s %02d", t.kind == AC3M_MUSIC ? "BGM" : "MOVIE", t.number);
            snprintf(t.tag, sizeof t.tag, "%s", usa ? "US" : "JP");
            if (m->nt == cap) { cap = cap ? cap * 2 : 64; m->t = realloc(m->t, cap * sizeof(ac3_track)); fps = realloc(fps, cap * sizeof(uint64_t)); }
            fps[m->nt] = fp; m->t[m->nt++] = t;
        }
        free(e);
    }
    for (int k = m->ndisc; k < nd; k++) gen_disc_close(dd[k].d);
    free(fps);
    /* music first, then movies; each in disc order */
    for (int a = 1; a < m->nt; a++) { ac3_track x = m->t[a]; int b = a - 1;
        while (b >= 0 && (m->t[b].kind > x.kind || (m->t[b].kind == x.kind && m->t[b].usa > x.usa))) { m->t[b + 1] = m->t[b]; b--; }
        m->t[b + 1] = x; }
    return m;
}

void ac3m_close(ac3_music* m){
    if (!m) return;
    for (int i = 0; i < m->ndisc; i++) { if (m->bpb[i]) gen_bpb_close(m->bpb[i]); gen_disc_close(m->disc[i]); }
    free(m->t); free(m);
}

int16_t* ac3m_decode(ac3_music* m, int ti, int* frames, int* rate, int* chans, ac3m_progress_fn prog, void* ctx){
    if (!m || ti < 0 || ti >= m->nt) return 0;
    ac3_track* t = &m->t[ti]; gen_disc* d = m->disc[t->disc];
    uint32_t end = t->end ? t->end : t->lba + 60000;              /* open-ended: until the channel stops */
    size_t cap = 1 << 20, n = 0; int16_t* pcm = malloc(cap * sizeof(int16_t));
    enum { CH = 256 }; uint8_t* buf = malloc((size_t)CH * RAW);
    xa_state st; memset(&st, 0, sizeof st);
    int r0 = 0, c0 = 0; uint32_t last_hit = t->lba;
    for (uint32_t l = t->lba; l < end; l += CH) {
        uint32_t want = end - l < CH ? end - l : CH; int got = gen_disc_raw(d, l, want, buf); if (got <= 0) break;
        int stop = 0;
        for (int i = 0; i < got; i++) {
            const uint8_t* s = buf + (size_t)i * RAW;
            if (!is_audio(s, t->chbyte)) { if (!t->end && l + i - last_hit > 2048) { stop = 1; break; } continue; }
            if (!r0) { r0 = sec_rate(s); c0 = sec_chans(s); }
            else if (sec_rate(s) != r0 || sec_chans(s) != c0) { stop = 1; break; }
            last_hit = l + i;
            if (n + 4032 * 2 > cap) { cap *= 2; pcm = realloc(pcm, cap * sizeof(int16_t)); }
            int fr = xa_decode_sector(&st, s + 24, c0 == 2, pcm + n);
            n += (size_t)fr * c0;
        }
        if (prog) prog(ctx, (int)(l - t->lba), (int)(end - t->lba));
        if (stop || got < (int)want) break;
    }
    free(buf);
    if (!r0 || !n) { free(pcm); return 0; }
    /* trim: trailing silence (keep 0.3 s), and a long silent lead-in (keep 0.1 s) */
    size_t fr = n / c0, last = 0, first = fr;
    for (size_t i = 0; i < fr; i++) { int loud = 0; for (int c = 0; c < c0; c++) { int v = pcm[i * c0 + c]; if (v > 64 || v < -64) loud = 1; }
        if (loud) { if (first == fr) first = i; last = i; } }
    if (first == fr) first = 0;
    size_t e = last + (size_t)(r0 * 0.3); if (e > fr) e = fr;
    size_t b = first > (size_t)r0 ? first - (size_t)(r0 / 10) : 0;
    if (b) memmove(pcm, pcm + b * c0, (e - b) * c0 * sizeof(int16_t));
    fr = e - b;
    *frames = (int)fr; *rate = r0; *chans = c0;
    t->secs = (double)fr / r0; t->decoded = 1; t->rate = r0; t->chans = c0;
    return pcm;
}

/* ---------------------------------------------------------------- WAV */
static void w16(FILE* f, unsigned v){ fputc(v & 255, f); fputc(v >> 8 & 255, f); }
static void w32(FILE* f, uint32_t v){ w16(f, v & 0xffff); w16(f, v >> 16); }
int ac3m_write_wav(const char* path, const int16_t* pcm, int frames, int rate, int chans){
    FILE* f = fopen(path, "wb"); if (!f) return -1;
    uint32_t bytes = (uint32_t)frames * chans * 2;
    fwrite("RIFF", 1, 4, f); w32(f, 36 + bytes); fwrite("WAVEfmt ", 1, 8, f); w32(f, 16); w16(f, 1); w16(f, chans);
    w32(f, rate); w32(f, rate * chans * 2); w16(f, chans * 2); w16(f, 16); fwrite("data", 1, 4, f); w32(f, bytes);
    for (size_t i = 0; i < (size_t)frames * chans; i++) w16(f, (uint16_t)pcm[i]);   /* little-endian on any host */
    int ok = !ferror(f); fclose(f); return ok ? 0 : -1;
}

/* ---------------------------------------------------------------- TIM -> RGBA */
uint8_t* ac3m_load_tim(ac3_music* m, const char* path, int* W, int* H){
    for (int k = 0; k < m->ndisc; k++) { uint8_t* r = ac3m_load_tim_disc(m, k, path, W, H); if (r) return r; }
    return 0;
}
uint8_t* ac3m_load_tim_disc(ac3_music* m, int k, const char* path, int* W, int* H){
    if (k >= 0 && k < m->ndisc) {
        unsigned n; uint8_t* d = gen_bpb_get(m->bpb[k], path, &n); if (!d) return 0;
        if (n < 20 || rd32(d) != 0x10) { free(d); return 0; }
        uint32_t fl = rd32(d + 4), pm = fl & 7, p = 8; const uint8_t* cl = 0; uint32_t ncl = 0;
        if (fl & 8) { uint32_t bl = rd32(d + p); ncl = (uint32_t)(d[p + 8] | d[p + 9] << 8) * (d[p + 10] | d[p + 11] << 8); cl = d + p + 12; p += bl; }
        uint32_t w = d[p + 8] | d[p + 9] << 8, h = d[p + 10] | d[p + 11] << 8; const uint8_t* px = d + p + 12;
        uint32_t ww = pm == 0 ? w * 4 : pm == 1 ? w * 2 : w;
        if (pm > 2 || p + 12 + w * 2 * h > n) { free(d); return 0; }
        uint8_t* o = calloc((size_t)ww * h, 4);
        for (uint32_t i = 0; i < ww * h; i++) {
            uint32_t c;
            if (pm == 0) { uint32_t k2 = (px[i / 2] >> (4 * (i & 1))) & 15; c = k2 < ncl ? (uint32_t)(cl[2 * k2] | cl[2 * k2 + 1] << 8) : 0; }
            else if (pm == 1) { uint32_t k2 = px[i]; c = k2 < ncl ? (uint32_t)(cl[2 * k2] | cl[2 * k2 + 1] << 8) : 0; }
            else c = px[2 * i] | px[2 * i + 1] << 8;
            if (!c) continue;
            o[i * 4] = (c & 31) << 3; o[i * 4 + 1] = (c >> 5 & 31) << 3; o[i * 4 + 2] = (c >> 10 & 31) << 3; o[i * 4 + 3] = 255;
        }
        free(d); *W = (int)ww; *H = (int)h; return o;
    }
    return 0;
}
