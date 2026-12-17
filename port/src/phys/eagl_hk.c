/* Havok 2 rigid bodies for dump objects: see eagl_hk.h. Original GERA code; approximations are marked "GERA:". Vectors
 * are Havok's hkVector4 (x, y, z, w);
 * rotations are hkRotation columns (world = R * local), which are the rows of EA's row-vector matrices. */
#include "phys/eagl_hk.h"
#include "core/eagl_reset.h"
#include "core/bytes.h"
#include "core/vecmath.h"
volatile const char *eagl_wd_hk;
volatile int eagl_wd_hk_a, eagl_wd_hk_b, eagl_wd_hk_nq;
volatile unsigned eagl_wd_hk_steps;
#ifdef GERA_WD
#define WDH(s, a, b) (eagl_wd_hk = (s), eagl_wd_hk_a = (a), eagl_wd_hk_b = (b))
#else
#define WDH(s, a, b) ((void)0)
#endif
void (*hk_prof_mark)(const char *label);
unsigned hk_pfc[HK_PF_N];
#ifdef GERA_PROF
#define PFC(k, n) (hk_pfc[k] += (unsigned)(n))
#define PMH(s)    (hk_prof_mark ? hk_prof_mark(s) : (void)0) /* (stage boundaries only: the marks cost a timer read) */
/* (profile builds) the world step's split, eagl_hk.h HK_SPF: counts and times (us) inside the stages */
uint64_t hk_spf[HK_SPF_N];
uint64_t eagl_gpf_now(void);
#define SPF_T(v)       uint64_t v = eagl_gpf_now()
#define SPF_ADD(i, t0) (hk_spf[i] += eagl_gpf_now() - (t0), hk_spf[HK_SPF_REG]++)
#define SPF_N(i, k)    (hk_spf[i] += (uint64_t)(k))
#else
#define SPF_T(v)       ((void)0)
#define SPF_ADD(i, t0) ((void)0)
#define SPF_N(i, k)    ((void)0)
#define PMH(s)         ((void)0)
#define PFC(k, n)      ((void)0)
#endif
#include "phys/eagl_gsk.h"
#include "phys/eagl_proxy.h"
#include "phys/player.h"
#include <math.h>
#include <string.h>
#include <float.h>
#include <stdlib.h>

/* hkWorldCinfo: gravity (0, 0, -9.8), solverTau 0.6, solverDamp 1,
 * solverIterations 4, collisionTolerance 0.1, enableDeactivation 1, highFrequencyDeactivationPeriod 0.2,
 * lowFrequencyDeactivationPeriod 10, enableBackstepping 0 (so the island narrowphase is) */
#define G_Z    (-9.8f)
#define TAU    0.6f
#define DAMP   1.0f
#define ITER   4
#define TOL    0.1f
#define HI_PER 0.2f
#define LO_PER 10.0f
#define VB_DT  0.016683351f
#define VB_MAX 6.0f
#define K_EPS  1.1920929e-7f

#define MAXB   128  /* GERA: room for the dump objects and a few ragdolls (10 bodies each) */
#define MAXK   1024 /* GERA: the placed objects' collision parts (keyframed bodies), ids MAXB .. MAXB + MAXK - 1 */
#define NB     (MAXB + MAXK)
#define MAXKID 4096 /* their shapes (the list shape's transform-shape children) */
#define MAXGA  4096 /* GSK agents */
#define MAXCT  4096 /* CapsuleTriangle agents */
#define MAXC   512
#define MAXR   64 /* ragdoll constraints (9 per ragdoll) */
#define MAXP   48 /* points per constraint (the manager's limit is 250: the original checks +0xa4 < 0xfb) */
#define MAXAG  128
#define NOID   0xffffu

typedef struct {
    int used, active;
    /* 0 a dump object's list shape, 1 a ragdoll capsule, 2 a placed
     * object's collision part (keyframed, its shapes in g_kid), 3 such
     * a part made dynamic (a composite's ragdoll) */
    int kind;
    int kid0, nkid, moving, sbstamp; /* kind 2: its children; moving: a non-zero keyframe velocity */
    int keyed;                       /* motion type 6 KEYFRAMED: the ragdoll's fall */
    uint32_t layer;                  /* the collision filter info (rigid body +0x28) */
    float ca[3], cb[3], cr;          /* the capsule: vertices in body space, radius */
    /* the shape: spheres in transform shapes, then the box */
    int nsph;
    float sph[4][3];
    float srad;
    float half[3];
    float centre[3]; /* the wrapper's +0x10: the object-space box centre */
    /* hkBoxMotion */
    float q[4];         /* +0x30 */
    float v[4], w[4];   /* +0x40, +0x50 (world) */
    float pcom[4];      /* +0x60 the previous centre of mass (w: the swept angle) */
    float com[4];       /* +0x70 */
    float R[12];        /* +0x80 three columns */
    float org[4];       /* +0xb0 the transform's translation */
    float pv[4], pw[4]; /* +0xc0, +0xd0 */
    float inv[4];       /* +0xe0 inverse inertia (local diagonal), w inverse mass */
    float force[4];     /* +0xf0 */
    float torque[4];    /* +0x100 (w: +0x10c, set by applyTorque) */
    /* kind 2: the stored hkBoxMotion's inverse inertia and mass (the
     * body is made a box motion mass properties and
     * keeps it while keyframed: the original restores it) */
    float sinv[4];
    float comL[4];                   /* +0x20 */
    float lin_damp, ang_damp, ang_r; /* +0x14, +0x18, +0xc */
    float fric, rest;                /* the entity's +0x4c / +0x50 */
    /* hkSpatialRigidBodyDeactivator: radiusSqrd, the high / low frequency reference transforms */
    float drad2, dh_p[4], dh_q[4], dl_p[4], dl_q[4];
    /* the island's deactivation state (island +0x34, +0x38, +0x2c), kept on the island's first body (GERA) */
    float t_hi, t_lo;
    int dcount;
    int sb, isl;
    float bmin[3], bmax[3]; /* the world AABB (GERA's query box) */
} Body;
/* (GERA) the bodies' query fields packed: hk_visit_bodies tests every slot's used flag
 * and AABB at each character proxy cast; in g_b they sit ~480 bytes apart in ~500-byte records, so a cast read two
 * cache lines per slot for all NB slots (~0.1 ms on the Vita with nothing to find). g_bpk holds a bit copy of each
 * slot's used, layer, bmin and bmax, made by bpk_sync() wherever those fields are written (hk_world_init, the creators,
 * hk_body_remove, hk_part_make_dynamic, hk_body_set_layer, body_aabb, keyed_aabb); g_bpk_hi is above every used slot.
 * hk_visit_bodies checks the copy against g_b now and then (every 64th call in profile builds, every 256th otherwise);
 * a mismatch turns the copy off for good (the old scan from then on) and is counted. */
typedef struct {
    uint32_t used, layer;
    float bmin[3], bmax[3];
} BPk; /* 32 bytes: one cache line */
static BPk g_bpk[NB];
static int g_bpk_hi;  /* every used slot is below it (not lowered on removal) */
static int g_bpk_off; /* (a self-check mismatch: the old scan for good) */
#define BGRP 16
#define NGRP ((NB + BGRP - 1) / BGRP)
/* flags: 1 a used member, 2 special,
 * 4 a used member moving (a part) */
typedef struct {
    uint32_t flags;
    float gmin[3], gmax[3];
    uint32_t pad;
} BGrp;
static BGrp g_grp[NGRP];
#define MAXKIDS 32
/* 0 sphere, 1 capsule, 2 box */
typedef struct {
    int n;
    GskShape sh[MAXKIDS];
    GskBody bd[MAXKIDS];
    float a[MAXKIDS][3], e[MAXKIDS][3];
    int kind[MAXKIDS];
} Kids;
static void kid_world(const Body *b, const GskBody *base, int j, GskShape *sh, GskBody *bd, float a[3], float e[3],
                      int *kind);
static void keyed_aabb(Body *b);
static void kids_of(const Body *b, Kids *k);
static void bpk_sync(int i);
static void bpk_sync_b(const Body *b);

/* ga: its GSK state; bb: its BoxBox manifold; ct: its CapsuleTriangle state; id2: CapsCaps' */
typedef struct {
    uint8_t child;
    uint32_t feat;
    uint16_t id, id2[2];
    uint8_t seen;
    int16_t ga, bb, ct;
} Agent;

typedef struct {
    int used, inworld;
    uint32_t order;
    int a, b, sbody; /* bodies; b < 0: the fixed body sbody */
    int np;
    float pos[MAXP][4], nrm[MAXP][4]; /* the points (+0x34): position (w distance), normal */
    /* properties (+0x90, 0x1c bytes; +0x18 the pair flag) */
    float pr[MAXP][7];
    uint16_t pair[MAXP];
    uint8_t map[MAXP * 2]; /* contact point id -> index (+0x20), 0xff free */
    float atom[16];        /* +0x50: flags, friction results, radius, the tangents */
    int nag;
    Agent ag[MAXAG];
} Cons;
/* the constraint's flag word (atom[0], read as bits): or v into it without a type-punned store */
static inline void atom_flags_or(float *atom, uint32_t v) {
    uint32_t f;
    memcpy(&f, atom, 4);
    f |= v;
    memcpy(atom, &f, 4);
}

/* the solver's per-body record (0x80 bytes): +0x10 v, +0x20 w (local), +0x30 inverse inertia + mass, +0x40
 * centre of mass, +0x50 R^T, the sums of the iterations' velocities (+0x40 / +0x50 in the solver's own use) */
typedef struct {
    float v[4], w[4], inv[4], com[4], Mt[3][4], sv[4], sw[4];
    int fixed;
} SB;
/* a Jacobian (0x30 bytes): linear (w: rhs), angular A (w: 1 / K or M), angular B (w: K or an inverse-matrix entry) */
typedef struct {
    float lin[4], aa[4], ab[4];
} Jac;

static const CollWorld *g_cw;
static Body g_b[NB];
/* a keyframed body's child: an hkTransformShape over an hkBoxShape / hkCapsuleShape / hkSphereShape (the
 * .mcd's three lists), its transform in the body's space, and the world bounds of the last step */
typedef struct {
    GskShape sh;
    GskXf xf;
    float bmin[3], bmax[3];
} Kid;
static Kid g_kid[MAXKID];
static int g_nkid;
typedef struct {
    int used;
    GskAgent ag;
} GA;
static GA g_ga[MAXGA];
typedef struct {
    int used;
    GskCapTri g;
} CT;
static CT g_ct[MAXCT];
/* the BoxBox agents' manifolds */
#define MAXBB 1024
static struct {
    GskBBMan m;
    uint8_t used;
} g_bb[MAXBB];

static Cons g_c[MAXC];
static int16_t g_chead[MAXB], g_cnext[MAXC]; /* each dynamic body's constraints (cons_find; idx + 1, 0 ends) */
/* hkRagdollConstraint (0xe0 bytes, from the cinfo): A's and B's pivot (+0x20 / +0x50), plane
 * axis (+0x30 / +0x60) and twist axis (+0x40 / +0x70) in their bodies' spaces, the limits +0x80 .. +0x94, the solver
 * results (+0x98, 9 x {impulse, right-hand side x dt / iterations}) */
typedef struct {
    int used, inworld;
    uint32_t order;
    int a, b;
    float piv[2][4], plane[2][4], twist[2][4];
    float cone_min, plane_min, plane_max, twist_min, twist_max, fric;
    float res[9][2];
} RCons;
static RCons g_r[MAXR];
static uint32_t g_order, g_steps;
static float g_dt, g_idt, g_dti, g_idti; /* dt, 1 / dt, dt / iterations (input +0x30), iterations / dt */

/* world = R * local (columns c0 c1 c2) */
static void rotate(const float *R, const float *l, float *o) {
    float x = R[0] * l[0] + R[4] * l[1] + R[8] * l[2], y = R[1] * l[0] + R[5] * l[1] + R[9] * l[2],
          z = R[2] * l[0] + R[6] * l[1] + R[10] * l[2];
    o[0] = x;
    o[1] = y;
    o[2] = z;
}
static void rotate_transposed(const float *R, const float *v, float *o) { /* R^T v */
    float x = dot3(R, v), y = dot3(R + 4, v), z = dot3(R + 8, v);
    o[0] = x;
    o[1] = y;
    o[2] = z;
}
/* hkRotation from the quaternion (x, y, z, w) */
static void quat_to_R(const float *q, float *R) {
    float x2 = q[0] + q[0], y2 = q[1] + q[1], z2 = q[2] + q[2];
    float xx = x2 * q[0], yy = y2 * q[1], zz = z2 * q[2], xy = x2 * q[1], xz = x2 * q[2], yz = y2 * q[2];
    float wx = x2 * q[3], wy = y2 * q[3], wz = z2 * q[3];
    R[0] = 1.0f - (yy + zz);
    R[1] = xy + wz;
    R[2] = xz - wy;
    R[3] = 0;
    R[4] = xy - wz;
    R[5] = 1.0f - (xx + zz);
    R[6] = yz + wx;
    R[7] = 0;
    R[8] = xz + wy;
    R[9] = yz - wx;
    R[10] = 1.0f - (xx + yy);
    R[11] = 0;
}
static void R_to_quat(const float *R, float *q) { /* the inverse (EA's + the w sign: the same rotation) */
    float t = R[0] + R[5] + R[10];
    if (t > 0) {
        float s = sqrtf(t + 1.0f) * 2;
        q[3] = 0.25f * s;
        q[0] = (R[6] - R[9]) / s;
        q[1] = (R[8] - R[2]) / s;
        q[2] = (R[1] - R[4]) / s;
    } else if (R[0] > R[5] && R[0] > R[10]) {
        float s = sqrtf(1 + R[0] - R[5] - R[10]) * 2;
        q[3] = (R[6] - R[9]) / s;
        q[0] = 0.25f * s;
        q[1] = (R[4] + R[1]) / s;
        q[2] = (R[8] + R[2]) / s;
    } else if (R[5] > R[10]) {
        float s = sqrtf(1 + R[5] - R[0] - R[10]) * 2;
        q[3] = (R[8] - R[2]) / s;
        q[0] = (R[4] + R[1]) / s;
        q[1] = 0.25f * s;
        q[2] = (R[9] + R[6]) / s;
    } else {
        float s = sqrtf(1 + R[10] - R[0] - R[5]) * 2;
        q[3] = (R[1] - R[4]) / s;
        q[0] = (R[8] + R[2]) / s;
        q[1] = (R[9] + R[6]) / s;
        q[2] = 0.25f * s;
    }
}
/* normalise (rsqrtss and one Newton step in the engine) */
static void quat_norm(float *q) {
    float l = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3], s = 1.0f / sqrtf(l);
    for (int i = 0; i < 4; i++) q[i] *= s;
}

static uint32_t g_gen;
uint32_t hk_world_gen(void) {
    return g_gen;
}
void hk_world_init(const CollWorld *cw) {
    g_cw = cw;
    g_gen++;
    memset(g_b, 0, sizeof(g_b));
    memset(g_c, 0, sizeof(g_c));
    memset(g_r, 0, sizeof(g_r));
    /* (all unused) */
    g_bpk_hi = 0;
    for (int i = 0; i < NB; i++) bpk_sync(i);
    memset(g_chead, 0, sizeof(g_chead));
    memset(g_cnext, 0, sizeof(g_cnext));
    memset(g_ga, 0, sizeof(g_ga));
    g_nkid = 0;
    g_order = g_steps = 0;
}

/* ------------------------------------------------------------------ bodies */
/* hkInertiaTensorComputer::setShapeVolumeMassProperties: each leaf at density 1 (sphere
 * volume r^3 * 4.18879, inertia 0.4 r^2 per unit mass; box: volume 8 hx hy hz, (hy^2 + hz^2) / 3),
 * moved by its transform and combined; then mass and inertia scaled by mass / volume */
typedef struct {
    float m, c[3], I[9];
} MP;
/* Id: the leaf's diagonal about its centre */
static void mp_add(MP *acc, float m, const float c[3], const float Id[3]) {
    float I[9] = { Id[0], 0, 0, 0, Id[1], 0, 0, 0, Id[2] }, d2 = dot3(c, c);
    /* about the origin */
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 3; k++) I[3 * r + k] += m * ((r == k ? d2 : 0) - c[r] * c[k]);
    float nm = acc->m + m;
    for (int a = 0; a < 3; a++) acc->c[a] = (acc->c[a] * acc->m + c[a] * m) / nm;
    for (int i = 0; i < 9; i++) acc->I[i] += I[i];
    acc->m = nm;
}

/* (the dump object's shape and cinfo) + (hkRigidBody from it) + (case 4: hkBoxMotion) */
int hk_dump_body_create(const float M[16], const float bmin[3], const float bmax[3]) {
    int id = -1;
    for (int i = 0; i < MAXB; i++)
        if (!g_b[i].used) {
            id = i;
            break;
        }
    if (id < 0) return -1;
    Body *b = &g_b[id];
    memset(b, 0, sizeof(*b));
    b->used = b->active = 1;
    float h[3], c[3];
    for (int a = 0; a < 3; a++) {
        c[a] = (bmin[a] + bmax[a]) * 0.5f;
        h[a] = (bmax[a] - bmin[a]) * 0.5f;
    }
    memcpy(b->centre, c, 12);
    /* the half extents are the lengths of the box matrix's axis rows; <= 0 -> 0.1 */
    for (int a = 0; a < 3; a++)
        if (h[a] <= 0.0f) h[a] = 0.1f;
    int k = 0;
    float m = h[0];
    if (m > h[1]) {
        m = h[1];
        k = 1;
    } /* the thinnest axis gets no spheres */
    if (m > h[2]) k = 2;
    float mx = fmaxf(h[0], fmaxf(h[1], h[2]));
    b->srad = mx < 0.2f ? mx * 0.5f : 0.1f;
    /* hkTransformShape(sphere) children: the y pair (unless y is the thinnest), the x pair, the z pair */
    static const int order[3] = { 1, 0, 2 };
    for (int oi = 0; oi < 3; oi++) {
        int a = order[oi];
        if (a == k) continue;
        for (int s = 0; s < 2; s++) {
            float *p = b->sph[b->nsph++];
            p[0] = p[1] = p[2] = 0;
            p[a] = s ? -h[a] : h[a];
        }
    }
    memcpy(b->half, h, 12); /* the hkBoxShape (radius 0) is the list's 5th child */
    /* mass properties: mass 50 (0x42480000) */
    MP mp = { 0 };
    float vs = b->srad * b->srad * b->srad * 4.1887903f, is = 0.4f * b->srad * b->srad * vs;
    for (int s = 0; s < b->nsph; s++) {
        float Id[3] = { is, is, is };
        mp_add(&mp, vs, b->sph[s], Id);
    }
    float vb = 8.0f * h[0] * h[1] * h[2], z0[3] = { 0, 0, 0 };
    float Ib[3] = { (h[1] * h[1] + h[2] * h[2]) * vb / 3.0f, (h[0] * h[0] + h[2] * h[2]) * vb / 3.0f,
                    (h[0] * h[0] + h[1] * h[1]) * vb / 3.0f };
    mp_add(&mp, vb, z0, Ib);
    /* shift the inertia to the centre of mass, scale to 50 */
    float d2 = dot3(mp.c, mp.c), sc = 50.0f / mp.m;
    for (int r = 0; r < 3; r++)
        for (int kk = 0; kk < 3; kk++)
            mp.I[3 * r + kk] = (mp.I[3 * r + kk] - mp.m * ((r == kk ? d2 : 0) - mp.c[r] * mp.c[kk])) * sc;
    /* hkBoxMotion: setInertiaLocal takes the diagonal's inverses; setMass */
    b->inv[0] = 1.0f / mp.I[0];
    b->inv[1] = 1.0f / mp.I[4];
    b->inv[2] = 1.0f / mp.I[8];
    b->inv[3] = 1.0f / 50.0f;
    memcpy(b->comL, mp.c, 12);
    /* cinfo defaults: linearDamping 0, angularDamping 0.05, friction 0.5;: restitution 0.3 */
    b->lin_damp = 0.0f;
    b->ang_damp = 0.05f;
    b->fric = 0.5f;
    b->rest = 0.3f;
    /* position = the object's translation + the box centre, NOT rotated; rotation = the object's */
    for (int a = 0; a < 3; a++) {
        b->R[a] = M[a];
        b->R[4 + a] = M[4 + a];
        b->R[8 + a] = M[8 + a];
    }
    b->R[3] = b->R[7] = b->R[11] = 0;
    R_to_quat(b->R, b->q);
    quat_norm(b->q);
    quat_to_R(b->q, b->R);
    for (int a = 0; a < 3; a++) b->org[a] = M[12 + a] + c[a];
    float rc[3];
    rotate(b->R, b->comL, rc);
    for (int a = 0; a < 3; a++) b->com[a] = b->org[a] + rc[a];
    b->com[3] = 1.0f;
    memcpy(b->pcom, b->com, 16);
    /* the shape's local AABB (sphere children and the box): the deactivator's radiusSqrd and the
     * motion's */
    float lo[3], hi[3];
    for (int a = 0; a < 3; a++) {
        lo[a] = -h[a];
        hi[a] = h[a];
    }
    for (int s = 0; s < b->nsph; s++)
        for (int a = 0; a < 3; a++) {
            lo[a] = fminf(lo[a], b->sph[s][a] - b->srad);
            hi[a] = fmaxf(hi[a], b->sph[s][a] + b->srad);
        }
    float hh[3], cc[3];
    for (int a = 0; a < 3; a++) {
        hh[a] = (hi[a] - lo[a]) * 0.5f;
        cc[a] = (hi[a] + lo[a]) * 0.5f - b->comL[a];
    }
    b->drad2 = dot3(hh, hh);
    b->ang_r = sqrtf(dot3(hh, hh)) + sqrtf(dot3(cc, cc));
    for (int i = 0; i < 4; i++) {
        b->dh_p[i] = b->dh_q[i] = b->dl_p[i] = b->dl_q[i] = FLT_MAX;
    }
    b->dh_p[3] = b->dl_p[3] = 0;
    b->dh_q[3] = b->dl_q[3] = 1.0f;
    bpk_sync(id);
    return id;
}

/* GERA's lookup (not the engine's): each dynamic body's contact constraints (c->a == the body) in a chain, so a pair
 * or a triangle finds its constraint without a scan of g_c; idx + 1, 0 ends. The slots are still taken lowest free
 * first, so the constraints and their order are unchanged. */
static void cons_unlink(Cons *c) {
    if (!c->used || c->a < 0 || c->a >= MAXB) return;
    int16_t me = (int16_t)(c - g_c + 1), *pp = &g_chead[c->a];
    while (*pp && *pp != me) pp = &g_cnext[*pp - 1];
    if (*pp) *pp = g_cnext[me - 1];
}
static void cons_free(Cons *c) {
    cons_unlink(c);
    for (int k = 0; k < c->nag; k++) {
        if (c->ag[k].ga >= 0) g_ga[c->ag[k].ga].used = 0;
        if (c->ag[k].bb >= 0) g_bb[c->ag[k].bb].used = 0;
        if (c->ag[k].ct >= 0) g_ct[c->ag[k].ct].used = 0;
    }
    memset(c, 0, sizeof(*c));
}
/* hkWorld::removeEntity of a fixed body: the broadphase pairs go, so its agents and
 * contact constraints are deleted at once; nothing is activated */
