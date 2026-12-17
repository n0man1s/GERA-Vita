/* The movie picture drawn in software (see movie_yuv.h). Original GERA code. */
#include "movie/movie_yuv.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <stdint.h>
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#define MY_NEON 1
#endif

/* the colour factors beyond the integer part, Q15: R = Y + V + 0.402 V, G = Y - 0.3441 U - 0.7141 V,
 * B = Y + U + 0.772 U */
#define KRV 13173 /* 0.402  x 32768 */
#define KGU 11276 /* 0.3441 x 32768 */
#define KGV 23400 /* 0.7141 x 32768 */
#define KBU 25297 /* 0.772  x 32768 */

/* GL_LINEAR / CLAMP_TO_EDGE along one axis: the texel coordinate t = u n - 0.5 at each pixel centre, u = (c - a) / len
 * (the quad's texture coordinate, linear across it); the left / top texel and the other's weight in 1/256 */
static void axis(int n, float a, float len, int p0, int np, int16_t *idx, uint8_t *w) {
    for (int k = 0; k < np; k++) {
        double u = ((double)(p0 + k) + 0.5 - (double)a) / (double)len;
        double t = u * n - 0.5, f0 = floor(t);
        int i = (int)f0, wi = (int)lrint((t - f0) * 256.0);
        if (wi == 256) {
            i++;
            wi = 0;
        } /* (rounded up to the next texel) */
        if (i < 0) {
            i = 0;
            wi = 0;
        } /* before the first texel's centre: the edge texel */
        if (i >= n - 1) {
            i = n - 1;
            wi = 0;
        } /* past the last one's */
        idx[k] = (int16_t)i;
        w[k] = (uint8_t)wi;
    }
}
/* (NEON) the 8-column blocks of an axis: the 16 source bytes from base hold every left and right texel of the block */
static void blocks(int nsrc, int np, const int16_t *idx, const uint8_t *w, int16_t *base, uint8_t *tab, uint8_t *ok) {
    for (int b = 0; b * 8 + 8 <= np; b++) {
        int k0 = b * 8, lo = idx[k0], good = 1;
        for (int j = 0; j < 8; j++) {
            int i = idx[k0 + j], r = i < nsrc - 1 ? i + 1 : i;
            if (i - lo < 0 || r - lo > 15) good = 0;
            tab[b * 24 + j] = (uint8_t)(i - lo);
            tab[b * 24 + 8 + j] = (uint8_t)(r - lo);
            tab[b * 24 + 16 + j] = w[k0 + j];
        }
        base[b] = (int16_t)lo;
        ok[b] = (uint8_t)(good && lo + 16 <= nsrc);
    }
}
int movie_yuv_init(MovieYuv *s, int sw, int sh, int cw, int ch, float x0, float y0, float scale, int scr_w, int scr_h) {
    memset(s, 0, sizeof *s);
    s->sw = sw;
    s->sh = sh;
    s->cw = cw;
    s->ch = ch;
    float qw = scale * (float)sw, qh = scale * (float)sh, x1 = x0 + qw, y1 = y0 + qh;
    /* the pixels whose centre is inside the quad: c + 0.5 in [x0, x1) */
    int a = (int)ceilf(x0 - 0.5f), b = (int)ceilf(x1 - 0.5f), c = (int)ceilf(y0 - 0.5f), d = (int)ceilf(y1 - 0.5f);
    if (a < 0) a = 0;
    if (c < 0) c = 0;
    if (b > scr_w) b = scr_w;
    if (d > scr_h) d = scr_h;
    s->px0 = a;
    s->py0 = c;
    s->pw = b - a;
    s->ph = d - c;
    if (s->pw <= 0 || s->ph <= 0 || sw < 1 || sh < 1 || cw < 1 || ch < 1) return -1;
    s->nb = s->pw / 8;
    s->yx = malloc(s->pw * 2);
    s->cx = malloc(s->pw * 2);
    s->yxw = malloc(s->pw);
    s->cxw = malloc(s->pw);
    s->yy = malloc(s->ph * 2);
    s->cy = malloc(s->ph * 2);
    s->yyw = malloc(s->ph);
    s->cyw = malloc(s->ph);
    s->ybase = malloc(s->nb * 2 + 2);
    s->cbase = malloc(s->nb * 2 + 2);
    s->ytab = malloc(s->nb * 24 + 1);
    s->ctab = malloc(s->nb * 24 + 1);
    s->yok = malloc(s->nb + 1);
    s->cok = malloc(s->nb + 1);
    for (int k = 0; k < 6; k++) {
        s->h[k] = malloc(s->pw * 2 + 32);
        s->hrow[k] = -1;
    }
    int bad = !s->yx || !s->cx || !s->yxw || !s->cxw || !s->yy || !s->cy || !s->yyw || !s->cyw || !s->ybase ||
              !s->cbase || !s->ytab || !s->ctab || !s->yok || !s->cok;
    for (int k = 0; k < 6; k++) bad |= !s->h[k];
    if (bad) {
        movie_yuv_free(s);
        return -1;
    }
    axis(sw, x0, qw, a, s->pw, s->yx, s->yxw);
    axis(cw, x0, qw, a, s->pw, s->cx, s->cxw);
    axis(sh, y0, qh, c, s->ph, s->yy, s->yyw);
    axis(ch, y0, qh, c, s->ph, s->cy, s->cyw);
    blocks(sw, s->pw, s->yx, s->yxw, s->ybase, s->ytab, s->yok);
    blocks(cw, s->pw, s->cx, s->cxw, s->cbase, s->ctab, s->cok);
    return 0;
}
void movie_yuv_free(MovieYuv *s) {
    free(s->yx);
    free(s->cx);
    free(s->yxw);
    free(s->cxw);
    free(s->yy);
    free(s->cy);
    free(s->yyw);
    free(s->cyw);
    free(s->ybase);
    free(s->cbase);
    free(s->ytab);
    free(s->ctab);
    free(s->yok);
    free(s->cok);
    for (int k = 0; k < 6; k++) free(s->h[k]);
    memset(s, 0, sizeof *s);
}
/* the horizontal filter of column k: (a (256 - w) + b w + 8) >> 4, in 1/16 (0 .. 4080) */
static inline uint16_t hscale_pixel(const uint8_t *src, int i, int last, int f) {
    int j = i < last ? i + 1 : i;
    return (uint16_t)((src[i] * (256 - f) + src[j] * f + 8) >> 4);
}
static void hrow_c(const MovieYuv *s, const uint8_t *src, const int16_t *idx, const uint8_t *w, int last, int k0,
                   uint16_t *out) {
    for (int k = k0; k < s->pw; k++) out[k] = hscale_pixel(src, idx[k], last, w[k]);
}
static void hscale_row(const MovieYuv *s, const uint8_t *src, const int16_t *idx, const uint8_t *w, int nsrc,
                       const int16_t *base, const uint8_t *tab, const uint8_t *ok, uint16_t *out, int neon) {
    int k = 0;
#ifdef MY_NEON
    if (neon) {
        const int pf = neon > 1; /* (MY_OPT) the source row prefetched ahead */
        for (int b = 0; b < s->nb; b++, k += 8) {
            if (pf && !(b & 3)) __builtin_prefetch(src + base[b] + 96); /* (a hint only: no effect on the values) */
            if (!ok[b]) {
                for (int j = 0; j < 8; j++) out[k + j] = hscale_pixel(src, idx[k + j], nsrc - 1, w[k + j]);
                continue;
            }
            uint8x16_t q = vld1q_u8(src + base[b]);
            uint8x8x2_t t = { { vget_low_u8(q), vget_high_u8(q) } };
            const uint8_t *tb = tab + b * 24;
            uint8x8_t L = vtbl2_u8(t, vld1_u8(tb)), R = vtbl2_u8(t, vld1_u8(tb + 8)), W = vld1_u8(tb + 16);
            /* a 256 + b w - a w (exact in 16 bits: the result is <= 65280) */
            uint16x8_t acc = vshll_n_u8(L, 8);
            acc = vmlal_u8(acc, R, W);
            acc = vmlsl_u8(acc, L, W);
            vst1q_u16(out + k, vrshrq_n_u16(acc, 4)); /* (+ 8) >> 4 */
        }
    }
#else
    (void)base;
    (void)tab;
    (void)ok;
    (void)neon;
#endif
    hrow_c(s, src, idx, w, nsrc - 1, k, out);
}
/* the cached filtered row r of a plane (slots k, k + 1) */
static const uint16_t *row(MovieYuv *s, int k, const uint8_t *P, int lp, int r, int y, int neon) {
    if (s->hrow[k] == r) return s->h[k];
    if (s->hrow[k + 1] == r) return s->h[k + 1];
    int slot = s->hrow[k] < s->hrow[k + 1] ? k : k + 1; /* rows only go down: replace the older */
    if (y)
        hscale_row(s, P + (ptrdiff_t)r * lp, s->yx, s->yxw, s->sw, s->ybase, s->ytab, s->yok, s->h[slot], neon);
    else
        hscale_row(s, P + (ptrdiff_t)r * lp, s->cx, s->cxw, s->cw, s->cbase, s->ctab, s->cok, s->h[slot], neon);
    s->hrow[slot] = r;
    return s->h[slot];
}
/* NEON's vqrdmulh: sat16((2 a b + 2^15) >> 16) */
static inline int qrdmulh(int a, int b) {
    int v = (2 * a * b + 32768) >> 16;
    return v > 32767 ? 32767 : v < -32768 ? -32768 : v;
}
/* vqrshrun_n_s16(x, 4) */
static inline uint32_t round_shift4_sat_u8(int x) {
    x = (x + 8) >> 4;
    return x < 0 ? 0u : x > 255 ? 255u : (uint32_t)x;
}
static inline uint32_t yuv_pixel(const uint16_t *y0, const uint16_t *y1, const uint16_t *u0, const uint16_t *u1,
                                 const uint16_t *v0, const uint16_t *v1, int k, int fy, int fc) {
    int yv = y0[k] + qrdmulh(y1[k] - y0[k], fy);
    int uv = u0[k] + qrdmulh(u1[k] - u0[k], fc) - 2048;
    int vv = v0[k] + qrdmulh(v1[k] - v0[k], fc) - 2048;
    int R = yv + vv + qrdmulh(vv, KRV), G = yv - qrdmulh(uv, KGU) - qrdmulh(vv, KGV), B = yv + uv + qrdmulh(uv, KBU);
    return round_shift4_sat_u8(R) | round_shift4_sat_u8(G) << 8 | round_shift4_sat_u8(B) << 16 | 0xff000000u;
}
/* neon: 0 the C path, 1 the first NEON path, 2 MY_OPT: the same NEON operations with the colour factors in
 * vectors set once (vqrdmulhq_s16 by a vector of k = vqrdmulhq_n_s16 by k, lane for lane), the row's first pixels up
 * to a 32-byte boundary of the destination by the C maths (which gives the NEON path's bytes) so each 8-pixel store
 * is a whole aligned 32 bytes, and the source rows prefetched (hrow). The lanes are independent, so where a block
 * starts changes no pixel. */
