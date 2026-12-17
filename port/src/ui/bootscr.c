/* The shader-caching screen's picture (see bootscr.h). Original GERA code. */
#include "ui/bootscr.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#include "../../third_party/stb/stb_truetype.h"
#pragma GCC diagnostic pop

#include "ui/bootscr_layout.h"

typedef struct {
    int w, h;
    uint8_t *px;
} Img; /* RGBA8 */

static void dxt_block(const uint8_t *b, int fmt, uint8_t out[16][4]) { /* DXT1 / 3 / 5, as tools/apthost.c */
    const uint8_t *c = b + (fmt == SHPX_DXT1 ? 0 : 8);
    uint16_t c0 = (uint16_t)(c[0] | c[1] << 8), c1 = (uint16_t)(c[2] | c[3] << 8);
    uint8_t pal[4][4];
    for (int i = 0; i < 2; i++) {
        uint16_t v = i ? c1 : c0;
        pal[i][0] = (uint8_t)((v >> 11) * 255 / 31);
        pal[i][1] = (uint8_t)((v >> 5 & 63) * 255 / 63);
        pal[i][2] = (uint8_t)((v & 31) * 255 / 31);
        pal[i][3] = 255;
    }
    if (c0 > c1 || fmt != SHPX_DXT1) {
        for (int k = 0; k < 3; k++) {
            pal[2][k] = (uint8_t)((2 * pal[0][k] + pal[1][k]) / 3);
            pal[3][k] = (uint8_t)((pal[0][k] + 2 * pal[1][k]) / 3);
        }
        pal[2][3] = pal[3][3] = 255;
    } else {
        for (int k = 0; k < 3; k++) {
            pal[2][k] = (uint8_t)((pal[0][k] + pal[1][k]) / 2);
            pal[3][k] = 0;
        }
        pal[2][3] = 255;
        pal[3][3] = 0;
    }
    uint32_t idx = c[4] | c[5] << 8 | c[6] << 16 | (uint32_t)c[7] << 24;
    for (int i = 0; i < 16; i++) memcpy(out[i], pal[idx >> (2 * i) & 3], 4);
    if (fmt == SHPX_DXT3)
        for (int i = 0; i < 16; i++) out[i][3] = (uint8_t)((b[i / 2] >> (4 * (i & 1)) & 15) * 17);
    if (fmt == SHPX_DXT5) {
        uint8_t ap[8];
        ap[0] = b[0];
        ap[1] = b[1];
        if (b[0] > b[1])
            for (int i = 1; i < 7; i++) ap[i + 1] = (uint8_t)(((7 - i) * b[0] + i * b[1]) / 7);
        else {
            for (int i = 1; i < 5; i++) ap[i + 1] = (uint8_t)(((5 - i) * b[0] + i * b[1]) / 5);
            ap[6] = 0;
            ap[7] = 255;
        }
        uint64_t bits = 0;
        for (int i = 0; i < 6; i++) bits |= (uint64_t)b[2 + i] << (8 * i);
        for (int i = 0; i < 16; i++) out[i][3] = ap[bits >> (3 * i) & 7];
    }
}
static int img_rgba(Img *d, const ShpxImage *s) { /* the top level as RGBA8 */
    d->w = s->width;
    d->h = s->height;
    d->px = malloc((size_t)d->w * d->h * 4);
    if (!d->px) return -1;
    if (!s->compressed) {
        memcpy(d->px, s->pixels + s->level_off[0], (size_t)d->w * d->h * 4);
        return 0;
    }
    int bs = s->type == SHPX_DXT1 ? 8 : 16, bw = (d->w + 3) / 4;
    for (int by = 0; by < (d->h + 3) / 4; by++)
        for (int bx = 0; bx < bw; bx++) {
            uint8_t o[16][4];
            dxt_block(s->pixels + s->level_off[0] + (size_t)(by * bw + bx) * bs, s->type, o);
            for (int i = 0; i < 16; i++) {
                int x = bx * 4 + (i & 3), y = by * 4 + i / 4;
                if (x < d->w && y < d->h) memcpy(d->px + ((size_t)y * d->w + x) * 4, o[i], 4);
            }
        }
    return 0;
}
/* GL_LINEAR, clamped (s, r: texel coordinates - 0.5; no floorf: the Vita's is a library call) */
static inline void sample(const Img *t, float s, float r, float o[4]) {
    int x0 = (int)(s + 4096.0f) - 4096, y0 = (int)(r + 4096.0f) - 4096;
    float fx = s - (float)x0, fy = r - (float)y0;
    int xa = x0 < 0 ? 0 : x0 >= t->w ? t->w - 1 : x0, xb = x0 + 1 < 0 ? 0 : x0 + 1 >= t->w ? t->w - 1 : x0 + 1;
    int ya = y0 < 0 ? 0 : y0 >= t->h ? t->h - 1 : y0, yb = y0 + 1 < 0 ? 0 : y0 + 1 >= t->h ? t->h - 1 : y0 + 1;
    const uint8_t *a = t->px + ((size_t)ya * t->w + xa) * 4, *b = t->px + ((size_t)ya * t->w + xb) * 4;
    const uint8_t *c = t->px + ((size_t)yb * t->w + xa) * 4, *d = t->px + ((size_t)yb * t->w + xb) * 4;
    for (int k = 0; k < 4; k++) {
        float top = a[k] + (b[k] - a[k]) * fx, bot = c[k] + (d[k] - c[k]) * fx;
        o[k] = (top + (bot - top) * fy) * (1.0f / 255.0f);
    }
}
static inline float min_f(float a, float b) {
    return a < b ? a : b;
}
static inline float max_f(float a, float b) {
    return a > b ? a : b;
}
/* textured, vertex-coloured triangles, SRC_ALPHA / ONE_MINUS_SRC_ALPHA, onto a float picture. The barycentric weights,
 * texture coordinates and colours are linear in x and y: set up once per triangle, stepped per pixel. */
