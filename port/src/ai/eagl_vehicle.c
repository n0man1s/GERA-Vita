/* The mechanic AI, first layer: the turrets (VehicleWeaponTurretComponent, the turret AI, the joint
 * controller of), the hard points and the vehicle weapon.
 * Original GERA code. */
#include "ai/eagl_vehicle.h"
#include "core/eagl_reset.h"
#include "ai/eagl_percept.h"
#include "char/eagl_easyaim.h"
#include "char/eagl_projwpn.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>
uint32_t eagl_crc32(const char *s);

/* ---------------------------------------------------------------- the turret's joint controller
 * aim controller (set-up, enable; per evaluate with
 * the animation's dt in seconds: the composite's update passes v-blanks x 1/60). The SSE parts run in float,
 * the x87 parts in XR = double: the game runs the x87 with the MS CRT's control word 0x27f (53-bit precision; the
 * CRT's math functions test for it), so add / multiply / root / divide round to 53 bits; sin / cos / atan are not
 * affected by the precision (long double here). Checked bit for bit against the original at 0x27f. */
typedef double XR;
#define ONE 1.0f
/* the CRT's acos: |x| > 1 is a domain error (the x87 real indefinite after the error handler),
 * +-1 gives 0 / pi, else atan2(sqrt((1 + x)(1 - x)), x) with the 53-bit steps */
static long double crt_acos(float x) {
    double d = x;
    if (d > 1.0 || d < -1.0 || d != d) return -NAN;
    if (d == 1.0) return 0.0L;
    if (d == -1.0) return 3.14159265358979323846264338327950288L;
    double t = (1.0 + d) * (1.0 - d);
    return atan2l((long double)sqrt(t), (long double)d);
}

/* the quaternion of angle about axis (x87 cos / sin of angle x 0.5, each clamped to <= 1),
 * normalised */
void eagl_jaim_quat(float out[4], float ax, float ay, float az, float ang) {
    XR h = (XR)ang * (XR)0.5f;
    float c = (float)cosl((long double)h);
    if (c > ONE) c = ONE;
    float s = (float)sinl((long double)h);
    float m = ONE;
    if (!(s > ONE)) m = s;
    float z = az * m, y = ay * m, x = ax * m;
    XR l = (XR)z * z + (XR)y * y;
    l += (XR)x * x;
    l += (XR)c * c;
    float inv = (float)(1.0 / sqrt(l));
    out[0] = inv * x;
    out[1] = inv * y;
    out[2] = inv * z;
    out[3] = (float)((XR)inv * c);
}
/* v rotated by q (the executable's expansion, both in the chain walk and for the pitch axis) */
static void jaim_rot(const float q[4], float *vx, float *vy, float *vz) {
    float x2 = q[0] * 2.0f, y2 = q[1] * 2.0f, z2 = q[2] * 2.0f;
    float yz = z2 * q[1], zw = z2 * q[3], xx = x2 * q[0], xw = x2 * q[3], xz = z2 * q[0], zz = z2 * q[2];
    float yw = y2 * q[3], xy = y2 * q[0], yy = y2 * q[1];
    float X = *vx, Y = *vy, Z = *vz;
    float nx = ((ONE - (zz + yy)) * X + (xz + yw) * Z) + (xy - zw) * Y;
    float ny = ((ONE - (zz + xx)) * Y + (yz - xw) * Z) + (xy + zw) * X;
    float nz = ((ONE - (yy + xx)) * Z + (yz + xw) * Y) + (xz - yw) * X;
    *vx = nx;
    *vy = ny;
    *vz = nz;
}
/* the rate limit toward a (the comparisons: a NaN is not above) */
static float jaim_limit(float a, float cur, float step) {
    float n;
    int above;
    if (a > cur) {
        n = cur + step;
        above = a > n;
    } else {
        n = cur - step;
        above = n > a;
    }
    return above ? n : a;
}

void eagl_jaim_init(EaglJointAim *c) {
    memset(c, 0, sizeof(*c));
    c->joint = c->pivot = -1;
    c->qyaw[3] = c->qpitch[3] = ONE;
}
/* the chain is pivot's ancestors from the root, then pivot */
void eagl_jaim_setup(EaglJointAim *c, const int32_t *parent, int njoints, float turn, float pitch, float yaw, int joint,
                     int pivot) {
    c->turn = turn;
    c->pitch_max = pitch;
    c->yaw_max = yaw;
    c->joint = joint;
    c->pivot = pivot;
    c->nchain = 0;
    int tmp[EAGL_JAIM_CHAIN], n = 0;
    for (int j = pivot; j >= 0 && j < njoints && n < EAGL_JAIM_CHAIN; j = parent[j]) tmp[n++] = j;
    for (int k = 0; k < n; k++) c->chain[k] = tmp[n - 1 - k];
    c->nchain = n;
    memset(c->qyaw, 0, 12);
    c->qyaw[3] = ONE;
    memset(c->qpitch, 0, 12);
    c->qpitch[3] = ONE;
}
void eagl_jaim_enable(EaglJointAim *c, int on) {
    c->on = (uint8_t)on;
    c->hold = 0;
    if (!on) {
        c->moved = 0;
        c->w20 = ONE;
    }
}

/* . M: the object's world matrix (rows, translation in row 3; the controller's), target:
 * the aim point (read only while on). Writes pose[joint].q. */
