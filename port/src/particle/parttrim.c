/* GERA: particle quads trimmed to their texture's visible part (see parttrim.h). Original GERA code. */
#include "particle/parttrim.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

int pt_mask_make(PtMask *m, const uint8_t *rgba, int w, int h) {
    m->w = w;
    m->h = h;
    m->a = malloc((size_t)w * h);
    if (!m->a) return -1;
    for (int i = 0; i < w * h; i++) m->a[i] = rgba[(size_t)i * 4 + 3];
    return 0;
}
void pt_mask_free(PtMask *m) {
    free(m->a);
    m->a = NULL;
}

typedef struct {
    double x, y;
} V2;
static double v2_cross(V2 o, V2 a, V2 b) {
    return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
}
/* the convex hull of p[0..n) (in y order, equal y in x order) into h (room for 2 n + 1), in the quad's corner order (x
 * right, y down: 00 10 11 01) */
static int v2_hull(const V2 *p, int n, V2 *h) {
    int k = 0;
    for (int i = 0; i < n; i++) {
        while (k >= 2 && v2_cross(h[k - 2], h[k - 1], p[i]) <= 1e-12) k--;
        h[k++] = p[i];
    }
    for (int i = n - 2, lo = k + 1; i >= 0; i--) {
        while (k >= lo && v2_cross(h[k - 2], h[k - 1], p[i]) <= 1e-12) k--;
        h[k++] = p[i];
    }
    return k - 1; /* (the last is the first again) */
}

const uint8_t pt_thr[PT_NLEV] = { 1, 2, 3, 5, 8, 14, 28, 70 };
/* the last level whose texels below pt_thr stay under 0.49 / 255 */
int pt_level(int va) {
    int l = 0;
    while (l + 1 < PT_NLEV && (pt_thr[l + 1] - 1) * va * 100 < 49 * 255) l++;
    return l;
}

/* (newlib's fmin / fmax are calls: most of the polygons' time on the Vita) */
static inline double dmin(double a, double b) {
    return a < b ? a : b;
}
static inline double dmax(double a, double b) {
    return a > b ? a : b;
}
/* what removing the hull's edge i (B C) adds: its neighbours run on to their crossing x (clamped to the cell); < 0: not
 * possible (they do not cross outside it, or outside the cell) */
static double pt_edge_cost(const V2 *h, int n, int i, double X0, double Y0, double X1, double Y1, V2 *x) {
    const V2 A = h[(i + n - 1) % n], B = h[i], C = h[(i + 1) % n], D = h[(i + 2) % n];
    const double dx = B.x - A.x, dy = B.y - A.y, ex = C.x - D.x, ey = C.y - D.y, den = dx * ey - dy * ex;
    if (fabs(den) < 1e-9) return -1;
    const double s = ((C.x - B.x) * ey - (C.y - B.y) * ex) / den, t = ((C.x - B.x) * dy - (C.y - B.y) * dx) / den;
    if (s < 0 || t < 0) return -1;
    x->x = B.x + s * dx;
    x->y = B.y + s * dy;
    if (x->x < X0 - 1e-9 || x->x > X1 + 1e-9 || x->y < Y0 - 1e-9 || x->y > Y1 + 1e-9) return -1;
    x->x = dmin(dmax(x->x, X0), X1);
    x->y = dmin(dmax(x->y, Y0), Y1);
    return fabs(v2_cross(B, *x, C));
}

typedef struct {
    double y, x0, x1;
} PtSpan; /* a level's extent at y */
typedef struct {
    PtSpan *t, *b;
    V2 *p, *h;
    double *cost;
    V2 *x;
} PtWork; /* room for a texture's rows (pt_fit) */
/* the polygon round the rows' visible texels lo[j]..hi[j] (lo < 0: none in row j), w x ht texels, in the cell X0..Y1
 * (texels), grown by mg */
