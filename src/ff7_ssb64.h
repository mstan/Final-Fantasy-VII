#ifndef FF7_SSB64_H
#define FF7_SSB64_H
/* Smash 64 (US v1.0) Pikachu asset loader: VPK0/reloc, joint tree, F3DEX2 display
 * lists -> triangles, CI4 textures, Figatree/Event32 animation -> segments.
 * Pure functions on byte buffers.  1:1 mirror of tools/ff7_ref_ssb64.py.
 * Determinism contract: see ff7_pk_util.h. */
#include <stddef.h>
#include <stdint.h>

#include "ff7_pk_util.h"

#define SSB_JOINTS 27
#define SSB_TRACKS 10          /* RotX RotY RotZ TraI TraX TraY TraZ ScaX ScaY ScaZ */
#define SSB_CLIPS 22
#define SSB_ROM_SIZE (16u * 1024u * 1024u)

typedef struct SsbJoint {
    int parent;                /* -1 root */
    double t[3], r[3], s[3];   /* binary32 values widened exactly */
    int tri0, tri1;            /* triangle range in SsbAssets.tris */
} SsbJoint;

typedef struct SsbTri {
    int joint, mat;
    int src[3];                /* vertex's own joint (matrix-stack skinning) */
    double pos[3][3];
    double uv[3][2];
    double nrm[3][3];
} SsbTri;

typedef struct SsbTexture {
    int w, h;
    uint8_t *idx;              /* w*h CI4 indices */
    uint8_t pal[16][4];        /* RGBA */
    int64_t key_image, key_pal;
} SsbTexture;

typedef struct SsbMaterial {
    int texture;               /* -1 = untextured */
    uint8_t color[4];
    int sampler[4];            /* cms, cmt, window w, window h */
} SsbMaterial;

typedef struct SsbSeg {
    double start, dur, base, target, rate0, rate1;
    int kind;                  /* 0 hold 1 linear 2 cubic 3 step */
} SsbSeg;

typedef struct SsbClip {
    const char *name;
    double ticks;
    SsbSeg *seg[SSB_JOINTS][SSB_TRACKS];
    int nseg[SSB_JOINTS][SSB_TRACKS];
    int has_tra[SSB_JOINTS];   /* any Tra track present */
} SsbClip;

typedef struct SsbAssets {
    SsbJoint joints[SSB_JOINTS];
    SsbTri *tris;
    int ntris;
    SsbTexture *tex;
    int ntex;
    SsbMaterial *mats;
    int nmats;
    SsbClip clips[SSB_CLIPS];
} SsbAssets;

typedef struct SsbWorld {
    double R[9], t[3];
} SsbWorld;

/* rom: normalized big-endian z64, exactly 16 MiB (caller has verified the SHA-256). */
int ssb_load(const uint8_t *rom, size_t rom_size, SsbAssets *out, PkErr *err);
void ssb_free(SsbAssets *a);
const SsbClip *ssb_clip(const SsbAssets *a, const char *name);

/* Local joint transforms of a clip at a 60 Hz tick (binary64). */
void ssb_sample_tick(const SsbAssets *a, const SsbClip *c, double tick,
                     double T[SSB_JOINTS][3], double R[SSB_JOINTS][3], double S[SSB_JOINTS][3]);
void ssb_bind_pose(const SsbAssets *a, double T[SSB_JOINTS][3], double R[SSB_JOINTS][3],
                   double S[SSB_JOINTS][3]);
void ssb_world_matrices(const SsbAssets *a, double T[SSB_JOINTS][3], double R[SSB_JOINTS][3],
                        double S[SSB_JOINTS][3], SsbWorld out[SSB_JOINTS]);
void ssb_xform_point(const SsbWorld *w, const double *p, double *o);
/* World-space positions/normals per triangle corner; arrays of ntris*9 doubles. */
void ssb_posed_triangles(const SsbAssets *a, const SsbWorld W[SSB_JOINTS], double *P, double *N);

#endif
