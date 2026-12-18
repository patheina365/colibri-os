/* Colibri SDK -- inside: a 3D model as the file reader builds it (reader/model.c) and the SDK draws it
   (sdk/lib/model.c). It travels from the one to the other packed (model_pack, c_model_unpack). */
#pragma once
#include <stdint.h>
#include "colibri.h"

#define MOST_POINTS (8 << 20)
#define MOST_TRIANGLES (10 << 20)
#define MOST_MATERIALS 65536
#define MOST_TEXTURES 256
#define MOST_FILE ((size_t)512 << 20)
#define FLAT 0x80000000u                /* (in a triangle's material: no smooth normals, the face's own) */

typedef struct { float r, g, b, a; int tex; } Mat;
typedef struct { uint32_t *px; int w, h; } Tex;

struct CModel {
    int nv, nt, cap_v, cap_t, nm, ntex;
    float *pos, *nor, *uv;              /* 3, 3, 2 per point (nor, uv may be 0) */
    float *smooth;                      /* for the triangles without normals: the faces around each point, averaged (may be 0) */
    uint32_t *col;                      /* per point (may be 0) */
    uint32_t *tri, *mat;                /* 3 per triangle; material | FLAT */
    Mat *mats;
    Tex *tex;
    float lo[3], hi[3];
    char format[24], units[16], note[160];
    int parts;
    /* for drawing */
    float *scr;                         /* per point: x, y, z (camera) */
    float *depth;                       /* 1/z per sample */
    uint32_t *color;
    int bw, bh, cap_s;
};

static inline int byte_of(float v) { return !(v > 0) ? 0 : v >= 1 ? 255 : (int)(v * 255 + 0.5f); }      /* (nan: 0) */
static inline uint32_t rgb_float(float r, float g, float b) { return 0xFF000000u | (uint32_t)byte_of(r) << 16 | (uint32_t)byte_of(g) << 8 | (uint32_t)byte_of(b); }
int model_finish(CModel *m);                    /* after reading or unpacking: its size, round edges; 0 = no memory */
#define MODEL_MAGIC 0x4C444F4Du                 /* "MODL" */
/* Packed: a head, then pos (nv * 3 floats), nor (nv * 3, if PACK_NOR), uv (nv * 2, if PACK_UV), col (nv, if
   PACK_COL), tri (nt * 3), mat (nt), mats (nm Mat), then each picture: w, h and w * h pixels */
enum { PACK_NOR = 1, PACK_UV = 2, PACK_COL = 4 };
typedef struct { uint32_t magic, nv, nt, nm, ntex, flags, parts, reserved; char format[24], units[16], note[160]; } ModelHead;
