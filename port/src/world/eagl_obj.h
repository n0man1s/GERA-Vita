/* Placed objects (doors, lifts, props): resolved and posed the way the engine does. Static ones are drawn as
 * world-space meshes; skeletal composites with behaviour (BasicDoor, SkeletalAnimationComponent) are re-posed
 * from their animations every update. Original GERA code. */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "render/eagl_cpt.h"
#include "core/eagl_bpd.h"
#include "core/viv.h"
#include "anim/eagl_anim.h"

typedef struct {
    /* mboxes: mesh-part bodies */
    uint32_t instances, parts, missing, boxes, animated, doors, anims_missing, mboxes;
    float *coll; /* static collision triangles, world space: ncoll x 9 floats (malloc'd; caller frees) */
    uint32_t ncoll;
} EaglObjStats;

typedef struct EaglObjWorld EaglObjWorld;

/* Fills `out` (an empty EaglCpt) with every placed object's meshes in world space (rest pose or the pose of
 * their first animation). level: level.viv; lfc: levelfile.lfc; rtc: the level's symbols.rtc. The collision of
 * static objects comes back in stats->coll; animated objects keep theirs in the world (eagl_objects_dyncoll). */
int eagl_objects_load(EaglCpt *out, const Viv *level, const uint8_t *lfc, uint32_t lfc_size, const Bpd *bpd,
                      const uint8_t *rtc, uint32_t rtc_size, uint8_t *bank, uint32_t bank_size,
                      /* bank: the level's anim.bnk (malloc'd, taken over; may be NULL) */
                      EaglObjStats *stats, EaglObjWorld **world);
/* Appends one .msh of level.viv (completed by symbols.rtc) to `out` in its own model space (not transformed):
 * meshes [*first, *first + *count). 0 on success. Used for meshes drawn with a per-instance matrix (the NPC guns). */
int eagl_objects_add_mesh(EaglCpt *out, const Viv *level, const char *mesh, const uint8_t *rtc, uint32_t rtc_size,
                          uint32_t *first, uint32_t *count);
/* The same for one model slot of the .msh: 0 the opaque model (definition +0x20), 1 the translucent one
 * (+0x24, drawn in the distance-sorted bucket). Returns 1 (no meshes) for an empty slot. eagl_objects_add_mesh = slot
 * 0. */
/* Material UV animation (the .msh +0x40 MatAnim list;, eagl_obj.c): every placed
 * object's model entries are bound at load (tag -1); eagl_objects_add_mesh_slot binds them with the tag set by
 * eagl_matanim_set_tag (-2: none). reset drops them all (level load). step advances the entries whose tag `want`
 * accepts (NULL: all) by `vblanks`, writing the meshes' texture matrices (EaglCptMesh.texm) in place. */
void eagl_matanim_reset(void);
void eagl_matanim_set_tag(int tag);
int eagl_matanim_count(void);
/* the meshes eagl_objects_update can rewrite (flag[m] = 1, the rest untouched; returns how many) */
uint32_t eagl_objects_posable_meshes(const EaglObjWorld *w, uint8_t *flag, uint32_t nmesh);
/* GERA: the wanted meshes (want[m] != 0) that one part alone poses are drawn on the GPU from then on:
 * re-posing keeps their matrix (eagl_objects_mesh_matrix) and no longer writes their vertices or their dirty flag.
 * Returns how many; NULL: none. eagl_objects_mesh_local: the mesh's bone-local positions and env positions (benv may
 * be NULL: the positions), 0 unless one part alone poses it. eagl_objects_mesh_matrix: the matrix its vertices were
 * last posed with (column-major as GL's: world = M x local; identity before the first pose). */
