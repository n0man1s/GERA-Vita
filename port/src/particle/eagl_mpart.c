/* Mesh particle systems: see eagl_mpart.h.
 * Original GERA code. Arithmetic follows the executable: float32 where it uses SSE, double where it uses the x87
 * (53-bit), rounded to float at each store; checked bit-exact against the original in an
 * emulator. */
#pragma GCC optimize("fp-contract=off")
#include "particle/eagl_mpart.h"
#include "world/eagl_mvd.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "core/bytes.h"
#include "core/eagl_bpd.h"
#include "particle/crcidx.h"

#define MAXPART 100                            /* every mesh system's particles together */
static const float DEG = 0.01745329238474369f;
static const float SEC = 0.01666666753590107f; /* v-blanks to seconds */

/* truncation as the x86 does it: NaN and out of range give 0x80000000 */
static int32_t trunc_f(float x) {
    return x == x && x > -2147483648.0f && x < 2147483648.0f ? (int32_t)x : INT32_MIN;
}

/* ---------------------------------------------------------------- definitions */
typedef struct {
    uint32_t type;
    char mesh[64];
    int model;
    float mrad;
    int32_t prio;
    uint32_t maxp;
    int must_visible;
    /* SystemLife(Variance), ParticleLife(Variance), EmitDelay, EmitRate */
    float sl, slv, pl, plv, ed, er;
    float box[3], boxw, boxh, boxd; /* StartBoxX/Y/Z, Width / Height / Depth */
    float dir[3], dirv, speed, speedv, accel[3], drag;
    float yaw, yawv, pitch, pitchv, roll, rollv, dyaw, dyawv, dpitch, dpitchv, droll, drollv;
    float ss, ssv, es, esv, sc[4], ec[4]; /* Start / End Scale(Variance), Start / End Color RGBA */
    float cull;                           /* CullDistance (read raw for, never clamped) */
} Def;

typedef struct {
    float p[28];
    int prev, next;
    int used;
} Node; /* the node's 0x70 bytes from +0x10 */

typedef struct {
    int used, gen, slot_next; /* +0x180: the pool's free / used chains */
    const Def *d;
    /* +0x16c: 1 in the scene, 2 infinite, 4 emitting, 8 stopped,
     * 0x10 active, 0x20 MustStartVisible */
    uint8_t flags;
    float W[16];             /* +0x70 world rows, +0xa0 the position */
    float emit_t, acc, life; /* +0x160, +0x164, +0x168 */
    uint32_t vis;            /* +0x170 */
    float bc[3], brad;       /* +0x140, +0x15c */
    int head, tail, n;       /* +0x150: the particle list (oldest first) */
    uint32_t seq;
    int pending, dying;
} Sys;

struct EaglMParts {
    Def *def;
    int ndef;
    CrcIdx idx; /* GERA: the definitions by CRC (def_of) */
    /* cap, used, the free chain */
    Sys *sys;
    int cap, nused, free_head;
    Node node[MAXPART];
    int nnode;
    uint32_t (*rand)(void *);
    void *rctx;
    uint32_t seq;
    int in_world;
};

