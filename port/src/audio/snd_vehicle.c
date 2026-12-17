/* vehicle sounds (see snd_vehicle.h). Original GERA code. The float
 * steps follow the executable's (SSE single precision unless noted; x87 steps run at the game's 53-bit precision). */
#include "audio/snd_vehicle.h"
#include "core/eagl_reset.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
uint32_t eagl_crc32(const char *s);

#define NREC 64 /* on the list */

typedef struct {
    int used;
    SndVehParams p; /* the request's copy: the record's +0x10 */
    /* +0x20 / +0x24: the listener's azimuth and distance */
    int az;
    float dist;
    int state;               /* +0x38: 0 waiting, 1 a loop, 2 a crossfade */
    int loop;                /* +0x3c: 0 Idle_LP, 1 Move_LP */
    int acc;                 /* +0x40: 0, 1 accelerating, 2 decelerating */
    float speed, prev;       /* +0xc0 |velocity|, +0xc4 the previous update's */
    int lis;                 /* +0xc8: the listener (a player) */
    uint8_t pitch_done;      /* +0xcc: ran this step */
    float pitch;             /* +0xd0: the pitch factor 0 .. 2 */
    float xt;                /* +0xd4: the crossfade's seconds */
    float bp, obp, bv, obv;  /* +0xd8 / +0xdc the loops' mean pitch, +0xe0 / +0xe4 their mean volume */
    uint32_t cur, old, shot; /* +0xe8 the loop, +0xec the loop fading out, +0xf0 the one-shot */
    uint32_t handle;         /* +0xf4 */
} Rec;
static Rec g_rec[NREC];
/* the x86's truncation: NaN and out of range give 0x80000000 */
static int trunc_x86(float f) {
    return f == f && f > -2147483648.0f && f < 2147483648.0f ? (int)f : (int)0x80000000u;
}
static uint32_t g_next = 1;
static struct {
    int on;
    float pos[3], R[2][3], disp[3];
} L;
static const char *const SFX[4] = { "Idle_LP", "Move_LP", "Move_Accel", "Move_Decel" };

/* ---- the request */
void snd_veh_params_init(SndVehParams *p) {
    memset(p, 0, sizeof(*p));
    p->dir[2] = 1.0f;
}
void snd_veh_set_type(SndVehParams *p, const char *t) {
    p->type[31] = 0;
    strncpy(p->type, t ? t : "", 31);
}
void snd_veh_set_speed(SndVehParams *p, float f, float nom) {
    if (0.0f < f && nom < 9.99999974737875e-05f) nom = 1.0f;
    p->speed_f = f;
    p->nom_speed = nom;
}
void snd_veh_set_tilt(SndVehParams *p, float f, float nom) {
    if (0.0f < f) {
        if (nom < 0.0f)
            nom = 0.0f;
        else if (180.0f < nom)
            nom = 180.0f;
    }
    p->tilt_f = f;
    p->nom_tilt = nom;
}
void snd_veh_set_doppler(SndVehParams *p, float f) {
    p->doppler = f;
}
void snd_veh_set_idle(SndVehParams *p, float trans, float max_idle, float min_move) {
    if (max_idle < 0.0f) max_idle = 0.0f;
    if (max_idle < min_move) min_move = max_idle;
    p->trans_t = trans;
    p->max_idle = max_idle;
    p->min_move = min_move;
}
void snd_veh_set_accel(SndVehParams *p, float max_acc, float min_acc) {
    if (min_acc < 0.0f) min_acc = 0.0f;
    if (max_acc < min_acc) max_acc = min_acc;
    p->max_acc = max_acc;
    p->min_acc = min_acc;
}
void snd_veh_set_pos(SndVehParams *p, const float v[3]) {
    memcpy(p->pos, v, 12);
    p->flags |= 1;
}
void snd_veh_set_dir(SndVehParams *p, const float v[3]) {
    float s = (v[0] * v[0] + v[1] * v[1]) + v[2] * v[2];
    if (9.99999974737875e-05f > s) return; /* (no flag) */
    memcpy(p->dir, v, 12);
    if (0.998000026f > s || s > 1.00100005f) {
        double inv = 1.0 / sqrt((double)s);    /* x87 */
        for (int k = 0; k < 3; k++) p->dir[k] = (float)(inv * (double)p->dir[k]);
    }
    p->flags |= 2;
}
void snd_veh_set_vel(SndVehParams *p, const float v[3]) {
    memcpy(p->vel, v, 12);
    p->flags |= 4;
}

