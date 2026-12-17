/* GERA: joining a compartment's consecutive meshes into one draw (original GERA code, no engine part).
 * A compartment's meshes are triangle strips drawn one glDrawElements each. Two consecutive meshes with exactly the
 * same draw state can be one draw: their strips in one index list, joined by repeated indices. Every triangle across a
 * join repeats an index (zero area: it covers no sample), and each mesh starts at an even position, so every real
 * triangle keeps its winding; the vertices are the same ones (container-wide indices, the attributes from the buffers'
 * start). */
#pragma once
#include <stdint.h>

/* The joined index list's size bound for meshes with these index counts. */
uint32_t cj_bound(uint32_t nmesh, const uint32_t *nidx);
/* Builds the list: mesh m's own indices (its strip, local to the mesh) plus vofs[m] (its first vertex in the
 * container), at out[jofs[m]] (always even), the meshes in order, each joined to the previous one by repeated indices.
 * Returns the list's length, or 0 (nothing usable) when a container-wide index would exceed 0xfffe or the bound is too
 * small. */
uint32_t cj_build(uint32_t nmesh, const uint32_t *vofs, const uint16_t *const *idx, const uint32_t *nidx, uint16_t *out,
                  uint32_t cap, uint32_t *jofs);
/* The index count of one draw of meshes [m, e) (e > m) from the list. */
static inline uint32_t cj_count(const uint32_t *jofs, const uint32_t *nidx, uint32_t m, uint32_t e) {
    return jofs[e - 1] + nidx[e - 1] - jofs[m];
}
