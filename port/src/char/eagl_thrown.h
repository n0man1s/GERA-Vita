/* Thrown projectiles and explosions as GoldenEye: Rogue Agent runs them (the original game), ported for GERA.
 * Original GERA code.
 *
 * A weapon whose WeaponTypeTuning has ProjectileBullet 0 (the hand grenade, the detonator charge, the RPG ...) fires
 * through into the thrown-object pool: EA's own
 * motion (velocity per v-blank, gravity -0.0027277 per v-blank^2 = 9.8 m/s^2, up to four Havok world ray casts per
 * update with the bullets' closest-hit collector, a bounce response) - not a Havok rigid body. A grenade
 * settles, beeps (PreExplode_Beeping) and explodes GrenadeSettleTime seconds later; the
 * explosion collects every collidable inside a sphere of BlastRadius on layer 34 and damages each owner
 * unless three sight rays from the blast are all blocked.
 *
 * The world is a host: ray casts (world triangles and characters), the explosion's targets, sounds, particles. */
#pragma once
#include <stdint.h>

/* ThrownBulletTuning (.bpd class; loader, map by BulletType). Offsets of the record in comments. */
typedef struct {
    uint32_t type; /* +0 BulletType */
    const char *name;
    float weight;                                            /* +4 (x the shot's speed) */
    float min_power, max_power;                              /* +0x4c / +0x50 */
    float friction, bounciness;                              /* +0x54 / +0x58 */
    float damage, veh_mult;                                  /* +0x5c / +0x60 */
    float blast_inner, blast_radius, blast_hoff;             /* +0x64 / +0x68 / +0x6c */
    int16_t frame_life;                                      /* +0x70 (v-blanks) */
    uint8_t does_explode, explode_on_contact, apply_gravity; /* +0x72 / +0x73 / +0x74 */
    uint32_t smoke_trail;                                    /* +0x78 (the trail particle's type, 0 none) */
    float particle_dist;                                     /* +0x7c */
    int32_t min_frame_life;                                  /* +0x80 (v-blanks) */
    uint32_t wtype;                                          /* +0x84 ThisWeaponType (CRC of WEAPON_TYPE_<x>) */
    /* +0x88: HowToHandleImpacts 0 -> 1 (explode), 1 -> 2 (bounce), 2 -> 4 (stick),
     * 3 -> 0x24; 8 IsEyePower, 0x10 IsProximityExplode, 0x40 NoHeadShot,
     * 0x80 ExplodesFromExplosion, 0x100 ActivateFromPlayerRadius */
    uint32_t flags;
    uint32_t impact_pfx; /* +0x8c ImpactPFX (the settled grenade's blinky light) */
    float pitch;         /* +0x90 PitchInDegrees (radians) */
    float det_beep, gren_beep, det_settle, gren_settle, npc_gren_settle; /* +0x94 .. +0xa4 */
    float prox_delay, activate_radius; /* +0xa8 ProximityEnableDelayInTicks, +0xac ActivateRadius */
    /* +0xb0 ExplosionParticles (at most 7 used: +0x35c .. +0x374) */
    uint32_t parts[8];
    int nparts;
    uint32_t crp_type; /* +8 BulletCRPFile: the drawn STATICOBJECT's type */
} EaglThrownDef;

/* a ray hit (with the bullets' collector): fraction, normal, the hit collidable's owner
 * (property 1; EAGL_OWNER_NONE without one: then the cast passes), its layer */
#define EAGL_OWNER_NONE (-1)
#define EAGL_OWNER_GONE                                                                                                \
    99999 /* a removed soldier's (below the host's player id: still an NPC's; no soldier's index)                      \
           */
#define EAGL_OWNER_WORLD  (-2)
/* an eye shield's sphere body: its scene sub-object (the overlay +0x80):
 * 0xff (no layer), = its overlay (not 0). shield: the NPC's
 * index (its AI +0x2fe0's overlay), -1 the player's */