void eagl_jaim_eval(EaglJointAim *c, float dt, EaglJointPose *pose, const float M[16], const float target[3]) {
    float vx = 0.0f, vy = ONE, vz = 0.0f, zs = 0.0f;
    c->moved = 0;
    for (int k = 0; k < c->nchain; k++) { /* the forward (0, 1, 0) through the chain's local rotations */
        if (k > 0 && c->chain[k - 1] == c->pivot) break;
        const EaglJointPose *P = &pose[c->chain[k]];
        zs = P->p[2] + zs; /* (only the z translations are summed) */
        jaim_rot(P->q, &vx, &vy, &vz);
    }
    float lx = vx, ly = vy, lz = vz; /* the chain's forward in the object's frame */
    /* the object's 3x3 and translation; the forward into the world, the pivot at the object's origin + zs */
    float fx = (M[8] * vz + M[4] * vy) + M[0] * vx;
    float fy = (M[9] * vz + M[5] * vy) + M[1] * vx;
    float fz = (M[10] * vz + M[6] * vy) + M[2] * vx;
    (void)fz;
    float px = M[12], py = M[13], pz = M[14] + zs;
    float step = c->turn * dt;
    if (!c->on) {
        if (c->reset) {
            c->yaw = c->pitch = 0.0f;
            c->qyaw[0] = c->qyaw[1] = c->qyaw[2] = 0.0f;
            c->qyaw[3] = ONE;
            c->qpitch[0] = c->qpitch[1] = c->qpitch[2] = 0.0f;
            c->qpitch[3] = ONE;
        }
        /* (target NULL: GERA's hold before any aim, see Turret.aimed) */
    } else if (!c->hold && target) {
        float dx = target[0] - px, dy = target[1] - py, dz = target[2] - pz;
        XR l = (XR)dz * dz + (XR)dy * dy;
        l += (XR)dx * dx;
        float inv = (float)(1.0 / sqrt(l));
        float ndx = inv * dx, ndy = inv * dy, ndz = inv * dz;
        XR lf = (XR)fy * fy + (XR)fx * fx;
        float invf = (float)(1.0 / sqrt(lf));
        float hfx = invf * fx, hfy = invf * fy, hfz = invf * 0.0f;
        XR ld = (XR)ndy * ndy + (XR)ndx * ndx;
        float invd = (float)(1.0 / sqrt(ld));
        float hdx = invd * ndx, hdy = invd * ndy, hdz = invd * 0.0f;
        /* yaw: the angle between the forward's and the target's horizontal directions (the CRT acos) */
        float cy = (hdz * hfz + hdy * hfy) + hdx * hfx;
        long double ay = crt_acos(cy);
        float a = (long double)c->yaw_max > ay ? (float)ay : c->yaw_max;
        if (0.0f > hdy * hfx - hdx * hfy) a *= -1.0f;
        float cur = c->yaw;
        c->yaw = jaim_limit(a, cur, step);
        float half = (float)((XR)step * (XR)0.5f);
        if (fabs((XR)c->yaw - (XR)cur) > (XR)half) c->moved = 1;
        eagl_jaim_quat(c->qyaw, 0.0f, 0.0f, ONE, c->yaw);
        /* pitch: about (the chain's forward turned by the yaw) x up, by the target's elevation */
        float rx = lx, ry = ly, rz = lz;
        jaim_rot(c->qyaw, &rx, &ry, &rz);
        XR lr = (XR)rx * rx + (XR)rz * rz;
        lr += (XR)ry * ry;
        float invr = (float)(1.0 / sqrt(lr));
        float nrz = rz * invr, nry = ry * invr, nrx = rx * invr;
        const float ux = 0.0f, uy = 0.0f, uz = ONE;
        float axx = uz * nry - uy * nrz;
        float azz = uy * nrx - nry * ux;
        float ayy = nrz * ux - uz * nrx;
        XR la = (XR)azz * azz + (XR)ayy * ayy;
        la += (XR)axx * axx;
        float inva = (float)(1.0 / sqrt(la));
        float nax = inva * axx, naz = inva * azz, nay = inva * ayy;
        float cp = (ndz * hdz + hdy * ndy) + hdx * ndx;
        long double ap = crt_acos(cp);
        float b = (long double)c->pitch_max > ap ? (float)ap : c->pitch_max;
        if (0.0f > ndz) b *= -1.0f;
        float curp = c->pitch;
        c->pitch = jaim_limit(b, curp, step);
        if (!c->moved && fabs((XR)c->pitch - (XR)curp) > (XR)half) c->moved = 1;
        eagl_jaim_quat(c->qpitch, nax, nay, naz, c->pitch);
    }
    /* the joint's rotation: (pitch x yaw) x its pose, each product normalised */
    const float *A = c->qyaw, *B = c->qpitch;
    float c0 = ((B[3] * A[0] - B[2] * A[1]) + B[1] * A[2]) + A[3] * B[0];
    float c1 = ((B[3] * A[1] + B[2] * A[0]) - B[0] * A[2]) + B[1] * A[3];
    float c2 = ((B[2] * A[3] + B[3] * A[2]) - B[1] * A[0]) + B[0] * A[1];
    float c3 = A[3] * B[3] - ((B[1] * A[1] + B[2] * A[2]) + A[0] * B[0]);
    XR l = (XR)c0 * c0 + (XR)c3 * c3;
    l += (XR)c2 * c2;
    l += (XR)c1 * c1;
    float inv = (float)(1.0 / sqrt(l));
    float n0 = inv * c0, n1 = c1 * inv, n2 = c2 * inv, n3 = c3 * inv;
    float *q = pose[c->joint].q;
    float p0 = q[0], p1 = q[1], p2 = q[2], p3 = q[3];
    float r0 = ((p3 * n0 - p2 * n1) + p1 * n2) + n3 * p0;
    float r1 = ((p3 * n1 + p2 * n0) - n2 * p0) + p1 * n3;
    float r2 = ((p2 * n3 - p1 * n0) + p3 * n2) + n1 * p0;
    float r3 = p3 * n3 - ((p0 * n0 + p2 * n2) + p1 * n1);
    XR lq = (XR)r3 * r3 + (XR)r2 * r2;
    lq += (XR)r1 * r1;
    lq += (XR)r0 * r0;
    float iq = (float)(1.0 / sqrt(lq));
    q[0] = iq * r0;
    q[1] = iq * r1;
    q[2] = iq * r2;
    q[3] = r3 * iq;
}

/* ---------------------------------------------------------------- the vehicle weapon (0x24 bytes) */
typedef struct {
    float accuracy;      /* +0 Accuracy (degrees) */
    uint8_t allow_decal; /* +4 AllowDecal */
    float percent_real;  /* +8 percentReal (100 at construction) */
    uint8_t use_flash;   /* +0xc UseMuzzleFlash (with a non-empty list) */
    /* +0x10 MuzzleFlashParticleList (PARTICLE ObjectTypes) */
    uint32_t flash[8];
    int nflash;
    uint32_t layer;   /* +0x1c (5; 4 after the eye powers' hack, telegram 0xdd) */
    EaglWpnTuning t;  /* +0x20 the weapon's tuning */
} VehWeapon;

static EaglVehHost H;
static void vehicle_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void vehicle_log(const char *fmt, ...) {
    if (!H.log) return;
    char b[320];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    H.log(b);
}
static uint32_t vrand(void *c) {
    (void)c;
    return H.rand ? H.rand(H.ctx) : 0;
} /* the game's generator */
/* (eagl_projwpn.h), compared, as a float, with percentReal */
static float rand_pct(void) {
    return (float)pw_rand_pct(vrand(NULL));
}

/* x87 length ((x^2 + y^2) + z^2 at 53 bits), stored as a float; when not 0, x (1 / length) (SSE) */
static void norm3(float v[3]) {
    XR l = (XR)v[0] * v[0] + (XR)v[1] * v[1];
    l += (XR)v[2] * v[2];
    float len = (float)sqrt(l);
    if (len == 0.0f) return;
    float i = 1.0f / len;
    v[0] = v[0] * i;
    v[1] = i * v[1];
    v[2] = i * v[2];
}
static void weapon_init(VehWeapon *w) {
    memset(w, 0, sizeof(*w));
    w->allow_decal = 1;
    w->percent_real = 100.0f;
    w->layer = 5;
    w->t.speed = 5.0f;
}
/* the muzzle flashes first (each: a particle system's creation
 * draws its seed from the game's generator), then the layer (percentReal's draw), then the spread's two draws
 * (eagl_projwpn.h), then the projectile. */
