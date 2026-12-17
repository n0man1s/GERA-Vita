/* The characters' Havok 2 character proxies, the simplex solver and EA's player / NPC physics steps (eagl_proxy.h).
 * Original GERA code. "+0x.." offsets are the hkCharacterProxy's fields unless stated otherwise. */
#include "phys/eagl_proxy.h"
#include "phys/player.h"
#include "phys/eagl_gsk.h"
#include "phys/eagl_hk.h"
#include <math.h>
#include <string.h>
#include <float.h>
#include "core/vecmath.h"

HkpStats hkp_stats;
#ifdef GERA_PROF
/* (profile builds) the soldiers' physics step split (hkp_npf_on while eagl_char.c runs hkp_npc_step; the
 * player's proxy is not counted): see eagl_proxy.h */
int hkp_npf_on;
uint64_t hkp_npf[HKP_NPF_N];
uint64_t eagl_gpf_now(void);
#define NPF_T(v) uint64_t v = hkp_npf_on ? eagl_gpf_now() : 0
#define NPF_ADD(i, t0)                                                                                                 \
    do {                                                                                                               \
        if (hkp_npf_on) {                                                                                              \
            hkp_npf[i] += eagl_gpf_now() - (t0);                                                                       \
            hkp_npf[HKP_NPF_REG]++;                                                                                    \
        }                                                                                                              \
    } while (0)
#define NPF_N(i, k)                                                                                                    \
    do {                                                                                                               \
        if (hkp_npf_on) hkp_npf[i] += (k);                                                                             \
    } while (0)
#else
#define NPF_T(v)       ((void)0)
#define NPF_ADD(i, t0) ((void)0)
#define NPF_N(i, k)    ((void)0)
#endif

#define EPS 1.1920929e-07f

static inline void sub3(float *o, const float *a, const float *b) {
    o[0] = a[0] - b[0];
    o[1] = a[1] - b[1];
    o[2] = a[2] - b[2];
}
static inline void add3(float *o, const float *a, const float *b) {
    o[0] = a[0] + b[0];
    o[1] = a[1] + b[1];
    o[2] = a[2] + b[2];
}
static inline void madd3(float *o, const float *a, float s, const float *b) {
    o[0] = a[0] + s * b[0];
    o[1] = a[1] + s * b[1];
    o[2] = a[2] + s * b[2];
}
static inline void scale3(float *o, float s, const float *a) {
    o[0] = s * a[0];
    o[1] = s * a[1];
    o[2] = s * a[2];
}
static inline void copy3(float *o, const float *a) {
    o[0] = a[0];
    o[1] = a[1];
    o[2] = a[2];
}

/* ======================================================================== bodies (player.h CollWorld) */
static int body_is_dyn(uint32_t b) {
    return b != 0xffffffffu && (b & 0xc0000000u) == 0x40000000u;
}
/* a character's shape phantom (HKP_PHANTOM_BODY | slot): a collidable without a rigid body */
static int body_is_phantom(uint32_t b) {
    return (b & 0xc0000000u) == HKP_PHANTOM_BODY;
}
/* the Havok world's bodies (eagl_hk: the placed objects' collision parts, keyframed; the dump objects) */
static int body_is_hk(uint32_t b) {
    return (b & 0xf0000000u) == HK_PROXY_BODY;
}
/* keyframed parts, fixed rest */
static int body_mtype(uint32_t b) {
    return body_is_phantom(b) ? 0 : body_is_dyn(b) ? 6 : 7;
}
/* a point's body's motion type: the Havok bodies' from the cast (6 keyframed, 4 dynamic) */
static int pt_mtype(const HkpPoint *p) {
    return body_is_hk(p->body) ? p->mtype : body_mtype(p->body);
}
/* the rigid body of a contact (the listeners' ground: collidable type 1, else 0 / none) */
static uint32_t body_rigid(uint32_t b) {
    return body_is_phantom(b) ? 0xffffffffu : b;
}
static const HkpProxy *phantom_proxy(const CollWorld *w, uint32_t b) {
    if (!body_is_phantom(b)) return NULL;
    int i = (int)(b & 0x3fffffffu);
    return i < w->nchars ? w->chars[i] : NULL;
}
/* the .cdb sections' bodies carry property 3 (their material table); the placed objects' do not */
static int body_has_materials(uint32_t b) {
    return b < HK_PROXY_BODY;
}
static const CollMotion *body_motion(const CollWorld *w, uint32_t b) {
    if (!body_is_dyn(b)) return NULL;
    uint32_t i = b & 0x3fffffffu;
    return i < w->nmot ? &w->mot[i] : NULL;
}
/* motion: v + w x (p - centre of mass); fixed bodies 0 */
static void point_velocity(const CollWorld *w, uint32_t b, const float p[3], float out[3]) {
    if (body_is_hk(b)) {
        hk_body_point_velocity((int)(b & 0x0fffffffu), p, out);
        return;
    }
    const CollMotion *m = body_motion(w, b);
    out[0] = out[1] = out[2] = 0;
    if (!m) return;
    float r[3];
    sub3(r, p, m->com);
    cross3(out, m->w, r);
    add3(out, out, m->v);
}
static int body_moving_keyframed(const CollWorld *w, uint32_t b) {
    if (body_is_hk(b)) return hk_body_kf_moving((int)(b & 0x0fffffffu));
    const CollMotion *m = body_motion(w, b);
    return m && dot3(m->v, m->v) > 0.0f;
}

/* ======================================================================== the simplex solver */
typedef struct {          /* hkSurfaceConstraintInfo, 0x40 bytes */
    float n[3], d;        /* +0x00 plane: normal, w = distance */
    float v[3];           /* +0x10 velocity */
    float sf, eu, ed, df; /* +0x20 static friction, +0x24 extra up, +0x28 extra down, +0x2c dynamic */
    int prio;             /* +0x30 priority: 0 dynamic, 1 keyframed, 2 fixed */
} SxPlane;
typedef struct {
    uint8_t touched;
    float time, penalty;
    int status;
} SxInter; /* hkSurfaceConstraintInteraction */
typedef struct {
    float pos[3], vel[3], maxv[3], up[3];
    float dt, mindt;
    SxPlane *c;
    int nc;
} SxIn;
typedef struct {
    float pos[3], vel[3];
    float dt;
    SxInter *it;
} SxOut;
typedef struct {
    int idx;
    SxPlane *p;
    SxInter *it;
} SxSup;
typedef struct {
    SxSup s[4];
    int n;
    float time;
    const SxIn *in;
    SxOut *out;
} SxInfo;

static SxInter *inter_of(const SxInfo *I, const SxPlane *p) {
    return &I->out->it[p - I->in->c];
}

/* 1 while the velocity still moves into the plane (relative speed along the normal < -0.001) */
static int sx_into(const SxPlane *p, const float v[3]) {
    float r[3];
    sub3(r, v, p->v);
    return dot3(r, p->n) < -0.001f;
}

/* the support planes sorted by (priority, |velocity|^2), equal pairs swapped */
static void sx_sort(SxInfo *I) {
    for (int i = 1; i < I->n; i++)
        for (int j = i; j < I->n; j++) {
            const SxPlane *a = I->s[i - 1].p, *b = I->s[j].p;
            if (a->prio < b->prio) continue;
            if (a->prio == b->prio && dot3(a->v, a->v) < dot3(b->v, b->v)) continue;
            SxSup t = I->s[i - 1];
            I->s[i - 1] = I->s[j];
            I->s[j] = t;
        }
}

/* one plane. Static friction (with the extra up / down friction by the tangent's direction against up,
 * and the sideways part kept when only the extra friction holds), dynamic friction restoring speed. */
static void sx_solve1d(const SxInfo *I, const SxPlane *c, const float vin[3], float out[3]) {
    float rel[3];
    sub3(rel, vin, c->v);
    float dn = dot3(rel, c->n), dn2 = dn * dn, rel2 = dot3(rel, rel);
    float t[3];
    madd3(t, rel, -dn, c->n);
    const float *up = I->in->up;
    float extra = dot3(t, up) > 0.0f ? c->eu : c->ed;
    float sf = c->sf;
    if (extra > 0.0f) {
        float s[3];
        cross3(s, up, c->n);
        float k = 0.0f, l2 = dot3(s, s);
        if (l2 > EPS) {
            scale3(s, 1.0f / sqrtf(l2), s);
            k = dot3(t, s);
            if (k * k <= sf * sf * dn2) {
                madd3(t, t, -k, s);
                k = 0.0f;
            }
        }
        float a = extra + sf;
        if (!(rel2 - k * k - dn2 > a * a * dn2)) {
            if (k == 0.0f) {
                copy3(out, c->v);
                return;
            }
            scale3(t, k, s);
        }
    } else if (!((sf * sf + 1.0f) * dn2 < rel2)) {
        copy3(out, c->v);
        return;
    }
    if (c->df < 1.0f) {
        float t2 = dot3(t, t);
        if (t2 >= EPS && rel2 * 0.001f < t2) {
            float f = (1.0f - c->df) * sqrtf(rel2 / t2) + c->df;
            scale3(t, f, t);
            madd3(t, t, -dot3(c->n, t), c->n);
        }
    }
    add3(out, t, c->v);
}

