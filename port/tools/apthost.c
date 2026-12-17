/* Host check for the Apt runtime and the pause menu bridge: runs DATA/SHARED/UI/FE's movies with eagl_ui's game side,
 * logs the movies' traces and fscommands, and rasterises frames to PPM.
 * Build: cc -O1 -g -Iport/src -o apthost port/tools/apthost.c port/src/ui/eagl_apt.c port/src/ui/eagl_apt_vm.c
 *        port/src/ui/eagl_ui.c port/src/render/eagl_shpx.c port/src/ui/eagl_text.c port/src/game/eagl_profile.c port/src/core/eagl_bpd.c
 *        port/src/game/eagl_stats.c
 *        port/src/core/viv.c -lm
 * Run:   apthost <data dir with UI/FE and LANG/Eng> <commands...>
 *        open            the pause menu (pgmain.swf, as the level's AptObject)
 *        stats           a played tracker (eagl_stats) and the stats screen (UI state 3)
 *        t<n>            n frames at 1/30 s
 *        k<code>         a key pressed and released (37 left 38 up 39 right 40 down 301 Start 302 A 303 B 304 Y 305 X)
 *        s<file.ppm>     the frame as a PPM (960 x 544, a grey stand-in for the game behind)
 *        dis             (built with -DAPT_DISASM) a static listing of every action block entered from then on, to stderr
 *        complete<d>     every campaign record completed with the best difficulty d, highest / current level 1_11
 *        prof            the profile's difficulty, highest and current level
 *        w<text> / W     (APT_SYSKB set: the system keyboard's stand-in is up) answered done with text / cancelled
 *        q               quit */
#include "ui/eagl_apt.h"
#include "ui/eagl_ui.h"
#include "ui/dbgmenu.h"
#include "ui/eagl_text.h"
#include "core/eagl_bpd.h"
#include "game/eagl_stats.h"
#include "ui/bootscr.h"
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static char g_dir[512];
static EaglProfile g_prof;
static int g_tut;

