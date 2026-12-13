/* Small lossless FLAC encoder (16-bit PCM, 1-2 channels): fixed predictors (order 0-4) with Rice-coded residuals
   and partition search, stereo decorrelation (left/side, right/side, mid/side), STREAMINFO with MD5 and frame
   sizes, VORBIS_COMMENT tags. Written for the AC3 music exporter; output verified with the reference `flac -t`. */
#include "ac3music.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------- MD5 (RFC 1321) */
typedef struct { uint32_t a, b, c, d; uint64_t len; uint8_t buf[64]; int n; } md5_t;
static const uint32_t MK[64] = {
    0xd76aa478,0xe8c7b756,0x242070db,0xc1bdceee,0xf57c0faf,0x4787c62a,0xa8304613,0xfd469501,0x698098d8,0x8b44f7af,0xffff5bb1,0x895cd7be,0x6b901122,0xfd987193,0xa679438e,0x49b40821,
    0xf61e2562,0xc040b340,0x265e5a51,0xe9b6c7aa,0xd62f105d,0x02441453,0xd8a1e681,0xe7d3fbc8,0x21e1cde6,0xc33707d6,0xf4d50d87,0x455a14ed,0xa9e3e905,0xfcefa3f8,0x676f02d9,0x8d2a4c8a,
    0xfffa3942,0x8771f681,0x6d9d6122,0xfde5380c,0xa4beea44,0x4bdecfa9,0xf6bb4b60,0xbebfbc70,0x289b7ec6,0xeaa127fa,0xd4ef3085,0x04881d05,0xd9d4d039,0xe6db99e5,0x1fa27cf8,0xc4ac5665,
    0xf4292244,0x432aff97,0xab9423a7,0xfc93a039,0x655b59c3,0x8f0ccc92,0xffeff47d,0x85845dd1,0x6fa87e4f,0xfe2ce6e0,0xa3014314,0x4e0811a1,0xf7537e82,0xbd3af235,0x2ad7d2bb,0xeb86d391 };
static const int MR[64] = { 7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22, 5,9,14,20,5,9,14,20,5,9,14,20,5,9,14,20,
                            4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23, 6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21 };
static uint32_t rol(uint32_t x, int c){ return x << c | x >> (32 - c); }
static void md5_block(md5_t* s, const uint8_t* p){
    uint32_t w[16]; for (int i = 0; i < 16; i++) w[i] = p[4 * i] | p[4 * i + 1] << 8 | p[4 * i + 2] << 16 | (uint32_t)p[4 * i + 3] << 24;
    uint32_t a = s->a, b = s->b, c = s->c, d = s->d;
    for (int i = 0; i < 64; i++) {
        uint32_t f; int g;
        if (i < 16) { f = (b & c) | (~b & d); g = i; } else if (i < 32) { f = (d & b) | (~d & c); g = (5 * i + 1) & 15; }
        else if (i < 48) { f = b ^ c ^ d; g = (3 * i + 5) & 15; } else { f = c ^ (b | ~d); g = (7 * i) & 15; }
        uint32_t t = d; d = c; c = b; b = b + rol(a + f + MK[i] + w[g], MR[i]); a = t;
    }
    s->a += a; s->b += b; s->c += c; s->d += d;
}
static void md5_init(md5_t* s){ s->a = 0x67452301; s->b = 0xefcdab89; s->c = 0x98badcfe; s->d = 0x10325476; s->len = 0; s->n = 0; }
static void md5_add(md5_t* s, const uint8_t* p, size_t n){ s->len += n; while (n--) { s->buf[s->n++] = *p++; if (s->n == 64) { md5_block(s, s->buf); s->n = 0; } } }
static void md5_done(md5_t* s, uint8_t out[16]){
    uint64_t bits = s->len * 8; uint8_t pad = 0x80; md5_add(s, &pad, 1); pad = 0; while (s->n != 56) md5_add(s, &pad, 1);
    for (int i = 0; i < 8; i++) { uint8_t b = (uint8_t)(bits >> (8 * i)); md5_add(s, &b, 1); }
    uint32_t v[4] = { s->a, s->b, s->c, s->d }; for (int i = 0; i < 16; i++) out[i] = (uint8_t)(v[i / 4] >> (8 * (i & 3)));
}

