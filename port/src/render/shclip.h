/* GERA: the shadow projectors' clip box. Original GERA code; main.c sh_clip and
 * tools/tests/shclip_test.c use it.
 * The region R = {0 <= r, 0 <= q, w0 q <= s <= w1 q, w2 q <= t <= w3 q} x the box bx (min xyz, max xyz) x the camera's
 * near half-space (z_clip + w_clip >= 0: every point the GPU can draw is in it), with (s, t, r, q) = (dot(p, pm[0]),
 * .., dot(p, pm[3])) for p = (x, y, z, 1): its vertices are the points where three of its 13 planes meet and all 13
 * hold (with a tolerance: a superset), projected through the column-major mvp to pixels of a W x H display from the
 * top left. r: that box plus a 4-pixel margin, out to whole 32 x 32 tiles, clamped to the display (inclusive). raw:
 * the box before the margin (for checks; 1e30 / -1e30 when empty).
 * Returns 1 (r set), 0 (no clip: a vertex at the eye plane, a NaN, or the whole display), -1 (R empty or off the
 * display: nothing visible can draw). */
#ifndef GERA_SHCLIP_H
#define GERA_SHCLIP_H
#include <math.h>
#define SHCLIP_NP 13
static int shclip_rect(const float pm[4][4], const float w[4], const float bx[6], const float *mvp, int W, int H,
                       int r[4], double raw[4]) {
    raw[0] = raw[1] = 1e30;
    raw[2] = raw[3] = -1e30;
    double P[SHCLIP_NP][4]; /* planes: dot((x, y, z, 1), P) >= 0 */
    for (int c = 0; c < 4; c++) {
        P[0][c] = (double)pm[0][c] - (double)w[0] * pm[3][c];       /* s >= w0 q */
        P[1][c] = (double)w[1] * pm[3][c] - (double)pm[0][c];       /* s <= w1 q */
        P[2][c] = (double)pm[1][c] - (double)w[2] * pm[3][c];       /* t >= w2 q */
        P[3][c] = (double)w[3] * pm[3][c] - (double)pm[1][c];       /* t <= w3 q */
        P[4][c] = pm[2][c];                                         /* r >= 0 */
        P[5][c] = pm[3][c];                                         /* q >= 0 */
        P[12][c] = (double)mvp[c * 4 + 2] + (double)mvp[c * 4 + 3]; /* the camera's near plane: z + w >= 0 */
    }
    for (int a = 0; a < 3; a++) {
        for (int c = 0; c < 4; c++) P[6 + 2 * a][c] = P[7 + 2 * a][c] = 0;
        P[6 + 2 * a][a] = 1;
        P[6 + 2 * a][3] = -(double)bx[a];
        P[7 + 2 * a][a] = -1;
        P[7 + 2 * a][3] = (double)bx[3 + a];
    }
    double ext = 1.0; /* the box's size: the tolerances' scale */
    for (int a = 0; a < 3; a++) {
        double e = fabs((double)bx[a]) + fabs((double)bx[3 + a]) + (bx[3 + a] - bx[a]);
        if (e > ext) ext = e;
    }
    double nrm[SHCLIP_NP], tol[SHCLIP_NP]; /* (made once: the checks' tolerances) */
    for (int t = 0; t < SHCLIP_NP; t++) {
        nrm[t] = sqrt(P[t][0] * P[t][0] + P[t][1] * P[t][1] + P[t][2] * P[t][2]);
        tol[t] = -1e-4 * (nrm[t] * ext + fabs(P[t][3]));
    }
    double X[SHCLIP_NP][SHCLIP_NP][3]; /* the pairs' cross products (i < j) */
    for (int i = 0; i < SHCLIP_NP; i++)
        for (int j = i + 1; j < SHCLIP_NP; j++) {
            const double *a = P[i], *b = P[j];
            X[i][j][0] = a[1] * b[2] - a[2] * b[1];
            X[i][j][1] = a[2] * b[0] - a[0] * b[2];
            X[i][j][2] = a[0] * b[1] - a[1] * b[0];
        }
    double sx0 = 1e30, sy0 = 1e30, sx1 = -1e30, sy1 = -1e30;
    int nv = 0;
    for (int i = 0; i < SHCLIP_NP; i++)
        for (int j = i + 1; j < SHCLIP_NP; j++)
            for (int k = j + 1; k < SHCLIP_NP; k++) {
                const double *bc = X[j][k], *ab = X[i][j], *ac = X[i][k];         /* c x a = -(a x c) */
                double det = P[i][0] * bc[0] + P[i][1] * bc[1] + P[i][2] * bc[2]; /* a . (b x c) */
                if (!(fabs(det) > 1e-9 * nrm[i] * nrm[j] * nrm[k])) continue;     /* (parallel or nearly) */
                /* x = (ra (b x c) + rb (c x a) + rc (a x b)) / det */
                double ra = -P[i][3], rb = -P[j][3], rc = -P[k][3], x[3];
                for (int e = 0; e < 3; e++) x[e] = (ra * bc[e] - rb * ac[e] + rc * ab[e]) / det;
                int in = 1;
                for (int t = 0; t < SHCLIP_NP && in; t++)
                    if (t != i && t != j && t != k &&
                        P[t][0] * x[0] + P[t][1] * x[1] + P[t][2] * x[2] + P[t][3] < tol[t])
                        in = 0;
                if (!in) continue;
                double cw = mvp[3] * x[0] + mvp[7] * x[1] + mvp[11] * x[2] + mvp[15];
                if (!(cw > 1e-6)) return 0; /* (at the eye plane: unclipped) */
                double cx = mvp[0] * x[0] + mvp[4] * x[1] + mvp[8] * x[2] + mvp[12];
                double cy = mvp[1] * x[0] + mvp[5] * x[1] + mvp[9] * x[2] + mvp[13];
                /* (display pixels from the top left) */
                double px = (cx / cw * 0.5 + 0.5) * W, py = (0.5 - cy / cw * 0.5) * H;
                if (!(px == px) || !(py == py)) return 0;
                if (px < sx0) sx0 = px;
                if (px > sx1) sx1 = px;
                if (py < sy0) sy0 = py;
                if (py > sy1) sy1 = py;
                nv++;
            }
    raw[0] = sx0;
    raw[1] = sy0;
    raw[2] = sx1;
    raw[3] = sy1;
    if (!nv) return -1;
    double fx0 = floor(sx0) - 4, fy0 = floor(sy0) - 4, fx1 = ceil(sx1) + 4, fy1 = ceil(sy1) + 4;
    if (fx1 < 0 || fy1 < 0 || fx0 > W - 1 || fy0 > H - 1) return -1; /* (off the screen) */
    if (fx0 < 0) fx0 = 0;
    if (fy0 < 0) fy0 = 0;
    if (fx1 > W - 1) fx1 = W - 1;
    if (fy1 > H - 1) fy1 = H - 1;
    r[0] = (int)fx0 & ~31;
    r[1] = (int)fy0 & ~31;
    r[2] = (((int)fx1 + 32) & ~31) - 1;
    r[3] = (((int)fy1 + 32) & ~31) - 1;
    if (r[2] > W - 1) r[2] = W - 1;
    if (r[3] > H - 1) r[3] = H - 1;
    if (r[0] == 0 && r[1] == 0 && r[2] == W - 1 && r[3] == H - 1) return 0; /* (the whole display anyway) */
    return 1;
}
#endif
