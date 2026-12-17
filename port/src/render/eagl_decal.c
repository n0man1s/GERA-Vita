/* Decals: see eagl_decal.h. Original GERA code. */
#include "render/eagl_decal.h"
#include "core/eagl_reset.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "core/eagl_bpd.h" /* eagl_crc32 */
#include "core/bytes.h"

#define DECAL_MAX 256 /* the pool's limit (+0x144 == 0x100) */

/* the node's +8.. (+0x00 corners, +0x38 the uv cell) */
typedef struct {
    float p[4][3];
    float u0, v0, u1, v1;
} Decal;
typedef struct {
    uint32_t objtype;                        /* the DECAL object's ObjectType */
    char tex[64];                            /* "decal" */
    float width, height, minv, maxv, maxrot; /* maxRotation already in radians */
    int hc, vc;                              /* horizCount / vertCount (raw; clamped at use) */
    /* the type's list, oldest first */
    Decal *d;
    int n, cap;
} DType;
static DType *g_t;
static int g_nt;
static int g_total, g_maxtype = -1, g_max; /* +0x144, +0x154, +0x158 */
static uint32_t g_ver;
static EaglDecalRand g_rnd;
static void *g_rctx;

/* a record {name CRC, type, count, value} of object i, or NULL (then reads a value of 0) */
static const uint8_t *find_record(const uint8_t *d, uint32_t size, uint32_t tab, int i, const char *name) {
    uint32_t h = eagl_crc32(name);
    const uint8_t *o = d + tab + 12 * i;
    uint32_t na = rd32(o + 4), off = rd32(o + 8);
    for (uint32_t a = 0; a < na && off + 4 * a + 4 <= size; a++) {
        uint32_t ro = rd32(d + off + 4 * a);
        if (ro + 16 <= size && rd32(d + ro) == h) return d + ro;
    }
    return NULL;
}
static uint32_t record_u32(const uint8_t *d, uint32_t size, uint32_t tab, int i, const char *name) {
    const uint8_t *r = find_record(d, size, tab, i, name);
    return r ? rd32(r + 12) : 0;
}

void eagl_decals_init(const uint8_t *lfc, uint32_t size, EaglDecalRand rnd, void *rnd_ctx) {
    for (int i = 0; i < g_nt; i++) free(g_t[i].d);
    free(g_t);
    g_t = NULL;
    g_nt = 0;
    g_total = 0;
    g_maxtype = -1;
    g_max = 0;
    g_ver++;
    g_rnd = rnd;
    g_rctx = rnd_ctx;
    if (!lfc || size < 16) return;
    uint32_t n = rd32(lfc + 8), tab = rd32(lfc + 12), cls = eagl_crc32("DECAL");
    int cnt = 0;
    for (uint32_t i = 0; i < n && tab + 12 * i + 12 <= size; i++)
        if (rd32(lfc + tab + 12 * i) == cls) cnt++;
    g_t = calloc(cnt ? cnt : 1, sizeof(DType));
    if (!g_t) return;
    for (uint32_t i = 0; i < n && tab + 12 * i + 12 <= size; i++) { /* lfc order */
        if (rd32(lfc + tab + 12 * i) != cls) continue;
        DType *t = &g_t[g_nt++];
        t->objtype = record_u32(lfc, size, tab, (int)i, "ObjectType");
        const uint8_t *r = find_record(lfc, size, tab, (int)i, "decal");
        uint32_t v = r ? rd32(r + 12) : 0;
        if (r && (rd32(r + 4) == 0 || rd32(r + 4) == 4) && v && v < size) {
            size_t l = strnlen((const char *)lfc + v, size - v);
            if (l >= sizeof(t->tex)) l = sizeof(t->tex) - 1;
            memcpy(t->tex, lfc + v, l);
        }
        t->width = bits_float(record_u32(lfc, size, tab, (int)i, "width"));
        t->height = bits_float(record_u32(lfc, size, tab, (int)i, "height"));
        t->minv = bits_float(record_u32(lfc, size, tab, (int)i, "minVariance"));
        t->maxv = bits_float(record_u32(lfc, size, tab, (int)i, "maxVariance"));
        t->maxrot =
            bits_float(record_u32(lfc, size, tab, (int)i, "maxRotation")) * 0.017453292f; /* in place */
        t->hc = (int)record_u32(lfc, size, tab, (int)i, "horizCount");
        t->vc = (int)record_u32(lfc, size, tab, (int)i, "vertCount");
    }
}
void eagl_decals_set_rand(EaglDecalRand rnd, void *rnd_ctx) {
    g_rnd = rnd;
    g_rctx = rnd_ctx;
}
int eagl_decals_ntypes(void) {
    return g_nt;
}
const char *eagl_decals_texture(int type) {
    return type >= 0 && type < g_nt && g_t[type].tex[0] ? g_t[type].tex : NULL;
}
int eagl_decals_drawable(void) {
    return g_max != 0;
}
uint32_t eagl_decals_version(void) {
    return g_ver;
}
int eagl_decals_count(void) {
    return g_total;
}

