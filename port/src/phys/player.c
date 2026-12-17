#include "phys/player.h"
#include "phys/eagl_mopp.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "core/vecmath.h"

#define CELL 2.0f

static void sub(float *o, const float *a, const float *b) {
    o[0] = a[0] - b[0];
    o[1] = a[1] - b[1];
    o[2] = a[2] - b[2];
}
static void cross(float *o, const float *a, const float *b) {
    o[0] = a[1] * b[2] - a[2] * b[1];
    o[1] = a[2] * b[0] - a[0] * b[2];
    o[2] = a[0] * b[1] - a[1] * b[0];
}

/* ---------------------------------------------------------------- fixed bodies */
static void body_free(CollBody *b) {
    free(b->tri);
    free(b->ok);
    free(b->mat);
    memset(b, 0, sizeof(*b));
}
/* fmaxf / fminf as C99 defines them (a NaN argument gives the other one), inline: the Vita's are library calls
 * (VFPv3 has no scalar max), and the queries run this for every moving triangle. The comparisons below give the same
 * result as with the library's (a zero's sign does not change them). */
static inline float max_c99(float x, float y) {
    return x != x ? y : y != y ? x : (x > y ? x : y);
}
static inline float min_c99(float x, float y) {
    return x != x ? y : y != y ? x : (x < y ? x : y);
}
#ifdef GERA_PROF
uint64_t coll_dyn_pf[4]; /* (profiling) the moving triangles' hand-off: 0 slots kept, 1 their sin^2 kept, 2 inputs */
#define COLL_PF_N(i, k) (coll_dyn_pf[i] += (k))
#else
#define COLL_PF_N(i, k) ((void)0)
#endif
static int tri_setup(float *o, float *mn, float *mx) { /* o: 9 floats in; the unit normal out; 0 degenerate */
    float e1[3], e2[3], nn[3];
    for (int v = 0; v < 3; v++)
        for (int a = 0; a < 3; a++) {
            if (o[3 * v + a] < mn[a]) mn[a] = o[3 * v + a];
            if (o[3 * v + a] > mx[a]) mx[a] = o[3 * v + a];
        }
    sub(e1, o + 3, o);
    sub(e2, o + 6, o);
    cross(nn, e1, e2);
    float l = sqrtf(dot3(nn, nn));
    if (l < 1e-8f) {
        o[9] = o[10] = o[11] = 0.0f;
        return 0;
    }
    for (int a = 0; a < 3; a++) o[9 + a] = nn[a] / l;
    return 1;
}
static CollBody *body_new(CollWorld *w, uint32_t *slot) {
    uint32_t i = 0;
    while (i < w->nb && w->b[i].used) i++;
    if (i == w->nb) {
        if (w->nb == w->capb) {
            uint32_t cap = w->capb ? w->capb * 2 : 64;
            CollBody *nb = realloc(w->b, cap * sizeof(CollBody));
            if (!nb) return NULL;
            memset(nb + w->capb, 0, (cap - w->capb) * sizeof(CollBody));
            w->b = nb;
            w->capb = cap;
        }
        w->nb++;
    }
    memset(&w->b[i], 0, sizeof(CollBody));
    *slot = i;
    return &w->b[i];
}
void coll_init(CollWorld *w) {
    memset(w, 0, sizeof(*w));
}
/* per section with triangles, a fixed body over the section's triangles and MOPP code */
int coll_add_cdb(CollWorld *w, const EaglCdb *cdb, int comp) {
    int n = 0;
    for (uint32_t s = 0; s < cdb->nsec; s++) {
        const EaglCdbSection *sec = &cdb->sec[s];
        if (!sec->ntris || sec->ntris >= (1u << COLL_SLOT_SHIFT)) continue;
        uint32_t slot;
        CollBody *b = body_new(w, &slot);
        if (!b) return n;
        b->used = 1;
        b->comp = comp;
        b->id = slot;
        uint32_t ty = sec->type;
        b->ftype = ty ? ty : 0x80000080u;
        b->radius = (ty & 0x80000002u) == 0x80000002u ? 0.0f : 0.05f;
        b->sight = (ty & 0x80000000u) ? !(ty & 4u) : (ty <= 1u);
        b->mopp = sec->mopp;
        b->ntri = sec->ntris;
        b->tri = malloc((size_t)sec->ntris * 12 * sizeof(float));
        b->ok = malloc(sec->ntris);
        b->mat = malloc((size_t)sec->ntris * 2);
        for (int a = 0; a < 3; a++) {
            b->mn[a] = INFINITY;
            b->mx[a] = -INFINITY;
        }
        uint32_t good = 0;
        for (uint32_t k = 0; k < sec->ntris; k++) {
            const uint16_t *t = sec->tris + 4 * k;
            if (b->mat) b->mat[k] = t[3];
            float *o = b->tri + 12 * k;
            for (int v = 0; v < 3; v++) memcpy(o + 3 * v, cdb->verts + 3 * t[v], 12);
            b->ok[k] = (uint8_t)tri_setup(o, b->mn, b->mx);
            good += b->ok[k];
        }
        w->ntri += good;
        n++;
    }
    return n;
}
static uint32_t body_good(const CollBody *b) {
    uint32_t g = 0;
    for (uint32_t k = 0; k < b->ntri; k++) g += b->ok[k];
    return g;
}
int coll_remove_comp(CollWorld *w, int comp, uint32_t *ids, int max) {
    int n = 0;
    for (uint32_t i = 0; i < w->nb; i++) {
        CollBody *b = &w->b[i];
        if (!b->used || b->comp != comp) continue;
        for (int c = 0; c < w->nchars; c++) /* the proxies' manifold points on this body */
            if (w->chars[c]) hkp_body_removed(w->chars[c], b->id);
        if (ids && n < max) ids[n] = b->id;
        n++;
        w->ntri -= body_good(b);
        body_free(b);
    }
    while (w->nb > 0 && !w->b[w->nb - 1].used) w->nb--;
    return n;
}
void coll_set_boxes(CollWorld *w, const float *tri, uint32_t n) {
    for (uint32_t i = 0; i < w->nb; i++)
        if (w->b[i].used && w->b[i].comp == -2) {
            w->ntri -= body_good(&w->b[i]);
            body_free(&w->b[i]);
        }
    while (w->nb > 0 && !w->b[w->nb - 1].used) w->nb--;
    if (!n || n >= (1u << COLL_SLOT_SHIFT)) return;
    uint32_t slot;
    CollBody *b = body_new(w, &slot);
    if (!b) return;
    b->used = 1;
    b->comp = -2;
    b->id = 0xfffffffeu;
    /* placed objects' bodies: layer 1 */
    b->ftype = 1;
    b->radius = 0.0f; /* hkBoxShape */
    b->sight = 1;
    b->ntri = n;
    b->tri = malloc((size_t)n * 12 * sizeof(float));
    b->ok = malloc(n);
    for (int a = 0; a < 3; a++) {
        b->mn[a] = INFINITY;
        b->mx[a] = -INFINITY;
    }
    for (uint32_t k = 0; k < n; k++) {
        float *o = b->tri + 12 * k;
        memcpy(o, tri + 9 * k, 36);
        b->ok[k] = (uint8_t)tri_setup(o, b->mn, b->mx);
    }
    w->ntri += body_good(b);
}
int coll_build(CollWorld *w, const EaglCdb *cdb, uint32_t ncdb, const float *extra, uint32_t nextra) {
    coll_init(w);
    for (uint32_t i = 0; i < ncdb; i++) coll_add_cdb(w, &cdb[i], -1);
    coll_set_boxes(w, extra, nextra);
    return 0;
}
void coll_free(CollWorld *w) {
    for (uint32_t i = 0; i < w->nb; i++)
        if (w->b[i].used) body_free(&w->b[i]);
    free(w->b);
    free(w->dyn);
    free(w->dynbody);
    free(w->dynfilt);
    free(w->dynobj);
    free(w->run);
    free(w->dyns2);
    free(w->rrun);
    free(w->pin);
    free(w->pmeta);
    free(w->pout);
    memset(w, 0, sizeof(*w));
}

const float *coll_tri(const CollWorld *w, uint32_t key) {
    if (key & COLL_DYN) return w->dyn + 12 * (key & ~COLL_DYN);
    return w->b[key >> COLL_SLOT_SHIFT].tri + 12 * (key & ((1u << COLL_SLOT_SHIFT) - 1));
}
uint32_t coll_tri_body(const CollWorld *w, uint32_t key) {
    if (key & COLL_DYN) return w->dynbody ? w->dynbody[key & ~COLL_DYN] : 0xffffffffu;
    return w->b[key >> COLL_SLOT_SHIFT].id;
}
uint32_t coll_tri_type(const CollWorld *w, uint32_t key) {
    if (key & COLL_DYN) return w->dynfilt ? w->dynfilt[key & ~COLL_DYN] : 0u;
    return w->b[key >> COLL_SLOT_SHIFT].ftype;
}
int32_t coll_tri_dyn(const CollWorld *w, uint32_t key) {
    (void)w;
    return key & COLL_DYN ? (int32_t)(key & ~COLL_DYN) : -1;
}
int32_t coll_tri_obj(const CollWorld *w, uint32_t key) {
    return (key & COLL_DYN) && w->dynobj ? w->dynobj[key & ~COLL_DYN] : -1;
}
int coll_tri_material(const CollWorld *w, uint32_t key) {
    if (key & COLL_DYN) return -1;
    const CollBody *b = &w->b[key >> COLL_SLOT_SHIFT];
    return b->mat ? b->mat[key & ((1u << COLL_SLOT_SHIFT) - 1)] : -1;
}
float coll_tri_radius(const CollWorld *w, uint32_t key) {
    return key & COLL_DYN ? 0.0f : w->b[key >> COLL_SLOT_SHIFT].radius;
}

