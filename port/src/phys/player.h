/* First-person player and the collision world. Original GERA code.
 * The player moves as the game's: EA's physics step on a Havok 2 character proxy (eagl_proxy.c, traced from the
 * Xbox executable); speeds, radius and camera height come from the level's PlayerTuning01 (.bpd). */
#pragma once
#include <stdint.h>
#include "phys/eagl_cdb.h"
#include "phys/eagl_proxy.h"

/* a moving body (a placed object's part, keyframed in the game): velocity, angular velocity
 * and centre of mass, for the point velocity v + w x (p - com) */
typedef struct CollMotion {
    float v[3], w[3], com[3];
} CollMotion;

/* A fixed body of the static world: one .cdb section (an hkMeshShape subpart over the file's vertices and
 * the section's triangles, in an hkMoppBvTreeShape with the file's MOPP code; hkRigidBody of motion type 7 (fixed),
 * collision-filter info = the section type (0 -> 0x80000080), restitution 0.3, friction 0.5 (cinfo default), shape
 * radius 0.05 unless the type has bits 0x80000002), added to the world with and removed by the
 * compartment's destructor. GERA: the triangles in a 2-unit x/y grid of
 * its own; also GERA's body for the placed objects' static boxes (comp -2, id 0xfffffffe, radius 0). */
typedef struct CollBody {
    int used;
    /* the compartment (chunk id); -1 the level's shared .cdb; -2 the placed objects' boxes */
    int comp;
    uint32_t id;    /* body id: its slot (< 0x40000000), 0xfffffffe for the boxes */
    uint32_t ftype; /* collision-filter value */
    float radius;
    uint32_t ntri; /* the section's triangles, in its order (MOPP keys index them) */
    float *tri;    /* ntri x 12 floats: a, b, c, unit normal */
    uint8_t *ok;   /* per triangle: not degenerate (degenerate ones keep their index, never collide) */
    /* per triangle: its material (the .cdb triangle's fourth u16: an index into the shared
     * .cdb's material table); NULL: GERA's placed-object boxes */
    uint16_t *mat;
    uint8_t sight;      /* the body blocks the AI's line of sight (see coll_sight_blocked) */
    float mn[3], mx[3]; /* bounds */
    /* the section's MOPP block (eagl_mopp.h; in the .cdb, which lives as long as the body);
     * NULL: every triangle is tested (GERA's placed-object boxes, the host checks' worlds) */
    const uint8_t *mopp;
} CollBody;
/* triangle keys: a static triangle (slot << 18 | index), a moving triangle COLL_DYN | index */
#define COLL_SLOT_SHIFT   18
#define COLL_DYN          0x80000000u
#define COLL_KEY(slot, i) (((uint32_t)(slot) << COLL_SLOT_SHIFT) | (uint32_t)(i))

typedef struct CollWorld {
    CollBody *b; /* fixed bodies by slot (free slots reused) */
    uint32_t nb, capb;
    uint32_t ntri; /* static triangles in the world (the log) */
    float *dyn;    /* moving triangles (animated objects): ndyn x 12 floats, tested on every query */
    uint32_t ndyn, dyncap;
    uint32_t *dynbody; /* per moving triangle: its body, 0x40000000 | index into mot (0xffffffff: none) */
    /* the moving triangles whose body is below 0x40000000 (the phantom casts' cast_tri casts those
     * only; 0 with the game's bodies: the casts skip the moving keys) */
    uint32_t ndyn_cast;
    /* per moving triangle: its body's collision-filter value (the object's +0x130; NULL: all 0) */
    uint32_t *dynfilt;
    /* per moving triangle: the placed object it belongs to (eagl_obj index; -1 none; NULL: none) */
    int32_t *dynobj;
    /* GERA's lookup over the moving triangles (not the engine's): runs of up to 32 consecutive ones of one body and
     * object with their bounds, so a query skips a run its box misses (the same keys in the same order as testing
     * each triangle); all: a run with a NaN coordinate, always tested one by one */
    struct CollDynRun {
        uint32_t i0, i1;
        float mn[3], mx[3];
        int all;
    } *run;
    float *dyns2; /* per moving triangle: sin^2 of its angle at the first vertex (the rays' cull) */
    /* what a ray needs to skip a run without touching its triangles, beside each run: its
     * bounds, its triangles' unit normals up to sign as axes (x 32767; a box has three, a run holds at most three
     * boxes' triangles; nax RAYRUN_NONE: no summary), per axis the coordinates that are 0 in every one of its normals
     * (bits), and their smallest dyns2 */
    struct CollRayRun {
        float mn[3], mx[3], s2;
        uint8_t nax, z[9];
        int16_t ax[9][3];
    } *rrun;
    uint32_t nrun, runcap;
    CollMotion *mot; /* the moving bodies' motion (owned by the caller) */
    uint32_t nmot;
    /* the characters' shape phantoms (the player's, the NPCs'): obstacles in each other's proxy
     * casts by the pair filter (not in GERA's ray casts); slot i is body id HKP_PHANTOM_BODY | i */
    HkpProxy *chars[HKP_MAX_CHARS];
    int nchars;
    /* GERA coll_set_dynamic_ex's last inputs, to skip the setup of a moving triangle
     * whose input and slot are the same as last time: per input k its 9 floats (pin), body / filter / object (pmeta, 3
     * each) and the slot it filled (pout; -1 degenerate); pn inputs, pok: the cache describes the current outputs;
     * dyns2_ok: dyns2[] holds every slot below ndyn (dyn_runs completed) */
    float *pin;
    uint32_t *pmeta;
    int32_t *pout;
    uint32_t pn, pcap;
    int pok, dyns2_ok;
} CollWorld;

