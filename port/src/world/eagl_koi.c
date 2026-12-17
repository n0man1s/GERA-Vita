/* KillOnImpactComponent (see eagl_koi.h). Original GERA code. */
#include "world/eagl_koi.h"
#include "core/eagl_reset.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

typedef struct { /* the definition */
    const BpdObject *c;
    uint32_t binding, start, end; /* +4, +8, +0xc */
    /* AttachJoint's CRC (at each contact; constant) */
    uint32_t joint;
    uint8_t on; /* +0x14 */
} KoiDef;
typedef struct {
    int obj;
    int def;
    const BpdObject *o;
} Koi; /* the instance: +0x4c the composite, +0x48 */
static KoiDef *g_d;
static int g_nd;
static Koi *g_k;
static int g_nk;
static EaglKoiHost H;
static const Bpd *g_b;

static void koi_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void koi_log(const char *fmt, ...) {
    if (!H.log) return;
    char b[320];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    H.log(b);
}
/* a missing field reads "" */
static int fbool(const BpdObject *o, const char *f) { /* the int != 0, a missing field false */
    return bpd_get_int(g_b, o, f, 0) != 0;
}

void eagl_koi_reset(void) {
    free(g_d);
    g_d = NULL;
    g_nd = 0;
    free(g_k);
    g_k = NULL;
    g_nk = 0;
}
int eagl_koi_load(const Bpd *b, const EaglKoiHost *host) {
    eagl_koi_reset();
    H = *host;
    g_b = b;
    for (uint32_t i = 0; i < b->nobj; i++) { /* per object of the class, in .bpd order */
        const BpdObject *c = &b->obj[i];
        if (strcmp(c->cls, "KillOnImpactComponent")) continue;
        KoiDef *nd = realloc(g_d, (size_t)(g_nd + 1) * sizeof(KoiDef));
        if (!nd) continue;
        g_d = nd;
        KoiDef *d = &g_d[g_nd++];
        d->c = c;
        d->binding = eagl_crc32_or0(bpd_get_str(g_b, c, "ObjectDefBinding"));
        d->start = eagl_crc32_or0(bpd_get_str(g_b, c, "StartKillPlayerOnContactMsg"));
        d->end = eagl_crc32_or0(bpd_get_str(g_b, c, "EndKillPlayerOnContactMsg"));
        d->joint = eagl_crc32_or0(bpd_get_str(g_b, c, "AttachJoint"));
        d->on = (uint8_t)fbool(c, "StartKillOnContact");
    }
    /* the composites (SCO: each definition on it, multimap order; GERA: the
     * definitions in .bpd order, as the original inserts equal keys after the ones before) */
    for (uint32_t k = 0; k < b->nobj; k++) {
        const BpdObject *o = &b->obj[k];
        if (strcmp(o->cls, "SkeletalCompositeObject") && strcmp(o->cls, "BasicDoor")) continue;
        uint32_t ct = eagl_crc32_or0(bpd_get_str(g_b, o, "ChildType"));
        if (!ct) continue;
        int obj = -2;
        for (int d = 0; d < g_nd; d++) {
            if (g_d[d].binding != ct) continue;
            if (obj == -2) obj = H.obj_of_inst ? H.obj_of_inst(H.ctx, k) : -1;
            if (obj < 0) break;
            Koi *nk = realloc(g_k, (size_t)(g_nk + 1) * sizeof(Koi));
            if (!nk) break;
            g_k = nk;
            g_k[g_nk].obj = obj;
            g_k[g_nk].def = d;
            g_k[g_nk].o = o;
            g_nk++;
            koi_log("kill-on-impact component %s on %s: AttachJoint '%s', start '%s', end '%s', %s", g_d[d].c->name,
                    o->name, bpd_get_str(g_b, g_d[d].c, "AttachJoint"),
                    bpd_get_str(g_b, g_d[d].c, "StartKillPlayerOnContactMsg"),
                    bpd_get_str(g_b, g_d[d].c, "EndKillPlayerOnContactMsg"), g_d[d].on ? "armed" : "not armed");
        }
    }
    koi_log("kill-on-impact components: %d definitions, %d composites", g_nd, g_nk);
    return g_nk;
}
int eagl_koi_has(int obj) {
    for (int i = 0; i < g_nk; i++)
        if (g_k[i].obj == obj) return 1;
    return 0;
}