static uint32_t def_type(const void *t, int i) {
    return ((const Def *)t)[i].type;
}
/* the definition of the CRC (GERA: through the sorted index, crcidx.h; a scan while loading, before it's made) */
static const Def *def_of(const EaglMParts *M, uint32_t t) {
    int i = crcidx_lookup(&M->idx, M->def, M->ndef, def_type, t);
    return i >= 0 ? &M->def[i] : NULL;
}
/* one levelfile.lfc object's field (missing: 0, as default record) */
typedef struct {
    const uint8_t *lfc;
    uint32_t size, off, na;
} Obj;
static int field(const Obj *o, const char *name, uint32_t *v) {
    uint32_t h = eagl_crc32(name);
    for (uint32_t k = 0; k < o->na; k++) {
        if (o->off + 4 * k + 4 > o->size) break;
        uint32_t ro = rd32(o->lfc + o->off + 4 * k);
        if (ro + 16 > o->size) continue;
        if (rd32(o->lfc + ro) == h) {
            *v = rd32(o->lfc + ro + 12);
            return 1;
        }
    }
    *v = 0;
    return 0;
}
static float field_float(const Obj *o, const char *n) {
    uint32_t v;
    field(o, n, &v);
    return bits_float(v);
}
static uint32_t field_u32(const Obj *o, const char *n) {
    uint32_t v;
    field(o, n, &v);
    return v;
}
static float clamp0(float x) {
    return x < 0.0f ? 0.0f : x;
}
static float clamp255(float x) {
    x = x < 0.0f ? 0.0f : x;
    return 255.0f < x ? 255.0f : x;
}

static void load_def(Def *d, const Obj *o) {
    memset(d, 0, sizeof(*d));
    d->type = field_u32(o, "ObjectType");
    d->model = -1;
    uint32_t mo = field_u32(o, "Mesh"); /* a string of the file */
    if (mo && mo < o->size) {
        size_t n = strnlen((const char *)o->lfc + mo, o->size - mo);
        if (n >= sizeof(d->mesh)) n = sizeof(d->mesh) - 1;
        memcpy(d->mesh, o->lfc + mo, n);
        d->mesh[n] = 0;
    }
    /* (the impacts' only) */
    d->cull = field_float(o, "CullDistance");
    d->prio = (int32_t)field_u32(o, "Priority");
    d->maxp = field_u32(o, "MaxParticles");
    d->must_visible = field_u32(o, "MustStartVisible") != 0;
    /* the clamps writes back into the attributes */
    d->sl = clamp0(field_float(o, "SystemLife"));
    d->slv = clamp0(field_float(o, "SystemLifeVariance"));
    if (d->sl - d->slv < 0.0f) d->slv = d->sl;
    d->pl = field_float(o, "ParticleLife");
    d->plv = clamp0(field_float(o, "ParticleLifeVariance"));
    if (d->pl <= 0.0f) d->pl = 0.0010000000474974513f;
    if (d->pl - d->plv < 0.0f) d->plv = d->pl;
    d->ed = field_float(o, "EmitDelay");
    if (d->ed < 0.0010000000474974513f) d->ed = 0.0010000000474974513f;
    d->er = clamp0(field_float(o, "EmitRate"));
    d->box[0] = field_float(o, "StartBoxX");
    d->box[1] = field_float(o, "StartBoxY");
    d->box[2] = field_float(o, "StartBoxZ");
    d->boxw = clamp0(field_float(o, "StartBoxWidth"));
    d->boxh = clamp0(field_float(o, "StartBoxHeight"));
    d->boxd = clamp0(field_float(o, "StartBoxDepth"));
    d->dir[0] = field_float(o, "StartDirX");
    d->dir[1] = field_float(o, "StartDirY");
    d->dir[2] = field_float(o, "StartDirZ");
    d->dirv = field_float(o, "StartDirVariance");
    d->speed = field_float(o, "StartSpeed");
    d->speedv = field_float(o, "StartSpeedVariance");
    d->accel[0] = field_float(o, "AccelX");
    d->accel[1] = field_float(o, "AccelY");
    d->accel[2] = field_float(o, "AccelZ");
    d->drag = field_float(o, "Drag"); /* [0, 1] */
    if (d->drag < 0.0f)
        d->drag = 0.0f;
    else if (1.0f < d->drag)
        d->drag = 1.0f;
    d->yaw = field_float(o, "StartYaw");
    d->yawv = field_float(o, "StartYawVariance");
    d->dyaw = field_float(o, "DeltaYaw");
    d->dyawv = field_float(o, "DeltaYawVariance");
    d->pitch = field_float(o, "StartPitch");
    d->pitchv = field_float(o, "StartPitchVariance");
    d->dpitch = field_float(o, "DeltaPitch");
    d->dpitchv = field_float(o, "DeltaPitchVariance");
    d->roll = field_float(o, "StartRoll");
    d->rollv = field_float(o, "StartRollVariance");
    d->droll = field_float(o, "DeltaRoll");
    d->drollv = field_float(o, "DeltaRollVariance");
    d->ss = clamp0(field_float(o, "StartScale"));
    d->ssv = clamp0(field_float(o, "StartScaleVariance"));
    if (d->ss - d->ssv < 0.0f) d->ssv = d->ss;
    d->es = clamp0(field_float(o, "EndScale"));
    d->esv = clamp0(field_float(o, "EndScaleVariance"));
    if (d->es - d->esv < 0.0f) d->esv = d->es;
    static const char *SC[4] = { "StartColorRed", "StartColorGreen", "StartColorBlue", "StartColorAlpha" };
    static const char *EC[4] = { "EndColorRed", "EndColorGreen", "EndColorBlue", "EndColorAlpha" };
    for (int k = 0; k < 4; k++) {
        d->sc[k] = clamp255(field_float(o, SC[k]));
        d->ec[k] = clamp255(field_float(o, EC[k]));
    }
}