typedef struct {
    float run_fwd, run_back, strafe, radius, eye_height, turn_lr, turn_ud, fov; /* PlayerTuning01 */
    float land_sound_speed;                    /* PlayerLandSoundSpeed: a landing faster than this plays the sound */
    float gravity, step, height, min_floor_nz; /* the NPCs' floor probe (coll_floor) only: GERA assumptions */
    /* PlayerTuning as the loader keeps it: +0x1c / +0x20 / +0x24 PlayerCrouchForward /
     * Backward / StrafeSpeed, +0x28 PlayerCrouchAnimSpeed x 0.01668335 (per v-blank), +0x30 / +0x34
     * PlayerCameraStand / CrouchHeight - PlayerEyeOffset, +0x38 PlayerEyeOffset */
    float crouch_fwd, crouch_back, crouch_strafe, crouch_anim_speed, cam_stand, cam_crouch, eye_offset;
    /* +0x18 PlayerMovementFootstepTime; +0x120 MaxLadderTurnAngle, +0x124 MaxLadderLookAngle (degrees), +0x128
     * LadderLerpToFrames (v-blanks), +0x134 ZipLineOffset (the feet below the line). (+0x12c LadderTurnSpeed and +0x130
     * LadderLookSpeed are never applied: eagl_ladder.c) */
    float footstep_time, max_ladder_turn, max_ladder_look, ladder_lerp_frames, zipline_offset;
    /* the look's turn-velocity curves: +0x3c X (the look up / down) and +0x54 Z (the turn), each
     * the quadratic Bezier's points {0, turnMinVelocity}, {turnInfluenceTime, turnInfluenceVel}, {turnTimeEnd,
     * turnMaxTurnVel}; +0x74 / +0x78 turnMinVelocityX / Z (the straight rate when the curve is off); +0x84
     * controllerCurveStartX (takes the curve while 1.0 is above it: always with the data's 0.9).
     * (PlayerDeadZoneStartX / Y +0x80 / +0x7c, controllerCurveStartY +0x88 and PlayerStickSpeed +0x8c are loaded but
     * never read.) */
    float turn_curve[2][6], turn_min[2], curve_start;
} PlayerTuning;

/* a turn-velocity ramp (+0x660 the look's, +0x670 the turn's): the last output,
 * the last input, the time held (v-blanks x |input|), the curve (the tuning's turn_curve[i]) */
typedef struct {
    float cur, prev, time;
    const float *curve;
} PlayerTurnRamp;