void eagl_decals_clear(void) {
    for (int i = 0; i < g_nt; i++) g_t[i].n = 0;
    g_total = 0;
    g_maxtype = -1;
    g_max = 0;
    g_ver++;
}

/* lo + (hi - lo) x (rand & 0x7fffffff) x 2^-31 (x87) */
static float rnd_range(float lo, float hi) {
    uint32_t r = g_rnd ? g_rnd(g_rctx) : 0;
    return (float)((double)(int32_t)(r & 0x7fffffff) * 4.656612873077393e-10 * ((double)hi - (double)lo) + (double)lo);
}
/* lo when lo == hi; else value with a random sign ((rand & 2) - 1) */
static float rnd_signed(float lo, float hi) {
    if (lo == hi) return lo;
    float v = rnd_range(lo, hi);
    uint32_t r = g_rnd ? g_rnd(g_rctx) : 0;
    return (float)((int)(r & 2) - 1) * v;
}

/* a node for the type, or NULL */
static Decal *alloc(int ti) {
    if (g_total == DECAL_MAX && g_maxtype >= 0) { /* the oldest of the type at +0x154 */
        DType *m = &g_t[g_maxtype];
        if (m->n > 0) {
            memmove(m->d, m->d + 1, (size_t)(m->n - 1) * sizeof(Decal));
            m->n--;
        }
        g_max--; /* (puVar2 == +0x154: always) */
        g_total--;
    }
    DType *t = &g_t[ti];
    if (t->n == t->cap) {
        int nc = t->cap ? t->cap * 2 : 16;
        Decal *g = realloc(t->d, (size_t)nc * sizeof(Decal));
        if (!g) return NULL;
        t->d = g;
        t->cap = nc;
    }
    Decal *d = &t->d[t->n++];
    memset(d, 0, sizeof(*d));
    if (t->n > g_max) {
        g_maxtype = ti;
        g_max = t->n;
    }
    g_total++;
    return d;
}