static void weapon_fire(VehWeapon *w, int obj, const float pos[3], const float dir[3], const float Mj[16]) {
    int early = H.flash && w->use_flash && w->nflash;
    if (early) H.flash(H.ctx, w->flash, w->nflash, Mj);
    uint32_t layer = w->layer;
    if (w->t.ok && !w->t.proj) layer = 0xb;                                      /* not a ProjectileBullet */
    if (w->percent_real < 100.0f && w->percent_real <= rand_pct()) layer = 0xff; /* a fake bullet */
    float d[3] = { dir[0], dir[1], dir[2] };
    pw_spread(d, w->accuracy, vrand, NULL);
    if (H.shot)
        H.shot(H.ctx, obj, &w->t, pos, d, layer, w->allow_decal, !early && w->use_flash ? w->flash : NULL,
               !early && w->use_flash ? w->nflash : 0, Mj);
}
/* the component's weapon fields: Weapon, Accuracy, AllowDecal, MuzzleFlashParticleList +
 * UseMuzzleFlash, percentReal */
static const Bpd *g_b;
static uint32_t crp_key(const char *crp) {
    const char *s = strrchr(crp, '\\'), *t = strrchr(crp, '/');
    if (t && (!s || t > s)) s = t;
    s = s ? s + 1 : crp;
    char b[96];
    snprintf(b, sizeof(b), "%s", s);
    char *dot = strrchr(b, '.');
    if (dot) *dot = 0;
    return eagl_crc32(b);
}
static void weapon_load(VehWeapon *w, const BpdObject *o) {
    weapon_init(w);
    const char *crp = bpd_get_str(g_b, o, "Weapon");
    if (crp[0] && H.weapon && H.weapon(H.ctx, crp, &w->t))
        w->t.ok = 1;
    else {
        w->t.speed = 5.0f;
        vehicle_log("vehicle weapon %s: no tuning for %s (speed 5.0)", o->name, crp[0] ? crp : "(none)");
    }
    w->accuracy = bpd_get_float(g_b, o, "Accuracy", 0.0f);
    w->allow_decal = (uint8_t)bpd_get_int(g_b, o, "AllowDecal", 1);
    uint32_t ty = 0;
    const void *v = bpd_field_typed(g_b, o, "MuzzleFlashParticleList", &ty);
    uint32_t off = 0;
    if (v) memcpy(&off, v, 4);
    if (v && (ty == 13 || ty == 6) && off != 0xFFFFFFFFu && off + 4 <= g_b->size) {
        uint32_t cnt;
        memcpy(&cnt, g_b->file + off, 4);
        for (uint32_t k = 0; k < cnt && w->nflash < 8 && off + 8 + 4 * k <= g_b->size; k++) {
            uint32_t si;
            memcpy(&si, g_b->file + off + 4 + 4 * k, 4);
            if (si < g_b->nstr) w->flash[w->nflash++] = crp_key(g_b->strs[si]);
        }
        /* an empty list clears it */
        w->use_flash = w->nflash ? (uint8_t)bpd_get_int(g_b, o, "UseMuzzleFlash", 0) : 0;
    }
    w->percent_real = bpd_get_float(g_b, o, "percentReal", 100.0f);
}

/* ---------------------------------------------------------------- the components */
typedef struct { /* VehicleWeaponTurretComponent + its turret AI */
    int obj;
    const BpdObject *o;
    uint8_t enabled;     /* +0x30 StartEnabled */
    int pivot_j, fire_j; /* +0x3c / +0x40 */
    VehWeapon w;         /* +0x48 */
    /* +0x70 / +0x80 */
    float aim[3];
    uint8_t aim_valid;
    /* (GERA) an aim point was ever set. The original's +0x70 is never initialised (leaves it; the
     * component comes from a free-list pool, nothing zeroes it), and its joint controller steers
     * at it from the EnableAIMessage until the first target (reads it through whenever enabled).
     * With (0, 0, 0) there the tanks would swing to the world origin, barrels down; the original's
     * don't. Until the first aim the controller holds its yaw / pitch (0: the animated pose) instead. */
    uint8_t aimed;
    float fire_delay;                       /* +0x84 = 60 / FireRate (v-blanks) */
    int snd_guard;                          /* +0x88 */
    uint32_t fire_snd, start_snd, move_snd; /* +0x8c / +0x90 / +0x94 */
    EaglJointAim jc;                        /* +0x9c (its +0x10 = ResetAimOnDisable, +0xac) */
    /* +0x190: the instance timer (the shots) */
    float timer;
    uint8_t timer_on;
    int move_h;                                  /* +0x1a4 */
    uint8_t firing;                              /* +0x1a8 */
    float lethal2, vmiss, vmiss_max, fire_scale; /* +0x1b0 / +0x1b4 / +0x1b8 / +0x1bc */
    uint32_t enable_msg, disable_msg;            /* EnableAIMessage / DisableAIMessage */
    uint8_t live;                                /* +0x1c0: 1 from creation, 0 from SCO_EnterDeathState */
    float ai4c; /* the turret AI's +0x4c (1.0; the original sets it, clamped = 1.0) */
    /* the turret AI (+0x6c) */
    EaglAgent ag;                       /* its viewer: the pivot joint (not in the AI list) */
    EaglSensor1 sen;                    /* +0x2c */
    uint8_t has_target;                 /* +0x20 */
    int hacker;                         /* +0x34: the hacking player, -1 none */
    int team;                           /* +0x30 (2) */
    float miss, miss_start, miss_decay; /* +0x38 / +0x3c / +0x40 */
    /* +0x44 AimAtLocation / +0x48 NeedLOSToTrackTarget */
    int aim_loc;
    uint8_t need_los;
    uint32_t shots, acquired; /* (log) */
    uint8_t eye;              /* +0x98 EyeSensitive: in the eye powers' list */
    /* GERA: the creation-time values, for a re-creation (the component and its AI are made with the object) */
    const BpdObject *c;
    uint8_t start_enabled, was_alive;
    float turn, pitch_max, yaw_max, fov, depth;
} Turret;
typedef struct { /* VehicleWeaponHardPointComponent */
    /* turret: the host's turret, -1 none */
    int obj;
    const BpdObject *o;
    int turret;
    VehWeapon w;        /* +0x48 (the instance's +0x24 Weapon) */
    int controlled_by;  /* +0x28 ControlledBy */
    uint8_t firing;     /* +0x2c */
    float rate;         /* +0x30 = 60 / FireRate */
    int snd_guard;      /* +0x34 */
    uint32_t fire_snd;  /* +0x38 FireSound */
    int attach_j;       /* +0x44 AttachJoint */
    uint8_t cap, ready; /* +0xb0 CapAIFiringToMyFireRate, +0xb1 */
    float burst;        /* +0xb8 PerBurstFiringDelay x 60 */
    /* the FireLimiting timer (+0x6c) */
    float lim_t;
    uint8_t lim_on;
    /* the instance timer (+0x1c: StartFiringMessage's repeats) */
    float rep_t;
    uint8_t rep_on;
    uint32_t start_msg, stop_msg, fire_msg;
    uint32_t shots;
} HardPoint;
static Turret *g_t;
static int g_nt;
static HardPoint *g_h;
static int g_nh;
static float g_stagger;

