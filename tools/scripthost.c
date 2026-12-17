/* Host build of the level script: loads a level the way main.c does (placed objects, .bpd, GEARS files),
 * replays a walk-test step trace ("st frame has x y z dt use", as GERA_WALK_TEST logs it or tools/tour.py
 * writes it) through eagl_script_step + eagl_objects_update and prints the "[script f..]" lines, for a
 * diff against tools/script.py on any level.
 *   cc -O1 -Iport/src -o build/scripthost tools/scripthost.c port/src/{eagl_script,eagl_stream,eagl_gear,eagl_obj,eagl_bpd,\
 *      eagl_anim,eagl_cpt,eagl_model,eagl_elf,eagl_part,viv}.c -lm
 *   build/scripthost "<data>/DATA/1/1_3" trace.st */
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
#include "char/eagl_thrown.h"

static void out(const char *l) { puts(l); }
/* the NPC side the script steps (eagl_npcsm.c is not part of this harness): the meat-shield captors' cool-down */
void eagl_npcsm_meat_step(float vb) { (void)vb; }
void eagl_npcsm_world_step(float vb) { (void)vb; }
/* viewport 0's CFog record (eagl_script.h), as the level load sets it from the lfc */
static EaglFog g_fog;
static void fog_get(void *c, EaglFog *f) { (void)c; *f = g_fog; }
static void fog_set(void *c, const EaglFog *f) { (void)c; g_fog = *f; }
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
        if (w[0] == h && (w[1] == 1 || w[1] == 2) && w[2] >= 1) { *val = w[3]; return 1; }   /* (main.c's lfc_get) */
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
/* ProjectileGenerator_MachineGun's weapon: a logging stand-in (main.c: the vehicle weapons' tuning and shot) */
static int pg_wpn(void *c, const char *crp, EaglWpnTuning *w) { (void)c; (void)crp; (void)w; return 0; }
static void pg_fl(void *c, uint32_t key, const float M[16]) {
    (void)c; printf("[host] muzzle flash %08x at (%.2f %.2f %.2f)\n", (unsigned)key, M[12], M[13], M[14]);
}
static void pg_sh(void *c, const EaglWpnTuning *w, const float p[3], const float d[3], uint32_t layer, int decal) {
    (void)c; (void)w;
    printf("[host] shot from (%.2f %.2f %.2f) dir (%.6f %.6f %.6f) layer %u decal %d\n", p[0], p[1], p[2], d[0], d[1], d[2],
           (unsigned)layer, decal);
}
static int ao_n;
static int ao_new(void *c, const char *name, const char *crp, const float pos[3], const float rot[9], const char *graph) {
    (void)c; (void)rot;
    printf("[host] anim object %d: %s (%s) at (%.2f %.2f %.2f), graph %s\n", ao_n, name, crp, pos[0], pos[1], pos[2], graph);
    return ao_n++;
}
static void ao_free(void *c, int h) { (void)c; printf("[host] anim object %d destroyed\n", h); }
int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: scripthost <level dir> <trace>\n"); return 2; }
    char p[1024];
    Viv lv; snprintf(p, sizeof(p), "%s/level.viv", argv[1]);
    if (viv_open(&lv, p)) { fprintf(stderr, "cannot open %s\n", p); return 1; }
    const VivEntry *le = viv_find(&lv, "levelfile.lfc");
    uint8_t *lfc = le ? viv_read(&lv, le) : NULL;
    if (!lfc) return 1;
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
    EaglScriptFile *grs = calloc(lv.count + 1, sizeof(EaglScriptFile)); int ngrs = 0;
    for (uint32_t i = 0; i < lv.count; i++) {
        const char *n = lv.entries[i].name; size_t l = strlen(n);
        if (l < 4 || strcasecmp(n + l - 4, ".grs")) continue;
        uint8_t *d = viv_read(&lv, &lv.entries[i]);
        if (d) grs[ngrs++] = (EaglScriptFile){ strdup(n), d, lv.entries[i].size };
    }
    uint32_t npc = 0; lfc_get(lfc, le->size, "maxSoldiersInExistanceAtOnce", &npc);
    EaglParts *parts = eagl_parts_init(lfc, le->size, NULL, NULL, NULL, NULL);   /* seeds: the script's generator */
    EaglScriptLevel slv = { (int)npc, grs, ngrs, parts };
    EaglScript *s = eagl_script_init(&bpd, w, &slv, out);
    {
        uint32_t r = 0, g = 0, b = 0, fs = 0, fe = 0;
        lfc_get(lfc, le->size, "FogColor_R", &r); lfc_get(lfc, le->size, "FogColor_G", &g); lfc_get(lfc, le->size, "FogColor_B", &b);
        lfc_get(lfc, le->size, "FogStart", &fs); lfc_get(lfc, le->size, "FogEnd", &fe);
        g_fog.rgba[0] = (uint8_t)r; g_fog.rgba[1] = (uint8_t)g; g_fog.rgba[2] = (uint8_t)b; g_fog.rgba[3] = 0xFF;
        memcpy(&g_fog.start, &fs, 4); memcpy(&g_fog.end, &fe, 4);
        EaglFogHost fh = { NULL, fog_get, fog_set, NULL };
        eagl_script_set_fog_host(s, &fh);
    }
    {   /* the level's streaming info (comp.viv), then the level load's chunks 0 */
        Viv cv; char info[4096]; int nc = 0; info[0] = 0;
        snprintf(p, sizeof(p), "%s/comp.viv", argv[1]);
        if (!viv_open(&cv, p)) { nc = eagl_stream_viv_info(&cv, info, sizeof(info)); viv_close(&cv); }
        eagl_script_stream_config(s, info, nc);
        int32_t sc[4] = { 0, 0, 0, 0 };                 /* LEVELSPECIFICDATA Compartment over 0 0 0 0 */
        uint32_t hc = eagl_crc32("Compartment"), w[4];
        for (uint32_t o = 0; o + 16 <= le->size; o += 4) {
            memcpy(w, lfc + o, 16);
            if (w[0] == hc && w[1] == 1 && w[2] >= 1 && w[2] <= 64) {
                for (uint32_t k = 0; k < w[2] && k < 4; k++) memcpy(&sc[k], lfc + o + 12 + 4 * k, 4);
                break;
            }
        }
        eagl_script_start_cpts(s, sc);
        {   /* eBinding_AnimatedMech's objects: a logging stand-in (main.c: eagl_chars_animobj_new / _free) */
            static const EaglAnimObjHost aoh = { NULL, ao_new, ao_free };
            eagl_script_set_animobj_host(s, &aoh);
        }
        {   /* ProjectileGenerator_MachineGun's weapon: logged */
            static const EaglPgenHost pgh = { NULL, pg_wpn, pg_fl, pg_sh };
            eagl_script_set_pgen_host(s, &pgh);
        }
    }
    viv_close(&lv);
    uint8_t *dirty = calloc(c.nmesh + 1, 1);
    FILE *f = fopen(argv[2], "r"); if (!f) return 1;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        int fr, has, use = 0; float x, y, z, dt;
        if (strncmp(line, "st ", 3)) continue;
        if (sscanf(line + 3, "%d %d %f %f %f %f %d", &fr, &has, &x, &y, &z, &dt, &use) < 6) continue;
        float vb = (float)lroundf(dt * 59.94f), d = vb / 59.94f;
        float pl[3] = { x, y, z };
        {   /* GERA_GMSG="frame id group [id group ...]": sender-less group messages at that frame (an Action_Message's) */
            static int gfr = -2; static char gs[256];
            if (gfr == -2) { const char *u = getenv("GERA_GMSG"); gfr = -1; if (u && sscanf(u, "%d %255[^\n]", &gfr, gs) != 2) gfr = -1; }
            if (gfr >= 0 && fr >= gfr) {
                const char *q = gs; unsigned id, gr; int nc;
                while (sscanf(q, "%u %x%n", &id, &gr, &nc) == 2) { eagl_script_group_message(s, id, gr); q += nc; }
                gfr = -1;
            }
        }
        {   /* GERA_UMSG="frame name": broadcast a user message at that frame (a host check's stand-in sender) */
            static int ufr = -2; static char un[128];
            if (ufr == -2) { const char *u = getenv("GERA_UMSG"); ufr = -1; if (u && sscanf(u, "%d %127s", &ufr, un) != 2) ufr = -1; }
            if (ufr >= 0 && fr >= ufr) { eagl_script_user_message(s, -1, eagl_crc32(un)); ufr = -1; }
        }
        {   /* GERA_OCMSG="frame object message": a message on one object's own component bus (a DestructableComponent's
             * OnEnterDamageState / OnDie, main.c's ds_message) */
            static int ofr = -2; static char on_[128], om[128];
            if (ofr == -2) { const char *u = getenv("GERA_OCMSG"); ofr = -1; if (u && sscanf(u, "%d %127s %127[^\n]", &ofr, on_, om) != 3) ofr = -1; }
            if (ofr >= 0 && fr >= ofr) {
                for (int i = 0; i < eagl_objects_count(w); i++)
                    if (!strcmp(eagl_objects_name(w, i), on_)) { printf("[host] %s (%d, alive %d): '%s'\n", on_, i, eagl_objects_alive(w, i), om); eagl_script_obj_component_message(s, i, eagl_crc32(om)); }
                ofr = -1;
            }
        }
        {   /* the placed objects' type-0 proximity entities (main.c's script step does the same) */
            static uint32_t ok[4096]; static float op[4096 * 3]; static uint8_t ou[4096];
            int on = eagl_objects_npc_entities(w, ok, op, ou, 4096);
            on = eagl_thrown_entities(ok, op, ou, on, 4096);
            eagl_script_obj_proximity(s, ok, op, ou, on);
        }
        {   /* GERA_FAKENPC="frame x y z [frame2]": a stand-in soldier (the level's first NPC instance) at that point from
             * that frame (and gone again from frame2), for the soldiers' 0x15e / 0x15f */
            static int ffr = -2, fend = 1 << 30; static float fp[3]; static const void *fid;
            if (ffr == -2) {
                const char *u = getenv("GERA_FAKENPC"); ffr = -1;
                if (u && sscanf(u, "%d %f %f %f %d", &ffr, &fp[0], &fp[1], &fp[2], &fend) < 4) ffr = -1;
                for (uint32_t i = 0; ffr >= 0 && i < bpd.nobj && !fid; i++) if (!strcmp(bpd.obj[i].cls, "NPC")) fid = &bpd.obj[i];
            }
            if (fid && fr >= ffr) { uint8_t kn = 0; float far_[3] = { 1e6f, 1e6f, 1e6f }; eagl_script_npc_proximity(s, &fid, fr < fend ? fp : far_, &kn, 1); }
        }
        eagl_script_step(s, has ? pl : NULL, use, d, fr);
        eagl_objects_update(w, &c, d, has ? pl : NULL, 0, dirty);
    }
    if (getenv("GERA_THREAT"))                     /* (the hearing check on every entity) */
        for (uint32_t i = 0; i < bpd.nobj; i++) {
            float q[3];
            if (eagl_script_enc_threat_point(s, (int)i, q)) printf("threat: entity %u -> (%.2f %.2f %.2f)\n", (unsigned)i, q[0], q[1], q[2]);
        }
    eagl_script_free(s);
    return 0;
}
