/* AC3 music player UI (see ui.h). Everything is drawn in software into a 480x300 buffer in the look of the game's
   HUD: green line work on a dark grid, the in-flight HUD font for text and the red title font for headings. */
#include "ui.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RGB(r, g, b) ((uint32_t)(r) << 16 | (uint32_t)(g) << 8 | (uint32_t)(b))
static const uint32_t C_BG = RGB(3, 12, 9), C_GRID = RGB(9, 34, 24), C_DIM = RGB(28, 92, 58), C_MID = RGB(64, 176, 108),
                      C_HI = RGB(140, 255, 178), C_WHITE = RGB(226, 255, 236), C_DARK = RGB(4, 20, 12), C_RED = RGB(248, 64, 24),
                      C_AMBER = RGB(255, 186, 64);

/* ---------------------------------------------------------------- primitives */
static uint32_t mix(uint32_t a, uint32_t b, int t){        /* t 0..256 towards b */
    int r = ((a >> 16 & 255) * (256 - t) + (b >> 16 & 255) * t) >> 8, g = ((a >> 8 & 255) * (256 - t) + (b >> 8 & 255) * t) >> 8,
        bl = ((a & 255) * (256 - t) + (b & 255) * t) >> 8; return RGB(r, g, bl); }
static void pset(ui_t* u, int x, int y, uint32_t c){ if ((unsigned)x < UI_W && (unsigned)y < UI_H) u->px[y * UI_W + x] = c; }
static void pblend(ui_t* u, int x, int y, uint32_t c, int t){ if ((unsigned)x < UI_W && (unsigned)y < UI_H) u->px[y * UI_W + x] = mix(u->px[y * UI_W + x], c, t); }
static void fill(ui_t* u, int x, int y, int w, int h, uint32_t c){ for (int j = y; j < y + h; j++) for (int i = x; i < x + w; i++) pset(u, i, j, c); }
static void fillb(ui_t* u, int x, int y, int w, int h, uint32_t c, int t){ for (int j = y; j < y + h; j++) for (int i = x; i < x + w; i++) pblend(u, i, j, c, t); }
static void hline(ui_t* u, int x, int y, int w, uint32_t c){ for (int i = 0; i < w; i++) pset(u, x + i, y, c); }
static void vline(ui_t* u, int x, int y, int h, uint32_t c){ for (int i = 0; i < h; i++) pset(u, x, y + i, c); }
static void line(ui_t* u, int x0, int y0, int x1, int y1, uint32_t c){
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, e = dx + dy;
    for (;;) { pset(u, x0, y0, c); if (x0 == x1 && y0 == y1) break; int e2 = 2 * e; if (e2 >= dy) { e += dy; x0 += sx; } if (e2 <= dx) { e += dx; y0 += sy; } } }
static void hit(ui_t* u, int x, int y, int w, int h, int id){ if (u->nhits < 96) { ui_rect r = { x, y, w, h, id }; u->hits[u->nhits++] = r; } }

/* HUD frame: thin box with notched corners and short bright corner ticks */
static void frame(ui_t* u, int x, int y, int w, int h, uint32_t c){
    hline(u, x + 3, y, w - 6, c); hline(u, x + 3, y + h - 1, w - 6, c); vline(u, x, y + 3, h - 6, c); vline(u, x + w - 1, y + 3, h - 6, c);
    line(u, x, y + 3, x + 3, y, c); line(u, x + w - 4, y, x + w - 1, y + 3, c); line(u, x, y + h - 4, x + 3, y + h - 1, c); line(u, x + w - 4, y + h - 1, x + w - 1, y + h - 4, c);
    hline(u, x + 3, y, 8, C_HI); hline(u, x + w - 11, y + h - 1, 8, C_HI); }