void eagl_veh_reset(void) {
    for (int i = 0; i < g_nt; i++) eagl_percept_s1_unregister(&g_t[i].sen);
    free(g_t);
    g_t = NULL;
    g_nt = 0;
    free(g_h);
    g_h = NULL;
    g_nh = 0;
    g_stagger = 0.0f;
}
int eagl_veh_count(void) {
    return g_nt;
}
int eagl_veh_has_object(int obj) {
    for (int i = 0; i < g_nt; i++)
        if (g_t[i].obj == obj) return 1;
    return 0;
}

static int joint_world(int obj, int j, float M[16]) {
    return j >= 0 && H.joint_world && H.joint_world(H.ctx, obj, j, M);
}

/* the turret AI's viewer frame: the pivot joint (owner interface = rows 3, 0, 1, 2:..) */
static void ai_frame(Turret *t) {
    float M[16];
    if (!joint_world(t->obj, t->pivot_j, M)) return;
    float d[3] = { M[12] - t->ag.pos[0], M[13] - t->ag.pos[1], M[14] - t->ag.pos[2] };
    memcpy(t->ag.right, M, 12);
    memcpy(t->ag.fwd, M + 4, 12);
    memcpy(t->ag.up, M + 8, 12);
    if (t->ag.have_pos) memcpy(t->ag.disp, d, 12);
    memcpy(t->ag.pos, M + 12, 12);
    t->ag.have_pos = 1;
}

/* the aim interface (component +0x28) */
static void timer_start(float *t, uint8_t *on, float delay) {
    *t = delay;
    *on = 1;
}
static void aim_acquired(Turret *t) {
    if (t->firing) return;
    timer_start(&t->timer, &t->timer_on, t->fire_delay);
    if (H.sound && t->start_snd) H.sound(H.ctx, t->obj, t->start_snd);
    t->firing = 1;
}
static void aim_lost(Turret *t) {
    if (!t->firing) return;
    t->timer_on = 0;
    t->firing = 0;
}
static void aim_set(Turret *t, const float *pos) {
    if (!pos) {
        t->aim_valid = 0;
        eagl_jaim_enable(&t->jc, t->enabled);
        return;
    }
    if (t->miss_start > 1e-4f && !t->aim_valid) t->miss = t->miss_start; /* a fresh miss offset */
    float off[3] = { 0.0f, 0.0f, 0.0f };
    float P[16];
    if (t->miss > 1e-4f && joint_world(t->obj, t->pivot_j, P)) {
        float F[16];
        if (joint_world(t->obj, t->fire_j, F)) { /* owner: the fire joint's forward */
            float dd[3] = { pos[0] - P[12], pos[1] - P[13], pos[2] - P[14] };
            float dist = sqrtf(dd[0] * dd[0] + dd[1] * dd[1] + dd[2] * dd[2]);
            off[0] = (P[12] + F[4] * dist) - pos[0];
            off[1] = (P[13] + F[5] * dist) - pos[1];
            off[2] = (P[14] + F[6] * dist) - pos[2];
            float l2 = off[0] * off[0] + off[1] * off[1] + off[2] * off[2];
            if (t->miss * t->miss < l2) {
                norm3(off);
                off[0] *= t->miss;
                off[1] *= t->miss;
                off[2] *= t->miss;
            }
        }
    }
    t->aim_valid = 1;
    t->aimed = 1;
    t->aim[0] = pos[0] + off[0];
    t->aim[1] = pos[1] + off[1];
    t->aim[2] = pos[2] + off[2];
    if (0.0f < t->vmiss) t->aim[2] += t->vmiss; /* VerticalMissHeight */
    eagl_jaim_enable(&t->jc, t->enabled);
}
/* the turret AI's update */
static void ai_update(Turret *t, float dt) {
    ai_frame(t);
    int ev = eagl_percept_s1_sense(&t->sen, &t->ag, 0.1f, dt); /* and its callback */
    if (t->sen.dropped) {
        t->sen.dropped = 0;
        t->has_target = 0;
    }
    if (ev == 1) {
        aim_acquired(t);
        t->has_target = 1;
        t->acquired++;
        vehicle_log("turret %s: target %s", t->o->name, t->sen.held && t->sen.held->name ? t->sen.held->name : "?");
    } else if (ev == 2) {
        aim_lost(t);
        if (t->need_los) t->has_target = 0;
        vehicle_log("turret %s: target lost", t->o->name);
    }
    if (!t->has_target || !t->sen.held) {
        aim_set(t, NULL);
        aim_lost(t);
        return;
    }
    const EaglAgent *h = t->sen.held; /* or its eye with AimAtLocation */
    float p[3] = { h->pos[0], h->pos[1], h->pos[2] };
    if (t->aim_loc) p[2] += h->crouch ? 0.8f : 1.5f;
    aim_set(t, p);
    if (0.0f < t->miss) {
        float m = t->miss - t->miss_decay * dt;
        t->miss = m <= 0.0f ? 0.0f : m;
    }
}
/* AIFireAllWeaponsWithTarget: ControlledBy 0 and ready; the aim turned onto the joint's forward outside
 * the 0.8776 cone (about 28.7 degrees, flat) */
