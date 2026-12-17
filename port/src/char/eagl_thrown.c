/* Thrown projectiles and explosions (see eagl_thrown.h). Original GERA code reproducing the original game's behaviour.
 * */
#include "char/eagl_thrown.h"
#include "world/eagl_obj.h"
#include "core/eagl_reset.h"
#include "game/eagl_stats.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/eagl_bpd.h"
#include "core/vecmath.h"

#define GRAVITY_VB (-0.0027276750188320875f) /* per v-blank^2 (9.8 m/s^2 at 59.94 Hz) */
#define VBLANK_S   0.01668335124850273f
#define SPIN_RATE  (-0.41887903213500977f)
#define RAND_SCALE 3.0518509447574615e-05f   /* 1 / 32767 */

static EaglThrownHost H;
static EaglThrown *g_t;
static int g_nt, g_ids;
static EaglThrownDef g_d[64];
static int g_nd;
static uint32_t WT_GRENADE, WT_DETONATOR;

static void thrown_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void thrown_log(const char *fmt, ...) {
    if (!H.log) return;
    char b[320];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    H.log(H.u, b);
}
#define T_ONCE(...)                                                                                                    \
    do {                                                                                                               \
        static int once_;                                                                                              \
        if (!once_) {                                                                                                  \
            once_ = 1;                                                                                                 \
            thrown_log(__VA_ARGS__);                                                                                   \
        }                                                                                                              \
    } while (0)
static float len3(const float *a) {
    return sqrtf(dot3(a, a));
}
static void norm3(float *a) {
    float l = len3(a);
    if (l != 0.0f) {
        float k = 1.0f / l;
        a[0] *= k;
        a[1] *= k;
        a[2] *= k;
    }
}
static int crt_rand(void) {
    return H.crt_rand ? H.crt_rand(H.u) : 0;
}

void eagl_thrown_init(const EaglThrownHost *h, int pool) {
    H = *h;
    free(g_t);
    g_t = calloc((size_t)(pool > 0 ? pool : 1), sizeof(EaglThrown));
    g_nt = g_t ? pool : 0;
    g_ids = 0;
    WT_GRENADE = eagl_crc32("WEAPON_TYPE_Grenade");
    WT_DETONATOR = eagl_crc32("WEAPON_TYPE_Detonator");
}
void eagl_thrown_clear(void) {
    g_nd = 0;
    eagl_thrown_reset();
}
/* the live objects only: the level's ThrownBulletTuning definitions stay (a level restart, releases the
 * thrown objects; the definitions are the level's and come again only with a level load) */
void eagl_thrown_reset(void) {
    if (g_t) memset(g_t, 0, (size_t)g_nt * sizeof(EaglThrown));
}
void eagl_thrown_add_def(const EaglThrownDef *d) {
    if (g_nd < 64) g_d[g_nd++] = *d;
}
const EaglThrownDef *eagl_thrown_def(uint32_t bt) {
    for (int i = 0; i < g_nd; i++)
        if (g_d[i].type == bt) return &g_d[i];
    return NULL;
}
int eagl_thrown_count(void) {
    return g_nt;
}
const EaglThrown *eagl_thrown_get(int i) {
    return i >= 0 && i < g_nt && g_t[i].on ? &g_t[i] : NULL;
}
/* registered by the init, updated every pass at its matrix's translation (+0xa0), removed at the destruction with no
 * exit; ids are never reused, so a key is never seen again once its object is gone */
int eagl_thrown_entities(uint32_t *key, float *pos, uint8_t *upd, int n, int max) {
    for (int i = 0; i < g_nt && n < max; i++) {
        const EaglThrown *t = &g_t[i];
        if (!t->on) continue;
        key[n] = EAGL_ENT_THROWN | ((uint32_t)t->id & EAGL_ENT_ID);
        memcpy(pos + 3 * n, t->M + 12, 12);
        upd[n] = 1 | EAGL_ENT_TYPE2;
        n++;
    }
    return n;
}
static EaglThrown *by_id(int id) {
    for (int i = 0; i < g_nt; i++)
        if (g_t[i].on && g_t[i].id == id) return &g_t[i];
    return NULL;
}
const EaglThrown *eagl_thrown_by_id(int id) {
    return id ? by_id(id) : NULL;
}

/* (axis-angle; the angle quantised to 2^24 steps a turn) as a row-vector rotation v' = v M with
 * M = Rodrigues' matrix of the axis AS GIVEN (not normalised: the original passes dir x up, shorter than 1 when the
 * aim is pitched, which also shortens the result) */