/* ---------------------------------------------------------------- fonts from the disc */
static int hud_glyph_px(ui_t* u, int c, int gx, int gy){      /* HUD font: 8x8 cells, rows 0x20.. at y=71 in the atlas */
    if (c >= 'a' && c <= 'z') c -= 32;
    if (c < 0x20 || c > 0x5f || !u->atlas) return 0;
    int sx = 128 + (c & 15) * 8 + gx, sy = 71 + ((c >> 4) - 2) * 8 + gy;
    if (sx >= u->aw || sy >= u->ah) return 0;
    return u->atlas[(sy * u->aw + sx) * 4 + 3] != 0;
}
static int text_w(const char* s, int sc){ return (int)strlen(s) * 8 * sc - sc; }
static void text(ui_t* u, int x, int y, const char* s, uint32_t c, int sc){
    for (; *s; s++, x += 8 * sc) for (int gy = 0; gy < 7; gy++) for (int gx = 0; gx < 7; gx++)
        if (hud_glyph_px(u, (unsigned char)*s, gx, gy)) for (int a = 0; a < sc; a++) for (int b = 0; b < sc; b++) pset(u, x + gx * sc + b, y + gy * sc + a, c);
}
static void text_sh(ui_t* u, int x, int y, const char* s, uint32_t c, int sc){ text(u, x + sc, y + sc, s, C_DARK, sc); text(u, x, y, s, c, sc); }

static const char* BIGROWS_JP[4] = { "ABCDEFGHIJ", "KLMNOPQRS", "TUVWXYZ.!?", "0123456789" };
static const char* BIGROWS_US[4] = { "ABCDEFGHIJ", "KLMNOPQRS-", "TUVWXYZ.!?", "" };   /* the USA title font has no digits */
static void big_init(ui_t* u, int usa){
    const char** BIGROWS = usa ? BIGROWS_US : BIGROWS_JP;
    memset(u->bg, 0, sizeof u->bg); if (!u->big) return;
    for (int r = 0; r < 4; r++) {
        int y0 = r * 22, k = 0, inrun = 0, x0 = 0;
        for (int x = 0; x <= u->bw && k < (int)strlen(BIGROWS[r]); x++) {
            int red = 0;
            if (x < u->bw) for (int y = y0; y < y0 + 21 && y < u->bh; y++) { const uint8_t* p = u->big + (y * u->bw + x) * 4; if (p[3] && p[0] > p[1] + 40) { red = 1; break; } }
            if (red && !inrun) { inrun = 1; x0 = x; }
            if (!red && inrun) { inrun = 0; int ch = (unsigned char)BIGROWS[r][k++]; u->bg[ch].x = x0 - 2; u->bg[ch].y = y0; u->bg[ch].w = x - x0 + 4; }
        }
    }
}
static void tf_big_digit(ui_t* u, int x, int y, int c, int draw);
static int big_w(ui_t* u, const char* s){ int w = 0; for (; *s; s++) { int c = (unsigned char)*s; if (c >= 'a' && c <= 'z') c -= 32;
    if (!u->bg[c].w && c >= '0' && c <= '9' && u->tg[c].w) { w += u->tg[c].w * 2 + 5; continue; }
    w += u->bg[c].w ? u->bg[c].w - 1 : 8; } return w; }
static void big(ui_t* u, int x, int y, const char* s){
    for (; *s; s++) {
        int c = (unsigned char)*s; if (c >= 'a' && c <= 'z') c -= 32;
        if (!u->bg[c].w && c >= '0' && c <= '9' && u->tg[c].w) { tf_big_digit(u, x, y, c, 1); x += u->tg[c].w * 2 + 5; continue; }
        if (!u->bg[c].w) { x += 8; continue; }
        for (int gy = 0; gy < 21; gy++) for (int gx = 0; gx < u->bg[c].w; gx++) {
            int sx = u->bg[c].x + gx, sy = u->bg[c].y + gy; if (sx < 0 || sx >= u->bw || sy >= u->bh) continue;
            const uint8_t* p = u->big + (sy * u->bw + sx) * 4; if (p[3]) pset(u, x + gx, y + gy, RGB(p[0], p[1], p[2]));
        }
        x += u->bg[c].w - 1;
    }
}

