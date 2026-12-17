/* Irradiance volumes: see eagl_irr.h. Original GERA code. */
#include "render/eagl_irr.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "core/bytes.h"

/* the engine's default volume (record: type 1, transition 0.001 s; coefficients) */
static const float DEF_C[27] = { 0.7f, 0.7f, 0.7f, 0.3f, 0.3f, 0.3f, 0.25f, 0.25f, 0.25f };
static const float DEF_T = 0.001f;
#define BIG 3.4028234663852886e+38f

/* a volume record */
static uint32_t v_off(const EaglIrr *x, int v) {
    return rd32(x->d + x->tab + 16 * v);
}
static int v_cnt(const EaglIrr *x, int v) {
    return v == IRR_DEFAULT ? 1 : rd16(x->d + x->tab + 16 * v + 4);
}
static int v_root(const EaglIrr *x, int v) {
    return rd16(x->d + x->tab + 16 * v + 6);
}
static uint32_t v_prio(const EaglIrr *x, int v) {
    return v == IRR_DEFAULT ? 0 : rd32(x->d + x->tab + 16 * v + 8);
}
static float v_trans(const EaglIrr *x, int v) {
    return v == IRR_DEFAULT ? DEF_T : read_float(x->d + x->tab + 16 * v + 12);
}

int eagl_irr_init(EaglIrr *x, const Bpd *b) {
    memset(x, 0, sizeof(*x));
    if (!b || !b->file || b->size < 0x40) return -1;
    x->d = b->file;
    x->size = b->size;
    /* the loader / relocation */
    x->tab = rd32(b->file + 0x38);
    x->n = rd16(b->file + 0x3c);
    if (!x->tab || x->tab + 16u * x->n > b->size) {
        x->n = 0;
        x->tab = 0;
    }
    for (int v = 0; v < x->n; v++) { /* nodes are 0xa0 bytes */
        uint32_t o = v_off(x, v), c = v_cnt(x, v);
        if (!o || o + 0xa0u * c > b->size) {
            x->n = 0;
            break;
        }
    }
    for (uint32_t i = 0; i < b->nobj; i++)
        if (!strcmp(b->obj[i].cls, "IrradianceVolumeTrigger")) x->ntrig++;
    x->trig = calloc(x->ntrig ? x->ntrig : 1, sizeof(*x->trig));
    int k = 0;
    for (uint32_t i = 0; i < b->nobj && x->trig; i++) {
        const BpdObject *o = &b->obj[i];
        if (strcmp(o->cls, "IrradianceVolumeTrigger")) continue;
        struct EaglIrrTrig *t = &x->trig[k++];
        t->o = o;
        t->vid = bpd_get_int(b, o, "VolumeID", 0) & 0xFFFF;
        eagl_volume_read(&t->vol, b, o, -1);
    }
    return 0;
}
void eagl_irr_free(EaglIrr *x) {
    free(x->trig);
    memset(x, 0, sizeof(*x));
}

void eagl_irr_reset(EaglIrrSampler *s) {
    memset(s, 0, sizeof(*s));
    for (int i = 0; i < 4; i++) s->list[i] = -1;
    s->old = -1;
    memcpy(s->c, DEF_C, sizeof(DEF_C));
}

/* the top of the list changed from prev (-1 = none) */
static void transition(const EaglIrr *x, EaglIrrSampler *s, int prev) {
    if (s->old == -1) {
        s->dur = s->rem = v_trans(x, prev >= 0 ? prev : IRR_DEFAULT);
    } else if (s->old == s->list[0]) { /* "Still transitioning!!!": going back */
        s->rem = s->dur - s->rem;
    }
    s->old = prev >= 0 ? prev : IRR_DEFAULT;
}
void eagl_irr_enter(const EaglIrr *x, EaglIrrSampler *s, int vid) {
    if (vid < 0 || vid >= x->n || s->list[3] >= 0) return;
    int top = s->list[0], i = 0;
    for (; i < 4; i++) {
        if (s->list[i] < 0) {
            s->list[i] = vid;
            break;
        }
        if (v_prio(x, s->list[i]) <= v_prio(x, vid)) {
            for (int j = 3; j > i; j--) s->list[j] = s->list[j - 1];
            s->list[i] = vid;
            break;
        }
    }
    if (top != s->list[0]) transition(x, s, top);
}
void eagl_irr_exit(const EaglIrr *x, EaglIrrSampler *s, int vid) {
    int top = s->list[0];
    for (int i = 0; i < 4; i++) {
        if (s->list[i] != vid) continue;
        for (int j = i; j < 3; j++) s->list[j] = s->list[j + 1];
        s->list[3] = -1;
        if (top != s->list[0]) transition(x, s, top);
        return;
    }
}
void eagl_irr_update(EaglIrrSampler *s, float vblanks) {
    if (s->old != -1) {
        s->rem -= vblanks / 59.94f;
        if (s->rem <= 0.0f) s->old = -1;
    }
}

