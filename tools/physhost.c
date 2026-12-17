/* Host test of the dropped guns' physics (port/src/phys/eagl_hk.c, eagl_gsk.c) on a real level: the level loaded the way
 * main.c does (placed objects with their collision parts as keyframed bodies, the level script, the shared collision,
 * the Havok world), the compartments streamed by the level's own triggers (eagl_script_stream_fire: the area's
 * ArenaTrigger / AirlockTrigger, as the player's entering it does; the loader reads each .cdb from comp.viv) so the
 * collision is there before anything is placed. Then a gun (a rifle's bounds) dropped at a point, the world stepped
 * frame by frame with the objects (doors open for a "player" point, lifts and doors move as the game drives them).
 * Build: tools/physhost-build.sh (tools/tests/rayruns_check.sh links it with its own test)
 *   build/physhost "<data>/DATA/1/1_10" list                     part bodies per compartment (PH_ALIVE=1: every object created)
 *   build/physhost "<data>/DATA/1/1_10" drop x y z [options]     options: frames N, load C (a compartment streamed first, in
 *       order), alive OBJ (created as its spawner would), start OBJ [at F] (a lift's StartMessage), player x y z [at F] [until G]
 *       (doors open for it), dropat F, yaw R, watch PART, expect_z lo hi, expect_moved d, expect_above z, expect_rest
 *   build/physhost "<data>/DATA/1/1_55" walk x y z tx ty frames [D]   the player's proxy walking from x y z to tx ty on the
 *       level's collision, objects and script (PH_SCRIPT=1 its lines, PH_WATCHOBJ=name an object's position); D: pass when
 *       it ends within D m of the target */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include "core/viv.h"
#include "core/eagl_bpd.h"
#include "world/eagl_obj.h"
#include "world/eagl_script.h"
#include "world/eagl_stream.h"
#include "particle/eagl_part.h"
#include "phys/eagl_cdb.h"
#include "phys/eagl_hk.h"
#include "phys/player.h"
#include "phys/eagl_ragdoll.h"
#include <time.h>

static void probe_fn(void *c, int id, uint32_t layer, int mtype, int list, int n, const GskShape *sh, const GskBody *bd) {
    (void)c; (void)sh; (void)bd; float a[3], b[3]; int k[3], mv; int ok = hk_keyed_info(id, a, b, k, &mv);
    printf("probe: body %d layer %u mtype %d list %d n %d%s (%.2f %.2f %.2f)-(%.2f %.2f %.2f)\n", id, (unsigned)layer, mtype, list, n, ok ? " keyed" : "", a[0], a[1], a[2], b[0], b[1], b[2]);
}
static void out(const char *l) { if (getenv("PH_SCRIPT")) puts(l); }
/* the NPC side the script steps (eagl_npcsm.c is not part of this harness) */
void eagl_npcsm_meat_step(float vb) { (void)vb; }
void eagl_npcsm_world_step(float vb) { (void)vb; }
static uint8_t *slurp(const char *p, uint32_t *n) {
    FILE *f = fopen(p, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); *n = (uint32_t)ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *b = malloc(*n ? *n : 1);
    if (b && fread(b, 1, *n, f) != *n) { free(b); b = NULL; }
    fclose(f); return b;
}
static int lfc_get(const uint8_t *d, uint32_t n, const char *name, uint32_t *val) {
    uint32_t h = eagl_crc32(name), w[4];
    for (uint32_t o = 0; o + 16 <= n; o += 4) {
        memcpy(w, d + o, 16);
        if (w[0] == h && (w[1] == 1 || w[1] == 2) && w[2] == 1) { *val = w[3]; return 1; }
    }
    return 0;
}
static const char *lfc_class_string(const uint8_t *d, uint32_t size, const char *cls, int nth) {
    uint32_t n, tab, h = eagl_crc32(cls), w[3];
    memcpy(&n, d + 8, 4); memcpy(&tab, d + 12, 4);
    for (uint32_t i = 0; i < n && tab + 12 * i + 12 <= size; i++) {
        memcpy(w, d + tab + 12 * i, 12);
        if (w[0] != h || !w[1] || nth-- > 0) continue;
        uint32_t ro, v; memcpy(&ro, d + w[2], 4);
        if (ro + 16 > size) return NULL;
        memcpy(&v, d + ro + 12, 4);
        return v < size ? (const char *)(d + v) : NULL;
    }
    return NULL;
}

/* ---------------------------------------------------------------- the streaming host: .cdb reads from comp.viv */
static CollWorld g_cw;
static Viv g_cv;
static char g_pre[32];
static EaglCdb g_cdb[256];
static uint8_t *g_buf; static uint32_t g_bufn;
static const VivEntry *chunk_entry(int32_t c, int file) {
    char n[96];
    snprintf(n, sizeof(n), file == 0 ? "%s_Art_c%d.cpt" : file == 1 ? "%s_Art_c%d.rtc" : "%s_C_c%d.cdb", g_pre, (int)c);
    return viv_find(&g_cv, n);
}
static int h_read(void *ctx, int32_t c, int file) {
    (void)ctx;
    const VivEntry *e = chunk_entry(c, file);
    if (!e) return -1;
    if (file == 2) { free(g_buf); g_buf = viv_read(&g_cv, e); g_bufn = e->size; }   /* the art is not needed here */
    return 0;
}
static int h_poll(void *ctx, int32_t c, int file, int wait) { (void)ctx; (void)c; (void)file; (void)wait; return 1; }
static void h_discard(void *ctx, int32_t c) { (void)ctx; (void)c; free(g_buf); g_buf = NULL; }
static void h_build(void *ctx, int32_t c) { (void)ctx; (void)c; }
static void h_active(void *ctx, int32_t c, int on) { (void)ctx; (void)c; (void)on; }
static void h_collide(void *ctx, int32_t c, int on) {
    (void)ctx;
    if (c < 0 || c >= 256) return;
    if (on) {
        if (!g_buf || eagl_cdb_load(&g_cdb[c], g_buf, g_bufn)) { printf("compartment c%d: no collision\n", (int)c); return; }
        g_buf = NULL;
        int nb = coll_add_cdb(&g_cw, &g_cdb[c], (int)c);
        printf("compartment c%d loaded: %d fixed bodies, world %u triangles\n", (int)c, nb, (unsigned)g_cw.ntri);
    } else {
        uint32_t ids[64];
        int n = coll_remove_comp(&g_cw, (int)c, ids, 64);
        for (int i = 0; i < n && i < 64; i++) hk_fixed_body_removed(ids[i]);
        eagl_cdb_free(&g_cdb[c]);
        printf("compartment c%d unloaded\n", (int)c);
    }
}
static void h_destroy(void *ctx, int32_t c) { (void)ctx; (void)c; }