static void rot_axis(float *v, const float *a, float t) {
    int q = (int)(t * 2670176.75f);
    double qa = (double)q * 3.7450702e-07;
    float s = (float)sin(qa), c = (float)cos(qa), k = 1.0f - c;
    float M[3][3] = { { a[0] * a[0] * k + c, a[1] * a[0] * k + a[2] * s, a[2] * a[0] * k - a[1] * s },
                      { a[1] * a[0] * k - a[2] * s, a[1] * a[1] * k + c, a[0] * s + a[2] * a[1] * k },
                      { a[1] * s + a[2] * a[0] * k, a[2] * a[1] * k - a[0] * s, a[2] * a[2] * k + c } };
    float o[3];
    for (int j = 0; j < 3; j++) o[j] = v[0] * M[0][j] + v[1] * M[1][j] + v[2] * M[2][j];
    memcpy(v, o, 12);
}
/* the matrix (+0x70..+0xa0) from the direction (rows not normalised, as the original),
 * the drawn spin cleared, three random spin rates */
static void set_pos_dir(EaglThrown *o, const float p[3], const float d[3]) {
    float P[3] = { p[0], p[1], p[2] }, D[3] = { d[0], d[1], d[2] };
    for (int k = 0; k < 3; k++) /* a NaN / infinity in either: both zero */
        if (!isfinite(P[k]) || !isfinite(D[k])) {
            memset(P, 0, 12);
            memset(D, 0, 12);
            break;
        }
    float *M = o->M;
    memset(M, 0, 64);
    if (1e-06f <= fabsf(dot3(D, D))) {
        float r0[3], r2[3];
        if (fabsf(D[0]) <= fabsf(D[2])) {
            float s = D[1] < 0.0f ? -1.0f : 1.0f;
            r2[0] = D[2] * 0.0f - D[1] * 0.0f;
            r2[1] = D[0] * 0.0f - D[2] * s;
            r2[2] = D[1] * s - D[0] * 0.0f;
            r0[0] = D[1] * r2[2] - D[2] * r2[1];
            r0[1] = D[2] * r2[0] - r2[2] * D[0];
            r0[2] = r2[1] * D[0] - D[1] * r2[0];
        } else {
            r0[0] = D[1] - D[2] * 0.0f;
            r0[1] = D[2] * 0.0f - D[0];
            r0[2] = D[0] * 0.0f - D[1] * 0.0f;
            r2[0] = D[2] * r0[1] - D[1] * r0[2];
            r2[1] = r0[2] * D[0] - D[2] * r0[0];
            r2[2] = D[1] * r0[0] - r0[1] * D[0];
        }
        memcpy(M + 4, D, 12);
        memcpy(M, r0, 12);
        memcpy(M + 8, r2, 12);
    } else {
        M[0] = M[5] = M[10] = 1.0f;
    }
    M[12] = P[0];
    M[13] = P[1];
    M[14] = P[2];
    M[15] = 1.0f;
    memset(o->rot, 0, 12);
    float r1 = (float)crt_rand() * RAND_SCALE, r2v = (float)crt_rand() * RAND_SCALE,
          r3 = (float)crt_rand() * RAND_SCALE;
    o->w[0] = r3 * SPIN_RATE;
    o->w[1] = r2v * SPIN_RATE;
    o->w[2] = r1 * SPIN_RATE;
}

int eagl_thrown_spawn(uint32_t bt, const float muz[3], const float dir[3], float speed, uint32_t layer, float damage,
                      int owner, uint32_t wtype) {
    const EaglThrownDef *d = eagl_thrown_def(bt);
    if (!d) {
        T_ONCE("thrown: no ThrownBulletTuning for bullet type %u", (unsigned)bt);
        return 0;
    }
    EaglThrown *o = NULL; /* the pool's first free object */
    for (int i = 0; i < g_nt && !o; i++)
        if (!g_t[i].on) o = &g_t[i];
    if (!o) {
        T_ONCE("thrown: the pool is full (TrownBulletPoolSize)");
        return 0;
    }
    memset(o, 0, sizeof(*o));
    o->on = 1;
    o->id = ++g_ids;
    o->d = d;
    o->wtype = wtype; /* +0x1ac = the gun's +0x1e4 */
    /* a player owner: an attack */
    if (owner == EAGL_OWNER_PLAYER && wtype) eagl_stats_weapon(0, wtype, 0);
    o->f351 = (uint8_t)((o->f351 & ~2) | (d->apply_gravity ? 2 : 0));
    o->f350 = (uint8_t)((o->f350 & ~4) | ((o->f351 << 1) & 4));
    /* the direction pitched up by PitchInDegrees about dir x up */
    float D[3] = { dir[0], dir[1], dir[2] };
    {
        float ax[3] = { dir[1] - dir[2] * 0.0f, dir[2] * 0.0f - dir[0], dir[0] * 0.0f - dir[1] * 0.0f };
        rot_axis(D, ax, d->pitch);
    }
    memcpy(o->v, D, 12);
    set_pos_dir(o, muz, o->v);
    /* the speed: Weight x speed; an NPC's grenade takes the damage argument instead (the thrower's power) */
    int npc = H.owner_is_npc && owner >= 0 ? H.owner_is_npc(H.u, owner) : 0;
    float sc = (npc && d->wtype == WT_GRENADE) ? damage : d->weight * speed;
    for (int k = 0; k < 3; k++) o->v[k] *= sc;
    o->life = (float)d->frame_life; /* +0x100 */
    o->f350 &= 0x14;
    o->layer = layer; /* +0xd0 */
    o->f350 = (uint8_t)((o->f350 & ~0x10) | (d->does_explode ? 0 : 0x10));
    o->tA = o->tB = o->tS = 0;
    o->blinky = 0;
    o->prox = d->prox_delay; /* +0x3b4 */
    o->owner = owner;        /* +0x1a8 */
    o->damage = damage;
    o->contact_t = 3.4028234663852886e+38f;
    /* (two cheat flags, would set the definition's Friction 0 and Bounciness 1: GERA
     * has no cheats) */
    o->trail = -1;
    if (d->smoke_trail && H.trail) { /* +0x378 = SmokeTrail */
        float v[3] = { o->v[0] * 59.939998626708984f, o->v[1] * 59.939998626708984f, o->v[2] * 59.939998626708984f };
        o->trail = H.trail(H.u, d->smoke_trail, o->M, v);
    }
    /* ExplodesFromExplosion's phantom (+0x3b0): a 0.05 sphere on the object's layer, at the origin until the
     * post moves it (the host's explosion collects it, eagl_thrown_blast_phantom) */
    o->has_ph = (d->flags & 0x80) != 0;
    o->ph[0] = o->ph[1] = o->ph[2] = 0.0f;
    if (d->wtype == WT_GRENADE && H.ai_grenade) H.ai_grenade(H.u, o->id, 1, &o->M[12]);
    thrown_log(
        "thrown %d (%s, bullet type %u): from (%.3f %.3f %.3f) v (%.4f %.4f %.4f)/vb = %.2f m/s, life %d, layer %u",
        o->id, d->name ? d->name : "?", (unsigned)bt, muz[0], muz[1], muz[2], o->v[0], o->v[1], o->v[2],
        len3(o->v) / VBLANK_S, d->frame_life, (unsigned)layer);
    return o->id;
}

