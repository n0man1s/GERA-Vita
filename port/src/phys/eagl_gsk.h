/* Havok 2's GSK closest-points routine and its convex shapes, ported from the original game for GERA (original
 * GERA code). See eagl_gsk.c. */
#pragma once
#include <stdint.h>

/* the convex leaf shapes (hkConvexShape subclasses) as the GSK sees them */
enum { GSK_SPHERE = 4, GSK_TRIANGLE = 5, GSK_BOX = 6, GSK_CAPSULE = 7 };
typedef struct {
    int type;
    float radius; /* +0xc: the convex radius (box 0, triangle 0.05 or 0, sphere / capsule r) */
    /* box: half extents (w = the smallest); capsule: the two vertices (w = r);
     * triangle: the three vertices */
    float v[3][4];
} GskShape;

/* hkTransform: rotation columns c[0..2] and the translation t (all 4 lanes, as Havok keeps them) */
typedef struct {
    float c[3][4], t[4];
} GskXf;

/* the GSK cache (agent +0xc, 0xc bytes): vertex ids (A's then B's), the counts, the shapes' vertex limits */
typedef struct {
    uint16_t id[4];
    int8_t nA, nB, maxA, maxB;
} GskCache;

/* the work object (0x180 bytes on the stack in the agent): words as the Xbox code addresses them */
typedef union {
    float f[96];
    uint32_t u[96];
    int32_t i[96];
} Gsk;

/* aTb = inverse(a) * b */
void gsk_xf_inv_mul(GskXf *o, const GskXf *a, const GskXf *b);
/* (B a triangle): the cache's first simplex */
void gsk_cache_init(GskCache *c, const GskShape *a, const GskShape *b, const GskXf *aTb);
/* closest points of A's and B's cores in A's space. Returns 0 with a result (out: the normal as the agent
 * reads it, w the distance; overlapping cores: the penetration depth, a negative distance), nonzero
 * without one. g->u[3] & 0xff: 0 = overlapping cores run the penetration routine, else they return 3 */
int gsk_closest(Gsk *g, const GskShape *a, const GskShape *b, const GskXf *aTb, GskCache *c, float out[4]);
/* the agent's result from the simplex: n (4), point (4), distance, fraction */
void gsk_result(const Gsk *g, const GskCache *c, const float in[4], float out[10]);
/* the shapes' (getSupportingVertex: w = the id | 0x3f000000) and (convertVertexIdsToVertices) */
void gsk_support(const GskShape *s, const float d[4], float o[4]);
void gsk_convert(const GskShape *s, const uint16_t *ids, int n, float *o);

/* ------------------------------------------------------------------ the GSK agent */
/* a body as the agent reads its collidable's motion state (hkMotionState, the motion's +0x60): the previous centre of
 * mass (w: the swept distance of the step), the centre of mass, then the transform (c0, c1, c2, t) */
typedef struct {
    float pcom[4], com[4];
    GskXf xf;
} GskBody;
/* the contact manager (hkSimpleConstraintContactMgr) the agent talks to: add returns the point's id (0xffff
 * when full), remove, and the step's output points (hkProcessCollisionOutput, copied into the constraint by
 * processContacts) */
/* the collision output (hkProcessCollisionOutput: the step's points of the bodies' pair, all their agents', in order;
 * entries 0x30 bytes): the BoxBox agent works on it directly, the others go through out */
typedef struct {
    float pos[4], n[4];
    uint16_t id;
    uint8_t pad[14];
} GskOutPt;
typedef struct {
    GskOutPt *p;
    int n, cap;
} GskOut;
typedef struct {
    void *ctx;
    uint16_t (*add)(void *ctx, const float pos[4], const float n[4]);
    void (*remove)(void *ctx, uint16_t id);
    void (*out)(void *ctx, const float pos[4], const float n[4], uint16_t id);
    GskOut *o; /* the output (needed by hka_box_box) */
} GskMgr;
/* the agent's state: the cache (+0xc), the manifold count (+0x18), the separating plane (+0x20, w its distance), the
 * manifold (+0x30: A-local point (w the fraction), B-local point (w the id), world normal (w the distance)) */
typedef struct {
    GskCache cache;
    int count;
    float tim[4];
    float m[5][12];
} GskAgent;
/* hkProcessCollisionInput's values: the tolerance (+8) and the agent config (+0xc: the TIM flag, the replace radius,
 * the tangential drift limit) */
typedef struct {
    float tol;
    int tim;
    float replace, drift;
} GskInput;
void gsk_agent_init(GskAgent *ag, const GskShape *a, const GskShape *b, const GskBody *ba, const GskBody *bb);
void gsk_agent_process(GskAgent *ag, const GskShape *a, const GskShape *b, const GskBody *ba, const GskBody *bb,
                       const GskInput *in, const GskMgr *mgr);

/* ------------------------------------------------------------------ the specific convex agents (one point each) */
/* id: the agent's point id (0xffff none); tol: the collision tolerance (input +8); flip (GERA): A and B are the other
 * way round (the flipped agents), the normal negated for the manager */
void hka_sphere_box(uint16_t *id, const GskShape *sa, const GskBody *ba, const GskShape *sb, const GskBody *bb,
                    float tol, int flip, const GskMgr *m);
void hka_sphere_capsule(uint16_t *id, const GskShape *sa, const GskBody *ba, const GskShape *sb, const GskBody *bb,
                        float tol, int flip, const GskMgr *m);
void hka_capsule_capsule(uint16_t id[3], const GskShape *sa, const GskBody *ba, const GskShape *sb, const GskBody *bb,
                         float tol, const GskMgr *m);