/* the squared sine of slot k's triangle angle at its first vertex (the ray test's e1, e2): the run's smallest */
static inline void dyn_sin2(CollWorld *w, uint32_t k) {
    const float *o = w->dyn + 12 * k;
    float e1[3], e2[3], nn[3];
    sub(e1, o + 3, o);
    sub(e2, o + 6, o);
    cross(nn, e1, e2);
    float q = dot3(nn, nn) / (dot3(e1, e1) * dot3(e2, e2));
    w->dyns2[k] = q >= 0.0f ? q : 0.0f; /* (NaN: 0, the triangle always tested) */
}
/* a run's summary for the rays, from its triangles, bounds and dyns2 as they are now. A triangle
 * whose normal lies within RAYRUN_TOL of an axis or of its opposite on every coordinate belongs to it; more axes than
 * there is room for, a NaN or infinite coordinate, or a normal that is not one: no summary, the run's triangles looked
 * at one by one as before */
#define RAYRUN_NONE 0xff
#define RAYRUN_TOL  2e-4f
static void ray_run_make(CollWorld *w, uint32_t i) {
    const struct CollDynRun *r = &w->run[i];
    struct CollRayRun *q = &w->rrun[i];
    memset(q, 0, sizeof(*q));
    memcpy(q->mn, r->mn, 12);
    memcpy(q->mx, r->mx, 12);
    q->nax = RAYRUN_NONE;
    if (r->all) return;
    float s2 = INFINITY;
    int na = 0;
    for (uint32_t k = r->i0; k < r->i1; k++) {
        const float *n = w->dyn + 12 * k + 9;
        if (!(fabsf(n[0]) < 1.001f && fabsf(n[1]) < 1.001f && fabsf(n[2]) < 1.001f)) return;
        if (w->dyns2[k] < s2) s2 = w->dyns2[k];
        int j = 0;
        for (; j < na; j++) {
            float x = q->ax[j][0] * (1.0f / 32767.0f), y = q->ax[j][1] * (1.0f / 32767.0f),
                  z = q->ax[j][2] * (1.0f / 32767.0f);
            if (fabsf(n[0] - x) <= RAYRUN_TOL && fabsf(n[1] - y) <= RAYRUN_TOL && fabsf(n[2] - z) <= RAYRUN_TOL) break;
            if (fabsf(n[0] + x) <= RAYRUN_TOL && fabsf(n[1] + y) <= RAYRUN_TOL && fabsf(n[2] + z) <= RAYRUN_TOL) break;
        }
        uint8_t z = (uint8_t)((n[0] == 0.0f) | (n[1] == 0.0f) << 1 | (n[2] == 0.0f) << 2);
        if (j < na) {
            q->z[j] &= z;
            continue;
        }
        if (na == 9) return;
        for (int a = 0; a < 3; a++) {
            float v = n[a] * 32767.0f;
            v = v > 32767.0f ? 32767.0f : v < -32767.0f ? -32767.0f : v;
            q->ax[na][a] = (int16_t)(v < 0.0f ? v - 0.5f : v + 0.5f);
        }
        q->z[na++] = z;
    }
    q->s2 = s2;
    q->nax = (uint8_t)na;
}
/* the moving triangles' runs (CollWorld.run): consecutive triangles of one body and object, at most 32 */
/* same: (GERA) NULL, or per slot 1 when the slot's triangle is the one dyns2 was made from last time (its
 * sin^2, a function of the slot's 9 floats alone, kept) */
static void dyn_runs(CollWorld *w, const uint8_t *same) {
    w->nrun = 0;
    int keep = same && w->dyns2_ok;
    w->dyns2_ok = 0;
    if (w->ndyn > w->runcap) {
        struct CollDynRun *r = realloc(w->run, (size_t)w->ndyn * sizeof(*r));
        float *q = realloc(w->dyns2, (size_t)w->ndyn * sizeof(float));
        if (q) w->dyns2 = q;
        /* (NULL: the rays without the summaries) */
        free(w->rrun);
        w->rrun = malloc((size_t)w->ndyn * sizeof(*w->rrun));
        if (!r || !q) {
            free(w->run);
            w->run = NULL;
            w->runcap = 0;
            return;
        } /* (no runs: every triangle tested) */
        w->run = r;
        w->runcap = w->ndyn;
    }
    for (uint32_t k = 0; k < w->ndyn; k++) {
        struct CollDynRun *r = w->nrun ? &w->run[w->nrun - 1] : NULL;
        if (!r || r->i1 - r->i0 >= 32 || w->dynbody[k] != w->dynbody[r->i0] || w->dynobj[k] != w->dynobj[r->i0]) {
            r = &w->run[w->nrun++];
            r->i0 = k;
            r->all = 0;
            for (int a = 0; a < 3; a++) {
                r->mn[a] = INFINITY;
                r->mx[a] = -INFINITY;
            }
        }
        r->i1 = k + 1;
        const float *o = w->dyn + 12 * k;
        for (int v = 0; v < 9; v++) {
            int a = v % 3;
            if (o[v] != o[v]) r->all = 1;
            if (o[v] < r->mn[a]) r->mn[a] = o[v];
            if (o[v] > r->mx[a]) r->mx[a] = o[v];
        }
        if (keep && same[k]) {
            COLL_PF_N(1, 1);
            continue;
        } /* (the same triangle in the slot: the same sin^2) */
        dyn_sin2(w, k);
    }
    if (w->rrun)
        for (uint32_t i = 0; i < w->nrun; i++) ray_run_make(w, i);
    w->dyns2_ok = 1;
}
/* a run's bounds again over its triangles, as dyn_runs makes them (the same comparisons in the same order) */
static void dyn_run_bounds(CollWorld *w, struct CollDynRun *r) {
    r->all = 0;
    for (int a = 0; a < 3; a++) {
        r->mn[a] = INFINITY;
        r->mx[a] = -INFINITY;
    }
    for (uint32_t k = r->i0; k < r->i1; k++) {
        const float *o = w->dyn + 12 * k;
        for (int v = 0; v < 9; v++) {
            int a = v % 3;
            if (o[v] != o[v]) r->all = 1;
            if (o[v] < r->mn[a]) r->mn[a] = o[v];
            if (o[v] > r->mx[a]) r->mx[a] = o[v];
        }
    }
}
/* GERA: coll_set_dynamic_ex for inputs that differ from the last call's only inside
 * the ranges [rng[2i], rng[2i + 1]) (the caller's guarantee: eagl_objects_dyn_changed), outside them bit for bit the
 * same. Returns 0, having changed nothing, when it cannot be sure of the same result (no complete cache from the last
 * call, a count that differs, a changed input that was or becomes degenerate, or a changed body / filter / object):
 * then call coll_set_dynamic_ex. Otherwise each changed input is set up into the slot it filled last time (no input
 * changed its degenerate state, so every slot is the same), its sin^2 made again, and the runs holding a changed slot
 * (their split depends on the bodies and objects alone, unchanged) get their bounds again: what coll_set_dynamic_ex
 * would leave. */
