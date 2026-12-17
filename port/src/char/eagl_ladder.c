/* Ladders and zip lines: see eagl_ladder.h. Original GERA code. */
#pragma GCC optimize("fp-contract=off")
#include "char/eagl_ladder.h"
#include "core/eagl_reset.h"
#include "core/step60.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* the x87's parts: the game's control word 0x27f (53-bit; the CRT's
 * acos / asin set it); the emulator checks run with it too */
typedef double xf;
#define C_DEG2RAD 0.01745329238474369f
#define C_HALFPI  1.5707963705062866f
static EaglLadderHost g_h;
void eagl_ladder_set_host(const EaglLadderHost *h) {
    if (h)
        g_h = *h;
    else
        memset(&g_h, 0, sizeof(g_h));
}
#define LOGL(...)                                                                                                      \
    do {                                                                                                               \
        if (g_h.log) g_h.log(__VA_ARGS__);                                                                             \
    } while (0)
#ifdef GERA_LADDER_TRACE
#include <stdarg.h>
#include <stdio.h>
/* (GERA_LADDER_TRACE builds) a line appended to ladder.log, the file opened and closed each time (rare events only) */
static void ltrace(const char *fmt, ...) {
    FILE *f = fopen("ux0:data/GERA/ladder.log", "a");
    if (!f) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}
#define LTRACE(...) ltrace(__VA_ARGS__)
#else
#define LTRACE(...) ((void)0)
#endif
static uint32_t pflags(void) {
    return g_h.flags ? g_h.flags(g_h.ctx) : 0;
}

/* ======================================================================== the spline paths */
/* a path entry {segments, segment count, id} (2 x the .bpd's count, forwards then backwards) and its
 * segments: 0x50 bytes each, as 20 floats: [0] the next one (unused here), [1] 1/length (0.25 / sqrt(the estimate)),
 * [4..7] A, [8..11] B, [12..15] C, [16..19] D (w = 1, first loop); p(u) = ((A u + B) u + C) u + D */
typedef struct {
    float *seg;
    uint32_t nseg;
    int32_t id;
} SPath;
static SPath *g_sp;
static uint32_t g_nsp;