/* two planes: the crease's velocity v0 (meets both planes' velocities, the mean along the crease),
 * friction along the crease; fails to two 1d solves (status 2) when parallel or faster than maxSurfaceVelocity */
static void sx_solve2d(SxInfo *I, const SxPlane *A, const SxPlane *B, const float vin[3], float out[3]) {
    float ax[3];
    cross3(ax, A->n, B->n);
    float l2 = dot3(ax, ax);
    if (l2 > EPS) {
        float il = 1.0f / sqrtf(l2), d[3], dxa[3], bxd[3], vs[3];
        scale3(d, il, ax);
        cross3(dxa, d, A->n);
        cross3(bxd, B->n, d);
        float dA = dot3(A->n, A->v), dB = dot3(B->n, B->v);
        add3(vs, A->v, B->v);
        float hs = 0.5f * dot3(d, vs), v0[3];
        for (int k = 0; k < 3; k++) v0[k] = il * (ax[k] * hs + bxd[k] * dA + dxa[k] * dB);
        if (fabsf(v0[0]) < I->in->maxv[0] && fabsf(v0[1]) < I->in->maxv[1] && fabsf(v0[2]) < I->in->maxv[2]) {
            float rel[3];
            sub3(rel, vin, v0);
            float rel2 = dot3(rel, rel), ud = dot3(I->in->up, d), rd = dot3(rel, d);
            float ex = rd * ud > 0.0f ? A->eu + B->eu : A->ed + B->ed;
            float sf2 = (ex * ud + A->sf + B->sf) * 0.5f, df2 = (A->df + B->df) * 0.5f, rd2 = rd * rd;
            if (!(sf2 * sf2 * (rel2 - rd2) < rd2)) {
                copy3(out, v0);
                return;
            }
            if (df2 < 1.0f && rel2 * 0.001f < rd2) rd = (fabsf(1.0f / rd) * sqrtf(rel2) * (1.0f - df2) + df2) * rd;
            madd3(out, v0, rd, d);
            return;
        }
    }
    sx_sort(I);
    inter_of(I, A)->status = 2;
    inter_of(I, B)->status = 2;
    float t[3];
    sx_solve1d(I, A, vin, t);
    sx_solve1d(I, B, t, out);
}

/* three planes: the velocity meeting all three planes' velocities; fails to the 2d solves (status 1) */
static void sx_solve3d(SxInfo *I, const SxPlane *A, const SxPlane *B, const SxPlane *C, const float vin[3],
                       float out[3]) {
    float axc[3], bxa[3], cxb[3];
    cross3(axc, A->n, C->n);
    cross3(bxa, B->n, A->n);
    cross3(cxb, C->n, B->n);
    float det = dot3(axc, B->n);
    if (!(fabsf(det) < EPS)) {
        float inv = 1.0f / det, dA = dot3(A->n, A->v), dB = dot3(B->n, B->v), dC = dot3(C->n, C->v), v[3];
        for (int k = 0; k < 3; k++) v[k] = inv * (axc[k] * dB + cxb[k] * dA + bxa[k] * dC);
        if (fabsf(v[0]) < I->in->maxv[0] && fabsf(v[1]) < I->in->maxv[1] && fabsf(v[2]) < I->in->maxv[2]) {
            copy3(out, v);
            return;
        }
    }
    sx_sort(I);
    inter_of(I, B)->status = 1;
    inter_of(I, A)->status = 1;
    inter_of(I, C)->status = 1;
    int n0 = I->n;
    float t[3];
    sx_solve2d(I, B, A, vin, t);
    copy3(out, t);
    if (n0 == I->n) {
        sx_solve2d(I, B, C, out, t);
        copy3(out, t);
    }
    if (n0 == I->n) {
        sx_solve2d(I, A, C, out, t);
        copy3(out, t);
    }
}

/* solve with the current support planes, dropping those the result leaves */
static void sx_solve(SxInfo *I) {
    const float *vin = I->in->vel;
    float *vout = I->out->vel;
    for (;;) {
        switch (I->n) {
            case 1: sx_solve1d(I, I->s[0].p, vin, vout); return;
            case 2: {
                float t[3];
                sx_solve1d(I, I->s[1].p, vin, t);
                if (!sx_into(I->s[0].p, t)) {
                    copy3(vout, t);
                    I->s[0] = I->s[1];
                    I->n = 1;
                    return;
                }
                sx_solve2d(I, I->s[0].p, I->s[1].p, vin, vout);
                return;
            }
            case 3: {
                float t[3];
                sx_solve1d(I, I->s[2].p, vin, t);
                if (!sx_into(I->s[0].p, t) && !sx_into(I->s[1].p, t)) {
                    copy3(vout, t);
                    I->s[0] = I->s[2];
                    I->n = 1;
                    return;
                }
                int again = 0;
                for (int i = 0; i < 2; i++) {
                    if (I->n < 3) {
                        again = 1;
                        break;
                    }
                    float t2[3];
                    sx_solve2d(I, I->s[i].p, I->s[2].p, vin, t2);
                    if (!sx_into(I->s[1 - i].p, t2)) {
                        I->s[1 - i] = I->s[1];
                        I->s[1] = I->s[2];
                        I->n = 2;
                        again = 1;
                        break;
                    }
                }
                if (again || I->n < 3) continue;
                sx_solve3d(I, I->s[1].p, I->s[0].p, I->s[2].p, vin, vout);
                return;
            }
            case 4: {
                int again = 0;
                for (int k = 0; k < 3; k++) {
                    float t3[3];
                    sx_solve3d(I, I->s[(k + 2) % 3].p, I->s[(k + 1) % 3].p, I->s[3].p, vin, t3);
                    if (!sx_into(I->s[k].p, t3)) {
                        I->s[k] = I->s[2];
                        I->s[2] = I->s[3];
                        I->n = 3;
                        again = 1;
                        break;
                    }
                }
                if (again) continue;
                const SxPlane *p0 = I->s[0].p, *p1 = I->s[1].p, *p2 = I->s[2].p, *p3 = I->s[3].p;
                float t[3], r[3];
                copy3(t, vin);
                sx_sort(I);
                int n0 = I->n;
                sx_solve3d(I, p1, p0, p2, t, r);
                copy3(t, r);
                if (n0 == I->n) {
                    sx_solve3d(I, p1, p0, p3, t, r);
                    copy3(t, r);
                }
                if (n0 == I->n) {
                    sx_solve3d(I, p2, p0, p3, t, r);
                    copy3(t, r);
                }
                if (n0 == I->n) {
                    sx_solve3d(I, p2, p1, p3, t, r);
                    copy3(t, r);
                }
                copy3(vout, t);
                int mx = 0;
                for (int k = 0; k < 4; k++)
                    if (I->s[k].it->status > mx) mx = I->s[k].it->status;
                for (int k = 0; k < 4; k++)
                    if (I->s[k].it->status == mx) {
                        I->s[k] = I->s[3];
                        break;
                    }
                I->n--;
                for (int k = 0; k < 3; k++) I->s[k].it->status = 0;
                return;
            }
            default: return;
        }
    }
}

/* move through time, adding the first plane hit (moving planes; penalty distances keep a plane added
 * once from being found again at once), until deltaTime or no plane is hit; stops early past minDeltaTime */
static void sx_simplex(const SxIn *in, SxOut *out) {
    SxInfo I;
    memset(&I, 0, sizeof(I));
    I.in = in;
    I.out = out;
    float remaining = in->dt;
    copy3(out->pos, in->pos);
    copy3(out->vel, in->vel);
    for (int i = 0; i < in->nc; i++) {
        out->it[i].penalty = 0;
        out->it[i].status = 0;
    }
    hkp_stats.solves++;
    if (remaining < 0.0f) return;
    for (;;) {
        float minT = remaining;
        int hit = -1;
        for (int i = 0; i < in->nc; i++) {
            int sup = 0;
            for (int k = 0; k < I.n && k < 3; k++)
                if (I.s[k].idx == i) sup = 1;
            if (sup || out->it[i].status) continue;
            const SxPlane *c = &in->c[i];
            float r[3];
            sub3(r, out->vel, c->v);
            float a = -dot3(r, c->n);
            if (!(a > 0.0f)) continue;
            float q[3];
            madd3(q, out->pos, -I.time, c->v);
            float dist = dot3(q, c->n) + c->d;
            if (!(dist > EPS)) dist = 0.0f;
            dist += out->it[i].penalty;
            if (dist < a * minT) {
                minT = dist / a;
                hit = i;
            }
        }
        if (minT > 1e-4f) {
            I.time += minT;
            remaining -= minT;
            madd3(out->pos, out->pos, minT, out->vel);
            for (int k = 0; k < I.n; k++) {
                I.s[k].it->time += minT;
                I.s[k].it->touched = 1;
            }
            out->dt = I.time;
            if (I.time > in->mindt) return;
        }
        if (hit < 0) {
            out->dt = in->dt;
            return;
        }
        SxSup *s = &I.s[I.n++];
        s->idx = hit;
        s->p = &in->c[hit];
        s->it = &out->it[hit];
        s->it->penalty = (s->it->penalty + EPS) * 2.0f;
        sx_solve(&I);
        if (remaining < 0.0f) return;
    }
}

