/* The compartments' visibility for drawing (eagl_cptvis.h). Original GERA code. */
#include "render/eagl_cptvis.h"
#include <math.h>
#include <string.h>
#include "core/bytes.h"

/* planes in camera space (x right, y forward, z up; outward normals, n.p - d > 0 outside), here in GL eye
 * space (x right, y up, -z forward: camera (x, y, z) = eye (x, -z, y), a normal (a, b, c) becomes (a, c, -b)), with the
 * camera's tangents X (+0xc8), Y (+0xcc) and the shear A (the viewport's +0x14; its vertical bounds Y (1 + A) and
 * Y (1 - A)) written as GERA's frustum: Ytop = Y (1 + A), Ybot = Y (1 - A):
 *   0 (0, -1, 0) d -near; 1 (0, 1, 0) d far; 2 (-1, -X, 0); 3 (1, -X, 0); 4 (0, -(Y + AY), 1); 5 (0, AY - Y, -1);
 *   6 .. 9 as 2 .. 5 with 2X and 2Y (the AY terms unchanged); each normal normalised (x87 length, 1 / len in single).
 * then takes each through the camera's world matrix and normalises its normal again. */
static void norm3(float n[3]) {
    double l2 = (double)n[0] * n[0] + (double)n[1] * n[1] + (double)n[2] * n[2];
    float l = (float)sqrt(l2);
    if (l != 0.0f) {
        float k = 1.0f / l;
        n[0] *= k;
        n[1] *= k;
        n[2] *= k;
    }
}
void eagl_cptvis_planes(const float M[16], float n, float f, float X, float Ytop, float Ybot, float pl[10][4]) {
    float Y = (Ytop + Ybot) * 0.5f;
    const float e[10][4] = {
        { 0, 0, 1, -n },    { 0, 0, -1, f },     { -1, 0, X, 0 },    { 1, 0, X, 0 },        { 0, 1, Ytop, 0 },
        { 0, -1, Ybot, 0 }, { -1, 0, 2 * X, 0 }, { 1, 0, 2 * X, 0 }, { 0, 1, Y + Ytop, 0 }, { 0, -1, Y + Ybot, 0 },
    };
    for (int p = 0; p < 10; p++) {
        float ne[3] = { e[p][0], e[p][1], e[p][2] };
        norm3(ne);
        /* eye = R w + t (R, t from M): n_e.eye - d = (R^T n_e).w - (d - n_e.t) */
        float w[3];
        for (int j = 0; j < 3; j++) w[j] = M[j * 4] * ne[0] + M[j * 4 + 1] * ne[1] + M[j * 4 + 2] * ne[2];
        float dw = e[p][3] - (ne[0] * M[12] + ne[1] * M[13] + ne[2] * M[14]);
        norm3(w);
        pl[p][0] = w[0];
        pl[p][1] = w[1];
        pl[p][2] = w[2];
        pl[p][3] = dw;
    }
}

/* as it computes: each axis's dot with the normal on the x87 (double precision, the game's control word
 * 0x27f), its magnitude stored as a float; r = (|a0.n| h0 + |a1.n| h1) + |a2.n| h2 and s = ((c.x n.x + c.y n.y) +
 * c.z n.z) - d in single. Outside: s > r (not with a NaN); straddling unless s < -r. */
int eagl_cptvis_outside(const uint8_t *node, const float pl[10][4], uint32_t in, uint32_t *st) {
    const uint8_t *o = node + 0xc;
    float h0 = read_float(o), h1 = read_float(o + 4), h2 = read_float(o + 8);
    const uint8_t *a0 = o + 0xc, *a1 = o + 0x18, *a2 = o + 0x24, *c = o + 0x30;
    for (int p = 0; p < 10; p++) {
        uint32_t bit = 1u << p;
        if (!(in & bit)) continue;
        const float *q = pl[p];
        double d0 = (double)read_float(a0) * q[0] + (double)read_float(a0 + 4) * q[1];
        d0 = d0 + (double)read_float(a0 + 8) * q[2];
        double d1 = (double)read_float(a1) * q[0] + (double)read_float(a1 + 4) * q[1];
        d1 = d1 + (double)read_float(a1 + 8) * q[2];
        double d2 = (double)read_float(a2) * q[0] + (double)read_float(a2 + 4) * q[1];
        d2 = d2 + (double)read_float(a2 + 8) * q[2];
        float f0 = (float)fabs(d0), f1 = (float)fabs(d1), f2 = (float)fabs(d2);
        float r = f0 * h0;
        float t = f1 * h1;
        r = r + t;
        t = f2 * h2;
        r = r + t;
        float s = read_float(c) * q[0];
        t = q[1] * read_float(c + 4);
        s = s + t;
        t = read_float(c + 8) * q[2];
        s = s + t;
        s = s - q[3];
        if (s > r) return 1;
        if (!(s < 0.0f - r)) *st |= bit;
    }
    return 0;
}