void hk_fixed_body_removed(uint32_t id) {
    for (int i = 0; i < MAXC; i++)
        if (g_c[i].used && g_c[i].b < 0 && (uint32_t)g_c[i].sbody == id) cons_free(&g_c[i]);
}
void hk_body_remove(int id) {
    if (id < 0 || id >= NB || !g_b[id].used) return;
    if (g_cw) /* the character proxies' entity-removed listener */
        for (int i = 0; i < g_cw->nchars; i++)
            if (g_cw->chars[i]) hkp_body_removed(g_cw->chars[i], HK_PROXY_BODY | (uint32_t)id);
    for (int i = 0; i < MAXC; i++)
        if (g_c[i].used && (g_c[i].a == id || g_c[i].b == id)) cons_free(&g_c[i]);
    for (int i = 0; i < MAXR; i++)
        if (g_r[i].used && (g_r[i].a == id || g_r[i].b == id)) memset(&g_r[i], 0, sizeof(RCons));
    memset(&g_b[id], 0, sizeof(Body));
    bpk_sync(id);
}
int hk_body_active(int id) {
    return id >= 0 && id < NB && g_b[id].used && (id < MAXB ? g_b[id].active : g_b[id].moving);
}

/* the object's matrix: the body's rotation; translation = the body's translation - R * the box centre */
void hk_body_object_matrix(int id, float M[16]) {
    const Body *b = &g_b[id];
    float rc[3];
    rotate(b->R, b->centre, rc);
    for (int a = 0; a < 3; a++) {
        M[a] = b->R[a];
        M[4 + a] = b->R[4 + a];
        M[8 + a] = b->R[8 + a];
        M[12 + a] = b->org[a] - rc[a];
    }
    M[3] = M[7] = M[11] = 0;
    M[15] = 1;
}

/* the body's frame as a row-vector matrix (rows = R's columns, translation = the origin) */
void hk_body_matrix(int id, float M[16]) {
    const Body *b = &g_b[id];
    for (int a = 0; a < 3; a++) {
        M[a] = b->R[a];
        M[4 + a] = b->R[4 + a];
        M[8 + a] = b->R[8 + a];
        M[12 + a] = b->org[a];
    }
    M[3] = M[7] = M[11] = 0;
    M[15] = 1;
}
/* the motion's setTransform: the rotation and origin from M (row vectors); the centre of mass follows */
void hk_body_set_transform(int id, const float M[16]) {
    if (id < 0 || id >= NB || !g_b[id].used) return;
    Body *b = &g_b[id];
    for (int a = 0; a < 3; a++) {
        b->R[a] = M[a];
        b->R[4 + a] = M[4 + a];
        b->R[8 + a] = M[8 + a];
    }
    b->R[3] = b->R[7] = b->R[11] = 0;
    R_to_quat(b->R, b->q);
    quat_norm(b->q);
    quat_to_R(b->q, b->R);
    for (int a = 0; a < 3; a++) b->org[a] = M[12 + a];
    float rc[3];
    rotate(b->R, b->comL, rc);
    for (int a = 0; a < 3; a++) b->com[a] = b->org[a] + rc[a];
    b->com[3] = 1.0f;
    memcpy(b->pcom, b->com, 16);
}
/* on a placed object's part (a composite's bone proxy going ragdoll): the keyframed body becomes
 * an hkBoxMotion of the given mass, its list's mass properties by the children's volumes
 * (solid boxes, capsules and spheres about the centre of mass; the box motion keeps the diagonal), its
 * velocities kept, the given collision filter. The part's slot is freed and a dynamic slot holds it. -1 when full. */
int hk_part_make_dynamic(int id, float mass, uint32_t layer) {
    if (id < MAXB || id >= NB || !g_b[id].used || g_b[id].kind != 2) return -1;
    int nid = -1;
    for (int i = 0; i < MAXB; i++)
        if (!g_b[i].used) {
            nid = i;
            break;
        }
    if (nid < 0) return -1;
    Body k = g_b[id];
    hk_body_remove(id); /* its contacts and the proxies' references go with the slot */
    Body *b = &g_b[nid];
    *b = k;
    b->kind = 3;
    b->keyed = 0;
    b->moving = 0;
    b->active = 1;
    b->layer = layer;
    b->sb = 0;
    b->isl = 0;
    memset(b->force, 0, 16);
    memset(b->torque, 0, 16);
    /* from keyframed: the stored box motion comes back with the keyframed motion's state
     * its inertia is the creation's (mass 50); setMass then sets 1 / m only */
    memcpy(b->inv, b->sinv, 12);
    b->inv[3] = mass > 0.0f ? 1.0f / mass : 0.0f;
    /* (the cinfo defaults) */
    b->lin_damp = 0.0f;
    b->ang_damp = 0.05f;
    keyed_aabb(b);
    float hh[3], cc[3];
    /* the deactivator's radius and the swept radius, as */
    for (int a = 0; a < 3; a++) {
        float lo = FLT_MAX, hi = -FLT_MAX;
        for (int j = 0; j < b->nkid; j++) {
            const Kid *d = &g_kid[b->kid0 + j];
            float r = d->sh.type == GSK_BOX
                          ? fabsf(d->xf.c[0][a]) * d->sh.v[0][0] + fabsf(d->xf.c[1][a]) * d->sh.v[0][1] +
                                fabsf(d->xf.c[2][a]) * d->sh.v[0][2]
                          : d->sh.radius + (d->sh.type == GSK_CAPSULE ? fabsf(d->xf.c[2][a] * d->sh.v[0][2]) : 0.0f);
            lo = fminf(lo, d->xf.t[a] - r);
            hi = fmaxf(hi, d->xf.t[a] + r);
        }
        hh[a] = (hi - lo) * 0.5f;
        cc[a] = (hi + lo) * 0.5f - b->comL[a];
    }
    b->drad2 = dot3(hh, hh);
    b->ang_r = sqrtf(dot3(hh, hh)) + sqrtf(dot3(cc, cc));
    for (int i = 0; i < 4; i++) {
        b->dh_p[i] = b->dh_q[i] = b->dl_p[i] = b->dl_q[i] = FLT_MAX;
    }
    b->dh_p[3] = b->dl_p[3] = 0;
    b->dh_q[3] = b->dl_q[3] = 1.0f;
    b->t_hi = b->t_lo = 0.0f;
    b->dcount = 0;
    bpk_sync(nid);
    return nid;
}
/* the body's collision filter info (on a part: the rigid body's +0x28; the pairs are filtered again next step)
 */
void hk_body_set_layer(int id, uint32_t layer) {
    if (id >= 0 && id < NB && g_b[id].used) {
        g_b[id].layer = layer;
        bpk_sync(id);
    }
}
/* applyTorque: added to +0x100, w = 1; the next velocity step applies dt x it */
void hk_body_add_torque(int id, const float t[3]) {
    if (id < 0 || id >= MAXB || !g_b[id].used) return;
    Body *b = &g_b[id];
    for (int a = 0; a < 3; a++) b->torque[a] += t[a];
    b->torque[3] = 1.0f;
    b->active = 1;
}
float hk_body_mass(int id) {
    return id >= 0 && id < NB && g_b[id].used && g_b[id].inv[3] != 0.0f ? 1.0f / g_b[id].inv[3] : 0.0f;
}
/* the box motion's applyLinearImpulse and applyPointImpulse: v += m^-1 J, w += I^-1
 * ((p - centre of mass) x J) with the world inverse inertia R diag R^T; the body (its island) wakes */
/* an inactive body's island activated (to the active list, +0x29 = 1, the deactivation timers
 * +0x34 / +0x38 zeroed, +0x30 = 0); GERA keeps the timers on the island's first body: this one */
static void body_wake(Body *b) {
    if (b->active) return;
    b->active = 1;
    b->t_hi = b->t_lo = 0.0f;
}
void hk_body_linear_impulse(int id, const float J[3]) {
    if (id < 0 || id >= NB || !g_b[id].used) return;
    Body *b = &g_b[id];
    for (int a = 0; a < 3; a++) b->v[a] += b->inv[3] * J[a];
    body_wake(b);
}
void hk_body_point_impulse(int id, const float J[3], const float p[3]) {
    if (id < 0 || id >= NB || !g_b[id].used) return;
    Body *b = &g_b[id];
    for (int a = 0; a < 3; a++) b->v[a] += b->inv[3] * J[a];
    float r[3] = { p[0] - b->com[0], p[1] - b->com[1], p[2] - b->com[2] }, t[3], tl[3], dw[3];
    cross3(t, r, J);
    rotate_transposed(b->R, t, tl);
    for (int a = 0; a < 3; a++) tl[a] *= b->inv[a];
    rotate(b->R, tl, dw);
    for (int a = 0; a < 3; a++) b->w[a] += dw[a];
    body_wake(b);
}
/* (the EAGL body wrapper +0xdc): the body woken when inactive and in the world, then
 * motion with the 4-vector F: the box motion's applyForce adds it to +0xf0 (ADDPS, w too), which the
 * next velocity step applies as dt / m and clears; the keyframed motion's slot is an empty ret */
void hk_body_apply_force(int id, const float F[4]) {
    if (id < 0 || id >= NB || !g_b[id].used) return;
    Body *b = &g_b[id];
    body_wake(b);
    if (b->keyed || b->kind == 2) return; /* (keyframed / fixed motions) */
    for (int a = 0; a < 4; a++) b->force[a] = b->force[a] + F[a];
}
uint32_t hk_body_layer(int id) {
    return id >= 0 && id < NB && g_b[id].used ? g_b[id].layer : 0xffffffffu;
}

/* ---- a ray against a dump object's body, as the bullets' world ray cast does it:
 *  - per body: the world filter, then the ray into the body's frame (its motion state's transform: columns
 *    R, translation org): local_i = (c_i.x dx + c_i.y dy) + c_i.z dz (SSE lanes), w = z; then the shape's;
 *  - the hkListShape: children by key 0..n-1, each
 *    child's with the collector;
 *  - an hkTransformShape: the ray into its frame (the same transpose product with its
 *    columns +0x10.. and translation +0x40; identity rotation for the dump body's spheres);
 *  - a leaf: the output's fraction starts at the collector's early-out (+4), castRay, a hit's
 *    normal turned to world by the leaf's transform, then the collector's addRayHit;
 *  - the bullet's collector: kept when its fraction < the best (+0x24,
 *    strictly), the best and the early-out then both become it. So the result is the first strict minimum. */
/* hkSphereShape::castRay (radius +0xc; F, T: the ray's ends in the sphere's frame, 4 lanes): SSE sums,
 * x87 at the game's 53-bit precision (double) */
static int ray_sphere(float r, const float F[4], const float T[4], float *frac, float n[4]) {
    float r2 = (float)((double)r * (double)r);
    float D[4];
    for (int k = 0; k < 4; k++) D[k] = T[k] - F[k];
    float b = (D[1] * F[1] + D[0] * F[0]) + D[2] * F[2];
    if (!(b < 0.0f) && !isnan(b)) return 0; /* FCOMP 0 / C0 */
    float L = (D[1] * D[1] + D[0] * D[0]) + D[2] * D[2];
    double bb = (double)b * (double)b, lim = ((double)L * (double)r2) * 100.0;
    double Bp;
    float k, P[4];
    /* FCOMPP (100 L r^2 against b^2), TEST AH 5, JP: the start kept unless 100 L r^2 < b^2 (C0 alone);
     * equal (C3) and unordered (C0 C2 C3) keep it too */
    if (!(lim < bb)) {
        k = 0.0f;
        memcpy(P, F, 16);
        Bp = b;
    } else {
        if ((double)L < (double)r2) return 0;
        k = -b;
        float t = (float)((double)k / (double)L);
        float u = 1.0f - t;
        for (int i = 0; i < 4; i++) P[i] = u * F[i] + t * T[i];
        Bp = 0.0;
    }
    float c = (P[1] * P[1] + P[0] * P[0]) + P[2] * P[2];
    double disc = Bp * Bp - ((double)c - (double)r2) * (double)L;
    if (!(disc > 0.0) && !isnan(disc)) return 0; /* FCOM 0, (C0, C3) */
    double sv = (-Bp - sqrt(disc)) + (double)k;
    float tn = (float)sv;
    if (!(sv < (double)L) && !isnan(sv)) return 0; /* the unrounded sum against |D|^2 */
    if ((double)tn < 0.0) return 0;
    float tf = (float)((double)tn / (double)L);
    float u = 1.0f - tf, inv = (float)(1.0 / (double)r);
    for (int i = 0; i < 4; i++) {
        float q = u * F[i] + tf * T[i];
        n[i] = inv * q;
    }
    *frac = tf;
    return 1;
}
/* hkBoxShape::castRay (half extents +0x10, radius 0): SSE masks of the ends against +-h (x, y, z), then
 * two passes (+ faces with s = 1, - faces with s = -1), each axis z, y, x: t = (s F + (-h)) / ((s F - h) - (s T - h))
 * on the x87; an entering face raises tmin (from 0; its normal s on the axis), a leaving face lowers tmax (from the
 * output's fraction: the collector's early-out); tmax < tmin is a miss */
static int ray_box(const float H[3], const float F[4], const float T[4], float early, float *frac, float n[4]) {
    unsigned m1 = 0, m2 = 0, m3 = 0, m4 = 0;
    float N[3];
    for (int a = 0; a < 3; a++) {
        N[a] = -H[a];
        if (H[a] <= F[a]) m1 |= 1u << a;
        if (F[a] <= N[a]) m2 |= 1u << a;
        if (H[a] <= T[a]) m3 |= 1u << a;
        if (T[a] <= N[a]) m4 |= 1u << a;
    }
    if ((m1 & m3) || (m2 & m4) || !(m1 | m2)) return 0;
    unsigned rel = m3 | m1, enter = m1;
    float tmin = 0.0f, tmax = early, nrm[4] = { 0, 0, 0, 0 };
    double sg = 1.0;
    for (int pass = 0; pass < 2; pass++) {
        for (int a = 2; a >= 0; a--) {
            unsigned bit = 1u << a;
            if (!(rel & bit)) continue;
            double na = N[a], fa = sg * (double)F[a] + na, ta = na + sg * (double)T[a];
            double t = fa / (fa - ta);
            if (enter & bit) {
                if (!(t < (double)tmin) && !isnan(t)) {
                    tmin = (float)t;
                    nrm[0] = nrm[1] = nrm[2] = nrm[3] = 0.0f;
                    nrm[a] = (float)sg;
                }
            } else if (!((double)tmax < t))
                tmax = (float)t;
            if ((double)tmax < (double)tmin) return 0;
        }
        sg = -1.0;
        rel = m4 | m2;
        enter = m2;
    }
    memcpy(n, nrm, 16);
    *frac = tmin;
    return 1;
}
/* the transpose product of: (p - t) into the frame of the columns C (C + 4 k: column k) */
static void ray_local(const float *C, const float t[3], const float p[3], float o[4]) {
    float d0 = p[0] - t[0], d1 = p[1] - t[1], d2 = p[2] - t[2];
    for (int i = 0; i < 3; i++) o[i] = (C[4 * i] * d0 + C[4 * i + 1] * d1) + C[4 * i + 2] * d2;
    o[3] = o[2];
}
static void ray_world_n(const float *C, const float nl[4], float o[3]) { /* col0 nx + col1 ny + col2 nz */
    for (int i = 0; i < 3; i++) o[i] = (C[i] * nl[0] + C[4 + i] * nl[1]) + C[8 + i] * nl[2];
}
/* one dump body's shape (the spheres' centres in body space, their radius, the box's half extents), its transform
 * (columns R, translation org); early: the collector's early-out, best: its best fraction. 1 when a child's hit beats
 * best (frac / n: the first strict minimum) */
int hk_ray_dump_shape(const float R[12], const float org[3], int nsph, const float (*sph)[3], float srad,
                      const float half[3], const float a[3], const float e[3], float early, float best, float *frac,
                      float n[3]) {
    static const float I[12] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 };
    float F[4], T[4], got = 0;
    ray_local(R, org, a, F);
    ray_local(R, org, e, T);
    for (int k = 0; k < nsph + 1; k++) {
        float f, nl[4];
        int hit;
        if (k < nsph) { /* hkTransformShape(sphere): the ray in its frame */
            float Fc[4], Tc[4];
            ray_local(I, sph[k], F, Fc);
            ray_local(I, sph[k], T, Tc);
            hit = ray_sphere(srad, Fc, Tc, &f, nl);
        } else
            hit = ray_box(half, F, T, early, &f, nl); /* the list's 5th child */
        if (!hit || !(f < best)) continue;
        best = early = f;
        *frac = f;
        ray_world_n(R, nl, n);
        got = 1;
    }
    return got != 0;
}
/* an unrotated sphere body (the eye shields' phantoms: with the cinfo's identity rotation,
 * moves only its translation +0xb0) cast as the bullets' and the thrown objects' rays meet it: the
 * ray into its frame (the transpose product with identity columns: p - c), the normal back (unchanged) */
int hk_ray_sphere_world(const float a[3], const float e[3], const float c[3], float r, float *frac, float n[3]) {
    static const float I[12] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 };
    float F[4], T[4], f, nl[4];
    ray_local(I, c, a, F);
    ray_local(I, c, e, T);
    if (!ray_sphere(r, F, T, &f, nl)) return 0;
    *frac = f;
    ray_world_n(I, nl, n);
    return 1;
}
/* hkCapsuleShape::castRay (radius +0xc, vertices v0 +0x10, v1 +0x20; F, T in the capsule's frame).
 * rsqrtss and its Newton step: 0.5 rs (3 - (x rs) rs) (GERA: an exact first guess, as eagl_gsk.c's rsq) */
static float cap_rsq(float x) {
    float rs = 1.0f / sqrtf(x);
    return (0.5f * rs) * (3.0f - (x * rs) * rs);
}
/* z + (y + x) */
static float sdot3(const float a[4], const float b[4]) {
    return b[2] * a[2] + (b[1] * a[1] + b[0] * a[0]);
}
static int ray_capsule_l(float r, const float v0[4], const float v1[4], const float F[4], const float T[4], float *frac,
                         float n[4]) {
    float d[4], w[4], P[4], q[4];
    for (int k = 0; k < 4; k++) {
        d[k] = v1[k] - v0[k];
        w[k] = v0[k] - F[k];
    }
    /* the axis segment's point closest to F */
    float tn = -sdot3(d, w), L2 = sdot3(d, d);
    if (tn <= 0.0f)
        memcpy(P, v0, 16); /* TEST AH 41, JP (unordered goes on) */
    else if (tn >= L2)
        memcpy(P, v1, 16); /* TEST AH 1: below L2 or unordered interpolates */
    else {
        float s = (float)((double)tn / (double)L2);
        for (int k = 0; k < 4; k++) P[k] = v0[k] + s * d[k];
    }
    for (int k = 0; k < 4; k++) q[k] = F[k] - P[k];
    float D0 = sqrtf(sdot3(q, q));
    if (D0 < r) return 0; /* from inside: no hit (equality goes on) */
    /* the closest points of the two lines (no clamping) */
    float dA[4], wB[4];
    for (int k = 0; k < 4; k++) {
        dA[k] = T[k] - F[k];
        wB[k] = v0[k] - F[k];
    }
    float b = sdot3(dA, d), dd = sdot3(dA, wB), e = sdot3(d, wB), a = sdot3(dA, dA), c = sdot3(d, d);
    double ca = (double)c * a, b2 = (double)b * b, den = ca - b2;
    float denf = (float)den, t;
    if (!((fabs(ca) + (double)(float)b2) * 9.5367431640625e-07 < fabs(den)))
        t = 0.0f; /* TEST AH 5, JP */
    else
        t = (float)(((double)c * dd - (double)e * b) / (double)denf);
    float u = (float)(((double)b * t - (double)e) / (double)c), PA[4], PB[4];
    (void)a;
    for (int k = 0; k < 4; k++) {
        PA[k] = F[k] + t * dA[k];
        PB[k] = v0[k] + u * d[k];
        q[k] = PA[k] - PB[k];
    }
    float ds = sdot3(q, q);
    double r2 = (double)r * r;
    if ((double)ds > r2) return 0; /* TEST AH 41, JE */
    /* the axis */
    double len;
    float U[4], L2b = sdot3(d, d);
    if (!(L2b > 1.19209290e-07f)) {
        len = 0.0;
        memset(U, 0, 16);
    } /* FLT_EPSILON, unordered too */
    else {
        float m = cap_rsq(L2b);
        len = (double)(L2b * m);
        for (int k = 0; k < 4; k++) U[k] = m * d[k];
    }
    float nk = -sdot3(dA, U), dp[4];
    for (int k = 0; k < 4; k++) dp[k] = dA[k] + nk * U[k];
    double hh = sqrt(r2 - (double)ds);
    float m2 = cap_rsq(sdot3(dp, dp));
    float tp = (float)((double)t - hh * (double)m2); /* the infinite cylinder's entry */
    if (tp > 1.0f) return 0;                         /* TEST AH 41, JNE goes on */
    float s0 = sdot3(v0, U), H[4];
    for (int k = 0; k < 4; k++) H[k] = (1.0f - tp) * F[k] + tp * T[k];
    float proj = (float)((double)sdot3(H, U) - (double)s0);
    if (!(tp < 0.0f || isnan(tp)) && !(proj <= 0.0f || isnan(proj)) && (double)proj < len) {
        float f = (float)((double)proj / len), Q[4]; /* the side */
        for (int k = 0; k < 4; k++) {
            Q[k] = (1.0f - f) * v0[k] + f * v1[k];
            q[k] = H[k] - Q[k];
        }
        float m = cap_rsq(sdot3(q, q));
        for (int k = 0; k < 4; k++) n[k] = m * q[k];
        *frac = tp;
        return 1;
    }
    /* F's distance from the infinite axis; a cap */
    float g = (float)(((double)sdot3(F, U) - (double)s0) / len), A[4];
    for (int k = 0; k < 4; k++) {
        A[k] = (1.0f - g) * v0[k] + g * v1[k];
        q[k] = F[k] - A[k];
    }
    float D = sqrtf(sdot3(q, q));
    if (!((double)D <= (double)r || isnan(D)) && tp < 0.0f) return 0; /* outside the cylinder and leaving */
    const float *cc = (proj > 0.0f || isnan(proj)) ? v1 : v0;         /* TEST AH 41, JP: v1 past the axis' start */
    float Fc[4], Tc[4];
    for (int k = 0; k < 4; k++) {
        Fc[k] = F[k] - cc[k];
        Tc[k] = T[k] - cc[k];
    }
    return ray_sphere(r, Fc, Tc, frac, n);
}
/* an unrotated capsule body (the soldiers' hit capsules: v0 (0, 0, 1.25), v1 0, r 0.75, moved translation alone; the
 * player's proxy: v0 (0, 0, r + 1), v1 (0, 0, r + 0.05)) at c */
