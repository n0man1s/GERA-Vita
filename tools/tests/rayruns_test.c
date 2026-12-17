/* rayruns_test: the rays' run summaries (player.c CollWorld.rrun, ray_run_out) on real levels.
 * Linked into tools/physhost.c with --wrap=eagl_objects_update (tools/tests/rayruns_check.sh): after every objects' update the
 * moving triangles are handed to a collision world as main.c does (changed parts, else whole), the summaries compared with
 * those of a world made afresh, and RR_N rays cast three ways: with the summaries, without (the code before), and against
 * every triangle (no cull): hit, fraction, key, normal, material, sight distance and blocked must be the same bits.
 * Rays: between points near moving triangles (0.5 - 60 m), a bullet's step (0.3 - 8 m), straight down, along an axis, nearly
 * in a triangle's plane (1e-7 .. 1e-2 rad) beside it, with NaN / infinite / zero-length ones among them.
 * RR_LEVEL=<level dir>: the level's static collision (every comp.viv .cdb section) is in
 * the world too, so the nearest-hit queries cut their moving pass at the static hit (ray_cull_init_cut); two more ray kinds
 * (an aim ray: 50 - 600 m from beside a moving triangle; through a moving triangle and on 100 - 600 m), compared against
 * every triangle with the cull off (the old result), and the cut's claim checked on every ray: a triangle left out for the
 * static hit's fraction has no computed hit below it. RR_NOCUT=1: the cut off (the code before). */
#define GERA_PROF
#define RAYRUN_TEST
#include "phys/player.c"   /* (its statics: ray_run_out, run_thr, tri_tested) */
#include "world/eagl_obj.h"
#include "phys/eagl_cdb.h"
#include "core/viv.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static CollWorld W; static uint32_t ver; static int ok;
static uint64_t rs = 777; static double rd(void) { rs = rs * 6364136223846793005ull + 1442695040888963407ull; return (double)(rs >> 11) / 9007199254740992.0; }
static long claim, wrong, cclaim, cwrong, ccut;
static long nq[8], hit[8], bad, upd, full, sbad, nostat, runs; static uint64_t tn[8], to[8], tc[8];
typedef struct { int r[5], s; float f[5], n[5][3], d; uint32_t k[5]; int m[5]; } Res;
static void cast(const float a[3], const float b[3], Res *q) {
    static const uint32_t L[5] = { 1, 2, 5, 11, 32 };
    memset(q, 0, sizeof *q);
    for (int i = 0; i < 5; i++) q->r[i] = coll_layer_ray_key(&W, a, b, L[i], &q->f[i], q->n[i], &q->k[i], &q->m[i], i == 1 ? (int32_t)(W.ndyn / 2 < W.ndyn ? W.dynobj[W.ndyn / 2] : -1) : -1);
    q->r[0] |= coll_sight_ray(&W, a, b, &q->d) << 8; q->s = coll_sight_blocked(&W, a, b);
}
/* the claim itself: every triangle of a run left out is one run_thr / tri_tested leave out, or has n . d not < 0 */
static void claims(const float a[3], const float b[3]) {
    RayCull c; if (!ray_cull_init(&c, &W, a, b) || !W.rrun) return;
    float d[3]; sub(d, b, a);
    for (uint32_t i = 0; i < W.nrun; i++) {
        if (!ray_run_out(&c, &W.rrun[i], a)) continue;
        float thr = run_thr(&c, &W.run[i], a);
        for (uint32_t k = W.run[i].i0; k < W.run[i].i1; k++) {
            claim++;
            if (dot3(W.dyn + 12 * k + 9, d) < 0.0f && (thr < 0.0f || tri_tested(&c, W.dyn + 12 * k, W.dyns2[k], thr))) wrong++;
        }
    }
}
/* the cut's claim (ray_cull_init_cut): for the static hit of the sight bodies and of layers 1 / 4, every triangle the cut
 * cull leaves out (by its run's summary, run_thr or tri_tested) and that the queries would count (n . d < 0) has no
 * computed hit below that fraction */
