/* GERA: particle quads trimmed to their texture's visible part (original GERA code, GPU cost only).
 *
 * A particle quad (eagl_part.c gen_quads: corners pos -/+ R +/- U, uvs (u0,v0) (u1,v0) (u1,v1) (u0,v1)) is a
 * parallelogram with an affine uv map, drawn with a blend whose source factor is the fragment's alpha (or, RenderType
 * 3, alpha writes behind the program's a > 0 test), so a fragment whose alpha is 0 changes nothing. The texture is
 * sampled bilinear with clamped edges and no mips (part_tex): texel i reaches the sample positions u*w in (i - 0.5,
 * i + 1.5) only (the edge texels everything beyond). The trim polygon is a convex polygon of at most 8 vertices around
 * every alpha > 0 texel's reach plus a margin, so every sample whose bilinear alpha can be > 0 stays inside it.
 *
 * The quad's own edges: where the texture can show at a side of the cell, the polygon keeps that whole side, both its
 * corners (copied bit for bit), so the GPU rasterises the same edge. A vertex of the polygon's own on such a side would
 * be snapped to the subpixel grid apart from the corners and samples at the edge could flip (the host test checks it).
 * On a side nothing shows at (half a texel or more away) a vertex may lie anywhere: what flips there has alpha 0.
 *
 * The margin also has to cover the pixel: with MSAA a pixel can be shaded at its centre (or a sample, or the covered
 * samples' centroid) for samples elsewhere in it. A quad is trimmed only when it lies in a plane parallel to the image
 * plane (the camera-facing billboards: one depth for the whole quad, so the texel-to-pixel map is a uniform linear
 * map). Its smallest stretch (the map's smaller singular value) says how many pixels the margin is at least: the
 * polygon with PT_MARGIN from PT_MIN_PPT pixels a texel, the closer one with PT_MARGIN2 from PT_MIN_PPT2. Both are 1.5
 * pixels (the reach of a texel is a box; the polygon contains it grown by the margin), more than a pixel's half
 * diagonal (0.71) and the snapping, so a pixel any part of which is outside the polygon has alpha 0 everywhere in it.
 * Every other quad keeps its two triangles.
 *
 * The quad's opacity: the program writes texture x vertex colour into an 8-bit output register (vitaGL's
 * shader patcher format UCHAR4) and the blend works on that, so a fragment whose alpha is under half of 1/255 is
 * blended with alpha 0: it changes nothing either. A texel's alpha a shows on a quad of vertex alpha v only from a v /
 * 255 >= 0.5 (here 0.49); a bilinear sample is never above its largest texel. A cell's polygons are made for PT_NLEV
 * smallest texel alphas (pt_thr), and a quad takes the largest one its own alpha allows (pt_level). Not for RenderType
 * 3 (no blend: it writes the 0).
 *
 * The output is always 8 vertices a quad, drawn as a fan of 6 triangles (0 1 2, 0 2 3, ... 0 6 7):
 *   - kept:    c0 c1 c2 c3 c3 c3 c3 c3 -> triangles 0 1 2 and 0 2 3, the quad's own (then four empty ones);
 *   - trimmed: the polygon's 3..8 vertices (the last repeated);
 *   - empty:   c0 x 8 (no texel of the cell can show: nothing drawn, as nothing would show). */
#pragma once
#include <stdint.h>

#define PT_MARGIN   0.5f   /* texels beyond the bilinear reach */
#define PT_MIN_PPT  3.0f   /* pixels a texel, at least (the map's smaller singular value) */
#define PT_MARGIN2  0.125f /* the same for the quads near enough */
#define PT_MIN_PPT2 12.0f
#define PT_KEEP     0.95f /* a cell's polygon covering more than this of it: not worth the vertices (kept) */

typedef struct {
    int w, h;
    uint8_t *a;
} PtMask; /* the alpha per texel, rows top first (as uploaded) */
typedef struct {
    float s[8], t[8];
    int n;
    float frac;
} PtPoly; /* n: 0 empty, -1 keep, else 3..8 vertices */
#define PT_NLEV 8
/* the smallest texel alpha a level's polygons keep: 1, 2, .. */
extern const uint8_t pt_thr[PT_NLEV];
/* a cell's polygons: per level PT_MARGIN's and PT_MARGIN2's; any: one of them can trim something */
typedef struct {
    PtPoly p[PT_NLEV][2];
    int any;
} PtFit;
int pt_level(int valpha); /* the level for a quad of vertex alpha 1..255 */

int pt_mask_make(PtMask *m, const uint8_t *rgba, int w, int h); /* 0 ok */
void pt_mask_free(PtMask *m);
/* the polygons of the uv cell (u0, v0)-(u1, v1) in the cell's own coordinates (s, t in 0..1 along u, v) */
void pt_fit(const PtMask *m, float u0, float v0, float u1, float v1, PtFit *out);
/* one quad (4 vertices of 5 floats: x y z u v) into 8 (out: 40 floats), given its cell's two polygons at its level
 * (NULL: kept), the eye, the view's forward axis (unit), the projection's pixels per unit at depth 1 (H / 2 / tan(fovy
 * / 2)) and the texture's size. Returns 1 trimmed, 0 kept, 2 empty. */
int pt_quad(const float *v4, const PtPoly *lod, int tw, int th, const float eye[3], const float fwd[3], float fpx,
            float *out8);
/* the quad's uv cell, if its uvs are the axis-aligned rectangle the generator makes (0: not, the quad is kept) */
int pt_quad_cell(const float *v4, float *u0, float *v0, float *u1, float *v1);