/* (the scratch buffers of the container: P +8, gamma +0xc, delta +0x10, D +0x14) */
void eagl_spline_build(const float *pts, uint32_t n, int reverse, float *segs) {
    if (n < 2) { /* (no campaign path has fewer than two points) */
        if (n == 1) {
            memset(segs, 0, 80);
            segs[1] = 0.25f;
            memcpy(&segs[16], pts, 12);
            segs[7] = segs[11] = segs[15] = segs[19] = 1.0f;
        }
        return;
    }
    float (*P)[4] = calloc(n, 16), *g = calloc(n, 4), (*dl)[4] = calloc(n, 16), (*D)[4] = calloc(n, 16);
    if (!P || !g || !dl || !D) {
        free(P);
        free(g);
        free(dl);
        free(D);
        return;
    }
    for (uint32_t i = 0; i < n; i++) {
        const float *q = reverse ? &pts[3 * (n - 1 - i)] : &pts[3 * i];
        P[i][0] = q[0];
        P[i][1] = q[1];
        P[i][2] = q[2];
    }
    for (uint32_t i = 0; i < n; i++) { /* the records' w = 1 */
        float *s = &segs[20 * i];
        memset(s, 0, 80);
        s[7] = s[11] = s[15] = s[19] = 1.0f;
    }
    /* the tridiagonal sweep: gamma[0] = 0.5, gamma[i] = 1 / (4 - gamma[i - 1]), the last 1 / (2 - gamma[n - 2]) */
    g[0] = 0.5f;
    for (uint32_t i = 1; i < n - 1; i++) g[i] = 1.0f / (4.0f - g[i - 1]);
    g[n - 1] = 1.0f / (2.0f - g[n - 2]);
    /* delta[0] = (P1 - P0) x (gamma[0] x 3); delta[i] = ((P[i+1] - P[i-1]) x 3 - delta[i-1]) x gamma[i];
     * the last ((P[n-1] - P[n-2]) x 3 - delta[n-2]) x gamma[n-1] */
    {
        float k = g[0] * 3.0f;
        dl[0][0] = P[1][0] - P[0][0];
        dl[0][1] = P[1][1] - P[0][1];
        dl[0][2] = P[1][2] - P[0][2];
        dl[0][0] = k * dl[0][0];
        dl[0][1] = dl[0][1] * k;
        dl[0][2] = dl[0][2] * k;
    }
    for (uint32_t i = 1; i < n - 1; i++)
        for (int c = 0; c < 3; c++) {
            float v = P[i + 1][c] - P[i - 1][c];
            v = v * 3.0f;
            v = v - dl[i - 1][c];
            dl[i][c] = g[i] * v;
        }
    for (int c = 0; c < 3; c++) {
        float v = P[n - 1][c] - P[n - 2][c];
        v = v * 3.0f;
        v = v - dl[n - 2][c];
        dl[n - 1][c] = v * g[n - 1];
    }
    /* the tangents, backwards: D[n-1] = delta[n-1]; D[i] = delta[i] + D[i+1] x (0 - gamma[i]) */
    memcpy(D[n - 1], dl[n - 1], 12);
    for (int32_t i = (int32_t)n - 2; i >= 0; i--) {
        float k = 0.0f - g[i];
        for (int c = 0; c < 3; c++) {
            float v = D[i + 1][c] * k;
            D[i][c] = dl[i][c] + v;
        }
    }
    /* each segment: the Hermite cubic from P0 / P1 / D0 / D1; an estimate of its squared length below 1 makes it a
     * straight line (A = B = 0, C = P1 - P0) */
    for (uint32_t i = 0; i + 1 < n; i++) {
        const float *p0 = P[i], *p1 = P[i + 1], *d0 = D[i], *d1 = D[i + 1];
        float dx = p1[0] - p0[0], dy = p1[1] - p0[1], dz = p1[2] - p0[2];
        float cy = dy * 3.0f - (d0[1] * 2.0f + d1[1]);
        float cz = dz * 3.0f - (d0[2] * 2.0f + d1[2]);
        float cx = dx * 3.0f - (d1[0] + d0[0] * 2.0f);
        float ay = (d0[1] + (p0[1] - p1[1]) * 2.0f) + d1[1];
        float az = (d0[2] + (p0[2] - p1[2]) * 2.0f) + d1[2];
        float ax = d1[0] + (d0[0] + (p0[0] - p1[0]) * 2.0f);
        float s1 = (ax * d0[0] + ay * d0[1]) + az * d0[2];
        float s2 = (cx * d0[0] + cy * d0[1]) + cz * d0[2];
        float sum = (s1 + s2) * 2.0f;
        sum = sum + ((ax * ax + ay * ay) + az * az) * 1.7999999523162842f;
        sum = sum + ((ax * cx + ay * cy) + az * cz) * 3.0f;
        sum = sum + ((cx * cx + cy * cy) + cz * cz) * 1.3333332538604736f;
        sum = sum + ((d0[0] * d0[0] + d0[1] * d0[1]) + d0[2] * d0[2]);
        float *s = &segs[20 * i];
        if (sum < 1.0f) {
            s[1] = 0.25f;
            s[4] = s[5] = s[6] = 0.0f;
            s[8] = s[9] = s[10] = 0.0f;
            s[12] = dx;
            s[13] = dy;
            s[14] = dz;
        } else {
            s[1] = (float)(0.25 / sqrt((xf)sum));
            s[4] = ax;
            s[5] = ay;
            s[6] = az;
            s[8] = cx;
            s[9] = cy;
            s[10] = cz;
            s[12] = d0[0];
            s[13] = d0[1];
            s[14] = d0[2];
        }
        s[16] = p0[0];
        s[17] = p0[1];
        s[18] = p0[2];
    }
    { /* the last record: a point with its tangent */
        float *s = &segs[20 * (n - 1)];
        s[1] = 0.25f;
        s[4] = s[5] = s[6] = 0.0f;
        s[8] = s[9] = s[10] = 0.0f;
        s[12] = D[n - 1][0];
        s[13] = D[n - 1][1];
        s[14] = D[n - 1][2];
        s[16] = P[n - 1][0];
        s[17] = P[n - 1][1];
        s[18] = P[n - 1][2];
    }
    free(P);
    free(g);
    free(dl);
    free(D);
}
/* ((A u + B) u + C) u + D, each operation rounded */
void eagl_spline_seg_eval(const float *s, float u, float o[3]) {
    float x = s[4] * u, y = s[5] * u, z = s[6] * u;
    x = s[8] + x;
    y = s[9] + y;
    z = s[10] + z;
    x = x * u;
    y = y * u;
    z = z * u;
    x = s[12] + x;
    y = s[13] + y;
    z = s[14] + z;
    x = x * u;
    y = y * u;
    z = z * u;
    o[0] = x + s[16];
    o[1] = s[17] + y;
    o[2] = s[18] + z;
}
void eagl_spline_free(void) {
    for (uint32_t i = 0; i < g_nsp; i++) free(g_sp[i].seg);
    free(g_sp);
    g_sp = NULL;
    g_nsp = 0;
}
int eagl_spline_load(const uint8_t *b, uint32_t size) {
    eagl_spline_free();
    if (!b || size < 0x18) return 0;
    uint32_t off, cnt;
    memcpy(&off, b + 0x10, 4);
    memcpy(&cnt, b + 0x14, 4);
    if (!cnt || off > size || cnt > (size - off) / 12) return 0;
    g_sp = calloc(2 * cnt, sizeof(SPath));
    if (!g_sp) return 0;
    g_nsp = 2 * cnt;
    for (uint32_t i = 0; i < cnt; i++) { /* {id, points, offset} */
        int32_t id;
        uint32_t np, po;
        memcpy(&id, b + off + 12 * i, 4);
        memcpy(&np, b + off + 12 * i + 4, 4);
        memcpy(&po, b + off + 12 * i + 8, 4);
        if (po > size || np > (size - po) / 12) np = 0;
        float *pts = np ? malloc(12 * np) : NULL;
        if (pts) memcpy(pts, b + po, 12 * np);
        for (int r = 0; r < 2; r++) {
            SPath *sp = &g_sp[r ? cnt + i : i];
            sp->id = r ? id + 0x1000000 : id;
            sp->nseg = np ? np - 1 : 0; /* +4 = points - 1 */
            sp->seg = np && pts ? calloc(np, 80) : NULL;
            if (sp->seg) eagl_spline_build(pts, np, r, sp->seg);
        }
        free(pts);
    }
#ifdef GERA_LADDER_TRACE
    {
        char ids[256];
        int o = 0;
        ids[0] = 0;
        for (uint32_t i = 0; i < g_nsp && o < 230; i++)
            o += snprintf(ids + o, sizeof ids - (size_t)o, " %d%s", (int)g_sp[i].id, g_sp[i].seg ? "" : "(no segs)");
        LTRACE("spline load: %u paths, %u entries:%s (table at %p)", cnt, g_nsp, ids, (void *)g_sp);
    }
#endif
    return (int)cnt;
}
int eagl_spline_eval(int32_t id, float t, float out[3]) {
    uint32_t i = 0;
    while (i < g_nsp && g_sp[i].id != id) i++; /* the first entry with the id */
    if (i >= g_nsp || !g_sp[i].seg) {
        static int warned;
        if (!warned++) LOGL("ladder: no spline path %d (would read past the table)", (int)id);
#ifdef GERA_LADDER_TRACE
        {
            static int nt;
            if (nt < 40) {
                nt++;
                LTRACE("spline eval FAILED: id %d, t %.3f, %u entries (table %p)", (int)id, t, g_nsp, (void *)g_sp);
            }
        }
#endif
        return 0;
    }
    xf x = (xf)g_sp[i].nseg * (xf)t; /* (the count unsigned, on the x87) */
    int32_t k = (int32_t)x;          /* truncation */
    float u = (float)(x - (xf)k);
    if (k < 0) k = 0; /* (GERA guards: t is kept in (0, 1) by its callers) */
    if ((uint32_t)k > g_sp[i].nseg) k = (int32_t)g_sp[i].nseg;
    eagl_spline_seg_eval(&g_sp[i].seg[20 * k], u, out);
    return 1;
}