/* ---------------------------------------------------------------- bit writer */
typedef struct { uint8_t* d; size_t n, cap; uint64_t acc; int nb; } bw_t;
static void bw_byte(bw_t* b, uint8_t v){ if (b->n == b->cap) { b->cap = b->cap ? b->cap * 2 : 65536; b->d = realloc(b->d, b->cap); } b->d[b->n++] = v; }
static void bw_put(bw_t* b, uint32_t v, int bits){            /* bits <= 32 */
    for (int i = bits - 1; i >= 0; i--) { b->acc = b->acc << 1 | ((v >> i) & 1); if (++b->nb == 8) { bw_byte(b, (uint8_t)b->acc); b->acc = 0; b->nb = 0; } } }
static void bw_align(bw_t* b){ while (b->nb) bw_put(b, 0, 1); }
static void bw_unary(bw_t* b, uint32_t q){ while (q >= 32) { bw_put(b, 0, 32); q -= 32; } bw_put(b, 1, q + 1); }

static uint8_t crc8(const uint8_t* d, size_t n){ uint8_t c = 0; while (n--) { c ^= *d++; for (int i = 0; i < 8; i++) c = c & 0x80 ? (uint8_t)(c << 1 ^ 0x07) : (uint8_t)(c << 1); } return c; }
static uint16_t crc16(const uint8_t* d, size_t n){ uint16_t c = 0; while (n--) { c ^= (uint16_t)(*d++) << 8; for (int i = 0; i < 8; i++) c = c & 0x8000 ? (uint16_t)(c << 1 ^ 0x8005) : (uint16_t)(c << 1); } return c; }

/* ---------------------------------------------------------------- residual coding */
#define MAXPO 6
static void fixed_residual(const int32_t* x, int n, int order, int32_t* r){
    for (int i = order; i < n; i++) {
        int32_t p;
        switch (order) { case 0: p = 0; break; case 1: p = x[i - 1]; break; case 2: p = 2 * x[i - 1] - x[i - 2]; break;
            case 3: p = 3 * x[i - 1] - 3 * x[i - 2] + x[i - 3]; break; default: p = 4 * x[i - 1] - 6 * x[i - 2] + 4 * x[i - 3] - x[i - 4]; }
        r[i] = x[i] - p;
    }
}
static uint32_t zz(int32_t v){ return (uint32_t)(v << 1) ^ (uint32_t)(v >> 31); }
/* best rice parameters for a partition order from per-partition sums of zig-zagged residuals (estimate:
   cnt*(k+1) + sum>>k); returns bits excluding warm-up, fills ks */
static uint64_t rice_cost(const uint64_t* fine, int n, int order, int po, int* ks){
    int parts = 1 << po, per = (1 << MAXPO) >> po; uint64_t total = 0;
    for (int p = 0; p < parts; p++) {
        uint64_t sum = 0; for (int q = 0; q < per; q++) sum += fine[p * per + q];
        int cnt = (n >> po) - (p == 0 ? order : 0), bestk = 0; uint64_t best = ~0ULL;
        for (int k = 0; k <= 14; k++) { uint64_t bits = (uint64_t)cnt * (k + 1) + (sum >> k); if (bits < best) { best = bits; bestk = k; } }
        ks[p] = bestk; total += best + 4;
    }
    return total + 2 + 4;
}
static void rice_write(bw_t* b, const int32_t* r, int n, int order, int po, const int* ks){
    bw_put(b, 0, 2); bw_put(b, po, 4);
    for (int p = 0; p < (1 << po); p++) {
        int a = p == 0 ? order : p * (n >> po), z = (p + 1) * (n >> po), k = ks[p];
        bw_put(b, k, 4);
        for (int i = a; i < z; i++) { uint32_t u = zz(r[i]); bw_unary(b, u >> k); if (k) bw_put(b, u & ((1u << k) - 1), k); }
    }
}
/* choose the cheapest subframe for one channel signal x (bps bits); write it if b != 0; return its bit count */
static uint64_t subframe(bw_t* b, const int32_t* x, int n, int bps, int32_t* r){
    int allsame = 1; for (int i = 1; i < n; i++) if (x[i] != x[0]) { allsame = 0; break; }
    if (allsame) { if (b) { bw_put(b, 0, 1); bw_put(b, 0, 6); bw_put(b, 0, 1); bw_put(b, (uint32_t)x[0] & ((1u << bps) - 1), bps); } return 8 + bps; }
    uint64_t best = (uint64_t)n * bps + 8; int bo = -1, bpo = 0, bks[1 << MAXPO], ks[1 << MAXPO];
    uint64_t fine[1 << MAXPO];
    for (int o = 0; o <= 4 && o < n; o++) {
        fixed_residual(x, n, o, r);
        int maxpo = 0; while (maxpo < MAXPO && n % (2 << maxpo) == 0 && (n >> (maxpo + 1)) > o) maxpo++;
        int fp = 1 << MAXPO, seg = n >> maxpo;                       /* finest usable partitions, spread over 64 slots */
        memset(fine, 0, sizeof fine);
        for (int p = 0; p < (1 << maxpo); p++) { uint64_t sm = 0; for (int i = (p == 0 ? o : p * seg); i < (p + 1) * seg; i++) sm += zz(r[i]); fine[p * (fp >> maxpo)] = sm; }
        for (int po = 0; po <= maxpo; po++) {
            uint64_t c = 8 + (uint64_t)o * bps + rice_cost(fine, n, o, po, ks);
            if (c < best) { best = c; bo = o; bpo = po; memcpy(bks, ks, sizeof(int) << po); }
        }
    }
    if (!b) return best;
    if (bo < 0) { bw_put(b, 0, 1); bw_put(b, 1, 6); bw_put(b, 0, 1); for (int i = 0; i < n; i++) bw_put(b, (uint32_t)x[i] & ((1u << bps) - 1), bps); return best; }
    fixed_residual(x, n, bo, r);
    bw_put(b, 0, 1); bw_put(b, 8 | bo, 6); bw_put(b, 0, 1);
    for (int i = 0; i < bo; i++) bw_put(b, (uint32_t)x[i] & ((1u << bps) - 1), bps);
    rice_write(b, r, n, bo, bpo, bks);
    return best;
}
static void utf8_num(bw_t* b, uint32_t v){
    if (v < 0x80) { bw_put(b, v, 8); return; }
    int n = v < 0x800 ? 2 : v < 0x10000 ? 3 : v < 0x200000 ? 4 : v < 0x4000000 ? 5 : 6;
    bw_put(b, ((0xff00 >> n) & 0xff) | (v >> (6 * (n - 1))), 8);
    for (int i = n - 2; i >= 0; i--) bw_put(b, 0x80 | ((v >> (6 * i)) & 0x3f), 8);
}

