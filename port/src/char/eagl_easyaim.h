/* The player's easy aim (the profile's isAutoAimOn, player +0x284): the target search through the PlayerEasyAimFrustum
 * (with the frustum class), the guns' guided direction and the arms' TurnRight
 * lean towards the target, ported from the original game. Original GERA code.
 *
 *  - Every post-physics pass, while the player lives, easy aim is on and the view is not zoomed
 *    (+0x541): the view L = M160 (the camera's player-local matrix, +0x160) x the player node's world matrix (+0x80),
 *    orthonormalised. The aim object at +0x1144 (its +0 the PlayerTuning block) looks for a target in the frustum
 *    PlayerEasyAimFrustumWidth / Height (at 1 m) / Near / Far along L's forward row; D = the unit vector from L's
 * position to the target's JO_thoracic, or L's forward when there is none.
 *  - Each hand's weapon whose tuning has AbleToUseEasyAim (+0x11b) gets D as its gun logic's direction (+0x210); the
 * gun logic fires along it in its own post-physics update, which comes after the player's.
 *  - With at least one such weapon, the arms' TurnRight (+0x37c) moves 0.05 per step towards the horizontal angle from
 *    L's forward to D x 1.912 (x -1.5 when the target is to the left, x 0.5 to the right), or halves when that is 0.
 *    then leaves TurnRight / TurnUp to it (no look-rate lean while easy aim is on).
 *
 * The arithmetic follows the executable's: SSE parts in single precision in the instructions' order, the x87 parts
 * (the normalisations, acos) in double (the game's control word 0x27f: 53-bit). Build with -ffp-contract=off. Checked
 * against the original in an emulator. */
#ifndef EAGL_EASYAIM_H
#define EAGL_EASYAIM_H

/* the frustum's six planes (frustum +0x50 + 0x20 i): the normal (x, y, z) and d (+0x10); inside: n . p - d <= 0.
 * 0 near (y >= Near), 1 far, 2 / 3 left / right (|x| <= W/2 y), 4 / 5 top / bottom (|z| <= H/2 y), in L's frame
 * (row 0 right, row 1 forward, row 2 up), then moved into the world */
typedef struct {
    float n[6][3], d[6];
} EaFrustum;

/* (the local planes; W or H 0 -> 0.1, Near < 0 -> 0.1, Far < Near -> Near + 1), then (each plane
 * through M, and normalised). M: 16 floats, row vectors (row 3 the translation). */
void ea_frustum(EaFrustum *f, float w, float h, float nr, float fr, const float M[16]);
/* with a sphere (CVolSphere; the target test's radius 0.1): 1 outside a plane, 2 otherwise. The
 * planes are taken in order and the first one the sphere straddles answers 2 (the rest are not looked at). */
int ea_frustum_sphere(const EaFrustum *f, const float c[3], float r);
/* (L = A x B, row vectors) then (rows 0..2 orthonormalised, row 0 first) */
void ea_view(const float A[16], const float B[16], float L[16]);
/* v normalised (x87 length; unchanged when it is 0) */
void ea_norm(float v[3]);
/* point: the joint's model-space translation J (its matrix +0x30) through the world matrix W */
void ea_joint_point(const float J[3], const float W[16], float out[3]);
/* score part: |pos - eye|^2 (SSE) */
float ea_dist2(const float pos[3], const float eye[3]);
/* direction: D = unit(P - L's translation) */
void ea_dir(const float P[3], const float L[16], float D[3]);
/* the end of: the arms' TurnRight after one step, from the view L (orthonormal), the direction D and the
 * current value. is acos(clamp(a . b, -1, 1)) on the horizontal (z-free) forward and D. */
/* vb: the update's v-blanks (60 fps, step60.h) */
float ea_turn(const float L[16], const float D[3], float cur, float vb);

#endif