/* ======================================================================== the turn and the move (+0x1170) */
/* the CRT's acos / asin: atan2 of sqrt((1 + x)(1 - x)) and x on the x87 */
static xf crt_acos(xf x) { /* |x| > 1: the domain error's NaN (_except1) */
    if (x > 1.0 || x < -1.0) return NAN;
    return atan2(sqrt((1.0 + x) * (1.0 - x)), x);
}
static xf crt_asin(xf x) {
    if (x > 1.0 || x < -1.0) return NAN;
    return atan2(x, sqrt((1.0 + x) * (1.0 - x)));
}
/* the x86's truncation: NaN and out-of-range values give 0x80000000 (ARM's conversion would saturate / give 0) */
static int32_t trunc_x86(float x) {
    return x > -2147483648.0f && x < 2147483648.0f ? (int32_t)x : INT32_MIN;
}
/* the x87 length ((x^2 + y^2) + z^2), compared unrounded with 0; x (1 / its float store) */
static void norm3(float v[3]) {
    xf l = sqrt(((xf)v[0] * v[0] + (xf)v[1] * v[1]) + (xf)v[2] * v[2]);
    if (l == 0.0) return;
    float inv = 1.0f / (float)l;
    v[0] = v[0] * inv;
    v[1] = inv * v[1];
    v[2] = inv * v[2];
}
/* lengths: ((z^2 + y^2) + x^2) on the x87, stored, the float compared with 0 */
static float len_zyx(float x, float y, float z) {
    return (float)sqrt(((xf)z * z + (xf)y * y) + (xf)x * x);
}

