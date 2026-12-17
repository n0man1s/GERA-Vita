/* AI navigation mesh (see eagl_nav.h). Original GERA code. */
#include "ai/eagl_nav.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "core/bytes.h"

/* header +0x58 areas / count, +0x60 vertices / count, +0x68 zones / count; offsets are file-relative */
int eagl_nav_load(EaglNav *n, uint8_t *f, uint32_t size) {
    memset(n, 0, sizeof(*n));
    if (!f || size < 0x70) {
        free(f);
        return -1;
    }
    n->d = f;
    n->size = size;
    uint32_t ao = rd32(f + 0x58), an = rd32(f + 0x5c), vo = rd32(f + 0x60), vn = rd32(f + 0x64);
    uint32_t zo = rd32(f + 0x68), zn = rd32(f + 0x6c);
    if (ao + 16ull * an > size || vo + 12ull * vn > size || zo + 12ull * zn > size) {
        eagl_nav_free(n);
        return -1;
    }
    n->v = (const float *)(f + vo);
    n->nverts = (int)vn;
    n->a = calloc(an ? an : 1, sizeof(EaglNavArea));
    n->nareas = (int)an;
    for (uint32_t i = 0; i < an; i++) {
        const uint8_t *r = f + ao + 16 * i;
        EaglNavArea *a = &n->a[i];
        a->nv = r[4];
        a->nn = r[5];
        a->b6 = r[6];
        a->zone = r[7];
        uint32_t vp = rd32(r + 8), np = rd32(r + 12);
        if (vp + 2u * (a->nv + a->nn) > size || (a->nn && np + 4u * a->nn > size)) {
            eagl_nav_free(n);
            return -1;
        }
        a->vi = vp ? (const uint16_t *)(f + vp) : NULL;
        a->nb = np ? f + np : NULL;
    }
    n->z = calloc(zn ? zn : 1, sizeof(*n->z));
    n->nzones = (int)zn;
    for (uint32_t i = 0; i < zn; i++) {
        const uint8_t *r = f + zo + 12 * i;
        uint32_t b = rd32(r);
        n->z[i].bsp = b && b < size ? f + b : NULL;
        n->z[i].nodes = rd32(r + 4);
        n->z[i].id = r[8];
    }
    return 0;
}

void eagl_nav_free(EaglNav *n) {
    free(n->a);
    free(n->z);
    free(n->d);
    memset(n, 0, sizeof(*n));
}

/* (the zone's BSP; zone & 0x7fffffff) +: nodes {a, b, c, d, front, back} (the children are
 * float-typed in the code but hold ints; <= 0 is a leaf -1 - area). The engine walks from node 0. */
int eagl_nav_bsp(const EaglNav *n, unsigned zone, const float p[3]) {
    const uint8_t *b = NULL;
    uint32_t cnt = 0;
    for (int i = 0; i < n->nzones; i++)
        if (n->z[i].id == (zone & 0x7fffffffu)) {
            b = n->z[i].bsp;
            cnt = n->z[i].nodes;
            break;
        }
    if (!b) return -1;
    int k = 0;
    for (uint32_t guard = 0; guard <= cnt; guard++) {
        float pl[4];
        int32_t ch[2];
        memcpy(pl, b + 0x18 * k, 16);
        memcpy(ch, b + 0x18 * k + 16, 8);
        k = pl[0] * p[0] + pl[1] * p[1] + pl[2] * p[2] + pl[3] < 0.0f ? ch[1] : ch[0];
        if (k <= 0) return -1 - k;
        if ((uint32_t)k >= cnt) return -1;
    }
    return -1;
}

/* the point is inside when it lies on one side of every edge, ignoring edges it is within 0.05 of
 * dz = |z - the mean vertex height| */
int eagl_nav_inside(const EaglNav *n, int area, const float p[3], float *dz) {
    const EaglNavArea *a = &n->a[area];
    int cnt = a->nv + a->nn, side = -1;
    float zs = 0.0f;
    if (dz) *dz = 100000.0f;
    for (int k = 0; k < cnt; k++) {
        const float *v0 = n->v + 3 * a->vi[k], *v1 = n->v + 3 * a->vi[(k + 1) % cnt];
        zs += v0[2];
        /* x87 at the game's 53-bit precision (control word 0x27f; the Vita's double), stored to a float */
        double ex = (double)v1[0] - v0[0], ey = (double)v1[1] - v0[1];
        double inv = 1.0 / sqrt(ey * ey + ex * ex);
        float c = (float)((((double)p[1] - v0[1]) * ex - ((double)p[0] - v0[0]) * ey) * inv);
        if (!(0.05f > fabsf(c))) {
            int s = c >= 0.0f;
            if (side < 0)
                side = s;
            else if (side != s)
                return 0;
        }
    }
    if (dz) *dz = (float)fabs((double)p[2] - (double)zs / (double)cnt); /* (double) */
    return 1;
}

int eagl_nav_neighbour(const EaglNav *n, int area, int k, int *e0, int *e1) {
    const EaglNavArea *a = &n->a[area];
    if (k < 0 || k >= a->nn || !a->nb) return -1;
    const uint8_t *r = a->nb + 4 * k;
    if (e0) *e0 = r[2];
    if (e1) *e1 = r[3];
    return (r[0] | r[1] << 8) & 0x3fff;
}
