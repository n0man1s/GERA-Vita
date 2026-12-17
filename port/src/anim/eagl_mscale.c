/* MotionScaleOperator's runtime node: the root joint's motion scaled by the
 * operator's parameter, and the two legs' foot planting. Original GERA code written from the Xbox executable's
 * behaviour (see eagl_mscale.h.
 *
 * Arithmetic follows the original instruction for instruction: SSE single precision where the original uses SSE,
 * double where it uses the x87 (the game's control word 0x27f: 53-bit). Build with -ffp-contract=off. */
#include "anim/eagl_mscale.h"
#include <math.h>
#include <string.h>
#include "core/vecmath.h"

#define C_ONE    1.0f
#define C_TWO    2.0f
#define C_ZERO   0.0f
#define C_EPS_DT 0.001f
#define C_HALFPI 1.5707950592041016f
#define C_PI_IK  3.141590118408203f
#define C_CMIN   (-0.9900000095367432f)
#define C_CMAX   0.9900000095367432f
#define C_M2     (-2.0f)
#define C_HALF   0.5f
#define C_M1     (-1.0f)
#define C_DOTMAX 0.9999899864196777f
#define C_DOTMIN (-0.9999899864196777f)

/* the CRT's acos as the original calls it; |x| <= 0.99 here, so no domain path */
static double crt_acos(double x) {
    return atan2(sqrt((1.0 + x) * (1.0 - x)), x);
}

/* a joint's local matrix from its pose: rows right / forward / up / translation */
static void joint_mat(const EaglJointPose *j, float L[16]) {
    float x = j->q[0], y = j->q[1], z = j->q[2], w = j->q[3];
    float z2 = z * C_TWO, y2 = y * C_TWO, xx2 = x * C_TWO * x, xw2 = x * C_TWO * w, zz2 = z2 * z;
    L[0] = C_ONE - (zz2 + y2 * y);
    L[1] = y2 * x + z2 * w;
    L[2] = z2 * x - y2 * w;
    L[3] = 0;
    L[4] = y2 * x - z2 * w;
    L[5] = C_ONE - (zz2 + xx2);
    L[6] = z2 * y + xw2;
    L[7] = 0;
    L[8] = z2 * x + y2 * w;
    L[9] = z2 * y - xw2;
    L[10] = C_ONE - (y2 * y + xx2);
    L[11] = 0;
    L[12] = j->p[0];
    L[13] = j->p[1];
    L[14] = j->p[2];
    L[15] = C_ONE;
}
/* D3DXMatrixMultiply: D = A x B, each row ((a0 B0 + a1 B1) + a2 B2) + a3 B3 */
static void mat_mul(float D[16], const float A[16], const float B[16]) {
    float R[16];
    for (int i = 0; i < 4; i++)
        for (int k = 0; k < 4; k++)
            R[4 * i + k] =
                ((A[4 * i] * B[k] + A[4 * i + 1] * B[4 + k]) + A[4 * i + 2] * B[8 + k]) + A[4 * i + 3] * B[12 + k];
    memcpy(D, R, sizeof(R));
}
/* the chain's matrix (hip first, then its parents up to the root's child): M = L[c0] x L[c1] x ... */
static void chain_mat(const int *chain, int n, const EaglJointPose *pose, float M[16]) {
    static const float I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    memcpy(M, I, sizeof(I));
    for (int i = 0; i < n; i++) {
        float L[16];
        joint_mat(&pose[chain[i]], L);
        mat_mul(M, M, L);
    }
}
/* the ankle (joint h + 2) in the hip's frame: its translation through the knee's (h + 1) rotation, plus
 * the knee's translation */