void eagl_lerp_turn_start(EaglLerp *e, const float M[16], float frames, const float dir[3]) {
    e->dur = frames;
    e->t = 0.0f;
    memcpy(e->tgt, dir, 12);
    if (0.0f >= e->dur) {
        e->turning = 0;
        return;
    } /* a NaN length goes on */
    float f[3] = { M[4], M[5], M[6] };
    norm3(e->tgt);
    float l = (float)sqrt(((xf)f[2] * f[2] + (xf)f[1] * f[1]) + (xf)f[0] * f[0]); /* (z^2 + y^2) + x^2, stored */
    if (l != 0.0f) {
        float k = 1.0f / l;
        f[0] = k * f[0];
        f[1] = f[1] * k;
        f[2] = f[2] * k;
    }
    const float *t = e->tgt;
    e->axis[0] = t[2] * f[1] - t[1] * f[2]; /* f x t */
    e->axis[1] = t[0] * f[2] - t[2] * f[0];
    e->axis[2] = t[1] * f[0] - t[0] * f[1];
    norm3(e->axis);
    xf a = crt_acos(((xf)f[1] * t[1] + (xf)f[0] * t[0]) + (xf)f[2] * t[2]);
    e->total = (float)a;
    e->turning = 1;
    e->rate = (float)(a / (xf)e->dur);
}
/* the rotation about a unit axis, the angle quantised to 2^24 steps a turn (a x 2670176.75 truncated),
 * sin / cos from the x87 (the step x 3.7450703e-7) */
static void rot_axis(float R[16], const float a[3], float ang) {
    static const union {
        uint32_t u;
        float f;
    } K = { 0x34c90fdbu };                    /* 2 pi / 2^24 */
    int32_t q = trunc_x86(ang * 2670176.75f);
    xf qa = (xf)q * (xf)K.f;
    float s = (float)sin(qa), c = (float)cos(qa), k = 1.0f - c;
    float x = a[0], y = a[1], z = a[2];
    memset(R, 0, 64);
    R[0] = x * x * k + c;
    R[1] = z * s + y * x * k;
    R[2] = z * x * k - y * s;
    R[4] = y * x * k - z * s;
    R[5] = y * y * k + c;
    R[6] = x * s + z * y * k;
    R[8] = y * s + z * x * k;
    R[9] = z * y * k - x * s;
    R[10] = z * z * k + c;
    R[15] = 1.0f;
}
void eagl_lerp_turn_step(EaglLerp *e, float M[16], float dt) {
    if (!e->turning) return;
    if (e->dur <= e->t + dt) {
        dt = e->dur - e->t;
        e->turning = 0;
    }
    e->t = e->t + dt;
    xf rem = crt_acos(((xf)M[5] * e->tgt[1] + (xf)M[4] * e->tgt[0]) + (xf)M[6] * e->tgt[2]);
    float r = !((xf)e->rate >= rem) ? e->rate : (float)rem / dt; /* below or a NaN -> the rate */
    float R[16];
    rot_axis(R, e->axis, r * dt);
    /* the forward through R; right = f x (0, 0, 1), up = right x f; rows (right, f, up), the copy */
    float fy = M[5], fz = M[6], fx = M[4];
    float nx = (fz * R[8] + fy * R[4]) + fx * R[0];
    float nz = (fz * R[10] + fy * R[6]) + R[2] * fx;
    float ny = (fz * R[9] + fy * R[5]) + fx * R[1];
    float rx = ny - nz * 0.0f, ry = nz * 0.0f - nx, rz = nx * 0.0f - ny * 0.0f;
    float ux = ry * nz - rz * ny, uy = rz * nx - rx * nz, uz = rx * ny - ry * nx;
    float O[16] = { rx, ry, rz, 0, nx, ny, nz, 0, ux, uy, uz, 0, 0, 0, 0, 1 };
    /* Gram-Schmidt on rows 0..2 */
    {
        float x0 = O[0], y0 = O[1], z0 = O[2], l = len_zyx(x0, y0, z0);
        if (l != 0.0f) {
            float k = 1.0f / l;
            z0 = z0 * k;
            x0 = k * x0;
            y0 = y0 * k;
        }
        float d = (O[4] * x0 + y0 * O[5]) + z0 * O[6];
        float x1 = O[4] - x0 * d, y1 = O[5] - y0 * d, z1 = O[6] - z0 * d;
        l = len_zyx(x1, y1, z1);
        if (l != 0.0f) {
            float k = 1.0f / l;
            x1 = k * x1;
            y1 = y1 * k;
            z1 = z1 * k;
        }
        float d0 = (O[8] * x0 + y0 * O[9]) + z0 * O[10];
        float z2 = O[10] - z0 * d0, x2 = O[8] - x0 * d0, y2 = O[9] - y0 * d0;
        float d1 = (x1 * O[8] + y1 * O[9]) + z1 * O[10];
        y2 = y2 - y1 * d1;
        z2 = z2 - z1 * d1;
        x2 = x2 - x1 * d1;
        l = len_zyx(x2, y2, z2);
        if (l != 0.0f) {
            float k = 1.0f / l;
            x2 = k * x2;
            y2 = y2 * k;
            z2 = z2 * k;
        }
        O[0] = x0;
        O[1] = y0;
        O[2] = z0;
        O[4] = x1;
        O[5] = y1;
        O[6] = z1;
        O[8] = x2;
        O[9] = y2;
        O[10] = z2;
    }
    memcpy(M, O, 64);
}
void eagl_euler(const float M[16], float *a, float *b, float *c) {
    if (!(1.0f > M[2])) {
        *a = C_HALFPI;
        *b = (float)atan2((xf)M[4], (xf)M[5]);
        *c = 0.0f;
        return;
    }
    if (!(M[2] > -1.0f)) {
        *a = -C_HALFPI;
        *b = (float)-atan2((xf)M[4], (xf)M[5]);
        *c = 0.0f;
        return;
    }
    *a = (float)crt_asin(-(xf)M[6]);
    *b = (float)atan2(-(xf)M[2], (xf)M[10]);
    *c = (float)atan2((xf)M[1], (xf)M[0]);
}
void eagl_lerp_turn(EaglLerp *e, float M[16], float dt, float *dpitch, float *dyaw) {
    if (!e->turning) return;
    float a0, b0, c0, a1, b1, c1;
    eagl_euler(M, &a0, &b0, &c0);
    eagl_lerp_turn_step(e, M, dt);
    eagl_euler(M, &a1, &b1, &c1);
    *dpitch = a0 - a1;
    *dyaw = c1 - c0;
}
void eagl_lerp_move_start(EaglLerp *e, const float from[3], float frames, const float to[3]) {
    memcpy(e->from, from, 12);
    memcpy(e->to, to, 12);
    if (0.0f < frames) {
        e->dur2 = frames;
        e->t2 = 0.0f;
        e->moving = 1;
        return;
    }
    e->moving = 0;
}
/* the fraction is the turn's time over the move's length */
void eagl_lerp_move(EaglLerp *e, float o[3], float dt) {
    if (e->dur2 <= dt + e->t2) {
        dt = e->dur2 - e->t2;
        e->moving = 0;
    }
    e->t2 = dt + e->t2;
    float f = e->t / e->dur2, g = 1.0f - f;
    o[0] = e->to[0] * f + g * e->from[0];
    o[1] = e->to[1] * f + e->from[1] * g;
    o[2] = e->to[2] * f + e->from[2] * g;
}

