/* The camera's shake: see eagl_cshake.h. Original GERA code. */
#include "char/eagl_cshake.h"
#include "core/eagl_reset.h"
#include <math.h>
#include <string.h>

static struct {
    float dur;             /* +0: the duration left (v-blanks); -1 endless */
    float amp, freq, rate; /* +0x50 the amplitude, +0x54 the frequency, +0x58 its fall per v-blank */
    float ph[3], prate[3]; /* +0x5c..+0x64 the phases (x, y, z), +0x68 / +0x70 / +0x6c their rates */
    float axis[3];         /* +0x80: the directed shake's axis (camera space) */
    uint8_t dir, atten;    /* +0x94 directed, +0x95 the distance falloff */
    float src[3], att[3];  /* +0xa0 the source, +0xb0 the falloff's terms */
} g_cs;
static uint32_t (*g_rnd)(void *);
static void *g_rnd_ctx;
static float g_base[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };

void eagl_cshake_set_rand(uint32_t (*fn)(void *ctx), void *ctx) {
    g_rnd = fn;
    g_rnd_ctx = ctx;
}
void eagl_cshake_set_base(const float M[16]) {
    memcpy(g_base, M, 64);
}
void eagl_cshake_reset(void) {
    memset(&g_cs, 0, sizeof(g_cs));
}
int eagl_cshake_active(void) {
    return 0.0f < g_cs.dur || g_cs.dur == -1.0f;
}

static float rnd_2pi(void) {
    uint32_t r = g_rnd ? g_rnd(g_rnd_ctx) : 0;
    return 6.2831855f * (float)(r & 0x7fffffff) * 4.656612873077393e-10f + 0.0f;
}
/* the rotation about a unit axis, the angle in 2^24ths of a turn (a x 2^24 / 2pi truncated),
 * sin / cos from the x87; then M = M x R (the 3 x 3 part: the translation is put back after) */
static void rot_post(float M[16], const float ax[3], float a) {
    float x = ax[0], y = ax[1], z = ax[2];
    int32_t fx = (int32_t)(a * 2670176.75f);
    long double ang = (long double)fx * 3.7450703871400037e-07L;
    float s = (float)sinl(ang), c = (float)cosl(ang), t = 1.0f - c;
    float m[9], yx = y * x * t, zy = z * y * t, zx = z * x * t;
    m[0] = x * x * t + c;
    m[1] = z * s + yx;
    m[2] = zx - y * s;
    m[3] = yx - z * s;
    m[4] = y * y * t + c;
    m[5] = x * s + zy;
    m[6] = y * s + zx;
    m[7] = zy - x * s;
    m[8] = z * z * t + c;
    float o[9];
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 3; k++)
            o[3 * r + k] = M[4 * r] * m[k] + M[4 * r + 2] * m[6 + k] + M[4 * r + 1] * m[3 + k]; /* order */
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 3; k++) M[4 * r + k] = o[3 * r + k];
}
static void inverse3x3(const float M[16], float I[9]) { /* 3 x 3 part (cofactors) */
    float a = M[0], b = M[1], c = M[2], d = M[4], e = M[5], f = M[6], g = M[8], h = M[9], i = M[10];
    float A = e * i - f * h, B = f * g - d * i, C = d * h - e * g, det = a * A + b * B + c * C;
    float k = det != 0.0f ? 1.0f / det : 0.0f;
    I[0] = A * k;
    I[1] = (c * h - b * i) * k;
    I[2] = (b * f - c * e) * k;
    I[3] = B * k;
    I[4] = (a * i - c * g) * k;
    I[5] = (c * d - a * f) * k;
    I[6] = C * k;
    I[7] = (b * g - a * h) * k;
    I[8] = (a * e - b * d) * k;
}