static int contains(const struct EaglIrrTrig *t, const float p[3]) {
    return eagl_volume_contains(&t->vol, t->o->pos, t->o->rot, 3, p);
}
int eagl_irr_track(const EaglIrr *x, EaglIrrSampler *s, const float p[3]) {
    int sent = 0;
    for (int k = 0; k < x->ntrig && k < 64; k++) {
        int in = contains(&x->trig[k], p), was = (s->in[k >> 5] >> (k & 31)) & 1;
        if (in == was) continue;
        s->in[k >> 5] ^= 1u << (k & 31);
        if (in)
            eagl_irr_enter(x, s, x->trig[k].vid);
        else
            eagl_irr_exit(x, s, x->trig[k].vid);
        sent++;
    }
    return sent;
}

/* ---------------------------------------------------------------- sampling */
static const uint8_t *node(const EaglIrr *x, int v, int i) {
    return x->d + v_off(x, v) + 0xa0 * i;
}
static const uint8_t *node_ptr(const EaglIrr *x, const uint8_t *n, int o) {
    uint32_t a = rd32(n + o);
    return a && a < x->size ? x->d + a : NULL;
}

typedef struct {
    const uint8_t *best;
    float x, y, dist;
} Near;
static void nearest(const EaglIrr *x, Near *q, const uint8_t *n, int ax, int depth) {
    if (!n || depth > 9) return;
    float f = (ax ? q->y : q->x) - read_float(n + 0x6c + 4 * ax);
    depth++;
    const uint8_t *l = node_ptr(x, n, 0x90), *r = node_ptr(x, n, 0x94);
    if (0.0f <= f) {
        nearest(x, q, r, ax ^ 1, depth);
        if (f * f < q->dist) nearest(x, q, l, ax ^ 1, depth);
    } else {
        nearest(x, q, l, ax ^ 1, depth);
        if (f * f < q->dist) nearest(x, q, r, ax ^ 1, depth);
    }
    float dx = read_float(n + 0x6c) - q->x, dy = read_float(n + 0x70) - q->y, d = dy * dy + dx * dx;
    if (d < q->dist) {
        q->best = n;
        q->dist = d;
    }
}

/* barycentric weights of p in the triangle (p5, p6, p7) (xy); outside, the weights of the closest point
 * on it and that point's squared distance. Ported with the executable's branch structure. */