static void raster(float *fb, const Img *t, const float (*xyuv)[4], const unsigned char (*rgba)[4], int nv) {
    for (int i = 0; i + 2 < nv; i += 3) {
        const float *v[3] = { xyuv[i], xyuv[i + 1], xyuv[i + 2] };
        const unsigned char *c[3] = { rgba[i], rgba[i + 1], rgba[i + 2] };
        float area = (v[1][0] - v[0][0]) * (v[2][1] - v[0][1]) - (v[2][0] - v[0][0]) * (v[1][1] - v[0][1]);
        if (area < 1e-6f && area > -1e-6f) continue;
        float ia = 1.0f / area;
        /* w0 = ((x1 - px)(y2 - py) - (x2 - px)(y1 - py)) / area, w1 likewise: w = A px + B py + C */
        float A0 = (v[1][1] - v[2][1]) * ia, B0 = (v[2][0] - v[1][0]) * ia,
              C0 = (v[1][0] * v[2][1] - v[2][0] * v[1][1]) * ia;
        float A1 = (v[2][1] - v[0][1]) * ia, B1 = (v[0][0] - v[2][0]) * ia,
              C1 = (v[2][0] * v[0][1] - v[0][0] * v[2][1]) * ia;
        /* a value q linear in the weights: q0 w0 + q1 w1 + q2 (1 - w0 - w1) */
        float q[6][3]; /* per value: dA, dB, dC (u, v, r, g, b, a) */
        for (int k = 0; k < 6; k++) {
            float q0, q1, q2;
            if (k < 2) {
                q0 = v[0][2 + k];
                q1 = v[1][2 + k];
                q2 = v[2][2 + k];
            } else {
                q0 = c[0][k - 2] * (1.0f / 255.0f);
                q1 = c[1][k - 2] * (1.0f / 255.0f);
                q2 = c[2][k - 2] * (1.0f / 255.0f);
            }
            q[k][0] = (q0 - q2) * A0 + (q1 - q2) * A1;
            q[k][1] = (q0 - q2) * B0 + (q1 - q2) * B1;
            q[k][2] = (q0 - q2) * C0 + (q1 - q2) * C1 + q2;
        }
        if (t)
            for (int k = 0; k < 3; k++) {
                q[0][k] *= (float)t->w;
                q[1][k] *= (float)t->h;
            } /* (u, v in texels) */
        q[0][2] -= t ? 0.5f : 0.0f;
        q[1][2] -= t ? 0.5f : 0.0f;
        float x0 = min_f(v[0][0], min_f(v[1][0], v[2][0])), x1 = max_f(v[0][0], max_f(v[1][0], v[2][0]));
        float y0 = min_f(v[0][1], min_f(v[1][1], v[2][1])), y1 = max_f(v[0][1], max_f(v[1][1], v[2][1]));
        int ya = y0 < 0 ? 0 : (int)y0, yb = y1 > BS_H - 1 ? BS_H - 1 : (int)y1 + 1;
        int xa = x0 < 0 ? 0 : (int)x0, xb = x1 > BS_W - 1 ? BS_W - 1 : (int)x1 + 1;
        for (int y = ya; y <= yb; y++) {
            float py = y + 0.5f, px = xa + 0.5f;
            float w0 = A0 * px + B0 * py + C0, w1 = A1 * px + B1 * py + C1;
            float val[6];
            for (int k = 0; k < 6; k++) val[k] = q[k][0] * px + q[k][1] * py + q[k][2];
            float *o = fb + ((size_t)y * BS_W + xa) * 3;
            for (int x = xa; x <= xb; x++, o += 3) {
                float w2 = 1.0f - w0 - w1;
                if (w0 >= 0 && w1 >= 0 && w2 >= 0) {
                    float col[4] = { val[2], val[3], val[4], val[5] };
                    if (t) {
                        float s[4];
                        sample(t, val[0], val[1], s);
                        for (int k = 0; k < 4; k++) col[k] *= s[k];
                    }
                    float a = col[3] < 0 ? 0 : col[3] > 1 ? 1 : col[3];
                    if (a > 0)
                        for (int k = 0; k < 3; k++) {
                            float cc = col[k] < 0 ? 0 : col[k] > 1 ? 1 : col[k];
                            o[k] = o[k] * (1 - a) + cc * a;
                        }
                }
                w0 += A0;
                w1 += A1;
                for (int k = 0; k < 6; k++) val[k] += q[k][0];
            }
        }
    }
}
/* one line of text, centred on cx, its baseline at y, px pixels (the em), colour rgb: blended into fb (float RGB), or
 * into ov (RGBA8, an overlay: the colour, alpha the coverage) */
