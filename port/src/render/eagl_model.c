#include "render/eagl_model.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/bytes.h"

void eagl_unpack_normal(uint32_t w, float n[3]) {
    int32_t x = (int32_t)(w << 21) >> 21, y = (int32_t)(w << 10) >> 21, z = (int32_t)w >> 22;
    n[0] = x / 1023.0f;
    n[1] = y / 1023.0f;
    n[2] = z / 511.0f;
}

int eagl_model_load(EaglModel *m, const uint8_t *f, uint32_t fsize, EaglResolver resolve, void *user) {
    memset(m, 0, sizeof(*m));
    EaglElf e;
    int rc = eagl_elf_open(&e, f, fsize, resolve, user);
    if (rc) return rc;
    /* the model takes ownership of the relocated data */
    m->data = e.data;
    m->size = e.size;
    free(e.sorted);
    const EaglSym *syms = e.syms;
    uint32_t nsym = e.nsym;
    const char *str = e.str;
    const EaglRel *rels = e.rels;
    uint32_t nrel = e.nrel;

    /* Vertex buffers: __VB:::__GPvb_<n>_<submesh>_..., header {end, size, stride, flag, start}. */
    uint32_t maxsub = 0;
    for (uint32_t i = 0; i < nsym; i++) {
        unsigned n, k;
        if (sscanf(str + syms[i].name, "__VB:::__GPvb_%u_%u_", &n, &k) == 2 && k + 1 > maxsub) maxsub = k + 1;
    }
    m->subs = calloc(maxsub ? maxsub : 1, sizeof(EaglSubmesh));
    if (!m->subs) goto bad;
    m->sub_count = maxsub;
    int lowest[64][5];
    if (maxsub > 64) goto bad;
    memset(lowest, 0, sizeof(lowest));

    /* The five streams of a submesh are numbered consecutively; order by that number. */
    unsigned first[64];
    for (uint32_t k = 0; k < maxsub; k++) first[k] = ~0u;
    for (uint32_t i = 0; i < nsym; i++) {
        unsigned n, k;
        if (sscanf(str + syms[i].name, "__VB:::__GPvb_%u_%u_", &n, &k) == 2 && n < first[k]) first[k] = n;
    }
    for (uint32_t i = 0; i < nsym; i++) {
        unsigned n, k;
        if (sscanf(str + syms[i].name, "__VB:::__GPvb_%u_%u_", &n, &k) != 2) continue;
        unsigned slot = n - first[k];
        if (slot > 4 || syms[i].value + 20 > m->size) goto bad;
        const uint8_t *h = m->data + syms[i].value;
        uint32_t size = rd32(h + 4), stride = rd32(h + 8);
        const void *start = (const void *)(uintptr_t)rd32(h + 16);
        static const uint32_t want[5] = { 12, 8, 4, 4, 2 };
        if (stride != want[slot] || (const uint8_t *)start < m->data ||
            (const uint8_t *)start + size > m->data + m->size)
            goto bad;
        EaglSubmesh *sm = &m->subs[k];
        switch (slot) {
            case 0:
                sm->pos = start;
                sm->count = size / 12;
                break;
            case 1: sm->uv = start; break;
            case 2: sm->color = start; break;
            case 3: sm->normal = start; break;
            case 4: sm->bone = start; break;
        }
        lowest[k][slot] = 1;
    }
    for (uint32_t k = 0; k < maxsub; k++)
        for (int s = 0; s < 5; s++)
            if (!lowest[k][s]) goto bad;

    /* Texture: the render method __RM:::__GP_RM_..._<k> references "__EAGL::TAR:::...SHAPENAME=<name>,...". */
    for (uint32_t i = 0; i < nsym; i++) {
        const char *nm = str + syms[i].name;
        if (strncmp(nm, "__RM:::", 7)) continue;
        const char *us = strrchr(nm, '_');
        unsigned k = us ? (unsigned)atoi(us + 1) : ~0u;
        if (k >= maxsub) continue;
        /* the lowest-offset one (the method's own op15 TAR); the relocation table is not in offset order */
        uint32_t best = ~0u;
        const char *bp = NULL;
        for (uint32_t r = 0; r < nrel; r++) {
            if (rels[r].offset < syms[i].value || rels[r].offset >= syms[i].value + 0x200 || rels[r].offset >= best)
                continue;
            const char *tn = str + syms[rels[r].info >> 8].name, *p = strstr(tn, "SHAPENAME=");
            if (p) {
                best = rels[r].offset;
                bp = p + 10;
            }
        }
        if (bp) {
            size_t len = strcspn(bp, ",;");
            if (len >= sizeof(m->subs[k].texture)) len = sizeof(m->subs[k].texture) - 1;
            memcpy(m->subs[k].texture, bp, len);
        }
    }

    for (int a = 0; a < 3; a++) {
        m->bmin[a] = INFINITY;
        m->bmax[a] = -INFINITY;
    }
    for (uint32_t k = 0; k < maxsub; k++)
        for (uint32_t v = 0; v < m->subs[k].count; v++)
            for (int a = 0; a < 3; a++) {
                float c = m->subs[k].pos[v * 3 + a];
                if (c < m->bmin[a]) m->bmin[a] = c;
                if (c > m->bmax[a]) m->bmax[a] = c;
            }
    return 0;
bad:
    eagl_model_free(m);
    return -5;
}

void eagl_model_free(EaglModel *m) {
    free(m->data);
    free(m->subs);
    memset(m, 0, sizeof(*m));
}