/* menu text font: 8-px columns of ASCII rows; glyphs are trimmed to their ink for proportional spacing */
static void tf_init(ui_t* u){
    memset(u->tg, 0, sizeof u->tg); if (!u->tf) return;
    for (int r = 0; r < 3; r++) for (int col = 0; col < 32; col++) {
        int c = u->tf_base[r] + col; if (c > 126) break;
        int cx = col * 8, cy = u->tf_y0 + r * u->tf_pitch + u->tf_top, x0 = 8, x1 = -1;
        for (int x = 0; x < 8; x++) for (int y = 0; y < 16; y++) { int sx = cx + x, sy = cy + y;
            if (sx < u->tw && sy < u->th && u->tf[(sy * u->tw + sx) * 4 + 3]) { if (x < x0) x0 = x; if (x > x1) x1 = x; } }
        if (x1 < 0) continue;
        u->tg[c].x = cx + x0; u->tg[c].y = cy; u->tg[c].w = x1 - x0 + 1;
    }
}
static int ttext_w(ui_t* u, const char* s){ int w = 0; for (; *s; s++) { int c = (unsigned char)*s & 127; w += c == ' ' ? 4 : u->tg[c].w ? u->tg[c].w + 1 : 6; } return w ? w - 1 : 0; }
static void ttext(ui_t* u, int x, int y, const char* s, uint32_t col){
    if (!u->tf) { text(u, x, y + 3, s, col, 1); return; }
    for (; *s; s++) {
        int c = (unsigned char)*s & 127; if (c == ' ') { x += 4; continue; }
        if (!u->tg[c].w) { x += 6; continue; }
        for (int gy = 0; gy < 16; gy++) for (int gx = 0; gx < u->tg[c].w; gx++) {
            int sx = u->tg[c].x + gx, sy = u->tg[c].y + gy; if (sy >= u->th) continue;
            const uint8_t* p = u->tf + (sy * u->tw + sx) * 4; if (!p[3]) continue;
            int v = p[0] > p[1] ? (p[0] > p[2] ? p[0] : p[2]) : (p[1] > p[2] ? p[1] : p[2]);
            pblend(u, x + gx, y + gy, col, 96 + v * 160 / 255);
        }
        x += u->tg[c].w + 1;
    }
}

/* a menu-font digit drawn 2x in the title font's colours (white outline, red face, dark shadow) for discs whose
   title font has no digits */
static void tf_big_digit(ui_t* u, int x, int y, int c, int draw){
    if (!draw || !u->tf) return;
    int top = 99, bot = -1;                                     /* ink rows of the glyph in its cell */
    for (int gy = -2; gy < 16; gy++) for (int gx = 0; gx < u->tg[c].w; gx++) { int sx = u->tg[c].x + gx, sy = u->tg[c].y + gy;
        if (sy >= 0 && sy < u->th && u->tf[(sy * u->tw + sx) * 4 + 3]) { if (gy < top) top = gy; if (gy > bot) bot = gy; } }
    if (bot < 0) return;
    enum { MW = 40, MH = 30 }; static uint8_t m[MH][MW]; memset(m, 0, sizeof m);
    int ih = bot - top + 1, oh = 17, ow = u->tg[c].w * 2;
    for (int j = 0; j < oh; j++) for (int i = 0; i < ow; i++) { int sy = u->tg[c].y + top + j * ih / oh, sx = u->tg[c].x + i / 2;
        if (sy < u->th && u->tf[(sy * u->tw + sx) * 4 + 3]) m[j + 2][i + 2] = 1; }
    for (int j = 0; j < MH; j++) for (int i = 0; i < MW; i++) {
        int on = m[j][i], near = 0;
        for (int dj = -2; dj <= 2 && !on && !near; dj++) for (int di = -2; di <= 2; di++) { int jj = j + dj, ii = i + di; if (jj >= 0 && jj < MH && ii >= 0 && ii < MW && m[jj][ii]) { near = 1; break; } }
        int sh = !on && !near && j >= 1 && i >= 1 && (m[j - 1][i - 1] || (j >= 3 && i >= 3 && m[j - 3][i - 3]));
        if (on) pset(u, x + i, y + j, RGB(248, 48, 0)); else if (near) pset(u, x + i, y + j, RGB(248, 248, 248)); else if (sh) pset(u, x + i, y + j, RGB(56, 56, 56));
    }
}