static void pt_poly(const int16_t *lo, const int16_t *hi, int w, int ht, double X0, double Y0, double X1, double Y1,
                    double mg, const PtWork *W, PtPoly *o) {
    const double INF = 1e30;
    V2 *p = W->p, *h = W->h;
    /* s*: the sides the texture can show at (nearer than half a texel) */
    int n = 0, nt = 0, nb = 0, sl = 0, sr = 0, st = 0, sb = 0;
    memset(o, 0, sizeof *o);
    o->n = -1;
    o->frac = 1.0f;
    for (int j = 0; j < ht; j++) {
        if (lo[j] < 0) continue;
        /* the texels' reach; an edge texel's goes on past the edge (clamped addressing) */
        const double ty0 = j == 0 ? -INF : j - 0.5, ty1 = j == ht - 1 ? INF : j + 1.5;
        const double bx0 = lo[j] == 0 ? -INF : lo[j] - 0.5, bx1 = hi[j] == w - 1 ? INF : hi[j] + 1.5;
        if (bx0 < X0 + 0.5 - 1e-9) sl = 1;
        if (bx1 > X1 - 0.5 + 1e-9) sr = 1;
        if (ty0 < Y0 + 0.5 - 1e-9) st = 1;
        if (ty1 > Y1 - 0.5 + 1e-9) sb = 1;
        /* the row's reach with the margin, cut to the cell: the same y for all its texels, so one box: its top and
         * bottom edges, both lists in y order (equal y: one wider edge) */
        const double ax = dmin(dmax(bx0 - mg, X0), X1), bx = dmax(dmin(bx1 + mg, X1), X0);
        const double ay = dmin(dmax(ty0 - mg, Y0), Y1), by = dmax(dmin(ty1 + mg, Y1), Y0);
        for (int k = 0; k < 2; k++) {
            PtSpan *l = k ? W->b : W->t;
            int *m = k ? &nb : &nt;
            const double y = k ? by : ay;
            if (*m && l[*m - 1].y == y) {
                l[*m - 1].x0 = dmin(l[*m - 1].x0, ax);
                l[*m - 1].x1 = dmax(l[*m - 1].x1, bx);
            } else
                l[(*m)++] = (PtSpan){ y, ax, bx };
        }
    }
    if (!nt) {
        o->n = 0;
        o->frac = 0;
        return;
    }
    /* a side it can show at: both its corners */
    if (st || sl) p[n++] = (V2){ X0, Y0 };
    if (st || sr) p[n++] = (V2){ X1, Y0 };
    const int c0 = n;
    for (int i = 0, k = 0; i < nt || k < nb;) { /* (merged in y order) */
        PtSpan s;
        if (k == nb || (i < nt && W->t[i].y < W->b[k].y))
            s = W->t[i++];
        else if (i == nt || W->b[k].y < W->t[i].y)
            s = W->b[k++];
        else {
            s = W->t[i++];
            s.x0 = dmin(s.x0, W->b[k].x0);
            s.x1 = dmax(s.x1, W->b[k].x1);
            k++;
        }
        if (c0 && s.y <= Y0) { /* (on the corners' own y: one list in x order) */
            const double x0 = dmin(p[0].x, s.x0), x1 = dmax(p[c0 - 1].x, s.x1);
            n = 0;
            p[n++] = (V2){ x0, Y0 };
            p[n++] = (V2){ x1, Y0 };
            continue;
        }
        if (s.y >= Y1) {
            if (sb || sl) s.x0 = X0;
            if (sb || sr) s.x1 = X1;
        }
        p[n++] = (V2){ s.x0, s.y };
        p[n++] = (V2){ s.x1, s.y };
    }
    if (p[n - 1].y < Y1) {
        if (sb || sl) p[n++] = (V2){ X0, Y1 };
        if (sb || sr) p[n++] = (V2){ X1, Y1 };
    }
    n = v2_hull(p, n, h);
    /* down to 8 vertices: the edge whose removal adds least, again and again */
    for (int i = 0; n > 8 && i < n; i++) W->cost[i] = pt_edge_cost(h, n, i, X0, Y0, X1, Y1, &W->x[i]);
    while (n > 8) {
        int bi = -1;
        for (int i = 0; i < n; i++)
            if (W->cost[i] >= 0 && (bi < 0 || W->cost[i] < W->cost[bi])) bi = i;
        if (bi < 0) return; /* (none possible: the quad is kept) */
        const int d = (bi + 1) % n;
        h[bi] = W->x[bi];
        memmove(h + d, h + d + 1, sizeof(V2) * (size_t)(n - 1 - d));
        memmove(W->cost + d, W->cost + d + 1, sizeof(double) * (size_t)(n - 1 - d));
        memmove(W->x + d, W->x + d + 1, sizeof(V2) * (size_t)(n - 1 - d));
        n--;
        if (d == 0) bi--;               /* (the first vertex went: all moved down) */
        for (int k = -2; k <= 1; k++) { /* the edges that use the moved vertex */
            const int i = (bi + k + n) % n;
            W->cost[i] = pt_edge_cost(h, n, i, X0, Y0, X1, Y1, &W->x[i]);
        }
    }
    double area = 0;
    for (int i = 0; i < n; i++) area += h[i].x * h[(i + 1) % n].y - h[(i + 1) % n].x * h[i].y;
    o->frac = (float)(fabs(area) * 0.5 / ((X1 - X0) * (Y1 - Y0)));
    if (n >= 3 && o->frac <= PT_KEEP) {
        for (int i = 0; i < n; i++) {
            o->s[i] = (float)((h[i].x - X0) / (X1 - X0));
            o->t[i] = (float)((h[i].y - Y0) / (Y1 - Y0));
        }
        o->n = n;
    }
}
void pt_fit(const PtMask *m, float u0, float v0, float u1, float v1, PtFit *o) {
    memset(o, 0, sizeof *o);
    for (int l = 0; l < PT_NLEV; l++)
        for (int k = 0; k < 2; k++) {
            o->p[l][k].n = -1;
            o->p[l][k].frac = 1.0f;
        }
    if (!m || !m->a || !(u1 > u0) || !(v1 > v0)) return;
    const int w = m->w, h = m->h;
    const size_t H = (size_t)h;
    const double X0 = (double)u0 * w, X1 = (double)u1 * w, Y0 = (double)v0 * h, Y1 = (double)v1 * h;
    int16_t *lo = malloc(sizeof(int16_t) * H * 2 * PT_NLEV), *hi = lo + H * PT_NLEV;
    const size_t np = 4 * H + 4; /* (points at most: two a span, the corners) */
    PtWork W;
    char *mem =
        malloc(2 * H * sizeof(PtSpan) + (np + 2 * np + 1 + 2 * np + 1) * sizeof(V2) + (2 * np + 1) * sizeof(double));
    if (!lo || !mem) {
        free(lo);
        free(mem);
        return;
    }
    W.t = (PtSpan *)mem;
    W.b = W.t + H;
    W.p = (V2 *)(W.b + H);
    W.h = W.p + np;
    W.x = W.h + 2 * np + 1;
    W.cost = (double *)(W.x + 2 * np + 1);
    memset(lo, 0xff, sizeof(int16_t) * H * 2 * PT_NLEV);
    /* per row and level the first and the last texel that shows, of those that reach a sample of the cell */
    for (int j = 0; j < h; j++) {
        if ((j < h - 1 && j + 1.5 + PT_MARGIN <= Y0) || (j > 0 && j - 0.5 - PT_MARGIN >= Y1)) continue;
        const uint8_t *a = m->a + (size_t)j * w;
        int i0 = 0, i1 = w - 1, l0 = 0, l1 = 0;
        while (i0 < w - 1 && i0 + 1.5 + PT_MARGIN <= X0) i0++;
        while (i1 > 0 && i1 - 0.5 - PT_MARGIN >= X1) i1--;
        for (int i = i0; i <= i1 && l0 < PT_NLEV; i++)
            while (l0 < PT_NLEV && a[i] >= pt_thr[l0]) lo[H * l0++ + j] = (int16_t)i;
        for (int i = i1; i >= i0 && l1 < l0; i--)
            while (l1 < l0 && a[i] >= pt_thr[l1]) hi[H * l1++ + j] = (int16_t)i;
    }
    for (int l = 0; l < PT_NLEV; l++) {
        if (l && !memcmp(lo + H * l, lo + H * (l - 1), H * 2) && !memcmp(hi + H * l, hi + H * (l - 1), H * 2))
            memcpy(o->p[l], o->p[l - 1], sizeof o->p[l]);
        else {
            pt_poly(lo + H * l, hi + H * l, w, h, X0, Y0, X1, Y1, PT_MARGIN, &W, &o->p[l][0]);
            pt_poly(lo + H * l, hi + H * l, w, h, X0, Y0, X1, Y1, PT_MARGIN2, &W, &o->p[l][1]);
            /* (fewer vertices can come out larger round fewer texels: then the wider set's polygon, which holds them
             * too) */
            for (int k = 0; l && k < 2; k++)
                if (o->p[l][k].frac > o->p[l - 1][k].frac) o->p[l][k] = o->p[l - 1][k];
            if (o->p[l][1].frac > o->p[l][0].frac) o->p[l][1] = o->p[l][0];
        }
        if (o->p[l][0].n != -1 || o->p[l][1].n != -1) o->any = 1;
    }
    free(lo);
    free(mem);
}