static int tri_weights(float *dist, float *w0, float *w1, float *w2, const float *p5, const float *p6, const float *p7,
                       const float *p8) {
    float f13 = p6[0] - p5[0], f10 = p6[1] - p5[1], f6 = p7[0] - p5[0], f16 = p7[1] - p5[1];
    float f4 = f10 * f10 + f13 * f13, f3 = f16 * f10 + f6 * f13;
    float f7 = (p5[1] - p8[1]) * f10 + (p5[0] - p8[0]) * f13;
    float f11 = f16 * f16 + f6 * f6;
    float f8 = (p5[1] - p8[1]) * f16 + (p5[0] - p8[0]) * f6;
    float f14 = f8 * f3 - f11 * f7, f5 = fabsf(f11 * f4 - f3 * f3), f12 = f7 * f3 - f8 * f4;
    float f15 = 0.0f, f9 = 1.0f;
    int inside = 0;
    if (f5 < f12 + f14) {
        if (0.0f <= f14) {
            if (0.0f <= f12) {
                f7 = ((f8 + f11) - f3) - f7;
                if (f7 <= 0.0f) goto L_cd6;
                f11 = (f4 - f3 * 2.0f) + f11;
                f15 = 1.0f;
                if (f7 < f11) {
                    f15 = f7 / f11;
                    goto L_d07;
                }
                goto L_cfb;
            } else {
                f5 = f7 + f4;
                if (f5 <= f8 + f3) {
                    if (f5 <= 0.0f) goto L_ca3;
                    if (f7 < 0.0f) f15 = 0.0f - f7 / f4;
                    goto L_cb5;
                }
                f5 = f5 - (f8 + f3);
                f11 = (f4 - f3 * 2.0f) + f11;
                if (f5 < f11) {
                    f9 = f5 / f11;
                    f15 = 1.0f - f9;
                } else
                    f15 = 0.0f;
            }
        } else {
            f5 = f8 + f11;
            if (f5 <= f7 + f3) {
                if (f5 <= 0.0f) {
                L_cd6:
                    f15 = 0.0f;
                } else {
                    f15 = 0.0f;
                    if (0.0f <= f8) goto L_cfb;
                    f9 = 0.0f - f8 / f11;
                }
            } else {
                f5 = f5 - (f7 + f3);
                f11 = (f4 - f3 * 2.0f) + f11;
                f15 = 1.0f;
                if (f11 <= f5) goto L_cfb;
                f15 = f5 / f11;
            L_d07:
                f9 = 1.0f - f15;
            }
        }
    } else if (0.0f <= f14) {
        if (0.0f <= f12) {
            f5 = 1.0f / f5;
            f15 = f5 * f14;
            f9 = f5 * f12;
            inside = 1;
            goto L_d65;
        }
        if (0.0f <= f7) {
        L_cb5:
            f9 = 0.0f;
        } else {
            if (0.0f - f7 < f4) goto L_ba7;
        L_ca3:
            f15 = 1.0f;
            f9 = 0.0f;
        }
    } else {
        f15 = 0.0f;
        if (0.0f <= f12) {
            if (0.0f <= f8) goto L_cfb;
            if (f11 <= 0.0f - f8) goto L_cd6;
        L_b7d:
            f9 = (0.0f - f8) / f11;
        } else if (0.0f <= f7) {
            if (0.0f <= f8) goto L_cfb;
            if (0.0f - f8 < f11) goto L_b7d;
        } else {
            f9 = 0.0f;
            f15 = 1.0f;
            if (0.0f - f7 < f4) {
            L_ba7:
                f15 = (0.0f - f7) / f4;
                f9 = 0.0f;
            }
        }
    }
    if (0) {
    L_cfb:
        f9 = 0.0f;
    }
    {
        float dx = (f15 * f13 + p5[0] + f9 * f6) - p8[0], dy = (f15 * f10 + p5[1] + f9 * f16) - p8[1];
        *dist = dy * dy + dx * dx;
    }
L_d65:
    *w0 = (1.0f - f15) - f9;
    *w1 = f15;
    *w2 = f9;
    return inside;
}

