/* The composites' ImpactComponent (see eagl_impc.h). Original GERA code. */
#include "world/eagl_impc.h"
#include "core/eagl_reset.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int obj;
    uint32_t particles, sound;
} Impc;
static Impc *g_i;
static int g_n;
static EaglImpcHost H;
static uint32_t g_none; /* crc("none"), made once */

void eagl_impc_reset(void) {
    free(g_i);
    g_i = NULL;
    g_n = 0;
}
int eagl_impc_load(const Bpd *b, const EaglImpcHost *host) {
    eagl_impc_reset();
    H = *host;
    g_none = eagl_crc32("none");
    for (uint32_t i = 0; i < b->nobj; i++) {
        const BpdObject *c = &b->obj[i];
        if (strcmp(c->cls, "ImpactComponent")) continue;
        const char *def = bpd_get_str(b, c, "ObjectDefBinding");
        for (uint32_t k = 0; k < b->nobj; k++) {
            const BpdObject *o = &b->obj[k];
            if ((strcmp(o->cls, "SkeletalCompositeObject") && strcmp(o->cls, "BasicDoor")) ||
                strcmp(bpd_get_str(b, o, "ChildType"), def))
                continue;
            int obj = H.obj_of_inst ? H.obj_of_inst(H.ctx, k) : -1;
            if (obj < 0) continue;
            Impc *n = realloc(g_i, (size_t)(g_n + 1) * sizeof(Impc));
            if (!n) continue;
            g_i = n;
            Impc *m = &g_i[g_n++];
            m->obj = obj;
            m->particles = (uint32_t)bpd_get_int(b, c, "ImpactParticles", 0);
            m->sound = (uint32_t)bpd_get_int(b, c, "Sound", 0);
        }
    }
    if (H.log) {
        char t[96];
        snprintf(t, sizeof t, "impact components: %d composites", g_n);
        H.log(t);
    }
    return g_n;
}
static const Impc *impc_of(int obj) {
    for (int i = 0; i < g_n; i++)
        if (g_i[i].obj == obj) return &g_i[i];
    return NULL;
}
int eagl_impc_has(int obj) {
    return impc_of(obj) != NULL;
}

void eagl_impc_damage(int obj, const float pos[3], const float n[3]) {
    const Impc *m = impc_of(obj);
    if (!m) return;
    static const float P0[3] = { 0, 0, 0 }, N0[3] = { 1, 0, 0 }; /* the record's defaults */
    if (!pos) pos = P0;
    if (!n) n = N0;
    if (H.particles && m->particles) H.particles(H.ctx, m->particles, pos, n); /* (finds none for 0) */
    /* Sound, unless 0 or "none"; a looping record in the choice: the warning, nothing played */
    if (!m->sound || m->sound == g_none) return;
    if (H.loops && H.loops(H.ctx, m->sound)) {
        static int warned;
        if (!warned++ && H.log) H.log("impact component: a looping sound, not played (the original's warning)");
        return;
    }
    if (H.sound) H.sound(H.ctx, m->sound, pos);
}

/* the level's teardown: ImpactComponent (eagl_impc_reset), the host; every static of the level's as at the process
 * start (eagl_reset.h) */
#define EAGL_IMPC_LEVEL_FREE_INIT(X) X(g_n) X(g_i) X(H) X(g_none)
#define EAGL_IMPC_LEVEL_FREE_ZERO(X)
LEVEL_STATE(EAGL_IMPC_LEVEL_FREE_INIT, EAGL_IMPC_LEVEL_FREE_ZERO)
void eagl_impc_level_free(void) {
    eagl_impc_reset();
    level_state_reset();
}
