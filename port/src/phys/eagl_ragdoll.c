/* The soldiers' ragdoll: see eagl_ragdoll.h. Original GERA code; approximations are marked "GERA:". Matrices are EA's
 * row-vector 4x4 (rows = axes, translation 12..14). */
#include "phys/eagl_ragdoll.h"
#include "phys/eagl_hk.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

#define PI_F 3.1415927f

static void mat_mul(const float A[16], const float B[16], float R[16]) { /* R = A x B, may alias */
    float T[16];
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
            T[4 * r + c] =
                A[4 * r] * B[c] + A[4 * r + 1] * B[4 + c] + A[4 * r + 2] * B[8 + c] + A[4 * r + 3] * B[12 + c];
    memcpy(R, T, 64);
}
static void minv_rigid(const float M[16], float R[16]) { /* rotation transposed, translation back */
    float T[16];
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) T[4 * r + c] = M[4 * c + r];
    T[3] = T[7] = T[11] = 0;
    T[15] = 1;
    for (int c = 0; c < 3; c++) T[12 + c] = -(M[12] * T[c] + M[13] * T[4 + c] + M[14] * T[8 + c]);
    memcpy(R, T, 64);
}
/* a point into M's space: ((p - t) . row0, . row1, . row2) */
static void to_local(const float M[16], const float p[3], float o[3]) {
    float d[3] = { p[0] - M[12], p[1] - M[13], p[2] - M[14] };
    for (int k = 0; k < 3; k++) o[k] = d[0] * M[4 * k] + d[1] * M[4 * k + 1] + d[2] * M[4 * k + 2];
}
/* q^-1 v for the body's rotation, i.e. v in the body's space (the matrix's rows), normalised as does
 */
static void axis_local(const float M[16], const float v[3], float o[3]) {
    for (int k = 0; k < 3; k++) o[k] = v[0] * M[4 * k] + v[1] * M[4 * k + 1] + v[2] * M[4 * k + 2];
    float l = sqrtf(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]);
    if (l > 0.0f)
        for (int k = 0; k < 3; k++) o[k] /= l;
}
/* v rotated by the angle a about the unit axis u (right-handed) */
static void rot_axis(const float u[3], float a, float v[3]) {
    float s = sinf(a * 0.5f), w = cosf(a * 0.5f), q[3] = { u[0] * s, u[1] * s, u[2] * s };
    float qv = q[0] * v[0] + q[1] * v[1] + q[2] * v[2], f = w * w * 2.0f - 1.0f;
    float x[3] = { q[1] * v[2] - q[2] * v[1], q[2] * v[0] - q[0] * v[2], q[0] * v[1] - q[1] * v[0] }, o[3];
    for (int k = 0; k < 3; k++) o[k] = f * v[k] + qv * 2.0f * q[k] + w * 2.0f * x[k];
    memcpy(v, o, 12);
}

