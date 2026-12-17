/* GERA: the particle vertex ring's ranges (main.c part_flush). Vertices are put at a running
 * position; each present's first vertex is kept for the last PR_KEEP presents, and a new range may not reach the
 * oldest of them, so whatever the last PR_KEEP - 1 presents' frames (and this one's) wrote is never overwritten.
 * Host test: tools/tests/partring_test.c. */
#pragma once
#include <stdint.h>
#define PR_KEEP 8u
typedef struct {
    uint32_t head, fs[PR_KEEP], fr;
    int seen;
} PrRing;
/* n vertices' first index in a ring of nv for a flush in present F; -1 when they don't fit (nothing changes then) */
static inline int pr_ring_alloc(PrRing *r, uint32_t F, uint32_t n, uint32_t nv) {
    if (!r->seen || F != r->fr) { /* the presents since the last flush: their ranges start here */
        uint32_t k = !r->seen || F - r->fr > PR_KEEP ? PR_KEEP : F - r->fr;
        for (uint32_t i = 0; i < k; i++) r->fs[(F - i) % PR_KEEP] = r->head;
        r->fr = F;
        r->seen = 1;
    }
    uint32_t tail = r->fs[(F + 1) % PR_KEEP]; /* the oldest kept present's (F - PR_KEEP + 1) first vertex */
    uint32_t used = r->head - tail, pos = r->head % nv, pad = pos + n > nv ? nv - pos : 0;
    if (n > nv || used + pad + n > nv) return -1;
    r->head += pad;
    int base = (int)(r->head % nv);
    r->head += n;
    return base;
}