static void draw(MovieYuv *s, const uint8_t *Y, int ly, const uint8_t *U, int lu, const uint8_t *V, int lv,
                 uint32_t *dst, int pitch, int r0, int r1, int neon) {
    for (int k = 0; k < 6; k++) s->hrow[k] = -1;
    if (r0 < 0) r0 = 0;
    if (r1 > s->ph) r1 = s->ph;
    for (int r = r0; r < r1; r++) {
        int ty = s->yy[r], tc = s->cy[r];
        int fy = s->yyw[r] * 128, fc = s->cyw[r] * 128; /* Q15 weights of the lower row (<= 32640) */
        int ty1 = ty < s->sh - 1 ? ty + 1 : ty, tc1 = tc < s->ch - 1 ? tc + 1 : tc;
        const uint16_t *y0 = row(s, 0, Y, ly, ty, 1, neon), *y1 = row(s, 0, Y, ly, ty1, 1, neon);
        const uint16_t *u0 = row(s, 2, U, lu, tc, 0, neon), *u1 = row(s, 2, U, lu, tc1, 0, neon);
        const uint16_t *v0 = row(s, 4, V, lv, tc, 0, neon), *v1 = row(s, 4, V, lv, tc1, 0, neon);
        uint32_t *o = dst + (size_t)(r - r0) * pitch;
        int k = 0;
#ifdef MY_NEON
        if (neon > 1 && !((uintptr_t)o & 3)) { /* (a word-aligned row: always, from movie.c) */
            const int pw = s->pw;
            int ka = (int)(((32u - ((uintptr_t)o & 31u)) & 31u) >> 2); /* (o: 4-byte aligned words) */
            if (ka > pw) ka = pw;
            for (; k < ka; k++) o[k] = yuv_pixel(y0, y1, u0, u1, v0, v1, k, fy, fc);
            const int16x8_t FY = vdupq_n_s16((int16_t)fy), FC = vdupq_n_s16((int16_t)fc), C128 = vdupq_n_s16(2048);
            const int16x8_t QRV = vdupq_n_s16(KRV), QGU = vdupq_n_s16(KGU), QGV = vdupq_n_s16(KGV),
                            QBU = vdupq_n_s16(KBU);
            uint8x8x4_t px;
            px.val[3] = vdup_n_u8(255);
            for (; k + 8 <= pw; k += 8) {
                int16x8_t a = vreinterpretq_s16_u16(vld1q_u16(y0 + k)), b = vreinterpretq_s16_u16(vld1q_u16(y1 + k));
                int16x8_t yv = vaddq_s16(a, vqrdmulhq_s16(vsubq_s16(b, a), FY));
                a = vreinterpretq_s16_u16(vld1q_u16(u0 + k));
                b = vreinterpretq_s16_u16(vld1q_u16(u1 + k));
                int16x8_t uv = vsubq_s16(vaddq_s16(a, vqrdmulhq_s16(vsubq_s16(b, a), FC)), C128);
                a = vreinterpretq_s16_u16(vld1q_u16(v0 + k));
                b = vreinterpretq_s16_u16(vld1q_u16(v1 + k));
                int16x8_t vv = vsubq_s16(vaddq_s16(a, vqrdmulhq_s16(vsubq_s16(b, a), FC)), C128);
                int16x8_t R = vaddq_s16(vaddq_s16(yv, vv), vqrdmulhq_s16(vv, QRV));
                int16x8_t G = vsubq_s16(vsubq_s16(yv, vqrdmulhq_s16(uv, QGU)), vqrdmulhq_s16(vv, QGV));
                int16x8_t B = vaddq_s16(vaddq_s16(yv, uv), vqrdmulhq_s16(uv, QBU));
                px.val[0] = vqrshrun_n_s16(R, 4);
                px.val[1] = vqrshrun_n_s16(G, 4);
                px.val[2] = vqrshrun_n_s16(B, 4);
                vst4_u8((uint8_t *)__builtin_assume_aligned(o + k, 32), px);
            }
        } else if (neon) {
            int16x8_t FY = vdupq_n_s16((int16_t)fy), FC = vdupq_n_s16((int16_t)fc), C128 = vdupq_n_s16(2048);
            uint8x8x4_t px;
            px.val[3] = vdup_n_u8(255);
            for (; k + 8 <= s->pw; k += 8) {
                int16x8_t a = vreinterpretq_s16_u16(vld1q_u16(y0 + k)), b = vreinterpretq_s16_u16(vld1q_u16(y1 + k));
                int16x8_t yv = vaddq_s16(a, vqrdmulhq_s16(vsubq_s16(b, a), FY));
                a = vreinterpretq_s16_u16(vld1q_u16(u0 + k));
                b = vreinterpretq_s16_u16(vld1q_u16(u1 + k));
                int16x8_t uv = vsubq_s16(vaddq_s16(a, vqrdmulhq_s16(vsubq_s16(b, a), FC)), C128);
                a = vreinterpretq_s16_u16(vld1q_u16(v0 + k));
                b = vreinterpretq_s16_u16(vld1q_u16(v1 + k));
                int16x8_t vv = vsubq_s16(vaddq_s16(a, vqrdmulhq_s16(vsubq_s16(b, a), FC)), C128);
                int16x8_t R = vaddq_s16(vaddq_s16(yv, vv), vqrdmulhq_n_s16(vv, KRV));
                int16x8_t G = vsubq_s16(vsubq_s16(yv, vqrdmulhq_n_s16(uv, KGU)), vqrdmulhq_n_s16(vv, KGV));
                int16x8_t B = vaddq_s16(vaddq_s16(yv, uv), vqrdmulhq_n_s16(uv, KBU));
                px.val[0] = vqrshrun_n_s16(R, 4);
                px.val[1] = vqrshrun_n_s16(G, 4);
                px.val[2] = vqrshrun_n_s16(B, 4);
                vst4_u8((uint8_t *)(o + k), px);
            }
        }
#endif
        for (; k < s->pw; k++) o[k] = yuv_pixel(y0, y1, u0, u1, v0, v1, k, fy, fc);
    }
}
void movie_yuv_draw(MovieYuv *s, const uint8_t *Y, int ly, const uint8_t *U, int lu, const uint8_t *V, int lv,
                    uint32_t *dst, int pitch, int r0, int r1) {
    draw(s, Y, ly, U, lu, V, lv, dst, pitch, r0, r1, 1);
}
void movie_yuv_draw_opt(MovieYuv *s, const uint8_t *Y, int ly, const uint8_t *U, int lu, const uint8_t *V, int lv,
                        uint32_t *dst, int pitch, int r0, int r1) {
#ifdef MY_NEON
    draw(s, Y, ly, U, lu, V, lv, dst, pitch, r0, r1, 2);
#else
    draw(s, Y, ly, U, lu, V, lv, dst, pitch, r0, r1, 0);
#endif
}
void movie_yuv_draw_c(MovieYuv *s, const uint8_t *Y, int ly, const uint8_t *U, int lu, const uint8_t *V, int lv,
                      uint32_t *dst, int pitch, int r0, int r1) {
    draw(s, Y, ly, U, lu, V, lv, dst, pitch, r0, r1, 0);
}

