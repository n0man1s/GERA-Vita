/* CRefraction's water surface. Original GERA code; see eagl_water.h.
 * x87 steps are done in double and rounded where the engine stores a float; SSE steps in
 * float. */
#include "render/eagl_water.h"
#include <math.h>
#include <string.h>
#include "core/vecmath.h"

const float EAGL_WATER_LIGHT_REFLECT[4] = { 0.65f, 0.885f, 0.78f, 0.497f };
const float EAGL_WATER_LIGHT_DIR[4] = { -0.3f, 0.56f, 0.77f, 32.0f };
const float EAGL_WATER_SAUCE[4] = { 1.0f, -1.0f, -1.0f, 0.5f };
const float EAGL_WATER_SCALE[4] = { 0.2f, 0.5f, 0.5f, 1.0f };               /* 0.5, 0.5, 1 */
const float EAGL_WATER_BUMP2[4] = { 0.5f, 0.0f, 0.0f, 0.5f };

void eagl_water_init(EaglWater *w) {
    memset(w, 0, sizeof *w);
    w->frame = -1;
}
void eagl_water_level(EaglWater *w) {
    w->built = 0;
}

/* (dt: the game's frame step in v-blanks). TimeStamp (+= dt / 60) has no reader here. */
void eagl_water_step(EaglWater *w, float vb) {
    float t = vb * 0.5f + w->t;
    if (t >= 30.0f) { /* t - (int)t x (1/30) x 30: the fraction, not t - 30 */
        float k = (float)(int)t;
        k = k * 0.0333333351f;
        k = k * 30.0f;
        t = t - k;
    }
    w->t = t;
    w->frame = (int)(t / 1.76470590f); /* (30 / 17) */
}

/* the angle quantised to 2^24 a turn, then sin / cos */
static void sincos_q(float a, float *s, float *c) {
    float q = a * 2670176.75f;
    int n = (int)q;
    double x = (double)n * (double)3.74507039e-07f;
    *s = (float)sin(x);
    *c = (float)cos(x);
}
static void ident(float M[16]) {
    memset(M, 0, 64);
    M[0] = M[5] = M[10] = M[15] = 1.0f;
}
static void scale(float M[16], float s) {
    memset(M, 0, 64);
    M[0] = M[5] = M[10] = s;
    M[15] = 1.0f;
}
static void rot_y(float M[16], float a) {
    float s, c;
    sincos_q(a, &s, &c);
    ident(M);
    M[0] = c;
    M[2] = 0.0f - s;
    M[8] = s;
    M[10] = c;
}
static void rot_z(float M[16], float a) {
    float s, c;
    sincos_q(a, &s, &c);
    ident(M);
    M[0] = c;
    M[1] = s;
    M[4] = 0.0f - s;
    M[5] = c;
}
static void norm3(float v[3]) { /* D3DXVec3Normalize */
    float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l > 0.0f) {
        v[0] /= l;
        v[1] /= l;
        v[2] /= l;
    }
}
static void look_at_lh(float M[16], const float eye[3], const float at[3], const float up[3]) {
    float z[3] = { at[0] - eye[0], at[1] - eye[1], at[2] - eye[2] }, x[3], y[3];
    norm3(z);
    cross3(x, up, z);
    norm3(x);
    cross3(y, z, x);
    M[0] = x[0];
    M[4] = x[1];
    M[8] = x[2];
    M[1] = y[0];
    M[5] = y[1];
    M[9] = y[2];
    M[2] = z[0];
    M[6] = z[1];
    M[10] = z[2];
    M[12] = -(x[1] * eye[1] + x[2] * eye[2] + x[0] * eye[0]);
    M[13] = -(y[1] * eye[1] + y[2] * eye[2] + y[0] * eye[0]);
    M[14] = -(z[1] * eye[1] + z[2] * eye[2] + z[0] * eye[0]);
    M[3] = M[7] = M[11] = 0.0f;
    M[15] = 1.0f;
}
static void persp_fov_lh(float M[16], float fovy, float aspect, float zn, float zf) {
    float h = fovy * 0.5f;
    float c = (float)cos((double)h), s = (float)sin((double)h), cot = c / s;
    memset(M, 0, 64);
    M[0] = cot / aspect;
    M[5] = cot;
    float q = zf / (zf - zn);
    M[10] = q;
    M[11] = 1.0f;
    M[14] = -(q * zn);
}

