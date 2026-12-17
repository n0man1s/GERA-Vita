/* The characters' joint trackers and the soldiers' providers. Original GERA code; see eagl_track.h.
 *
 * The arithmetic follows the executable's: SSE parts in single precision in the instructions' order, the x87 parts
 * (every normalisation, the half-angle) in double, as the game runs the x87 at 53 bits (control word 0x27f), with the
 * stores to float where the code stores. Checked against the original in an emulator. */
#include <math.h>
#include <string.h>
#include "anim/eagl_track.h"
#include "core/vecmath.h"

static const float QI[4] = { 0.0f, 0.0f, 0.0f, 1.0f };

void eagl_jtrack_ctor(EaglJTrack *t) {
    memset(t, 0, sizeof(*t));
    t->base = t->top = t->end = -1;
    /* (+0x30 = 0.9 and +0x34 the provider: never read by the evaluation) */
}

int eagl_jtrack_init(EaglJTrack *t, const int32_t *parent, int nj, int pri, float rate, float angle, int base, int top,
                     int end) {
    double h = (double)angle * 0.5; /* (double) */
    t->rate = rate;
    t->pri = pri;
    t->maxang = angle;
    t->base = base;
    t->top = top;
    t->end = end;
    t->cos_h = (float)cos(h);
    t->sin_h = (float)sin(h);
    /* the end joint and its ancestors, root first (each one inserted at the front) */
    t->nlist = 0;
    int tmp[EAGL_JT_LIST], n = 0;
    for (int j = end; j > -1 && j < nj && n < EAGL_JT_LIST; j = parent[j]) tmp[n++] = j;
    for (int i = 0; i < n; i++) t->list[i] = tmp[n - 1 - i];
    t->nlist = n;
    /* the chain: top, its parents, .. base; each offset the identity */
    t->nch = 0;
    if (base < 0 || top < 0 || base >= nj || top >= nj) return 0;
    int c[EAGL_JT_CHAIN], m = 0, j = top;
    while (j != base) {
        if (j < 0 || m >= EAGL_JT_CHAIN - 1) return 0; /* (the original would not stop) */
        c[m++] = j;
        j = parent[j];
    }
    c[m++] = base;
    for (int i = 0; i < m; i++) {
        t->ch[i].j = c[i];
        memcpy(t->ch[i].q, QI, 16);
    }
    t->nch = m;
    return t->nlist > 0;
}

void eagl_jtrack_set(EaglJTrack *t, int on) {
    t->on = (uint8_t)(on != 0);
    t->hold = 0;
    if (!on) {
        t->fading = 1;
        t->w = 1.0f;
    }
}

/* the pose joint's rotation pre-multiplied by r (fade-out loop), normalised in the x87 */
static void fade_apply(const float r[4], float *p) {
    float P0 = p[0], P1 = p[1], P2 = p[2], P3 = p[3];
    float q0 = ((r[3] * P0 - r[2] * P1) + P3 * r[0]) + r[1] * P2;
    float q1 = ((r[2] * P0 + P1 * r[3]) - P2 * r[0]) + r[1] * P3;
    float q2 = ((P1 * r[0] - r[1] * P0) + P3 * r[2]) + P2 * r[3];
    float q3 = P3 * r[3] - ((P0 * r[0] + P2 * r[2]) + r[1] * P1);
    float k = (float)(1.0 / sqrt((((double)q3 * q3 + (double)q2 * q2) + (double)q1 * q1) + (double)q0 * q0));
    p[0] = k * q0;
    p[1] = k * q1;
    p[2] = k * q2;
    p[3] = k * q3;
}

