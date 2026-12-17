/* Havok 2's GSK (the closest points of two convex shapes' cores) as the original game runs it,
 * for GERA's collision agents. Original GERA code;
 * the routine is SSE code, so the lane-wise operations keep its order of evaluation: a dot product is
 * (x * x' + y * y') + z * z', a cross product a.yzx * b.zxy - a.zxy * b.yzx, a transform (c0 x + c1 y) + (c2 z + t).
 * The x87 parts run in XR: long double, 64-bit mantissas on x86 hosts as on the Xbox (the emulator checks the port bit
 * for bit there); the Vita's long double is a double (GERA: last-bit differences in rare near-ties). Approximations are
 * marked "GERA:". */
#include "phys/eagl_gsk.h"
#include <math.h>
#include <string.h>
#include <float.h>

typedef long double XR;

/* the work object's words (Gsk): 0 nA, 1 nB, 2 the last dimension, 3 (byte) no-penetration flag, 4 the side flag;
 * 8.. A's vertices, 24.. their mirror (the generic helpers move a vertex and the one 0x40 bytes on with it), 40.. B's
 * vertices in A's space, 56.. B's in its own space, 72 the search direction, 76 the edge-edge result,
 * 88 the barycentric values of the last triangle test */
#define G_NA   0
#define G_NB   1
#define G_DIM  2
#define G_FLAG 4
#define GA(i)  (8 + 4 * (i))
#define GB(i)  (40 + 4 * (i))
#define GBL(i) (56 + 4 * (i))
#define G_N    72
#define G_SEG  76
#define G_BAR  88

static const signed char T62C[8] = { -1, 0, 1, -6, 2, -7, -8, -1 };
static const signed char T634[6] = { 2, 0, 1, 2, 0, 0 };            /* (T634 + 2) */
#define T636(i) T634[(i) + 2]

typedef union {
    float f;
    uint32_t u;
} FU;
static int sign_bit(float x) {
    FU v;
    v.f = x;
    return (int)(v.u >> 31);
} /* movmskps: the sign bit */
static float dot3(const float *a, const float *b) {
    return (a[0] * b[0] + a[1] * b[1]) + a[2] * b[2];
}
static void sub4(float *o, const float *a, const float *b) {
    for (int k = 0; k < 4; k++) o[k] = a[k] - b[k];
}
static void copy4(float *o, const float *a) {
    memcpy(o, a, 16);
}
/* a.yzx * b.zxy - a.zxy * b.yzx (w: a.w * b.w - a.w * b.w) */
static void cross4(float *o, const float *a, const float *b) {
    float x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2], z = a[0] * b[1] - a[1] * b[0],
          w = a[3] * b[3] - a[3] * b[3];
    o[0] = x;
    o[1] = y;
    o[2] = z;
    o[3] = w;
}
static void neg4(float *o) {
    for (int k = 0; k < 4; k++) {
        FU v;
        v.f = o[k];
        v.u ^= 0x80000000u;
        o[k] = v.f;
    }
}
/* (c0 x + c1 y) + (c2 z + t), all four lanes */
static void xf_point(const GskXf *T, const float *p, float *o) {
    float r[4];
    for (int k = 0; k < 4; k++) r[k] = (T->c[0][k] * p[0] + T->c[1][k] * p[1]) + (T->c[2][k] * p[2] + T->t[k]);
    copy4(o, r);
}
/* rsqrtss + one Newton step (GERA: an exact first guess) */
static float rsqrt_newton(float x) {
    float r = 1.0f / sqrtf(x);
    return 0.5f * r * (3.0f - x * r * r);
}

/* rotation a^T b (w lanes: the z row again), translation a^T (tb - ta) taken from o's own w */
void gsk_xf_inv_mul(GskXf *o, const GskXf *a, const GskXf *b) {
    GskXf r = *o;
    for (int k = 0; k < 4; k++) {
        const float *v = k < 3 ? b->c[k] : b->t;
        float x = dot3(a->c[0], v), y = dot3(a->c[1], v), z = dot3(a->c[2], v);
        float *d = k < 3 ? r.c[k] : r.t;
        d[0] = x;
        d[1] = y;
        d[2] = z;
        d[3] = z;
    }
    r.t[0] -= dot3(a->c[0], a->t);
    r.t[1] -= dot3(a->c[1], a->t);
    r.t[2] -= dot3(a->c[2], a->t);
    r.t[3] -= dot3(a->c[2], a->t);
    *o = r;
}

/* ------------------------------------------------------------------ the shapes (0x34 / 0x38 / 0x3c) */
void gsk_support(const GskShape *s, const float d[4], float o[4]) {
    FU w;
    switch (s->type) {
        case GSK_BOX: { /* the half extents with d's signs; id the mask */
            uint32_t m = 0;
            for (int k = 0; k < 4; k++) {
                FU a, b;
                a.f = s->v[0][k];
                b.f = d[k];
                a.u ^= b.u & 0x80000000u;
                o[k] = a.f;
                if (k < 3) m |= (a.u >> 31) << k;
            }
            w.u = (m & 7) | 0x3f000000u;
            o[3] = w.f;
            return;
        }
        case GSK_CAPSULE: { /* B when (B - A).d >= 0 */
            float e[3] = { s->v[1][0] - s->v[0][0], s->v[1][1] - s->v[0][1], s->v[1][2] - s->v[0][2] };
            int b = !(dot3(e, d) < 0.0f); /* (x + y) + z, as the SSE code sums it */
            copy4(o, s->v[b]);
            w.u = b ? 0x3f000010u : 0x3f000000u;
            o[3] = w.f;
            return;
        }
        case GSK_TRIANGLE: {
            float d0 = dot3(s->v[0], d), d1 = dot3(s->v[1], d), d2 = dot3(s->v[2], d), m = d1;
            uint32_t id = 0x10;
            if (!(d2 <= d1)) {
                id = 0x20;
                m = d2;
            }
            if (m < d0) id = 0;
            copy4(o, s->v[id >> 4]);
            w.u = id | 0x3f000000u;
            o[3] = w.f;
            return;
        }
        default: /* the sphere's core is its centre */ memset(o, 0, 16); return;
    }
}
void gsk_convert(const GskShape *s, const uint16_t *ids, int n, float *o) {
    for (int i = 0; i < n; i++, o += 4) {
        FU w;
        switch (s->type) {
            case GSK_BOX: { /* the table of sign vectors */
                for (int k = 0; k < 3; k++) o[k] = s->v[0][k] * ((ids[i] >> k) & 1 ? -1.0f : 1.0f);
                w.u = ids[i] | 0x3f000000u;
                o[3] = w.f;
                break;
            }
            case GSK_CAPSULE:
            case GSK_TRIANGLE: /* the id is the vertex's byte offset */
                copy4(o, s->v[ids[i] >> 4]);
                w.u = ids[i] | 0x3f000000u;
                o[3] = w.f;
                break;
            default: memset(o, 0, 16); break;
        }
    }
}
static void shape_any(const GskShape *s, float o[4]) { /* box (+0x10), capsule (B) */
    switch (s->type) {
        case GSK_BOX:
        case GSK_TRIANGLE: copy4(o, s->v[0]); return;
        case GSK_CAPSULE: copy4(o, s->v[1]); return;
        default: memset(o, 0, 16); return;
    }
}
static int shape_max(const GskShape *s) { /* box -1, capsule 2, sphere 1, triangle 3 */
    switch (s->type) {
        case GSK_BOX: return -1;
        case GSK_CAPSULE: return 2;
        case GSK_TRIANGLE: return 3;
        default: return 1;
    }
}

/* A's vertex towards B's "any point", then B's towards A's vertex */
void gsk_cache_init(GskCache *c, const GskShape *a, const GskShape *b, const GskXf *aTb) {
    float pa[4], pb[4], pba[4], d[4], va[4], vb[4], db[4];
    if (b->type == GSK_TRIANGLE) {
        /* B's triangle in A's space, its normal turned towards A's any point; A's vertex against the
         * normal, B's vertices all three */
        float t[3][4], e0[4], e1[4], n[4];
        for (int i = 0; i < 3; i++) xf_point(aTb, b->v[i], t[i]);
        sub4(e0, t[1], t[0]);
        sub4(e1, t[2], t[1]);
        cross4(n, e0, e1);
        shape_any(a, pa);
        float q[4];
        sub4(q, pa, t[0]);
        if (sign_bit(dot3(q, n))) neg4(n);
        gsk_support(a, n, va);
        FU w;
        w.f = va[3];
        c->id[0] = (uint16_t)w.u;
        c->id[1] = 0;
        c->id[2] = 0x10;
        c->id[3] = 0x20;
        c->nA = 1;
        c->nB = 3;
        c->maxA = (int8_t)shape_max(a);
        c->maxB = 3;
        return;
    }
    shape_any(a, pa);
    shape_any(b, pb);
    xf_point(aTb, pb, pba);
    sub4(d, pba, pa);
    gsk_support(a, d, va);
    FU w;
    w.f = va[3];
    c->id[0] = (uint16_t)w.u;
    sub4(d, pba, va);
    for (int k = 0; k < 3; k++) db[k] = dot3(aTb->c[k], d); /* R^T d (w = the z lane) */
    db[3] = db[2];
    neg4(db);
    gsk_support(b, db, vb);
    w.f = vb[3];
    c->id[1] = (uint16_t)w.u;
    c->id[2] = c->id[3] = 0xffff;
    c->nA = 1;
    c->nB = 1;
    c->maxA = (int8_t)shape_max(a);
    c->maxB = (int8_t)shape_max(b);
}

/* ------------------------------------------------------------------ the simplex helpers */
/* the closest points of the segments p + s d and q + t e: o[0..3] p + s d, o[4..7] that - (q + t e), o[8] its
 * length squared; the code: 1 s clamped to 1, 2 s to 0, 4 t to 1, 8 t to 0 (0 both inside) */
static int seg_seg(const float *p, const float *d, const float *q, const float *e, float *o) {
    float qp[4];
    sub4(qp, q, p);
    float a = dot3(d, e), b = dot3(d, qp), c = dot3(e, qp), dd = dot3(d, d), ee = dot3(e, e);
    float t24 = ee * dd, t20 = a * a; /* rounded to float */
    float det = fabsf(t24 - t20);
    XR num = (XR)ee * b - (XR)c * a; /* extended, then stored as float for the sign test */
    float numf = (float)num;
    XR s;
    int code;
    if ((XR)det * det <= num * det) {
        s = 1.0;
        code = 1;
    } else if (!(numf > 0.0f)) {
        s = 0.0;
        code = 2;
    } else if (((XR)t20 + t24) * 9.536743e-07f >= det) {
        s = 1.0;
        code = 1;
    }
    else {
        s = numf / (XR)det;
        code = 0;
    }
    XR tx = a * s - c; /* FST rounds t; the FCOMP compares the unrounded one */
    float t = (float)tx;
    if (!(tx < ee)) {
        t = 1.0f;
        code = 4;
        goto again;
    }
    if (!(t > 0.0f)) {
        t = 0.0f;
        code = 8;
        goto again;
    }
    t = (float)((XR)t / ee);
    goto done;
again:
    {
        XR sv = (XR)a * t + b;
        float svf = (float)sv;
        if (!(sv > 0.0)) {
            s = 0.0;
            code |= 2;
        } else if (!(svf < dd)) {
            s = 1.0;
            code |= 1;
        } else
            s = (XR)svf / dd;
    }
done:
    {
        float sf = (float)s, r[4], u[4];
        for (int k = 0; k < 4; k++) r[k] = p[k] + sf * d[k];
        for (int k = 0; k < 4; k++) u[k] = r[k] - (q[k] + t * e[k]);
        copy4(o, r);
        copy4(o + 4, u);
        o[8] = dot3(u, u);
    }
    return code;
}

/* the point p against the triangle t[0..2] (16-byte stride; t + 16 floats is its mirror): N = (t2 - t1) x
 * (t0 - t2), the three edge values into G_BAR; the mask of their signs (7: p projects inside). With flag the normal
 * goes to G_N, and inside it is turned towards B - A (swapping the first two vertices and their mirrors). */
static int tri_point(Gsk *g, const float *p, float *t, int flag) {
    float e1[4], e0[4], e2[4], n[4], x[4], c0[4], c1[4], c2[4];
    sub4(e1, t, t + 8);
    sub4(e0, t + 8, t + 4);
    sub4(e2, t + 4, t);
    cross4(n, e0, e1);
    sub4(x, p, t + 4);
    cross4(c0, x, e0);
    sub4(x, p, t + 8);
    cross4(c1, x, e1);
    sub4(x, p, t);
    cross4(c2, x, e2);
    float b[4];
    b[0] = (c0[0] * n[0] + c0[1] * n[1]) + c0[2] * n[2];
    b[1] = (c1[0] * n[0] + c1[1] * n[1]) + c1[2] * n[2];
    b[2] = (c2[0] * n[0] + c2[1] * n[1]) + c2[2] * n[2];
    b[3] = b[2];
    int m = sign_bit(b[0]) | sign_bit(b[1]) << 1 | sign_bit(b[2]) << 2;
    copy4(&g->f[G_BAR], b);
    if (!flag) return m;
    copy4(&g->f[G_N], n);
    if (m != 7) return m;
    float ab[4];
    sub4(ab, &g->f[GB(0)], &g->f[GA(0)]);
    if (!sign_bit(dot3(n, ab))) return 7;
    neg4(&g->f[G_N]);
    float tmp[4];
    copy4(tmp, t);
    copy4(t, t + 4);
    copy4(t + 4, tmp);
    copy4(tmp, t + 16);
    copy4(t + 16, t + 20);
    copy4(t + 20, tmp);
    float s = g->f[G_BAR];
    g->f[G_BAR] = g->f[G_BAR + 1];
    g->f[G_BAR + 1] = s;
    return 7;
}

/* two faces both outside: keep the one whose ... (the edge test of Havok's tetrahedron step) */
static int tet_tie(const float *t, const float *p, float *e) {
    for (int i = 0; i < 3; i++) {
        int c = T636(i), d = T634[i];
        if (e[c] < 0.0f || e[d] < 0.0f) continue;
        const float *ti = t + 4 * i;
        float tc[4], t3[4], td[4], pp[4];
        sub4(tc, t + 4 * c, ti);
        sub4(t3, t + 12, ti);
        sub4(td, t + 4 * d, ti);
        sub4(pp, p, ti);
        float a14 = dot3(pp, tc), a1c = dot3(pp, td), a18 = dot3(t3, tc), a10 = dot3(t3, td);
        if ((XR)a18 * a1c <= (XR)a10 * a14)
            e[c] = -1.0f;
        else
            e[d] = -1.0f;
    }
    if (e[0] > 0.0f) return 0;
    if (e[1] > 0.0f) return 1;
    if (e[2] > 0.0f) return 2;
    return -1;
}
/* the point p against the tetrahedron t[0..3] (t3 the newest vertex): the face (of the three through t3)
 * the point is most outside of, by signed squared distance; returns the index of the vertex opposite it (-1: inside
 * all three by less than 1e-6) */
static int tet_point(const float *t, const float *p, float s) {
    float u[4], v[4], n[3][4], q[4], e[4], r[3];
    /* (t2 - t1) x (t3 - t1) */
    sub4(u, t + 8, t + 4);
    sub4(v, t + 12, t + 4);
    cross4(n[0], u, v);
    /* (t0 - t2) x (t3 - t2) */
    sub4(u, t, t + 8);
    sub4(v, t + 12, t + 8);
    cross4(n[1], u, v);
    /* (t1 - t0) x (t3 - t0) */
    sub4(u, t + 4, t);
    sub4(v, t + 12, t);
    cross4(n[2], u, v);
    sub4(q, p, t + 12);
    for (int k = 0; k < 4; k++) q[k] *= s;
    for (int i = 0; i < 3; i++) e[i] = (n[i][0] * q[0] + n[i][1] * q[1]) + n[i][2] * q[2];
    e[3] = e[2];
    for (int i = 0; i < 3; i++) {
        float nn = dot3(n[i], n[i]);
        r[i] = nn == 0.0f ? 3.4028235e38f : (float)((XR)(e[i] * fabsf(e[i])) / nn);
    }
    /* the largest (L, its index) and the second (S) */
    float mx, mn;
    int ix;
    if (r[0] <= r[1]) {
        mx = r[1];
        mn = r[0];
        ix = 1;
    } else {
        mx = r[0];
        mn = r[1];
        ix = 0;
    }
    float L, S;
    if (mx <= r[2]) {
        L = r[2];
        S = mx;
        ix = 2;
    } else {
        L = mx;
        S = mn <= r[2] ? r[2] : mn;
    }
    if (L < 1.0000001e-6f) return -1;
    if ((XR)L > (XR)1.1 * S) return ix; /* 1.1: the double */
    return tet_tie(t, p, e);
}

/* the segment s[0..1] against the triangle t[0..2] (each with its mirror 16 floats on); ns / nt their
 * counts; first: the simplex just grew from an edge (dimension 2). Returns 1 when the segment crosses the triangle,
 * 0 when one end projects into it (the simplex keeps that end), 2 when an edge of the triangle is kept. */
static int seg_tri(Gsk *g, float *s, float *t, int *ns, int *nt, int first, int side) {
    float u[4], v[4];
    if (first) {
        float n[4], x[4];
        sub4(u, t + 4, t + 8);
        sub4(v, t, t + 8);
        cross4(n, u, v);
        sub4(x, s, t);
        float d0 = dot3(n, x);
        sub4(x, s + 4, t);
        float d1 = dot3(n, x);
        if ((sign_bit(d0) ^ sign_bit(d1)) & 1) {
            float tt = d0 / (d0 - d1), p[4];
            for (int k = 0; k < 4; k++) p[k] = (1.0f - tt) * s[k] + tt * s[4 + k];
            if (tri_point(g, p, t, 0) == 7) return 1;
        } else {
            if (fabsf(d1) < fabsf(d0)) {
                float tmp[4];
                copy4(tmp, s);
                copy4(s, s + 4);
                copy4(s + 4, tmp);
                copy4(tmp, s + 16);
                copy4(s + 16, s + 20);
                copy4(s + 20, tmp);
            }
            if (tri_point(g, s, t, 1) == 7) {
                (*ns)--;
                return 0;
            }
        }
        float e[4], o1[12], o2[12];
        sub4(e, s + 4, s);
        seg_seg(s, e, t + 8, u, o1);
        seg_seg(s, e, t + 8, v, o2);
        int k = o1[8] <= o2[8] ? 0 : 1;
        copy4(t + 4 * k, t + 8);
        copy4(t + 4 * (k + 4), t + 24);
        (*nt)--;
        return 2;
    }
    float ob[4];
    copy4(ob, &g->f[G_BAR]);
    const float *n = &g->f[G_N];
    float x[4];
    sub4(x, s + 4, t);
    float d1 = dot3(n, x);
    sub4(x, s, t);
    float d0 = dot3(n, x);
    if (sign_bit(d0 * d1)) {
        float tt = d0 / (d0 - d1), p[4];
        for (int k = 0; k < 4; k++) p[k] = (1.0f - tt) * s[k] + tt * s[4 + k];
        if (tri_point(g, p, t, 0) == 7) return 1;
    }
    int r = tri_point(g, s + 4, t, 0);
    const float *nb = &g->f[G_BAR];
    if (r == 7) {
        (*ns)--;
        copy4(s, s + 4);
        copy4(s + 16, s + 20);
        g->i[G_FLAG] = side;
        return 0;
    }
    int keep; /* 0: drop t2; 1: t1 = t2; 2: t0 = t2 */
    switch (r) {
        case 6: keep = 2; break;
        case 5: keep = 1; break;
        case 3: keep = 0; break;
        case 1: keep = ((XR)(nb[2] - ob[2]) * ob[1] < (XR)(nb[1] - ob[1]) * ob[2]) ? 0 : 1; break;
        case 2: keep = ((XR)(nb[0] - ob[0]) * ob[2] < (XR)(nb[2] - ob[2]) * ob[0]) ? 2 : 0; break;
        case 4: keep = ((XR)(nb[1] - ob[1]) * ob[0] < (XR)(nb[0] - ob[0]) * ob[1]) ? 1 : 2; break;
        default: keep = 2; break;
    }
    (*nt)--;
    if (keep == 1) {
        copy4(t + 4, t + 8);
        copy4(t + 20, t + 24);
    } else if (keep == 2) {
        copy4(t, t + 8);
        copy4(t + 16, t + 24);
    }
    return 2;
}

/* the simplex step of: reduce the simplex to the part nearest the origin of the Minkowski
 * difference and set the direction (G_N); the penetration routine runs the same step. 0: kept (G_DIM =
 * nB), 1: degenerate (inside a tetrahedron, a crossing segment, or a pair the dispatch has no case for) */
