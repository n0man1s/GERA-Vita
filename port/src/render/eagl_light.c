/* Dynamic lights: see eagl_light.h. Original GERA code. */
#include "render/eagl_light.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "core/bytes.h"
#include "render/eagl_cptvis.h"

typedef struct { /* a template (LightFlashTuning) or a DynamicLight's own light */
    uint32_t name;
    /* +0xe8 ColorRGB (r g b a bytes), +0xf8 its count */
    const uint8_t *rgb;
    int nrgb;
    /* +0xec Multiplier, +0x100 */
    const uint8_t *mult;
    int nmult;
    /* +0xf0 Radius, +0x102 */
    const uint8_t *rad;
    int nrad;
    int cycle; /* +0xf4 Cycle_Type */
    float dur; /* +0xfc = ColorRGB count x 2 */
    float pos[3];
} Tune;
typedef struct {
    const Tune *t;
    int used, in_world, set, slot, dyn; /* dyn: the DynamicLight's index (its own node, never pooled) or -1 */
    /* added since the last step: the original queues adds made during the world update
     * (+0x13c) and the original performs them after its walk, so a light first updates
     * the step after it was added (its first frame shows key 0) */
    int fresh;
    uint32_t gen;
    /* +0xe0, +0xe4 */
    float time;
    uint8_t back;
    float col[4], radius; /* +0xc8 .. +0xd4, +0xdc */
    float pos[3];         /* world translation (+0xa0) */
} Light;

#define POOL   10 /* FreePool of 10 x 0x120 */
#define MAXVIS 20 /* world */
struct EaglLights {
    const Bpd *b;
    /* the LightFlashTuning map (tree, by CRC) */
    Tune *tune;
    int ntune;
    /* the DynamicLights' own templates */
    Tune *dynt;
    int ndyn;
    /* [0, POOL) the pool, then one per DynamicLight */
    Light *L;
    int nl;
    uint32_t dyn_on[64], dyn_off[64]; /* their Activate / Deactivate CRCs (0 none) */
    int order[POOL + 64], norder;     /* the world's light list (+0x10c, appended at +0x110) */
    int slots[3][3];                  /* the manager's sets: +0xc (2), +0x14 (3), +0x20 (2); -1 empty */
    int vis[MAXVIS], nvis;
    uint32_t gen;
};
static const int SET_N[3] = { 2, 3, 2 };

/* the .bpd array field {count, items} (types 16 / 18) */
static const uint8_t *bpd_array(const Bpd *b, const BpdObject *o, const char *f, int *n) {
    *n = 0;
    const void *v = bpd_field(b, o, f);
    if (!v) return NULL;
    uint32_t off;
    memcpy(&off, v, 4);
    if (off == 0xFFFFFFFFu || off + 4 > b->size) return NULL;
    uint32_t c = rd32(b->file + off);
    if (off + 4 + 4ull * c > b->size) return NULL;
    *n = (int)(int16_t)c; /* stored as a short (+0xf8 / +0x100 / +0x102) */
    return b->file + off + 4;
}
static void tune_read(const Bpd *b, const BpdObject *o, Tune *t) {
    memset(t, 0, sizeof(*t));
    t->name = eagl_crc32(o->name);
    t->rad = bpd_array(b, o, "Radius", &t->nrad);
    t->mult = bpd_array(b, o, "Multiplier", &t->nmult);
    const void *c = bpd_field(b, o, "Cycle_Type");
    if (c) memcpy(&t->cycle, c, 4);
    t->rgb = bpd_array(b, o, "ColorRGB", &t->nrgb);
    t->dur = (float)t->nrgb * 2.0f;
    memcpy(t->pos, o->pos, 12);
}
static uint32_t user_crc(const Bpd *b, const BpdObject *o, const char *f) { /* a t2 string field's CRC (0 empty) */
    uint32_t ty = 0;
    const void *v = bpd_field_typed(b, o, f, &ty);
    if (!v) return 0;
    uint32_t si;
    memcpy(&si, v, 4);
    if (si >= b->nstr || !b->strs[si][0]) return 0;
    return eagl_crc32(b->strs[si]);
}

