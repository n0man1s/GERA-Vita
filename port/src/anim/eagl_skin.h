/* Skinned EAGL meshes (characters, viewmodels): the Moh3_Skin_* render methods as the engine runs them.
 * Original GERA code.
 *
 * A skinned .mesh.o holds render methods (__RM) whose command lists the upload interpreter runs in
 * order, state carrying over from one method to the next:
 *   op3  variant (the character draw writes 0 into ComputationIndex::CompIdx for the normal pass)
 *   op16 GeoPrimState, op15 texture stage, op31 palette table (count, entries), op29 palette upload,
 *   op20 VS matrix (MVP / model / view), op5/op6 VS constants, op34/op35 PS constants, op9 streams,
 *   op2 draw block (+0 index count), op14 index buffer,
 *   op26 draw: DrawIndexedVertices(primitive (GeoPrimState: PT_TRIANGLESTRIP), count, indices).
 * The strips are stitched with repeated indices; drawing the vertex buffer in order is wrong.
 * Palette: each 16-byte entry {float w0, w1, w2, float packed bones b0 << 24 | b1 << 16 | b2 << 8}
 * becomes w0 M[b0] (+ w1 M[b1] if w1 != 0 (+ w2 M[b2] if w2 != 0)), M[b] = inverse bind x bone world;
 * the first n1/4 entries go to registers r1, r1 + 4, ..., the rest to r2, r2 + 4, ... A vertex's stream 4 names
 * the register of its entry (vertex program: a0 = v4.x, rows c[a0], c[a0 + 1], c[a0 + 2]). */
#pragma once
#include <stdint.h>
#include "render/eagl_cpt.h"

enum { SKIN_LIT, SKIN_SPECULAR, SKIN_ENVMAP, SKIN_SPECENV, SKIN_NFAM };

typedef struct {
    int fam;               /* ParentRM_Moh3_Skin_<family> */
    uint32_t rmoff;        /* the __RM symbol's offset in .data (the visibility groups' lists name RM + 0x38) */
    uint32_t first, count; /* vertices in the model's concatenated streams */
    /* the method's indexed triangle strip (op2 count, op14 indices) in the model's
     * index list, already offset by first */
    uint32_t ifirst, icount;
    char tex0[32];      /* stage 0 shape (SHAPENAME), "" = none */
    int stage1;         /* 1 = CharacterSpecularTexture, 2 = CharacterEnvMapTexture, 0 = none */
    int npal;           /* palette entries in effect for this method (inherited from the previous one) */
    const uint8_t *pal; /* npal x 16 bytes */
    uint8_t pb[64][3];  /* (GERA) the entries decoded at load: bone numbers (ROUND of the packed float) */
    float pw[64][3];    /*        and weights */
    int r1, n1, r2, n2; /* op29: register ranges (n in registers) */
    /* the family's two local VS constants (Specular / EnvMap c[10]/c[11] or
     * c[7]/c[8]; Lit c[86]) */
    float vsk[2][4];
    float psk[4];      /* the local PS constant (Specular c1 = spec scale in .a), default 1 */
    EaglCptMesh state; /* only .st (GeoPrimState) is used */
} EaglSkinRM;

typedef struct {
    uint8_t *data; /* relocated .data (owned) */
    uint32_t size;
    uint32_t nvert;
    float *pos, *uv, *nrm; /* malloc'd: float3 / float2 / float3 per vertex (all methods concatenated) */
    uint32_t *col;         /* BGRA8 per vertex */
    uint8_t *pidx;         /* per vertex: palette entry index within its method (0..npal-1) */
    uint32_t *idx;         /* all methods' strip indices (model vertex numbers), nidx of them */
    uint32_t nidx;
    EaglSkinRM *rm;
    int nrm_;
    float bmin[3], bmax[3];
    /* the __Model's visibility groups (reads them; the draw runs group k's methods only while the u16
     * at
     * (+0xc4) + 4 + 4k + 2 is non-zero, which the original writes from the drawing type's HiddenGeometry before every
     * draw):
     * +0x9c count, +0xa0 names, +0xcc {word, per group {n, n method pointers (RM + 0x38)}}. grp_name points into data;
     * grp_rms: the group's methods as bits over rm[] (nrm_ <= 64). ngrp 0: the methods are drawn without groups. */
    int ngrp;
    const char **grp_name;
    uint64_t *grp_rms;
    /* the __Model's bounding sphere: centre +0x8c..+0x94, radius +0x98 (the skinned node's
     * view test and the shadow camera read them); radius 0 = none */
    float sphere[4];
} EaglSkinModel;

int eagl_skin_load(EaglSkinModel *m, const uint8_t *file, uint32_t size);
void eagl_skin_free(EaglSkinModel *m);

/* Skin matrices: S[b] = inverse bind[b] x W[b] (row vectors), W = the skeleton's FK (model space). */
void eagl_skin_matrices(const float (*invbind)[16], const float (*W)[16], int n, float (*S)[16]);
/* A method's palette as the vertex program reads it: per entry three rows (vec4) of the transposed blended
 * matrix, i.e. out[3e + r] = column r of the blended row-vector matrix. Returns the entry count. */
int eagl_skin_palette(const EaglSkinRM *r, const float (*S)[16], int nbones, float (*out)[4]);
/* (GERA) all methods' palettes for one pose, one computation per run of methods sharing a palette: off[r] = method r's
 * first row in out (rows as eagl_skin_palette's). _rows: the size out needs. Returns the rows written. */
uint32_t eagl_skin_palette_rows(const EaglSkinModel *m);
uint32_t eagl_skin_palettes(const EaglSkinModel *m, const float (*S)[16], int nbones, float (*out)[4], uint32_t *off);
/* CPU skinning of one vertex (reference / checks): model-space position */
void eagl_skin_vertex(const EaglSkinModel *m, int rm, uint32_t v, const float (*pal)[4], float out[3]);