/* the BoxBox agent's manifold (agent +0x10, 0x60 bytes, zeroed): +0 the separating axis in A's frame, +0x10
 * in B's, +0x20 eight point records of 6 bytes (feature, vertex bits, id), +0x50 the vertex-face points, +0x54 the
 * count, +0x58 complete, +0x59 the axis in B's frame is valid */
typedef union {
    float f[24];
    uint32_t u[24];
    int32_t i[24];
    uint16_t s[48];
    uint8_t b[96];
} GskBBMan;
void hka_box_box(GskBBMan *man, const GskShape *sa, const GskBody *ba, const GskShape *sb, const GskBody *bb, float tol,
                 const GskMgr *m);                                       /* (m->o required) */
int hka_box_box_fits(const GskShape *sa, const GskShape *sb, float tol); /* else the GSK agent */
void hka_box_box_free(GskBBMan *man, const GskMgr *m);

/* ------------------------------------------------------------------ the CapsuleTriangle agent (
 * "TtCapsuleTri") */
/* the agent's state: three point ids (+0xc) and the triangle's data (+0x14, at creation) */
typedef struct {
    uint16_t id[3];
    float tri[5];
} GskCapTri;
void hka_capsule_tri_init(GskCapTri *g, const GskShape *tri);
/* sa the capsule, sb the triangle; flip (GERA): the flipped agent (the output's normals negated) */
void hka_capsule_tri(GskCapTri *g, const GskShape *sa, const GskBody *ba, const GskShape *sb, const GskBody *bb,
                     float tol, int flip, const GskMgr *m);
void hka_capsule_tri_free(GskCapTri *g, const GskMgr *m);
/* getClosestPoints: the nearest point (out: point, w the distance; normal) when under tol; 1 then */
int hka_capsule_tri_closest(const GskShape *sa, const GskBody *ba, const GskShape *sb, const GskBody *bb, float tol,
                            float out[8]);

/* the SphereTriangle getClosestPoints (A's sphere at its translation) */
int hka_sphere_tri_closest(const GskShape *sa, const GskBody *ba, const GskShape *sb, const GskBody *bb, float tol,
                           float out[8]);
/* ------------------------------------------------------------------ the iterative linear cast */
/* a pair's getClosestPoints with A in the motion state ba and the tolerance tol: 1 with out = the point (w the
 * distance) and the normal (towards A) */
typedef int (*HkCpFn)(void *ctx, const GskBody *ba, float tol, float out[8]);
/* hkLinearCastCollisionInput as the original reads it: +8 the start point tolerance, +0x10 the path, +0x20
 * maxExtraPenetration, +0x24 |path|, the config (+0xc): +0x18 the early-out distance (0.01), +0x1c the
 * iteration limit (20) */
typedef struct {
    float start_tol, path[4], max_extra, plen, early_out_dist;
    int max_iter;
} HkCastIn;
/* returns 1 with hit = the point (w the fraction of the path) and the normal; early_out: the cast collector's (+4).
 * start: the first closest point when nearer than the start tolerance (has_start) */
int hk_linear_cast(HkCpFn cp, void *ctx, const GskBody *ba, const HkCastIn *in, float early_out, float start[8],
                   int *has_start, float hit[8]);
/* the SphereCapsule getClosestPoints (A the sphere at its translation, B the capsule) */
int hka_sphere_capsule_closest(const GskShape *sa, const GskBody *ba, const GskShape *sb, const GskBody *bb, float tol,
                               float out[8]);
/* the flipped linear cast: cp is the unflipped pair's (B's shape first), bb B's motion state (cast along
 * -path); the points come back for A (moved by w x path, normals negated) */
int hk_linear_cast_flipped(HkCpFn cp, void *ctx, const GskBody *bb, const HkCastIn *in, float early_out, float start[8],
                           int *has_start, float hit[8]);
/* the other getClosestPoints the proxies need (A first, as the dispatcher's entry): SphereBox, SphereSphere
 * CapsCaps, the GSK (capsule-box) */
int hka_sphere_box_closest(const GskShape *sa, const GskBody *ba, const GskShape *sb, const GskBody *bb, float tol,
                           float out[8]);
int hka_sphere_sphere_closest(const GskShape *sa, const GskBody *ba, const GskShape *sb, const GskBody *bb, float tol,
                              float out[8]);
int hka_capsule_capsule_closest(const GskShape *sa, const GskBody *ba, const GskShape *sb, const GskBody *bb, float tol,
                                float out[8]);
int gsk_closest_static(const GskShape *a, const GskBody *ba, const GskShape *b, const GskBody *bb, float tol,
                       float out[8]);
/* a getClosestPoints as the dispatcher's table holds it (A first, B in bb) */
typedef int (*HkCpFn2)(const GskShape *sa, const GskBody *ba, const GskShape *sb, const GskBody *bb, float tol,
                       float out[8]);
/* the dispatcher's linearCast for a convex leaf pair (A moving along in->path, B static), the flipped entries included;
 * the cast collector EA's all-hits one (early out FLT_MAX). Returns 1 with hit (w the fraction); start: the start point
 */
int hk_cast_shapes(const GskShape *a, const GskBody *ba, const GskShape *b, const GskBody *bb, const HkCastIn *in,
                   float start[8], int *has_start, float hit[8]);
/* A cast at one child (its shape, the body x child motion state) of a list-shape body B */
void gsk_xf_mul(GskXf *o, const GskXf *a, const GskXf *c);
int hk_cast_list_child(const GskShape *a, const GskBody *ba, const GskShape *child, const GskBody *bc,
                       const HkCastIn *in, float start[8], int *has_start, float hit[8]);