static void world_add(EaglLights *S, int i) { /* the light list's tail */
    if (S->L[i].in_world) return;
    S->L[i].in_world = 1;
    S->L[i].fresh = 1;
    S->order[S->norder++] = i;
}
static void world_remove(EaglLights *S, int i) {
    if (!S->L[i].in_world) return;
    S->L[i].in_world = 0;
    for (int k = 0; k < S->norder; k++)
        if (S->order[k] == i) {
            memmove(S->order + k, S->order + k + 1, (size_t)(S->norder - k - 1) * sizeof(int));
            S->norder--;
            break;
        }
}
static void slot_release(EaglLights *S, int i) {
    Light *l = &S->L[i];
    if (l->set >= 0 && l->slot >= 0 && S->slots[l->set][l->slot] == i) S->slots[l->set][l->slot] = -1;
    l->set = l->slot = -1;
}
static void keys(Light *l) {
    const Tune *t = l->t;
    int k = (int)((double)l->time * 0.5); /* x 0.5 in double, truncated */
    if (k < 0) k = 0;
    if (t->nrgb <= 0) return;
    /* (the engine reads ColorRGB unbounded; keys stay below its count) */
    if (k >= t->nrgb) k = t->nrgb - 1;
    const uint8_t *c = t->rgb + 4 * k;
    int km = k < t->nmult ? k : t->nmult - 1, kr = k < t->nrad ? k : t->nrad - 1;
    float m = km >= 0 ? read_float(t->mult + 4 * km) : 0.0f;
    l->col[0] = m * (float)c[0];
    l->col[1] = m * (float)c[1];
    l->col[2] = m * (float)c[2];
    l->col[3] = (float)c[3];
    if (kr >= 0) l->radius = read_float(t->rad + 4 * kr);
}
static void light_init(Light *l) {
    const Tune *t = l->t;
    l->time = 0;
    l->back = 0;
    if (t->nrgb > 0 && t->nmult > 0) {
        float m = read_float(t->mult);
        l->col[0] = m * (float)t->rgb[0];
        l->col[1] = m * (float)t->rgb[1];
        l->col[2] = m * (float)t->rgb[2];
        l->col[3] = (float)t->rgb[3];
    }
    if (t->nrad > 0) l->radius = read_float(t->rad);
}

EaglLights *eagl_lights_init(const Bpd *b) {
    EaglLights *S = calloc(1, sizeof(*S));
    if (!S) return NULL;
    S->b = b;
    int nt = 0, nd = 0;
    for (uint32_t i = 0; b && i < b->nobj; i++) {
        if (!strcmp(b->obj[i].cls, "LightFlashTuning"))
            nt++;
        else if (!strcmp(b->obj[i].cls, "DynamicLight"))
            nd++;
    }
    if (nd > 64) nd = 64;
    S->tune = calloc((size_t)nt + 1, sizeof(Tune));
    S->dynt = calloc((size_t)nd + 1, sizeof(Tune));
    S->L = calloc(POOL + (size_t)nd, sizeof(Light));
    if (!S->tune || !S->dynt || !S->L) {
        eagl_lights_free(S);
        return NULL;
    }
    S->nl = POOL;
    for (int i = 0; i < POOL; i++) {
        S->L[i].set = S->L[i].slot = -1;
        S->L[i].dyn = -1;
    }
    for (int s = 0; s < 3; s++)
        for (int k = 0; k < 3; k++) S->slots[s][k] = -1;
    for (uint32_t i = 0; b && i < b->nobj; i++) {
        const BpdObject *o = &b->obj[i];
        if (!strcmp(o->cls, "LightFlashTuning"))
            tune_read(b, o, &S->tune[S->ntune++]);
        else if (!strcmp(o->cls, "DynamicLight") && S->ndyn < nd) {
            int d = S->ndyn++;
            tune_read(b, o, &S->dynt[d]);
            Light *l = &S->L[S->nl++];
            memset(l, 0, sizeof(*l));
            l->t = &S->dynt[d];
            l->used = 1;
            l->dyn = d;
            l->set = l->slot = -1;
            /* defaults until the first update */
            l->radius = 10.0f;
            l->col[3] = 1.0f;
            memcpy(l->pos, o->pos, 12);
            S->dyn_on[d] = user_crc(b, o, "Activate");
            S->dyn_off[d] = user_crc(b, o, "Deactivate");
            const void *sa = bpd_field(b, o, "StartActive");
            uint32_t on = 0;
            if (sa) memcpy(&on, sa, 4);
            /* at the level load */
            if (on & 0xFF) {
                world_add(S, S->nl - 1);
                S->L[S->nl - 1].fresh = 0;
            }
        }
    }
    return S;
}
void eagl_lights_free(EaglLights *S) {
    if (!S) return;
    free(S->tune);
    free(S->dynt);
    free(S->L);
    free(S);
}

