/* yuvtest: port/src/movie/movie_yuv.c (the presenter's software picture) against a double-precision model of the
 * GL path it replaces (movie.c FS_YUV / FS_TXT): which screen pixels the quad covers (centres inside), GL_LINEAR with
 * CLAMP_TO_EDGE on each plane (REPEAT on the font atlas), the shader's full-range BT.601 maths in float, clamp, the
 * unorm8 rounding. Reports the coverage match and the largest difference per channel, on random, gradient, edge and
 * saturated pictures, the movies' size (640 x 448 -> 777 x 544 at x 91.4) and odd sizes; the glyph quads the same way.
 *   gcc -O2 -Iport/src -o yuvtest tools/yuvtest.c port/src/movie/movie_yuv.c -lm */
#include "movie/movie_yuv.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#define NEON_NAME "NEON"
#else
#define NEON_NAME "default"
#endif
static uint32_t rs = 1;
static uint32_t rnd(void) { rs = rs * 1103515245u + 12345u; return rs >> 8; }
static double samp(const uint8_t *P, int lp, int n, int m, double u, double v, int repeat) {
    double tx = u * n - 0.5, ty = v * m - 0.5, fx = floor(tx), fy = floor(ty);
    int x0 = (int)fx, y0 = (int)fy, x1 = x0 + 1, y1 = y0 + 1; double wx = tx - fx, wy = ty - fy;
    if (repeat) { x0 = ((x0 % n) + n) % n; x1 = ((x1 % n) + n) % n; y0 = ((y0 % m) + m) % m; y1 = ((y1 % m) + m) % m; }
    else {
        if (x0 < 0) x0 = 0;
        if (x1 < 0) x1 = 0;
        if (x0 > n - 1) x0 = n - 1;
        if (x1 > n - 1) x1 = n - 1;
        if (y0 < 0) y0 = 0;
        if (y1 < 0) y1 = 0;
        if (y0 > m - 1) y0 = m - 1;
        if (y1 > m - 1) y1 = m - 1;
    }
    double a = P[y0 * lp + x0] * (1 - wx) + P[y0 * lp + x1] * wx, b = P[y1 * lp + x0] * (1 - wx) + P[y1 * lp + x1] * wx;
    return (a * (1 - wy) + b * wy) / 255.0;
}
static int un8(double x) { if (x < 0) x = 0; if (x > 1) x = 1; return (int)lrint(x * 255.0); }
static void fill(uint8_t *P, int w, int h, int kind, int plane) {
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        int v;
        switch (kind) {
        case 0: v = rnd() & 255; break;                                         /* noise */
        case 1: v = plane == 0 ? (x * 255) / (w - 1) : plane == 1 ? (y * 255) / (h - 1) : 255 - (x * 255) / (w - 1); break;   /* gradients */
        case 2: v = ((x / 7 + y / 5) & 1) ? (plane ? 16 : 235) : (plane ? 240 : 16); break;   /* sharp edges */
        case 3: v = plane == 0 ? ((x + y) & 1 ? 255 : 0) : ((x & 2) ? 255 : 0); break;        /* saturated, clipping */
        default: v = 128; break;
        }
        P[y * w + x] = (uint8_t)v;
    }
}
int main(void) {
    struct { int w, h; float scale, x0, y0; } cfg[] = {
        { 640, 448, 544.0f / 448.0f, (960.0f - 544.0f / 448.0f * 640.0f) * 0.5f, 0.0f },   /* the movies */
        { 641, 449, 1.2f, 75.3f, 2.7f },                                                    /* odd sizes, offsets */
        { 320, 240, 2.2667f, 117.33f, 0.0f },
        { 640, 448, 1.0f, 160.0f, 48.0f },                                                  /* 1:1 */
        { 66, 30, 9.3f, 3.1f, 0.0f } };                                                     /* tiny, big scale */
    int total_bad = 0; double worst = 0;
    for (int c = 0; c < 5; c++) for (int kind = 0; kind < 5; kind++) {
        int W = cfg[c].w, H = cfg[c].h, CW = (W + 1) / 2, CH = (H + 1) / 2;
        uint8_t *Y = malloc(W * H), *U = malloc(CW * CH), *V = malloc(CW * CH);
        fill(Y, W, H, kind, 0); fill(U, CW, CH, kind, 1); fill(V, CW, CH, kind, 2);
        MovieYuv s;
        if (movie_yuv_init(&s, W, H, CW, CH, cfg[c].x0, cfg[c].y0, cfg[c].scale, 960, 544)) { printf("init failed\n"); return 1; }
        uint32_t *scr = calloc(960 * 544, 4), *scr2 = calloc(960 * 544, 4);
        movie_yuv_draw(&s, Y, W, U, CW, V, CW, scr + s.py0 * 960 + s.px0, 960, 0, s.ph);
        movie_yuv_draw_c(&s, Y, W, U, CW, V, CW, scr2 + s.py0 * 960 + s.px0, 960, 0, s.ph);
        int same = !memcmp(scr, scr2, 960 * 544 * 4);
        if (!same) total_bad++;
        float fqw = cfg[c].scale * (float)W, fqh = cfg[c].scale * (float)H, fx1 = cfg[c].x0 + fqw, fy1 = cfg[c].y0 + fqh;
        double qx0 = cfg[c].x0, qy0 = cfg[c].y0, qw = fqw, qh = fqh;
        int cov_bad = 0, hist[8] = { 0 }; int dmax = 0;
        for (int py = 0; py < 544; py++) for (int px = 0; px < 960; px++) {
            double cx = px + 0.5, cy = py + 0.5;
            int in = cx >= qx0 && cx < (double)fx1 && cy >= qy0 && cy < (double)fy1;
            int mine = px >= s.px0 && px < s.px0 + s.pw && py >= s.py0 && py < s.py0 + s.ph;
            if (in != mine) { cov_bad++; continue; }
            if (!in) continue;
            double u = (cx - qx0) / qw, v = (cy - qy0) / qh;
            double y = samp(Y, W, W, H, u, v, 0), uu = samp(U, CW, CW, CH, u, v, 0) - 0.501961, vv = samp(V, CW, CW, CH, u, v, 0) - 0.501961;
            int ref[3] = { un8(y + 1.402 * vv), un8(y - 0.3441 * uu - 0.7141 * vv), un8(y + 1.772 * uu) };
            uint32_t p = scr[py * 960 + px];
            int got[3] = { (int)(p & 255), (int)(p >> 8 & 255), (int)(p >> 16 & 255) };
            for (int k = 0; k < 3; k++) { int d = abs(got[k] - ref[k]); if (d > dmax) dmax = d; hist[d > 7 ? 7 : d]++; }
        }
        double n = hist[0] + hist[1] + hist[2] + hist[3] + hist[4] + hist[5] + hist[6] + hist[7];
        printf("size %dx%d kind %d: %s path = C path: %s; quad %d,%d %dx%d, coverage mismatches %d, max diff %d; exact %.2f%%, 1 off %.2f%%, 2 off %.3f%%, more %.4f%%\n",
               W, H, kind, NEON_NAME, same ? "yes" : "NO", s.px0, s.py0, s.pw, s.ph, cov_bad, dmax, 100 * hist[0] / n, 100 * hist[1] / n, 100 * hist[2] / n,
               100 * (n - hist[0] - hist[1] - hist[2]) / n);
        if (cov_bad || dmax > 2) total_bad++;
        if (dmax > worst) worst = dmax;
        movie_yuv_free(&s); free(Y); free(U); free(V); free(scr); free(scr2);
    }
    /* the glyph quads: an RGBA atlas of random texels, quads at fractional positions and scales, over a random picture
     * (the texel x the colour, then SRC_ALPHA / ONE_MINUS_SRC_ALPHA: FS_TXT) */
    {
        int aw = 256, ah = 256; uint8_t *A = malloc(aw * ah * 4); for (int i = 0; i < aw * ah * 4; i++) A[i] = rnd() & 255;
        uint8_t *Ac[4];
        for (int k = 0; k < 4; k++) { Ac[k] = malloc(aw * ah); for (int i = 0; i < aw * ah; i++) Ac[k][i] = A[i * 4 + k]; }
        int dmax = 0, cov = 0; long n = 0;
        for (int t = 0; t < 200; t++) {
            uint32_t *scr = malloc(960 * 544 * 4); for (int i = 0; i < 960 * 544; i++) scr[i] = 0xff000000u | (rnd() & 0xffffff);
            uint32_t *orig = malloc(960 * 544 * 4); memcpy(orig, scr, 960 * 544 * 4);
            float gw = 4 + rnd() % 30, gh = 6 + rnd() % 30, sc = 1.2142857f, x0 = (rnd() % 9000) / 10.0f, y0 = (rnd() % 5000) / 10.0f;
            float gx = rnd() % 220, gy = rnd() % 220;
            uint32_t col = 0xff000000u * 0 | (uint32_t)(rnd() & 255) | (uint32_t)(rnd() & 255) << 8 | (uint32_t)(rnd() & 255) << 16 | (uint32_t)(rnd() & 255) << 24;
            float X1 = x0 + gw * sc, Y1 = y0 + gh * sc, u0 = gx / aw, v0 = gy / ah, u1 = (gx + gw) / aw, v1 = (gy + gh) / ah;
            movie_txt_quad(scr, 960, 960, 544, A, aw, ah, x0, y0, X1, Y1, u0, v0, u1, v1, col);
            for (int py = 0; py < 544; py++) for (int px = 0; px < 960; px++) {
                double cx = px + 0.5, cy = py + 0.5;
                int in = cx >= x0 && cx < X1 && cy >= y0 && cy < Y1;
                uint32_t q = orig[py * 960 + px], p = scr[py * 960 + px];
                if (!in) { if (p != q) cov++; continue; }
                double u = u0 + (cx - x0) / (X1 - x0) * (u1 - u0), v = v0 + (cy - y0) / (Y1 - y0) * (v1 - v0);
                double ta = samp(Ac[3], aw, aw, ah, u, v, 1), al = ta * ((col >> 24) / 255.0);
                for (int k = 0; k < 3; k++) {
                    double src = samp(Ac[k], aw, aw, ah, u, v, 1) * (((col >> (8 * k)) & 255) / 255.0), dst = ((q >> (8 * k)) & 255) / 255.0;
                    int ref = un8(src * al + dst * (1 - al)), got = (int)(p >> (8 * k) & 255), d = abs(got - ref);
                    if (d > dmax) dmax = d;
                    n++;
                }
            }
            free(scr); free(orig);
        }
        printf("glyph quads: 200 quads, %ld channels, pixels changed outside the quads %d, max diff %d\n", n, cov, dmax);
        if (cov || dmax > 2) total_bad++;
    }
    /* host timing of a movie-sized frame (indicative only: not the Vita) */
    {
        int W = 640, H = 448; uint8_t *Y = malloc(W * H), *U = malloc(320 * 224), *V = malloc(320 * 224);
        fill(Y, W, H, 0, 0); fill(U, 320, 224, 0, 1); fill(V, 320, 224, 0, 2);
        MovieYuv s; movie_yuv_init(&s, W, H, 320, 224, cfg[0].x0, 0, cfg[0].scale, 960, 544);
        uint32_t *scr = calloc(960 * 544, 4);
        struct timespec a, b; clock_gettime(CLOCK_MONOTONIC, &a);
        for (int i = 0; i < 200; i++) movie_yuv_draw(&s, Y, W, U, 320, V, 320, scr + s.px0, 960, 0, s.ph);
        clock_gettime(CLOCK_MONOTONIC, &b);
        printf("host: %.2f ms a frame (%dx%d pixels)\n", ((b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) / 1e6) / 200, s.pw, s.ph);
    }
    printf("%s (largest difference %d)\n", total_bad ? "FAIL" : "PASS", (int)worst);
    return total_bad != 0;
}