int hk_ray_capsule_world(const float a[3], const float e[3], const float c[3], float z0, float z1, float r, float *frac,
                         float n[3]) {
    static const float I[12] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 };
    float F[4], T[4], f, nl[4], v0[4] = { 0, 0, z0, 0 }, v1[4] = { 0, 0, z1, 0 };
    ray_local(I, c, a, F);
    ray_local(I, c, e, T);
    if (!ray_capsule_l(r, v0, v1, F, T, &f, nl)) return 0;
    *frac = f;
    if (n) ray_world_n(I, nl, n);
    return 1;
}
int hk_dump_ray(int id, const float a[3], const float e[3], float early, float best, float *frac, float n[3]) {
    if (id < 0 || id >= NB || !g_b[id].used || g_b[id].kind != 0) return 0;
    const Body *b = &g_b[id];
    return hk_ray_dump_shape(b->R, b->org, b->nsph, (const float (*)[3])b->sph, b->srad, b->half, a, e, early, best,
                             frac, n);
}

/* a ragdoll body: hkCapsuleShape from a to b (body space) of radius r; the cinfo
 * with mass, angularDamping 30, friction, restitution 0.4 (the default), motion 4
 * (hkBoxMotion; 7 fixed when the mass is 0) with the capsule's mass properties (a cylinder of
 * density 1 and two half spheres at the ends, scaled to the mass; the box motion keeps the inertia's diagonal), then
 * the collision filter (rigid body +0x28). The body starts at M (row vectors; setTransform). */
int hk_capsule_body_create(const float M[16], const float a[3], const float bb[3], float r, float mass, float fric,
                           uint32_t layer) {
    int id = -1;
    for (int i = 0; i < MAXB; i++)
        if (!g_b[i].used) {
            id = i;
            break;
        }
    if (id < 0) return -1;
    Body *b = &g_b[id];
    memset(b, 0, sizeof(*b));
    b->used = b->active = 1;
    b->kind = 1;
    b->layer = layer;
    memcpy(b->ca, a, 12);
    memcpy(b->cb, bb, 12);
    b->cr = r;
    float d[3] = { bb[0] - a[0], bb[1] - a[1], bb[2] - a[2] }, L = sqrtf(dot3(d, d)), u[3] = { 0, 0, 1 };
    if (L > 0.0f)
        for (int k = 0; k < 3; k++) u[k] = d[k] / L;
    for (int k = 0; k < 3; k++) b->comL[k] = (a[k] + bb[k]) * 0.5f;
    if (mass > 0.0f) {
        float mc = 3.1415927f * r * r * L, ms = 4.1887903f * r * r * r, mt = mc + ms;
        float Iax = 0.5f * mc * r * r + 0.4f * ms * r * r;
        float Ipe =
            mc * (r * r * 0.25f + L * L * 0.25f * (1.0f / 3.0f)) + 0.4f * ms * r * r + ms * (L * 0.5f) * (L * 0.5f);
        float sc = mass / mt;
        for (int k = 0; k < 3; k++) {
            float Ik = (Ipe * (1.0f - u[k] * u[k]) + Iax * u[k] * u[k]) * sc;
            b->inv[k] = Ik > 0.0f ? 1.0f / Ik : 0.0f;
        }
        b->inv[3] = 1.0f / mass;
    }
    b->lin_damp = 0.0f;
    b->ang_damp = 30.0f;
    b->fric = fric;
    b->rest = 0.4f;
    /* the deactivator's radiusSqrd and the motion's +0xc from the shape's local AABB (as the dump object's) */
    float lo[3], hi[3], hh[3], cc[3];
    for (int k = 0; k < 3; k++) {
        lo[k] = fminf(a[k], bb[k]) - r;
        hi[k] = fmaxf(a[k], bb[k]) + r;
    }
    for (int k = 0; k < 3; k++) {
        hh[k] = (hi[k] - lo[k]) * 0.5f;
        cc[k] = (hi[k] + lo[k]) * 0.5f - b->comL[k];
    }
    b->drad2 = dot3(hh, hh);
    b->ang_r = sqrtf(dot3(hh, hh)) + sqrtf(dot3(cc, cc));
    for (int i = 0; i < 4; i++) {
        b->dh_p[i] = b->dh_q[i] = b->dl_p[i] = b->dl_q[i] = FLT_MAX;
    }
    b->dh_p[3] = b->dl_p[3] = 0;
    b->dh_q[3] = b->dl_q[3] = 1.0f;
    hk_body_set_transform(id, M);
    bpk_sync(id);
    return id;
}

/* the ragdoll constraint: pivots, planes and twists in A's and B's
 * body spaces (the axes unit length), the cone's cosine, the plane's sines, the twist range, the friction torque */
int hk_ragdoll_cons_create(int a, int b, const float pivA[3], const float pivB[3], const float planeA[3],
                           const float planeB[3], const float twistA[3], const float twistB[3], float cone_min,
                           float plane_min, float plane_max, float twist_min, float twist_max, float fric) {
    for (int i = 0; i < MAXR; i++)
        if (!g_r[i].used) {
            RCons *c = &g_r[i];
            memset(c, 0, sizeof(*c));
            c->used = c->inworld = 1;
            c->order = ++g_order;
            c->a = a;
            c->b = b;
            memcpy(c->piv[0], pivA, 12);
            memcpy(c->piv[1], pivB, 12);
            memcpy(c->plane[0], planeA, 12);
            memcpy(c->plane[1], planeB, 12);
            memcpy(c->twist[0], twistA, 12);
            memcpy(c->twist[1], twistB, 12);
            c->cone_min = cone_min;
            c->plane_min = plane_min;
            c->plane_max = plane_max;
            c->twist_min = twist_min;
            c->twist_max = twist_max;
            c->fric = fric;
            return i;
        }
    return -1;
}

/* ------------------------------------------------------------------ contact constraints */
static Cons *cons_find(int a, int b, int sbody, int create) {
    Cons *fr = NULL;
    if (a >= 0 && a < MAXB) {
        for (int i = g_chead[a]; i; i = g_cnext[i - 1]) {
            Cons *c = &g_c[i - 1];
            if (c->b == b && (b >= 0 || c->sbody == sbody)) return c;
        }
        if (!create) return NULL;
        for (int i = 0; i < MAXC && !fr; i++)
            if (!g_c[i].used) fr = &g_c[i];
    } else {
        for (int i = 0; i < MAXC; i++) {
            Cons *c = &g_c[i];
            if (!c->used) {
                if (!fr) fr = c;
                continue;
            }
            if (c->a == a && c->b == b && (b >= 0 || c->sbody == sbody)) return c;
        }
    }
    if (!create || !fr) return NULL;
    memset(fr, 0, sizeof(*fr));
    fr->used = 1;
    fr->a = a;
    fr->b = b;
    fr->sbody = sbody;
    memset(fr->map, 0xff, sizeof(fr->map));
    if (a >= 0 && a < MAXB) {
        int16_t me = (int16_t)(fr - g_c + 1);
        g_cnext[me - 1] = g_chead[a];
        g_chead[a] = me;
    }
    return fr;
}
static void point_velocity(const Body *b, const float *p, float *o) {
    float r[3] = { p[0] - b->com[0], p[1] - b->com[1], p[2] - b->com[2] };
    cross3(o, b->w, r);
    for (int a = 0; a < 3; a++) o[a] += b->v[a];
}
/* hkSimpleConstraintContactMgr::addContactPoint with the constraint's */
static uint16_t cons_add(Cons *c, const float pos[4], const float n[4]) {
    if (c->np >= MAXP) return NOID;
    int id = -1;
    for (int i = 0; i < (int)sizeof(c->map); i++)
        if (c->map[i] == 0xff) {
            id = i;
            break;
        }
    PFC(HK_PF_MAP, id < 0 ? (int)sizeof(c->map) : id + 1);
    if (id < 0) return NOID;
    if (c->np == 0) {
        c->inworld = 1;
        c->order = ++g_order;
    } /* the first point adds the constraint */
    int ix = c->np++;
    c->map[id] = (uint8_t)ix;
    atom_flags_or(c->atom, 6);
    float *pr = c->pr[ix];
    memset(pr, 0, 7 * sizeof(float));
    c->pair[ix] = (ix > 0 && c->pair[ix - 1] == 0) ? 1 : 0;
    const Body *A = &g_b[c->a], *B = c->b >= 0 ? &g_b[c->b] : NULL;
    float va[3], vb[3] = { 0, 0, 0 };
    point_velocity(A, pos, va);
    if (B) point_velocity(B, pos, vb);
    float rel = (vb[0] - va[0]) * n[0] + (vb[1] - va[1]) * n[1] + (vb[2] - va[2]) * n[2];
    float fb = B ? B->fric : 0.5f, rb = B ? B->rest : 0.3f; /* the .cdb sections' fixed bodies: 0.5 / 0.3 */
    pr[2] = sqrtf(A->fric * fb);
    pr[3] = sqrtf(A->rest * rb);
    memcpy(c->pos[ix], pos, 16);
    memcpy(c->nrm[ix], n, 16);
    pr[1] = pr[3] * g_dti * rel * 1.3f;
    pr[5] = pr[1] + pos[3];
    float im = A->inv[3] + (B ? B->inv[3] : 0.0f);
    pr[0] = (pr[3] + 1.0f) * (1.0f / (im + 1e-10f)) * rel * 0.2f;
    return (uint16_t)id;
}
/* removeContactPoint: the properties after it move down, the moved one's pair flag clears */
static void cons_remove(Cons *c, uint16_t id) {
    if (id >= sizeof(c->map) || c->map[id] == 0xff) return;
    int ix = c->map[id];
    c->map[id] = 0xff;
    for (int i = ix; i < c->np - 1; i++) {
        memcpy(c->pr[i], c->pr[i + 1], 7 * sizeof(float));
        c->pair[i] = c->pair[i + 1];
        memcpy(c->pos[i], c->pos[i + 1], 16);
        memcpy(c->nrm[i], c->nrm[i + 1], 16);
    }
    c->np--;
    if (ix < MAXP) c->pair[ix] = 0;
    for (int i = 0; i < (int)sizeof(c->map); i++)
        if (c->map[i] != 0xff && c->map[i] > ix) c->map[i]--;
    PFC(HK_PF_MAP, sizeof(c->map));
    atom_flags_or(c->atom, 5);
    if (c->np == 0) c->inworld = 0; /* removed from the world */
}
static Agent *agent_get(Cons *c, int child, uint32_t feat, int create) {
    for (int i = 0; i < c->nag; i++)
        if (c->ag[i].child == child && c->ag[i].feat == feat) {
            PFC(HK_PF_AGSCAN, i + 1);
            return &c->ag[i];
        }
    PFC(HK_PF_AGSCAN, c->nag);
    if (create && c->nag >= MAXAG) PFC(HK_PF_AGFULL, 1);
    if (!create || c->nag >= MAXAG) return NULL;
    PFC(HK_PF_AGNEW, 1);
    Agent *a = &c->ag[c->nag++];
    a->child = (uint8_t)child;
    a->feat = feat;
    a->id = a->id2[0] = a->id2[1] = NOID;
    a->seen = 0;
    a->ga = -1;
    a->bb = -1;
    a->ct = -1;
    return a;
}
/* the agents' common tail: out of range (distance >= the radii + tolerance) removes the point; else the
 * point is added once (the id kept by the agent) and refreshed every step (copies it into the constraint) */
static void agent_result(Cons *c, int child, uint32_t feat, int inrange, const float pos[4], const float n[4]) {
    Agent *a = agent_get(c, child, feat, inrange);
    if (!a) return;
    a->seen = 1;
    if (!inrange) {
        if (a->id != NOID) cons_remove(c, a->id);
        a->id = NOID;
        return;
    }
    if (a->id == NOID)
        a->id = cons_add(c, pos, n);
    else {
        int ix = c->map[a->id];
        memcpy(c->pos[ix], pos, 16);
        memcpy(c->nrm[ix], n, 16);
    }
}

/* ------------------------------------------------------------------ narrowphase */
/* the closest point to p on the segment a-b */
static void seg_closest(const float *p, const float *a, const float *b, float *o) {
    float e[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] };
    float t = -(e[0] * (a[0] - p[0]) + e[1] * (a[1] - p[1]) + e[2] * (a[2] - p[2])), l = dot3(e, e);
    if (t <= 0.0f) {
        o[0] = a[0];
        o[1] = a[1];
        o[2] = a[2];
        return;
    }
    if (l <= t) {
        o[0] = b[0];
        o[1] = b[1];
        o[2] = b[2];
        return;
    }
    t /= l;
    for (int k = 0; k < 3; k++) o[k] = a[k] + t * e[k];
}
/* (with the agent's data): the point p against the triangle v[3]: the normal from the triangle
 * towards p and the distance. The region by barycentric tests with a 0.001 margin; the tables. */
static void point_tri(const float *p, const float v[3][3], float n[3], float *dist) {
    float e0[3], e1[3], d[3];
    for (int k = 0; k < 3; k++) {
        e0[k] = v[0][k] - v[1][k];
        e1[k] = v[2][k] - v[1][k];
        d[k] = v[1][k] - p[k];
    }
    float a00 = dot3(e0, e0), a11 = dot3(e1, e1), a01 = dot3(e1, e0), det = 1.0f / (a11 * a00 - a01 * a01);
    float pre0 = a00 * det, pre1 = a11 * det, pre2 = a01 * det;
    float cr[3];
    cross3(cr, e0, e1);
    float ilen = 1.0f / sqrtf(dot3(cr, cr));
    float la = dot3(d, e0), lb = dot3(d, e1);
    float s = lb * pre2 - la * pre1, t = la * pre2 - lb * pre0;
    float u = (1.001f - s) - t;
    unsigned mask = (s + 0.001f > 0.0f ? 1u : 0u) | (u > 0.0f ? 2u : 0u) | (t + 0.001f > 0.0f ? 4u : 0u);
    if (mask == 7) {
        for (int k = 0; k < 3; k++) n[k] = cr[k] * ilen;
        float h = dot3(n, d);
        if (h > 0.0f) {
            for (int k = 0; k < 3; k++) n[k] = -n[k];
            *dist = h;
        } else
            *dist = -h;
        return;
    }
    static const signed char reg[8] = { -1, 0, 1, -6, 2, -7, -8, -1 };
    static const signed char tb[16] = { 2, 0, 1, 2, 0, 0, 0, 0, 0, 0, 0, 52, -1, -1, 127, 127 };
    int r = reg[mask];
    float q[3], q2[3];
    if (r < 0) {
        seg_closest(p, v[tb[r + 10]], v[tb[r + 8]], q); /* + r, + r */
    } else {
        seg_closest(p, v[r], v[tb[r + 2]], q); /* + r */
        seg_closest(p, v[tb[r]], v[r], q2);    /* + r */
        float d1 = (p[0] - q[0]) * (p[0] - q[0]) + (p[1] - q[1]) * (p[1] - q[1]) + (p[2] - q[2]) * (p[2] - q[2]);
        float d2 = (p[0] - q2[0]) * (p[0] - q2[0]) + (p[1] - q2[1]) * (p[1] - q2[1]) + (p[2] - q2[2]) * (p[2] - q2[2]);
        if (!(d1 < d2)) memcpy(q, q2, 12);
    }
    float w[3] = { p[0] - q[0], p[1] - q[1], p[2] - q[2] }, l2 = dot3(w, w), il = 1.0f / sqrtf(l2);
    for (int k = 0; k < 3; k++) n[k] = w[k] * il;
    *dist = l2 * il;
}
/* the .cdb sections' mesh shapes: radius 0.05 unless the section type has bits 0x80000002;
 * placed objects' boxes and the moving triangles: hkBoxShape radius 0 */
static float tri_radius(uint32_t t) {
    return coll_tri_radius(g_cw, t);
}
static const float *tri_ptr(uint32_t t) {
    return coll_tri(g_cw, t);
}
static uint32_t tri_body(uint32_t t) {
    return coll_tri_body(g_cw, t);
}
static uint32_t tri_type(uint32_t t) {
    return coll_tri_type(g_cw, t);
}

/* sphere (in its transform shape) against a triangle */
static void sphere_tri(Cons *c, int child, uint32_t t, const float *ctr, float r, const float v[3][3], float rt) {
    float n[3], d;
    point_tri(ctr, v, n, &d);
    float rs = r + rt;
    float pos[4], nn[4] = { n[0], n[1], n[2], 0 };
    int in = !(rs + TOL <= d);
    if (in) {
        for (int k = 0; k < 3; k++) pos[k] = ctr[k] + (rt - d) * n[k];
        pos[3] = d - rs;
    }
    agent_result(c, child, t, in, pos, nn);
}
/* ------------------------------------------------------------------ the GSK agent (eagl_gsk.c) */
/* the contact manager (hkSimpleConstraintContactMgr) as the GSK agent sees it: add, remove and
 * the step's output points, which processContacts copies into the constraint by id */
static uint16_t mg_add(void *x, const float pos[4], const float n[4]) {
    return cons_add((Cons *)x, pos, n);
}
static void mg_rem(void *x, uint16_t id) {
    cons_remove((Cons *)x, id);
}
/* the collision output of the bodies' pair being collided (hkProcessCollisionOutput, 0x30-byte entries): the agents
 * append their points, the BoxBox agent also reads and removes them; processContacts copies them into the
 * constraint by id afterwards (out_flush). The triangles' pairs write their points straight in (GERA) */
#define MAXOUT 256
static GskOutPt g_outp[MAXOUT];
static GskOut g_out = { g_outp, 0, MAXOUT };
static Cons *g_outc;
static void cons_put(Cons *c, const float pos[4], const float n[4], uint16_t id) {
    if (id >= sizeof(c->map) || c->map[id] == 0xff) return;
    int ix = c->map[id];
    memcpy(c->pos[ix], pos, 16);
    memcpy(c->nrm[ix], n, 16);
}
static void mg_out(void *x, const float pos[4], const float n[4], uint16_t id) {
    Cons *c = x;
    if (c == g_outc && g_out.n < g_out.cap) {
        GskOutPt *e = &g_out.p[g_out.n++];
        memcpy(e->pos, pos, 16);
        memcpy(e->n, n, 16);
        e->id = id;
        return;
    }
    cons_put(c, pos, n, id);
}
static void out_begin(Cons *c) {
    g_outc = c;
    g_out.n = 0;
}
static void out_flush(Cons *c) {
    for (int i = 0; i < g_out.n; i++) cons_put(c, g_out.p[i].pos, g_out.p[i].n, g_out.p[i].id);
    g_outc = NULL;
    g_out.n = 0;
}
/* the agent's collidables' motion states: a body's (previous centre of mass, w the swept distance; centre of mass;
 * transform), a fixed body's (zeros, identity: GERA's triangles are in world space) */
static void gbody(const Body *b, GskBody *o) {
    memset(o, 0, sizeof(*o));
    if (!b) {
        o->xf.c[0][0] = o->xf.c[1][1] = o->xf.c[2][2] = 1.0f;
        return;
    }
    memcpy(o->pcom, b->pcom, 16);
    memcpy(o->com, b->com, 16);
    for (int k = 0; k < 3; k++) {
        o->xf.c[k][0] = b->R[4 * k];
        o->xf.c[k][1] = b->R[4 * k + 1];
        o->xf.c[k][2] = b->R[4 * k + 2];
    }
    memcpy(o->xf.t, b->org, 12);
}
/* the transform shape's child in the world: rotation columns (a c0 x + a c1 y) + a c2 z, translation the
 * same of the child's plus a's */
static void xf_mul(GskXf *o, const GskXf *a, const GskXf *c) {
    GskXf r;
    for (int k = 0; k < 4; k++) {
        const float *v = k < 3 ? c->c[k] : c->t;
        float *d = k < 3 ? r.c[k] : r.t;
        for (int j = 0; j < 4; j++) d[j] = (a->c[0][j] * v[0] + a->c[1][j] * v[1]) + a->c[2][j] * v[2];
    }
    for (int j = 0; j < 4; j++) r.t[j] += a->t[j];
    *o = r;
}
static void ga_free(Cons *c, Agent *a) { /* the agent's destructor: its points leave the manager */
    if (a->ga < 0) return;
    GskAgent *g = &g_ga[a->ga].ag;
    for (int i = 0; i < g->count; i++) {
        union {
            float f;
            uint32_t u;
        } w;
        w.f = g->m[i][7];
        cons_remove(c, (uint16_t)w.u);
    }
    g_ga[a->ga].used = 0;
    a->ga = -1;
}
static void agent_free(Cons *c, Agent *a) { /* any agent's destructor */
    if (a->ga >= 0) {
        ga_free(c, a);
        return;
    }
    if (a->ct >= 0) {
        GskMgr m = { c, mg_add, mg_rem, mg_out, NULL };
        hka_capsule_tri_free(&g_ct[a->ct].g, &m);
        g_ct[a->ct].used = 0;
        a->ct = -1;
        return;
    }
    if (a->bb >= 0) {
        GskMgr m = { c, mg_add, mg_rem, mg_out, NULL };
        hka_box_box_free(&g_bb[a->bb].m, &m);
        g_bb[a->bb].used = 0;
        a->bb = -1;
        return;
    }
    if (a->id != NOID) cons_remove(c, a->id);
    for (int k = 0; k < 2; k++)
        if (a->id2[k] != NOID) cons_remove(c, a->id2[k]);
    a->id = a->id2[0] = a->id2[1] = NOID;
}
/* one GSK agent's step for the shapes sa / sb in the motion states ba / bb; created on first use
 */
static void gsk_pair(Cons *c, int child, uint32_t feat, const GskShape *sa, const GskBody *ba, const GskShape *sb,
                     const GskBody *bb) {
    Agent *a = agent_get(c, child, feat, 1);
    if (!a) return;
    a->seen = 1;
    if (a->ga < 0) {
        int k = 0;
        while (k < MAXGA && g_ga[k].used) k++;
        PFC(HK_PF_SLOT, k + 1);
        if (k == MAXGA) return;
        g_ga[k].used = 1;
        a->ga = (int16_t)k;
        gsk_agent_init(&g_ga[k].ag, sa, sb, ba, bb);
    }
    static const GskInput in = { TOL, 1, 0.05f, 0.2f }; /* hkWorldCinfo defaults: the agent config */
    GskMgr m = { c, mg_add, mg_rem, mg_out, NULL };
    gsk_agent_process(&g_ga[a->ga].ag, sa, sb, ba, bb, &in, &m);
}
/* the specific convex agents (eagl_gsk.c hka_*, emulator-verified): SphereBox (4, 6) / flipped,
 * SphereCapsule (4, 7) / flipped, CapsCaps (7, 7); kind 0 / 1 / 2 */