/* ======================================================================== collision: capsule vs triangles */
/* the triangles' convex radius: the .cdb sections' hkMeshShape 0.05, 0 when the section type has bits
 * 0x80000002; the placed objects' boxes 0 */
static float tri_radius(uint32_t ftype, uint32_t body) {
    if (body >= 0x40000000u) return 0.0f;
    return (ftype & 0x80000002u) == 0x80000002u ? 0.0f : 0.05f;
}

typedef struct {
    HkpPoint p[160];
    int n;
} Coll;
static void coll_add(Coll *c, const HkpPoint *p) {
    if (c->n < (int)(sizeof(c->p) / sizeof(c->p[0]))) c->p[c->n++] = *p;
}

typedef struct {
    const HkpProxy *px;
    const CollWorld *w;
    float from[3], path[3];
    float start_tol, max_extra;
    Coll *cast, *start;
    /* (GERA) made once by phantom_cast, the same for every leaf cast (they take them const): the phantom's
     * shape and motion state (phantom_cd at from), the cast input (cast_in), the triangles' fixed body (identity) */
    GskShape sh;
    GskBody pb, fixed;
    HkCastIn in;
} CastCtx;

/* the phantom as the casts' collidable A: its shape (the player's capsule (0, 0, za) .. (0, 0, zb) of the radius; an
 * NPC's sphere) and its motion state: identity, the translation the cast's start (the phantom's position, +0xb0) */
static void phantom_cd(const HkpProxy *px, const float at[3], GskShape *sh, GskBody *b) {
    memset(sh, 0, sizeof(*sh));
    memset(b, 0, sizeof(*b));
    /* hkBoxShape: w = the smallest half extent; the rows */
    if (px->box) {
        sh->type = GSK_BOX;
        sh->radius = 0.0f;
        copy3(sh->v[0], px->half);
        float m = px->half[1] <= px->half[0] ? px->half[1] : px->half[0];
        if (px->half[2] < m) m = px->half[2];
        sh->v[0][3] = m;
        for (int k = 0; k < 3; k++) copy3(b->xf.c[k], px->ax[k]);
        copy3(b->xf.t, at);
        return;
    }
    sh->radius = px->radius;
    if (px->npc)
        sh->type = GSK_SPHERE;
    else {
        sh->type = GSK_CAPSULE;
        sh->v[0][2] = px->za;
        sh->v[1][2] = px->zb;
        sh->v[0][3] = sh->v[1][3] = px->radius;
    }
    b->xf.c[0][0] = b->xf.c[1][1] = b->xf.c[2][2] = 1.0f;
    copy3(b->xf.t, at);
}
static void pt_from(HkpPoint *pt, const float q[8]) {
    copy3(pt->pos, q);
    pt->dist = q[3];
    copy3(pt->n, q + 4);
}
/* the cast's input: the start point tolerance, the path to - from and its length, the world's
 * config (early out 0.01, 20 iterations) */
static void cast_in(const CastCtx *c, HkCastIn *in) {
    memset(in, 0, sizeof(*in));
    in->start_tol = c->start_tol;
    copy3(in->path, c->path);
    in->max_extra = c->max_extra;
    in->plen = sqrtf((c->path[0] * c->path[0] + c->path[1] * c->path[1]) + c->path[2] * c->path[2]);
    in->early_out_dist = 0.01f;
    in->max_iter = 20;
}
/* one leaf cast's points into the collectors: the start point into the start collector, the hit (w the fraction) into
 * EA's all-hits cast collector (early out FLT_MAX) */
static void cast_put(CastCtx *c, uint32_t body, int mtype, int mat, int h, const float *st, int hs, const float *hit) {
    HkpPoint pt;
    memset(&pt, 0, sizeof(pt));
    pt.body = body;
    pt.mtype = mtype;
    pt.mat = mat;
    if (hs && c->start) {
        pt_from(&pt, st);
        coll_add(c->start, &pt);
    }
    if (h && c->cast) {
        pt_from(&pt, hit);
        pt.frac = hit[3];
        coll_add(c->cast, &pt);
        hkp_stats.hits++;
    }
}
/* one .cdb triangle (the MOPP's children): the dispatcher's (7, 5) / (4, 5) linearCast, Havok's iterative linear cast
 * (eagl_gsk.c hk_linear_cast) over the CapsuleTriangle / SphereTriangle
 * getClosestPoints, all emulator-verified. The placed objects' triangles (GERA's boxes, bodies 0x40000000 | i and
 * 0xfffffffe) are not cast: in the original those are the Havok bodies' shapes (cast_body) */
static void cast_tri(void *vctx, uint32_t key) {
    CastCtx *c = vctx;
    uint32_t body = coll_tri_body(c->w, key), ftype = coll_tri_type(c->w, key);
    const float *o = coll_tri(c->w, key);
    NPF_N(HKP_NPF_KEYS, 1);
    if (body >= 0x40000000u) return;
    if (!coll_filter(c->px->layer, ftype)) return;
    NPF_N(HKP_NPF_TRIS, 1);
    GskShape tri;
    memset(&tri, 0, sizeof(tri));
    tri.type = GSK_TRIANGLE;
    tri.radius = tri_radius(ftype, body);
    for (int k = 0; k < 3; k++) copy3(tri.v[k], o + 3 * k);
    float st[8], hit[8];
    int hs;
    int h = hk_cast_shapes(&c->sh, &c->pb, &tri, &c->fixed, &c->in, st, &hs, hit);
    cast_put(c, body, 7, coll_tri_material(c->w, key), h, st, hs, hit); /* (the shape key: the triangle) */
}
/* a Havok body (eagl_hk): a list shape child by child through the flipped list cast (eagl_gsk.c hk_cast_list_child), a
 * capsule as a leaf; the leaf pairs by the dispatcher's entries (hk_cast_shapes: the
 * GSK for capsule-box, SphereBox (6, 4) flipped, CapsCaps, SphereCapsule, SphereSphere), all emulator-verified */
static void cast_body(void *vctx, int id, uint32_t layer, int mtype, int list, int n, const GskShape *sh,
                      const GskBody *bd) {
    CastCtx *c = vctx;
    if (!coll_filter(c->px->layer, layer)) return;
    NPF_N(HKP_NPF_BODIES, 1);
    NPF_N(HKP_NPF_CHILDREN, n);
    for (int k = 0; k < n; k++) {
        float st[8], hit[8];
        int hs;
        int h = list ? hk_cast_list_child(&c->sh, &c->pb, &sh[k], &bd[k], &c->in, st, &hs, hit)
                     : hk_cast_shapes(&c->sh, &c->pb, &sh[k], &bd[k], &c->in, st, &hs, hit);
        cast_put(c, HK_PROXY_BODY | (uint32_t)id, mtype, -1, h, st, hs, hit);
    }
}
/* another character's phantom (the pair filter: the player's layer 2 meets the NPCs' 3; 3 does not meet 3): an NPC's
 * sphere at the player's capsule is (4, 7), the linear cast over the SphereCapsule getClosestPoints; the
 * player's capsule at an NPC's sphere (7, 4), the flipped cast (hk_cast_shapes) */
static void cast_char(CastCtx *c, const HkpProxy *o, uint32_t body, int kept) {
    /* (kept: a broadphase pair from before) */
    if (!coll_filter(c->px->layer, o->layer) && !kept) return;
    GskShape ot;
    GskBody ob;
    phantom_cd(o, o->pos, &ot, &ob);
    float st[8], hit[8];
    int hs;
    int h = hk_cast_shapes(&c->sh, &c->pb, &ot, &ob, &c->in, st, &hs, hit);
    cast_put(c, body, 0, -1, h, st, hs, hit);
}