#define EAGL_OWNER_SHIELD (-3)
/* what a sticking charge attaches to: the hit collidable's owner (property 1) */
enum {
    EAGL_ATT_NONE = 0,
    /* a compartment: static; gone when it unloads */
    EAGL_ATT_COMP,
    EAGL_ATT_STATIC,  /* GERA's merged static boxes of the placed objects without a script: static, never gone */
    EAGL_ATT_OBJ,     /* a placed object's collision part (its bone proxy / CStaticObj): its frame now */
    EAGL_ATT_SOLDIER, /* a character: the bone of the box the ray hit */
    EAGL_ATT_PLAYER   /* the player's node (0, 0) */
};
/* att_a / att_b: COMP the chunk; OBJ the object and its collision part; SOLDIER the soldier and the bone; mat: the
 * level geometry's material (the .cdb triangle's, -1 none / not level geometry) */
typedef struct {
    float f, n[3];
    int owner;
    int layer;
    int shield;
    int att, att_a, att_b, mat;
} EaglThrownHit;

/* the explosion record, as the original fills it */
typedef struct {
    float center[3];        /* +0x10 */
    float radius, inner;    /* +0x20 BlastRadius, +0x24 BlastInnerRadius */
    float one;              /* +0x28 1.0 */
    float damage, veh_mult; /* +0x2c, +0x30 */
    int type;               /* +0x34 the thrown object's damage type (3) */
    int owner;              /* +0x38 the thrower */
    uint8_t no_light;       /* +0x44 (0: the AI stimulus and the ExplosionLight) */
    uint8_t x3d;            /* +0x3d (1) */
    uint32_t wtype;         /* +0x40 the gun's +0x1e4 (the weapon's type) */
    int only;               /* +0x4c (0 every target; 1 not the player; 2 only the player) */
    int ignore;             /* +0x48 an owner to skip */
    /* +0x48 when the owner to skip is a placed object: its index + 1 (0: none; the mechanic's
     * own blast) */
    int ignore_obj1;
} EaglExplosion;

/* an explosion's target as the original sees it */
typedef struct {
    int id;
    float pos[3];
    float fwd[3];             /* (row 1) */
    float head_z;             /* (a character's JO_head world z; the occlusion test's height) */
    uint8_t player;           /* != 0 */
    uint8_t character;        /* != 0 (characters) */
    uint8_t closeable;        /* != 0 (characters, the player's node) */
    uint8_t invulnerable;     /* the player's */
    uint8_t dispatch;         /* != 0: the stack telegram goes to its handler (characters, the player) */
    uint8_t projectile;       /* != 0 with (another thrown object) */
    uint8_t destroy_by_melee; /* an object whose definition has DestroyByMelee */
    /* a placed object (CStaticObj: its script +0x100, none, itself) */
    uint8_t script; /* != 0 (a mechanic's script): the record goes to it */
    uint8_t body;   /* != 0: the occlusion rays on layer 1, the distance to its body */
    /* the body (+0xdc) exists: closest = (the centre's ray towards the body's origin) */
    uint8_t has_closest;
    float closest[3];
    /* the placed object (eagl_obj index; -1 none): the occlusion rays leave it out */
    int obj;
} EaglExplTarget;

/* the damage telegram 0x2e built */
typedef struct {
    float damage, full, veh_mult; /* [0xc] x the falloff, [0xd], [0xe] */
    int blast;                    /* [4] = 1: the explosion flag (an NPC killed by it ragdolls) */
    float pos[3];                 /* [8..10] the blast's centre */
    int sector, type, zone, mode; /* [0x10] (1: the blast behind the target), [0x11] 5, [0x12], [0x13] 2 */
    uint32_t wtype;               /* [0x14] */
    int attacker;                 /* [2] the thrower's handler */
    float falloff, dist;
    /* a target with a script and no handler (a mechanic) gets the static record (far) / (close):
     * [0] the attacker's script, [1] damage, [2] sector, [3] type, [4] zone, [5] mode, [9] weapon type, [0x14] the
     * vehicle multiplier (1.0 far, the record's +0x30 close); +0x30 / +0x40 (position, normal) are never written: 0 */
    uint8_t obj_record;
    float veh;
} EaglExplDamage;

