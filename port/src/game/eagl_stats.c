/* The single-player stats and scoring: see eagl_stats.h. Original GERA code. */
#include "game/eagl_stats.h"
#include "game/eagl_profile.h"
#include <float.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/eagl_bpd.h"

static EaglStatsHost H;
void eagl_stats_set_host(const EaglStatsHost *h) {
    if (h)
        H = *h;
    else
        memset(&H, 0, sizeof(H));
}
static void stats_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void stats_log(const char *fmt, ...) {
    if (!H.log) return;
    char b[400];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof(b), fmt, a);
    va_end(a);
    H.log(H.ctx, b);
}

static uint16_t get_u16(const uint8_t *b, int o) {
    uint16_t v;
    memcpy(&v, b + o, 2);
    return v;
}
static int32_t get_i32(const uint8_t *b, int o) {
    int32_t v;
    memcpy(&v, b + o, 4);
    return v;
}
static uint32_t get_u32(const uint8_t *b, int o) {
    uint32_t v;
    memcpy(&v, b + o, 4);
    return v;
}
static float get_f32(const uint8_t *b, int o) {
    float v;
    memcpy(&v, b + o, 4);
    return v;
}
static void put_u16(uint8_t *b, int o, uint16_t v) {
    memcpy(b + o, &v, 2);
}
static void put_i32(uint8_t *b, int o, int32_t v) {
    memcpy(b + o, &v, 4);
}
static void put_u32(uint8_t *b, int o, uint32_t v) {
    memcpy(b + o, &v, 4);
}
static void put_f32(uint8_t *b, int o, float v) {
    memcpy(b + o, &v, 4);
}

/* ================================================================ the game variable containers */
/* type 0 int, 1 string, 2 float */
typedef struct {
    uint32_t crc;
    char name[48];
    int type;
    int32_t i;
    float f;
    char s[32];
} Var;
typedef struct {
    uint32_t crc;
    char name[40];
    Var *v;
    int n, cap;
} Cont;
static Cont g_cont[8];
static int g_ncont;
static Cont *cont_get(const char *name, int make) {
    uint32_t c = eagl_crc32_or0(name);
    for (int i = 0; i < g_ncont; i++)
        if (g_cont[i].crc == c) return &g_cont[i];
    if (!make || g_ncont >= 8) return NULL;
    Cont *k = &g_cont[g_ncont++];
    memset(k, 0, sizeof(*k));
    k->crc = c;
    snprintf(k->name, sizeof(k->name), "%s", name);
    return k;
}
void eagl_vars_clear(const char *container) {
    Cont *k = cont_get(container, 1);
    if (k) k->n = 0;
}
static Var *var_get(const char *container, const char *name) {
    Cont *k = cont_get(container, 1);
    if (!k) return NULL;
    uint32_t c = eagl_crc32_or0(name);
    int i = 0;
    while (i < k->n && k->v[i].crc < c) i++; /* the map by CRC */
    if (i < k->n && k->v[i].crc == c) return &k->v[i];
    if (k->n == k->cap) {
        int nc = k->cap ? k->cap * 2 : 64;
        Var *nv = realloc(k->v, (size_t)nc * sizeof(Var));
        if (!nv) return NULL;
        k->v = nv;
        k->cap = nc;
    }
    memmove(&k->v[i + 1], &k->v[i], (size_t)(k->n - i) * sizeof(Var));
    k->n++;
    Var *v = &k->v[i];
    memset(v, 0, sizeof(*v));
    v->crc = c;
    snprintf(v->name, sizeof(v->name), "%s", name);
    return v;
}
/* a value of another type under the name is made again */
void eagl_vars_int(const char *k, const char *n, int x) {
    Var *v = var_get(k, n);
    if (v) {
        v->type = 0;
        v->i = x;
    }
}
void eagl_vars_float(const char *k, const char *n, float x) {
    Var *v = var_get(k, n);
    if (v) {
        v->type = 2;
        v->f = x;
    }
}
void eagl_vars_str(const char *k, const char *n, const char *x) {
    Var *v = var_get(k, n);
    if (v) {
        v->type = 1;
        memset(v->s, 0, sizeof(v->s));
        strncpy(v->s, x ? x : "", 0x1f);
    }
}
int eagl_vars_serialize(const char *container, char *out, int cap) {
    Cont *k = cont_get(container, 0);
    if (!k) return -1;
    int n = 0;
    out[0] = 0;
    for (int i = 0; i < k->n && n < cap - 1; i++) {
        const Var *v = &k->v[i];
        char val[64];
        if (v->type == 0)
            snprintf(val, sizeof val, "%d", v->i);
        else if (v->type == 2)
            snprintf(val, sizeof val, "%f", (double)v->f);
        else
            snprintf(val, sizeof val, "%s", v->s);
        n += snprintf(out + n, (size_t)(cap - n), "%s%s=%s", i ? "&" : "", v->name, val);
        if (n >= cap) {
            n = cap - 1;
            out[n] = 0;
        }
    }
    return n;
}

