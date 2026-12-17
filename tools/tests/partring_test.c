/* Host test of port/src/particle/partring.h: random flushes over many presents (gaps included, sizes up to the ring); every
 * range given out is checked against every range of the last PR_KEEP presents (this one included): never an overlap,
 * always inside the ring. Also counts the refusals (a flush that didn't fit: main.c's glBufferData fallback).
 * Build: gcc -O1 -Iport/src tools/tests/partring_test.c -o partring_test && ./partring_test */
#include "particle/partring.h"
#include <stdio.h>
#include <stdlib.h>
typedef struct { uint32_t F, a, n; } Rg;
static Rg live[1 << 16]; static int nlive;
static uint32_t rs = 1; static uint32_t rnd(void) { rs = rs * 1103515245u + 12345u; return rs >> 8; }
int main(void) {
    int fails = 0; long given = 0, refused = 0, wraps = 0;
    for (int run = 0; run < 40; run++) {
        uint32_t nv = run % 4 == 0 ? 1000 : run % 4 == 1 ? 65536 : run % 4 == 2 ? 393216 : 7919;
        PrRing R = { 0 }; nlive = 0;
        uint32_t F = run % 3 == 0 ? 0xfffffff0u : (uint32_t)rnd();   /* (the present counter wrapping too) */
        for (int frame = 0; frame < 20000; frame++) {
            F += rnd() % 23 == 0 ? 1 + rnd() % 20 : 1;          /* sometimes presents without a flush */
            int k = 0; for (int i = 0; i < nlive; i++) if (F - live[i].F < PR_KEEP) live[k++] = live[i];   /* the kept ones */
            nlive = k;
            int nf = rnd() % 4;
            for (int f = 0; f < nf; f++) {
                uint32_t n = 1 + (rnd() % 8 == 0 ? rnd() % nv : rnd() % (nv / 16 + 1));
                uint32_t h0 = R.head;
                int b = pr_ring_alloc(&R, F, n, nv);
                if (b < 0) { refused++; if (R.head != h0) { printf("FAIL: a refusal moved the head\n"); fails++; } continue; }
                given++;
                if ((uint32_t)b + n > nv) { printf("FAIL: range past the ring's end\n"); fails++; }
                if ((uint32_t)b < h0 % nv && h0 % nv) wraps++;
                for (int i = 0; i < nlive; i++) {
                    uint32_t a0 = live[i].a, a1 = a0 + live[i].n;
                    if ((uint32_t)b < a1 && a0 < (uint32_t)b + n) { printf("FAIL run %d frame %d: [%d, %u) overlaps a kept range [%u, %u) of present %u (now %u)\n", run, frame, b, b + n, a0, a1, live[i].F, F); fails++; break; }
                }
                if (nlive < (1 << 16)) live[nlive++] = (Rg){ F, (uint32_t)b, n };
            }
            if (fails > 5) return 1;
        }
    }
    printf("%s: %ld ranges given, %ld refused, %ld wraps\n", fails ? "FAIL" : "ok", given, refused, wraps);
    return fails ? 1 : 0;
}