/* the compartment under a point: each one's .cdb read on its own (not added), the nearest triangle below the point */
static float ray_tri(const float *o, const float *v0, const float *v1, const float *v2) {   /* straight down; -1 miss */
    float d[3] = { 0, 0, -1 }, e1[3], e2[3], p[3], q[3], t[3];
    for (int k = 0; k < 3; k++) { e1[k] = v1[k] - v0[k]; e2[k] = v2[k] - v0[k]; t[k] = o[k] - v0[k]; }
    p[0] = d[1] * e2[2] - d[2] * e2[1]; p[1] = d[2] * e2[0] - d[0] * e2[2]; p[2] = d[0] * e2[1] - d[1] * e2[0];
    float det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
    if (fabsf(det) < 1e-9f) return -1;
    float u = (t[0] * p[0] + t[1] * p[1] + t[2] * p[2]) / det;
    if (u < 0 || u > 1) return -1;
    q[0] = t[1] * e1[2] - t[2] * e1[1]; q[1] = t[2] * e1[0] - t[0] * e1[2]; q[2] = t[0] * e1[1] - t[1] * e1[0];
    float v = (d[0] * q[0] + d[1] * q[1] + d[2] * q[2]) / det;
    if (v < 0 || u + v > 1) return -1;
    float tt = (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]) / det;
    return tt >= 0 ? tt : -1;
}
static int chunk_under(int nchunk, const float *p, float *below) {
    int best = -1; float bd = 1e9f;
    for (int c = 0; c < nchunk; c++) {
        const VivEntry *e = chunk_entry(c, 2);
        if (!e) continue;
        EaglCdb cd; uint8_t *b = viv_read(&g_cv, e);
        if (!b || eagl_cdb_load(&cd, b, e->size)) { free(b); continue; }
        for (uint32_t s = 0; s < cd.nsec; s++)
            for (uint32_t t = 0; t < cd.sec[s].ntris; t++) {
                const uint16_t *tr = cd.sec[s].tris + 4 * t;
                float d = ray_tri(p, cd.verts + 3 * tr[0], cd.verts + 3 * tr[1], cd.verts + 3 * tr[2]);
                if (d >= 0 && d < bd) { bd = d; best = c; }
            }
        eagl_cdb_free(&cd);
    }
    if (below) *below = bd;
    return best;
}


/* ---------------------------------------------------------------- storm: many bodies against the level's triangles
 * (the "collide with the world" stage on real MOPP data, for the profile and for exact before / after diffs) */
static const struct { const char *n; int parent; float p[3]; } SJ[] = {   /* a synthetic standing skeleton */
    { "character_root", -1, { 0, 0, 0 } }, { "JO_pelvis", 0, { 0, 0, 1.0f } }, { "JO_lumbar1", 1, { 0, 0, 0.1f } },
    { "JO_lumbar2", 2, { 0, 0, 0.1f } }, { "JO_thoracic", 3, { 0, 0, 0.15f } }, { "JO_neck", 4, { 0, 0, 0.2f } },
    { "JO_head", 5, { 0, 0, 0.1f } }, { "JO_hip_L", 1, { 0.1f, 0, -0.05f } }, { "JO_knee_L", 7, { 0, 0, -0.45f } },
    { "JO_ankle_L", 8, { 0, 0, -0.42f } }, { "JO_hip_R", 1, { -0.1f, 0, -0.05f } }, { "JO_knee_R", 10, { 0, 0, -0.45f } },
    { "JO_ankle_R", 11, { 0, 0, -0.42f } }, { "JO_shoulder_L", 4, { 0.18f, 0, 0.1f } }, { "JO_elbow_L", 13, { 0.28f, 0, 0 } },
    { "JO_wrist_L", 14, { 0.26f, 0, 0 } }, { "JO_shoulder_R", 4, { -0.18f, 0, 0.1f } }, { "JO_elbow_R", 16, { -0.28f, 0, 0 } },
    { "JO_wrist_R", 17, { -0.26f, 0, 0 } },
};
#define SNJ ((int)(sizeof(SJ) / sizeof(SJ[0])))
/* the host profile (PH_PROF=1, a -DGERA_PROF build): the physics marks' time by label */
static const char *g_hl[64]; static double g_ha[64]; static int g_hn, g_hc = -1; static struct timespec g_ht;
static void host_mark(const char *l) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    if (g_hc >= 0) g_ha[g_hc] += (t.tv_sec - g_ht.tv_sec) * 1e3 + (t.tv_nsec - g_ht.tv_nsec) / 1e6;
    g_ht = t;
    int i = 0; while (i < g_hn && g_hl[i] != l) i++;
    if (i == g_hn && g_hn < 64) g_hl[g_hn++] = l;
    g_hc = i < 64 ? i : -1;
}
static void host_mark_end(void) { host_mark("(outside the world step)"); }

static const float RMIN[3] = { -0.45f, -0.04f, -0.12f }, RMAX[3] = { 0.55f, 0.04f, 0.10f };   /* a rifle's bounds */