/* ================================================================ StatsTuning */
typedef struct {
    int fav_activation; /* FavoriteEyeDeterminedByActivation */
    int kill_mult;      /* PointsTotalKillsMultiplier */
    int mult[13];       /* PerfectShot .. EMHackedMachine */
    int prec_bonus;     /* PrecisionBonus */
    /* the accuracy targets 20 / 35 / 45 / 45, DifficultyBonus x 4, LevelExperience x 4 */
    int t[12];
} Tuning;
static const Tuning T_INIT = { 0, 0, { 0 }, 0, { 20, 35, 45, 45, 0, 0, 0, 0, 0, 0, 0, 0 } };
static Tuning T = { 0, 0, { 0 }, 0, { 20, 35, 45, 45, 0, 0, 0, 0, 0, 0, 0, 0 } };
static const char *const MULT[13] = { "PerfectShotMultiplier",    "DeathTrapMultiplier",    "MeleeThrowMultiplier",
                                      "HostageMultiplier",        "IntimidationMultiplier", "KnockdownMultiplier",
                                      "DriveByMultiplier",        "ExplosiveMultiplier",    "SurrenderMultiplier",
                                      "EyeShieldMultiplier",      "EyeFieldMultiplier",     "ShotThroughWallMultiplier",
                                      "EMHackedMachineMultiplier" };
/* the missions' goals ({prefix, level, the level's record, the four goals} x 8) */
static struct {
    const char *name;
    int level, rec, goal[4];
} M[8] = { { "FtKnox", 3, -1, { 0 } },   { "Auric", 20, -1, { 0 } },  { "HongKong", 30, -1, { 0 } },
           { "Midas", 40, -1, { 0 } },   { "Hoover", 50, -1, { 0 } }, { "Octopus", 80, -1, { 0 } },
           { "CrabKey", 90, -1, { 0 } }, { "Volcano", 10, -1, { 0 } } };
static int g_cur_mission = -1;    /* UnlockManager +0 (-1; the original sets it) */
static const EaglProfile *g_prof; /* player 0's */
int eagl_stats_mult(int stat) {
    return stat >= 0 && stat < 13 ? T.mult[stat] : 0;
}
void eagl_stats_tuning(EaglStatsTuneI get_i, void *ctx, const void *profile) {
    int v;
#define GI(nm, dst)                                                                                                    \
    do {                                                                                                               \
        v = 0;                                                                                                         \
        if (get_i) get_i(ctx, nm, &v);                                                                                 \
        dst = v;                                                                                                       \
    } while (0)
    GI("FavoriteEyeDeterminedByActivation", T.fav_activation);
    T.fav_activation &= 0xff;
    GI("PointsTotalKillsMultiplier", T.kill_mult);
    for (int i = 0; i < 13; i++) GI(MULT[i], T.mult[i]);
    GI("PrecisionBonus", T.prec_bonus);
    T.t[0] = 0x14;
    T.t[1] = 0x23;
    T.t[2] = 0x2d;
    T.t[3] = 0x2d;
    GI("DifficultyBonusBronze", T.t[4]);
    GI("DifficultyBonusSilver", T.t[5]);
    GI("DifficultyBonusGold", T.t[6]);
    GI("DifficultyBonusDiamond", T.t[7]);
    GI("LevelExperienceBronze", T.t[8]);
    GI("LevelExperienceSilver", T.t[9]);
    GI("LevelExperienceGold", T.t[10]);
    GI("LevelExperienceDiamond", T.t[11]);
    /* (the multiplayer fields MPPointsPerKill .. MPPlayer7Name: not read) */
    /* each mission's first level's record in player 0's profile, then "<prefix>1" .. "<prefix>4" */
    g_prof = (const EaglProfile *)profile;
    for (int i = 0; i < 8; i++) {
        M[i].rec = g_prof ? eagl_profile_record(g_prof, 1, M[i].level) : -1;
        for (int k = 0; k < 4; k++) {
            char nm[32];
            snprintf(nm, sizeof nm, "%s%d", M[i].name, k + 1);
            GI(nm, M[i].goal[k]);
        }
    }
#undef GI
    g_cur_mission = -1;
    stats_log(
        "stats: tuning: kills x %d, skills %d %d %d %d %d %d %d %d %d %d %d %d %d, precision bonus %d, difficulty bonus %d %d %d %d, "
        "experience %d %d %d %d, favourite eye by %s",
        T.kill_mult, T.mult[0], T.mult[1], T.mult[2], T.mult[3], T.mult[4], T.mult[5], T.mult[6], T.mult[7], T.mult[8],
        T.mult[9], T.mult[10], T.mult[11], T.mult[12], T.prec_bonus, T.t[4], T.t[5], T.t[6], T.t[7], T.t[8], T.t[9],
        T.t[10], T.t[11], T.fav_activation ? "activations" : "energy");
}

