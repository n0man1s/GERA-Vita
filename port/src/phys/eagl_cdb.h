/* EAGL compartment collision (.cdb). Original GERA code; layout per the engine's loader. */
#pragma once
#include <stdint.h>

typedef struct {
    uint32_t type; /* section type = Havok collision filter value (0, or 0x80000000 | layer bits) */
    uint32_t ntris;
    const uint16_t *tris; /* ntris x {v0, v1, v2, material} */
    /* the section's MOPP code (record +0x10 size, +0x14 the block: offset xyz + scale (+0x00, little-endian once
     * +0x10 is 0xff, else swapped), size +0x20 (the whole block), the bytecode from +0x30); NULL when
     * absent */
    const uint8_t *mopp;
    uint32_t mopp_size;
} EaglCdbSection;

typedef struct {
    uint8_t *file; /* owned */
    uint32_t size;
    const float *verts; /* nverts x float3, world space */
    uint32_t nverts;
    EaglCdbSection sec[16];
    uint32_t nsec;
} EaglCdb;

/* Takes ownership of `file` (malloc'd). Returns 0 on success. */
int eagl_cdb_load(EaglCdb *c, uint8_t *file, uint32_t size);
void eagl_cdb_free(EaglCdb *c);