static void text_line_to(float *fb, uint8_t *ov, const stbtt_fontinfo *f, const char *s, float cx, float y, float px,
                         const float rgb[3]);
static void text_line_to(float *fb, uint8_t *ov, const stbtt_fontinfo *f, const char *s, float cx, float y, float px,
                         const float rgb[3]) {
    float sc = stbtt_ScaleForMappingEmToPixels(f, px), w = 0;
    for (const char *p = s; *p; p++) {
        int adv, lsb;
        stbtt_GetCodepointHMetrics(f, (unsigned char)*p, &adv, &lsb);
        w += adv * sc;
        if (p[1]) w += stbtt_GetCodepointKernAdvance(f, (unsigned char)p[0], (unsigned char)p[1]) * sc;
    }
    float x = floorf(cx - w * 0.5f + 0.5f);
    for (const char *p = s; *p; p++) {
        int c = (unsigned char)*p, adv, lsb, x0, y0, x1, y1;
        stbtt_GetCodepointHMetrics(f, c, &adv, &lsb);
        float sx = x - floorf(x);
        stbtt_GetCodepointBitmapBoxSubpixel(f, c, sc, sc, sx, 0, &x0, &y0, &x1, &y1);
        int bw = x1 - x0, bh = y1 - y0;
        if (bw > 0 && bh > 0 && bw < 256 && bh < 256) {
            static unsigned char bm[256 * 256]; /* (one caller at a time: off the thread's stack) */
            stbtt_MakeCodepointBitmapSubpixel(f, bm, bw, bh, bw, sc, sc, sx, 0, c);
            int ox = (int)floorf(x) + x0, oy = (int)floorf(y) + y0;
            for (int j = 0; j < bh; j++)
                for (int i = 0; i < bw; i++) {
                    int X = ox + i, Y = oy + j;
                    if (X < 0 || Y < 0 || X >= BS_W || Y >= BS_H) continue;
                    if (ov) {
                        uint8_t *o = ov + ((size_t)Y * BS_W + X) * 4;
                        for (int k = 0; k < 3; k++) o[k] = (uint8_t)(rgb[k] * 255.0f + 0.5f);
                        if (bm[j * bw + i] > o[3]) o[3] = bm[j * bw + i];
                        continue;
                    }
                    float a = bm[j * bw + i] * (1.0f / 255.0f);
                    float *o = fb + ((size_t)Y * BS_W + X) * 3;
                    for (int k = 0; k < 3; k++) o[k] = o[k] * (1 - a) + rgb[k] * a;
                }
        }
        x += adv * sc;
        if (p[1]) x += stbtt_GetCodepointKernAdvance(f, c, (unsigned char)p[1]) * sc;
    }
}