uint32_t eagl_objects_set_gpu(EaglObjWorld *w, const uint8_t *want, uint32_t nmesh);
int eagl_objects_mesh_local(const EaglObjWorld *w, uint32_t mesh, const float **base, const float **benv);
const float *eagl_objects_mesh_matrix(const EaglObjWorld *w, uint32_t mesh);
int eagl_objects_mesh_gpu(const EaglObjWorld *w, uint32_t mesh); /* set by eagl_objects_set_gpu */
const float *eagl_matanim_target(int i);                         /* entry i's matrix (for checks) */
void eagl_matanim_drop(int lo, int hi); /* the entries with lo <= tag <= hi (a freed compartment, a reload) */
int eagl_matanim_load_cpt(const EaglCpt *c, int tag); /* a compartment's +0x3c list; returns the entries bound */
void eagl_matanim_step(float vblanks, int (*want)(void *ctx, int tag), void *ctx);
int eagl_objects_add_mesh_slot(EaglCpt *out, const Viv *level, const char *mesh, int slot, const uint8_t *rtc,
                               uint32_t rtc_size, uint32_t *first, uint32_t *count);
/* the .msh model's bounding radius (the first slot with a model: its __Model +0x98), 0 if none */
float eagl_objects_msh_radius(const Viv *level, const char *mesh, const uint8_t *rtc, uint32_t rtc_size);
int eagl_objects_msh_box(const Viv *lv, const char *mesh, const uint8_t *rtc, uint32_t rtc_size, float mn[3],
                         float mx[3]);
/* One game step of dt seconds; player: the player's feet (NULL: no player; carry is unused: the character proxy
 * rides moving parts by their velocities). Re-poses the meshes of `out` whose bones moved (dirty[mesh] = 1, the
 * array sized out->nmesh), refreshes the moving collision and the collision parts' keyframed motion
 * (eagl_objects_motion). Returns the number of re-posed meshes. */
uint32_t eagl_objects_update(EaglObjWorld *w, EaglCpt *out, float dt, float *player, int carry, uint8_t *dirty);
/* bumped whenever the moving collision changes (objects moved, created or destroyed) */
uint32_t eagl_objects_dyncoll_version(const EaglObjWorld *w);
int eagl_objects_dyn_changed(const EaglObjWorld *w, uint32_t since, uint32_t *rng, int max);
const float *eagl_objects_dyncoll(const EaglObjWorld *w, uint32_t *ntri); /* 9 floats per triangle */
/* per moving triangle: its body id (0x40000000 | index into eagl_objects_motion) */
const uint32_t *eagl_objects_dynbody(const EaglObjWorld *w);
/* the collision parts' keyframed motion (one per part; updated by every eagl_objects_update) */
struct CollMotion;
struct CollMotion *eagl_objects_motion(EaglObjWorld *w, uint32_t *n);
/* one line per animated object: name, controller state, current animation step */
void eagl_objects_describe(const EaglObjWorld *w, void (*log)(const char *line));
void eagl_objects_free(EaglObjWorld *w);

/* ---- for the level script (eagl_script.c). Objects are the placed instances with behaviour or with a
 * lifetime (a TriggerClass other than StartOnInitialize, or a SuicideMessage); all others are baked. */
enum {
    EAGL_EV_DOOR_OPEN = 1,
    EAGL_EV_DOOR_CLOSE,
    EAGL_EV_PLAYER_ENTER,
    EAGL_EV_PLAYER_EXIT,
    EAGL_EV_SUICIDE,
    EAGL_EV_DOOR_OPENED,
    EAGL_EV_DOOR_CLOSED,
    EAGL_EV_WORK_START,
    EAGL_EV_WORK_DONE,     /* these four: for the log */
    EAGL_EV_GAG_ANIM_DONE, /* an animation a gag waits for has finished (0x17c) */
    EAGL_EV_MOTION_DONE,   /* the object's .mvd motion reached its end key (the mover's message) */
    EAGL_EV_MOTION_LOOP
}; /* a looping motion wrapped (0xc3 to the owner) */
typedef void (*EaglObjHook)(void *ctx, int obj, int event);
void eagl_objects_set_hook(EaglObjWorld *w, EaglObjHook fn, void *ctx);
/* the timed events of the objects' animations (eagl_anim.h EaglEventFn: type, value), as they pass */
typedef void (*EaglObjEvHook)(void *ctx, int obj, int type, uint32_t value);
void eagl_objects_set_event_hook(EaglObjWorld *w, EaglObjEvHook fn, void *ctx);
void eagl_objects_pos(const EaglObjWorld *w, int i, float out[3]); /* the instance's world position */
int eagl_objects_count(const EaglObjWorld *w);
int eagl_objects_find_inst(const EaglObjWorld *w, uint32_t inst); /* .bpd instance index -> object, or -1 */
uint32_t eagl_objects_inst(const EaglObjWorld *w, int i);         /* object -> its .bpd instance index */
/* a joint's world matrix (rows, position in row 3: bone world x instance) while the object is alive; 0 when the
 * object is not alive or has no such joint. Particle components attach to these. */
