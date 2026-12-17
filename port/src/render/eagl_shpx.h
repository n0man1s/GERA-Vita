/* EA SHPX textures (Xbox). Original GERA code. */
#pragma once
#include <stdint.h>
#include "core/viv.h"

/* Source types and the Xbox D3D formats the engine creates for them (type -> format switch): 0x60 DXT1, 0x61 DXT3, 0x62
 * DXT5, 0x64 A8, 0x7B P8, 0x7D A8R8G8B8. Header flag 0x2000
 * (word at +0x0C) selects the swizzled format; without it the linear one. */
enum { SHPX_P8 = 0x7B, SHPX_ARGB = 0x7D, SHPX_DXT1 = 0x60, SHPX_DXT3 = 0x61, SHPX_DXT5 = 0x62, SHPX_A8 = 0x64 };
#define SHPX_SWIZZLED 0x2000

/* Mip levels: the header's u32 at +0x0C carries the level count in its top nibble. The texture setup stores
 * (word >> 28) + 1 and the original passes it to XGSetTextureHeader as the D3D texture's Levels, so the Xbox samples
 * exactly those levels. (The block size is not a reliable count: paletted blocks carry padding, and the old
 * size-based inference disagreed with the header on 163 of 1_3's 856 images.) */
#define SHPX_MAX_LEVELS 13

typedef struct {
    uint8_t type; /* source type */
    uint16_t width, height;
    int compressed;  /* 1: pixels is DXT1/3/5 block data; 0: RGBA8, rows top to bottom (A8 -> 0,0,0,a) */
    uint32_t size;   /* bytes of the top level */
    uint8_t *pixels; /* malloc'd: every level, top first, each at level_off[] */
    uint8_t levels;  /* levels decoded (1 = the top only): the header's count, less any the block can't hold */
    uint32_t level_off[SHPX_MAX_LEVELS], level_size[SHPX_MAX_LEVELS];
} ShpxImage;

/* Decodes the image named `shape` (4-char entry name) from an in-memory SHPX file. 0 on success. */
int shpx_decode_named(const uint8_t *b, uint32_t size, const char *shape, ShpxImage *out);
/* Decodes the k-th image of an in-memory SHPX file (0 = the first, the header's +0x14). 0 on success. */
int shpx_decode_index(const uint8_t *b, uint32_t size, uint32_t k, ShpxImage *out);

/* Decodes the image record at `off` in a buffer (its palette found through the record chain, as in an SHPX file),
 * e.g. a font's atlas (.xfn +0x1c). 0 on success. */
int shpx_decode_at(const uint8_t *b, uint32_t size, uint32_t off, ShpxImage *out);
/* Finds the image named `shape` in any .xsh/.csf inside the archive. 0 on success. */
int shpx_find(const Viv *v, const char *shape, ShpxImage *out);
void shpx_free(ShpxImage *img);

/* The smallest alpha (0..255) a sample of the image's first `levels` levels can return on the GPU (DXT1 punch-through,
 * DXT3 / DXT5 alphas, decoded RGBA): bilinear and mip filtering cannot go below it. */
int shpx_min_alpha(const ShpxImage *img, int levels);