typedef struct {
    void *u;
    /* on the layer's filter from a to b: the closest hit (any collidable, the owner's included) */
    int (*ray)(void *u, const float a[3], const float b[3], uint32_t layer, EaglThrownHit *h);
    /* the explosion: the host collects its targets (layer 34 sphere) and calls eagl_explosion_hit */
    void (*explode)(void *u, const EaglExplosion *e);
    void (*sound)(void *u, const char *alias, const float pos[3]);
    /* a particle system at M (rows x, y, z, translation; 16 floats); attach: follow object id */
    void (*particle)(void *u, uint32_t type, const float M[16], int attach_thrown_id);
    void (*log)(void *u, const char *line);
    int (*crt_rand)(void *u); /* the C library's rand */
    /* the occlusion ray leaving out one placed object's triangles; NULL: ray */
    int (*ray_skip)(void *u, const float a[3], const float b[3], uint32_t layer, int skip_obj, EaglThrownHit *h);
    /* the thrower's kind for the settle time (owner: characters 1, the player's node 0) */
    int (*owner_is_npc)(void *u, int owner);
    /* AI hooks: a grenade thrown / gone, the group message 0x8d at the blast */
    void (*ai_grenade)(void *u, int thrown_id, int added, const float pos[3]);
    /* the smoke trail (held at +0x308; the object's matrix,
     * then with the velocity x 59.94: m/s); its handle, -1 none. trail_stop: the release's
     */
    int (*trail)(void *u, uint32_t type, const float M[16], const float vel[3]);
    void (*trail_stop)(void *u, int h);
    /* the thrower's NPCMutator offset: 1 with one
     */
    int (*owner_offset)(void *u, int owner, float off[3]);
    /* an eye shield's sphere hit by a thrown object, up to its thrown branch: M = the hit matrix
     * (identity, row 3 the contact point, row 1 the reflection r of d (the object's: its world row 1) about n,
     * rows 2 / 0 from r, then the CRT rand's roll about y), the overlay's burst and the stimulus
     * . (No damage: is for bullets only.) */
    void (*shield)(void *u, int shield, int owner, const float d[3], const float n[3], const float pt[3], float M[16]);
    /* the parent's world frame now (the parent's, a bone's x the character's); 0 when it is gone */
    int (*parent_frame)(void *u, int att, int a, int b, float M[16]);
    /* a compartment's for a thrown object: the material's movement sound (nothing without
     * one), then (sound) request "ProjType_Grenade[_<material>]" at the point and the AI stimulus(0,
     * the owner's AI, the point, 4, 6.0, 0, 2) */
    void (*world_hit)(void *u, int owner, int mat, const float pt[3], int sound);
    /* player 0's position; 0 when there is none. ActivateFromPlayerRadius */
    int (*player_pos)(void *u, float p[3]);
    /* the object leaves the world (unlinks its scene node, so the systems attached to it -- the
     * stuck charge's / settled grenade's ImpactPFX -- go with it; +0x34c is also stopped) */
    void (*gone)(void *u, int id);
} EaglThrownHost;

typedef struct {
    int on, id;
    const EaglThrownDef *d;
    float M[16];        /* rows +0x70 / +0x80 / +0x90 (x, forward, up), translation +0xa0 */
    float v[3];         /* +0x2b0 velocity (per v-blank) */
    float n[3];         /* +0x2c0 the last contact's normal */
    float rot[3], w[3]; /* +0x2d0 the drawn spin angles (never integrated: 0), +0x2e0 random spin rates */
    float life;         /* +0x100 (v-blanks) */
    float contact_t;    /* +0x104 */
    /* +0x350: 1 on the ground, 2 bounced this pass, 4 gravity, 8 settled, 0x10 does not
     * explode, 0x80 dead; +0x351: 1 stuck, 2 ApplyGravity, 4 set off, 8 / 0x10 attached */
    uint8_t f350, f351;
    uint8_t blinky;         /* +0x3ac */
    int att, att_a, att_b;  /* the attachment (+0x351 bit 3 a character's bone, +0x354 the bone; bit 4 an object) */
    float L[16];            /* its local matrix +0x30 (world = L x the parent's frame, mode 3) */
    int nsnd;               /* +0x358: impact sounds played (at most 3) */
    float tA, tB, tS, prox; /* +0x3a0 / +0x3a4 / +0x3a8 / +0x3b4 */
    int owner;              /* +0x1a8 */
    uint32_t layer;         /* +0xd0 */
    uint32_t wtype;         /* +0x1ac (the gun's +0x1e4) */
    float damage;           /* +0x1fc-like: the spawn's damage (unused by grenades: the def's Damage counts) */
    int passes;             /* (log) */
    int trail;              /* +0x308: the smoke trail's particle system (-1 none) */
    /* +0x3b0: ExplodesFromExplosion's phantom (a 0.05 sphere on the object's own layer +0xd0, owner
     * property 1 = the object, so a blast's layer-34 query collects it). Made at the origin, moved
     * to the object's position by the post until it settles (+0x350 bit 3), then left where it
     * is */
    uint8_t has_ph;
    float ph[3];
} EaglThrown;

