/* ac3musictool: list / export Ace Combat 3 music from disc images (same library as AC3MusicPlayer).
   ac3musictool list <disc...>
   ac3musictool export <wav|flac> <outdir> <disc...>        every track
   ac3musictool one <index> <out.wav|out.flac> <disc...> */
#include "ac3music.h"
#include "ui.h"
#include "../modelviewer/ac3model.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#define MKDIR(p) mkdir(p, 0755)
#endif
static int save(ac3_music* m, int i, const char* path){
    int fr, rate, ch; int16_t* pcm = ac3m_decode(m, i, &fr, &rate, &ch, 0, 0); if (!pcm) return -1;
    const char* e = strrchr(path, '.'); int r;
    if (e && !strcmp(e, ".flac")) {
        char title[96]; snprintf(title, sizeof title, "%s (%s)", m->t[i].name, m->t[i].tag);
        ac3m_tags tg = { title, "Ace Combat 3: Electrosphere", "Namco", m->t[i].number, "Ripped from the player's own disc by AC3 Recomp" };
        r = ac3m_write_flac(path, pcm, fr, rate, ch, &tg);
    } else r = ac3m_write_wav(path, pcm, fr, rate, ch);
    free(pcm); return r;
}
int main(int argc, char** argv){
    if (argc < 3) { fprintf(stderr, "usage: ac3musictool list|export|one ... <disc images>\n"); return 1; }
    const char* cmd = argv[1]; int first = !strcmp(cmd, "list") ? 2 : !strcmp(cmd, "export") ? 4 : !strcmp(cmd, "one") ? 4 : !strcmp(cmd, "shot") ? 5 : 0;
    if (!first || argc <= first) { fprintf(stderr, "bad arguments\n"); return 1; }
    ac3_music* m = ac3m_open((const char**)argv + first, argc - first);
    if (!m || !m->nt) { fprintf(stderr, "no music found\n"); return 1; }
    if (!strcmp(cmd, "list")) {
        for (int i = 0; i < m->nt; i++) { ac3_track* t = &m->t[i];
            printf("%3d  %-9s %s  sph %3d  ch %2d  %5d Hz %s  lba %6u-%6u  ~%5.1fs  %s\n", i, t->name, t->tag, t->sph, t->chbyte, t->rate, t->chans == 2 ? "st" : "mo",
                   t->lba, t->end, t->secs, m->disc_name[t->disc]); }
        return 0;
    }
    if (!strcmp(cmd, "export")) {
        MKDIR(argv[3]); int ok = 0;
        for (int i = 0; i < m->nt; i++) { char fn[1024], nm[64]; snprintf(nm, sizeof nm, "%s %s", m->t[i].tag, m->t[i].name);
            for (char* p = nm; *p; p++) if (*p == ' ') *p = '_';
            snprintf(fn, sizeof fn, "%s/%s.%s", argv[3], nm, argv[2]);
            if (!save(m, i, fn)) { ok++; fprintf(stderr, "%s  %.1fs\n", fn, m->t[i].secs); } }
        fprintf(stderr, "exported %d of %d\n", ok, m->nt); return ok == m->nt ? 0 : 1;
    }
    if (!strcmp(cmd, "shot")) {                         /* shot <track> <seconds> <out.png>: render the player UI headlessly */
        static ui_t u; if (ui_init(&u, m)) fprintf(stderr, "art missing\n");
        int ti = atoi(argv[2]); double at = atof(argv[3]); int fr, rate, ch; int16_t* pcm = ac3m_decode(m, ti, &fr, &rate, &ch, 0, 0);
        u.sel = u.playing = ti; u.state = UI_PLAYING; u.len = (double)fr / rate; u.pos = at; u.t = at; u.hover = HIT_FLAC;
        for (int k = 0; k < 12; k++) { int f0 = (int)((at - 0.2 + k * 0.0167) * rate); if (f0 < 0) f0 = 0; ui_feed(&u, pcm + (size_t)f0 * ch, fr - f0, ch, 1.0 / 60); }
        snprintf(u.status, sizeof u.status, "PREVIEW");
        ui_draw(&u); free(pcm);
        uint8_t* rgb = malloc(UI_W * UI_H * 3 * 4); for (int y = 0; y < UI_H * 2; y++) for (int x = 0; x < UI_W * 2; x++) { uint32_t c = u.px[(y / 2) * UI_W + x / 2];
            uint8_t* o = rgb + (y * UI_W * 2 + x) * 3; o[0] = c >> 16; o[1] = c >> 8; o[2] = c; }
        ac3_write_png(argv[4], rgb, UI_W * 2, UI_H * 2, 3); return 0;
    }
    int i = atoi(argv[2]); if (i < 0 || i >= m->nt) { fprintf(stderr, "index out of range\n"); return 1; }
    int r = save(m, i, argv[3]); if (!r) fprintf(stderr, "%s %.2fs\n", argv[3], m->t[i].secs); return r ? 1 : 0;
}