/* ======================================================================== the player */
/* GERA's player keeps yaw / pitch in degrees (yaw 0 = +Y, positive towards -X) and its feet; the engine's matrices
 * from them: the body +0x80 / +0x40 rows right (cos y, sin y, 0), forward (-sin y, cos y, 0), up; the pitch +0x160 an
 * X rotation, rows (1, 0, 0), (0, c, s), (0, -s, c); the view = pitch x body */
static void view_matrix(const Player *p, float M[16]) {
    float y = p->yaw * C_DEG2RAD, x = p->pitch * C_DEG2RAD;
    float cy = cosf(y), sy = sinf(y), cp = cosf(x), sp = sinf(x);
    float R[16] = { cy, sy, 0, 0, -sy * cp, cy * cp, sp, 0, sy * sp, -cy * sp, cp, 0, 0, 0, 0, 1 };
    memcpy(M, R, 64);
}
static void set_pos(Player *p, const float v[3]) {
    memcpy(p->pos, v, 12);
    hkp_set_position(&p->px, p->pos);
}

void eagl_ladder_reset(EaglLadder *l) {
    memset(l, 0, sizeof(*l));
    l->path = -1;
    l->t = 0.05f;
}

void eagl_ladder_start(EaglLadder *l, Player *p, const PlayerTuning *t, const EaglPrompt *r) {
    /* (+0x11d0, set while the player mans a mounted gun, is not modelled: always 0 in GERA) */
    l->path = r->path;
    uint32_t f = pflags();
    if (f & 0x10000400u) return;
    /* +0x80 x the pitch (into the local) */
    float M[16];
    view_matrix(p, M);
    float frames = t->ladder_lerp_frames; /* tuning +0x128 */
    l->t = r->type == 3 ? 0.01f : 0.05f;
    float p0[3] = { 0, 0, 0 }, dir[3];
    eagl_spline_eval(l->path, l->t, p0);
    if (r->type == 3) { /* the zip line */
        if (g_h.set_flags) g_h.set_flags(g_h.ctx, 0x10000000u, 0);
        float p1[3] = { 0, 0, 0 };
        eagl_spline_eval(l->path, 0.5f, p1);
        dir[0] = p1[0] - p0[0];
        dir[1] = p1[1] - p0[1];
        dir[2] = 0.0f;
        norm3(dir);
        p0[2] = p0[2] - t->zipline_offset; /* tuning +0x134 */
        frames = frames * 2.0f;
        if (!r->rail && g_h.fpv) g_h.fpv(g_h.ctx, 0x60); /* the hands take the line */
        LOGL("ladder: zip line on path %d%s (speed %.2f)", (int)l->path, r->rail ? " (rail slide)" : "", r->speed);
    } else { /* the ladder (type 4; any other record too) */
        if (g_h.set_flags) g_h.set_flags(g_h.ctx, 0x400u, 0);
        memcpy(dir, r->row1, 12);            /* the record's matrix row 1 (+0x4e0) */
        if (g_h.fpv) g_h.fpv(g_h.ctx, 0x15); /* the weapons lowered */
        float q[3] = { 0, 0, 0 };
        eagl_spline_eval(l->path, l->t + 0.5f, q);
        l->reverse = p0[2] > q[2]; /* the path runs downwards */
        LOGL("ladder: on ladder path %d (%s)", (int)l->path, l->reverse ? "downwards" : "upwards");
    }
    if ((pflags() & 1u) && g_h.crouch_action) g_h.crouch_action(g_h.ctx); /* stand up */
    if (g_h.zoom_off) g_h.zoom_off(g_h.ctx);                              /* the zoom off */
#ifdef GERA_LOG_LADDER
    {
        float a[3] = { 0, 0, 0 };
        int ok = eagl_spline_eval(l->path, l->t, a);
        LOGL(
            "ladder diag start: path %d (eval %s, %u table entries) t %.3f target (%.3f %.3f %.3f) from (%.3f %.3f %.3f) yaw %.2f pitch %.2f, dir (%.3f %.3f %.3f), %.1f v-blanks, type %d speed %.3f",
            (int)l->path, ok ? "ok" : "FAILED", (unsigned)g_nsp, l->t, p0[0], p0[1], p0[2], p->pos[0], p->pos[1],
            p->pos[2], p->yaw, p->pitch, dir[0], dir[1], dir[2], frames, r->type, r->speed);
    }
#endif
#ifdef GERA_LADDER_TRACE
    {
        float a[3] = { 0, 0, 0 };
        int ok = eagl_spline_eval(l->path, l->t, a);
        LTRACE(
            "start: %s path %d (prompt path %d, eval %s, %u entries, table %p) t %.3f target (%.3f %.3f %.3f) from (%.3f %.3f %.3f) yaw %.2f, dir (%.3f %.3f %.3f) %.1f v-blanks speed %.3f",
            r->type == 3 ? "zip line" : "ladder", (int)l->path, (int)r->path, ok ? "ok" : "FAILED", g_nsp, (void *)g_sp,
            l->t, p0[0], p0[1], p0[2], p->pos[0], p->pos[1], p->pos[2], p->yaw, dir[0], dir[1], dir[2], frames,
            r->speed);
    }
#endif
    eagl_lerp_turn_start(&l->lerp, M, frames, dir);
    eagl_lerp_move_start(&l->lerp, p->pos, frames, p0); /* from the translation +0xb0 to the path's start */
    l->attached = 0;
    /* node: the translation back to +0x140 (GERA: the start comes after this step's physics, so
     * the feet are already there) and +0x230..+0x238 cleared (not modelled) */
}