int eagl_lights_spawn(EaglLights *S, int set, uint32_t tuning, const float pos[3]) {
    if (!S || set < 0 || set > 2) return -1;
    int k = 0; /* the first empty slot */
    while (k < SET_N[set] && S->slots[set][k] >= 0) k++;
    if (k >= SET_N[set]) return -1;
    const Tune *t = NULL; /* the map */
    for (int i = 0; i < S->ntune; i++)
        if (S->tune[i].name == tuning) {
            t = &S->tune[i];
            break;
        }
    if (!t) return -1;
    int i = 0; /* the pool's free list */
    while (i < POOL && S->L[i].used) i++;
    if (i >= POOL) return -1;
    Light *l = &S->L[i];
    memset(l, 0, sizeof(*l));
    l->t = t;
    l->used = 1;
    l->dyn = -1;
    l->gen = ++S->gen & 0xFFFFFF;
    l->col[3] = 1.0f;
    l->radius = 10.0f;
    light_init(l);
    l->set = set;
    l->slot = k;
    S->slots[set][k] = i;
    if (pos) memcpy(l->pos, pos, 12);
    world_add(S, i);
    return i | (int)(l->gen << 8);
}
void eagl_lights_set_pos(EaglLights *S, int h, const float pos[3]) {
    if (!S || h < 0) return;
    int i = h & 0xFF;
    if (i >= POOL || !S->L[i].used || (int)(S->L[i].gen << 8) != (h & ~0xFF)) return;
    memcpy(S->L[i].pos, pos, 12);
}
void eagl_lights_user(EaglLights *S, uint32_t msg) {
    if (!S || !msg) return;
    for (int d = 0; d < S->ndyn; d++) {
        int i = POOL + d;
        if (S->dyn_on[d] == msg) {
            light_init(&S->L[i]);
            world_add(S, i);
        }
        else if (S->dyn_off[d] == msg) {
            world_remove(S, i);
            slot_release(S, i);
        }
    }
}
void eagl_lights_step(EaglLights *S, float dt) {
    if (!S) return;
    for (int k = 0; k < S->norder; k++) {
        int i = S->order[k];
        Light *l = &S->L[i];
        int done = 0;
        if (l->fresh) {
            l->fresh = 0;
            continue;
        }
        switch (l->t->cycle) {
            case 0:
                l->time += dt;
                if (l->t->dur <= l->time) {
                    l->time = l->t->dur - 2.0f;
                    done = 1;
                }
                break;
            case 1:
                l->time += dt;
                if (l->t->dur <= l->time)
                    while (l->t->dur <= l->time) l->time -= l->t->dur;
                break;
            case 2:
                if (!l->back) {
                    l->time += dt;
                    if (l->t->dur <= l->time) {
                        l->time = l->time - ((l->time - l->t->dur) + 1.0f);
                        l->back = 1;
                    }
                } else {
                    l->time -= dt;
                    if (l->time < 0.0f) {
                        l->time = 0.0f - l->time;
                        l->back = 0;
                    }
                }
                break;
        }
        keys(l);
        if (done) { /* then back to the pool */
            world_remove(S, i);
            slot_release(S, i);
            if (l->dyn < 0) l->used = 0;
            k--;
        }
    }
}
int eagl_lights_frame(EaglLights *S, const float pl[6][4]) {
    if (!S) return 0;
    S->nvis = 0;
    for (int k = 0; k < S->norder; k++) {
        const Light *l = &S->L[S->order[k]];
        int in = 1;
        for (int p = 0; p < 6 && in; p++)
            if (pl[p][0] * l->pos[0] + pl[p][1] * l->pos[1] + pl[p][2] * l->pos[2] - pl[p][3] - l->radius > 0.0f)
                in = 0;
        if (in && S->nvis < MAXVIS) S->vis[S->nvis++] = S->order[k];
    }
    return S->nvis;
}
int eagl_lights_nvisible(const EaglLights *S) {
    return S ? S->nvis : 0;
}
int eagl_lights_active(const EaglLights *S) {
    return S ? S->norder : 0;
}
void eagl_lights_get(const EaglLights *S, int i, float pos[3], float col[4], float *r) {
    const Light *l = &S->L[S->vis[i]];
    if (pos) memcpy(pos, l->pos, 12);
    if (col) memcpy(col, l->col, 16);
    if (r) *r = l->radius;
}