EaglMParts *eagl_mparts_init(const uint8_t *lfc, uint32_t size, uint32_t (*rand)(void *), void *rctx) {
    EaglMParts *M = calloc(1, sizeof(EaglMParts));
    if (!M) return NULL;
    M->rand = rand;
    M->rctx = rctx;
    int cap = 0;
    if (lfc && size >= 16) {
        uint32_t n = rd32(lfc + 8), tab = rd32(lfc + 12), mc = eagl_crc32("MESHPARTICLES"),
                 lc = eagl_crc32("LEVELSPECIFICDATA");
        int have_lsd = 0;
        M->def = calloc(n ? n : 1, sizeof(Def));
        for (uint32_t i = 0; i < n && M->def && tab + 12 * i + 12 <= size; i++) {
            const uint8_t *e = lfc + tab + 12 * i;
            Obj o = { lfc, size, rd32(e + 8), rd32(e + 4) };
            if (rd32(e) == lc && !have_lsd) { /* the first one */
                have_lsd = 1;
                uint32_t v;
                if (field(&o, "NumMeshParticleSystems", &v)) cap = (int32_t)v;
                continue;
            }
            if (rd32(e) != mc) continue;
            Def d;
            load_def(&d, &o);
            if (def_of(M, d.type)) continue; /* the first of a CRC wins */
            M->def[M->ndef++] = d;
        }
    }
    crcidx_build(&M->idx, M->def, M->ndef, def_type); /* (no room: def_of scans) */
    if (cap <= 9) cap = 10;
    M->cap = cap;
    M->sys = calloc((size_t)cap, sizeof(Sys));
    if (!M->sys) {
        free(M->def);
        free(M);
        return NULL;
    }
    for (int i = 0; i < cap; i++) {
        M->sys[i].slot_next = i + 1 < cap ? i + 1 : -1;
        M->sys[i].head = M->sys[i].tail = -1;
    }
    M->free_head = 0;
    return M;
}
void eagl_mparts_free(EaglMParts *M) {
    if (M) {
        free(M->def);
        crcidx_free(&M->idx);
        free(M->sys);
        free(M);
    }
}
void eagl_mparts_set_rand(EaglMParts *M, uint32_t (*rand)(void *), void *ctx) {
    if (M) {
        M->rand = rand;
        M->rctx = ctx;
    }
}
int eagl_mparts_ndefs(const EaglMParts *M) {
    return M ? M->ndef : 0;
}
int eagl_mparts_def(const EaglMParts *M, uint32_t t) {
    const Def *d = M ? def_of(M, t) : NULL;
    return d ? (int)(d - M->def) : -1;
}
uint32_t eagl_mparts_def_type(const EaglMParts *M, int i) {
    return M && i >= 0 && i < M->ndef ? M->def[i].type : 0;
}
float eagl_mparts_def_cull(const EaglMParts *M, int i) {
    return M && i >= 0 && i < M->ndef ? M->def[i].cull : 0.0f;
}
const char *eagl_mparts_def_mesh(const EaglMParts *M, int i) {
    return M && i >= 0 && i < M->ndef ? M->def[i].mesh : "";
}
void eagl_mparts_set_model(EaglMParts *M, int i, float radius, int model) {
    if (M && i >= 0 && i < M->ndef) {
        M->def[i].mrad = radius;
        M->def[i].model = model;
    }
}
int eagl_mparts_def_model(const EaglMParts *M, int i) {
    return M && i >= 0 && i < M->ndef ? M->def[i].model : -1;
}
int eagl_mparts_pool(const EaglMParts *M) {
    return M ? M->cap : 0;
}
int eagl_mparts_count(const EaglMParts *M) {
    return M ? M->nused : 0;
}
int eagl_mparts_nparticles(const EaglMParts *M) {
    return M ? M->nnode : 0;
}

