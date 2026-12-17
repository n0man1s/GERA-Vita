/* Character shadows: CShadow, the shadow manager's slots and the CProjector (see eagl_shadow.h). Original GERA code,
 *  the engine's own float order is kept where it decides a
 * comparison (the 400 m^2 slot test, the 20 m fade, the 0.01 / 0.58 alpha tests). */
#include "render/eagl_shadow.h"
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "core/bytes.h"
#include "core/eagl_bpd.h"
#include "core/vecmath.h"
#include "render/eagl_cptvis.h"

/* the shadow's constants (bUseShadowParams is in no level, so the defaults stand) */
#define SH_FADE      20.0f  /* ShadowFadeDistance */
#define SH_FADE_LEN  9.0f
#define SH_ALPHA     0.6f   /* ShadowAlpha (a slot's) */
#define SH_ALPHA_OFF 0.5f   /* (off the slots) */
#define SH_W         0.6f
#define SH_H         0.5f
#define SH_W_OFF     0.15f
#define SH_H_OFF     0.11f
#define SH_NEAR      1.0f
#define SH_FAR       8.0f
#define SH_EYE_Y     4.0f   /* the light above and behind the shadow point */
#define SH_EYE_Z     6.0f
#define SH_EYE_Y_OFF 6.0f
#define SH_EYE_Z_OFF 2.0f
#define SH_PT_Y_OFF  -0.45f
#define SH_D2_MAX    400.0f /* (the render) and */
#define SH_MIN_ALPHA 0.01f
#define SH_BLUR_MIN  0.58f
#define SH_FOV_PAD   0.15f

float eagl_shadow_blur_min(void) {
    return SH_BLUR_MIN;
}