/* ---- the listener */
void snd_veh_listener(int on, const float pos[3], float yaw, const float disp[3]) {
    L.on = on;
    if (!on) return;
    memcpy(L.pos, pos, 12);
    memcpy(L.disp, disp, 12);
    float y = yaw * (float)M_PI / 180.0f, cy = cosf(y), sy = sinf(y); /* (eagl_char.c's pl_node_frame) */
    L.R[0][0] = cy;
    L.R[0][1] = sy;
    L.R[0][2] = 0.0f;
    L.R[1][0] = -sy;
    L.R[1][1] = cy;
    L.R[1][2] = 0.0f;
}
static int azimuth16(const float pos[3]) {
    float dx = pos[0] - L.pos[0], dy = pos[1] - L.pos[1], dz = pos[2] - L.pos[2];
    float x = (L.R[0][2] * dz + L.R[0][1] * dy) + L.R[0][0] * dx,
          y = (L.R[1][2] * dz + L.R[1][1] * dy) + L.R[1][0] * dx;
    int az = 0;
    if (9.99999974737875e-05f < x * x + y * y)
        az = (int16_t)(int64_t)(atan2((double)x, (double)y) * (double)0.15915493667125702f * 65536.0);
    return az & 0xffff;
}
static int in_range(const Rec *r) { /* within 300 m (x87) */
    if (!r->lis) return 0;
    double dx = (double)L.pos[0] - r->p.pos[0], dy = (double)L.pos[1] - r->p.pos[1],
           dz = (double)L.pos[2] - r->p.pos[2];
    return (dz * dz + dy * dy) + dx * dx < 90000.0;
}

/* ----: the listener's azimuth and distance, and the pitch factor (once per step, +0xcc) */
static void pitch_model(Rec *r) {
    if (r->pitch_done) return;
    const SndVehParams *p = &r->p;
    r->az = azimuth16(p->pos);
    double ex = (double)p->pos[0] - L.pos[0], ey = (double)p->pos[1] - L.pos[1], ez = (double)p->pos[2] - L.pos[2];
    r->dist = (float)sqrt((ex * ex + ey * ey) + ez * ez);
    float pitch = 1.0f, ratio = 0.0f;
    if (p->speed_f > 0.0f) {
        ratio = r->speed / p->nom_speed;
        pitch = (ratio - 1.0f) * p->speed_f + 1.0f;
    }
    if (p->tilt_f > 0.0f) { /* the up axis's angle from the vertical, 0 .. 1 */
        double x = (double)fabsf(p->dir[2]);
        float t = (float)(atan2(sqrt((1.0 + x) * (1.0 - x)), x) * (double)0.636619747f); /* acos */
        float f = 1.0f - ratio;
        if (0.0f > f) f = 0.0f;
        pitch = ((t - p->nom_tilt * 0.00555555569f) * p->tilt_f) * f + pitch;
    }
    if (p->doppler > 0.0f) { /* the listener's step at 29.97 Hz */
        float k = 59.9399986f * 0.5f, w[3], d[3];
        for (int c = 0; c < 3; c++) w[c] = p->vel[c] + L.disp[c] * k;
        for (int c = 0; c < 3; c++) d[c] = L.pos[c] - p->pos[c];
        double ll = ((double)d[0] * d[0] + (double)d[1] * d[1]) + (double)d[2] * d[2];
        double lr = sqrt(ll);
        if (lr != 0.0 || lr != lr) {
            float inv = 1.0f / (float)lr;
            d[0] *= inv;
            d[1] *= inv;
            d[2] *= inv;
        }
        float dot = ((d[0] * w[0] + d[1] * w[1]) + d[2] * w[2]) * p->doppler;
        pitch = pitch / (344.0f - dot) * 344.0f;
    }
    if (0.0f > pitch)
        pitch = 0.0f;
    else if (pitch > 2.0f)
        pitch = 2.0f;
    r->pitch = pitch;
    r->pitch_done = 1;
}