static void hp_fire_at(HardPoint *p, const float aim[3]) {
    if (p->controlled_by != 0 || !p->ready) {
        if (p->controlled_by == 0 && H.log)
            vehicle_log("hard point %s: [veh] held (FireLimiting: %.1f v-blanks left)", p->o ? p->o->name : "?",
                        p->lim_on ? p->lim_t : -1.0f);
        return;
    }
    float A[16];
    if (!joint_world(p->obj, p->attach_j, A)) return;
    float D[3] = { aim[0] - A[12], aim[1] - A[13], aim[2] - A[14] };
    float dh[3] = { D[0], D[1], 0.0f }, fh[3] = { A[4], A[5], 0.0f };
    norm3(dh);
    norm3(fh);
    float c = fh[0] * dh[0] + fh[1] * dh[1];
    if (0.8775800f > c) { /* outside the cone, turned onto the forward */
        if (-1.0f > c) c = -1.0f;
        float a = (float)crt_acos(c);
        if (0.0f > fh[1] * dh[0] - dh[1] * fh[0]) a *= -1.0f;
        float s = (float)sinl((long double)a), cs = (float)cosl((long double)a);
        float x = D[0] * cs - D[1] * s, y = D[1] * cs + D[0] * s;
        D[0] = x;
        D[1] = y;
    }
    norm3(D);
    weapon_fire(&p->w, p->obj, A + 12, D, A);
    p->shots++;
    if (p->snd_guard < 1) {
        p->snd_guard = 1;
        if (H.sound && p->fire_snd) H.sound(H.ctx, p->obj, p->fire_snd);
    }
    if (p->cap) {
        timer_start(&p->lim_t, &p->lim_on, p->rate);
        p->ready = 0;
    } /* FireLimiting */
}
/* the fire timer */
static void turret_fire(Turret *t) {
    if (t->enabled) {
        float F[16];
        if (joint_world(t->obj, t->fire_j, F)) {
            float d[3] = { t->aim[0] - F[12], t->aim[1] - F[13], t->aim[2] - F[14] };
            XR l = (XR)d[2] * d[2] + (XR)d[1] * d[1];
            l += (XR)d[0] * d[0];
            float len = (float)sqrt(l), n[3] = { d[0], d[1], d[2] };
            if (len != 0.0f) {
                float i = 1.0f / len;
                n[0] = i * d[0];
                n[1] = d[1] * i;
                n[2] = d[2] * i;
            }
            float dir[3] = { F[4], F[5], F[6] }; /* the joint's forward, or the aim within acos 0.984 */
            if (F[4] * n[0] + n[1] * F[5] + n[2] * F[6] >= 0.984f) memcpy(dir, n, 12);
            weapon_fire(&t->w, t->obj, F + 12, dir, F);
            t->shots++;
            if (t->snd_guard < 1) {
                t->snd_guard = 1;
                if (H.sound && t->fire_snd) H.sound(H.ctx, t->obj, t->fire_snd);
            }
            /* the host has no vehicle AI (0): AIFireAllWeaponsWithTarget to its components */
            for (int i = 0; i < g_nh; i++)
                if (g_h[i].obj == t->obj) hp_fire_at(&g_h[i], t->aim);
        }
    }
    timer_start(&t->timer, &t->timer_on, t->fire_scale * t->fire_delay);
}
static void turret_update(Turret *t, float dt) {
    ai_update(t, dt);
    /* (the host's mounted-player audio: no campaign turret is mounted) */
    if (!t->jc.moved) { /* +0xab = the controller's +0xf: the moving sound */
        if (t->move_h) {
            if (H.loop_stop) H.loop_stop(H.ctx, t->move_h);
            t->move_h = 0;
        }
    } else if (!t->move_h && H.loop && t->move_snd)
        t->move_h = H.loop(H.ctx, t->obj, t->move_snd);
    if (0 < t->snd_guard) t->snd_guard--;
    if (t->aim_valid) { /* LethalBehaviorRange */
        float P[16];
        if (joint_world(t->obj, t->pivot_j, P)) {
            float d[3] = { t->aim[0] - P[12], t->aim[1] - P[13], t->aim[2] - P[14] };
            if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] < t->lethal2) {
                if (0.0f < t->vmiss) {
                    float v = t->vmiss - dt * 0.10471976f;
                    t->vmiss = v <= 0.0f ? 0.0f : v;
                    return;
                }
                t->fire_scale = 0.33333334f;
            } else {
                if (t->vmiss <= t->vmiss_max && t->vmiss_max != t->vmiss) {
                    float v = dt * 0.10471976f + t->vmiss;
                    t->vmiss = t->vmiss_max <= v ? t->vmiss_max : v;
                }
                if (t->fire_scale != 1.0f) t->fire_scale = 1.0f;
            }
        }
    }
}

/* the hard points' messages: StartFiringMessage, StopFiringMessage, FireMessage */
static void hp_fire_forward(HardPoint *p) {
    float A[16];
    if (!joint_world(p->obj, p->attach_j, A)) return;
    weapon_fire(&p->w, p->obj, A + 12, A + 4, A);
    p->shots++;
    if (p->snd_guard < 1) {
        p->snd_guard = 1;
        if (H.sound && p->fire_snd) H.sound(H.ctx, p->obj, p->fire_snd);
    }
}

/* the run-time state as make it (the object is created): the joint controller, enabled,
 * the sensor (with the next stagger), the timers and the aim */
static void turret_start(Turret *t) {
    eagl_jaim_init(&t->jc);
    int nj = 0;
    const int32_t *par = H.parents ? H.parents(H.ctx, t->obj, &nj) : NULL;
    if (par && t->pivot_j >= 0 && t->fire_j >= 0)
        eagl_jaim_setup(&t->jc, par, nj, t->turn, t->pitch_max, t->yaw_max, t->pivot_j, t->fire_j);
    t->jc.reset = (uint8_t)bpd_get_int(g_b, t->c, "ResetAimOnDisable", 0);
    t->enabled = t->start_enabled;
    t->live = 1;
    t->ai4c = 1.0f;
    t->vmiss = t->vmiss_max;
    t->fire_scale = 1.0f;
    t->firing = 0;
    t->timer_on = 0;
    t->snd_guard = 0;
    t->aim_valid = 0;
    t->aimed = 0;
    t->has_target = 0;
    t->miss = 0.0f;
    memset(t->aim, 0, sizeof(t->aim));
    if (t->move_h) {
        if (H.loop_stop) H.loop_stop(H.ctx, t->move_h);
        t->move_h = 0;
    }
    t->ag.have_pos = 0;
    ai_frame(t);
    eagl_percept_s1_unregister(&t->sen);
    eagl_percept_turret_sensor(&t->sen, t->fov, t->depth, t->team, &g_stagger);
}