/* ================================================================ the tracker's object 0 */
/* {type, attacks, hits, kills, +0x10, +0x14} */
typedef struct {
    uint32_t crc;
    int32_t n[3];
    float pts, mult;
} Wpn;
static struct {
    int on;
    int32_t c[EAGL_STATS_NCOUNT + 2];         /* +0x24 + 4 id (+0x7c, id 0x16, is the first region's) */
    int32_t region[8];                        /* +0x7c */
    float kill, skill, sk[EAGL_STATS_NCOUNT]; /* +0xe8, +0xec, +0xf0 */
    /* +0xb4 */
    Wpn w[40];
    int nw;
} O;
static int g_diff, g_flag8;
static const char *const CONT = "Player0Stats";

static void obj_clear(void) {
    memset(O.c, 0, sizeof(O.c));
    memset(O.region, 0, sizeof(O.region));
    for (int i = 0; i < O.nw; i++) {
        O.w[i].n[0] = O.w[i].n[1] = O.w[i].n[2] = 0;
        O.w[i].pts = 0.0f;
    }
    eagl_vars_clear(CONT);
    O.kill = 0.0f;
    O.skill = 0.0f;
    for (int i = 0; i < EAGL_STATS_NCOUNT; i++) O.sk[i] = 0.0f;
}
void eagl_stats_reset(int difficulty) {
    g_diff = difficulty & 0xff;
    g_flag8 = 0;
    O.nw = 0;
    O.on = 1;
    eagl_vars_clear("cumulativeStats");
    obj_clear();
    stats_log("STATS: Added static object (index 0), total objects tracked(8)");
}
static Wpn *wpn_find(uint32_t crc) {
    for (int i = 0; i < O.nw; i++)
        if (O.w[i].crc == crc) return &O.w[i];
    return NULL;
}
void eagl_stats_add_weapon(uint32_t type, float mult) {
    if (!O.on) {
        stats_log("STATS: Trying to add weapon (0x%x) to non-existent stat object (0)", (unsigned)type);
        return;
    }
    if (wpn_find(type) || O.nw >= 40) return;
    Wpn *w = &O.w[O.nw++];
    memset(w, 0, sizeof(*w));
    w->crc = type;
    w->mult = mult;
    stats_log("STATS: Added new weapon (0x%x) to static object (id 0), total weapons(%d)", (unsigned)type, O.nw);
}

/* icons: the stats 0..0xd but 8 */
static const char *const ICON[14] = { " <image:bullseye>", " <image:trap>",    " <image:nosedive>",
                                      " <image:sandbag>",  " <image:chicken>", " <image:bonks>",
                                      " <image:drivebys>", " <image:boomer>",  NULL,
                                      " <image:bash>",     " <image:toss>",    " <image:cheapshot>",
                                      " <image:hack>",     " <image:streak>" };
static void obj_add(int stat) {
    if (stat >= 0 && stat < 14 && ICON[stat] && H.icon) H.icon(H.ctx, ICON[stat]); /* (not in a multiplayer level) */
    switch (stat) {
        case 2:
        case 3:
        case 9:
        case 10:
        case 0xc:
            obj_add(ST_KILLS);
            O.kill = (float)T.kill_mult + O.kill;
            /* fall through */
        case 0:
        case 1:
        case 4:
        case 5:
        case 6:
        case 7:
        case 8:
        case 0xb:
            O.c[stat]++;
            O.skill = (float)T.mult[stat] + O.skill;
            O.sk[stat] = (float)T.mult[stat] + O.sk[stat];
            return;
        case 0xf:
        case 0x10:
        case 0x12:
        case 0x13:
        case 0x14:
        case 0x15: O.c[stat]++; return;
        case ST_KILLS:
            O.c[ST_KILLS]++;
            stats_log("Stats: Point scored! Total kills (%d)", O.c[ST_KILLS]); /* (no multiplayer points) */
            return;
        case ST_SUICIDE:
            if (!g_flag8) {
                O.c[ST_KILLS]--;
                stats_log("Stats: Suicide detected! Total kills (%d)", O.c[ST_KILLS]);
            }
            return;
        default: return;
    }
}
void eagl_stats_add(int player, int stat) {
    if (player != 0 || !O.on) return;       /* (-1: nobody; single player has object 0 only) */
    obj_add(stat);
}
void eagl_stats_weapon(int player, uint32_t type, int kind) {
    if (player != 0 || !O.on) return;
    if (type == 0) {
        if (kind == SW_KILL) {
            eagl_stats_add(player, ST_KILLS);
            eagl_stats_add(player, ST_DEATHTRAP);
        }
        return;
    }
    if (type == 0xde7b1f9eu) type = 0x352156fdu; /* PlayerWaltherNoLogo as PlayerWalther */
    Wpn *w = wpn_find(type);
    if (!w) {
        stats_log(
            "STATS ERROR!!! CStatsTracker::AddWeaponStats could not add to object (%d) stat (%d) for weapon (0x%x)",
            player, kind, (unsigned)type);
        return;
    }
    if (kind < 3) {
        w->n[kind]++;
        if (kind == 2) w->pts = w->mult + w->pts;
    }
    switch (kind) {
        case SW_ATTACK: eagl_stats_add(player, ST_ATTACKS); return;
        case SW_HIT: eagl_stats_add(player, ST_HITS); return;
        case SW_KILL:
            eagl_stats_add(player, ST_KILLS);
            O.kill = (float)T.kill_mult * w->mult + O.kill;
            if (type == 0x3b347e9au) eagl_stats_add(player, ST_DEATHTRAP); /* WEAPON_TYPE_Deathtrap */
            return;
        case SW_SUICIDE: eagl_stats_add(player, ST_SUICIDE); return;
        default: return;
    }
}
void eagl_stats_region(int player, int region) { /* (single player: no network check) */
    if (player != 0 || !O.on || region < 0 || region > 7) return;
    O.region[region] += 1;
}
/* the player's WeaponScoringEvent handler: AddWeaponStats, then the drive-by: a kill (kind 2) while
 * riding (the zip line's bit 28 or +0x12f4) with any weapon type but the grenade weapon's (0x0 included) adds DriveBy
 * its icon, the count and the skill points */