int eagl_objects_joint_world(const EaglObjWorld *w, int i, const char *joint, float M[16]);
int eagl_objects_has_joint(const EaglObjWorld *w, int i, const char *joint);
/* a gag's Action_PlayAnimation on the object (its composite's animation, "path/file:Entry"): replaces the
 * current animation request; wait: report EAGL_EV_GAG_ANIM_DONE when it completes. name: the entry, for the log.
 * Returns 0, 1 when the entry is missing (the request then never completes), -1 when the object is not alive.
 * Objects whose definition has a GagDirectorComponent are kept (and can move) for this. */
int eagl_objects_play(EaglObjWorld *w, int i, const char *ref, int wait, char *name, size_t nsize);
/* the vehicle AI's animation (a VehicleAnimationSet entry, resolved at load): replaces the request; the hook is told
 * (once) when it completes. Returns 0, 1 when the entry is missing (nothing changes), -1 when not alive. */
int eagl_objects_vai_play(EaglObjWorld *w, int i, const char *ref);
void eagl_objects_set_vai_hook(EaglObjWorld *w, void (*fn)(void *ctx, int obj), void *ctx);
/* the whole object's world matrix (rows, position in row 3), as the vehicle AI's composite integration moves it */
void eagl_objects_set_matrix(EaglObjWorld *w, int i, const float M[16]);
/* AttachObjectComponent: child takes parent's joint's world matrix every update (the
 * object's read-back offset, -R c, applied as does); parent < 0 detaches. 0: the joint is not found */
int eagl_objects_attach(EaglObjWorld *w, int child, int parent, const char *joint);
int eagl_objects_attached(const EaglObjWorld *w, int child); /* the parent, -1 none */
/* a composite's child-type swap (DoSwapMesh, the DestructableComponent's DamageStateChildType (death 0) /
 * DeathStateChildType (1)): the meshes of the bones the type does not list go. Returns the parts removed. */
int eagl_objects_swap_mesh(EaglObjWorld *w, int i, int death);
/* SCO EnterRagdoll: every bone proxy but JO_character_root's detached and, with a body, made dynamic (mass
 * 50) with the force along its offset from the object and a random torque (rnd: the game's generator); the
 * filter 3. Returns the bodies made dynamic. */
int eagl_objects_composite_ragdoll(EaglObjWorld *w, int i, float force, uint32_t (*rnd)(void *ctx), void *ctx);
/* the ragdoll bodies' energy this update (SkeletalRagdollSendEnergy's sum), -1 when not ragdolled */
float eagl_objects_ragdoll_energy(const EaglObjWorld *w, int i);
/* a blast's targets on a composite: the positions of the bone proxies whose bodies its sphere meets (the bodies'
 * bounds; the caller checks that its filter pairs with layer 34) */
int eagl_objects_blast_parts(const EaglObjWorld *w, int i, const float c[3], float r, float (*pos)[3], int max);
/* the AABB DirectDamageTrigger's third path: the bone proxies of composite i that its box phantom
 * (layer 34) lists and that answer (the proxy's +0x120 is 0x31, a vehicle-AI or turret
 * composite's; layer 49 pairs with 34). Counts the proxies whose bodies' bounds overlap mn..mx (no containment test) */
int eagl_objects_box_parts(const EaglObjWorld *w, int i, const float mn[3], const float mx[3]);
const char *eagl_objects_name(const EaglObjWorld *w, int i);
/* creation / destruction by the object's spawner: hidden, without collision and behaviour while not alive;
 * coming alive starts from the rest pose and the controller's first state (as a newly created object) */