static FILE *fopen_ci(const char *root, const char *rel) {    /* a case-insensitive path below root */
    char cur[1024]; snprintf(cur, sizeof cur, "%s", root);
    char tmp[512]; snprintf(tmp, sizeof tmp, "%s", rel);
    for (char *p = strtok(tmp, "/\\"); p; p = strtok(NULL, "/\\")) {
        DIR *d = opendir(cur); if (!d) return NULL;
        struct dirent *e; char found[256] = "";
        while ((e = readdir(d))) if (!strcasecmp(e->d_name, p)) { snprintf(found, sizeof found, "%s", e->d_name); break; }
        closedir(d);
        if (!found[0]) return NULL;
        size_t l = strlen(cur); snprintf(cur + l, sizeof cur - l, "/%s", found);
    }
    return fopen(cur, "rb");
}
static int h_read(void *u, const char *path, uint8_t **data, uint32_t *size) {
    (void)u;
    char rel[600]; snprintf(rel, sizeof rel, "UI/FE/%s", path);
    FILE *f = fopen_ci(g_dir, rel);
    if (!f) return -1;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    *data = malloc((size_t)n); if (!*data) { fclose(f); return -1; }
    *size = (uint32_t)fread(*data, 1, (size_t)n, f); fclose(f);
    return 0;
}
/* textures: RGBA images kept for the rasteriser */
typedef struct { int w, h; uint8_t *px; } Tex;
static Tex g_tex[256]; static int g_ntex = 1;
static void dxt_block(const uint8_t *b, int fmt, uint8_t out[16][4]) {
    const uint8_t *c = b + (fmt == 0x60 ? 0 : 8);
    uint16_t c0 = c[0] | c[1] << 8, c1 = c[2] | c[3] << 8;
    uint8_t pal[4][4];
    for (int i = 0; i < 2; i++) { uint16_t v = i ? c1 : c0; pal[i][0] = (uint8_t)((v >> 11) * 255 / 31); pal[i][1] = (uint8_t)((v >> 5 & 63) * 255 / 63); pal[i][2] = (uint8_t)((v & 31) * 255 / 31); pal[i][3] = 255; }
    if (c0 > c1 || fmt != 0x60) { for (int k = 0; k < 3; k++) { pal[2][k] = (uint8_t)((2 * pal[0][k] + pal[1][k]) / 3); pal[3][k] = (uint8_t)((pal[0][k] + 2 * pal[1][k]) / 3); } pal[2][3] = pal[3][3] = 255; }
    else { for (int k = 0; k < 3; k++) { pal[2][k] = (uint8_t)((pal[0][k] + pal[1][k]) / 2); pal[3][k] = 0; } pal[2][3] = 255; pal[3][3] = 0; }
    uint32_t idx = c[4] | c[5] << 8 | c[6] << 16 | (uint32_t)c[7] << 24;
    for (int i = 0; i < 16; i++) memcpy(out[i], pal[idx >> (2 * i) & 3], 4);
    if (fmt == 0x61) for (int i = 0; i < 16; i++) { int a = b[i / 2] >> (4 * (i & 1)) & 15; out[i][3] = (uint8_t)(a * 17); }
    if (fmt == 0x62) {
        uint8_t a0 = b[0], a1 = b[1], ap[8]; ap[0] = a0; ap[1] = a1;
        if (a0 > a1) for (int i = 1; i < 7; i++) ap[i + 1] = (uint8_t)(((7 - i) * a0 + i * a1) / 7);
        else { for (int i = 1; i < 5; i++) ap[i + 1] = (uint8_t)(((5 - i) * a0 + i * a1) / 5); ap[6] = 0; ap[7] = 255; }
        uint64_t bits = 0; for (int i = 0; i < 6; i++) bits |= (uint64_t)b[2 + i] << (8 * i);
        for (int i = 0; i < 16; i++) out[i][3] = ap[bits >> (3 * i) & 7];
    }
}
static int h_tex_image(void *u, const ShpxImage *img) {
    (void)u;
    if (g_ntex >= 256) return 0;
    Tex *t = &g_tex[g_ntex]; t->w = img->width; t->h = img->height; t->px = malloc((size_t)t->w * t->h * 4);
    if (!t->px) return 0;
    if (!img->compressed) memcpy(t->px, img->pixels, (size_t)t->w * t->h * 4);
    else {
        int bs = img->type == 0x60 ? 8 : 16;
        for (int by = 0; by < (t->h + 3) / 4; by++) for (int bx = 0; bx < (t->w + 3) / 4; bx++) {
            uint8_t o[16][4]; dxt_block(img->pixels + (by * ((t->w + 3) / 4) + bx) * bs, img->type, o);
            for (int i = 0; i < 16; i++) { int x = bx * 4 + (i & 3), y = by * 4 + i / 4; if (x < t->w && y < t->h) memcpy(t->px + (y * t->w + x) * 4, o[i], 4); }
        }
    }
    return g_ntex++;
}
static int h_tex_rgba(void *u, int handle, int w, int h, const uint8_t *rgba) {
    (void)u;
    if (!handle) { if (g_ntex >= 256) return 0; handle = g_ntex++; }
    Tex *t = &g_tex[handle]; free(t->px); t->w = w; t->h = h; t->px = malloc((size_t)w * h * 4);
    if (t->px) memcpy(t->px, rgba, (size_t)w * h * 4);
    return handle;
}
static void h_tex_free(void *u, int handle) { (void)u; if (handle > 0 && handle < 256) { free(g_tex[handle].px); g_tex[handle].px = NULL; } }
static const char *h_localize(void *u, const char *key, char *buf, int cap) {
    (void)u;
    const uint16_t *s = eagl_text_get_name(key);
    if (!s) return NULL;
    int n = 0;
    for (; *s && n < cap - 4; s++) {
        uint32_t c = *s;
        if (c < 0x80) buf[n++] = (char)c;
        else if (c < 0x800) { buf[n++] = (char)(0xc0 | c >> 6); buf[n++] = (char)(0x80 | (c & 63)); }
        else { buf[n++] = (char)(0xe0 | c >> 12); buf[n++] = (char)(0x80 | (c >> 6 & 63)); buf[n++] = (char)(0x80 | (c & 63)); }
    }
    buf[n] = 0; return buf;
}
static int g_quiet;
static void h_trace(void *u, const char *s) { (void)u; if (!g_quiet) printf("  trace: %s\n", s); }
static void g_log(void *u, const char *s) { (void)u; printf("  %s\n", s); }
static int g_objs = 1;
static int g_objective(void *u, int n, uint32_t *text, int *shown, int *done) {
    (void)u;
    if (n > 3) return 0;
    char k[32]; snprintf(k, sizeof k, "13_Objective%02d", n);
    *text = eagl_crc32(k); *shown = n <= g_objs; *done = n == 1 ? 0 : 0;
    return 1;
}
static int g_text_exists(void *u, uint32_t key) { (void)u; return eagl_text_get(key) != NULL; }
static void g_sound(void *u, const char *a) { (void)u; printf("  sound: %s\n", a); }
static int g_exit = -1;
static void g_exit_state(void *u, int st, int nm, int nl) { (void)u; printf("  exit state %d (next %d_%d)\n", st, nm, nl); g_exit = st; }
static void g_options(void *u) {
    (void)u;
    printf("  options: invert %d vib %d aim %d level %d xs %.2f ys %.2f config %d\n", g_prof.b[PRF_INVERT], g_prof.b[PRF_VIBRATE],
           g_prof.b[PRF_AIMBITS] & 1, g_prof.b[PRF_AIMBITS] >> 1 & 1, eagl_profile_f(&g_prof, PRF_XSENS), eagl_profile_f(&g_prof, PRF_YSENS), g_prof.b[PRF_BUTTONS]);
}