int coll_update_dynamic(CollWorld *w, const float *tri, uint32_t n, const uint32_t *body, const uint32_t *filt,
                        const int32_t *obj, const uint32_t *rng, int nr) {
    if (!w->pok || w->pn != n || !w->dyns2_ok || !w->run || !w->nrun || n > w->pcap) return 0;
    uint32_t nc = 0;
    for (int i = 0; i < nr; i++) {
        if (rng[2 * i] > rng[2 * i + 1] || rng[2 * i + 1] > n) return 0;
        nc += rng[2 * i + 1] - rng[2 * i];
    }
    float *tmp = malloc((size_t)(nc ? nc : 1) * 48);
    if (!tmp) return 0;
    float mn[3], mx[3];
    uint32_t c = 0;
    /* (1) check: nothing written */
    for (int i = 0; i < nr; i++)
        for (uint32_t k = rng[2 * i]; k < rng[2 * i + 1]; k++, c++) {
            uint32_t bv = body ? body[k] : 0xffffffffu, fv = filt ? filt[k] : 0u,
                     ov = obj ? (uint32_t)obj[k] : 0xffffffffu;
            if (w->pout[k] < 0 || (uint32_t)w->pout[k] >= w->ndyn || w->pmeta[3 * k] != bv ||
                w->pmeta[3 * k + 1] != fv || w->pmeta[3 * k + 2] != ov) {
                free(tmp);
                return 0;
            }
            float *o = tmp + 12 * c;
            memcpy(o, tri + 9 * k, 36);
            if (!tri_setup(o, mn, mx)) {
                free(tmp);
                return 0;
            }
        }
    c = 0;
    for (int i = 0; i < nr; i++)
        for (uint32_t k = rng[2 * i]; k < rng[2 * i + 1]; k++, c++) { /* (2) write */
            uint32_t s = (uint32_t)w->pout[k];
            memcpy(w->dyn + 12 * s, tmp + 12 * c, 48);
            memcpy(w->pin + 9 * k, tri + 9 * k, 36);
            dyn_sin2(w, s);
            uint32_t lo = 0, hi = w->nrun; /* (the run holding slot s) */
            while (hi - lo > 1) {
                uint32_t m = (lo + hi) / 2;
                if (w->run[m].i0 <= s)
                    lo = m;
                else
                    hi = m;
            }
            w->run[lo].all |= 0x100; /* (marked: its bounds again below) */
        }
    free(tmp);
    for (uint32_t r = 0; r < w->nrun; r++)
        if (w->run[r].all & 0x100) {
            dyn_run_bounds(w, &w->run[r]);
            if (w->rrun) ray_run_make(w, r);
        }
    COLL_PF_N(3, nc);
    return 1;
}
void coll_set_dynamic(CollWorld *w, const float *tri, uint32_t n, const uint32_t *body) {
    coll_set_dynamic_ex(w, tri, n, body, NULL, NULL);
}
void coll_set_dynamic_ex(CollWorld *w, const float *tri, uint32_t n, const uint32_t *body, const uint32_t *filt,
                         const int32_t *obj) {
    if (n > w->dyncap) {
        float *d = realloc(w->dyn, (size_t)n * 12 * sizeof(float));
        uint32_t *b = realloc(w->dynbody, (size_t)n * sizeof(uint32_t)),
                 *f = realloc(w->dynfilt, (size_t)n * sizeof(uint32_t));
        int32_t *o = realloc(w->dynobj, (size_t)n * sizeof(int32_t));
        if (d) w->dyn = d;
        if (b) w->dynbody = b;
        if (f) w->dynfilt = f;
        if (o) w->dynobj = o;
        if (!d || !b || !f || !o) return;
        w->dyncap = n;
    }
    if (n && (!w->dynfilt || !w->dynobj)) { /* (first use with a capacity from before) */
        uint32_t c = w->dyncap > n ? w->dyncap : n;
        uint32_t *f = realloc(w->dynfilt, (size_t)c * sizeof(uint32_t));
        int32_t *o = realloc(w->dynobj, (size_t)c * sizeof(int32_t));
        if (f) w->dynfilt = f;
        if (o) w->dynobj = o;
        if (!f || !o) return;
    }
    /* GERA: an input whose 9 floats, body, filter and object are bit for bit the
     * ones it had last time, and whose slot is the one it filled then, would write that slot's same 12 floats and three
     * values again: the slot is left as it is. Exact because (1) only this function writes dyn / dynbody / dynfilt /
     * dynobj; (2) last time nothing wrote that slot after the input did (later valid inputs fill later slots; a
     * degenerate input's setup only scratches the slot after the last valid one); (3) this time nothing has written it
     * yet (`scr`: the slot a degenerate input scratched in this pass). Degenerate inputs always run as before. Without
     * room for the cache: every input runs, as before. */
    uint8_t *same = NULL;
    int inc = 0;
    if (n > w->pcap) {
        float *a = realloc(w->pin, (size_t)n * 36);
        uint32_t *m = realloc(w->pmeta, (size_t)n * 12);
        int32_t *s = realloc(w->pout, (size_t)n * 4);
        if (a) w->pin = a;
        if (m) w->pmeta = m;
        if (s) w->pout = s;
        w->pok = 0;
        if (a && m && s) w->pcap = n;
    }
    if (n <= w->pcap) {
        inc = w->pok && w->pn == n;
        same = malloc(n ? n : 1); /* (per output slot: kept) */
        if (!same) inc = 0;
    }
    int cache = n <= w->pcap;
    w->pok = 0;
    w->ndyn = 0;
    w->ndyn_cast = 0;
    float mn[3], mx[3];
    int64_t scr = -1;
    for (uint32_t k = 0; k < n; k++) {
        uint32_t bv = body ? body[k] : 0xffffffffu, fv = filt ? filt[k] : 0u, ov = obj ? (uint32_t)obj[k] : 0xffffffffu;
        if (inc && w->pout[k] == (int32_t)w->ndyn && (int64_t)w->ndyn != scr &&
            !memcmp(w->pin + 9 * k, tri + 9 * k, 36) && w->pmeta[3 * k] == bv && w->pmeta[3 * k + 1] == fv &&
            w->pmeta[3 * k + 2] == ov) {
            same[w->ndyn] = 1;
            w->ndyn_cast += bv < 0x40000000u; /* (the slot's body: bv, as last time) */
            w->ndyn++;
            COLL_PF_N(0, 1);
            continue;
        }
        if (cache) {
            memcpy(w->pin + 9 * k, tri + 9 * k, 36);
            w->pmeta[3 * k] = bv;
            w->pmeta[3 * k + 1] = fv;
            w->pmeta[3 * k + 2] = ov;
        }
        float *o = w->dyn + 12 * w->ndyn;
        memcpy(o, tri + 9 * k, 36);
        if (!tri_setup(o, mn, mx)) {
            if (cache) w->pout[k] = -1;
            scr = w->ndyn;
            continue;
        }
        if (cache) w->pout[k] = (int32_t)w->ndyn;
        if (same) same[w->ndyn] = 0;
        w->dynbody[w->ndyn] = bv;
        w->ndyn_cast += bv < 0x40000000u;
        w->dynfilt[w->ndyn] = fv;
        w->dynobj[w->ndyn] = obj ? obj[k] : -1;
        w->ndyn++;
    }
    COLL_PF_N(2, n);
    if (cache) {
        w->pn = n;
        w->pok = 1;
    }
    dyn_runs(w, inc ? same : NULL);
    free(same);
}

void coll_set_motion(CollWorld *w, CollMotion *mot, uint32_t n) {
    w->mot = mot;
    w->nmot = n;
}

#ifdef GERA_PROF
int coll_prof_slow;
#endif
static int tri_out(const float *o, const float mn[3], const float mx[3]) {
#ifdef GERA_PROF
    if (coll_prof_slow) { /* (A/B) the library calls */
        for (int a = 0; a < 3; a++)
            if (fmaxf(o[a], fmaxf(o[3 + a], o[6 + a])) < mn[a] || fminf(o[a], fminf(o[3 + a], o[6 + a])) > mx[a])
                return 1;
        return 0;
    }
#endif
    for (int a = 0; a < 3; a++)
        if (max_c99(o[a], max_c99(o[3 + a], o[6 + a])) < mn[a] || min_c99(o[a], min_c99(o[3 + a], o[6 + a])) > mx[a])
            return 1;
    return 0;
}
static int box_meets(const CollBody *b, const float mn[3], const float mx[3]) {
    return !(b->mx[0] < mn[0] || b->mn[0] > mx[0] || b->mx[1] < mn[1] || b->mn[1] > mx[1] || b->mx[2] < mn[2] ||
             b->mn[2] > mx[2]);
}
/* the static triangles near the box, body by body (slot order): a body with MOPP code gives its query's keys in the
 * code's order (node bounds, no exact test, as the engine's agents receive them); a body without code gives
 * every triangle whose bounds meet the box, in index order. Degenerate triangles are left out. */
typedef struct {
    const CollBody *b;
    uint32_t slot;
    CollKeyFn fn;
    void *ctx;
} MoppEmit;
static void mopp_emit(void *c, uint32_t k) {
    const MoppEmit *e = c;
    if (k < e->b->ntri && e->b->ok[k]) e->fn(e->ctx, COLL_KEY(e->slot, k));
}
static void visit_static(const CollWorld *w, const float mn[3], const float mx[3], CollKeyFn fn, void *ctx) {
    for (uint32_t s = 0; s < w->nb; s++) {
        const CollBody *b = &w->b[s];
        if (!b->used || !box_meets(b, mn, mx)) continue;
        if (b->mopp) {
            MoppEmit e = { b, s, fn, ctx };
            eagl_mopp_query_aabb(b->mopp, mn, mx, mopp_emit, &e);
            continue;
        }
        for (uint32_t t = 0; t < b->ntri; t++)
            if (b->ok[t] && !tri_out(b->tri + 12 * t, mn, mx)) fn(ctx, COLL_KEY(s, t));
    }
}
void coll_visit_static_keys(const CollWorld *w, const float mn[3], const float mx[3], CollKeyFn fn, void *ctx) {
    visit_static(w, mn, mx, fn, ctx);
}
void coll_visit_dyn_keys(const CollWorld *w, const float mn[3], const float mx[3], CollKeyFn fn, void *ctx) {
    int slow = !w->run && w->ndyn;
#ifdef GERA_PROF
    slow |= coll_prof_slow;
#endif
    if (slow) {
        for (uint32_t k = 0; k < w->ndyn; k++)
            if (!tri_out(w->dyn + 12 * k, mn, mx)) fn(ctx, COLL_DYN | k);
        return;
    }
    /* a run whose bounds miss the box on an axis: each of its triangles misses it there too (tri_out's test) */
    for (uint32_t r = 0; r < w->nrun; r++) {
        const struct CollDynRun *g = &w->run[r];
        if (!g->all && (g->mx[0] < mn[0] || g->mn[0] > mx[0] || g->mx[1] < mn[1] || g->mn[1] > mx[1] ||
                        g->mx[2] < mn[2] || g->mn[2] > mx[2]))
            continue;
        for (uint32_t k = g->i0; k < g->i1; k++)
            if (!tri_out(w->dyn + 12 * k, mn, mx)) fn(ctx, COLL_DYN | k);
    }
}
void coll_visit_keys(const CollWorld *w, const float mn[3], const float mx[3], CollKeyFn fn, void *ctx) {
    coll_visit_static_keys(w, mn, mx, fn, ctx);
    coll_visit_dyn_keys(w, mn, mx, fn, ctx);
}
typedef struct {
    const CollWorld *w;
    CollTriFn fn;
    void *ctx;
} VisitAdapt;
static void visit_adapt(void *c, uint32_t key) {
    const VisitAdapt *v = c;
    v->fn(v->ctx, coll_tri(v->w, key), coll_tri_type(v->w, key), coll_tri_body(v->w, key));
}
void coll_visit_aabb(const CollWorld *w, const float mn[3], const float mx[3], CollTriFn fn, void *ctx) {
    VisitAdapt v = { w, fn, ctx };
    coll_visit_keys(w, mn, mx, visit_adapt, &v);
}

/* GERA's NPC floor probe (not an engine query): the floors under (x, y) between zbot and ztop, the highest */
typedef struct {
    const CollWorld *w;
    float x, y, ztop, zbot, minnz, best;
    int found;
} FloorCtx;
static void floor_key(void *c, uint32_t key) {
    FloorCtx *f = c;
    const float *o = coll_tri(f->w, key);
    float x = f->x, y = f->y;
    if (x < fminf(o[0], fminf(o[3], o[6])) || x > fmaxf(o[0], fmaxf(o[3], o[6])) ||
        y < fminf(o[1], fminf(o[4], o[7])) || y > fmaxf(o[1], fmaxf(o[4], o[7])))
        return;
    if (fabsf(o[11]) < f->minnz) return; /* walls / steep slopes are not floors */
    /* barycentric in x/y */
    float v0x = o[3] - o[0], v0y = o[4] - o[1], v1x = o[6] - o[0], v1y = o[7] - o[1], px = x - o[0], py = y - o[1];
    float den = v0x * v1y - v1x * v0y;
    if (fabsf(den) < 1e-9f) return;
    float u = (px * v1y - v1x * py) / den, v = (v0x * py - px * v0y) / den;
    if (u < -1e-5f || v < -1e-5f || u + v > 1 + 1e-5f) return;
    float z = o[2] + u * (o[5] - o[2]) + v * (o[8] - o[2]);
    if (z <= f->ztop && z >= f->zbot && z > f->best) {
        f->best = z;
        f->found = 1;
    }
}
int coll_floor(const CollWorld *w, float x, float y, float ztop, float zbot, const PlayerTuning *t, float *zout) {
    FloorCtx f = { w, x, y, ztop, zbot, t->min_floor_nz, -INFINITY, 0 };
    float mn[3] = { x, y, zbot }, mx[3] = { x, y, ztop };
    coll_visit_keys(w, mn, mx, floor_key, &f);
    if (f.found) *zout = f.best;
    return f.found;
}