/* ---------------------------------------------------------------- setup */
int ui_init(ui_t* u, ac3_music* m){
    memset(u, 0, sizeof *u); u->m = m; u->sel = -1; u->playing = -1; u->vol = 0.8f; u->busy = -1;
    u->atlas = ac3m_load_tim(m, "0/3/1", &u->aw, &u->ah);
    int jp = -1, us = -1; for (int k = 0; k < m->ndisc; k++) { if (m->usa[k]) { if (us < 0) us = k; } else if (jp < 0) jp = k; }
    u->big = ac3m_load_tim_disc(m, jp >= 0 ? jp : us, "0/3/2", &u->bw, &u->bh);
    big_init(u, jp < 0);
    if (jp >= 0 && (u->tf = ac3m_load_tim_disc(m, jp, "112/6", &u->tw, &u->th))) { u->tf_y0 = 192; u->tf_pitch = 16; u->tf_top = 0; u->tf_base[0] = 0x21; u->tf_base[1] = 0x41; u->tf_base[2] = 0x61; }
    else if (us >= 0 && (u->tf = ac3m_load_tim_disc(m, us, "0/3/5", &u->tw, &u->th))) { u->tf_y0 = 0; u->tf_pitch = 20; u->tf_top = 2; u->tf_base[0] = 0x20; u->tf_base[1] = 0x40; u->tf_base[2] = 0x61; }
    tf_init(u);
    ui_set_tab(u, 0);
    if (u->nview) u->sel = u->view[0];
    return u->atlas && u->big ? 0 : -1;
}
void ui_free(ui_t* u){ free(u->atlas); free(u->big); free(u->tf); u->atlas = u->big = u->tf = 0; }
void ui_set_tab(ui_t* u, int tab){
    u->tab = tab; u->nview = 0; u->scroll = 0;
    for (int i = 0; i < u->m->nt && u->nview < 512; i++)
        if (tab == 0 || (tab == 1 && u->m->t[i].kind == AC3M_MUSIC) || (tab == 2 && u->m->t[i].kind == AC3M_MOVIE)) u->view[u->nview++] = i;
}

/* ---------------------------------------------------------------- spectrum */
void ui_feed(ui_t* u, const int16_t* pcm, int frames, int chans, double dt){
    enum { N = 1024 }; static float re[N], im[N];
    float l0 = 0, l1 = 0;
    for (int i = 0; i < N; i++) {
        float v = 0; if (pcm && i < frames) { int a = pcm[i * chans], b = chans > 1 ? pcm[i * chans + 1] : a; v = (a + b) * 0.5f / 32768.0f;
            float fa = fabsf(a / 32768.0f), fb = fabsf(b / 32768.0f); if (fa > l0) l0 = fa; if (fb > l1) l1 = fb; }
        re[i] = v * (0.5f - 0.5f * cosf(6.2831853f * i / (N - 1))); im[i] = 0; }
    for (int i = 1, j = 0; i < N; i++) { int bit = N >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) { float t = re[i]; re[i] = re[j]; re[j] = t; } }
    for (int len = 2; len <= N; len <<= 1) { float a = -6.2831853f / len; float wr = cosf(a), wi = sinf(a);
        for (int i = 0; i < N; i += len) { float cr = 1, ci = 0;
            for (int k = 0; k < len / 2; k++) { int p = i + k, q = p + len / 2; float tr = re[q] * cr - im[q] * ci, ti = re[q] * ci + im[q] * cr;
                re[q] = re[p] - tr; im[q] = im[p] - ti; re[p] += tr; im[p] += ti; float ncr = cr * wr - ci * wi; ci = cr * wi + ci * wr; cr = ncr; } } }
    float fall = (float)(dt * 1.6), pf = (float)(dt * 0.45);
    for (int b = 0; b < 24; b++) {                       /* log-spaced bands, ~40 Hz .. ~16 kHz at 37.8 kHz */
        int k0 = (int)(1.2 * pow(340.0, b / 24.0)), k1 = (int)(1.2 * pow(340.0, (b + 1) / 24.0)); if (k1 <= k0) k1 = k0 + 1; if (k1 > N / 2) k1 = N / 2;
        float s = 0; for (int k = k0; k < k1; k++) { float mg = sqrtf(re[k] * re[k] + im[k] * im[k]) / (N / 4); if (mg > s) s = mg; }
        float db = 20.0f * log10f(s + 1e-6f); float v = (db + 60.0f) / 54.0f; v = v < 0 ? 0 : v > 1 ? 1 : v;
        u->spec[b] = v > u->spec[b] ? v : (u->spec[b] - fall > v ? u->spec[b] - fall : v);
        u->peak[b] = u->spec[b] > u->peak[b] ? u->spec[b] : u->peak[b] - pf; if (u->peak[b] < 0) u->peak[b] = 0;
    }
    u->lv[0] = l0 > u->lv[0] ? l0 : u->lv[0] - fall * 0.6f; u->lv[1] = l1 > u->lv[1] ? l1 : u->lv[1] - fall * 0.6f;
    if (u->lv[0] < 0) u->lv[0] = 0; if (u->lv[1] < 0) u->lv[1] = 0;
}

/* ---------------------------------------------------------------- widgets */
static void fmt_time(double s, char* o){ if (s <= 0) { strcpy(o, "--:--"); return; } int t = (int)(s + 0.5); sprintf(o, "%d:%02d", t / 60, t % 60); }