/* bodies: -> a capsule from A's origin to B's in A's rest frame */
static const struct {
    const char *a, *b;
    float r, mass, fric;
    uint32_t layer;
} BODY[EAGL_RD_BODIES] = {
    { "JO_pelvis", "JO_thoracic", 0.125f, 10.0f, 1.0f, 0x2c },
    { "JO_thoracic", "JO_neck", 0.125f, 10.0f, 0.8f, 0x2d },
    { "JO_hip_L", "JO_knee_L", 0.125f, 20.0f, 0.6f, 0x2f },
    { "JO_hip_R", "JO_knee_R", 0.125f, 20.0f, 0.6f, 0x30 },
    { "JO_knee_L", "JO_ankle_L", 0.125f, 10.0f, 0.4f, 0x2f },
    { "JO_knee_R", "JO_ankle_R", 0.125f, 10.0f, 0.4f, 0x30 },
    { "JO_shoulder_L", "JO_elbow_L", 0.125f, 5.0f, 0.5f, 0x2d },
    { "JO_shoulder_R", "JO_elbow_R", 0.125f, 5.0f, 0.5f, 0x2e },
    { "JO_elbow_L", "JO_wrist_L", 0.125f, 3.0f, 0.3f, 0x2d },
    { "JO_elbow_R", "JO_wrist_R", 0.125f, 3.0f, 0.3f, 0x30 },
};
/* with the angles in units of pi */
static const struct {
    const char *p, *c;
    float tw[3], pl[3], p5, p6, p7, p8, p9;
} CONS[EAGL_RD_CONS] = {
    { "JO_pelvis", "JO_thoracic", { 0, 0, 1 }, { 1, 0, 0 }, 0.0f, 0.2f, -0.05f, 0.05f, 0.15f },
    { "JO_pelvis", "JO_hip_L", { 0, 0, -1 }, { 1, 0, 0 }, -0.4f, 0.0f, -0.25f, 0.0f, 0.05f },
    { "JO_pelvis", "JO_hip_R", { 0, 0, -1 }, { -1, 0, 0 }, 0.0f, 0.4f, -0.25f, 0.0f, 0.05f },
    { "JO_hip_L", "JO_knee_L", { 0, 0, -1 }, { 1, 0, 0 }, 0.0f, 0.5f, -0.1f, 0.1f, 0.15f },
    { "JO_hip_R", "JO_knee_R", { 0, 0, -1 }, { 1, 0, 0 }, 0.0f, 0.5f, -0.1f, 0.1f, 0.15f },
    { "JO_pelvis", "JO_shoulder_L", { -1, 0, 0 }, { 0, 0, -1 }, -0.6f, 0.1f, -0.5f, 0.5f, 0.05f },
    { "JO_pelvis", "JO_shoulder_R", { 1, 0, 0 }, { 0, 0, 1 }, -0.6f, 0.1f, -0.5f, 0.5f, 0.05f },
    { "JO_shoulder_L", "JO_elbow_L", { -1, 0, 0 }, { 0, 0, 1 }, 0.05f, 0.55f, -0.2f, 0.2f, 0.15f },
    { "JO_shoulder_R", "JO_elbow_R", { 1, 0, 0 }, { 0, 0, -1 }, 0.05f, 0.55f, -0.2f, 0.2f, 0.15f },
};

static int body_of(const EaglRagdoll *r, int joint) {
    for (int i = 0; i < EAGL_RD_BODIES; i++)
        if (r->joint[i] == joint) return r->body[i];
    return -1;
}

