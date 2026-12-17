/* The soldiers' ragdoll as GoldenEye: Rogue Agent builds and runs it: the animation node made (0xd0 bytes), built on
 * its first update (ten capsule bodies, nine hkRagdollConstraints, the explosion's
 * impulse) and posing the skeleton from the bodies every update. Original GERA code. */
#pragma once
#include <stdint.h>
#include "anim/eagl_anim.h"

#define EAGL_RD_BODIES 10
#define EAGL_RD_CONS   9

typedef struct {
    int on;
    int body[EAGL_RD_BODIES], joint[EAGL_RD_BODIES]; /* the body keyed by its joint A */
    int cons[EAGL_RD_CONS];
    float M[16], Mi[16]; /* the character's matrix at the start, and its inverse */
    uint8_t *over;       /* per skeleton joint: posed from a body */
    /* +0x8c the average kinetic energy, +0x90, +0xb0 */
    float ke_avg;
    uint32_t steps;
    int settled;
    float pv[3];         /* +0xa0 the key body's (JO_pelvis, +0xb4) last velocity */
    int64_t last_jolt;   /* +0xb8 the step of the last velocity jump (-1 none) */
    int done;            /* +0x94 the node told its layer it has finished */
    float (*frozen)[16]; /* the StaticPose node that replaced it, or NULL */
    uint32_t gen;        /* the Havok world's (hk_world_gen) */
} EaglRagdoll;

/* what one update reports to the node's layer (node +0x30 - 8): event 0xca0a with the value (layer,
 * the character's event handler: Mvmt_BodyFall_Sml / Med / Lrg), the node finished (layer
 * the listener +0x10: the action, its entry done), the fall below z -250 */
typedef struct {
    int event;
    uint32_t value;
    int finished;
    int fell;
} EaglRagdollOut;

/* parameters as the character's +0xcf0 .. +0xd04 hold them */
typedef struct {
    float centre[3];   /* +0x20: the impulse's origin (the explosion) */
    int all;           /* +0xbc: every body at half strength, else the pelvis alone */
    float power;       /* +0xc0 */
    const char *joint; /* +0xc4: a joint for an extra linear impulse (NULL none) */
    float joint_scale; /* +0xc8 */
} EaglRagdollKick;

/* the build: rest = the skeleton's rest pose in model space, Wm = the
 * current model-space joint matrices, M = the character's world matrix (row vectors). 0 on success. */
int eagl_ragdoll_start(EaglRagdoll *r, const EaglSkel *sk, const float (*rest)[16], const float (*Wm)[16],
                       const float M[16], const EaglRagdollKick *k);
/* the update: Wm from the bodies (model space) and, for the joints without one, their parent's x the rest
 * pose (pose = the skeleton's rest pose); o (may be NULL) what it reports */
void eagl_ragdoll_pose(EaglRagdoll *r, const EaglSkel *sk, const EaglJointPose *pose, float (*Wm)[16],
                       EaglRagdollOut *o);
void eagl_ragdoll_free(EaglRagdoll *r);
/* (log) the pelvis body's world position and speed */
int eagl_ragdoll_state(const EaglRagdoll *r, float p[3], float *speed);
/* the key body's (JO_pelvis, +0xb4) translation (its motion's +0xb0) and linear velocity (+0x40): the bump query at the
 * end of */
int eagl_ragdoll_key(const EaglRagdoll *r, float p[3], float v[3]);