/* slanted tab, like the game's comm./HUD tabs */
static void tab(ui_t* u, int x, int y, int w, const char* s, int on, int hov, int id){
    int h = 15;
    for (int j = 0; j < h; j++) {
        int a = x + (h - 1 - j) / 2, b = x + w + (h - 1 - j) / 2;
        for (int i = a; i < b; i++) { if (on) pset(u, i, y + j, j == 0 ? C_WHITE : C_HI); else if (hov) pblend(u, i, y + j, C_MID, 90); }
        if (!on) { pset(u, a, y + j, hov ? C_HI : C_MID); pset(u, b - 1, y + j, hov ? C_HI : C_MID); }
    }
    if (!on) hline(u, x + (h - 1) / 2, y, w, hov ? C_HI : C_MID);
    ttext(u, x + (w - ttext_w(u, s)) / 2 + 3, y + 1, s, on ? C_DARK : hov ? C_WHITE : C_HI);
    hit(u, x, y, w + h / 2, h, id);
}
static void button(ui_t* u, int x, int y, int w, int h, const char* s, int on, int id, int enabled){
    int hov = u->hover == id && enabled;
    uint32_t edge = !enabled ? C_DIM : hov ? C_HI : C_MID;
    if (on) fill(u, x + 1, y + 1, w - 2, h - 2, C_MID); else if (hov) fillb(u, x + 1, y + 1, w - 2, h - 2, C_MID, 70);
    hline(u, x + 2, y, w - 4, edge); hline(u, x + 2, y + h - 1, w - 4, edge); vline(u, x, y + 2, h - 4, edge); vline(u, x + w - 1, y + 2, h - 4, edge);
    pset(u, x + 1, y + 1, edge); pset(u, x + w - 2, y + 1, edge); pset(u, x + 1, y + h - 2, edge); pset(u, x + w - 2, y + h - 2, edge);
    if (hov) { hline(u, x + 2, y, 5, C_WHITE); hline(u, x + w - 7, y + h - 1, 5, C_WHITE); }
    if (*s) ttext(u, x + (w - ttext_w(u, s)) / 2, y + (h - 13) / 2, s, on ? C_DARK : !enabled ? C_DIM : hov ? C_WHITE : C_HI);
    if (enabled) hit(u, x, y, w, h, id);
}
static void icon_btn(ui_t* u, int x, int y, int w, int h, int kind, int on, int id){
    button(u, x, y, w, h, "", on, id, 1);
    uint32_t c = on ? C_DARK : u->hover == id ? C_WHITE : C_HI; int cx = x + w / 2, cy = y + h / 2;
    switch (kind) {
    case 0: /* prev */ vline(u, cx - 5, cy - 4, 9, c); for (int i = 0; i < 5; i++) vline(u, cx - 4 + i, cy - i, 2 * i + 1, c); for (int i = 0; i < 5; i++) vline(u, cx + 1 + i, cy - i, 2 * i + 1, c); break;
    case 1: /* play */ for (int i = 0; i < 8; i++) vline(u, cx - 3 + i, cy - 4 + i / 2, 9 - (i / 2) * 2, c); break;
    case 2: /* pause */ fill(u, cx - 4, cy - 4, 3, 9, c); fill(u, cx + 2, cy - 4, 3, 9, c); break;
    case 3: /* stop */ fill(u, cx - 4, cy - 4, 9, 9, c); break;
    case 4: /* next */ for (int i = 0; i < 5; i++) vline(u, cx - 5 + i, cy - 4 + i, 9 - 2 * i, c); for (int i = 0; i < 5; i++) vline(u, cx + i, cy - 4 + i, 9 - 2 * i, c); vline(u, cx + 5, cy - 4, 9, c); break;
    }
}
/* elapsed time in the title font; the font has no colon, so draw one in its colours */
static void big_time(ui_t* u, int x, int y, const char* s){
    char d[2] = { 0, 0 };
    for (; *s; s++) {
        if (*s == ':') { for (int k = 0; k < 2; k++) { int yy = y + 5 + k * 8; fill(u, x, yy, 6, 6, C_WHITE); fill(u, x + 1, yy + 1, 4, 4, RGB(248, 48, 0)); fill(u, x + 1, yy + 6, 6, 1, RGB(56, 56, 56)); }
            x += 8; continue; }
        d[0] = *s; big(u, x, y, d); x += big_w(u, d);
    }
}