static int bp_overlap(const HkpProxy *a, const HkpProxy *b) {
    return a->bp_on && b->bp_on && a->bp_mn[0] <= b->bp_mx[0] && b->bp_mn[0] <= a->bp_mx[0] &&
           a->bp_mn[1] <= b->bp_mx[1] && b->bp_mn[1] <= a->bp_mx[1] && a->bp_mn[2] <= b->bp_mx[2] &&
           b->bp_mn[2] <= a->bp_mx[2];
}
/* a's kept pair with b (hkp_set_filter_info), while a's layer is still the one that kept it */
static int keeps(const HkpProxy *a, const HkpProxy *b) {
    if (!a->nkeep || a->layer != a->keep_layer) return 0;
    for (int i = 0; i < a->nkeep; i++)
        if (a->keep[i] == b) return 1;
    return 0;
}
static void unkeep(HkpProxy *a, const HkpProxy *b) {
    int k = 0;
    for (int i = 0; i < a->nkeep; i++)
        if (a->keep[i] != b) a->keep[k++] = a->keep[i];
    a->nkeep = k;
}
void hkp_set_filter_info(HkpProxy *p, const CollWorld *w, uint32_t layer) {
    if (p->nkeep && p->layer != p->keep_layer) p->nkeep = 0; /* (stale: re-filtered since) */
    for (int i = 0; w && i < w->nchars; i++) {
        const HkpProxy *o = w->chars[i];
        if (!o || o == p || keeps(p, o) || !bp_overlap(p, o) || p->nkeep >= 4) continue;
        if (coll_filter(p->layer, o->layer) || keeps(o, p)) p->keep[p->nkeep++] = o; /* the pair exists now */
    }
    p->layer = layer;
    p->keep_layer = layer;
}
void hkp_forget(const CollWorld *w, HkpProxy *p) { /* the phantom left the world: its pairs go */
    p->nkeep = 0;
    for (int i = 0; w && i < w->nchars; i++)
        if (w->chars[i] && w->chars[i]->nkeep) unkeep(w->chars[i], p);
}
/* hkShapePhantom::setPositionAndLinearCast: the phantom moves to from, then the cast to "to" over
 * the triangles its swept AABB touches (grown by the tolerances) and the other characters' phantoms */
#ifdef HKP_REC
/* (host tests only) a text record of the proxy integrations: the state in and out and every cast
 * with its raw hits, floats as exact hex */
#include <stdio.h>
FILE *hkp_rec_fp;
const HkpProxy *hkp_rec_px;
static void rec_v(const float *v, int n) {
    for (int i = 0; i < n; i++) fprintf(hkp_rec_fp, " %a", (double)v[i]);
}
static void rec_pt(const HkpPoint *q) {
    fprintf(hkp_rec_fp, "  pt");
    rec_v(q->pos, 3);
    rec_v(&q->dist, 1);
    rec_v(q->n, 3);
    rec_v(&q->frac, 1);
    fprintf(hkp_rec_fp, " %u\n", (unsigned)q->body);
}
static void rec_state(const char *tag, const HkpProxy *p, float dt) {
    fprintf(hkp_rec_fp, "%s", tag);
    rec_v(p->pos, 3);
    rec_v(p->vel, 3);
    rec_v(p->old_disp, 3);
    rec_v(&dt, 1);
    fprintf(hkp_rec_fp, " %d\n", p->nman);
    for (int i = 0; i < p->nman; i++) rec_pt(&p->man[i]);
}
#endif
/* (GERA) the leaf casts' shared inputs made once per cast (CastCtx sh / pb / fixed / in), and the moving
 * triangles not visited when none of them can be cast (w->ndyn_cast 0: cast_tri would leave every moving triangle,
 * bodies 0x40000000 | i, at its body test; only the profile's key count saw them) */
static void phantom_cast(const HkpProxy *px, const CollWorld *w, const float from[3], const float to[3],
                         float start_tol, float max_extra, Coll *cast, Coll *start) {
    CastCtx c;
    memset(&c, 0, sizeof(c));
    c.px = px;
    c.w = w;
    copy3(c.from, from);
    sub3(c.path, to, from);
    c.start_tol = start_tol;
    c.max_extra = max_extra;
    c.cast = cast;
    c.start = start;
    phantom_cd(px, c.from, &c.sh, &c.pb);
    cast_in(&c, &c.in);
    c.fixed.xf.c[0][0] = c.fixed.xf.c[1][1] = c.fixed.xf.c[2][2] = 1.0f;
    float g = px->radius + start_tol + 0.1f + 0.05f, mn[3], mx[3];
    for (int k = 0; k < 3; k++) {
        float lo = fminf(from[k], to[k]), hi = fmaxf(from[k], to[k]);
        mn[k] = lo - g;
        mx[k] = hi + g;
    }
    mn[2] += px->za;
    mx[2] += px->zb;
    /* the broadphase update before the cast: the phantom's AABB, and the kept pairs whose AABBs no longer
     * overlap removed (a pair is the two phantoms', so either one's move can end it) */
    HkpProxy *bp = (HkpProxy *)px;
    copy3(bp->bp_mn, mn);
    copy3(bp->bp_mx, mx);
    bp->bp_on = 1;
    for (int i = 0; i < w->nchars; i++) {
        HkpProxy *o = w->chars[i];
        if (!o || o == px || !(bp->nkeep || o->nkeep) || bp_overlap(px, o)) continue;
        if (bp->nkeep) unkeep(bp, o);
        if (o->nkeep) unkeep(o, px);
    }
    hkp_stats.casts++;
    NPF_N(HKP_NPF_CASTS, 1);
    {
        NPF_T(t0);
        coll_visit_static_keys(w, mn, mx, cast_tri, &c);
        if (w->ndyn_cast) coll_visit_dyn_keys(w, mn, mx, cast_tri, &c);
        NPF_ADD(HKP_NPF_TRI_US, t0);
    }
    {
        NPF_T(t0);
        hk_visit_bodies(mn, mx, 1, px->layer, cast_body, &c);
        NPF_ADD(HKP_NPF_BODY_US, t0);
    }
    for (int i = 0; i < w->nchars; i++) {
        const HkpProxy *o = w->chars[i];
        if (!o || o == px) continue;
        float g2 = o->radius, lo[3] = { o->pos[0] - g2, o->pos[1] - g2, o->pos[2] + o->za - g2 },
              hi[3] = { o->pos[0] + g2, o->pos[1] + g2, o->pos[2] + o->zb + g2 };
        if (lo[0] > mx[0] || hi[0] < mn[0] || lo[1] > mx[1] || hi[1] < mn[1] || lo[2] > mx[2] || hi[2] < mn[2])
            continue;
        cast_char(&c, o, HKP_PHANTOM_BODY | (uint32_t)i, keeps(px, o) || keeps(o, px));
    }
#ifdef HKP_REC
    if (hkp_rec_fp && px == hkp_rec_px) {
        fprintf(hkp_rec_fp, "cast");
        rec_v(from, 3);
        rec_v(to, 3);
        rec_v(&start_tol, 1);
        rec_v(&max_extra, 1);
        fprintf(hkp_rec_fp, " %d %d %d\n", start != NULL, cast ? cast->n : 0, start ? start->n : 0);
        if (cast)
            for (int i = 0; i < cast->n; i++) rec_pt(&cast->p[i]);
        if (start)
            for (int i = 0; i < start->n; i++) rec_pt(&start->p[i]);
    }
#endif
}

/* the cast hits sorted by distance (the fraction) */
static void sort_hits(Coll *c) {
    for (int i = 1; i < c->n; i++) {
        HkpPoint t = c->p[i];
        int j = i - 1;
        while (j >= 0 && c->p[j].dist > t.dist) {
            c->p[j + 1] = c->p[j];
            j--;
        }
        c->p[j + 1] = t;
    }
}
/* +0x1c = the fraction, +0xc = fraction x |displacement| */
static void fix_fractions(Coll *c, float len) {
    for (int i = 0; i < c->n; i++) {
        c->p[i].frac = c->p[i].dist;
        c->p[i].dist *= len;
    }
}

/* ======================================================================== the proxy */
void hkp_init(HkpProxy *p, const float feet[3], float radius) {
    memset(p, 0, sizeof(*p));
    copy3(p->pos, feet);
    /* EA's cinfo */
    p->dyn_friction = 1.0f;
    p->static_friction = 0.0f;
    p->up[2] = 1.0f; /* -gravity (0, 0, -9.8) normalised */
    /* cinfo defaults */
    p->keep_distance = 0.05f;
    p->char_radius = 1.0f;
    p->user_planes = 4;
    /* the phantom starts with the standing capsule (+0x458) */
    p->radius = radius;
    hkp_set_player_shape(p, 0);
    p->layer = 2;
    p->cos_max_slope = cosf(0.8726646304130554f); /* 50 degrees */
    p->ground_body = 0xffffffffu;
    p->ground_material = p->step_material = -1;
}
void hkp_set_player_shape(HkpProxy *p, int crouch) {
    p->za = p->radius + 0.05f;
    p->zb = p->radius + (crouch ? 0.19f : 1.0f);
}
int hkp_shape_penetrates(const HkpProxy *p, const CollWorld *w) {
    static Coll start; /* the start collector (its inline array of 8 grows) */
    start.n = 0;
    phantom_cast(p, w, p->pos, p->pos, 0.01f, 0.01f, NULL, &start); /* the cast collector's hits are not read */
    for (int i = 0; i < start.n; i++)
        if (start.p[i].dist < -0.01f) return 1;
    return 0;
}
/* an hkSphereShape of radius 0.3, the phantom on layer 3 with property 1
 * the character, added to the world; the cinfo as the player's: position 0 (each step sets it),
 * dynamicFriction 1, staticFriction 0, extra frictions 0, up = -gravity normalised, userPlanes 4; the listener (0x30
 * bytes) with up and cos(50 degrees). The step puts the phantom at the feet + 0.4. */