static void hka_pair(Cons *c, int child, uint32_t feat, int kind, int flip, const GskShape *sa, const GskBody *ba,
                     const GskShape *sb, const GskBody *bb) {
    Agent *a = agent_get(c, child, feat, 1);
    if (!a) return;
    a->seen = 1;
    GskMgr m = { c, mg_add, mg_rem, mg_out, NULL };
    if (kind == 0)
        hka_sphere_box(&a->id, sa, ba, sb, bb, TOL, flip, &m);
    else if (kind == 1)
        hka_sphere_capsule(&a->id, sa, ba, sb, bb, TOL, flip, &m);
    else {
        uint16_t ids[3] = { a->id, a->id2[0], a->id2[1] };
        hka_capsule_capsule(ids, sa, ba, sb, bb, TOL, &m);
        a->id = ids[0];
        a->id2[0] = ids[1];
        a->id2[1] = ids[2];
    }
}
/* the BoxBox agent (eagl_gsk.c hka_box_box, emulator-verified) for two thick boxes */
static void bb_pair(Cons *c, int child, uint32_t feat, const GskShape *sa, const GskBody *ba, const GskShape *sb,
                    const GskBody *bb) {
    Agent *a = agent_get(c, child, feat, 1);
    if (!a) return;
    a->seen = 1;
    if (a->bb < 0) {
        int k = 0;
        while (k < MAXBB && g_bb[k].used) k++;
        PFC(HK_PF_SLOT, k + 1);
        if (k == MAXBB) return;
        memset(&g_bb[k].m, 0, sizeof(g_bb[k].m));
        g_bb[k].used = 1;
        a->bb = (int16_t)k;
    }
    GskOutPt tmp[16];
    GskOut lo = { tmp, 0, 16 };
    GskMgr m = { c, mg_add, mg_rem, mg_out, c == g_outc ? &g_out : &lo };
    hka_box_box(&g_bb[a->bb].m, sa, ba, sb, bb, TOL, &m);
    for (int i = 0; i < lo.n; i++) cons_put(c, tmp[i].pos, tmp[i].n, tmp[i].id);
}
/* the dump object's list children as GSK shapes: the spheres (hkTransformShape) and the box (radius 0) */
static void dump_box_shape(const Body *b, GskShape *o) {
    memset(o, 0, sizeof(*o));
    o->type = GSK_BOX;
    o->radius = 0.0f;
    memcpy(o->v[0], b->half, 12);
    o->v[0][3] = fminf(fminf(b->half[0], b->half[1]), b->half[2]);
}
static void sphere_shape(float r, GskShape *o) {
    memset(o, 0, sizeof(*o));
    o->type = GSK_SPHERE;
    o->radius = r;
}
static void capsule_shape(const Body *b, GskShape *o) {
    memset(o, 0, sizeof(*o));
    o->type = GSK_CAPSULE;
    o->radius = b->cr;
    memcpy(o->v[0], b->ca, 12);
    memcpy(o->v[1], b->cb, 12);
    o->v[0][3] = o->v[1][3] = b->cr;
}
static void translate_xf(const GskXf *a, const float *t, GskXf *o) { /* a x (identity, t) */
    GskXf c;
    memset(&c, 0, sizeof(c));
    c.c[0][0] = c.c[1][1] = c.c[2][2] = 1.0f;
    memcpy(c.t, t, 12);
    xf_mul(o, a, &c);
}

static void capsule_world(const Body *b, float a[3], float e[3]) {
    rotate(b->R, b->ca, a);
    rotate(b->R, b->cb, e);
    for (int k = 0; k < 3; k++) {
        a[k] += b->org[k];
        e[k] += b->org[k];
    }
}
/* the capsule against a triangle: Havok's CapsuleTriangle agent (eagl_gsk.c hka_capsule_tri = "TtCapsuleTri",
 * emulator-verified), one per triangle key, created by the BvTree agent through the dispatcher's (7,
 * 5) entry (the triangle's data from its vertices); its three points (agent +0xc) leave with it */
static void capsule_tri_kid(Cons *c, int child, uint32_t t, const GskShape *cap, const GskBody *bc, const float v[3][3],
                            float rt);
static void capsule_tri(Cons *c, uint32_t t, const Body *b, const float v[3][3], float rt) {
    GskShape cap;
    capsule_shape(b, &cap);
    GskBody bc;
    gbody(b, &bc);
    capsule_tri_kid(c, 0, t, &cap, &bc, v, rt);
}
/* the same for child `child` of a list (a dynamic part's capsule child: one agent per (child, triangle)) */
static void capsule_tri_kid(Cons *c, int child, uint32_t t, const GskShape *cap, const GskBody *bc, const float v[3][3],
                            float rt) {
    Agent *a = agent_get(c, child, t, 1);
    if (!a) return;
    a->seen = 1;
    GskShape tri;
    memset(&tri, 0, sizeof(tri));
    tri.type = GSK_TRIANGLE;
    tri.radius = rt;
    for (int k = 0; k < 3; k++) memcpy(tri.v[k], v[k], 12);
    if (a->ct < 0) {
        int k = 0;
        while (k < MAXCT && g_ct[k].used) k++;
        PFC(HK_PF_SLOT, k + 1);
        if (k == MAXCT) return;
        g_ct[k].used = 1;
        a->ct = (int16_t)k;
        hka_capsule_tri_init(&g_ct[k].g, &tri);
    }
    GskBody fixed;
    gbody(NULL, &fixed);
    GskMgr m = { c, mg_add, mg_rem, mg_out, NULL };
    hka_capsule_tri(&g_ct[a->ct].g, cap, bc, &tri, &fixed, TOL, 0, &m);
}

static void body_world_spheres(const Body *b, float out[4][3]) {
    for (int s = 0; s < b->nsph; s++) {
        rotate(b->R, b->sph[s], out[s]);
        for (int k = 0; k < 3; k++) out[s][k] += b->org[k];
    }
}
static void body_aabb(Body *b);
/* GERA: a resting body's AABB is made at most once per step (the pair loops asked for it once per pair; its frame does
 * not change within the collide stage, so the box is the same) */
static uint32_t g_agen, g_aabb_gen[MAXB];
static void body_aabb_once(int i) {
    if (g_aabb_gen[i] != g_agen) {
        g_aabb_gen[i] = g_agen;
        body_aabb(&g_b[i]);
    }
}
static void body_aabb(Body *b) {
    if (b->kind == 3) {
        keyed_aabb(b);
        return;
    }
    if (b->kind == 1) {
        float a[3], e[3];
        capsule_world(b, a, e);
        for (int k = 0; k < 3; k++) {
            b->bmin[k] = fminf(a[k], e[k]) - b->cr;
            b->bmax[k] = fmaxf(a[k], e[k]) + b->cr;
        }
        bpk_sync_b(b);
        return;
    }
    float sp[4][3];
    body_world_spheres(b, sp);
    for (int a = 0; a < 3; a++) {
        float e = fabsf(b->R[a]) * b->half[0] + fabsf(b->R[4 + a]) * b->half[1] + fabsf(b->R[8 + a]) * b->half[2];
        b->bmin[a] = b->org[a] - e;
        b->bmax[a] = b->org[a] + e;
        for (int s = 0; s < b->nsph; s++) {
            b->bmin[a] = fminf(b->bmin[a], sp[s][a] - b->srad);
            b->bmax[a] = fmaxf(b->bmax[a], sp[s][a] + b->srad);
        }
    }
    bpk_sync_b(b);
}

/* the body against the static triangles: the BvTree agent queries the MOPP with the body's
 * AABB grown by 1.5 x the tolerance and keeps one child agent per triangle key (sorted); per triangle the list agent
 * runs the five children (GERA: this nesting order, and one constraint per fixed body = per .cdb section) */
static uint32_t g_q[4096];
static int g_nq;
static void q_add(void *ctx, uint32_t key) {
    (void)ctx;
    if (g_nq < (int)(sizeof(g_q) / 4)) g_q[g_nq++] = key;
}
static void query_tris(const float *lo, const float *hi) {
    g_nq = 0;
    PMH("world: query the static triangles (MOPP)");
    coll_visit_static_keys(g_cw, lo, hi, q_add, NULL);
    PFC(HK_PF_QSTATIC, g_nq);
    /* GERA: not the moving triangles (the animated objects' GERA triangles for the character proxies): collide_static
     * skips every such key, so the query leaves them out (they came after the static keys: the static ones, their
     * order and the 4096 cap's cut are the same) */
#ifdef GERA_PROF
    if (coll_prof_slow) {
        PMH("world: query the moving triangles (A/B old)");
        PFC(HK_PF_DYN, g_cw->ndyn);
        coll_visit_dyn_keys(g_cw, lo, hi, q_add, NULL);
    }
#endif
    PMH("world: sort the keys");
    /* the fixed bodies' keys sorted; the moving ones after, in order */
    qsort(g_q, (size_t)g_nq, 4, cmp_u32);
}
static void collide_static(int bi) {
    Body *b = &g_b[bi];
    float lo[3], hi[3];
    for (int a = 0; a < 3; a++) {
        lo[a] = b->bmin[a] - 1.5f * TOL;
        hi[a] = b->bmax[a] + 1.5f * TOL;
    }
    query_tris(lo, hi);
    PFC(HK_PF_STATIC, 1);
    PFC(HK_PF_TRIS, g_nq);
#ifdef GERA_WD
    eagl_wd_hk_nq = g_nq;
#endif
    float sp[4][3];
    body_world_spheres(b, sp);
    GskShape box;
    dump_box_shape(b, &box);
    GskBody ba, fixed;
    gbody(b, &ba);
    gbody(NULL, &fixed);
    static Kids pk;
    pk.n = 0;
    if (b->kind == 3) kids_of(b, &pk);
#ifdef GERA_PROF
    /* every 8th body: each triangle's parts timed (the marks cost) */
    static unsigned pf_n;
    int pf_s = (++pf_n & 7) == 0;
#define PMS(l)                                                                                                         \
    do {                                                                                                               \
        if (pf_s) PMH(l);                                                                                              \
    } while (0)
#else
#define PMS(l) ((void)0)
#endif
    PMH(pf_s ? "world*: the triangles' skip tests (1 in 8 bodies)" : "world: the triangles (lookups and narrowphase)");
    for (int i = 0; i < g_nq; i++) {
        uint32_t t = g_q[i];
        /* the placed objects' boxes are their keyframed bodies here (collide_keyed); GERA's triangles of them stay
         * for the character proxies */
        if ((t & COLL_DYN) || tri_body(t) == 0xfffffffeu) continue;
        if (!coll_filter(b->layer, tri_type(t))) continue; /* the gun's layer 0; the ragdoll's 0x2c .. 0x30 */
        PMS("world*: cons_find (1 in 8 bodies)");
        Cons *c = cons_find(bi, -1, (int)tri_body(t), 1);
        if (!c) continue;
        const float *o = tri_ptr(t);
        float v[3][3];
        memcpy(v, o, 36);
        float rt = tri_radius(t);
        if (b->kind == 1) {
            PMS("world*: capsule-triangle agent (1 in 8 bodies)");
            capsule_tri(c, t, b, v, rt);
            PMS("world*: the triangles' skip tests (1 in 8 bodies)");
            continue;
        }
        if (b->kind == 3) { /* a dynamic part: the list agent runs each child */
            GskShape tri;
            memset(&tri, 0, sizeof(tri));
            tri.type = GSK_TRIANGLE;
            tri.radius = rt;
            for (int k = 0; k < 3; k++) memcpy(tri.v[k], v[k], 12);
            for (int j = 0; j < pk.n; j++) {
                if (pk.kind[j] == 0)
                    sphere_tri(c, j, t, pk.a[j], pk.sh[j].radius, v, rt);
                else if (pk.kind[j] == 1)
                    capsule_tri_kid(c, j, t, &pk.sh[j], &pk.bd[j], v, rt);
                else
                    gsk_pair(c, j, t, &pk.sh[j], &pk.bd[j], &tri, &fixed);
            }
            continue;
        }
        PMS("world*: sphere-triangle agents (1 in 8 bodies)");
        for (int s = 0; s < b->nsph; s++) sphere_tri(c, s, t, sp[s], b->srad, v, rt);
        PMS("world*: box-triangle GSK agent (1 in 8 bodies)");
        GskShape tri;
        memset(&tri, 0, sizeof(tri));
        tri.type = GSK_TRIANGLE;
        tri.radius = rt;
        for (int k = 0; k < 3; k++) memcpy(tri.v[k], v[k], 12);
        gsk_pair(c, 4, t, &box, &ba, &tri, &fixed); /* the box child: the GSK agent */
        PMS("world*: the triangles' skip tests (1 in 8 bodies)");
    }
#undef PMS
    PMH("world: agents of triangles that left");
    /* triangles that left the query: their agents go (merges the sorted keys), with their points */
    for (int i = g_chead[bi]; i; i = g_cnext[i - 1]) {
        Cons *c = &g_c[i - 1];
        if (!c->used || c->a != bi || c->b >= 0) continue;
        for (int k = 0; k < c->nag;) {
            if (!c->ag[k].seen) {
                agent_free(c, &c->ag[k]);
                c->ag[k] = c->ag[--c->nag];
                continue;
            }
            c->ag[k].seen = 0;
            k++;
        }
    }
}
/* body against body. The list agents (for B a list, for A) keep one child agent per pair
 * of children, B's children outside and A's inside; the leaves: sphere-sphere (family: normal from B's centre
 * to A's, the point on B's surface), the GSK agent for every pair with a box or between a capsule and a box.
 * sphere-box, sphere-capsule, capsule-capsule (hka_pair) and box-box (bb_pair; thin boxes the GSK agent, as
 * picks) have agents of their own. */
static void pair_drop(int ia, int ib) {
    Cons *c = cons_find(ia, ib, -1, 0);
    if (c) cons_free(c);
}
/* the point of a sphere / capsule axis pair: normal from B's point to A's, the point on B's surface */
static void pair_point(Cons *c, int child, uint32_t feat, const float *pa, float ra, const float *pb, float rb) {
    float d[3] = { pa[0] - pb[0], pa[1] - pb[1], pa[2] - pb[2] }, l2 = dot3(d, d), rs = ra + rb;
    int in = l2 < (rs + TOL) * (rs + TOL);
    float n[4] = { 1, 0, 0, 0 }, pos[4] = { 0, 0, 0, 0 }, dist = 0;
    if (in) {
        if (l2 > 0.0f) {
            float il = 1.0f / sqrtf(l2);
            for (int k = 0; k < 3; k++) n[k] = d[k] * il;
            dist = l2 * il;
        }
        for (int k = 0; k < 3; k++) pos[k] = pb[k] + rb * n[k];
        pos[3] = dist - rs;
    }
    agent_result(c, child, feat, in, pos, n);
}
/* a body's children for the pair agents: the shapes, their motion states (the transform shape's child composed with
 * the body), sphere centres / capsule axes in the world */
static void kids_of(const Body *b, Kids *k) {
    GskBody base;
    gbody(b, &base);
    k->n = 0;
    if (b->kind == 3) { /* a dynamic part: its list's children */
        for (int j = 0; j < b->nkid && k->n < MAXKIDS; j++, k->n++)
            kid_world(b, &base, j, &k->sh[k->n], &k->bd[k->n], k->a[k->n], k->e[k->n], &k->kind[k->n]);
        return;
    }
    if (b->kind == 1) {
        capsule_shape(b, &k->sh[0]);
        k->bd[0] = base;
        k->kind[0] = 1;
        capsule_world(b, k->a[0], k->e[0]);
        k->n = 1;
        return;
    }
    float sp[4][3];
    body_world_spheres(b, sp);
    for (int s = 0; s < b->nsph; s++, k->n++) {
        sphere_shape(b->srad, &k->sh[k->n]);
        k->bd[k->n] = base;
        translate_xf(&base.xf, b->sph[s], &k->bd[k->n].xf);
        memcpy(k->a[k->n], sp[s], 12);
        memcpy(k->e[k->n], sp[s], 12);
        k->kind[k->n] = 0;
    }
    dump_box_shape(b, &k->sh[k->n]);
    k->bd[k->n] = base;
    k->kind[k->n] = 2;
    k->n++;
}
/* one leaf pair: A's child i (sa, ka) against B's child j (sb, kb) */
static void leaf_pair(Cons *c, int i, int ki, const GskShape *sa, const GskBody *ba, const float *a0, const float *a1,
                      int j, int kj, const GskShape *sb, const GskBody *bb, const float *b0, const float *b1) {
    (void)a1;
    (void)b1;
    uint32_t feat = 0x10000u | (uint32_t)j;
    if (ki == 0 && kj == 0) {
        pair_point(c, i, feat, a0, sa->radius, b0, sb->radius);
        return;
    } /* SphereSphere */
    if (ki == 0 && kj == 2) {
        hka_pair(c, i, feat, 0, 0, sa, ba, sb, bb);
        return;
    } /* SphereBox */
    if (ki == 2 && kj == 0) {
        hka_pair(c, i, feat, 0, 1, sb, bb, sa, ba);
        return;
    }
    if (ki == 0 && kj == 1) {
        hka_pair(c, i, feat, 1, 0, sa, ba, sb, bb);
        return;
    } /* SphereCapsule */
    if (ki == 1 && kj == 0) {
        hka_pair(c, i, feat, 1, 1, sb, bb, sa, ba);
        return;
    }
    if (ki == 1 && kj == 1) {
        hka_pair(c, i, feat, 2, 0, sa, ba, sb, bb);
        return;
    } /* CapsCaps */
    /* BoxBox */
    if (ki == 2 && kj == 2 && hka_box_box_fits(sa, sb, TOL)) {
        bb_pair(c, i, feat, sa, ba, sb, bb);
        return;
    }
    gsk_pair(c, i, feat, sa, ba, sb, bb); /* capsule-box, thin boxes: the GSK agent */
}
/* tol / 2 each */
static int aabb_apart(const float *amn, const float *amx, const float *bmn, const float *bmx) {
    for (int a = 0; a < 3; a++)
        if (amx[a] + TOL * 0.5f < bmn[a] - TOL * 0.5f || bmx[a] + TOL * 0.5f < amn[a] - TOL * 0.5f) return 1;
    return 0;
}
static void collide_pair(int ia, int ib) {
    Body *A = &g_b[ia], *B = &g_b[ib];
    if (!coll_filter(A->layer, B->layer)) {
        pair_drop(ia, ib);
        return;
    } /* (a ragdoll's parts never pair) */
    if (aabb_apart(A->bmin, A->bmax, B->bmin, B->bmax)) {
        pair_drop(ia, ib);
        return;
    }
    Cons *c = cons_find(ia, ib, -1, 1);
    if (!c) return;
    Kids ka, kb;
    kids_of(A, &ka);
    kids_of(B, &kb);
    PFC(HK_PF_PAIRS, 1);
    PFC(HK_PF_LEAVES, ka.n * kb.n);
    out_begin(c);
    for (int j = 0; j < kb.n; j++)
        for (int i = 0; i < ka.n; i++)
            leaf_pair(c, i, ka.kind[i], &ka.sh[i], &ka.bd[i], ka.a[i], ka.e[i], j, kb.kind[j], &kb.sh[j], &kb.bd[j],
                      kb.a[j], kb.e[j]);
    out_flush(c);
    if (c->np && (!A->active || !B->active)) A->active = B->active = 1; /* an active body touching wakes the other */
}

/* ------------------------------------------------------------------ the placed objects' collision parts */
/* a keyed body's children in the world: the transform shape's child and its bounds */
static void kid_update(const Body *b) {
    GskBody base;
    gbody(b, &base);
    for (int k = 0; k < b->nkid; k++) {
        Kid *d = &g_kid[b->kid0 + k];
        GskXf w;
        xf_mul(&w, &base.xf, &d->xf);
        float e[3];
        if (d->sh.type == GSK_BOX) {
            for (int a = 0; a < 3; a++)
                e[a] = fabsf(w.c[0][a]) * d->sh.v[0][0] + fabsf(w.c[1][a]) * d->sh.v[0][1] +
                       fabsf(w.c[2][a]) * d->sh.v[0][2];
            for (int a = 0; a < 3; a++) {
                d->bmin[a] = w.t[a] - e[a];
                d->bmax[a] = w.t[a] + e[a];
            }
        } else if (d->sh.type == GSK_CAPSULE) {
            float p[4], q[4];
            for (int a = 0; a < 3; a++) {
                p[a] = (w.c[0][a] * d->sh.v[0][0] + w.c[1][a] * d->sh.v[0][1]) + (w.c[2][a] * d->sh.v[0][2] + w.t[a]);
                q[a] = (w.c[0][a] * d->sh.v[1][0] + w.c[1][a] * d->sh.v[1][1]) + (w.c[2][a] * d->sh.v[1][2] + w.t[a]);
                d->bmin[a] = fminf(p[a], q[a]) - d->sh.radius;
                d->bmax[a] = fmaxf(p[a], q[a]) + d->sh.radius;
            }
        } else {
            for (int a = 0; a < 3; a++) {
                d->bmin[a] = w.t[a] - d->sh.radius;
                d->bmax[a] = w.t[a] + d->sh.radius;
            }
        }
    }
}
/* a part's child j in the world: its shape, motion state (the body's composed with the transform shape's), the sphere
 * centre / the capsule's axis ends, the kind for the pair agents (0 sphere, 1 capsule, 2 box) */
static void kid_world(const Body *b, const GskBody *base, int j, GskShape *sh, GskBody *bd, float a[3], float e[3],
                      int *kind) {
    const Kid *d = &g_kid[b->kid0 + j];
    *sh = d->sh;
    *bd = *base;
    xf_mul(&bd->xf, &base->xf, &d->xf);
    *kind = d->sh.type == GSK_BOX ? 2 : d->sh.type == GSK_CAPSULE ? 1 : 0;
    if (*kind == 1) {
        for (int k = 0; k < 3; k++) {
            a[k] = (bd->xf.c[0][k] * d->sh.v[0][0] + bd->xf.c[1][k] * d->sh.v[0][1]) +
                   (bd->xf.c[2][k] * d->sh.v[0][2] + bd->xf.t[k]);
            e[k] = (bd->xf.c[0][k] * d->sh.v[1][0] + bd->xf.c[1][k] * d->sh.v[1][1]) +
                   (bd->xf.c[2][k] * d->sh.v[1][2] + bd->xf.t[k]);
        }
    } else {
        memcpy(a, bd->xf.t, 12);
        memcpy(e, bd->xf.t, 12);
    }
}
static void keyed_aabb(Body *b) {
    kid_update(b);
    for (int a = 0; a < 3; a++) {
        b->bmin[a] = FLT_MAX;
        b->bmax[a] = -FLT_MAX;
    }
    for (int k = 0; k < b->nkid; k++) {
        const Kid *d = &g_kid[b->kid0 + k];
        for (int a = 0; a < 3; a++) {
            b->bmin[a] = fminf(b->bmin[a], d->bmin[a]);
            b->bmax[a] = fmaxf(b->bmax[a], d->bmax[a]);
        }
    }
    bpk_sync_b(b);
}
/* the dynamic body ia against the keyframed body ib: one constraint per pair (B the part, whose children are B's in
 * the list agent), the children's agents for B's children near A. GERA: a child pair's agent only exists while
 * their bounds (grown by the tolerance) meet; Havok's list agent keeps all of them for the bodies' pair. */
