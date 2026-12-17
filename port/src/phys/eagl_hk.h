/* The Havok 2 rigid-body pipeline as GoldenEye: Rogue Agent uses it for dump objects (dropped guns), ported from the
 * original game. Original GERA code. Only what the engine uses for dump objects: hkBoxMotion bodies with the list shape of (four
 * spheres and a box), contacts against GERA's triangle world (the .cdb sections' fixed MOPP bodies, radius 0.05) and
 * between bodies, the simple contact constraint, its Jacobian
 * builder, the solver (4 iterations, tau 0.6, damping 1), the box motion's integration and the spatial deactivator. */
#pragma once
#include <stdint.h>
#include "phys/player.h"

/* the world (hkWorldCinfo with gravity (0, 0, -9.8), tau 0.6,
 * collisionTolerance 0.1) over GERA's triangle world; drops every body */
/* (logging builds) the world step's stage for the watchdog: the stage, its bodies (-1 none), the last triangle query's
 * size and the steps so far */
extern volatile const char *eagl_wd_hk;
extern volatile int eagl_wd_hk_a, eagl_wd_hk_b, eagl_wd_hk_nq;
extern volatile unsigned eagl_wd_hk_steps;
extern void (*hk_prof_mark)(const char *label); /* (GERA_PROF builds) the profiler's section mark */
/* (GERA_PROF builds) the world step's workload since the last reset: steps, bodies against the world, their triangle
 * candidates, body pairs and keyed pairs past the AABB test, their leaf (shape) pairs and part tests, contact points */
enum {
    HK_PF_STEPS,
    HK_PF_STATIC,
    HK_PF_TRIS,
    HK_PF_PAIRS,
    HK_PF_LEAVES,
    HK_PF_KEYED,
    HK_PF_KIDS,
    HK_PF_POINTS,
    /* the world stage's work: moving triangles tested by the bodies' queries, the static keys, agent_get's compares,
     * agents made, agents refused (the constraint's MAXAG full), the agent pools' free-slot scan steps, the contact
     * id map's scan steps (cons_add / cons_remove) */
    HK_PF_DYN,
    HK_PF_QSTATIC,
    HK_PF_AGSCAN,
    HK_PF_AGNEW,
    HK_PF_AGFULL,
    HK_PF_SLOT,
    HK_PF_MAP,
    /* the island stage: islands (roots) run */
    HK_PF_ISL,
    HK_PF_N
};
#ifdef GERA_PROF
/* (profile builds) the world step's split (eagl_hk.c hk_spf; times in us): steps; collide_pair calls and their
 * time (not timed); collide_keyed calls, those out at the filter / AABB, their time (idem); islands run, deactivated,
 * without constraints, solved; their bodies; the deactivation checks, the constraint gathering, the records +
 * Jacobians, the 4 iterations, the results + integration (us); solver records, contact constraints, ragdoll
 * constraints, contact points; moving keyframed parts; timed regions */
enum {
    HK_SPF_STEPS,
    HK_SPF_PAIR_N,
    HK_SPF_PAIR_US,
    HK_SPF_KEY_N,
    HK_SPF_KEY_OUT,
    HK_SPF_KEY_US,
    HK_SPF_ISL,
    HK_SPF_IDEACT,
    HK_SPF_IFREE,
    HK_SPF_ISOLVED,
    HK_SPF_IBODIES,
    HK_SPF_DEACT_US,
    HK_SPF_GATHER_US,
    HK_SPF_BUILD_US,
    HK_SPF_ITER_US,
    HK_SPF_RESULT_US,
    HK_SPF_RECS,
    HK_SPF_CONS,
    HK_SPF_RCONS,
    HK_SPF_POINTS,
    HK_SPF_KMOVE,
    HK_SPF_KEY_GSKIP,
    HK_SPF_REG,
    HK_SPF_N
};
extern uint64_t hk_spf[HK_SPF_N];
#endif
extern unsigned hk_pfc[HK_PF_N];
void hk_world_init(const CollWorld *cw);
uint32_t hk_world_gen(void); /* counts hk_world_init: bodies of an older world are gone */
/* a dump object's body (with no collision set ->, added): the object's
 * world matrix M (row vectors, translation in M[12..14]) and its model's bounding box.
 * The body's filter is 0 (the cinfo's); then sets layer 15 through the object (hk_body_set_layer).
 * Returns the body id, -1 when the pool is full. */
int hk_dump_body_create(const float M[16], const float bmin[3], const float bmax[3]);
void hk_body_remove(int id);
/* a fixed body (a .cdb section, player.h CollBody) left the world: its contact constraints are deleted */
void hk_fixed_body_removed(uint32_t id);
/* the object's world matrix from its body: the body's rotation, its origin minus the rotated box centre */
void hk_body_object_matrix(int id, float M[16]);
int hk_body_active(int id);
/* the physics part of the world update: vblanks of 1/59.94 s (clamped to 6), one hkWorld::stepDeltaTime
 * per v-blank, the last one with the remaining fraction */
void hk_step_vblanks(float vblanks);
/* ragdolls: a capsule body from a to b in the body's space, radius r, mass, friction,
 * collision layer; M its frame (row vectors). -1 when the pool is full. */
int hk_capsule_body_create(const float M[16], const float a[3], const float b[3], float r, float mass, float fric,
                           uint32_t layer);
/* the ragdoll constraint between bodies a (child) and b (parent): pivots, plane and
 * twist axes in the bodies' spaces, the cone's cosine, the plane's sines, the twist range (radians), friction torque */
