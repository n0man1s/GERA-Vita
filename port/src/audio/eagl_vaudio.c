/* The VehicleAudioComponent (see eagl_vaudio.h). Original GERA code. */
#include "audio/eagl_vaudio.h"
#include "core/eagl_reset.h"
#include "audio/snd_vehicle.h"
#include "core/step60.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
uint32_t eagl_crc32(const char *s);

/* the velocity tracker (comp +0x30): the mean of the last four steps' displacement x 59.94 / v-blanks */
typedef struct {
    uint8_t init;     /* +0 */
    float prev[3];    /* +0x10 */
    int n, ring;      /* +0x20 count (<= 4), +0x24 the next slot */
    float slot[4][3]; /* +0x30 .. +0x60 */
    float sum[3];     /* +0x70 */
} Trk;
static void trk_add(Trk *t, const float p[3], float dt) {
    if (!t->init) {
        t->n = 0;
        t->ring = 0;
        t->sum[0] = t->sum[1] = t->sum[2] = 0.0f;
        t->init = 1;
    } else if (0.0f < dt) {
        float *s = t->slot[t->ring];
        if (t->n < 4)
            t->n++;
        else
            for (int k = 0; k < 3; k++) t->sum[k] = t->sum[k] - s[k];
        for (int k = 0; k < 3; k++) s[k] = p[k] - t->prev[k];
        float sc = 59.9399986f / dt;
        for (int k = 0; k < 3; k++) s[k] = s[k] * sc;
        for (int k = 0; k < 3; k++) t->sum[k] = s[k] + t->sum[k];
        if (t->ring < 3)
            t->ring++;
        else
            t->ring = 0;
    }
    memcpy(t->prev, p, 12);
}
static void trk_vel(const Trk *t, float v[3]) {
    if (1 < t->n) {
        float f = 1.0f / (float)t->n;
        for (int k = 0; k < 3; k++) v[k] = t->sum[k] * f;
    } else if (0 < t->n)
        memcpy(v, t->sum, 12);
    else
        v[0] = v[1] = v[2] = 0.0f;
}

typedef struct {
    int obj;
    const BpdObject *c;
    uint32_t msg;    /* +0xd4: DestructionMessage's CRC, 0 none */
    int joint;       /* +0xcc: the PivotJoint's proxy, -1 none */
    uint8_t enabled; /* +0xe0: MovementSoundEnabled */
    int countdown;   /* +0xe4 */
    uint32_t h;      /* +0xe8: the vehicle sound (snd_vehicle.h) */
    Trk tr;          /* +0x30 */
    uint8_t live;    /* (GERA: the composite exists) */
    float acc;       /* (GERA, 60 fps) the update's 30 Hz gate (step60.h) */
} Vac;
static Vac *g_v;
static int g_n;
static EaglVaudioHost H;
static const Bpd *g_b;

static void vaudio_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void vaudio_log(const char *fmt, ...) {
    if (!H.log) return;
    char b[320];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    H.log(b);
}
/* the fields, as read them: a field the class lacks reads 0 / "" */
static uint8_t fbool(const BpdObject *o, const char *f) {
    const uint8_t *p = bpd_field(g_b, o, f);
    return p ? p[0] : 0;
}

/* the proxy's (row 3) and (row 2) */
static int joint_pos(const Vac *v, float pos[3], float up[3]) {
    float M[16];
    if (!H.joint_world || !H.joint_world(H.ctx, v->obj, v->joint, M)) return 0;
    if (pos) memcpy(pos, M + 12, 12);
    if (up) memcpy(up, M + 8, 12);
    return 1;
}