void eagl_stats_weapon_event(int player, uint32_t type, int kind) {
    eagl_stats_weapon(player, type, kind);
    if (kind == SW_KILL && H.drive_by && H.drive_by(H.ctx, type)) eagl_stats_add(player, ST_DRIVEBY);
}
void eagl_stats_object_event(int player, int stat) {
    eagl_stats_add(player, stat);
}

int eagl_stats_count(int stat) {
    return O.on && stat >= 0 && stat < EAGL_STATS_NCOUNT ? O.c[stat] : 0;
}
int eagl_stats_accuracy(void) {
    float r = 0.0f;
    if (O.c[ST_HITS] != 0 && O.c[ST_ATTACKS] != 0) r = (float)O.c[ST_HITS] / (float)O.c[ST_ATTACKS];
    int i = (int)(r * 100.0f);
    return i > 100 ? 100 : i;
}
static int prec_bonus(void) {
    int a = eagl_stats_accuracy();
    return a <= T.t[g_diff & 0xff] ? 0 : T.prec_bonus;
}
int eagl_stats_score(int no_precision) {
    if (!O.on) return 0;
    int s = (int)O.skill + (int)O.kill + T.t[4 + (g_diff & 0xff)];
    if (!no_precision) s += prec_bonus();
    return s;
}

/* ================================================================ the settings' stats blocks */
/* the 16 weapon records' keys (the PLAYERWEAPON types, the melee's, the trap) */
static const uint32_t KEY[16] = { 0x3e5b955b, 0xa2f18e7d, 0x1625656d, 0x99319c8b, 0x97f0c211, 0x6fab47b0,
                                  0xef280251, 0xc6f6f8f8, 0xbf2c18e7, 0x6fcb8079, 0x849fc6c0, 0xf45e50d5,
                                  0xcb580fda, 0x352156fd, 0x03ab6c6a, 0x3b347e9a };