int hk_ragdoll_cons_create(int a, int b, const float pivA[3], const float pivB[3], const float planeA[3],
                           const float planeB[3], const float twistA[3], const float twistB[3], float cone_min,
                           float plane_min, float plane_max, float twist_min, float twist_max, float fric);
void hk_body_set_transform(int id, const float M[16]); /* motion */
void hk_body_matrix(int id, float M[16]);              /* the body's frame, row vectors */
float hk_body_mass(int id);
/* motion: 4 box, 6 keyframed, 7 fixed */
int hk_body_motion_type(int id);
void hk_body_inv_inertia_world(int id, float M[12]);                    /* motion: three columns */
void hk_body_com(int id, float c[4]);                                   /* motion +0x70 */
float hk_body_inv_mass(int id);                                         /* motion +0x2c */
void hk_body_point_impulse(int id, const float J[3], const float p[3]); /* motion */
void hk_body_linear_impulse(int id, const float J[3]);                  /* motion */
void hk_body_apply_force(int id, const float F[4]);                     /* wake, motion */
uint32_t hk_body_layer(int id);                                         /* rigid body +0x28 */
/* a ray against a dump object's body (its hkListShape: four hkTransformShape(sphere), the box), as the
 * bullets' collector takes it: 1 when its first strict minimum beats best; frac, the world normal */
/* an unrotated sphere body hit by the ray a -> e (in its frame); the eye shields' */
int hk_ray_sphere_world(const float a[3], const float e[3], const float c[3], float r, float *frac, float n[3]);
int hk_ray_capsule_world(const float a[3], const float e[3], const float c[3], float z0, float z1, float r, float *frac,
                         float n[3]);
int hk_dump_ray(int id, const float a[3], const float e[3], float early, float best, float *frac, float n[3]);
int hk_ray_dump_shape(const float R[12], const float org[3], int nsph, const float (*sph)[3], float srad,
                      const float half[3],
                      /* (tests) */
                      const float a[3], const float e[3], float early, float best, float *frac, float n[3]);
void hk_body_set_keyframed(int id);
/* a placed object's part body made dynamic (+ setMass: a composite's ragdoll): its new id (the
 * part's id is freed), -1 when the dynamic pool is full */
int hk_part_make_dynamic(int id, float mass, uint32_t layer);
void hk_body_set_layer(int id, uint32_t layer);
void hk_body_add_torque(int id, const float t[3]); /* motion */
/* counters for the log: bodies, active bodies, contact constraints, contact points, steps */
void hk_stats(int *bodies, int *active, int *constraints, int *points, uint32_t *steps);
/* one body's state for the log: origin, linear / angular velocity, contact points; 0 when the id is free */
int hk_body_state(int id, float pos[3], float vel[3], float angvel[3], int *npoints);
int hk_ragdoll_cons_error(int id, float *err); /* (tests) the pivots' distance */
/* the placed objects' collision parts: a keyframed body with the list shape of the part's .mcd
 * (boxes, capsules and spheres), at M (row vectors), collision filter layer. -1 when the pool is full or the
 * .mcd has no shapes. Every part is one, whether its object ever moves or not. */
int hk_keyed_body_create(const float M[16], const uint8_t *mcd, uint32_t size, uint32_t layer);
/* hkKeyFrameUtility::applyHardKeyFrame: the velocities that take the part to M in 1 / invdt seconds (the
 * world steps then integrate it there) */
/* 0: left at rest (or no such part): the same drive again changes nothing */
int hk_keyed_drive(int id, const float M[16], float invdt);
/* (self-check) 1: that drive would leave the part as it is */
int hk_keyed_rests(int id, const float M[16], float invdt);
void hk_keyed_place(int id, const float M[16]);          /* moved there at rest (spawn, reset) */
void hk_keyed_stats(int *parts, int *kids, int *moving); /* (log) part bodies, their shapes, moving now */
/* (host tests) ids 128 .. 1151 */
int hk_keyed_info(int id, float bmin[3], float bmax[3], int kinds[3], int *moving);

/* the bodies for the character proxies' casts (step 6, eagl_proxy.c): each body whose AABB meets [mn, mx] with its
 * collision filter, motion type (6 keyframed, 4 dynamic), list flag (cast child by child, flipped) and its
 * children's shapes and world motion states. Their proxy body ids: HK_PROXY_BODY | id */
#include "phys/eagl_gsk.h"
#define HK_PROXY_BODY 0x20000000u
typedef void (*HkBodyVisitFn)(void *ctx, int id, uint32_t layer, int mtype, int list, int n, const GskShape *sh,
                              const GskBody *bd);
/* filter: when nonzero, bodies that coll_filter(layer, the body's layer) rejects are not visited (GERA) */
void hk_visit_bodies(const float mn[3], const float mx[3], int filter, uint32_t layer, HkBodyVisitFn fn, void *ctx);
#ifdef GERA_PROF
extern uint64_t hk_bpk_meas[8]; /* (measurement) eagl_hk.c: hk_visit_bodies' time by part */
#endif
/* the packed copy's self-checks, mismatches, slots scanned, bodies skipped by the filter */
extern uint32_t hk_bpk_stat[4];
void hk_body_point_velocity(int id, const float p[3], float v[3]);
int hk_body_kf_moving(int id);
void hk_world_free(void); /* the level's teardown: its state as at the start-up */