void eagl_light_sh_add(float blk[10][4], const float col[4], float I, const float d[3]) {
    const float x = d[0], y = d[1], z = d[2];
    float xz = x * 1.0925480127334595f * z, x2 = x * x;
    float ylin = y * 0.48860299587249756f, zlin = z * 0.48860299587249756f, xlin = x * 0.48860299587249756f;
    float xy = x * 1.0925480127334595f * y, yz = y * z * 1.0925480127334595f;
    float z2 = (z * z * 3.0f - 1.0f) * 0.31539198756217957f, x2y2 = (x2 - y * y) * 0.5462740063667297f;
    for (int c = 0; c < 4; c++) {
        float C = col[c];
        float tyz = yz * I * C, txz = xz * I * C, tz2 = z2 * I * C, tx2 = x2y2 * I * C;
        float tyl = ylin * I * C, tzl = zlin * I * C, txl = xlin * I * C, txy = xy * I * C;
        float c0 = I * C * 0.2820949852466583f * 0.886227011680603f;
        blk[0][c] = (c0 - tz2 * 0.24770799279212952f) + blk[0][c];
        blk[3][c] = tz2 * 0.7431250214576721f + blk[3][c];
        float a = tx2 * 0.4290429949760437f;
        blk[1][c] = a + blk[1][c];
        blk[2][c] = blk[2][c] - a;
        blk[5][c] = txz * 0.8580859899520874f + blk[5][c];
        blk[6][c] = tyz * 0.4290429949760437f + blk[6][c]; /* (the engine's yz term: half the other two) */
        blk[4][c] = txy * 0.8580859899520874f + blk[4][c];
        blk[7][c] = txl * 1.0233279466629028f + blk[7][c];
        blk[8][c] = tyl * 1.0233279466629028f + blk[8][c];
        blk[9][c] = tzl * 1.0233279466629028f + blk[9][c];
    }
}
void eagl_lights_sh(const EaglLights *S, const float p[3], float alpha, float blk[10][4]) { /* loop */
    if (!S) return;
    for (int i = 0; i < S->nvis; i++) {
        const Light *l = &S->L[S->vis[i]];
        double ex = (double)l->pos[0] - p[0], ey = (double)l->pos[1] - p[1], ez = (double)l->pos[2] - p[2];
        float d2 = (float)((ex * ex + ey * ey) + ez * ez); /* (x87), stored as a float */
        float r2 = l->radius * l->radius;
        if (!(d2 < r2)) continue;
        float dx = (float)ex, dy = (float)ey, dz = (float)ez; /* the differences rounded to float */
        float len = (float)sqrt((double)dz * dz + (double)dy * dy + (double)dx * dx);
        float d[3] = { dx, dy, dz };
        if (len != 0.0f) {
            float inv = 1.0f / len;
            d[0] = inv * dx;
            d[1] = dy * inv;
            d[2] = dz * inv;
        }
        float s = (1.0f - d2 / r2) * 0.003921568859368563f * 5.0f;
        float c[4] = { l->col[0] * s, l->col[1] * s, l->col[2] * s, alpha };
        eagl_light_sh_add(blk, c, 1.0f, d);
        float k = -0.05000000074505806f;
        float cb[4] = { c[0] * k, c[1] * k, c[2] * k, c[3] * k }, db[3] = { 0.0f - d[0], 0.0f - d[1], 0.0f - d[2] };
        eagl_light_sh_add(blk, cb, 1.0f, db);
    }
}

