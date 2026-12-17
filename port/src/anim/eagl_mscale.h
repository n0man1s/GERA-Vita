/* MotionScaleOperator's node:
 * the child's root motion scaled by the operator's parameter, and foot planting on JO_hip_R / JO_hip_L
 * (per leg, the two-bone solve). Original GERA code. */
#pragma once
#include <stdint.h>
#include "anim/eagl_anim.h"

#define EAGL_MS_CHAIN 8 /* the chains' inline storage (+0x38 / +0x58, 8 entries) */
typedef struct {
    int on;                                 /* +0xb0: both hips found */
    int hip[2];                             /* +0xb4 / +0xb8 */
    int chain[2][EAGL_MS_CHAIN], nchain[2]; /* +0xbc / +0xd4: hip, its parents, while > 0 */
    float len[2][2];                        /* +0xec + 8k: thigh (the knee's translation), shin (the ankle's) */
    float ref[2][3];                        /* +0xfc + 0xc k: the reference pose's ankle in the root's frame */
    float plant[2][3];                      /* +0x114: the planted foot target */
    float prev[2][3];                       /* +0x12c: the animated ankle last step */
} EaglMScale;

/* the hips and chains (lookups, joint-mask test). Returns m->on. */
int eagl_ms_setup(EaglMScale *m, const int32_t *parent, int njoints, int hip_r, int hip_l);
/* the ctor's arithmetic: ref = operand 0 evaluated with dt 0, cur = the child evaluated with dt 0, v = the
 * parameter at creation */
void eagl_ms_init(EaglMScale *m, const EaglJointPose *ref, const EaglJointPose *cur, float v);
/* the root's translation x v, then (when on) both legs */
void eagl_ms_apply(EaglMScale *m, float dt, float v, EaglJointPose *pose, int apply);

/* the track cross-fades' per-joint arithmetic: blend (rotation nlerp(w, a, pose),
 * translation (pose - a) w + a, into pose), and addition of the new side's progress since its first pose */
void eagl_xf_blend(float w, const EaglJointPose *a, EaglJointPose *pose, int nj);
void eagl_xf_add(const EaglJointPose *first, const EaglJointPose *cur, EaglJointPose *pose, int nj);