void eagl_thrown_detonate(int id) {
    EaglThrown *o = by_id(id);
    if (!o) return;
    uint8_t b = o->f350;
    b = (uint8_t)(((~(b >> 4) << 3) ^ b) & 8) ^ b; /* settled = DoesExplode */
    o->f350 = b;
    o->f351 = (uint8_t)(o->f351 ^ (((b >> 1) ^ o->f351) & 4)); /* set off = settled */
}

/* the eye shield's for a thrown object: the host's part (the hit matrix M, the burst, the
 * stimulus), then (the world matrix = M, its translation the contact point), (itself):
 * v = its new (M's row 1) x (|v| (x87, (x^2 + y^2) + z^2) x 0.01, stored as a float), +0x351 |= 3
 * (bit 0 ends this step's casts; bit 1 ApplyGravity, taken by the post pass) */
static void shield_hit(EaglThrown *o, int shield, const float n[3], const float pt[3]) {
    float M[16];
    if (!H.shield) return;
    H.shield(H.u, shield, o->owner, &o->M[4], n, pt, M);
    memcpy(o->M, M, 64);
    double l2 = ((double)o->v[0] * o->v[0] + (double)o->v[1] * o->v[1]) + (double)o->v[2] * o->v[2];
    float k = (float)(sqrt(l2) * (double)0.00999999978f);
    o->v[0] = o->M[4] * k;
    o->v[1] = o->M[5] * k;
    o->v[2] = o->M[6] * k;
    o->f351 |= 3;
    thrown_log("thrown %d: off %s eye shield: v (%.4f %.4f %.4f)/vb, gravity on, its casts end", o->id,
               shield < 0 ? "the player's" : "an NPC's", o->v[0], o->v[1], o->v[2]);
}
/* the row-vector 4 x 4 affine inverse (role; GERA's own order) */
static void m4inv(const float M[16], float I[16]) {
    float a = M[0], b = M[1], c = M[2], d = M[4], e = M[5], f = M[6], g = M[8], h = M[9], i = M[10];
    float A = e * i - f * h, B = f * g - d * i, C = d * h - e * g, det = a * A + b * B + c * C;
    float k = det != 0.0f ? 1.0f / det : 0.0f;
    float R[9] = { A * k, (c * h - b * i) * k, (b * f - c * e) * k, B * k, (a * i - c * g) * k, (c * d - a * f) * k,
                   C * k, (b * g - a * h) * k, (a * e - b * d) * k };
    for (int r = 0; r < 3; r++) {
        for (int q = 0; q < 3; q++) I[4 * r + q] = R[3 * r + q];
        I[4 * r + 3] = 0.0f;
    }
    for (int q = 0; q < 3; q++) I[12 + q] = 0.0f - (M[12] * R[q] + M[13] * R[3 + q] + M[14] * R[6 + q]);
    I[15] = 1.0f;
}
/* velocity 0, +0x351 |= 8 (a character's bone, +0x354) / 0x10 (an object); attached in mode 3
 * (+0xb8 1, +0xb4 3: world = local x [the bone's model-space matrix, character +0x138 + 0x40 bone] x the parent's) with
 * the local +0x30 = the world now x the inverse of that frame, so the charge stays where it hit, turning
 * with its parent. (branch, the multiplayer avatar's body, is not in single player.) */