/* segment a + t (b - a), 0 < t < 1, against a triangle (Moller-Trumbore, both sides) */
static int seg_tri(const float *a, const float *d, const float *o) {
    float e1[3], e2[3], p[3], q[3], s[3];
    sub(e1, o + 3, o);
    sub(e2, o + 6, o);
    cross(p, d, e2);
    float det = dot3(e1, p);
    if (fabsf(det) < 1e-12f) return 0;
    float inv = 1.0f / det;
    sub(s, a, o);
    float u = dot3(s, p) * inv;
    if (u < 0.0f || u > 1.0f) return 0;
    cross(q, s, e1);
    float v = dot3(d, q) * inv;
    if (v < 0.0f || u + v > 1.0f) return 0;
    float t = dot3(e2, q) * inv;
    return t > 1e-4f && t < 1.0f - 1e-4f;
}
/* the same segment, the nearest hit: its fraction along the segment (1 = none) */
static float seg_tri_t(const float *a, const float *d, const float *o) {
    float e1[3], e2[3], p[3], q[3], s[3];
    sub(e1, o + 3, o);
    sub(e2, o + 6, o);
    cross(p, d, e2);
    float det = dot3(e1, p);
    if (fabsf(det) < 1e-12f) return 1.0f;
    float inv = 1.0f / det;
    sub(s, a, o);
    float u = dot3(s, p) * inv;
    if (u < 0.0f || u > 1.0f) return 1.0f;
    cross(q, s, e1);
    float v = dot3(d, q) * inv;
    if (v < 0.0f || u + v > 1.0f) return 1.0f;
    float t = dot3(e2, q) * inv;
    return t > 1e-4f && t < 1.0f - 1e-4f ? t : 1.0f;
}
/* A ray through the fixed bodies: each body the segment's bounds meet (and the filter lets through), its MOPP cast
 * (the segment clipped through the tree, nearer children first, farther ones skipped behind a hit) or every
 * triangle; the nearest hit over all bodies (best: the fraction, shared as the world cast's output is). The triangle
 * test is GERA's (Moller-Trumbore), not Havok's hkTriangleShape cast. */
typedef struct {
    const CollBody *b;
    const float *a, *d;
    const float *bt;
    uint32_t bb;
    int any;
    int mat;
} RayCtx;
static void ray_key(void *c, uint32_t k, float *best) {
    RayCtx *r = c;
    if (k >= r->b->ntri || !r->b->ok[k]) return;
    const float *o = r->b->tri + 12 * k;
    float h = r->any ? (seg_tri(r->a, r->d, o) ? 0.0f : 1.0f) : seg_tri_t(r->a, r->d, o);
    if (h < *best) {
        *best = h;
        r->bt = o;
        r->bb = r->b->id;
        r->mat = r->b->mat ? r->b->mat[k] : -1;
    }
}
/* mode: 0 the sight bodies, 1 any hit on the sight bodies, 2 the bodies a layer collides with */
#ifdef GERA_PROF
/* the ray split, profile builds: the caller's tag (set around a call), and per tag: rays,
 * us in all, us in the static bodies, us in the moving triangles, moving triangles tested, static bodies cast, those
 * whose box misses the box of the segment cut at the ray's final hit (and their us), moving triangles tested in runs
 * whose bounds miss that box, rays that hit, the hit fraction's sum (x 1000) */
int coll_ray_tag;
uint64_t coll_ray_split[COLL_RAY_TAGS][12];
#ifdef __vita__
#include <psp2/kernel/processmgr.h>
#define RS_CLK() sceKernelGetProcessTimeWide()
#else
#define RS_CLK() ((uint64_t)0)
#endif
static uint32_t rs_n, rs_body[64];
static uint64_t rs_us[64];
#endif
static float rays_static_m(const CollWorld *w, const float a[3], const float b[3], int mode, uint32_t layer,
                           const float **bt, uint32_t *bb, int *mat) {
    float d[3];
    sub(d, b, a);
    float mn[3], mx[3];
    for (int k = 0; k < 3; k++) {
        mn[k] = fminf(a[k], b[k]);
        mx[k] = fmaxf(a[k], b[k]);
    }
    float best = 1.0f;
#ifdef GERA_PROF
    rs_n = 0;
#endif
    RayCtx r = { NULL, a, d, NULL, 0xffffffffu, mode == 1, -1 };
    for (uint32_t s = 0; s < w->nb && best > 0.0f; s++) {
        const CollBody *body = &w->b[s];
        if (!body->used || !box_meets(body, mn, mx)) continue;
        if (mode == 2 ? !coll_filter(layer, body->ftype) : !body->sight) continue;
        r.b = body;
#ifdef GERA_PROF
        uint64_t bt0 = RS_CLK();
#endif
        if (body->mopp)
            eagl_mopp_cast_ray(body->mopp, a, b, &best, ray_key, &r);
        else
            for (uint32_t t = 0; t < body->ntri && best > 0.0f; t++) ray_key(&r, t, &best);
#ifdef GERA_PROF
        if (rs_n < 64) {
            rs_body[rs_n] = s;
            rs_us[rs_n] = RS_CLK() - bt0;
            rs_n++;
        }
#endif
    }
    if (bt) *bt = r.bt;
    if (bb) *bb = r.bb;
    if (mat) *mat = r.mat;
    return best;
}
/* a static triangle's key from its address */
static uint32_t static_key(const CollWorld *w, const float *t) {
    for (uint32_t s = 0; s < w->nb; s++) {
        const CollBody *b = &w->b[s];
        if (b->used && b->tri && t >= b->tri && t < b->tri + 12 * (size_t)b->ntri)
            return COLL_KEY(s, (uint32_t)((t - b->tri) / 12));
    }
    return 0;
}
static float rays_static(const CollWorld *w, const float a[3], const float b[3], int mode, uint32_t layer,
                         const float **bt, uint32_t *bb) {
    return rays_static_m(w, a, b, mode, layer, bt, bb, NULL);
}
/* a moving triangle blocks the sight ray (layer 32) unless its filter does not pair with it (an AISeeThrough object's
 * 37; 0xff never appears: such triangles are not in the list). */
static int dyn_sees(const CollWorld *w, uint32_t k) {
    return !w->dynfilt || coll_filter(32, w->dynfilt[k]);
}
/* (GERA) which moving triangles a ray must test, run by run (CollWorld.run: up to 32
 * consecutive triangles of one body and object, with their bounds). The ray test (seg_tri / seg_tri_t) reports a hit
 * only on a triangle within its rounding error of the segment, and that error is at most about c eps L / (sin phi sin
 * theta): phi the triangle's angle at its first vertex (CollWorld.dyns2: sin^2), theta the segment's angle to its
 * plane, L = |s| + |e1| + |e2| + |d| (the lengths the test multiplies; L1 bounds here, >= them). A segment almost in a
 * triangle's plane can so report a hit metres away, and the old loop reported it. So a triangle is skipped only when
 * both:
 *  - its run's bounds lie apart from the segment's on some axis by sep > the margin g (1 cm + 1e-5 of the largest
 *    coordinate: the coordinates' own rounding);
 *  - sin phi sin theta > K eps L / D, D = sep - g + 1 cm, K = RAY_CULL_K: 64 times the largest c on the host checks
 *    (0.74).
 * The triangles tested are tested in index order with the same function, so every result (the first nearest, its key,
 * normal and fraction) is the old loop's. g_coll_ray_cull 0 (or no runs): every triangle, as before. */
int g_coll_ray_cull = 1;
#ifdef GERA_PROF
uint64_t coll_ray_pfc[3]; /* rays; moving triangles tested; us in the rays */
#ifdef __vita__
#include <psp2/kernel/processmgr.h>
#define RAY_PF_T0 uint64_t rt0_ = sceKernelGetProcessTimeWide()
#define RAY_PF_T1                                                                                                      \
    do {                                                                                                               \
        uint64_t e_ = sceKernelGetProcessTimeWide() - rt0_;                                                            \
        coll_ray_pfc[2] += e_;                                                                                         \
        coll_ray_split[coll_ray_tag >= 0 && coll_ray_tag < COLL_RAY_TAGS ? coll_ray_tag : 0][1] += e_;                 \
        coll_ray_split[coll_ray_tag >= 0 && coll_ray_tag < COLL_RAY_TAGS ? coll_ray_tag : 0][0]++;                     \
    } while (0)
#else
#define RAY_PF_T0 ((void)0)
#define RAY_PF_T1 ((void)0)
#endif
#endif
#ifndef RAY_CULL_K
#define RAY_CULL_K 64.0f
#endif
typedef struct {
    float mn[3], mx[3], d[3], dl2, d1, g, big;
    unsigned dz;
} RayCull;
static int ray_cull_init(RayCull *c, const CollWorld *w, const float a[3], const float b[3]) {
    if (!g_coll_ray_cull || !w->run || !w->nrun || !w->dyns2) return 0;
    float big = 0.0f;
    for (int k = 0; k < 3; k++) {
        c->mn[k] = fminf(a[k], b[k]);
        c->mx[k] = fmaxf(a[k], b[k]);
        c->d[k] = b[k] - a[k];
        float m = fmaxf(fabsf(a[k]), fabsf(b[k]));
        if (m > big) big = m;
    }
    c->big = big;
    c->g = 0.01f + big * 1e-5f;
    c->dl2 = dot3(c->d, c->d);
    c->d1 = fabsf(c->d[0]) + fabsf(c->d[1]) + fabsf(c->d[2]);
    c->dz = (c->d[0] != 0.0f) | (c->d[1] != 0.0f) << 1 | (c->d[2] != 0.0f) << 2; /* (a NaN counts as not 0) */
    return 1;
}
/* the same cull for a nearest-hit query that already holds a hit at fraction cut (the
 * static bodies'): the runs are culled against the box of the segment's part before the cut, a + [0, cut] d, instead of
 * the whole segment's. Everything else stays the whole segment's: d, |d|^2 and |d|'s L1 (the test's arithmetic, the
 * axes' tolerance), L (in run_thr / ray_run_out: |d|'s full length) and the margin g (from a's and b's coordinates; the
 * cut point lies between them). A triangle so left out has no computed hit below cut (seg_tri_t: h < cut), which is all
 * a query needs that keeps only an h < best <= cut.
 * cut >= 1, NaN, or g_coll_ray_cut 0: the whole segment, as before. */
