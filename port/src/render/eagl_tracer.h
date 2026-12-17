/* The bullet tracers: ProjectileBullet's render-node submission (bucket 0x0d) and its draw
 * (the non-laser half, then through the tracer's immediate renderer). Traced from
 * the original game;  "Bullet tracers". Pure arithmetic, as the executable:
 * SSE single precision, the x87 steps in double (the game's control word 0x27f: 53-bit). Build with
 * -ffp-contract=off. */
#ifndef EAGL_TRACER_H
#define EAGL_TRACER_H
#include <stdint.h>

typedef struct {
    float p0[3]; /* +0xe0: the bullet's position after its last post-update (GERA Bullet.prev) */
    float p1[3]; /* +0x200: the one before (Bullet.prev2) */
    float q[3];  /* +0x2d0: the spawn position */
    float w[3];  /* +0x2e0: zeroed and never written again (kept for the arithmetic) */
    float speed; /* +0x1e4: the step length per v-blank */
    float off;   /* +0x1e8: the tracer offset, rolled in [TracerOffsetMin, TracerOffsetMax] at the spawn */
    float scale; /* the definition's +0x58 TracerScale */
    /* +0x1f4 bit 3 (the start taken from +0x200); only bullet sets it, and
     * nothing calls that on a bullet */
    int swap;
    float fwd[3], up[3]; /* the drawing camera's world rows 1 and 2 */
} EaglTracerIn;

/* tracer half: 1 and the triangle strip's four corners v[0..3] (uv (0,0) (0,1) (1,0) (1,1), colour
 * 0x80ffffff), or 0 when nothing is drawn (TracerScale 0, or the last step shorter than 0.01) */
int eagl_tracer_quad(const EaglTracerIn *in, float v[4][3]);
/* heap key: int(|bullet +0xa0 - camera +0xa0|^2) (0x80000000 when it does not fit) */
uint32_t eagl_tracer_key(const float bullet[3], const float cam[3]);
/* gates. player_owned: the owner (+0x1b0) answers (a player) and the bullet has a gun (+0x1e0);
 * same_view: the drawing camera's +0x3c4 is not -1 and equals that player's. Returns 1 when it submits. */
int eagl_tracer_submits(float scale, uint32_t def_flags, int player_owned, int same_view, uint8_t flags, float delay);
#endif