/* a leaf's record list for model m: {n, n x 20-byte {group, state, flags, ActiveLights, variant}}, or NULL */
static const uint8_t *leaf_records(const EaglShadowCpt *t, const uint8_t *node, int m, uint32_t *nr) {
    *nr = 0;
    uint32_t L = rd32(node + 0x48);
    if (!L || L + 4 > t->size) return NULL;
    if ((uint32_t)m >= rd32(t->cpt + L) || L + 8 + 4 * (uint32_t)m > t->size) return NULL; /* (the data: never) */
    uint32_t q = rd32(t->cpt + L + 4 + 4 * (uint32_t)m);
    if (!q || q + 4 > t->size) return NULL;
    uint32_t n = rd32(t->cpt + q);
    while (n && q + 4 + 20 * n > t->size) n--;
    *nr = n;
    return t->cpt + q + 4;
}

typedef struct {
    EaglShadowCpt *t;
    uint8_t *en;
    int nmodel, ng;
    const float (*pl)[4];
    const EaglVisLights *L;
} Walk;

static void vis_clear(Walk *w, int32_t i, int depth) {
    EaglShadowCpt *t = w->t;
    if (i < 0 || depth > 64 || !(t->flags[i] & 0x800)) return;
    const uint8_t *n = t->cpt + t->off[i];
    uint32_t type = rd32(n + 4);
    if (type == 1) { /* every model's records: enable word 0 */
        for (int m = 0; m < w->nmodel; m++) {
            uint32_t nr;
            const uint8_t *r = leaf_records(t, n, m, &nr);
            for (uint32_t k = 0; r && k < nr; k++, r += 20) {
                uint32_t g = rd32(r);
                if (g < (uint32_t)w->ng) w->en[m * w->ng + (int)g] = 0;
            }
        }
    } else if (type == 0) { /* (other types: only their own flag) */
        vis_clear(w, t->kid[i][0], depth + 1);
        vis_clear(w, t->kid[i][1], depth + 1);
    }
    t->flags[i] &= ~0x800u;
}

static void vis_walk(Walk *w, int32_t i, uint32_t in, uint32_t mask, int depth) {
    EaglShadowCpt *t = w->t;
    if (i < 0 || depth > 64) return;
    const uint8_t *n = t->cpt + t->off[i];
    uint32_t st = 0;
    if (eagl_cptvis_outside(n, w->pl, in, &st)) {
        if (t->flags[i] & 0x800) vis_clear(w, i, depth);
        return;
    }
    if (mask && w->L && w->L->narrow) mask = w->L->narrow(w->L->ctx, n, mask); /* per light of the mask */
    if (rd32(n + 4) == 1) {
        int idx[4] = { -1, -1, -1, -1 }, ni = 0; /* the first four of the mask */
        for (int k = 0; w->L && k < w->L->nlist && k < 32 && ni < 4; k++)
            if (mask & (1u << k)) idx[ni++] = k < 16 ? k : -1;
        for (int m = 0; m < w->nmodel; m++) {
            uint32_t nr;
            const uint8_t *r = leaf_records(t, n, m, &nr);
            for (uint32_t k = 0; r && k < nr; k++, r += 20) {
                uint32_t g = rd32(r);
                /* (the engine: >= the model's +0x9c faults; the data: never) */
                if (g >= (uint32_t)w->ng) continue;
                w->en[m * w->ng + (int)g] = 1;
                int variant = mask && (rd32(r + 8) & 2) ? 4 : 3;
                if (w->L && w->L->leaf) w->L->leaf(w->L->ctx, m, (int)g, variant, idx);
            }
        }
    } else {
        vis_walk(w, t->kid[i][0], st, mask, depth + 1);
        vis_walk(w, t->kid[i][1], st, mask, depth + 1);
    }
    t->flags[i] |= 0x800;
}

int eagl_cptvis_walk(EaglShadowCpt *t, uint8_t *en, int nmodel, int ng, const float pl[10][4], uint32_t lmask,
                     const EaglVisLights *L) {
    if (!t || !t->nnode || !en) return 0; /* no tree, not rendered */
    uint32_t st = 0;
    if (eagl_cptvis_outside(t->cpt + t->off[0], pl, 0x3ff, &st)) return 0;
    Walk w = { t, en, nmodel, ng, pl, L };
    vis_walk(&w, 0, 0x3ff, lmask, 0);
    return 1;
}
