/* The player's easy aim: the frustum, the view, the direction and the arms' lean. Original GERA code; see
 * eagl_easyaim.h.
 *
 * The arithmetic follows the executable's: SSE parts in single precision in the instructions' order, the x87 parts in
 * double (the game's control word 0x27f: 53-bit), with the stores to float where the code stores. Checked against the
 * original in an emulator. */
#pragma GCC optimize("fp-contract=off")
#include "char/eagl_easyaim.h"
#include "core/step60.h"
#include <math.h>
#include <string.h>

/* the x87 length of (x, y, z) summed x^2 + y^2 + z^2 */
static double len_xyz(float x, float y, float z) {
    return sqrt((double)x * x + (double)y * y + (double)z * z);
}
/* ... and summed z^2 + y^2 + x^2 */
static double len_zyx(float x, float y, float z) {
    return sqrt((double)z * z + (double)y * y + (double)x * x);
}

/* the length kept on the x87 stack is compared with 0; the reciprocal of its float store scales */
void ea_norm(float v[3]) {
    double l = len_xyz(v[0], v[1], v[2]);
    float lf = (float)l;
    if (l == 0.0) return;
    float inv = 1.0f / lf;
    v[0] = v[0] * inv;
    v[1] = inv * v[1];
    v[2] = inv * v[2];
}
/* the normalisations that store the length first and compare the float */
static void norm_st(float *x, float *y, float *z) {
    float lf = (float)len_xyz(*x, *y, *z);
    if (lf == 0.0f) return;
    float inv = 1.0f / lf;
    *x = *x * inv;
    *y = inv * *y;
    *z = inv * *z;
}

/* plane (n, d) through M: n' = n's rows through M's rotation, d' = n' . (M applied to n d) */
static void plane_xform(float n[3], float *d, const float *m) {
    float qx = n[0] * *d, qy = n[1] * *d, qz = n[2] * *d;
    float tx = ((m[8] * qz + m[4] * qy) + m[0] * qx) + m[12];
    float ty = ((m[9] * qz + m[5] * qy) + qx * m[1]) + m[13];
    float tz = ((m[2] * qx + m[10] * qz) + m[6] * qy) + m[14];
    float nx = (m[8] * n[2] + m[4] * n[1]) + m[0] * n[0];
    float ny = (m[9] * n[2] + m[5] * n[1]) + n[0] * m[1];
    float nz = (m[2] * n[0] + m[10] * n[2]) + m[6] * n[1];
    n[0] = nx;
    n[1] = ny;
    n[2] = nz;
    *d = (nx * tx + ny * ty) + nz * tz;
}
/* the normal normalised (float compare), d over |n|^2 */
static void plane_norm(float n[3], float *d) {
    norm_st(&n[0], &n[1], &n[2]);
    *d = *d / ((n[0] * n[0] + n[1] * n[1]) + n[2] * n[2]);
}

void ea_frustum(EaFrustum *f, float w, float h, float nr, float fr, const float M[16]) {
    if (w == 0.0f) w = 0.1f;
    if (h == 0.0f) h = 0.1f;
    if (nr < 0.0f) nr = 0.1f;
    if (fr < nr) fr = nr + 1.0f;
    float hw = 0.0f - w * 0.5f, hh = 0.0f - h * 0.5f;
    static const float Z = 0.0f;
    float P[6][4] = {
        { Z, -1.0f, Z, 0.0f - nr }, /* +0x50: near */
        { Z, 1.0f, Z, fr },         /* +0x70: far */
        { -1.0f, hw, Z, 0.0f },     /* +0x90 */
        { 1.0f, hw, Z, 0.0f },      /* +0xb0 */
        { Z, hh, 1.0f, 0.0f },      /* +0xd0 */
        { Z, hh, -1.0f, 0.0f },     /* +0xf0 */
    };
    for (int i = 2; i < 6; i++) norm_st(&P[i][0], &P[i][1], &P[i][2]);
    /* each plane through M (the centre / corners it also moves are not used by the sphere test) */
    for (int i = 0; i < 6; i++) {
        float n[3] = { P[i][0], P[i][1], P[i][2] }, d = P[i][3];
        plane_xform(n, &d, M);
        plane_norm(n, &d);
        memcpy(f->n[i], n, 12);
        f->d[i] = d;
    }
}