static void leg_end(int h, const EaglJointPose *pose, float o[3]) {
    const EaglJointPose *k = &pose[h + 1];
    const float *p = pose[h + 2].p;
    float x = k->q[0], y = k->q[1], z = k->q[2], w = k->q[3];
    float z2 = z * C_TWO, xx2 = x * C_TWO * x, y2 = y * C_TWO, xw2 = x * C_TWO * w, zz2 = z2 * z;
    float r22 = C_ONE - (y2 * y + xx2), r11 = C_ONE - (zz2 + xx2);
    o[0] = ((p[2] * (z2 * x + y2 * w) + p[1] * (y2 * x - z2 * w)) + p[0] * (C_ONE - (zz2 + y2 * y))) + k->p[0];
    o[1] = ((p[2] * (z2 * y - xw2) + p[1] * r11) + (y2 * x + z2 * w) * p[0]) + k->p[1];
    o[2] = ((p[2] * r22 + p[1] * (z2 * y + xw2)) + (z2 * x - y2 * w) * p[0]) + k->p[2];
}
/* the inverse of the root joint's transform (rotation transposed, translation -(p . columns)) */
static void root_inv(const EaglJointPose *r, float M[16]) {
    float x = r->q[0], y = r->q[1], z = r->q[2], w = r->q[3];
    float z2 = z * C_TWO, xw2 = x * C_TWO * w, xx2 = x * C_TWO * x, y2 = y * C_TWO, zy2 = z2 * y, yy2 = y2 * y;
    M[0] = C_ONE - (z2 * z + yy2);
    M[1] = y2 * x - z2 * w;
    M[2] = z2 * x + y2 * w;
    M[3] = 0;
    M[4] = y2 * x + z2 * w;
    M[5] = C_ONE - (z2 * z + xx2);
    M[6] = zy2 - xw2;
    M[7] = 0;
    M[8] = z2 * x - y2 * w;
    M[9] = zy2 + xw2;
    M[10] = C_ONE - (yy2 + xx2);
    M[11] = 0;
    float px = r->p[0], py = r->p[1], pz = r->p[2];
    M[12] = ((0.0f - px * M[0]) - py * M[4]) - pz * M[8];
    M[13] = ((0.0f - M[1] * px) - py * M[5]) - pz * M[9];
    M[14] = ((0.0f - M[2] * px) - M[6] * py) - pz * M[10];
    M[15] = C_ONE;
}
/* the quaternion of a rotation by ang about axis (x87; the cosine of the float-rounded half angle) */
static void axis_angle(const float a[3], float ang, float q[4]) {
    double h = (double)ang * (double)C_HALF;
    float hf = (float)h;
    double k = sin(h) / sqrt(((double)a[0] * a[0] + (double)a[1] * a[1]) + (double)a[2] * a[2]);
    q[0] = (float)(k * a[0]);
    q[1] = (float)(k * a[1]);
    q[2] = (float)(k * a[2]);
    q[3] = (float)cos((double)hf);
}
/* the rotation taking direction a onto direction b */
static void rot_between(const float a[3], const float b[3], float q[4]) {
    double ia = 1.0 / sqrt(((double)a[0] * a[0] + (double)a[1] * a[1]) + (double)a[2] * a[2]);
    float iaf = (float)ia;
    float na[3] = { (float)(ia * a[0]), iaf * a[1], iaf * a[2] };
    float ib = (float)(1.0 / sqrt(((double)b[0] * b[0] + (double)b[1] * b[1]) + (double)b[2] * b[2]));
    float nb[3] = { b[0] * ib, b[1] * ib, b[2] * ib };
    float d = (nb[2] * na[2] + nb[0] * na[0]) + nb[1] * na[1];
    if (d > C_DOTMAX) {
        q[0] = q[1] = q[2] = 0.0f;
        q[3] = C_ONE;
        return;
    }
    if (C_DOTMIN > d) { /* a perpendicular, then pi */
        float ax = fabsf(na[0]), ay = fabsf(na[1]), az = fabsf(na[2]), p[3];
        if (ax > ay && ax > az) {
            p[0] = na[2] + na[1];
            p[1] = 0.0f - na[0];
            p[2] = 0.0f - na[0];
        } else if (ay > ax && ay > az) {
            p[1] = na[2] + na[0];
            p[2] = 0.0f - na[1];
            p[0] = 0.0f - na[1];
        } else {
            p[2] = na[1] + na[0];
            p[0] = 0.0f - na[2];
            p[1] = 0.0f - na[2];
        }
        axis_angle(p, 3.14159274f, q); /* 0x40490fdb */
        return;
    }
    float c[3] = { nb[2] * na[1] - nb[1] * na[2], na[2] * nb[0] - nb[2] * na[0], nb[1] * na[0] - nb[0] * na[1] };
    /* (x87): atan2(|na x nb|, na . nb) */
    double cx = (double)nb[2] * na[1] - (double)na[2] * nb[1];
    double cy = (double)na[2] * nb[0] - (double)nb[2] * na[0];
    double cz = (double)na[0] * nb[1] - (double)nb[0] * na[1];
    double s = sqrt((cz * cz + cy * cy) + cx * cx);
    double dd = ((double)na[0] * nb[0] + (double)na[2] * nb[2]) + (double)na[1] * nb[1];
    axis_angle(c, (float)atan2(s, dd), q);
}
/* the two-bone solve. The knee (h + 1) bends about -x to make the hip-to-ankle distance |t|, then the hip
 * (h) turns the ankle onto t. */