int eagl_veh_load(const Bpd *b, const EaglVehHost *host) {
    eagl_veh_reset();
    H = *host;
    g_b = b;
    for (uint32_t i = 0; i < b->nobj; i++) {
        const BpdObject *c = &b->obj[i];
        int turret = !strcmp(c->cls, "VehicleWeaponTurretComponent"),
            hard = !strcmp(c->cls, "VehicleWeaponHardPointComponent");
        if (!turret && !hard) continue;
        const char *def = bpd_get_str(g_b, c, "ObjectDefBinding");
        /* (the vehicle AI's composites carry hard points only: eagl_vehai.c fires them through eagl_veh_fire_all) */
        for (uint32_t k = 0; k < b->nobj; k++) { /* the composites made from that definition */
            const BpdObject *o = &b->obj[k];
            if (strcmp(o->cls, "SkeletalCompositeObject")) continue;
            /* the instance's ChildType names the definition */
            if (strcmp(bpd_get_str(g_b, o, "ChildType"), def)) continue;
            int obj = H.obj_of_inst ? H.obj_of_inst(H.ctx, k) : -1;
            if (obj < 0) {
                vehicle_log("vehicle: %s (%s) has no placed object", o->name, c->cls);
                continue;
            }
            if (turret) {
                Turret *n = realloc(g_t, (size_t)(g_nt + 1) * sizeof(*n));
                if (!n) continue;
                g_t = n;
                Turret *t = &g_t[g_nt++];
                memset(t, 0, sizeof(*t));
                t->obj = obj;
                t->o = o;
                weapon_load(&t->w, c);
                t->pivot_j = H.joint ? H.joint(H.ctx, obj, bpd_get_str(g_b, c, "PivotJoint")) : -1; /* host */
                t->fire_j = H.joint ? H.joint(H.ctx, obj, bpd_get_str(g_b, c, "FireJoint")) : -1;
                t->c = c;
                t->turn = (float)((XR)bpd_get_float(g_b, c, "MaxTurnSpeedDegreesPerSecond", 0) * (XR)0.017453292f);
                t->pitch_max = (float)((XR)bpd_get_float(g_b, c, "ClampAngleRotatePitch", 0) * (XR)0.017453292f);
                t->yaw_max = (float)((XR)bpd_get_float(g_b, c, "ClampAngleRotateYaw", 0) * (XR)0.017453292f);
                t->start_enabled = (uint8_t)bpd_get_int(g_b, c, "StartEnabled", 0);
                t->enable_msg = bpd_get_crc(g_b, c, "EnableAIMessage");
                t->disable_msg = bpd_get_crc(g_b, c, "DisableAIMessage");
                float fr = bpd_get_float(g_b, c, "FireRate", 0);
                t->fire_delay = 60.0f / fr;
                t->fire_snd = (uint32_t)bpd_get_int(g_b, c, "FireSound", 0);
                t->start_snd = (uint32_t)bpd_get_int(g_b, c, "StartFiringSound", 0);
                t->move_snd = (uint32_t)bpd_get_int(g_b, c, "MovingSound", 0);
                float lr = bpd_get_float(g_b, c, "LethalBehaviorRange", 0);
                t->lethal2 = lr * lr;
                t->vmiss_max = bpd_get_float(g_b, c, "VerticalMissHeight", 0);
                t->team = 2;
                t->hacker = -1;
                t->fov = bpd_get_float(g_b, c, "FieldOfView", 0);
                t->depth = bpd_get_float(g_b, c, "VisionDepth", 0);
                t->need_los = (uint8_t)bpd_get_int(g_b, c, "NeedLOSToTrackTarget", 0);
                t->aim_loc = bpd_get_int(g_b, c, "AimAtLocation", 0);
                t->eye =
                    (uint8_t)(bpd_get_int(g_b, c, "EyeSensitive", 0) != 0); /* (+0x98, the list) */
                float tt = bpd_get_float(g_b, c, "TimeTillPerfectAim", 0),
                      so = bpd_get_float(g_b, c, "StartFireMissOffset", 0);
                t->miss_start = so;
                t->miss_decay = 9.999999747378752e-06f < tt ? (so / tt) * 0.016666668f : so;
                eagl_percept_agent_init(&t->ag, 2, t->team, NULL, 1.0f, t, o->name);
                t->ag.self_obj1 = obj + 1; /* the sight ray ignores the host composite */
                t->was_alive = 0;          /* the run-time state: turret_start, when the object is alive */
                vehicle_log(
                    "turret %s (%s): pivot %d fire %d, FOV %.0f, depth %.1f, rate %.2f/s, miss %.2f -> 0 in %.1f s, "
                    "weapon %s (type %u, speed %.1f%s), %d flash, %s",
                    o->name, def, t->pivot_j, t->fire_j, bpd_get_float(g_b, c, "FieldOfView", 0),
                    bpd_get_float(g_b, c, "VisionDepth", 0), fr, so, tt, bpd_get_str(g_b, c, "Weapon"),
                    (unsigned)t->w.t.btype, t->w.t.speed, t->w.t.ok ? "" : ", no tuning", t->w.nflash,
                    t->start_enabled ? "enabled" : "disabled");
                /* (the host's filter 0x31:, the composite's collision layer 49; EyeSensitive:
                 * the eye powers' list; both for later steps) */
            } else {
                HardPoint *n = realloc(g_h, (size_t)(g_nh + 1) * sizeof(*n));
                if (!n) continue;
                g_h = n;
                HardPoint *p = &g_h[g_nh++];
                memset(p, 0, sizeof(*p));
                p->obj = obj;
                p->o = c;
                p->turret = -1;
                weapon_load(&p->w, c);
                p->attach_j = H.joint ? H.joint(H.ctx, obj, bpd_get_str(g_b, c, "AttachJoint")) : -1;
                p->controlled_by = bpd_get_int(g_b, c, "ControlledBy", 0);
                float fr = bpd_get_float(g_b, c, "FireRate", 0);
                p->rate = 60.0f / fr;
                p->fire_snd = (uint32_t)bpd_get_int(g_b, c, "FireSound", 0);
                p->start_msg = bpd_get_crc(g_b, c, "StartFiringMessage");
                p->stop_msg = bpd_get_crc(g_b, c, "StopFiringMessage");
                p->fire_msg = bpd_get_crc(g_b, c, "FireMessage");
                p->cap = (uint8_t)bpd_get_int(g_b, c, "CapAIFiringToMyFireRate", 0);
                p->ready = 1;
                p->burst = bpd_get_float(g_b, c, "PerBurstFiringDelay", 0) * 60.0f;
                vehicle_log(
                    "hard point %s on %s: joint %d, ControlledBy %d, rate %.2f/s%s, Accuracy %.3f, percentReal %.0f, speed %.1f, BulletType %08x, ProjectileBullet %d, Weapon %s",
                    c->name, o->name, p->attach_j, p->controlled_by, fr, p->cap ? ", capped" : "", p->w.accuracy,
                    p->w.percent_real, p->w.t.speed, p->w.t.btype, p->w.t.proj, bpd_get_str(g_b, c, "Weapon"));
            }
        }
    }
    for (int i = 0; i < g_nh; i++)
        for (int k = 0; k < g_nt; k++)
            if (g_t[k].obj == g_h[i].obj) g_h[i].turret = k;
    return g_nt;
}