/* radar scope: double ring, rotating sweep with a fading trail, spectrum blips */
static void radar(ui_t* u, int cx, int cy, int r){
    for (int a = 0; a < 720; a++) { double t = a * 3.14159265 / 360; pset(u, cx + (int)lround(cos(t) * r), cy + (int)lround(sin(t) * r), C_MID);
        pset(u, cx + (int)lround(cos(t) * (r - 3)), cy + (int)lround(sin(t) * (r - 3)), C_DIM);
        if (a % 60 == 0) line(u, cx + (int)lround(cos(t) * (r - 3)), cy + (int)lround(sin(t) * (r - 3)), cx + (int)lround(cos(t) * (r - 7)), cy + (int)lround(sin(t) * (r - 7)), C_MID); }
    for (int a = 0; a < 360; a += 3) { double t = a * 3.14159265 / 180; pset(u, cx + (int)lround(cos(t) * r / 2), cy + (int)lround(sin(t) * r / 2), C_DIM); }
    hline(u, cx - r + 4, cy, 2 * r - 7, C_GRID); vline(u, cx, cy - r + 4, 2 * r - 7, C_GRID);
    double sweep = u->state == UI_PLAYING ? fmod(u->t * 1.4, 6.2831853) : 4.71238898;
    for (int k = 0; k < 40; k++) { double a = sweep - k * 0.02; int t = 200 - k * 5;
        for (int d = 2; d < r - 4; d++) pblend(u, cx + (int)lround(cos(a) * d), cy + (int)lround(sin(a) * d), C_HI, t > 0 ? t / 3 : 0); }
    line(u, cx, cy, cx + (int)lround(cos(sweep) * (r - 4)), cy + (int)lround(sin(sweep) * (r - 4)), C_WHITE);
    for (int b = 0; b < 24; b++) if (u->spec[b] > 0.25f) {       /* blips: band -> angle, level -> distance */
        double a = b * 6.2831853 / 24 + 0.3; int d = (int)((1.0f - u->spec[b]) * (r - 10)) + 5;
        int x = cx + (int)lround(cos(a) * d), y = cy + (int)lround(sin(a) * d); fill(u, x - 1, y - 1, 2, 2, u->spec[b] > 0.7f ? C_AMBER : C_HI); }
    fill(u, cx - 1, cy - 1, 3, 3, C_HI);
}