static void attach(EaglThrown *o, int att, int a, int b) {
    float F[16], I[16];
    memset(o->v, 0, 12);
    if (!H.parent_frame || !H.parent_frame(H.u, att, a, b, F)) return;
    o->f351 |= att == EAGL_ATT_SOLDIER ? 8 : 0x10;
    o->att = att;
    o->att_a = a;
    o->att_b = b;
    m4inv(F, I);
    mat4_mul(o->M, I, o->L);
    thrown_log("thrown %d: stuck to %s %d (%d) at (%.3f %.3f %.3f)", o->id,
               att == EAGL_ATT_SOLDIER  ? "soldier"
               : att == EAGL_ATT_PLAYER ? "the player"
               : att == EAGL_ATT_OBJ    ? "object"
               : att == EAGL_ATT_COMP   ? "compartment"
                                        : "the static boxes",
               a, b, o->M[12], o->M[13], o->M[14]);
}
/* removed without exploding (out of the world, the trail let go) */
static void kill_quiet(EaglThrown *o, const char *why) {
    thrown_log("thrown %d: removed with its parent (%s)", o->id, why);
    if (o->trail >= 0 && H.trail_stop) H.trail_stop(H.u, o->trail);
    o->trail = -1;
    if (H.gone) H.gone(H.u, o->id);
    o->on = 0;
}
void eagl_thrown_parent_gone(int att, int a) {
    for (int i = 0; i < g_nt; i++)
        if (g_t[i].on && (g_t[i].f351 & 0x18) && g_t[i].att == att && g_t[i].att_a == a)
            kill_quiet(&g_t[i], "unloaded");
}
/* the contact. other: the hit owner, layer: its; shield: the sphere's (EAGL_OWNER_SHIELD)
 */
static void contact(EaglThrown *o, int other, int layer, const float n_in[3], const float pt[3], float frac, int shield,
                    const EaglThrownHit *hh) {
    const EaglThrownDef *d = o->d;
    /* the other's (an eye shield's sphere: its overlay; GERA's characters and the world:
     * none) with a sticky definition (+0x88 bit 4): only the other's, before every other test */
    if (other == EAGL_OWNER_SHIELD && (d->flags & 4)) {
        shield_hit(o, shield, n_in, pt);
        return;
    }
    if (layer == 9 || other == o->owner) return; /* the pair is disabled */
    if (o->f350 & 0x88) return;
    if (d->flags & 1) eagl_thrown_detonate(o->id); /* HowToHandleImpacts 0 */
    if (d->flags & 4) {
        /* sticking (HowToHandleImpacts 2, the detonator's charge; 3 = 0x24): the velocity and +0x350 bit 2 / +0x351 bit
         * 1 kept, then the velocity 0 and both bits cleared; the object on the contact point ((the point's
         * +0x10)) */
        float v0[3] = { o->v[0], o->v[1], o->v[2] };
        uint8_t b350 = o->f350, b351 = o->f351;
        o->v[0] = o->v[0] * 0.0f;
        o->v[1] = o->v[1] * 0.0f;
        o->v[2] = o->v[2] * 0.0f;
        o->f350 &= ~4;
        o->f351 &= ~2;
        memcpy(&o->M[12], pt, 12);
        /* ImpactPFX (+0x8c) attached to the charge, weakly held at
         * +0x34c */
        if (d->impact_pfx && H.particle) H.particle(H.u, d->impact_pfx, o->M, o->id);
        o->blinky = 1;
        /* the smoke trail stops and is let go */
        if (o->trail >= 0 && H.trail_stop) H.trail_stop(H.u, o->trail);
        o->trail = -1;
        int att = hh ? hh->att : EAGL_ATT_NONE;
        if (att == EAGL_ATT_SOLDIER) { /* a character */
            /* < 0: the root */
            if (!(d->flags & 0x20))
                attach(o, att, hh->att_a, hh->att_b < 0 ? 0 : hh->att_b);
            else { /* 3: it bounces off characters (the velocity and bits back) */
                memcpy(o->v, v0, 12);
                o->f350 = (uint8_t)((o->f350 & ~4) | (b350 & 4));
                o->f351 = (uint8_t)((o->f351 & ~2) | (b351 & 2));
            }
        } else {
            /* the owner queued for removal from the world (the list at the scene +0x104): nothing more; its
             * (0 for every class here); else */
            float F[16];
            if (att == EAGL_ATT_NONE || !H.parent_frame || !H.parent_frame(H.u, att, hh->att_a, hh->att_b, F)) return;
            attach(o, att, hh->att_a, hh->att_b);
        }
    }
    float n[3] = { n_in[0], n_in[1], n_in[2] };
    if (0.7f < n[2]) o->f350 |= 1; /* on the ground */
    float vn = dot3(o->v, n);
    if (0.0f < vn) {
        n[0] = 0.0f - n[0];
        n[1] = 0.0f - n[1];
        n[2] = 0.0f - n[2];
        vn = dot3(o->v, n);
    }
    memcpy(o->n, n, 12); /* +0x2c0 */
    o->f350 |= 2;
    o->contact_t = frac; /* +0x104 = the contact's [3] */
    /* the hit object's (a character's returns for a thrown object: no damage; an eye shield's sphere,
     * places and re-aims it); then the reflection with the velocity it left and v.n from before */
    if (other == EAGL_OWNER_SHIELD)
        shield_hit(o, shield, n_in, pt);
    else if (hh && (hh->att == EAGL_ATT_COMP) && H.world_hit) {
        /* the compartment's for a thrown object (0: no impact particles or decal): with the material's
         * sound, when |v|^2 (per v-blank) >= 0.01 and its +0x358 count stays below 4, then the
         * stimulus */
        int snd = 0;
        if (0.01f <= o->v[0] * o->v[0] + o->v[1] * o->v[1] + o->v[2] * o->v[2]) {
            o->nsnd++;
            snd = o->nsnd < 4;
        }
        H.world_hit(H.u, o->owner, hh->mat, pt, snd);
    }
    if (!(o->f350 & 2)) return;
    float k2 = vn * 2.0f; /* the reflection */
    for (int i = 0; i < 3; i++) o->v[i] -= k2 * n[i];
    float vnn = dot3(o->v, o->n);
    int slow = layer == 3; /* a character: 0.1 for both parts */
    float bounce = slow ? 0.1f : d->bounciness;
    float N[3] = { o->n[0] * vnn * bounce, o->n[1] * vnn * bounce, o->n[2] * vnn * bounce };
    if (dot3(N, N) < 9.999999747378752e-05f && (o->f350 & 1)) N[0] = N[1] = N[2] = 0.0f;
    float up = o->n[0] * 0.0f + o->n[1] * 0.0f + o->n[2], c3 = 0.0f;
    if (0.0f < up) c3 = up * up * up;
    float fr = slow ? 0.1f : 1.0f - d->friction * c3;
    for (int i = 0; i < 3; i++) o->v[i] = (o->v[i] - o->n[i] * vnn) * fr + N[i];
}

