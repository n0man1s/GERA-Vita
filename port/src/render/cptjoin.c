/* GERA: see cptjoin.h. Original GERA code. */
#include "render/cptjoin.h"

uint32_t cj_bound(uint32_t nmesh, const uint32_t *nidx) {
    uint64_t n = 0;
    for (uint32_t m = 0; m < nmesh; m++) n += (uint64_t)nidx[m] + 3; /* its indices + at most 3 for its join */
    return n > 0xffffffffu ? 0xffffffffu : (uint32_t)n;
}

uint32_t cj_build(uint32_t nmesh, const uint32_t *vofs, const uint16_t *const *idx, const uint32_t *nidx, uint16_t *out,
                  uint32_t cap, uint32_t *jofs) {
    uint32_t len = 0, last = 0;
    int have_last = 0; /* the list so far ends with a mesh's index (`last`) */
    for (uint32_t m = 0; m < nmesh; m++) {
        for (uint32_t i = 0; i < nidx[m]; i++) /* every container-wide index fits (0xffff left unused) */
            if ((uint64_t)vofs[m] + idx[m][i] > 0xfffe) return 0;
        if (have_last && nidx[m]) { /* the join: last, first (+ first again for an even start) */
            uint32_t first = vofs[m] + idx[m][0];
            if (len + 3 > cap) return 0;
            out[len++] = (uint16_t)last;
            out[len++] = (uint16_t)first;
            if (len & 1) out[len++] = (uint16_t)first;
        } else if (len & 1) { /* (a mesh without indices after an odd end: the last again) */
            if (len + 1 > cap) return 0;
            out[len] = len ? out[len - 1] : 0;
            len++;
        }
        jofs[m] = len;
        if (len + nidx[m] > cap) return 0;
        for (uint32_t i = 0; i < nidx[m]; i++) out[len++] = (uint16_t)(vofs[m] + idx[m][i]);
        if (nidx[m]) {
            last = out[len - 1];
            have_last = 1;
        }
    }
    return len;
}