void eagl_stats_block_clear(uint8_t *b) {
    b[0x1c8] = 0;
    put_u16(b, 0xc, 0);
    put_u16(b, 2, 0);
    put_u16(b, 8, 0);
    put_u16(b, 0xa, 0);
    put_u16(b, 4, 0);
    put_u16(b, 6, 0);
    put_u32(b, 0xe, 0);
    put_u32(b, 0x12, 0);
    put_u32(b, 0x16, 0);
    put_u32(b, 0x1a, 0);
    for (int i = 0; i < 16; i++) {
        int e = 0x24 + 0x10 * i;
        put_u32(b, e, 0);
        put_u32(b, e + 4, 0);
        put_u16(b, e + 8, 0);
        put_u32(b, e + 0xc, 0);
        put_u32(b, e, KEY[i]);
    }
    for (int i = 0; i < 0x16; i++) {
        put_u16(b, 0x124 + 2 * i, 0);
        put_u32(b, 0x150 + 4 * i, 0);
    }
    put_u32(b, 0x1b0, 0);
    put_u32(b, 0x1c4, 0);
    put_u32(b, 0x1b4, 0);
    put_u32(b, 0x1b8, 0);
    put_u32(b, 0x1bc, 0);
    put_u32(b, 0x1c0, 0);
    put_u16(b, 0, 0);
    put_u32(b, 0x20, 0);
    put_u16(b, 0x1ca, 0);
    put_u16(b, 0x1d0, 0);
    put_u16(b, 0x1d2, 0);
    put_u16(b, 0x1d4, 0);
    put_u32(b, 0x1a8, 0);
    put_u32(b, 0x1ac, 0);
    put_u32(b, 0x1cc, 0);
}
void eagl_stats_save(uint8_t *st, const uint8_t *sv, int carry) {
    int d = g_diff & 0xff;
    if (!carry) {
        put_f32(st, SB_KILLPTS, O.kill);
        put_f32(st, SB_SKILLPTS, O.skill);
        put_i32(st, SB_PREC, eagl_stats_accuracy());
        put_i32(st, SB_TARGET, T.t[d]);
        put_i32(st, SB_DIFFBON, T.t[4 + d]);
        put_i32(st, SB_TOTAL, eagl_stats_score(1));
    } else {
        put_f32(st, SB_KILLPTS, get_f32(sv, SB_KILLPTS) + O.kill);
        put_f32(st, SB_SKILLPTS, get_f32(sv, SB_SKILLPTS) + O.skill);
        if (get_i32(sv, SB_PREC) == 0)
            put_i32(st, SB_PREC, eagl_stats_accuracy());
        else
            put_i32(st, SB_PREC, (int)((float)(eagl_stats_accuracy() + get_i32(sv, SB_PREC)) * 0.5f));
        if (get_i32(sv, SB_TARGET) == 0)
            put_i32(st, SB_TARGET, T.t[d]);
        else
            put_i32(st, SB_TARGET, (int)((float)(T.t[d] + get_i32(sv, SB_TARGET)) * 0.5f));
        put_i32(st, SB_DIFFBON, T.t[4 + d] + get_i32(sv, SB_DIFFBON));
        put_i32(st, SB_TOTAL, eagl_stats_score(1) + get_i32(sv, SB_TOTAL));
    }
    for (int j = 0; j < EAGL_STATS_NCOUNT; j++) {
        if (!carry) {
            put_u16(st, SB_COUNT + 2 * j, (uint16_t)O.c[j]);
            put_f32(st, SB_SKILL + 4 * j, O.sk[j]);
        } else {
            put_u16(st, SB_COUNT + 2 * j, (uint16_t)(get_u16(sv, SB_COUNT + 2 * j) + (uint16_t)O.c[j]));
            put_f32(st, SB_SKILL + 4 * j, get_f32(sv, SB_SKILL + 4 * j) + O.sk[j]);
        }
    }
    for (int i = 0; i < 16; i++) {
        int e = SB_WPN + 0x10 * i;
        const Wpn *w = wpn_find(get_u32(st, e));
        for (int j = 0; j < 3; j++) {
            if (!carry) {
                put_u16(st, e + 4 + 2 * j, w ? (uint16_t)w->n[j] : 0);
                put_f32(st, e + 0xc, w ? w->pts : 0.0f);
            } else {
                put_u16(st, e + 4 + 2 * j, (uint16_t)(get_u16(sv, e + 4 + 2 * j) + (w ? (uint16_t)w->n[j] : 0)));
                put_f32(st, e + 0xc, get_f32(sv, e + 0xc) + (w ? w->pts : 0.0f));
            }
        }
    }
    for (int k = 0; k < 8; k++)
        put_u16(st, SB_REGION + 2 * k,
                carry ? (uint16_t)(get_u16(sv, SB_REGION + 2 * k) + (uint16_t)O.region[k]) : (uint16_t)O.region[k]);
}
void eagl_stats_restore(const uint8_t *st) {
    if (!O.on) {
        stats_log("CGameSettings::RestorePlayerStats - Invalid CStatsTracker::CStatsObject passed in.");
        return;
    }
    O.kill = get_f32(st, SB_KILLPTS);
    O.skill = get_f32(st, SB_SKILLPTS);
    for (int j = 0; j < EAGL_STATS_NCOUNT; j++) {
        O.c[j] = get_u16(st, SB_COUNT + 2 * j);
        O.sk[j] = get_f32(st, SB_SKILL + 4 * j);
    }
    for (int i = 0; i < 16; i++) {
        int e = SB_WPN + 0x10 * i;
        Wpn *w = wpn_find(get_u32(st, e));
        if (!w) continue;
        for (int j = 0; j < 3; j++) w->n[j] = get_u16(st, e + 4 + 2 * j);
        w->pts = get_f32(st, e + 0xc);
    }
    for (int k = 0; k < 8; k++) O.region[k] = get_u16(st, SB_REGION + 2 * k);
}
static void add16(uint8_t *c, int o, const uint8_t *s) { /* (u16 sums below 0xffff) */
    uint32_t v = (uint32_t)get_u16(c, o) + get_u16(s, o);
    if (v < 0xffff) put_u16(c, o, (uint16_t)v);
}
static void add_float_at(uint8_t *c, int o, const uint8_t *s) {
    float v = get_f32(s, o) + get_f32(c, o);
    if (v < FLT_MAX) put_f32(c, o, v);
}
static void add_int_at(uint8_t *c, int o, const uint8_t *s) {
    int v = get_i32(s, o) + get_i32(c, o);
    if (v < 0xffff) put_i32(c, o, v);
}
void eagl_stats_cumulate(uint8_t *cum, const uint8_t *st) {
    add_float_at(cum, SB_KILLPTS, st);
    add_float_at(cum, SB_SKILLPTS, st);
    {
        int g = get_i32(cum, SB_GAMES) + 1;
        if (g < 0xffff) put_i32(cum, SB_GAMES, g);
    }
    if (get_i32(cum, SB_PREC) == 0)
        put_i32(cum, SB_PREC, get_i32(st, SB_PREC));
    else
        put_i32(cum, SB_PREC, (int)((float)(get_i32(st, SB_PREC) + get_i32(cum, SB_PREC)) * 0.5f));
    add_int_at(cum, SB_PRECBON, st);
    add_int_at(cum, SB_DIFFBON, st);
    add_int_at(cum, SB_TOTAL, st);
    for (int j = 0; j < 11; j++) {
        add16(cum, SB_COUNT + 4 * j, st);
        add_float_at(cum, SB_SKILL + 8 * j, st);
        add16(cum, SB_COUNT + 4 * j + 2, st);
        add_float_at(cum, SB_SKILL + 8 * j + 4, st);
    }
    /* (the kill points added three times, as the original) */
    for (int i = 0; i < 16; i++) {
        int e = SB_WPN + 0x10 * i;
        add16(cum, e + 4, st);
        add_float_at(cum, e + 0xc, st);
        add16(cum, e + 6, st);
        add_float_at(cum, e + 0xc, st);
        add16(cum, e + 8, st);
        add_float_at(cum, e + 0xc, st);
    }
    for (int k = 0; k < 8; k++) add16(cum, SB_REGION + 2 * k, st);
}