int pt_quad_cell(const float *v, float *u0, float *v0, float *u1, float *v1) {
    /* corners 0 (u0,v0), 1 (u1,v0), 2 (u1,v1), 3 (u0,v1): exactly, as gen_quads writes them */
    float a = v[3], b = v[4], c = v[5 + 3], d = v[10 + 4];
    if (v[5 + 4] != b || v[10 + 3] != c || v[15 + 3] != a || v[15 + 4] != d) return 0;
    *u0 = a;
    *v0 = b;
    *u1 = c;
    *v1 = d;
    return c > a && d > b;
}

static void copy_vertex(float *o, const float *p) {
    memcpy(o, p, 20);
}

int pt_quad(const float *v, const PtPoly *lod, int tw, int th, const float eye[3], const float fwd[3], float fpx,
            float *o) {
    const float *c0 = v, *c1 = v + 5, *c2 = v + 10, *c3 = v + 15;
    const PtPoly *poly = NULL; /* the one to use; NULL: kept */
    float u0, v0, u1, v1;
    if (lod && (lod[0].n != -1 || lod[1].n != -1) && pt_quad_cell(v, &u0, &v0, &u1, &v1)) {
        /* (single precision and one square root: this runs for every candidate quad. The differences below are between
         * corners of one quad, so they lose next to nothing) */
        float e1[3], e2[3], l1 = 0, l2 = 0, par = 0, z = 0, a1 = 0, a2 = 0, g12 = 0;
        for (int i = 0; i < 3; i++) {
            e1[i] = c1[i] - c0[i];
            e2[i] = c3[i] - c0[i];
            const float d = (c2[i] - c1[i]) - e2[i]; /* the parallelogram: c2 = c1 + (c3 - c0) */
            par += d * d;
            l1 += e1[i] * e1[i];
            l2 += e2[i] * e2[i];
            g12 += e1[i] * e2[i];
            z += (c0[i] - eye[i]) * fwd[i];
            a1 += e1[i] * fwd[i];
            a2 += e2[i] * fwd[i];
        }
        /* a parallelogram (to rounding: 1e-4 of its sides), in a plane parallel to the image plane (likewise), in front
         * of the eye */
        if (l1 > 0 && l2 > 0 && par <= 1e-8f * (l1 + l2) && a1 * a1 <= 1e-8f * l1 && a2 * a2 <= 1e-8f * l2 &&
            z > 1e-3f) {
            /* pixels a texel: the map (s along e1 over (u1-u0) w texels, t along e2 over (v1-v0) h texels) scaled by
             * fpx / z; its smaller singular value, squared, from the Gram matrix */
            const float k = fpx / z, iu = k / ((u1 - u0) * tw), iv = k / ((v1 - v0) * th);
            const float g11 = l1 * iu * iu, g22 = l2 * iv * iv, h = g12 * iu * iv;
            const float dg = g11 - g22, ppt2 = (g11 + g22 - sqrtf(dg * dg + 4 * h * h)) * 0.5f;
            if (ppt2 >= PT_MIN_PPT * PT_MIN_PPT) poly = &lod[ppt2 >= PT_MIN_PPT2 * PT_MIN_PPT2];
            if (poly && poly->n == -1) poly = NULL;
        }
    }
    if (!poly) {
        copy_vertex(o, c0);
        copy_vertex(o + 5, c1);
        copy_vertex(o + 10, c2);
        for (int k = 3; k < 8; k++) copy_vertex(o + 5 * k, c3);
        return 0;
    }
    if (poly->n == 0) {
        for (int k = 0; k < 8; k++) copy_vertex(o + 5 * k, c0);
        return 2;
    }
    for (int k = 0; k < 8; k++) {
        int i = k < poly->n ? k : poly->n - 1;
        float s = poly->s[i], t = poly->t[i], *q = o + 5 * k;
        /* (a corner of the quad: its own vertex, so its edges stay the same) */
        if ((s == 0 || s == 1) && (t == 0 || t == 1)) {
            copy_vertex(q, s == 0 ? (t == 0 ? c0 : c3) : t == 0 ? c1 : c2);
            continue;
        }
        for (int c = 0; c < 3; c++) q[c] = c0[c] + s * (c1[c] - c0[c]) + t * (c3[c] - c0[c]);
        q[3] = u0 + s * (u1 - u0);
        q[4] = v0 + t * (v1 - v0);
    }
    return 1;
}