static void leg_ik(int h, EaglJointPose *pose, float la, float lb, const float t[3]) {
    float c = ((la * la + lb * lb) - ((t[0] * t[0] + t[1] * t[1]) + t[2] * t[2])) / ((la * lb) * C_M2);
    float ang;
    if (C_CMIN > c)
        ang = C_PI_IK;
    else if (c > C_CMAX)
        ang = 0.0f;
    else
        ang = (float)crt_acos((double)c);
    double hh = (double)ang * (double)C_HALF;
    float sx = (float)(sin(hh) / sqrt(1.0));
    EaglJointPose *k = &pose[h + 1];
    float qx = sx * C_M1, qy = sx * C_ZERO;
    k->q[0] = qx;
    k->q[1] = qy;
    k->q[2] = qy;
    k->q[3] = (float)cos(hh);
    float x = qx, y = qy, z = qy, w = k->q[3];
    float x2 = x * C_TWO, y2 = y * C_TWO, z2 = z * C_TWO, xx2 = x2 * x;
    float y2w = y2 * w, x2w = x2 * w, z2w = z2 * w, z2x = z2 * x, y2x = y2 * x, y2y = y2 * y, z2z = z2 * z,
          y2z = y2 * z;
    float L0 = C_ONE - (y2y + z2z), L1 = z2x + y2w, L2 = y2x - z2w;
    float L4 = z2x - y2w, L5 = C_ONE - (y2y + xx2), L6 = y2z + x2w;
    float L8 = y2x + z2w, L9 = y2z - x2w, L10 = C_ONE - (z2z + xx2);
    const float *p = pose[h + 2].p;
    float e[3];
    e[0] = ((p[2] * L8 + p[1] * L4) + p[0] * L0) + k->p[0];
    e[1] = ((p[2] * L9 + p[1] * L5) + L1 * p[0]) + k->p[1];
    e[2] = ((p[2] * L10 + p[1] * L6) + L2 * p[0]) + k->p[2];
    float q[4];
    rot_between(e, t, q);
    float *hq = pose[h].q, hx = hq[0], hy = hq[1], hz = hq[2], hw = hq[3];
    hq[0] = ((q[0] * hw - q[1] * hz) + hy * q[2]) + q[3] * hx;
    hq[1] = ((q[1] * hw + q[0] * hz) - q[2] * hx) + hy * q[3];
    hq[2] = ((q[3] * hz - hy * q[0]) + q[2] * hw) + q[1] * hx;
    hq[3] = q[3] * hw - ((hy * q[1] + q[2] * hz) + q[0] * hx);
}