/* (GERA, 60 fps, step60.h) the climb's per-update map t -> (t + a) x s, for the fraction h of an update: its fixed
 * point t* = a s / (1 - s) approached by s^h (s = 1: t + a h), so two half steps land where one update does */
static float climb_part(float t, float a, float s, float h) {
    if (s == 1.0f) return t + a * h;
    if (!(0.0f < s)) return (t + a * h) * s; /* (no such SpeedMultiplyer in the campaign) */
    double ts = (double)a * s / (1.0 - (double)s);
    return (float)(ts + ((double)t - ts) * pow((double)s, (double)h));
}
int eagl_ladder_move(EaglLadder *l, Player *p, const PlayerTuning *t, const EaglPrompt *r, float fwd, float vb) {
    (void)t;
    uint32_t f = pflags();
    if (f & 0x400u) {
        if (l->attached) {
            if (l->reverse) fwd = 0.0f - fwd;
            float v = ((fwd * 2.0f) * 0.01f + l->t) * r->speed; /* (t + the step) x SpeedMultiplyer, per step */
            if (step_is_short(vb)) v = climb_part(l->t, (fwd * 2.0f) * 0.01f, r->speed, step_fraction(vb));
            l->t = v;
            if (0.0f < v && v < 1.0f) {
                float q[3];
                if (eagl_spline_eval(l->path, v, q)) set_pos(p, q);
            } else
                eagl_ladder_detach(l, p, r);
        }
        return 1;
    }
    if (f & 0x10000000u) {
        if (l->attached) {
            float v = r->speed * 0.01f + l->t;
            /* (GERA, 60 fps: per update, step60.h) */
            if (step_is_short(vb)) v = r->speed * 0.01f * step_fraction(vb) + l->t;
            l->t = v;
            if (1.0f <= v)
                eagl_ladder_detach(l, p, r);
            else {
                float q[3];
                if (eagl_spline_eval(l->path, v, q)) {
                    q[2] = q[2] - t->zipline_offset;
                    set_pos(p, q);
                }
            }
        }
        return 1;
    }
    return 0;
}