int g_coll_ray_cut = 1;
static int ray_cull_init_cut(RayCull *c, const CollWorld *w, const float a[3], const float b[3], float cut) {
    if (!ray_cull_init(c, w, a, b)) return 0;
    if (!g_coll_ray_cut || !(cut >= 0.0f && cut < 1.0f)) return 1;
    for (int k = 0; k < 3; k++) {
        float e = a[k] + cut * c->d[k];
        c->mn[k] = fminf(a[k], e);
        c->mx[k] = fmaxf(a[k], e);
    }
    return 1;
}
/* a run: -1 every triangle tested, else thr: a triangle is tested unless (n . d)^2 sin^2 phi > thr |d|^2 (n its unit
 * normal) */
static float run_thr(const RayCull *c, const struct CollDynRun *r, const float a[3]) {
    if (r->all) return -1.0f;
    float sep = -INFINITY, rb = 0.0f;
    for (int k = 0; k < 3; k++) {
        sep = fmaxf(sep, fmaxf(r->mn[k] - c->mx[k], c->mn[k] - r->mx[k]));
        rb = fmaxf(rb, fmaxf(fabsf(r->mn[k]), fabsf(r->mx[k])));
    }
    float g = c->g + rb * 1e-5f;
    if (!(sep > g)) return -1.0f; /* (near the segment, or NaN / infinite bounds) */
    float L = 0.0f;               /* L1 bounds (>= the lengths): |s|, 2 x |e|, |d| */
    for (int k = 0; k < 3; k++)
        L += fmaxf(fabsf(a[k] - r->mn[k]), fabsf(a[k] - r->mx[k])) + 2.0f * (r->mx[k] - r->mn[k]) + fabsf(c->d[k]);
    float x = RAY_CULL_K * 5.9604645e-8f * L / (sep - g + 0.01f);
    float thr = x * x;               /* (K eps L / D)^2 */
    return thr < 1.0f ? thr : -1.0f; /* (NaN, infinite or >= 1: every triangle) */
}
static inline int tri_tested(const RayCull *c, const float *o, float s2, float thr) {
    float nd = o[9] * c->d[0] + o[10] * c->d[1] + o[11] * c->d[2];
    return !(nd * nd * s2 > thr * c->dl2);
}
/* 1: no triangle of the run can matter: each one would be left out by run_thr and tri_tested, or
 * its n . d is exactly 0 (the ray runs only along coordinates its normal has none of: a vertical ray and an upright
 * wall), and every query counts only faces with n . d < 0. Found from the run's summary alone (a cold triangle costs
 * the Vita ~0.35 us to look at, and a level has ~1000). The bounds' part is run_thr's own arithmetic. A triangle's n .
 * d is at least the axis's less m: 2e-4 (RAYRUN_TOL) and the rounding of both products (a few 1e-7), each times |d|'s
 * L1 length, with a quarter to spare; every comparison is false on a NaN: not left out */
#ifdef RAYRUN_TEST
/* (tools/tests/rayruns_test.c: 0 the rays without the summaries) */
int g_coll_ray_sum = 1;
#else
#define g_coll_ray_sum 1
#endif
static inline float max_f(float x, float y) {
    return x > y ? x : y;
}
static inline int ray_run_out(const RayCull *c, const struct CollRayRun *r, const float a[3]) {
    if (r->nax == RAYRUN_NONE) return 0;
    float sep = max_f(r->mn[0] - c->mx[0], c->mn[0] - r->mx[0]);
    sep = max_f(sep, max_f(r->mn[1] - c->mx[1], c->mn[1] - r->mx[1]));
    sep = max_f(sep, max_f(r->mn[2] - c->mx[2], c->mn[2] - r->mx[2]));
    if (!(sep > c->g)) return 0; /* (the margin below is larger) */
    float rb = 0.0f, L = 0.0f;
    for (int k = 0; k < 3; k++) {
        rb = max_f(rb, max_f(fabsf(r->mn[k]), fabsf(r->mx[k])));
        L += max_f(fabsf(a[k] - r->mn[k]), fabsf(a[k] - r->mx[k])) + 2.0f * (r->mx[k] - r->mn[k]) + fabsf(c->d[k]);
    }
    float g = c->g + rb * 1e-5f;
    if (!(sep > g)) return 0;
    float x = RAY_CULL_K * 5.9604645e-8f * L / (sep - g + 0.01f), thr = x * x;
    if (!(thr < 1.0f)) return 0;
    float lim = thr * c->dl2 * 1.0001f, m = c->d1 * (1.25f * RAYRUN_TOL);
    for (int i = 0; i < r->nax; i++) {
        if (!(c->dz & ~r->z[i])) continue; /* (n . d = 0) */
        float nd =
            fabsf((r->ax[i][0] * c->d[0] + r->ax[i][1] * c->d[1] + r->ax[i][2] * c->d[2]) * (1.0f / 32767.0f)) - m;
        if (!(nd > 0.0f && nd * nd * r->s2 > lim)) return 0;
    }
    return 1;
}
#ifdef GERA_PROF
#define RAY_PF_TRI(n)                                                                                                  \
    (coll_ray_pfc[1] += (n),                                                                                           \
     coll_ray_split[coll_ray_tag >= 0 && coll_ray_tag < COLL_RAY_TAGS ? coll_ray_tag : 0][4] += (n))
#else
#define RAY_PF_TRI(n) ((void)0)
#endif
#define DYN_FOR_RAY(w, a, b, BODY)                                                                                     \
    do {                                                                                                               \
        RayCull rc_;                                                                                                   \
        if (!ray_cull_init(&rc_, (w), (a), (b))) {                                                                     \
            RAY_PF_TRI((w)->ndyn);                                                                                     \
            for (uint32_t k = 0; k < (w)->ndyn; k++) {                                                                 \
                BODY                                                                                                   \
            }                                                                                                          \
            break;                                                                                                     \
        }                                                                                                              \
        const struct CollRayRun *rr_ = g_coll_ray_sum ? (w)->rrun : NULL;                                              \
        for (uint32_t r_ = 0; r_ < (w)->nrun; r_++) {                                                                  \
            if (rr_ && ray_run_out(&rc_, &rr_[r_], (a))) continue;                                                     \
            const struct CollDynRun *run_ = &(w)->run[r_];                                                             \
            float thr_ = run_thr(&rc_, run_, (a));                                                                     \
            if (thr_ < 0.0f) {                                                                                         \
                RAY_PF_TRI(run_->i1 - run_->i0);                                                                       \
                for (uint32_t k = run_->i0; k < run_->i1; k++) {                                                       \
                    BODY                                                                                               \
                }                                                                                                      \
            } else                                                                                                     \
                for (uint32_t k = run_->i0; k < run_->i1; k++)                                                         \
                    if (tri_tested(&rc_, (w)->dyn + 12 * k, (w)->dyns2[k], thr_)) {                                    \
                        RAY_PF_TRI(1);                                                                                 \
                        BODY                                                                                           \
                    }                                                                                                  \
        }                                                                                                              \
    } while (0)
#ifdef GERA_PROF
/* (the split) after a ray: its static / moving times, and what a cut at the final hit could have left out (measurement
 * only: nothing here changes a result) */
static void ray_split_note(const CollWorld *w, const float a[3], const float b[3], float best, uint64_t us_static,
                           uint64_t us_moving) {
    int t = coll_ray_tag >= 0 && coll_ray_tag < COLL_RAY_TAGS ? coll_ray_tag : 0;
    uint64_t *q = coll_ray_split[t];
    q[2] += us_static;
    q[3] += us_moving;
    q[5] += rs_n;
    float f = best < 1.0f ? best : 1.0f, mn[3], mx[3];
    for (int k = 0; k < 3; k++) {
        float c = a[k] + f * (b[k] - a[k]);
        mn[k] = fminf(a[k], c) - 0.01f;
        mx[k] = fmaxf(a[k], c) + 0.01f;
    }
    for (uint32_t i = 0; i < rs_n; i++)
        if (!box_meets(&w->b[rs_body[i]], mn, mx)) {
            q[6]++;
            q[7] += rs_us[i];
        }
    if (w->run && w->rrun) {
        RayCull rc;
        if (ray_cull_init(&rc, w, a, b))
            for (uint32_t r = 0; r < w->nrun; r++) {
                const struct CollRayRun *rr = &w->rrun[r];
                if (ray_run_out(&rc, rr, a)) continue;
                int apart = 0;
                for (int k = 0; k < 3; k++)
                    if (rr->mx[k] < mn[k] || rr->mn[k] > mx[k]) apart = 1;
                if (apart) q[8] += w->run[r].i1 - w->run[r].i0;
            }
    }
    if (best < 1.0f) {
        q[9]++;
        q[10] += (uint64_t)(best * 1000.0f);
    }
}
#define RS_T(v)                         uint64_t v = RS_CLK()
#define RS_NOTE(a, b, best, t0, t1, t2) ray_split_note(w, (a), (b), (best), (t1) - (t0), (t2) - (t1))
#else
#define RS_T(v)                         ((void)0)
#define RS_NOTE(a, b, best, t0, t1, t2) ((void)0)
#endif
/* DYN_FOR_RAY for a nearest-hit query holding a hit at fraction cut: runs culled against the part before
 * the cut (ray_cull_init_cut); the triangles tested in the same order with the same test */