void eagl_veh_step(float dt) {
    for (int i = 0; i < g_nt; i++) {
        Turret *t = &g_t[i];
        if (H.alive && !H.alive(H.ctx, t->obj)) {
            t->was_alive = 0;
            continue;
        }
        if (!t->was_alive) {
            t->was_alive = 1;
            turret_start(t);
            vehicle_log("turret %s: created", t->o->name);
        }
        turret_update(t, dt);
        if (t->timer_on && (t->timer -= dt) <= 0.0f) {
            t->timer_on = 0;
            turret_fire(t);
        }
    }
    for (int i = 0; i < g_nh; i++) {
        HardPoint *p = &g_h[i];
        if (H.alive && !H.alive(H.ctx, p->obj)) continue;
        if (0 < p->snd_guard) p->snd_guard--;
        if (p->lim_on && (p->lim_t -= dt) <= 0.0f) {
            p->lim_on = 0;
            p->ready = 1;
        } /* FireLimiting */
        if (p->rep_on && (p->rep_t -= dt) <= 0.0f) { /* the instance timer */
            p->rep_on = 0;
            if (p->firing) {
                hp_fire_forward(p);
                timer_start(&p->rep_t, &p->rep_on, p->rate);
            }
        }
    }
}

int eagl_veh_pose(int obj, EaglJointPose *pose, float dt) {
    int any = 0;
    for (int i = 0; i < g_nt; i++) {
        Turret *t = &g_t[i];
        if (t->obj != obj || t->jc.joint < 0 || !t->jc.nchain) continue;
        float M[16];
        if (H.matrix)
            H.matrix(H.ctx, obj, M);
        else
            continue;
        eagl_jaim_eval(&t->jc, dt, pose, M, t->aimed ? t->aim : NULL); /* of the controller's interface: +0x70 */
        any = 1;
    }
    return any;
}

int eagl_veh_message(int obj, uint32_t crc) {
    int done = 0;
    if (!crc) return 0;
    for (int i = 0; i < g_nt; i++) {
        Turret *t = &g_t[i];
        if (t->obj != obj) continue;
        if (crc == t->enable_msg) { /* (the multiplayer team pick skipped) */
            if (t->live) {
                t->enabled = 1;
                eagl_jaim_enable(&t->jc, 1);
            }
            vehicle_log("turret %s: EnableAIMessage%s", t->o->name, t->live ? "" : " (destroyed: ignored)");
            done = 1;
        }
        if (crc == t->disable_msg) {
            t->enabled = 0;
            eagl_jaim_enable(&t->jc, 0);
            t->ai4c = 0.0f;
            vehicle_log("turret %s: DisableAIMessage", t->o->name);
            done = 1;
        }
    }
    for (int i = 0; i < g_nh; i++) {
        HardPoint *p = &g_h[i];
        if (p->obj != obj) continue;
        if (crc == p->start_msg && !p->firing && p->controlled_by == 1) {
            p->firing = 1;
            timer_start(&p->rep_t, &p->rep_on, p->rate);
            done = 1;
        }
        if (crc == p->stop_msg && p->firing && p->controlled_by == 1) {
            p->firing = 0;
            done = 1;
        }
        if (crc == p->fire_msg) {
            hp_fire_forward(p);
            done = 1;
        }
    }
    return done;
}
void eagl_veh_death_state(int obj) { /* SCO_EnterDeathState */
    for (int i = 0; i < g_nt; i++) {
        Turret *t = &g_t[i];
        if (t->obj != obj) continue;
        t->live = 0;
        t->enabled = 0;
        eagl_jaim_enable(&t->jc, 0);
        t->ai4c = 0.0f;
        if (t->move_h) {
            if (H.loop_stop) H.loop_stop(H.ctx, t->move_h);
            t->move_h = 0;
        }
    }
}
/* The turret's handlers EncounterTargetRemoved / MSGID_IDied and AIPlayerDied are not ported, as
 * none of them does anything in the campaign:
 *  - MSGID_IDied (NPC, vehicle AI) is a class-message whose returns
 *    itself; the composite's bus listener (+0xec) forwards a message to its components (host
 *    +0x198) only when that the original gives 0. So no death reaches a turret.
 *  - EncounterTargetRemoved goes to the encounter's squad members only, and its +0x14 is 0.
 *  - AIPlayerDied comes from the AIPlayer's destructor, i.e. the level restart
 *    which has reset the turrets first: no target left to drop.
 * A destroyed agent still leaves every turret sensor through eagl_percept_agent_unlink. */
void eagl_veh_describe(void (*log)(const char *line)) {
    char b[320];
    for (int i = 0; i < g_nt; i++) {
        const Turret *t = &g_t[i];
        snprintf(
            b, sizeof(b),
            "turret %s: %s, target %s, yaw %.1f pitch %.1f, aim (%.2f %.2f %.2f)%s, miss %.3f, %u shots, %u acquired",
            t->o->name, t->firing ? "firing" : "idle",
            t->has_target && t->sen.held ? (t->sen.held->name ? t->sen.held->name : "?") : "-", t->jc.yaw * 57.29578f,
            t->jc.pitch * 57.29578f, t->aim[0], t->aim[1], t->aim[2], t->aim_valid ? "" : " (none)", t->miss,
            (unsigned)t->shots, (unsigned)t->acquired);
        log(b);
    }
    for (int i = 0; i < g_nh; i++) {
        snprintf(b, sizeof(b), "hard point %s: %u shots%s", g_h[i].o->name, (unsigned)g_h[i].shots,
                 g_h[i].ready ? "" : " (limited)");
        log(b);
    }
}

/* ---------------------------------------------------------------- the EM hack */
int eagl_veh_hack_find(const float L[16], float range, float fw, float fh,
                       int (*clear)(const float a[3], const float b[3])) {
    /* (TurretRange far) */
    EaFrustum F;
    ea_frustum(&F, fw, fh, 2.0f, range, L);
    const float cam[3] = { L[12], L[13], L[14] };
    float best = 99999.0f;
    int tgt = -1;
    for (int i = 0; i < g_nt; i++) {
        Turret *t = &g_t[i];
        if (!t->eye || !t->enabled || t->team == 1) continue; /* +0x30; the AI's (+0x30) */
        float M[16];
        if (!joint_world(t->obj, t->pivot_j, M)) continue; /* the pivot's row 3 */
        const float p[3] = { M[12], M[13], M[14] };
        float d2 = ea_frustum_sphere(&F, p, 0.1f) != 1 ? ea_dist2(p, cam) : 999999.0f;
        long double q = sqrtl((long double)d2);                                        /* the root, then rounded to float */
        float df = (float)q;
        if ((long double)range < q) continue; /* (the x87 value against TurretRange) */
        if (df < best) {
            best = df;
            tgt = i;
        }
    }
    if (tgt < 0) return -1;
    /* the object and its model: none -> no target; the box */
    float mn[3], mx[3];
    if (!H.world_box || !H.world_box(H.ctx, g_t[tgt].obj, mn, mx)) return -1;
    float c[3], h[3];
    for (int k = 0; k < 3; k++) {
        c[k] = (mn[k] + mx[k]) * 0.5f;
        h[k] = c[k] - mn[k];
    }
    float m;
    if (h[1] >= h[2] && h[1] >= h[0])
        m = h[1];
    else if (h[2] >= h[1] && h[2] >= h[0])
        m = h[2];
    else
        m = h[0];
    if (m < 1.0f) m = 1.0f;
    float v[3] = { c[0] - cam[0], c[1] - cam[1], c[2] - cam[2] };
    ea_norm(v);
    float to[3] = { c[0] - v[0] * m, c[1] - v[1] * m, c[2] - v[2] * m };
    if (clear && !clear(cam, to)) return -1;
    return tgt;
}
int eagl_veh_eye_turrets(int *idx, int *obj, uint8_t *team1, int max) {
    int n = 0;
    for (int i = 0; i < g_nt && n < max; i++) {
        const Turret *t = &g_t[i];
        if (!t->eye || !t->enabled) continue;
        idx[n] = i;
        obj[n] = t->obj;
        team1[n] = t->team == 1;
        n++;
    }
    return n;
}
int eagl_veh_turret_pos(int i, float p[3]) {
    if (i < 0 || i >= g_nt) return 0;
    float M[16];
    if (!joint_world(g_t[i].obj, g_t[i].pivot_j, M)) return 0;
    p[0] = M[12];
    p[1] = M[13];
    p[2] = M[14];
    return 1;
}
/* the turret AI's (+0x30, 2 at creation, 1 once hacked) of the turret on object obj, while the object
 * exists; -1 without a turret (the HUD's reticle, through the bone proxy's) */
