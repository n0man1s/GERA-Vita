/* Small vector, quaternion and matrix helpers that several modules share. Each keeps the exact operation order of
 * the code it replaced, because results must stay bit-identical (see the notes per function); modules whose
 * original function rounds or orders differently keep their own version. */
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>

/* the larger helpers are plain static functions, so the compiler inlines or calls them as it did each module's own
 * copy; unused in some of the files that include this header */
#define VECMATH_FN static __attribute__((unused))

static inline float dot3(const float *a, const float *b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
/* o = a x b; o may alias a or b */
static inline void cross3(float *o, const float *a, const float *b) {
    float x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2], z = a[0] * b[1] - a[1] * b[0];
    o[0] = x;
    o[1] = y;
    o[2] = z;
}
/* squared distance in single precision, as the SSE code inlines it */
static inline float dist2_3d(const float a[3], const float b[3]) {
    float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return x * x + y * y + z * z;
}
/* on the x87 (53-bit precision): ((dx^2 + dy^2) + dz^2), unrounded */
static inline double dist2_x87(const float a[3], const float b[3]) {
    double x = (double)a[0] - b[0], y = (double)a[1] - b[1], z = (double)a[2] - b[2];
    return (x * x + y * y) + z * z;
}
/* the same, as stored to a float */
static inline float dist2_x87_stored(const float a[3], const float b[3]) {
    return (float)dist2_x87(a, b);
}
/* O = A x B for row-vector 4 x 4 matrices, each element summed left to right; O may alias A or B */
VECMATH_FN void mat4_mul(const float A[16], const float B[16], float O[16]) {
    float T[16];
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
            T[r * 4 + c] =
                A[r * 4] * B[c] + A[r * 4 + 1] * B[4 + c] + A[r * 4 + 2] * B[8 + c] + A[r * 4 + 3] * B[12 + c];
    memcpy(O, T, 64);
}
/* quaternion a towards b (or towards -b when their dot product <= 0) by t, then normalised as the x87 does
 * it: 1 / sqrt(((z z + w w) + x x) + y y) in double, each component (float)(k x) */
VECMATH_FN void quat_nlerp(float t, const float *a, const float *b, float *o) {
    float r[4];
    if (a[0] * b[0] + a[2] * b[2] + a[1] * b[1] + b[3] * a[3] <= 0.0f)
        for (int k = 0; k < 4; k++) r[k] = a[k] - (a[k] + b[k]) * t;
    else
        for (int k = 0; k < 4; k++) r[k] = (b[k] - a[k]) * t + a[k];
    double s = 1.0 / sqrt((((double)r[2] * r[2] + (double)r[3] * r[3]) + (double)r[0] * r[0]) + (double)r[1] * r[1]);
    for (int k = 0; k < 4; k++) o[k] = (float)(s * r[k]);
}
/* four quat_nlerps at once, by the same t: lane l is o[l] = quat_nlerp(t, a[l], b[l]), the same
 * operations in the same order. Done in phases over the four lanes (dot products and lerps, the double sums, the
 * square roots, the divides, the scaled stores), so the A9 overlaps four independent chains instead of waiting on one
 * nlerp's long chain at a time; VFPv3 has no fused multiply-add, so the results are bit-identical. Every input is read
 * before any output is written: o[l] may be a[l] or b[l] (the lanes themselves must be distinct). Not NEON: it
 * flushes denormals. */
VECMATH_FN void quat_nlerp4(float t, const float *const a[4], const float *const b[4], float *const o[4]) {
    float A[4][4], B[4][4], r[4][4];
    double s[4];
#pragma GCC unroll 4
    for (int l = 0; l < 4; l++)
#pragma GCC unroll 4
        for (int k = 0; k < 4; k++) {
            A[l][k] = a[l][k];
            B[l][k] = b[l][k];
        }
#pragma GCC unroll 4
    for (int l = 0; l < 4; l++) {
        if (A[l][0] * B[l][0] + A[l][2] * B[l][2] + A[l][1] * B[l][1] + B[l][3] * A[l][3] <= 0.0f)
#pragma GCC unroll 4
            for (int k = 0; k < 4; k++) r[l][k] = A[l][k] - (A[l][k] + B[l][k]) * t;
        else
#pragma GCC unroll 4
            for (int k = 0; k < 4; k++) r[l][k] = (B[l][k] - A[l][k]) * t + A[l][k];
    }
#pragma GCC unroll 4
    for (int l = 0; l < 4; l++)
        s[l] = (((double)r[l][2] * r[l][2] + (double)r[l][3] * r[l][3]) + (double)r[l][0] * r[l][0]) +
               (double)r[l][1] * r[l][1];
#pragma GCC unroll 4
    for (int l = 0; l < 4; l++) s[l] = sqrt(s[l]);
#pragma GCC unroll 4
    for (int l = 0; l < 4; l++) s[l] = 1.0 / s[l];
#pragma GCC unroll 4
    for (int l = 0; l < 4; l++)
#pragma GCC unroll 4
        for (int k = 0; k < 4; k++) o[l][k] = (float)(s[l] * r[l][k]);
}
/* qsort order for uint32_t keys */
VECMATH_FN int cmp_u32(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}