int eagl_ms_setup(EaglMScale *m, const int32_t *parent, int njoints, int hip_r, int hip_l) {
    memset(m, 0, sizeof(*m));
    m->hip[0] = hip_r;
    m->hip[1] = hip_l;
    m->on = hip_r >= 0 && hip_l >= 0 && hip_r + 2 < njoints && hip_l + 2 < njoints; /* +0xb0 */
    if (!m->on) return 0;
    for (int k = 0; k < 2; k++) /* hip, its parent ... while > 0 */
        for (int j = m->hip[k]; j > 0 && m->nchain[k] < EAGL_MS_CHAIN; j = parent[j]) m->chain[k][m->nchain[k]++] = j;
    return 1;
}
void eagl_ms_init(EaglMScale *m, const EaglJointPose *ref, const EaglJointPose *cur, float v) {
    if (!m->on) return;
    for (int k = 0; k < 2; k++) {
        int h = m->hip[k];
        for (int j = h + 2; j > h; j--) { /* the bone lengths: +0xf0 / +0xec (+8 k), x87 */
            const float *p = ref[j].p;
            m->len[k][j - h - 1] = (float)sqrt(((double)p[0] * p[0] + (double)p[2] * p[2]) + (double)p[1] * p[1]);
        }
        float a[3], M[16];
        leg_end(h, ref, a);
        chain_mat(m->chain[k], m->nchain[k], ref, M);
        m->ref[k][0] = ((M[8] * a[2] + M[0] * a[0]) + M[4] * a[1]) + M[12];
        m->ref[k][1] = ((M[1] * a[0] + M[9] * a[2]) + M[5] * a[1]) + M[13];
        m->ref[k][2] = ((M[2] * a[0] + M[10] * a[2]) + M[6] * a[1]) + M[14];
    }
    float w = C_ONE - v, zoff = w * C_ZERO;
    for (int k = 0; k < 2; k++) {
        float a[3], M[16], c[3];
        leg_end(m->hip[k], cur, a);
        chain_mat(m->chain[k], m->nchain[k], cur, M);
        c[0] = ((M[8] * a[2] + M[0] * a[0]) + M[4] * a[1]) + M[12];
        c[1] = ((M[1] * a[0] + M[9] * a[2]) + M[5] * a[1]) + M[13];
        c[2] = ((M[2] * a[0] + M[10] * a[2]) + M[6] * a[1]) + M[14];
        memcpy(m->prev[k], c, 12);
        m->plant[k][0] = (m->ref[k][0] - c[0]) * w + c[0];
        m->plant[k][1] = c[1] + (m->ref[k][1] - c[1]) * w;
        m->plant[k][2] = zoff + c[2];
    }
}
/* one leg */
static void leg(EaglMScale *m, int k, float v, float invdt, const float *M0, const float *M1, EaglJointPose *pose,
                int apply) {
    int h = m->hip[k];
    float a[3], H[16];
    leg_end(h, pose, a);
    chain_mat(m->chain[k], m->nchain[k], pose, H);
    float cx = ((H[8] * a[2] + H[4] * a[1]) + a[0] * H[0]) + H[12];
    float cy = ((H[9] * a[2] + H[5] * a[1]) + H[1] * a[0]) + H[13];
    float cz = ((H[10] * a[2] + H[6] * a[1]) + H[2] * a[0]) + H[14];
    float *pv = m->prev[k];
    float px = ((M0[4] * pv[1] + M0[8] * pv[2]) + M0[0] * pv[0]) + M0[12];
    float py = ((M0[5] * pv[1] + M0[9] * pv[2]) + M0[1] * pv[0]) + M0[13];
    double dy = (double)cy - (double)py;
    float dx = cx - px;
    float s2 = (float)((sqrt(dy * dy + (double)dx * dx) * (double)invdt) * 2.0);
    pv[0] = cx;
    pv[1] = cy;
    pv[2] = cz;
    float w = C_ONE - v;
    float ly = (m->ref[k][1] - cy) * w + cy;
    float lx = (m->ref[k][0] - cx) * w + cx;
    float lz = cz + w * 0.0f;
    if (s2 > C_ONE) s2 = C_ONE;
    double sn = sin((double)s2 * (double)C_HALFPI);
    float sw = (float)(sn * sn);
    float *pl = m->plant[k];
    float qx = ((M1[8] * pl[2] + M1[4] * pl[1]) + pl[0] * M1[0]) + M1[12];
    float qy = ((M1[9] * pl[2] + M1[1] * pl[0]) + M1[5] * pl[1]) + M1[13];
    float qz = ((M1[10] * pl[2] + M1[2] * pl[0]) + M1[6] * pl[1]) + M1[14];
    float t[3];
    t[0] = (lx - qx) * sw + qx;
    t[1] = (ly - qy) * sw + qy;
    t[2] = (lz - qz) * sw + qz;
    memcpy(pl, t, 12);
    if (!apply) return;
    /* the target into the hip's frame: H's inverse (rotation transposed) */
    float tx = ((0.0f - H[12] * H[0]) - H[13] * H[1]) - H[14] * H[2];
    float ty = ((0.0f - H[12] * H[4]) - H[13] * H[5]) - H[14] * H[6];
    float tz = ((0.0f - H[12] * H[8]) - H[13] * H[9]) - H[14] * H[10];
    float I[16] = { H[0], H[4], H[8], 0, H[1], H[5], H[9], 0, H[2], H[6], H[10], 0, tx, ty, tz, H[15] };
    float u[3];
    u[0] = ((I[8] * t[2] + I[4] * t[1]) + t[0] * I[0]) + I[12];
    u[1] = ((I[1] * t[0] + I[9] * t[2]) + I[5] * t[1]) + I[13];
    u[2] = ((I[2] * t[0] + I[10] * t[2]) + I[6] * t[1]) + I[14];
    leg_ik(h, pose, m->len[k][0], m->len[k][1], u);
}
void eagl_ms_apply(EaglMScale *m, float dt, float v, EaglJointPose *pose, int apply) {
    float invdt = dt > C_EPS_DT ? C_ONE / dt : C_ONE;
    float M0[16], M1[16];
    root_inv(&pose[0], M0);
    pose[0].p[0] = pose[0].p[0] * v;
    pose[0].p[1] = pose[0].p[1] * v;
    pose[0].p[2] = pose[0].p[2] * v;
    root_inv(&pose[0], M1);
    if (m->on) {
        leg(m, 0, v, invdt, M0, M1, pose, apply);
        leg(m, 1, v, invdt, M0, M1, pose, apply);
    }
}