static int simplex_step(Gsk *g) {
    int *nA = &g->i[G_NA], *nB = &g->i[G_NB];
    float *n = &g->f[G_N];
    for (;;) { /* the dispatch on (nA, nB) */
        int sw = (*nA << 3 | *nB);
        float *A = &g->f[GA(0)], *B = &g->f[GB(0)], *Bl = &g->f[GBL(0)];
        switch (sw) {
            case 0x09: goto c11;
            case 0x0a: goto c12;
            case 0x0b: goto c13;
            case 0x0c: { /* (1, 4) */
                int ix = tet_point(B, A, -1.0f);
                if (ix < 0) {
                    return 1;
                }
                (*nB)--;
                copy4(B + 4 * ix, B + 12);
                copy4(Bl + 4 * ix, Bl + 12);
                goto c13;
            }
            case 0x11: goto c21;
            case 0x12: goto c22;
            case 0x13:
            case 0x1a: { /* (2, 3) / (3, 2) */
                int r = sw == 0x13 ? seg_tri(g, A, B, nA, nB, g->i[G_DIM] == 2, 1)
                                   : seg_tri(g, B, A, nB, nA, g->i[G_DIM] == 2, -1);
                if (r == 1) {
                    return 1;
                }
                if (r != 2) goto keep;
                goto c22;
            }
            case 0x19: goto c31;
            case 0x21: { /* (4, 1) */
                int ix = tet_point(A, B, 1.0f);
                if (ix < 0) {
                    return 1;
                }
                (*nA)--;
                copy4(A + 4 * ix, A + 12);
                goto c31;
            }
            default: return 1;
        }
    c13:
        { /* (1, 3) */
            float *A = &g->f[GA(0)], *B = &g->f[GB(0)], *Bl = &g->f[GBL(0)];
            int r = tri_point(g, A, B, 1);
            if (r == 7) goto keep;
            int k = T62C[r];
            if (k < 0) {
                k += 8;
                if (k > 3) k = 1;
                (*nB)--;
                copy4(B + 4 * k, B + 8);
                copy4(Bl + 4 * k, Bl + 8);
                goto c12;
            }
            int d = T634[k], cc = T636(k);
            float x[4], y[4], z[4];
            sub4(x, A, B + 4 * k);
            sub4(y, B + 4 * d, B + 4 * k);
            sub4(z, B + 4 * cc, B + 4 * k);
            float t1 = dot3(x, y);
            *nB = 2;
            if (sign_bit(t1)) {
                copy4(B + 4 * d, B + 8);
                copy4(Bl + 4 * d, Bl + 8);
                if (!sign_bit(dot3(x, z))) continue;
                if (cc == *nB) cc = d;
                *nB = 1;
                copy4(B + 4 * cc, B + 4);
                copy4(Bl + 4 * cc, Bl + 4);
                continue;
            }
            copy4(B + 4 * cc, B + 8);
            copy4(Bl + 4 * cc, Bl + 8);
            continue;
        }
    c31:
        { /* (3, 1) */
            float *A = &g->f[GA(0)], *B = &g->f[GB(0)];
            int r = tri_point(g, B, A, -1);
            if (r == 7) goto keep;
            int k = T62C[r];
            if (k < 0) {
                k += 8;
                if (k > 3) k = 1;
                (*nA)--;
                copy4(A + 4 * k, A + 8);
                goto c21;
            }
            int d = T634[k], cc = T636(k);
            float x[4], y[4], z[4];
            sub4(x, B, A + 4 * k);
            sub4(y, A + 4 * d, A + 4 * k);
            sub4(z, A + 4 * cc, A + 4 * k);
            float t1 = dot3(x, y);
            *nA = 2;
            if (sign_bit(t1)) {
                copy4(A + 4 * d, A + 8);
                if (!sign_bit(dot3(x, z))) continue;
                if (cc == *nA) cc = d;
                *nA = 1;
                copy4(A + 4 * cc, A + 4);
                continue;
            }
            copy4(A + 4 * cc, A + 8);
            continue;
        }
    c22:
        { /* (2, 2) */
            float *A = &g->f[GA(0)], *B = &g->f[GB(0)], *Bl = &g->f[GBL(0)];
            float e1[4], e2[4];
            sub4(e1, A + 4, A);
            sub4(e2, B + 4, B);
            int code = seg_seg(A, e1, B, e2, &g->f[G_SEG]);
            if (code) {
                if (code & 1) {
                    copy4(A, A + 4);
                    *nA = 1;
                } else if (code & 2)
                    *nA = 1;
                if (code & 4) {
                    copy4(B, B + 4);
                    copy4(Bl, Bl + 4);
                    *nB = 1;
                } else if (code & 8)
                    *nB = 1;
                continue;
            }
            cross4(n, e1, e2);
            float x[4];
            sub4(x, A, B);
            if (sign_bit(dot3(n, x))) goto keep;
            neg4(n);
            goto keep;
        }
    c12:
        { /* (1, 2) */
            float *A = &g->f[GA(0)], *B = &g->f[GB(0)], *Bl = &g->f[GBL(0)];
            float e[4], x0[4], x1[4];
            sub4(e, B + 4, B);
            sub4(x0, B, A);
            sub4(x1, B + 4, A);
            float t7 = dot3(x1, e), t6 = dot3(x0, e);
            if (sign_bit(t7) != sign_bit(t6)) {
                float cc[4];
                cross4(cc, x1, x0);
                cross4(n, cc, e);
                goto keep;
            }
            if (sign_bit(t7)) {
                copy4(B, B + 4);
                copy4(Bl, Bl + 4);
            }
            (*nB)--;
            goto c11;
        }
    c21:
        { /* (2, 1) */
            float *A = &g->f[GA(0)], *B = &g->f[GB(0)];
            float e[4], x0[4], x1[4];
            sub4(e, A + 4, A);
            sub4(x0, A, B);
            sub4(x1, A + 4, B);
            float t7 = dot3(x1, e), t6 = dot3(x0, e);
            if (sign_bit(t7) != sign_bit(t6)) {
                float cc[4];
                cross4(cc, x1, x0);
                cross4(n, e, cc);
                goto keep;
            }
            if (sign_bit(t7)) {
                copy4(A, A + 4);
                copy4(A + 16, A + 20);
            }
            (*nA)--;
            goto c11;
        }
    c11: /* (1, 1) */
        sub4(n, &g->f[GB(0)], &g->f[GA(0)]);
    keep:
        g->i[G_DIM] = *nB;
        return 0;
    }
}

/* ------------------------------------------------------------------ the penetration */
/* When the GSK's cores overlap (its walk degenerates or converges at the origin) the Xbox code runs Havok's
 * penetration-depth search: an expanding polytope over the Minkowski difference A - B ("TtPenetration"), then the GSK's
 * simplex step again over the result with the polytope's normal. */
#define FB(x) (((FU){ .u = (x) }).f)
typedef struct PenEdge PenEdge;
typedef struct PenFace PenFace;
/* 0x20: the point, +0x10 the horizon link */
typedef struct {
    float p[4];
    PenEdge *link;
} PenVert;
struct PenEdge {
    PenVert *v;
    PenEdge *next;
    PenEdge *twin;
    PenFace *face;
}; /* 0x10 */
struct PenFace {
    float n[4];
    float d;
    PenEdge e[3];
    uint8_t flag;
}; /* 0x50: the plane, the edges, +0x44 */
typedef struct {  /* 0x27f0 bytes on the Xbox stack */
    float lo, hi; /* +0 / +4: the visibility window of the step */
    /* +8: faces removed, reused first */
    PenFace *del[100];
    int ndel;
    /* +0x1b0 */
    PenFace f[100];
    int nf;
    /* +0x2100 */
    PenVert v[55];
    int nv;
} PenPoly;
/* A's points, B's (B's space) */
typedef struct {
    float A[4][4], Bl[4][4];
    int cnt;
} PenSimplex;
typedef struct {
    GskXf xf;
    const GskShape *a, *b;
    PenSimplex *s;
    int iter;
    float (*d)[4];
} PenCtx;

/* the barycentric weights of p's projection on the triangle a b c (the x87 parts in double); a degenerate
 * triangle falls back to its longest edge */
static void tri_bary(const float *p, const float *a, const float *b, const float *c, float *o) {
    float e1[4], e2[4], x[4];
    sub4(e1, a, b);
    sub4(e2, c, b);
    float s8 = dot3(e1, e1), s10 = dot3(e2, e2), sc = dot3(e2, e1);
    XR det = (XR)s10 * s8 - (XR)sc * sc;
    if (det > 0.0) {
        float detf = (float)det;
        XR inv = 1.0 / detf;
        sub4(x, b, p);
        float s18 = dot3(x, e1), s1c = dot3(x, e2);
        XR u = (XR)s1c * sc - (XR)s18 * s10;
        float v = (float)((XR)sc * s18 - (XR)s1c * s8);
        o[0] = (float)(u * inv);
        o[1] = (float)((((XR)detf - u) - v) * inv);
        o[2] = (float)(v * inv);
        return;
    }
    float ac[4];
    sub4(ac, a, c);
    float sac = dot3(ac, ac);
    if (s8 >= s10) {
        if (!(sac >= s8)) { /* a-b the longest */
            sub4(x, p, b);
            XR q = (XR)dot3(x, e1) / s8;
            o[2] = 0.0f;
            o[0] = (float)q;
            o[1] = (float)(1.0 - q);
            return;
        }
        o[1] = 0.0f; /* a-c */
        if (sac > 0.0f) {
            sub4(x, p, c);
            XR q = (XR)dot3(x, ac) / sac;
            o[0] = (float)q;
            o[2] = (float)(1.0 - q);
        } else {
            o[0] = 0.0f;
            o[2] = 0.0f;
        }
        return;
    }
    if (!(sac >= s10)) { /* b-c */
        sub4(x, p, b);
        XR q = (XR)dot3(x, e2) / s10;
        o[0] = 0.0f;
        o[2] = (float)q;
        o[1] = (float)(1.0 - q);
        return;
    }
    /* a-c */
    sub4(x, p, c);
    XR q = (XR)dot3(x, ac) / sac;
    o[1] = 0.0f;
    o[0] = (float)q;
    o[2] = (float)(1.0 - q);
}

/* A's support along d, B's along -d (R^T, in B's space), B's in A's space: o = A (4), B local (4), B (4) */
static void pen_support(const PenCtx *c, const float *d, float *o) {
    float nd[4], db[4];
    gsk_support(c->a, d, o);
    copy4(nd, d);
    neg4(nd);
    for (int k = 0; k < 3; k++) db[k] = (c->xf.c[k][0] * nd[0] + c->xf.c[k][1] * nd[1]) + c->xf.c[k][2] * nd[2];
    db[3] = db[2];
    gsk_support(c->b, db, o + 4);
    xf_point(&c->xf, o + 4, o + 8);
}
static void pen_add(PenCtx *c, const float *v) {
    PenSimplex *s = c->s;
    sub4(c->d[s->cnt], v, v + 8);
    copy4(s->A[s->cnt], v);
    copy4(s->Bl[s->cnt], v + 4);
    s->cnt++;
}
/* the support along d or -d, whichever moves A - B farther from the first point; o[12] that distance */
static void pen_far(PenCtx *c, const float *d, float *o) {
    float nd[4], t[12], x[4];
    copy4(nd, d);
    neg4(nd);
    pen_support(c, d, t);
    pen_support(c, nd, o);
    sub4(x, t, t + 8);
    sub4(x, x, c->d[0]);
    float s1 = dot3(x, d);
    sub4(x, o, o + 8);
    sub4(x, x, c->d[0]);
    float s2 = dot3(x, nd);
    if (s1 < s2) {
        o[12] = s2;
        return;
    }
    memcpy(o, t, sizeof(t));
    o[12] = s1;
}
/* the axis of d's smallest component zeroed, the other two swapped with one negated */
static void perp(const float *d, float *v) {
    float a0 = fabsf(d[0]), a1 = fabsf(d[1]), a2 = fabsf(d[2]), m = a0;
    int lo = 0, i1 = 1, i2 = 2;
    if (a1 < a0) {
        m = a1;
        i1 = 0;
        lo = 1;
    }
    if (a2 < m) {
        i2 = lo;
        lo = 2;
    }
    float x = d[i1];
    v[lo] = 0.0f;
    v[i1] = d[i2];
    v[i2] = -x;
}
/* the first point along the bodies' offset (-t, or +y when it is under 0.001); 1 when it is the origin */
static int pen_first(PenCtx *c, float *out) {
    float d[4], t[12];
    copy4(d, c->xf.t);
    neg4(d);
    if (dot3(d, d) <= 0.001f) {
        d[0] = 0.0f;
        d[1] = 1.0f;
        d[2] = 0.0f;
        d[3] = 0.0f;
    }
    pen_support(c, d, t);
    pen_add(c, t);
    float s = dot3(c->d[0], c->d[0]);
    if (!(s <= FB(0x358637beu))) return 0; /* 1.0000001e-6 */
    copy4(out, d);
    copy4(out + 4, t);
    out[8] = sqrtf(s);
    out[9] = 0.5f;
    return 1;
}
/* the support along the first point or against it */
static void pen_second(PenCtx *c) {
    float t1[12], t2[12], x[4], nd[4];
    pen_support(c, c->d[0], t1);
    sub4(x, t1, t1 + 8);
    sub4(x, x, c->d[0]);
    float s1 = dot3(x, x);
    copy4(nd, c->d[0]);
    neg4(nd);
    pen_support(c, nd, t2);
    sub4(x, t2, t2 + 8);
    sub4(x, x, c->d[0]);
    float s2 = dot3(x, x);
    pen_add(c, s1 < s2 ? t2 : t1);
}
/* along a perpendicular of the segment, or the other */
static void pen_third(PenCtx *c) {
    float d[4], v[4] = { 0, 0, 0, 0 }, n[4], ta[13], tb[13]; /* GERA: v.w is a stale stack word on the Xbox */
    sub4(d, c->d[0], c->d[1]);
    perp(d, v);
    cross4(n, d, v);
    float r = rsqrt_newton(dot3(v, v));
    for (int k = 0; k < 4; k++) v[k] = r * v[k];
    r = rsqrt_newton(dot3(n, n));
    for (int k = 0; k < 4; k++) n[k] = r * n[k];
    pen_far(c, v, ta);
    pen_far(c, n, tb);
    pen_add(c, ta[12] > tb[12] ? ta : tb);
}
/* three values from Park-Miller-like steps of the seed, scaled into (lo, hi) as the Xbox does */
static void pen_jitter(int seed, float lo, float hi, float *o) {
    XR range = (XR)hi - (XR)lo;
    uint32_t s = (uint32_t)seed;
    for (int k = 0; k < 3; k++) {
        s = (0x3039u - s * 0x3e39b193u) & 0x7fffffffu;
        o[k] = (float)(((XR)(int32_t)s * FB(0x30000000u) + lo) * range);
    }
    o[3] = 0.0f; /* GERA: a stale stack word on the Xbox (t.w only) */
}

/* ---- the polytope */
static void poly_plane(PenFace *f) {
    float a[4], b[4], n[4];
    sub4(a, f->e[0].v->p, f->e[1].v->p);
    sub4(b, f->e[1].v->p, f->e[2].v->p);
    cross4(n, a, b);
    float r = rsqrt_newton(dot3(n, n));
    for (int k = 0; k < 4; k++) f->n[k] = r * n[k];
    f->d = dot3(f->n, f->e[0].v->p);
}
/* the tetrahedron's faces (vertex, twin face, twin edge for each edge), as the table's byte offsets / size */
static const uint8_t TET[12][3] = { { 0, 2, 2 }, { 2, 3, 0 }, { 1, 1, 0 }, { 0, 0, 2 }, { 1, 3, 2 }, { 3, 2, 0 },
                                    { 0, 1, 2 }, { 3, 3, 1 }, { 2, 0, 0 }, { 1, 0, 1 }, { 2, 2, 1 }, { 3, 1, 1 } };
static void poly_init(PenPoly *P, float (*d)[4]) {
    P->ndel = 0;
    P->nf = 0;
    P->nv = 4;
    for (int i = 0; i < 4; i++) {
        copy4(P->v[i].p, d[i]);
        P->v[i].link = NULL;
    }
    P->nf = 4;
    for (int fi = 0, j = 0; fi < 4; fi++) {
        PenFace *f = &P->f[fi];
        f->e[0].next = &f->e[1];
        f->e[1].next = &f->e[2];
        f->flag = 0;
        f->e[2].next = &f->e[0];
        for (int k = 0; k < 3; k++, j++) {
            f->e[k].face = f;
            f->e[k].v = &P->v[TET[j][0]];
            f->e[k].twin = &P->f[TET[j][1]].e[TET[j][2]];
        }
    }
    poly_plane(&P->f[3]);
    float x[4];
    sub4(x, P->v[0].p, P->v[1].p);
    if (dot3(x, P->f[3].n) > 0.0f) { /* the fourth point on the wrong side: swap 0 and 1 */
        P->f[2].e[0].v = P->f[1].e[0].v = P->f[0].e[0].v = &P->v[1];
        P->f[3].e[0].v = P->f[1].e[1].v = P->f[0].e[2].v = &P->v[0];
    }
    for (int i = 0; i < 4; i++) poly_plane(&P->f[i]);
}
/* the face nearest the origin (the first of ties) */
static PenFace *poly_min(PenPoly *P) {
    PenFace *b = &P->f[0];
    for (int i = 1; i < P->nf; i++)
        if (P->f[i].d < b->d) b = &P->f[i];
    return b;
}
static void poly_reset(PenPoly *P) {
    for (int i = 0; i < P->nf; i++) P->f[i].flag = 0;
    for (int i = 0; i < P->nv; i++) P->v[i].link = NULL;
}
/* 1 the face sees w (by more than lo; hi drops to the least such distance), 2 not (lo rises to its distance
 * + 1e-5), 4 when the window has closed */
static int poly_classify(PenPoly *P, PenFace *f, const float *w) {
    float x[4];
    sub4(x, w, f->e[0].v->p);
    float s = dot3(f->n, x);
    int r = 1;
    if (s > P->lo) {
        if (s < P->hi) P->hi = s;
    } else {
        XR t = (XR)s + (XR)FB(0x3727c5acu); /* 1e-5 */
        if (!(t <= P->lo)) P->lo = (float)t;
        r = 2;
    }
    return P->lo >= P->hi ? 4 : r;
}
/* the faces w sees, depth first from f (each removed: d = FLT_MAX, onto the freed list); the edges facing
 * the hidden neighbours are the horizon (each start vertex links its edge; the count and the last one out) */
static int poly_dfs(PenPoly *P, int *cnt, PenEdge **list, PenFace *f, const float *w) {
    int r = 0;
    for (int i = 0; i < 3; i++) {
        PenEdge *t = f->e[i].twin;
        PenFace *nb = t->face;
        if (!nb->flag) {
            int c = poly_classify(P, nb, w);
            nb->flag = (uint8_t)c;
            if (c == 1) {
                r = poly_dfs(P, cnt, list, nb, w);
                if (r == 2) break;
            } else if (c == 4) {
                r = 2;
                break;
            }
        }
        if (nb->flag == 2) {
            t->v->link = t;
            (*cnt)++;
            *list = t;
        }
    }
    f->d = FLT_MAX;
    P->del[P->ndel++] = f;
    return r;
}
static int poly_horizon(PenPoly *P, int *cnt, PenEdge **list, PenFace *f, const float *w) {
    *list = NULL;
    *cnt = 0;
    P->hi = FLT_MAX;
    P->lo = FB(0x3727c5acu);
    int c = poly_classify(P, f, w);
    f->flag = (uint8_t)c;
    if (c == 1) return poly_dfs(P, cnt, list, f, w);
    return 2;
}
/* w becomes a vertex; one new face per horizon edge (freed faces first, from the end of
 * the list), stitched around the horizon; 2 when the horizon does not close */
static int poly_add(PenPoly *P, int cnt, PenEdge *list, const float *w) {
    PenVert *nv = &P->v[P->nv++];
    nv->link = NULL;
    copy4(nv->p, w);
    PenFace *L[100];
    int nL = 0;
    if (cnt) {
        for (int k = P->ndel - 1; k >= 0; k--) {
            L[nL++] = P->del[k];
            P->ndel--;
            if (!--cnt) break;
        }
        while (cnt > 0) {
            L[nL++] = &P->f[P->nf++];
            cnt--;
        }
    }
    int r = 0;
    PenEdge *e = list;
    for (int i = 0; i < nL; i++) {
        if (!e) {
            r = 2;
            break;
        }
        PenFace *f = L[i], *nx = i + 1 < nL ? L[i + 1] : L[0];
        f->e[0].face = f;
        f->e[1].face = f;
        f->e[2].face = f;
        f->e[1].next = &f->e[2];
        f->e[2].next = &f->e[0];
        f->e[0].next = &f->e[1];
        f->e[0].v = e->next->v;
        f->e[1].v = e->v;
        f->e[2].v = nv;
        e->twin = &f->e[0];
        f->e[0].twin = e;
        nx->e[1].twin = &f->e[2];
        f->e[2].twin = &nx->e[1];
        poly_plane(f);
        e = e->next->v->link;
    }
    poly_reset(P);
    return list == e ? r : 2;
}
/* from f across an edge the origin lies beyond, to a neighbour not much nearer (d at least 0.9 of f0's, or
 * any when f0's is not positive), until none or a face seen before */