/* GL_LINEAR / GL_REPEAT on the RGBA8 atlas at (u, v) (0..1), each channel in 1/255 x 1/256 units (0 .. 65280) */
static void atlas_at(const uint8_t *A, int aw, int ah, float u, float v, int out[4]) {
    double tx = (double)u * aw - 0.5, ty = (double)v * ah - 0.5, fx0 = floor(tx), fy0 = floor(ty);
    int ix = (int)fx0, iy = (int)fy0, wx = (int)lrint((tx - fx0) * 256.0), wy = (int)lrint((ty - fy0) * 256.0);
    if (wx == 256) {
        ix++;
        wx = 0;
    }
    if (wy == 256) {
        iy++;
        wy = 0;
    }
    int x0 = ((ix % aw) + aw) % aw, x1 = (((ix + 1) % aw) + aw) % aw, y0 = ((iy % ah) + ah) % ah,
        y1 = (((iy + 1) % ah) + ah) % ah;
    const uint8_t *p00 = A + (size_t)(y0 * aw + x0) * 4, *p01 = A + (size_t)(y0 * aw + x1) * 4,
                  *p10 = A + (size_t)(y1 * aw + x0) * 4, *p11 = A + (size_t)(y1 * aw + x1) * 4;
    for (int k = 0; k < 4; k++) {
        int a = p00[k] * (256 - wx) + p01[k] * wx, b = p10[k] * (256 - wx) + p11[k] * wx;
        out[k] = (a * (256 - wy) + b * wy + 128) >> 8;
    }
}
void movie_txt_quad(uint32_t *scr, int pitch, int sw, int sh, const uint8_t *atlas, int aw, int ah, float x0, float y0,
                    float x1, float y1, float u0, float v0, float u1, float v1, uint32_t col) {
    if (!(x1 > x0) || !(y1 > y0)) return;
    int a = (int)ceilf(x0 - 0.5f), b = (int)ceilf(x1 - 0.5f), c = (int)ceilf(y0 - 0.5f), d = (int)ceilf(y1 - 0.5f);
    if (a < 0) a = 0;
    if (c < 0) c = 0;
    if (b > sw) b = sw;
    if (d > sh) d = sh;
    int cr = col & 0xff, cg = col >> 8 & 0xff, cb = col >> 16 & 0xff, ca = col >> 24 & 0xff;
    for (int y = c; y < d; y++) {
        float v = v0 + ((float)y + 0.5f - y0) / (y1 - y0) * (v1 - v0);
        uint32_t *o = scr + (size_t)y * pitch;
        for (int x = a; x < b; x++) {
            float u = u0 + ((float)x + 0.5f - x0) / (x1 - x0) * (u1 - u0);
            /* the texel, 0 .. 65280 a channel */
            int t[4];
            atlas_at(atlas, aw, ah, u, v, t);
            int al = (t[3] * ca + 32767) / 65535; /* x the colour's alpha: 0 .. 255 (rounded) */
            if (!al) continue;
            uint32_t p = o[x];
            int pr = p & 0xff, pg = p >> 8 & 0xff, pb = p >> 16 & 0xff;
            /* texel x colour kept unrounded into the blend: (t c / 65535) al + dst (255 - al), over 255 */
            const int64_t D = 65535LL * 255;
            pr = (int)(((int64_t)t[0] * cr * al + (int64_t)pr * (255 - al) * 65535 + D / 2) / D);
            pg = (int)(((int64_t)t[1] * cg * al + (int64_t)pg * (255 - al) * 65535 + D / 2) / D);
            pb = (int)(((int64_t)t[2] * cb * al + (int64_t)pb * (255 - al) * 65535 + D / 2) / D);
            o[x] = (uint32_t)pr | (uint32_t)pg << 8 | (uint32_t)pb << 16 | 0xff000000u;
        }
    }
}