#define DYN_FOR_RAY_CUT(w, a, b, cut, BODY)                                                                            \
    do {                                                                                                               \
        RayCull rc_;                                                                                                   \
        if (!ray_cull_init_cut(&rc_, (w), (a), (b), (cut))) {                                                          \
            RAY_PF_TRI((w)->ndyn);                                                                                     \
            for (uint32_t k = 0; k < (w)->ndyn; k++) {                                                                 \
                BODY                                                                                                   \
            }                                                                                                          \
            break;                                                                                                     \
        }                                                                                                              \
        const struct CollRayRun *rr_ = g_coll_ray_sum ? (w)->rrun : NULL;                                              \
        for (uint32_t r_ = 0; r_ < (w)->nrun; r_++) {                                                                  \
            if (rr_ && ray_run_out(&rc_, &rr_[r_], (a))) continue;                                                     \
            const struct CollDynRun *run_ = &(w)->run[r_];                                                             \
            float thr_ = run_thr(&rc_, run_, (a));                                                                     \
            if (thr_ < 0.0f) {                                                                                         \
                RAY_PF_TRI(run_->i1 - run_->i0);                                                                       \
                for (uint32_t k = run_->i0; k < run_->i1; k++) {                                                       \
                    BODY                                                                                               \
                }                                                                                                      \
            } else                                                                                                     \
                for (uint32_t k = run_->i0; k < run_->i1; k++)                                                         \
                    if (tri_tested(&rc_, (w)->dyn + 12 * k, (w)->dyns2[k], thr_)) {                                    \
                        RAY_PF_TRI(1);                                                                                 \
                        BODY                                                                                           \
                    }                                                                                                  \
        }                                                                                                              \
    } while (0)
/* skip: an object whose moving triangles the ray ignores (-1 none): the original entities' put their bodies on the
 * ray's ignore list (read by the filter); a composite's every bone proxy's body */
static int sight_blocked(const CollWorld *w, const float a[3], const float b[3], int32_t skip) {
    RS_T(st0);
    if (rays_static(w, a, b, 1, 0, NULL, NULL) < 1.0f) {
        RS_T(st1);
        RS_NOTE(a, b, 0.5f, st0, st1, st1);
        return 1;
    }
    RS_T(st1);
    float d[3];
    sub(d, b, a);
    int hit = 0;
    /* moving boxes count only on their entering faces, as layer_ray_key: the original's sight ray casts
     * against the same keyframed hkBoxShape bodies (a start inside a box misses it). A vehicle node's cover
     * rays (from the node + 1.0 / 1.7) start inside the hull of a helicopter hovering at that node */
    DYN_FOR_RAY(
        w, a, b,
        if (dot3(w->dyn + 12 * k + 9, d) < 0.0f && dyn_sees(w, k) &&
            !(skip >= 0 && w->dynobj && w->dynobj[k] == skip) && seg_tri(a, d, w->dyn + 12 * k)) {
            hit = 1;
            goto done;
        });
done:
    {
        RS_T(st2);
        RS_NOTE(a, b, hit ? 0.5f : 1.0f, st0, st1, st2);
    }
    return hit;
}
static int sight_ray(const CollWorld *w, const float a[3], const float b[3], float *dist) {
    float d[3];
    sub(d, b, a);
    RS_T(st0);
    float best = rays_static(w, a, b, 0, 0, NULL, NULL);
    RS_T(st1);
    const float cut = best; /* (only an h < best can change the result) */
    DYN_FOR_RAY_CUT(
        w, a, b, cut, if (dot3(w->dyn + 12 * k + 9, d) < 0.0f && dyn_sees(w, k)) {
            float h = seg_tri_t(a, d, w->dyn + 12 * k);
            if (h < best) best = h;
        });
    {
        RS_T(st2);
        RS_NOTE(a, b, best, st0, st1, st2);
    }
    if (dist) *dist = best * sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    return best < 1.0f;
}

/* 53 layers, triangular (row b: b * (b + 1) / 2 + a, a <= b); never changed at run time */
static const char PAIR[] = "1101111110110001110001111000110100001111011111000010100110100000001110000000001101"
                           "0000000001000100000100011111011101010111000000000000001010000000111000010001101001"
                           "1100000101000000000000000011001101001010000000101010000010000000000110000000000000"
                           "0000000100001000001000000000001000010000011000000000001011111110111010000000000111"
                           "1111100111010000000000011000000000000000000000000010100000000000000000000000001000"
                           "0100000100000000000000000100010010010000000000000000000100010000010000000000000000"
                           "0000110000000000000000000000000000001100000000000000000000000000000001100000000000"
                           "0000000000000000000001110001010100000000000000000010000010110010100000010000100010"
                           "1000011100100011010011000100011000101000001100010111111101100010001100010100001011"
                           "0001001111110110001000110001010000011000001010110100110001000110001010000011000000"
                           "1011111110110001000110001010000111000000000000000000000000000000000000000000000001"
                           "0110000000111001000010110010000000110010000011000000010000100001011001000000011001"
                           "0000001100000000000000101010000000000000010100100001100000000000000101010000000000"
                           "0000101001000001100000000000000101010000000000000010100100000011000000000000001010"
                           "1000000000000001010010000000110000000000000010101000000000000001010010000000010101"
                           "1011010101000000000110000001010000000000000001101101110101010000000001100000000110"
                           "1101000000000010001100001100000000000000000000000000000000000000001100000000000000"
                           "0000000000000000000011110000000000000";
/* Havok's pair filter on collision-filter values: positive values are layers (0xff: none); a negative value
 * 0x80000000 | bits (a .cdb section type) stands for layers 35 (bit 0), 36 (1), 37 (2), 38 (0x20), 39 (0x40), 40
 * (0x10), all of which must pair with the other value; 0x80000080 pairs as layer 1 but never with layer 34.
 * Two negative values never collide. */
static int pair_l(uint32_t a, uint32_t b) {
    if (a > b) {
        uint32_t t = a;
        a = b;
        b = t;
    }
    return b <= 52 && PAIR[b * (b + 1) / 2 + a] == '1';
}
int coll_filter(uint32_t p, uint32_t q) {
    if ((int32_t)p < 0 && (int32_t)q < 0) return 0;
    uint32_t pos = q, neg = p;
    if ((int32_t)q < 0) {
        pos = p;
        neg = q;
    }
    if ((int32_t)neg >= 0) return neg != 0xff && pos != 0xff && pair_l(neg, pos);
    int r = 1;
    if (neg == 0x80000080u) r = pos == 0x22 ? 0 : pair_l(1, pos);
    if ((neg & 0x80000001u) == 0x80000001u) r &= pair_l(35, pos);
    if ((neg & 0x80000002u) == 0x80000002u) r &= pair_l(36, pos);
    if ((neg & 0x80000020u) == 0x80000020u) r &= pair_l(38, pos);
    if ((neg & 0x80000040u) == 0x80000040u) r &= pair_l(39, pos);
    if ((neg & 0x80000004u) == 0x80000004u) r &= pair_l(37, pos);
    if ((neg & 0x80000010u) == 0x80000010u) r &= pair_l(40, pos);
    return r;
}

/* A Havok world ray cast on one collision layer against the static triangles (each its
 * .cdb section's filter value; placed objects' boxes 1) and the moving triangles (their objects' filters): the nearest
 * hit's fraction in [0, 1) and the triangle normal turned towards the ray's start. 1 when something is hit. */
int coll_layer_ray(const CollWorld *w, const float a[3], const float b[3], uint32_t layer, float *frac, float n[3]) {
    return coll_layer_ray_body(w, a, b, layer, frac, n, NULL);
}
int coll_layer_ray_body(const CollWorld *w, const float a[3], const float b[3], uint32_t layer, float *frac, float n[3],
                        uint32_t *body) {
    return coll_layer_ray_mat(w, a, b, layer, frac, n, body, NULL);
}
int coll_layer_ray_mat(const CollWorld *w, const float a[3], const float b[3], uint32_t layer, float *frac, float n[3],
                       uint32_t *body, int *material) {
    uint32_t key = 0;
    int r = coll_layer_ray_key(w, a, b, layer, frac, n, &key, material, -1);
    if (r && body) *body = coll_tri_body(w, key);
    return r;
}
static int layer_ray_key(const CollWorld *w, const float a[3], const float b[3], uint32_t layer, float *frac,
                         float n[3], uint32_t *key, int *material, int32_t skip_obj) {
    float d[3];
    sub(d, b, a);
    const float *bt = NULL;
    uint32_t bb = 0xffffffffu, kk = 0;
    int mt = -1;
    RS_T(st0);
    float best = rays_static_m(w, a, b, 2, layer, &bt, &bb, &mt);
    RS_T(st1);
    if (bt) kk = static_key(w, bt);
    const float cut = best; /* (only an h < best can change the result) */
    /* the moving triangles are boxes (12 outward-facing triangles each: .mcd boxes and the model boxes, add_boxes;
     * checked on all 20 campaign levels) whose bodies the original casts against with hkBoxShape::castRay: a
     * ray whose start lies inside the box misses it (the ends' masks: none outside), otherwise the hit is the
     * entering face. So only faces turned against the ray count (the 1_40 helicopter's wing guns sit inside its JO_Hull
     * box, and every round stopped on that box's far face) */
    DYN_FOR_RAY_CUT(w, a, b, cut, { /* (index order: the same first-nearest) */
                                    if (dot3(w->dyn + 12 * k + 9, d) < 0.0f &&
                                        coll_filter(layer, w->dynfilt ? w->dynfilt[k] : 0u) &&
                                        !(skip_obj >= 0 && w->dynobj && w->dynobj[k] == skip_obj)) {
                                        float h = seg_tri_t(a, d, w->dyn + 12 * k);
                                        if (h < best) {
                                            best = h;
                                            bt = w->dyn + 12 * k;
                                            kk = COLL_DYN | k;
                                            mt = -1;
                                        }
                                    }
    });
    {
        RS_T(st2);
        RS_NOTE(a, b, best, st0, st1, st2);
    }
    if (!bt) return 0;
    if (frac) *frac = best;
    if (key) *key = kk;
    if (material) *material = mt;
    if (n) {
        float s = dot3(bt + 9, d) > 0.0f ? -1.0f : 1.0f;
        for (int i = 0; i < 3; i++) n[i] = bt[9 + i] * s;
    }
    return 1;
}