void eagl_objects_set_alive(EaglObjWorld *w, int i, int alive);
int eagl_objects_alive(const EaglObjWorld *w, int i);
/* how many times the object was made alive (each a new composite with new components); 0 for a placed one never re-made
 */
uint32_t eagl_objects_lives(const EaglObjWorld *w, int i);
/* a user message (CRC) for object i: BasicDoor LockMessage (OpenState) / UnlockMessage (ClosedState),
 * SkeletalAnimationComponent StartWorkAnimation. Returns 1 if handled. */
int eagl_objects_message(EaglObjWorld *w, int i, uint32_t crc);
/* the joint's bone proxy node's world: the bone's, but after a ragdoll a body-less proxy other than JO_character_root
 * takes the scene root's frame, the identity */
int eagl_objects_proxy_world(const EaglObjWorld *w, int i, const char *joint, float M[16]);
/* the doors' NPC proximity (0x15e / 0x15f): every NPC character this step, dead ones too until destroyed:
 * id, position, alive (health > 0), knocked back (AI mode 5); call before eagl_objects_update */
void eagl_objects_set_npcs(EaglObjWorld *w, const void *const *id, const float *pos, const uint8_t *alive,
                           const uint8_t *knock, int n);
/* an NPC destroyed (MSGID_IDied) at pos: the doors whose volume holds it count it out */
void eagl_objects_npc_died(EaglObjWorld *w, const void *id, const float pos[3]);
int eagl_objects_start(EaglObjWorld *w, int i); /* (tests) a SkeletalAnimatedComponent's own start message */
/* ---- the mover (the object's +0x150, eagl_mvd.h) for AnimatedCameraMech instances and the AnimatedMovingMechs whose
 * definition has a Motion (kept as objects; their parts and collision keep model-space copies so the whole object can
 * move). A camera's .mvd / .fvd are AnmFile's name with those extensions; an AnimatedMovingMech's
 * .mvd is its lfc STATICOBJECT's Motion; read at load. */
int eagl_objects_has_motion(const EaglObjWorld *w, int i); /* the .mvd was found */
void eagl_objects_motion_set(EaglObjWorld *w, int i);      /* the .mvd on the mover, stopped */
/* start / end keys, the done message (-1 none: no EAGL_EV_MOTION_DONE); a
 * motion that is not cumulative puts the object on the start key now */
void eagl_objects_motion_play(EaglObjWorld *w, int i, int start, int end, int msg, int cumtrans, int prel);
/* the play's kill credit (+0x168; 1 + a player's index, 0 none), read by KillsOnImpact */
void eagl_objects_set_credit(EaglObjWorld *w, int i, int credit);
int eagl_objects_credit(const EaglObjWorld *w, int i);
void eagl_objects_motion_pause(EaglObjWorld *w, int i);
/* the CharacterProxy objects (with the instance's CharacterProxy; 32 AnimatedMovingMechs, the deadly traps):
 * no rigid body; a box phantom (layer 1) with a character proxy. eagl_objects_cproxy gives object i's proxy (NULL: not
 * one), its target this step (the mover's target + the box centre) and whether it is alive; the host adds the
 * live ones to the collision world's phantoms, then each step after the world step: v = (target - pos) / s, the proxy's
 * velocity (and box_v), integrate, pos = target. */
struct HkpProxy;
int eagl_objects_is_cproxy(const EaglObjWorld *w, int i);
struct HkpProxy *eagl_objects_cproxy(EaglObjWorld *w, int i, float target[3], int *alive);
void eagl_objects_motion_resume(EaglObjWorld *w, int i);
int eagl_objects_motion_moving(const EaglObjWorld *w, int i);
/* the placed objects' proximity entities (composite bones with CanMove, objects with a mover; a ragdolled composite's
 * bones as type 2): see eagl_obj.c. upd bit 0 updated this pass, bit 1 new, EAGL_ENT_TYPE2 a type-2 entity
 * (0x247 / 0x248 instead of 0x15e / 0x15f) */
#define EAGL_ENT_TYPE2  4
/* the other type-2 entities' keys in eagl_script_obj_proximity's rows: the kind | its id & EAGL_ENT_ID (shells, dump
 * objects, thrown objects, the player's gun logics) */