#include <unistd.h>
#include <stdint.h>
int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: physhost <level dir> list | drop x y z [frames] [player x y z] [message obj name]\n"); return 2; }
    char p[1024];
    const char *base = strrchr(argv[1], '/'); snprintf(g_pre, sizeof(g_pre), "%s", base ? base + 1 : argv[1]);
    Viv lv; snprintf(p, sizeof(p), "%s/level.viv", argv[1]);
    if (viv_open(&lv, p)) { fprintf(stderr, "cannot open %s\n", p); return 1; }
    const VivEntry *le = viv_find(&lv, "levelfile.lfc");
    uint8_t *lfc = le ? viv_read(&lv, le) : NULL;
    if (!lfc) return 1;
    /* the shared collision and the Havok world (main.c level_data_load) */
    coll_init(&g_cw);
    static EaglCdb shared;
    const char *sh = lfc_class_string(lfc, le->size, "SHAREDCOLLISION", 0);
    const VivEntry *se = sh ? viv_find(&lv, sh) : NULL;
    if (se) { uint8_t *f = viv_read(&lv, se); if (f && eagl_cdb_load(&shared, f, se->size) == 0) coll_add_cdb(&g_cw, &shared, -1); }
    hk_world_init(&g_cw);
    printf("shared collision %s: %u triangles\n", sh ? sh : "(none)", (unsigned)g_cw.ntri);
    const char *pd = lfc_class_string(lfc, le->size, "PROPERTYDATA", 0);
    const VivEntry *pe = pd ? viv_find(&lv, pd) : NULL;
    uint8_t *pf = pe ? viv_read(&lv, pe) : NULL;
    Bpd bpd; memset(&bpd, 0, sizeof(bpd));
    if (!pf || bpd_load(&bpd, pf, pe->size)) { fprintf(stderr, "no .bpd\n"); return 1; }
    uint32_t rs = 0, bs = 0;
    snprintf(p, sizeof(p), "%s/symbols.rtc", argv[1]); uint8_t *rtc = slurp(p, &rs);
    snprintf(p, sizeof(p), "%s/anim.bnk", argv[1]); uint8_t *bnk = slurp(p, &bs);
    EaglCpt c; eagl_cpt_init(&c);
    EaglObjStats st; EaglObjWorld *w = NULL;
    eagl_objects_load(&c, &lv, lfc, le->size, &bpd, rtc, rs, bnk, bs, &st, &w);
    if (getenv("PH_DYN")) { uint32_t nd0 = 0; eagl_objects_dyncoll(w, &nd0); printf("objects loaded: moving triangles %u, meshes %u\n", (unsigned)nd0, (unsigned)c.nmesh); }
    if (getenv("PH_OBJRAY") && argc >= 9) {             /* the placed objects' moving triangles as loaded: one sight / bullet ray */
        if (getenv("PH_OPEN")) {                         /* a player at x,y,z (PH_OPEN) for 90 frames: the doors there open */
            float pl[3] = { 0, 0, 0 }; sscanf(getenv("PH_OPEN"), "%f,%f,%f", &pl[0], &pl[1], &pl[2]);
            uint8_t *dd = calloc(c.nmesh + 1, 1);
            for (int f = 0; f < 2; f++) eagl_objects_update(w, &c, 2.0f / 59.94f, pl, 0, dd);   /* the doors' start states first */
            if (getenv("PH_UNLOCK")) {                   /* "object name:message": the door's UnlockMessage first */
                char nm[96]; snprintf(nm, sizeof(nm), "%s", getenv("PH_UNLOCK")); char *m = strchr(nm, ':');
                if (m) { *m++ = 0; for (int i = 0; ; i++) { const char *n = eagl_objects_name(w, i); if (!n[0]) break;
                    if (!strcmp(n, nm)) printf("message %s to %s: %d\n", m, n, eagl_objects_message(w, i, eagl_crc32(m))); } }
            }
            float n0[3] = { 0 }, n1[3] = { 0 }; int walk = getenv("PH_NPC") &&
                sscanf(getenv("PH_NPC"), "%f,%f,%f:%f,%f,%f", &n0[0], &n0[1], &n0[2], &n1[0], &n1[1], &n1[2]) == 6;
            for (int f = 0; f < 90; f++) {
                if (walk) {                              /* an NPC walking n0 -> n1 over 60 frames, then standing (PH_DIE: dies at the end) */
                    static const void *id[1] = { (const void *)0x1 }; float t = f < 60 ? f / 60.0f : 1.0f, q[3];
                    for (int k = 0; k < 3; k++) q[k] = n0[k] + (n1[k] - n0[k]) * t;
                    uint8_t al = 1, kn = 0;
                    if (getenv("PH_DIE") && f == 75) eagl_objects_npc_died(w, id[0], q);
                    eagl_objects_set_npcs(w, id, q, &al, &kn, getenv("PH_DIE") && f >= 75 ? 0 : 1);
                }
                eagl_objects_update(w, &c, 2.0f / 59.94f, pl, 0, dd);
                if (walk && getenv("PH_DOORLOG") && f % 15 == 14) { printf("frame %d\n", f); eagl_objects_describe(w, (void (*)(const char *))puts); }
            }
            free(dd);
            eagl_objects_describe(w, (void (*)(const char *))puts);
        }
        uint32_t nd = 0; const float *dy = eagl_objects_dyncoll(w, &nd);
        coll_set_dynamic_ex(&g_cw, dy, nd, eagl_objects_dynbody(w), eagl_objects_dynfilt(w), eagl_objects_dynobj(w));
        float a[3], b[3], d = 0, bf = 1.0f, bn[3];
        for (int k = 0; k < 3; k++) { a[k] = (float)atof(argv[3 + k]); b[k] = (float)atof(argv[6 + k]); }
        int bl = coll_sight_blocked(&g_cw, a, b); coll_sight_ray(&g_cw, a, b, &d);
        int hit = coll_layer_ray(&g_cw, a, b, 11, &bf, bn);   /* an NPC (team 3) gun bullet: gun_layer 11 */
        uint32_t key = 0; float kf = 1.0f;
        int kh = coll_layer_ray_key(&g_cw, a, b, 11, &kf, bn, &key, NULL, -1);
        int ob = kh && (key & COLL_DYN) && g_cw.dynobj ? g_cw.dynobj[key & ~COLL_DYN] : -1;
        printf("objects only, %u moving: sight %s (%.2f m), bullet %s (%.3f) on %s\n", (unsigned)g_cw.ndyn, bl ? "BLOCKED" : "clear", d,
               hit ? "stopped" : "through", bf, ob >= 0 ? eagl_objects_name(w, ob) : "-");
        return 0;
    }
    EaglScriptFile *grs = calloc(lv.count + 1, sizeof(EaglScriptFile)); int ngrs = 0;
    for (uint32_t i = 0; i < lv.count; i++) {
        const char *n = lv.entries[i].name; size_t l = strlen(n);
        if (l < 4 || strcasecmp(n + l - 4, ".grs")) continue;
        uint8_t *d = viv_read(&lv, &lv.entries[i]);
        if (d) grs[ngrs++] = (EaglScriptFile){ strdup(n), d, lv.entries[i].size };
    }
    uint32_t npc = 0; lfc_get(lfc, le->size, "maxSoldiersInExistanceAtOnce", &npc);
    EaglParts *parts = eagl_parts_init(lfc, le->size, NULL, NULL, NULL, NULL);
    EaglScriptLevel slv = { (int)npc, grs, ngrs, parts };
    EaglScript *s = eagl_script_init(&bpd, w, &slv, out);
    snprintf(p, sizeof(p), "%s/comp.viv", argv[1]);
    char info[4096]; int nchunk = 0; info[0] = 0;
    if (!viv_open(&g_cv, p)) nchunk = eagl_stream_viv_info(&g_cv, info, sizeof(info));
    eagl_script_stream_config(s, info, nchunk);
    EaglStreamHost host = { NULL, h_read, h_poll, h_discard, h_build, h_active, h_collide, h_destroy };
    eagl_stream_set_host(eagl_script_stream(s), &host);
    eagl_script_start(s);                                /* the level load's chunks 0 */
    uint8_t *dirty = calloc(c.nmesh + 1, 1);
    float dt = 2.0f / 59.94f;                            /* 30 fps: two v-blanks a frame */
    int f0 = 0;
    for (; f0 < 4; f0++) {                               /* the spawners created at start, the parts at their first poses */
        eagl_script_step(s, NULL, 0, dt, f0);
        eagl_objects_update(w, &c, dt, NULL, 0, dirty);
        hk_step_vblanks(2.0f);
    }

    if (!strcmp(argv[2], "npcrel") && argc >= 6) {     /* npcrel x y z: a released hostage's proxy (layer 0x1f, z from the
                                                         * animation) at feet x y z replaying PH_STEPS="vb:dx:dy;..." through
                                                         * hkp_npc_step, the death watch on from step PH_WATCH (default 0);
                                                         * prints the feet, the watch result and the floor below each step */
        float at[3] = { (float)atof(argv[3]), (float)atof(argv[4]), (float)atof(argv[5]) };
        if (getenv("PH_LOADALL") || getenv("PH_LOADCH")) for (int ch = 0; ch < nchunk; ch++) {   /* every compartment (PH_LOADCH="8,9": those) streamed by its own trigger */
            if (getenv("PH_LOADCH")) { char kk[8]; snprintf(kk, sizeof kk, ",%d,", ch); char ll[256]; snprintf(ll, sizeof ll, ",%s,", getenv("PH_LOADCH")); if (!strstr(ll, kk)) continue; }
            const char *tr = eagl_script_stream_fire(s, ch, 0);
            if (!tr) tr = eagl_script_stream_fire(s, ch, 1);
            if (!tr) continue;
            eagl_stream_finish(eagl_script_stream(s));
            for (int q = 0; q < 4; q++, f0++) { eagl_script_step(s, NULL, 0, dt, f0); eagl_objects_update(w, &c, dt, NULL, 0, dirty); hk_step_vblanks(2.0f); }
        }
        uint32_t nd = 0; const float *dy = eagl_objects_dyncoll(w, &nd);
        coll_set_dynamic_ex(&g_cw, dy, nd, eagl_objects_dynbody(w), eagl_objects_dynfilt(w), eagl_objects_dynobj(w));
        PlayerTuning t = { 4.6f, 4.6f, 4.4f, 0.39f, 1.778f, 0.034f, 0.02f, 70, 9.81f, 0.45f, 1.85f, 0.7f };
        if (getenv("PH_PROBE")) {   /* the Havok bodies whose AABB meets a point's 0.5 m box */
            float pp[3]; sscanf(getenv("PH_PROBE"), "%f,%f,%f", &pp[0], &pp[1], &pp[2]);
            float mn[3] = { pp[0] - 0.5f, pp[1] - 0.5f, pp[2] - 0.5f }, mx[3] = { pp[0] + 0.5f, pp[1] + 0.5f, pp[2] + 0.5f };
            hk_visit_bodies(mn, mx, 0, 0, probe_fn, NULL);
        }
        static HkpProxy np; hkp_init_npc(&np, at);
#ifdef HKP_REC
        { extern FILE *hkp_rec_fp; extern const HkpProxy *hkp_rec_px;
          if (getenv("PH_REC")) { hkp_rec_fp = fopen(getenv("PH_REC"), "w"); hkp_rec_px = &np; } }
#endif np.layer = getenv("PH_LAYER") ? (uint32_t)strtoul(getenv("PH_LAYER"), NULL, 0) : 0x1f;
        coll_char_add(&g_cw, &np);
        float feet[3] = { at[0], at[1], at[2] }, vz = 0.0f;
        int watch_from = getenv("PH_WATCH") ? atoi(getenv("PH_WATCH")) : 0;
        if (getenv("PH_HOLD")) {                         /* the hold: n steps of 2 v-blanks with no motion, each placed back at
                                                          * the start first (the placement, then), as the
                                                          * Xbox steps a held hostage's physics; the last step's feet kept */
            int nh = atoi(getenv("PH_HOLD")); static const float z0[3] = { 0, 0, 0 };
            for (int q = 0; q < nh; q++) { memcpy(feet, at, 12); vz = 0; hkp_npc_step(&np, &g_cw, feet, z0, 1, &vz, 2.0f, 0); }
            printf("hold %d steps: feet (%.3f %.3f %.3f), manifold %d\n", nh, feet[0], feet[1], feet[2], np.nman);
        }
        char buf[4096]; snprintf(buf, sizeof buf, "%s", getenv("PH_STEPS") ? getenv("PH_STEPS") : "2:0:0");
        int k = 0;
        for (char *tk = strtok(buf, ";"); tk; tk = strtok(NULL, ";"), k++) {
            float vb = 2, d[3] = { 0, 0, 0 }; sscanf(tk, "%f:%f:%f", &vb, &d[0], &d[1]);
            float before[3] = { feet[0], feet[1], feet[2] }, fz = 0;
            int sw = hkp_npc_step(&np, &g_cw, feet, d, 1, &vz, vb, k >= watch_from);
            int hf = coll_floor(&g_cw, before[0] + d[0], before[1] + d[1], before[2] + 1.0f, before[2] - 3.0f, &t, &fz);
            printf("step %2d %.0f vb asked (%.3f %.3f): (%.3f %.3f %.3f) -> (%.3f %.3f %.3f) proxy z %.3f, watch %d -> %d, "
                   "floor %s%.3f, ground %08x%s, manifold %d\n", k, vb, d[0], d[1], before[0], before[1], before[2], feet[0], feet[1],
                   feet[2], np.pos[2], k >= watch_from, sw, hf ? "" : "(none) ", fz, (unsigned)np.ground_body,
                   np.touch_ground ? " touch-ground" : "", np.nman);
            if (getenv("PH_MAN")) for (int q = 0; q < np.nman; q++)
                printf("    point %d: (%.3f %.3f %.3f) n (%.3f %.3f %.3f) dist %.4f body %08x\n", q, np.man[q].pos[0], np.man[q].pos[1],
                       np.man[q].pos[2], np.man[q].n[0], np.man[q].n[1], np.man[q].n[2], np.man[q].dist, (unsigned)np.man[q].body);
            if (sw) break;
        }
        return 0;
    }
    if (!strcmp(argv[2], "walk") && argc >= 9) {       /* walk x y z tx ty frames: the player's proxy from x y z walking at
                                                         * tx ty (forward at full stick) on the level's collision and moving
                                                         * objects, the script and the doors fed its feet (PH_SCRIPT=1: the
                                                         * script's lines) */
        float at[3] = { (float)atof(argv[3]), (float)atof(argv[4]), (float)atof(argv[5]) }, tg[2] = { (float)atof(argv[6]), (float)atof(argv[7]) };
        int frames = atoi(argv[8]);
        PlayerTuning t = { 4.6f, 4.6f, 4.4f, 0.39f, 1.778f, 0.034f, 0.02f, 70, 9.81f, 0.45f, 1.85f, 0.7f };
        uint32_t dver = ~0u;
#define WALK_DYN() do { if (eagl_objects_dyncoll_version(w) != dver) { dver = eagl_objects_dyncoll_version(w); uint32_t nd = 0; \
            const float *dy = eagl_objects_dyncoll(w, &nd); \
            coll_set_dynamic_ex(&g_cw, dy, nd, eagl_objects_dynbody(w), eagl_objects_dynfilt(w), eagl_objects_dynobj(w)); } \
            uint32_t nm = 0; CollMotion *mot = eagl_objects_motion(w, &nm); coll_set_motion(&g_cw, mot, nm); } while (0)
        if (getenv("PH_LOADALL") || getenv("PH_LOADCH")) {   /* every compartment (PH_LOADCH="8,9": those only) streamed by its own trigger first (as "sight") */
            for (int ch = 0; ch < nchunk; ch++) {
                if (getenv("PH_LOADCH")) { char k[8]; snprintf(k, sizeof k, ",%d,", ch); char l[256]; snprintf(l, sizeof l, ",%s,", getenv("PH_LOADCH")); if (!strstr(l, k)) continue; }
                const char *t = eagl_script_stream_fire(s, ch, 0);
                if (!t) t = eagl_script_stream_fire(s, ch, 1);
                if (!t) continue;
                eagl_stream_finish(eagl_script_stream(s));
                for (int k = 0; k < 4; k++, f0++) { eagl_script_step(s, NULL, 0, dt, f0); eagl_objects_update(w, &c, dt, NULL, 0, dirty); hk_step_vblanks(2.0f); }
            }
        }
        WALK_DYN();
        Player pl; memset(&pl, 0, sizeof pl);
        player_spawn(&pl, &g_cw, &t, at, atan2f(-(tg[0] - at[0]), tg[1] - at[1]) * 57.29578f);
        if (getenv("PH_PROBE")) {   /* the Havok bodies whose AABB meets a point's 0.5 m box */
            float pp[3]; sscanf(getenv("PH_PROBE"), "%f,%f,%f", &pp[0], &pp[1], &pp[2]);
            float mn[3] = { pp[0] - 0.5f, pp[1] - 0.5f, pp[2] - 0.5f }, mx[3] = { pp[0] + 0.5f, pp[1] + 0.5f, pp[2] + 0.5f };
            hk_visit_bodies(mn, mx, 0, 0, probe_fn, NULL);
        }
        printf("walk: %u static triangles, %u moving; spawned at (%.3f %.3f %.3f)\n", (unsigned)g_cw.ntri, (unsigned)g_cw.ndyn, pl.pos[0], pl.pos[1], pl.pos[2]);
        for (int f = 0; f < frames; f++, f0++) {
            float dx = tg[0] - pl.pos[0], dy = tg[1] - pl.pos[1], go = dx * dx + dy * dy > 0.04f;
            if (go) pl.yaw = atan2f(-dx, dy) * 57.29578f;
            if (getenv("PH_MSG")) {                      /* "F:name,F:0xcrc": user messages broadcast at walk frame F */
                char buf[1024]; snprintf(buf, sizeof buf, "%s", getenv("PH_MSG"));
                for (char *t = strtok(buf, ","); t; t = strtok(NULL, ",")) {
                    char *c = strchr(t, ':'); if (!c || atoi(t) != f) continue;
                    uint32_t crc = !strncmp(c + 1, "0x", 2) ? (uint32_t)strtoul(c + 1, NULL, 16) : eagl_crc32(c + 1);
                    printf("f%d: user message %s (%08x)\n", f, c + 1, (unsigned)crc); eagl_script_post_user(s, crc);
                }
            }
            eagl_script_step(s, pl.pos, 0, dt, f0);
            eagl_objects_update(w, &c, dt, pl.pos, pl.grounded, dirty);
            WALK_DYN();
            player_update(&pl, &g_cw, &t, 0, go ? 1.0f : 0.0f, 0, 0, dt);
            hk_step_vblanks(2.0f);
            player_post_physics(&pl, &g_cw);
            if (f % (getenv("PH_EVERY") ? atoi(getenv("PH_EVERY")) : 10) == 0 || f == frames - 1) {
                printf("f%d player (%.3f %.3f %.3f) grounded %d speed %.2f man %d ground %08x", f, pl.pos[0], pl.pos[1], pl.pos[2], pl.grounded, pl.cmd_speed, pl.px.nman, (unsigned)pl.px.ground_body);
                const char *wo = getenv("PH_WATCHOBJ");          /* an object's position (its root motion) */
                for (int i = 0; wo && i < eagl_objects_count(w); i++) if (!strcmp(eagl_objects_name(w, i), wo)) {
                    float op[3]; eagl_objects_pos(w, i, op); printf("; %s at (%.4f %.4f %.4f)", wo, op[0], op[1], op[2]); }
                printf("\n");
            }
        }
        eagl_objects_describe(w, (void (*)(const char *))puts);
        if (getenv("PH_JOINT")) {                        /* "object:joint,...": joints' world matrices at the end */
            char buf[1024]; snprintf(buf, sizeof buf, "%s", getenv("PH_JOINT"));
            for (char *t = strtok(buf, ","); t; t = strtok(NULL, ",")) {
                char *c = strchr(t, ':'); if (!c) continue; *c = 0;
                for (int i = 0; i < eagl_objects_count(w); i++) if (!strcmp(eagl_objects_name(w, i), t)) {
                    float J[16];
                    if (eagl_objects_joint_world(w, i, c + 1, J))
                        printf("joint %s:%s at (%.4f %.4f %.4f) row0 (%.3f %.3f %.3f)\n", t, c + 1, J[12], J[13], J[14], J[0], J[1], J[2]);
                    else printf("joint %s:%s not found\n", t, c + 1);
                }
            }
            for (int i = 0; i < eagl_objects_count(w); i++) if (strstr(eagl_objects_name(w, i), "Elevator")) {
                float M[16]; eagl_objects_matrix(w, i, M);
                printf("object %s at (%.4f %.4f %.4f)\n", eagl_objects_name(w, i), M[12], M[13], M[14]); }
        }
        if (argc >= 10) {                                /* expect_dist D: the feet end within D m of the target */
            float dx = tg[0] - pl.pos[0], dy = tg[1] - pl.pos[1], d = sqrtf(dx * dx + dy * dy), lim = (float)atof(argv[9]);
            printf("%s: the player ends %.2f m from the target (at most %.2f)\n", d <= lim ? "PASS" : "FAIL", d, lim);
            return d <= lim ? 0 : 1;
        }
        return 0;
    }
    if (!strcmp(argv[2], "sight")) {                    /* every compartment in, then AI sight rays between feet */
        int frame = 1;
        for (int ch = 0; ch < nchunk; ch++) {
            const char *t = eagl_script_stream_fire(s, ch, 0);
            if (!t) t = eagl_script_stream_fire(s, ch, 1);
            if (!t) continue;
            eagl_stream_finish(eagl_script_stream(s));
            for (int k = 0; k < 4; k++, frame++) { eagl_script_step(s, NULL, 0, dt, frame); eagl_objects_update(w, &c, dt, NULL, 0, dirty); hk_step_vblanks(2.0f); }
            if (getenv("PH_UPTO") && ch >= atoi(getenv("PH_UPTO"))) break;   /* stop with chunk N in */
        }
        { uint32_t nd = 0; const float *dy = eagl_objects_dyncoll(w, &nd);   /* the placed objects' moving triangles, as main.c */
          printf("objects: %u moving triangles\n", (unsigned)nd); coll_set_dynamic_ex(&g_cw, dy, nd, eagl_objects_dynbody(w), eagl_objects_dynfilt(w), eagl_objects_dynobj(w)); }
        printf("%u static triangles, %u moving\n", (unsigned)g_cw.ntri, (unsigned)g_cw.ndyn);
        int np = (argc - 3) / 3; float P[16][3];
        for (int i = 0; i < np && i < 16; i++) for (int k = 0; k < 3; k++) P[i][k] = (float)atof(argv[3 + 3 * i + k]);
        for (int i = 0; i < np; i++) for (int j = i + 1; j < np; j++) {
            float a[3] = { P[i][0], P[i][1], P[i][2] + 1.5f }, b[3] = { P[j][0], P[j][1], P[j][2] + 1.5f }, d;
            int bl = coll_sight_blocked(&g_cw, a, b); coll_sight_ray(&g_cw, a, b, &d);
            float bf = 1.0f, bn[3]; uint32_t bb = 0;    /* an NPC gun bullet (gun_layer 11) */
            int hit = coll_layer_ray(&g_cw, a, b, 11, &bf, bn);   /* an NPC (team 3) gun bullet: gun_layer 11 */ (void)bb;
            printf("  %d -> %d: %s (first hit at %.2f m of %.2f); bullet: %s at %.2f\n", i, j, bl ? "BLOCKED" : "clear", d,
                   sqrtf((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2])),
                   hit ? "stopped" : "through", hit ? bf : 1.0f);
        }
        return 0;
    }
    if (!strcmp(argv[2], "list")) {                     /* each compartment by its trigger, then the part bodies alive */
      static uint8_t seen[1152];
      int frame = 1;
      for (int ch = -1; ch < nchunk; ch++) {
        if (ch >= 0) {
            const char *t = eagl_script_stream_fire(s, ch, 0);
            if (!t) t = eagl_script_stream_fire(s, ch, 1);
            if (!t) continue;
            printf("== compartment c%d by %s\n", ch, t);
            eagl_stream_finish(eagl_script_stream(s));
        }
        for (int k = 0; k < 4; k++, frame++) {            /* the spawners create a tick after their messages */
            eagl_script_step(s, NULL, 0, dt, frame);
            eagl_objects_update(w, &c, dt, NULL, 0, dirty);
            hk_step_vblanks(2.0f);
        }
        if (getenv("PH_ALIVE") && ch == nchunk - 1)      /* every object created, as their spawners would */
            for (int i = 0; i < eagl_objects_count(w); i++) {
                eagl_objects_set_alive(w, i, 1);
                eagl_objects_update(w, &c, dt, NULL, 0, dirty);
                for (int id = 128; id < 1152; id++) {
                    float mn[3], mx[3]; int kinds[3], mv;
                    if (seen[id] || !hk_keyed_info(id, mn, mx, kinds, &mv)) continue;
                    seen[id] = 1;
                    float ctr[3] = { (mn[0] + mx[0]) / 2, (mn[1] + mx[1]) / 2, mx[2] + 0.5f }, below;
                    int cu = chunk_under(nchunk, ctr, &below);
                    printf("part %4d  boxes %d capsules %d spheres %d  (%.2f %.2f %.2f)-(%.2f %.2f %.2f)  under: c%d %.2f m  object %d %s\n", id,
                           kinds[0], kinds[1], kinds[2], mn[0], mn[1], mn[2], mx[0], mx[1], mx[2], cu, below, i, eagl_objects_name(w, i));
                }
            }
        int np, nk, nm; hk_keyed_stats(&np, &nk, &nm);
        printf("%d part bodies (%d shapes); objects %d\n", np, nk, eagl_objects_count(w));
        for (int id = 128; id < 1152; id++) {
            float mn[3], mx[3]; int kinds[3], mv;
            if (!hk_keyed_info(id, mn, mx, kinds, &mv)) continue;
            float ctr[3] = { (mn[0] + mx[0]) / 2, (mn[1] + mx[1]) / 2, mx[2] + 0.5f }, below;
            int cu = chunk_under(nchunk, ctr, &below);
            int near = -1; float nd = 1e9f;
            for (int i = 0; i < eagl_objects_count(w); i++) {
                float op[3]; eagl_objects_pos(w, i, op);
                float d = (op[0] - ctr[0]) * (op[0] - ctr[0]) + (op[1] - ctr[1]) * (op[1] - ctr[1]);
                if (d < nd) { nd = d; near = i; }
            }
            if (seen[id]) continue;
            seen[id] = 1;
            printf("part %4d  boxes %d capsules %d spheres %d  (%.2f %.2f %.2f)-(%.2f %.2f %.2f)  under: c%d %.2f m  object %s%s\n", id, kinds[0],
                   kinds[1], kinds[2], mn[0], mn[1], mn[2], mx[0], mx[1], mx[2], cu, below, near >= 0 ? eagl_objects_name(w, near) : "?",
                   mv ? " moving" : "");
        }
      }
      if (getenv("PH_DESCRIBE")) eagl_objects_describe(w, (void (*)(const char *))puts);
      return 0;
    }

    if (!strcmp(argv[2], "storm") && argc >= 6) {       /* storm x y z [ragdolls N] [guns N] [frames N] [load C] */
        float at[3] = { (float)atof(argv[3]), (float)atof(argv[4]), (float)atof(argv[5]) };
        int nrd = 6, ngun = 12, frames = 300, pre[8], npre = 0;
        for (int k = 6; k + 1 < argc; k += 2) {
            if (!strcmp(argv[k], "ragdolls")) nrd = atoi(argv[k + 1]);
            else if (!strcmp(argv[k], "guns")) ngun = atoi(argv[k + 1]);
            else if (!strcmp(argv[k], "frames")) frames = atoi(argv[k + 1]);
            else if (!strcmp(argv[k], "load") && npre < 7) pre[npre++] = atoi(argv[k + 1]);
        }
        EaglStream *est = eagl_script_stream(s);
        float below; int ch = chunk_under(nchunk, at, &below);
        if (ch < 0) { printf("no compartment under (%.2f %.2f %.2f)\n", at[0], at[1], at[2]); return 1; }
        pre[npre++] = ch;
        for (int k = 0; k < npre; k++) {
            int c2 = pre[k];
            if (eagl_stream_resident(est, c2) || eagl_stream_resident(est, (int32_t)((uint32_t)c2 | EAGL_STREAM_AIRLOCK))) continue;
            const char *t = eagl_script_stream_fire(s, c2, 0);
            if (!t) t = eagl_script_stream_fire(s, c2, 1);
            printf("compartment c%d: trigger %s\n", c2, t ? t : "(none)");
            eagl_stream_finish(est);
            for (int j = 0; j < 4; j++, f0++) { eagl_script_step(s, NULL, 0, dt, f0); eagl_objects_update(w, &c, dt, NULL, 0, dirty); hk_step_vblanks(2.0f); }
        }
        float a[3] = { at[0], at[1], at[2] }, b[3] = { at[0], at[1], at[2] - below - 0.5f }, fr, n[3];
        if (!coll_layer_ray(&g_cw, a, b, 0, &fr, n)) { printf("no floor under the point\n"); return 1; }
        float fz = at[2] - fr * (below + 0.5f);
        printf("floor z %.3f; %d ragdolls, %d guns, %d frames\n", fz, nrd, ngun, frames);
        EaglJoint jt[SNJ]; memset(jt, 0, sizeof(jt));
        for (int i = 0; i < SNJ; i++) { strcpy(jt[i].name, SJ[i].n); jt[i].parent = SJ[i].parent; }
        EaglSkel sk = { 0 }; sk.n = SNJ; sk.j = jt;
        EaglJointPose pose[SNJ];
        for (int i = 0; i < SNJ; i++) { memset(&pose[i], 0, sizeof(pose[i])); pose[i].q[3] = 1; memcpy(pose[i].p, SJ[i].p, 12); }
        static float rest[SNJ][16], Wm[SNJ][16];
        eagl_skel_fk(&sk, pose, rest);
        static EaglRagdoll rd[16]; int ok[16] = { 0 };
        if (nrd > 16) nrd = 16;
        for (int r = 0; r < nrd; r++) {                  /* a ring around the point, each blown outwards */
            float ang = 6.2831853f * r / (nrd ? nrd : 1), cx = at[0] + 1.6f * cosf(ang), cy = at[1] + 1.6f * sinf(ang);
            float yw = ang + 0.7f * r, cyw = cosf(yw), syw = sinf(yw);
            float M[16] = { cyw, syw, 0, 0, -syw, cyw, 0, 0, 0, 0, 1, 0, cx, cy, fz + 0.02f, 1 };
            memcpy(Wm, rest, sizeof(Wm));
            EaglRagdollKick kk = { { at[0], at[1], fz + 0.5f }, r & 1, 1.0f, NULL, 0 };
            ok[r] = !eagl_ragdoll_start(&rd[r], &sk, (const float (*)[16])rest, (const float (*)[16])Wm, M, &kk);
        }
        for (int g = 0; g < ngun; g++) {                 /* guns tumbling down onto them */
            float ax = 0.3f + 0.37f * g, az = 0.23f * g, ca = cosf(ax), sa = sinf(ax), cz = cosf(az), sz = sinf(az);
            float x = at[0] - 1.2f + (g % 4) * 0.8f, y = at[1] - 1.0f + (g / 4) * 0.7f, z = fz + 1.2f + 0.3f * (g % 5);
            float M[16] = { cz, sz, 0, 0, -sz * ca, cz * ca, sa, 0, sz * sa, -cz * sa, ca, 0, x, y, z, 1 };
            hk_dump_body_create(M, RMIN, RMAX);
        }
        uint32_t dver = ~0u;                              /* the animated objects' moving triangles, as main.c sets them */
#define STORM_DYN() do { if (eagl_objects_dyncoll_version(w) != dver) { dver = eagl_objects_dyncoll_version(w); uint32_t nd = 0; \
            const float *dy = eagl_objects_dyncoll(w, &nd); \
            coll_set_dynamic_ex(&g_cw, dy, nd, eagl_objects_dynbody(w), eagl_objects_dynfilt(w), eagl_objects_dynobj(w)); } } while (0)
        STORM_DYN();
        { uint32_t nm = 0; CollMotion *mot = eagl_objects_motion(w, &nm); coll_set_motion(&g_cw, mot, nm); }
        printf("moving triangles %u\n", (unsigned)g_cw.ndyn);
        if (getenv("PH_PROF")) { hk_prof_mark = host_mark; host_mark_end(); }
        double tsum = 0;
        for (int f = 0; f < frames; f++, f0++) {
            eagl_script_step(s, NULL, 0, dt, f0);
            eagl_objects_update(w, &c, dt, NULL, 0, dirty);
            STORM_DYN();
            struct timespec t0, t1; clock_gettime(CLOCK_MONOTONIC, &t0);
            if (hk_prof_mark) host_mark("physics: (step start)");
            hk_step_vblanks(f < frames / 2 ? 2.0f : 4.0f);  /* the second half as the Vita at 15 fps */
            if (hk_prof_mark) host_mark_end();
            clock_gettime(CLOCK_MONOTONIC, &t1); tsum += (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
            for (int r = 0; r < nrd; r++) if (ok[r]) { EaglRagdollOut o; eagl_ragdoll_pose(&rd[r], &sk, pose, Wm, &o); }
            if (f % 10 == 0 || f == frames - 1) {
                int nb, na, nc, np; hk_stats(&nb, &na, &nc, &np, NULL);
                printf("f%d bodies %d active %d contacts %d points %d\n", f, nb, na, nc, np);
                for (int id = 0; id < 128; id++) {
                    float p3[3], v3[3], w3[3]; int npt;
                    if (!hk_body_state(id, p3, v3, w3, &npt)) continue;
                    float R[16]; hk_body_matrix(id, R);
                    printf(" b%d %a %a %a | %a %a %a | %a %a %a | %a %a %a | %d %d\n", id, p3[0], p3[1], p3[2], v3[0], v3[1], v3[2],
                           w3[0], w3[1], w3[2], R[0], R[5], R[10], npt, hk_body_active(id));
                }
            }
        }
        fprintf(stderr, "storm: physics %.1f ms total, %.3f ms per frame\n", tsum, tsum / frames);
        if (hk_prof_mark) {
            unsigned st = hk_pfc[HK_PF_STEPS] ? hk_pfc[HK_PF_STEPS] : 1;
            fprintf(stderr, "  %u steps; per step %.1f bodies vs world (%.1f triangles), %.1f pairs (%.1f leaf pairs), %.1f part pairs, %.0f points\n",
                    hk_pfc[HK_PF_STEPS], (double)hk_pfc[HK_PF_STATIC] / st, (double)hk_pfc[HK_PF_TRIS] / st, (double)hk_pfc[HK_PF_PAIRS] / st,
                    (double)hk_pfc[HK_PF_LEAVES] / st, (double)hk_pfc[HK_PF_KEYED] / st, (double)hk_pfc[HK_PF_POINTS] / st);
            fprintf(stderr, "  world per step: %.0f moving triangles tested, %.0f static keys, %.0f agent compares, %.1f agents made, %.1f refused, %.0f slot steps, %.0f map steps\n",
                    (double)hk_pfc[HK_PF_DYN] / st, (double)hk_pfc[HK_PF_QSTATIC] / st, (double)hk_pfc[HK_PF_AGSCAN] / st,
                    (double)hk_pfc[HK_PF_AGNEW] / st, (double)hk_pfc[HK_PF_AGFULL] / st, (double)hk_pfc[HK_PF_SLOT] / st, (double)hk_pfc[HK_PF_MAP] / st);
        }
        if (hk_prof_mark) for (int i = 0; i < g_hn; i++) fprintf(stderr, "  %-44s %9.2f ms\n", g_hl[i], g_ha[i]);
        return 0;
    }
    if (strcmp(argv[2], "drop") || argc < 6) return 2;
    float at[3] = { (float)atof(argv[3]), (float)atof(argv[4]), (float)atof(argv[5]) };
    int frames = 150, alive = -1, start = -1, watch = -1, start_at = 0, has_player = 0, player_at = 0, player_until = 1 << 30, drop_at = 0;
    float player[3] = { 0, 0, 0 }, yaw = 0;
    int pre[8], npre = 0, exp_rest = 0;
    float exp_z[2] = { -1e9f, 1e9f }, exp_moved = -1, exp_low = -1e9f;
    for (int k = 6; k < argc; k++) {                     /* options: frames N, alive OBJ, start OBJ [at F], player x y z [at F], watch PART, yaw R */
        int obj = -1;
        if (k + 1 < argc) for (int i = 0; i < eagl_objects_count(w); i++) if (!strcmp(eagl_objects_name(w, i), argv[k + 1])) obj = i;
        if (!strcmp(argv[k], "frames") && k + 1 < argc) frames = atoi(argv[++k]);
        else if (!strcmp(argv[k], "alive") && k + 1 < argc) { alive = obj; k++; }
        else if (!strcmp(argv[k], "start") && k + 1 < argc) { start = obj; k++; if (k + 2 < argc && !strcmp(argv[k + 1], "at")) { start_at = atoi(argv[k + 2]); k += 2; } }
        else if (!strcmp(argv[k], "watch") && k + 1 < argc) watch = atoi(argv[++k]);
        else if (!strcmp(argv[k], "yaw") && k + 1 < argc) yaw = (float)atof(argv[++k]);
        else if (!strcmp(argv[k], "player") && k + 3 < argc) {
            player[0] = (float)atof(argv[k + 1]); player[1] = (float)atof(argv[k + 2]); player[2] = (float)atof(argv[k + 3]); k += 3; has_player = 1;
            if (k + 2 < argc && !strcmp(argv[k + 1], "at")) { player_at = atoi(argv[k + 2]); k += 2; }
            if (k + 2 < argc && !strcmp(argv[k + 1], "until")) { player_until = atoi(argv[k + 2]); k += 2; }
        } else if (!strcmp(argv[k], "dropat") && k + 1 < argc) drop_at = atoi(argv[++k]);
        else if (!strcmp(argv[k], "load") && k + 1 < argc && npre < 8) pre[npre++] = atoi(argv[++k]);
        else if (!strcmp(argv[k], "expect_z") && k + 2 < argc) { exp_z[0] = (float)atof(argv[k + 1]); exp_z[1] = (float)atof(argv[k + 2]); k += 2; }
        else if (!strcmp(argv[k], "expect_moved") && k + 1 < argc) exp_moved = (float)atof(argv[++k]);
        else if (!strcmp(argv[k], "expect_above") && k + 1 < argc) exp_low = (float)atof(argv[++k]);
        else if (!strcmp(argv[k], "expect_rest")) exp_rest = 1;
        else { fprintf(stderr, "option %s?\n", argv[k]); return 2; }
    }
    /* the areas' streaming triggers first (the way there, then the drop's own compartment), each load finished, then
     * the collision checked under the point */
    EaglStream *est = eagl_script_stream(s);
    float below; int ch = chunk_under(nchunk, at, &below);
    if (ch < 0) { printf("no compartment under (%.2f %.2f %.2f)\n", at[0], at[1], at[2]); return 1; }
    pre[npre++] = ch;
    for (int k = 0; k < npre; k++) {
        int c2 = pre[k];
        if (eagl_stream_resident(est, c2) || eagl_stream_resident(est, (int32_t)((uint32_t)c2 | EAGL_STREAM_AIRLOCK))) continue;
        const char *t = eagl_script_stream_fire(s, c2, 0);
        if (!t) t = eagl_script_stream_fire(s, c2, 1);
        printf("compartment c%d: trigger %s\n", c2, t ? t : "(none)");
        eagl_stream_finish(est);
        for (int j = 0; j < 4; j++, f0++) {               /* its spawners */
            eagl_script_step(s, NULL, 0, dt, f0);
            eagl_objects_update(w, &c, dt, NULL, 0, dirty);
            hk_step_vblanks(2.0f);
        }
    }
    int frame = f0;
    for (int k = 0; k < 4; k++, frame++) {               /* the compartment's spawners */
        eagl_script_step(s, NULL, 0, dt, frame);
        eagl_objects_update(w, &c, dt, NULL, 0, dirty);
        hk_step_vblanks(2.0f);
    }
    if (alive >= 0) {                                    /* the object created as its spawner would */
        eagl_objects_set_alive(w, alive, 1);
        for (int k = 0; k < 2; k++, frame++) { eagl_objects_update(w, &c, dt, NULL, 0, dirty); hk_step_vblanks(2.0f); }
        printf("object %s created\n", eagl_objects_name(w, alive));
    }
    for (int id = 128; id < 1152; id++) {               /* the part bodies near the drop */
        float mn[3], mx[3]; int kinds[3], mv;
        if (!hk_keyed_info(id, mn, mx, kinds, &mv)) continue;
        if (at[0] < mn[0] - 5 || at[0] > mx[0] + 5 || at[1] < mn[1] - 5 || at[1] > mx[1] + 5) continue;
        printf("part %d: %d boxes %d capsules %d spheres (%.2f %.2f %.2f)-(%.2f %.2f %.2f)\n", id, kinds[0], kinds[1], kinds[2],
               mn[0], mn[1], mn[2], mx[0], mx[1], mx[2]);
    }
    float a[3] = { at[0], at[1], at[2] }, b[3] = { at[0], at[1], at[2] - below - 0.5f }, fr, n[3];
    int hit = coll_layer_ray(&g_cw, a, b, 0, &fr, n);
    printf("compartment c%d resident %d; collision below the drop: %s (%.3f m)\n", ch,
           eagl_stream_resident(est, ch) || eagl_stream_resident(est, (int32_t)((uint32_t)ch | EAGL_STREAM_AIRLOCK)),
           hit ? "yes" : "NO", hit ? fr * (below + 0.5f) : 0.0f);
    if (!hit) return 1;
    float cy = cosf(yaw), sy = sinf(yaw);
    float M[16] = { cy, sy, 0, 0, -sy, cy, 0, 0, 0, 0, 1, 0, at[0], at[1], at[2], 1 };
    int g = drop_at ? -1 : hk_dump_body_create(M, RMIN, RMAX);
    float lowest = 1e9f, pos[3] = { 0, 0, 0 }, vel[3] = { 0, 0, 0 }; int np = 0, rest = -1;
    for (int f = 0; f < frames; f++, frame++) {
        if (g < 0 && f == drop_at) { g = hk_dump_body_create(M, RMIN, RMAX); printf("f%3d gun dropped\n", f); }
        if (f == start_at && start >= 0) printf("f%3d start %s: %d\n", f, eagl_objects_name(w, start), eagl_objects_start(w, start));
        int pl = has_player && f >= player_at && f < player_until;
        eagl_script_step(s, pl ? player : NULL, 0, dt, frame);
        eagl_objects_update(w, &c, dt, pl ? player : NULL, 0, dirty);
        hk_step_vblanks(2.0f);
        if (g < 0) continue;
        hk_body_state(g, pos, vel, NULL, &np);
        if (pos[2] < lowest) lowest = pos[2];
        if (rest < 0 && !hk_body_active(g)) rest = f;
        if (rest >= 0 && hk_body_active(g)) rest = -1;
        if (f % 15 == 0 || f == frames - 1) {
            float R[16]; hk_body_matrix(g, R);
            printf("f%3d gun (%.3f %.3f %.3f) up %.2f v (%.3f %.3f %.3f) points %d%s", f, pos[0], pos[1], pos[2], R[10], vel[0], vel[1], vel[2], np,
                   hk_body_active(g) ? "" : " at rest");
            float mn[3], mx[3]; int kinds[3], mv;
            if (watch >= 0 && hk_keyed_info(watch, mn, mx, kinds, &mv))
                printf("  part %d (%.3f %.3f %.3f)-(%.3f %.3f %.3f)%s", watch, mn[0], mn[1], mn[2], mx[0], mx[1], mx[2], mv ? " moving" : "");
            printf("\n");
        }
    }
    if (g < 0) return 1;
    printf("gun: dropped at (%.2f %.2f %.2f), end (%.3f %.3f %.3f), lowest z %.3f, %d points, at rest from frame %d\n",
           at[0], at[1], at[2], pos[0], pos[1], pos[2], lowest, np, rest);
    float moved = sqrtf((pos[0] - at[0]) * (pos[0] - at[0]) + (pos[1] - at[1]) * (pos[1] - at[1]));
    int ok = pos[2] >= exp_z[0] && pos[2] <= exp_z[1] && (exp_moved < 0 || moved >= exp_moved) && lowest >= exp_low && (!exp_rest || rest >= 0);
    printf("%s: end z %.3f in [%.2f, %.2f], moved %.2f m (at least %.2f), lowest %.3f (at least %.2f)%s\n", ok ? "PASS" : "FAIL",
           pos[2], exp_z[0], exp_z[1], moved, exp_moved, lowest, exp_low, exp_rest ? (rest >= 0 ? ", at rest" : ", NOT at rest") : "");
    return ok ? 0 : 1;
    return 0;
}
