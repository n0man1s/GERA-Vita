/* The mechanic AI (EA's vehicle AI), first layer: the turrets. VehicleWeaponTurretComponent with its turret
 * AI and joint controller, VehicleWeaponHardPointComponent
 * and the vehicle weapon, on SkeletalCompositeObjects.
 * The vehicle AI proper (helicopters, drones: VehicleAIComponent) is not
 * ported yet. Original GERA code. */
#pragma once
#include <stdint.h>
#include "anim/eagl_anim.h"
#include "core/eagl_bpd.h"
#include "char/eagl_projwpn.h"

/* ---- the joint controller (component +0x9c; init, set-up, enable, per evaluate) */
#define EAGL_JAIM_CHAIN 24
typedef struct {
    /* +0xc enabled, +0xe hold the angles, +0xf moved more than half a step this
       evaluate (the turret's moving sound), +0x10 ResetAimOnDisable */
    uint8_t on, hold, moved, reset;
    int joint, pivot;                    /* +0x14 the rotated joint (PivotJoint), +0x18 the chain's end (FireJoint) */
    float turn, pitch_max, yaw_max, w20; /* +0x1c MaxTurnSpeed (rad/s), +0x24 / +0x28 the clamps (rad), +0x20 */
    int chain[EAGL_JAIM_CHAIN], nchain;  /* +0x30 / +0xc0: the chain end's ancestors from the root, then itself */
    float yaw, pitch;                    /* +0x90 / +0x94 */
    float qyaw[4], qpitch[4];            /* +0x98 / +0xa8 */
} EaglJointAim;
void eagl_jaim_init(EaglJointAim *c);
void eagl_jaim_setup(EaglJointAim *c, const int32_t *parent, int njoints, float turn, float pitch, float yaw, int joint,
                     int pivot);
void eagl_jaim_enable(EaglJointAim *c, int on);
/* dt: seconds; M: the object's world matrix (rows, translation in row 3); target: the aim point (read while on) */
void eagl_jaim_eval(EaglJointAim *c, float dt, EaglJointPose *pose, const float M[16], const float target[3]);
void eagl_jaim_quat(float out[4], float ax, float ay, float az, float ang);

/* ---- the host: placed objects, weapons, sounds */
typedef struct {
    void *ctx;
    int (*obj_of_inst)(void *ctx, uint32_t inst); /* the .bpd instance's placed object, -1 */
    int (*alive)(void *ctx, int obj);
    int (*joint)(void *ctx, int obj, const char *name);             /* the composite's joint index, -1 */
    const int32_t *(*parents)(void *ctx, int obj, int *n);          /* the skeleton's parent indices */
    int (*joint_world)(void *ctx, int obj, int joint, float M[16]); /* rows: right, forward, up, translation */
    void (*matrix)(void *ctx, int obj, float M[16]);                /* the object's world matrix */
    int (*weapon)(void *ctx, const char *crp, EaglWpnTuning *out);
    /* the muzzle flashes (at the joint matrix) and the projectile */
    void (*shot)(void *ctx, int obj, const EaglWpnTuning *w, const float pos[3], const float dir[3], uint32_t layer,
                 int allow_decal, const uint32_t *flash, int nflash, const float Mj[16]);
    void (*sound)(void *ctx, int obj, uint32_t alias); /* a positional sound at the object */
    int (*loop)(void *ctx, int obj, uint32_t alias);   /* the moving sound, 0 none */
    void (*loop_stop)(void *ctx, int handle);
    uint32_t (*rand)(void *ctx);                       /* the game's generator */
    void (*log)(const char *line);
    /* the object's model bounds in the world (its model; 0 without a model) */
    int (*world_box)(void *ctx, int obj, float mn[3], float mx[3]);
    /* muzzle flashes alone (each at the joint matrix), made before the shot's draws;
     * NULL: shot makes them (after the draws) */
    void (*flash)(void *ctx, const uint32_t *flash, int nflash, const float Mj[16]);
} EaglVehHost;

/* a new level: one turret per SkeletalCompositeObject instance whose definition has a VehicleWeaponTurretComponent,
 * with its definition's hard points (the components bind by ObjectDefBinding). Returns the turrets made. */
int eagl_veh_load(const Bpd *bpd, const EaglVehHost *host);
void eagl_veh_reset(void);
/* the components' updates for one game step and their timers, in v-blanks */
void eagl_veh_step(float vblanks);
/* the composite's animation evaluate for object obj (the joint controllers'; dt in seconds): 1 when the
 * object has a controller (the pose was modified) */
int eagl_veh_pose(int obj, EaglJointPose *pose, float dt);
int eagl_veh_has_object(int obj); /* the object hosts a turret (keep it posed) */
/* a user message (CRC) to the object's components: EnableAIMessage / DisableAIMessage,
 * the hard points' Start/Stop/FireMessage. Returns 1 if handled. */
int eagl_veh_message(int obj, uint32_t crc);
/* SCO_EnterDeathState (the fire timer keeps
   running, but the turret is disabled) */
void eagl_veh_death_state(int obj);
struct EaglAgent;
int eagl_veh_count(void);
/* the EM hack.: of the EyeSensitive turrets (the list, in
 * creation order) enabled (+0x30) and not of team 1, the nearest whose pivot (a sphere of 0.1) is in the hack frustum
 * (FrustumWidth x FrustumHeight, near 2, far TurretRange) within TurretRange; then a clear layer-4 ray (clear(a, b))
 * from the camera to its object's box centre pulled back by the largest half extent (at least 1). -1 none.
 * eagl_veh_hack: the activation's (team 1, the target dropped, the sensor made again)
 * and (the weapon's projectile layer). */
int eagl_veh_hack_find(const float L[16], float range, float fw, float fh,
                       int (*clear)(const float a[3], const float b[3]));
int eagl_veh_hacker(int obj); /* a hacked turret object's hacker (the turret AI +0x34), -1 none */
void eagl_veh_hack(int t);
/* the hack's reticle: the EyeSensitive turrets enabled (+0x30), in the list's order: their index, object and
 * whether of team 1; a turret's pivot position */
int eagl_veh_eye_turrets(int *idx, int *obj, uint8_t *team1, int max);
int eagl_veh_turret_pos(int t, float p[3]);
int eagl_veh_turret_team(int obj); /* the turret AI's team (+0x30), -1 no turret */
void eagl_veh_describe(void (*log)(const char *line));
/* the vehicle AI's weapons (eagl_vehai.c): AIFireAllWeaponsWithTarget (target) / AIFireAllWeapons (NULL),
 * and NotifyStartFiring (a capped hard point waits PerBurstFiringDelay) */
/* lift (GERA departure): metres added to the aim's height for the ProjectileBullet weapons only */
void eagl_veh_fire_all(int obj, const float *target, float lift);
/* PostCreationInit from a composite's VehicleAIComponent: arch(obj) gives its
 * archetype's Inaccuracy, StartFireMissOffset and TimeTillPerfectAim (0: the composite has none); after both loads */
void eagl_veh_post_creation(int (*arch)(int obj, float *inacc, float *miss, float *ttpa));
void eagl_veh_notify_start_firing(int obj);
void eagl_veh_level_free(void); /* the level's teardown: its state as at the start-up */