/* (hi - lo) x ((r & 0x7fffffff) x 2^-31) + lo on the x87, left on the stack */
static double frand(EaglMParts *M, float lo, float hi) {
    uint32_t r = M->rand ? M->rand(M->rctx) : 0;
    double t = (double)(int32_t)(r & 0x7fffffffu) * (double)4.656612873077393e-10f;
    double d = (double)hi - (double)lo;
    return d * t + (double)lo;
}

/* ---------------------------------------------------------------- systems */
static Sys *get(const EaglMParts *M, int h) {
    if (!M || h < 0) return NULL;
    int i = h & 0xff;
    if (i >= M->cap) return NULL;
    Sys *s = &M->sys[i];
    return s->used && !s->dying && s->gen == (h >> 8) ? s : NULL;
}
static void free_particles(EaglMParts *M, Sys *s) {
    for (int k = s->head; k >= 0;) {
        int nx = M->node[k].next;
        M->node[k].used = 0;
        M->nnode--;
        k = nx;
    }
    s->head = s->tail = -1;
    s->n = 0;
}
/* the slot back on the free chain */
static void release(EaglMParts *M, Sys *s) {
    free_particles(M, s);
    /* (handles below 2^24) */
    s->used = 0;
    s->dying = 0;
    s->gen = (s->gen + 1) & 0xffff;
    s->slot_next = M->free_head;
    M->free_head = (int)(s - M->sys);
    M->nused--;
}
static void sys_kill(EaglMParts *M, Sys *s) { /* then */
    s->flags &= 0xef;
    free_particles(M, s);
    /* out of the scene; destroyed in the next world update */
    s->dying = 1;
}
static void sys_stop(Sys *s) {
    s->flags = (uint8_t)((s->flags & 0xf9) | 8);
    s->life = (float)((double)s->d->pl + (double)s->d->plv);
}

