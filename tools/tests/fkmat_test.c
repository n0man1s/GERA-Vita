/* fkmat_test: eagl_anim.c's mat_mul (16 interleaved chains) against the old per-element loop, bit for bit.
 * Inputs: random rotations / translations as FK sees them (pose matrices x parent world matrices, chained 47 deep),
 * random bit patterns, and specials (+-0, denormals, +-inf, NaN, FLT_MAX). Build with -ffp-contract=off (the A9's
 * VFPv3 has no fused multiply-add; x86 would otherwise contract). BREAK=1: a negative control (one term reordered). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <float.h>
static void mm_old(const float *A, const float *B, float *R) {
    float T[16];
    for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) {
        float s = 0; for (int k = 0; k < 4; k++) s += A[r * 4 + k] * B[k * 4 + c];
        T[r * 4 + c] = s;
    }
    memcpy(R, T, 64);
}
static int g_brk;
#ifdef FKMAT_EXTRACT                          /* (fkmat_check.sh: eagl_anim.c's own mat_mul, renamed) */
#include FKMAT_EXTRACT
static void mm_new(const float *A, const float *B, float *R) {
    mat_mul(A, B, R);
    if (g_brk) { float T = ((0.0f + A[4] * B[1]) + A[6] * B[9]) + A[5] * B[5] + A[7] * B[13]; R[5] = T; }
}
#else
static void mm_new(const float *A, const float *B, float *R) {
    float T[16];
#pragma GCC unroll 16
    for (int i = 0; i < 16; i++) T[i] = 0.0f + A[i & ~3] * B[i & 3];
#pragma GCC unroll 3
    for (int k = 1; k < 4; k++) {
#pragma GCC unroll 16
        for (int i = 0; i < 16; i++) T[i] = T[i] + A[(i & ~3) + k] * B[k * 4 + (i & 3)];
    }
    if (g_brk) T[5] = ((0.0f + A[4] * B[1]) + A[6] * B[9]) + A[5] * B[5] + A[7] * B[13];
    memcpy(R, T, 64);
}
#endif
static uint64_t g_s = 88172645463325252ull;
static uint32_t rnd(void) { g_s ^= g_s << 13; g_s ^= g_s >> 7; g_s ^= g_s << 17; return (uint32_t)g_s; }
static float rf(float lo, float hi) { return lo + (hi - lo) * (rnd() / 4294967296.0f); }
static float bits(void) { uint32_t u = rnd(); float f; memcpy(&f, &u, 4); return f; }
static const float SP[] = { 0.0f, -0.0f, 1.0f, -1.0f, 1e-45f, -1e-45f, 1e-38f, FLT_MIN, FLT_MAX, -FLT_MAX, INFINITY, -INFINITY, NAN, 0.5f, 3e38f };
static void pose(float *M) {   /* pose_matrix of a random unit quaternion and translation */
    float x = rf(-1, 1), y = rf(-1, 1), z = rf(-1, 1), w = rf(-1, 1), l = sqrtf(x * x + y * y + z * z + w * w);
    if (l < 1e-6f) l = 1; x /= l; y /= l; z /= l; w /= l;
    float R[16] = { 1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w), 0,
                    2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w), 0,
                    2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y), 0,
                    rf(-2, 2), rf(-2, 2), rf(-2, 2), 1 };
    memcpy(M, R, 64);
}
static long cmp(const float *A, const float *B) {
    float a[16], b[16]; mm_old(A, B, a); mm_new(A, B, b);
    for (int i = 0; i < 16; i++) {
        uint32_t x, y; memcpy(&x, &a[i], 4); memcpy(&y, &b[i], 4);
        if (x != y && !(isnan(a[i]) && isnan(b[i]))) return 1;
    }
    return 0;
}
int main(void) {
    g_brk = getenv("BREAK") ? atoi(getenv("BREAK")) : 0;
    long n = 0, d = 0, nan = 0;
    for (int t = 0; t < 200000; t++) {               /* FK chains, 47 deep, from world matrices with large translations */
        float W[16], L[16], O[16]; pose(W); W[12] = rf(-500, 500); W[13] = rf(-500, 500); W[14] = rf(-50, 300);
        for (int j = 0; j < 47; j++) { pose(L); d += cmp(L, W); n++; mm_old(L, W, O); memcpy(W, O, 64); }
    }
    for (int t = 0; t < 3000000; t++) {             /* random bit patterns, mixed with specials */
        float A[16], B[16];
        for (int i = 0; i < 16; i++) {
            int m = rnd() % 4;
            A[i] = m == 0 ? bits() : m == 1 ? SP[rnd() % 15] : rf(-4, 4);
            m = rnd() % 4;
            B[i] = m == 0 ? bits() : m == 1 ? SP[rnd() % 15] : rf(-4, 4);
        }
        float o[16]; mm_old(A, B, o); for (int i = 0; i < 16; i++) nan += isnan(o[i]) != 0;
        d += cmp(A, B); n++;
    }
    for (int i = 0; i < 15; i++) for (int j = 0; j < 15; j++) {   /* every pair of specials in every slot */
        for (int s = 0; s < 16; s++) {
            float A[16], B[16]; for (int k = 0; k < 16; k++) { A[k] = rf(-1, 1); B[k] = rf(-1, 1); }
            A[s] = SP[i]; B[(s * 5) & 15] = SP[j]; d += cmp(A, B); n++;
        }
    }
    printf("%ld products compared (%ld NaN outputs, NaN = NaN), %ld differ\n", n, nan, d);
    return d != 0;
}