static void v_init(Vac *v) { /* and Init */
    v->msg = 0;
    v->joint = -1;
    v->enabled = 0;
    v->countdown = 0;
    v->h = 0;
    v->acc = 0.0f;
    memset(&v->tr, 0, sizeof v->tr);
    const char *dm = bpd_get_str(g_b, v->c, "DestructionMessage");
    if (dm[0]) v->msg = eagl_crc32(dm);
    const char *pj = bpd_get_str(g_b, v->c, "PivotJoint");
    if (pj[0] && eagl_crc32(pj)) { /* (crc 0: none) */
        v->joint = H.joint ? H.joint(H.ctx, v->obj, pj) : -1;
        if (v->joint >= 0) {
            v->enabled = fbool(v->c, "MovementSoundEnabled");
            v->countdown = 2;
        }
    }
}
static void v_gone(Vac *v) {
    if (v->h) snd_veh_stop(v->h);
    v->h = 0;
    v->live = 0;
}

void eagl_vaudio_reset(void) {
    for (int i = 0; i < g_n; i++)
        if (g_v[i].live) v_gone(&g_v[i]);
    free(g_v);
    g_v = NULL;
    g_n = 0;
}
int eagl_vaudio_load(const Bpd *b, const EaglVaudioHost *host) {
    eagl_vaudio_reset();
    H = *host;
    g_b = b;
    for (uint32_t i = 0; i < b->nobj; i++) {
        const BpdObject *c = &b->obj[i];
        if (strcmp(c->cls, "VehicleAudioComponent")) continue;
        const char *def = bpd_get_str(g_b, c, "ObjectDefBinding");
        for (uint32_t k = 0; k < b->nobj; k++) {
            const BpdObject *o = &b->obj[k];
            if ((strcmp(o->cls, "SkeletalCompositeObject") && strcmp(o->cls, "BasicDoor")) ||
                strcmp(bpd_get_str(g_b, o, "ChildType"), def))
                continue;
            int obj = H.obj_of_inst ? H.obj_of_inst(H.ctx, k) : -1;
            if (obj < 0) continue;
            Vac *n = realloc(g_v, (size_t)(g_n + 1) * sizeof(Vac));
            if (!n) continue;
            g_v = n;
            Vac *v = &g_v[g_n++];
            memset(v, 0, sizeof(*v));
            v->obj = obj;
            v->c = c;
            vaudio_log("vehicle audio %s (%s): %s, joint %s, movement sound %d, destruction message %s", o->name, def,
                       bpd_get_str(g_b, c, "VehicleType"), bpd_get_str(g_b, c, "PivotJoint"),
                       fbool(c, "MovementSoundEnabled"), bpd_get_str(g_b, c, "DestructionMessage"));
        }
    }
    return g_n;
}
int eagl_vaudio_has(int obj) {
    for (int i = 0; i < g_n; i++)
        if (g_v[i].obj == obj) return 1;
    return 0;
}