/* ---------------------------------------------------------------- the screen */
int ui_rows_visible(void){ return 12; }
void ui_draw(ui_t* u){
    u->nhits = 0;
    /* backdrop: dark grid with scanlines */
    for (int y = 0; y < UI_H; y++) for (int x = 0; x < UI_W; x++) {
        uint32_t c = (x % 16 == 0 || y % 16 == 0) ? C_GRID : C_BG;
        if (y & 1) c = mix(c, 0, 40);
        u->px[y * UI_W + x] = c; }
    /* header */
    big(u, 8, 5, "SOUND"); big(u, 8 + big_w(u, "SOUND") + 8, 5, "ROOM");
    text(u, 8, 30, "ACE COMBAT 3", C_DIM, 1);
    { char d[96] = ""; for (int i = 0; i < u->m->ndisc; i++) { if (i) strcat(d, " + "); strcat(d, u->m->disc_name[i]); }
      ttext(u, UI_W - 8 - ttext_w(u, d), 6, d, C_MID);
      char n[64]; int nb = 0, nm = 0; for (int i = 0; i < u->m->nt; i++) { if (u->m->t[i].kind == AC3M_MUSIC) nb++; else nm++; }
      sprintf(n, "%d music tracks, %d movie soundtracks", nb, nm); ttext(u, UI_W - 8 - ttext_w(u, n), 22, n, C_DIM); }
    hline(u, 0, 43, UI_W, C_DIM); hline(u, 0, 44, 150, C_MID);
    for (int i = 0; i < 6; i++) line(u, 150 + i * 4, 44, 153 + i * 4, 41, C_MID);

    /* tabs + list */
    tab(u, 6, 50, 44, "All", u->tab == 0, u->hover == HIT_TAB_ALL, HIT_TAB_ALL);
    tab(u, 60, 50, 50, "Music", u->tab == 1, u->hover == HIT_TAB_BGM, HIT_TAB_BGM);
    tab(u, 120, 50, 56, "Movies", u->tab == 2, u->hover == HIT_TAB_MOVIE, HIT_TAB_MOVIE);
    int lx = 6, ly = 68, lw = 214, lh = 206, rows = ui_rows_visible(), rh = 16;
    frame(u, lx, ly, lw, lh, C_MID);
    if (u->scroll > u->nview - rows) u->scroll = u->nview - rows; if (u->scroll < 0) u->scroll = 0;
    for (int r = 0; r < rows && u->scroll + r < u->nview; r++) {
        int ti = u->view[u->scroll + r]; ac3_track* t = &u->m->t[ti]; int y = ly + 6 + r * rh;
        int sel = ti == u->sel, hov = u->hover == HIT_ROW + ti, play = ti == u->playing;
        if (sel) fill(u, lx + 3, y - 1, lw - 12, rh - 1, C_MID); else if (hov) fillb(u, lx + 3, y - 1, lw - 12, rh - 1, C_MID, 60);
        uint32_t c = sel ? C_DARK : play ? C_WHITE : C_HI;
        char nm[64], tm[16]; fmt_time(t->secs, tm);
        snprintf(nm, sizeof nm, "%s %02d", t->kind == AC3M_MUSIC ? "Mission BGM" : "Movie", t->number);
        ttext(u, lx + 16, y, nm, c);
        ttext(u, lx + 124, y, t->tag, sel ? C_DARK : C_DIM);
        ttext(u, lx + lw - 14 - ttext_w(u, tm), y, tm, c);
        if (play) { uint32_t pc = sel ? C_DARK : (u->state == UI_PLAYING && ((int)(u->t * 3) & 1)) ? C_WHITE : C_HI;
            for (int i = 0; i < 5; i++) vline(u, lx + 6 + i, y + 2 + i / 2 + (i > 3), 7 - (i / 2) * 2 - (i > 3) * 2, pc); }
        hit(u, lx + 3, y - 1, lw - 12, rh, HIT_ROW + ti);
    }
    if (u->nview > rows) {                                   /* scroll bar */
        int sx = lx + lw - 6, sy = ly + 4, sh = lh - 8; vline(u, sx, sy, sh, C_DIM);
        int th = sh * rows / u->nview; if (th < 6) th = 6; int ty = sy + (sh - th) * u->scroll / (u->nview - rows);
        fill(u, sx - 1, ty, 3, th, C_HI); hit(u, sx - 3, sy, 7, sh, HIT_SCROLL);
    }

    /* now playing */
    int px = 228, pw = 246;
    int cur = u->playing >= 0 ? u->playing : u->sel; ac3_track* t = cur >= 0 ? &u->m->t[cur] : 0;
    ttext(u, px, 50, u->state == UI_PLAYING ? "Now playing" : u->state == UI_PAUSED ? "Paused" : "Selected", u->state == UI_PAUSED ? C_AMBER : C_MID);
    if (u->loop) ttext(u, px + pw - ttext_w(u, "Repeat on"), 50, "Repeat on", C_AMBER);
    hline(u, px, 65, pw, C_DIM);
    if (t) {
        char nm[48]; snprintf(nm, sizeof nm, "%s %02d", t->kind == AC3M_MUSIC ? "BGM" : "MOVIE", t->number); big(u, px, 69, nm);
        ttext(u, px + big_w(u, nm) + 6, 77, t->tag, C_DIM);
        char info[128]; snprintf(info, sizeof info, "%s  -  %.1f kHz %s", t->kind == AC3M_MUSIC ? "Mission music" : "Movie soundtrack", t->rate / 1000.0, t->chans == 2 ? "stereo" : "mono");
        ttext(u, px, 93, info, C_MID);
        snprintf(info, sizeof info, "%s, stream %d", u->m->disc_name[t->disc], t->sph); ttext(u, px, 106, info, C_DIM);
    }
    /* scope + spectrum + levels */
    int sy = 124, sh = 70;
    frame(u, px, sy, pw, sh, C_DIM);
    radar(u, px + 36, sy + sh / 2, 30);
    { int bx = px + 76, by = sy + sh - 7, bw = 5, nseg = 14;
      for (int b = 0; b < 24; b++) { int n = (int)(u->spec[b] * nseg + 0.5f), x = bx + b * (bw + 1);
          for (int k = 0; k < nseg; k++) { uint32_t c = k < n ? (k >= nseg - 3 ? C_AMBER : k >= nseg - 7 ? C_HI : C_MID) : C_GRID; fill(u, x, by - k * 4, bw, 3, c); }
          int pk = (int)(u->peak[b] * nseg + 0.5f); if (pk > 0) fill(u, x, by - (pk - 1) * 4 - 1, bw, 1, C_WHITE); }
      for (int c = 0; c < 2; c++) { int x = px + pw - 16 + c * 6; int n = (int)(u->lv[c] * nseg + 0.5f);
          for (int k = 0; k < nseg; k++) fill(u, x, by - k * 4, 4, 3, k < n ? (k >= nseg - 2 ? C_RED : C_MID) : C_GRID); } }

    /* time + seek */
    int ty = 199; char a[16], b[16], tl[40];
    { int s0 = (int)(u->pos > 0 ? u->pos : 0); sprintf(a, "%d:%02d", s0 / 60, s0 % 60); }
    fmt_time(t ? (u->len > 0 && cur == u->playing ? u->len : t->secs) : 0, b);
    big_time(u, px, ty, a);
    { int w = 0; for (const char* q = a; *q; q++) { char d[2] = { *q, 0 }; w += *q == ':' ? 8 : big_w(u, d); }
      sprintf(tl, "/ %s", b); ttext(u, px + w + 6, ty + 6, tl, C_MID); }
    { int bx = px, by = ty + 24, bw = pw, bh = 8; frame(u, bx, by, bw, bh, u->hover == HIT_SEEK ? C_HI : C_MID);
      double f = u->len > 0 && cur == u->playing ? u->pos / u->len : 0; if (f > 1) f = 1;
      int n = (int)((bw - 6) * f); for (int i = 0; i < n; i += 3) fill(u, bx + 3 + i, by + 2, 2, bh - 4, i + 3 >= n ? C_WHITE : C_HI);
      hit(u, bx, by - 2, bw, bh + 4, HIT_SEEK); }

    /* transport */
    int by = 238, bw = 28, bh = 17;
    icon_btn(u, px, by, bw, bh, 0, 0, HIT_PREV);
    icon_btn(u, px + 32, by, 36, bh, u->state == UI_PLAYING ? 2 : 1, 0, HIT_PLAY);
    icon_btn(u, px + 72, by, bw, bh, 3, 0, HIT_STOP);
    icon_btn(u, px + 104, by, bw, bh, 4, 0, HIT_NEXT);
    button(u, px + 136, by, 46, bh, "Repeat", u->loop, HIT_LOOP, 1);
    { int vx = px + 188, vy = by + 2; ttext(u, vx, vy, "Vol", C_MID);
      for (int k = 0; k < 8; k++) { int on = u->vol * 8 > k + 0.01f; fill(u, vx + 24 + k * 4, vy + 11 - k, 3, k + 2, on ? C_HI : C_DIM); }
      hit(u, vx + 22, vy - 3, 36, 17, HIT_VOL); }

    /* export */
    int ey = 260, en = cur >= 0 && u->busy < 0;
    button(u, px, ey, 58, bh, "Save WAV", 0, HIT_WAV, en);
    button(u, px + 62, ey, 58, bh, "Save FLAC", 0, HIT_FLAC, en);
    button(u, px + 124, ey, 60, bh, "All > WAV", 0, HIT_ALLWAV, u->busy < 0);
    button(u, px + 188, ey, 58, bh, "All > FLAC", 0, HIT_ALLFLAC, u->busy < 0);

    /* status line */
    hline(u, 0, UI_H - 18, UI_W, C_DIM);
    if (u->busy >= 0) { int w = 110; frame(u, UI_W - w - 6, UI_H - 13, w, 8, C_MID); fill(u, UI_W - w - 3, UI_H - 11, (int)((w - 6) * u->busy), 4, C_HI); }
    ttext(u, 8, UI_H - 16, u->status[0] ? u->status : "Space play/pause   Up/Down select   Left/Right seek   R repeat   F11 size", u->status[0] ? C_HI : C_DIM);
}

int ui_hit(ui_t* u, int x, int y, int* row){
    for (int i = u->nhits - 1; i >= 0; i--) { ui_rect* r = &u->hits[i];
        if (x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + r->h) {
            if (r->id >= HIT_ROW) { if (row) *row = r->id - HIT_ROW; return HIT_ROW; }
            return r->id; } }
    return HIT_NONE;
}
int ui_hit_rect(ui_t* u, int id, ui_rect* out){ for (int i = 0; i < u->nhits; i++) if (u->hits[i].id == id) { *out = u->hits[i]; return 1; } return 0; }