static void collide_keyed(int ia, int ib) {
    Body *A = &g_b[ia], *B = &g_b[ib];
    if (!coll_filter(A->layer, B->layer) || aabb_apart(A->bmin, A->bmax, B->bmin, B->bmax)) {
        SPF_N(HK_SPF_KEY_OUT, 1);
        pair_drop(ia, ib);
        return;
    }
    Cons *c = cons_find(ia, ib, -1, 1);
    if (!c) return;
    Kids ka;
    kids_of(A, &ka);
    PFC(HK_PF_KEYED, 1);
    PFC(HK_PF_KIDS, B->nkid);
    GskBody base;
    gbody(B, &base);
    out_begin(c);
    for (int j = 0; j < B->nkid; j++) {
        const Kid *d = &g_kid[B->kid0 + j];
        if (aabb_apart(A->bmin, A->bmax, d->bmin, d->bmax)) continue;
        GskBody bj = base;
        xf_mul(&bj.xf, &base.xf, &d->xf);
        int kj = d->sh.type == GSK_BOX ? 2 : d->sh.type == GSK_CAPSULE ? 1 : 0;
        float b0[3], b1[3];
        if (kj == 1) {
            for (int a = 0; a < 3; a++) {
                b0[a] = (bj.xf.c[0][a] * d->sh.v[0][0] + bj.xf.c[1][a] * d->sh.v[0][1]) +
                        (bj.xf.c[2][a] * d->sh.v[0][2] + bj.xf.t[a]);
                b1[a] = (bj.xf.c[0][a] * d->sh.v[1][0] + bj.xf.c[1][a] * d->sh.v[1][1]) +
                        (bj.xf.c[2][a] * d->sh.v[1][2] + bj.xf.t[a]);
            }
        } else {
            memcpy(b0, bj.xf.t, 12);
            memcpy(b1, bj.xf.t, 12);
        }
        for (int i = 0; i < ka.n; i++)
            leaf_pair(c, i, ka.kind[i], &ka.sh[i], &ka.bd[i], ka.a[i], ka.e[i], j, kj, &d->sh, &bj, b0, b1);
    }
    out_flush(c);
    for (int k = 0; k < c->nag;) { /* child pairs that came apart: their agents go */
        if (!c->ag[k].seen) {
            agent_free(c, &c->ag[k]);
            c->ag[k] = c->ag[--c->nag];
            continue;
        }
        c->ag[k].seen = 0;
        k++;
    }
    if (c->np && B->moving && !A->active) A->active = 1; /* a moving part wakes what it touches */
}

/* the rotation of a quaternion (x87: in double) */
static void quat_cols(const float *q, GskXf *o) {
    double x = q[0], y = q[1], z = q[2], w = q[3], x2 = x + x, y2 = y + y, z2 = z + z, xx = x2 * x;
    memset(o->c, 0, sizeof(o->c));
    o->c[0][0] = (float)(1.0 - (z2 * z + y2 * y));
    o->c[0][1] = (float)(y2 * x + z2 * w);
    o->c[0][2] = (float)(z2 * x - y2 * w);
    o->c[1][0] = (float)(y2 * x - z2 * w);
    o->c[1][1] = (float)(1.0 - (z2 * z + xx));
    o->c[1][2] = (float)(x2 * w + z2 * y);
    o->c[2][0] = (float)(y2 * w + z2 * x);
    o->c[2][1] = (float)(z2 * y - x2 * w);
    o->c[2][2] = (float)(1.0 - (y2 * y + xx));
}
/* a collision part's list shape from its .mcd (header: the box, capsule, sphere and
 * convex-vertices lists; the game rejects the last), each child an hkTransformShape (the normalised
 * quaternion, translation the record's centre less the body's reference point, 0 here); mass 50 by the shapes'
 * volumes, restitution 0.3, friction 0.5; then keyframed with the object's filter */
/* ---- hkInertiaTensorComputer as the game runs it: mass properties of a
 * list of transform-shape children by volume (density 1), then scaled to the mass. An element: volume, mass, centre
 * of mass in its frame, inertia about it (rows), its frame (rotation columns c, translation t). Float throughout. */
typedef struct {
    float vol, mass, com[3], I[9], c[3][3], t[3];
} MPE;
static void mpe_init(MPE *e) {
    memset(e, 0, sizeof(*e));
    e->c[0][0] = e->c[1][1] = e->c[2][2] = 1.0f;
}
static void mp_rot_inertia(const float c[3][3], const float I[9], float O[9]) { /* R I R^T */
    float T[9];
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 3; k++)
            T[r * 3 + k] = c[0][r] * I[0 * 3 + k] + c[1][r] * I[1 * 3 + k] + c[2][r] * I[2 * 3 + k];
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 3; k++)
            O[r * 3 + k] = T[r * 3 + 0] * c[0][k] + T[r * 3 + 1] * c[1][k] + T[r * 3 + 2] * c[2][k];
}
static void mp_shift(const float d[3], float m, float I[9], float sign) { /* (+) / (-) */
    I[0] = sign * ((d[2] * d[2] + d[1] * d[1]) * m) + I[0];
    I[4] = sign * ((d[2] * d[2] + d[0] * d[0]) * m) + I[4];
    I[8] = sign * ((d[1] * d[1] + d[0] * d[0]) * m) + I[8];
    float x = I[1] - sign * (m * d[0] * d[1]);
    I[1] = I[3] = x;
    x = I[5] - sign * (m * d[2] * d[1]);
    I[5] = I[7] = x;
    x = I[2] - sign * (m * d[0] * d[2]);
    I[2] = I[6] = x;
}
static int mp_combine(const MPE *e, int n, MPE *out) { /* into out's frame (identity) */
    float m = 0.0f, v = 0.0f, acc[3] = { 0, 0, 0 }, wc[8][3];
    for (int i = 0; i < n; i++) {
        for (int a = 0; a < 3; a++)
            wc[i][a] = e[i].c[0][a] * e[i].com[0] + e[i].c[1][a] * e[i].com[1] + e[i].c[2][a] * e[i].com[2] + e[i].t[a];
        m += e[i].mass;
        v += e[i].vol;
        for (int a = 0; a < 3; a++) acc[a] += e[i].mass * wc[i][a];
    }
    if (!(0.0f <= m) || m == 0.0f) return 1; /* (a mass of 0 or less fails) */
    MPE o;
    mpe_init(&o);
    float im = 1.0f / m;
    o.vol = v;
    o.mass = m;
    for (int a = 0; a < 3; a++) o.com[a] = im * acc[a];
    for (int i = 0; i < n; i++) {
        float Ii[9];
        mp_rot_inertia(e[i].c, e[i].I, Ii);
        float d[3] = { wc[i][0] - o.com[0], wc[i][1] - o.com[1], wc[i][2] - o.com[2] };
        mp_shift(d, e[i].mass, Ii, 1.0f);
        for (int k = 0; k < 9; k++) o.I[k] += Ii[k];
    }
    *out = o;
    return 0;
}
static void mp_sphere(float r, float m, MPE *e) {
    mpe_init(e);
    float i = m * r * r * 0.4f;
    e->I[0] = e->I[4] = e->I[8] = i;
    e->mass = m;
    e->vol = r * r * r * 4.18879032f;
}
static void mp_box(const float h[3], float m, MPE *e) { /* half extents */
    mpe_init(e);
    float k = m * 0.333333343f;
    e->I[0] = (h[1] * h[1] + h[2] * h[2]) * k;
    e->I[4] = (h[0] * h[0] + h[2] * h[2]) * k;
    e->I[8] = (h[0] * h[0] + h[1] * h[1]) * k;
    e->mass = m;
    e->vol = h[2] * h[1] * h[0] * 8.0f;
}
/* a capsule from a to b, radius r: a cylinder and two half-mass spheres whose inertia is moved to the
 * hemispheres' centroids (0.375 r out), the mass split by volume; in the frame that takes z onto the axis */
static void mp_capsule(const float a[3], const float b[3], float r, float m, MPE *out) {
    float d[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] };
    float L = sqrtf(d[2] * d[2] + d[1] * d[1] + d[0] * d[0]);
    float R[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } }; /* columns */
    if (0.0f < L) {
        float n2 = d[2] * d[2] + (d[1] * d[1] + d[0] * d[0]), y = 1.0f / sqrtf(n2);
        y = y * 0.5f * (3.0f - n2 * y * y); /* (rsqrtss and a Newton step) */
        float u[3] = { y * d[0], y * d[1], y * d[2] };
        if (fabsf(u[2] * 1.0f + u[1] * 0.0f + u[0] * 0.0f) < 0.99998999f) { /* z x u, acos(u.z) */
            float ax[3] = { u[2] * 0.0f - u[1] * 1.0f, u[0] * 1.0f - u[2] * 0.0f, u[1] * 0.0f - u[0] * 0.0f };
            float il = 1.0f / sqrtf(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
            for (int k = 0; k < 3; k++) ax[k] *= il;
            float ang = acosf(u[2]), s = sinf(ang), c = cosf(ang), t1 = 1.0f - c;
            for (int col = 0; col < 3; col++)
                for (int row = 0; row < 3; row++) /* Rodrigues */
                    R[col][row] = (row == col ? c : 0.0f) + t1 * ax[row] * ax[col] +
                                  s * (row == (col + 1) % 3   ? ax[(col + 2) % 3]
                                       : row == (col + 2) % 3 ? -ax[(col + 1) % 3]
                                                              : 0.0f);
        }
    }
    float r2 = r * r, vs = r2 * r * 4.18879032f, vc = L * r * r * 3.14159274f, f = 1.0f / (vc + vs);
    float ms = vs * f * m, mc = f * vc * m;
    float cen[3] = { (a[0] + b[0]) * 0.5f, (a[1] + b[1]) * 0.5f, (a[2] + b[2]) * 0.5f };
    MPE e[3];
    mpe_init(&e[0]); /* the cylinder */
    e[0].vol = vc;
    e[0].mass = mc;
    float perp = r2 * 0.25f + L * L * 0.25f * 0.333333343f;
    e[0].I[0] = perp * mc;
    e[0].I[4] = perp * mc;
    e[0].I[8] = r2 * 0.5f * mc;
    memcpy(e[0].c, R, sizeof(R));
    memcpy(e[0].t, cen, 12);
    for (int h = 0; h < 2; h++) { /* the hemispheres */
        MPE *q = &e[1 + h];
        mp_sphere(r, ms, q);
        for (int k = 0; k < 9; k++) q->I[k] *= 0.5f;
        float off[3] = { 0.0f, 0.0f, r * (h ? -0.375f : 0.375f) };
        float hm = ms * 0.5f;
        mp_shift(off, hm, q->I, -1.0f);
        q->vol = vs * 0.5f;
        q->mass = hm;
        memcpy(q->com, off, 12);
        float z = h ? -(L * 0.5f) : L * 0.5f;
        memcpy(q->c, R, sizeof(R));
        for (int k = 0; k < 3; k++) q->t[k] = R[2][k] * z + cen[k];
    }
    if (mp_combine(e, 3, out)) mpe_init(out);
}
/* for a part: each child as does it (its mass properties at mass 1, scaled by its
 * volume: mass = volume), combined into the sum child by child; then scaled to the mass. The box motion takes the
 * inertia's diagonal and the centre of mass. 0 when the list has no volume. */
static int part_mass_props(const Kid *kids, int n, float mass, float com[3], float inv[4]) {
    MPE acc;
    mpe_init(&acc);
    for (int j = 0; j < n; j++) {
        const Kid *d = &kids[j];
        MPE e;
        if (d->sh.type == GSK_BOX) {
            float h[3] = { d->sh.v[0][0], d->sh.v[0][1], d->sh.v[0][2] };
            mp_box(h, 1.0f, &e);
        } else if (d->sh.type == GSK_CAPSULE)
            mp_capsule(d->sh.v[0], d->sh.v[1], d->sh.radius, 1.0f, &e);
        else
            mp_sphere(d->sh.radius, 1.0f, &e);
        if (e.vol == 0.0f) continue;
        float v = e.vol;
        e.mass *= v;
        for (int k = 0; k < 9; k++) e.I[k] *= v;
        for (int c = 0; c < 3; c++)
            for (int r = 0; r < 3; r++) e.c[c][r] = d->xf.c[c][r]; /* the transform shape's */
        memcpy(e.t, d->xf.t, 12);
        MPE pair[2] = { acc, e }, out;
        if (!mp_combine(pair, 2, &out)) acc = out;
    }
    if (acc.vol == 0.0f) return 0;
    float k = mass / acc.vol;
    acc.mass *= k;
    for (int i = 0; i < 9; i++) acc.I[i] *= k;
    memcpy(com, acc.com, 12);
    inv[0] = 1.0f / acc.I[0];
    inv[1] = 1.0f / acc.I[4];
    inv[2] = 1.0f / acc.I[8];
    inv[3] = mass > 0.0f ? 1.0f / mass : 0.0f; /* (setMass: 1 / m) */
    return 1;
}
/* GERA: the children of the bodies removed since go out of the pool: the live bodies' blocks (and the one being made,
 * cur, the last) moved down in their order. Only run when the pool is full: every object made again (a level restart, a
 * spawner) takes new entries, and without it the objects made after a few restarts had no body.
 * Nothing else holds a child's index or address. */
static void kids_compact(int cur) {
    static int16_t own[MAXKID];
    memset(own, 0xff, sizeof(own));
    for (int i = 0; i < NB; i++)
        if ((g_b[i].used || i == cur) && g_b[i].nkid) own[g_b[i].kid0] = (int16_t)i;
    int n = 0;
    for (int k = 0; k < g_nkid;) {
        if (own[k] < 0) {
            k++;
            continue;
        }
        Body *b = &g_b[own[k]];
        if (n != k) memmove(&g_kid[n], &g_kid[k], (size_t)b->nkid * sizeof(Kid));
        b->kid0 = n;
        n += b->nkid;
        k += b->nkid;
    }
    if (!g_b[cur].nkid) g_b[cur].kid0 = n;
    g_nkid = n;
}
int hk_keyed_body_create(const float M[16], const uint8_t *mcd, uint32_t size, uint32_t layer) {
    if (!mcd || size < 0x10) return -1;
    int id = -1;
    for (int i = MAXB; i < NB; i++)
        if (!g_b[i].used) {
            id = i;
            break;
        }
    if (id < 0) return -1;
    Body *b = &g_b[id];
    memset(b, 0, sizeof(*b));
    b->kid0 = g_nkid;
    float csum[3] = { 0, 0, 0 }, vol = 0.0f;
    static const uint32_t NEXT[3] = { 0x28, 0x24, 0x20 };
    for (int l = 0; l < 3; l++) {
        for (uint32_t p = rd32(mcd + 4 * l), guard = 0; p && p + NEXT[l] + 4 <= size && guard < 256; guard++) {
            if (g_nkid >= MAXKID) kids_compact(id);
            if (g_nkid >= MAXKID) break;
            /* (a sphere record is 0x24 bytes: 1_41 ends a file with one) */
            float r[10] = { 0 };
            memcpy(r, mcd + p, size - p < 40 ? size - p : 40);
            Kid *d = &g_kid[g_nkid++];
            memset(d, 0, sizeof(*d));
            float q[4] = { r[3], r[4], r[5], r[6] }, n = (q[0] * q[0] + q[2] * q[2]) + (q[1] * q[1] + q[3] * q[3]);
            float is = n > 0.0f ? 1.0f / sqrtf(n) : 1.0f;
            for (int k = 0; k < 4; k++) q[k] *= is;
            quat_cols(q, &d->xf);
            d->xf.t[0] = r[0];
            d->xf.t[1] = r[1];
            d->xf.t[2] = r[2];
            float v;
            if (l == 0) { /* half extents (s1c, s24, s20) / 2, radius 0 */
                d->sh.type = GSK_BOX;
                d->sh.v[0][0] = r[7] * 0.5f;
                d->sh.v[0][1] = r[9] * 0.5f;
                d->sh.v[0][2] = r[8] * 0.5f;
                d->sh.v[0][3] = fminf(fminf(d->sh.v[0][1], d->sh.v[0][0]), d->sh.v[0][2]);
                v = 8.0f * d->sh.v[0][0] * d->sh.v[0][1] * d->sh.v[0][2];
            } else if (l == 1) { /* (0, 0, h) to (0, 0, -h), h = (s20 - 2 r) / 2 */
                float rad = r[7], h = (r[8] - rad * 2.0f) * 0.5f;
                d->sh.type = GSK_CAPSULE;
                d->sh.radius = rad;
                d->sh.v[0][2] = h;
                d->sh.v[1][2] = 0.0f - h;
                d->sh.v[0][3] = d->sh.v[1][3] = rad;
                v = 3.1415927f * rad * rad * (2.0f * fabsf(h)) + 4.1887903f * rad * rad * rad;
            } else {
                d->sh.type = GSK_SPHERE;
                d->sh.radius = r[7];
                v = 4.1887903f * r[7] * r[7] * r[7];
            }
            if (v <= 0.0f) v = 1e-6f;
            for (int a = 0; a < 3; a++) csum[a] += r[a] * v;
            vol += v;
            b->nkid++;
            p = rd32(mcd + p + NEXT[l]);
        }
    }
    if (!b->nkid) {
        memset(b, 0, sizeof(*b));
        bpk_sync(id);
        return -1;
    }
    b->used = 1;
    b->kind = 2;
    b->keyed = 1;
    b->layer = layer;
    b->fric = 0.5f;
    b->rest = 0.3f;
    for (int a = 0; a < 3; a++) b->comL[a] = csum[a] / vol;
    { /* the body's mass properties, as the box motion it is made with (then keyframed) */
        float c[3];
        if (part_mass_props(&g_kid[b->kid0], b->nkid, 50.0f, c, b->sinv)) memcpy(b->comL, c, 12);
    }
    for (int a = 0; a < 3; a++) {
        b->R[a] = M[a];
        b->R[4 + a] = M[4 + a];
        b->R[8 + a] = M[8 + a];
    }
    R_to_quat(b->R, b->q);
    quat_norm(b->q);
    quat_to_R(b->q, b->R);
    for (int a = 0; a < 3; a++) b->org[a] = M[12 + a];
    float rc[3];
    rotate(b->R, b->comL, rc);
    for (int a = 0; a < 3; a++) b->com[a] = b->org[a] + rc[a];
    b->com[3] = 1.0f;
    memcpy(b->pcom, b->com, 16);
    b->pcom[3] = 0.0f;
    keyed_aabb(b);
    /* the swept radius from the shape's bounds about the centre of mass */
    float hh[3], cc[3];
    for (int a = 0; a < 3; a++) {
        hh[a] = (b->bmax[a] - b->bmin[a]) * 0.5f;
        cc[a] = (b->bmax[a] + b->bmin[a]) * 0.5f - b->com[a];
    }
    b->ang_r = sqrtf(dot3(hh, hh)) + sqrtf(dot3(cc, cc));
    bpk_sync(id);
    return id;
}
/* hkKeyFrameUtility::applyHardKeyFrame: the velocities that take the body from
 * where it is to M (row vectors) in 1 / invdt: v = (R' comLocal + t' - com) invdt; w = the axis of q' q^-1 times its
 * angle 2 acos |w| invdt, 0 below 0.001; the body is activated */
static void keyed_vel(Body *b, const float M[16], float invdt) {
    float R[12] = { M[0], M[1], M[2], 0, M[4], M[5], M[6], 0, M[8], M[9], M[10], 0 }, q[4];
    R_to_quat(R, q);
    quat_norm(q);
    float Rq[12];
    quat_to_R(q, Rq);
    float rc[3];
    rotate(Rq, b->comL, rc);
    for (int a = 0; a < 3; a++) b->v[a] = invdt * ((rc[a] + M[12 + a]) - b->com[a]);
    b->v[3] = 0.0f;
    const float *c = b->q; /* q' * conj(q) */
    float d[4] = { c[1] * q[2] - c[2] * q[1], c[2] * q[0] - c[0] * q[2], c[0] * q[1] - c[1] * q[0], 0 };
    for (int a = 0; a < 3; a++) d[a] = (d[a] + (-q[3]) * c[a]) + c[3] * q[a];
    d[3] = ((q[2] * c[2] + q[0] * c[0]) + q[3] * c[3]) + q[1] * c[1];
    quat_norm(d);
    float aw = fabsf(d[3]), ang = aw < 1.0f ? acosf(aw) : 0.0f;
    ang += ang;
    if (ang >= 0.001f) {
        float l = (d[1] * d[1] + d[0] * d[0]) + d[2] * d[2], s = 1.0f / sqrtf(l);
        if (d[3] < 0.0f) s = -s;
        float k = ang * invdt;
        for (int a = 0; a < 3; a++) b->w[a] = k * (s * d[a]);
    } else
        memset(b->w, 0, 12);
    b->w[3] = 0.0f;
    b->moving =
        b->v[0] != 0.0f || b->v[1] != 0.0f || b->v[2] != 0.0f || b->w[0] != 0.0f || b->w[1] != 0.0f || b->w[2] != 0.0f;
}
/* GERA: returns 0 when it leaves the part at rest. Then the world step doesn't move it (it follows only
 * while moving; the solver writes no keyframed body), so the same M again, at any invdt, gives the same zeros: the
 * drive reads only M and the part's comL, com and q */
int hk_keyed_drive(int id, const float M[16], float invdt) {
    if (id < MAXB || id >= NB || !g_b[id].used) return 0;
    keyed_vel(&g_b[id], M, invdt);
    bpk_sync(id); /* (the packed copy's moving bit, body-scan groups) */
    return g_b[id].moving;
}
#ifdef GERA_PROF
int hk_keyed_rests(int id, const float M[16], float invdt) {
    if (id < MAXB || id >= NB || !g_b[id].used) return 1;
    static Body t;
    memcpy(&t, &g_b[id], sizeof t);
    keyed_vel(&t, M, invdt);
    return !t.moving && !memcmp(&t, &g_b[id], sizeof t);
}
#endif
/* a part moved without its motion (spawned, reset): placed at M, at rest */
void hk_keyed_place(int id, const float M[16]) {
    if (id < MAXB || id >= NB || !g_b[id].used) return;
    Body *b = &g_b[id];
    hk_body_set_transform(id, M);
    b->pcom[3] = 0.0f;
    memset(b->v, 0, 16);
    memset(b->w, 0, 16);
    b->moving = 0;
    keyed_aabb(b);
}

/* ------------------------------------------------------------------ the solver */
#define MAXSB (MAXB + 1 + 256) /* + the keyframed parts an island touches */
static const SB g_zero;        /* index 0: the fixed bodies' record (zeros) */

/* velocity integration, then the solver record s (NULL: none). (GERA) keep_force: the
 * keyframed motion's force reset is left to the caller (an island run touching a shared keyframed part) */
