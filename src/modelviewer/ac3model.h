/* Ace Combat 3 model library: finds the game's 3D models in the disc archive (ACE.BPB), decodes them with their
   textures, and writes glTF binary (.glb). Shared by AC3ModelViewer.exe and ac3modeltool.

   Model file (as loaded by the game; offsets are relocated to pointers in RAM):
     +0  u32 flags            +4/+8/+12  vertex blocks (full, 1/2, 1/4 scale, or all the same offset)
     +16 0 (self)             +20 triangle list           +24 quad list
   vertex block: u32 count, then groups of 3 vertices in 20 bytes: xy0 xy1 xy2 (s16 x,y), z0|z1<<16, z2|pad
   triangle record (32 bytes): u32 ?, u8 i0 i1 i2 _, rgb0+code, rgb1, rgb2, uv0+clut, uv1+tpage, uv2
   quad record     (36 bytes): u32 ?, u8 i0 i1 i2 i3, rgb0+code, rgb1, rgb2, rgb3, uv0+clut, uv1+tpage, uv2|uv3<<16
   Drawn by the main program at 0x80062cf8 (vertices, RTPT) / 0x80062e8c (GT3) / 0x80062fec (GT4).
   Textures: the TIMs packed next to the models carry their VRAM positions; rebuilding VRAM from them gives the
   texture pages and CLUTs the polygons refer to. */
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct gen_disc gen_disc;
typedef struct gen_bpb gen_bpb;

typedef struct {
    uint8_t n;               /* 3 or 4 corners */
    uint8_t idx[4];
    uint8_t col[4][3];
    uint8_t uv[4][2];
    uint16_t tpage, clut;
    uint8_t code;            /* GPU command: bit2 textured, bit1 semi-transparent, bit0 raw (no shading) */
} ac3_poly;

typedef struct {
    int nv; int16_t (*v)[3];
    int np; ac3_poly* p;
    int lods;                /* vertex blocks in the file (1 or 3) */
    uint32_t flags;
} ac3_mesh;

/* one texture page + CLUT + transparency combination, cut to the texels the model uses */
typedef struct {
    uint16_t tpage, clut; uint8_t semi, textured;
    int u0, v0, w, h;        /* region of the 256x256 page */
    uint8_t* rgba;           /* w*h*4 */
} ac3_tex;

typedef struct {
    int disc;                /* index into the catalog's discs */
    char path[64];           /* archive path, e.g. "014/003.u/012" */
} ac3_ref;

typedef struct {
    uint64_t hash; unsigned size;
    char name[96];           /* display name */
    char group[64];          /* category for the list */
    int order;               /* sort key within the catalog */
    ac3_ref first; int nrefs;
    int nv, np, lods;
} ac3_entry;

typedef struct {
    int ndisc; gen_disc* disc[4]; gen_bpb* bpb[4]; char disc_name[4][32]; int usa[4];
    int n; ac3_entry* e;
} ac3_catalog;

typedef void (*ac3_progress_fn)(void* ctx, int done, int total, const char* what);

/* catalog every model on the given discs (any mix of JP disc 1/2 and USA); duplicates are merged */
ac3_catalog* ac3_catalog_build(const char** disc_paths, int ndisc, ac3_progress_fn prog, void* ctx);
void ac3_catalog_free(ac3_catalog* c);

int  ac3_mesh_load(ac3_catalog* c, const ac3_entry* e, ac3_mesh* m);
void ac3_mesh_free(ac3_mesh* m);
/* textures for the mesh (one per material); returns count */
int  ac3_mesh_textures(ac3_catalog* c, const ac3_entry* e, const ac3_mesh* m, ac3_tex** out);
void ac3_textures_free(ac3_tex* t, int n);
/* material index of each polygon (into the texture array) */
int  ac3_poly_material(const ac3_tex* t, int nt, const ac3_poly* p);

/* glTF binary; scale converts game units to metres (the tool uses 1/16) */
int ac3_export_glb(const ac3_mesh* m, const ac3_tex* t, int nt, const char* name, float scale, int nearest, const char* out_path);
/* PNG writer (RGBA or RGB), deflate-compressed */
int ac3_write_png(const char* path, const uint8_t* px, int w, int h, int channels);
unsigned char* ac3_png_encode(const uint8_t* px, int w, int h, int channels, size_t* outn);

/* software preview (tests / thumbnails): yaw/pitch in degrees, returns RGB w*h*3 */
uint8_t* ac3_render(const ac3_mesh* m, const ac3_tex* t, int nt, int w, int h, float yaw, float pitch, int textured, int wire);

/* game units -> glTF/viewer space: the game is x right, y down, z forward and models point their nose at +z; a 180-degree turn about z */
static inline void ac3_vertex_pos(const int16_t* v, float s, float* o){ o[0] = -v[0] * s; o[1] = -v[1] * s; o[2] = v[2] * s; }   /* nose +Z, up +Y, right wing -X (glTF convention) */
