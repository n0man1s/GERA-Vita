/* The characters' Havok 2 character proxies and EA's player / NPC physics steps, ported from the original game.
 * Original GERA code.
 *
 *  - hkCharacterProxy (init from cinfo): integrate, updateManifold
 *    extractSurfaceConstraintInfo, surfaceDistance, findSurface,
 *    moveToLinearCastHitPosition, the fraction-to-distance fix, checkSupport;
 *  - the simplex solver (1d, 2d, 3d, driver, sort,
 *    the "still moving into" test);
 *  - EA's proxy listener: processConstraintsCallback (max slope 50 degrees);
 *  - EA's player: proxy creation (capsules, phantom layer 2, cinfo), the physics step (called
 *    from the player update), the commanded speed (translation += speed, not x dt);
 *  - EA's NPCs: proxy creation (a 0.3 sphere, phantom layer 3, the player's cinfo values), the
 *    NPC listener: processConstraintsCallback, the NPC physics step (from the
 *    character update), the post-physics snap;
 *  - the characters' phantoms are obstacles for each other's casts (pair filter: layer 2 meets 3, 3 does not meet 3);
 *  - the phantom's casts: hkShapePhantom::setPositionAndLinearCast (the capsule-triangle agent
 *    reports one closest point per triangle; the cast is Havok's iterative linear cast, early-out 0.01,
 *    20 iterations: GERA computes both geometrically, see eagl_proxy.c). */
#pragma once
#include <stdint.h>
struct CollWorld;

#define HKP_MAX_MANIFOLD 32
#define HKP_MAX_CHARS    64 /* the characters' phantoms in the collision world (player.h CollWorld) */
/* body ids of the characters' phantoms in casts: 0x80000000 | their slot in CollWorld chars (not rigid bodies:
 * velocity 0, priority 0, never a ground body) */
#define HKP_PHANTOM_BODY 0x80000000u

/* hkRootCdPoint (0x30 bytes): the contact {position (w: distance, +0xc), normal (w: the cast fraction, +0x1c)}
 * and the collidable B: here a body id (player.h: coll body ids) and its motion type */
typedef struct {
    float pos[3], dist; /* +0x00 point, +0x0c distance (casts: fraction, then fraction x |path|) */
    float n[3], frac;   /* +0x10 normal (towards the character), +0x1c the cast's fraction */
    uint32_t body;      /* the rigid body (+0x28 root collidable's owner); 0xffffffff none */
    int mtype;          /* its motion type: 6 keyframed, 7 fixed */
    /* the triangle's material (+0x2c shapeKeyB into the body's property 3, the .cdb section's
     * triangles: their fourth u16); -1 for anything without one */
    int mat;
} HkpPoint;

typedef struct HkpProxy {
    /* the phantom's position (the player's feet; an NPC's feet + 0.4); the shape is za..zb above */
    float pos[3];
    float vel[3];                        /* +0x10 */
    float old_disp[3];                   /* +0x20 m_oldDisplacement */
    float dyn_friction, static_friction; /* +0x34 1.0, +0x38 0 (EA's cinfo) */
    float up[3];                         /* +0x40 (0, 0, 1): -gravity normalised */
    float extra_up, extra_down;          /* +0x50 / +0x54: 0 */
    float keep_distance;                 /* +0x58 0.05 */
    float char_radius;                   /* +0x5c 1.0 (the cinfo default; only surfaceDistance uses it) */
    int user_planes;                     /* +0x60 4 */
    /* +0x64 the manifold */
    HkpPoint man[HKP_MAX_MANIFOLD];
    int nman;
    int conservative; /* +0x94 0 */
    /* the shape: a segment za..zb above pos of radius r. The player's capsule (ClsnRadius r, from z
     * r + 0.05 to z r + 1.0; the crouch capsule ends at r + 0.19); an NPC's sphere (radius 0.3 at the
     * phantom's origin, za = zb = 0). pos is the phantom's position: the player's feet; an NPC's feet + 0.4 (its
     * step converts as the original does) */
    float radius, za, zb;
    uint32_t layer; /* the phantom's collision filter: the player layer 2, NPCs 3 */
    int npc;        /* EA's NPC listener instead of the player's */
    int ai;         /* its owner is an AI character: the player's listener flattens its contacts */
    /* EA's listeners: +0x20 cos(max slope), +0x28 the ground body (rigid bodies only), +0x2c the ground material
     * (player only). The player's +0x25 / the NPC's +0x24: all upward contacts too steep (steep_only); the NPC's
     * +0x25 touching anything not walkable (touch_wall) and +0x26 touching walkable ground (touch_ground) */
    float cos_max_slope;
    int steep_only;
    uint32_t ground_body;
    int ground_material;
    int step_material; /* the player step: +0x2c as the integration left it (reads it there) */
    int touch_wall, touch_ground;
    /* the player's +0x480 / an NPC's +0xf00: standing on a non-rising object */
    int on_object;
    /* the player's: supported by a moving body without property 3 (a moving
     * placed object: a lift, a platform); WeaponScoringEvent's drive-by reads it */
    int riding;
    /* the extra velocity the character's step adds after gravity and clears (the player's +0x470:;
     * an NPC's +0xee0): what a CharacterProxy object pushing it adds */
    float ext_v[3];
    /* a placed object's CharacterProxy box: an hkBoxShape (half extents, radius 0) on a simple
     * shape phantom of the object's filter (layer 1), its rows the object's placed rows (ax); no property (not a
     * character: no listener calls for it, and an ownerless ray hit); its listener has no
     * processConstraintsCallback and characterInteractionCallback (hkp_box_touch). box_v: this step's velocity
     * owner: the object, kills: KillsOnImpact */
    int box, owner;
    uint8_t kills;
    float half[3], ax[3][3], box_v[3];
    /* the phantom's broadphase AABB, as its last cast set it (the shape's AABB at the start,
     * grown by the tolerances and the path); bp_on once it has one */
    float bp_mn[3], bp_mx[3];
    int bp_on;
    /* the broadphase pairs kept past a filter change that did not update the world (the dying NPC's filter
     * written straight into its phantom's collidable): the other phantoms it overlapped then, whose pair the old filter
     * had allowed. Each stays until the two AABBs stop overlapping (the broadphase removes the pair; a new pair is
     * filtered by the new layer). Valid only while layer is still keep_layer (a later re-filters the world) */
    const struct HkpProxy *keep[4];
    int nkeep;
    uint32_t keep_layer;
} HkpProxy;

