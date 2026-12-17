/* Havok 2 MOPP queries as GoldenEye: Rogue Agent's executable runs them on the .cdb sections' precomputed trees
 * (hkMoppBvTreeShape, class table). Original GERA code.
 *
 * A MOPP block (the .cdb section record's +0x14): float offset[3], float scale at +0x00 (little-endian once the
 * dword at +0x10 is 0xff), the code size at +0x20, the bytecode from +0x30. Positions quantise to
 * q = round((p - offset) * scale) (24 bits); a node works on 8-bit coordinates q >> (16 - shift) less its offset.
 * Keys are the mesh shape's: the section's triangle index (one subpart). */
#pragma once
#include <stdint.h>

typedef void (*EaglMoppKeyFn)(void *ctx, uint32_t key);
/* hkMoppBvTreeShape::queryAabb: every key whose node bounds meet
 * the box, in the code's order (no exact test: the caller's narrow phase decides) */
void eagl_mopp_query_aabb(const uint8_t *blk, const float mn[3], const float mx[3], EaglMoppKeyFn fn, void *ctx);

/* a key's ray test: the hit fraction along from -> to, only when below *best (then *best is lowered) */
typedef void (*EaglMoppRayFn)(void *ctx, uint32_t key, float *best);
/* hkMoppBvTreeShape::castRay: the segment clipped through the
 * tree, nearer child first, a farther child skipped once a hit lies before it. best: the running nearest fraction
 * (1 = none), shared across bodies as the world cast's output is. */
void eagl_mopp_cast_ray(const uint8_t *blk, const float from[3], const float to[3], float *best, EaglMoppRayFn fn,
                        void *ctx);