#define EAGL_ENT_SHELL  0x80000000u
#define EAGL_ENT_DUMP   0x90000000u
#define EAGL_ENT_THROWN 0xa0000000u
#define EAGL_ENT_PGUN   0xb0000000u
#define EAGL_ENT_ID     0x0fffffffu
int eagl_objects_can_move(const EaglObjWorld *w, int i); /* the instance's CanMove (composites) */
int eagl_objects_npc_entities(EaglObjWorld *w, uint32_t *key, float *pos, uint8_t *upd, int max);
const uint8_t *eagl_objects_fvd(const EaglObjWorld *w, int i, uint32_t *size); /* the .fvd bytes, NULL none */
/* per mesh of the objects' container: 1 = not drawn (its object is not alive) */
const uint8_t *eagl_objects_hidden(const EaglObjWorld *w);

/* ---- the mechanics (TweakableExplodingMech's static objects, CStaticObj). Every
 * TweakableExplodingMech instance is an object (it can be destroyed), with: its levelfile.lfc Mesh list as damage-state
 * models (model 0 drawn first), its Collision list as their collision sets (the model's box when a state has
 * none), the collision filter 1 and, when UseDestroyedState names a placed ChildTypeDestroyed, a second
 * object for that destroyed state (its twin: not alive until the script makes it). */
int eagl_objects_is_mech(const EaglObjWorld *w, int i);
/* a SKELETALCOMPOSITEOBJECT (not a mechanic): its suicide sends telegram 0x50 to its spawner */
int eagl_objects_is_composite(const EaglObjWorld *w, int i);
int eagl_objects_twin(const EaglObjWorld *w, int i);    /* the destroyed-state object, -1 none */
int eagl_objects_twin_of(const EaglObjWorld *w, int i); /* the object a destroyed-state object replaces, -1 */
int eagl_objects_visible(const EaglObjWorld *w, int i); /* alive and drawn */
void eagl_objects_set_avoid(EaglObjWorld *w, int i);    /* AIObstacleAvoid (+0x1bd): the NPCs steer around it */
int eagl_objects_obstacle(const EaglObjWorld *w, int *it, float pos[3], float *r); /* the next one (*it from 0) */
void eagl_objects_set_visible(EaglObjWorld *w, int i, int vis);                    /* (+0x138 bit 0) */
uint32_t eagl_objects_filter(const EaglObjWorld *w, int i);
void eagl_objects_set_filter(EaglObjWorld *w, int i, uint32_t f);
/* one bone proxy's (SpinComponent's Enter): its parts' bodies to filter 0xff, its triangles out; only a
 * filter 3 (EnterRagdoll) brings them back. Returns the parts taken out. */
int eagl_objects_part_nocoll(EaglObjWorld *w, int i, int joint); /* 0xff out of the world */
int eagl_objects_models(const EaglObjWorld *w, int i);
int eagl_objects_model(const EaglObjWorld *w, int i);
/* damage-state switch (model, body, filter 1) */
void eagl_objects_set_model(EaglObjWorld *w, int i, int m);
void eagl_objects_matrix(const EaglObjWorld *w, int i, float M[16]); /* (rows, translation in row 3) */
void eagl_objects_body_origin(const EaglObjWorld *w, int i, float p[3]);
/* the model's local box */
void eagl_objects_model_box(const EaglObjWorld *w, int i, float mn[3], float mx[3]);
/* a static's local bounds: c -/+ h */
void eagl_objects_obb_box(const EaglObjWorld *w, int i, float mn[3], float mx[3]);
void eagl_objects_world_box(const EaglObjWorld *w, int i, float mn[3], float mx[3]);
/* the model box in the world (AABB) */ /* the body's reference point */
/* the object's collidable (alive, filter not 0xff): a sphere meets it / a ray a -> b hits it (frac in [0, 1)) */
int eagl_objects_sphere(const EaglObjWorld *w, int i, const float c[3], float r);
int eagl_objects_ray(const EaglObjWorld *w, int i, const float a[3], const float b[3], float *frac);
/* per moving triangle (eagl_objects_dyncoll's order): its object and the object's filter */
const int *eagl_objects_dynobj(const EaglObjWorld *w);
const uint32_t *eagl_objects_dynfilt(const EaglObjWorld *w);