void hkp_init_npc(HkpProxy *p, const float feet[3]) {
    hkp_init(p, feet, 0.3f);
    p->za = p->zb = 0.0f;       /* the sphere at the phantom's origin */
    p->pos[2] = feet[2] + 0.4f; /* the phantom at the feet + 0.4 */
    p->layer = 3;
    p->npc = 1;
    p->ai = 1;
}
void hkp_set_position(HkpProxy *p, const float feet[3]) {
    copy3(p->pos, feet);
}
void hkp_init_box(HkpProxy *p, const float pos[3], const float half[3], const float R[9], uint32_t layer) {
    hkp_init(p, pos, 0.0f);
    p->box = 1;
    p->za = p->zb = 0.0f;
    p->layer = layer;
    for (int k = 0; k < 3; k++) {
        p->half[k] = half[k] > 0.0f ? half[k] : 0.1f;
        copy3(p->ax[k], R + 3 * k);
    }
    /* (radius: GERA's bound for the casts' boxes, the boxes' AABB candidates only) */
    p->radius = sqrtf(p->half[0] * p->half[0] + p->half[1] * p->half[1] + p->half[2] * p->half[2]);
}
void hkp_body_removed(HkpProxy *p, uint32_t body) {
    for (int i = p->nman - 1; i >= 0; i--)
        if (p->man[i].body == body) p->man[i] = p->man[--p->nman];
}

static float surface_distance(const HkpProxy *p, const CollWorld *w, const HkpPoint *a, const HkpPoint *b) {
    float c[3];
    cross3(c, a->n, b->n);
    float va[3], vb[3], dv[3];
    point_velocity(w, a->body, a->pos, va);
    point_velocity(w, b->body, b->pos, vb);
    sub3(dv, va, vb);
    float dd = a->dist - b->dist;
    return p->char_radius * p->char_radius * dot3(c, c) * 10.0f + dot3(dv, dv) * 0.1f + dd * dd;
}
static int find_surface(const HkpProxy *p, const CollWorld *w, const HkpPoint *s) {
    int best = -1;
    float mn = 0.1f;
    for (int i = 0; i < p->nman; i++) {
        float d = surface_distance(p, w, s, &p->man[i]);
        if (d < mn) {
            mn = d;
            best = i;
        }
    }
    return best;
}

static void update_manifold(HkpProxy *p, const CollWorld *w, const Coll *start, const Coll *cast) {
    Coll sp = *start;
    /* each manifold point: its match among the start points */
    for (int s = p->nman - 1; s >= 0; s--) {
        int best = -1;
        float mn = 1.1f;
        for (int h = 0; h < sp.n; h++) {
            float d = surface_distance(p, w, &sp.p[h], &p->man[s]);
            if (d < mn) {
                mn = d;
                best = h;
            }
        }
        if (best < 0)
            p->man[s] = p->man[--p->nman];
        else {
            p->man[s] = sp.p[best];
            sp.p[best] = sp.p[--sp.n];
        }
    }
    /* new points: within keepDistance, or a moving keyframed body */
    for (int h = 0; h < sp.n; h++) {
        int kf = pt_mtype(&sp.p[h]) == 6 && body_moving_keyframed(w, sp.p[h].body);
        if ((sp.p[h].dist - p->keep_distance < 0.0f || kf) && find_surface(p, w, &sp.p[h]) < 0 &&
            p->nman < HKP_MAX_MANIFOLD)
            p->man[p->nman++] = sp.p[h];
    }
    if (cast->n > 0) { /* the first cast hit */
        int i = find_surface(p, w, &cast->p[0]);
        if (i == -1) {
            if (p->nman < HKP_MAX_MANIFOLD) p->man[p->nman++] = cast->p[0];
        } else
            p->man[i] = cast->p[0];
    }
    for (int i = p->nman - 1; i > 0; i--) /* duplicates */
        for (int j = i - 1; j >= 0; j--)
            if (surface_distance(p, w, &p->man[i], &p->man[j]) < 0.1f) {
                p->man[i] = p->man[--p->nman];
                break;
            }
}

static void extract_constraint(const HkpProxy *p, const CollWorld *w, const HkpPoint *m, SxPlane *c) {
    float l = sqrtf(dot3(m->n, m->n));
    scale3(c->n, l > 0.0f ? 1.0f / l : 0.0f, m->n);
    c->d = m->dist - p->keep_distance;
    c->sf = p->static_friction;
    c->df = p->dyn_friction;
    c->eu = p->extra_up;
    c->ed = p->extra_down;
    c->v[0] = c->v[1] = c->v[2] = 0;
    c->prio = 0;
    if (m->body != 0xffffffffu && !body_is_phantom(m->body)) { /* rigid bodies (collidable type 1) only */
        point_velocity(w, m->body, m->pos, c->v);
        int t = pt_mtype(m);
        if (t == 7) c->prio = 2;
        if (t == 6) c->prio = 1;
    }
    /* penetration: the plane pushes out at 1 m/s per m */
    if (c->d < -EPS) {
        madd3(c->v, c->v, -c->d, m->n);
        c->d = 0.0f;
    }
}

/* a vertical copy of a steep contact (n - (n.up) up normalised, distance / that length, velocity 0) */
static void flatten(SxPlane *v, const SxPlane *c, const float up[3], float cu) {
    float h[3];
    madd3(h, c->n, -cu, up);
    float l = sqrtf(dot3(h, h)), il = l > 0.0f ? 1.0f / l : 0.0f;
    v->v[0] = v->v[1] = v->v[2] = 0;
    scale3(v->n, il, h);
    v->d = il * c->d;
}
/* the friction rule both listeners end with: walkable upward contacts extraDown 1; steep ones extraUp FLT_MAX,
 * extraDown 0 and no friction */
static void steep_frictions(const HkpProxy *p, SxIn *in) {
    for (int i = 0; i < in->nc; i++) {
        float c = dot3(in->c[i].n, p->up);
        if (!(c > 0.01f)) continue;
        if (p->cos_max_slope <= c)
            in->c[i].ed = 1.0f;
        else {
            in->c[i].eu = FLT_MAX;
            in->c[i].ed = 0;
            in->c[i].sf = 0;
            in->c[i].df = 0;
        }
    }
}

/* EA's player listener, processConstraintsCallback (single player; phantoms without property 0x1300 --
 * not characters' -- would be dropped first: GERA's casts only see characters' phantoms): the ground (the rigid
 * body of the steepest-up contact above the max slope), then for the upward contacts (at most 4 planes added): a
 * contact with an AI character's phantom (property 1 owner with) is turned vertical in place -- the player
 * cannot stand on NPCs --, any other contact steeper than the max slope gets a vertical copy; then the frictions */
void (*hkp_body_contact)(HkpProxy *p, int hk);
/* a contact whose manifold point is a rigid body (collidable type 1) with property 1 whose
 * is not 0 -- a composite's bone proxy (+0x128) -- sends the composite message 0x7b (the player) / 0x7c (an
 * NPC) {+8 the proxy's phantom's property-1 owner, +0xc the bone's CRC} at once: its KillOnImpactComponent takes it
 * (eagl_koi.h). GERA: the composites' parts are the Havok bodies
 * (eagl_obj.c); the host finds the part's composite and bone */
static void body_contact(HkpProxy *p, uint32_t b) {
    if (hkp_body_contact && body_is_hk(b)) hkp_body_contact(p, (int)(b & 0x0fffffffu));
}
static void ea_player_constraints(HkpProxy *p, const CollWorld *w, SxIn *in) {
    const float *up = p->up;
    float best = -1.0f;
    uint32_t gb = 0xffffffffu;
    int gm = -1;
    for (int i = 0; i < in->nc; i++) {
        float c = dot3(in->c[i].n, up);
        if (c > p->cos_max_slope && i < p->nman) {
            uint32_t b = body_rigid(p->man[i].body); /* collidable type 1: its rigid body, else 0 */
            if (best < c) {
                best = c;
                gb = b;
                gm = p->man[i].mat;
            } /* (+ its shape key) */
        }
        if (i < p->nman) body_contact(p, p->man[i].body); /* every constraint, then 0x7b */
    }
    p->ground_body = gb;
    /* with a ground body that has property 1 and property 3 (only the .cdb sections' bodies:
     * 1 the world chunk, 3 its triangle table) the ground contact's triangle's material (u16 +6 of the
     * 8-byte record at the shape key; 0 if the property's value were null), else -1 (no body, the placed objects'
     * bodies: property 1 only, the characters' phantoms) */
    p->ground_material = gb != 0xffffffffu && body_has_materials(gb) ? gm : -1;
    int up_count = 0, added = 0, n0 = in->nc;
    for (int i = 0; i < in->nc && added < 4; i++) {
        float c = dot3(in->c[i].n, up);
        if (!(c > 0.01f)) continue;
        up_count++;
        const HkpProxy *o = i < n0 && i < p->nman ? phantom_proxy(w, p->man[i].body) : NULL;
        if (o && o->ai) {
            flatten(&in->c[i], &in->c[i], up, c);
            continue;
        }
        if (c < p->cos_max_slope && in->nc < n0 + p->user_planes) {
            SxPlane *v = &in->c[in->nc];
            *v = in->c[i];
            flatten(v, &in->c[i], up, c);
            added++;
            in->nc++;
        }
    }
    steep_frictions(p, in);
    p->steep_only = up_count == added;
}