/* a small rasteriser: textured, vertex-coloured, alpha-blended triangles */
#define W 960
#define HH 544
static float fb[HH][W][3];
static void raster(const AptBatch *b) {
    const Tex *t = b->tex > 0 && b->tex < 256 && g_tex[b->tex].px ? &g_tex[b->tex] : NULL;
    for (int i = 0; i + 2 < b->nv; i += 3) {
        const float *v[3] = { b->xyuv + i * 4, b->xyuv + (i + 1) * 4, b->xyuv + (i + 2) * 4 };
        const uint8_t *c[3] = { b->rgba + i * 4, b->rgba + (i + 1) * 4, b->rgba + (i + 2) * 4 };
        float x0 = fminf(v[0][0], fminf(v[1][0], v[2][0])), x1 = fmaxf(v[0][0], fmaxf(v[1][0], v[2][0]));
        float y0 = fminf(v[0][1], fminf(v[1][1], v[2][1])), y1 = fmaxf(v[0][1], fmaxf(v[1][1], v[2][1]));
        float area = (v[1][0] - v[0][0]) * (v[2][1] - v[0][1]) - (v[2][0] - v[0][0]) * (v[1][1] - v[0][1]);
        if (fabsf(area) < 1e-6f) continue;
        for (int y = (int)fmaxf(0, floorf(y0)); y <= (int)fminf(HH - 1, ceilf(y1)); y++)
            for (int x = (int)fmaxf(0, floorf(x0)); x <= (int)fminf(W - 1, ceilf(x1)); x++) {
                float px = x + 0.5f, py = y + 0.5f;
                float w0 = ((v[1][0] - px) * (v[2][1] - py) - (v[2][0] - px) * (v[1][1] - py)) / area;
                float w1 = ((v[2][0] - px) * (v[0][1] - py) - (v[0][0] - px) * (v[2][1] - py)) / area;
                float w2 = 1 - w0 - w1;
                if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                float col[4];
                for (int k = 0; k < 4; k++) col[k] = (w0 * c[0][k] + w1 * c[1][k] + w2 * c[2][k]) / 255.0f;
                if (t) {
                    float u = w0 * v[0][2] + w1 * v[1][2] + w2 * v[2][2], vv = w0 * v[0][3] + w1 * v[1][3] + w2 * v[2][3];
                    int tx = (int)floorf(u * t->w), ty = (int)floorf(vv * t->h);
                    if (tx < 0) tx = 0;
                    if (ty < 0) ty = 0;
                    if (tx >= t->w) tx = t->w - 1;
                    if (ty >= t->h) ty = t->h - 1;
                    const uint8_t *s = t->px + (ty * t->w + tx) * 4;
                    for (int k = 0; k < 4; k++) col[k] *= s[k] / 255.0f;
                }
                for (int k = 0; k < 4; k++) col[k] += b->add[k];
                float a = fminf(1, fmaxf(0, col[3]));
                for (int k = 0; k < 3; k++) fb[y][x][k] = fb[y][x][k] * (1 - a) + fminf(1, fmaxf(0, col[k])) * a;
            }
    }
}
/* the debug menu (dbgmenu.c) over the movie: its triangles through the same rasteriser, a stand-in host */
static uint32_t d_tex(void *u, int w, int h, const uint8_t *rgba) { (void)u; return (uint32_t)h_tex_rgba(NULL, 0, w, h, rgba); }
static void d_draw(void *u, uint32_t tex, const float *xyuv, const uint8_t *rgba, int nv) {
    (void)u; AptBatch b = { (int)tex, nv, xyuv, rgba, { 0, 0, 0, 0 } }; raster(&b);
}
static int d_sw[DBG_NITEMS], d_ingame = 1;
static const char *const D_LV[] = { "Fort Knox 1 (1_3)", "Auric 1 (1_20)", "Hong Kong 1 (1_30)" };
static const char *const D_WP[] = { "Desert Eagle", "P90", "RPG" };
static const char *const D_CK[] = { "SavePoint01", "SavePoint02", "SavePoint03" };
static int d_enabled(void *u, int i) { (void)u; return d_ingame || i == DBG_SCREENSHOT || i == DBG_LEVEL; }
static int d_nch(void *u, int i) { (void)u; return i == DBG_LEVEL || i == DBG_WEAPON || i == DBG_CKPT ? 3 : 0; }
static const char *d_ch(void *u, int i, int k) { (void)u; return i == DBG_LEVEL ? D_LV[k] : i == DBG_CKPT ? D_CK[k] : D_WP[k]; }
static int d_state(void *u, int i) { (void)u; return i == DBG_CKPT ? 1 : d_sw[i]; }
static void d_run(void *u, int i, int k) {
    (void)u; printf("debug menu: item %d choice %d\n", i, k);
    if (i >= DBG_GOD && i <= DBG_MEMORY) d_sw[i] ^= 1;
    if (i == DBG_WEAPON) dbg_menu_status("Spawned: %s", D_WP[k]);
}
static int g_gsw[GFX_NITEMS] = { 0, 1, 0, 1, 7, 6, 8, 0, 3, 0 };   /* (the Vita Options page's switches as by default: 60 FPS Mode and Dynamic Resolution off; the values' default choices: 14 %, 12 %, 1.8, Rear Touch, 15 %) */
static int g_state(void *u, int i) { (void)u; return i >= 0 && i < GFX_NITEMS ? g_gsw[i] : 0; }
static int g_en(void *u, int i) { (void)u; return i != GFX_REAR_DZ || g_gsw[GFX_EYE_BUTTON] == 0; }
static int g_nch(void *u, int i) { (void)u; return i == GFX_MOVE_DZ || i == GFX_LOOK_DZ ? 16 : i == GFX_LOOK_CURVE ? 15 : i == GFX_EYE_BUTTON ? 2 : i == GFX_REAR_DZ ? 7 : 0; }
static const char *g_ch(void *u, int i, int k) {
    (void)u; static char b[16];
    if (i == GFX_EYE_BUTTON) return k ? "Select" : "Rear Touch";
    if (i == GFX_LOOK_CURVE) snprintf(b, sizeof b, "%.1f", 1.0 + 0.1 * k); else snprintf(b, sizeof b, "%d%%", (i == GFX_REAR_DZ ? 5 : 2) * k);
    return b;
}
static void g_run(void *u, int i, int k) { (void)u; if (i >= 0 && i <= GFX_GLOW_HAZE) g_gsw[i] ^= 1; else if (i < GFX_BACK) g_gsw[i] = k; else return; printf("graphics: item %d now %d\n", i, g_gsw[i]); }
static void g_open(void *u) { (void)u; printf("graphics menu: opened\n"); static const DbgMenuHost h = { NULL, g_en, g_nch, g_ch, g_state, g_run, NULL }; dbg_menu_open_graphics(&h); }
static void d_open(void *u) { (void)u; printf("debug menu: opened\n"); static const DbgMenuHost h = { NULL, d_enabled, d_nch, d_ch, d_state, d_run }; dbg_menu_open(&h); }
static void shot(const char *path) {
    for (int y = 0; y < HH; y++) for (int x = 0; x < W; x++) { float g = 0.25f + 0.25f * (float)y / HH; fb[y][x][0] = g; fb[y][x][1] = g * 1.05f; fb[y][x][2] = g * 0.9f; }
    const AptBatch *b; int n = apt_render(W, HH, &b);
    int nv = 0;
    int lo = 0, hi = n - 1;                            /* (APT_SHOT_RANGE=lo-hi: only those batches) */
    if (getenv("APT_SHOT_RANGE")) sscanf(getenv("APT_SHOT_RANGE"), "%d-%d", &lo, &hi);
    if (getenv("APT_SHOT_BLACK")) memset(fb, 0, sizeof fb);
    for (int i = 0; i < n; i++) { if (i < lo || i > hi) continue; raster(&b[i]); nv += b[i].nv; }
    dbg_menu_draw();
    FILE *f = fopen(path, "wb"); if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", W, HH);
    for (int y = 0; y < HH; y++) for (int x = 0; x < W; x++) { uint8_t p[3]; for (int k = 0; k < 3; k++) p[k] = (uint8_t)(fminf(1, fb[y][x][k]) * 255); fwrite(p, 1, 3, f); }
    fclose(f);
    printf("shot %s: %d batches, %d vertices\n", path, n, nv);
}