typedef struct {
    float pos[3];         /* feet: the proxy's position */
    float vz, yaw, pitch; /* yaw in degrees as the viewer's camera (0 = +Y, positive turns towards -X) */
    /* the pitch limit (degrees; 0: the default pi/2 - 0.01), the meat shield 0.304 rad */
    float pitch_lim;
    /* the meat shield's approach: this step the physics moves by ms_xy - the position (divided by the step's
     * time with ms_divide) in place of the stick's commanded speed */
    int ms_move, ms_divide;
    float ms_xy[2];
    int grounded;    /* bit 2 of the player's +0x240, from the proxy's support check */
    float cmd_speed; /* the last step's commanded speed |(forward, strafe)| (m/s), before collision */
    /* its strafe / forward parts: final param_2 / param_3 (the gun sway's input) */
    float cmd_side, cmd_fwd;
    /* the last step's TurnRight / TurnUp: the look's step in units of PlayerAimingLeftRight /
     * UpDownSpeed per v-blank (x right, y up) */
    float look_x, look_y;
    PlayerTurnRamp ramp[2]; /* +0x660 the look up / down (X), +0x670 the turn (Z) */
    float landing;          /* the last landing's fall speed (m/s, 0: none this step) */
    int landed;             /* this step set the grounded bit, with fall speed landing (-(+0x150)) */
    /* +0x420: the ground's movement-sound material (index; 0x28 StoneHard at creation): after the integration when that
     * is >= 0, else 0x28
     * not changed by the ladder / zip-line branch */
    int16_t step_mat;
    int crouched; /* bit 0 of +0x240 (sets it, clears it); the phantom's capsule follows */
    float cam_h;  /* +0x1f0: the camera's height, moving towards cam_stand / cam_crouch (0 at init) */
    /* the ladder / zip line (eagl_ladder_player_state, each step before player_update): look_off: no look;
     * yaw_clamp: the turn kept within clamp_turn (radians) of the forward clamp_base; pitch_clamp: the pitch
     * within [clamp_lo, clamp_hi]; fixed: the proxy only follows the feet (bits
     * 0x10000410) */
    int look_off, yaw_clamp, pitch_clamp, fixed;
    float clamp_base[2], clamp_turn, clamp_lo, clamp_hi;
    HkpProxy px; /* the character proxy */
#ifdef THIRDPERSON_EXPERIMENT
    /* (the MP avatar's TurnSpeed, eagl_avatar.inc) the angle of this step's last call (radians, GERA's
     * yaw sense) and whether one was made */
    float turn_a;
    int turn_set;
#endif
} Player;

/* a .cdb material record's movement-sound material (the shared .cdb's table: record m's u16 +6; 0
 * without a table). Set by the host (eagl_chars_material_sound); NULL: 0x28 */
extern int (*player_material_sound)(int mat);
/* the characters' phantoms: added to the world / removed */
/* the player's init (player_spawn calls it): the ramps on the tuning's curves, output and time 0
 */
void player_look_init(Player *p, const PlayerTuning *t);
/* one step of a ramp (vb the step's v-blanks): the input x the curve's velocity at the time held */
float player_turn_ramp(PlayerTurnRamp *r, float vb, float in);
/* rates: the look (up / down) and the turn after the sensitivities -> this step's pitch / turn (radians):
 * the ramps while 1.0 > controllerCurveStartX, else turnMinVelocityX / Z x the input (the ramps fed 0) */
void player_look_rates(Player *p, const PlayerTuning *t, float vb, float *look, float *turn);
void coll_char_add(CollWorld *w, HkpProxy *p);
void coll_char_remove(CollWorld *w, HkpProxy *p);
/* an NPC's post-physics snap (player.c) */
void npc_post_physics(const CollWorld *w, HkpProxy *px, float feet[3]);
/* the static world: empty; a compartment's (or the shared) .cdb added as one fixed body per section with triangles
 * (comp: its chunk id, -1 shared); a compartment's bodies removed: their contact points
 * leave the characters' proxy manifolds (hkCharacterProxy's entity-removed listener); ids[] (may be NULL)
 * receives the removed body ids for the rigid-body world (hk_fixed_body_removed); returns their count */