/* "Veh_<type>_<sfx>" chosen (the zone suffix only for +0x80bc > 0: never) */
static int choose(const Rec *r, int sfx, SndVehPick *pk) {
    char nm[256];
    snprintf(nm, sizeof nm, "Veh_%s_%s", r->p.type, SFX[sfx]);
    return snd_vehi_choose(eagl_crc32(nm), pk, 32);
}
/* a loop at fade x the records' mean volume, the pitch factor x their mean pitch; *bp / *bv the means */
static uint32_t loop_start(Rec *r, int sfx, float fade, float *bp, float *bv) {
    SndVehPick pk[32];
    int n = choose(r, sfx, pk);
    if (n <= 0) return 0;
    pitch_model(r);
    int ps = 0;
    float vs = 0.0f;
    for (int i = 0; i < n; i++) {
        ps += pk[i].pitch;
        vs = pk[i].vol + vs;
    } /* (+0x18) */
    int pa = ps / n;
    float va = vs / (float)n, fpa = (float)pa;
    float vol = va * fade;
    int pitch = trunc_x86(r->pitch * fpa);
    uint32_t h = snd_vehi_start(pk, n, 1, pitch, vol, r->az, r->dist);
    if (h) {
        *bp = fpa;
        *bv = va;
    }
    return h;
}
static uint32_t shot_start(Rec *r, int sfx) { /* the records' own volume and pitch */
    SndVehPick pk[32];
    int n = choose(r, sfx, pk);
    if (n <= 0) return 0;
    pitch_model(r);
    return snd_vehi_start(pk, n, 0, 0, 0.0f, r->az, r->dist);
}
static void loop_update(Rec *r, uint32_t h, float fade, float bp, float bv) {
    pitch_model(r);
    int pitch = trunc_x86(r->pitch * bp);
    snd_vehi_set(h, 1, pitch, fade * bv, r->az, r->dist);
}
static void shot_update(Rec *r, uint32_t h) {
    pitch_model(r);
    snd_vehi_set(h, 0, 0, 0.0f, r->az, r->dist);
}
static void stop(uint32_t *h) {
    if (*h) snd_vehi_stop(*h);
    *h = 0;
}

static void accel(Rec *r) {
    float d = r->speed - r->prev;
    if (r->acc == 1) {
        if (!(r->p.min_acc < d)) r->acc = 0;
    } else if (r->acc == 2) {
        if (!(d < 0.0f - r->p.min_acc)) r->acc = 0;
    }
    if (r->acc != 0) return;
    if (r->p.max_acc <= d && d != r->p.max_acc) {
        if (r->state != 0) r->shot = shot_start(r, 2);
        r->acc = 1;
    } else if (d < 0.0f - r->p.max_acc) {
        if (r->state != 0) r->shot = shot_start(r, 3);
        r->acc = 2;
    }
}
static void transition(Rec *r, int loop) {
    r->loop = loop;
    float fade;
    if (r->p.trans_t > 0.0f) {
        r->state = 2;
        r->xt = 0.0f;
        r->obp = r->bp;
        r->obv = r->bv;
        r->old = r->cur;
        fade = 0.0f;
    } else {
        if (r->cur) snd_vehi_stop(r->cur);
        fade = 1.0f;
    }
    r->cur = loop_start(r, r->loop, fade, &r->bp, &r->bv);
}
static void state0(Rec *r) {
    if (!in_range(r)) return;
    r->loop = r->p.max_idle < r->speed;
    r->cur = loop_start(r, r->loop, 1.0f, &r->bp, &r->bv);
    r->state = 1;
}
static void state1(Rec *r) {
    if (!in_range(r)) {
        stop(&r->cur);
        stop(&r->shot);
        r->state = 0;
        return;
    }
    if (r->cur) loop_update(r, r->cur, 1.0f, r->bp, r->bv);
    if (r->shot) shot_update(r, r->shot);
    if (r->loop == 0) {
        if (r->p.max_idle <= r->speed && r->speed != r->p.max_idle) transition(r, 1);
    } else if (r->loop == 1 && r->speed <= r->p.min_move)
        transition(r, 0);
}
static void state2(Rec *r) {
    if (!in_range(r)) {
        stop(&r->cur);
        stop(&r->old);
        stop(&r->shot);
        r->state = 0;
        return;
    }
    float t = 2.0f / 59.9399986f + r->xt; /* one 30 Hz update */
    r->xt = t;
    if (r->p.trans_t <= t) {
        if (r->cur) loop_update(r, r->cur, 1.0f, r->bp, r->bv);
        stop(&r->old);
        r->state = 1;
    } else {
        float f = t / r->p.trans_t;
        if (r->cur) loop_update(r, r->cur, f, r->bp, r->bv);
        if (r->old) loop_update(r, r->old, 1.0f - f, r->obp, r->obv);
    }
    if (r->shot) shot_update(r, r->shot);
}
static void step(Rec *r) {
    /* the stop callback (an instance that ended clears its slot; SndLib's frame runs before this update) */
    if (r->cur && !snd_vehi_playing(r->cur)) r->cur = 0;
    if (r->old && !snd_vehi_playing(r->old)) r->old = 0;
    if (r->shot && !snd_vehi_playing(r->shot)) r->shot = 0;
    r->lis = L.on;
    r->pitch_done = 0;
    accel(r);
    switch (r->state) {
        case 0: state0(r); break;
        case 1: state1(r); break;
        case 2: state2(r); break;
    }
}