/* the motion (dt v-blanks): up to four ray casts; a hit backs off to fraction - 0.01, takes the contact and
 * flies on along the new velocity with the rest of the displacement */
static void motion(EaglThrown *o, float dt) {
    float disp[3] = { o->v[0] * dt, o->v[1] * dt, o->v[2] * dt };
    int pass = 0;
    for (;;) {
        if ((o->f350 & 0x88) || (o->f351 & 1)) break;
        /* (GERA: an attached charge's velocity is 0; no zero-length cast) */
        if (o->f351 & 0x18) break;
        float a[3] = { o->M[12], o->M[13], o->M[14] }, b[3] = { a[0] + disp[0], a[1] + disp[1], a[2] + disp[2] };
        pass++;
        memcpy(&o->M[12], b, 12); /* moved to the end */
        EaglThrownHit h;
        memset(&h, 0, sizeof(h));
        h.owner = EAGL_OWNER_NONE;
        int hit = H.ray && H.ray(H.u, a, b, o->layer, &h);
        if (!hit) {
            /* the world's bounds (+0x220): GERA has no broadphase box; nothing leaves the world */
            break;
        }
        float f = h.f;
        for (int k = 0; k < 3; k++) disp[k] *= 1.0f - f;
        float pt[3] = { (1.0f - f) * a[0] + f * b[0], (1.0f - f) * a[1] + f * b[1], (1.0f - f) * a[2] + f * b[2] };
        if (h.owner == EAGL_OWNER_NONE) break; /* no property 1: the cast passes (position at the end) */
        o->passes++;
        if (h.owner != o->owner) {
            float g = f - 0.01f;
            float p[3] = { (1.0f - g) * a[0] + g * b[0], (1.0f - g) * a[1] + g * b[1], (1.0f - g) * a[2] + g * b[2] };
            memcpy(&o->M[12], p, 12);
            float rest = len3(disp);
            contact(o, h.owner, h.layer, h.n, pt, f, h.shield, &h);
            float v[3] = { o->v[0], o->v[1], o->v[2] }, vl = len3(v);
            if (vl != 0.0f)
                for (int k = 0; k < 3; k++) v[k] /= vl;
            for (int k = 0; k < 3; k++) disp[k] = v[k] * rest;
        }
        if (4 <= pass) break;
    }
    o->f351 &= ~1;
}