int ea_frustum_sphere(const EaFrustum *f, const float c[3], float r) {
    for (int i = 0; i < 6; i++) {
        float s = ((f->n[i][0] * c[0] + f->n[i][1] * c[1]) + f->n[i][2] * c[2]) - f->d[i];
        if (s > r) return 1;
        if (r > s && s > 0.0f - r) return 2;
    }
    return 2;
}

void ea_view(const float a[16], const float b[16], float L[16]) {
    /* (this = L, a, b): each element's sum in the instructions' order */
    float o[16];
    o[0] = ((a[0] * b[0] + b[8] * a[2]) + a[1] * b[4]) + a[3] * b[12];
    o[1] = ((b[9] * a[2] + a[0] * b[1]) + a[1] * b[5]) + b[13] * a[3];
    o[2] = ((a[0] * b[2] + b[10] * a[2]) + a[1] * b[6]) + b[14] * a[3];
    o[3] = ((a[1] * b[7] + a[3] * b[15]) + b[3] * a[0]) + b[11] * a[2];
    o[4] = ((a[5] * b[4] + b[8] * a[6]) + a[7] * b[12]) + a[4] * b[0];
    o[5] = ((a[4] * b[1] + b[5] * a[5]) + b[9] * a[6]) + b[13] * a[7];
    o[6] = ((a[5] * b[6] + b[10] * a[6]) + b[14] * a[7]) + a[4] * b[2];
    o[7] = ((a[4] * b[3] + a[7] * b[15]) + a[6] * b[11]) + a[5] * b[7];
    o[8] = ((a[9] * b[4] + b[8] * a[10]) + a[11] * b[12]) + a[8] * b[0];
    o[9] = ((a[8] * b[1] + b[5] * a[9]) + b[13] * a[11]) + b[9] * a[10];
    o[10] = ((a[9] * b[6] + b[14] * a[11]) + b[10] * a[10]) + a[8] * b[2];
    o[11] = ((a[8] * b[3] + a[11] * b[15]) + a[10] * b[11]) + a[9] * b[7];
    o[12] = ((a[13] * b[4] + a[15] * b[12]) + a[14] * b[8]) + a[12] * b[0];
    o[13] = ((a[14] * b[9] + a[12] * b[1]) + b[5] * a[13]) + b[13] * a[15];
    o[14] = ((a[13] * b[6] + b[14] * a[15]) + a[14] * b[10]) + a[12] * b[2];
    o[15] = ((a[14] * b[11] + a[12] * b[3]) + a[15] * b[15]) + a[13] * b[7];
    /* Gram-Schmidt on rows 0..2 (the x87 lengths summed z^2 + y^2 + x^2, compared as floats) */
    float x0 = o[0], y0 = o[1], z0 = o[2];
    float l = (float)len_zyx(x0, y0, z0);
    if (l != 0.0f) {
        float inv = 1.0f / l;
        z0 = z0 * inv;
        x0 = inv * x0;
        y0 = y0 * inv;
    }
    float d = (o[4] * x0 + y0 * o[5]) + z0 * o[6];
    float x1 = o[4] - x0 * d, y1 = o[5] - y0 * d, z1 = o[6] - z0 * d;
    l = (float)len_zyx(x1, y1, z1);
    if (l != 0.0f) {
        float inv = 1.0f / l;
        x1 = inv * x1;
        y1 = y1 * inv;
        z1 = z1 * inv;
    }
    float d0 = (o[8] * x0 + y0 * o[9]) + z0 * o[10];
    float z2 = o[10] - z0 * d0, x2 = o[8] - x0 * d0, y2 = o[9] - y0 * d0;
    float d1 = (x1 * o[8] + y1 * o[9]) + z1 * o[10];
    y2 = y2 - y1 * d1;
    z2 = z2 - z1 * d1;
    x2 = x2 - x1 * d1;
    l = (float)len_zyx(x2, y2, z2);
    if (l != 0.0f) {
        float inv = 1.0f / l;
        x2 = inv * x2;
        y2 = y2 * inv;
        z2 = z2 * inv;
    }
    o[0] = x0;
    o[1] = y0;
    o[2] = z0;
    o[4] = x1;
    o[5] = y1;
    o[6] = z1;
    o[8] = x2;
    o[9] = y2;
    o[10] = z2;
    memcpy(L, o, 64);
}

