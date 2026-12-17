/* The bullet tracers: see eagl_tracer.h. Every expression keeps the executable's operand
 * order; the comments give the instruction it follows. */
#pragma GCC optimize("fp-contract=off")
#include "render/eagl_tracer.h"
#include <math.h>

/* the x87 length (x^2 + y^2) + z^2 in double, untouched when it is 0, else times 1 / (float)length (SSE) */
static void norm_1f0b0(float v[3]) {
    double L = sqrt((double)v[0] * v[0] + (double)v[1] * v[1] + (double)v[2] * v[2]);
    if (L == 0.0) return;
    float r = 1.0f / (float)L;
    v[0] = v[0] * r;
    v[1] = r * v[1];
    v[2] = r * v[2];
}

static uint32_t trunc_x86(float x) { /* the x86's truncation */
    if (!(x >= -2147483648.0f && x < 2147483648.0f)) return 0x80000000u;
    return (uint32_t)(int32_t)x;
}

uint32_t eagl_tracer_key(const float b[3], const float c[3]) {
    float x = b[0] - c[0], y = b[1] - c[1], z = b[2] - c[2]; /* ..: +0xa0 - camera +0xa0 */
    float d = x * x;
    d = d + y * y;
    d = d + z * z;
    return trunc_x86(d);
}

int eagl_tracer_submits(float scale, uint32_t def_flags, int player_owned, int same_view, uint8_t flags, float delay) {
    /* unless LaserEffect (+0x70 bit 6), the owner's own bullets are not drawn in its camera */
    if (!(def_flags & 0x40) && player_owned && same_view) return 0;
    if (scale == 0.0f) return 0;                /* (a NaN scale draws) */
    if (flags & 4) return 0;                    /* released to the pool */
    if (delay > 0.0f && !(flags & 1)) return 0; /* DrawDelay still running and no hit yet */
    return 1;
}

int eagl_tracer_quad(const EaglTracerIn *in, float v[4][3]) {
    if (in->scale == 0.0f) return 0;
    float s[3] = { in->p0[0], in->p0[1], in->p0[2] };       /* +0xe0 */
    float e[3] = { in->p1[0], in->p1[1], in->p1[2] };       /* +0x200 */
    float D[3] = { e[0] - s[0], e[1] - s[1], e[2] - s[2] };
    if (in->swap) {
        s[0] = e[0];
        s[1] = e[1];
        s[2] = e[2];
    }
    /* the x87 length (x^2 + z^2) + y^2, compared unrounded with 0.01 */
    double Ld = sqrt(((double)D[0] * D[0] + (double)D[2] * D[2]) + (double)D[1] * D[1]);
    float L = (float)Ld;
    if ((double)0.01f > Ld) return 0; /* (a NaN length draws on) */
    float inv = 1.0f / L;
    float dy = D[1] * inv, dz = D[2] * inv, dx = inv * D[0];
    /* the spawn point's projection on the direction */
    float t = (in->q[0] - s[0]) * dx;
    t = t + (in->q[1] - s[1]) * dy;
    t = t + (in->q[2] - s[2]) * dz;
    if (25.0f > t) {                   /* (a NaN t skips) */
        float k = (25.0f - t) * 0.04f;
        s[0] = in->w[0] * k + s[0];
        s[1] = in->w[1] * k + s[1];
        s[2] = in->w[2] * k + s[2];
    }
    /* the drawn part, from off x speed along the direction, one step long; a shorter last step is
     * split by the offset instead */
    float a = in->off * in->speed, b = in->speed;
    if (!(L > a + in->speed)) {
        b = (1.0f - in->off) * L;
        a = in->off * L;
    }
    s[1] = dy * a + s[1];
    float ey = dy * b + s[1];
    s[2] = dz * a + s[2];
    float ez = dz * b + s[2];
    s[0] = dx * a + s[0];
    float ex = dx * b + s[0];
    e[0] = ex;
    e[1] = ey;
    e[2] = ez;
    /* n = forward x d, normalised; when that is too short (|n|^2 <= 0.001) d x up, as it is */
    const float *F = in->fwd;
    float n[3];
    n[0] = F[1] * dz - F[2] * dy;
    n[2] = dy * F[0] - F[1] * dx;
    n[1] = F[2] * dx - dz * F[0];
    float n2 = n[0] * n[0];
    n2 = n2 + n[1] * n[1];
    n2 = n2 + n[2] * n[2];
    if (n2 > 0.001f)
        norm_1f0b0(n);
    else {
        const float *U = in->up;
        n[0] = U[2] * dy - U[1] * dz;
        n[1] = dz * U[0] - U[2] * dx;
        n[2] = U[1] * dx - dy * U[0];
    }
    /* m = n x d, normalised */
    float m[3] = { n[1] * dz - n[2] * dy, n[2] * dx - dz * n[0], dy * n[0] - n[1] * dx };
    norm_1f0b0(m);
    float w = in->scale * 0.03f;
    float N[3] = { n[0] * w, n[1] * w, n[2] * w };
    float w2 = w * 0.25f;
    float M[3] = { m[0] * w2, m[1] * w2, m[2] * w2 };
    for (int k = 0; k < 3; k++) {
        v[0][k] = (N[k] + s[k]) - M[k];
        v[1][k] = (s[k] - N[k]) - M[k];
        v[2][k] = M[k] + (N[k] + e[k]);
        v[3][k] = M[k] + (e[k] - N[k]);
    }
    return 1;
}
