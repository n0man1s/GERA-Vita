/* GERA's debug menu: Jump to Checkpoint, the streaming triggers to fire (see eagl_ckjump.h).
 * Original GERA code, not in the original game. */
#include "game/eagl_ckjump.h"
#include "phys/eagl_cdb.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/vecmath.h"

/* the highest triangle under (x, y) between bot and top whose normal points up at least min_nz (either winding, as
 * the floor probe's); 1 found */
static int cdb_floor(const EaglCdb *c, float x, float y, float top, float bot, float min_nz, float *z) {
    int found = 0;
    double best = 0;
    for (uint32_t s = 0; s < c->nsec; s++) {
        const EaglCdbSection *sec = &c->sec[s];
        for (uint32_t k = 0; k < sec->ntris; k++) {
            const uint16_t *t = sec->tris + 4 * k;
            if (t[0] >= c->nverts || t[1] >= c->nverts || t[2] >= c->nverts) continue;
            const float *a = c->verts + 3 * t[0], *b = c->verts + 3 * t[1], *q = c->verts + 3 * t[2];
            double d = ((double)b[1] - q[1]) * ((double)a[0] - q[0]) + ((double)q[0] - b[0]) * ((double)a[1] - q[1]);
            if (fabs(d) < 1e-12) continue; /* (vertical or degenerate) */
            double l1 = (((double)b[1] - q[1]) * ((double)x - q[0]) + ((double)q[0] - b[0]) * ((double)y - q[1])) / d;
            double l2 = (((double)q[1] - a[1]) * ((double)x - q[0]) + ((double)a[0] - q[0]) * ((double)y - q[1])) / d;
            double l3 = 1.0 - l1 - l2;
            if (l1 < -1e-6 || l2 < -1e-6 || l3 < -1e-6) continue;
            double zz = l1 * a[2] + l2 * b[2] + l3 * q[2];
            if (zz > top || zz < bot) continue;
            double e1[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] }, e2[3] = { q[0] - a[0], q[1] - a[1], q[2] - a[2] };
            double n[3] = { e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2],
                            e1[0] * e2[1] - e1[1] * e2[0] };
            double len = sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (!(len > 0) || fabs(n[2]) / len < min_nz) continue;
            if (!found || zz > best) {
                best = zz;
                found = 1;
            }
        }
    }
    if (found) *z = (float)best;
    return found;
}

/* the airarenaID.log's "Airlock n" lines */
static void airlocks(const char *info, uint8_t *is_air, int n) {
    for (const char *l = info; l && *l;) {
        const char *e = strchr(l, '\n');
        size_t len = e ? (size_t)(e - l) : strlen(l);
        if (len > 7 && !strncmp(l, "Airlock", 7)) {
            int c = atoi(l + 7);
            if (c >= 0 && c < n) is_air[c] = 1;
        }
        l = e ? e + 1 : NULL;
    }
}

/* the trigger asks for chunk c (arena: among its three; airlock: its chunk, c an airlock) */
static int trigger_wants_chunk(const EaglStreamTrig *t, int32_t c) {
    if (t->airlock) return t->chunk[0] == c;
    return t->chunk[0] == c || t->chunk[1] == c || t->chunk[2] == c;
}