void eagl_jtrack_eval(EaglJTrack *t, float dt, EaglJointPose *pose, const float M[16], const float T[3]) {
    if (!t->on) {
        if (!t->fading) return;
        for (int i = 0; i < t->nch; i++) { /* the offsets fade out */
            float r[4];
            quat_nlerp(t->w, QI, t->ch[i].q, r);
            fade_apply(r, pose[t->ch[i].j].q);
            memcpy(t->ch[i].q, r, 16);
        }
        t->w = t->w - dt * 4.0f;
        if (t->w <= 0.0f) {
            t->w = 0.0f;
            t->fading = 0;
            for (int i = 0; i < t->nch; i++) memcpy(t->ch[i].q, QI, 16);
        }
        return;
    }
    if (!t->hold) { /* the offsets decay */
        float k = 1.0f - (t->rate / t->maxang) * dt;
        if (0.0f > k) k = 0.0f;
        for (int i = 0; i < t->nch; i++) {
            float o[4];
            quat_nlerp(k, QI, t->ch[i].q, o);
            double s =
                1.0 / sqrt((((double)o[0] * o[0] + (double)o[3] * o[3]) + (double)o[2] * o[2]) + (double)o[1] * o[1]);
            for (int n = 0; n < 4; n++) t->ch[i].q[n] = (float)(o[n] * s);
        }
    }
    for (int i = 0; i < t->nch; i++) { /* applied: pose = offset x pose */
        const float *e = t->ch[i].q;
        float *p = pose[t->ch[i].j].q;
        float ex = e[0], ey = e[1], ez = e[2], ew = e[3], px = p[0], py = p[1], pz = p[2], pw = p[3];
        float r0 = ((ew * px - ez * py) + ey * pz) + pw * ex;
        float r1 = ((py * ew + ez * px) - pz * ex) + ey * pw;
        float r2 = ((pw * ez - ey * px) + pz * ew) + py * ex;
        float r3 = pw * ew - ((ex * px + pz * ez) + ey * py);
        float k = (float)(1.0 / sqrt((((double)r3 * r3 + (double)r2 * r2) + (double)r1 * r1) + (double)r0 * r0));
        p[0] = r0 * k;
        p[1] = r1 * k;
        p[2] = r2 * k;
        p[3] = r3 * k;
    }
    if (t->hold) return;

    float c = (float)cos((double)dt * (double)t->rate); /* the most one joint turns this step */
    float D0 = 0.0f, D1 = 1.0f, D2 = 0.0f;              /* the aimed joint's axis */
    /* the target in the character's frame: the inverse world matrix (rows transposed, -R p) */
    const float r0x = M[0], r0y = M[1], r0z = M[2], r1x = M[4], r1y = M[5], r1z = M[6];
    const float r2x = M[8], r2y = M[9], r2z = M[10], px = M[12], py = M[13], pz = M[14];
    float tx = ((0.0f - px * r0x) - py * r0y) - pz * r0z;
    float ty = ((0.0f - r1x * px) - r1y * py) - pz * r1z;
    float tz = ((0.0f - r2x * px) - r2y * py) - r2z * pz;
    float Lx = ((T[0] * r0x + T[2] * r0z) + T[1] * r0y) + tx;
    float Ly = ((r1x * T[0] + T[1] * r1y) + T[2] * r1z) + ty;
    float Lz = ((r2x * T[0] + T[2] * r2z) + T[1] * r2y) + tz;
    /* down the hierarchy to the chain's first joint: each joint's inverse local transform */
    for (int n = 0; n < t->nlist; n++) {
        int j = t->list[n];
        const float *q = pose[j].q, *tr = pose[j].p;
        float x2 = q[0] * 2.0f, y2 = q[1] * 2.0f, z2 = q[2] * 2.0f;
        float xx = x2 * q[0], xw = x2 * q[3], yw = y2 * q[3], zw = z2 * q[3], xy = y2 * q[0], yy = y2 * q[1];
        float xz = z2 * q[0], zz = z2 * q[2], yz = z2 * q[1];
        float A = 1.0f - (zz + yy), B = xy - zw, C = xy + zw, Dq = xz + yw, E = xz - yw;
        float F = 1.0f - (zz + xx), G = 1.0f - (yy + xx), H = yz + xw, I = yz - xw;
        float u0 = ((0.0f - tr[0] * A) - tr[1] * C) - tr[2] * E;
        float u1 = ((0.0f - B * tr[0]) - tr[1] * F) - tr[2] * H;
        float u2 = ((0.0f - Dq * tr[0]) - I * tr[1]) - tr[2] * G;
        float nx = ((A * Lx + E * Lz) + C * Ly) + u0;
        float ny = ((B * Lx + H * Lz) + F * Ly) + u1;
        float nz = ((Dq * Lx + G * Lz) + I * Ly) + u2;
        Lx = nx;
        Ly = ny;
        Lz = nz;
        if (j == t->top) break;
    }
    {
        double s = 1.0 / sqrt(((double)Lx * Lx + (double)Lz * Lz) + (double)Ly * Ly);
        Lx = (float)(Lx * s);
        Ly = (float)(Ly * s);
        Lz = (float)(Lz * s);
    }
    /* the axis up from the aimed joint to the chain's first joint (that one excluded): each joint's rotation */
    for (int n = t->nlist - 1; n >= 0; n--) {
        int j = t->list[n];
        if (j == t->top) break;
        const float *q = pose[j].q;
        float x2 = q[0] * 2.0f, z2 = q[2] * 2.0f, y2 = q[1] * 2.0f;
        float xw = q[3] * x2, xx = x2 * q[0], yw = q[3] * y2, zw = q[3] * z2, zz = q[2] * z2, yy = q[1] * y2;
        float xz = z2 * q[0], xy = y2 * q[0], yz = q[1] * z2;
        float A = 1.0f - (zz + yy), B = xy - zw, C = xy + zw, Dq = xz + yw, E = xz - yw;
        float F = 1.0f - (zz + xx), G = 1.0f - (yy + xx), H = yz + xw, I = yz - xw;
        float n0 = (A * D0 + Dq * D2) + B * D1;
        float n1 = (F * D1 + I * D2) + C * D0;
        float n2 = (G * D2 + H * D1) + E * D0;
        D0 = n0;
        D1 = n1;
        D2 = n2;
    }
    {
        double s = 1.0 / sqrt(((double)D2 * D2 + (double)D1 * D1) + (double)D0 * D0);
        D0 = (float)(D0 * s);
        D1 = (float)(D1 * s);
        D2 = (float)(s * D2);
    }
    const float K = 1.0f / (1.0f - t->cos_h);
    float w = 1.0f;
    for (int i = 0; i < t->nch; i++) {
        float dot = (Lz * D2 + Ly * D1) + Lx * D0;
        if (dot >= 0.99999988f) return; /* aimed */
        float d = dot;
        if (c > d) d = c;
        if (d > 1.0f) d = 1.0f;
        /* the rotation taking the axis towards the target, by acos(d) */
        float ax0 = Lz * D1 - Ly * D2, ax1 = Lx * D2 - Lz * D0, ax2 = Ly * D0 - Lx * D1;
        float kf = (float)(1.0 / sqrt(((double)ax2 * ax2 + (double)ax1 * ax1) + (double)ax0 * ax0));
        double ch = sqrt(((double)d + 1.0) * 0.5);
        float sh = 0.0f;
        if (ch != 1.0) sh = (float)sqrt(1.0 - ch * ch);
        float v0 = (kf * ax0) * sh, v1 = (kf * ax1) * sh, v2 = (kf * ax2) * sh;
        float nf = (float)(1.0 / sqrt(((((double)v2 * v2 + (double)v1 * v1) + (double)v0 * v0) + ch * ch)));
        float Q[4] = { nf * v0, nf * v1, nf * v2, (float)((double)nf * ch) };
        float R[4];
        quat_nlerp(w, QI, Q, R); /* by this joint's share */
        {
            float kr = (float)(1.0 / sqrt((((double)R[0] * R[0] + (double)R[3] * R[3]) + (double)R[2] * R[2]) +
                                          (double)R[1] * R[1]));
            R[0] = kr * R[0];
            R[1] = R[1] * kr;
            R[2] = R[2] * kr;
            R[3] = R[3] * kr;
        }
        /* the offset accumulates it */
        float *e = t->ch[i].q;
        float E0 = e[0], E1 = e[1], E2 = e[2], E3 = e[3];
        float N0 = ((R[3] * E0 - E1 * R[2]) + E3 * R[0]) + E2 * R[1];
        float N1 = ((R[2] * E0 + E1 * R[3]) - E2 * R[0]) + E3 * R[1];
        float N2 = ((E1 * R[0] - R[1] * E0) + E2 * R[3]) + E3 * R[2];
        float N3 = E3 * R[3] - ((R[0] * E0 + E2 * R[2]) + E1 * R[1]);
        float kn = (float)(1.0 / sqrt((((double)N0 * N0 + (double)N3 * N3) + (double)N2 * N2) + (double)N1 * N1));
        N0 = kn * N0;
        N1 = N1 * kn;
        N2 = N2 * kn;
        N3 = kn * N3;
        /* the next joint's share: this one's used fraction of the limit, at least half the share */
        {
            float a = ((1.0f - N3) * K) * w, b = w * 0.5f;
            w = a > b ? a : b;
            if (w > 1.0f)
                w = 1.0f;
            else if (0.0f > w)
                w = 0.0f;
        }
        e[0] = N0;
        e[1] = N1;
        e[2] = N2;
        e[3] = N3;
        /* the target into the parent's frame (by the joint's rotation before the change), then the pose turned */
        float *p = pose[t->ch[i].j].q;
        float P0 = p[0], P1 = p[1], P2 = p[2], P3 = p[3];
        {
            float x2 = P0 * 2.0f, y2 = P1 * 2.0f, z2 = P2 * 2.0f;
            float xw = x2 * P3, yw = y2 * P3, zw = z2 * P3, xx = P0 * x2, xy = P0 * y2, yy = y2 * P1;
            float xz = P0 * z2, yz = z2 * P1, zz = z2 * P2;
            float nx = ((1.0f - (zz + yy)) * Lx + (xz + yw) * Lz) + (xy - zw) * Ly;
            float ny = ((1.0f - (zz + xx)) * Ly + (xy + zw) * Lx) + (yz - xw) * Lz;
            float nz = ((1.0f - (yy + xx)) * Lz + (xz - yw) * Lx) + (yz + xw) * Ly;
            Lx = nx;
            Ly = ny;
            Lz = nz;
        }
        float q0 = ((R[3] * P0 - P1 * R[2]) + P3 * R[0]) + P2 * R[1];
        float q1 = ((R[2] * P0 + P1 * R[3]) - P2 * R[0]) + P3 * R[1];
        float q2 = ((P1 * R[0] - R[1] * P0) + P2 * R[3]) + P3 * R[2];
        float q3 = P3 * R[3] - ((P0 * R[0] + P2 * R[2]) + P1 * R[1]);
        float k4 = (float)(1.0 / sqrt((((double)q3 * q3 + (double)q2 * q2) + (double)q1 * q1) + (double)q0 * q0));
        q0 = k4 * q0;
        q1 = k4 * q1;
        q2 = k4 * q2;
        q3 = k4 * q3;
        p[0] = q0;
        p[1] = q1;
        p[2] = q2;
        p[3] = q3;
        /* the axis by the joint's new rotation */
        {
            float z2 = q2 * 2.0f, y2 = q1 * 2.0f, x2 = q0 * 2.0f;
            float xw = q3 * x2, zz = q2 * z2, zw = q3 * z2, yw = q3 * y2, xx = q0 * x2, yy = q1 * y2;
            float xy = q0 * y2, xz = q0 * z2, yz = q1 * z2;
            float n0 = ((1.0f - (zz + yy)) * D0 + (xz + yw) * D2) + (xy - zw) * D1;
            float n1 = ((1.0f - (zz + xx)) * D1 + (yz - xw) * D2) + (xy + zw) * D0;
            float n2 = ((1.0f - (yy + xx)) * D2 + (yz + xw) * D1) + (xz - yw) * D0;
            D0 = n0;
            D1 = n1;
            D2 = n2;
        }
    }
}