static void v_start(Vac *v, const float pos[3]) {
    SndVehParams p;
    snd_veh_params_init(&p);
    const BpdObject *c = v->c;
    snd_veh_set_type(&p, bpd_get_str(g_b, c, "VehicleType"));
    snd_veh_set_speed(&p, bpd_get_float(g_b, c, "SpeedFactor", 0.0f), bpd_get_float(g_b, c, "NominalSpeed", 0.0f));
    snd_veh_set_tilt(&p, bpd_get_float(g_b, c, "TiltFactor", 0.0f), bpd_get_float(g_b, c, "NominalTilt", 0.0f));
    snd_veh_set_doppler(&p, bpd_get_float(g_b, c, "DopplerFactor", 0.0f));
    snd_veh_set_idle(&p, bpd_get_float(g_b, c, "SoundTransitionTime", 0.0f),
                     bpd_get_float(g_b, c, "MaxIdleSpeed", 0.0f), bpd_get_float(g_b, c, "MinMoveSpeed", 0.0f));
    snd_veh_set_accel(&p, bpd_get_float(g_b, c, "MaxAccelThreshold", 0.0f),
                      bpd_get_float(g_b, c, "MinAccelThreshold", 0.0f));
    snd_veh_set_pos(&p, pos);
    float up[3], vel[3];
    joint_pos(v, NULL, up);
    snd_veh_set_dir(&p, up);
    trk_vel(&v->tr, vel);
    snd_veh_set_vel(&p, vel);
    v->h = snd_veh_create(&p);
    if (!v->h) v->enabled = 0;
}
static void v_update(Vac *v, const float pos[3]) {
    SndVehParams p;
    snd_veh_params_init(&p);
    snd_veh_set_pos(&p, pos);
    float up[3], vel[3];
    joint_pos(v, NULL, up);
    snd_veh_set_dir(&p, up);
    trk_vel(&v->tr, vel);
    snd_veh_set_vel(&p, vel);
    snd_veh_update(&p, v->h);
}
void eagl_vaudio_step(float vb, int player) {
    for (int i = 0; i < g_n; i++) {
        Vac *v = &g_v[i];
        int alive = H.alive && H.alive(H.ctx, v->obj);
        if (!alive) {
            if (v->live) v_gone(v);
            continue;
        }
        if (!v->live) {
            v->live = 1;
            v_init(v);
        } /* (made with the composite) */
        if (!v->enabled || !player) continue;
        float pos[3];
        if (v->joint < 0 || !joint_pos(v, pos, NULL)) { /* the proxy gone: the sound stopped, off */
            if (v->h) {
                snd_veh_stop(v->h);
                v->h = 0;
            }
            v->enabled = 0;
            continue;
        }
        /* (GERA, 60 fps) the velocity tracker's four samples, the start countdown (2 updates) and the vehicle sound's
         * update (its crossfade adds 2 / 59.94 s an update; its acceleration check compares one update's
         * speed change) all count updates: once per update of the original, through the 30 Hz gate with the
         * v-blanks summed (step60.h); every frame at 30 fps, as before */
        float g = step_gate(&v->acc, vb);
        if (g < 0.0f) continue;
        trk_add(&v->tr, pos, g);
        if (v->h) {
            v_update(v, pos);
            continue;
        }
        if (0 < v->countdown && --v->countdown == 0) v_start(v, pos);
    }
}
int eagl_vaudio_message(int obj, uint32_t crc) { /* on the DestructionMessage */
    int took = 0;
    for (int i = 0; i < g_n; i++) {
        Vac *v = &g_v[i];
        if (v->obj != obj || !v->live || !v->msg || v->msg != crc) continue;
        took = 1;
        if (v->h) {
            snd_veh_stop(v->h);
            v->h = 0;
            v->enabled = 0;
        }
        char nm[268];
        snprintf(nm, sizeof nm, "Veh_%s_Destroy", bpd_get_str(g_b, v->c, "VehicleType"));
        float pos[3];
        int at = v->joint >= 0 && joint_pos(v, pos, NULL);
        vaudio_log("vehicle audio: %s on object %d: %s%s", bpd_get_str(g_b, v->c, "DestructionMessage"), obj, nm,
                   at ? "" : " (2D)");
        if (H.sound) H.sound(H.ctx, eagl_crc32(nm), at ? pos : NULL);
    }
    return took;
}
#ifdef SND_VEH_TEST
int eagl_vaudio_debug(int i, int *en, int *cd, uint32_t *h) {
    if (i >= g_n) return 0;
    *en = g_v[i].enabled;
    *cd = g_v[i].countdown;
    *h = g_v[i].h;
    return 1;
}
#endif

/* the level's teardown: VehicleAudioComponent (eagl_vaudio_reset), the host; every static of the level's as at the
 * process start (eagl_reset.h) */
#define EAGL_VAUDIO_LEVEL_FREE_INIT(X) X(g_b) X(H) X(g_n) X(g_v)
#define EAGL_VAUDIO_LEVEL_FREE_ZERO(X)
LEVEL_STATE(EAGL_VAUDIO_LEVEL_FREE_INIT, EAGL_VAUDIO_LEVEL_FREE_ZERO)
void eagl_vaudio_level_free(void) {
    eagl_vaudio_reset();
    level_state_reset();
}
