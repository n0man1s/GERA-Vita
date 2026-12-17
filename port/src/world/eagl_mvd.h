/* Object motion files (.mvd) and camera field-of-view tracks (.fvd), as AnimatedMovingMech / AnimatedCameraMech use
 * them. Original GERA code:
 *  - .mvd (loader, kept in the list): "MVD\0", +4 the key period in v-blanks (int),
 *    +8 the key count, +0xc cumulative (positions are offsets: kind 0 sums them at load), +0xd the kind:
 *    0 = 32-byte keys {pos x y z, pad, quat w x y z}, otherwise 14-byte keys
 *    {3 x pos, 4 x quat} of 16-bit floats with the exponent bias +0xe (kind 1: 0x7b)
 *    for the positions and 0x6f for the rotations.
 *  - The mover (the object's +0x150; set, play, step): keys of `period` v-blanks; the pose
 *    is the lerp of the positions and the slerp of the rotations between the current and the next key.
 *  - .fvd (the camera's +0x3b0 track): +4 count, then {fov, duration, link}
 *    records. */
#pragma once
#include <stdint.h>

typedef struct {
    int period, count, cumulative, kind, bias;
    float *pos; /* count x 3 */
    float *rot; /* count x 4: w, x, y, z */
} EaglMvd;
int eagl_mvd_load(EaglMvd *m, const uint8_t *b, uint32_t size); /* 0 on success */
void eagl_mvd_free(EaglMvd *m);
/* the rotation matrix of a key's quaternion (rows, the engine's row-vector convention), translation 0 */
void eagl_mvd_quat_matrix(const float q[4], float M[16]);

typedef struct {
    const EaglMvd *m;
    float period, t;     /* +0x160 (v-blanks per key), +0x15c */
    int count, key, end; /* +0x158, +0x164, +0x154 (0: loop) */
    int msg;             /* +0x150: the done message, -1 none */
    int moving, cumul;   /* +0x110 bits 1 / 0 */
    /* +0x110 bit 5 (MotionIsPlayerRelative), +0xa0 set (the owner's script, after the first play) */
    int prel, owner;
    float base_q[4], base_p[3]; /* +0xd0 / +0xc0: a cumulative motion's base (at placement, or the play's) */
    /* +0x190: the lerped position (player-relative added; a cumulative motion's base not applied) */
    float tpos[3];
    float pos[3], rot[4]; /* the pose (the target the keyframed body reaches this step): / +0x174 */
} EaglMover;
void eagl_mover_set(EaglMover *v, const EaglMvd *m); /* (NULL clears) */
/* (mover, from the object's placement): the base of a cumulative motion = the matrix */
void eagl_mover_place(EaglMover *v, const float M[16]);
/* start / end keys (clamped), the done message (-1 none). Only once the mover has its owner
 * (+0xa0, set after the first play: owner = the object has a script): MotionIsPlayerRelative (prel, not
 * for a cumulative motion) and CumulativeTransformation (cumtrans: the base taken again from the object's matrix M).
 * Not cumulative: the object is put on the start key's pose (returned in pos / rot, has_pose 1). */
void eagl_mover_play(EaglMover *v, int start, int end, int msg, int cumtrans, int prel, const float M[16], int owner,
                     int *has_pose);
/* one step of vb v-blanks while moving (player: player 0's position, for a player-relative motion; may be
 * NULL). Returns 1 when the pose changed; *done: the end key was reached (the done message is due, when msg >= 0);
 * *looped: a loop wrapped (message 0xc3 to the owner) */
int eagl_mover_step(EaglMover *v, float vb, const float *player, int *done, int *looped);
void eagl_mover_pause(EaglMover *v);  /* +0x110 bit 1 cleared */
void eagl_mover_resume(EaglMover *v); /* set (even past the end) */
/* EA's quaternion helpers (w x y z), as the mover uses them: (a matrix's), (a row vector times the
 * quaternion's matrix), (a = a b) */
void eagl_quat_from_matrix(const float M[16], float q[4]);
void eagl_quat_rotate(const float q[4], const float v[3], float o[3]);
void eagl_quat_mul(float a[4], const float b[4]);

typedef struct {
    /* the records (12 bytes each) */
    const uint8_t *b;
    uint32_t n;
    int cur; /* +8: the current record, -1 none */
    /* +0xc, +0, +1 */
    float t;
    int active, paused;
} EaglFvd;
void eagl_fvd_start(EaglFvd *f, const uint8_t *b, uint32_t size); /* (NULL: nothing) */
/* the track's FOV this step (full degrees, as the data; the engine halves it), advancing by vb; returns 0
 * when the track is not active (the camera's own FOV applies) */
int eagl_fvd_step(EaglFvd *f, float vb, float *fov);