static PenFace *poly_walk(PenPoly *P, PenFace *f0) {
    poly_reset(P);
    PenFace *f = f0;
    PenEdge *skip = NULL;
    int done = 0;
    while (!done) {
        f->flag = 3;
        int k;
        for (k = 0; k < 3; k++) {
            PenEdge *e = &f->e[k];
            if (e == skip) continue;
            float a[4], ed[4], c[4];
            copy4(a, e->v->p);
            sub4(ed, e->next->v->p, a);
            cross4(c, ed, f->n);
            if (!(dot3(c, a) < FB(0xb8d1b717u))) continue; /* -1e-4 */
            PenFace *nb = e->twin->face;
            if (f0->d > 0.0f && (XR)f0->d * FB(0x3f666666u) > nb->d) continue;
            skip = e->twin;
            done = nb->flag == 3;
            f = nb;
            break;
        }
        if (k == 3) break;
    }
    return f;
}

/* the expanding polytope from the simplex S (counts 1 .. 4; D = A - B). out: the normal (from A towards B,
 * w unset), the point on A, the depth, 0.5. Returns 0, 1 (the polytope is full: 55 points or 100 faces) or 2 (no
 * result after 20 restarts, or a flat simplex) */
/* GERA: static, not the Xbox's 12 KB stack frame (one thread) */
static PenPoly g_pen_poly;
static float g_pen_a[55][4], g_pen_b[55][4];
static int pen_epa(PenCtx *c, float *out) {
    PenPoly *P = &g_pen_poly;
    PenSimplex *S = c->s;
    float (*D)[4] = c->d;
    static const float zero[4] = { 0, 0, 0, 0 };
    PenFace *f = NULL;
    int ret = 0;
    for (;;) {
        int e = -1;
        switch (S->cnt) {
            case 0: goto c0;
            case 1: goto c1;
            case 2: goto c2;
            case 3: goto c3;
            case 4: goto c4;
            default: goto poly;
        }
    c4:
        { /* a tetrahedron, unless flat */
            float a[4], b[4], n[4], x[4];
            sub4(a, D[0], D[1]);
            sub4(b, D[1], D[2]);
            cross4(n, a, b);
            sub4(x, D[3], D[0]);
            if (!(fabsf(dot3(x, n)) <= 0.001f)) goto poly;
            if (e >= 3) return 2;
            S->cnt--;
        }
    c3:
        { /* a triangle, unless a line */
            float a[4], b[4], n[4];
            sub4(a, D[0], D[1]);
            sub4(b, D[1], D[2]);
            cross4(n, a, b);
            float nn = dot3(n, n);
            if (nn != 0.0f) {
                float t[13];
                e = 3;
                pen_far(c, n, t);
                if (t[12] < 0.001f) { /* the origin in the triangle's plane */
                    float r = rsqrt_newton(dot3(n, n)), w[3];
                    for (int k = 0; k < 4; k++) out[k] = r * n[k];
                    out[8] = 0.0f;
                    tri_bary(zero, D[0], D[1], D[2], w);
                    for (int k = 0; k < 4; k++)
                        out[4 + k] = (w[0] * S->A[0][k] + w[1] * S->A[1][k]) + w[2] * S->A[2][k];
                    out[9] = 0.5f;
                    return 0;
                }
                pen_add(c, t);
                goto c4;
            }
            if (e >= 2) { /* on a line through the origin */
                float d[4];
                out[8] = 0.0f;
                sub4(d, D[0], D[1]);
                perp(d, out);
                float r = rsqrt_newton(dot3(out, out));
                for (int k = 0; k < 4; k++) out[k] = r * out[k];
                float s = (fabsf(D[0][0]) + fabsf(D[0][1])) + fabsf(D[0][2]);
                float fr = (float)((XR)s / (((XR)s + s) + (XR)FB(0x34000000u)));
                for (int k = 0; k < 4; k++) out[4 + k] = (1.0f - fr) * S->A[0][k] + fr * S->A[1][k];
                out[9] = 0.5f;
                return 0;
            }
            S->cnt--;
        }
    c2:
        {
            float x[4];
            sub4(x, D[0], D[1]);
            if (!(dot3(x, x) <= FB(0x358637beu))) {
                e = 2;
                pen_third(c);
                goto c3;
            }
            if (e >= 2) return 2;
            S->cnt--;
        }
    c1:
        if (!(dot3(D[0], D[0]) <= FB(0x358637beu))) {
            e = 1;
            pen_second(c);
            goto c2;
        }
        if (e >= 0) return 2;
        S->cnt--;
    c0:
        if (pen_first(c, out)) return 0;
        e = 0;
        goto c1;
    poly:
        {
            poly_init(P, D);
            ret = 0;
            int na = 4;
            for (int i = 0; i < 4; i++) {
                copy4(g_pen_a[i], S->A[i]);
                copy4(g_pen_b[i], S->Bl[i]);
            }
            for (;;) {
                float t[12], w[4], m[3][4], o[3];
                f = poly_min(P);
                pen_support(c, f->n, t);
                sub4(w, t, t + 8);
                for (int k = 0; k < 3; k++) sub4(m[k], w, f->e[k].v->p);
                for (int k = 0; k < 3; k++) o[k] = (m[k][0] * f->n[0] + m[k][1] * f->n[1]) + m[k][2] * f->n[2];
                if (o[0] < 0.001f || o[1] < 0.001f || o[2] < 0.001f) goto result; /* the face is the boundary */
                int cnt = 0;
                PenEdge *list;
                if (poly_horizon(P, &cnt, &list, f, w)) goto restart;
                if (!(P->nv < 55)) {
                    ret = 1;
                    goto result;
                }
                if ((100 - P->nf) + P->ndel < cnt) {
                    ret = 1;
                    goto result;
                }
                int r = poly_add(P, cnt, list, w);
                copy4(g_pen_a[na], t);
                copy4(g_pen_b[na], t + 4);
                na++;
                if (r) goto restart;
            }
        }
    restart: /* from the first point, then from nudged offsets */
        if (++c->iter == 1)
            S->cnt = 1;
        else if (c->iter >= 20) {
            ret = 2;
            goto result;
        } else {
            float j[4];
            S->cnt = 0;
            pen_jitter(c->iter, FB(0xb8d1b717u), FB(0x38d1b717u), j);
            for (int k = 0; k < 4; k++) c->xf.t[k] = j[k] + c->xf.t[k];
        }
    }
result:
    { /* walk to the face the origin projects into */
        float w[3];
        for (int it = 0;;) {
            copy4(D[0], f->e[0].v->p);
            copy4(D[1], f->e[1].v->p);
            copy4(D[2], f->e[2].v->p);
            tri_bary(zero, D[0], D[1], D[2], w);
            if (!(w[0] < 0.0f) && !(w[1] < 0.0f) && !(w[2] < 0.0f)) break;
            f = poly_walk(P, f);
            if (++it >= 10) break;
        }
        for (int k = 0; k < 3; k++) {
            int i = (int)(f->e[k].v - P->v);
            copy4(S->A[k], g_pen_a[i]);
            copy4(S->Bl[k], g_pen_b[i]);
        }
        S->cnt = 3;
        for (int k = 0; k < 4; k++) out[4 + k] = (w[0] * S->A[0][k] + w[1] * S->A[1][k]) + w[2] * S->A[2][k];
        out[8] = -f->d;
        copy4(out, f->n);
        neg4(out);
        return ret;
    }
}

/* lanes 0..2 of |a - b| none above 0 (the zero vector, compared lane-wise) */
static int same3(const float *a, const float *b) {
    for (int k = 0; k < 3; k++)
        if (0.0f < fabsf(a[k] - b[k])) return 0;
    return 1;
}
/* a 3 + 3, 3 + 2 or 2 + 3 simplex back to four points: a point of one inside the other's triangle, else the
 * nearest pair of edges */
static void pen_reduce(Gsk *g) {
    int *nA = &g->i[G_NA], *nB = &g->i[G_NB];
    if (*nB == 3)
        for (int i = 0; i < *nA; i++)
            if (tri_point(g, &g->f[GA(i)], &g->f[GB(0)], 0) == 7) {
                copy4(&g->f[GA(0)], &g->f[GA(i)]);
                *nA = 1;
                return;
            }
    if (*nA == 3)
        for (int i = 0; i < *nB; i++)
            if (tri_point(g, &g->f[GB(i)], &g->f[GA(0)], 0) == 7) {
                copy4(&g->f[GBL(0)], &g->f[GBL(i)]);
                copy4(&g->f[GB(0)], &g->f[GB(i)]);
                *nB = 1;
                return;
            }
    float best = FLT_MAX;
    int ba = 0, bb = 0, ea = *nA == 3 ? 3 : 1, eb = *nB == 3 ? 3 : 1;
    for (int i = 0; i < ea; i++)
        for (int j = 0; j < eb; j++) {
            float da[4], db[4], o[12];
            sub4(da, &g->f[GA(T636(i))], &g->f[GA(i)]);
            sub4(db, &g->f[GB(T636(j))], &g->f[GB(j)]);
            seg_seg(&g->f[GA(i)], da, &g->f[GB(j)], db, o);
            if (o[8] < best) {
                best = o[8];
                ba = i;
                bb = j;
            }
        }
    if (ea == 3) {
        (*nA)--;
        copy4(&g->f[GA(T634[ba])], &g->f[GA(*nA)]);
    }
    if (eb == 3) {
        (*nB)--;
        copy4(&g->f[GBL(T634[bb])], &g->f[GBL(*nB)]);
        copy4(&g->f[GB(T634[bb])], &g->f[GB(*nB)]);
    }
}
/* the simplex as the polytope's start (padded to a tetrahedron where it can be), the search, then its face
 * as the simplex (duplicates dropped, B back in A's space, cut to four points) through the simplex step, with the
 * polytope's normal. Returns the search's code (0 = the depth found). */
static int gsk_penetration(Gsk *g, const GskShape *a, const GskShape *b, const GskXf *aTb) {
    int *nA = &g->i[G_NA], *nB = &g->i[G_NB];
    PenSimplex S;
    float D[4][4], out[10];
    /* GERA: stack words never read */
    memset(&S, 0, sizeof(S));
    memset(D, 0, sizeof(D));
    memset(out, 0, sizeof(out));
    float *A = &g->f[GA(0)], *B = &g->f[GB(0)], *Bl = &g->f[GBL(0)];
    copy4(S.A[0], A);
    sub4(D[0], A, B);
    copy4(S.Bl[0], Bl);
    S.cnt = 4;
    if (*nB >= 3) {
        sub4(D[1], A, B + 4);
        copy4(S.Bl[1], Bl + 4);
        sub4(D[2], A, B + 8);
        copy4(S.Bl[2], Bl + 8);
        copy4(S.A[1], A);
        copy4(S.A[2], A);
        if (*nB > 3) {
            sub4(D[3], A, B + 12);
            copy4(S.A[3], A);
            copy4(S.Bl[3], Bl + 12);
        } else if (*nA <= 1)
            S.cnt = 3;
        else {
            sub4(D[3], A + 4, B);
            copy4(S.A[3], A + 4);
            copy4(S.Bl[3], Bl);
        }
    } else if (*nA >= 3) {
        sub4(D[1], A + 4, B);
        copy4(S.A[1], A + 4);
        sub4(D[2], A + 8, B);
        copy4(S.A[2], A + 8);
        copy4(S.Bl[1], Bl);
        copy4(S.Bl[2], Bl);
        if (*nA > 3) {
            sub4(D[3], A + 12, B);
            copy4(S.A[3], A + 12);
            copy4(S.Bl[3], Bl);
        } else if (*nB <= 1)
            S.cnt = 3;
        else {
            sub4(D[3], A, B + 4);
            copy4(S.A[3], A);
            copy4(S.Bl[3], Bl + 4);
        }
    } else
        S.cnt = 1;
    PenCtx ctx; /* "TtPenetration" */
    ctx.xf = *aTb;
    ctx.a = a;
    ctx.b = b;
    ctx.s = &S;
    ctx.iter = 0;
    ctx.d = D;
    int r = pen_epa(&ctx, out);
    for (int i = 0; i < 3; i++) {
        copy4(&g->f[GA(i)], S.A[i]);
        copy4(&g->f[GBL(i)], S.Bl[i]);
    }
    float *n = &g->f[G_N];
    if (S.cnt == 1) {
        n[0] = 1.0f;
        n[1] = 0.0f;
        n[2] = 0.0f;
        n[3] = 0.0f;
        *nB = 1;
        *nA = 1;
        return r;
    }
    *nB = 3;
    *nA = 3;
    if (same3(A + 4, A + 8) || same3(A, A + 8)) *nA = 2;
    if (same3(A, A + 4)) {
        (*nA)--;
        copy4(A, &g->f[GA(*nA)]);
    }
    if (same3(Bl + 4, Bl + 8) || same3(Bl, Bl + 8)) (*nB)--;
    if (*nB >= 2 && same3(Bl, Bl + 4)) {
        (*nB)--;
        copy4(Bl, &g->f[GBL(*nB)]);
    }
    for (int i = 0; i < *nB; i++) xf_point(aTb, &g->f[GBL(i)], &g->f[GB(i)]);
    if (*nA + *nB > 4) pen_reduce(g);
    g->i[G_FLAG] = 0;
    simplex_step(g);
    copy4(n, out);
    neg4(n);
    return r;
}

int gsk_closest(Gsk *g, const GskShape *a, const GskShape *b, const GskXf *aTb, GskCache *c, float out[4]) {
    int *nA = &g->i[G_NA], *nB = &g->i[G_NB];
    if (c->nA < 1 || c->nB < 1 || c->nA + c->nB > 4) {
        c->nA = 1;
        c->nB = 1;
    } /* GERA guard (never seen) */
    *nA = c->nA;
    *nB = c->nB;
    gsk_convert(a, c->id, *nA, &g->f[GA(0)]);
    gsk_convert(b, c->id + *nA, *nB, &g->f[GBL(0)]);
    for (int i = 0; i < *nB; i++) xf_point(aTb, &g->f[GBL(i)], &g->f[GB(i)]);
    int ret = 0;
    float eps;
    {
        FU e;
        e.u = 0x2edbe6ffu;
        eps = e.f;
    }
    unsigned iter = 0;
    float *n = &g->f[G_N];
    for (;;) {
        eps = eps + eps;
        iter++;
        g->i[G_FLAG] = 0;
        int degen = simplex_step(g);
        {
            float ab[4];
            sub4(ab, &g->f[GB(0)], &g->f[GA(0)]);
            float nn = dot3(n, n), d = dot3(ab, n);
            if (degen || !((XR)eps * 1.1920929e-07 * nn < (XR)d * d * d)) {
                if (!(g->u[3] & 0xff))
                    ret = gsk_penetration(g, a, b, aTb);
                else {
                    if (*nA + *nB > 4) {
                        if (*nA > *nB) {
                            *nA = 3;
                            *nB = 1;
                        } else {
                            *nA = 1;
                            *nB = 3;
                        }
                    }
                    ret = 3;
                }
                goto done;
            }
            float thr = (float)((XR)nn * eps);
            int odd = iter & 1;
            if (odd && *nA != c->maxA && g->i[G_FLAG] != 1) { /* A first on odd steps */
                float *v = &g->f[GA(*nA)];
                gsk_support(a, n, v);
                float x[4];
                sub4(x, v, &g->f[GA(0)]);
                float t0 = dot3(x, n);
                if (fabsf(t0) * t0 > thr) {
                    int ok = 1;
                    if (*nA == 3) {
                        sub4(x, v, &g->f[GA(2)]);
                        float t = dot3(x, n);
                        if (fabsf(t) * t < thr) ok = 0;
                    }
                    if (ok && *nA >= 2) {
                        sub4(x, v, &g->f[GA(1)]);
                        float t = dot3(x, n);
                        if (fabsf(t) * t < thr) ok = 0;
                    }
                    if (ok) {
                        (*nA)++;
                        continue;
                    }
                }
            }
            if (*nB != c->maxB && g->i[G_FLAG] != -1) { /* B against -R^T n */
                float db[4];
                for (int k = 0; k < 3; k++) db[k] = (aTb->c[k][0] * n[0] + aTb->c[k][1] * n[1]) + aTb->c[k][2] * n[2];
                db[3] = db[2];
                neg4(db);
                float *v = &g->f[GBL(*nB)];
                gsk_support(b, db, v);
                float x[4];
                sub4(x, v, &g->f[GBL(0)]);
                float t0 = dot3(x, db);
                if (fabsf(t0) * t0 > thr) {
                    int ok = 1;
                    if (*nB == 3) {
                        sub4(x, v, &g->f[GBL(2)]);
                        float t = dot3(x, db);
                        if (fabsf(t) * t < thr) ok = 0;
                    }
                    if (ok && *nB >= 2) {
                        sub4(x, v, &g->f[GBL(1)]);
                        float t = dot3(x, db);
                        if (fabsf(t) * t < thr) ok = 0;
                    }
                    if (ok) {
                        xf_point(aTb, v, &g->f[GB(*nB)]);
                        (*nB)++;
                        continue;
                    }
                }
            }
            if (!odd && *nA != c->maxA && g->i[G_FLAG] != 1) { /* A after B on even steps */
                float *v = &g->f[GA(*nA)];
                gsk_support(a, n, v);
                float x[4];
                sub4(x, v, &g->f[GA(0)]);
                float t0 = dot3(x, n);
                if (fabsf(t0) * t0 > thr) {
                    int ok = 1;
                    if (*nA == 3) {
                        sub4(x, v, &g->f[GA(2)]);
                        float t = dot3(x, n);
                        if (fabsf(t) * t < thr) ok = 0;
                    }
                    if (ok && *nA >= 2) {
                        sub4(x, v, &g->f[GA(1)]);
                        float t = dot3(x, n);
                        if (fabsf(t) * t < thr) ok = 0;
                    }
                    if (ok) {
                        (*nA)++;
                        continue;
                    }
                }
            }
            goto done;
        }
    }
done:
    {
        float ab[4];
        sub4(ab, &g->f[GB(0)], &g->f[GA(0)]);
        float nn = dot3(n, n), s = rsqrt_newton(nn);
        for (int k = 0; k < 4; k++) out[k] = s * n[k];
        out[3] = dot3(ab, n) * s;
        c->nA = (int8_t)*nA;
        c->nB = (int8_t)*nB;
        int k = 0;
        for (int i = 0; i < *nA && k < 4; i++) c->id[k++] = (uint16_t)g->u[GA(i) + 3];
        for (int i = 0; i < *nB && k < 4; i++) c->id[k++] = (uint16_t)g->u[GBL(i) + 3];
    }
    return ret;
}

/* n = -the GSK's normal (w = -distance), the point: A's vertex (nA 1, fraction 1), B's vertex moved by the
 * distance along n (nB 1, fraction 0) or the edge-edge point (fraction 0.5) */
void gsk_result(const Gsk *g, const GskCache *c, const float in[4], float o[10]) {
    (void)c;
    o[8] = in[3];
    for (int k = 0; k < 4; k++) {
        FU v;
        v.f = in[k];
        v.u ^= 0x80000000u;
        o[k] = v.f;
    }
    if (g->i[G_NA] == 1) {
        copy4(o + 4, &g->f[GA(0)]);
        o[9] = 1.0f;
        return;
    }
    if (g->i[G_NB] == 1) {
        for (int k = 0; k < 4; k++) o[4 + k] = g->f[GB(0) + k] + in[3] * o[k];
        o[9] = 0.0f;
        return;
    }
    copy4(o + 4, &g->f[G_SEG]); /* +0x130 */
    o[9] = 0.5f;
}

/* ------------------------------------------------------------------ the GSK agent */
static void xf_rot(const GskXf *T, const float *v, float *o) { /* R v (w: the columns' w lanes) */
    float r[4];
    for (int k = 0; k < 4; k++) r[k] = (T->c[0][k] * v[0] + T->c[1][k] * v[1]) + T->c[2][k] * v[2];
    copy4(o, r);
}
/* the cache from the bodies' current transforms; no points; the plane's distance -1 */
void gsk_agent_init(GskAgent *ag, const GskShape *a, const GskShape *b, const GskBody *ba, const GskBody *bb) {
    GskXf r;
    memset(&r, 0, sizeof(r));
    gsk_xf_inv_mul(&r, &ba->xf, &bb->xf);
    memset(ag, 0, sizeof(*ag));
    gsk_cache_init(&ag->cache, a, b, &r);
    ag->count = 0;
    ag->tim[3] = -1.0f;
}