static void update_one(EaglThrown *o, float dt) {
    if (0.0f < o->life) {
        o->life -= dt;
        if (o->life < 0.0f) o->life = 0.0f;
    }
    if (o->f351 & 0x18) return;
    if (!(o->f350 & 1) && 0.001f < len3(o->v)) { /* airborne: forward along the velocity */
        float F[3] = { o->v[0], o->v[1], o->v[2] };
        norm3(F);
        float R0[3] = { o->M[0], o->M[1], o->M[2] }, U[3], R[3];
        cross3(U, R0, F);
        norm3(U);
        cross3(R, F, U);
        norm3(R);
        memcpy(o->M + 4, F, 12);
        memcpy(o->M, R, 12);
        memcpy(o->M + 8, U, 12);
    }
    o->contact_t = 3.4028234663852886e+38f;
    if (o->f350 & 4) o->v[2] = dt * GRAVITY_VB + o->v[2];
    motion(o, dt);
}
void eagl_thrown_update(float dt) {
    for (int i = 0; i < g_nt; i++)
        if (g_t[i].on) update_one(&g_t[i], dt);
}
void eagl_thrown_owner_remap(const int *map, int n) {
    for (int i = 0; i < g_nt; i++)
        if (g_t[i].on && g_t[i].owner >= 0 && g_t[i].owner < n) g_t[i].owner = map[g_t[i].owner];
    for (int i = 0; i < g_nt; i++) {
        EaglThrown *o = &g_t[i];
        if (!o->on || !(o->f351 & 0x18) || o->att != EAGL_ATT_SOLDIER || o->att_a < 0 || o->att_a >= n) continue;
        if (map[o->att_a] == EAGL_OWNER_GONE)
            kill_quiet(o, "its soldier was removed");
        else
            o->att_a = map[o->att_a];
    }
}

/* the explosion */
static void explode(EaglThrown *o) {
    const EaglThrownDef *d = o->d;
    if (o->f350 & 0x80) return;
    float pos[3] = { o->M[12], o->M[13], o->M[14] };
    /* inside the world's bounds (GERA: always) and not a network client */
    {
        EaglExplosion e;
        memset(&e, 0, sizeof(e));
        float c[3] = { pos[0], pos[1], pos[2] };
        /* a stuck charge: off its face */
        if (d->flags & 0x24)
            for (int k = 0; k < 3; k++) c[k] += o->M[4 + k] * -0.1f;
        {
            float of[3]; /* the thrower's NPCMutator offset */
            if (H.owner_offset && o->owner >= 0 && H.owner_offset(H.u, o->owner, of))
                for (int k = 0; k < 3; k++) c[k] = of[k] + c[k];
        }
        memcpy(e.center, c, 12);
        e.radius = d->blast_radius;
        e.inner = d->blast_inner;
        e.one = 1.0f;
        e.damage = d->damage;
        e.veh_mult = d->veh_mult;
        e.type = 3;
        e.owner = o->owner;
        e.no_light = 0;
        e.x3d = 1;
        e.wtype = o->wtype;
        e.only = 0;
        e.ignore = 0;
        thrown_log("thrown %d explodes at (%.3f %.3f %.3f): radius %.2f (inner %.2f), damage %.1f%s", o->id, c[0], c[1],
                   c[2], e.radius, e.inner, e.damage, (o->f350 & 1) ? ", on the ground" : "");
        if (e.damage > 1.0000000116860974e-07f) {
            T_ONCE("explosion: the camera list's (empty) is not ported (the AI stimulus: the host's)");
            if (H.explode) H.explode(H.u, &e);
        }
    }
    /* the ExplosionParticles at the translation (identity rotation); the 7th only on the ground */
    float M[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, pos[0], pos[1], pos[2], 1 };
    for (int i = 0; i < d->nparts && i < 7; i++) {
        if (i == 6 && !(o->f350 & 1)) break;
        if (d->parts[i] && H.particle) H.particle(H.u, d->parts[i], M, 0);
    }
    T_ONCE("explosion: the object 0x9bce1511 moved to the blast + (0, 0, 0.5) is not ported");
    if (H.sound) H.sound(H.u, d->wtype == WT_GRENADE ? "Explo_Grenade" : "Explo_RocketLauncher", pos);
    T_ONCE("explosion: the group message 0x8d from the blast is not ported");
    if (d->wtype == WT_GRENADE && H.ai_grenade) H.ai_grenade(H.u, o->id, 0, pos);
    o->f350 |= 0x80;
    /* back to the pool; the smoke trail stops emitting and is let go */
    if (o->trail >= 0 && H.trail_stop) H.trail_stop(H.u, o->trail);
    o->trail = -1;
    if (H.gone) H.gone(H.u, o->id); /* its attached systems with it */
    o->on = 0;
}

/* ActivateFromPlayerRadius (+0x88 bit 8) and player 0 whose position is within
 * ActivateRadius (+0xac) of the object (+0xa0 / +0xa4) in x and y: the differences in SSE (float), the squares, sum
 * and root on the x87 (dy^2 + dx^2), then ActivateRadius > the distance (a NaN: false) */