static void motion_vel_sb(Body *b, SB *s, int keep_force) {
    /* the keyframed motion: no forces, gravity or
     * damping; infinite mass and inertia in the solver */
    if (b->keyed) {
        if (!keep_force) memset(b->force, 0, 16);
        if (!s) return;
        memset(s, 0, sizeof(*s));
        for (int r = 0; r < 3; r++) {
            s->Mt[r][0] = b->R[4 * r];
            s->Mt[r][1] = b->R[4 * r + 1];
            s->Mt[r][2] = b->R[4 * r + 2];
        }
        memcpy(s->v, b->v, 16);
        memcpy(s->com, b->com, 16);
        rotate_transposed(b->R, b->w, s->w);
        s->w[3] = 0;
        return;
    }
    float dt = g_dt, im = dt * b->inv[3];
    for (int k = 0; k < 4; k++) b->v[k] += im * b->force[k];
    if (b->torque[3] != 0.0f) { /* applyTorque's sum: dt x it through the inverse inertia */
        float t[3] = { b->torque[0] * dt, b->torque[1] * dt, b->torque[2] * dt }, tl[3], dw[3];
        rotate_transposed(b->R, t, tl);
        for (int a = 0; a < 3; a++) tl[a] *= b->inv[a];
        rotate(b->R, tl, dw);
        for (int a = 0; a < 3; a++) b->w[a] += dw[a];
        memset(b->torque, 0, 16);
    }
    float g[4] = { 0, 0, G_Z, 0 };
    for (int k = 0; k < 4; k++) b->v[k] += dt * g[k];
    float f = 1.0f - dt * b->lin_damp;
    if (f < 0.0f) f = 0.0f;
    for (int k = 0; k < 4; k++) b->v[k] *= f;
    memset(b->force, 0, 16);
    f = 1.0f - dt * b->ang_damp;
    if (f < 0.0f) f = 0.0f;
    for (int k = 0; k < 4; k++) b->w[k] *= f;
    if (!s) return;
    memset(s, 0, sizeof(*s));
    /* R^T rows */
    for (int r = 0; r < 3; r++) {
        s->Mt[r][0] = b->R[4 * r];
        s->Mt[r][1] = b->R[4 * r + 1];
        s->Mt[r][2] = b->R[4 * r + 2];
    }
    memcpy(s->inv, b->inv, 16);
    memcpy(s->v, b->v, 16);
    memcpy(s->com, b->com, 16);
    rotate_transposed(b->R, b->w, s->w);
    s->w[3] = 0;
}
/* position integration with v / w */
static void motion_pos(Body *b, const float *v, const float *w) {
    float dt = g_dt;
    memcpy(b->pv, v, 16);
    memcpy(b->pw, w, 16);
    memcpy(b->pcom, b->com, 16);
    for (int k = 0; k < 4; k++) b->com[k] += dt * v[k];
    b->pcom[3] = b->ang_r * dt * sqrtf(dot3(w, w));
    float h[4] = { w[0] * 0.5f, w[1] * 0.5f, w[2] * 0.5f, 0 }, dq[4];
    /* h (x) q */
    float cx[3];
    cross3(cx, h, b->q);
    for (int k = 0; k < 3; k++) dq[k] = cx[k] + h[3] * b->q[k] + b->q[3] * h[k];
    dq[3] = h[3] * b->q[3] - dot3(h, b->q);
    for (int k = 0; k < 4; k++) b->q[k] += dt * dq[k];
    quat_norm(b->q);
    quat_to_R(b->q, b->R);
    float rc[3];
    rotate(b->R, b->comL, rc);
    for (int k = 0; k < 3; k++) b->org[k] = b->com[k] - rc[k];
    b->com[3] = 1.0f;
}

/* one constraint's Jacobians and its solve state */
typedef struct {
    Cons *c;
    SB *A, *B;
    /* ty 2 single, 3 pair head, 0 pair tail */
    Jac j[MAXP];
    float acc[MAXP];
    float coup[MAXP];
    uint8_t ty[MAXP];
    /* fric: 0 none, 7 two rows, 8 + twist */
    int fric;
    Jac f[3];
    float fcoup, fmax, frad, facc[3];
} Built;

static void ang_row(const SB *s, const float *r, const float *dir, int flipB, float *o) { /* R^T (r x d) or (d x r) */
    float x[3];
    if (flipB)
        cross3(x, dir, r);
    else
        cross3(x, r, dir);
    if (s->fixed) {
        o[0] = x[0];
        o[1] = x[1];
        o[2] = x[2];
    } else
        for (int k = 0; k < 3; k++) o[k] = dot3(s->Mt[k], x);
    o[3] = 0;
}
static float jacobian_inv_mass(const SB *A, const SB *B, const Jac *J) {
    return A->inv[3] + B->inv[3] + K_EPS + J->aa[2] * J->aa[2] * A->inv[2] + J->ab[2] * J->ab[2] * B->inv[2] +
           J->aa[1] * J->aa[1] * A->inv[1] + J->ab[1] * J->ab[1] * B->inv[1] + J->aa[0] * J->aa[0] * A->inv[0] +
           J->ab[0] * J->ab[0] * B->inv[0];
}
static float cross_K(const SB *A, const SB *B, const Jac *J0, const Jac *J1) {
    return J1->aa[2] * J0->aa[2] * A->inv[2] + J1->ab[2] * J0->ab[2] * B->inv[2] + A->inv[3] * J1->lin[2] * J0->lin[2] +
           B->inv[3] * J1->lin[2] * J0->lin[2] + J1->aa[1] * J0->aa[1] * A->inv[1] + J1->ab[1] * J0->ab[1] * B->inv[1] +
           A->inv[3] * J1->lin[1] * J0->lin[1] + B->inv[3] * J1->lin[1] * J0->lin[1] +
           J1->aa[0] * J0->aa[0] * A->inv[0] + J1->ab[0] * J0->ab[0] * B->inv[0] + A->inv[3] * J1->lin[0] * J0->lin[0] +
           B->inv[3] * J1->lin[0] * J0->lin[0];
}
static void build(Built *bu) {
    Cons *c = bu->c;
    const SB *A = bu->A, *B = bu->B;
    int n = c->np;
    float invn = 1.0f / (float)n;
    float fricsum = 0, impsum = 0, ps[4] = { 0, 0, 0, 0 }, ns[4] = { 0, 0, 0, 0 };
    for (int i = 0; i < n; i++) {
        Jac *J = &bu->j[i];
        const float *p = c->pos[i], *nm = c->nrm[i];
        memcpy(J->lin, nm, 16);
        float ra[3] = { p[0] - A->com[0], p[1] - A->com[1], p[2] - A->com[2] },
              rb[3] = { p[0] - B->com[0], p[1] - B->com[1], p[2] - B->com[2] };
        ang_row(A, ra, nm, 0, J->aa);
        ang_row(B, rb, nm, 1, J->ab);
        float K = jacobian_inv_mass(A, B, J);
        J->ab[3] = K;
        J->aa[3] = 1.0f / K;
        float *pr = c->pr[i];
        fricsum += pr[2];
        impsum += pr[0];
        /* the distance target and the right-hand side */
        float P5 = pr[5], e = p[3] - P5, g = -pr[1] - e;
        float L = fminf(g_dt, P5 * -0.05f); /* min(input dt, -0.05 x target) */
        float l44 = L + P5, err = e - L;
        if (L + L + 0.001f < g) {
            l44 -= g;
            err += g;
        }
        if (fabsf(err) < 1e-10f) err = 0.0f;
        pr[5] = l44 < 0.0f ? l44 : 0.0f;
        J->lin[3] = -(err * g_idti);
        for (int k = 0; k < 4; k++) {
            ps[k] += p[k];
            ns[k] += nm[k];
        }
        if (c->pair[i] == 0 || i == 0) {
            bu->ty[i] = 2;
            continue;
        }
        /* the second point of a pair: the previous entry becomes a two-point block (type 3) */
        Jac *J0 = &bu->j[i - 1];
        float K01 = cross_K(A, B, J0, J) * 0.99f; /* solver input [6] (world +0x1a8) */
        float K00 = J0->ab[3], K11 = J->ab[3], det = 1.0f / (K00 * K11 - K01 * K01);
        J0->ab[3] = det * K11;
        J->ab[3] = det * K00;
        bu->coup[i - 1] = -(det * K01);
        bu->ty[i - 1] = 3;
        bu->ty[i] = 0;
    }
    bu->fric = 0;
    float fric = fricsum * invn * impsum;
    if (!(fric > 0.0f)) return;
    float nf[4], *atom = c->atom;
    uint32_t *fl = (uint32_t *)atom;
    float nn = dot3(ns, ns);
    if (invn * invn * nn <= 0.9999f) {
        if (nn <= 0.1f) {
            memcpy(nf, c->nrm[0], 16);
            if (dot3(nf, nf) < 0.9f) {
                nf[0] = 0;
                nf[1] = 1;
                nf[2] = 0;
                nf[3] = 0;
                fric = 0.0f;
            }
        } else {
            float s = 1.0f / sqrtf(nn);
            for (int k = 0; k < 4; k++) nf[k] = s * ns[k];
        }
    } else
        memcpy(nf, c->nrm[0], 16);
    /* the tangents (+0x50 [8..15]): t2 = t1 x n; a new t1 off the normal's smallest axis when degenerate (that
     * step's friction limit is 0) */
    float *t1 = atom + 8, *t2 = atom + 12;
    for (;;) {
        cross3(t2, t1, nf);
        t2[3] = 0;
        if (0.001f < dot3(t2, t2)) break;
        float ax = fabsf(nf[0]), ay = fabsf(nf[1]), az = fabsf(nf[2]);
        int mi, i1, i2;
        if (ay < ax) {
            mi = 1;
            i1 = 0;
        } else {
            mi = 0;
            i1 = 1;
        }
        i2 = 2;
        float mv = mi == 1 ? ay : ax;
        if (az < mv) {
            i2 = mi;
            mi = 2;
        }
        t1[mi] = 0;
        float f1 = nf[i1];
        t1[i1] = nf[i2];
        t1[i2] = -f1;
        fric = 0.0f;
    }
    float s = 1.0f / sqrtf(dot3(t2, t2));
    for (int k = 0; k < 4; k++) t2[k] *= s;
    cross3(t1, nf, t2);
    t1[3] = 0;
    float cp[4];
    for (int k = 0; k < 4; k++) cp[k] = invn * ps[k];
    float ra[3] = { cp[0] - A->com[0], cp[1] - A->com[1], cp[2] - A->com[2] },
          rb[3] = { cp[0] - B->com[0], cp[1] - B->com[1], cp[2] - B->com[2] };
    for (int r = 0; r < 2; r++) {
        Jac *J = &bu->f[r];
        const float *t = r ? t2 : t1;
        memcpy(J->lin, t, 16);
        ang_row(A, ra, t, 0, J->aa);
        ang_row(B, rb, t, 1, J->ab);
        float K = jacobian_inv_mass(A, B, J);
        J->ab[3] = K;
        J->aa[3] = 1.0f / K;
        J->lin[3] = atom[r ? 4 : 2] * g_idti;
    }
    float K01 = cross_K(A, B, &bu->f[0], &bu->f[1]); /* no 0.99 factor for the friction pair */
    float K0 = bu->f[0].ab[3], K1 = bu->f[1].ab[3], det = 1.0f / (K1 * K0 - K01 * K01);
    bu->f[0].ab[3] = det * K1;
    bu->f[1].ab[3] = det * K0;
    bu->fcoup = -(det * K01);
    bu->fmax = fric * (1.0f / ITER); /* solver input [7] */
    bu->fric = 7;
    if (n < 2) return;
    if (*fl & 4) { /* the twist radius, recomputed after points come or go */
        atom[7] = 0;
        for (int i = 0; i < n; i++) {
            float d[3] = { c->pos[i][0] - cp[0], c->pos[i][1] - cp[1], c->pos[i][2] - cp[2] };
            atom[7] += sqrtf(dot3(d, d));
        }
        atom[7] *= invn;
        if (atom[7] < 1e-6f) return;
        *fl &= ~4u;
    }
    Jac *J = &bu->f[2];
    memset(J, 0, sizeof(*J));
    float mn[3] = { -nf[0], -nf[1], -nf[2] };
    if (A->fixed)
        memcpy(J->aa, nf, 12);
    else
        for (int k = 0; k < 3; k++) J->aa[k] = dot3(A->Mt[k], nf);
    if (B->fixed)
        memcpy(J->ab, mn, 12);
    else
        for (int k = 0; k < 3; k++) J->ab[k] = dot3(B->Mt[k], mn);
    float K = J->aa[2] * J->aa[2] * A->inv[2] + J->ab[2] * J->ab[2] * B->inv[2] + J->aa[1] * J->aa[1] * A->inv[1] +
              J->ab[1] * J->ab[1] * B->inv[1] + J->aa[0] * J->aa[0] * A->inv[0] + J->ab[0] * J->ab[0] * B->inv[0] +
              K_EPS;
    J->aa[3] = (1.0f / K) * (1.0f / atom[7]);
    bu->frad = atom[7];
    J->ab[3] = atom[6] * g_idti; /* the twist row's rhs */
    bu->fric = 8;
}

static float jac_velocity(const SB *A, const SB *B, const Jac *J) {
    return (A->w[2] * J->aa[2] + B->w[2] * J->ab[2] + (A->v[2] - B->v[2]) * J->lin[2] + A->w[1] * J->aa[1] +
            B->w[1] * J->ab[1] + (A->v[1] - B->v[1]) * J->lin[1] + A->w[0] * J->aa[0] + B->w[0] * J->ab[0] +
            (A->v[0] - B->v[0]) * J->lin[0]);
}
static void apply(SB *A, SB *B, const Jac *J, float imp) {
    float ia = imp * A->inv[3], ib = imp * B->inv[3];
    for (int k = 0; k < 4; k++) {
        A->v[k] += ia * J->lin[k];
        B->v[k] -= ib * J->lin[k];
    }
    for (int k = 0; k < 3; k++) {
        A->w[k] += imp * A->inv[k] * J->aa[k];
        B->w[k] += imp * B->inv[k] * J->ab[k];
    }
}
static void apply_ang(SB *A, SB *B, const Jac *J, float imp) {
    for (int k = 0; k < 3; k++) {
        A->w[k] += imp * A->inv[k] * J->aa[k];
        B->w[k] += imp * B->inv[k] * J->ab[k];
    }
}
static void solve_one(Built *bu) {
    SB *A = bu->A, *B = bu->B;
    int n = bu->c->np;
    for (int i = 0; i < n; i++) {
        Jac *J = &bu->j[i];
        if (bu->ty[i] == 2) { /* type 2 */
            float imp = J->lin[3] * TAU - jac_velocity(A, B, J) * DAMP;
            if (0.0f < imp) {
                imp *= J->aa[3];
                apply(A, B, J, imp);
                bu->acc[i] += imp;
            }
        } else if (bu->ty[i] == 3) { /* type 3: two points together */
            Jac *J1 = &bu->j[i + 1];
            float j0 = J->lin[3] * TAU - jac_velocity(A, B, J) * DAMP,
                  j1 = J1->lin[3] * TAU - jac_velocity(A, B, J1) * DAMP;
            float c = bu->coup[i], i0 = j1 * c + J->ab[3] * j0, i1 = J1->ab[3] * j1 + j0 * c;
            if (i0 <= 0.0f) {
                float s1 = j1 * J1->aa[3];
                if (0.0f < s1) {
                    apply(A, B, J1, s1);
                    bu->acc[i + 1] += s1;
                } else {
                    float s0 = j0 * J->aa[3];
                    if (0.0f < s0) {
                        apply(A, B, J, s0);
                        bu->acc[i] += s0;
                    }
                }
            } else if (i1 <= 0.0f) {
                float s0 = j0 * J->aa[3];
                if (0.0f < s0) {
                    apply(A, B, J, s0);
                    bu->acc[i] += s0;
                }
            } else {
                apply(A, B, J, i0);
                bu->acc[i] += i0;
                apply(A, B, J1, i1);
                bu->acc[i + 1] += i1;
            }
            i++;
        }
    }
    if (!bu->fric) return;
    /* types 7 / 8: the friction rows in a circle of fmax (with the twist row as a force at the
     * radius); on saturation the impulses and their right-hand sides scale down */
    Jac *F0 = &bu->f[0], *F1 = &bu->f[1], *F2 = &bu->f[2];
    float tf = TAU * 0.5f; /* solver info +0xc */
    float j0 = F0->lin[3] * tf - jac_velocity(A, B, F0) * DAMP, j1 = F1->lin[3] * tf - jac_velocity(A, B, F1) * DAMP;
    float f0 = F0->ab[3] * j0 + j1 * bu->fcoup, f1 = F1->ab[3] * j1 + j0 * bu->fcoup, f2 = 0.0f;
    if (bu->fric == 8) {
        float wv = A->w[2] * F2->aa[2] + B->w[2] * F2->ab[2] + A->w[1] * F2->aa[1] + B->w[1] * F2->ab[1] +
                   A->w[0] * F2->aa[0] + B->w[0] * F2->ab[0];
        f2 = (F2->ab[3] * tf - wv * DAMP) * F2->aa[3];
        float l = f0 * f0 + f1 * f1 + f2 * f2;
        if (bu->fmax * bu->fmax < l) {
            float s = bu->fmax / sqrtf(l);
            f0 *= s;
            f1 *= s;
            f2 *= s;
            F0->lin[3] *= s;
            F1->lin[3] *= s;
            F2->ab[3] *= s;
        }
        f2 *= bu->frad;
    } else {
        float l = f1 * f1 + f0 * f0;
        if (bu->fmax * bu->fmax < l) {
            float s = sqrtf(bu->fmax * bu->fmax / l);
            f0 *= s;
            f1 *= s;
            F0->lin[3] *= s;
            F1->lin[3] *= s;
        }
    }
    apply(A, B, F0, f0);
    bu->facc[0] += f0;
    apply(A, B, F1, f1);
    bu->facc[1] += f1;
    if (bu->fric == 8) {
        apply_ang(A, B, F2, f2);
        bu->facc[2] += f2;
    }
}

/* the solver's second pass of every iteration (by the entries' third byte: 3 single, 5 two rows, 6 three):
 * each row's right-hand side loses the velocity this iteration reached, so the iterations are sub-steps of dt / 4 */
static void rhs_update(Built *bu) {
    SB *A = bu->A, *B = bu->B;
    for (int i = 0; i < bu->c->np; i++) bu->j[i].lin[3] -= jac_velocity(A, B, &bu->j[i]);
    if (!bu->fric) return;
    bu->f[0].lin[3] -= jac_velocity(A, B, &bu->f[0]);
    bu->f[1].lin[3] -= jac_velocity(A, B, &bu->f[1]);
    if (bu->fric == 8) {
        const Jac *F2 = &bu->f[2];
        bu->f[2].ab[3] -= A->w[2] * F2->aa[2] + B->w[2] * F2->ab[2] + A->w[1] * F2->aa[1] + B->w[1] * F2->ab[1] +
                          A->w[0] * F2->aa[0] + B->w[0] * F2->ab[0];
    }
}

/* ------------------------------------------------------------------ the ragdoll constraint's rows */
/* hkRagdollConstraint::buildJacobian: the schema header (results +0x98, stride 8), then the cone
 * and plane limits (each only when its axis is defined), the twist limit, the ball-socket's three
 * rows (type 0xd) and, with a friction torque, three angular friction rows about A's axes (type 9).
 * An angular limit row (type 0xa) is {A angular (w 0.5 / K), B angular (w the right-hand side -k value)} with the
 * entry {-k min, -k max, 0.5}, k = iterations / dt. */
typedef struct {
    RCons *c;
    SB *A, *B;
    /* the limits: aa, ab (lin unused) */
    int nl;
    Jac l[3];
    float lmin[3], lmax[3], lacc[3];
    Jac bs[3];
    float bacc[3];
    int nf;
    Jac f[3];
    float flim, facc[3];
} RBuilt;