void coll_init(CollWorld *w);
int coll_add_cdb(CollWorld *w, const EaglCdb *cdb, int comp);
int coll_remove_comp(CollWorld *w, int comp, uint32_t *ids, int max);
/* GERA's body for the placed objects' static collision boxes (n x 9 floats): replaced */
void coll_set_boxes(CollWorld *w, const float *tri, uint32_t n);
/* the old whole-world build (host checks): coll_init, every .cdb as shared, the extra triangles as boxes */
int coll_build(CollWorld *w, const EaglCdb *cdb, uint32_t ncdb, const float *extra, uint32_t nextra);
void coll_free(CollWorld *w);
/* a triangle by key: its 12 floats, body id, collision-filter value, shape radius */
const float *coll_tri(const CollWorld *w, uint32_t key);
uint32_t coll_tri_body(const CollWorld *w, uint32_t key);
uint32_t coll_tri_type(const CollWorld *w, uint32_t key);
/* a .cdb triangle's material (its fourth u16); -1 none */
int coll_tri_material(const CollWorld *w, uint32_t key);
float coll_tri_radius(const CollWorld *w, uint32_t key);
/* every static triangle whose bounds meet the box (each once, by body slot then index), then every moving one */
typedef void (*CollKeyFn)(void *ctx, uint32_t key);
void coll_visit_keys(const CollWorld *w, const float mn[3], const float mx[3], CollKeyFn fn, void *ctx);
/* its two halves: the static triangles (by body slot then index), then the moving ones */
void coll_visit_static_keys(const CollWorld *w, const float mn[3], const float mx[3], CollKeyFn fn, void *ctx);
void coll_visit_dyn_keys(const CollWorld *w, const float mn[3], const float mx[3], CollKeyFn fn, void *ctx);
#ifdef GERA_PROF
/* (profile A/B) 1: the old paths (tri_out's library fmaxf / fminf; the rigid bodies' queries
 * also visit the moving triangles) */
extern int coll_prof_slow;
#endif
/* replaces the moving triangles (n x 9 floats, world space) and their bodies (body: per triangle, may be NULL) */
void coll_set_dynamic(CollWorld *w, const float *tri, uint32_t n, const uint32_t *body);
/* the same with each triangle's collision-filter value and object (either may be NULL: 0 / -1) */
int coll_update_dynamic(CollWorld *w, const float *tri, uint32_t n, const uint32_t *body, const uint32_t *filt,
                        const int32_t *obj, const uint32_t *rng, int nr); /* 0: use coll_set_dynamic_ex */
void coll_set_dynamic_ex(CollWorld *w, const float *tri, uint32_t n, const uint32_t *body, const uint32_t *filt,
                         const int32_t *obj);
int32_t coll_tri_obj(const CollWorld *w, uint32_t key); /* a moving triangle's object (-1: static or none) */
int32_t coll_tri_dyn(const CollWorld *w, uint32_t key); /* a moving triangle's index (-1: static) */
/* the moving bodies' motion table (not copied; body ids 0x40000000 | i index it) */
void coll_set_motion(CollWorld *w, CollMotion *mot, uint32_t n);
/* every static triangle whose bounds meet the box [mn, mx] (from the x/y grid; each once) and every moving one:
 * fn(ctx, 12 floats (corners, unit normal), collision-filter value, body id). Body ids: a .cdb section's body slot,
 * 0xfffffffe the placed objects' static boxes, 0x40000000 | i the moving bodies. */
typedef void (*CollTriFn)(void *ctx, const float *tri, uint32_t ftype, uint32_t body);
void coll_visit_aabb(const CollWorld *w, const float mn[3], const float mx[3], CollTriFn fn, void *ctx);
/* Highest walkable surface under (x, y) between z_top and z_bottom; returns 1 and sets *z if found. */
int coll_floor(const CollWorld *w, float x, float y, float z_top, float z_bottom, const PlayerTuning *t, float *z);
/* The AI line-of-sight ray (collision layer 32): 1 when a triangle crosses
 * the segment a -> b. Layer 32 meets only layers 0 / 1 and, of the .cdb section types, 0 and the negative types without
 * bit 2 (pair table as the executable holds it: 0x80000005 / 6 / 7 / 25 / 45 are see-through). Placed objects'
 * boxes and the moving triangles block (GERA assumption: their layers are not traced). */
