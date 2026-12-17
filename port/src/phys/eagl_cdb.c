#include "phys/eagl_cdb.h"
#include <stdlib.h>
#include <string.h>
#include "core/bytes.h"

int eagl_cdb_load(EaglCdb *c, uint8_t *f, uint32_t size) {
    memset(c, 0, sizeof(*c));
    c->file = f;
    c->size = size;
    if (size < 0x20 || rd32(f) != 0x13) return -1;
    uint32_t nv = rd32(f + 0x08), vo = rd32(f + 0x0c), ns = rd32(f + 0x18), so = rd32(f + 0x1c);
    if ((uint64_t)vo + 12ull * nv > size || ns > 16 || (uint64_t)so + 24ull * ns > size) return -2;
    c->verts = (const float *)(f + vo);
    c->nverts = nv;
    for (uint32_t i = 0; i < ns; i++) {
        const uint8_t *r = f + so + 24 * i; /* {type, ntris, tris, attributes, tree size, tree} */
        uint32_t nt = rd32(r + 4), to = rd32(r + 8);
        if ((uint64_t)to + 8ull * nt > size) return -3;
        const uint16_t *t = (const uint16_t *)(f + to);
        for (uint32_t k = 0; k < nt; k++)
            if (t[4 * k] >= nv || t[4 * k + 1] >= nv || t[4 * k + 2] >= nv) return -4;
        c->sec[c->nsec].type = rd32(r);
        c->sec[c->nsec].ntris = nt;
        c->sec[c->nsec].tris = t;
        uint32_t msz = rd32(r + 0x10), mo = rd32(r + 0x14);
        c->sec[c->nsec].mopp = NULL;
        c->sec[c->nsec].mopp_size = 0;
        if (msz > 0x30 && mo && (uint64_t)mo + msz <= size) { /* the size counts the 0x30-byte head */
            uint8_t *m = f + mo;
            if (rd32(m + 0x10) != 0xff) { /* the four floats byte-swapped once */
                for (int k = 0; k < 4; k++) {
                    uint8_t *q = m + 4 * k, x = q[0];
                    q[0] = q[3];
                    q[3] = x;
                    x = q[1];
                    q[1] = q[2];
                    q[2] = x;
                }
                uint32_t ff = 0xff;
                memcpy(m + 0x10, &ff, 4);
            }
            c->sec[c->nsec].mopp = m;
            c->sec[c->nsec].mopp_size = msz;
        }
        c->nsec++;
    }
    return 0;
}

void eagl_cdb_free(EaglCdb *c) {
    free(c->file);
    memset(c, 0, sizeof(*c));
}