/* the queries; profile builds count and time them */
#if defined(GERA_LOG) && !defined(GERA_PROF)
/* (logging builds: the 1_40 lobby squad's "no shot" bug) every ray run both ways; each difference logged
 * (the first 80), and a count every 20000 rays */
void (*coll_ray_log)(const char *line);
static uint64_t rcl_n, rcl_diff;
static void rcl_note(const char *kind, const float a[3], const float b[3], int r1, int r2, float x1, float x2) {
    char t[300];
    rcl_n++;
    if (r1 != r2 || memcmp(&x1, &x2, 4)) {
        rcl_diff++;
        if (coll_ray_log && rcl_diff <= 80) {
            snprintf(
                t, sizeof t,
                "ray cull check: %s DIFFERS (cull %s): (%.3f %.3f %.3f) -> (%.3f %.3f %.3f): %d / %.6f with the current "
                "setting, %d / %.6f the other way",
                kind, g_coll_ray_cull ? "on" : "off", a[0], a[1], a[2], b[0], b[1], b[2], r1, x1, r2, x2);
            coll_ray_log(t);
        }
    }
    if (coll_ray_log && rcl_n % 20000 == 0) {
        snprintf(t, sizeof t, "ray cull check: %llu rays tested both ways, %llu differ (cull %s)",
                 (unsigned long long)rcl_n, (unsigned long long)rcl_diff, g_coll_ray_cull ? "on" : "off");
        coll_ray_log(t);
    }
}
#endif
#ifdef GERA_LOG
/* (logging builds: the 1_40 lobby squad's cover rays) sight_ray's nearest hit, with its triangle key */
int coll_sight_ray_why(const CollWorld *w, const float a[3], const float b[3], float *frac, uint32_t *key) {
    float d[3];
    sub(d, b, a);
    const float *bt = NULL;
    float best = rays_static(w, a, b, 0, 0, &bt, NULL);
    uint32_t kk = bt ? static_key(w, bt) : 0;
    for (uint32_t k = 0; k < w->ndyn; k++)
        if (dot3(w->dyn + 12 * k + 9, d) < 0.0f && dyn_sees(w, k)) {
            float h = seg_tri_t(a, d, w->dyn + 12 * k);
            if (h < best) {
                best = h;
                kk = COLL_DYN | k;
            }
        }
    if (frac) *frac = best;
    if (key) *key = kk;
    return best < 1.0f;
}
#endif
int coll_sight_blocked(const CollWorld *w, const float a[3], const float b[3]) {
    return coll_sight_blocked_skip(w, a, b, -1);
}
int coll_sight_blocked_skip(const CollWorld *w, const float a[3], const float b[3], int32_t skip) {
#ifdef GERA_PROF
    RAY_PF_T0;
#endif
    int r = sight_blocked(w, a, b, skip);
#ifdef GERA_PROF
    RAY_PF_T1;
#endif
#if defined(GERA_LOG) && !defined(GERA_PROF)
    {
        g_coll_ray_cull = !g_coll_ray_cull;
        int r2 = sight_blocked(w, a, b, skip);
        g_coll_ray_cull = !g_coll_ray_cull;
        rcl_note("sight_blocked", a, b, r, r2, 0.0f, 0.0f);
    }
#endif
#ifdef GERA_PROF
    coll_ray_pfc[0]++;
#endif
    return r;
}
int coll_sight_ray(const CollWorld *w, const float a[3], const float b[3], float *dist) {
#ifdef GERA_PROF
    float d1 = -1.0f;
    RAY_PF_T0;
    int r = sight_ray(w, a, b, &d1);
    RAY_PF_T1;
    if (dist) *dist = d1;
    coll_ray_pfc[0]++;
    return r;
#elif defined(GERA_LOG)
    float d1 = -1.0f, d2 = -1.0f;
    int r = sight_ray(w, a, b, &d1);
    g_coll_ray_cull = !g_coll_ray_cull;
    int r2 = sight_ray(w, a, b, &d2);
    g_coll_ray_cull = !g_coll_ray_cull;
    rcl_note("sight_ray", a, b, r, r2, d1, d2);
    if (dist) *dist = d1;
    return r;
#else
    return sight_ray(w, a, b, dist);
#endif
}
int coll_layer_ray_key(const CollWorld *w, const float a[3], const float b[3], uint32_t layer, float *frac, float n[3],
                       uint32_t *key, int *material, int32_t skip_obj) {
#ifdef GERA_PROF
    float f1 = -1.0f, n1[3] = { 0, 0, 0 };
    uint32_t k1 = 0;
    int m1 = -2;
    RAY_PF_T0;
    int r = layer_ray_key(w, a, b, layer, &f1, n1, &k1, &m1, skip_obj);
    RAY_PF_T1;
    if (r) {
        if (frac) *frac = f1;
        if (n) memcpy(n, n1, 12);
        if (key) *key = k1;
        if (material) *material = m1;
    }
    coll_ray_pfc[0]++;
    return r;
#elif defined(GERA_LOG)
    float f1 = -1.0f, n1[3] = { 0, 0, 0 }, f2 = -1.0f, n2[3] = { 0, 0, 0 };
    uint32_t k1 = 0, k2 = 0;
    int m1 = -2, m2 = -2;
    int r = layer_ray_key(w, a, b, layer, &f1, n1, &k1, &m1, skip_obj);
    g_coll_ray_cull = !g_coll_ray_cull;
    int r2 = layer_ray_key(w, a, b, layer, &f2, n2, &k2, &m2, skip_obj);
    g_coll_ray_cull = !g_coll_ray_cull;
    rcl_note(layer == 32 ? "layer ray (32)" : "layer ray", a, b,
             r != r2 || k1 != k2 || m1 != m2 || memcmp(n1, n2, 12) ? (r | 2) : r, r, r ? f1 : 0.0f, r2 ? f2 : 0.0f);
    if (r) {
        if (frac) *frac = f1;
        if (n) memcpy(n, n1, 12);
        if (key) *key = k1;
        if (material) *material = m1;
    }
    return r;
#else
    return layer_ray_key(w, a, b, layer, frac, n, key, material, skip_obj);
#endif
}

void coll_char_add(CollWorld *w, HkpProxy *p) {
    for (int i = 0; i < w->nchars; i++)
        if (w->chars[i] == p) return;
    for (int i = 0; i < w->nchars; i++)
        if (!w->chars[i]) {
            w->chars[i] = p;
            return;
        }
    if (w->nchars < HKP_MAX_CHARS) w->chars[w->nchars++] = p;
}
void coll_char_remove(CollWorld *w, HkpProxy *p) {
    hkp_forget(w, p);
    /* slots stay: body ids are stable */
    for (int i = 0; i < w->nchars; i++)
        if (w->chars[i] == p) w->chars[i] = NULL;
    while (w->nchars > 0 && !w->chars[w->nchars - 1]) w->nchars--;
}

void player_spawn(Player *p, const CollWorld *w, const PlayerTuning *t, const float pos[3], float yaw) {
    memset(p, 0, sizeof(*p));
    memcpy(p->pos, pos, 12);
    p->yaw = yaw;
    float z;
    /* GERA: start markers sit up to ~1.2 above (or slightly below) the floor: settle onto the nearest floor (the
     * game's placement of the player at a start is not traced) */
    if (coll_floor(w, pos[0], pos[1], pos[2] + t->step, pos[2] - 2.0f, t, &z)) {
        p->pos[2] = z;
        p->grounded = 1;
    }
    hkp_init(&p->px, p->pos, t->radius); /* the proxy at the player's position */
    player_look_init(p, t);              /* the look's ramps */
    p->step_mat = 0x28;                  /* +0x420 */
}
int (*player_material_sound)(int mat);

void player_look_init(Player *p, const PlayerTuning *t) { /* (tuning + 0x3c) */
    for (int i = 0; i < 2; i++) {
        p->ramp[i].curve = t->turn_curve[i];
        p->ramp[i].cur = 0.0f;
        p->ramp[i].time = 0.0f;
    }
}

/* the time held grows by vb x |in| (x87, then stored as a float); it starts again
 * when the input is (near) 0 or changes sign; the velocity is the y of the quadratic Bezier {P0, P1, P2} at
 * t = min(time, P2.x) / P2.x (de Casteljau: lerp(a, b, t) = (b - a) x t + a), x the input */
float player_turn_ramp(PlayerTurnRamp *r, float vb, float in) {
    const float *c = r->curve;
    r->time = (float)((double)vb * fabs((double)in) + (double)r->time);
    if (fabsf(in) < 1.0000000116860974e-07f) {
        r->cur = c[1];
        r->time = 0.0f;
    }
    if (!(0.0f > r->prev)) {
        if (in < 0.0f) {
            r->cur = c[1];
            r->time = 0.0f;
        }
    } else if (0.0f < in) {
        r->cur = c[1];
        r->time = 0.0f;
    }
    r->prev = in;
    float end = c[4], h = r->time;
    if (end < h) h = end;
    float tt = h / end;
    float ay = (c[3] - c[1]) * tt + c[1], by = (c[5] - c[3]) * tt + c[3];
    float y = (by - ay) * tt + ay;
    r->cur = y * in;
    return r->cur;
}

/* after the sensitivities: both compare 1.0 (arguments 6 / 7) with controllerCurveStartX (+0x84;
 * the second test reads +0x84 too) */
void player_look_rates(Player *p, const PlayerTuning *t, float vb, float *look, float *turn) {
    if (1.0f > t->curve_start)
        *look = player_turn_ramp(&p->ramp[0], vb, *look);
    else {
        player_turn_ramp(&p->ramp[0], vb, 0.0f);
        *look = t->turn_min[0] * *look;
    }
    if (1.0f > t->curve_start)
        *turn = player_turn_ramp(&p->ramp[1], vb, *turn);
    else {
        player_turn_ramp(&p->ramp[1], vb, 0.0f);
        *turn = t->turn_min[1] * *turn;
    }
}