/* five points down to four: the farthest from the first, the farthest from that, the largest triangle
 * with those two, the farthest from that third; the one left goes (removed from the manager) */
static void manifold_reduce(float *p[5], const GskMgr *mgr, int *count) {
    char used[5] = { 0, 0, 0, 0, 0 };
    int n = 5, i15 = 0, i17;
    float best = 0.0f;
    const float *q = p[0];
    for (int i = 0; i < 5; i++)
        if (!used[i] && i != i15) {
            float d = (q[0] - p[i][0]) * (q[0] - p[i][0]) + (q[1] - p[i][1]) * (q[1] - p[i][1]) +
                      (q[2] - p[i][2]) * (q[2] - p[i][2]);
            if (best < d) {
                i15 = i;
                best = d;
            }
        }
    q = p[i15];
    used[i15] = 1;
    i17 = i15;
    best = 0.0f;
    for (int i = 0; i < 5; i++)
        if (!used[i]) {
            float d = (q[0] - p[i][0]) * (q[0] - p[i][0]) + (q[1] - p[i][1]) * (q[1] - p[i][1]) +
                      (q[2] - p[i][2]) * (q[2] - p[i][2]);
            if (best < d) {
                i17 = i;
                best = d;
            }
        }
    const float *a = p[i17], *b = p[i15];
    used[i17] = 1;
    best = 0.0f;
    for (int i = 0; i < 5; i++)
        if (!used[i]) {
            const float *c = p[i];
            float x = (a[1] - c[1]) * (b[2] - a[2]) - (a[2] - c[2]) * (b[1] - a[1]);
            float y = (a[2] - c[2]) * (b[0] - a[0]) - (a[0] - c[0]) * (b[2] - a[2]);
            float z = (a[0] - c[0]) * (b[1] - a[1]) - (a[1] - c[1]) * (b[0] - a[0]);
            float d = z * z + y * y + x * x;
            if (best < d) {
                i17 = i;
                best = d;
            }
        }
    q = p[i17];
    used[i17] = 1;
    best = 0.0f;
    for (int i = 0; i < 5; i++)
        if (!used[i]) {
            float d = (q[0] - p[i][0]) * (q[0] - p[i][0]) + (q[1] - p[i][1]) * (q[1] - p[i][1]) +
                      (q[2] - p[i][2]) * (q[2] - p[i][2]);
            if (best < d) {
                i17 = i;
                best = d;
            }
        }
    used[i17] = 1;
    for (int i = 0; i < n;) {
        if (!used[i]) {
            FU w;
            w.f = p[i][7];
            mgr->remove(mgr->ctx, (uint16_t)w.u);
            memcpy(p[i], p[n - 1], 48);
            used[i] = used[n - 1];
            n--;
        } else
            i++;
    }
    *count = n;
}
/* a point near one already kept (A-local within the replace radius, the normal within 0.1) replaces it
 * and keeps its id; otherwise it is added to the manager */
static void manifold_add(GskAgent *ag, const GskBody *ba, const GskBody *bb, const GskInput *in, const float *r,
                         const GskMgr *mgr) {
    float lim = in->replace * in->replace;
    int best = -1, i;
    for (i = 0; i < ag->count; i++) {
        const float *m = ag->m[i];
        float x = m[0] - r[4], y = m[1] - r[5], z = m[2] - r[6], da = z * z + y * y + x * x;
        if (da < lim) {
            float u = m[8] - r[16], v = m[9] - r[17], w = m[10] - r[18], dn = w * w + v * v + u * u;
            if (dn < 0.01f) {
                best = i;
                lim = da;
            }
        }
    }
    if (best >= 0) {
        float *m = ag->m[best], id = m[7];
        copy4(m, r + 4);
        copy4(m + 4, r + 12);
        copy4(m + 8, r + 16);
        m[11] = r[8];
        m[7] = id;
        m[3] = r[9];
        return;
    }
    float *m = ag->m[i > 3 ? 4 : i];
    copy4(m, r + 4);
    copy4(m + 4, r + 12);
    copy4(m + 8, r + 16);
    m[3] = r[9];
    m[11] = r[8];
    float pa[4], pb[4], cpt[4];
    xf_point(&ba->xf, m, pa);
    xf_point(&bb->xf, m + 4, pb);
    float f = r[9];
    for (int k = 0; k < 3; k++) cpt[k] = (1.0f - f) * pb[k] + f * pa[k];
    cpt[3] = m[11];
    uint16_t id = mgr->add(mgr->ctx, cpt, m + 8);
    if (id == 0xffff) return;
    FU w;
    w.u = id | 0x3f000000u;
    m[7] = w.f;
    if (++ag->count > 4) {
        float *p[5] = { ag->m[0], ag->m[1], ag->m[2], ag->m[3], m };
        manifold_reduce(p, mgr, &ag->count);
    }
}
/* every kept point re-posed by the bodies' transforms: removed when its distance reaches the tolerance,
 * drops to min (the new closest distance - 0.001) or below, or it has drifted sideways by the limit; the others out */
static void manifold_update(GskAgent *ag, const GskBody *ba, const GskBody *bb, const GskInput *in, float mn,
                            const GskMgr *mgr) {
    for (int i = 0; i < ag->count;) {
        float *m = ag->m[i], pa[4], pb[4];
        xf_point(&ba->xf, m, pa);
        xf_point(&bb->xf, m + 4, pb);
        float x[4];
        sub4(x, pa, pb);
        float d = dot3(x, m + 8), t[4];
        for (int k = 0; k < 4; k++) t[k] = pa[k] - (pb[k] + d * m[8 + k]);
        if (in->tol <= d || d <= mn || in->drift * in->drift <= dot3(t, t)) {
            FU w;
            w.f = m[7];
            mgr->remove(mgr->ctx, (uint16_t)w.u);
            ag->count--;
            memcpy(m, ag->m[ag->count], 48);
            continue;
        }
        float f = m[3], pos[4];
        for (int k = 0; k < 3; k++) pos[k] = (1.0f - f) * pb[k] + f * pa[k];
        pos[3] = d;
        FU w;
        w.f = m[7];
        mgr->out(mgr->ctx, pos, m + 8, (uint16_t)w.u);
        i++;
    }
}
static void manifold_clear(GskAgent *ag, const GskMgr *mgr) {
    while (ag->count) {
        ag->count--;
        FU w;
        w.f = ag->m[ag->count][7];
        mgr->remove(mgr->ctx, (uint16_t)w.u);
    }
}
/* ("LtGsk"): while the separating plane's distance, less the bodies' motion along its normal this step,
 * stays above 0 nothing is computed (the points are only dropped); else the GSK, and under the tolerance its point
 * into the manifold, which is then re-posed. Overlapping cores take the penetration depth (a negative distance); a
 * search without a result, or a distance at the tolerance, drops every point. */
void gsk_agent_process(GskAgent *ag, const GskShape *a, const GskShape *b, const GskBody *ba, const GskBody *bb,
                       const GskInput *in, const GskMgr *mgr) {
    if (ag->tim[3] > 0.0f) { /* "StTim" */
        float d = ag->tim[3] - ((bb->pcom[3] + ba->pcom[3]) +
                                ((bb->com[2] - bb->pcom[2]) - (ba->com[2] - ba->pcom[2])) * ag->tim[2] +
                                ((bb->com[1] - bb->pcom[1]) - (ba->com[1] - ba->pcom[1])) * ag->tim[1] +
                                ((bb->com[0] - bb->pcom[0]) - (ba->com[0] - ba->pcom[0])) * ag->tim[0]);
        ag->tim[3] = d;
        if (d > 0.0f) {
            manifold_clear(ag, mgr);
            return;
        }
    }
    GskXf rel;
    memset(&rel, 0, sizeof(rel));
    gsk_xf_inv_mul(&rel, &ba->xf, &bb->xf);
    Gsk g;
    memset(&g, 0, sizeof(g));
    float o[4];
    if (gsk_closest(&g, a, b, &rel, &ag->cache, o)) {
        manifold_clear(ag, mgr);
        return;
    }
    float r[20];
    memset(r, 0, sizeof(r));
    gsk_result(&g, &ag->cache, o, r);
    xf_rot(&ba->xf, r, r + 16);
    float dist = (float)(((XR)r[8] - a->radius) - b->radius);
    r[8] = dist;
    if (!(dist < in->tol)) {
        if (ag->count == 0 && in->tim) {
            copy4(ag->tim, r + 16);
            ag->tim[3] = (float)((XR)dist - (XR)in->tol * 1.1f);
        }
        manifold_clear(ag, mgr);
        return;
    }
    float sa = -a->radius, sd = -dist, p[4], q[4];
    for (int k = 0; k < 4; k++) p[k] = r[4 + k] + sa * r[k];
    copy4(r + 4, p);
    for (int k = 0; k < 4; k++) q[k] = (p[k] + sd * r[k]) - rel.t[k];
    for (int k = 0; k < 3; k++) r[12 + k] = (rel.c[k][0] * q[0] + rel.c[k][1] * q[1]) + rel.c[k][2] * q[2];
    r[15] = r[14];
    manifold_add(ag, ba, bb, in, r, mgr);
    manifold_update(ag, ba, bb, in, (float)((XR)dist - 0.001f), mgr);
}

#ifdef GSK_TRACE
/* the emulator tests' entry points to the static helpers */
int gsk_trace_segseg(const float *p, const float *d, const float *q, const float *e, float *o) {
    return seg_seg(p, d, q, e, o);
}
void gsk_trace_jitter(int seed, float lo, float hi, float *o) {
    pen_jitter(seed, lo, hi, o);
}
void gsk_trace_bary(const float *p, const float *a, const float *b, const float *c, float *o) {
    tri_bary(p, a, b, c, o);
}
#endif

/* ================================================================== the specific convex agents
 */
/* One point each, the id kept by the agent (+0xc, 0xffff none). The point (hkProcessCollisionOutput entry): position on
 * B's surface (w the distance), the normal from B towards A. flip (GERA): the caller's bodies are the other way round
 * (the flipped agents swap the bodies and negate the normals); the normal is negated before it
 * reaches the manager. */
static void inv_point(const GskXf *T, const float *p, float *o) { /* R^T (p - t), w the z lane */
    float d[4];
    sub4(d, p, T->t);
    float r[4];
    for (int k = 0; k < 3; k++) r[k] = (T->c[k][0] * d[0] + T->c[k][1] * d[1]) + T->c[k][2] * d[2];
    r[3] = r[2];
    copy4(o, r);
}
static void agent_point(uint16_t *id, float *p, int flip, const GskMgr *m) { /* the agents' common tail */
    if (flip) neg4(p + 4);
    if (*id == 0xffff) *id = m->add(m->ctx, p, p + 4);
    if (*id != 0xffff) m->out(m->ctx, p, p + 4, *id);
}
static void agent_drop(uint16_t *id, const GskMgr *m) {
    if (*id != 0xffff) {
        m->remove(m->ctx, *id);
        *id = 0xffff;
    }
}
static float minps_scalar(float a, float b) {
    return a < b ? a : b;
} /* MINPS: the second operand unless a < b */

/* "TtSphereBox": the sphere's centre in the box's space; outside, the nearest point of the box (the point
 * dropped beyond the tolerance); inside, the nearest face's axis */
/* the SphereBox maths (the same in the getClosestPoints): 0 when outside beyond the tolerance */
static int sb_point(const GskShape *sa, const GskBody *ba, const GskShape *sb, const GskBody *bb, float tol,
                    float p[8]) {
    float l[4], ab[4], df[4];
    inv_point(&bb->xf, ba->xf.t, l);
    for (int k = 0; k < 4; k++) {
        ab[k] = fabsf(l[k]);
        df[k] = minps_scalar(ab[k], sb->v[0][k]) - ab[k];
    }
    XR dist;
    if (sign_bit(df[0]) | sign_bit(df[1]) | sign_bit(df[2])) {
        XR rr = (XR)sb->radius + sa->radius;
        float nn = dot3(df, df), r = rsqrt_newton(nn), len = nn * r;
        dist = (XR)len - rr;
        if (dist > tol) return 0;
        float nl[4];
        for (int k = 0; k < 4; k++) {
            FU a, s;
            a.f = r * df[k];
            s.f = l[k];
            a.u ^= (s.u & 0x80000000u) ^ 0x80000000u;
            nl[k] = a.f;
        }
        for (int k = 0; k < 4; k++)
            p[4 + k] = (bb->xf.c[0][k] * nl[0] + bb->xf.c[1][k] * nl[1]) + bb->xf.c[2][k] * nl[2];
    } else {
        float f0 = ab[0] - sb->v[0][0], f1 = ab[1] - sb->v[0][1];
        XR f2 = (XR)ab[2] - sb->v[0][2], f;
        int ax;
        if (f0 > f1) {
            if (f0 > f2) {
                ax = 0;
                f = f0;
            } else {
                ax = 2;
                f = f2;
            }
        } else if (f1 > f2) {
            ax = 1;
            f = f1;
        } else {
            ax = 2;
            f = f2;
        }
        copy4(p + 4, bb->xf.c[ax]);
        if (l[ax] < 0.0f) neg4(p + 4);
        dist = (f - sb->radius) - sa->radius;
    }
    float s = (float)(-dist - sa->radius);
    for (int k = 0; k < 4; k++) p[k] = ba->xf.t[k] + s * p[4 + k];
    p[3] = (float)dist;
    return 1;
}
void hka_sphere_box(uint16_t *id, const GskShape *sa, const GskBody *ba, const GskShape *sb, const GskBody *bb,
                    float tol, int flip, const GskMgr *m) {
    float p[8];
    if (!sb_point(sa, ba, sb, bb, tol, p)) {
        agent_drop(id, m);
        return;
    }
    agent_point(id, p, flip, m);
}
/* "TtSphereBox" (getClosestPoints) */
int hka_sphere_box_closest(const GskShape *sa, const GskBody *ba, const GskShape *sb, const GskBody *bb, float tol,
                           float out[8]) {
    return sb_point(sa, ba, sb, bb, tol, out);
}

/* the point of the segment a b nearest p (a + e at the far end, as the SSE code adds it); 8 / 4 / 0 */
static int seg_point(const float *p, const float *a, const float *b, float *o) {
    float e[4], x[4];
    sub4(e, b, a);
    sub4(x, a, p);
    float t = -dot3(e, x);
    if (!(t > 0.0f)) {
        copy4(o, a);
        return 8;
    }
    float ll = dot3(e, e);
    if (!(t < ll)) {
        for (int k = 0; k < 4; k++) o[k] = a[k] + e[k];
        return 4;
    }
    float s = (float)((XR)t / ll);
    for (int k = 0; k < 4; k++) o[k] = a[k] + s * e[k];
    return 0;
}
/* "TtSphereCapsule": the sphere's centre against the capsule's segment (in the world); on the axis, a
 * perpendicular of it */
void hka_sphere_capsule(uint16_t *id, const GskShape *sa, const GskBody *ba, const GskShape *sb, const GskBody *bb,
                        float tol, int flip, const GskMgr *m) {
    float v[2][4], q[4], d[4], p[8];
    xf_point(&bb->xf, sb->v[0], v[0]);
    xf_point(&bb->xf, sb->v[1], v[1]);
    seg_point(ba->xf.t, v[0], v[1], q);
    XR R = (XR)sa->radius + sb->radius, Rt = R + tol;
    sub4(d, ba->xf.t, q);
    float nn = dot3(d, d);
    if (nn >= Rt * Rt) {
        agent_drop(id, m);
        return;
    }
    XR len;
    if (nn > 0.0f) {
        copy4(p + 4, d);
        len = sqrtl(nn);
    } else {
        float e[4];
        sub4(e, v[1], v[0]);
        p[7] = 0.0f; /* GERA: the output entry's stale word on the Xbox */
        perp(e, p + 4);
        len = 0.0;
    }
    float r = rsqrt_newton(dot3(p + 4, p + 4));
    for (int k = 0; k < 4; k++) p[4 + k] = r * p[4 + k];
    float s = (float)((XR)sb->radius - len);
    for (int k = 0; k < 4; k++) p[k] = ba->xf.t[k] + s * p[4 + k];
    p[3] = (float)(len - R);
    agent_point(id, p, flip, m);
}

/* "TtCapsCaps": the closest points of the two segments (A turned to run with B), and when they are near
 * parallel (det <= 0.2 |dA|^2 |dB|^2) the two end pairs as well: up to three points, each with its own id (agent +0xc,
 * +0xe, +0x10). A point beyond the tolerance (its distance left at the tolerance) is dropped. */
void hka_capsule_capsule(uint16_t id[3], const GskShape *sa, const GskBody *ba, const GskShape *sb, const GskBody *bb_,
                         float tol, const GskMgr *m) {
    float vA[2][4], vB[2][4], pts[3][8], dA[4], dB[4], a0[4], a1[4], r[4];
    memset(pts, 0, sizeof(pts));
    for (int i = 0; i < 2; i++) xf_point(&bb_->xf, sb->v[i], vB[i]);
    for (int i = 0; i < 2; i++) xf_point(&ba->xf, sa->v[i], vA[i]);
    for (int k = 0; k < 3; k++) pts[k][3] = tol;
    const float rB = sb->radius, EPS = FB(0x34000000u);
    sub4(dA, vA[1], vA[0]);
    sub4(dB, vB[1], vB[0]);
    float c = dot3(dA, dB);
    copy4(a0, vA[0]);
    copy4(a1, vA[1]);
    if (c < 0.0f) {
        neg4(dA);
        c = -c;
        copy4(a0, vA[1]);
        copy4(a1, vA[0]);
    }
    sub4(r, vB[0], a0);
    float e = dot3(dA, r), f = dot3(dB, r), aa = dot3(dA, dA), bb = dot3(dB, dB);
    float p28 = (float)((XR)bb * aa), p20 = (float)((XR)c * c);
    XR det = fabsl((XR)p28 - p20), num = (XR)bb * e - (XR)f * c, s;
    float numf = (float)num, t;
    int code;
    if (det * det <= num * det) {
        s = 1.0;
        code = 1;
    } else if (numf <= 0.0f) {
        s = 0.0;
        code = 2;
    } else if (!(det > ((XR)fabsf(p28) + p20) * FB(0x35800000u))) {
        s = 1.0;
        code = 1;
    }
    else {
        s = (XR)numf / det;
        code = 0;
    }
    XR tt = (XR)c * s - f;
    t = (float)tt;
    if (tt >= bb) {
        t = 1.0f;
        code = 4;
        goto again;
    }
    if (t <= 0.0f) {
        t = 0.0f;
        code = 8;
        goto again;
    }
    t = (float)((XR)t / bb);
    goto done;
again:
    {
        XR sv = (XR)t * c + e;
        float svf = (float)sv;
        if (sv <= 0.0) {
            s = 0.0;
            code |= 2;
        } else if (svf >= aa) {
            s = 1.0;
            code |= 1;
        } else
            s = (XR)svf / aa;
    }
done:
    {
        float sf = (float)s, pA[4], pB[4], dd[4];
        XR R = (XR)rB + sa->radius, Rt = (XR)pts[0][3] + R;
        for (int k = 0; k < 4; k++) pA[k] = a0[k] + sf * dA[k];
        for (int k = 0; k < 4; k++) pB[k] = vB[0][k] + t * dB[k];
        sub4(dd, pA, pB);
        float nn = dot3(dd, dd);
        if (!(nn < Rt * Rt)) goto output;
        float *P = pts[0];
        copy4(P + 4, dd);
        XR len = sqrtl(nn);
        if (nn < EPS) perp(dA, P + 4);
        float rr = rsqrt_newton(dot3(P + 4, P + 4)), s1 = (float)((XR)rB - len), n[4];
        for (int k = 0; k < 4; k++) n[k] = rr * P[4 + k];
        for (int k = 0; k < 4; k++) P[k] = pA[k] + s1 * n[k];
        P[3] = (float)(len - R);
        copy4(P + 4, n);
        if (det > (XR)p28 * FB(0x3e4ccccdu)) goto output; /* 0.2 */
        XR ip = 1.0L / p28, kA = ip * aa, E = e, Fm = -(XR)f;
        float kB = (float)((XR)bb * ip), a[4], b[4];
        copy4(a, a0);
        copy4(b, vB[0]);
        int mask = 0xa;
        for (int k = 1; k <= 2; k++) {
            if (!(code & mask)) {
                float pa[4], pb[4];
                copy4(pa, a);
                copy4(pb, b);
                int ok = 1, ma = 0, mb = 0;
                if (Fm > 0) {
                    if (Fm > bb)
                        ok = 0;
                    else if (E > 0) {
                        if (E > aa)
                            ok = 0;
                        else if (E * E * kB < Fm * Fm * kA)
                            ma = 1;
                        else
                            mb = 1;
                    } else
                        mb = 1;
                } else if (E > 0) {
                    if (E > aa)
                        ok = 0;
                    else
                        ma = 1;
                }
                if (ma) {
                    float u = (float)(kB * E);
                    for (int j = 0; j < 4; j++) pa[j] = a[j] + u * dA[j];
                }
                if (mb) {
                    float u = (float)(Fm * kA);
                    for (int j = 0; j < 4; j++) pb[j] = b[j] + u * dB[j];
                }
                if (ok) {
                    float d2[4];
                    sub4(d2, pa, pb);
                    XR R2 = (XR)rB + sa->radius, Rt2 = R2 + pts[k][3];
                    float n2 = dot3(d2, d2);
                    if (n2 < Rt2 * Rt2) {
                        float *Q = pts[k];
                        copy4(Q + 4, d2);
                        XR l2 = sqrtl(n2);
                        if (n2 > EPS) {
                            float r2 = rsqrt_newton(dot3(Q + 4, Q + 4));
                            for (int j = 0; j < 4; j++) Q[4 + j] = r2 * Q[4 + j];
                        } else
                            copy4(Q + 4, P + 4);
                        float s2 = (float)((XR)rB - l2);
                        for (int j = 0; j < 4; j++) Q[j] = pa[j] + s2 * Q[4 + j];
                        Q[3] = (float)(l2 - R2);
                    }
                }
            }
            if (k == 2) break;
            Fm = ((XR)bb - Fm) - c; /* the other ends */
            E = ((XR)aa - E) - c;
            copy4(a, a1);
            copy4(b, vB[1]);
            neg4(dA);
            neg4(dB);
            mask = 5;
        }
    }
output:
    for (int k = 0; k < 3; k++) {
        if (pts[k][3] < tol) {
            if (id[k] == 0xffff) id[k] = m->add(m->ctx, pts[k], pts[k] + 4);
            if (id[k] != 0xffff) m->out(m->ctx, pts[k], pts[k] + 4, id[k]);
        } else
            agent_drop(&id[k], m);
    }
}

