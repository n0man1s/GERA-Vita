/* GERA: a check of port/src/render/shclip.h (the shadow projectors' clip box). Random perspective projectors, windows, boxes
 * (flat ones too) and cameras; points sampled in each box (inside, on faces, on edges) that the projector's pixel
 * could make non-neutral (0 <= s, t, r, q and s / q, t / q in the window), in front of the camera and on the display,
 * must project inside the box found (raw, +-0.5 pixel); with -1 there must be none. Original GERA code.
 * cc -O2 -I port/src tools/tests/shclip_test.c -lm && ./a.out */
#include <stdio.h>
#include <stdlib.h>
#include "render/shclip.h"
static double rnd(void) { return rand() / (double)RAND_MAX; }
static double ru(double a, double b) { return a + (b - a) * rnd(); }
static void norm(double v[3]) { double l = sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); for (int i = 0; i < 3; i++) v[i] /= l; }
static void cross(const double a[3], const double b[3], double c[3]) { c[0] = a[1] * b[2] - a[2] * b[1]; c[1] = a[2] * b[0] - a[0] * b[2]; c[2] = a[0] * b[1] - a[1] * b[0]; }
static void basis(double f[3], double rt[3], double up[3]) {
    double u0[3] = { ru(-0.3, 0.3), ru(-0.3, 0.3), 1 }; norm(f); cross(f, u0, rt); norm(rt); cross(rt, f, up); norm(up);
}
int main(int argc, char **argv) {
    int N = argc > 1 ? atoi(argv[1]) : 20000, W = 960, H = 544;
    long pts = 0, bad = 0, n1 = 0, n0 = 0, nm1 = 0;
    srand(1);
    for (int it = 0; it < N; it++) {
        /* the receivers' box (flat in z one time in three) */
        float bx[6];
        for (int k = 0; k < 3; k++) { double p = ru(-8, 8), q = p + ru(0.01, 10); bx[k] = (float)p; bx[3 + k] = (float)q; }
        if (it % 3 == 0) bx[5] = bx[2];
        /* the projector: eye above a point, looking down-ish, field of view 20..90 degrees */
        double bc[3] = { (bx[0] + bx[3]) * 0.5, (bx[1] + bx[4]) * 0.5, (bx[2] + bx[5]) * 0.5 };
        double E[3] = { bc[0] + ru(-3, 3), bc[1] + ru(-3, 3), bc[2] + ru(1, 8) }, f[3] = { bc[0] + ru(-2, 2) - E[0], bc[1] + ru(-2, 2) - E[1], bc[2] - E[2] }, rt[3], up[3];
        if (it % 5 == 0) { f[0] = ru(-1, 1); f[1] = ru(-1, 1); f[2] = ru(-1, 1); }
        norm(f); basis(f, rt, up);
        double th = tan(ru(10, 45) * M_PI / 180), nearp = ru(0.1, 2);
        float pm[4][4];
        for (int c = 0; c < 3; c++) {
            pm[3][c] = (float)f[c];
            pm[0][c] = (float)(0.5 * rt[c] / th + 0.5 * f[c]);
            pm[1][c] = (float)(0.5 * up[c] / th + 0.5 * f[c]);
            pm[2][c] = (float)f[c];
        }
        double ef = E[0] * f[0] + E[1] * f[1] + E[2] * f[2], er = E[0] * rt[0] + E[1] * rt[1] + E[2] * rt[2], eu = E[0] * up[0] + E[1] * up[1] + E[2] * up[2];
        pm[3][3] = (float)-ef; pm[0][3] = (float)(-0.5 * er / th - 0.5 * ef); pm[1][3] = (float)(-0.5 * eu / th - 0.5 * ef); pm[2][3] = (float)(-ef - nearp);
        float w[4]; double a = rnd(), b = rnd(), c = rnd(), d = rnd();
        w[0] = (float)fmin(a, b); w[1] = (float)fmax(a, b); w[2] = (float)fmin(c, d); w[3] = (float)fmax(c, d);
        if (it % 7 == 0) { w[0] = -0.05f; w[1] = 1.05f; w[2] = -0.05f; w[3] = 1.05f; }
        /* the camera: column-major perspective x view */
        double C[3] = { bc[0] + ru(-15, 15), bc[1] + ru(-15, 15), bc[2] + ru(-3, 10) }, cf[3] = { bc[0] + ru(-4, 4) - C[0], bc[1] + ru(-4, 4) - C[1], bc[2] + ru(-2, 2) - C[2] }, cr[3], cu[3];
        if (it % 4 == 1) for (int k = 0; k < 3; k++) C[k] = bx[k] + (bx[3 + k] - bx[k]) * rnd();   /* (the eye inside the box) */
        norm(cf); basis(cf, cr, cu);
        double ct = tan(ru(25, 45) * M_PI / 180), asp = (double)W / H, n = 0.1, fa = 500;
        float mvp[16] = { 0 };
        /* clip x = (cr . (p - C)) / (ct asp), y = (cu . (p - C)) / ct, w = cf . (p - C), z: unused here */
        for (int k = 0; k < 3; k++) {
            mvp[k * 4 + 0] = (float)(cr[k] / (ct * asp)); mvp[k * 4 + 1] = (float)(cu[k] / ct);
            mvp[k * 4 + 3] = (float)cf[k]; mvp[k * 4 + 2] = (float)cf[k];
        }
        double cc = C[0] * cf[0] + C[1] * cf[1] + C[2] * cf[2];
        mvp[12] = (float)(-(C[0] * cr[0] + C[1] * cr[1] + C[2] * cr[2]) / (ct * asp));
        mvp[13] = (float)(-(C[0] * cu[0] + C[1] * cu[1] + C[2] * cu[2]) / ct);
        mvp[15] = (float)-cc; mvp[14] = (float)(-cc - n); (void)fa;
        int r[4]; double raw[4];
        int res = shclip_rect((const float (*)[4])pm, w, bx, mvp, W, H, r, raw);
        if (res == 1) n1++; else if (res == 0) n0++; else nm1++;
        if (res == 0) continue;
        for (int sidx = 0; sidx < 3000; sidx++) {
            float p[3];
            for (int k = 0; k < 3; k++) {
                double t = rnd();
                if (sidx % 3 == 1 && k == sidx % 3) t = rnd() < 0.5 ? 0 : 1;            /* on a face */
                if (sidx % 3 == 2 && k != 1) t = rnd() < 0.5 ? 0 : 1;                    /* on an edge */
                p[k] = (float)(bx[k] + (bx[3 + k] - bx[k]) * t);
            }
            float st[4];
            for (int m = 0; m < 4; m++) st[m] = p[0] * pm[m][0] + p[1] * pm[m][1] + p[2] * pm[m][2] + pm[m][3];
            if (st[0] < 0 || st[1] < 0 || st[2] < 0 || !(st[3] > 0)) continue;
            float sq = st[0] / st[3], tq = st[1] / st[3];
            if (sq < w[0] || sq > w[1] || tq < w[2] || tq > w[3]) continue;
            double cw = mvp[3] * p[0] + mvp[7] * p[1] + mvp[11] * p[2] + mvp[15];
            double cz = mvp[2] * p[0] + mvp[6] * p[1] + mvp[10] * p[2] + mvp[14];
            if (!(cw > 0) || cz + cw < 0) continue;                                   /* (the GPU's near clip) */
            double px = ((mvp[0] * p[0] + mvp[4] * p[1] + mvp[8] * p[2] + mvp[12]) / cw * 0.5 + 0.5) * W;
            double py = (0.5 - (mvp[1] * p[0] + mvp[5] * p[1] + mvp[9] * p[2] + mvp[13]) / cw * 0.5) * H;
            if (px < 0 || px >= W || py < 0 || py >= H) continue;
            pts++;
            int out = res < 0 || px < raw[0] - 0.5 || px > raw[2] + 0.5 || py < raw[1] - 0.5 || py > raw[3] + 0.5 ||
                      px < r[0] || px > r[2] + 1 || py < r[1] || py > r[3] + 1;
            if (out) { if (bad < 10) printf("violation: case %d res %d point (%.4f %.4f %.4f) px (%.2f %.2f) box (%.2f %.2f %.2f %.2f)\n", it, res, p[0], p[1], p[2], px, py, raw[0], raw[1], raw[2], raw[3]); bad++; }
        }
    }
    printf("%d cases: clipped %ld, unclipped %ld, empty %ld; %ld points checked, %ld outside\n", N, n1, n0, nm1, pts, bad);
    return bad != 0;
}