/* ---- the list */
static Rec *rec_of(uint32_t h) {
    if (!h) return NULL;
    for (int i = 0; i < NREC; i++)
        if (g_rec[i].used && g_rec[i].handle == h) return &g_rec[i];
    return NULL;
}
uint32_t snd_veh_create(SndVehParams *p) {
    if (!p->type[0]) return 0;
    Rec *r = NULL;
    for (int i = 0; i < NREC && !r; i++)
        if (!g_rec[i].used) r = &g_rec[i];
    if (!r) return 0; /* (the original's pool of 64 has no check) */
    memset(r, 0, sizeof(*r));
    r->used = 1;
    r->p = *p;
    float s = (p->vel[0] * p->vel[0] + p->vel[1] * p->vel[1]) + p->vel[2] * p->vel[2];
    r->speed = (float)sqrt((double)s);
    r->handle = g_next++;
    return r->handle;
}
int snd_veh_update(SndVehParams *p, uint32_t h) {
    Rec *r = rec_of(h);
    if (!r) {
        p->flags = 0;
        return 1;
    }
    if (p->flags & 1) memcpy(r->p.pos, p->pos, 12);
    if (p->flags & 2) memcpy(r->p.dir, p->dir, 12);
    r->prev = r->speed;
    if (p->flags & 4) {
        memcpy(r->p.vel, p->vel, 12);
        const float *v = r->p.vel;
        r->speed = (float)sqrt(((double)v[0] * v[0] + (double)v[1] * v[1]) + (double)v[2] * v[2]); /* x87 */
    }
    step(r);
    p->flags = 0;
    return 0;
}
int snd_veh_stop(uint32_t h) {
    Rec *r = rec_of(h);
    if (!r) return 1;
    if (r->cur) snd_vehi_stop(r->cur);
    if (r->old) snd_vehi_stop(r->old);
    if (r->shot) snd_vehi_stop(r->shot);
    r->used = 0;
    return 0;
}
void snd_veh_reset(void) {
    memset(g_rec, 0, sizeof g_rec);
    g_next = 1;
}

#ifdef SND_VEH_TEST
/* (the differential test) */
int snd_veh_debug(uint32_t h, int *iv, float *fv) {
    Rec *r = rec_of(h);
    if (!r) return 0;
    iv[0] = r->state;
    iv[1] = r->loop;
    iv[2] = r->acc;
    iv[3] = (int)r->cur;
    iv[4] = (int)r->old;
    iv[5] = (int)r->shot;
    fv[0] = r->speed;
    fv[1] = r->prev;
    fv[2] = r->pitch;
    fv[3] = r->xt;
    fv[4] = r->bp;
    fv[5] = r->obp;
    fv[6] = r->bv;
    fv[7] = r->obv;
    return 1;
}
void snd_veh_frame(float yaw, float *R9) {
    float d[3] = { 0, 0, 0 }, p[3] = { 0, 0, 0 };
    snd_veh_listener(1, p, yaw, d);
    for (int i = 0; i < 6; i++) R9[i] = L.R[i / 3][i % 3];
}
#endif

/* the level's teardown: the vehicle sounds (snd_veh_reset) and their host; every static of the level's as at the
 * process start (eagl_reset.h) */
#define SND_VEH_LEVEL_FREE_INIT(X) X(L) X(g_rec) X(g_next)
#define SND_VEH_LEVEL_FREE_ZERO(X)
LEVEL_STATE(SND_VEH_LEVEL_FREE_INIT, SND_VEH_LEVEL_FREE_ZERO)
void snd_veh_level_free(void) {
    snd_veh_reset();
    level_state_reset();
}