int eagl_mparts_create(EaglMParts *M, uint32_t type) {
    if (!M) return -1;
    const Def *d = def_of(M, type);
    if (!d) return -1;
    int free_ = M->cap - M->nused;
    if (!((0 < d->prio && -1 < free_) || (-1 < d->prio && 2 < free_)) || M->free_head < 0) return -1;
    int i = M->free_head;
    Sys *s = &M->sys[i];
    M->free_head = s->slot_next;
    M->nused++;
    int gen = s->gen;
    memset(s, 0, sizeof(*s));
    s->gen = gen;
    s->used = 1;
    s->d = d;
    s->head = s->tail = -1;
    s->slot_next = -1;
    static const float I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    memcpy(s->W, I, 64);
    s->flags = (uint8_t)((s->flags & 0xf5) | 0x14);
    s->emit_t = 0.0f;
    s->acc = d->er;
    s->flags |= 1;
    s->brad = 1.0f;
    s->flags = (uint8_t)(s->flags ^ (((uint8_t)(d->must_visible << 5) ^ s->flags) & 0x20));
    s->vis = 0;
    s->life = d->sl;
    s->life = (float)(frand(M, -d->slv, d->slv) + (double)s->life);
    if (d->sl == 0.0f)
        s->flags |= 2;
    else
        s->flags &= 0xfd;
    s->bc[0] = s->bc[1] = s->bc[2] = 0.0f;
    s->seq = M->seq++;
    s->pending = M->in_world; /* during the world update: a pending add */
    return i | s->gen << 8;
}
void eagl_mparts_set_matrix(EaglMParts *M, int h, const float W[16]) {
    Sys *s = get(M, h);
    if (s) memcpy(s->W, W, 64);
}
void eagl_mparts_stop(EaglMParts *M, int h) {
    Sys *s = get(M, h);
    if (s) sys_stop(s);
}
void eagl_mparts_kill(EaglMParts *M, int h) {
    Sys *s = get(M, h);
    if (s) sys_kill(M, s);
}
void eagl_mparts_pause(EaglMParts *M, int h, int p) {
    Sys *s = get(M, h);
    if (!s) return;
    if (p)
        s->flags &= 0xfb;
    else if (!(s->flags & 8))
        s->flags |= 4;
}
int eagl_mparts_alive(const EaglMParts *M, int h) {
    return get(M, h) != NULL;
}
int eagl_mparts_infinite(const EaglMParts *M, int h) {
    Sys *s = get(M, h);
    return s && (s->flags >> 1 & 1);
}
void eagl_mparts_clear(EaglMParts *M) {
    if (!M) return;
    for (int i = 0; i < M->cap; i++)
        if (M->sys[i].used) release(M, &M->sys[i]);
    M->nnode = 0;
    for (int k = 0; k < MAXPART; k++) M->node[k].used = 0;
}

/* a node at the list's tail, or NULL at 100 particles */
static float *alloc_node(EaglMParts *M, Sys *s) {
    if (M->nnode >= MAXPART) return NULL;
    int k = 0;
    while (k < MAXPART && M->node[k].used) k++;
    if (k == MAXPART) return NULL;
    Node *n = &M->node[k];
    memset(n, 0, sizeof(*n));
    /* the template's w = 1 */
    n->used = 1;
    n->p[3] = n->p[7] = n->p[19] = n->p[23] = 1.0f;
    n->prev = s->tail;
    n->next = -1;
    if (s->tail >= 0)
        M->node[s->tail].next = k;
    else
        s->head = k;
    s->tail = k;
    s->n++;
    M->nnode++;
    return n->p;
}
static void unlink_node(EaglMParts *M, Sys *s, int k) {
    Node *n = &M->node[k];
    if (n->prev >= 0)
        M->node[n->prev].next = n->next;
    else
        s->head = n->next;
    if (n->next >= 0)
        M->node[n->next].prev = n->prev;
    else
        s->tail = n->prev;
    n->used = 0;
    s->n--;
    M->nnode--;
}

/* every particle's step (positions, velocities with Drag and the acceleration, angles, scale, the colour
 * field), the dead ones removed; then the bounds (the live particles' box about the system's position) */