int eagl_decals_add(uint32_t type, const float n_in[3], const float v[3], const float hit[3]) {
    int ti = -1;
    for (int i = 0; i < g_nt; i++)
        if (g_t[i].objtype == type) {
            ti = i;
            break;
        }
    if (ti < 0) return 0;
    Decal *d = alloc(ti);
    if (!d) return 0;
    DType *t = &g_t[ti];
    float W = t->width, H = t->height, mn = t->minv, mx = t->maxv;
    int hc = t->hc, vc = t->vc;
    if (!(0.0f < W)) W = 1.0f;
    if (!(0.0f < H)) H = 1.0f;
    if (!(0.0f < mn)) mn = 1.0f;
    if (!(0.0f < mx)) mx = 1.0f;
    if (hc < 1) hc = 1;
    if (vc < 1) vc = 1;
    float ci = floorf(rnd_range(0.0f, (float)hc)), ri = floorf(rnd_range(0.0f, (float)vc));
    float ih = 1.0f / (float)hc, iv = 1.0f / (float)vc;
    d->u0 = ih * ci;
    d->v0 = iv * ri;
    d->u1 = (ci + 1.0f) * ih;
    d->v1 = (ri + 1.0f) * iv;
    /* the flip: n . (the projectile's: its unit direction) > 1e-4 */
    float dot = n_in[0] * v[0] + n_in[1] * v[1] + n_in[2] * v[2];
    float n[3] = { n_in[0], n_in[1], n_in[2] };
    if (dot > 9.999999747378752e-05f) {
        n[0] *= -1.0f;
        n[1] *= -1.0f;
        n[2] *= -1.0f;
    }
    float tv[3], b[3];
    if (fabsf(n[0]) > fabsf(n[2])) {
        tv[0] = -n[1];
        tv[1] = n[0];
        tv[2] = 0.0f;
    } /* n x (0, 0, -1) */
    else {
        tv[0] = 0.0f;
        tv[1] = -n[2];
        tv[2] = n[1];
    } /* n x (-1, 0, 0) */
    b[0] = n[2] * tv[1] - n[1] * tv[2]; /* t x n */
    b[1] = tv[2] * n[0] - n[2] * tv[0];
    b[2] = n[1] * tv[0] - tv[1] * n[0];
    /* the rotation about the normal (Rz rows (c, s), (-s, c)) */
    float a = rnd_signed(0.0f - t->maxrot, t->maxrot);
    int q = (int)(a * 2670176.75f);
    double qa = (double)q * (double)3.7450702e-07f;
    float s = (float)sin(qa), c = (float)cos(qa);
    float r0[3], r1[3]; /* Rz x (b; t; n; hit) */
    for (int k = 0; k < 3; k++) {
        r0[k] = c * b[k] + s * tv[k];
        r1[k] = -s * b[k] + c * tv[k];
    }
    float sz = rnd_range(mn, mx);
    float hw = sz * W, hh = sz * H, z = 0.004999999888241291f;
    const float L[4][2] = { { hw, hh }, { hw, -hh }, { -hw, hh }, { -hw, -hh } };
    for (int i = 0; i < 4; i++)
        for (int k = 0; k < 3; k++) d->p[i][k] = z * n[k] + L[i][1] * r1[k] + L[i][0] * r0[k] + hit[k];
    g_ver++;
    return 1;
}

int eagl_decals_type_verts(int type, float *pos, float *uv, int max) {
    if (type < 0 || type >= g_nt) return 0;
    const DType *t = &g_t[type];
    int n = t->n < max ? t->n : max;
    static const int V[6] = { 0, 1, 2, 1, 2, 3 }; /* triangle list */
    for (int i = 0; i < n; i++) {
        const Decal *d = &t->d[i];
        const float U[4][2] = { { d->u0, d->v0 }, { d->u1, d->v0 }, { d->u0, d->v1 }, { d->u1, d->v1 } };
        for (int k = 0; k < 6; k++) {
            memcpy(pos + (i * 6 + k) * 3, d->p[V[k]], 12);
            uv[(i * 6 + k) * 2] = U[V[k]][0];
            uv[(i * 6 + k) * 2 + 1] = U[V[k]][1];
        }
    }
    return n;
}

/* the level's teardown: the decal manager: its types and pools (the version counter stays:
 * monotonic); every static of the level's as at the process start (eagl_reset.h) */
#define EAGL_DECALS_FREE_INIT(X) X(g_rnd) X(g_rctx) X(g_nt) X(g_t) X(g_total) X(g_maxtype) X(g_max)
#define EAGL_DECALS_FREE_ZERO(X)
LEVEL_STATE(EAGL_DECALS_FREE_INIT, EAGL_DECALS_FREE_ZERO)
void eagl_decals_free(void) {
    for (int i = 0; i < g_nt; i++) free(g_t[i].d);
    free(g_t);
    level_state_reset();
}
