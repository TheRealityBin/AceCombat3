/* ac3modeltool: list / export Ace Combat 3 models from disc images (same library as AC3ModelViewer).
   ac3modeltool list   <disc...>
   ac3modeltool export <outdir> <disc...>            all models as .glb
   ac3modeltool one    <index> <out.glb> <disc...>
   ac3modeltool render <index> <out.png> <yaw> <pitch> <disc...>   (software preview) */
#include "ac3model.h"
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
static void prog(void* ctx, int done, int total, const char* what){ (void)ctx; if (done == total || done % 128 == 0) fprintf(stderr, "\rscanning %s %d/%d   ", what, done, total); if (done == total) fprintf(stderr, "\n"); }
void ac3_file_name(const ac3_entry* e, int i, char* out, size_t n){
    char g[64]; snprintf(g, sizeof g, "%s", e->group); for (char* p = g; *p; p++) if (*p == ' ' || *p == '&' || *p == '(' || *p == ')') *p = '_';
    char path[64]; snprintf(path, sizeof path, "%s", e->first.path); for (char* p = path; *p; p++) if (*p == '/') *p = '-'; else if (*p == '.') *p = '_';
    snprintf(out, n, "%04d_%s_%s", i, g, path);
}
int main(int argc, char** argv){
    if (argc < 3) { fprintf(stderr, "usage: ac3modeltool list|export|one|render ... <disc images>\n"); return 1; }
    const char* cmd = argv[1]; int first = !strcmp(cmd, "list") ? 2 : !strcmp(cmd, "export") ? 3 : !strcmp(cmd, "one") ? 4 : !strcmp(cmd, "render") ? 6 : 0;
    if (!first || argc <= first) { fprintf(stderr, "bad arguments\n"); return 1; }
    ac3_catalog* c = ac3_catalog_build((const char**)argv + first, argc - first, prog, 0);
    if (!c || !c->n) { fprintf(stderr, "no models found\n"); return 1; }
    if (!strcmp(cmd, "list")) { for (int i = 0; i < c->n; i++) printf("%4d  %-26s %-48s %s:%s x%d\n", i, c->e[i].group, c->e[i].name, c->disc_name[c->e[i].first.disc], c->e[i].first.path, c->e[i].nrefs); printf("%d unique models\n", c->n); return 0; }
    if (!strcmp(cmd, "export")) {
        MKDIR(argv[2]); int ok = 0;
        for (int i = 0; i < c->n; i++) {
            ac3_mesh m; if (!ac3_mesh_load(c, &c->e[i], &m)) continue; ac3_tex* t; int nt = ac3_mesh_textures(c, &c->e[i], &m, &t);
            char nm[200], fn[600]; ac3_file_name(&c->e[i], i, nm, sizeof nm); snprintf(fn, sizeof fn, "%s/%s.glb", argv[2], nm);
            if (ac3_export_glb(&m, t, nt, nm, 1.0f / 16, 1, fn)) ok++;
            ac3_textures_free(t, nt); ac3_mesh_free(&m);
            if (i % 50 == 0) fprintf(stderr, "\rexporting %d/%d", i, c->n);
        }
        fprintf(stderr, "\nexported %d models to %s\n", ok, argv[2]); return 0;
    }
    int idx = atoi(argv[2]); if (idx < 0 || idx >= c->n) { fprintf(stderr, "index out of range\n"); return 1; }
    ac3_mesh m; if (!ac3_mesh_load(c, &c->e[idx], &m)) return 1; ac3_tex* t; int nt = ac3_mesh_textures(c, &c->e[idx], &m, &t);
    if (!strcmp(cmd, "one")) { char nm[200]; ac3_file_name(&c->e[idx], idx, nm, sizeof nm); return ac3_export_glb(&m, t, nt, nm, 1.0f / 16, 1, argv[3]) ? 0 : 1; }
    int W = 480, H = 360; uint8_t* img = ac3_render(&m, t, nt, W, H, (float)atof(argv[4]), (float)atof(argv[5]), 1, 0);
    ac3_write_png(argv[3], img, W, H, 3); free(img); return 0;
}