static void world_vec(const Body *b, const float *l, float *o) {
    rotate(b->R, l, o);
    o[3] = 0;
}
static void ang_jac(const SB *A, const SB *B, const float *ax, Jac *J) { /* rows */
    memset(J, 0, sizeof(*J));
    float m[3] = { -ax[0], -ax[1], -ax[2] };
    if (A->fixed)
        memcpy(J->aa, ax, 12);
    else
        for (int k = 0; k < 3; k++) J->aa[k] = dot3(A->Mt[k], ax);
    if (B->fixed)
        memcpy(J->ab, m, 12);
    else
        for (int k = 0; k < 3; k++) J->ab[k] = dot3(B->Mt[k], m);
    J->aa[3] = 1.0f / (J->aa[2] * J->aa[2] * A->inv[2] + J->ab[2] * J->ab[2] * B->inv[2] +
                       J->aa[1] * J->aa[1] * A->inv[1] + J->ab[1] * J->ab[1] * B->inv[1] +
                       J->aa[0] * J->aa[0] * A->inv[0] + J->ab[0] * J->ab[0] * B->inv[0] + K_EPS);
}
static void lim_add(RBuilt *r, const float *ax, float mn, float mx, float val) {
    Jac *J = &r->l[r->nl];
    ang_jac(r->A, r->B, ax, J);
    J->aa[3] *= 0.5f;
    J->ab[3] = -g_idti * val;
    r->lmin[r->nl] = -g_idti * mn;
    r->lmax[r->nl] = -g_idti * mx;
    r->nl++;
}
/* atan2 by a cubic */
static float atan2_ea(float y, float x) {
    float ay = fabsf(y), ax = fabsf(x), v;
    if (ay > ax) {
        float t = ax / (ay + 1.1920929e-7f);
        v = 1.5707964f - ((t - 0.121079f * t * t) - t * t * t * 0.0935228f);
    } else {
        float t = ay / (ax + 1.1920929e-7f);
        v = (t - 0.121079f * t * t) - t * t * t * 0.0935228f;
    }
    if (x < 0.0f) v = 3.1415927f - v;
    if (y < 0.0f) v = -v;
    return v;
}
static void ragdoll_build(RBuilt *r) {
    RCons *c = r->c;
    const Body *BA = &g_b[c->a], *BB = &g_b[c->b];
    float pA[4], plA[4], twA[4], pB[4], plB[4], twB[4];
    world_vec(BA, c->piv[0], pA);
    world_vec(BA, c->plane[0], plA);
    world_vec(BA, c->twist[0], twA);
    world_vec(BB, c->piv[1], pB);
    world_vec(BB, c->plane[1], plB);
    world_vec(BB, c->twist[1], twB);
    for (int k = 0; k < 3; k++) {
        pA[k] += BA->org[k];
        pB[k] += BB->org[k];
    }
    r->nl = 0;
    float x[3]; /* the cone, then the plane */
    cross3(x, twA, twB);
    float l2 = dot3(x, x);
    if (1.1920929e-7f <= l2) {
        float il = 1.0f / sqrtf(l2);
        for (int k = 0; k < 3; k++) x[k] *= il;
        lim_add(r, x, c->cone_min, 100.0f, dot3(twA, twB));
    }
    cross3(x, twA, plB);
    l2 = dot3(x, x);
    if (1.1920929e-7f <= l2) {
        float il = 1.0f / sqrtf(l2);
        for (int k = 0; k < 3; k++) x[k] *= il;
        lim_add(r, x, c->plane_min, c->plane_max, dot3(twA, plB));
    }
    float ax[3] = { twA[0] + twB[0], twA[1] + twB[1], twA[2] + twB[2] }, al = dot3(ax, ax); /* the twist */
    if (al > 0.0f) {
        float il = 1.0f / sqrtf(al);
        for (int k = 0; k < 3; k++) ax[k] *= il;
    }
    float cc[3], cx[3];
    cross3(cc, ax, plB);
    cross3(cx, cc, ax);
    lim_add(r, ax, c->twist_min, c->twist_max, atan2_ea(dot3(cc, plA), dot3(cx, plA)));
    /* the ball-socket: world axes, rhs = (B's pivot - A's) . axis x k */
    const SB *A = r->A, *B = r->B;
    float ra[3] = { pA[0] - A->com[0], pA[1] - A->com[1], pA[2] - A->com[2] },
          rb[3] = { pB[0] - B->com[0], pB[1] - B->com[1], pB[2] - B->com[2] };
    for (int k = 0; k < 3; k++) {
        Jac *J = &r->bs[k];
        memset(J, 0, sizeof(*J));
        J->lin[k] = 1.0f;
        ang_row(A, ra, J->lin, 0, J->aa);
        ang_row(B, rb, J->lin, 1, J->ab);
        float K = jacobian_inv_mass(A, B, J);
        J->ab[3] = K;
        J->aa[3] = 1.0f / K;
        J->lin[3] = (pB[k] - pA[k]) * g_idti;
    }
    r->nf = 0;
    if (0.0f < c->fric) { /* A's three axes, the last step's right-hand sides */
        for (int k = 0; k < 3; k++) {
            float axk[3] = { BA->R[4 * k], BA->R[4 * k + 1], BA->R[4 * k + 2] };
            ang_jac(A, B, axk, &r->f[k]);
            r->f[k].ab[3] = c->res[6 + k][1] * g_idti;
        }
        r->flim = g_dti * c->fric;
        r->nf = 3;
    }
}
static float jac_angular(const SB *A, const SB *B, const Jac *J) {
    return A->w[2] * J->aa[2] + B->w[2] * J->ab[2] + A->w[1] * J->aa[1] + B->w[1] * J->ab[1] + A->w[0] * J->aa[0] +
           B->w[0] * J->ab[0];
}
static void ragdoll_solve(RBuilt *r) { /* pass 1: types 0xa, 0xd, 9 */
    SB *A = r->A, *B = r->B;
    for (int i = 0; i < r->nl; i++) {
        Jac *J = &r->l[i];
        float v = jac_angular(A, B, J) * DAMP, imp;
        float e1 = (J->ab[3] - r->lmin[i]) * 0.5f - v;
        if (0.0f < e1)
            imp = e1 * J->aa[3];
        else {
            float e2 = (J->ab[3] - r->lmax[i]) * 0.5f - v;
            if (!(e2 < 0.0f)) continue;
            imp = e2 * J->aa[3];
        }
        apply_ang(A, B, J, imp);
        r->lacc[i] += imp;
    }
    for (int k = 0; k < 3; k++) { /* type 0xd */
        Jac *J = &r->bs[k];
        float imp = (J->lin[3] * TAU - jac_velocity(A, B, J) * DAMP) * J->aa[3];
        apply(A, B, J, imp);
        r->bacc[k] += imp;
    }
    for (int k = 0; k < r->nf; k++) { /* type 9 */
        Jac *J = &r->f[k];
        float imp = (J->ab[3] * (TAU * 0.5f) - jac_angular(A, B, J) * DAMP) * J->aa[3];
        if (r->flim < fabsf(imp)) {
            float sc = r->flim / fabsf(imp);
            imp *= sc;
            J->ab[3] *= sc;
        }
        apply_ang(A, B, J, imp);
        r->facc[k] += imp;
    }
}
/* pass 2: third bytes 4 (angular rows) and 3 (the ball-socket) */
static void fill_angular_rhs(RBuilt *r) {
    SB *A = r->A, *B = r->B;
    for (int i = 0; i < r->nl; i++) r->l[i].ab[3] -= jac_angular(A, B, &r->l[i]);
    for (int k = 0; k < 3; k++) r->bs[k].lin[3] -= jac_velocity(A, B, &r->bs[k]);
    for (int k = 0; k < r->nf; k++) r->f[k].ab[3] -= jac_angular(A, B, &r->f[k]);
}
static void rresults(RBuilt *r) { /* in row order from +0x98 */
    RCons *c = r->c;
    int n = 0;
    for (int i = 0; i < r->nl; i++, n++) {
        c->res[n][0] = r->lacc[i];
        c->res[n][1] = r->l[i].ab[3] * g_dti;
    }
    for (int k = 0; k < 3; k++, n++) {
        c->res[n][0] = r->bacc[k];
        c->res[n][1] = r->bs[k].lin[3] * g_dti;
    }
    for (int k = 0; k < r->nf && n < 9; k++, n++) {
        c->res[n][0] = r->facc[k];
        c->res[n][1] = r->f[k].ab[3] * g_dti;
    }
}

/* integrate with the average of the iterations' velocities, then take the last */
static void motion_solved(Body *b, const SB *s) {
    float v[4], wl[3], w[4];
    for (int k = 0; k < 4; k++) v[k] = (1.0f / ITER) * s->sv[k];
    for (int k = 0; k < 3; k++) wl[k] = s->sw[k];
    rotate(b->R, wl, w);
    for (int k = 0; k < 3; k++) w[k] *= (1.0f / ITER);
    w[3] = 0;
    memcpy(b->v, v, 16);
    memcpy(b->w, w, 16);
    motion_pos(b, v, w);
    memcpy(b->v, s->v, 16);
    rotate(b->R, s->w, b->w);
    b->w[3] = 0;
}

/* ------------------------------------------------------------------ islands and the step */
/* (GERA) one island run's scratch: the solver records, the built constraints, the schema; and which keyframed parts
 * this run gave a record (stamp: the run's island; kfz: the parts whose force the keyframed motion reset,
 * done by the step after the islands). The step's runs use g_ix0. */
typedef struct {
    SB sb[MAXSB];
    int nsb;
    Built bu[MAXC];
    int nbu;
    RBuilt rb[MAXR];
    int nrb;
    uint16_t ent[MAXC + MAXR];
    uint32_t stamp, kst[MAXK];
    int16_t ksb[MAXK];
    uint8_t kfz[MAXK];
} IslCtx;
static IslCtx g_ix0;
static int g_isl[MAXB];
static int isl_find(int i) {
    while (g_isl[i] != i) i = g_isl[i] = g_isl[g_isl[i]];
    return i;
}

/* the spatial deactivator's checks: high frequency (0.01 m, 0.005 rad) and low (0.1, 0.2) */
static int deact_check(Body *b, int low) {
    float *p = low ? b->dl_p : b->dh_p, *q = low ? b->dl_q : b->dh_q;
    float mt = low ? 0.1f : 0.01f, mr = low ? 0.2f : 0.005f;
    float dp[3] = { p[0] - b->org[0], p[1] - b->org[1], p[2] - b->org[2] };
    float dq[4] = { q[0] - b->q[0], q[1] - b->q[1], q[2] - b->q[2], q[3] - b->q[3] };
    if (dot3(dp, dp) < mt * mt && (dq[2] * dq[2] + dq[0] * dq[0] + dq[3] * dq[3] + dq[1] * dq[1]) * b->drad2 < mr * mr)
        return 1;
    memcpy(q, b->q, 16);
    memcpy(p, b->org, 12);
    p[3] = b->org[3];
    return 0;
}

/* (GERA) the islands' members, in index order: bodies (used), constraints (used, in the world, of body a's island),
 * ragdoll constraints (used, in the world); g_l*o[root] .. g_l*o[root + 1] - 1 index g_l* (a counting sort by root) */
static int16_t g_lb[MAXB], g_lc[MAXC], g_lr[MAXR];
static int16_t g_lbo[MAXB + 1], g_lco[MAXB + 1], g_lro[MAXB + 1];
static int g_roots[MAXB], g_nroots;
static int16_t g_lrb[MAXB], g_lrc[MAXC], g_lrr[MAXR]; /* (isl_lists' roots of each slot, -1 none) */
static void isl_lists(void) {
    int16_t *rb = g_lrb, *rc = g_lrc, *rr = g_lrr;
    memset(g_lbo, 0, sizeof(g_lbo));
    memset(g_lco, 0, sizeof(g_lco));
    memset(g_lro, 0, sizeof(g_lro));
    for (int i = 0; i < MAXB; i++) {
        rb[i] = -1;
        if (g_b[i].used) {
            rb[i] = (int16_t)isl_find(i);
            g_lbo[rb[i] + 1]++;
        }
    }
    for (int i = 0; i < MAXC; i++) {
        rc[i] = -1;
        if (g_c[i].used && g_c[i].inworld) {
            rc[i] = (int16_t)isl_find(g_c[i].a);
            g_lco[rc[i] + 1]++;
        }
    }
    for (int i = 0; i < MAXR; i++) {
        rr[i] = -1;
        if (g_r[i].used && g_r[i].inworld) {
            rr[i] = (int16_t)isl_find(g_r[i].a);
            g_lro[rr[i] + 1]++;
        }
    }
    for (int r = 0; r < MAXB; r++) {
        g_lbo[r + 1] += g_lbo[r];
        g_lco[r + 1] += g_lco[r];
        g_lro[r + 1] += g_lro[r];
    }
    int16_t fb[MAXB], fc[MAXB], fr[MAXB];
    memcpy(fb, g_lbo, sizeof(fb));
    memcpy(fc, g_lco, sizeof(fc));
    memcpy(fr, g_lro, sizeof(fr));
    for (int i = 0; i < MAXB; i++)
        if (rb[i] >= 0) g_lb[fb[rb[i]]++] = (int16_t)i;
    for (int i = 0; i < MAXC; i++)
        if (rc[i] >= 0) g_lc[fc[rc[i]]++] = (int16_t)i;
    for (int i = 0; i < MAXR; i++)
        if (rr[i] >= 0) g_lr[fr[rr[i]]++] = (int16_t)i;
}
/* one island (the body of loop for it): what the step did for root, with x as its scratch */
static void isl_run(IslCtx *x, int root, float dt) {
    const int16_t *mb = g_lb + g_lbo[root];
    int nmb = g_lbo[root + 1] - g_lbo[root];
    const int16_t *mc = g_lc + g_lco[root];
    int nmc = g_lco[root + 1] - g_lco[root];
    const int16_t *mr = g_lr + g_lro[root];
    int nmr = g_lro[root + 1] - g_lro[root];
    WDH("solve an island", root, -1);
    SPF_N(HK_SPF_ISL, 1);
    SPF_N(HK_SPF_IBODIES, nmb);
    SPF_T(ti0);
    Body *L = &g_b[root];
    int deact = 0;
    L->t_hi += dt;
    L->t_lo += dt;
    if (HI_PER < L->t_hi) {
        L->t_hi -= HI_PER;
        int all = 1;
        for (int n = 0; n < nmb; n++) {
            int i = mb[n];
            if (g_b[i].used && g_b[i].active && !deact_check(&g_b[i], 0)) all = 0;
        }
        if (all) {
            if (L->dcount < 5)
                L->dcount++;
            else {
                L->dcount = 0;
                deact = 1;
            }
        }
    } else if (LO_PER < L->t_lo) {
        L->t_lo -= LO_PER;
        int all = 1;
        for (int n = 0; n < nmb; n++) {
            int i = mb[n];
            if (g_b[i].used && g_b[i].active && !deact_check(&g_b[i], 1)) all = 0;
        }
        deact = all;
    }
    SPF_ADD(HK_SPF_DEACT_US, ti0);
    if (deact) { /* the island goes inactive, velocities kept */
        SPF_N(HK_SPF_IDEACT, 1);
        for (int n = 0; n < nmb; n++) {
            int i = mb[n];
            if (g_b[i].used && g_b[i].active) g_b[i].active = 0;
        }
        return;
    }
    SPF_T(ti1);
    /* the island's constraints, in the order they joined the world */
    x->nbu = 0;
    for (int n = 0; n < nmc; n++) {
        Cons *c = &g_c[mc[n]];
        if (!c->used || !c->inworld || !c->np) continue;
        int k = x->nbu++;
        while (k > 0 && x->bu[k - 1].c->order > c->order) {
            x->bu[k] = x->bu[k - 1];
            k--;
        }
        memset(&x->bu[k], 0, sizeof(Built));
        x->bu[k].c = c;
    }
    x->nrb = 0;
    for (int n = 0; n < nmr; n++) {
        RCons *c = &g_r[mr[n]];
        if (!c->used || !c->inworld) continue;
        int k = x->nrb++;
        while (k > 0 && x->rb[k - 1].c->order > c->order) {
            x->rb[k] = x->rb[k - 1];
            k--;
        }
        memset(&x->rb[k], 0, sizeof(RBuilt));
        x->rb[k].c = c;
    }
    SPF_ADD(HK_SPF_GATHER_US, ti1);
    if (!x->nbu && !x->nrb) { /* no constraints */
        SPF_N(HK_SPF_IFREE, 1);
        for (int n = nmb - 1; n >= 0; n--) {
            int i = mb[n];
            if (g_b[i].used && g_b[i].active) {
                motion_vel_sb(&g_b[i], NULL, 0);
                float v[4], w[4];
                memcpy(v, g_b[i].v, 16);
                memcpy(w, g_b[i].w, 16);
                motion_pos(&g_b[i], v, w);
            }
        }
        return;
    }
    /* record 0 the fixed bodies', then the island's bodies, the Jacobians, the solve */
    SPF_T(ti2);
    x->nsb = 1;
    x->sb[0] = g_zero;
    for (int n = 0; n < nmb; n++) {
        int i = mb[n];
        if (g_b[i].used && g_b[i].active) {
            g_b[i].sb = x->nsb++;
            motion_vel_sb(&g_b[i], &x->sb[g_b[i].sb], 0);
        }
    }
    x->stamp++;
    for (int k = 0; k < x->nbu; k++) {
        Built *bu = &x->bu[k];
        bu->A = &x->sb[g_b[bu->c->a].sb];
        int bb = bu->c->b, ksb = 0;
        if (bb >= MAXB) { /* a keyframed part: its record (infinite mass, its velocity) */
            int kk = bb - MAXB;
            if (x->kst[kk] != x->stamp) {
                if (x->nsb < MAXSB) {
                    x->ksb[kk] = (int16_t)x->nsb++;
                    x->kst[kk] = x->stamp;
                    motion_vel_sb(&g_b[bb], &x->sb[x->ksb[kk]], 1);
                    x->kfz[kk] = 1;
                } else
                    x->ksb[kk] = 0;
            }
            ksb = x->ksb[kk];
        }
        bu->B = bb >= MAXB ? &x->sb[ksb] : bb >= 0 ? &x->sb[g_b[bb].sb] : &x->sb[0];
        build(bu);
    }
    for (int k = 0; k < x->nrb; k++) {
        RBuilt *r = &x->rb[k];
        r->A = &x->sb[g_b[r->c->a].sb];
        r->B = &x->sb[g_b[r->c->b].sb];
        ragdoll_build(r);
    }
    SPF_ADD(HK_SPF_BUILD_US, ti2);
    SPF_N(HK_SPF_ISOLVED, 1);
    SPF_N(HK_SPF_RECS, x->nsb);
    SPF_N(HK_SPF_CONS, x->nbu);
    SPF_N(HK_SPF_RCONS, x->nrb);
#ifdef GERA_PROF
    for (int k = 0; k < x->nbu; k++) SPF_N(HK_SPF_POINTS, x->bu[k].c->np);
#endif
    SPF_T(ti3);
    /* the schema in the order the constraints joined the world */
    uint16_t *ent = x->ent;
    int ne = 0;
    for (int i = 0, j = 0; i < x->nbu || j < x->nrb;)
        ent[ne++] = (j >= x->nrb || (i < x->nbu && x->bu[i].c->order < x->rb[j].c->order)) ? (uint16_t)i++
                                                                                           : (uint16_t)(0x8000 | j++);
    for (int it = 0; it < ITER; it++) {
        for (int k = 0; k < ne; k++) {
            if (ent[k] & 0x8000)
                ragdoll_solve(&x->rb[ent[k] & 0x7fff]);
            else
                solve_one(&x->bu[ent[k]]);
        }
        for (int s = 0; s < x->nsb; s++) { /* the schema's end (type 0): the velocity sums */
            SB *b = &x->sb[s];
            if (it == 0) {
                memcpy(b->sv, b->v, 16);
                memcpy(b->sw, b->w, 16);
            } else
                for (int q = 0; q < 4; q++) {
                    b->sv[q] += b->v[q];
                    b->sw[q] += b->w[q];
                }
        }
        for (int k = 0; k < ne; k++) {
            if (ent[k] & 0x8000)
                fill_angular_rhs(&x->rb[ent[k] & 0x7fff]);
            else
                rhs_update(&x->bu[ent[k]]);
        }
    }
    SPF_ADD(HK_SPF_ITER_US, ti3);
    SPF_T(ti4);
    for (int k = 0; k < x->nrb; k++) rresults(&x->rb[k]);
    /* the results: the impulses and right-hand sides x dt / iterations into the properties */
    for (int k = 0; k < x->nbu; k++) {
        Built *bu = &x->bu[k];
        Cons *c = bu->c;
        for (int i = 0; i < c->np; i++) {
            c->pr[i][0] = bu->acc[i];
            c->pr[i][1] = bu->j[i].lin[3] * g_dti;
        }
        if (bu->fric) {
            c->atom[1] = bu->facc[0];
            c->atom[2] = bu->f[0].lin[3] * g_dti;
            c->atom[3] = bu->facc[1];
            c->atom[4] = bu->f[1].lin[3] * g_dti;
            if (bu->fric == 8) {
                c->atom[5] = bu->facc[2];
                c->atom[6] = bu->f[2].ab[3] * g_dti;
            }
        }
    }
    for (int n = 0; n < nmb; n++) {
        int i = mb[n];
        if (g_b[i].used && g_b[i].active) motion_solved(&g_b[i], &x->sb[g_b[i].sb]);
    }
    SPF_ADD(HK_SPF_RESULT_US, ti4);
}
/* the keyframed motion's force reset for the parts the island runs gave a record (any order: it sets 0) */
static void kf_force_reset(IslCtx *x) {
    for (int k = 0; k < MAXK; k++)
        if (x->kfz[k]) {
            x->kfz[k] = 0;
            memset(g_b[MAXB + k].force, 0, 16);
        }
}
/* the step's islands, in root order on the main thread (GERA: serial; on the Vita this
 * measured faster than a worker-thread dispatch at every island size seen) */
static void isl_run_all(float dt) {
    PFC(HK_PF_ISL, g_nroots);
    for (int r = 0; r < g_nroots; r++) isl_run(&g_ix0, g_roots[r], dt);
    kf_force_reset(&g_ix0);
}
/* (GERA) the dynamic bodies against the placed objects' parts: the old loop called
 * collide_keyed for every used part k (ascending) and every dynamic body i (ascending) with i active or k moving; on
 * 1_40 ~600 calls a step, all of them out at the filter / AABB test, reading every part's ~500-byte record. This runs
 * the same calls in the same order, minus calls that are certainly no-ops, decided a group of BGRP parts at a time:
 *  - a group with no used part: the old loop skipped each of its slots (!K->used);
 *  - body i inactive and no part of the group moving: the old loop skipped every pair (!A->active && !K->moving), and i
 *    cannot be woken inside the group (only its own collide_keyed with a moving part wakes it);
 *  - the group's union AABB apart from i's AABB (aabb_apart, monotone in the other box: each part's box lies inside the
 *    union, so it is apart from i too; groups with a NaN / denormal bound are never skipped), and i has no constraint
 *    with any part of the group (from i's constraint chain): each call would only have run pair_drop, which finds
 * nothing. i's AABB: the old loop called body_aabb_once(i) for an inactive i before its first call, which comes only
 * from a moving part, so exactly when any used part moves; i's frame does not change in this stage, so it is made here
 * up front, once (idempotent per step: g_agen). Constraints made or dropped by the calls concern only their own pair
 * (i, k). */