/* ------------------------------------------------------------------ the BoxBox agent */
/* The context builds on the stack (0x110 bytes), its words at the Xbox's byte offsets (W(o) = the float at
 * +o): +0x20 A's half extents + radius, +0x30 B's, +0x40 / +0x50 those + the tolerance, +0x60 the tolerance, +0x64
 * 0.01;: +0x70 / +0x80 / +0x90 M = Raᵀ Rb (B's axes in A's frame), +0xa0 / +0xb0 t = Raᵀ (tb − ta), +0xc0
 * Mᵀ t;: +0xd0 .. +0x108 the 15 axes' separations (A's faces, B's faces, then A_i × B_j at +0xe8 + 4i + 0xc
 * j). The pointers (+0 .. +0x18) are kept apart. */
typedef struct {
    const GskXf *xa, *xb;
    const GskMgr *m;
    GskOut *o;
    union {
        float f[0x44];
        uint32_t u[0x44];
    } w;
} BB;
#define W(o)  (c->w.f[(o) >> 2])
#define WU(o) (c->w.u[(o) >> 2])
#define WV(o) (&c->w.f[(o) >> 2])
/* the vertex / edge record the helpers fill (0x40 bytes on the stack): +0 row0, +0x10 row1, +0x20 row2, +0x30 the
 * face's sign, +0x34 the distance, +0x38 / +0x3a the features */
typedef union {
    float f[16];
    uint32_t u[16];
    uint16_t s[32];
} BBRec;
#define R_SIGN 12
#define R_DIST 13
#define R_F0   0x1c
#define R_F1   0x1d
/* a manifold point record (6 bytes at manifold +0x20 + 6k): the feature (< 3 B's vertex on A's face, 3 .. 5 A's
 * vertex on B's face, else an edge pair: A's axis | 0x4000 | A's vertex << 4), the vertex bits (bits 4 .. 6 the
 * vertex's negative axes, bit 11 the face's sign; an edge: B's axis | B's vertex << 4), the contact point's id */
typedef struct {
    uint16_t feat, bits, id;
} BBPt;
#define M_PT(k) (&man->s[0x10 + 3 * (k)])
#define M_NF    (man->i[0x14]) /* +0x50: the vertex-face points */
#define M_N     (man->i[0x15]) /* +0x54 */
#define M_DONE  (man->b[0x58])
#define M_AXOK  (man->b[0x59])
static const float BB_SIGN[8][4] = {
                                     { 1, 1, 1, 0 },  { -1, 1, 1, 0 },  { 1, -1, 1, 0 },  { -1, -1, 1, 0 },
                                     { 1, 1, -1, 0 }, { -1, 1, -1, 0 }, { 1, -1, -1, 0 }, { -1, -1, -1, 0 }
};
static const uint16_t BB_FLIP[7] = { 0x50, 0x30, 0x60, 0x10, 0x20, 0x40, 0 };
static float bb_abs(float x) {
    FU v;
    v.f = x;
    v.u &= 0x7fffffffu;
    return v.f;
}
static float bb_xsign(float x, uint32_t s) {
    FU v;
    v.f = x;
    v.u ^= s & 0x80000000u;
    return v.f;
}
static uint32_t float_bits(float x) {
    FU v;
    v.f = x;
    return v.u;
}
/* movmskps & 7 */
static int mask3(const float *v) {
    return sign_bit(v[0]) | sign_bit(v[1]) << 1 | sign_bit(v[2]) << 2;
}
static void bb_rot(const GskXf *T, const float *p, float *o) { /* (c0 x + c1 y) + c2 z, 4 lanes */
    for (int k = 0; k < 4; k++) o[k] = (T->c[0][k] * p[0] + T->c[1][k] * p[1]) + T->c[2][k] * p[2];
}
static void bb_mv(const BB *c, const float *p, float *o) { /* M p: (c0 x + c1 y) + c2 z */
    for (int k = 0; k < 4; k++) o[k] = (c->w.f[0x1c + k] * p[0] + c->w.f[0x20 + k] * p[1]) + c->w.f[0x24 + k] * p[2];
}
static void bb_mtv(const BB *c, const float *p, float *o) { /* Mᵀ p: lane i the column i's dot (w: z's) */
    for (int k = 0; k < 4; k++) {
        const float *q = &c->w.f[0x1c + 4 * (k < 3 ? k : 2)];
        o[k] = (q[0] * p[0] + q[1] * p[1]) + q[2] * p[2];
    }
}
static void bb_mvt(const BB *c, const float *p, float *o) { /* M p + t (0xa0): (c0 x + c1 y) + (c2 z + t) */
    for (int k = 0; k < 4; k++)
        o[k] = (c->w.f[0x1c + k] * p[0] + c->w.f[0x20 + k] * p[1]) + (c->w.f[0x24 + k] * p[2] + c->w.f[0x28 + k]);
}
static int bb_dup(const GskBBMan *man, uint16_t feat, uint16_t bits) { /* (and own scans) */
    for (int k = M_N - 1; k >= 0; k--)
        if (M_PT(k)[0] == feat && M_PT(k)[1] == bits) return 1;
    return 0;
}
static void bb_drop(GskBBMan *man, int k) { /* the last record into k */
    uint16_t *d = M_PT(k), *s = M_PT(M_N - 1);
    M_DONE = 0;
    d[0] = s[0];
    d[1] = s[1];
    d[2] = s[2];
    M_N--;
}
static GskOutPt *bb_out_new(BB *c) { /* the output's next entry (grows it on the Xbox) */
    GskOut *o = c->o;
    if (o->n >= o->cap) return NULL; /* GERA: a fixed array */
    return &o->p[o->n++];
}

/* B in A's frame */
static void bb_frame(BB *c) {
    const GskXf *a = c->xa, *b = c->xb;
    for (int j = 0; j < 4; j++) {
        const float *v = j < 3 ? b->c[j] : b->t;
        for (int i = 0; i < 4; i++) {
            const float *r = a->c[i < 3 ? i : 2];
            W(0x70 + 16 * j + 4 * i) = (r[0] * v[0] + r[1] * v[1]) + r[2] * v[2];
        }
    }
    for (int i = 0; i < 4; i++) {
        const float *r = a->c[i < 3 ? i : 2];
        W(0xb0 + 4 * i) = W(0xa0 + 4 * i) - ((r[0] * a->t[0] + r[1] * a->t[1]) + r[2] * a->t[2]);
    }
    memcpy(WV(0xa0), WV(0xb0), 16);
    bb_mtv(c, WV(0xb0), WV(0xc0));
}
static void bb_ctx(BB *c, const GskShape *sa, const GskShape *sb, const GskXf *xa, const GskXf *xb, float tol) {
    memset(c, 0, sizeof(*c));
    c->xa = xa;
    c->xb = xb;
    for (int k = 0; k < 4; k++) {
        W(0x20 + 4 * k) = sa->v[0][k] + sa->radius;
        W(0x30 + 4 * k) = sb->v[0][k] + sb->radius;
    }
    W(0x60) = tol;
    WU(0x64) = 0x3c23d70au;
    for (int k = 0; k < 4; k++) {
        W(0x40 + 4 * k) = tol + W(0x20 + 4 * k);
        W(0x50 + 4 * k) = tol + W(0x30 + 4 * k);
    }
}

/* the separating axis test; 0 when one of the 15 axes separates the boxes by more than the tolerance */
static float bb_inv_sqrt(float x) {
    return (float)(1.0L / sqrtl((XR)x + FB(0x34000000u)));
} /* (x87) */
static float bb_x87(float a, float b, float c2, float d, float e, float f, float g, float h) {
    return (float)((((XR)a * b + (XR)c2 * d) + (XR)e * f) + (XR)g * h);
}
static int bb_sat(BB *c) {
    float A[3][4]; /* |M|: A[j][i] = |M_ij| (column j, lane i) */
    for (int j = 0; j < 3; j++)
        for (int i = 0; i < 4; i++) A[j][i] = bb_abs(W(0x70 + 16 * j + 4 * i));
#define AM(i, j) A[j][i]
    const float tol = W(0x60), *eA = WV(0x20), *eB = WV(0x30), *t = WV(0xb0);
    float s[4];
    for (int i = 0; i < 4; i++) s[i] = bb_abs(t[i]) - (((A[0][i] * eB[0] + A[1][i] * eB[1]) + A[2][i] * eB[2]) + eA[i]);
    if (tol < s[0] || tol < s[1] || tol < s[2]) return 0;
    for (int i = 0; i < 3; i++) W(0xd0 + 4 * i) = s[i];
    for (int j = 0; j < 4; j++) {
        int jj = j < 3 ? j : 2;
        s[j] = bb_abs(W(0xc0 + 4 * j)) - (((A[jj][0] * eA[0] + A[jj][1] * eA[1]) + A[jj][2] * eA[2]) + eB[j]);
    }
    if (tol < s[0] || tol < s[1] || tol < s[2]) return 0;
    for (int j = 0; j < 3; j++) W(0xdc + 4 * j) = s[j];
    float sq[3][3]; /* row i squared: M_ik² */
    for (int i = 0; i < 3; i++)
        for (int k = 0; k < 3; k++) sq[i][k] = W(0x70 + 16 * k + 4 * i) * W(0x70 + 16 * k + 4 * i);
    static const int IJ[3][2] = { { 1, 2 }, { 2, 0 }, { 0, 1 } };
    for (int g = 0; g < 3; g++) {
        int i = IJ[g][0], j = IJ[g][1];
        float pr[3], r[3], ln[3];
        for (int k = 0; k < 3; k++) pr[k] = bb_abs(t[j] * W(0x70 + 16 * k + 4 * i) - t[i] * W(0x70 + 16 * k + 4 * j));
        if (g == 0) {
            r[0] = bb_x87(AM(2, 0), eA[1], AM(1, 0), eA[2], AM(0, 1), eB[2], AM(0, 2), eB[1]);
            r[1] = bb_x87(AM(2, 1), eA[1], AM(1, 1), eA[2], AM(0, 2), eB[0], AM(0, 0), eB[2]);
            r[2] = bb_x87(AM(2, 2), eA[1], AM(1, 2), eA[2], AM(0, 1), eB[0], AM(0, 0), eB[1]);
            for (int k = 0; k < 3; k++) ln[k] = sq[2][k] + sq[1][k];
        } else if (g == 1) {
            r[0] = bb_x87(AM(1, 1), eB[2], AM(0, 0), eA[2], AM(2, 0), eA[0], AM(1, 2), eB[1]);
            r[1] = bb_x87(AM(1, 0), eB[2], AM(1, 2), eB[0], AM(0, 1), eA[2], AM(2, 1), eA[0]);
            r[2] = bb_x87(AM(1, 1), eB[0], AM(0, 2), eA[2], AM(1, 0), eB[1], AM(2, 2), eA[0]);
            for (int k = 0; k < 3; k++) ln[k] = sq[2][k] + sq[0][k];
        } else {
            r[0] = bb_x87(AM(2, 1), eB[2], AM(0, 0), eA[1], AM(1, 0), eA[0], AM(2, 2), eB[1]);
            r[1] = bb_x87(AM(2, 0), eB[2], AM(2, 2), eB[0], AM(0, 1), eA[1], AM(1, 1), eA[0]);
            r[2] = bb_x87(AM(2, 1), eB[0], AM(0, 2), eA[1], AM(2, 0), eB[1], AM(1, 2), eA[0]);
            for (int k = 0; k < 3; k++) ln[k] = sq[1][k] + sq[0][k];
        }
        float sp[3], iv[3];
        for (int k = 0; k < 3; k++) {
            iv[k] = bb_inv_sqrt(ln[k]);
            sp[k] = iv[k] * (pr[k] - r[k]);
        }
        if (tol < sp[0] || tol < sp[1] || tol < sp[2]) return 0;
        for (int k = 0; k < 3; k++) { /* near parallel edges never count */
            if (FB(0x4479ffffu) < iv[k]) sp[k] = FB(0xdbb1a2bcu);
            W(0xe8 + 4 * g + 0xc * k) = sp[k];
        }
    }
#undef AM
    return 1;
}

/* B's vertex deepest along A's face f (the face towards B), the ties broken towards B's centre */
static void bb_face_a(const BB *c, BBRec *r, int f) {
    r->s[R_F0] = (uint16_t)f;
    float mr[4] = { W(0x70 + 4 * f), W(0x80 + 4 * f), W(0x90 + 4 * f), 0.0f };
    if (W(0xb0 + 4 * f) < 0.0f) {
        r->f[R_SIGN] = -1.0f;
        memcpy(r->f + 4, WV(0x30), 16);
    } else {
        r->f[R_SIGN] = 1.0f;
        for (int k = 0; k < 4; k++) r->f[4 + k] = bb_xsign(W(0x30 + 4 * k), 0x80000000u);
    }
    float s = r->f[R_SIGN];
    for (int k = 0; k < 4; k++) {
        float b = 0.0f < W(0xc0 + 4 * k) ? FB(0x3727c5acu) : k < 3 ? FB(0xb727c5acu) : 0.0f;
        r->f[4 + k] = bb_xsign(r->f[4 + k], float_bits(mr[k] + s * b));
    }
    bb_mvt(c, r->f + 4, r->f);
}
/* A's vertex deepest along B's face f */
static void bb_face_b(const BB *c, BBRec *r, int f) {
    r->s[R_F0] = (uint16_t)(f + 3);
    const float *col = WV(0x70 + 16 * f);
    if (W(0xc0 + 4 * f) < 0.0f) {
        r->f[R_SIGN] = -1.0f;
        for (int k = 0; k < 4; k++) r->f[k] = bb_xsign(W(0x20 + 4 * k), 0x80000000u);
    } else {
        r->f[R_SIGN] = 1.0f;
        memcpy(r->f, WV(0x20), 16);
    }
    float ns = -r->f[R_SIGN];
    for (int k = 0; k < 4; k++) {
        float b = 0.0f < W(0xb0 + 4 * k) ? FB(0xb727c5acu) : k < 3 ? FB(0x3727c5acu) : 0.0f;
        r->f[k] = bb_xsign(r->f[k], float_bits(col[k] + ns * b));
    }
    float d[4];
    sub4(d, r->f, WV(0xa0));
    bb_mtv(c, d, r->f + 4);
}
/* the edge pair's axis A_f0 × B_f1, turned along t (not normalised) */
static void bb_edge_axis(const BB *c, BBRec *r) {
    float e[4] = { 0, 0, 0, 0 };
    e[r->s[R_F0]] = 1.0f;
    const float *b = WV(0x70 + 16 * r->s[R_F1]);
    float n[4] = { e[1] * b[2] - e[2] * b[1], e[2] * b[0] - e[0] * b[2], e[0] * b[1] - e[1] * b[0],
                   e[3] * b[3] - e[3] * b[3] };
    if (dot3(n, WV(0xb0)) < 0.0f) neg4(n);
    memcpy(r->f, n, 16);
    bb_mtv(c, n, r->f + 4);
}
/* the edge pair's closest points (A's edge through the vertex of f0's bits, B's through f1's), the normal;
 * 1 when the edges' closest points are inside both and within the tolerance */
static int bb_edge(const BB *c, BBRec *r) {
    unsigned fa = r->s[R_F0], fb = r->s[R_F1], ia = fa & 0xf, ib = fb & 0xf;
    const float *SA = BB_SIGN[(fa & 0xf0) >> 4], *SB = BB_SIGN[(fb & 0xf0) >> 4];
    float t0 = (float)((XR)W(0x30 + 4 * ib) + W(0x30 + 4 * ib));
    float pA[4], pBl[4], dB[4], pB[4], d[4];
    for (int k = 0; k < 4; k++) {
        pA[k] = SA[k] * W(0x20 + 4 * k);
        pBl[k] = SB[k] * W(0x30 + 4 * k);
    }
    float dA = W(0x20 + 4 * ia) * -2.0f;
    for (int k = 0; k < 4; k++) dB[k] = t0 * W(0x70 + 16 * ib + 4 * k);
    float kk = (float)((XR)dA * dB[ia]);
    float lb = (float)((XR)W(0x30 + 4 * ib) * W(0x30 + 4 * ib) * 4.0L);
    bb_mvt(c, pBl, pB);
    sub4(d, pB, pA);
    float den = (float)fabsl((XR)dA * dA * lb - (XR)kk * kk);
    float dbd = dot3(dB, d);
    float num = (float)((XR)dA * d[ia] * lb - (XR)dbd * kk);
    const float eps = FB(0x34000000u);
    /* the x87 tests pass when unordered too (FCOMP's C0 / C3 both set) */
    if (!((XR)eps * den < num || isunordered((XR)eps * den, (XR)num))) return 0;
    float hi = (float)(1.0L - (XR)eps);
    if (!((XR)hi * den > num || isunordered((XR)hi * den, (XR)num))) return 0;
    XR s80 = (XR)num / den;
    float s = (float)s80;
    XR u = s80 * kk - dbd;
    if (!(u > (XR)eps * lb || isunordered(u, (XR)eps * lb))) return 0;
    if (!(u < (XR)hi * lb || isunordered(u, (XR)hi * lb))) return 0;
    pA[ia] = (float)((XR)s * dA + pA[ia]);
    float e[4] = { 0, 0, 0, 0 };
    e[ia] = (float)((XR)dA * 0.5L);
    float n[4] = { e[1] * dB[2] - e[2] * dB[1], e[2] * dB[0] - e[0] * dB[2], e[0] * dB[1] - e[1] * dB[0],
                   e[3] * dB[3] - e[3] * dB[3] };
    float nn = (n[1] * n[1] + n[0] * n[0]) + n[2] * n[2];
    float rr = rsqrt_newton(nn);
    float ln = nn * rr;
    if (ln < W(0x64)) return 0;
    float nh[4];
    for (int k = 0; k < 4; k++) nh[k] = rr * n[k];
    if (dot3(nh, SA) < 0.0f) neg4(nh);
    float dist = dot3(nh, d);
    if (dist > W(0x60)) return 0;
    memcpy(r->f, pA, 16);
    neg4(nh);
    memcpy(r->f + 8, nh, 16);
    r->f[R_DIST] = dist;
    return 1;
}
/* a kept point's vertex from its bits (B's in A's frame / A's in B's frame), the face's sign */
static void bb_vert_b(const BB *c, BBRec *r, const uint16_t *p) {
    r->s[R_F0] = p[0];
    r->u[R_SIGN] = (((uint32_t)p[1] & 0xffffff00u) << 20) | 0x3f800000u;
    const float *S = BB_SIGN[(p[1] & 0xf0) >> 4];
    for (int k = 0; k < 4; k++) r->f[4 + k] = W(0x30 + 4 * k) * S[k];
    bb_mvt(c, r->f + 4, r->f);
}
static void bb_vert_a(const BB *c, BBRec *r, const uint16_t *p) {
    r->s[R_F0] = p[0];
    r->u[R_SIGN] = (((uint32_t)p[1] & 0xffffff00u) << 20) | 0x3f800000u;
    const float *S = BB_SIGN[(p[1] & 0xf0) >> 4];
    for (int k = 0; k < 4; k++) r->f[k] = W(0x20 + 4 * k) * S[k];
    float d[4];
    sub4(d, r->f, WV(0xa0));
    bb_mtv(c, d, r->f + 4);
}
static int bb_in(const BB *c, const float *p, int o) { /* |p| < the extents + tolerance at +o, x y z */
    return bb_abs(p[0]) < W(o) && bb_abs(p[1]) < W(o + 4) && bb_abs(p[2]) < W(o + 8);
}
/* the output entry of a vertex-face point (B's vertex, A's face normal; A's vertex,
 * B's face normal) or an edge pair (A's point, the normal by A's rotation); w the distance */