/* EA's NPC listener, processConstraintsCallback (phantoms without property 0x1300 dropped first, as the
 * player's; contacts with an object's body whose owner takes post message 0x7c, body_contact): every
 * constraint, the vertical copies included, is counted as upward (n.up > 0.01) or not; an upward contact steeper
 * than the max slope gets a vertical copy (at most 4); the ground is the rigid body of the steepest-up walkable
 * contact; the frictions as the player's. +0x24 all upward contacts steep, +0x26 set (not cleared) when a walkable
 * contact is touched, +0x25 when anything not upward or steep is: both cleared when there are no constraints. */
static void ea_npc_constraints(HkpProxy *p, SxIn *in) {
    const float *up = p->up;
    /* before the phantoms' drop and the vertical copies: every constraint's point, 0x7c (the character's AI alive: the
     * host's test) */
    for (int i = 0; i < in->nc && i < p->nman; i++) body_contact(p, p->man[i].body);
    int nonup = 0, upc = 0, added = 0;
    for (int i = 0; i < in->nc; i++) {
        if (added > 3) break;
        float c = dot3(in->c[i].n, up);
        if (c <= 0.01f) {
            nonup++;
            continue;
        }
        upc++;
        if (c < p->cos_max_slope) {
            SxPlane *v = &in->c[in->nc];
            *v = in->c[i];
            flatten(v, &in->c[i], up, c);
            in->nc++;
            added++;
        }
    }
    float best = -1.0f;
    uint32_t gb = 0xffffffffu;
    for (int i = 0; i < in->nc; i++) {
        float c = dot3(in->c[i].n, up);
        if (p->cos_max_slope < c && i < p->nman) {
            uint32_t b = body_rigid(p->man[i].body);
            if (best < c) {
                best = c;
                gb = b;
            }
        }
    }
    steep_frictions(p, in);
    p->ground_body = gb;
    p->steep_only = upc == added;
    if (in->nc == 0) {
        p->touch_wall = 0;
        p->touch_ground = 0;
        return;
    }
    if (added < upc) p->touch_ground = 1;
    p->touch_wall = nonup > 0 || added > 0;
}
static void ea_process_constraints(HkpProxy *p, const CollWorld *w, SxIn *in) {
    if (p->box) return; /* the CharacterProxy listener's slot is empty */
    if (p->npc)
        ea_npc_constraints(p, in);
    else
        ea_player_constraints(p, w, in);
}

void hkp_check_support(HkpProxy *p, const CollWorld *w, const float dir[3], HkpSurface *s) {
    SxPlane c[HKP_MAX_MANIFOLD + 4];
    SxInter it[HKP_MAX_MANIFOLD + 4];
    memset(it, 0, sizeof(it));
    for (int i = 0; i < p->nman; i++) {
        extract_constraint(p, w, &p->man[i], &c[i]);
        sub3(c[i].v, c[i].v, p->vel);
    }
    SxIn in;
    memset(&in, 0, sizeof(in));
    copy3(in.vel, dir);
    in.maxv[0] = 1000.0f;
    in.maxv[1] = 1000.0f;
    in.maxv[2] = 500.0f;
    copy3(in.up, p->up);
    in.dt = 0.016666668f;
    in.mindt = 0.016666668f;
    in.c = c;
    in.nc = p->nman;
    ea_process_constraints(p, w, &in);
    SxOut out;
    memset(&out, 0, sizeof(out));
    out.it = it;
    sx_simplex(&in, &out);
    float od = dot3(out.vel, dir), t[3];
    s->supported = od * od < dot3(dir, dir) - 0.01f;
    madd3(t, out.vel, -od, dir);
    s->sliding = dot3(t, t) > 0.01f;
    float nn[3] = { 0 }, vv[3] = { 0 };
    int k = 0;
    for (int i = 0; i < in.nc; i++)
        if (it[i].touched && dot3(c[i].n, dir) < -0.08f) {
            add3(nn, nn, c[i].n);
            add3(vv, vv, c[i].v);
            k++;
        }
    if (k > 0) {
        float l = sqrtf(dot3(nn, nn));
        scale3(s->normal, l > 0 ? 1.0f / l : 0.0f, nn);
        scale3(s->velocity, 1.0f / (float)k, vv);
        add3(s->velocity, s->velocity, p->vel);
    } else {
        s->supported = 0;
        memset(s->normal, 0, sizeof(s->normal));
        memset(s->velocity, 0, sizeof(s->velocity));
    }
#ifdef HKP_REC
    if (hkp_rec_fp && p == hkp_rec_px) {
        fprintf(hkp_rec_fp, "sup");
        rec_v(p->pos, 3);
        rec_v(p->vel, 3);
        rec_v(dir, 3);
        fprintf(hkp_rec_fp, " %d %d", s->supported, s->sliding);
        rec_v(s->normal, 3);
        rec_v(s->velocity, 3);
        fprintf(hkp_rec_fp, " %d\n", p->nman);
        for (int i = 0; i < p->nman; i++) rec_pt(&p->man[i]);
    }
#endif
}

typedef long double XR; /* the x87 parts (eagl_gsk.c) */
void (*hkp_bumped_by_player)(const HkpProxy *player, const HkpProxy *ai);
void (*hkp_box_touch)(HkpProxy *box, HkpProxy *other);
/* applySurfaceInteractions after each solve, info = {dt, 1/dt} (1.0f / dt).
 * Per manifold point: a collidable whose owner carries property 0x1300 (the characters' phantoms) goes to the
 * listeners' -- the player's sends an AI character (property 1 owner with) the event
 * "BumpedByPlayer" from the player (its phantom's property 1 owner...); the NPC listener's is
 * empty. Then a rigid body (collidable type 1) touched in the solve (the interaction's +0) or within
 * FLT_EPSILON of keepDistance (x87), not keyframed (6) or fixed (7), is pushed: the relative normal velocity
 * pv = (body's point velocity - the proxy's) . n; x = dist / dt x 0.4 - pv x 0.9 (x87); when x <= 0 (or unordered):
 * the impulse x / (n.(I^-1 (r x n)) x (r x n) + m^-1) along n at the point, the body woken first
 * the listeners' (both empty) leave the character's impulse 0, added x 0 to the
 * proxy's velocity */
static void apply_surface_interactions(HkpProxy *p, const CollWorld *w, float invdt, const SxInter *it, int n) {
    for (int i = 0; i < n; i++) {
        const HkpPoint *m = &p->man[i];
        if (body_is_phantom(m->body)) { /* a phantom: no rigid body (collidable type 2) */
            const HkpProxy *o = phantom_proxy(w, m->body);
            if (o && !p->npc && !p->box && o->ai && hkp_bumped_by_player) hkp_bumped_by_player(p, o);
            /* (o: property 0x1300) */
            if (o && p->box && !o->box && hkp_box_touch) hkp_box_touch(p, (HkpProxy *)o);
            continue;
        }
        if (!body_is_hk(m->body)) continue; /* the .cdb sections and placed boxes: fixed */
        if (!it[i].touched && !((XR)m->dist - (XR)p->keep_distance < (XR)FLT_EPSILON)) continue;
        int id = (int)(m->body & 0x0fffffffu), mt = hk_body_motion_type(id);
        if (mt == 7 || mt == 6) continue;
        float pv[3];
        hk_body_point_velocity(id, m->pos, pv);
        for (int k = 0; k < 3; k++) pv[k] = pv[k] - p->vel[k];
        float proj = (pv[0] * m->n[0] + pv[1] * m->n[1]) + pv[2] * m->n[2];
        XR x = (XR)m->dist * (XR)invdt * (XR)0.4f - (XR)proj * (XR)0.9f;
        float xf = (float)x;
        if (x > 0) continue;
        float M[12], c[4];
        hk_body_inv_inertia_world(id, M);
        hk_body_com(id, c);
        float r[3] = { m->pos[0] - c[0], m->pos[1] - c[1], m->pos[2] - c[2] };
        float j[3] = { r[1] * m->n[2] - r[2] * m->n[1], r[2] * m->n[0] - r[0] * m->n[2],
                       r[0] * m->n[1] - r[1] * m->n[0] };
        float rc[3];
        for (int k = 0; k < 3; k++) rc[k] = (M[k] * j[0] + M[4 + k] * j[1]) + M[8 + k] * j[2];
        float d = (rc[0] * j[0] + rc[1] * j[1]) + rc[2] * j[2];
        float minv = (float)((XR)d + (XR)hk_body_inv_mass(id));
        float imp = xf / minv;
        float J[3] = { imp * m->n[0], imp * m->n[1], imp * m->n[2] };
        hk_body_point_impulse(id, J, m->pos); /* (wakes the body's island) */
        for (int k = 0; k < 3; k++) p->vel[k] = p->vel[k] + 0.0f * 0.0f;
    }
}