static void texts(float *fb, uint8_t *ov, const uint8_t *ttf, const BsText *t) {
    stbtt_fontinfo f;
    if (!ttf || !t || !stbtt_InitFont(&f, ttf, stbtt_GetFontOffsetForIndex(ttf, 0))) return;
    static const float CREAM[3] = { 0.86f, 0.84f, 0.70f }, AMBER[3] = { 0.90f, 0.61f, 0.0f },
                       HELP[3] = { 0.84f, 0.76f, 0.58f };
    float y = 150.0f;
    if (t->title) {
        text_line_to(fb, ov, &f, t->title, 480.0f, y, 30.0f, CREAM);
        y += 34.0f;
    }
    if (t->subtitle) {
        text_line_to(fb, ov, &f, t->subtitle, 480.0f, y, 24.0f, AMBER);
        y += 46.0f;
    }
    for (int i = 0; i < t->nbody; i++) {
        text_line_to(fb, ov, &f, t->body[i], 480.0f, y, 21.0f, HELP);
        y += 27.0f;
    }
}
void bootscr_bar_rect(float bar[4]) {
    /* the pill's box: the bar 26 px in from its rounded ends, 8 px high */
    float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
    for (int k = 0; k < BS_BATCH[BS_PILL].nv; k++) {
        const float *v = BS_XYUV[BS_BATCH[BS_PILL].first + k];
        x0 = min_f(x0, v[0]);
        x1 = max_f(x1, v[0]);
        y0 = min_f(y0, v[1]);
        y1 = max_f(y1, v[1]);
    }
    float cy = (y0 + y1) * 0.5f;
    bar[0] = x0 + 26.0f;
    bar[2] = x1 - 26.0f;
    bar[1] = (float)(int)(cy - 4.0f);
    bar[3] = bar[1] + 8.0f;
}
int bootscr_text(uint8_t *ov, const uint8_t *ttf, const BsText *t) {
    memset(ov, 0, (size_t)BS_W * BS_H * 4);
    texts(NULL, ov, ttf, t);
    return 0;
}
int bootscr_layout(const BsBatch **b, int *nb, const BsTexName **tex, int *ntex, const float (**xyuv)[4],
                   const unsigned char (**rgba)[4], int *pill) {
    *b = (const BsBatch *)BS_BATCH;
    *nb = BS_NBATCH;
    *tex = (const BsTexName *)BS_TEX;
    *ntex = BS_NTEX;
    *xyuv = BS_XYUV;
    *rgba = BS_RGBA;
    *pill = BS_PILL;
    return 0;
}
int bootscr_compose(uint8_t *rgba, BsImageFn img, const uint8_t *ttf, const BsText *t, float bar[4]) {
    float *fb = calloc((size_t)BS_W * BS_H * 3, sizeof(float)); /* glClear black */
    if (!fb) return -1;
    Img tex[BS_NTEX];
    memset(tex, 0, sizeof tex);
    for (int i = 1; i < BS_NTEX; i++) {
        ShpxImage s;
        if (img && !img(BS_TEX[i].big, BS_TEX[i].name, &s)) {
            if (img_rgba(&tex[i], &s)) tex[i].px = NULL;
            shpx_free(&s);
        }
    }
    int n = 0;
    for (int b = 0; b < BS_NBATCH; b++) {
        int ti = BS_BATCH[b].tex;
        if (ti && !tex[ti].px) continue; /* (an image not found: left out) */
        raster(fb, ti ? &tex[ti] : NULL, BS_XYUV + BS_BATCH[b].first, BS_RGBA + BS_BATCH[b].first, BS_BATCH[b].nv);
        n++;
    }
    for (int i = 1; i < BS_NTEX; i++) free(tex[i].px);
    bootscr_bar_rect(bar);
    texts(fb, NULL, ttf, t);
    for (size_t i = 0; i < (size_t)BS_W * BS_H; i++) {
        for (int k = 0; k < 3; k++) {
            float v = fb[i * 3 + k] * 255.0f + 0.5f;
            rgba[i * 4 + k] = (uint8_t)(v > 255 ? 255 : v < 0 ? 0 : v);
        }
        rgba[i * 4 + 3] = 255;
    }
    free(fb);
    return n;
}
