/* The characters' joint trackers (EALA::Character;, base, set-up, on / off
 * evaluate): a chain of joints turned, a little each step, so that one joint's local Y axis
 * points at a target the character provides. Three per character, made in its constructor and set up: the aim (+0x340:
 * JO_aim over JO_thoracic .. JO_lumbar1, 25 degrees), the prop (+0x4a8: JO_prop, the same
 * chain) and the head (+0x610: JO_head over JO_head .. JO_lumbar2, 40 degrees), each with a rate of 2 rad/s. They are
 * registered with the animation component (sorted by +8, so the order is prop, aim, head) and run
 * after the tracks have written the local pose, before the root motion is taken out. Original GERA code;
 *  */
#pragma once
#include <stdint.h>
#include "anim/eagl_anim.h"

#define EAGL_JT_LIST  32 /* +0xd8: the end joint and its ancestors (inline 24, grows) */
#define EAGL_JT_CHAIN 24 /* +0x38: the turned joints (inline 8, grows) */
typedef struct {
    int pri;                       /* +8: the component's order (0 aim / prop, 1 head) */
    uint8_t on, fading, hold;      /* +0xc on; +0xd fading out; +0xe skip the aim (only ever cleared) */
    int base, top, end;            /* +0x10 the chain's last joint, +0x14 its first, +0x18 the aimed joint */
    float rate;                    /* +0x1c: rad/s (2.0) */
    float w;                       /* +0x20: the fade-out weight (1 -> 0 at 4 per second) */
    float maxang;                  /* +0x24 */
    float cos_h, sin_h;            /* +0x28 / +0x2c: of half the angle (+0x2c is never read) */
    int list[EAGL_JT_LIST], nlist; /* +0x150 / +0x158: the root .. the end joint */
    struct {
        int j;
        float q[4];
    } ch[EAGL_JT_CHAIN]; /* +0x138: top .. base, each with its offset rotation */
    int nch;             /* +0x140 */
} EaglJTrack;

void eagl_jtrack_ctor(EaglJTrack *t);
/* the list and the chain (offsets reset); 0 when a joint is
 * missing or base is not an ancestor of top (GERA: the tracker stays empty) */
int eagl_jtrack_init(EaglJTrack *t, const int32_t *parent, int njoints, int pri, float rate, float angle, int base,
                     int top, int end);
void eagl_jtrack_set(EaglJTrack *t, int on);
/* M = the provider's (the character's world matrix +0x70: rows right, forward, up, position),
 * T = its (the target, world). On: the offsets decay towards none, are applied, then the chain turns towards T
 * by at most rate x dt per joint. Off and fading: the offsets fade out. */
void eagl_jtrack_eval(EaglJTrack *t, float dt, EaglJointPose *pose, const float M[16], const float T[3]);

/* the soldiers' providers. base: on the AI's target object (its aim point +0x80 while it has a target,
 * else the AI's position + 10 x its forward axis). M: the character's world matrix. */
void eagl_jtrack_aim_point(const float base[3], const float M[16], float out[3]); /* character */
void eagl_jtrack_look_point(const float base[3], float out[3]);                   /* z + 0.3 */
/* the angle (radians, x87 precision) from the character's forward axis Y to the target T, positive
 * towards its X axis: atan2(X . d, Y . d), d the unit direction from P */
double eagl_jtrack_target_angle(const float T[3], const float P[3], const float X[3], const float Y[3]);
