/* (GERA) The movie picture drawn in software, for the presenter thread (movie.c): what the GL path drew -
 * the YUV planes sampled with GL_LINEAR / GL_CLAMP_TO_EDGE at each pixel's centre over the scaled quad, converted with
 * the Xbox player's full-range BT.601 factors, clamped - and the subtitles' glyph quads (the A8 atlas
 * sampled with GL_LINEAR / GL_REPEAT, times the row's colour, SRC_ALPHA / ONE_MINUS_SRC_ALPHA blending).
 * Fixed point: 8-bit filter weights (as the GPU's texture filtering), the filtered values in 1/16, the colour factors
 * as Q15 rounding-doubling multiplies. The NEON path (vtbl for the horizontal filter) does exactly the C path's
 * operations: the two give the same bytes (tools/yuvtest.c checks both, and both against a double-precision model of
 * the GL path). */
#pragma once
#include <stdint.h>

typedef struct {
    int sw, sh, cw, ch;   /* the planes: luma sw x sh, chroma cw x ch */
    int px0, py0, pw, ph; /* the screen pixels the quad covers (centres inside [x0, x1) x [y0, y1)) */
    /* per column: left texel, weight of the right one (0..255) */
    int16_t *yx, *cx;
    uint8_t *yxw, *cxw;
    /* per row: top texel, weight of the bottom one */
    int16_t *yy, *cy;
    uint8_t *yyw, *cyw;
    int nb; /* (NEON) blocks of 8 columns: source base, left / right offsets, weights */
    /* per block: 8 left offsets, 8 right offsets, 8 weights */
    int16_t *ybase, *cbase;
    uint8_t *ytab, *ctab;
    uint8_t *yok, *cok; /* per block: its 16-byte load stays inside the row (else the C filter) */
    /* horizontally filtered rows (1/16), cached by source row: Y 0/1, U 2/3, V 4/5 */
    uint16_t *h[6];
    int hrow[6];
} MovieYuv;
/* the quad [x0, x0 + scale * sw) x [y0, y0 + scale * sh) on a screen of scr_w x scr_h (float maths, as the GL
 * vertices); 0 ok */
int movie_yuv_init(MovieYuv *s, int sw, int sh, int cw, int ch, float x0, float y0, float scale, int scr_w, int scr_h);
void movie_yuv_free(MovieYuv *s);
/* the quad's rows r0 .. r1 - 1 (of 0 .. ph - 1) into dst (RGBA8 words; dst = the screen's pixel (px0, py0 + r0), pitch
 * in pixels): the planes with their line sizes */
void movie_yuv_draw(MovieYuv *s, const uint8_t *Y, int ly, const uint8_t *U, int lu, const uint8_t *V, int lv,
                    uint32_t *dst, int pitch, int r0, int r1);
/* the same bytes, faster on the Vita: the colour factors set once, the destination's 32-byte aligned
 * stores (the row's first pixels up to the boundary by the C maths), the source rows prefetched (movie_yuv.c draw) */
void movie_yuv_draw_opt(MovieYuv *s, const uint8_t *Y, int ly, const uint8_t *U, int lu, const uint8_t *V, int lv,
                        uint32_t *dst, int pitch, int r0, int r1);
/* the same with the portable C code only (tests) */
void movie_yuv_draw_c(MovieYuv *s, const uint8_t *Y, int ly, const uint8_t *U, int lu, const uint8_t *V, int lv,
                      uint32_t *dst, int pitch, int r0, int r1);
/* one glyph quad (screen coordinates x0..x1, y0..y1; atlas coordinates u0..u1, v0..v1 in 0..1) blended over the
 * screen (RGBA8 words, pitch in pixels, size sw x sh); col = RGBA bytes (r in the low byte). The atlas is RGBA8
 * (4 bytes a texel): the texel x the colour, then SRC_ALPHA / ONE_MINUS_SRC_ALPHA, as FS_TXT's texture2D x vCol */
void movie_txt_quad(uint32_t *scr, int pitch, int sw, int sh, const uint8_t *atlas, int aw, int ah, float x0, float y0,
                    float x1, float y1, float u0, float v0, float u1, float v1, uint32_t col);
/* movie_txt_quad split in two, the same bytes: movie_txt_ops records the quad's blends (screen offset
 * y * pitch + x, the texel x colour, the alpha; appended in movie_txt_quad's order; -1 out of memory), worked out once
 * per subtitle row; movie_txt_apply blends them into buf, whose pixel 0 is the screen offset base. */
/* w = 255 - alpha; per channel q0, a (movie_yuv.c) */
typedef struct {
    int32_t off;
    uint8_t w, q0[3], a[3];
} MovieTxtOp;
typedef struct {
    MovieTxtOp *op;
    int n, cap;
} MovieTxtOps;
int movie_txt_ops(MovieTxtOps *o, int pitch, int sw, int sh, const uint8_t *atlas, int aw, int ah, float x0, float y0,
                  float x1, float y1, float u0, float v0, float u1, float v1, uint32_t col);
void movie_txt_apply(const MovieTxtOps *o, uint32_t *buf, int32_t base);
void movie_txt_ops_free(MovieTxtOps *o);