/* the glyph quads as ops recorded once per subtitle row and applied each frame: the same bytes as
 * movie_txt_quad. Everything that does not depend on the screen pixel (the texture coordinate, the atlas sample, the
 * texel x the colour, the alpha) is worked out at the record. movie_txt_quad's channel is
 *   out = (A + p k) / D,  A = ta al + D / 2,  k = (255 - al) 65535,  D = 255 x 65535 (ta = texel x colour, p the
 * screen's). With q0 = A / D and A % D = 65535 a + b (a < 255, b < 65535): A + p k - q0 D = 65535 (a + p (255 - al)) +
 * b, and since b / 65535 < 1 and a + p (255 - al) is an integer, out = q0 + (a + p (255 - al)) / 255 exactly: 32-bit
 * maths, a division by a constant. Ops keep the quads' order and each quad's row-major order, so a pixel under two
 * quads is blended twice in the same order. */
#define TXT_D (65535LL * 255)
int movie_txt_ops(MovieTxtOps *o, int pitch, int sw, int sh, const uint8_t *atlas, int aw, int ah, float x0, float y0,
                  float x1, float y1, float u0, float v0, float u1, float v1, uint32_t col) {
    if (!(x1 > x0) || !(y1 > y0)) return 0;
    int a = (int)ceilf(x0 - 0.5f), b = (int)ceilf(x1 - 0.5f), c = (int)ceilf(y0 - 0.5f), d = (int)ceilf(y1 - 0.5f);
    if (a < 0) a = 0;
    if (c < 0) c = 0;
    if (b > sw) b = sw;
    if (d > sh) d = sh;
    int cc[3] = { col & 0xff, col >> 8 & 0xff, col >> 16 & 0xff }, ca = col >> 24 & 0xff;
    for (int y = c; y < d; y++) {
        float v = v0 + ((float)y + 0.5f - y0) / (y1 - y0) * (v1 - v0);
        for (int x = a; x < b; x++) {
            float u = u0 + ((float)x + 0.5f - x0) / (x1 - x0) * (u1 - u0);
            int t[4];
            atlas_at(atlas, aw, ah, u, v, t);
            int al = (t[3] * ca + 32767) / 65535;
            if (!al) continue;
            if (o->n == o->cap) {
                int nc = o->cap ? o->cap * 2 : 4096;
                MovieTxtOp *np = realloc(o->op, (size_t)nc * sizeof *np);
                if (!np) return -1;
                o->op = np;
                o->cap = nc;
            }
            MovieTxtOp *op = &o->op[o->n++];
            op->off = y * pitch + x;
            op->w = (uint8_t)(255 - al);
            for (int k = 0; k < 3; k++) {
                int64_t A = (int64_t)t[k] * cc[k] * al + TXT_D / 2;
                op->q0[k] = (uint8_t)(A / TXT_D);
                op->a[k] = (uint8_t)(A % TXT_D / 65535);
            }
        }
    }
    return 0;
}
void movie_txt_apply(const MovieTxtOps *o, uint32_t *buf, int32_t base) {
    for (int i = 0; i < o->n; i++) {
        const MovieTxtOp *op = &o->op[i];
        uint32_t *px = buf + (op->off - base), p = *px, w = op->w;
        uint32_t r = op->q0[0] + (op->a[0] + (p & 0xff) * w) / 255;
        uint32_t g = op->q0[1] + (op->a[1] + (p >> 8 & 0xff) * w) / 255;
        uint32_t bl = op->q0[2] + (op->a[2] + (p >> 16 & 0xff) * w) / 255;
        *px = r | g << 8 | bl << 16 | 0xff000000u;
    }
}
void movie_txt_ops_free(MovieTxtOps *o) {
    free(o->op);
    o->op = NULL;
    o->n = o->cap = 0;
}
