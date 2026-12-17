/* SpinComponent (see eagl_spin.h). Original GERA code. */
#include "world/eagl_spin.h"
#include "core/eagl_reset.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

typedef struct {
    int obj;
    const BpdObject *c, *o;
    int joint;     /* +0x38 +0x10: SpinJoint's index (-1 not found) */
    float rate;    /* +0x38 +0x14 (radians per second) */
    float angle;   /* +0x38 +0x18 */
    float axis[3]; /* +0x38 +0x20 */
    uint8_t live;  /* (GERA: the composite exists and the component was made) */
    uint32_t life; /* (GERA: the composite's eagl_objects_lives when made) */
} Spin;
static Spin *g_s;
static int g_n;
static EaglSpinHost H;
static const Bpd *g_b;

static void spin_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void spin_log(const char *fmt, ...) {
    if (!H.log) return;
    char b[320];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    H.log(b);
}

int eagl_spin_load(const Bpd *b, const EaglSpinHost *host) {
    eagl_spin_reset();
    H = *host;
    g_b = b;
    for (uint32_t i = 0; i < b->nobj; i++) {
        const BpdObject *c = &b->obj[i];
        if (strcmp(c->cls, "SpinComponent")) continue;
        const char *def = bpd_get_str(g_b, c, "ObjectDefBinding"); /* +4 = its CRC */
        for (uint32_t k = 0; k < b->nobj; k++) {
            const BpdObject *o = &b->obj[k];
            if (strcmp(o->cls, "SkeletalCompositeObject") || strcmp(bpd_get_str(g_b, o, "ChildType"), def)) continue;
            int obj = H.obj_of_inst ? H.obj_of_inst(H.ctx, k) : -1;
            if (obj < 0) continue;
            Spin *n = realloc(g_s, (size_t)(g_n + 1) * sizeof(Spin));
            if (!n) continue;
            g_s = n;
            Spin *s = &g_s[g_n++];
            memset(s, 0, sizeof(*s));
            s->obj = obj;
            s->c = c;
            s->o = o;
            s->joint = -1;
            spin_log("spin component %s on %s (%s)", c->name, o->name, def);
        }
    }
    spin_log("spin components: %d", g_n);
    return g_n;
}
void eagl_spin_reset(void) {
    free(g_s);
    g_s = NULL;
    g_n = 0;
}

static void make(Spin *s) { /* then -> Enter */
    const BpdObject *c = s->c;
    /* angle +0x18 = 0, axis (0, 1, 0); below sets the rest */
    s->angle = 0.0f;
    const char *jn = bpd_get_str(g_b, c, "SpinJoint");
    /* the rate: x (pi/180 as a float) in double, rounded to float; SpinDirection 0 -> x -1.0 */
    float rate = (float)((double)bpd_get_float(g_b, c, "DegreesPerSecond", 0.0f) * (double)0.01745329238474369f);
    if (bpd_get_int(g_b, c, "SpinDirection", 0) == 0) rate = rate * -1.0f;
    int axis = bpd_get_int(g_b, c, "SpinAxis", 0);
    spin_log("SpinComponent %s attempting to bind to joint %s", c->name, jn);
    s->joint = H.joint ? H.joint(H.ctx, s->obj, jn) : -1;                     /* -1 when not found */
    s->rate = rate;                                                           /* +0x14 */
    s->axis[0] = s->axis[1] = s->axis[2] = 0.0f;                              /* +0x20: zeroed, then 1 on the axis */
    if (axis == 0)
        s->axis[0] = 1.0f;
    else if (axis == 1)
        s->axis[1] = 1.0f;
    else if (axis == 2)
        s->axis[2] = 1.0f;
    s->live = 1;
    /* the proxy's */
    int n = (H.nocoll && s->joint >= 0) ? H.nocoll(H.ctx, s->obj, s->joint) : 0;
    spin_log("spin %s on %s: joint %s (%d), %.4f rad/s about %c%s", c->name, s->o->name, jn, s->joint, s->rate,
             axis == 0   ? 'x'
             : axis == 1 ? 'y'
             : axis == 2 ? 'z'
                         : '-',
             n ? ", its part out of the world (0xff)" : "");
}
void eagl_spin_step(void) {
    for (int i = 0; i < g_n; i++) {
        Spin *s = &g_s[i];
        int alive = !H.alive || H.alive(H.ctx, s->obj);
        if (!alive) {
            s->live = 0;
            continue;
        }
        uint32_t life = H.lives ? H.lives(H.ctx, s->obj) : 0;
        /* (a composite re-made between two steps too) */
        if (!s->live || s->life != life) {
            s->life = life;
            make(s);
        }
    }
}
/* (the controller's evaluate) on one rate / angle / axis; q the joint's new local rotation */
void eagl_spin_eval_raw(float rate, float *angle, const float axis[3], float dt, float q[4]) {
    const float TWO_PI = 6.2831854820251465f; /* -2pi */
    float a = rate * dt + *angle;             /* (single) */
    *angle = a;
    if (a > TWO_PI) {
        do a = a - TWO_PI;
        while (a > TWO_PI);
        *angle = a;
    }
    if (-TWO_PI > *angle) {
        a = *angle;
        do a = a + TWO_PI;
        while (-TWO_PI > a);
        *angle = a;
    }
    double h = (double)*angle * (double)0.5f;                 /* (double) */
    float c = (float)cos(h), sn = (float)sin(h);              /* rounded to float */
    float w = c > 1.0f ? 1.0f : c, s = sn > 1.0f ? 1.0f : sn; /* (1.0 above it) */
    float x = axis[0] * s, y = axis[1] * s, z = axis[2] * s;
    /* x87 length (((x x + y y) + z z) + w w), 1 / it, each x that */
    double l = (double)x * x + (double)y * y;
    l += (double)z * z;
    l += (double)w * w;
    double inv = 1.0 / sqrt(l);
    q[0] = (float)(inv * x);
    q[1] = (float)(inv * y);
    q[2] = (float)(inv * z);
    q[3] = (float)(inv * w);
}
int eagl_spin_pose(int obj, EaglJointPose *pose, float dt) {
    int any = 0;
    for (int i = 0; i < g_n; i++) {
        Spin *s = &g_s[i];
        if (s->obj != obj || !s->live) continue;
        float q[4];
        eagl_spin_eval_raw(s->rate, &s->angle, s->axis, dt, q);
        /* (the original writes pose[-1]: a joint not in the skeleton; none in the data) */
        if (s->joint < 0) continue;
        memcpy(pose[s->joint].q, q, 16);
        any = 1;
    }
    return any;
}

/* the level's teardown: SpinComponent (eagl_spin_reset), the host; every static of the level's as at the process start
 * (eagl_reset.h) */
#define EAGL_SPIN_LEVEL_FREE_INIT(X) X(g_b) X(H) X(g_s) X(g_n)
#define EAGL_SPIN_LEVEL_FREE_ZERO(X)
LEVEL_STATE(EAGL_SPIN_LEVEL_FREE_INIT, EAGL_SPIN_LEVEL_FREE_ZERO)
void eagl_spin_level_free(void) {
    eagl_spin_reset();
    level_state_reset();
}