static void keyed_pairs(const int *dyn, int nd) {
    static uint8_t hasc[MAXB][NGRP]; /* (i: by dyn index) a constraint with a part of the group */
    int anymov = 0;
    for (int g = MAXB / BGRP; g < NGRP; g++) anymov |= (g_grp[g].flags & 5u) == 5u;
    for (int n = 0; n < nd; n++) {
        int i = dyn[n];
        memset(hasc[n], 0, sizeof(hasc[n]));
        for (int c = g_chead[i]; c; c = g_cnext[c - 1]) {
            int b = g_c[c - 1].b;
            if (b >= MAXB && b < NB) hasc[n][b / BGRP] = 1;
        }
        if (anymov && !g_b[i].active) body_aabb_once(i);
    }
    uint8_t skip[MAXB];
    for (int g = MAXB / BGRP; g < NGRP; g++) {
        const BGrp *G = &g_grp[g];
        if (!(G->flags & 1u)) continue; /* no used part */
        int any = 0;
        for (int n = 0; n < nd; n++) {
            const Body *A = &g_b[dyn[n]];
            skip[n] = (!A->active && !(G->flags & 4u)) ||
                      (!(G->flags & 2u) && !hasc[n][g] && aabb_apart(A->bmin, A->bmax, G->gmin, G->gmax));
            any |= !skip[n];
#ifdef GERA_PROF
            if (skip[n]) SPF_N(HK_SPF_KEY_GSKIP, 1);
#endif
        }
        if (!any) continue;
        for (int k = g * BGRP; k < g * BGRP + BGRP && k < NB; k++) {
            Body *K = &g_b[k];
            if (!K->used) continue;
            for (int n = 0; n < nd; n++) {
                if (skip[n]) continue;
                int i = dyn[n];
                Body *A = &g_b[i];
                if (!A->active && !K->moving) continue;
                if (!A->active) body_aabb_once(i);
                WDH("collide with a placed object's part", i, k);
                collide_keyed(i, k);
                SPF_N(HK_SPF_KEY_N, 1);
            }
        }
    }
}
static void world_step(float dt) {
#ifdef GERA_WD
    eagl_wd_hk_steps++;
#endif
    PFC(HK_PF_STEPS, 1);
    g_dt = dt;
    g_idt = 1.0f / dt;
    g_dti = dt * (1.0f / ITER);
    g_idti = (float)ITER * g_idt;
    /* collide: the active bodies' AABBs (the tolerance's half), the narrowphase */
    g_agen++;
    for (int i = 0; i < MAXB; i++)
        if (g_b[i].used && g_b[i].active) body_aabb_once(i);
    PMH("physics: collide with the world");
    for (int i = 0; i < MAXB; i++)
        if (g_b[i].used && g_b[i].active) {
            WDH("collide with the world", i, -1);
            collide_static(i);
        }
    PMH("physics: collide pairs");
    /* (GERA) the pairs of used bodies only: the old loop ran all 8,128 slot pairs (i < j < MAXB) and acted
     * only where both were used. The used bodies listed in ascending order give the same pairs in the same order (i
     * ascending, then j ascending), with the activity test made at the same point, just before each pair, as before
     * (a call can wake its bodies, which changes the later pairs' test). No call adds or removes a body. */
    int pu[MAXB], npu = 0;
    for (int i = 0; i < MAXB; i++)
        if (g_b[i].used) pu[npu++] = i;
    for (int a = 0; a < npu; a++)
        for (int b = a + 1; b < npu; b++) {
            int i = pu[a], j = pu[b];
            if (g_b[i].active || g_b[j].active) {
                WDH("collide a pair", i, j);
                if (!g_b[i].active) body_aabb_once(i);
                if (!g_b[j].active) body_aabb_once(j);
                collide_pair(i, j);
                SPF_N(HK_SPF_PAIR_N, 1);
            }
        }
    PMH("physics: placed objects' parts");
    /* the placed objects' parts (keyframed): against the dynamic bodies, when either side moves */
    int dyn[MAXB], nd = 0;
    for (int i = 0; i < MAXB; i++)
        if (g_b[i].used) dyn[nd++] = i;
    if (g_bpk_off) { /* (the packed copy off after a self-check mismatch) as before */
        for (int k = MAXB; nd && k < NB; k++) {
            Body *K = &g_b[k];
            if (!K->used) continue;
            for (int n = 0; n < nd; n++) {
                int i = dyn[n];
                Body *A = &g_b[i];
                if (!A->active && !K->moving) continue;
                if (!A->active) body_aabb_once(i);
                WDH("collide with a placed object's part", i, k);
                collide_keyed(i, k);
                SPF_N(HK_SPF_KEY_N, 1);
            }
        }
    } else if (nd)
        keyed_pairs(dyn, nd);
    WDH("islands", -1, -1);
    PMH("physics: islands and solve");
    /* islands: the active bodies joined by constraints between bodies */
    PMH("physics: islands: union-find and wake");
    for (int i = 0; i < MAXB; i++) g_isl[i] = i;
    for (int i = 0; i < MAXC; i++) {
        Cons *c = &g_c[i];
        if (c->used && c->inworld && c->b >= 0 && c->b < MAXB) {
            int x = isl_find(c->a), y = isl_find(c->b);
            if (x != y) g_isl[y > x ? y : x] = y > x ? x : y;
        }
    }
    for (int i = 0; i < MAXR; i++) {
        RCons *c = &g_r[i];
        if (c->used && c->inworld) {
            int x = isl_find(c->a), y = isl_find(c->b);
            if (x != y) g_isl[y > x ? y : x] = y > x ? x : y;
        }
    }
    /* an island is active or inactive as a whole (a body woken by an impulse or a touch wakes its island) */
    {
        static uint8_t wake[MAXB];
        memset(wake, 0, sizeof(wake));
        for (int i = 0; i < MAXB; i++)
            if (g_b[i].used && g_b[i].active) wake[isl_find(i)] = 1;
        for (int i = 0; i < MAXB; i++)
            if (g_b[i].used && wake[isl_find(i)]) g_b[i].active = 1;
    }
    /* integrate per island: the deactivation check, else solve + integrate.
     * (GERA) each island's members are listed once, in index order (isl_lists), instead of every slot being scanned for
     * every island; they run in root order (isl_run_all), the keyframed parts' force reset after them (kf_force_reset)
     */
    PMH("physics: islands: lists and roots");
    isl_lists();
    g_nroots = 0;
    for (int root = 0; root < MAXB; root++)
        if (g_b[root].used && g_b[root].active && isl_find(root) == root) g_roots[g_nroots++] = root;
    PMH("physics: islands: solve");
    isl_run_all(dt);
    PMH("physics: keyframed parts follow");
    /* the keyframed parts follow their velocities (the motion's integration; the hard keyframe set them for the frame)
     */
    for (int k = MAXB; k < NB; k++) {
        Body *K = &g_b[k];
        if (!K->used) continue;
        if (K->moving) {
            SPF_N(HK_SPF_KMOVE, 1);
            float v[4], w[4];
            memcpy(v, K->v, 16);
            memcpy(w, K->w, 16);
            motion_pos(K, v, w);
            keyed_aabb(K);
        } else if (K->pcom[3] != 0.0f || memcmp(K->pcom, K->com, 12)) {
            memcpy(K->pcom, K->com, 12);
            K->pcom[3] = 0.0f;
        }
    }
    g_steps++;
}

void hk_step_vblanks(float vb) {
    if (!g_cw) return;
    if (vb > VB_MAX) vb = VB_MAX;
    int any = 0;
    for (int i = 0; i < NB; i++) any |= g_b[i].used;
    if (!any) return;
    while (vb > 0.0f) {
        SPF_N(HK_SPF_STEPS, 1);
        world_step((vb > 1.0f ? 1.0f : vb) * VB_DT);
        vb -= 1.0f;
        WDH("between steps", -1, -1);
        PMH("physics: between steps");
#ifdef GERA_PROF
        for (int i = 0; i < MAXC; i++)
            if (g_c[i].used && g_c[i].inworld) hk_pfc[HK_PF_POINTS] += (unsigned)g_c[i].np;
#endif
    }
}

void hk_stats(int *bodies, int *active, int *constraints, int *points, uint32_t *steps) {
    int nb = 0, na = 0, nc = 0, np = 0;
    for (int i = 0; i < MAXB; i++)
        if (g_b[i].used) {
            nb++;
            na += g_b[i].active;
        }
    for (int i = 0; i < MAXC; i++)
        if (g_c[i].used && g_c[i].inworld) {
            nc++;
            np += g_c[i].np;
        }
    if (bodies) *bodies = nb;
    if (active) *active = na;
    if (constraints) *constraints = nc;
    if (points) *points = np;
    if (steps) *steps = g_steps;
}
/* hkRigidBody::setMotionType(KEYFRAMED): the ragdoll's key body below z -250. GERA: the
 * velocities are kept and the body is woken; the swap of the motion object itself is not modelled. */
void hk_body_set_keyframed(int id) {
    if (id < 0 || id >= NB || !g_b[id].used) return;
    g_b[id].keyed = 1;
    g_b[id].active = 1;
}
int hk_body_state(int id, float pos[3], float vel[3], float angvel[3], int *npoints) {
    if (id < 0 || id >= NB || !g_b[id].used) return 0;
    const Body *b = &g_b[id];
    if (pos) memcpy(pos, b->org, 12);
    if (vel) memcpy(vel, b->v, 12);
    if (angvel) memcpy(angvel, b->w, 12);
    if (npoints) {
        int n = 0;
        for (int i = 0; i < MAXC; i++)
            if (g_c[i].used && (g_c[i].a == id || g_c[i].b == id)) n += g_c[i].np;
        *npoints = n;
    }
    return 1;
}
/* (tests) a ragdoll constraint's pivot error: the distance between A's and B's pivots in the world */
int hk_ragdoll_cons_error(int id, float *err) {
    if (id < 0 || id >= MAXR || !g_r[id].used) return 0;
    const RCons *c = &g_r[id];
    const Body *A = &g_b[c->a], *B = &g_b[c->b];
    float pa[3], pb[3];
    rotate(A->R, c->piv[0], pa);
    rotate(B->R, c->piv[1], pb);
    float d[3];
    for (int k = 0; k < 3; k++) d[k] = (pa[k] + A->org[k]) - (pb[k] + B->org[k]);
    *err = sqrtf(dot3(d, d));
    return 1;
}
/* (log) the placed objects' part bodies: parts, their shapes, those moving this step */
/* (host tests) a placed object's part body: its world bounds (last step) and its shapes by kind (box, capsule, sphere);
 * 0 when id is not a part body */
int hk_keyed_info(int id, float bmin[3], float bmax[3], int kinds[3], int *moving) {
    if (id < MAXB || id >= NB || !g_b[id].used || g_b[id].kind != 2) return 0;
    Body *b = &g_b[id];
    keyed_aabb(b);
    memcpy(bmin, b->bmin, 12);
    memcpy(bmax, b->bmax, 12);
    kinds[0] = kinds[1] = kinds[2] = 0;
    for (int k = 0; k < b->nkid; k++) {
        int t = g_kid[b->kid0 + k].sh.type;
        kinds[t == GSK_BOX ? 0 : t == GSK_CAPSULE ? 1 : 2]++;
    }
    if (moving) *moving = b->moving;
    return 1;
}
void hk_keyed_stats(int *parts, int *kids, int *moving) {
    int np = 0, nk = 0, nm = 0;
    for (int i = MAXB; i < NB; i++)
        if (g_b[i].used) {
            np++;
            nk += g_b[i].nkid;
            nm += g_b[i].moving;
        }
    if (parts) *parts = np;
    if (kids) *kids = nk;
    if (moving) *moving = nm;
}

/* ------------------------------------------------------------------ the bodies as the character proxies see them
 * (step 6): the phantom's cast reaches every body its broadphase AABB overlaps; a list-shape body (a dump
 * object, a placed object's collision part) is cast child by child in key order, each child's motion state
 * the body's x the child's transform; a ragdoll capsule is a leaf */
static int body_mtype(const Body *b);
uint32_t hk_bpk_stat[4];
#ifdef GERA_PROF
/* (profile builds) hk_visit_bodies by part, us: 0 calls, 1 whole call, 2 self-checks, 3 the scan (visits
 * taken out), 4 groups tested, 5 visits (shapes and callbacks), 6 bodies visited, 7 self-checks run */
uint64_t hk_bpk_meas[8];
uint64_t eagl_gpf_now(void);
#define BPM_T(v) uint64_t v = eagl_gpf_now()
#else
#define BPM_T(v) ((void)0)
#endif
/* per-group bounds: the slots in groups of BGRP, each group keeping the union of its used members' AABBs.
 * A query box apart from the union on an axis (union max < query min, or union min > query max)
 * is apart from every member: each member's bound lies inside the union in float order, so the member's own test fails
 * on that axis too. A group holding a NaN or denormal bound (NaN compares unordered; a denormal may be flushed when the
 * VFP runs with FZ) is "special" and never skipped: its members are tested one by one, as before. A query corner that
 * is NaN makes every comparison false, so no group is skipped (as no slot was). The visit order (index order) is
 * unchanged. */
static int bpk_odd(float f) { /* NaN or denormal */
    uint32_t u;
    memcpy(&u, &f, 4);
    u &= 0x7fffffffu;
    return u > 0x7f800000u || (u != 0 && u < 0x00800000u);
}
static void grp_make(int g, BGrp *o) {
    memset(o, 0, sizeof(*o));
    for (int i = g * BGRP; i < g * BGRP + BGRP && i < NB; i++) {
        const BPk *p = &g_bpk[i];
        if (!(p->used & 1u)) continue;
        if (p->used & 2u) o->flags |= 4u; /* a moving part */
        int odd = 0;
        for (int a = 0; a < 3; a++) odd |= bpk_odd(p->bmin[a]) | bpk_odd(p->bmax[a]);
        if (odd) {
            o->flags |= 3u;
            continue;
        }
        if (!(o->flags & 1u)) {
            memcpy(o->gmin, p->bmin, 12);
            memcpy(o->gmax, p->bmax, 12);
            o->flags |= 1u;
            continue;
        }
        for (int a = 0; a < 3; a++) {
            if (p->bmin[a] < o->gmin[a]) o->gmin[a] = p->bmin[a];
            if (p->bmax[a] > o->gmax[a]) o->gmax[a] = p->bmax[a];
        }
    }
    /* (not used: the group is always scanned) */
    if (o->flags & 2u) {
        memset(o->gmin, 0, 12);
        memset(o->gmax, 0, 12);
    }
}
static void bpk_sync(int i) {
    const Body *b = &g_b[i];
    BPk *p = &g_bpk[i];
    p->used = (b->used ? 1u : 0u) | (b->used && b->moving ? 2u : 0u); /* bit 1: used, bit 2: a moving part */
    p->layer = b->layer;
    memcpy(p->bmin, b->bmin, 12);
    memcpy(p->bmax, b->bmax, 12);
    if ((p->used & 1u) && i >= g_bpk_hi) g_bpk_hi = i + 1;
    grp_make(i / BGRP, &g_grp[i / BGRP]);
}
static void bpk_sync_b(const Body *b) { /* (only ever g_b's records; checked) */
    uintptr_t o = (uintptr_t)b - (uintptr_t)g_b;
    if (o < sizeof(g_b) && o % sizeof(Body) == 0) bpk_sync((int)(o / sizeof(Body)));
}
/* the copy against g_b, bit for bit (a NaN box compares as its bits, as the scans' comparisons see the same floats),
 * and each group against what grp_make makes of the copy now */
static int bpk_check(void) {
    int bad = 0;
    for (int i = 0; i < NB; i++) {
        const Body *b = &g_b[i];
        const BPk *p = &g_bpk[i];
        if ((b->used != 0) != ((p->used & 1u) != 0) || (b->used && i >= g_bpk_hi)) {
            bad = 1;
            break;
        }
        if (b->used && (b->moving != 0) != ((p->used & 2u) != 0)) {
            bad = 1;
            break;
        }
        if (b->used && (b->layer != p->layer || memcmp(b->bmin, p->bmin, 12) || memcmp(b->bmax, p->bmax, 12))) {
            bad = 1;
            break;
        }
    }
    for (int g = 0; g < NGRP && !bad; g++) {
        BGrp e;
        grp_make(g, &e);
        if (memcmp(&e, &g_grp[g], sizeof(e))) bad = 1;
    }
    hk_bpk_stat[0]++;
    if (bad) {
        hk_bpk_stat[1]++;
        g_bpk_off = 1;
    }
    return !bad;
}
/* one body handed to the visitor: its shapes in the world, as the scan always built them */
static void visit_one(int i, HkBodyVisitFn fn, void *ctx, GskShape *sh, GskBody *bd) {
    const Body *b = &g_b[i];
    GskBody base;
    gbody(b, &base);
    int n = 0, list = 1;
    if (b->kind == 2) {
        for (int j = 0; j < b->nkid && n < 64; j++, n++) {
            const Kid *d = &g_kid[b->kid0 + j];
            sh[n] = d->sh;
            bd[n] = base;
            gsk_xf_mul(&bd[n].xf, &base.xf, &d->xf);
        }
    } else if (b->kind == 1) {
        capsule_shape(b, &sh[0]);
        bd[0] = base;
        n = 1;
        list = 0;
    } else {
        Kids k;
        kids_of(b, &k);
        for (; n < k.n; n++) {
            sh[n] = k.sh[n];
            bd[n] = k.bd[n];
        }
    }
    fn(ctx, i, b->layer, body_mtype(b), list, n, sh, bd);
}
/* filter: when set, a body whose layer coll_filter(layer, body layer) rejects is skipped before its shapes are built
 * (cast_body's first test is that same pure call: it returned without using them) */
void hk_visit_bodies(const float mn[3], const float mx[3], int filter, uint32_t layer, HkBodyVisitFn fn, void *ctx) {
    static GskShape sh[64];
    static GskBody bd[64];
    static uint32_t calls;
#ifdef GERA_PROF
    BPM_T(m0);
    uint64_t mv = 0;
    uint32_t ng = 0, ns = 0;
    if (!g_bpk_off && ++calls % 256 == 0) {
        bpk_check();
        hk_bpk_meas[7]++;
    }
    BPM_T(m1);
    hk_bpk_meas[2] += m1 - m0;
#else
    if (!g_bpk_off && ++calls % 1024 == 0) bpk_check();
#endif
    /* the query box in locals (the visitor's stores could otherwise make the compiler reload it every slot) */
    const float q0 = mn[0], q1 = mn[1], q2 = mn[2], Q0 = mx[0], Q1 = mx[1], Q2 = mx[2];
#define VB_NOTE(i) ((void)0)
#ifdef GERA_PROF
#define VB_VISIT(i)                                                                                                    \
    do {                                                                                                               \
        BPM_T(v0);                                                                                                     \
        VB_NOTE(i);                                                                                                    \
        visit_one((i), fn, ctx, sh, bd);                                                                               \
        BPM_T(v1);                                                                                                     \
        mv += v1 - v0;                                                                                                 \
        hk_bpk_meas[6]++;                                                                                              \
    } while (0)
#else
#define VB_VISIT(i)                                                                                                    \
    do {                                                                                                               \
        VB_NOTE(i);                                                                                                    \
        visit_one((i), fn, ctx, sh, bd);                                                                               \
    } while (0)
#endif
    if (!g_bpk_off) {
        int hi = g_bpk_hi;
        for (int g = 0; g * BGRP < hi; g++) {
            const BGrp *G = &g_grp[g];
            if (!(G->flags & 1u)) continue; /* no used member */
#ifdef GERA_PROF
            ng++;
#endif
            if (!(G->flags & 2u) && (G->gmax[0] < q0 || G->gmin[0] > Q0 || G->gmax[1] < q1 || G->gmin[1] > Q1 ||
                                     G->gmax[2] < q2 || G->gmin[2] > Q2))
                continue;
            int e = g * BGRP + BGRP < hi ? g * BGRP + BGRP : hi;
            for (int i = g * BGRP; i < e; i++) { /* the same tests on the same values, from the copy */
                const BPk *p = &g_bpk[i];
                if (!(p->used & 1u)) continue;
#ifdef GERA_PROF
                ns++;
#endif
                if (p->bmax[0] < q0 || p->bmin[0] > Q0 || p->bmax[1] < q1 || p->bmin[1] > Q1 || p->bmax[2] < q2 ||
                    p->bmin[2] > Q2)
                    continue;
                if (filter && !coll_filter(layer, p->layer)) {
#ifdef GERA_PROF
                    hk_bpk_stat[3]++;
#endif
                    continue;
                }
                VB_VISIT(i);
            }
        }
    } else { /* (after a self-check mismatch) the old scan, from g_b */
        for (int i = 0; i < NB; i++) {
            const Body *b = &g_b[i];
            if (!b->used) continue;
            if (b->bmax[0] < mn[0] || b->bmin[0] > mx[0] || b->bmax[1] < mn[1] || b->bmin[1] > mx[1] ||
                b->bmax[2] < mn[2] || b->bmin[2] > mx[2])
                continue;
            if (filter && !coll_filter(layer, b->layer)) continue;
            VB_VISIT(i);
        }
    }
#undef VB_VISIT
#undef VB_NOTE
#ifdef GERA_PROF
    {
        BPM_T(m2);
        hk_bpk_meas[0]++;
        hk_bpk_meas[1] += m2 - m0;
        hk_bpk_meas[3] += (m2 - m1) - mv;
        hk_bpk_meas[4] += ng;
        hk_bpk_meas[5] += mv;
        hk_bpk_stat[2] += ns;
    }
#endif
}
/* the motion's type: 6 keyframed (the placed parts, a falling ragdoll), 7 fixed (a ragdoll body of mass 0:
 * hkFixedRigidMotion), else 4 (hkBoxMotion) */
static int body_mtype(const Body *b) {
    return (b->kind == 2 || b->keyed) ? 6 : (b->kind == 1 && b->inv[3] == 0.0f) ? 7 : 4;
}
int hk_body_motion_type(int id) {
    return id >= 0 && id < NB && g_b[id].used ? body_mtype(&g_b[id]) : 7;
}
/* the box motion's getInertiaInvWorld: the columns scaled by the local inverse inertia,
 * s_k = c_k inv_k, times the transposed rotation: out_j = (s0 c0[j] + s1 c1[j]) + s2 c2[j];
 * the centre of mass (+0x70) and the inverse mass (+0x2c) */
void hk_body_inv_inertia_world(int id, float M[12]) {
    memset(M, 0, 48);
    if (id < 0 || id >= NB || !g_b[id].used) return;
    const Body *b = &g_b[id];
    float S[12];
    for (int k = 0; k < 3; k++)
        for (int i = 0; i < 4; i++) S[4 * k + i] = b->inv[k] * b->R[4 * k + i];
    for (int j = 0; j < 3; j++) {
        float bj[3] = { b->R[j], b->R[4 + j], b->R[8 + j] }; /* the transposed rotation's column j */
        for (int i = 0; i < 4; i++) M[4 * j + i] = (S[i] * bj[0] + S[4 + i] * bj[1]) + S[8 + i] * bj[2];
    }
}
void hk_body_com(int id, float c[4]) {
    memset(c, 0, 16);
    if (id >= 0 && id < NB && g_b[id].used) memcpy(c, g_b[id].com, 16);
}
float hk_body_inv_mass(int id) {
    return id >= 0 && id < NB && g_b[id].used ? g_b[id].inv[3] : 0.0f;
}
void hk_body_point_velocity(int id, const float p[3], float v[3]) {
    v[0] = v[1] = v[2] = 0.0f;
    if (id >= 0 && id < NB && g_b[id].used) point_velocity(&g_b[id], p, v);
}
int hk_body_kf_moving(int id) {
    if (id < 0 || id >= NB || !g_b[id].used) return 0;
    const Body *b = &g_b[id];
    return (b->v[0] * b->v[0] + b->v[1] * b->v[1]) + b->v[2] * b->v[2] > 0.0f;
}

#ifdef GSK_TRACE
/* emulator tests only: a box-motion body from raw state, and its velocities back */
int hk_trace_body(const float R[12], const float inv[4], const float com[4], const float v[4], const float w[4]) {
    for (int i = 0; i < MAXB; i++) {
        if (g_b[i].used) continue;
        Body *b = &g_b[i];
        memset(b, 0, sizeof(*b));
        b->used = 1;
        b->active = 1;
        bpk_sync(i);
        memcpy(b->R, R, 48);
        memcpy(b->inv, inv, 16);
        memcpy(b->com, com, 16);
        memcpy(b->v, v, 16);
        memcpy(b->w, w, 16);
        return i;
    }
    return -1;
}
void hk_trace_body_get(int id, float v[4], float w[4]) {
    memcpy(v, g_b[id].v, 16);
    memcpy(w, g_b[id].w, 16);
    memset(&g_b[id], 0, sizeof(Body));
    bpk_sync(id);
}
#endif

/* the level's teardown: the Havok world (the world and its bodies, constraints, agents, islands);
 * every static of the level's as at the process start (eagl_reset.h) */
// clang-format off
#define HK_WORLD_FREE_INIT(X)                                                                                          \
    X(g_nq) X(g_isl) X(g_chead) X(g_cnext) X(g_out) X(g_outc) X(g_aabb_gen) X(g_agen) X(g_dt) X(g_idti) X(g_order)     \
    X(g_dti) X(g_cw) X(g_steps) X(g_gen) X(g_nkid)
// clang-format on
// clang-format off
#define HK_WORLD_FREE_ZERO(X)                                                                                          \
    X(g_q) X(g_ga) X(g_bb) X(g_c) X(g_ct) X(g_kid) X(g_b) X(g_r) X(g_outp) X(g_ix0) X(g_lb) X(g_lc) X(g_lr) X(g_lbo)   \
    X(g_lco) X(g_lro) X(g_roots) X(g_nroots) X(g_lrb) X(g_lrc) X(g_lrr)
// clang-format on
LEVEL_STATE(HK_WORLD_FREE_INIT, HK_WORLD_FREE_ZERO)
void hk_world_free(void) {
    level_state_reset();
}