/* ---------------------------------------------------------------- compartments */
typedef struct {
    const EaglLights *S;
    const uint8_t *c;
    uint32_t size;
    const float (*pl)[4];
    /* the lights that reach the compartment, in list order */
    int nlist;
    int list[32];
    EaglCptLightFn out;
    void *ctx;
} Walk;
static int box_hits(const uint8_t *n, const Light *l) { /* the node's OBB within the light's radius */
    float d0 = l->pos[0] - read_float(n + 0x3c), d1 = l->pos[1] - read_float(n + 0x40),
          d2 = l->pos[2] - read_float(n + 0x44);
    float a[3];
    for (int k = 0; k < 3; k++) {
        const uint8_t *ax = n + 0x18 + 12 * k;
        a[k] = fabsf(read_float(ax) * d0 + read_float(ax + 4) * d1 + read_float(ax + 8) * d2);
    }
    float e = 0.0f;
    for (int k = 0; k < 3; k++) {
        float ext = read_float(n + 0xc + 4 * k);
        if (ext < a[k]) {
            float q = a[k] - ext;
            e = q * q + e;
        }
    }
    return e <= l->radius * l->radius;
}
uint32_t eagl_lights_cpt_narrow(const EaglLights *S, const int *list, int nlist, const uint8_t *node, uint32_t mask) {
    for (int k = 0; k < nlist && k < 32 && mask; k++) /* loop: stops when the mask is empty */
        if ((mask & (1u << k)) && !box_hits(node, &S->L[list[k]])) mask &= ~(1u << k);
    return mask;
}
int eagl_lights_cpt_list(const EaglLights *S, const uint8_t *root, float data[16][8], int list[32], int *nlist,
                         uint32_t *mask) {
    int nd = 0;
    *nlist = 0;
    *mask = 0;
    if (!S || !root) return 0;
    for (int i = 0; i < S->nvis && *nlist < 32; i++) {
        const Light *l = &S->L[S->vis[i]];
        if (!box_hits(root, l)) continue;
        *mask |= 1u << *nlist;
        if (nd < 16) {
            float *e = data[nd++];
            e[0] = l->col[0] * 0.003921568859368563f;
            e[1] = l->col[1] * 0.003921568859368563f;
            e[2] = l->col[2] * 0.003921568859368563f;
            e[3] = 1.0f / (l->radius * l->radius);
            e[4] = l->pos[0];
            e[5] = l->pos[1];
            e[6] = l->pos[2];
            e[7] = 1.0f;
        }
        list[(*nlist)++] = S->vis[i];
    }
    return nd;
}
static void walk(Walk *w, uint32_t node, uint32_t planes, uint32_t mask, int depth) {
    if (depth > 64 || !node || node + 0x50 > w->size) return;
    const uint8_t *n = w->c + node;
    uint32_t st = 0;
    if (cpt_box_outside(n, w->pl, planes, &st)) return;
    mask = eagl_lights_cpt_narrow(w->S, w->list, w->nlist, n, mask);
    if (rd32(n + 4) != 1) {
        walk(w, rd32(n + 0x48), st, mask, depth + 1);
        walk(w, rd32(n + 0x4c), st, mask, depth + 1);
        return;
    }
    int idx[4] = { -1, -1, -1, -1 }, ni = 0; /* the first four of the mask */
    for (int k = 0; k < w->nlist && ni < 4; k++)
        if (mask & (1u << k)) idx[ni++] = k < 16 ? k : -1;
    uint32_t L = rd32(n + 0x48);
    if (!L || L + 4 > w->size) return;
    uint32_t nm = rd32(w->c + L);
    for (uint32_t m = 0; m < nm && m < 8 && L + 8 + 4 * m <= w->size; m++) {
        uint32_t q = rd32(w->c + L + 4 + 4 * m);
        if (!q || q + 4 > w->size) continue;
        uint32_t nr = rd32(w->c + q);
        for (uint32_t r = 0; r < nr && q + 4 + 20 * (r + 1) <= w->size; r++) {
            const uint8_t *rec = w->c + q + 4 + 20 * r;
            int lit = mask && (rd32(rec + 8) & 2);
            w->out(w->ctx, (int)m, (int)rd32(rec), lit ? 4 : 3, idx);
        }
    }
}
int eagl_lights_cpt(const EaglLights *S, const uint8_t *cpt, uint32_t size, const float pl[6][4], float data[16][8],
                    EaglCptLightFn out, void *ctx) {
    if (!S || !cpt || size < 0x50) return 0;
    uint32_t root = rd32(cpt + 0x4c);
    if (!root || root + 0x50 > size) return 0;
    Walk w = { S, cpt, size, pl, 0, { 0 }, out, ctx };
    uint32_t mask = 0;
    int nd = eagl_lights_cpt_list(S, cpt + root, data, w.list, &w.nlist, &mask);
    walk(&w, root, 0x3f, mask, 0);
    return nd;
}