/* ================================================================ the screens' variables */
int eagl_stats_rating(int total, const char **name) {
    static const char *const N[5] = { "menacing", "menacing", "sinister", "treacherous", "evil" };
    int up;
    if (total < T.t[11]) {
        if (total < T.t[10]) {
            if (total < T.t[9])
                up = total < T.t[8] ? 0 : 1;
            else
                up = 2;
        } else
            up = 3;
    } else
        up = 4;
    if (name) *name = N[up];
    return up;
}
static int favorite_weapon(uint32_t *crc) {
    const Wpn *best = NULL;
    int bk = 0;
    float ba = 0.0f;
    for (int i = 0; i < O.nw; i++) {
        const Wpn *w = &O.w[i];
        float a = 0.0f;
        if (w->n[1] != 0 && w->n[0] != 0) a = (float)w->n[1] / (float)w->n[0];
        if (bk < w->n[2] || (w->n[2] == bk && ba <= a)) {
            best = w;
            bk = w->n[2];
            ba = a;
        }
    }
    if (best) *crc = best->crc;
    return best != NULL;
}
static const struct {
    const char *name;
    int id;
} SKILLV[15] = { /* (the order set them in) */
                 { "iSkills_Headshots", 0 },      { "iSkills_DeathTraps", 1 },       { "iSkills_MeleeThrows", 2 },
                 { "iSkills_HostageKills", 3 },   { "iSkills_Intimidations", 4 },    { "iSkills_Knockouts", 5 },
                 { "iSkills_DriveBy", 6 },        { "iSkills_Explosive", 7 },        { "iSkills_Surrender", 8 },
                 { "iSkills_EyeShieldKills", 9 }, { "iSkills_EyeThrowKills", 10 },   { "iSkills_Linked", 13 },
                 { "iSkills_LongestStreak", 14 }, { "iSkills_ShotThroughWall", 11 }, { "iSkills_EMHackedMachine", 12 }
};
int eagl_stats_fav_activation(void) {
    return T.fav_activation;
}
int eagl_stats_screen(uint8_t *st, const uint8_t *sv, uint8_t *cum, int fav_eye) {
    eagl_stats_save(st, sv, 1);
    char nm[32];
    for (int i = 0; i < 16; i++) {
        int e = SB_WPN + 0x10 * i;
        uint32_t k = get_u32(st, e);
        float a = 0.0f;
        if (get_u16(st, e + 6) != 0 && get_u16(st, e + 4) != 0)
            a = (float)get_u16(st, e + 6) / (float)get_u16(st, e + 4);
        snprintf(nm, sizeof nm, "iKills_%8x", (unsigned)k);
        eagl_vars_int(CONT, nm, get_u16(st, e + 8));
        snprintf(nm, sizeof nm, "iAccuracy_%8x", (unsigned)k);
        eagl_vars_int(CONT, nm, (int)a);
        snprintf(nm, sizeof nm, "iPoints_%8x", (unsigned)k);
        eagl_vars_int(CONT, nm, (int)get_f32(st, e + 0xc) * T.kill_mult);
    }
    eagl_vars_int(CONT, "iKills_Total", get_u16(st, SB_COUNT + 2 * ST_KILLS));
    eagl_vars_int(CONT, "iKills_Bonus", (int)get_f32(st, SB_KILLPTS));
    eagl_vars_int(CONT, "enemiesSpawned", get_u16(st, SB_COUNT + 2 * ST_SPAWNED));
    {
        uint32_t fw;
        if (favorite_weapon(&fw)) eagl_vars_int(CONT, "iFavoriteWeapon", (int)fw);
    }
    eagl_vars_int(CONT, "iFavoriteEyePower", fav_eye);
    for (int i = 0; i < 15; i++) eagl_vars_int(CONT, SKILLV[i].name, get_u16(st, SB_COUNT + 2 * SKILLV[i].id));
    eagl_vars_int(CONT, "iSkills_Bonus", (int)get_f32(st, SB_SKILLPTS));
    eagl_vars_int(CONT, "iAccuracy_TotalAttacks", get_u16(st, SB_COUNT + 2 * ST_ATTACKS));
    eagl_vars_int(CONT, "iAccuracy_TotalEnemyHits", get_u16(st, SB_COUNT + 2 * ST_HITS));
    eagl_vars_int(CONT, "iAccuracy_DifficultyTarget", get_i32(st, SB_TARGET));
    eagl_vars_int(CONT, "iAccuracy_AttackPrecision", get_i32(st, SB_PREC));
    int pb = get_i32(st, SB_PREC) < get_i32(st, SB_TARGET) ? 0 : T.prec_bonus;
    put_i32(st, SB_PRECBON, pb);
    eagl_vars_int(CONT, "iAccuracy_PrecisionBonus", pb);
    eagl_vars_int(CONT, "iDifficultyBonus", get_i32(st, SB_DIFFBON));
    int total = get_i32(st, SB_TOTAL) + get_i32(st, SB_PRECBON);
    put_i32(st, SB_TOTAL, total);
    eagl_vars_int(CONT, "iTotalExperience", total);
    eagl_vars_int(CONT, "Deaths", get_u16(st, SB_COUNT + 2 * ST_DEATHS));
    eagl_vars_int(CONT, "iTime_Min", 10);
    eagl_vars_int(CONT, "iTime_Sec", 0);
    const char *rn;
    int up = eagl_stats_rating(total, &rn);
    eagl_vars_str(CONT, "sEvaluation_Rating", rn);
    eagl_vars_int(CONT, "iEvaluation_Upgrades", up);
    stats_log(
        "stats screen: total %d (kills %d: %.0f points, skills %.0f points, accuracy %d%% of target %d: bonus %d, difficulty bonus %d), "
        "%s (%d upgrades)",
        total, get_u16(st, SB_COUNT + 2 * ST_KILLS), (double)get_f32(st, SB_KILLPTS), (double)get_f32(st, SB_SKILLPTS),
        get_i32(st, SB_PREC), get_i32(st, SB_TARGET), pb, get_i32(st, SB_DIFFBON), rn, up);
    if (H.unlocks) H.unlocks(H.ctx, total);
    if (cum) eagl_stats_cumulate(cum, st);
    return total;
}
static const uint8_t *g_cum;
void eagl_stats_set_cumulative(const uint8_t *cum) {
    g_cum = cum;
}
void eagl_stats_cumulative_vars(const uint8_t *c, int difficulty) {
    static const char *const K = "cumulativeStats";
    char nm[32];
    eagl_vars_clear(K);
    for (int i = 0; i < 16; i++) {
        int e = SB_WPN + 0x10 * i;
        snprintf(nm, sizeof nm, "iKills_%8x", (unsigned)get_u32(c, e));
        eagl_vars_int(K, nm, get_u16(c, e + 8));
    }
    eagl_vars_int(K, "iKills_Total", get_u16(c, SB_COUNT + 2 * ST_KILLS));
    eagl_vars_int(K, "iKills_Bonus", (int)get_f32(c, SB_KILLPTS));
    eagl_vars_int(K, "enemiesSpawned", get_u16(c, SB_COUNT + 2 * ST_SPAWNED));
    for (int i = 0; i < 15; i++) eagl_vars_int(K, SKILLV[i].name, get_u16(c, SB_COUNT + 2 * SKILLV[i].id));
    eagl_vars_int(K, "iSkills_Bonus", (int)get_f32(c, SB_SKILLPTS));
    eagl_vars_int(K, "iAccuracy_TotalAttacks", get_u16(c, SB_COUNT + 2 * ST_ATTACKS));
    eagl_vars_int(K, "iAccuracy_TotalEnemyHits", get_u16(c, SB_COUNT + 2 * ST_HITS));
    eagl_vars_int(K, "iAccuracy_DifficultyTarget", T.t[difficulty & 0xff]);
    eagl_vars_int(K, "iAccuracy_AttackPrecision", get_i32(c, SB_PREC));
    eagl_vars_int(K, "iAccuracy_PrecisionBonus", get_i32(c, SB_PRECBON));
    eagl_vars_int(K, "iDifficultyBonus", get_i32(c, SB_DIFFBON));
    eagl_vars_int(K, "iTotalExperience", get_i32(c, SB_TOTAL));
    eagl_vars_int(K, "Deaths", get_u16(c, SB_COUNT + 2 * ST_DEATHS));
    eagl_vars_int(K, "iTime_Min", 10);
    eagl_vars_int(K, "iTime_Sec", 0);
    int avg = get_i32(c, SB_GAMES) != 0 ? (int)get_f32(c, SB_KILLPTS) / get_i32(c, SB_GAMES) : 0;
    static const char *const N[5] = { "$menacing", "$menacing", "$sinister", "$treacherous", "$evil" };
    int up = eagl_stats_rating(avg, NULL);
    eagl_vars_int(K, "iEvaluation_Upgrades", up);
    eagl_vars_str(K, "sEvaluation_Rating", N[up]);
    eagl_vars_int(K, "GamePlayed", get_u16(c, SB_PLAYED));
    eagl_vars_float(K, "WinPercent", get_f32(c, SB_WINPCT));
    eagl_vars_float(K, "Points", (float)get_u16(c, SB_POINTS));
    eagl_vars_int(K, "PointStolen", get_u16(c, SB_STOLEN));
}
int eagl_stats_loadvars(const char *url, char *out, int cap) { /* (all but "levelList") */
    /* (the profile's) */
    if (!strcmp(url, "cumulativeStats") && g_cum) eagl_stats_cumulative_vars(g_cum, g_diff);
    return eagl_vars_serialize(url, out, cap);
}