/* (the cast and start point collectors) */
void hkp_integrate(HkpProxy *p, const CollWorld *w, float dt) {
#ifdef HKP_REC
    if (hkp_rec_fp && p == hkp_rec_px) rec_state("in", p, dt);
#endif
    static Coll cast, start;
    float P[3], to[3];
    copy3(P, p->pos);
    const float start_tol = p->keep_distance + 0.1f, max_extra = 0.01f;
    add3(to, P, p->old_disp);
    cast.n = 0;
    start.n = 0;
    phantom_cast(p, w, P, to, start_tol, max_extra, &cast, &start);
    if (cast.n > 0) {
        sort_hits(&cast);
        fix_fractions(&cast, sqrtf(dot3(p->old_disp, p->old_disp)));
    }
    float remaining = dt;
    SxOut out;
    memset(&out, 0, sizeof(out));
    copy3(out.vel, p->vel);
    SxPlane c[HKP_MAX_MANIFOLD + 4];
    SxInter it[HKP_MAX_MANIFOLD + 4];
    for (int iter = 0; remaining > EPS && iter < 10; iter++) {
        hkp_stats.iterations++;
        NPF_N(HKP_NPF_ITER, 1);
        update_manifold(p, w, &start, &cast);
        for (int i = 0; i < p->nman; i++) extract_constraint(p, w, &p->man[i], &c[i]);
        SxIn in;
        memset(&in, 0, sizeof(in));
        copy3(in.vel, p->vel);
        in.maxv[0] = in.maxv[1] = in.maxv[2] = 1000.0f;
        copy3(in.up, p->up);
        in.dt = remaining;
        float v2 = dot3(p->vel, p->vel);
        in.mindt = v2 > 0.0f ? 0.5f * p->keep_distance / sqrtf(v2) : FLT_MAX;
        in.c = c;
        in.nc = p->nman;
        ea_process_constraints(p, w, &in);
        memset(it, 0, sizeof(it));
        out.it = it;
        sx_simplex(&in, &out);
        apply_surface_interactions(p, w, 1.0f / dt, it, p->nman);
        add3(to, P, out.pos);
        if (iter == 0) {
            if (fabsf(p->old_disp[0] - out.pos[0]) > 0.001f || fabsf(p->old_disp[1] - out.pos[1]) > 0.001f ||
                fabsf(p->old_disp[2] - out.pos[2]) > 0.001f) {
                cast.n = 0;
                phantom_cast(p, w, P, to, start_tol, max_extra, &cast, NULL);
                if (cast.n > 0) {
                    sort_hits(&cast);
                    fix_fractions(&cast, sqrtf(dot3(out.pos, out.pos)));
                }
            }
            copy3(p->old_disp, out.pos);
        } else {
            cast.n = 0;
            start.n = 0;
            phantom_cast(p, w, P, to, start_tol, max_extra, &cast, &start);
            if (cast.n > 0) {
                sort_hits(&cast);
                fix_fractions(&cast, sqrtf(dot3(out.pos, out.pos)));
            }
        }
        if (cast.n > 0 && !p->conservative) /* hits on surfaces already in the manifold */
            while (cast.n > 0 && find_surface(p, w, &cast.p[0]) != -1) {
                memmove(&cast.p[0], &cast.p[1], (size_t)(cast.n - 1) * sizeof(HkpPoint));
                cast.n--;
            }
        if (cast.n <= 0) {
            add3(P, P, out.pos);
            remaining -= out.dt;
        } else { /* to the hit, keepDistance back */
            float len = sqrtf(dot3(out.pos, out.pos)), inv = len > 0.0f ? 1.0f / len : 0.0f;
            const HkpPoint *h = &cast.p[0];
            float dn = dot3(out.pos, h->n) * inv;
            float f = dn != 0.0f ? h->frac - (-1.0f / dn) * p->keep_distance * inv : h->frac;
            if (f >= 1.0f)
                f = 1.0f;
            else if (f < 0.0f)
                f = 0.0f;
            for (int k = 0; k < 3; k++) P[k] = (1.0f - f) * P[k] + f * to[k];
            remaining -= f * out.dt;
        }
    }
    copy3(p->vel, out.vel);
    copy3(p->pos, P);
#ifdef HKP_REC
    if (hkp_rec_fp && p == hkp_rec_px) rec_state("out", p, dt);
#endif
}

/* EA's player physics step (single player; the player's flags +0x240: bit 2 grounded, bit 30 gravity
 * (set at creation: 0x40000300), bit 11 clear) */
void hkp_player_step(HkpProxy *p, const CollWorld *w, const float cmd[2], float *vz, int *grounded, float dt,
                     float *yaw_add, float *landing_speed) {
    static const float down[3] = { 0, 0, -1 }, g[3] = { 0, 0, -9.8f };
    *yaw_add = 0;
    *landing_speed = 0;
    float v[3] = { cmd[0], cmd[1], *vz };
    HkpSurface s;
    hkp_check_support(p, w, down, &s);
    int project = 1; /* off on a ground body without property 3 */
    if (s.supported && p->ground_body != 0xffffffffu && !body_has_materials(p->ground_body)) project = 0;
    if (!*grounded)
        madd3(v, v, 2.0f * dt, g); /* gravity x 2 while not grounded */
    else
        v[2] = 0.0f;
    /* + */
    v[0] = v[0] + p->ext_v[0];
    v[1] = p->ext_v[1] + v[1];
    v[2] = p->ext_v[2] + v[2];
    if (project && s.supported) { /* along the ground */
        float l2 = dot3(v, v);
        if (l2 > EPS) {
            float len = sqrtf(l2), vh[3];
            scale3(vh, 1.0f / len, v);
            madd3(vh, vh, -dot3(vh, s.normal), s.normal);
            scale3(v, len, vh);
        }
    }
    if (s.supported && p->ground_body != 0xffffffffu) { /* set only here */
        /* on a body with property 3 (the level's .cdb sections) 0; else the support velocity's |v|^2 > 0 (x, y and z:
         * mulps, then y + x, + z, as). Unsupported or no ground body: left as it was */
        if (project)
            p->riding = 0;
        else {
            float x2 = s.velocity[0] * s.velocity[0], y2 = s.velocity[1] * s.velocity[1],
                  z2 = s.velocity[2] * s.velocity[2];
            p->riding = (y2 + x2) + z2 > 0.0f;
        }
    }
    if ((!project || s.supported) && s.supported && p->ground_body != 0xffffffffu) {
        /* the ground's horizontal motion */
        v[0] += s.velocity[0];
        v[1] += s.velocity[1];
        const CollMotion *m = body_motion(w, p->ground_body);
        if (m) { /* turning with it: |w . up| x dt (the sign is lost) */
            float wu = dot3(m->w, p->up), q[3];
            scale3(q, wu, p->up);
            float q2 = dot3(q, q);
            if (fabsf(q2) > EPS) *yaw_add = sqrtf(q2) * dt;
        }
    }
    copy3(p->vel, v);
    p->ext_v[0] = p->ext_v[1] = p->ext_v[2] = 0.0f;
    hkp_integrate(p, w, dt);
    p->step_material = p->ground_material; /* (+0x420 from it) */
    hkp_check_support(p, w, down, &s);
    /* +0x480 (single player, state 0x10000410 not modelled) */
    if (s.supported)
        p->on_object = p->ground_body != 0xffffffffu && !body_has_materials(p->ground_body) && s.velocity[2] <= 0.001f;
    if (!s.supported)
        *grounded = 0;
    else if (!*grounded) {
        *grounded = 1;
        *landing_speed = -*vz;
    }
    *vz = p->vel[2];
}

/* branch for the player's bits 0x10 / 0x10000400 (on a ladder or zip
 * line): the phantom at the translation (the caller sets it), no velocity and no integration; then the
 * step's common end: checkSupport down; supported: +0x480 = 0 (bits 0x10000410), grounded (bit
 * 2) set, a landing at -(+0x150) when it was not; unsupported: bit 2 cleared; +0x150 = the proxy's
 * velocity z, which nothing changes here. (The moving-platform offset +0x1140 is not modelled here, as in
 * hkp_player_step.) */
void hkp_player_step_fixed(HkpProxy *p, const CollWorld *w, float *vz, int *grounded, float *landing_speed) {
    static const float down[3] = { 0, 0, -1 };
    *landing_speed = 0;
    HkpSurface s;
    hkp_check_support(p, w, down, &s);
    if (s.supported) {
        p->on_object = 0;
        if (!*grounded) {
            *grounded = 1;
            *landing_speed = -*vz;
        }
    } else
        *grounded = 0;
    *vz = p->vel[2];
}

