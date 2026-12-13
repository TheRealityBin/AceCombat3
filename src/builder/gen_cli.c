/* ac3gen: command-line front end of the build core (testing / advanced use).
   ac3gen recompile <disc> <datadir> <gendir>
   ac3gen font <jp disc1> <out.fnt>
   ac3gen textpack <table.tsv> <out.act> <jp disc1> [jp disc2] [--column c] */
#include "gen_core.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void lg(void* c, const char* s){ (void)c; puts(s); }
int main(int argc, char** argv){
    gen_set_log(lg, 0);
    if (argc >= 5 && !strcmp(argv[1], "recompile")) {
        gen_disc* d = gen_disc_open(argv[2]); if (!d) return 1; int k = gen_disc_kind(d);
        if (!k) { puts("not an Ace Combat 3 disc 1 / USA disc"); return 1; }
        int r = gen_recompile(d, k, argv[3], argv[4]); gen_disc_close(d); return r ? 1 : 0;
    }
    if (argc >= 4 && !strcmp(argv[1], "font")) { gen_disc* d = gen_disc_open(argv[2]); if (!d) return 1; int r = gen_font(d, argv[3], 0, 0); gen_disc_close(d); return r ? 1 : 0; }
    if (argc >= 5 && !strcmp(argv[1], "textpack")) {
        const char* col = 0; const char* d2p = 0;
        for (int i = 5; i < argc; i++) { if (!strcmp(argv[i], "--column") && i + 1 < argc) col = argv[++i]; else d2p = argv[i]; }
        gen_disc* d1 = gen_disc_open(argv[4]); if (!d1) return 1; gen_disc* d2 = d2p ? gen_disc_open(d2p) : 0;
        unsigned char* fnt; size_t fn; if (gen_font(d1, 0, &fnt, &fn)) return 1;
        gen_bpb* b1 = gen_bpb_open(d1); gen_bpb* b2 = d2 ? gen_bpb_open(d2) : 0;
        int r = gen_textpack(argv[2], col, b1, b2, fnt, fn, argv[3], 0);
        gen_bpb_close(b1); gen_bpb_close(b2); gen_disc_close(d1); gen_disc_close(d2); free(fnt); return r ? 1 : 0;
    }
    if (argc >= 3 && !strcmp(argv[1], "info")) { gen_disc* d = gen_disc_open(argv[2]); if (!d) return 1; char l[64]; gen_disc_label(d, l, sizeof l); int k, n, kn; gen_disc_ident(d, &k, &n, &kn); printf("kind %d disc %d known %d label %s\n", k, n, kn, l); gen_disc_close(d); return 0; }
    fprintf(stderr, "usage: ac3gen recompile <disc> <datadir> <gendir> | font <disc> <out> | textpack <table> <out> <disc1> [disc2] | info <disc>\n"); return 2;
}