static void bb_fill(const BB *c, GskOutPt *e, uint16_t id, const BBRec *r) {
    unsigned f = r->s[R_F0];
    e->id = id;
    if (f < 3) {
        xf_point(c->xb, r->f + 4, e->pos);
        float s = -r->f[R_SIGN];
        for (int k = 0; k < 4; k++) e->n[k] = s * c->xa->c[f][k];
    } else if (f < 6) {
        xf_point(c->xa, r->f, e->pos);
        float s = -r->f[R_SIGN];
        for (int k = 0; k < 4; k++) e->n[k] = s * c->xb->c[f - 3][k];
    } else {
        xf_point(c->xa, r->f, e->pos);
        bb_rot(c->xa, r->f + 8, e->n);
    }
    e->pos[3] = r->f[R_DIST];
}

/* the kept points again: those still inside (vertex-face) or still meeting (edges) are output, the others go
 */
static void bb_update(BB *c, GskBBMan *man) {
    for (int k = 0; k < M_N;) {
        uint16_t *p = M_PT(k);
        BBRec r;
        memset(&r, 0, sizeof(r));
        int ok;
        if (p[0] < 3) {
            bb_vert_b(c, &r, p);
            ok = bb_in(c, r.f, 0x40);
            if (ok) r.f[R_DIST] = r.f[R_SIGN] * r.f[p[0]] - W(0x20 + 4 * p[0]);
        } else if (p[0] > 5) {
            r.s[R_F0] = p[0];
            r.s[R_F1] = p[1];
            ok = bb_edge(c, &r);
        } else {
            bb_vert_a(c, &r, p);
            ok = bb_in(c, r.f + 4, 0x50);
            if (ok) r.f[R_DIST] = -(r.f[R_SIGN] * r.f[4 + p[0] - 3]) - W(0x30 + 4 * (p[0] - 3));
        }
        if (ok) {
            GskOutPt *e = bb_out_new(c);
            if (e) bb_fill(c, e, p[2], &r);
            k++;
            continue;
        }
        if (p[0] < 6) M_NF--;
        c->m->remove(c->m->ctx, p[2]);
        bb_drop(man, k);
    }
}
/* 1 (search again) with fewer than two points or when B has turned against the kept axis */
static int bb_axis_moved(const BB *c, GskBBMan *man) {
    if (M_N < 2) {
        M_AXOK = 0;
        return 1;
    }
    if (!M_AXOK) {
        bb_mtv(c, man->f, man->f + 4);
        M_AXOK = 1;
    }
    float v[4];
    bb_mv(c, man->f + 4, v);
    return dot3(man->f, v) < FB(0x3f7ae148u); /* 0.98 */
}
/* the deepest axis's feature (up to 8 tries, each a failed axis set to −FLT_MAX): 2 a new point, 1 one
 * already kept, 0 none */
static int bb_feature(BB *c, const GskBBMan *man, BBPt *pt, BBRec *r) {
    for (int tries = 8;;) {
        float best = W(0xd0);
        int ix = 0;
        for (int k = 1; k < 15; k++)
            if (best < W(0xd0 + 4 * k)) {
                best = W(0xd0 + 4 * k);
                ix = k;
            }
        if (ix < 3) {
            pt->feat = (uint16_t)ix;
            bb_face_a(c, r, ix);
            pt->bits = (uint16_t)((mask3(r->f + 4) << 4) | ((r->u[R_SIGN] >> 20) & 0x800));
            if (bb_dup(man, pt->feat, pt->bits)) return 1;
            if (bb_in(c, r->f, 0x40)) {
                r->f[R_DIST] = r->f[r->s[R_F0]] * r->f[R_SIGN] - W(0x20 + 4 * r->s[R_F0]);
                return 2;
            }
        } else if (ix < 6) {
            pt->feat = (uint16_t)ix;
            bb_face_b(c, r, ix - 3);
            pt->bits = (uint16_t)((mask3(r->f) << 4) | ((r->u[R_SIGN] >> 20) & 0x800));
            if (bb_dup(man, pt->feat, pt->bits)) return 1;
            if (bb_in(c, r->f + 4, 0x50)) {
                unsigned f = r->s[R_F0];
                r->f[R_DIST] = -(r->f[4 + f - 3] * r->f[R_SIGN]) - W(0x30 + 4 * (f - 3));
                return 2;
            }
        } else {
            r->s[R_F0] = (uint16_t)((ix - 6) % 3);
            r->s[R_F1] = (uint16_t)((ix - 6) / 3);
            bb_edge_axis(c, r);
            unsigned f0 = r->s[R_F0], f1 = r->s[R_F1];
            float a[4], b[4];
            memcpy(a, r->f, 16);
            memcpy(b, r->f + 4, 16);
            a[f0] = 1.0f;
            b[f1] = 1.0f;
            pt->feat = (uint16_t)(f0 + ((mask3(a) + 0x400) << 4));
            pt->bits = (uint16_t)(((~mask3(b) & 7) << 4) + f1);
            r->s[R_F0] = pt->feat;
            r->s[R_F1] = pt->bits;
            if (bb_dup(man, pt->feat, pt->bits)) return 1;
            if (bb_edge(c, r)) return 2;
        }
        WU(0xd0 + 4 * ix) = 0xff7fffffu;
        if (--tries < 1) return 0;
    }
}
/* the manifold's axis in A's frame from the feature */
static void bb_set_axis(const BB *c, GskBBMan *man, const BBPt *pt, const BBRec *r) {
    if (r->s[R_F0] < 3) {
        memset(man->f, 0, 16);
        man->f[pt->feat] = -r->f[R_SIGN];
    } else if (r->s[R_F0] < 6) {
        float s = -r->f[R_SIGN];
        for (int k = 0; k < 4; k++) man->f[k] = s * W(0x40 + 16 * pt->feat + 4 * k);
    } else
        memcpy(man->f, r->f + 8, 16);
}
/* this step's points whose normal left the axis (dot < 0.95) go, entry and point */
static void bb_prune(BB *c, GskBBMan *man) {
    float ax[4];
    bb_rot(c->xa, man->f, ax);
    GskOut *o = c->o;
    int base = o->n - M_N;
    for (int k = 0; k < M_N;) {
        GskOutPt *e = &o->p[base + k];
        if (!(dot3(e->n, ax) < FB(0x3f733333u))) {
            k++;
            continue;
        }
        *e = o->p[o->n - 1];
        uint16_t *p = M_PT(k);
        if (p[0] < 6) M_NF--;
        c->m->remove(c->m->ctx, p[2]);
        bb_drop(man, k);
        o->n--;
    }
    if (M_N < 2) {
        M_AXOK = 0;
        return;
    }
    bb_mtv(c, man->f, man->f + 4);
    M_AXOK = 1;
}
static int bb_add_rec(GskBBMan *man, const BBPt *pt) {
    int n = M_N;
    if (n > 8) return -1;
    if (bb_dup(man, pt->feat, pt->bits) || n >= 8) return -1;
    uint16_t *d = M_PT(n);
    d[0] = pt->feat;
    d[1] = pt->bits;
    d[2] = pt->id;
    M_N++;
    return n;
}
/* a new point: not within the tolerance of a kept vertex-face point's output, its normal not against the
 * output before it; added to the manager */
static void bb_add(BB *c, GskBBMan *man, const BBRec *r, BBPt *pt) {
    GskOut *o = c->o;
    if (pt->feat < 6) {
        float v[4];
        if (pt->feat < 3)
            xf_point(c->xb, r->f + 4, v);
        else
            xf_point(c->xa, r->f, v);
        XR thr = (XR)W(0x60) * W(0x60) + FB(0x34000000u);
        for (int k = 0; k < M_N; k++) {
            if (M_PT(k)[0] >= 6) continue;
            /* the output's k-th entry from its start, as the Xbox reads it */
            float d[4];
            sub4(d, v, o->p[k].pos);
            float d2 = (d[1] * d[1] + d[0] * d[0]) + d[2] * d[2];
            if ((XR)d2 <= thr) return;
        }
    }
    int slot;
    if (M_N >= 8 || (slot = bb_add_rec(man, pt)) < 0) return;
    GskOutPt *e = bb_out_new(c);
    if (!e) {
        bb_drop(man, slot);
        return;
    }
    bb_fill(c, e, pt->id, r);
    if (M_N > 1) {
        const GskOutPt *pv = e - 1;
        float d = dot3(pv->n, e->n);
        if (d < 0.0f || d == 0.0f) {
            o->n--;
            bb_drop(man, slot);
            return;
        }
    }
    uint16_t id = c->m->add(c->m->ctx, e->pos, e->n);
    M_PT(slot)[2] = id;
    if (id == 0xffff) {
        o->n--;
        bb_drop(man, slot);
        return;
    }
    pt->id = id;
    e->id = id;
    if (pt->feat < 6) M_NF++;
}
/* the new face's other vertices (the bits flipped along the axes other than the other box's
 * dominant one), each added when inside and not shallower than the shallowest point by more than ε */
static void bb_more(BB *c, GskBBMan *man, BBPt p, unsigned mask, float minw, int bface) {
    for (int i = 0; i < 7; i++) {
        uint16_t m = BB_FLIP[i];
        if (m & mask) continue;
        BBPt np = { p.feat, (uint16_t)((p.bits ^ m) | (p.bits & 0xff0f)), p.id };
        if (bb_dup(man, np.feat, np.bits)) continue;
        BBRec r;
        memset(&r, 0, sizeof(r));
        XR d;
        if (!bface) {
            bb_vert_b(c, &r, &np.feat);
            if (!bb_in(c, r.f, 0x40)) continue;
            d = (XR)r.f[R_SIGN] * r.f[r.s[R_F0]] - W(0x20 + 4 * r.s[R_F0]);
        } else {
            bb_vert_a(c, &r, &np.feat);
            if (!bb_in(c, r.f + 4, 0x50)) continue;
            d = -((XR)r.f[R_SIGN] * r.f[4 + r.s[R_F0] - 3]) - W(0x30 + 4 * (r.s[R_F0] - 3));
        }
        r.f[R_DIST] = (float)d;
        if (!(d >= (XR)minw - FB(0x34000000u))) continue; /* skipped when unordered too */
        bb_add(c, man, &r, &np);
    }
}
/* 2-bit counts of the box's edges the points touch */
static void bb_cnt(uint32_t *acc, int i) {
    uint32_t k = 1u << (i * 2);
    if (!(*acc & 2 * k)) *acc += k;
}
static void bb_cnt_face(int ax, unsigned bits, uint32_t *acc) {
    int u = (int)bits >> 4, bx = ~u & 1, by = ~((unsigned)u >> 1) & 1, bz = ~((unsigned)u >> 2) & 1;
    if (ax != 0) bb_cnt(acc, by + bz * 2);
    if (ax != 1) bb_cnt(acc, bx + 4 + bz * 2);
    if (ax != 2) bb_cnt(acc, bx + 8 + by * 2);
}
static void bb_cnt_edge(unsigned v, uint32_t *acc) {
    int u = (int)v >> 4, bx = ~u & 1, by = ~((unsigned)u >> 1) & 1, bz = ~((unsigned)u >> 2) & 1, ax = v & 0xf;
    bb_cnt(acc, ax == 0 ? by + bz * 2 : ax == 1 ? bx + 4 + bz * 2 : bx + 8 + by * 2);
}
/* the manifold is complete when no edge is touched once */
static void bb_complete(GskBBMan *man, unsigned ma, unsigned mb) {
    if (M_N < 3) return;
    if (M_NF >= 4) {
        M_DONE = 1;
        return;
    }
    int la = (ma >> 4 & 1) ? 0 : 2 - ((ma >> 4 & 2) != 0), lb = (mb >> 4 & 1) ? 0 : 2 - ((mb >> 4 & 2) != 0);
    uint32_t aa = 0, ab = 0;
    for (int k = 0; k < M_N; k++) {
        const uint16_t *p = M_PT(k);
        if (p[0] <= 2)
            bb_cnt_face(lb, p[1], &ab);
        else if (p[0] <= 5)
            bb_cnt_face(la, p[1], &aa);
        else {
            bb_cnt_edge(p[0], &aa);
            bb_cnt_edge(p[1], &ab);
        }
    }
    M_DONE = !((int32_t)(aa & 0x555555u) > 0 || (int32_t)(ab & 0x555555u) > 0);
}
/* after a new point, the rest of the face pair the first point's normal picks (both boxes' dominant axes
 * within 0.98 of it). GERA: edge points run only when the byte is set, which nothing writes */
static void bb_fill_face(BB *c, GskBBMan *man, BBPt pt) {
    int n = M_N;
    if (n < 1) return;
    const GskOutPt *e0 = &c->o->p[c->o->n - n];
    float nB[4], nA[4], aA[4], aB[4];
    for (int i = 0; i < 4; i++) {
        const float *rb = c->xb->c[i < 3 ? i : 2], *ra = c->xa->c[i < 3 ? i : 2];
        nB[i] = (rb[0] * e0->n[0] + rb[1] * e0->n[1]) + rb[2] * e0->n[2];
        nA[i] = bb_xsign((ra[0] * e0->n[0] + ra[1] * e0->n[1]) + ra[2] * e0->n[2], 0x80000000u);
        aA[i] = bb_abs(nA[i]);
        aB[i] = bb_abs(nB[i]);
    }
    int ia = aA[0] > aA[1] ? 0 : 1;
    unsigned ma = ia ? 0x20 : 0x10;
    if (aA[2] > aA[ia]) {
        ia = 2;
        ma = 0x40;
    }
    int ib = aB[0] > aB[1] ? 0 : 1;
    unsigned mb = ib ? 0x20 : 0x10;
    if (aB[2] > aB[ib]) {
        ib = 2;
        mb = 0x40;
    }
    if (aA[ia] < FB(0x3f7ae148u) || aB[ib] < FB(0x3f7ae148u)) return;
    BBPt pa = { (uint16_t)ia, (uint16_t)((mask3(nB) << 4) | ((WU(0xb0 + 4 * ia) >> 20) & 0x800)), pt.id };
    BBPt pb = { (uint16_t)(ib + 3), (uint16_t)((mask3(nA) << 4) | ((WU(0xc0 + 4 * ib) >> 20) & 0x800)), 0 };
    float minw = 1.0f;
    for (int k = 0; k < M_N; k++)
        if (e0[k].pos[3] < minw) minw = e0[k].pos[3];
    bb_more(c, man, pa, mb, minw, 0);
    bb_more(c, man, pb, ma, minw, 1);
    if (M_NF >= 4) {
        M_DONE = 1;
        return;
    }
    bb_complete(man, ma, mb);
}

/* record (the stack frame − 0x190) is never cleared, and after a kept edge pair
 * (returning 1) takes its row2 as the axis before anything writes it. That row lies where call left
 * its frame: frame pointer, the return, then the call's first two
 * arguments (the collidables). As floats: the stack address dominates (0xd00xxxxx on the Xbox, about −8.6e9: the axis
 * then reads as unmoved until fewer than two points remain), the others are tiny. GERA: an Xbox thread stack address
 * (system memory at 0xd0000000) and heap-sized pointers; the emulator tests set the emulator's own */
#ifdef GSK_TRACE
uint32_t gsk_bb_stale[4] = { 0xd000ffc8u, 0x00275773u, 0x00a00000u, 0x00a00100u };
#else
static const uint32_t gsk_bb_stale[4] = { 0xd000ffc8u, 0x00275773u, 0x00a00000u, 0x00a00100u };
#endif
/* "TtBoxBox" */
void hka_box_box(GskBBMan *man, const GskShape *sa, const GskBody *ba, const GskShape *sb, const GskBody *bb, float tol,
                 const GskMgr *m) {
    BB cx, *c = &cx;
    bb_ctx(c, sa, sb, &ba->xf, &bb->xf, tol);
    c->m = m;
    c->o = m->o;
    bb_frame(c);
    bb_update(c, man);
    int moved = bb_axis_moved(c, man);
    if (M_DONE && !moved) return;
    if (!bb_sat(c)) return;
    BBPt pt = { 0, 0, 0 };
    BBRec r;
    memset(&r, 0, sizeof(r));
    memcpy(r.u + 8, gsk_bb_stale, 16);
    int res = bb_feature(c, man, &pt, &r);
    if (moved && res) {
        bb_set_axis(c, man, &pt, &r);
        if (M_AXOK) bb_prune(c, man);
    }
    if (res == 2) {
        bb_add(c, man, &r, &pt);
        bb_fill_face(c, man, pt);
    }
}
/* BoxBox only for boxes thicker than the tolerance (smallest half extent × 1.999), else the GSK agent */
int hka_box_box_fits(const GskShape *sa, const GskShape *sb, float tol) {
    float a = sa->v[0][3] * FB(0x3fffdf3bu), b = sb->v[0][3] * FB(0x3fffdf3bu);
    return (a < tol) == (a == tol) && (b < tol) == (b == tol);
}
/* the agent's points leave the manager */
void hka_box_box_free(GskBBMan *man, const GskMgr *m) {
    for (int k = 0; k < M_N; k++) m->remove(m->ctx, M_PT(k)[2]);
}
#undef W
#undef WU
#undef WV

/* ------------------------------------------------------------------ the CapsuleTriangle agent (flipped; registered for
 * (7, 5) and (5, 7)) */
/* (at creation, from the triangle shape's own vertices): agent +0x14 = 1 / |v2 - v1|, 1 / |v0 - v2|,
 * 1 / |v1 - v0|, 1 / L and L = |(v2 - v1) x (v0 - v2)| (twice the area) */
static void ct_tri_data(const float v[3][4], float o[5]) {
    float e0[4], a[4], b[4], c[4];
    sub4(e0, v[2], v[1]);
    sub4(b, v[1], v[0]);
    sub4(a, v[0], v[2]);
    o[0] = rsqrt_newton(dot3(e0, e0));
    o[1] = rsqrt_newton(dot3(a, a));
    o[2] = rsqrt_newton(dot3(b, b));
    cross4(c, e0, a);
    float L = sqrtf(dot3(c, c));  /* (single) */
    o[3] = (float)(1.0L / (XR)L); /* 1 / L on the x87 */
    o[4] = L;
}
/* the triangle's planes from its world vertices and the agent's data: n = (1 / L) (v2 - v1) x (v0 - v2);
 * the edges' planes r_i = (edge i / |edge i|) x n (edge 0 v1 -> v2, 1 v2 -> v0, 2 v0 -> v1), as the columns of a
 * matrix with n: p' = M (p - v0) gives the three edge distances (negative inside; edge 0's offset -L / |edge 0|)
 * and the height over the face */
static void ct_planes(const float v[3][4], const float d[5], float M[16], float n[4]) {
    float e0[4], a[4], b[4], c[4], s0[4], s1[4], s2[4];
    sub4(e0, v[2], v[1]);
    sub4(a, v[0], v[2]);
    sub4(b, v[1], v[0]);
    cross4(c, e0, a);
    for (int k = 0; k < 4; k++) n[k] = d[3] * c[k];
    for (int k = 0; k < 4; k++) {
        s0[k] = d[0] * e0[k];
        s1[k] = d[1] * a[k];
        s2[k] = d[2] * b[k];
    }
    cross4(M, s0, n);
    cross4(M + 4, s1, n);
    cross4(M + 8, s2, n);
    float t;
    t = M[1];
    M[1] = M[4];
    M[4] = t;
    t = M[2];
    M[2] = M[8];
    M[8] = t;
    t = M[6];
    M[6] = M[9];
    M[9] = t;
    M[3] = n[0];
    M[7] = n[1];
    M[11] = n[2];
    M[12] = -(d[4] * d[0]);
    M[13] = M[14] = M[15] = 0.0f;
}
/* (M0 x + M1 y) + (M2 z + M3) */
static void ct_mat(const float M[16], const float *p, float *o) {
    float r[4];
    for (int k = 0; k < 4; k++) r[k] = (M[k] * p[0] + M[4 + k] * p[1]) + (M[8 + k] * p[2] + M[12 + k]);
    copy4(o, r);
}
/* the capsule (A, in its body) against the segment s[0] -> s[1] (world) of radius rB: the closest points of
 * the two segments into slot 0 when nearer than the slot's distance, and, with the axes near parallel, the two ends'
 * pairs into slots 1 and 2 (CapsCaps code without its manager) */
