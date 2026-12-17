/* The camera's shake (the camera object's +0x2f0 component;, the shake types, the step
 * from the camera's update). Original
 * GERA code.
 *
 * One shake runs at a time: a new start replaces it. Its parameters {intensity, frequency, duration} (+ an optional
 * source position and the distance falloff 1 / (q d^2 + l d + c)) set an amplitude that falls linearly to 0 over the
 * duration (v-blanks; -1 = endless, the amplitude then stays) and phases that run frequency x 2pi over the duration.
 * Undirected shakes turn the camera about its own right, up and forward axes by sin(phase) x amplitude x 0.05 rad;
 * a directed one (the player's damage hits) about one axis built from the direction, by (sin + 1) x amplitude x 0.025.
 * The step changes the render camera only: the player's aim (M160) is untouched. */
#pragma once
#include <stdint.h>

typedef struct {
    float amp, freq, dur; /* [0] intensity, [1] frequency, [2] duration (v-blanks) */
    float src[3];         /* [4..6] the source (the falloff's centre) */
    float att[3];         /* [8..10] quadratic, linear, constant terms; (0, 0, 1): no falloff */
} EaglShakeParams;

void eagl_cshake_set_rand(uint32_t (*fn)(void *ctx), void *ctx); /* generator */
/* the camera's matrix before the shake (rows right, forward, up, position): the directed start's frame (+0xd0) */
void eagl_cshake_set_base(const float M[16]);
void eagl_cshake_start(const EaglShakeParams *p, const float *dir); /* (dir: NULL undirected) */
/* types 0 (0.6, 4, 10), 1 (1.25, 3, 30), 2 (2, 8, 55), 3 (3, 8, 55), 4 / 5 (1, 2, 30); others nothing */
void eagl_cshake_type(int type, const float *dir);
/* the camera update's part: while the duration is above 0 or -1, the step on M (dt in v-blanks) */
void eagl_cshake_apply(float dt, float M[16]);
int eagl_cshake_active(void);
void eagl_cshake_reset(void);
void eagl_cshake_level_free(void); /* the level's teardown: its state as at the start-up */