/* out (+)= k x the volume's value at p (for one node, +) */
static void vol_add(const EaglIrr *x, int v, const float p[3], float k, float *out, int accumulate) {
    float r[27];
    int cnt = v_cnt(x, v);
    if (v == IRR_DEFAULT)
        memcpy(r, DEF_C, sizeof(r));
    else if (cnt == 1) {
        const uint8_t *n = node(x, v, 0);
        for (int i = 0; i < 27; i++) r[i] = read_float(n + 4 * i);
    } else if (cnt < 3) {
        memcpy(r, DEF_C, sizeof(r));
    } /* two-node volumes: in no level's data */
    else {
        Near q = { NULL, p[0], p[1], BIG };
        nearest(x, &q, node(x, v, v_root(x, v)), 0, 0);
        const uint8_t *a = q.best, *b = q.best, *c = q.best;
        float w[3] = { 1, 0, 0 };
        if (q.best) { /* the nearest node's triangles */
            const uint8_t *tri = node_ptr(x, q.best, 0x84);
            uint32_t nt = rd32(q.best + 0x88);
            float bd = BIG, pp[2] = { p[0], p[1] };
            for (uint32_t t = 0; t < nt && tri; t++, tri += 3) {
                const uint8_t *na = node(x, v, tri[0]), *nb = node(x, v, tri[1]), *nc = node(x, v, tri[2]);
                float pa[2] = { read_float(na + 0x6c), read_float(na + 0x70) },
                      pb[2] = { read_float(nb + 0x6c), read_float(nb + 0x70) },
                      pc[2] = { read_float(nc + 0x6c), read_float(nc + 0x70) };
                float d = 0, w0, w1, w2;
                int in = tri_weights(&d, &w0, &w1, &w2, pa, pb, pc, pp);
                if (in) {
                    a = na;
                    b = nb;
                    c = nc;
                    w[0] = w0;
                    w[1] = w1;
                    w[2] = w2;
                    break;
                }
                if (d < bd) {
                    bd = d;
                    a = na;
                    b = nb;
                    c = nc;
                    w[0] = w0;
                    w[1] = w1;
                    w[2] = w2;
                }
            }
        }
        if (!a)
            memcpy(r, DEF_C, sizeof(r));
        else
            for (int i = 0; i < 27; i++)
                r[i] = read_float(a + 4 * i) * w[0] + read_float(b + 4 * i) * w[1] + read_float(c + 4 * i) * w[2];
    }
    for (int i = 0; i < 27; i++) out[i] = (accumulate ? out[i] : 0.0f) + r[i] * k;
}

const float *eagl_irr_sample(const EaglIrr *x, EaglIrrSampler *s, const float p[3]) { /* (no caching) */
    int cur = s->list[0] >= 0 ? s->list[0] : IRR_DEFAULT;
    if (s->old != -1) {
        float w = s->dur <= 0.0f ? 0.0f : s->rem / s->dur;
        vol_add(x, cur, p, 1.0f - w, s->c, 0);
        vol_add(x, s->old, p, w, s->c, 1);
    } else
        vol_add(x, cur, p, 1.0f, s->c, 0);
    return s->c;
}

const float *eagl_irr_sample_cached(const EaglIrr *x, EaglIrrSampler *s, const float p[3], int cache) {
    if (cache && s->valid) {
        /* (x87) against 0.5 on the FPU stack: keep the double */
        double dx = (double)s->cpos[0] - p[0], dy = (double)s->cpos[1] - p[1], dz = (double)s->cpos[2] - p[2];
        if (0.5 > dz * dz + dy * dy + dx * dx) return s->c;
        memcpy(s->cpos, p, 12);
        s->valid = 0;
    }
    eagl_irr_sample(x, s, p);
    s->valid = s->old == -1; /* +0xb0: 1 without a transition, 0 during one */
    return s->c;
}

void eagl_irr_expand(const float c[27], float o[10][4]) {
    for (int k = 0; k < 3; k++) {
        o[0][k] = c[k];
        o[1][k] = c[3 + k];
        o[2][k] = -c[3 + k];
        o[3][k] = c[6 + k];
        for (int j = 4; j < 10; j++) o[j][k] = c[9 + 3 * (j - 4) + k];
    }
    for (int j = 0; j < 10; j++) o[j][3] = 0.0f;
}

int eagl_irr_ntrig(const EaglIrr *x) {
    return x ? x->ntrig : 0;
}
int eagl_irr_trig_contains(const EaglIrr *x, int k, const float p[3]) {
    return x && k >= 0 && k < x->ntrig && contains(&x->trig[k], p);
}
int eagl_irr_trig_vid(const EaglIrr *x, int k) {
    return x && k >= 0 && k < x->ntrig ? x->trig[k].vid : -1;
}
uint32_t eagl_irr_priority(const EaglIrr *x, int vid) {
    return x && vid >= 0 && vid < x->n ? v_prio(x, vid) : 0;
}
void eagl_irr_l0(const EaglIrr *x, int vid, const float p[3], float out[3]) {
    float c[27];
    vol_add(x, x && vid >= 0 && vid < x->n ? vid : IRR_DEFAULT, p, 1.0f, c, 0);
    out[0] = c[0];
    out[1] = c[1];
    out[2] = c[2];
}
