/* The frame gives the soldiers' "enemyhit" particles.
 * Original GERA code, header-only so the emulator test builds it
 * alone; compile with -ffp-contract=off.
 *
 * n: the contact's +0 (the hit normal), p: its +0x10 (the point). The matrix (rows x, y, z, position; columns w 0, 0,
 * 0, 1, as write three floats each into an identity) goes to the system's
 * .
 *  - |n . (1, 0, 0)| on the x87 (n0 + 0 n1, + 0 n2) against 0.9999f, so a NaN takes the
 *    second branch too;
 *  - |n.x| <= 0.9999: y = n x (1, 0, 0) = (n1 0 - n2 0, n2 - n0 0, n0 0 - n1), normalised; x = y x n, normalised;
 *  - otherwise: x = n x (0, 0, 1) = (n1 - n2 0, n2 0 - n0, n0 0 - n1 0), normalised; y = n x x, normalised;
 *  - z = n as it is. Every product with the axes' zeros is computed (the signs of zero follow).
 * normalises: the length on the x87 ((x x + y y) + z z, sqrt, double precision at the control word 0x27f),
 * stored as a float; unless the unrounded length is 0, each component times 1 / (the float length) in single. */
#pragma once
#include <math.h>
/* (no fused multiply-adds here, whatever the file's options: the products and sums round as the SSE ones do) */
#pragma GCC push_options
#pragma GCC optimize("fp-contract=off")

static inline void eagl_norm_1f0b0(float v[3]) {
    double l2 = (double)v[0] * v[0] + (double)v[1] * v[1];
    l2 = l2 + (double)v[2] * v[2];
    double l = sqrt(l2);
    if (l == 0.0) return;
    float k = 1.0f / (float)l;
    v[0] = v[0] * k;
    v[1] = k * v[1];
    v[2] = k * v[2];
}

static inline void eagl_enemyhit_frame(const float n[3], const float p[3], float M[16]) {
    const float z0 = 0.0f;
    double t = (double)n[0] + (double)n[1] * 0.0; /* n0 + n1 x 0 on the x87 */
    t = t + (double)n[2] * 0.0;                   /* + n2 x 0 */
    float x[3], y[3];
    float n2z = n[2] * z0; /* n2 x 0 in single */
    /* taken when 0.9999 < |t| or t is a NaN */
    if (!(fabs(t) > (double)0.9999f) && fabs(t) == fabs(t)) {
        y[0] = n[1] * z0 - n2z;
        float n0z = n[0] * z0;
        y[1] = n[2] - n0z;
        y[2] = n0z - n[1];
        eagl_norm_1f0b0(y);
        x[0] = y[1] * n[2] - n[1] * y[2];
        x[1] = y[2] * n[0] - y[0] * n[2];
        x[2] = n[1] * y[0] - y[1] * n[0];
        eagl_norm_1f0b0(x);
    } else {
        x[0] = n[1] - n2z;
        x[1] = n2z - n[0];
        x[2] = n[0] * z0 - n[1] * z0;
        eagl_norm_1f0b0(x);
        y[0] = n[1] * x[2] - x[1] * n[2];
        y[1] = x[0] * n[2] - x[2] * n[0];
        y[2] = x[1] * n[0] - n[1] * x[0];
        eagl_norm_1f0b0(y);
    }
    M[0] = x[0];
    M[1] = x[1];
    M[2] = x[2];
    M[3] = 0.0f;
    M[4] = y[0];
    M[5] = y[1];
    M[6] = y[2];
    M[7] = 0.0f;
    M[8] = n[0];
    M[9] = n[1];
    M[10] = n[2];
    M[11] = 0.0f;
    M[12] = p[0];
    M[13] = p[1];
    M[14] = p[2];
    M[15] = 1.0f;
}
#pragma GCC pop_options
