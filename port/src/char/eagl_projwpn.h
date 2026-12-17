/* The projectile weapon helper's maths (the helper: percentReal draw and its spread),
 * shared by eagl_vehicle.c (the vehicle weapons) and eagl_script.c (ProjectileGenerator_MachineGun). Original GERA
 * code. The x87 parts in double: the game runs the x87 with the MS CRT's control word
 * 0x27f (53-bit precision), where a float x float product is exact and every sum / sqrt rounds as a double does. */
#pragma once
#include <stdint.h>
#include <math.h>

/* a weapon .crp's tuning as the projectile weapons read it; ok 0: the weapon has none */
typedef struct {
    float speed;    /* tuning +8 MuzzleSpeed (5.0 without a tuning) */
    uint32_t btype; /* +0xc BulletType */
    int proj;       /* +0x64 ProjectileBullet */
    uint32_t key;   /* the crp's ObjectType (CRC of its base name) */
    int ok;
} EaglWpnTuning;

/* on one draw r of the game's generator: (r & 0x7fffffff) as a double, x 2^-31, x the
 * x87 (hi - lo), + lo; left on the x87 stack (the callers store it as a float, or truncate it with) */
static inline double pw_rand_range(uint32_t r, float lo, float hi) {
    return (double)(int32_t)(r & 0x7fffffffu) * 4.656612873077393e-10 * ((double)hi - (double)lo) + (double)lo;
}
/* ((r & 0x7fffffff) x 100) >> 31 (64-bit), an int 0..99 */
static inline int pw_rand_pct(uint32_t r) {
    return (int)(((uint64_t)(r & 0x7fffffffu) * 100u) >> 31);
}
/* (64-bit arguments): lo + (((r & 0x7fffffff) x (hi - lo + 1)) >> 31), an int in [lo, hi] */
static inline int pw_rand_int(uint32_t r, int lo, int hi) {
    int64_t span = (int64_t)hi - (int64_t)lo + 1;
    return (int)((int64_t)lo + (int64_t)(((uint64_t)(r & 0x7fffffffu) * (uint64_t)span) >> 31));
}

/* on the direction d (not normalised by the callers): p = d x (0, 0, 1) written out (with its
 * "* 0.0" terms), q = p x d, each normalised (x87 length (c2^2 + c1^2) + c0^2 stored as a float; 1 / length (SSE)
 * unless the length is 0: a NaN is normalised too, as the original's zero test lets it through); then two draws
 * u, w = with a = accuracy x 0.5, stored as floats; d = d + u p + w q
 * ((p2 u + q2 w) + z, (p1 u + q1 w) + y, (x + p0 u) + q0 w, SSE), normalised the same way. */
static inline void pw_spread(float d[3], float accuracy, uint32_t (*rnd)(void *), void *ctx) {
    float x = d[0], y = d[1], z = d[2];
    float p0 = y - z * 0.0f, p1 = z * 0.0f - x, p2 = x * 0.0f - y * 0.0f;
    float l = (float)sqrt(((double)p2 * p2 + (double)p1 * p1) + (double)p0 * p0);
    if (!(l == 0.0f)) {
        float i = 1.0f / l;
        p0 = i * p0;
        p1 = i * p1;
        p2 = i * p2;
    }
    float q0 = p1 * z - p2 * y, q1 = x * p2 - p0 * z, q2 = p0 * y - x * p1;
    l = (float)sqrt(((double)q2 * q2 + (double)q1 * q1) + (double)q0 * q0);
    if (!(l == 0.0f)) {
        float i = 1.0f / l;
        q0 = i * q0;
        q1 = i * q1;
        q2 = i * q2;
    }
    float a = accuracy * 0.5f, na = 0.0f - a;
    float u = (float)pw_rand_range(rnd ? rnd(ctx) : 0, na, a);
    float w = (float)pw_rand_range(rnd ? rnd(ctx) : 0, na, a);
    float nz = (p2 * u + q2 * w) + z, ny = (p1 * u + q1 * w) + y, nx = (x + p0 * u) + q0 * w;
    d[0] = nx;
    d[1] = ny;
    d[2] = nz;
    l = (float)sqrt(((double)nz * nz + (double)ny * ny) + (double)nx * nx);
    if (!(l == 0.0f)) {
        float i = 1.0f / l;
        d[0] = nx * i;
        d[1] = ny * i;
        d[2] = nz * i;
    }
}