int coll_sight_blocked(const CollWorld *w, const float a[3], const float b[3]);
/* (an object's own triangles ignored) */
int coll_sight_blocked_skip(const CollWorld *w, const float a[3], const float b[3], int32_t skip_obj);
/* the same ray's nearest hit (the AI ray with a hit distance): 1 when blocked; dist = |hit - a| or |b - a| */
int coll_sight_ray(const CollWorld *w, const float a[3], const float b[3], float *dist);
#ifdef GERA_LOG
int coll_sight_ray_why(const CollWorld *w, const float a[3], const float b[3], float *frac, uint32_t *key);
#endif
/* Havok's pair filter on two collision-filter values (layers, or .cdb section types): 1 when they collide */
int coll_filter(uint32_t a, uint32_t b);
/* A Havok world ray cast on one layer: the nearest static / moving triangle hit; frac in [0, 1), the
 * triangle's normal turned towards a. 1 when hit. */
#ifdef GERA_PROF
/* profile builds: the ray split by the caller's tag (0 other, 1 the HUD's aim ray, 2 easy
 * aim, 3 bullets, 4 NPC sight / cover rays, 5 floor / post-physics rays) */
#define COLL_RAY_TAGS 6
extern int coll_ray_tag;
extern uint64_t coll_ray_split[COLL_RAY_TAGS][12];
#define COLL_RAY_TAG(t) (coll_ray_tag = (t))
#else
#define COLL_RAY_TAG(t) ((void)0)
#endif
int coll_layer_ray(const CollWorld *w, const float a[3], const float b[3], uint32_t layer, float *frac, float n[3]);
/* the same, with the hit triangle's body (0xffffffff: a moving triangle without one) */
int coll_layer_ray_body(const CollWorld *w, const float a[3], const float b[3], uint32_t layer, float *frac, float n[3],
                        uint32_t *body);
/* the same, with the hit triangle's material (-1: a moving triangle or a box without one) */
int coll_layer_ray_mat(const CollWorld *w, const float a[3], const float b[3], uint32_t layer, float *frac, float n[3],
                       uint32_t *body, int *material);
/* the same, with the hit triangle's key (coll_tri_obj gives its object) and an object whose triangles are skipped
 * (-1: none; the occlusion collector leaves out the target's own collidable) */
int coll_layer_ray_key(const CollWorld *w, const float a[3], const float b[3], uint32_t layer, float *frac, float n[3],
                       uint32_t *key, int *material, int32_t skip_obj);
/* a new proxy at pos (GERA: settled onto the floor below a start marker) */
void player_spawn(Player *p, const CollWorld *w, const PlayerTuning *t, const float pos[3], float yaw);
/* move: stick -1..1 (x right, y forward); look: this step's turn (lx, radians, positive turning right) and pitch (ly,
 * radians, positive looking up) from player_look_rates, applied as they are (no time factor);
 * dt: seconds. The commanded speed uses the crouch speeds when crouched. */
/* the pitch changed by d (degrees) within the engine's limit and an attachment's clamp (also the auto
 * level's) */
void player_pitch_add(Player *p, float d);
void player_update(Player *p, const CollWorld *w, const PlayerTuning *t, float mx, float my, float lx, float ly,
                   float dt);
/* crouching: unless crouched, bit 0 set and the phantom's shape swapped to the crouch capsule (+0x45c),
 * the phantom removed from the world and added again. 1 when it crouched. */
int player_crouch(Player *p);
/* standing up: when crouched, the shape swapped to the standing capsule (+0x458); unless forced, a
 * penetration test there (hkp_shape_penetrates) puts the crouch capsule back and the player stays crouched; otherwise
 * bit 0 is cleared. 1 when it stood up (forced: always). */
int player_stand(Player *p, const CollWorld *w, int force);
/* the crouch action with the player's +0x240 flags: without bit 9 (0x200, crouching
 * allowed) or with bits 20 / 18 / 19 / 28 / 10, bit 0 is just cleared (no shape change); otherwise standing crouches
 * and crouching stands up (refused under a ceiling). Returns 1 when the state changed. */
int player_crouch_toggle(Player *p, const CollWorld *w, uint32_t flags);
/* the camera's height (first part, vb v-blanks): +0x1f0 moves towards cam_stand (or cam_crouch when
 * crouched) by crouch_anim_speed per v-blank, never past it */
void player_camera_height(Player *p, const PlayerTuning *t, float vb);
/* after the objects (and their collision) have moved this frame: on a non-rising object, onto its floor */
void player_post_physics(Player *p, const CollWorld *w);