static void step(EaglMParts *M, Sys *s, float dt) {
    const Def *d = s->d;
    float adt[3] = { (float)((double)d->accel[0] * (double)dt), (float)((double)d->accel[1] * (double)dt),
                     (float)((double)d->accel[2] * (double)dt) };
    float drag1 = (float)(1.0 - (double)d->drag);
    float mx[3] = { s->W[12], s->W[13], s->W[14] }, mn[3] = { s->W[12], s->W[13], s->W[14] };
    for (int k = s->head; k >= 0;) {
        Node *nd = &M->node[k];
        float *p = nd->p;
        int nx = nd->next;
        p[24] = p[25] * dt + p[24];
        for (int a = 0; a < 3; a++) {
            float o = p[a];
            p[a] = p[4 + a] * dt;
            p[a] = p[a] + o;
        }
        for (int a = 0; a < 3; a++) p[4 + a] = p[4 + a] * drag1;
        for (int a = 0; a < 3; a++) p[4 + a] = p[4 + a] + adt[a];
        for (int a = 0; a < 3; a++) {
            float o = p[16 + a];
            p[16 + a] = p[20 + a] * dt;
            p[16 + a] = p[16 + a] + o;
        }
        p[26] = p[27] * dt + p[26];
        /* (the engine's: the colour is its rate x dt; never drawn) */
        for (int a = 0; a < 4; a++) p[8 + a] = p[12 + a] * dt;
        if (0.0f >= p[24])
            unlink_node(M, s, k);
        else
            for (int a = 0; a < 3; a++) {
                if (p[a] > mx[a]) mx[a] = p[a];
                if (mn[a] > p[a]) mn[a] = p[a];
            }
        k = nx;
    }
    float hz = (mx[2] - mn[2]) * 0.5f, hy = (mx[1] - mn[1]) * 0.5f, hx = (mx[0] - mn[0]) * 0.5f;
    float L = (float)sqrt(((double)hz * (double)hz + (double)hy * (double)hy) + (double)hx * (double)hx);
    s->bc[0] = hx + mn[0];
    s->bc[1] = hy + mn[1];
    s->bc[2] = hz + mn[2];
    float sc = (float)((double)d->ss + (double)d->ssv); /* the start scale's maximum, taken twice (sic) */
    float r = sc * d->mrad;
    r = r * 1.2000000476837158f;
    r = r + L;
    if (1.0f > r) r = 1.0f;
    s->brad = r;
}

/* the emission timer; each run of EmitDelay emits int(the accumulator) particles (it gains EmitRate each
 * run), up to MaxParticles in the system and 100 in all */