/* EA's NPC physics step (the character update runs it after the animation and the action; skipped
 * while +0xce8 -- set with the proxy's removal -- is on). dt = v-blanks / 60. The
 * velocity is the motion provider's per-v-blank displacement (+0x1c0, divides by the v-blanks) x 59.94;
 * with z is not the animation's but the last step's proxy velocity (+0x1c8 =
 * velocity x 0.0166834). checkSupport(down) first; unsupported (and +0x281, not hurtling +0x22b): v += 2 dt g;
 * then + the extra velocity +0xee0 (ext_v); supported: v projected on the support plane (|v| (n x (v^ x n)));
 * the phantom at the feet + 0.4, setLinearVelocity, integrate. A ground body without property 3: checkSupport
 * again and, supported, +0xf00 = (support velocity z <= 0.001). The feet = the proxy's position - 0.4 (0.1 +
 * 0.3); +0x1c0 = the proxy's velocity x 0.0166834. Unlike the player's step: no ground-velocity carry, no
 * grounded bit, no landing sound.
 * watch = +0xf1c (set by the death states: at DeathAnimation's start and from the melee death's
 * anim event 0xcb28; never cleared while the character lives): checkSupport always runs again, +0xf00 is left alone,
 * and the ragdoll switch fires (returns 1 / 2 / 3 by the reason, before the new position, velocity and rotation are
 * kept: the caller calls) when the proxy has no support, when its xy position misses the prediction
 * (start + v x dt, z left out) by 0.025 x v-blanks or more, or when the support normal's z is below 0.9994
 * . (The hurtling end -- EndHurtlingHitWall / Ground from +0x25 / +0x26 -- belongs to the explosion work.) */
int hkp_npc_step(HkpProxy *p, const CollWorld *w, float feet[3], const float disp[3], int anim_z, float *vz,
                 float vblanks, int watch) {
    static const float down[3] = { 0, 0, -1 }, g[3] = { 0, 0, -9.8f };
    if (!(vblanks > 0.0f)) return 0;
    float dt = vblanks * 0.016666668f;
    float inv = 1.0f / vblanks;
    float v[3] = { disp[0] * inv * 59.94f, disp[1] * inv * 59.94f,
                   anim_z ? disp[2] * inv * 59.94f : *vz };
    HkpSurface s;
    NPF_N(HKP_NPF_STEPS, 1);
    {
        NPF_T(t0);
        hkp_check_support(p, w, down, &s);
        NPF_ADD(HKP_NPF_SUP_US, t0);
        NPF_N(HKP_NPF_SUP, 1);
    }
    if (!anim_z && !s.supported) madd3(v, v, 2.0f * dt, g); /* 2 x dt x the world's gravity */
    /* + */
    v[0] = v[0] + p->ext_v[0];
    v[1] = p->ext_v[1] + v[1];
    v[2] = p->ext_v[2] + v[2];
    if (s.supported) {
        float l2 = dot3(v, v);
        if (l2 > EPS) {
            float len = sqrtf(l2), vh[3], c[3], q[3];
            scale3(vh, 1.0f / len, v);
            cross3(c, vh, s.normal);
            cross3(q, s.normal, c);
            scale3(v, len, q);
        }
    }
    {
        float at[3] = { feet[0], feet[1], feet[2] + 0.4f }; /* the translation + 0.4 */
        hkp_set_position(p, at);
    }
    copy3(p->vel, v);
    {
        NPF_T(t0);
        hkp_integrate(p, w, dt);
        NPF_ADD(HKP_NPF_INT_US, t0);
    } /* {dt, 1/dt} */
    if (watch) { /* +0xf1c */
        {
            NPF_T(t0);
            hkp_check_support(p, w, down, &s);
            NPF_ADD(HKP_NPF_SUP_US, t0);
            NPF_N(HKP_NPF_SUP, 1);
        }
        if (!s.supported) return 1; /* no support */
        float px = v[0] * dt + feet[0] - p->pos[0], py = v[1] * dt + feet[1] - p->pos[1];
        if (vblanks * 0.025f <= sqrtf(px * px + py * py)) return 2; /* blocked (a wall) */
        if (s.normal[2] < 0.9994f) return 3;                        /* n . (0, 0, 1): a tilted floor */
    } else if (p->ground_body != 0xffffffffu && !body_has_materials(p->ground_body)) {
        {
            NPF_T(t0);
            hkp_check_support(p, w, down, &s);
            NPF_ADD(HKP_NPF_SUP_US, t0);
            NPF_N(HKP_NPF_SUP, 1);
        }
        if (p->ground_body != 0xffffffffu && !body_has_materials(p->ground_body) && s.supported)
            p->on_object = s.velocity[2] <= 0.001f;
    }
    p->ext_v[0] = p->ext_v[1] = p->ext_v[2] = 0.0f; /* (not on the ragdoll switch's returns) */
    if (isfinite(p->pos[0]) && isfinite(p->pos[1]) && isfinite(p->pos[2])) {
        feet[0] = p->pos[0];
        feet[1] = p->pos[1];
        feet[2] = (p->pos[2] - 0.1f) - 0.3f;
    }
    *vz = p->vel[2] * 0.01668335f * 59.94f; /* +0x1c8 = v x 0.0166834; read back x 59.94 */
    return 0;
}

/* (GERA departure) the soldiers' fixed 2-v-blank physics steps: eagl_proxy.h */
int hkp_npc_step_fixed(HkpProxy *p, const CollWorld *w, float feet[3], const float disp[3], int anim_z, float *vz,
                       int vblanks, int watch, HkpNpcClock *clk, float last[3], int *nsteps) {
    last[0] = last[1] = last[2] = 0.0f;
    *nsteps = 0;
    if (vblanks <= 0) return 0;
    if (clk->acc < 0 || clk->acc > 1) hkp_npc_clock_reset(clk); /* (never: the clock only keeps 0 or 1) */
    float inv = 1.0f / (float)vblanks; /* the per-v-blank displacement, as the original divides it */
    float u[3] = { disp[0] * inv, disp[1] * inv, disp[2] * inv };
    int total = clk->acc + vblanks, n = total / 2, rem = total - 2 * n;
    if (n == 0) { /* (a 1 v-blank frame with nothing carried) */
        clk->carry[0] += u[0];
        clk->carry[1] += u[1];
        clk->carry[2] += u[2];
        clk->acc = total;
        return 0;
    }
    for (int k = 0; k < n; k++) {
        float d[3];
        if (k == 0 && clk->acc) { /* the carried v-blank, then one of this frame's */
            d[0] = clk->carry[0] + u[0];
            d[1] = clk->carry[1] + u[1];
            d[2] = clk->carry[2] + u[2];
        } else { /* two of this frame's (= disp at a 2 v-blank frame) */
            d[0] = u[0] * 2.0f;
            d[1] = u[1] * 2.0f;
            d[2] = u[2] * 2.0f;
        }
        float before[3] = { feet[0], feet[1], feet[2] };
        int sw = hkp_npc_step(p, w, feet, d, anim_z, vz, 2.0f, watch);
        if (sw) { /* the ragdoll switch: no more steps for this character */
            hkp_npc_clock_reset(clk);
            last[0] = last[1] = last[2] = 0.0f;
            return sw;
        }
        *nsteps = k + 1;
        last[0] = (feet[0] - before[0]) * 0.5f;
        last[1] = (feet[1] - before[1]) * 0.5f;
        last[2] = (feet[2] - before[2]) * 0.5f;
    }
    clk->acc = rem;
    clk->carry[0] = rem ? u[0] : 0.0f;
    clk->carry[1] = rem ? u[1] : 0.0f;
    clk->carry[2] = rem ? u[2] : 0.0f;
    return 0;
}

#ifdef GSK_TRACE
/* emulator tests only: applySurfaceInteractions on a player proxy with velocity vel (out: after) and
 * keepDistance keep, its manifold n points (8 floats each: position, distance, normal, fraction) on hk bodies ids */
void hkp_trace_asi(float vel[3], float keep, const float *man, const int *ids, const uint8_t *touched, int n,
                   float invdt) {
    static HkpProxy p;
    memset(&p, 0, sizeof(p));
    copy3(p.vel, vel);
    p.keep_distance = keep;
    p.nman = n;
    SxInter it[HKP_MAX_MANIFOLD];
    memset(it, 0, sizeof(it));
    for (int i = 0; i < n; i++) {
        memcpy(p.man[i].pos, man + 8 * i, 16);
        memcpy(p.man[i].n, man + 8 * i + 4, 16);
        p.man[i].body = HK_PROXY_BODY | (uint32_t)ids[i];
        p.man[i].mtype = 4;
        it[i].touched = touched[i];
    }
    apply_surface_interactions(&p, NULL, invdt, it, n);
    copy3(vel, p.vel);
}
#endif