/* the grid, on the first call after a load */
static void grid_build(EaglWater *w, float fov, float aspect) {
    w->grid_fov = fov;
    w->grid_aspect = aspect;
    double t = tan((double)fov * 0.5) * (double)aspect; /* tan(fov / 2) x: across */
    float A = (float)(t * t);
    float B = (float)sqrt((double)A + 1.0);
    float K = A / (B * B - A);
    int rows = 0;
    float T = 0.0f;
    double ang = (double)-0.464226276f;
    do {
        double te = tan(ang);
        T = (float)te;
        float W = (float)sqrt((te * (double)T + 1.0) * (double)K);
        for (int c = 0; c < WATER_COLS; c++) {
            float *v = &w->vert[(rows * WATER_COLS + c) * 4];
            v[0] = ((float)c * 0.0714285746f - 1.0f) * W; /* (1 / 14) */
            v[1] = 0.0f;
            v[2] = T;
            v[3] = 1.0f;
        }
        rows++;
        ang += (double)0.0386855230f;
    } while (1.5675725332137684 > ang && rows < WATER_MAX_ROWS); /* (double) */
    if (258.559998f > T && rows < WATER_MAX_ROWS) { /* the horizon row */
        float W = (float)sqrt(((double)258.559998f * (double)258.559998f + 1.0) * (double)K);
        for (int c = 0; c < WATER_COLS; c++) {
            float *v = &w->vert[(rows * WATER_COLS + c) * 4];
            v[0] = ((float)c * 0.0714285746f - 1.0f) * W;
            v[1] = 0.0f;
            v[2] = 258.559998f;
            v[3] = 1.0f;
        }
        rows++;
    }
    w->nvert = rows * WATER_COLS;
    w->nquad = (rows - 1) * (WATER_COLS - 1);
    uint16_t *q = w->quad;
    for (int r = 0; r < rows - 1; r++)
        for (int c = 0; c < WATER_COLS - 1; c++) {
            uint16_t b = (uint16_t)(r * WATER_COLS + c);
            *q++ = b;
            *q++ = (uint16_t)(b + WATER_COLS);
            *q++ = (uint16_t)(b + WATER_COLS + 1);
            *q++ = (uint16_t)(b + 1);
        }
    w->built = 1;
}

void eagl_water_draw_setup(EaglWater *w, const EaglWaterCam *c, float z) {
    float fov = (float)(atan((double)c->tan_y) * 2.0); /* 2 atan(+0xcc) */
    float aspect = 1.0f / (c->tan_y / c->tan_x);       /* 1 / (+0xcc / +0xc8) */
    w->vp_adjust[0] = c->vp_x * 2.0f / c->scr_w;
    w->vp_adjust[1] = c->vp_y * 2.0f / c->scr_h;
    w->vp_adjust[2] = (c->vp_w + 1.0f) / c->scr_w;
    w->vp_adjust[3] = (c->vp_h + 1.0f) / c->scr_h;
    if (!w->built) grid_build(w, fov, aspect);
    const float *P = c->pos, *F = c->fwd;
    float h = P[2] - z, ny = 0.0f - P[1];
    w->eye[0] = P[0];
    w->eye[1] = h;
    w->eye[2] = ny;
    w->eye[3] = 0.5f;
    float hs = 1e-10 > (double)h ? 1.00000001e-10f : h; /* (double) */
    float S[16], R[16], T[16], G[16];
    scale(S, hs);
    /* WaterMatWorld = S x Ry(atan2(fx, -fy)) x T(x, 0, -y) */
    ident(T);
    T[12] = P[0];
    T[13] = 0.0f;
    T[14] = ny;
    rot_y(R, (float)atan2((double)F[0], (double)(0.0f - F[1])));
    mat4_mul(S, R, G);
    mat4_mul(G, T, w->mat_world);
    /* WorldTexMat = S x Ry(atan2(fx, fy)), translation + (x, 0, y) */
    rot_y(R, (float)atan2((double)F[0], (double)F[1]));
    mat4_mul(S, R, w->tex_mat);
    w->tex_mat[12] += P[0];
    w->tex_mat[13] += 0.0f;
    w->tex_mat[14] += P[1];
    /* WaterMat = LookAtLH(eye, eye + (fx, fz - 0.15, -fy), (0, 1, 0)) x PerspectiveFovLH(fov, aspect, 0.25, 1034.24) */
    float Pm[16], V[16];
    persp_fov_lh(Pm, fov, aspect, 0.25f, 1034.23999f); /* 0x3e800000, 0x448147ae */
    float e[3] = { P[0], h, ny }, at[3] = { F[0] + P[0], h + F[2] - 0.150000006f, (0.0f - F[1]) + ny },
          up[3] = { 0, 1, 0 };
    look_at_lh(V, e, at, up);
    mat4_mul(V, Pm, w->mat);
    /* pScreenTexture's bump-environment matrix: -(Scale(0.03) x Rz(atan2(-fy, fx) - pi/2)) rows 0 / 1 */
    float S3[16], Rz[16], M[16];
    scale(S3, 0.0299999993f); /* 0x3cf5c28f */
    rot_z(Rz, (float)(atan2((double)(0.0f - F[1]), (double)F[0]) - (double)1.57079637f));
    mat4_mul(S3, Rz, M);
    w->bump1[0] = 0.0f - M[0];
    w->bump1[1] = 0.0f - M[1];
    w->bump1[2] = 0.0f - M[4];
    w->bump1[3] = 0.0f - M[5];
}