/* (single player: <= 1): the base point moved by -0.15 x (right + up), fully within 2 m of the
 * character and as 2 / distance beyond */
void eagl_jtrack_aim_point(const float b[3], const float M[16], float o[3]) {
    float o0 = M[4] * 0.0f - (M[8] + M[0]) * 0.15f;
    float o1 = M[5] * 0.0f - (M[9] + M[1]) * 0.15f;
    float o2 = M[6] * 0.0f - (M[10] + M[2]) * 0.15f;
    float dx = b[0] - M[12], dy = b[1] - M[13], dz = b[2] - M[14];
    double l = sqrt(((double)dx * dx + (double)dy * dy) + (double)dz * dz);
    float m = 2.0f;
    if (!(2.0 > l)) m = (float)l;
    float f = 2.0f / m;
    o[0] = b[0] + o0 * f;
    o[1] = b[1] + o1 * f;
    o[2] = b[2] + o2 * f;
}
void eagl_jtrack_look_point(const float b[3], float o[3]) {
    o[0] = b[0];
    o[1] = b[1];
    o[2] = b[2] + 0.3f;
}

double eagl_jtrack_target_angle(const float T[3], const float P[3], const float X[3], const float Y[3]) {
    float d0 = (float)((double)T[0] - P[0]), d1 = (float)((double)T[1] - P[1]);
    double d2x = (double)T[2] - P[2];
    float d2 = (float)d2x;
    float l = (float)sqrt((d2x * d2 + (double)d1 * d1) + (double)d0 * d0);
    if (l != 0.0f) {
        float k = 1.0f / l;
        d0 = k * d0;
        d1 = d1 * k;
        d2 = d2 * k;
    }
    double x = ((double)X[0] * d0 + (double)X[1] * d1) + (double)X[2] * d2;
    double y = ((double)Y[0] * d0 + (double)Y[1] * d1) + (double)Y[2] * d2;
    return atan2(x, y);
}