/* ================================================================ the UnlockManager's score side */
int eagl_stats_unlock_goal(int tier, int mission, int level) {
    if (mission != 1 || !g_prof) return 0;
    int rec = eagl_profile_record(g_prof, 1, level);
    if (rec == -1) return 0;
    for (int i = 7; i >= 0; i--) {
        if (M[i].rec <= rec) {
            g_cur_mission = i;
            if (tier == 0) return M[i].rec; /* (the table's [0] is the record) */
            if (tier >= 1 && tier <= 4) return M[i].goal[tier - 1];
            stats_log("stats: unlock Score %d out of the goal table (0 used)", tier);
            return 0;
        }
    }
    return 0;
}
void eagl_stats_octopus(char *out, int cap) {
    int n = 0;
    out[0] = 0;
    for (int k = 0; k < 4; k++)
        n +=
            snprintf(out + n, (size_t)(cap > n ? cap - n : 0), "%d,", g_cur_mission < 0 ? 0 : M[g_cur_mission].goal[k]);
}
int eagl_stats_unlock_earned(uint8_t *state, int flag, int need, int at_level, int at_mission, int level, int mission,
                             int score) {
    if (*state == 0 && at_level == level && at_mission == mission && need <= score && flag == 0) {
        *state = 1;
        return 1;
    }
    return 0;
}