/* the front end's host side: profiles in /tmp/apthost_save/<name>, movies and music logged */
#include <sys/stat.h>
#define HSAVE "/tmp/apthost_save"
static void h_movie(void *u, const char *p) { (void)u; printf("  movie: %s\n", p); }
static void h_music(void *u, int e) { (void)u; printf("  music: event %d\n", e); }
static int h_plist(void *u, char names[][12], int max) {
    (void)u; int n = 0; DIR *d = opendir(HSAVE); if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d)) && n < max) if (e->d_name[0] != '.') snprintf(names[n++], 12, "%.11s", e->d_name);
    closedir(d); return n;
}
static int h_pread(void *u, const char *nm, EaglProfile *o) { (void)u; char p[256]; snprintf(p, sizeof p, HSAVE "/%s", nm); return eagl_profile_read(o, p); }
static int h_pwrite(void *u, const EaglProfile *pr) {
    (void)u; mkdir(HSAVE, 0777); char p[256]; snprintf(p, sizeof p, HSAVE "/%.8s", (const char *)pr->b);
    printf("  profile written: %s\n", p); return eagl_profile_write(pr, p);
}
static int h_lvex(void *c, const char *sec) { (void)c; return strcmp(sec, "1_4") != 0; }   /* (game.cfg's campaign sections) */
static void h_pnew(void *u, EaglProfile *o) { (void)u; eagl_profile_defaults(o, 0, h_lvex, NULL); o->b[PRF_AIMBITS] |= 1; }
static void h_papplied(void *u) { (void)u; printf("  profile in use: %.8s\n", (const char *)g_prof.b); }
static EaglUiUnlocks g_unl;
/* the stats screen's stand-in level (1_3's StatsTuning) and a played tracker */
static int st_tune(void *c, const char *n, int *v) {
    (void)c;
    static const struct { const char *n; int v; } T[] = { { "PointsTotalKillsMultiplier", 1 }, { "PrecisionBonus", 25 },
        { "DifficultyBonusBronze", 0 }, { "DifficultyBonusSilver", 20 }, { "DifficultyBonusGold", 45 }, { "DifficultyBonusDiamond", 100 },
        { "LevelExperienceBronze", 50 }, { "LevelExperienceSilver", 60 }, { "LevelExperienceGold", 75 }, { "LevelExperienceDiamond", 100 },
        { "FtKnox1", 60 }, { "FtKnox2", 120 }, { "FtKnox3", 180 }, { "FtKnox4", 240 }, { "PerfectShotMultiplier", 2 },
        { "KnockdownMultiplier", 1 }, { "ExplosiveMultiplier", 2 }, { "HostageMultiplier", 2 } };
    for (unsigned i = 0; i < sizeof T / sizeof T[0]; i++) if (!strcmp(T[i].n, n)) { *v = T[i].v; return 1; }
    return 0;
}
static void st_icon(void *c, const char *t) { (void)c; printf("  hud: KillIcon0 %s\n", t); }
static void st_log(void *c, const char *t) { (void)c; printf("  %s\n", t); }
/* (main.c's stats_unlocks for the host's lists, on 1_3 of mission 1) */
static void st_unlocks(void *c, int score) {
    (void)c;
    for (int t = 0; t < UNL_KINDS; t++)
        for (int i = 0; i < g_unl.n[t] && i < 32; i++)
            if (eagl_stats_unlock_earned(&g_prof.b[eagl_unl_state_off(t, i)], 0, g_unl.item[t][i].need, g_unl.item[t][i].at_level,
                                         g_unl.item[t][i].at_mission, 3, 1, score))
                printf("  stats: unlocked list %d item %d (%s, needs %d)\n", t, i, g_unl.item[t][i].name, g_unl.item[t][i].need);
}
static void st_play(void) {
    static const EaglStatsHost h = { NULL, st_icon, st_unlocks, st_log };
    eagl_stats_set_host(&h);
    eagl_stats_tuning(st_tune, NULL, &g_prof);
    eagl_stats_reset(1);
    uint32_t walther = 0x352156fdu, p90 = 0xc6f6f8f8u;
    eagl_stats_add_weapon(walther, 1.0f); eagl_stats_add_weapon(p90, 1.0f); eagl_stats_add_weapon(0x03ab6c6au, 1.0f);
    eagl_stats_add_weapon(0x3b347e9au, 1.0f);
    for (int i = 0; i < 40; i++) eagl_stats_weapon(0, i & 1 ? p90 : walther, 0);
    for (int i = 0; i < 22; i++) eagl_stats_weapon_event(0, i & 1 ? p90 : walther, 1);
    for (int i = 0; i < 9; i++) { eagl_stats_add(0, ST_SPAWNED); eagl_stats_weapon_event(0, i & 1 ? p90 : walther, 2); }
    eagl_stats_object_event(0, ST_PERFECT); eagl_stats_object_event(0, ST_PERFECT); eagl_stats_object_event(0, ST_EXPLOSIVE);
    eagl_stats_add(0, ST_HOSTAGE);
    static uint8_t st[EAGL_STATS_BLOCK], start[EAGL_STATS_BLOCK];
    eagl_stats_block_clear(st); eagl_stats_block_clear(start);
    eagl_stats_set_cumulative(g_prof.b + PRF_STATS);
    printf("stats: score %d, total %d\n", eagl_stats_score(0), eagl_stats_screen(st, start, g_prof.b + PRF_STATS, 1));
}