void eagl_thrown_init(const EaglThrownHost *h, int pool);
void eagl_thrown_clear(void); /* the definitions and the live objects (a level's load / free) */
void eagl_thrown_reset(void); /* the live objects only (a level restart) */
void eagl_thrown_add_def(const EaglThrownDef *d);
const EaglThrownDef *eagl_thrown_def(uint32_t bullet_type);
/* (ProjectileBullet 0) ->: returns the object's id, 0 when the pool is full */
int eagl_thrown_spawn(uint32_t bullet_type, const float muzzle[3], const float dir[3], float speed, uint32_t layer,
                      float damage, int owner, uint32_t wtype);
/* (a player owner's shot): the drawn object's render node +0x60 = the muzzle locator - the
 * object's +0xe0, +0x7d = the player's view, and the smoke trail's +0x120 / +0x13d likewise. The draws
 * add that offset only in a viewport other than +0x7d / +0x13d, i.e. another split-screen
 * player's; in the campaign's one view the object is drawn where it flies, as GERA does. */
/* the world update's two passes: every object's, then (after the physics step)
 * dt in v-blanks */
void eagl_thrown_update(float dt);
/* the host's soldier indices renumbered (its array compacted): owner i < n becomes map[i]; a charge stuck to a removed
 * soldier (map[i] = EAGL_OWNER_GONE) goes with it (the node's destructor -> the child's) */
void eagl_thrown_owner_remap(const int *map, int n);
/* a parent gone (a compartment unloaded: att EAGL_ATT_COMP, a = the chunk): the charges stuck to it are removed */
void eagl_thrown_parent_gone(int att, int a);
void eagl_thrown_post(float dt);
/* set off (explodes at its next post-update when it does explode) */
void eagl_thrown_detonate(int id);
int eagl_thrown_count(void);
/* the live object with this id, NULL when it is gone (the AI's grenade list) */
const EaglThrown *eagl_thrown_by_id(int id);
const EaglThrown *eagl_thrown_get(int i); /* by slot, NULL when free */
/* the live objects' proximity entities (type 2: 0x247 / 0x248), appended from n on (at most max) as
 * eagl_script_obj_proximity's rows: key EAGL_ENT_THROWN | id, the matrix's translation, updated; the new n */
int eagl_thrown_entities(uint32_t *key, float *pos, uint8_t *upd, int n, int max);
/* slot i's ExplodesFromExplosion phantom (+0x3b0) for a blast's layer-34 query: its position and layer (the object's
 * +0xd0); returns the object's id, 0 when the slot has none (free, no phantom, already exploded) */
int eagl_thrown_blast_phantom(int i, float pos[3], uint32_t *layer);
/* for one target of e: 0 when the target takes nothing (occluded, out of range, filtered); for a
 * projectile target the host sets it off (eagl_thrown_detonate) when this returns 2 */
int eagl_explosion_hit(const EaglExplosion *e, const EaglExplTarget *t, EaglExplDamage *out);
void eagl_thrown_level_free(void); /* the level's teardown: its state as at the start-up */