void eagl_cshake_start(const EaglShakeParams *p, const float *d) {
    g_cs.dur = p->dur;
    g_cs.amp = p->amp;
    g_cs.freq = p->freq;
    g_cs.rate = 0.0f < g_cs.dur ? g_cs.amp / g_cs.dur : 0.0f;
    if (!d) {
        g_cs.dir = 0;
        float f;
        /* +0x5c, +0x68 */
        f = rnd_2pi() + g_cs.freq * 6.2831855f;
        g_cs.ph[0] = f;
        g_cs.prate[0] = f / g_cs.dur;
        /* +0x60, +0x70 */
        f = rnd_2pi() + g_cs.freq * 6.2831855f;
        g_cs.ph[1] = f;
        g_cs.prate[1] = f / g_cs.dur;
        /* +0x64, +0x6c */
        f = rnd_2pi() + g_cs.freq * 6.2831855f;
        g_cs.ph[2] = f;
        g_cs.prate[2] = f / g_cs.dur;
    } else {
        /* the direction into the camera's frame (d x M: the base matrix's columns), an axis between z x v and
         * (-sign(v.z), 0, 0) by |v.z|^6, normalised, back through the inverse */
        g_cs.dir = 1;
        const float *M = g_base;
        float vx = d[0] * M[0] + M[4] * d[1] + M[8] * d[2];
        float vy = d[0] * M[1] + M[5] * d[1] + M[9] * d[2];
        float vz = d[0] * M[2] + M[6] * d[1] + M[10] * d[2];
        float sg = vz <= 0.0f ? -1.0f : 1.0f;
        float f = fabsf(vz);
        f = f * f * f * f * f * f;
        float g = 1.0f - f;
        float a2 = (vy * 0.0f - vx * 0.0f) * g, a1 = (vx - vz * 0.0f) * g, a0 = f * sg * -1.0f + (vz * 0.0f - vy) * g;
        float l = sqrtf(a0 * a0 + a1 * a1 + a2 * a2);
        if (l != 0.0f) {
            l = 1.0f / l;
            a0 *= l;
            a1 *= l;
            a2 *= l;
        }
        float I[9];
        inverse3x3(M, I);
        g_cs.axis[0] = I[6] * a2 + I[3] * a1 + I[0] * a0;
        g_cs.axis[1] = I[7] * a2 + I[4] * a1 + I[1] * a0;
        g_cs.axis[2] = I[8] * a2 + I[5] * a1 + I[2] * a0;
        float ph = g_cs.freq * 6.2831855f;
        g_cs.ph[1] = ph;
        g_cs.prate[1] = ph / g_cs.dur;
    }
    g_cs.atten = !(p->att[0] == 0.0f && p->att[1] == 0.0f && p->att[2] == 1.0f);
    memcpy(g_cs.src, p->src, 12);
    memcpy(g_cs.att, p->att, 12);
}

void eagl_cshake_type(int type, const float *d) { /* (the shake's +0x2f0) */
    EaglShakeParams p = { 0, 0, 0, { 0, 0, 0 }, { 0, 0, 1 } };
    switch (type) {
        case 0:
            p.amp = 0.6f;
            p.dur = 10.0f;
            p.freq = 4.0f;
            break;
        case 1:
            p.amp = 1.25f;
            p.dur = 30.0f;
            p.freq = 3.0f;
            break;
        case 2:
            p.amp = 2.0f;
            p.dur = 55.0f;
            p.freq = 8.0f;
            break;
        case 3:
            p.amp = 3.0f;
            p.dur = 55.0f;
            p.freq = 8.0f;
            break;
        case 4:
        case 5:
            p.amp = 1.0f;
            p.dur = 30.0f;
            p.freq = 2.0f;
            break;
        default: return;
    }
    eagl_cshake_start(&p, d);
}

static void step(float dt, float M[16]) {
    if (0.0f <= g_cs.dur) {
        g_cs.dur -= dt;
        if (g_cs.dur <= 0.0f) g_cs.dur = 0.0f;
    }
    g_cs.amp -= g_cs.rate * dt;
    float a = g_cs.amp;
    if (g_cs.atten) {
        float dx = M[12] - g_cs.src[0], dy = M[13] - g_cs.src[1], dz = M[14] - g_cs.src[2];
        float d2 = dz * dz + dy * dy + dx * dx;
        a = (1.0f / (d2 * g_cs.att[0] + sqrtf(d2) * g_cs.att[1] + g_cs.att[2])) * a;
    }
    float t[3] = { M[12], M[13], M[14] };
    if (g_cs.dir) {
        g_cs.ph[1] -= g_cs.prate[1] * dt;
        float s = sinf(g_cs.ph[1]);
        rot_post(M, g_cs.axis, (s + 1.0f) * a * 0.025f);
    } else {
        g_cs.ph[0] -= g_cs.prate[0] * dt;
        float sx = sinf(g_cs.ph[0]);
        g_cs.ph[2] -= g_cs.prate[2] * dt;
        float sz = sinf(g_cs.ph[2]);
        g_cs.ph[1] -= g_cs.prate[1] * dt;
        float sy = sinf(g_cs.ph[1]);
        /* about the right axis */
        float r0[3] = { M[0], M[1], M[2] };
        rot_post(M, r0, sz * a * 0.05f);
        /* the up axis */
        float r2[3] = { M[8], M[9], M[10] };
        rot_post(M, r2, sx * a * 0.05f);
        /* the forward axis */
        float r1[3] = { M[4], M[5], M[6] };
        rot_post(M, r1, sy * a * 0.05f);
    }
    M[12] = t[0];
    M[13] = t[1];
    M[14] = t[2];
}
void eagl_cshake_apply(float dt, float M[16]) {
    if (eagl_cshake_active()) step(dt, M);
}

/* the level's teardown: the camera shake (the level's camera, state) and its generator hook; every static of
 * the level's as at the process start (eagl_reset.h) */
#define EAGL_CSHAKE_LEVEL_FREE_INIT(X) X(g_rnd) X(g_rnd_ctx) X(g_base) X(g_cs)
#define EAGL_CSHAKE_LEVEL_FREE_ZERO(X)
LEVEL_STATE(EAGL_CSHAKE_LEVEL_FREE_INIT, EAGL_CSHAKE_LEVEL_FREE_ZERO)
void eagl_cshake_level_free(void) {
    level_state_reset();
}