/* (APT_SYSKB) the system keyboard's stand-in for the movies' keyboard (eagl_ui text_begin / text_poll) */
static int g_kb_on, g_kb_r; static char g_kb_text[64];
static int h_tbegin(void *u, const char *t, int max, int pw, int sp) { (void)u; printf("  system keyboard: \"%s\", at most %d, password %d, spaces %d\n", t, max, pw, sp); g_kb_on = 1; g_kb_r = 0; return 1; }
static int h_tpoll(void *u, char *out, int cap) { (void)u; if (!g_kb_on || !g_kb_r) return 0; g_kb_on = 0; snprintf(out, (size_t)cap, "%s", g_kb_text); return g_kb_r; }
int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: apthost <data dir> <commands>\n"); return 1; }
    snprintf(g_dir, sizeof g_dir, "%s", argv[1]);
    char lang[600]; snprintf(lang, sizeof lang, "%s/LANG/Eng/", g_dir);
    int lvn = getenv("APT_LEVEL") ? atoi(getenv("APT_LEVEL")) : 3;
    printf("text: %d strings\n", eagl_text_load(lang, "eng", 1, lvn, NULL));
    eagl_profile_defaults(&g_prof, 0, h_lvex, NULL);       /* (the campaign's records, as a new profile's) */
    g_prof.b[PRF_AIMBITS] |= 1;
    FILE *ff = fopen_ci(g_dir, "UI/FE/FONTS/eurostib.ttf");
    static uint8_t ttf[1 << 20]; uint32_t tn = 0;
    if (ff) { tn = (uint32_t)fread(ttf, 1, sizeof ttf, ff); fclose(ff); }
    AptHost h = { h_read, h_tex_image, h_tex_rgba, h_tex_free, NULL, NULL, h_localize, h_trace, NULL };
    EaglUiGame gm = { &g_prof, 1, 3, 1, &g_tut, g_objective, g_text_exists, g_sound, g_exit_state, g_options, g_log, NULL,
                      h_movie, h_music, h_plist, h_pread, h_pwrite, h_pnew, h_papplied, &g_unl, NULL,
                      getenv("APT_NODEBUG") ? NULL : d_open, g_open,   /* (APT_NODEBUG: no gera_debug in vita.cfg, the entry hidden) */
                      getenv("APT_SYSKB") ? h_tbegin : NULL, getenv("APT_SYSKB") ? h_tpoll : NULL };
    {
        DbgMenuGfx dg = { NULL, d_tex, d_draw };
        printf("debug menu font: %d\n", dbg_menu_init(&dg, ttf, tn));
        d_ingame = lvn != 99;
    }
    {   /* (a few unlocks to see the lists; APT_ART=n: n art packs as 1_99's, earned in pairs on 1_3, 1_21, 1_33, 1_41,
         * 1_56, 1_81, 1_91, 1_11 for scores 0 / 100 here; APT_ART_SEEN=mask: those seen, state 2) */
        static const int AT[8] = { 3, 21, 33, 41, 56, 81, 91, 11 };
        int na = getenv("APT_ART") ? atoi(getenv("APT_ART")) : 2;
        unsigned seen = getenv("APT_ART_SEEN") ? (unsigned)strtoul(getenv("APT_ART_SEEN"), NULL, 0) : 0;
        g_unl.n[UNL_ART] = na < 0 ? 0 : na > 32 ? 32 : na;
        for (int i = 0; i < g_unl.n[UNL_ART]; i++) {
            snprintf(g_unl.item[UNL_ART][i].name, 40, "$Art_Pack%d", i + 1);
            g_unl.item[UNL_ART][i].at_level = AT[(i / 2) & 7]; g_unl.item[UNL_ART][i].at_mission = 1;
            g_unl.item[UNL_ART][i].need = i & 1 ? 100 : 0; g_unl.item[UNL_ART][i].eye = i ? 2 : 0;
            if (seen >> i & 1) g_prof.b[eagl_unl_state_off(UNL_ART, i)] = 2;
        }
    }
    printf("apt_open: %d (font %u bytes)\n", eagl_ui_init(&gm, &h, ttf, tn), tn);
    for (int i = 2; i < argc; i++) {
        const char *c = argv[i];
        if (!strcmp(c, "open")) printf("open: %d\n", eagl_ui_open_pause("pgmain.swf", 0));
        else if (!strcmp(c, "stats")) { st_play(); printf("stats: %d\n", eagl_ui_open_stats("pgmain.swf", 0)); }
        else if (!strcmp(c, "boot")) printf("boot: %d\n", eagl_ui_open_shell("pgmain.swf", 1));
        else if (!strncmp(c, "bootscr", 7)) {           /* bootscr<file.ppm>: the shader-caching screen's picture (bootscr.c) */
            static uint8_t px[BS_W * BS_H * 4]; float bar[4];
            static const char *const body[] = { "Compiling the game's shaders for your PS Vita", "and saving them to the memory card.",
                                                "This happens on the first start and after an", "update that changes them." };
            BsText t = { "PREPARING SHADERS", "One moment, please", body, 4 };
            int n = bootscr_compose(px, apt_ui_image, ttf, &t, bar);
            for (int y = (int)bar[1]; y < (int)bar[3]; y++) for (int x = (int)bar[0]; x < (int)(bar[0] + (bar[2] - bar[0]) * 0.6f); x++) {
                uint8_t *o = px + (y * BS_W + x) * 4; o[0] = 230; o[1] = 155; o[2] = 0; }   /* (a stand-in bar at 60 %) */
            FILE *o = fopen(c + 7, "wb");
            if (o) { fprintf(o, "P6\n%d %d\n255\n", BS_W, BS_H); for (int i = 0; i < BS_W * BS_H; i++) fwrite(px + i * 4, 1, 3, o); fclose(o); }
            printf("bootscr %s: %d batches, bar %.0f..%.0f x %.0f..%.0f\n", c + 7, n, bar[0], bar[2], bar[1], bar[3]);
        }
        else if (c[0] == 'd' && c[1] == '/') {          /* d<file>: the frame's draw list as text (tex, nv, add, then x y u v r g b a per vertex) */
            FILE *o = fopen(c + 1, "w"); const AptBatch *b; int n = apt_render(W, HH, &b);
            for (int i = 0; o && i < n; i++) {
                fprintf(o, "batch %d tex %d nv %d add %g %g %g %g\n", i, b[i].tex, b[i].nv, b[i].add[0], b[i].add[1], b[i].add[2], b[i].add[3]);
                for (int k = 0; k < b[i].nv; k++) fprintf(o, "  %.4f %.4f %.6f %.6f %d %d %d %d\n", b[i].xyuv[k * 4], b[i].xyuv[k * 4 + 1],
                    b[i].xyuv[k * 4 + 2], b[i].xyuv[k * 4 + 3], b[i].rgba[k * 4], b[i].rgba[k * 4 + 1], b[i].rgba[k * 4 + 2], b[i].rgba[k * 4 + 3]);
            }
            if (o) fclose(o);
            printf("draw list %s: %d batches\n", c + 1, n);
        }
        else if (!strcmp(c, "shell")) printf("shell: %d\n", eagl_ui_open_shell("pgmain.swf", 0));
#ifdef APT_DISASM
        else if (!strcmp(c, "dis")) { extern int apt_disasm_on; apt_disasm_on = 1; }   /* (-DAPT_DISASM: list each action block entered) */
#endif
        else if (!strncmp(c, "complete", 8)) {          /* complete<d>: every campaign record completed, best difficulty d */
            int d = atoi(c + 8);
            for (int r = 0; r < EAGL_PROFILE_NREC; r++) {
                uint8_t *q = g_prof.b + PRF_RECORDS + 4 * r; uint16_t f = (uint16_t)(q[0] | q[1] << 8);
                if ((f & 7) != 1 || (f >> 3 & 0x7f) == 4 || (f >> 3 & 0x7f) == 99) continue;
                f = (uint16_t)((f & ~0xc00) | 0x1000 | (d & 3) << 10); q[0] = (uint8_t)f; q[1] = (uint8_t)(f >> 8);
            }
            uint32_t fl; memcpy(&fl, g_prof.b + PRF_FLAGS, 4);
            fl = (fl & ~0xfff000u) | 20u << 12 | 20u << 18; memcpy(g_prof.b + PRF_FLAGS, &fl, 4);   /* highest / current: 1_11 */
            printf("campaign completed (best difficulty %d): one life %d (original rule %d)\n", d,
                   eagl_profile_one_life(&g_prof, 0, EAGL_OLM_GERA), eagl_profile_one_life(&g_prof, 0, EAGL_OLM_ORIGINAL));
        }
        else if (!strcmp(c, "prof")) printf("profile: difficulty %d, highest %d, current %d\n", eagl_profile_difficulty(&g_prof),
                                            eagl_profile_highest(&g_prof), eagl_profile_current(&g_prof));
        else if (!strcmp(c, "quiet")) g_quiet = 1;
        else if (!strcmp(c, "calls")) { extern int apt_debug_calls; apt_debug_calls = 1; }
        else if (!strcmp(c, "loud")) g_quiet = 0;
        else if (c[0] == 't') { int n = atoi(c + 1); for (int k = 0; k < n; k++) { dbg_menu_input(0, 1.0f / 30.0f); eagl_ui_frame(1.0f / 30.0f); } printf("(%d frames) active %d\n", n, eagl_ui_active()); }
        else if (c[0] == 'k') { int code = atoi(c + 1); printf("key %d\n", code); eagl_ui_key(code, 1); eagl_ui_frame(1.0f / 30.0f); eagl_ui_key(code, 0); }
        else if (c[0] == 'd' && c[1] >= '0' && c[1] <= '9') { int code = atoi(c + 1); printf("down %d\n", code); eagl_ui_key(code, 1); }
        else if (c[0] == 'u' && c[1] >= '0' && c[1] <= '9') { int code = atoi(c + 1); printf("up %d\n", code); eagl_ui_key(code, 0); }
        else if (c[0] == 's') shot(c + 1);
        else if (c[0] == 'e') { extern const char *apt_debug_eval(const char *); printf("eval %s = %s\n", c + 1, apt_debug_eval(c + 1)); }
        else if (c[0] == 'v') {                          /* v<object>.<name>=<value> */
            extern void apt_debug_set(const char *, const char *, const char *);
            char b[256]; snprintf(b, sizeof b, "%s", c + 1);
            char *eq = strchr(b, '='), *dot = NULL;
            for (char *q = b; eq && q < eq; q++) if (*q == '.') dot = q;
            if (dot) { *eq = 0; *dot = 0; apt_debug_set(b, dot + 1, eq + 1); printf("set %s.%s = %s\n", b, dot + 1, eq + 1); }
        }
        else if (c[0] == 'c') { printf("call %s\n", c + 1); apt_call_root(c + 1, 0, NULL); eagl_ui_frame(1.0f / 30.0f); }
        else if (c[0] == 'D') d_open(NULL);
        else if (c[0] == 'w' || c[0] == 'W') { g_kb_r = c[0] == 'w' ? 1 : -1; snprintf(g_kb_text, sizeof g_kb_text, "%s", c + 1); printf("system keyboard: %s\n", g_kb_r > 0 ? c + 1 : "(cancel)"); }
        else if (c[0] == 'M') {                         /* M<U|D|L|R|O|B>: a debug-menu key, pressed for a frame */
            uint32_t k = c[1] == 'U' ? DBGK_UP : c[1] == 'D' ? DBGK_DOWN : c[1] == 'L' ? DBGK_LEFT : c[1] == 'R' ? DBGK_RIGHT :
                         c[1] == 'O' ? DBGK_OK : c[1] == 'B' ? DBGK_BACK : 0;
            dbg_menu_input(k, 1.0f / 30.0f); dbg_menu_input(0, 1.0f / 30.0f);
            printf("debug menu key %c: %s\n", c[1], dbg_menu_active() ? "open" : "closed");
        }
        else if (c[0] == 'q') break;
    }
    return 0;
}
