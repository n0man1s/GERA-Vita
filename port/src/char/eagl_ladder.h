/* Ladders and zip lines: the level's spline paths, the use prompt the player
 * keeps, and the player's ladder / zip-line state (the player's +0x1080 .. +0x10d8 and its lerp at +0x1170), ported
 * from the original game. Original GERA code.
 *
 *  - paths: built at the level load from the .bpd header's +0x10 table (for each path forwards and backwards),
 * evaluated;
 *  - the player: (the start, the FirstPersonViewScript's 0x1f7), ladder and zip-line branches
 *    (the movement along the path), block (the lerp onto the path:; then, the attach), (the end), clamps, look gate,
 *    branch for bits 0x10000410 (no integration), end on death and (the footsteps).
 *
 * The SSE arithmetic follows the instructions' order in single precision; the x87 parts use long double (80-bit on
 * the x86 hosts of the emulator checks; 64-bit on the Vita, as the game's control word 0x27f). */
#pragma once
#include <stdint.h>
#include "phys/player.h"
#include "char/eagl_prompt.h"

/* ---- the spline paths */
/* the .bpd's path records {id, point count, offset of the points (xyz floats)}; returns the
 * number of paths (each also kept reversed with id + 0x1000000) */
int eagl_spline_load(const uint8_t *bpd, uint32_t size);
void eagl_spline_free(void);
/* the point of path id at t (the segment trunc(t x segments), its fraction). 0: no path has the id (the
 * original then reads the entry past its table; GERA leaves out unchanged) */
int eagl_spline_eval(int32_t id, float t, float out[3]);
/* (tests) for n points (12-byte xyz): segs gets n records of 20 floats, the original's 0x50 bytes from +4:
 * {1/length (+4), pad x3, A (+0x10) .. D (+0x40), each 4 floats with the w the original leaves}; reverse: the points
 * from the last */
void eagl_spline_build(const float *pts, uint32_t n, int reverse, float *segs);
void eagl_spline_seg_eval(const float *seg, float u, float out[3]); /* on one record */

/* ---- the player's ladder / zip line */
typedef struct {
    float t, dur;            /* +0x1170 / +0x1174: the turn's time and length (v-blanks) */
    float t2, dur2;          /* +0x1178 / +0x117c: the move's */
    float axis[3];           /* +0x1180 */
    float tgt[3];            /* +0x1190: the direction turned to */
    float to[3];             /* +0x11a0: the move's end */
    float from[3];           /* +0x11b0: its start */
    float total, rate;       /* +0x11c0 the angle, +0x11c4 the angle per v-blank */
    uint8_t turning, moving; /* +0x11c8 / +0x11c9 */
} EaglLerp;
typedef struct {
    uint8_t attached; /* +0x1080: on the path (the lerp done) */
    float t;          /* +0x1084: the path's parameter */
    int32_t path;     /* +0x10ac: -1 none */
    uint8_t reverse;  /* +0x10b0: the ladder's path runs downwards (forward lowers t) */
    float base[3];    /* +0x10c0: the forward when it attached (the turn limit's centre) */
    /* +0x10d0 / +0x10d4 / +0x10d8: MaxLadderTurnAngle, +-MaxLadderLookAngle (radians) */
    float turn_lim, look_hi, look_lo;
    uint32_t snd;  /* +0x530: the zip line's sound */
    float step_t;  /* +0x4a8: the footsteps' timer (seconds) */
    EaglLerp lerp; /* +0x1170 */
} EaglLadder;

typedef struct {
    void *ctx;
    uint32_t (*flags)(void *ctx);                               /* the player's +0x240 */
    void (*set_flags)(void *ctx, uint32_t set, uint32_t clear);
    void (*fpv)(void *ctx, int telegram);                       /* to its FirstPersonViewScript */
    void (*crouch_action)(void *ctx);
    uint32_t (*sound)(void *ctx, uint32_t alias);               /* on the player's node */
    void (*sound_stop)(void *ctx, uint32_t handle);
    void (*rearm)(void *ctx);                                   /* +0x4c8 = 1: the prompt held again */
    /* (Mvmt_<kind>_<material>, 2D) */
    void (*step_sound)(void *ctx, int kind, int material, float vol, float pitch);
    void (*log)(const char *fmt, ...);
    void (*zoom_off)(void *ctx);
} EaglLadderHost;
void eagl_ladder_set_host(const EaglLadderHost *h);

void eagl_ladder_reset(EaglLadder *l); /* part: +0x1080 = 0, +0x10ac = -1 */
/* (the FirstPersonViewScript's 0x1f7), with the prompt the player holds */
void eagl_ladder_start(EaglLadder *l, Player *p, const PlayerTuning *t, const EaglPrompt *r);
/* branches for +0x240 bits 10 / 28, before the physics step; fwd: the forward stick (-1..1) as the
 * controller passes it. Returns 1 when one of them took the step (the speeds are then 0; the position may be set) */
/* vb: the step (60 fps) */
int eagl_ladder_move(EaglLadder *l, Player *p, const PlayerTuning *t, const EaglPrompt *r, float fwd, float vb);
/* the player's look and physics for this step (gate, clamps, branch):
 * sets Player's look_off / yaw_clamp / pitch_clamp / fixed */
void eagl_ladder_player_state(const EaglLadder *l, Player *p, const EaglPrompt *r);
/* block, after the physics (vb: the step in v-blanks) */
void eagl_ladder_post(EaglLadder *l, Player *p, const PlayerTuning *t, const EaglPrompt *r, float vb);
void eagl_ladder_detach(EaglLadder *l, Player *p, const EaglPrompt *r);
/* mx / my the movement stick (the actions 0x93 / 0x94), alive: health above 0 */
void eagl_ladder_footsteps(EaglLadder *l, const Player *p, const PlayerTuning *t, const EaglPrompt *r, float mx,
                           float my, int alive, float vb);

/* (tests) the turn's parts on a row-vector matrix (rows 0..2 at M[0], M[4], M[8]) */
void eagl_lerp_turn_start(EaglLerp *e, const float M[16], float frames, const float dir[3]);
void eagl_lerp_turn_step(EaglLerp *e, float M[16], float dt);
void eagl_lerp_turn(EaglLerp *e, float M[16], float dt, float *dpitch, float *dyaw);
void eagl_lerp_move_start(EaglLerp *e, const float from[3], float frames, const float to[3]);
void eagl_lerp_move(EaglLerp *e, float out[3], float dt);
void eagl_euler(const float M[16], float *a, float *b, float *c);
void eagl_ladder_level_free(void); /* the level's teardown: its state as at the start-up */