static int player_near(const EaglThrown *o) {
    if (!(o->d->flags & 0x100) || !H.player_pos) return 0;
    float p[3];
    if (!H.player_pos(H.u, p)) return 0;
    float dx = p[0] - o->M[12], dy = p[1] - o->M[13];
    double dist = sqrt((double)dy * dy + (double)dx * dx);
    return (double)o->d->activate_radius > dist;
}
static void post_one(EaglThrown *o, float dt) {
    const EaglThrownDef *d = o->d;
    /* first: an attached charge = local x its parent's frame */
    if (o->f351 & 0x18) {
        float F[16];
        if (!H.parent_frame || !H.parent_frame(H.u, o->att, o->att_a, o->att_b, F)) {
            kill_quiet(o, "its parent is gone");
            return;
        }
        mat4_mul(o->L, F, o->M);
    }
    if (o->f350 & 0x80) return;
    float secs = dt * VBLANK_S;
    int beep = 0;
    float sp = len3(o->v);
    if (sp < 0.01f && (float)d->min_frame_life < (float)d->frame_life - o->life) {
        o->f350 |= 8;
        o->tA = 0;
    }
    if (sp < 1.0000000116860974e-07f) {
        if (0.0f < o->prox)
            o->prox -= dt;
        else if (d->flags & 0x10)
            T_ONCE("thrown: the proximity check (a layer-34 sphere of ActivateRadius) is not ported");
        /* not settled: +0x350 bit 3 = (ActivateFromPlayerRadius: player 0 within ActivateRadius, in
         * x / y; false without the flag or a player) */
        if (!(o->f350 & 8) && player_near(o)) o->f350 |= 8;
    }
    if (0.0f < o->life && (!(o->f350 & 8) || (o->f350 & 0x10))) {
        /* gravity unless on the ground */
        if (o->f351 & 2) o->f350 = (uint8_t)((o->f350 & ~4) | ((o->f350 & 1) ? 0 : 4));
        o->f350 &= 0xfc;
        if (d->wtype == WT_DETONATOR && d->det_beep <= o->tA) beep = 1;
    } else {
        if (!o->blinky && d->wtype == WT_GRENADE) { /* the settled grenade's ImpactPFX, attached */
            o->blinky = 1;
            if (d->impact_pfx && H.particle) H.particle(H.u, d->impact_pfx, o->M, o->id);
        }
        float T = 0.0f;
        if (d->wtype == WT_GRENADE) {
            int npc = H.owner_is_npc && o->owner >= 0 ? H.owner_is_npc(H.u, o->owner) : 0;
            T = npc ? d->npc_gren_settle : d->gren_settle;
        } else if (d->wtype == WT_DETONATOR)
            T = d->det_settle;
        if (!(o->f350 & 0x10) && (T <= o->tS || (o->f351 & 4))) {
            explode(o);
            return;
        }
        if (d->wtype == WT_GRENADE) {
            if (!(o->tB < (1.0f - o->tS / T) * d->gren_beep)) beep = 1;
        } else if (d->wtype == WT_DETONATOR) {
            if (!(o->tA < (1.0f - o->tS / d->det_settle) * d->det_beep)) beep = 1;
        }
        o->tS += secs;
        o->tB += secs;
    }
    o->tA += secs;
    if (beep) {
        if (H.sound) H.sound(H.u, "PreExplode_Beeping", &o->M[12]);
        o->tA = 0;
        o->tB = 0;
    }
    /* (the multiplayer modes 2 / 3 only; +0x304 is never set; +0x398 the drawn mesh's pose: GERA's draw) */
    if (o->has_ph && !(o->f350 & 8)) memcpy(o->ph, &o->M[12], 12);
}
int eagl_thrown_blast_phantom(int i, float pos[3], uint32_t *layer) {
    const EaglThrown *o = eagl_thrown_get(i);
    if (!o || !o->has_ph || (o->f350 & 0x80)) return 0;
    memcpy(pos, o->ph, 12);
    *layer = o->layer;
    return o->id;
}
void eagl_thrown_post(float dt) {
    for (int i = 0; i < g_nt; i++)
        if (g_t[i].on) post_one(&g_t[i], dt);
}

/* one sight ray of the occlusion test, the explosion's start offset and the target's end offset in the
 * frame (row 0 = d x up, row 1 = d, row 2 = up), on layer 0x20 (1 for a target with, a placed object); hit =
 * blocked. The collector takes only collidables with an owner (property 1), not the target's. */