void eagl_xf_blend(float w, const EaglJointPose *a, EaglJointPose *pose, int nj) {
    /* (the rotations four joints at a time, then the translations; the same values) */
    eagl_pose_nlerp(w, a, pose, pose, nj);
    for (int j = 0; j < nj; j++)
        for (int k = 0; k < 3; k++) pose[j].p[k] = (pose[j].p[k] - a[j].p[k]) * w + a[j].p[k];
}
void eagl_xf_add(const EaglJointPose *first, const EaglJointPose *cur, EaglJointPose *pose, int nj) {
    for (int j = 0; j < nj; j++) {
        const float *f = first[j].q, *c = cur[j].q;
        float k = C_ONE / (((f[0] * f[0] + f[1] * f[1]) + f[2] * f[2]) + f[3] * f[3]);
        float ix = 0.0f - f[0] * k, iy = 0.0f - k * f[1], iz = 0.0f - f[2] * k, iw = f[3] * k;
        float dx = ((c[3] * ix - c[2] * iy) + c[1] * iz) + c[0] * iw;
        float dy = ((c[3] * iy + c[2] * ix) - c[0] * iz) + c[1] * iw;
        float dz = ((c[2] * iw + c[3] * iz) - c[1] * ix) + c[0] * iy;
        float dw = c[3] * iw - ((c[1] * iy + c[0] * ix) + c[2] * iz);
        float *P = pose[j].q, px = P[0], py = P[1], pz = P[2], pw = P[3];
        P[0] = ((dw * px - py * dz) + pz * dy) + dx * pw;
        P[1] = ((py * dw + dz * px) - pz * dx) + pw * dy;
        P[2] = ((pz * dw + pw * dz) - dy * px) + py * dx;
        P[3] = pw * dw - ((pz * dz + dx * px) + py * dy);
        for (int m = 0; m < 3; m++) pose[j].p[m] = pose[j].p[m] + (cur[j].p[m] - first[j].p[m]);
    }
}