void ea_joint_point(const float J[3], const float W[16], float out[3]) {
    out[0] = ((W[8] * J[2] + W[4] * J[1]) + W[0] * J[0]) + W[12];
    out[1] = ((W[9] * J[2] + W[5] * J[1]) + W[1] * J[0]) + W[13];
    out[2] = ((W[10] * J[2] + W[6] * J[1]) + W[2] * J[0]) + W[14];
}

float ea_dist2(const float p[3], const float e[3]) {
    float dx = p[0] - e[0], dy = p[1] - e[1], dz = p[2] - e[2];
    return (dx * dx + dy * dy) + dz * dz;
}

void ea_dir(const float P[3], const float L[16], float D[3]) {
    D[0] = P[0] - L[12];
    D[1] = P[1] - L[13];
    D[2] = P[2] - L[14];
    ea_norm(D);
}

/* the horizontal part of v: up x (v x up), up = (0, 0, 1), in the instructions' order, then */
static void horiz(const float v[3], float o[3]) {
    float ax = v[1] - v[2] * 0.0f, ay = v[2] * 0.0f - v[0], az = v[0] * 0.0f - v[1] * 0.0f;
    o[0] = az * 0.0f - ay;
    o[1] = ax - az * 0.0f;
    o[2] = ay * 0.0f - ax * 0.0f;
    ea_norm(o);
}

float ea_turn(const float L[16], const float D[3], float cur, float vb) {
    const float F[3] = { L[4], L[5], L[6] }; /* the view's forward, before the matrix is rebuilt */
    /* the rebuilt matrix's row 0: R = D x up, normalised (z^2 + y^2 + x^2, float compare) */
    float rx = D[1] - D[2] * 0.0f, ry = D[2] * 0.0f - D[0], rz = D[0] * 0.0f - D[1] * 0.0f;
    float l = (float)len_zyx(rx, ry, rz);
    if (l != 0.0f) {
        float inv = 1.0f / l;
        rz = rz * inv;
        rx = inv * rx;
        ry = ry * inv;
    }
    float k = (rx * F[0] + ry * F[1]) + rz * F[2] > 0.0f ? -1.5f : 0.5f;
    float A[3], B[3];
    horiz(F, A);
    horiz(D, B);
    float c = (A[1] * B[1] + A[0] * B[0]) + A[2] * B[2];
    if (-1.0f > c)
        c = -1.0f;
    else if (c > 1.0f)
        c = 1.0f;
    double te = acos((double)c) * (double)k * (double)1.91204584f; /* 0x3ff4bdeb */
    float t = (float)te;
    /* (GERA, 60 fps: the per-update halving and 0.05 limit for a step shorter than 2 v-blanks, step60.h) */
    if (!(fabs(te) > (double)1.0e-7f)) return step_is_short(vb) ? cur * step_pow(0.5f, vb) : cur * 0.5f;
    const float lim = step_is_short(vb) ? 0.05f * step_fraction(vb) : 0.05f;
    if (t > cur) {
        float dd = t - cur;
        return lim > dd ? dd + cur : cur + lim;
    }
    float dd = cur - t;
    return lim > dd ? cur - dd : cur - lim;
}