void eagl_ladder_player_state(const EaglLadder *l, Player *p, const EaglPrompt *r) {
    uint32_t f = pflags();
    /* no look on the ladder / zip line until attached. (Its ladder rates, LadderLookSpeed /
     * LadderTurnSpeed, sit behind a test that the player's AI (node, +0x2b0: always there) fails: never.) */
    p->look_off = ((f & 0x400u) && !l->attached) || ((f & 0x10000000u) && !l->attached);
    /* attached on a ladder, or on a zip line that is not a rail slide (the limit x 2.5) */
    p->yaw_clamp = ((f & 0x400u) && l->attached) || ((f & 0x10000000u) && !r->rail && l->attached);
    p->clamp_base[0] = l->base[0];
    p->clamp_base[1] = l->base[1];
    p->clamp_turn = (f & 0x10000000u) ? l->turn_lim * 2.5f : l->turn_lim;
    /* within +-MaxLadderLookAngle while attached */
    p->pitch_clamp = (f & 0x10000400u) && l->attached;
    p->clamp_lo = l->look_lo;
    p->clamp_hi = l->look_hi;
    /* bits 0x10 / 0x10000400: the proxy follows the translation, no integration */
    p->fixed = (f & 0x10000410u) != 0;
}

static void attach(EaglLadder *l, Player *p, const PlayerTuning *t, const EaglPrompt *r) {
    if (l->lerp.turning || l->lerp.moving) return;
    l->look_hi = t->max_ladder_look * C_DEG2RAD; /* tuning +0x124 */
    l->look_lo = 0.0f - t->max_ladder_look * C_DEG2RAD;
    l->turn_lim = t->max_ladder_turn * C_DEG2RAD; /* +0x120 */
    float y = p->yaw * C_DEG2RAD;                 /* node: +0x90, the body's forward */
    l->base[0] = -sinf(y);
    l->base[1] = cosf(y);
    l->base[2] = 0.0f;
    if ((pflags() & 0x10000000u) && g_h.sound) l->snd = g_h.sound(g_h.ctx, r->mount); /* Zipline_Mount_Start */
    l->attached = 1;
    LOGL("ladder: attached at (%.3f %.3f %.3f), yaw %.2f pitch %.2f", p->pos[0], p->pos[1], p->pos[2], p->yaw,
         p->pitch);
}

void eagl_ladder_post(EaglLadder *l, Player *p, const PlayerTuning *t, const EaglPrompt *r, float vb) {
    if (!(pflags() & 0x10000400u) || l->attached) return;
    if (!l->lerp.turning && !l->lerp.moving) {
        attach(l, p, t, r);
        return;
    }
    /* the pitch x +0x80 */
    float M[16];
    view_matrix(p, M);
    float dp = 0.0f, dy = 0.0f;
    eagl_lerp_turn(&l->lerp, M, vb, &dp, &dy);
    float q[3];
    eagl_lerp_move(&l->lerp, q, vb);
    set_pos(p, q);
    p->yaw += dy * (180.0f / (float)M_PI); /* not attached, no limit */
#ifdef THIRDPERSON_EXPERIMENT
    /* (the MP avatar's TurnSpeed) */
    p->turn_a = dy;
    p->turn_set = 1;
#endif
    /* the pitch limits (+-(pi/2 - 0.01); the meat shield's 0.304 is not reachable here) */
    float lim = p->pitch_lim > 0.0f ? p->pitch_lim : 1.5607963800430298f * (180.0f / (float)M_PI);
    float d = dp * (180.0f / (float)M_PI), s = p->pitch + d;
    if (lim < s && 0.0f < d)
        d = lim - p->pitch;
    else if (s < 0.0f - lim && d < 0.0f)
        d = 0.0f - (p->pitch + lim);
    p->pitch += d;
}