static void set_on(int d, int on, const char *why, const BpdObject *o) {
    if (g_d[d].on != (uint8_t)on)
        koi_log("kill-on-impact %s: %s (%s, from %s)", g_d[d].c->name, on ? "armed" : "disarmed", why, o->name);
    g_d[d].on = (uint8_t)on;
}
/* the instance's user messages (skips a CRC of 0; the end one, registered second, wins when both name
 * the same message); every instance alive takes them, as bus listeners */
int eagl_koi_user(uint32_t m) {
    int hit = 0;
    if (!m) return 0;
    for (int i = 0; i < g_nk; i++) {
        if (H.alive && !H.alive(H.ctx, g_k[i].obj)) continue; /* (made and destroyed with its composite) */
        const KoiDef *d = &g_d[g_k[i].def];
        if (m == d->end) {
            set_on(g_k[i].def, 0, "EndKillPlayerOnContactMsg", g_k[i].o);
            hit = 1;
        } else if (m == d->start) {
            set_on(g_k[i].def, 1, "StartKillPlayerOnContactMsg", g_k[i].o);
            hit = 1;
        }
    }
    return hit;
}
void eagl_koi_event(int obj, int on) { /* telegram 0x79 / 0x7a */
    for (int i = 0; i < g_nk; i++)
        if (g_k[i].obj == obj)
            set_on(g_k[i].def, on, on ? "animation event 0xcb2f" : "animation event 0xcb30", g_k[i].o);
}
/* gate: +0x14 set, and AttachJoint "" or the contact's bone (record +0xc) */
int eagl_koi_contact(int hk, const char **name) {
    if (!g_nk || !H.part) return 0;
    int obj = -1;
    uint32_t bone = 0;
    for (int i = 0; i < g_nk && obj < 0; i++)
        if (H.part(H.ctx, g_k[i].obj, hk, &bone)) obj = g_k[i].obj;
    if (obj < 0) return 0;
    int n = 0;
    for (int i = 0; i < g_nk; i++) { /* the composite's components (+0x198) */
        if (g_k[i].obj != obj) continue;
        const KoiDef *d = &g_d[g_k[i].def];
        if (!d->on) continue;
        if (d->joint && bone != d->joint) continue;
        n++;
        if (name) *name = g_k[i].o->name;
    }
    return n;
}
uint32_t eagl_koi_joint(int obj) {
    for (int i = 0; i < g_nk; i++)
        if (g_k[i].obj == obj) return g_d[g_k[i].def].joint;
    return 0;
}
int eagl_koi_armed(int obj) {
    for (int i = 0; i < g_nk; i++)
        if (g_k[i].obj == obj) return g_d[g_k[i].def].on;
    return 0;
}
void eagl_koi_describe(void (*log)(const char *line)) {
    char b[256];
    for (int i = 0; i < g_nk; i++) {
        snprintf(b, sizeof(b), "kill-on-impact %s on %s: %s", g_d[g_k[i].def].c->name, g_k[i].o->name,
                 g_d[g_k[i].def].on ? "armed" : "not armed");
        log(b);
    }
}

/* the level's teardown: KillOnImpactComponent (eagl_koi_reset), the host; every static of the level's as at the process
 * start (eagl_reset.h) */
#define EAGL_KOI_LEVEL_FREE_INIT(X) X(g_nd) X(g_d) X(g_nk) X(g_k) X(H) X(g_b)
#define EAGL_KOI_LEVEL_FREE_ZERO(X)
LEVEL_STATE(EAGL_KOI_LEVEL_FREE_INIT, EAGL_KOI_LEVEL_FREE_ZERO)
void eagl_koi_level_free(void) {
    eagl_koi_reset();
    level_state_reset();
}