int ac3m_write_flac(const char* path, const int16_t* pcm, int frames, int rate, int chans, const ac3m_tags* tags){
    if (chans < 1 || chans > 2 || rate <= 0 || rate > 655350) return -1;
    enum { BS = 4096 };
    bw_t out = { 0 };
    /* metadata */
    const char* magic = "fLaC"; for (int i = 0; i < 4; i++) bw_byte(&out, (uint8_t)magic[i]);
    size_t si = out.n;
    bw_put(&out, 0, 1); bw_put(&out, 0, 7); bw_put(&out, 34, 24);                  /* STREAMINFO, not last */
    size_t si_body = out.n; for (int i = 0; i < 34; i++) bw_byte(&out, 0);         /* filled in at the end */
    /* VORBIS_COMMENT (last) */
    char cm[8][300]; int nc = 0;
    if (tags) {
        if (tags->title) snprintf(cm[nc++], 300, "TITLE=%s", tags->title);
        if (tags->album) snprintf(cm[nc++], 300, "ALBUM=%s", tags->album);
        if (tags->artist) snprintf(cm[nc++], 300, "ARTIST=%s", tags->artist);
        if (tags->tracknumber > 0) snprintf(cm[nc++], 300, "TRACKNUMBER=%d", tags->tracknumber);
        if (tags->comment) snprintf(cm[nc++], 300, "COMMENT=%s", tags->comment);
    }
    const char* vendor = "AC3 Recomp music exporter";
    uint32_t vlen = 4 + (uint32_t)strlen(vendor) + 4; for (int i = 0; i < nc; i++) vlen += 4 + (uint32_t)strlen(cm[i]);
    bw_put(&out, 1, 1); bw_put(&out, 4, 7); bw_put(&out, vlen, 24);
    { uint32_t L = (uint32_t)strlen(vendor); for (int i = 0; i < 4; i++) bw_byte(&out, (uint8_t)(L >> (8 * i))); for (uint32_t i = 0; i < L; i++) bw_byte(&out, (uint8_t)vendor[i]);
      for (int i = 0; i < 4; i++) bw_byte(&out, (uint8_t)((uint32_t)nc >> (8 * i)));
      for (int c = 0; c < nc; c++) { L = (uint32_t)strlen(cm[c]); for (int i = 0; i < 4; i++) bw_byte(&out, (uint8_t)(L >> (8 * i))); for (uint32_t i = 0; i < L; i++) bw_byte(&out, (uint8_t)cm[c][i]); } }
    /* frames */
    md5_t md; md5_init(&md);
    int32_t* ch[4]; for (int i = 0; i < 4; i++) ch[i] = malloc(sizeof(int32_t) * BS);
    int32_t* res = malloc(sizeof(int32_t) * BS);
    uint32_t minfs = 0xffffff, maxfs = 0; uint32_t fno = 0;
    for (int pos = 0; pos < frames || (frames == 0 && fno == 0); pos += BS, fno++) {
        int n = frames - pos < BS ? frames - pos : BS; if (n <= 0) break;
        for (int i = 0; i < n; i++) for (int c = 0; c < chans; c++) {
            int16_t v = pcm[(size_t)(pos + i) * chans + c]; uint8_t le[2] = { (uint8_t)v, (uint8_t)((uint16_t)v >> 8) }; md5_add(&md, le, 2);
            ch[c][i] = v; }
        int mode = 1;                                                               /* 1 independent; 8 L/S; 9 R/S; 10 M/S */
        if (chans == 2) {
            for (int i = 0; i < n; i++) { ch[2][i] = (ch[0][i] + ch[1][i]) >> 1; ch[3][i] = ch[0][i] - ch[1][i]; }
            uint64_t cL = subframe(0, ch[0], n, 16, res), cR = subframe(0, ch[1], n, 16, res), cM = subframe(0, ch[2], n, 16, res), cS = subframe(0, ch[3], n, 17, res);
            uint64_t best = cL + cR; mode = 1;
            if (cL + cS < best) { best = cL + cS; mode = 8; }
            if (cR + cS < best) { best = cR + cS; mode = 9; }
            if (cM + cS < best) { best = cM + cS; mode = 10; }
        }
        size_t f0 = out.n;
        bw_put(&out, 0x3ffe, 14); bw_put(&out, 0, 1); bw_put(&out, 0, 1);
        bw_put(&out, n == BS ? 12 : 7, 4); bw_put(&out, 0, 4);                           /* block size code; rate from STREAMINFO */
        bw_put(&out, chans == 1 ? 0 : mode, 4); bw_put(&out, 4, 3); bw_put(&out, 0, 1); /* 16 bits per sample */
        utf8_num(&out, fno);
        if (n != BS) bw_put(&out, n - 1, 16);
        bw_byte(&out, crc8(out.d + f0, out.n - f0));
        if (chans == 1) subframe(&out, ch[0], n, 16, res);
        else switch (mode) {
            case 1: subframe(&out, ch[0], n, 16, res); subframe(&out, ch[1], n, 16, res); break;
            case 8: subframe(&out, ch[0], n, 16, res); subframe(&out, ch[3], n, 17, res); break;
            case 9: subframe(&out, ch[3], n, 17, res); subframe(&out, ch[1], n, 16, res); break;
            default: subframe(&out, ch[2], n, 16, res); subframe(&out, ch[3], n, 17, res); break; }
        bw_align(&out);
        uint16_t c16 = crc16(out.d + f0, out.n - f0); bw_byte(&out, (uint8_t)(c16 >> 8)); bw_byte(&out, (uint8_t)c16);
        uint32_t fs = (uint32_t)(out.n - f0); if (fs < minfs) minfs = fs; if (fs > maxfs) maxfs = fs;
    }
    for (int i = 0; i < 4; i++) free(ch[i]);
    free(res);
    uint8_t dig[16]; md5_done(&md, dig);
    /* STREAMINFO */
    { bw_t s = { 0 };
      bw_put(&s, BS, 16); bw_put(&s, BS, 16); bw_put(&s, maxfs ? minfs : 0, 24); bw_put(&s, maxfs, 24);
      bw_put(&s, (uint32_t)rate, 20); bw_put(&s, chans - 1, 3); bw_put(&s, 15, 5);
      uint64_t ts = (uint64_t)frames; bw_put(&s, (uint32_t)(ts >> 32) & 15, 4); bw_put(&s, (uint32_t)ts, 32);
      for (int i = 0; i < 16; i++) bw_put(&s, dig[i], 8);
      memcpy(out.d + si_body, s.d, 34); free(s.d); }
    (void)si;
    FILE* f = fopen(path, "wb"); if (!f) { free(out.d); return -1; }
    size_t w = fwrite(out.d, 1, out.n, f); int ok = w == out.n && !ferror(f); fclose(f); free(out.d);
    return ok ? 0 : -1;
}