int eagl_veh_turret_team(int obj) {
    for (int i = 0; i < g_nt; i++)
        if (g_t[i].obj == obj) return g_t[i].was_alive ? g_t[i].team : -1;
    return -1;
}
/* the turret AI's: its WeaponScoringEvent handler credits a kill to it */
int eagl_veh_hacker(int obj) {
    for (int i = 0; i < g_nt; i++)
        if (g_t[i].obj == obj) return g_t[i].hacker;
    return -1;
}
void eagl_veh_hack(int i) {
    if (i < 0 || i >= g_nt) return;
    Turret *t = &g_t[i];
    /* +0x30 = 1, +0x34 the player */
    t->team = 1;
    t->ag.team = 1;
    t->hacker = 0;
    t->has_target = 0;                   /* +0x20 */
    eagl_percept_s1_unregister(&t->sen); /* a new sensor for the team */
    eagl_percept_turret_sensor(&t->sen, t->fov, t->depth, t->team, &g_stagger);
    t->w.layer = 4;
    vehicle_log("turret %s: hacked: team 1, weapon layer 4", t->o ? t->o->name : "?");
}

/* the vehicle AI's to the composite's components: AIFireAllWeaponsWithTarget or, without a
 * target, AIFireAllWeapons (ControlledBy 0 and ready, FireMessage's forward shot, FireLimiting) */
void eagl_veh_fire_all(int obj, const float *target, float lift) {
    for (int i = 0; i < g_nh; i++) {
        HardPoint *p = &g_h[i];
        if (p->obj != obj) continue;
        if (target) {
            /* GERA departure: the bullets aim at the target's capsule centre; a thrown weapon
             * (the rockets: non-ProjectileBullet) keeps the original's aim point */
            float a[3] = { target[0], target[1], target[2] };
            if (p->w.t.ok ? p->w.t.proj : 1) a[2] += lift;
            hp_fire_at(p, a);
            continue;
        }
        if (p->controlled_by != 0 || !p->ready) continue;
        hp_fire_forward(p);
        if (p->cap) {
            timer_start(&p->lim_t, &p->lim_on, p->rate);
            p->ready = 0;
        }
    }
}
/* PostCreationInit (sent, the composite's set-up, when its definition has a VehicleAIComponent: payload
 * { +0 HitPoints, +4 DamageStateHPPercentage_float x HitPoints, +8 Inaccuracy, +0xc StartFireMissOffset,
 * +0x10 TimeTillPerfectAim } from that component's VehicleArchetype, to every component):
 * - a VehicleWeaponHardPointComponent: its weapon's Accuracy = Inaccuracy;
 * - a VehicleWeaponTurretComponent: the same, and its turret AI (+0x6c) +0x3c = StartFireMissOffset,
 *   +0x40 = StartFireMissOffset / TimeTillPerfectAim x 1/60 when TimeTillPerfectAim > 1e-5, else
 *   StartFireMissOffset.
 * The components' own Accuracy / StartFireMissOffset / TimeTillPerfectAim stay only on a composite without one (no
 * message). (1_40 DN_Helicopter: Inaccuracy 0 over its RPG hard points' Accuracy 25.) */
void eagl_veh_post_creation(int (*arch)(int obj, float *inacc, float *miss, float *ttpa)) {
    float in, so, tt;
    for (int i = 0; i < g_nh; i++) {
        HardPoint *p = &g_h[i];
        if (!arch(p->obj, &in, &so, &tt)) continue;
        vehicle_log("hard point %s: PostCreationInit Accuracy %.3f -> %.3f (the vehicle archetype's Inaccuracy)",
                    p->o ? p->o->name : "?", p->w.accuracy, in);
        p->w.accuracy = in;
    }
    for (int k = 0; k < g_nt; k++) {
        Turret *t = &g_t[k];
        if (!arch(t->obj, &in, &so, &tt)) continue;
        vehicle_log("turret %s: PostCreationInit Accuracy %.3f -> %.3f, miss %.2f -> %.2f, TimeTillPerfectAim %.2f",
                    t->o ? t->o->name : "?", t->w.accuracy, in, t->miss_start, so, tt);
        t->w.accuracy = in;
        t->miss_start = so;
        t->miss_decay = 9.999999747378752e-06f < tt ? (so / tt) * 0.016666668f : so;
    }
}
void eagl_veh_notify_start_firing(int obj) {
    for (int i = 0; i < g_nh; i++) {
        HardPoint *p = &g_h[i];
        if (p->obj != obj || !p->cap || p->burst == 0.0f) continue;
        timer_start(&p->lim_t, &p->lim_on, p->burst);
        p->ready = 0;
    }
}

/* the level's teardown: the turrets and vehicles (eagl_veh_reset), the host; every static of the level's as at the
 * process start (eagl_reset.h) */
#define EAGL_VEH_LEVEL_FREE_INIT(X) X(H) X(g_b) X(g_nt) X(g_t) X(g_h) X(g_nh) X(g_stagger)
#define EAGL_VEH_LEVEL_FREE_ZERO(X)
LEVEL_STATE(EAGL_VEH_LEVEL_FREE_INIT, EAGL_VEH_LEVEL_FREE_ZERO)
void eagl_veh_level_free(void) {
    eagl_veh_reset();
    level_state_reset();
}