void eagl_ladder_detach(EaglLadder *l, Player *p, const EaglPrompt *r) {
    l->attached = 0;
    l->t = 0.05f;
    if (pflags() & 0x400u) {
        if (g_h.set_flags) g_h.set_flags(g_h.ctx, 0, 0x400u);
        float q[3] = { 0, 0, 0 };
        eagl_spline_eval(l->path, l->t, q);
        /* left at the path's start end (still in the trigger's volume): the prompt is held again */
        if (l->reverse ? p->pos[2] > q[2] : q[2] > p->pos[2]) {
            if (g_h.rearm) g_h.rearm(g_h.ctx);
        }
        l->path = -1;
        LOGL("ladder: off the ladder at (%.3f %.3f %.3f)", p->pos[0], p->pos[1], p->pos[2]);
    }
    LTRACE("end: at (%.3f %.3f %.3f) t %.3f path %d flags %#x", p->pos[0], p->pos[1], p->pos[2], l->t, (int)l->path,
           (unsigned)pflags());
    if (pflags() & 0x10000000u) {
        if (g_h.set_flags) g_h.set_flags(g_h.ctx, 0, 0x10000000u);
        if (l->snd) {
            if (g_h.sound_stop) g_h.sound_stop(g_h.ctx, l->snd);
            l->snd = 0;
        }
        if (g_h.sound) g_h.sound(g_h.ctx, r->dismount); /* Zipline_Dismount_End */
        LOGL("ladder: off the zip line at (%.3f %.3f %.3f)", p->pos[0], p->pos[1], p->pos[2]);
    }
    if (g_h.fpv) g_h.fpv(g_h.ctx, 0x14); /* the weapons raised */
}

/* (from the player update, after the physics step; vb: the step's v-blanks). Not on the zip line
 * (+0x240 bit 28), with no health or while the game is paused. m = |(actions 0x93, 0x94) x 1/127|
 * (x87), at most 1, nothing at 1e-5 or below. The timer +0x4a8 (seconds) runs down by vb x 0.01668335 while above 0;
 * at or below 0 it restarts at PlayerMovementFootstepTime (x 0.95 crouched; x 0.9 with the third-person avatar's
 * (+0x108, multiplayer / co-op only) AdrenalineMP bit +0x1d8) - m, and when grounded (bit 2) a movement sound
 * (request; no emitter in single player: 2D):
 *  - attached to a ladder (bit 10 and +0x1080): kind 16 Step_Ladder, material the ladder's StepSound + 1 (+0x514);
 *  - else kind (int)(m x 4.0 + 4.5) (Step_Slow 4 .. Step_Run 8, in single, truncated), material +0x420;
 * crouched (bit 0): volume x 0.5, pitch x 0.8. */
void eagl_ladder_footsteps(EaglLadder *l, const Player *p, const PlayerTuning *t, const EaglPrompt *r, float mx,
                           float my, int alive, float vb) {
    uint32_t f = pflags();
    if ((f & 0x10000000u) || !alive) return;
    float m = (float)sqrt((xf)my * my + (xf)mx * mx); /* the stick: actions 0x94 / 0x93 x (1/127) */
    if (1.0f < m)
        m = 1.0f;
    else if (!(9.999999747378752e-06f < m))
        return;
    if (0.0f < l->step_t) l->step_t = l->step_t - vb * 0.01668335124850273f;
    if (!(l->step_t <= 0.0f)) return;
    float iv = t->footstep_time;              /* PlayerMovementFootstepTime (+0x18) */
    if (f & 1u) iv = iv * 0.949999988079071f; /* crouched */
    l->step_t = iv - m;
    if (!(f & 4u)) return; /* grounded (bit 2) */
    int kind, mat;
    if ((f & 0x400u) && l->attached) {
        kind = 16;
        mat = r->step;
    } /* Step_Ladder, the ladder's StepSound + 1 */
    else {
        kind = (int)(m * 4.0f + 4.5f);
        mat = p->step_mat;
    }
    float vol = 1.0f, pitch = 1.0f;
    if (f & 1u) {
        vol = 0.5f;
        pitch = 0.800000011920929f;
    }
    if (g_h.step_sound) g_h.step_sound(g_h.ctx, kind, mat, vol, pitch);
}

/* the level's teardown: the ladders' and zip lines' splines (eagl_spline_free), the host; every static of the level's
 * as at the process start (eagl_reset.h) */
#define EAGL_LADDER_LEVEL_FREE_INIT(X) X(g_h) X(g_nsp) X(g_sp)
#define EAGL_LADDER_LEVEL_FREE_ZERO(X)
LEVEL_STATE(EAGL_LADDER_LEVEL_FREE_INIT, EAGL_LADDER_LEVEL_FREE_ZERO)
void eagl_ladder_level_free(void) {
    LTRACE("level free: %u entries freed (table %p)", g_nsp, (void *)g_sp);
    eagl_spline_free();
    level_state_reset();
}