static void cut_claims(const float a[3], const float b[3]) {
    if (!W.rrun) return;
    float d[3]; sub(d, b, a);
    static const int MODE[3] = { 0, 2, 2 }; static const uint32_t LAY[3] = { 0, 1, 4 };
    for (int q = 0; q < 3; q++) {
        float cut = rays_static_m(&W, a, b, MODE[q], LAY[q], NULL, NULL, NULL);
        if (!(cut < 1.0f)) continue;
        RayCull c; if (!ray_cull_init_cut(&c, &W, a, b, cut)) continue;
        ccut++;
        for (uint32_t i = 0; i < W.nrun; i++) {
            int out = ray_run_out(&c, &W.rrun[i], a);
            float thr = run_thr(&c, &W.run[i], a);
            for (uint32_t k = W.run[i].i0; k < W.run[i].i1; k++) {
                if (!out && (thr < 0.0f || tri_tested(&c, W.dyn + 12 * k, W.dyns2[k], thr))) continue;
                cclaim++;
                if (dot3(W.dyn + 12 * k + 9, d) < 0.0f && seg_tri_t(a, d, W.dyn + 12 * k) < cut) cwrong++;
            }
        }
    }
}
static void one(int kind, const float a[3], const float b[3]) {
    claims(a, b); cut_claims(a, b);
    Res x, y, z;
    uint64_t p0 = coll_ray_pfc[1]; g_coll_ray_sum = 1; g_coll_ray_cull = 1; cast(a, b, &x);
    uint64_t p1 = coll_ray_pfc[1]; g_coll_ray_sum = 0; cast(a, b, &y);
    uint64_t p2 = coll_ray_pfc[1]; g_coll_ray_cull = 0; cast(a, b, &z);
    g_coll_ray_cull = g_coll_ray_sum = 1;
    Res u; int cut0 = g_coll_ray_cut; g_coll_ray_cut = 0;             /* (the code before the cut: its count) */
    uint64_t p3 = coll_ray_pfc[1]; cast(a, b, &u); uint64_t p4 = coll_ray_pfc[1]; g_coll_ray_cut = cut0;
    nq[kind]++; hit[kind] += x.r[2]; tn[kind] += p1 - p0; to[kind] += p2 - p1; tc[kind] += p4 - p3;
    if (memcmp(&x, &y, sizeof x) || memcmp(&x, &z, sizeof x) || memcmp(&x, &u, sizeof x) || p1 - p0 > p2 - p1) bad++;
}
static void rays(int n) {
    for (int i = 0; i < n; i++) {
        const float *t = W.dyn + 12 * (uint32_t)(rd() * W.ndyn), *u = W.dyn + 12 * (uint32_t)(rd() * W.ndyn);
        float a[3], b[3]; int kind = i % 8;
        double th = rd() * 6.2831853, ph = (rd() - 0.5) * 1.2, len = kind == 1 ? 0.3 + 7.7 * rd() : 0.5 + 59.5 * rd();
        for (int c = 0; c < 3; c++) a[c] = t[c] + (float)((rd() - 0.5) * 6.0);
        if (kind == 0 || kind == 1) { b[0] = a[0] + (float)(len * cos(th) * cos(ph)); b[1] = a[1] + (float)(len * sin(th) * cos(ph)); b[2] = a[2] + (float)(len * sin(ph)); }
        else if (kind == 2) { b[0] = a[0]; b[1] = a[1]; b[2] = a[2] - (float)(0.2 + 5 * rd()); }
        else if (kind == 3) { memcpy(b, a, 12); b[i / 6 % 2] += (float)((rd() < 0.5 ? -1 : 1) * len); }
        else if (kind == 4) {   /* nearly in u's plane, passing beside it */
            float e1[3], e2[3]; double x1 = rd() * 2 - 1, x2 = rd() * 2 - 1, eps = pow(10, -7 + 5 * rd()) * (rd() < 0.5 ? -1 : 1), q1 = rd() * 8 - 4, q2 = rd() * 8 - 4, h = rd() < 0.3 ? 0 : (rd() - 0.5) * 0.02;
            for (int c = 0; c < 3; c++) { e1[c] = u[3 + c] - u[c]; e2[c] = u[6 + c] - u[c]; }
            double l = 0, d[3]; for (int c = 0; c < 3; c++) { d[c] = x1 * e1[c] + x2 * e2[c]; l += d[c] * d[c]; } l = l > 0 ? sqrt(l) : 1;
            for (int c = 0; c < 3; c++) { double o = u[c] + q1 * e1[c] + q2 * e2[c] + h * u[9 + c], dd = d[c] / l + eps * u[9 + c]; a[c] = (float)(o - dd * len * rd()); b[c] = (float)(a[c] + dd * len); }
        } else if (kind == 6 || kind == 7) {   /* an aim ray from beside t; or through t and on */
            double L = kind == 6 ? 50 + 550 * rd() : 100 + 500 * rd(), D[3] = { cos(th) * cos(ph), sin(th) * cos(ph), sin(ph) };
            double w1 = rd(), w2 = rd(); if (w1 + w2 > 1) { w1 = 1 - w1; w2 = 1 - w2; }
            for (int c = 0; c < 3; c++) {
                double P = t[c] + w1 * (t[3 + c] - t[c]) + w2 * (t[6 + c] - t[c]);
                a[c] = kind == 6 ? t[c] + (float)((rd() - 0.5) * 6.0) : (float)(P - D[c] * (0.2 + 20 * rd()));
                b[c] = (float)(a[c] + D[c] * L);
            }
        } else {
            for (int c = 0; c < 3; c++) b[c] = u[c] + (float)((rd() - 0.5) * 2);
            int s = i / 6 % 40; if (s == 0) a[(int)(rd() * 3)] = NAN; else if (s == 1) b[(int)(rd() * 3)] = INFINITY; else if (s == 2) memcpy(b, a, 12);
        }
        one(kind, a, b);
    }
}
/* parts moved as the game moves them (one object's triangles, whole, by a small turn and shift), handed over by ranges */
static void moves(int n) {
    uint32_t N = W.pn; if (!N) return;
    float *tri = malloc(N * 36); uint32_t *bo = malloc(N * 4), *fi = malloc(N * 4); int32_t *ob = malloc(N * 4);
    memcpy(tri, W.pin, N * 36);
    for (uint32_t k = 0; k < N; k++) { bo[k] = W.pmeta[3 * k]; fi[k] = W.pmeta[3 * k + 1]; ob[k] = (int32_t)W.pmeta[3 * k + 2]; }
    for (int i = 0; i < n; i++) {
        uint32_t s = (uint32_t)(rd() * N), lo = s, hi = s + 1; while (lo && bo[lo - 1] == bo[s] && ob[lo - 1] == ob[s]) lo--; while (hi < N && bo[hi] == bo[s] && ob[hi] == ob[s]) hi++;
        double an = (rd() - 0.5) * (i % 3 ? 0.2 : 1e-4), ca = cos(an), sa = sin(an); int p = (int)(rd() * 3), q = (p + 1) % 3; float o[3]; memcpy(o, tri + 9 * s, 12);
        for (uint32_t k = lo; k < hi; k++) for (int v = 0; v < 3; v++) { float *x = tri + 9 * k + 3 * v; double dx = x[p] - o[p], dy = x[q] - o[q]; x[p] = (float)(o[p] + ca * dx - sa * dy + 0.01); x[q] = (float)(o[q] + sa * dx + ca * dy); }
        uint32_t rg[2] = { lo, hi };
        if (coll_update_dynamic(&W, tri, N, bo, fi, ob, rg, 1)) upd++; else { coll_set_dynamic_ex(&W, tri, N, bo, fi, ob); full++; }
        CollWorld t; coll_init(&t); coll_set_dynamic_ex(&t, tri, N, bo, fi, ob);
        sbad += !t.rrun || !W.rrun || t.nrun != W.nrun || memcmp(t.rrun, W.rrun, t.nrun * sizeof *t.rrun); coll_free(&t);
        if (W.ndyn) rays(6);
    }
    free(tri); free(bo); free(fi); free(ob);
}
static void fini(void) {
    moves(atoi(getenv("RR_N") ? getenv("RR_N") : "60") * 10);

    static const char *N[8] = { "any way", "bullet step", "down", "along x / y", "near a plane", "between objects", "aim (beside)", "aim (through)" };
    long q = 0; for (int i = 0; i < 8; i++) { q += nq[i]; printf("  %-16s %8ld rays, %6ld hit; triangles tested a query %.1f, without the cut %.1f, without the summaries %.1f\n", N[i], nq[i], hit[i], nq[i] ? (double)tn[i] / nq[i] / 7 : 0, nq[i] ? (double)tc[i] / nq[i] / 7 : 0, nq[i] ? (double)to[i] / nq[i] / 7 : 0); }
    printf("CUT %ld static hits cut at, %ld triangles left out for them, %ld wrongly; %u static bodies\n", ccut, cclaim, cwrong, W.nb);
    printf("RAYRUNS %ld rays, %ld differ; of %ld triangles left out by run %ld wrongly; %ld hand-offs of changed parts, %ld whole; summaries: %ld differ, %ld of %ld runs without\n", q, bad, claim, wrong, upd, full, sbad, nostat, runs);
}
uint32_t __real_eagl_objects_update(EaglObjWorld *w, EaglCpt *out, float dt, float *player, int carry, uint8_t *dirty);
uint32_t __wrap_eagl_objects_update(EaglObjWorld *w, EaglCpt *out, float dt, float *player, int carry, uint8_t *dirty) {
    uint32_t r = __real_eagl_objects_update(w, out, dt, player, carry, dirty);
    static int first = 1;
    if (first) {
        first = 0; coll_init(&W); atexit(fini);
        if (getenv("RR_NOCUT")) g_coll_ray_cut = 0;
        const char *lv = getenv("RR_LEVEL");   /* (the level's static collision: every compartment's .cdb sections) */
        char p[700]; Viv v;
        if (lv && (snprintf(p, sizeof p, "%s/comp.viv", lv), !viv_open(&v, p))) {
            int comp = 0;
            for (uint32_t e = 0; e < v.count; e++) {
                const char *nm = v.entries[e].name; size_t l = strlen(nm);
                if (l < 4 || strcmp(nm + l - 4, ".cdb")) continue;
                uint8_t *f = viv_read(&v, &v.entries[e]); EaglCdb cd;
                if (!f || eagl_cdb_load(&cd, f, v.entries[e].size)) { free(f); continue; }
                coll_add_cdb(&W, &cd, comp++);
                /* (the world keeps pointers into the section's data: it stays loaded for the run) */
            }
        }
    }
    uint32_t v = eagl_objects_dyncoll_version(w), nd = 0;
    if (ok && v == ver) return r;
    const float *d = eagl_objects_dyncoll(w, &nd);
    static uint32_t rng[512]; int nr = ok ? eagl_objects_dyn_changed(w, ver, rng, 256) : -1;
    if (nr >= 0 && coll_update_dynamic(&W, d, nd, eagl_objects_dynbody(w), eagl_objects_dynfilt(w), eagl_objects_dynobj(w), rng, nr)) upd++;
    else { coll_set_dynamic_ex(&W, d, nd, eagl_objects_dynbody(w), eagl_objects_dynfilt(w), eagl_objects_dynobj(w)); full++; }
    ok = 1; ver = v;
    if (!W.ndyn) return r;
    CollWorld t; coll_init(&t); coll_set_dynamic_ex(&t, d, nd, eagl_objects_dynbody(w), eagl_objects_dynfilt(w), eagl_objects_dynobj(w));
    sbad += !t.rrun || !W.rrun || t.nrun != W.nrun || memcmp(t.rrun, W.rrun, t.nrun * sizeof *t.rrun);
    for (uint32_t i = 0; i < W.nrun; i++) { runs++; nostat += W.rrun[i].nax == RAYRUN_NONE; }
    coll_free(&t);
    rays(atoi(getenv("RR_N") ? getenv("RR_N") : "60"));
    return r;
}