void player_pitch_add(Player *p, float d) { /* (degrees here) */
    float pitch0 = p->pitch;
    p->pitch += d;
    /* the engine's limit: +-(pi/2 - 0.01) rad; 0.304 rad in the meat-shield states
     * once the pitch blend ends (eagl_chars_meat_step sets pitch_lim, degrees) */
    const float lim = p->pitch_lim > 0.0f ? p->pitch_lim : 1.5607963800430298f * (180.0f / (float)M_PI);
    if (p->pitch > lim) p->pitch = lim;
    if (p->pitch < -lim) p->pitch = -lim;
    if (p->pitch_clamp) { /* attached: within [clamp_lo, clamp_hi] */
        float dd = p->pitch - pitch0, lo = p->clamp_lo * (180.0f / (float)M_PI) - pitch0,
              hi = p->clamp_hi * (180.0f / (float)M_PI) - pitch0;
        if (dd < lo || (lo = hi, hi < dd)) dd = lo;
        p->pitch = pitch0 + dd;
    }
}

void player_update(Player *p, const CollWorld *w, const PlayerTuning *t, float mx, float my, float lx, float ly,
                   float dt) {
    /* look: this step's angles (player_look_rates), as apply them. On a ladder or zip line not
     * yet attached, none */
    if (p->look_off) {
        lx = 0.0f;
        ly = 0.0f;
    }
    if (!p->yaw_clamp) {
        p->yaw -= lx * (180.0f / (float)M_PI);
#ifdef THIRDPERSON_EXPERIMENT
        p->turn_a = 0.0f - lx;
        p->turn_set = 1;
#endif
    } else {
        /* attached: the turn kept within clamp_turn of the forward it attached with: a = asin(base x fwd)
         * (fwd the body's (-r.y, r.x) normalised; the CRT's asin), the turn within
         * [-lim - a, lim - a] */
        float d = 0.0f - lx; /* radians */
        float yr = p->yaw * (float)M_PI / 180.0f, fx = -sinf(yr), fy = cosf(yr);
        double l = sqrt((double)fx * fx + (double)fy * fy);
        if (l != 0.0) {
            float k = 1.0f / (float)l;
            fx = fx * k;
            fy = k * fy;
        }
        double sn = (double)(p->clamp_base[0] * fy - p->clamp_base[1] * fx);
        float a = sn > 1.0 || sn < -1.0 ? NAN : (float)atan2(sn, sqrt((1.0 + sn) * (1.0 - sn)));
        float lo = (0.0f - p->clamp_turn) - a, hi = p->clamp_turn - a;
        if (lo <= d) {
            lo = d;
            if (hi < d) lo = hi;
        }
        p->yaw += lo * (180.0f / (float)M_PI);
#ifdef THIRDPERSON_EXPERIMENT
        p->turn_a = lo;
        p->turn_set = 1;
#endif
    }
    player_pitch_add(p, ly * (180.0f / (float)M_PI));
    /* the commanded speed: forward (PlayerRunForward / BackwardSpeed) along the object's forward axis,
     * strafe (PlayerStrafeSpeed) along its right axis; it moves the object's translation by the speeds (not x dt),
     * so the physics step reads them back as the horizontal velocity. forward = (-sin yaw, cos yaw),
     * right = (cos yaw, sin yaw) as the viewer camera. */
    float yr = p->yaw * (float)M_PI / 180.0f;
    float fwd, side;
    if (!p->crouched) {
        fwd = my >= 0 ? my * t->run_fwd : my * t->run_back;
        side = mx * t->strafe;
    }
    /* tuning [7..9] */
    else {
        fwd = my >= 0 ? my * t->crouch_fwd : my * t->crouch_back;
        side = mx * t->crouch_strafe;
    }
    p->cmd_speed = sqrtf(fwd * fwd + side * side);
    p->cmd_side = side;
    p->cmd_fwd = fwd;
    float cmd[2] = { -sinf(yr) * fwd + cosf(yr) * side, cosf(yr) * fwd + sinf(yr) * side }, yaw_add = 0, land = 0;
    /* replaced the matrix's xy: v = that - the last position */
    if (p->ms_move) {
        float inv = p->ms_divide && dt > 0.0f ? 1.0f / dt : 1.0f;
        cmd[0] = (p->ms_xy[0] - p->pos[0]) * inv;
        cmd[1] = (p->ms_xy[1] - p->pos[1]) * inv;
        p->ms_move = 0;
    }
    hkp_set_position(&p->px, p->pos); /* the previous frame's translation (+0x140) */
    int was = p->grounded;
    if (p->fixed)
        hkp_player_step_fixed(&p->px, w, &p->vz, &p->grounded, &land); /* bits 0x10000410 */
    else {
        hkp_player_step(&p->px, w, cmd, &p->vz, &p->grounded, dt, &yaw_add, &land);
        /* right after the integration (the listener's +0x2c as its last processConstraintsCallback left it,
         * before the step's second checkSupport) */
        int m = p->px.step_material;
        p->step_mat = m < 0 ? 0x28 : player_material_sound ? (int16_t)player_material_sound((uint16_t)m) : 0x28;
    }
    p->landed = !was && p->grounded;
    if (isfinite(p->px.pos[0]) && isfinite(p->px.pos[1]) && isfinite(p->px.pos[2]))
        memcpy(p->pos, p->px.pos, 12);
    else {
        hkp_init(&p->px, p->pos, t->radius);
        hkp_set_player_shape(&p->px, p->crouched);
    } /* (GERA: a NaN guard) */
    p->yaw += yaw_add * (180.0f / (float)M_PI); /* turning with a rotating ground body */
#ifdef THIRDPERSON_EXPERIMENT
    if (yaw_add != 0.0f) {
        p->turn_a = yaw_add;
        p->turn_set = 1;
    } /* (only above the threshold) */
#endif
    p->landing = land;
}

int player_crouch(Player *p) {
    if (p->crouched) return 0;
    p->crouched = 1;
    hkp_set_player_shape(&p->px, 1); /* phantom (+0x454 -> +0x30) with +0x45c */
    /* (the phantom leaves the world and comes back: its broadphase entry is rebuilt; removing a phantom calls no
     * listener of the proxies touching it, fires the world's phantom listeners only, so their
     * manifolds keep their points on it) */
    return 1;
}
int player_stand(Player *p, const CollWorld *w, int force) {
    if (!p->crouched) return 0;
    hkp_set_player_shape(&p->px, 0); /* +0x458 */
    if (!force && hkp_shape_penetrates(&p->px, w)) {
        hkp_set_player_shape(&p->px, 1);
        return 0;
    }
    p->crouched = 0;
    return 1;
}
int player_crouch_toggle(Player *p, const CollWorld *w, uint32_t flags) { /* (single player: +0x106 set) */
    /* 20 / 19 */
    if (!(flags & 0x200u) || (flags & (1u << 20 | 1u << 18 | 1u << 19 | 1u << 28 | 1u << 10))) {
        /* bit 0 only: the phantom keeps its shape (the original's) */
        int was = p->crouched;
        p->crouched = 0;
        return was;
    }
    return p->crouched ? player_stand(p, w, 0) : player_crouch(p); /* (+0x11fc's dirty bit 4: multiplayer) */
}
void player_camera_height(Player *p, const PlayerTuning *t, float vb) {
    float h = p->crouched ? t->cam_crouch : t->cam_stand, r = t->crouch_anim_speed * vb;
    if (h < p->cam_h) {
        p->cam_h -= r;
        if (p->cam_h < h) p->cam_h = h;
    }
    if (p->cam_h < h) {
        p->cam_h += r;
        if (h < p->cam_h) p->cam_h = h;
    }
}

/* The player's pass after the world's physics step (of its object node; the node is the player
 * +0x10), when the step left it standing on an object that is not rising (+0x480; set on support by a
 * ground body without property 3 whose surface velocity z <= 0.001, cleared on support by anything else, kept when
 * unsupported): a world ray on layer 2 from the feet 0.5 up to 20 down; a hit body with property 1 (its owner
 * object; every EA object's body) and without property 3 (the .cdb sections' material table) puts the
 * feet at the hit (the translation +0x70 and +0x110); one with property 3 clears the flag,
 * no hit keeps it. So the player rides a descending lift or door glued to its floor: the step's support probe
 * alone loses a floor that recedes faster than gravity's first frame. GERA: the camera-mode / +0x11fc gate
 * is not modelled; the pass's first block (the Viper tint node and the motion blur)
 * is main.c's, before this call (eagl_mblur.c). */
void player_post_physics(Player *p, const CollWorld *w) {
    if (!p->px.on_object) return;
    float a[3] = { p->pos[0], p->pos[1], p->pos[2] + 0.5f }, b[3] = { p->pos[0], p->pos[1], p->pos[2] - 20.0f }, f;
    uint32_t body;
    COLL_RAY_TAG(5);
    int hr = coll_layer_ray_body(w, a, b, 2, &f, NULL, &body);
    COLL_RAY_TAG(0);
    if (!hr) return;
    if (body >= 0x40000000u && body != 0xffffffffu) { /* an object's body: property 1, not 3 */
        p->pos[2] = (1.0f - f) * a[2] + f * b[2];
        hkp_set_position(&p->px, p->pos);
    } else
        p->px.on_object = 0;
}

/* An NPC's pass after the world's physics step, the NPC counterpart of the player's
 * while +0xf00 (the step left it on a non-rising object) and no ragdoll (+0xce8): a world ray on layer 3
 * from the feet 0.5 up to 3.0 down; a hit body with property 1 and without
 * property 3 puts the feet at the hit (on the translation; the proxy is set from it next step), one
 * without property 1 or with property 3 clears the flag, no hit keeps it. */
void npc_post_physics(const CollWorld *w, HkpProxy *px, float feet[3]) {
    if (!px->on_object) return;
    float a[3] = { feet[0], feet[1], feet[2] + 0.5f }, b[3] = { feet[0], feet[1], feet[2] - 3.0f }, f;
    uint32_t body;
    COLL_RAY_TAG(5);
    int hr = coll_layer_ray_body(w, a, b, 3, &f, NULL, &body);
    COLL_RAY_TAG(0);
    if (!hr) return;
    if (body >= 0x40000000u && body != 0xffffffffu)
        feet[2] = (1.0f - f) * a[2] + f * b[2];
    else
        px->on_object = 0;
}