int eagl_ckjump_plan(const EaglStreamTrig *t, int nt, const float p[3], int nchunks, const char *info, float min_nz,
                     EaglCkjRead read, void *ctx, EaglCkjPlan *out) {
    memset(out, 0, sizeof *out);
    if (nchunks <= 0) return -1;
    uint8_t *is_air = calloc((size_t)nchunks, 1);
    float *fz = malloc((size_t)nchunks * sizeof(float));
    uint8_t *has = calloc((size_t)nchunks, 1);
    EaglCdb *cdb = calloc((size_t)nchunks, sizeof(EaglCdb));
    uint8_t *ok = calloc((size_t)nchunks, 1);
    int rc = -1;
    if (!is_air || !fz || !has || !cdb || !ok) goto done;
    airlocks(info, is_air, nchunks);
    /* 1. the floor */
    float top = -INFINITY;
    for (int c = 0; c < nchunks; c++) {
        uint32_t sz = 0;
        uint8_t *d = read ? read(ctx, c, &sz) : NULL;
        if (!d) continue;
        if (eagl_cdb_load(&cdb[c], d, sz)) {
            eagl_cdb_free(&cdb[c]);
            continue;
        } /* (it owns d either way) */
        if (cdb_floor(&cdb[c], p[0], p[1], p[2] + CKJ_UP, p[2] - CKJ_DOWN, min_nz, &fz[c])) {
            has[c] = 1;
            if (fz[c] > top) top = fz[c];
        }
        /* (kept for step 4: only a floor compartment is looked at again) */
        if (has[c])
            ok[c] = 1;
        else
            eagl_cdb_free(&cdb[c]);
    }
    for (int c = 0; c < nchunks; c++)
        if (has[c] && fz[c] >= top - CKJ_SAME && out->nfloor < 8) out->floor[out->nfloor++] = c;
    if (!out->nfloor) goto done;
    out->floor_z = top;
    int fl_air = 0, fl_arena = 0;
    for (int k = 0; k < out->nfloor; k++) {
        if (is_air[out->floor[k]])
            fl_air = 1;
        else
            fl_arena = 1;
    }
    /* 2. the triggers holding the start, in .bpd order */
    for (int i = 0; i < nt && out->nfire < CKJ_MAXFIRE; i++)
        if (t[i].holds) {
            snprintf(out->why[out->nfire], 16, "holds");
            out->fire[out->nfire++] = i;
        }
    /* 3. a floor compartment no trigger asks for: the nearest trigger of each kind that does */
    for (int kind = 1; kind >= 0; kind--) { /* (airlock first: the player passes its trigger first) */
        if (kind ? !fl_air : !fl_arena) continue;
        int covered = 0;
        for (int f = 0; f < out->nfire && !covered; f++) {
            const EaglStreamTrig *q = &t[out->fire[f]];
            if (q->airlock != kind) continue;
            for (int k = 0; k < out->nfloor; k++)
                if (!!is_air[out->floor[k]] == kind && trigger_wants_chunk(q, out->floor[k])) covered = 1;
        }
        if (covered) continue;
        int best = -1;
        float bd = 0;
        for (int i = 0; i < nt; i++) {
            if (t[i].airlock != kind) continue;
            int a = 0;
            for (int k = 0; k < out->nfloor; k++)
                if (!!is_air[out->floor[k]] == kind && trigger_wants_chunk(&t[i], out->floor[k])) a = 1;
            if (!a) continue;
            float d = dist2_3d(t[i].centre, p);
            if (best < 0 || d < bd) {
                best = i;
                bd = d;
            }
        }
        if (best >= 0 && out->nfire < CKJ_MAXFIRE) {
            snprintf(out->why[out->nfire], 16, "floor");
            out->fire[out->nfire++] = best;
        }
    }
    /* 4. a floor in airlocks only and no ArenaTrigger yet: the nearest one lying in that airlock */
    if (fl_air && !fl_arena) {
        int any = 0;
        for (int f = 0; f < out->nfire; f++)
            if (!t[out->fire[f]].airlock) any = 1;
        if (!any) {
            int best = -1;
            float bd = 0;
            for (int i = 0; i < nt; i++) {
                if (t[i].airlock) continue;
                int in = 0;
                float z;
                for (int k = 0; k < out->nfloor && !in; k++) {
                    int c = out->floor[k];
                    if (ok[c] && cdb_floor(&cdb[c], t[i].centre[0], t[i].centre[1], t[i].centre[2] + 3.0f,
                                           t[i].centre[2] - CKJ_DOWN, min_nz, &z))
                        in = 1;
                }
                if (!in) continue;
                float d = dist2_3d(t[i].centre, p);
                if (best < 0 || d < bd) {
                    best = i;
                    bd = d;
                }
            }
            if (best >= 0 && out->nfire < CKJ_MAXFIRE) {
                snprintf(out->why[out->nfire], 16, "airlock arena");
                out->fire[out->nfire++] = best;
            }
        }
    }
    rc = 0;
done:
    if (cdb)
        for (int c = 0; c < nchunks; c++)
            if (ok && ok[c]) eagl_cdb_free(&cdb[c]);
    free(cdb);
    free(ok);
    free(has);
    free(fz);
    free(is_air);
    return rc;
}