void eagl_stats_describe(void (*log)(const char *line)) {
    char b[400];
    snprintf(
        b, sizeof b,
        "stats: kills %d, attacks %d, hits %d (accuracy %d%%), deaths %d, enemies %d; kill points %.1f, skill points %.1f; score %d",
        O.c[ST_KILLS], O.c[ST_ATTACKS], O.c[ST_HITS], eagl_stats_accuracy(), O.c[ST_DEATHS], O.c[ST_SPAWNED],
        (double)O.kill, (double)O.skill, eagl_stats_score(0));
    log(b);
    for (int i = 0; i < O.nw; i++) {
        snprintf(b, sizeof b, "stats: weapon %08x x%.2f: %d attacks, %d hits, %d kills, %.1f points",
                 (unsigned)O.w[i].crc, (double)O.w[i].mult, O.w[i].n[0], O.w[i].n[1], O.w[i].n[2], (double)O.w[i].pts);
        log(b);
    }
}

#ifdef EAGL_STATS_TEST
/* (host checks) the object in the original's layout, its weapon records, and the tuning globals as
 * the dwords */
void eagl_stats_test_image(uint8_t *obj, uint32_t *crc, int32_t *n, float *pts, float *mult, int *nw) {
    memset(obj, 0, 0x148);
    for (int j = 0; j < EAGL_STATS_NCOUNT; j++) put_i32(obj, 0x24 + 4 * j, O.c[j]);
    for (int k = 0; k < 8; k++) put_i32(obj, 0x7c + 4 * k, O.region[k]);
    put_f32(obj, 0xe8, O.kill);
    put_f32(obj, 0xec, O.skill);
    for (int j = 0; j < EAGL_STATS_NCOUNT; j++) put_f32(obj, 0xf0 + 4 * j, O.sk[j]);
    for (int i = 0; i < O.nw; i++) {
        crc[i] = O.w[i].crc;
        for (int k = 0; k < 3; k++) n[3 * i + k] = O.w[i].n[k];
        pts[i] = O.w[i].pts;
        mult[i] = O.w[i].mult;
    }
    *nw = O.nw;
}
void eagl_stats_test_tune(const int32_t *d) {
    T.fav_activation = d[0] & 0xff;
    T.kill_mult = d[1];
    for (int i = 0; i < 13; i++) T.mult[i] = d[2 + i];
    T.prec_bonus = d[15];
    for (int i = 0; i < 12; i++) T.t[i] = d[16 + i];
}
#endif

/* the level's teardown: (the StatsTuning object freed: GERA's T back to its defaults, the missions' records),
 * (the unlocks' manager): everything as at the start-up. The variable
 * containers (eagl_vars: Player0Stats, cumulativeStats) stay, as the UI's registry (the next level's clears
 * them) */
void eagl_stats_level_free(void) {
    memset(&H, 0, sizeof H);
    T = T_INIT;
    for (int i = 0; i < 8; i++) {
        M[i].rec = -1;
        memset(M[i].goal, 0, sizeof M[i].goal);
    }
    g_cur_mission = -1;
    g_prof = NULL;
    memset(&O, 0, sizeof O);
    g_diff = g_flag8 = 0;
    g_cum = NULL;
}
