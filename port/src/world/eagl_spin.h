/* SpinComponent (class registration, pool SpinComponentMax x 0x68): on a
 * SkeletalCompositeObject definition (ObjectDefBinding), one per composite instance, made with the composite
 * (then -> its Enter). The ctor makes a joint controller (+0x38,
 *) on SpinJoint with the rate DegreesPerSecond x pi/180 (negated when SpinDirection
 * is 0) about the local axis SpinAxis (0 x, 1 y, 2 z, else none) and registers it with the composite's animation
 * component. Its Enter sets SpinJoint's bone proxy filter to 0xff: the
 * spinning part collides with nothing until EnterRagdoll's filter 3. The controller's evaluate (with the
 * animation's dt in seconds): the angle += rate x dt, wrapped into [-2pi, 2pi] by whole turns; the joint's local
 * rotation is replaced by the normalised quaternion (axis sin(a/2), cos(a/2)) (each clamped to at most 1). No
 * messages (an empty handler table), no update of its own (is a ret 4), never disabled (+0xc
 * stays 0). Campaign: the DN_Osprey propellers (1_32, 1_33), PG_Helo (1_33), the DN_Helicopter rotors (1_40, 1_52,
 * 1_55), Osprey_Crabkey (1_91). Original GERA code. */
#pragma once
#include <stdint.h>
#include "core/eagl_bpd.h"
#include "anim/eagl_anim.h"

typedef struct {
    void *ctx;
    void (*log)(const char *line);
    int (*obj_of_inst)(void *ctx, uint32_t inst); /* the .bpd instance's placed object, -1 */
    int (*alive)(void *ctx, int obj);
    /* the composite's joint index (by the name's CRC), -1 */
    int (*joint)(void *ctx, int obj, const char *name);
    int (*nocoll)(void *ctx, int obj, int joint); /* the joint's bone proxy */
    uint32_t (*lives)(void *ctx, int obj);        /* times made alive (eagl_objects_lives), NULL none */
} EaglSpinHost;

int eagl_spin_load(const Bpd *bpd, const EaglSpinHost *host); /* returns the spin components */
void eagl_spin_reset(void);
/* the components made / let go with their composites (when it comes alive) */
void eagl_spin_step(void);
/* the controllers' evaluate on the composite's evaluated pose, dt in seconds; 1 when one posed */
int eagl_spin_pose(int obj, EaglJointPose *pose, float dt);
/* (the emulator check) one evaluate on a bare controller: angle / rate / axis in, pose[joint] out */
void eagl_spin_eval_raw(float rate, float *angle, const float axis[3], float dt, float q[4]);
void eagl_spin_level_free(void); /* the level's teardown: its state as at the start-up */