/* hkSurfaceInfo as checkSupport fills it */
typedef struct {
    int supported, sliding;
    float normal[3], velocity[3];
} HkpSurface;

void hkp_init(HkpProxy *p, const float feet[3], float radius);
/* the player's phantom shape: its two capsules, +0x458 standing
 * (z r + 0.05 .. r + 1.0) and +0x45c crouching (z r + 0.05 .. r + 0.19) */
void hkp_set_player_shape(HkpProxy *p, int crouch);
/* the stand-up test of: the phantom's zero-length linear cast at its position (hkLinearCastInput
 * to = the position, maxExtraPenetration 0.01, startPointTolerance 0.01, the start points into an
 * hkAllCdPointCollector); 1 when a start point is deeper than 0.01 (distance < -0.01) */
int hkp_shape_penetrates(const HkpProxy *p, const struct CollWorld *w);
/* an NPC's proxy */
void hkp_init_npc(HkpProxy *p, const float feet[3]);
void hkp_set_position(HkpProxy *p, const float feet[3]);
/* (CFatalState's Enter -> the character's): the proxy's phantom's collision filter info set straight
 * (collidable +0x1c = layer, no hkWorld::updateCollisionFilterOnPhantom): the new layer filters the casts' triangles
 * and every new broadphase pair; the pairs the phantom already has (other characters' phantoms whose AABB overlaps
 * its own, allowed by the old layer) stay until their AABBs separate. w: the world whose phantoms it has (may be NULL)
 */
void hkp_set_filter_info(HkpProxy *p, const struct CollWorld *w, uint32_t layer);
/* the phantom out of the world (coll_char_remove): its kept pairs, and the others' with it, go */
void hkp_forget(const struct CollWorld *w, HkpProxy *p);
/* a CharacterProxy object's proxy: the box of half extents half (each 0.1 where not above 0) with the rows
 * R (3 x 3, the object's placed rows), at pos (the placed translation + the model box's centre, not rotated); the cinfo
 * the defaults, up = -gravity normalised; layer 1 */
void hkp_init_box(HkpProxy *p, const float pos[3], const float half[3], const float R[9], uint32_t layer);
/* a CharacterProxy box's listener, from applySurfaceInteractions on a character's phantom in its
 * manifold (property 0x1300): the host's push and KillsOnImpact */
extern void (*hkp_box_touch)(HkpProxy *box, HkpProxy *other);
/* the processConstraintsCallbacks' contact with a Havok body (hk: the body id without HK_PROXY_BODY): the player's
 * (message 0x7b) / the NPCs' (0x7c), for every manifold point that is one, every call (the solve's
 * iterations and checkSupport); the KillOnImpactComponents (eagl_char.c, eagl_koi.h) */
