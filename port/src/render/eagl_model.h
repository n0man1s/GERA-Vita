/* EAGL model objects (data-only ELF32 relocatables). Original GERA code. */
#pragma once
#include <stdint.h>
#include "render/eagl_elf.h"

typedef struct {
    const float *pos;       /* stream 13: float3, stored in triangle-strip order */
    const float *uv;        /* stream 14: float2 */
    const uint32_t *color;  /* stream 15: BGRA8 */
    const uint32_t *normal; /* stream 16: signed 11:11:10 packed normal */
    const int16_t *bone;    /* stream 17: bone matrix constant register (Xbox -96..95) */
    uint32_t count;
    char texture[32];
} EaglSubmesh;

typedef struct {
    uint8_t *data; /* relocated .data (pointers inside are live addresses) */
    uint32_t size;
    EaglSubmesh *subs;
    uint32_t sub_count;
    float bmin[3], bmax[3];
} EaglModel;

int eagl_model_load(EaglModel *m, const uint8_t *file, uint32_t size, EaglResolver resolve, void *user);
void eagl_model_free(EaglModel *m);
void eagl_unpack_normal(uint32_t packed, float out[3]);