static void emit(EaglMParts *M, Sys *s, float dt) {
    const Def *d = s->d;
    const float *W = s->W;
    s->emit_t = s->emit_t - dt;
    if (!(s->emit_t <= 0.0f)) return;
    do {
        int32_t n = trunc_f(s->acc);
        s->emit_t = s->emit_t + d->ed;
        s->acc = (s->acc - (float)n) + d->er;
        for (int32_t k = 0; n > 0;) {
            float *p = alloc_node(M, s);
            if (!p) break;
            double r = frand(M, 0.0f - d->plv, d->plv);
            p[24] = 1.0f;
            float inv = (float)(1.0 / (r + (double)d->pl));
            p[25] = -inv;
            float fx = (float)(frand(M, 0.0f - d->boxw, d->boxw) + (double)d->box[0]);
            float fy = (float)(frand(M, 0.0f - d->boxd, d->boxd) + (double)d->box[1]);
            float fz = (float)(frand(M, 0.0f - d->boxh, d->boxh) + (double)d->box[2]);
            for (int a = 0; a < 3; a++) {
                float t = W[8 + a] * fz;
                t = t + W[4 + a] * fy;
                t = t + W[a] * fx;
                p[a] = t + W[12 + a];
            }
            float speed = (float)(frand(M, 0.0f - d->speedv, d->speedv) + (double)d->speed);
            float nv = -d->dirv;
            float dx = (float)(frand(M, nv, d->dirv) + (double)d->dir[0]);
            float dy = (float)(frand(M, nv, d->dirv) + (double)d->dir[1]);
            float dz = (float)(frand(M, nv, d->dirv) + (double)d->dir[2]);
            float L = (float)sqrt(((double)dx * (double)dx + (double)dz * (double)dz) + (double)dy * (double)dy);
            if (!(L == 0.0f)) {
                float iv = 1.0f / L;
                dx = iv * dx;
                dy = dy * iv;
                dz = dz * iv;
            }
            dy = dy * speed;
            dz = dz * speed;
            dx = dx * speed;
            for (int a = 0; a < 3; a++) {
                float t = W[8 + a] * dz;
                t = t + W[4 + a] * dy;
                t = t + W[a] * dx;
                p[4 + a] = t;
            }
            float yaw = (float)(frand(M, 0.0f - d->yawv, d->yawv) + (double)d->yaw);
            float pitch = (float)(frand(M, 0.0f - d->pitchv, d->pitchv) + (double)d->pitch);
            double roll = frand(M, 0.0f - d->rollv, d->rollv) + (double)d->roll;
            p[16] = (float)((double)yaw * (double)DEG);
            p[17] = (float)(roll * (double)DEG);
            p[18] = (float)((double)pitch * (double)DEG);
            float dyaw = (float)(frand(M, 0.0f - d->dyawv, d->dyawv) + (double)d->dyaw);
            float dpitch = (float)(frand(M, 0.0f - d->dpitchv, d->dpitchv) + (double)d->dpitch);
            double droll = frand(M, 0.0f - d->drollv, d->drollv) + (double)d->droll;
            p[20] = (float)((double)dyaw * (double)DEG);
            p[21] = (float)(droll * (double)DEG);
            p[22] = (float)((double)dpitch * (double)DEG);
            p[20] = p[20] * 3.0f;
            p[21] = p[21] * 3.0f;
            p[22] = p[22] * 3.0f;
            p[26] = (float)(frand(M, 0.0f - d->ssv, d->ssv) + (double)d->ss);
            p[27] = (float)(((frand(M, 0.0f - d->esv, d->esv) + (double)d->es) - (double)p[26]) * (double)inv);
            for (int a = 0; a < 4; a++) p[8 + a] = d->sc[a];
            for (int a = 0; a < 4; a++) p[12 + a] = (d->ec[a] - p[8 + a]) * inv;
            if ((uint32_t)s->n >= d->maxp) break;
            if (++k >= n) break;
        }
    } while (0.0f >= s->emit_t);
}

void eagl_mparts_world_begin(EaglMParts *M) {
    if (!M) return;
    for (int i = 0; i < M->cap; i++)
        if (M->sys[i].used && M->sys[i].dying) release(M, &M->sys[i]);
    M->in_world = 1;
}
void eagl_mparts_update(EaglMParts *M, float vb) {
    if (!M) return;
    if (!M->in_world) eagl_mparts_world_begin(M);
    int order[256], n = 0; /* the scene's list: creation order */
    for (int i = 0; i < M->cap && n < 256; i++)
        if (M->sys[i].used && !M->sys[i].dying) order[n++] = i;
    for (int a = 1; a < n; a++)
        for (int b = a; b > 0 && M->sys[order[b - 1]].seq > M->sys[order[b]].seq; b--) {
            int t = order[b];
            order[b] = order[b - 1];
            order[b - 1] = t;
        }
    for (int k = 0; k < n; k++) {
        Sys *s = &M->sys[order[k]];
        if (s->pending) continue; /* added at the end of this update */
        float dt = vb * SEC;
        if (!(s->flags & 0x10)) continue;
        step(M, s, dt);
        if (s->flags & 8) {
            s->life = s->life - dt;
            if (!(0.0f < s->life)) sys_kill(M, s);
            continue;
        }
        if (s->flags & 4) emit(M, s, dt);
        if (!(s->flags & 2)) {
            s->life = s->life - dt;
            if (!(0.0f < s->life)) sys_stop(s);
        }
    }
    for (int k = 0; k < n; k++) { /* the post-update */
        Sys *s = &M->sys[order[k]];
        if (s->pending) {
            s->pending = 0;
            continue;
        }
        if (!s->used || s->dying || !(s->flags & 0x20)) continue;
        if (s->vis != 0) {
            sys_kill(M, s);
            continue;
        } /* MustStartVisible: not drawn since the last step */
        s->vis++;
    }
    M->in_world = 0;
}

