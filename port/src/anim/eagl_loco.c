/* loco.dat (see eagl_loco.h). Original GERA code. */
#include "anim/eagl_loco.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "core/bytes.h"

/* {u32 n, u32 table}; table n x {u32 set, u32 CRC} sorted by CRC; set (0x14) {u32 count, u32 records, u32, f32,
 * f32}; records count x u32 -> record (0x30). All offsets are file-relative. */
int eagl_loco_load(EaglLoco *L, uint8_t *f, uint32_t size) {
    memset(L, 0, sizeof(*L));
    if (!f || size < 8) {
        free(f);
        return -1;
    }
    L->d = f;
    L->size = size;
    uint32_t n = rd32(f), tab = rd32(f + 4);
    if (tab + 8ull * n > size) {
        eagl_loco_free(L);
        return -1;
    }
    L->s = calloc(n ? n : 1, sizeof(EaglLocoSet));
    L->n = (int)n;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t so = rd32(f + tab + 8 * i);
        EaglLocoSet *s = &L->s[i];
        s->crc = rd32(f + tab + 8 * i + 4);
        if (so + 0x14ull > size) {
            eagl_loco_free(L);
            return -1;
        }
        uint32_t cnt = rd32(f + so), arr = rd32(f + so + 4);
        s->w2 = rd32(f + so + 8);
        s->f3 = read_float(f + so + 12);
        s->f4 = read_float(f + so + 16);
        if (cnt && arr + 4ull * cnt > size) {
            eagl_loco_free(L);
            return -1;
        }
        s->n = (int)cnt;
        s->r = calloc(cnt ? cnt : 1, sizeof(EaglLocoRec));
        for (uint32_t k = 0; k < cnt; k++) {
            uint32_t r = rd32(f + arr + 4 * k);
            if (r + 0x30ull > size) {
                eagl_loco_free(L);
                return -1;
            }
            EaglLocoRec *e = &s->r[k];
            uint32_t t0 = rd32(f + r), t1 = rd32(f + r + 4), dp = rd32(f + r + 0x28);
            e->t0 = t0 && t0 + 0x1e0u <= size ? (const float *)(f + t0) : NULL;
            e->t1 = t1 && t1 + 0x1e0u <= size ? (const float *)(f + t1) : NULL;
            e->hi_a = read_float(f + r + 8);
            e->lo_a = read_float(f + r + 0xc);
            e->hi_b = read_float(f + r + 0x10);
            e->lo_b = read_float(f + r + 0x14);
            e->dist = read_float(f + r + 0x18);
            e->f1c = read_float(f + r + 0x1c);
            e->dur = read_float(f + r + 0x20);
            e->f24 = f[r + 0x24];
            e->f25 = f[r + 0x25];
            e->f26 = f[r + 0x26];
            e->f27 = f[r + 0x27];
            e->name = dp && dp < size ? (const char *)(f + dp) : "";
        }
    }
    return 0;
}

void eagl_loco_free(EaglLoco *L) {
    for (int i = 0; L->s && i < L->n; i++) free(L->s[i].r);
    free(L->s);
    free(L->d);
    memset(L, 0, sizeof(*L));
}

const EaglLocoSet *eagl_loco_find(const EaglLoco *L, uint32_t crc) {
    int lo = 0, hi = L->n - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (L->s[m].crc == crc) return &L->s[m];
        if (L->s[m].crc < crc)
            lo = m + 1;
        else
            hi = m - 1;
    }
    return NULL;
}

/* the default is the first record with flag +0x24 (else record 0); then the record whose range contains
 * the angle (use_b: flag +0x24 and [+0x14, +0x10] against b; else flag +0x25 and [+0xc, +8] against a) with the
 * smallest |dist - +0x18|, starting from |dist| itself as the bound (records in order, strict <). */
int eagl_loco_choose(const EaglLocoSet *s, float a, float b, int use_b, float dist) {
    if (!s || s->n <= 0) return -1;
    int pick = 0;
    for (int i = 0; i < s->n; i++)
        if (s->r[i].f24) {
            pick = i;
            break;
        }
    float best = dist;
    for (int i = 0; i < s->n; i++) {
        const EaglLocoRec *r = &s->r[i];
        int in = use_b ? (r->f24 && r->lo_b <= b && b <= r->hi_b) : (r->f25 && r->lo_a <= a && a <= r->hi_a);
        if (!in) continue;
        float d = fabsf(dist - r->dist);
        if (d < best) {
            best = d;
            pick = i;
        }
    }
    return pick;
}

/* bisection for the last entry <= angle (lo 0, mid 8, hi 16), then interpolation (clamped to
 * the bracketing entries; equal entries give index / 16) */
static int angle_index(float x, const float t[17]) {
    int lo = 0, mid = 8, hi = 16, h;
    do {
        h = mid;
        if (t[mid] <= x) {
            h = hi;
            lo = mid;
        }
        mid = (h + lo) / 2;
        hi = h;
    } while (h - lo > 1);
    if (t[h] < x) lo = h;
    return lo;
}
float eagl_loco_angle_param(float x, const float t[17]) {
    int i = angle_index(x, t), j = i + 1 > 16 ? 16 : i + 1;
    float a = t[i], b = t[j];
    if (a == b) return (float)i * 0.0625f;
    if (x < a) x = a;
    if (b < x) x = b;
    return ((float)j * 0.0625f - (float)i * 0.0625f) * ((x - a) / (b - a)) + (float)i * 0.0625f;
}