int eagl_ragdoll_start(EaglRagdoll *r, const EaglSkel *sk, const float (*rest)[16], const float (*Wm)[16],
                       const float M[16], const EaglRagdollKick *k) {
    memset(r, 0, sizeof(*r));
    r->gen = hk_world_gen();
    for (int i = 0; i < EAGL_RD_BODIES; i++) r->body[i] = r->joint[i] = -1;
    for (int i = 0; i < EAGL_RD_CONS; i++) r->cons[i] = -1;
    /* the bodies, at their joints' rest frames */
    for (int i = 0; i < EAGL_RD_BODIES; i++) {
        int ja = eagl_skel_find(sk, BODY[i].a), jb = eagl_skel_find(sk, BODY[i].b);
        if (ja < 0 || jb < 0) {
            eagl_ragdoll_free(r);
            return -1;
        }
        float zero[3] = { 0, 0, 0 }, end[3];
        to_local(rest[ja], &rest[jb][12], end);
        r->joint[i] = ja;
        r->body[i] = hk_capsule_body_create(rest[ja], zero, end, BODY[i].r, BODY[i].mass, BODY[i].fric, BODY[i].layer);
        if (r->body[i] < 0) {
            eagl_ragdoll_free(r);
            return -2;
        }
    }
    /* GERA: the root's sphere (character_root, radius 0.01, mass 0 so fixed, filter 0xff) never collides and
     * no constraint holds it; character_root keeps its pose instead */
    /* the constraints, still in the rest pose */
    for (int i = 0; i < EAGL_RD_CONS; i++) {
        int jp = eagl_skel_find(sk, CONS[i].p), jc = eagl_skel_find(sk, CONS[i].c);
        int bp = body_of(r, jp), bc = body_of(r, jc);
        if (bp < 0 || bc < 0) continue;
        float pivA[3] = { 0, 0, 0 }, pivB[3], twB[3], plB[3], twA[3], plA[3];
        to_local(rest[jp], &rest[jc][12], pivB); /* the child body's origin in the parent's frame */
        axis_local(rest[jp], CONS[i].tw, twB);
        axis_local(rest[jp], CONS[i].pl, plB);
        axis_local(rest[jc], CONS[i].tw, twA);
        axis_local(rest[jc], CONS[i].pl, plA);
        float p5 = CONS[i].p5 * PI_F, p6 = CONS[i].p6 * PI_F, mid = (p5 + p6) * 0.5f, half = (p6 - p5) * 0.5f;
        if (fabsf(mid) > 1.1920929e-7f) rot_axis(plB, -mid, twB);
        r->cons[i] = hk_ragdoll_cons_create(bc, bp, pivA, pivB, plA, plB, twA, twB, cosf(half), sinf(CONS[i].p7 * PI_F),
                                            sinf(CONS[i].p8 * PI_F), -CONS[i].p9 * PI_F, CONS[i].p9 * PI_F,
                                            0.05f);
    }
    /* each body to its joint's current world frame (the joint's model matrix x the character's) */
    memcpy(r->M, M, 64);
    minv_rigid(M, r->Mi);
    for (int i = 0; i < EAGL_RD_BODIES; i++) {
        float W[16];
        mat_mul(Wm[r->joint[i]], M, W);
        hk_body_set_transform(r->body[i], W);
    }
    /* the impulse: from the centre towards JO_thoracic; the pelvis body (filter 0x2c) or, with +0xbc, every body at
     * half: mass x falloff x power x 100, falloff 1 - (d - 0.75) x 0.1 beyond 0.75 m
     * at the body's joint */
    int jt = eagl_skel_find(sk, "JO_thoracic");
    if (k && jt >= 0) {
        float T[16];
        mat_mul(Wm[jt], M, T);
        float d[3] = { T[12] - k->centre[0], T[13] - k->centre[1], T[14] - k->centre[2] };
        float dist = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (dist > 0.0f)
            for (int a = 0; a < 3; a++) d[a] /= dist;
        float fall = 1.0f;
        if (0.75f < dist) {
            fall = 1.0f - (dist - 0.75f) * 0.1f;
            if (fall < 0.0f) fall = 0.0f;
        }
        for (int i = 0; i < EAGL_RD_BODIES; i++) {
            if (BODY[i].layer != 0x2c && !k->all) continue;
            float s = k->power * 100.0f;
            if (k->all) s *= 0.5f;
            s *= hk_body_mass(r->body[i]) * fall;
            float J[3] = { d[0] * s, d[1] * s, d[2] * s }, W[16];
            mat_mul(Wm[r->joint[i]], M, W);
            hk_body_point_impulse(r->body[i], J, &W[12]);
        }
        if (k->joint) { /* +0xc4: a linear impulse x */
            int b = body_of(r, eagl_skel_find(sk, k->joint));
            float J[3] = { d[0] * k->joint_scale, d[1] * k->joint_scale, d[2] * k->joint_scale };
            if (b >= 0) hk_body_linear_impulse(b, J);
        }
    }
    r->over = calloc(sk->n, 1);
    if (!r->over) {
        eagl_ragdoll_free(r);
        return -3;
    }
    for (int i = 0; i < EAGL_RD_BODIES; i++) r->over[r->joint[i]] = 1;
    r->last_jolt = -1; /* +0xa0 zero, +0xb8 -1, +0xb0 0 */
    r->on = 1;
    r->gen = hk_world_gen();
    return 0;
}

/* one update of the ragdoll node:
 * - the pose: the hkRagdoll's pose mapped by the skeleton mapper onto the 22-joint
 *   skeleton of table (+0x84), whose local transforms overwrite the rest pose the output starts
 *   from. The mapper gives the 11 ragdoll bones (character_root and the ten bodies) their bodies' frames and every
 *   other joint of the table its parent's x its reference (rest) local transform, which never changes; joints outside
 *   the table keep the rest pose. GERA computes the same: the bodies' frames, then FK from the rest pose for the rest
 *   (character_root's fixed sphere stays where the ragdoll started: the start matrix M, as GERA's root).
 * - the kinetic energy: sum of 1/2 m |v|^2 over the table's joints with a body (the root sphere's mass is 0).
 * - the key body (+0xb4, JO_pelvis): its velocity against the last update's (+0xa0): from the third update a
 *   component change above 2.0 is a jolt (+0xb8 = this step), reported unless the last was within 2
 *   steps; the first time its speed drops below 0.15 it settles (+0xb0) and that is reported instead.
 *   The report is anim event 0xca0a with 0 (speed < 0.5), 1 (< 2.0) or 2 to the layer.
 * - +0x8c = (steps x +0x8c + energy) / (steps + 1).
 * - the key body below z -250: +0x8c = 0, the body woken and made keyframed,
 *   the node replaced by a StaticPose of this pose and finished.
 * - steps + 1; finished (layer, once: +0x94) after 60 steps with +0x8c below 0.75, or after 120.
 * - while the key body is faster than 3.0: an AABB of 0.4 around it on the world, telegram 0x58 to the AI of every
 * character whose phantom it overlaps. Not ported: no NPC
 *   state handles 0x58 (the only message table with it, maps it to the empty). */