static int occl_ray(const EaglExplosion *e, const EaglExplTarget *t, const float R[3][3], const float so[3],
                    const float eo[3]) {
    float a[3], b[3];
    for (int k = 0; k < 3; k++) {
        b[k] = t->pos[k] + eo[0] * R[0][k] + eo[1] * R[1][k] + eo[2] * R[2][k];
        a[k] = so[0] * R[0][k] + so[1] * R[1][k] + so[2] * R[2][k] + e->center[k];
    }
    EaglThrownHit h;
    uint32_t layer = t->body ? 1u : 0x20u;
    if (H.ray_skip) return H.ray_skip(H.u, a, b, layer, t->body ? t->obj : -1, &h);
    return H.ray && H.ray(H.u, a, b, layer, &h);
}
/* blocked when all three rays are */
static int occluded(const EaglExplosion *e, const EaglExplTarget *t) {
    float d[3] = { t->pos[0] - e->center[0], t->pos[1] - e->center[1], 0.0f };
    float l = sqrtf(d[1] * d[1] + d[0] * d[0]);
    if (l != 0.0f) {
        float k = 1.0f / l;
        d[0] *= k;
        d[1] *= k;
        d[2] = k * 0.0f;
    }
    if (l < 0.001f) return 0;
    float R[3][3] = { { d[1] - d[2] * 0.0f, d[2] * 0.0f - d[0], d[0] * 0.0f - d[1] * 0.0f },
                      { d[0], d[1], d[2] },
                      { 0, 0, 0 } };
    cross3(R[2], R[0], R[1]);
    float h = 1.0f;
    if (!t->player && t->character) {
        float z = t->head_z - t->pos[2];
        if (z < 0.0f) z = 0.0f;
        h = z * 0.625f;
    }
    float sg = (0x14 < e->type && e->type < 0x18 && 2.0f < e->center[2] - t->pos[2]) ? -1.0f : 1.0f;
    float s1[3] = { 0, 0, sg * h * 0.8f }, e1[3] = { -0.25f, 0, h * 0.8f };
    if (!occl_ray(e, t, R, s1, e1)) return 0;
    float s2[3] = { 0, 0, sg * h * 1.6f }, e2[3] = { 0.25f, 0, h * 1.6f };
    if (!occl_ray(e, t, R, s2, e2)) return 0;
    float s3[3] = { 0, 0, sg * h * 0.016f }, e3[3] = { 0, 0, h * 0.016f };
    return occl_ray(e, t, R, s3, e3);
}

int eagl_explosion_hit(const EaglExplosion *e, const EaglExplTarget *t, EaglExplDamage *out) {
    memset(out, 0, sizeof(*out));
    if (!t->dispatch && !t->script) {
        /* no handler: another thrown object is set off (unless +0x44 or occluded) */
        if (t->projectile && !e->no_light && !occluded(e, t)) return 2;
        return 0;
    }
    if (occluded(e, t)) return 0;
    if (e->only == 1 && t->player) return 0;
    if (e->only == 2 && !t->player) return 0;
    /* +0x44 (the melee punch's record): never the player or a character; an object only with its definition's
     * DestroyByMelee */
    if (e->no_light && (t->player || t->character || !t->destroy_by_melee)) return 0;
    float near = e->radius * 0.8f;
    float dv[3] = { t->pos[0] - e->center[0], t->pos[1] - e->center[1], t->pos[2] - e->center[2] };
    float dist = len3(dv); /* closest point: none for characters / the player */
    if (t->body && t->has_closest) {
        float dc[3] = { t->closest[0] - e->center[0], t->closest[1] - e->center[1], t->closest[2] - e->center[2] };
        dist = len3(dc);
    }
    float fo;
    if (dist <= e->inner)
        fo = 1.0f;
    else {
        if (e->radius <= dist) return 0;
        fo = 1.0f - (dist - e->inner) / (e->radius - e->inner);
    }
    out->falloff = fo;
    out->dist = dist;
    out->damage = fo * e->damage;
    out->full = e->damage;
    out->veh_mult = e->veh_mult;
    out->blast = 1;
    memcpy(out->pos, e->center, 12);
    out->type = e->type;
    out->mode = 2;
    out->wtype = e->wtype;
    out->attacker = e->owner;
    out->sector = 0.0f < dot3(t->fwd, dv) ? 1 : 0;
    if (t->player && t->invulnerable) out->damage = 0.0f; /* (the cheat: 1000) */
    if (t->closeable && dist < near) {                    /* close: the zone by the sector */
        out->type = 5;
        out->zone = out->sector == 1 ? 10 : 9;
        out->veh = e->veh_mult; /* (the record's +0x30) */
    } else {
        out->type = e->type == 0x19 ? 0x19 : 5; /* (multiplayer mode 4 keeps the record's type) */
        out->zone = crt_rand() % 0x15;
        out->veh = 1.0f;
    }
    out->obj_record = !t->dispatch && t->script;
    return 1;
}

/* the level's teardown: the thrown objects: the pool, the definitions, the
 * host; every static of the level's as at the process start (eagl_reset.h) */
#define EAGL_THROWN_LEVEL_FREE_INIT(X) X(H) X(g_nt) X(g_t) X(g_ids) X(g_nd) X(g_d)
#define EAGL_THROWN_LEVEL_FREE_ZERO(X)
LEVEL_STATE(EAGL_THROWN_LEVEL_FREE_INIT, EAGL_THROWN_LEVEL_FREE_ZERO)
void eagl_thrown_level_free(void) {
    free(g_t);
    level_state_reset();
}