static void ct_capseg(const GskShape *sa, const GskBody *ba, const float s[2][4], float rB, float pts[3][8]) {
    float vA[2][4], vB[2][4], dA[4], dB[4], a0[4], a1[4], r[4];
    for (int i = 0; i < 2; i++) xf_point(&ba->xf, sa->v[i], vA[i]);
    copy4(vB[0], s[0]);
    copy4(vB[1], s[1]);
    const float EPS = FB(0x34000000u);
    sub4(dA, vA[1], vA[0]);
    sub4(dB, vB[1], vB[0]);
    float c = dot3(dA, dB);
    copy4(a0, vA[0]);
    copy4(a1, vA[1]);
    if (c < 0.0f) {
        neg4(dA);
        c = -c;
        copy4(a0, vA[1]);
        copy4(a1, vA[0]);
    }
    sub4(r, vB[0], a0);
    float e = dot3(dA, r), f = dot3(dB, r), aa = dot3(dA, dA), bb = dot3(dB, dB);
    float p28 = (float)((XR)bb * aa), p20 = (float)((XR)c * c);
    XR det = fabsl((XR)p28 - p20), num = (XR)bb * e - (XR)f * c, sp;
    float numf = (float)num, t;
    int code;
    if (det * det <= num * det) {
        sp = 1.0;
        code = 1;
    } else if (numf <= 0.0f) {
        sp = 0.0;
        code = 2;
    } else if (!(det > ((XR)fabsf(p28) + p20) * FB(0x35800000u))) {
        sp = 1.0;
        code = 1;
    }
    else {
        sp = (XR)numf / det;
        code = 0;
    }
    XR tt = (XR)c * sp - f;
    t = (float)tt;
    if (tt >= bb) {
        t = 1.0f;
        code = 4;
        goto again;
    }
    if (t <= 0.0f) {
        t = 0.0f;
        code = 8;
        goto again;
    }
    t = (float)((XR)t / bb);
    goto done;
again:
    {
        XR sv = (XR)t * c + e;
        float svf = (float)sv;
        if (sv <= 0.0) {
            sp = 0.0;
            code |= 2;
        } else if (svf >= aa) {
            sp = 1.0;
            code |= 1;
        } else
            sp = (XR)svf / aa;
    }
done:
    {
        float sf = (float)sp, pA[4], pB[4], dd[4];
        XR R = (XR)rB + sa->radius, Rt = (XR)pts[0][3] + R;
        for (int k = 0; k < 4; k++) pA[k] = a0[k] + sf * dA[k];
        for (int k = 0; k < 4; k++) pB[k] = vB[0][k] + t * dB[k];
        sub4(dd, pA, pB);
        float nn = dot3(dd, dd);
        if (!(nn < Rt * Rt)) return;
        float *P = pts[0];
        copy4(P + 4, dd);
        XR len = sqrtl(nn);
        if (nn < EPS) perp(dA, P + 4);
        float rr = rsqrt_newton(dot3(P + 4, P + 4)), s1 = (float)((XR)rB - len), n[4];
        for (int k = 0; k < 4; k++) n[k] = rr * P[4 + k];
        for (int k = 0; k < 4; k++) P[k] = pA[k] + s1 * n[k];
        P[3] = (float)(len - R);
        copy4(P + 4, n);
        if (det > (XR)p28 * FB(0x3e4ccccdu)) return; /* 0.2 */
        XR ip = 1.0L / p28, kA = ip * aa, E = e, Fm = -(XR)f;
        float kB = (float)((XR)bb * ip), a[4], b[4];
        copy4(a, a0);
        copy4(b, vB[0]);
        int mask = 0xa;
        for (int k = 1; k <= 2; k++) {
            if (!(code & mask)) {
                float pa[4], pb[4];
                copy4(pa, a);
                copy4(pb, b);
                int ok = 1, ma = 0, mb = 0;
                if (Fm > 0) {
                    if (Fm > bb)
                        ok = 0;
                    else if (E > 0) {
                        if (E > aa)
                            ok = 0;
                        else if (E * E * kB < Fm * Fm * kA)
                            ma = 1;
                        else
                            mb = 1;
                    } else
                        mb = 1;
                } else if (E > 0) {
                    if (E > aa)
                        ok = 0;
                    else
                        ma = 1;
                }
                if (ma) {
                    float u = (float)(kB * E);
                    for (int j = 0; j < 4; j++) pa[j] = a[j] + u * dA[j];
                }
                if (mb) {
                    float u = (float)(Fm * kA);
                    for (int j = 0; j < 4; j++) pb[j] = b[j] + u * dB[j];
                }
                if (ok) {
                    float d2[4];
                    sub4(d2, pa, pb);
                    XR R2 = (XR)rB + sa->radius, Rt2 = R2 + pts[k][3];
                    float n2 = dot3(d2, d2);
                    if (n2 < Rt2 * Rt2) {
                        float *Q = pts[k];
                        copy4(Q + 4, d2);
                        XR l2 = sqrtl(n2);
                        if (n2 > EPS) {
                            float r2 = rsqrt_newton(dot3(Q + 4, Q + 4));
                            for (int j = 0; j < 4; j++) Q[4 + j] = r2 * Q[4 + j];
                        } else
                            copy4(Q + 4, P + 4);
                        float s2 = (float)((XR)rB - l2);
                        for (int j = 0; j < 4; j++) Q[j] = pa[j] + s2 * Q[4 + j];
                        Q[3] = (float)(l2 - R2);
                    }
                }
            }
            if (k == 2) break;
            Fm = ((XR)bb - Fm) - c; /* the other ends */
            E = ((XR)aa - E) - c;
            copy4(a, a1);
            copy4(b, vB[1]);
            neg4(dA);
            neg4(dB);
            mask = 5;
        }
    }
}
static int sign_mask4(const float *v) {
    int m = 0;
    for (int k = 0; k < 4; k++) {
        FU w;
        w.f = v[k];
        m |= (int)(w.u >> 31) << k;
    }
    return m;
}
/* the edges' vertex tables: edge i runs from v[E1[i]] to v[E0[i]] */
static const int8_t CT_E0[3] = { 2, 0, 1 }, CT_E1[3] = { 1, 2, 0 };

void hka_capsule_tri_init(GskCapTri *g, const GskShape *tri) {
    g->id[0] = g->id[1] = g->id[2] = 0xffff;
    ct_tri_data((const float (*)[4])tri->v, g->tri);
}
/* "TtCapsuleTri": three slots (agent +0xc: three ids). The capsule's ends in the triangle's planes (p' =
 * M (end - v0)):
 *  - both ends beyond one plane by more than rA + rB + tolerance, or both below the face by more: nothing;
 *  - the ends on both sides of the face and the crossing inside the triangle: slot 1 only, the end with the smaller
 *    height (inside the edges) pushed through (normal n for an end below, -n above, distance -|h| - (rA + rB)), or a
 *    point where the axis passes an edge when that is nearer (the axis against the edge's plane and the face);
 *  - else, when every edge has an end inside it: slots 0 / 1 for the ends: the face (h - rA - rB, normal +-n) when
 *    the end projects inside, else the nearest of the edges it is outside (over the whole axis, skipped when
 *    the closest point is at the other end; the normal along the separation, or the axis x edge, or the edge's plane);
 *  - else the edges with both ends outside them, each against the capsule as a segment (all three slots).
 * Slots nearer than the tolerance are added and output; the others removed. */
/* one edge of the end-edge loops: from P0 along the axis d
 * against edge i into the slot Sl when nearer than it. e: the end whose clamped closest point skips the edge (a
 * closest point clamped to the other end of the axis); both (both-ends mode): the clamp makes e 1 instead.
 * Returns 0 when the edge was skipped by the clamp test (the caller's e may have changed) */
static void ct_edge(const float P0[4], const float d[4], const float V[3][4], const float M[16], int i, float Rf,
                    float rB, float *Sl, int *e, int both) {
    const float *va = V[CT_E0[i]], *vb = V[CT_E1[i]];
    float ed[4], o[12], v[4], nr[4];
    sub4(ed, va, vb);
    int code = seg_seg(P0, d, vb, ed, o);
    XR s = (XR)Rf + Sl[3];
    if (!(o[8] < s * s)) return;
    if (code & (1 << *e)) {
        if (!both) return;
        *e = 1;
    }
    if (code == 0)
        cross4(v, d, ed);
    else if (!(o[8] <= FB(0x28800000u)))
        copy4(v, o + 4); /* 1.42e-14 */
    else {
        o[4] = M[i];
        o[5] = M[4 + i];
        o[6] = M[8 + i];
        o[7] = 0.0f;
        cross4(v, d, ed);
        float l2 = dot3(v, v);
        if (l2 <= FB(0x28800000u)) copy4(v, o + 4);
    }
    float kk = rsqrt_newton(dot3(v, v));
    for (int k = 0; k < 4; k++) nr[k] = kk * v[k];
    float dp = dot3(nr, o + 4);
    XR h = dp;
    if (dp < 0.0f) {
        neg4(nr);
        h = -(XR)dp;
    }
    float s2 = (float)((XR)rB - h);
    for (int k = 0; k < 4; k++) Sl[k] = o[k] + s2 * nr[k];
    Sl[3] = (float)(h - Rf);
    copy4(Sl + 4, nr);
}
/* the body of and of (mode 1): the three slots S from the capsule sa (in ba) and the triangle sb
 * (in bb, its data tri). Mode 0 (the agent) sends edges with both ends outside them to; mode 1 (getClosest-
 * Points) runs them through ct_edge into slot 0, both ends at once */
static void ct_slots(const float tri[5], const GskShape *sa, const GskBody *ba, const GskShape *sb, const GskBody *bb,
                     float tol, int mode, float S[3][8]) {
    float P[2][4], V[3][4], M[16], n[4], Q[2][4], tmp[4];
    for (int i = 0; i < 2; i++) xf_point(&ba->xf, sa->v[i], P[i]);
    for (int i = 0; i < 3; i++) xf_point(&bb->xf, sb->v[i], V[i]);
    ct_planes((const float (*)[4])V, tri, M, n);
    for (int i = 0; i < 2; i++) {
        sub4(tmp, P[i], V[0]);
        ct_mat(M, tmp, Q[i]);
    }
    const float rB = sb->radius;
    XR R2 = (XR)sa->radius + rB, Rt = R2 + tol;
    const float Rf = (float)R2, Rtf = (float)Rt;
    memset(S, 0, 3 * 8 * sizeof(float));
    S[0][3] = S[1][3] = S[2][3] = FLT_MAX;
    {
        int m1 = 0, m0 = 0;
        for (int k = 0; k < 4; k++) {
            m1 |= (Rtf < Q[1][k]) << k;
            m0 |= (Rtf < Q[0][k]) << k;
        }
        if (m0 & m1) return;
    }
    if (Q[0][3] < -Rt && Q[1][3] < -Rt) return;
    int mk[2] = { sign_mask4(Q[0]), sign_mask4(Q[1]) };
    if ((mk[0] ^ mk[1]) & 8) {
        float t = (float)((XR)Q[0][3] / ((XR)Q[0][3] - Q[1][3])), X[4];
        for (int k = 0; k < 4; k++) X[k] = (1.0f - t) * Q[0][k] + t * Q[1][k];
        if ((sign_mask4(X) & 7) == 7) {
            /* through the face */
            S[1][3] = -FLT_MAX;
            for (int e = 0; e < 2; e++) {
                if ((mk[e] & 7) != 7) continue;
                XR val = -fabsl((XR)Q[e][3]) - Rf;
                if (!(val > S[1][3])) continue;
                float s, nr[4];
                copy4(nr, n);
                if (mk[e] & 8)
                    s = (float)((XR)rB - Q[e][3]);
                else {
                    neg4(nr);
                    s = (float)(-(XR)rB - Q[e][3]);
                }
                for (int k = 0; k < 4; k++) S[1][k] = P[e][k] + s * n[k];
                S[1][3] = (float)val;
                copy4(S[1] + 4, nr);
            }
            float D[4];
            sub4(D, Q[1], Q[0]);
            XR dw2 = (XR)D[3] * D[3];
            for (int i = 0; i < 3; i++) {
                float di = D[i];
                XR inv = 1.0L / ((XR)di * di + dw2);
                XR c = (XR)Q[0][3] * di - (XR)D[3] * Q[0][i];
                float q = (float)(c * c * inv);
                XR s = (XR)S[1][3] + Rf;
                if (!(q < s * s)) continue;
                float u = (float)(-(((XR)di * Q[0][i] + (XR)D[3] * Q[0][3]) * inv));
                if (!(u > FB(0xb8d1b717u))) continue; /* -1e-4 */
                if (!(u < FB(0x3f800347u))) continue; /* 1.0001 */
                float en[4] = { M[i], M[4 + i], M[8 + i], 0.0f }, a = D[3], b, v[4], nr[4];
                if (!(D[3] < 0.0f))
                    b = -di;
                else {
                    a = -D[3];
                    b = di;
                }
                XR sq = sqrtl((XR)q);
                for (int k = 0; k < 4; k++) v[k] = a * en[k] + b * n[k];
                float kk = rsqrt_newton(dot3(v, v));
                for (int k = 0; k < 4; k++) nr[k] = kk * v[k];
                float mm = (float)((XR)rB + sq);
                for (int k = 0; k < 4; k++) S[1][k] = ((1.0f - u) * P[0][k] + u * P[1][k]) + mm * nr[k];
                S[1][3] = (float)(-sq - Rf);
                copy4(S[1] + 4, nr);
            }
            return;
        }
    }
    int orm = mk[0] | mk[1];
    float d[4];
    sub4(d, P[1], P[0]);
    if ((orm & 7) != 7) {
        if (mode == 0) {
            S[0][3] = S[1][3] = S[2][3] = tol;
            for (int i = 0; i < 3; i++) {
                if (orm & (1 << i)) continue;
                float seg[2][4];
                copy4(seg[0], V[CT_E1[i]]);
                copy4(seg[1], V[CT_E0[i]]);
                ct_capseg(sa, ba, (const float (*)[4])seg, rB, S);
            }
        } else { /* the edges not inside for both ends */
            int e = 0;
            for (int i = 0; i < 3; i++) {
                if (mk[0] & mk[1] & (1 << i)) continue;
                ct_edge(P[0], d, (const float (*)[4])V, M, i, Rf, rB, S[0], &e, 1);
            }
        }
        return;
    }
    for (int e = 0; e < 2; e++) {
        float *Sl = S[e];
        if ((mk[e] & 7) == 7) {
            float s, nr[4];
            XR dist;
            copy4(nr, n);
            if (mk[e] & 8) {
                s = (float)(-(XR)rB - Q[e][3]);
                dist = -(XR)Q[e][3] - Rf;
                neg4(nr);
            } else {
                s = (float)((XR)rB - Q[e][3]);
                dist = (XR)Q[e][3] - Rf;
            }
            for (int k = 0; k < 4; k++) Sl[k] = P[e][k] + s * n[k];
            Sl[3] = (float)dist;
            copy4(Sl + 4, nr);
            continue;
        }
        for (int i = 0; i < 3; i++) {
            if (mk[e] & (1 << i)) continue;
            int ee = e;
            ct_edge(P[0], d, (const float (*)[4])V, M, i, Rf, rB, Sl, &ee, 0);
        }
    }
}
/* "TtCapsuleTri": three slots (agent +0xc: three ids). The capsule's ends in the triangle's planes (p' =
 * M (end - v0)):
 *  - both ends beyond one plane by more than rA + rB + tolerance, or both below the face by more: nothing;
 *  - the ends on both sides of the face and the crossing inside the triangle: slot 1 only, the end with the smaller
 *    height (inside the edges) pushed through (normal n for an end below, -n above, distance -|h| - (rA + rB)), or a
 *    point where the axis passes an edge when that is nearer (the axis against the edge's plane and the face);
 *  - else, when every edge has an end inside it: slots 0 / 1 for the ends: the face (h - rA - rB, normal +-n) when
 *    the end projects inside, else the nearest of the edges it is outside (over the whole axis, skipped when
 *    the closest point is at the other end; the normal along the separation, or the axis x edge, or the edge's plane);
 *  - else the edges with both ends outside them, each against the capsule as a segment (all three slots).
 * Slots nearer than the tolerance are added and output; the others removed. */
void hka_capsule_tri(GskCapTri *g, const GskShape *sa, const GskBody *ba, const GskShape *sb, const GskBody *bb,
                     float tol, int flip, const GskMgr *m) {
    float S[3][8];
    ct_slots(g->tri, sa, ba, sb, bb, tol, 0, S);
    for (int k = 0; k < 3; k++) {
        if (S[k][3] < tol) {
            if (g->id[k] == 0xffff) {
                g->id[k] = m->add(m->ctx, S[k], S[k] + 4);
                if (g->id[k] == 0xffff) continue;
            }
            float nr[4];
            copy4(nr, S[k] + 4);
            if (flip) neg4(nr); /* the output's normals negated */
            m->out(m->ctx, S[k], nr, g->id[k]);
        } else
            agent_drop(&g->id[k], m);
    }
}
/* "TtCapsuleTriangle" (getClosestPoints, the dispatcher's (7, 5) entry; the triangle's data from its own
 * vertices each call): slots 0 / 1 as the agent's, then the nearer one (slot 1 on a tie) when nearer than
 * the tolerance (input +8) goes to the collector: out = the point (w the distance), the normal. Returns 1
 * then. */
int hka_capsule_tri_closest(const GskShape *sa, const GskBody *ba, const GskShape *sb, const GskBody *bb, float tol,
                            float out[8]) {
    float tri[5], S[3][8];
    ct_tri_data((const float (*)[4])sb->v, tri);
    ct_slots(tri, sa, ba, sb, bb, tol, 1, S);
    int k = S[0][3] < S[1][3] ? 0 : 1;
    if (!(S[k][3] < tol)) return 0;
    memcpy(out, S[k], 32);
    return 1;
}
/* the agent's points leave the manager */
void hka_capsule_tri_free(GskCapTri *g, const GskMgr *m) {
    for (int k = 0; k < 3; k++)
        if (g->id[k] != 0xffff) {
            m->remove(m->ctx, g->id[k]);
            g->id[k] = 0xffff;
        }
}
#ifdef GSK_TRACE
void gsk_trace_ct_data(const float *v, float *o) {
    ct_tri_data((const float (*)[4])v, o);
}
void gsk_trace_ct_planes(const float *v, const float *d, float *M, float *n) {
    ct_planes((const float (*)[4])v, d, M, n);
}
void gsk_trace_ct_capseg(const GskShape *sa, const GskBody *ba, const float *s, float rB, float *pts) {
    ct_capseg(sa, ba, (const float (*)[4])s, rB, (float (*)[8])pts);
}
#endif

/* ------------------------------------------------------------------ the iterative linear cast (the
 * dispatcher's linearCast entry for convex pairs: (7, 5), (4, 5), ...). A's motion state moves along the path; the
 * pair's getClosestPoints (cp) is asked with the tolerance startPointTolerance + |path| (input +8 + +0x24). */
int hk_linear_cast(HkCpFn cp, void *ctx, const GskBody *ba, const HkCastIn *in, float early_out, float start[8],
                   int *has_start, float hit[8]) {
    float q[8], p[8];
    float qtol = (float)((XR)in->start_tol + in->plen);
    *has_start = 0;
    if (!cp(ctx, ba, qtol, q)) return 0;
    const float dist = q[3];
    memcpy(p, q, 32);
    if (dist < in->start_tol) {
        memcpy(start, q, 32);
        *has_start = 1;
    } /* the start collector (+0x18) */
    float proj = dot3(q + 4, in->path);
    XR dend = (XR)dist + proj;
    float dendf = (float)dend;
    if (dend > 0.0L) return 0; /* (the x87 compares: NaN goes on) */
    if ((XR)proj + in->max_extra >= 0.0L) return 0;
    if (dist <= in->early_out_dist) { /* already within the early out */
        if (!(dist > 0.0f)) {
            p[3] = 0.0f;
            memcpy(hit, p, 32);
            return 1;
        }
        XR f = (XR)dist / ((XR)dist - dendf);
        if (f > early_out) return 0;
        p[3] = (float)f;
        memcpy(hit, p, 32);
        return 1;
    }
    float frac = (float)((XR)dist / ((XR)dist - dendf));
    p[3] = frac;
    GskBody b = *ba;
    for (int it = in->max_iter - 1; it >= 0; it--) {
        for (int k = 0; k < 4; k++) b.xf.t[k] = ba->xf.t[k] + frac * in->path[k];
        if (!cp(ctx, &b, qtol, q)) return 0;
        float pj = dot3(q + 4, in->path);
        if (pj >= 0.0f) return 0;
        XR npj = -(XR)pj;
        if ((XR)q[3] + (XR)frac * npj > npj) return 0; /* the rest of the path falls short */
        XR nf = (XR)q[3] / npj + frac;
        if (nf > early_out) return 0;
        memcpy(p, q, 32);
        frac = (float)nf;
        p[3] = frac;
        if (q[3] <= in->early_out_dist) break;
    }
    memcpy(hit, p, 32);
    return 1;
}
#ifdef GSK_TRACE
typedef struct {
    const GskShape *sa, *sb;
    const GskBody *bb;
} CtTraceCtx;
static int ct_trace_cp(void *ctx, const GskBody *ba, float tol, float out[8]) {
    const CtTraceCtx *c = ctx;
    return hka_capsule_tri_closest(c->sa, ba, c->sb, c->bb, tol, out);
}
int gsk_trace_cast_captri(const GskShape *sa, const GskBody *ba, const GskShape *sb, const GskBody *bb,
                          const HkCastIn *in, float early_out, float *start, int *has_start, float *hit) {
    CtTraceCtx c = { sa, sb, bb };
    return hk_linear_cast(ct_trace_cp, &c, ba, in, early_out, start, has_start, hit);
}
#endif