extern void (*hkp_body_contact)(HkpProxy *p, int hk);
/* hkCharacterProxy's entity-removed listener: the manifold points on a removed rigid body (a compartment's
 * fixed body) go, from the last, the last point moved into the gap */
void hkp_body_removed(HkpProxy *p, uint32_t body);
void hkp_check_support(HkpProxy *p, const struct CollWorld *w, const float dir[3], HkpSurface *s);
void hkp_integrate(HkpProxy *p, const struct CollWorld *w, float dt);

/* EA's player physics step, single player: cmd = the commanded horizontal velocity (moves the
 * object translation by the speeds; the step reads translation - proxy position); *vz the stored vertical
 * velocity (+0x150); *grounded bit 2 of +0x240; *yaw_add the platform's turn (radians). */
void hkp_player_step(HkpProxy *p, const struct CollWorld *w, const float cmd[2], float *vz, int *grounded, float dt,
                     float *yaw_add, float *landing_speed);

/* on a ladder / zip line (+0x240 bits 0x10000410): the proxy at its position (the caller's
 * hkp_set_position), the support check and the grounded / landing bookkeeping only */
void hkp_player_step_fixed(HkpProxy *p, const struct CollWorld *w, float *vz, int *grounded, float *landing_speed);
/* EA's NPC physics step (single player; the character not hurtling (+0x22b 0), +0x282 0, no extra
 * velocity (+0xee0)): feet in / out (the translation +0xa0 / +0x1b0); disp the motion provider's displacement this
 * step (world, +0x1c0 x v-blanks); anim_z: the animation drives z (+0x281 0); *vz the stored vertical velocity
 * (+0x1c8 x 59.94); vblanks the step (the object manager's v-blanks); watch the death states' ragdoll watch
 * (+0xf1c). Returns nonzero when the watch's ragdoll switch fires (1 no support, 2 the position missed the prediction,
 * 3 a tilted support normal; feet and *vz then unchanged): the caller calls. */
int hkp_npc_step(HkpProxy *p, const struct CollWorld *w, float feet[3], const float disp[3], int anim_z, float *vz,
                 float vblanks, int watch);

/* (GERA departure) the soldiers' physics in fixed 2-v-blank steps
 * (the Xbox's step at 30 fps) whatever the frame's length. Each soldier keeps its own clock: the v-blanks of root
 * motion not stepped yet (0 or 1) and their displacement. A frame of `vblanks` (whole v-blanks) gives floor((acc +
 * vblanks) / 2) calls of hkp_npc_step at 2 v-blanks; each moves by 2 v-blanks of the frame's displacement (disp /
 * vblanks per v-blank), the first one also by the carried v-blank's displacement, so the root motion is applied in
 * full, only late by at most a v-blank. At 2 v-blanks with nothing carried this is hkp_npc_step(disp, 2) bit for bit.
 * Returns the ragdoll switch's reason (as hkp_npc_step; the steps stop there and the clock is reset); *nsteps the steps
 * run (the last one not counted when it switched); last the last full step's feet change per v-blank (the draw's
 * extrapolation), zero when no step completed. */
typedef struct {
    int acc;
    float carry[3];
} HkpNpcClock;
static inline void hkp_npc_clock_reset(HkpNpcClock *c) {
    c->acc = 0;
    c->carry[0] = c->carry[1] = c->carry[2] = 0.0f;
}
int hkp_npc_step_fixed(HkpProxy *p, const struct CollWorld *w, float feet[3], const float disp[3], int anim_z,
                       float *vz, int vblanks, int watch, HkpNpcClock *clk, float last[3], int *nsteps);

/* the player's listener's BumpedByPlayer: the player's proxy touches an
 * AI character's phantom (ai set); the caller sends that character's AI the event from the player */
extern void (*hkp_bumped_by_player)(const HkpProxy *player, const HkpProxy *ai);

/* counters for the log */
typedef struct {
    uint32_t iterations, casts, hits, solves;
} HkpStats;
extern HkpStats hkp_stats;
#ifdef GERA_PROF
/* (profile builds) the soldiers' physics step (hkp_npc_step) split, counted while hkp_npf_on: times in us */
enum {
    HKP_NPF_STEPS,
    HKP_NPF_SUP_US,
    HKP_NPF_SUP,
    HKP_NPF_INT_US,
    HKP_NPF_ITER,
    HKP_NPF_CASTS,
    HKP_NPF_TRI_US,
    HKP_NPF_KEYS,
    HKP_NPF_TRIS,
    HKP_NPF_BODY_US,
    HKP_NPF_BODIES,
    HKP_NPF_CHILDREN,
    HKP_NPF_REG,
    HKP_NPF_N
};
extern int hkp_npf_on;
extern uint64_t hkp_npf[HKP_NPF_N];
#endif