/* ------------------------------------------------------------ the PROJECTOR definition */
int eagl_projector_def(const uint8_t *d, uint32_t size, const char *name, EaglProjectorDef *out) {
    memset(out, 0, sizeof(*out));
    if (!d || size < 16) return 0;
    uint32_t n = rd32(d + 8), tab = rd32(d + 12), hc = eagl_crc32("PROJECTOR"), ho = eagl_crc32("ObjectType"),
             hn = eagl_crc32(name);
    for (uint32_t i = 0; i < n && tab + 12 * i + 12 <= size; i++) {
        const uint8_t *e = d + tab + 12 * i;
        if (rd32(e) != hc) continue;
        uint32_t na = rd32(e + 4), ao = rd32(e + 8);
        const uint8_t *rec[64];
        int nr = 0, mine = 0;
        for (uint32_t a = 0; a < na && a < 64 && ao + 4 * a + 4 <= size; a++) {
            uint32_t ro = rd32(d + ao + 4 * a);
            if (ro + 16 > size) continue;
            rec[nr++] = d + ro;
            if (rd32(d + ro) == ho && rd32(d + ro + 12) == hn) mine = 1;
        }
        if (!mine) continue;
        out->ok = 1;
        out->type = 0;
        out->width = out->height = out->near_ = out->far_ = 0;
        for (int r = 0; r < nr; r++) {
            uint32_t h = rd32(rec[r]), t = rd32(rec[r] + 4), v = rd32(rec[r] + 12);
            float f;
            memcpy(&f, &v, 4);
            if (h == eagl_crc32("TextureName") && (t == 0 || t == 4) && v < size) {
                size_t l = strnlen((const char *)d + v, size - v);
                if (l >= sizeof(out->texture)) l = sizeof(out->texture) - 1;
                memcpy(out->texture, d + v, l);
                out->texture[l] = 0;
            } else if (h == eagl_crc32("Type"))
                out->type = (int)v;
            else if (h == eagl_crc32("Width"))
                out->width = f;
            else if (h == eagl_crc32("Height"))
                out->height = f;
            else if (h == eagl_crc32("Near"))
                out->near_ = f;
            else if (h == eagl_crc32("Far"))
                out->far_ = f;
            else if (h == eagl_crc32("FadeParam0"))
                out->fade0 = f;
        }
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------ the projector */
/* the projection (row vectors; x / (w z), y / (h z), GL-style depth) */
static void proj_matrix(float P[16], float w, float h, float n, float f) {
    float k = 1.0f / ((f - n) * n);
    memset(P, 0, 64);
    P[0] = 1.0f / (w * n);
    P[5] = 1.0f / (h * n);
    P[10] = (n + f) * k;
    P[11] = 1.0f / n;
    P[14] = k * n * f * -2.0f;
}
static void norm3(float v[3]) { /* the planes' normalisation: x87 length, SSE 1 / l */
    float l = (float)sqrt(((double)v[0] * v[0] + (double)v[1] * v[1]) + (double)v[2] * v[2]);
    if (l != 0.0f) {
        float i = 1.0f / l;
        v[0] = v[0] * i;
        v[1] = v[1] * i;
        v[2] = v[2] * i;
    }
}
/* the frame's planes in the projector's own frame (y forward), its sphere's centre and radius */
static void frustum_local(EaglProjector *p) {
    float w = p->w, h = p->h, n = p->n, f = p->f;
    if (w == 0.0f) w = 0.1f;
    if (h == 0.0f) h = 0.1f;
    if (n < 0.0f) n = 0.1f;
    if (f < n) f = n + 1.0f;
    float q[6][3] = { { 0, -1, 0 },
                      { 0, 1, 0 },
                      { -1, 0.0f - w * 0.5f, 0 },
                      { 1, 0.0f - w * 0.5f, 0 },
                      { 0, 0.0f - h * 0.5f, 1 },
                      { 0, 0.0f - h * 0.5f, -1 } };
    for (int k = 2; k < 6; k++) norm3(q[k]);
    float dd[6] = { 0.0f - n, f, 0, 0, 0, 0 };
    for (int k = 0; k < 6; k++) {
        memcpy(p->fl[k], q[k], 12);
        p->fl[k][3] = dd[k];
    }
    p->lc[0] = 0.0f;
    p->lc[1] = (f - n) * 0.5f + n;
    p->lc[2] = 0.0f;
    /* the line from the centre along n5 x n2 (an edge of the side planes) to the far plane, its length the
     * radius (x87) */
    const float *a = p->fl[5], *b = p->fl[2];
    float e[3] = { a[1] * b[2] - b[1] * a[2], a[2] * b[0] - a[0] * b[2], b[1] * a[0] - a[1] * b[0] };
    float t = e[1] != 0.0f ? (f - p->lc[1]) / e[1] : 0.0f;
    float o[3] = { p->lc[0] + e[0] * t, p->lc[1] + e[1] * t, p->lc[2] + e[2] * t };
    double dx = (double)o[0] - p->lc[0], dy = (double)o[1] - p->lc[1], dz = (double)o[2] - p->lc[2];
    p->lr = (float)sqrt(dz * dz + dy * dy + dx * dx);
}
/* each plane through (its point n d and its normal by M, d' = n'.p') and (renormalised:
 * x87 length, SSE 1 / l, d / |n|^2), then the centre by M */
static void plane_xform(float q[4], const float *M) {
    float px = q[0] * q[3], py = q[1] * q[3], pz = q[2] * q[3];
    float ox = M[8] * pz + M[4] * py;
    ox = ox + M[0] * px;
    ox = ox + M[12];
    float oy = M[9] * pz + M[5] * py;
    oy = oy + px * M[1];
    oy = oy + M[13];
    float oz = px * M[2] + M[10] * pz;
    oz = oz + M[6] * py;
    oz = oz + M[14];
    float nx = M[8] * q[2] + M[4] * q[1];
    nx = nx + M[0] * q[0];
    float ny = M[9] * q[2] + M[5] * q[1];
    ny = ny + q[0] * M[1];
    float nz = M[2] * q[0] + M[10] * q[2];
    nz = nz + M[6] * q[1];
    float d = nx * ox + ny * oy;
    d = d + nz * oz;
    float l = (float)sqrt(((double)nx * nx + (double)ny * ny) + (double)nz * nz);
    if (l != 0.0f) {
        float i = 1.0f / l;
        nx = nx * i;
        ny = i * ny;
        nz = i * nz;
    }
    float s = nx * nx + ny * ny;
    s = s + nz * nz;
    q[0] = nx;
    q[1] = ny;
    q[2] = nz;
    q[3] = d / s;
}
static void frustum_world(EaglProjector *p) {
    const float *M = p->M;
    for (int k = 0; k < 6; k++) {
        memcpy(p->pl[k], p->fl[k], 16);
        plane_xform(p->pl[k], M);
    }
    for (int a = 0; a < 3; a++) {
        float v = p->lc[2] * M[8 + a] + p->lc[1] * M[4 + a];
        v = v + p->lc[0] * M[a];
        p->c[a] = v + M[12 + a];
    }
}
static void proj_set_matrix(EaglProjector *p, const float M[16]) {
    memcpy(p->M, M, 64);
    frustum_local(p);
    frustum_world(p);
}
static void proj_rebuild(EaglProjector *p) {
    proj_matrix(p->P, p->w, p->h, p->n, p->f);
    frustum_local(p);
    float M[16];
    memcpy(M, p->M, 64);
    proj_set_matrix(p, M);
}
int eagl_projector_visible(const EaglProjector *p, const EaglShadowView *v) { /* the view's sphere test */
    for (int k = 0; k < 6; k++)
        if (v->pl[k][0] * p->c[0] + v->pl[k][1] * p->c[1] + v->pl[k][2] * p->c[2] - v->pl[k][3] > p->lr) return 0;
    return 1;
}
int eagl_shadow_obb_in_view(const float o[15], const EaglShadowView *v) {
    for (int k = 0; k < 6; k++) {
        const float *q = v->pl[k];
        float r = fabsf(o[5] * o[0] * q[2] + o[4] * o[0] * q[1] + o[3] * o[0] * q[0]) +
                  fabsf(o[8] * o[1] * q[2] + o[7] * o[1] * q[1] + o[6] * o[1] * q[0]) +
                  fabsf(o[11] * o[2] * q[2] + o[10] * o[2] * q[1] + o[9] * o[2] * q[0]);
        if (r < (o[14] * q[2] + o[13] * q[1] + o[12] * q[0]) - q[3]) return 0;
    }
    return 1;
}

void eagl_shadow_init(EaglShadow *s, const EaglProjectorDef *d) {
    memset(s, 0, sizeof(*s));
    /* (+0x10 1.0, +0x24 FLT_MAX); +4 clear */
    s->base = 1.0f;
    s->d2 = FLT_MAX;
    if (!d || !d->ok) return;  /* finds no npcshadow: no projector */
    EaglProjector *p = &s->pr;
    static const float I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    memcpy(p->M, I, 64);
    p->w = d->width;
    p->h = d->height;
    p->n = d->near_;
    p->f = d->far_;
    p->alpha = 1.0f;
    p->k284 = 1.0f;
    p->slot = -1;
    p->type = d->type;
    p->fade0 = d->fade0;
    proj_rebuild(p);
    /* +0x26c 0, +0xd0 0 */
    p->active = 0;
    p->has_owner = 0;
    p->queued = 0;
    s->made = 1;
    s->base = 1.0f;
}

/* the eight nearest (insertion; the displaced move down until an empty entry is written over) */
static int slot_insert(EaglShadowFrame *F, EaglShadow *s, const EaglShadowCaster *c, int idx, const EaglShadowView *v) {
    if (!c->ok) return 0;
    float dx = c->pos[0] - v->eye[0], dy = c->pos[1] - v->eye[1], dz = c->pos[2] - v->eye[2];
    float d2 = dx * dx + dy * dy;
    d2 = d2 + dz * dz;
    s->d2 = d2;
    for (int i = 0; i < EAGL_SHADOW_SLOTS; i++) {
        if (!(F->sd[i] > d2) || !(d2 < SH_D2_MAX)) continue;
        int old = F->slot[i];
        float od = F->sd[i];
        F->sd[i] = d2;
        F->slot[i] = idx;
        for (int j = i + 1; j < EAGL_SHADOW_SLOTS && old >= 0; j++) {
            int t = F->slot[j];
            float td = F->sd[j];
            F->slot[j] = old;
            F->sd[j] = od;
            old = t;
            od = td;
        }
        return 1;
    }
    return 0;
}

void eagl_shadow_collect(EaglShadowFrame *F, EaglShadow *const *S, const EaglShadowCaster *C, int n,
                         const EaglShadowView *v) {
    for (int i = 0; i < EAGL_SHADOW_SLOTS; i++) {
        F->slot[i] = -1;
        F->sd[i] = FLT_MAX;
    }
    F->nlist = 0;
    for (int i = 0; i < n; i++) {
        EaglShadow *s = S[i];
        const EaglShadowCaster *c = &C[i];
        if (c->ok) {
            s->tex = 0;
            if (s->made) s->pr.tex = 0;
            if (s->made) {
                s->pr.slot = -1;
                s->pr.active = 0;
                s->pr.has_owner = 0;
                s->pr.queued = 0;
            }
        }
        if (!c->visible) continue;
        if (slot_insert(F, s, c, i, v) && s->made && eagl_projector_visible(&s->pr, v) && F->nlist < 64)
            F->list[F->nlist++] = i; /* viewport +0x160 */
    }
    for (int k = 0; k < EAGL_SHADOW_SLOTS; k++)
        if (F->slot[k] >= 0 && C[F->slot[k]].ok && S[F->slot[k]]->made) S[F->slot[k]]->pr.slot = k;
}

static void proj_off(EaglProjector *p) {
    p->has_owner = 0;
    p->active = 0;
    p->queued = 0;
}

/* the projector at the light, looking at the shadow point */
static void shadow_aim(EaglShadow *s, const EaglShadowCaster *c) {
    EaglProjector *p = &s->pr;
    float pt[3] = { c->spt[0], c->spt[1], c->spt[2] };
    float oy = SH_EYE_Y, oz = SH_EYE_Z;
    if (p->slot == -1) {
        pt[1] = pt[1] + SH_PT_Y_OFF;
        oy = SH_EYE_Y_OFF;
        oz = SH_EYE_Z_OFF;
    }
    p->has_owner = 1;
    float e[3] = { pt[0] + 0.0f, pt[1] + oy, pt[2] + oz }; /* (bss): no x offset */
    float d[3] = { pt[0] - e[0], pt[1] - e[1], pt[2] - e[2] };
    { /* (x87 length) */
        double l = sqrt((double)d[2] * d[2] + (double)d[1] * d[1] + (double)d[0] * d[0]);
        float lf = (float)l;
        if (lf != 0.0f) {
            float i = 1.0f / lf;
            d[0] *= i;
            d[1] *= i;
            d[2] *= i;
        }
    }
    float r[3] = { d[1] * 0.0f - d[2] * 0.0f, d[2] - d[0] * 0.0f, d[0] * 0.0f - d[1] }; /* d x (1, 0, 0) */
    float u[3] = { d[2] * r[1] - d[1] * r[2], r[2] * d[0] - d[2] * r[0], d[1] * r[0] - r[1] * d[0] }; /* r x d */
    float M[16] = { u[0], u[1], u[2], 0, d[0], d[1], d[2], 0, r[0], r[1], r[2], 0, e[0], e[1], e[2], 1 };
    proj_set_matrix(p, M);
    p->tex = s->tex;       /* +0x290 = the shadow's +0x20 */
}

void eagl_shadow_render(EaglShadow *s, const EaglShadowCaster *c, const EaglShadowView *v, float base) {
    s->base = base;
    if (!s->made) return;
    EaglProjector *p = &s->pr;
    if (!s->enabled || !(s->d2 < SH_D2_MAX)) {
        proj_off(p);
        return;
    }
    shadow_aim(s, c);
    /* +0x26c 1 */
    p->active = 1;
    p->queued = 0;
    float fac = p->slot == -1 ? SH_ALPHA_OFF : SH_ALPHA;
    const float *o = c->obb; /* the box's centre */
    double dx = (double)o[12] - v->eye[0], dy = (double)o[13] - v->eye[1], dz = (double)o[14] - v->eye[2];
    float d = (float)sqrt((dz * dz + dy * dy) + dx * dx); /* x87: the differences, then z^2 + y^2 + x^2 */
    if (!(d < SH_FADE)) {
        proj_off(p);
        return;
    }
    float fs = SH_FADE - SH_FADE_LEN, a;
    if (fs >= d)
        a = s->base;
    else {
        float t = d - fs;
        t = t / (SH_FADE - fs);
        a = (1.0f - t) * s->base;
    }
    s->alpha = a * fac;
    if (!(SH_MIN_ALPHA < s->alpha)) {
        proj_off(p);
        return;
    }
    if (p->slot == -1) {
        p->w = SH_W_OFF;
        p->h = SH_H_OFF;
    } else {
        p->w = SH_W;
        p->h = SH_H;
    }
    p->n = SH_NEAR;
    p->f = SH_FAR;
    proj_rebuild(p);
    p->alpha = s->alpha; /* +0x264 */
    if (eagl_shadow_obb_in_view(o, v) && eagl_projector_visible(p, v)) return;
    proj_off(p);
}

int eagl_shadow_slots(EaglShadowFrame *F, EaglShadow *const *S, const EaglShadowView *v) {
    F->non = 0;
    for (int i = 0; i < EAGL_SHADOW_SLOTS; i++) {
        int k = F->slot[i];
        F->on[i] = k >= 0 && S[k]->enabled && S[k]->made && eagl_projector_visible(&S[k]->pr, v);
        F->non += F->on[i];
    }
    return F->non;
}

void eagl_projector_constants(const EaglProjector *p, float PM[16], float info[4]) {
    const float *M = p->M;
    /* the view: rows (u.x r.x d.x) / (u.y r.y d.y) / (u.z r.z d.z), translation -(E.u, E.r, E.d) */
    float eu = M[12] * M[0] + M[13] * M[1];
    eu = eu + M[14] * M[2];
    float er = M[12] * M[8] + M[13] * M[9];
    er = er + M[14] * M[10];
    float ed = M[12] * M[4] + M[13] * M[5];
    ed = ed + M[14] * M[6];
    float V[16] = { M[0], M[8],  M[4], 0, M[1],      M[9],      M[5],      0,
                    M[2], M[10], M[6], 0, 0.0f - eu, 0.0f - er, 0.0f - ed, 1.0f };
    float T[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0.5f, 0.5f, 0.0f, 1 };
    float VP[16];
    mat4_mul(V, p->P, VP);
    mat4_mul(VP, T, PM);
    float f0 = p->fade0 != 0.0f ? p->fade0 : 1.0f;
    float w = p->k284 * p->alpha;
    w = w * 128.0f;
    w = w * f0;
    w = w * 0.0078125f;
    info[0] = info[1] = info[2] = 1.0f;
    info[3] = w;
}

void eagl_shadow_camera(EaglShadow *s, const float spt[3], float radius, float eye[3], float at[3], float *fov) {
    /* (4, 6) */
    eye[0] = spt[0] + 0.0f;
    eye[1] = spt[1] + SH_EYE_Y;
    eye[2] = spt[2] + SH_EYE_Z;
    memcpy(at, spt, 12);
    if (s->fov == 0.0f && radius > 0.0f) {                                 /* cached in the node's +0xc8 */
        float L = sqrtf(SH_EYE_Z * SH_EYE_Z + SH_EYE_Y * SH_EYE_Y + 0.0f);
        /* the CRT's asin (atan of x over sqrt((1 + x)(1 - x))) */
        double x = (double)radius / (double)L;
        double a = atan2(x, sqrt((1.0 + x) * (1.0 - x))) + (double)SH_FOV_PAD;
        a = a * (double)57.2957763671875f;
        s->fov = (float)(a + a);
    }
    *fov = s->fov;
}

/* ------------------------------------------------------------ the receivers */
static int node_ok(const EaglShadowCpt *t, uint32_t o) {
    return o && o + 0x50 <= t->size;
}
static int32_t build(EaglShadowCpt *t, uint32_t o, uint32_t *cap, int depth) {
    if (!node_ok(t, o) || depth > 64) return -1;
    if (t->nnode >= *cap) {
        uint32_t nc = *cap ? *cap * 2 : 64;
        uint32_t *off = realloc(t->off, nc * 4);
        int32_t (*kid)[2] = realloc(t->kid, nc * 8);
        uint8_t *lf = realloc(t->leaf, nc);
        if (off) t->off = off;
        if (kid) t->kid = kid;
        if (lf) t->leaf = lf;
        if (!off || !kid || !lf) return -1;
        *cap = nc;
    }
    int32_t me = (int32_t)t->nnode++;
    t->off[me] = o;
    t->kid[me][0] = t->kid[me][1] = -1;
    uint32_t type = rd32(t->cpt + o + 4);
    t->leaf[me] = type == 1;
    if (type != 1) {
        int32_t a = build(t, rd32(t->cpt + o + 0x48), cap, depth + 1);
        t->kid[me][0] = a;
        int32_t b = build(t, rd32(t->cpt + o + 0x4c), cap, depth + 1);
        t->kid[me][1] = b;
    }
    return me;
}
/* a leaf's records for model m: {count, 20-byte records {group, -, flags, -, -}} or NULL */
static const uint8_t *leaf_recs(const EaglShadowCpt *t, uint32_t node, int m, uint32_t *nr) {
    uint32_t L = rd32(t->cpt + node + 0x48);
    *nr = 0;
    if (!L || L + 4 > t->size) return NULL;
    uint32_t nm = rd32(t->cpt + L);
    if ((uint32_t)m >= nm || L + 8 + 4 * (uint32_t)m > t->size) return NULL;
    uint32_t q = rd32(t->cpt + L + 4 + 4 * (uint32_t)m);
    if (!q || q + 4 > t->size) return NULL;
    uint32_t n = rd32(t->cpt + q);
    while (n && q + 4 + 20 * n > t->size) n--;
    *nr = n;
    return t->cpt + q + 4;
}
int eagl_shadow_cpt_init(EaglShadowCpt *t, const uint8_t *cpt, uint32_t size, EaglGroupBoxFn box, void *ctx) {
    memset(t, 0, sizeof(*t));
    t->cpt = cpt;
    t->size = size;
    if (!cpt || size < 0x50) return -1;
    uint32_t cap = 0;
    if (build(t, rd32(cpt + 0x4c), &cap, 0) < 0) {
        eagl_shadow_cpt_free(t);
        return -1;
    }
    t->flags = calloc(t->nnode ? t->nnode : 1, 4);
    t->leaves = malloc((t->nnode ? t->nnode : 1) * 4);
    if (!t->flags || !t->leaves) {
        eagl_shadow_cpt_free(t);
        return -1;
    }
    for (uint32_t i = 0; i < t->nnode; i++)
        if (t->leaf[i]) t->leaves[t->nleaf++] = i;
    /* at the load: the receiving records' group boxes, 1 m larger, from FLT_MAX / -FLT_MAX */
    for (int a = 0; a < 3; a++) {
        t->rmin[a] = FLT_MAX;
        t->rmax[a] = -FLT_MAX;
    }
    for (uint32_t li = 0; li < t->nleaf; li++) {
        uint32_t o = t->off[t->leaves[li]];
        uint32_t L = rd32(cpt + o + 0x48);
        if (!L || L + 4 > size) continue;
        uint32_t nm = rd32(cpt + L);
        for (uint32_t m = 0; m < nm && m < 16; m++) {
            uint32_t nr;
            const uint8_t *r = leaf_recs(t, o, (int)m, &nr);
            for (uint32_t k = 0; r && k < nr; k++, r += 20) {
                if (!(rd32(r + 8) & 1)) continue;
                float mn[3], mx[3];
                if (!box || !box(ctx, (int)m, (int)rd32(r), mn, mx)) continue;
                for (int a = 0; a < 3; a++) {
                    float lo = mn[a] - 1.0f, hi = mx[a] + 1.0f;
                    if (!(t->rmin[a] >= lo)) lo = t->rmin[a];
                    t->rmin[a] = lo;
                    if (!(hi >= t->rmax[a])) hi = t->rmax[a];
                    t->rmax[a] = hi;
                }
                t->recv = 1;
            }
        }
    }
    return 0;
}
void eagl_shadow_cpt_free(EaglShadowCpt *t) {
    free(t->off);
    free(t->kid);
    free(t->leaf);
    free(t->flags);
    free(t->leaves);
    memset(t, 0, sizeof(*t));
}
static void view_walk(EaglShadowCpt *t, int32_t i, const float (*pl)[4], uint32_t in) {
    if (i < 0) return;
    uint32_t st = 0;
    if (cpt_box_outside(t->cpt + t->off[i], pl, in, &st)) return; /* (the subtree stays clear) */
    if (!t->leaf[i]) {
        view_walk(t, t->kid[i][0], pl, st);
        view_walk(t, t->kid[i][1], pl, st);
    }
    t->flags[i] |= 0x800;
}
int eagl_shadow_cpt_view(EaglShadowCpt *t, const float pl[6][4]) {
    if (!t->nnode) return 0;
    memset(t->flags, 0, t->nnode * 4);
    view_walk(t, 0, pl, 0x3f);
    return (t->flags[0] & 0x800) != 0;
}
int eagl_shadow_cpt_holds(const EaglShadowCpt *t, const float p[3]) {
    return t->rmin[0] < p[0] && p[0] < t->rmax[0] && t->rmin[1] < p[1] && p[1] < t->rmax[1] && t->rmin[2] < p[2] &&
           p[2] < t->rmax[2];
}
static int mark(EaglShadowCpt *t, int32_t i, const float (*pl)[4], uint32_t bit, uint32_t in) {
    if (!(t->flags[i] & 0x800)) return 0;
    uint32_t st = 0;
    if (in && cpt_box_outside(t->cpt + t->off[i], pl, in, &st)) return 0;
    uint32_t type = rd32(t->cpt + t->off[i] + 4);
    if (type == 1) {
        t->flags[i] |= bit;
        return 1;
    }
    if (type != 0) return 0;
    int a = 0, b = 0;
    int32_t k0 = t->kid[i][0], k1 = t->kid[i][1];
    if (k0 >= 0 && (t->flags[k0] & 0x800)) a = mark(t, k0, pl, bit, st);
    /* (asks the first child's pointer) */
    if (k0 >= 0 && k1 >= 0 && (t->flags[k1] & 0x800)) b = mark(t, k1, pl, bit, st);
    return a || b;
}
int eagl_shadow_cpt_mark(EaglShadowCpt *t, const float pl[6][4], uint32_t bit) {
    return t->nnode ? mark(t, 0, pl, bit, 0x3ff) : 0;
}
int eagl_shadow_cpt_groups(EaglShadowCpt *t, uint32_t bit, int model, uint8_t *on, int ngroup) {
    int cnt = 0;
    memset(on, 0, (size_t)ngroup);
    for (uint32_t li = 0; li < t->nleaf; li++) {
        uint32_t i = t->leaves[li];
        if (!(t->flags[i] & 0x800)) continue;
        int hit = (t->flags[i] & bit) != 0;
        if (hit) t->flags[i] &= ~bit;
        uint32_t nr;
        const uint8_t *r = leaf_recs(t, t->off[i], model, &nr);
        for (uint32_t k = 0; r && k < nr; k++, r += 20) {
            uint32_t g = rd32(r);
            if (g >= (uint32_t)ngroup) continue;
            int rv = hit && (rd32(r + 8) & 1);
            on[g] = (uint8_t)rv;
            cnt += rv;
        }
    }
    return cnt;
}