/* ------------------------------------------------------------------ the SphereTriangle queries ((4, 5)
 * entry: getClosestPoints) */
/* the triangle's data: with e0 = v0 - v1, e1 = v2 - v1, det = 1 / (|e1|² |e0|² - (e1·e0)²) (x87), |e0|² det,
 * |e1|² det, (e1·e0) det, 1 / |e0 x e1| */
static void st_tri_data(const float v[3][4], float o[4]) {
    float e0[4], e1[4], c[4];
    sub4(e0, v[0], v[1]);
    sub4(e1, v[2], v[1]);
    float a00 = dot3(e0, e0), a11 = dot3(e1, e1), a01 = dot3(e1, e0);
    XR det = 1.0L / ((XR)a11 * a00 - (XR)a01 * a01);
    cross4(c, e0, e1);
    float L = sqrtf(dot3(c, c));
    o[0] = (float)(a00 * det);
    o[1] = (float)(a11 * det);
    o[2] = (float)(a01 * det);
    o[3] = (float)(1.0L / (XR)L);
}
/* the point p against the triangle: the barycentric tests with a 0.001 margin (x87);
 * inside, the face normal turned towards p and the height (returns 0); else the region tables..:
 * an edge or, at a vertex, the nearer of its two edges, the normal from the closest point to p and the
 * distance (returns 1). out: the normal (4), +4 the distance */
static const int8_t ST_REG[8] = { -1, 0, 1, -6, 2, -7, -8, -1 };
static const int8_t ST_TB[24] = { -1, 0, 1, -6, 2, -7, -8, -1, 2, 0, 1, 2, 0, 0, 0, 0, 0, 0, 0, 52, -1, -1, 127, 127 };
#define ST_AT(addr) ST_TB[(addr) - 0x42562c]
static int st_point_tri(const float p[4], const float v[3][4], const float dat[4], float out[5]) {
    float e0[4], d[4], e1[4];
    sub4(e0, v[0], v[1]);
    sub4(d, v[1], p);
    sub4(e1, v[2], v[1]);
    float la = dot3(d, e0), lb = dot3(d, e1);
    XR s = (XR)lb * dat[2] - (XR)la * dat[1];
    XR t = (XR)la * dat[2] - (XR)lb * dat[0];
    float bar[3] = { (float)(s + FB(0x3a83126fu)), (float)(((XR)FB(0x3f8020c5u) - s) - t),
                     (float)(t + FB(0x3a83126fu)) };
    int mask = 0;
    for (int k = 0; k < 3; k++) mask |= (0.0f < bar[k]) << k;
    if (mask == 7) {
        float c[4], n[4];
        cross4(c, e0, e1);
        for (int k = 0; k < 4; k++) n[k] = dat[3] * c[k];
        float h = dot3(n, d);
        if (h > 0.0f) {
            neg4(n);
            out[4] = h;
        } else
            out[4] = -h;
        copy4(out, n);
        return 0;
    }
    int r = ST_REG[mask];
    if (r < 0) {
        float q[4], w[4];
        int ib = ST_AT(0x42563c + r), ia = ST_AT(0x42563e + r);
        seg_point(p, v[ia], v[ib], q);
        sub4(w, p, q);
        float l2 = dot3(w, w), k = rsqrt_newton(l2);
        out[4] = l2 * k;
        for (int j = 0; j < 4; j++) out[j] = k * w[j];
        return 1;
    }
    float q1[4], q2[4], w1[4], w2[4];
    seg_point(p, v[r], v[ST_AT(0x425636 + r)], q1);
    seg_point(p, v[ST_AT(0x425634 + r)], v[r], q2);
    sub4(w1, p, q1);
    sub4(w2, p, q2);
    float d1 = dot3(w1, w1), d2 = dot3(w2, w2);
    const float *w = w1;
    float dd = d1;
    if (!(d1 < d2)) {
        w = w2;
        dd = d2;
    }
    XR inv = 1.0L / sqrtl((XR)dd);
    out[4] = (float)((XR)dd * inv);
    float fi = (float)inv;
    for (int j = 0; j < 4; j++) out[j] = fi * w[j];
    return 1;
}
#undef ST_AT
/* "TtSphereTriangle" (getClosestPoints): the sphere's centre (A's translation) against the triangle (in B's
 * body); under rA + rB + tolerance: the point on the triangle's surface, the distance less both radii */
/* its part after the triangle's data and world vertices (V, dat: functions of B's shape and body alone,
 * the same at each of a linear cast's iterations: hk_cast_shapes makes them once) */
static int st_closest(const GskShape *sa, const GskBody *ba, const GskShape *sb, const float V[3][4],
                      const float dat[4], float tol, float out[8]) {
    float o[5];
    st_point_tri(ba->xf.t, V, dat, o);
    XR R = (XR)sa->radius + sb->radius;
    if (!(R + tol > o[4])) return 0;
    float s = (float)((XR)sb->radius - o[4]);
    for (int k = 0; k < 4; k++) out[k] = ba->xf.t[k] + s * o[k];
    out[3] = (float)((XR)o[4] - R);
    copy4(out + 4, o);
    return 1;
}
static void st_prep(const GskShape *sb, const GskBody *bb, float V[3][4], float dat[4]) {
    st_tri_data((const float (*)[4])sb->v, dat);
    for (int i = 0; i < 3; i++) xf_point(&bb->xf, sb->v[i], V[i]);
}
int hka_sphere_tri_closest(const GskShape *sa, const GskBody *ba, const GskShape *sb, const GskBody *bb, float tol,
                           float out[8]) {
    float V[3][4], dat[4];
    st_prep(sb, bb, V, dat);
    return st_closest(sa, ba, sb, (const float (*)[4])V, dat, tol, out);
}

/* ------------------------------------------------------------------ the SphereCapsule getClosestPoints (
 * (4, 7) entry "TtSphereCapsule"; (7, 4) calls it through the flipping collector): the
 * maths of the agent. GERA: a centre on the axis leaves the normal's w the stale stack word (0 here) */
int hka_sphere_capsule_closest(const GskShape *sa, const GskBody *ba, const GskShape *sb, const GskBody *bb, float tol,
                               float out[8]) {
    float v[2][4], q[4], d[4], p[8];
    xf_point(&bb->xf, sb->v[0], v[0]);
    xf_point(&bb->xf, sb->v[1], v[1]);
    seg_point(ba->xf.t, v[0], v[1], q);
    XR R = (XR)sa->radius + sb->radius, Rt = R + tol;
    sub4(d, ba->xf.t, q);
    float nn = dot3(d, d);
    if (!(nn < Rt * Rt)) return 0;
    XR len;
    if (nn > 0.0f) {
        copy4(p + 4, d);
        len = sqrtl(nn);
    } else {
        float e[4];
        sub4(e, v[1], v[0]);
        p[7] = 0.0f;
        perp(e, p + 4);
        len = 0.0;
    }
    float r = rsqrt_newton(dot3(p + 4, p + 4));
    for (int k = 0; k < 4; k++) p[4 + k] = r * p[4 + k];
    float s = (float)((XR)sb->radius - len);
    for (int k = 0; k < 4; k++) p[k] = ba->xf.t[k] + s * p[4 + k];
    p[3] = (float)(len - R);
    memcpy(out, p, 32);
    return 1;
}
/* the flipped linear cast (and the other flipped convex pairs' linearCast): B is cast along -path against
 * A, the collectors wrapped: each point moved by its w (the hit's fraction;
 * a start point's distance) times the path, the normal negated */
int hk_linear_cast_flipped(HkCpFn cp, void *ctx, const GskBody *bb, const HkCastIn *in, float early_out, float start[8],
                           int *has_start, float hit[8]) {
    HkCastIn fi = *in;
    for (int k = 0; k < 4; k++) {
        FU w;
        w.f = in->path[k];
        w.u ^= 0x80000000u;
        fi.path[k] = w.f;
    }
    int h = hk_linear_cast(cp, ctx, bb, &fi, early_out, start, has_start, hit);
    float *pts[2] = { *has_start ? start : NULL, h ? hit : NULL };
    for (int i = 0; i < 2; i++) {
        float *p = pts[i];
        if (!p) continue;
        float w = p[3], o[4];
        for (int k = 0; k < 4; k++) o[k] = p[k] + w * in->path[k];
        o[3] = w;
        copy4(p, o);
        neg4(p + 4);
    }
    return h;
}
#ifdef GSK_TRACE
typedef struct {
    const GskShape *s, *c;
    const GskBody *cb;
} ScTraceCtx;
static int sc_trace_cp(void *ctx, const GskBody *ba, float tol, float out[8]) {
    const ScTraceCtx *c = ctx;
    return hka_sphere_capsule_closest(c->s, ba, c->c, c->cb, tol, out);
}
/* (4, 7): the sphere sa (in ba) cast at the capsule sc (in bc); flip: (7, 4): the capsule (bc) cast
 * at the sphere (ba) */
int gsk_trace_cast_sc(const GskShape *sa, const GskBody *ba, const GskShape *sc, const GskBody *bc, const HkCastIn *in,
                      int flip, float early_out, float *start, int *has_start, float *hit) {
    ScTraceCtx c = { sa, sc, bc };
    if (!flip) return hk_linear_cast(sc_trace_cp, &c, ba, in, early_out, start, has_start, hit);
    return hk_linear_cast_flipped(sc_trace_cp, &c, ba, in, early_out, start, has_start, hit);
}
#endif

/* ------------------------------------------------------------------ more getClosestPoints for the proxies (step 6) */
/* (SphereSphere, (4, 4)): the centres' difference A - B, under tol + rB + rA (x87): the normal by 1 / sqrt
 * (x87; (1, 0, 0, 0) for coincident centres), the point on B's surface */
int hka_sphere_sphere_closest(const GskShape *sa, const GskBody *ba, const GskShape *sb, const GskBody *bb, float tol,
                              float out[8]) {
    float d[4], n[4];
    sub4(d, ba->xf.t, bb->xf.t);
    float nn = dot3(d, d);
    XR th = ((XR)tol + sb->radius) + sa->radius;
    if (!(nn < th * th)) return 0;
    XR len;
    if (nn > 0.0f) {
        XR inv = 1.0L / sqrtl((XR)nn);
        float fi = (float)inv;
        len = inv * nn; /* (fi is the rounded float; len uses the unrounded one) */
        for (int k = 0; k < 4; k++) n[k] = fi * d[k];
    } else {
        len = 0.0;
        n[0] = 1.0f;
        n[1] = n[2] = n[3] = 0.0f;
    }
    XR R = (XR)sb->radius + sa->radius;
    for (int k = 0; k < 4; k++) out[k] = bb->xf.t[k] + sb->radius * n[k];
    out[3] = (float)(len - R);
    copy4(out + 4, n);
    return 1;
}
/* "TtCapsCaps" (getClosestPoints, (7, 7)): one point, the segments' closest points; the normal
 * the separation, or with both inside the axes' cross product (turned along the separation), or a perpendicular of
 * A's axis when degenerate (w: a stale word on the Xbox, 0 here) */
int hka_capsule_capsule_closest(const GskShape *sa, const GskBody *ba, const GskShape *sb, const GskBody *bb, float tol,
                                float out[8]) {
    float vA[2][4], vB[2][4], dA[4], dB[4], o[12], n[4];
    for (int i = 0; i < 2; i++) {
        xf_point(&ba->xf, sa->v[i], vA[i]);
        xf_point(&bb->xf, sb->v[i], vB[i]);
    }
    sub4(dA, vA[1], vA[0]);
    sub4(dB, vB[1], vB[0]);
    int code = seg_seg(vA[0], dA, vB[0], dB, o);
    XR R = (XR)sa->radius + sb->radius, Rt = R + tol;
    if (o[8] > Rt * Rt) return 0;
    XR len = sqrtl((XR)o[8]);
    int degen = 0;
    if (code) {
        if (!(o[8] > 0.0f))
            degen = 1;
        else
            copy4(n, o + 4);
    } else {
        float v[4];
        cross4(v, dA, dB);
        float l2 = dot3(v, v);
        if (!(l2 > FB(0x34000000u)))
            degen = 1;
        else {
            float dp = dot3(v, o + 4);
            if (dp < 0.0f) neg4(v);
            copy4(n, v);
        }
    }
    if (degen) {
        n[3] = 0.0f;
        perp(dA, n);
    }
    float r = rsqrt_newton(dot3(n, n));
    for (int k = 0; k < 4; k++) n[k] = r * n[k];
    float s = (float)((XR)sb->radius - len);
    for (int k = 0; k < 4; k++) out[k] = o[k] + s * n[k];
    out[3] = (float)(len - R);
    copy4(out + 4, n);
    return 1;
}
/* "LtGsk" (the GSK getClosestPoints, (1, 1): capsule-box and the other convex pairs without their own entry):
 * the agent's closest-point step once with a fresh cache (for B a triangle, else), the
 * penetration routine allowed; under the tolerance (x87 compare) the point on B's surface (via B's space and its
 * transform, as the agent's manifold keeps it) and the world normal */
int gsk_closest_static(const GskShape *a, const GskBody *ba, const GskShape *b, const GskBody *bb, float tol,
                       float out[8]) {
    GskXf rel;
    memset(&rel, 0, sizeof(rel));
    gsk_xf_inv_mul(&rel, &ba->xf, &bb->xf);
    GskCache c;
    gsk_cache_init(&c, a, b, &rel);
    Gsk g;
    memset(&g, 0, sizeof(g));
    float o[4];
    if (gsk_closest(&g, a, b, &rel, &c, o)) return 0;
    float r[20];
    memset(r, 0, sizeof(r));
    gsk_result(&g, &c, o, r);
    xf_rot(&ba->xf, r, r + 16);
    XR dist = ((XR)r[8] - a->radius) - b->radius;
    if (!(dist < tol)) return 0;
    float sa = -a->radius, sd = (float)(-dist), p[4], q[4], loc[4];
    for (int k = 0; k < 4; k++) p[k] = r[4 + k] + sa * r[k];
    for (int k = 0; k < 4; k++) q[k] = (p[k] + sd * r[k]) - rel.t[k];
    for (int k = 0; k < 3; k++) loc[k] = (rel.c[k][0] * q[0] + rel.c[k][1] * q[1]) + rel.c[k][2] * q[2];
    loc[3] = loc[2];
    xf_point(&bb->xf, loc, out);
    out[3] = (float)dist;
    copy4(out + 4, r + 16);
    return 1;
}

/* ------------------------------------------------------------------ the dispatcher's linearCast for convex leaf pairs
 */
/* the flipping cast collectors: each point moved by its w times the path the
 * flipped cast was given, the normal negated */
static void cast_unflip(float *p, const float path[4]) {
    float w = p[3], o[4];
    for (int k = 0; k < 4; k++) o[k] = p[k] + w * path[k];
    o[3] = w;
    copy4(p, o);
    neg4(p + 4);
}
typedef struct {
    const GskShape *a, *b;
    const GskBody *bb;
    HkCpFn2 fn;
} LeafCp;
static int leaf_cp(void *ctx, const GskBody *ba, float tol, float out[8]) {
    const LeafCp *c = ctx;
    return c->fn(c->a, ba, c->b, c->bb, tol, out);
}
/* hka_sphere_tri_closest with the triangle's data and world vertices made once per linear cast */
typedef struct {
    const GskShape *a, *b;
    float V[3][4], dat[4];
} StCp;
static int st_cp(void *ctx, const GskBody *ba, float tol, float out[8]) {
    const StCp *c = ctx;
    return st_closest(c->a, ba, c->b, (const float (*)[4])c->V, c->dat, tol, out);
}
/* the (A, B) entry: its getClosestPoints, or 0 for a flipped entry
 * (SphereBox (6, 4), SphereCapsule (7, 4), SphereTriangle (5, 4), CapsuleTriangle (5, 7): B is cast
 * along -path against A, the points moved back) */
static HkCpFn2 leaf_entry(int ta, int tb, int *flip) {
    *flip = 0;
    switch (ta * 8 + tb) {
        case 4 * 8 + 4: return hka_sphere_sphere_closest;
        case 4 * 8 + 6: return hka_sphere_box_closest;
        case 4 * 8 + 7: return hka_sphere_capsule_closest;
        case 4 * 8 + 5: return hka_sphere_tri_closest;
        case 7 * 8 + 7: return hka_capsule_capsule_closest;
        case 7 * 8 + 5: return hka_capsule_tri_closest;
        case 6 * 8 + 4:
        case 7 * 8 + 4:
        case 5 * 8 + 4:
        case 5 * 8 + 7: *flip = 1; return NULL;
        default: return gsk_closest_static; /* (1, 1): box-box, box-capsule, capsule-box, box-triangle */
    }
}
int hk_cast_shapes(const GskShape *a, const GskBody *ba, const GskShape *b, const GskBody *bb, const HkCastIn *in,
                   float start[8], int *has_start, float hit[8]) {
    int flip;
    HkCpFn2 fn = leaf_entry(a->type, b->type, &flip);
    if (flip) {
        HkCastIn fi = *in;
        for (int k = 0; k < 4; k++) {
            FU w;
            w.f = in->path[k];
            w.u ^= 0x80000000u;
            fi.path[k] = w.f;
        }
        int h = hk_cast_shapes(b, bb, a, ba, &fi, start, has_start, hit);
        if (*has_start) cast_unflip(start, in->path);
        if (h) cast_unflip(hit, in->path);
        return h;
    }
    if (fn == hka_sphere_tri_closest) { /* (GERA) the triangle's part once per cast (st_prep) */
        StCp s = { a, b };
        st_prep(b, bb, s.V, s.dat);
        return hk_linear_cast(st_cp, &s, ba, in, FLT_MAX, start, has_start, hit);
    }
    LeafCp c = { a, b, bb, fn };
    return hk_linear_cast(leaf_cp, &c, ba, in, FLT_MAX, start, has_start, hit);
}
/* the flipped list cast ((-1, 0xa)) and its children (the list's keys in order, the
 * transform shape's motion state body x child): child k of B cast along -path against A, the points moved
 * back. One child: the caller gives its shape and composed motion state */
int hk_cast_list_child(const GskShape *a, const GskBody *ba, const GskShape *child, const GskBody *bc,
                       const HkCastIn *in, float start[8], int *has_start, float hit[8]) {
    HkCastIn fi = *in;
    for (int k = 0; k < 4; k++) {
        FU w;
        w.f = in->path[k];
        w.u ^= 0x80000000u;
        fi.path[k] = w.f;
    }
    int h = hk_cast_shapes(child, bc, a, ba, &fi, start, has_start, hit);
    if (*has_start) cast_unflip(start, in->path);
    if (h) cast_unflip(hit, in->path);
    return h;
}
#ifdef GSK_TRACE
int gsk_trace_cast_shapes(const GskShape *a, const GskBody *ba, const GskShape *b, const GskBody *bb,
                          const HkCastIn *in, int list, float *start, int *has_start, float *hit) {
    if (list) return hk_cast_list_child(a, ba, b, bb, in, start, has_start, hit);
    return hk_cast_shapes(a, ba, b, bb, in, start, has_start, hit);
}
#endif
/* a x c (the transform shape's motion state): rotation columns (a c0 x + a c1 y) + a c2 z, the
 * translation the same of c's plus a's */
void gsk_xf_mul(GskXf *o, const GskXf *a, const GskXf *c) {
    GskXf r;
    for (int k = 0; k < 4; k++) {
        const float *v = k < 3 ? c->c[k] : c->t;
        float *d = k < 3 ? r.c[k] : r.t;
        for (int j = 0; j < 4; j++) d[j] = (a->c[0][j] * v[0] + a->c[1][j] * v[1]) + a->c[2][j] * v[2];
    }
    for (int j = 0; j < 4; j++) r.t[j] += a->t[j];
    *o = r;
}
#ifdef GSK_TRACE
void gsk_trace_xf_mul(float *o, const float *a, const float *c) {
    gsk_xf_mul((GskXf *)o, (const GskXf *)a, (const GskXf *)c);
}
#endif