/* ---- placed-object lighting (variant 4). One unit per RigidRenderNode that draws meshes: a
 * STATICOBJECT instance (CStaticObj +0x174, LOD 0 of its Mesh list) or a SKELETALCOMPOSITEOBJECT part (its bone
 * proxy's node). lit = the model's: 0 for a STATICOBJECT whose levelfile.lfc object has
 * DisableLighting and for every part of a composite whose .bpd instance has the flexprop
 * DisableLighting (+0x1d5, given to each part model). cache = the node's +0x180: 1 for
 * CStaticObj nodes, 0 for bone proxies. M = the node's world matrix (rows, translation in
 * row 3; the sample point +0x50 and the light origin); moving parts refresh it when re-posed (moved is bumped). */
typedef struct {
    float M[16];
    uint32_t first, count;        /* its meshes in the objects' container */
    int lit, cache, obj, dynamic; /* obj: the Obj (-1 baked); dynamic: re-posed with its bones */
    uint32_t inst;                /* the .bpd instance */
    uint32_t moved;
} EaglObjLight;
const EaglObjLight *eagl_objects_lights(const EaglObjWorld *w, int *n);
const int32_t *eagl_objects_mesh_light(const EaglObjWorld *w); /* per mesh: its unit, or -1 */

/* ---- the vehicle components (turrets, hard points: eagl_vehicle.c). Composites whose definition has a
 * VehicleWeaponTurretComponent or VehicleWeaponHardPointComponent are kept with movable parts. The pose hook runs
 * for them every update on the evaluated pose (the animation's, or the rest pose; dt in seconds) before the forward
 * kinematics: the turrets' joint controllers. */
void eagl_objects_set_pose_hook(EaglObjWorld *w, int (*fn)(void *ctx, int obj, EaglJointPose *pose, float dt),
                                void *ctx);
/* (host checks) the bone of moving triangle k */
const char *eagl_objects_dyn_joint_name(const EaglObjWorld *w, uint32_t k);
int eagl_objects_joint_index(const EaglObjWorld *w, int i, const char *joint); /* -1 none */
const int32_t *eagl_objects_joint_parents(EaglObjWorld *w, int i, int *n);
/* bone world x instance; 0 not alive */
int eagl_objects_joint_world_at(const EaglObjWorld *w, int i, int j, float M[16]);
/* a moving triangle's collision part */
int eagl_objects_dyn_part(const EaglObjWorld *w, uint32_t dyn);
int eagl_objects_part_frame(const EaglObjWorld *w, int i, int k, float M[16]); /* that part's world frame; 0 gone */
/* the vehicle components' user messages (EnableAIMessage ...): tried first by eagl_objects_message */
void eagl_objects_set_msg_hook(EaglObjWorld *w, int (*fn)(void *ctx, int obj, uint32_t crc), void *ctx);
/* the animation events 0xcb2f / 0xcb30 as the telegrams 0x79 / 0x7a to the object */
void eagl_objects_set_telegram_hook(EaglObjWorld *w, void (*fn)(void *ctx, int obj, int id), void *ctx);
/* 1 when Havok body hk is one of object i's collision parts (alive); *bone_crc its bone's CRC (0: on no bone) */
int eagl_objects_hk_part(const EaglObjWorld *w, int i, int hk, uint32_t *bone_crc);
/* part k's Havok body (-1), -2 past the end */
int eagl_objects_part_hk(const EaglObjWorld *w, int i, int k, int *joint);

/* ---- the checkpoint (eagl_ckpt.h): the level restart (every object as at the load), a spawner's child state */
struct EaglCkpt_;
void eagl_objects_restart(EaglObjWorld *w);
void eagl_objects_ckpt_child(EaglObjWorld *w, int i, struct EaglCkpt_ *c);
void eagl_objects_level_free(void); /* the level's teardown: its state as at the start-up */