void eagl_ragdoll_pose(EaglRagdoll *r, const EaglSkel *sk, const EaglJointPose *pose, float (*Wm)[16],
                       EaglRagdollOut *o) {
    EaglRagdollOut dummy;
    if (!o) o = &dummy;
    memset(o, 0, sizeof(*o));
    if (r->frozen) {
        memcpy(Wm, r->frozen, sk->n * 64);
        return;
    } /* the StaticPose node */
    if (!r->on || r->gen != hk_world_gen()) return;
    float ke = 0.0f;
    for (int i = 0; i < EAGL_RD_BODIES; i++) {
        float W[16];
        hk_body_matrix(r->body[i], W);
        mat_mul(W, r->Mi, Wm[r->joint[i]]);
        float p[3], v[3], w[3];
        int np;
        if (hk_body_state(r->body[i], p, v, w, &np))
            ke += (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) * hk_body_mass(r->body[i]) * 0.5f;
    }
    eagl_skel_fk_over(sk, pose, Wm, r->over);
    /* the key body: BODY[0], JO_pelvis */
    float kp[3] = { 0, 0, 0 }, kv[3] = { 0, 0, 0 }, kw[3];
    int np;
    int key = hk_body_state(r->body[0], kp, kv, kw, &np);
    float speed = sqrtf(kv[0] * kv[0] + kv[1] * kv[1] + kv[2] * kv[2]);
    int jolt = 0;
    if (1 < r->steps &&
        (2.0f < fabsf(kv[0] - r->pv[0]) || 2.0f < fabsf(kv[1] - r->pv[1]) || 2.0f < fabsf(kv[2] - r->pv[2]))) {
        if (r->last_jolt == -1 || 2u < r->steps - (uint32_t)r->last_jolt) jolt = 1;
        r->last_jolt = r->steps;
    }
    int report = 0;
    if (0.15f <= speed || r->settled)
        report = jolt;
    else {
        r->settled = 1;
        report = 1;
    }
    if (report) {
        o->event = 1;
        o->value = speed < 0.5f ? 0u : speed < 2.0f ? 1u : 2u;
    }
    memcpy(r->pv, kv, 12);
    r->ke_avg = ((float)r->steps * r->ke_avg + ke) / (float)(r->steps + 1);
    if (key) {
        /* the motion's origin z (+0xb8) */
        float K[16];
        hk_body_matrix(r->body[0], K);
        if (K[14] < -250.0f) {
            r->ke_avg = 0.0f;
            hk_body_set_keyframed(r->body[0]);
            r->frozen = malloc(sk->n * 64);
            if (r->frozen) memcpy(r->frozen, Wm, sk->n * 64);
            o->fell = 1;
            if (!r->done) {
                r->done = 1;
                o->finished = 1;
            }
        }
    }
    r->steps++;
    if (!r->done && ((60u < r->steps && r->ke_avg < 0.75f) || 120u < r->steps)) {
        r->done = 1;
        o->finished = 1;
    }
}
void eagl_ragdoll_free(EaglRagdoll *r) {
    if (r->gen == hk_world_gen())
        for (int i = 0; i < EAGL_RD_BODIES; i++)
            if (r->body[i] >= 0) hk_body_remove(r->body[i]);
    free(r->over);
    free(r->frozen);
    memset(r, 0, sizeof(*r));
    for (int i = 0; i < EAGL_RD_BODIES; i++) r->body[i] = -1;
}
int eagl_ragdoll_key(const EaglRagdoll *r, float p[3], float v[3]) {
    float w[3];
    int np;
    return r->on && r->gen == hk_world_gen() && hk_body_state(r->body[0], p, v, w, &np);
}
int eagl_ragdoll_state(const EaglRagdoll *r, float p[3], float *speed) {
    float v[3], w[3];
    int np;
    if (!r->on || r->gen != hk_world_gen() || !hk_body_state(r->body[0], p, v, w, &np)) return 0;
    if (speed) *speed = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    return 1;
}