int eagl_mparts_slot_count(const EaglMParts *M, int i) {
    return eagl_mparts_slot_used(M, i) ? M->sys[i].n : 0;
}
int eagl_mparts_slot_used(const EaglMParts *M, int i) {
    return M && i >= 0 && i < M->cap && M->sys[i].used && !M->sys[i].dying;
}
int eagl_mparts_submit(EaglMParts *M, int i, const float eye[3], const float (*planes)[4], uint32_t *key) {
    if (!eagl_mparts_slot_used(M, i)) return 0;
    Sys *s = &M->sys[i];
    if (planes) /* the bounds sphere in the view */
        for (int k = 0; k < 6; k++) {
            const float *n = planes[k];
            if (s->bc[0] * n[0] + s->bc[1] * n[1] + s->bc[2] * n[2] - n[3] > s->brad) return 0;
        }
    if (!(s->flags & 0x10)) return 0;
    if (s->vis > 0) s->vis--;
    float dx = s->W[12] - eye[0], dy = s->W[13] - eye[1], dz = s->W[14] - eye[2];
    float q = dx * dx;
    q = q + dy * dy;
    q = q + dz * dz;
    *key = (uint32_t)trunc_f(q);
    return 1;
}
int eagl_mparts_matrices(const EaglMParts *M, int i, float (*out)[16], int max, int *model) {
    if (model) *model = -1;
    if (!eagl_mparts_slot_used(M, i)) return 0;
    const Sys *s = &M->sys[i];
    if (model) *model = s->d->model;
    int n = 0;
    for (int k = s->head; k >= 0 && n < max; k = M->node[k].next) {
        const float *p = M->node[k].p;
        float q[4], R[16];
        { /* the half angles on the x87, products in SSE */
            double h1 = (double)p[16] * 0.5, h2 = (double)p[17] * 0.5, h3 = (double)p[18] * 0.5;
            float c2 = (float)cos(h2), c3 = (float)cos(h3), c1 = (float)cos(h1);
            float s2 = (float)sin(h2), s3 = (float)sin(h3), s1 = (float)sin(h1);
            float c1c2 = c1 * c2, s1c2 = s1 * c2, s1s2 = s1 * s2, s2c1 = s2 * c1;
            q[1] = s2c1 * c3 - s1c2 * s3;
            q[2] = c1c2 * s3 + s1s2 * c3;
            q[3] = s1c2 * c3 - s2c1 * s3;
            q[0] = s1s2 * s3 + c1c2 * c3;
        }
        eagl_mvd_quat_matrix(q, R);
        float sc = p[26];
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 3; c++) R[4 * r + c] = R[4 * r + c] * sc;
        R[12] = p[0];
        R[13] = p[1];
        R[14] = p[2];
        memcpy(out[n++], R, 64);
    }
    return n;
}
int eagl_mparts_state(const EaglMParts *M, int h, uint8_t *flags, float st[3], float bc[4]) {
    const Sys *s = get(M, h);
    if (!s) return -1;
    if (flags) *flags = s->flags;
    if (st) {
        st[0] = s->emit_t;
        st[1] = s->acc;
        st[2] = s->life;
    }
    if (bc) {
        bc[0] = s->bc[0];
        bc[1] = s->bc[1];
        bc[2] = s->bc[2];
        bc[3] = s->brad;
    }
    return s->n;
}
int eagl_mparts_particle(const EaglMParts *M, int h, int k, float out[28]) {
    const Sys *s = get(M, h);
    if (!s) return -1;
    int i = s->head;
    while (i >= 0 && k-- > 0) i = M->node[i].next;
    if (i < 0) return -1;
    memcpy(out, M->node[i].p, 28 * 4);
    return 0;
}
