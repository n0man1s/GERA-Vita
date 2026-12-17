/* The game's side of the Apt UI (eagl_ui.h). Original GERA code. */
#include "ui/eagl_ui.h"
#include "core/eagl_bpd.h"
#include "game/eagl_stats.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>

static EaglUiGame G;
static struct {
    int state;                    /* +0x98: 2 the pause menu */
    int player;                   /* +0x330 / +0x334 */
    int unload, exit_state;       /* unloadScreen asked (handled after the action that asked) */
    int next_mission, next_level; /* setNextLevel (+0xb0 / +0xac) */
    int last_ok, last_err;        /* +8 / +0xc: lastOperationSucceded, lastErrorCode */
    char last_err_s[128];         /* +0x10 */
    float prev_sfx, prev_mus;     /* the volumes previewed last */
    int thumbstick;               /* +0x15b4: enableThumbstick (1 from the constructor) */
    int prof_id;                  /* +0x338: setProfile (the profile the screens work on) */
    int default_create;           /* +0: autoloadProfile found none, createProfile makes the default profile */
    int pending_new;              /* +0x1594: a created profile waits in the copy below for saveProfile */
    int mute_sound;               /* GERA: playSound ignored (the skipped change-profile page's Yes, eagl_ui_frame) */
    int sv_failed;                /* GERA: saveNewProfile could not write (the skipped device page shown again) */
    int kb_open, kb_wait, kb_back; /* GERA: the system keyboard is up; frames before it may open again; Back held */
    EaglProfile newp;             /* +0x55c: that copy */
    int in_unlocks;               /* inUnlocks */
    struct {
        char cb[96];
        int argc;
        char arg[1024];
    } q[8]; /* LoadSaveMgr's answers, given on the next frame */
    int nq;
} U;

static void ui_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#include <stdarg.h>
static void ui_log(const char *fmt, ...) {
    if (!G.log) return;
    char b[600];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    G.log(G.u, b);
}

/* ---------------------------------------------------------------- extern */
static const char *ext_get(void *u, const char *name, char *b, int cap) {
    (void)u;
    if (!strcmp(name, "gPlatform")) return "XBOX";
    /* (the names below as the game hashes them, CRC-32 with case: "inHeliCopter" in snPause matches none) */
    const EaglProfile *p = G.profile;
#define IS(s) (!strcmp(name, s))
    /* +0x98 by the map: 0 none (the front end's ""), 1 boot, 2 pauseMenu, 3 statsSP, 4 statsMP, 5 alert */
    if (IS("gameState")) {
        static const char *const S[] = { "", "boot", "pauseMenu", "statsSP", "statsMP", "alert" };
        return U.state >= 0 && U.state <= 5 ? S[U.state] : "";
    }
    if (IS("isYAxisInverted")) return p && p->b[PRF_INVERT] ? "1" : "0"; /* the slot's record +0x3d */
    if (IS("lastOperationSucceded")) return U.last_ok ? "1" : "0";
    if (IS("lastErrorCode")) {
        snprintf(b, cap, "%d", U.last_err);
        return b;
    }
    if (IS("screenOffsetX") || IS("screenOffsetY")) return "0";
    if (IS("lastErrorString")) return U.last_err_s;
    if (IS("numPlayers")) return "1";
    if (IS("maxNumPlayers")) return "1";
    if (IS("pauseOwner")) {
        snprintf(b, cap, "%d", U.player);
        return b;
    }
    if (IS("MissionNumber")) {
        snprintf(b, cap, "%d", G.mission);
        return b;
    }
    if (IS("LevelNumber")) {
        snprintf(b, cap, "%d", G.level);
        return b;
    }
    if (IS("difficultyLevel")) {
        snprintf(b, cap, "%d", G.difficulty);
        return b;
    }
    if (IS("alertString")) return "";
    if (IS("controllerStateString")) return "0, 0, 0, 0"; /* +0x54c, no pad removed */
    if (IS("isHost")) return "0";                         /* not a network host */
    if (IS("g_CrossGameInviteUIWarp") || IS("BuddyUpdateRequired") || IS("VoiceUpdateRequired")) return "0";
    if (IS("gameLevel")) {
        snprintf(b, cap, "%d_%d", G.mission, G.level);
        return b;
    }
    if (IS("gameMode")) return "-1"; /* (the campaign: none of 2..6) */
    if (IS("gameType")) return "0";  /* +0x234 == 1: the campaign */
    if (IS("getLocalPlayers")) return "1";
    if (IS("gameTime")) return "00:00:00";
    if (IS("nextMap")) return "0";
    if (IS("bShowLanguageScreen")) return "0";
    if (IS("bShowOnlineScreen")) return "1";
    if (IS("pausingPlayer")) {
        snprintf(b, cap, "%d", U.player);
        return b;
    }
    if (IS("pausingPlayerName")) { /* the profile's name */
        snprintf(b, cap, "%.8s", p ? (const char *)p->b + PRF_NAME : "");
        return b;
    }
    if (IS("isDebug")) return "0";
    if (IS("inHelicopter")) return G.tutorial && *G.tutorial ? "1" : "0";
    if (IS("is60Hertz")) return "1";
    if (IS("isPal")) return "0";
    if (IS("isOnline") || IS("isJoiningGame")) return "0";
    /* (no link; GERA has no LAN play) */
    if (IS("networkCableUnplugged")) return "1";
    if (IS("language")) return "0";
    if (IS("splitScreenPlayers")) return "0";
    if (IS("defaultPlayerName")) return "DEFAULT";
    if (IS("languageSetting")) return "english";
    if (IS("isNorthAmerica")) return "1";
    if (IS("isEurope")) return "0";
    /* the mission's goals */
    if (IS("getOctopusScores")) {
        eagl_stats_octopus(b, cap);
        return b;
    }
#undef IS
    return "";
}

/* ---------------------------------------------------------------- the level table ({name, mission, level})
 * setNextLevel's index; the profile's level records follow the same order. Entries 21.. are multiplayer. */
static const struct {
    int mission, level;
} LEVELS[] = { { 1, 99 }, { 1, 3 },  { 1, 20 }, { 1, 21 }, { 1, 30 }, { 1, 31 }, { 1, 32 },
               { 1, 33 }, { 1, 40 }, { 1, 41 }, { 1, 50 }, { 1, 51 }, { 1, 52 }, { 1, 55 },
               { 1, 56 }, { 1, 80 }, { 1, 81 }, { 1, 90 }, { 1, 91 }, { 1, 10 }, { 1, 11 } };
#define NLEVELS (int)(sizeof LEVELS / sizeof LEVELS[0])
/* (oneLifeModeOn, and currentLevel's "1_3" past 1_11): no cheats yet (is 0); GERA's rule, the whole
 * campaign completed once on any difficulty (a deliberate departure; the original: every campaign level finished
 * on Hard or One Life Mode). eagl_profile.h */
static int one_life(const EaglProfile *p) {
    return eagl_profile_one_life(p, 0, EAGL_OLM_GERA);
}

/* LoadVars.load: "levelList" -> "levelName=" and the level table's names; the stats' and the
 * game variables' are not used by the single-player screens */
static const char LEVEL_NAMES[] =
    "S:Shell (1_99),S:FK Atrium(1_3),S:Auric1(1_20),S:Auric2(1_21),S:HK1(1_30),S:HK2(1_31),S:HK3(1_32),S:HK4(1_33),"
    "S:Midas1(1_40),S:Midas2(1_41),S:Hoover1(1_50),S:Hoover1(1_51),S:Hoover2(1_52),S:Hoover3(1_55),S:Hoover4(1_56),"
    "S:Octopus1(1_80),S:Octopus2(1_81),S:CrabKey1(1_90),S:CrabKey2(1_91),S:SpectreTorture(1_10),S:SpectreCommand(1_11),"
    "M:$Chemical_Roof(2_1),M:$Carvers_Press(2_2),M:$Airlock_Corridor(2_3),M:$Golden_Gate(2_4),M:$Uplink(2_5),"
    "M:$Pyramid_Duel(2_6),M:$Moonraker_Fuel(2_7),M:$Moonraker_Pods(2_8),M:$Moonraker_Control(2_9),M:$Dr_Nos_Reactor(2_10),"
    "M:$Fun_House(2_11),M:$Mining_Pit(2_12),M:$Pyramid(2_13),M:$Ski_Lodge(2_14),M:$Atlantis(2_15),M:$Lower_Turbine(2_16),"
    "M:$Bore_Tunnel(2_17),M:$Bomb_Transit(2_18),M:$Traditional_Roof(2_19),M:$Ski_Lodge(2_20),M:$Moonraker_Fuel(2_21),"
    "M:$Moonraker_Pods(2_22),M:$Moonraker_Control(2_23),M:$Atlantis(2_25),M:$Dr_Nos_Reactor(2_26),M:$Mining_Pit(2_27),"
    "M:$Bathhouse_Atrium(2_32),M:$Fort_Knox(2_34),M:$Fort_Knox(2_35),M:$O2_Pumping_Room(2_37),M:$Fissure_Room(2_38),"
    "M:$Fissure_Room(2_39),M:$Casino_Vault_DM(2_43),M:$Vault_Core(2_46),S:Test Level(1_4)";
static const char *loadvars(void *u, const char *url, char *b, int cap) {
    (void)u;
    if (!strcmp(url, "levelList")) {
        snprintf(b, (size_t)cap, "levelName=%s", LEVEL_NAMES);
        return b;
    }
    if (eagl_stats_loadvars(url, b, cap) >= 0) {
        ui_log("ui: LoadVars %s: %d bytes", url, (int)strlen(b));
        return b;
    }
    ui_log("ui: LoadVars %s: no such variable container", url);
    /* (an empty answer) */
    b[0] = 0;
    return b;
}

/* ---------------------------------------------------------------- the profile's options */
static int opt_get(const char *name, char *out, int cap) {
    const EaglProfile *p = G.profile;
    if (!p) return 0;
    uint8_t bits = p->b[PRF_AIMBITS];
#define IS(s) (!strcmp(name, s))
    if (IS("isYAxisInverted")) return snprintf(out, cap, "%s=%d", name, p->b[PRF_INVERT]);
    if (IS("isVibrationOn")) return snprintf(out, cap, "%s=%d", name, p->b[PRF_VIBRATE]);
    if (IS("isAutoAimOn")) return snprintf(out, cap, "%s=%d", name, bits & 1);
    if (IS("isAutoLevelOn")) return snprintf(out, cap, "%s=%d", name, bits >> 1 & 1);
    if (IS("xSensitivity")) return snprintf(out, cap, "%s=%d", name, (int)(eagl_profile_f(p, PRF_XSENS) * 100.0f));
    if (IS("ySensitivity")) return snprintf(out, cap, "%s=%d", name, (int)(eagl_profile_f(p, PRF_YSENS) * 100.0f));
    /* (no V2: GERA) */
    if (IS("buttonConfig")) return snprintf(out, cap, "%s=%d", name, eagl_profile_layout(p->b[PRF_BUTTONS]));
    if (IS("subtitles")) return snprintf(out, cap, "%s=%d", name, (int)(eagl_profile_u32(p, PRF_FLAGS) & 1));
    if (IS("soundFXVolume")) return snprintf(out, cap, "%s=%d", name, (int)(eagl_profile_f(p, PRF_SFXVOL) * 100.0f));
    if (IS("musicVolume")) return snprintf(out, cap, "%s=%d", name, (int)(eagl_profile_f(p, PRF_MUSICVOL) * 100.0f));
    if (IS("cinematicVolume")) return snprintf(out, cap, "%s=%d", name, (int)(eagl_profile_f(p, PRF_CINEVOL) * 100.0f));
    if (IS("name")) return snprintf(out, cap, "%s=%.8s", name, (const char *)p->b + PRF_NAME);
    if (IS("id")) return snprintf(out, cap, "%s=%d", name, U.prof_id); /* +0x338 */
    if (IS("slot")) return snprintf(out, cap, "%s=%d", name, (int)eagl_profile_u32(p, PRF_DEVICE));
    if (IS("highestLevel") || IS("currentLevel")) { /* the level table entry after / at the index, capped by 1_11 */
        int cap11 = eagl_profile_record(p, 1, 0xb),
            idx = IS("highestLevel") ? eagl_profile_highest(p) : eagl_profile_current(p);
        int e;
        if (idx + 1 <= cap11)
            e = idx + 1;
        else if (IS("currentLevel") && one_life(p))
            return snprintf(out, cap, "%s=%d_%d", name, 1, 3);
        else
            e = cap11;
        if (e < 0) e = 0;
        if (e >= NLEVELS) e = NLEVELS - 1;
        return snprintf(out, cap, "%s=%d_%d", name, LEVELS[e].mission, LEVELS[e].level);
    }
    if (IS("currentDifficulty")) return snprintf(out, cap, "%s=%d", name, eagl_profile_difficulty(p));
    if (IS("oneLifeModeOn")) return snprintf(out, cap, "%s=%d", name, one_life(p));
    if (IS("timeStamp")) return snprintf(out, cap, "%s=%d", name, 0);
    if (IS("wideScreen")) return snprintf(out, cap, "%s=%d", name, (int)(eagl_profile_u32(p, PRF_FLAGS) >> 1 & 1));
    if (IS("speakers")) { /* the dashboard's audio mode */
        static const char *const M[] = { "stereo", "proLogic", "mono" };
        int m = p->b[PRF_SPEAKERS];
        return snprintf(out, cap, "%s=%s", name, m < 3 ? M[m] : "unknown mode");
    }
#undef IS
    ui_log("ui: UIManager Error: I don't know what this, %s, option is!", name);
    return snprintf(out, cap, "%s=%s", name, "Unknown option");
}
/* commit 0 (changeAVOptions) only previews the volumes; 1 writes the profile (setAVOptions /
 * setProfileOptions) */
static int opt_set(const char *name, const char *val, int commit) {
    EaglProfile *p = G.profile;
    if (!p) return 0;
    long v = strtol(val, NULL, 10);
    /* GERA: the percentages (volumes, sensitivities) rounded, not truncated as atol does: the movies' float formatting
     * sends 80 as "79.999992", which would lose 1 % at every DONE, and the menus now confirm on every back-out too */
    long pc = lround(strtod(val, NULL));
#define IS(s) (!strcmp(name, s))
    if (IS("soundFXVolume") || IS("musicVolume")) { /* x 0.01; at once, the profile on commit */
        float f = (float)pc * 0.009999999776482582f;
        float sfx = IS("soundFXVolume") ? f : U.prev_sfx, mus = IS("musicVolume") ? f : U.prev_mus;
        if (IS("soundFXVolume"))
            U.prev_sfx = f;
        else
            U.prev_mus = f;
        if (G.volumes) G.volumes(G.u, sfx, mus);
        if (commit) eagl_profile_set_f(p, IS("soundFXVolume") ? PRF_SFXVOL : PRF_MUSICVOL, f);
        return 1;
    }
    if (IS("cinematicVolume")) {
        if (commit) eagl_profile_set_f(p, PRF_CINEVOL, (float)pc * 0.009999999776482582f);
        return 1;
    }
    if (!commit && (IS("speakers") || IS("wideScreen") || IS("subtitles"))) return 1;
    if (IS("speakers")) { /* (the output mode; the Vita's is stereo) */
        p->b[PRF_SPEAKERS] = !strcmp(val, "proLogic") || v == 1 ? 1 : !strcmp(val, "mono") || v == 2 ? 2 : 0;
        return 1;
    }
    if (IS("wideScreen") || IS("subtitles")) { /* flags bit 1 / bit 0 */
        uint32_t f = eagl_profile_u32(p, PRF_FLAGS), m = IS("wideScreen") ? 2u : 1u;
        f = v == 1 ? f | m : f & ~m;
        memcpy(p->b + PRF_FLAGS, &f, 4);
        return 1;
    }
    if (IS("isYAxisInverted")) {
        p->b[PRF_INVERT] = (uint8_t)v;
        return 1;
    }
    if (IS("isVibrationOn")) {
        p->b[PRF_VIBRATE] = (uint8_t)v;
        return 1;
    }
    if (IS("isAutoAimOn")) {
        p->b[PRF_AIMBITS] = (uint8_t)((p->b[PRF_AIMBITS] & ~1) | (v == 1));
        return 1;
    }
    if (IS("isAutoLevelOn")) {
        p->b[PRF_AIMBITS] = (uint8_t)((p->b[PRF_AIMBITS] & ~2) | (v == 1) << 1);
        return 1;
    }
    /* x 0.01 */
    if (IS("xSensitivity")) {
        eagl_profile_set_f(p, PRF_XSENS, (float)pc * 0.009999999776482582f);
        return 1;
    }
    if (IS("ySensitivity")) {
        eagl_profile_set_f(p, PRF_YSENS, (float)pc * 0.009999999776482582f);
        return 1;
    }
    if (IS("buttonConfig")) {
        p->b[PRF_BUTTONS] = (uint8_t)eagl_profile_layout((int)v);
        return 1;
    }
#undef IS
    ui_log("ui: option %s=%s not handled", name, val);
    return 0;
}

/* ---------------------------------------------------------------- fscommands */
static void cb_call(const char *cb, int argc, const char *const *argv) {
    if (!cb || !*cb) return;
    apt_call_root(cb, argc, argv); /* looked up from _level0 (its functions, then _global) */
}
/* an answer of LoadSaveMgr (...: queued, its callback runs from the manager's update on
 * a later frame, never inside the action that asked) */
static void cb_later(const char *cb, int argc, const char *arg) {
    if (!cb || !*cb || U.nq >= (int)(sizeof U.q / sizeof U.q[0])) return;
    snprintf(U.q[U.nq].cb, sizeof U.q[U.nq].cb, "%s", cb);
    U.q[U.nq].argc = argc;
    snprintf(U.q[U.nq].arg, sizeof U.q[U.nq].arg, "%s", arg ? arg : "");
    U.nq++;
}
static void run_later(void) {
    int n = U.nq;
    U.nq = 0;
    for (int i = 0; i < n; i++) {
        const char *a[1] = { U.q[i].arg };
        apt_call_root(U.q[i].cb, U.q[i].argc, a);
    }
}
/* "name:callback" (on ":") */
static void split_cmd(const char *cmd, char *a, size_t na, char *b, size_t nb) {
    const char *c = strchr(cmd, ':');
    size_t l = c ? (size_t)(c - cmd) : strlen(cmd);
    if (l >= na) l = na - 1;
    memcpy(a, cmd, l);
    a[l] = 0;
    snprintf(b, nb, "%s", c ? c + 1 : "");
}
static void objective_list(char *out, size_t cap) { /* per entry with text "1" / "0" (shown), "-1" */
    size_t n = 0;
    out[0] = 0;
    for (int k = 1; k <= 10; k++) {
        uint32_t t = 0;
        int shown = 0, done = 0;
        if (!G.objective || !G.objective(G.u, k, &t, &shown, &done)) break;
        if (!G.text_exists || !G.text_exists(G.u, t)) continue;
        const char *v = shown ? (done == 1 ? "1" : "0") : "-1";
        int w = snprintf(out + n, cap - n, "%s%s", n ? "," : "", v);
        if (w < 0 || (size_t)w >= cap - n) break;
        n += (size_t)w;
    }
}
/* the UnlockManager's answers (getAllUnlocks, getNewUnlocks, getLockedLevels); the state bytes
 * of the profile in use. The cheats "unlock everything" (0 / 4) are not ported (none on). */
static const char *const MODIFIERS[] = { "turboSpeed", "suicides",          "unlimitedGoldenEye",
                                         "superMelee", "randomizedWeapons", "deathtraps" };
static void unlock_list(const char *which, char *out, size_t cap) {
    const EaglUiUnlocks *L = G.unlocks;
    EaglProfile *p = G.profile;
    size_t o = 0;
    out[0] = 0;
    if (!L || !p) return;
#define ADD(...)                                                                                                       \
    do {                                                                                                               \
        int w_ = snprintf(out + o, cap - o, __VA_ARGS__);                                                              \
        if (w_ > 0 && (size_t)w_ < cap - o) o += (size_t)w_;                                                           \
    } while (0)
    /* the lists in the order the managers walk them: maps (+4), skins (+8), art packs (+0x10), power-ups (+0xc),
     * modifiers */
    static const int ORDER[UNL_KINDS] = { UNL_MAP, UNL_SKIN, UNL_ART, UNL_POWERUP, UNL_MODIFIER };
    if (!strcmp(which, "getLockedLevels")) {
        for (int i = 0; i < L->n[UNL_MAP]; i++)
            if (!p->b[eagl_unl_state_off(UNL_MAP, i)]) ADD("%d_%d,", L->item[UNL_MAP][i].mission, L->item[UNL_MAP][i].level);
        return;
    }
    int all = !strcmp(which, "getAllUnlocks"), any = 0, map_once = 0;
    for (int k = 0; k < UNL_KINDS; k++) {
        int t = ORDER[k];
        for (int i = 0; i < L->n[t] && i < 32; i++) {
            uint8_t *st = &p->b[eagl_unl_state_off(t, i)];
            const char *nm =
                t == UNL_MODIFIER
                    ? (L->item[t][i].kind >= 0 && L->item[t][i].kind < 6 ? MODIFIERS[L->item[t][i].kind] : "")
                    : L->item[t][i].name;
            if (all) {
                int on = *st == 2;
                if (t == UNL_MAP)
                    ADD("0:%d_%d:%d,", L->item[t][i].mission, L->item[t][i].level, on);
                else
                    ADD("%d:%s:%d,", k, nm, on);
            } else if (*st == 1) { /* new: reported once, then seen */
                if (t == UNL_MAP) {
                    /* (one map per report, but one earned on level 41 does not count, so 1_41's two maps are
                     * both listed) */
                    if (!map_once) {
                        ADD("0:%d_%d,", L->item[t][i].mission, L->item[t][i].level);
                        if (L->item[t][i].at_level != 41) map_once = 1;
                    }
                } else
                    ADD("%d:%s,", t == UNL_MODIFIER ? 3 : k, nm);
                *st = 2;
                any = 1;
            }
        }
    }
    if (!all && any) { /* "4:<the eye power percent of what is unlocked>" */
        static const int EYE[4] = { UNL_MAP, UNL_SKIN, UNL_ART, UNL_POWERUP }; /* (+4, +8, +0x10, +0xc) */
        int sc = 0;
        for (int k = 0; k < 4; k++)
            for (int i = 0; i < L->n[EYE[k]] && i < 32; i++)
                if (p->b[eagl_unl_state_off(EYE[k], i)] == 2) sc += L->item[EYE[k]][i].eye;
        if (sc) ADD("4:%d", sc);
    }
#undef ADD
}
static void on_fscommand(void *u, const char *cmd, const char *arg) {
    (void)u;
    char name[64], cb[96];
    split_cmd(cmd, name, sizeof name, cb, sizeof cb);
    ui_log("ui: FSCommand %s (%s)", cmd, arg ? arg : "");
    if (!strcmp(name, "unloadScreen") || !strcmp(name, "unloadFlash")) {
        static const char *const ST[] = { "none",     "preview",  "restartLevel", "quitLevel", "loadLevel",
                                          "loadCoop", "joinGame", "createGame",   "cycle",     "unloadStats" };
        int st = 0;
        /* (the map: unknown names -> 0) */
        for (int i = 0; i < 10; i++)
            if (arg && !strcmp(arg, ST[i])) st = i;
        U.unload = 1;
        U.exit_state = st;
        return;
    }
    if (!strcmp(name, "invertY")) { /* the pausing player's options, +0x15 of the copy (= +0x39) */
        if (G.profile) G.profile->b[PRF_INVERT] = arg && (arg[0] == 't' || arg[0] == 'T');
        if (G.options_changed) G.options_changed(G.u);
        return;
    }
    /* (game +0x10 |= 1) */
    if (!strcmp(name, "restartLevel")) {
        U.unload = 1;
        U.exit_state = UI_EXIT_RESTART;
        return;
    }
    if (!strcmp(name, "setNextLevel")) { /* the level table by index (0..0x38): +0xb0 / +0xac */
        long v = arg ? strtol(arg, NULL, 10) : -1;
        if (v >= 0 && v < NLEVELS) {
            U.next_mission = LEVELS[v].mission;
            U.next_level = LEVELS[v].level;
        } else if (v == 55) {
            U.next_mission = 1;
            U.next_level = 4;
        } /* ("S:Test Level(1_4)") */
        else
            ui_log("ui: setNextLevel %ld: not a single-player level", v);
        return;
    }
    /* (Xbox Live's account) */
    if (!strcmp(name, "logout") || !strcmp(name, "createAccount")) return;
    if (!strcmp(name, "requestData")) {
        if (arg && !strcmp(arg, "objectiveList")) {
            char list[64];
            objective_list(list, sizeof list);
            const char *a[2] = { "objectiveList", list };
            U.last_ok = 1;
            U.last_err = 0;
            cb_call(cb, 2, a);
        } else
            ui_log("ui: requestData %s not handled", arg ? arg : "");
        return;
    }
    /* "name=value,..." */
    if (!strcmp(name, "loadProfileOptions") || !strcmp(name, "loadAVOptions") || !strcmp(name, "loadProfileInfo")) {
        char out[512] = "", one[96], nm[64];
        size_t n = 0;
        for (const char *p = arg ? arg : ""; *p;) {
            size_t l = strcspn(p, ",");
            if (l && l < sizeof nm) {
                memcpy(nm, p, l);
                nm[l] = 0;
                opt_get(nm, one, sizeof one);
                int w = snprintf(out + n, sizeof out - n, "%s%s", n ? "," : "", one);
                if (w > 0 && (size_t)w < sizeof out - n) n += (size_t)w;
            }
            p += l;
            if (*p) p++;
        }
        U.last_ok = 1;
        U.last_err = 0;
        const char *a[1] = { out };
        cb_call(cb, 1, a);
        return;
    }
    if (!strcmp(name, "changeAVOptions")) { /* the sliders' preview */
        for (const char *p = arg ? arg : ""; *p;) {
            size_t l = strcspn(p, ",");
            char kv[128];
            if (l && l < sizeof kv) {
                memcpy(kv, p, l);
                kv[l] = 0;
                char *eq = strchr(kv, '=');
                if (eq && eq[1]) {
                    *eq = 0;
                    opt_set(kv, eq + 1, 0);
                }
            }
            p += l;
            if (*p) p++;
        }
        return;
    }
    if (!strcmp(name, "setProfileOptions") || !strcmp(name, "setAVOptions")) { /* then */
        for (const char *p = arg ? arg : ""; *p;) {
            size_t l = strcspn(p, ",");
            char kv[128];
            if (l && l < sizeof kv) {
                memcpy(kv, p, l);
                kv[l] = 0;
                char *eq = strchr(kv, '=');
                if (eq && eq[1]) {
                    *eq = 0;
                    opt_set(kv, eq + 1, 1);
                }
            }
            p += l;
            if (*p) p++;
        }
        U.last_ok = 1;
        U.last_err = 0;
        if (G.options_changed) G.options_changed(G.u);
        const char *a[1] = { "true" };
        cb_call(cb, 1, a);
        return;
    }
    if (!strcmp(name, "playSound")) {
        if (G.sound && arg && !U.mute_sound) G.sound(G.u, arg);
        return;
    }
    /* rumble is off in GERA */
    if (!strcmp(name, "testVibration")) {
        U.last_ok = 1;
        U.last_err = 0;
        return;
    }
    if (!strcmp(name, "garbageCollect")) return; /* (the runtime collects at the frame's end) */
    if (!strcmp(name, "turnOnControllerAlerts") || !strcmp(name, "restorePausingPlayer")) return;
    /* ---- the front end */
    if (!strcmp(name, "setGameState")) { /* +0x98 by name (the map; others 0) */
        static const char *const S[] = { "", "boot", "pauseMenu", "statsSP", "statsMP", "alert" };
        U.state = 0;
        for (int i = 1; i < 6; i++)
            if (arg && !strcmp(arg, S[i])) U.state = i;
        if (!U.state) U.player = -1;
        return;
    }
    /* the music and sounds held around it */
    if (!strcmp(name, "playMovie")) {
        if (G.play_movie && arg) G.play_movie(G.u, arg);
        return;
    }
    if (!strcmp(name, "playMusicEvent")) {
        if (G.music && arg) G.music(G.u, (int)strtol(arg, NULL, 10));
        return;
    }
    if (!strcmp(name, "stopMusic")) {
        if (G.music) G.music(G.u, -1);
        return;
    }
    if (!strcmp(name, "enableThumbstick")) {
        U.thumbstick = arg && !strcmp(arg, "1");
        U.last_ok = 1;
        return;
    }
    if (!strcmp(name, "memdevStart") || !strcmp(name, "memdevStartOnInteractive")) {
        /* (the memory units are there: GERA saves to ux0:) */
        U.last_ok = 1;
        U.last_err = 0;
        cb_later(cb, 0, NULL);
        return;
    }
    /* the first profile found, loaded */
    if (!strcmp(name, "autoloadProfile")) {
        char names[16][12];
        int n = G.profile_list ? G.profile_list(G.u, names, 16) : 0;
        if (n > 0 && G.profile_read && !G.profile_read(G.u, names[0], G.profile)) {
            U.last_ok = 1;
            U.last_err = 0;
            if (G.profile_applied) G.profile_applied(G.u);
            cb_later(cb, 1, "true");
        } else {
            U.default_create = 1;
            U.last_ok = 0;
            U.last_err = 0;
            cb_later(cb, 1, "create default profile");
        }
        return;
    }
    if (!strcmp(name, "loadProfileList")) { /* "name:device,..." */
        char names[16][12], out[400] = "";
        size_t o = 0;
        int n = G.profile_list ? G.profile_list(G.u, names, 16) : 0;
        for (int i = 0; i < n; i++) {
            int w = snprintf(out + o, sizeof out - o, "%s:%d,", names[i], 0);
            if (w > 0 && (size_t)w < sizeof out - o) o += (size_t)w;
        }
        if (o > 1) out[o - 1] = 0; /* (the last comma) */
        U.last_ok = 1;
        U.last_err = 0;
        cb_later(cb, 1, out);
        return;
    }
    if (!strcmp(name, "setProfile")) {
        U.prof_id = arg ? (int)strtol(arg, NULL, 10) : 0;
        return;
    }
    if (!strcmp(name, "createProfile")) { /* "name:device" */
        char nm[9] = "", dev[16] = "";
        const char *c = arg ? strchr(arg, ':') : NULL;
        if (arg && c) {
            size_t l = (size_t)(c - arg);
            if (l > 8) l = 8;
            memcpy(nm, arg, l);
            nm[l] = 0;
            snprintf(dev, sizeof dev, "%s", c + 1);
        }
        if (!nm[0] || !dev[0] || !G.profile) {
            U.last_ok = 0;
            U.last_err = 0;
            const char *a[1] = { "false" };
            cb_call(cb, 1, a);
            return;
        }
        EaglProfile *t = U.default_create ? G.profile : &U.newp;
        if (G.profile_new) G.profile_new(G.u, t);
        memset(t->b + PRF_NAME, 0, 12);
        memcpy(t->b + PRF_NAME, nm, strlen(nm));
        uint32_t d = (uint32_t)strtol(dev, NULL, 10);
        memcpy(t->b + PRF_DEVICE, &d, 4);
        /* the default profile: in use at once */
        if (U.default_create) {
            U.default_create = 0;
            /* (GERA: written now; the original's autosave does it) */
            if (G.profile_write) G.profile_write(G.u, G.profile);
            if (G.profile_applied) G.profile_applied(G.u);
        } else
            U.pending_new = 1; /* +0x1594: kept until saveProfile / saveNewProfile */
        U.last_ok = 1;
        U.last_err = 0;
        const char *a[1] = { "true" };
        cb_call(cb, 1, a);
        return;
    }
    if (!strcmp(name, "saveProfile") && arg && !strcmp(arg, "-1:-1") &&
        apt_global_clip_holds("activeGUI", "scr/pgProOp.swf")) {
        /* GERA: Profile Options' button6 (the original's Save Profile, which sends exactly this; every
         * change is saved at once) is the Debug Menu, moved down a slot for Vita Options (button5). Its
         * callback confirmSaveProfile only traces; nothing is written */
        if (G.debug_menu) G.debug_menu(G.u);
        U.last_ok = 1;
        U.last_err = 0;
        cb_later(cb, 1, "true");
        return;
    }
    if (!strcmp(name, "saveProfile") || !strcmp(name, "saveNewProfile")) { /* "id:device" */
        const char *c = arg ? strchr(arg, ':') : NULL;
        if (!arg || !*arg || !c || !c[1] || c == arg) {
            U.last_ok = 0;
            cb_later(cb, 1, "false");
            return;
        }
        long dev = strtol(c + 1, NULL, 10);
        if (U.pending_new && dev == -1) U.pending_new = 0;
        int ok;
        if (!U.pending_new)
            ok = G.profile && G.profile_write && !G.profile_write(G.u, G.profile);
        else { /* the new profile saved, then in use (GERA: kept for Continue Without Saving if it could not be) */
            ok = G.profile_write && !G.profile_write(G.u, &U.newp);
            if (ok) U.pending_new = 0;
            if (ok && G.profile) {
                *G.profile = U.newp;
                if (G.profile_applied) G.profile_applied(G.u);
            }
        }
        U.last_ok = ok;
        U.last_err = 0;
        if (!strcmp(name, "saveNewProfile")) U.sv_failed = !ok;
        cb_later(cb, 1, ok ? "true" : "~");
        return;
    }
    if (!strcmp(name, "loadProfile") || !strcmp(name, "loadMPProfile")) { /* "name:device" */
        char nm[9] = "";
        const char *c = arg ? strchr(arg, ':') : NULL;
        if (!arg || !c || c == arg || !c[1]) {
            U.last_ok = 0;
            cb_later(cb, 1, "false");
            return;
        }
        size_t l = (size_t)(c - arg);
        if (l > 8) l = 8;
        memcpy(nm, arg, l);
        nm[l] = 0;
        if (strtol(c + 1, NULL, 10) == -1) { /* no device: the slot's defaults */
            if (G.profile && G.profile_new) G.profile_new(G.u, G.profile);
            U.last_ok = 1;
            const char *a[1] = { "true" };
            cb_call(cb, 1, a);
            return;
        }
        int ok = G.profile && G.profile_read && !G.profile_read(G.u, nm, G.profile);
        if (ok && G.profile_applied) G.profile_applied(G.u);
        U.last_ok = ok;
        U.last_err = 0;
        cb_later(cb, 1, ok ? "true" : "~");
        return;
    }
    if (!strcmp(name, "continueWithoutSaving")) { /* the new profile in use, not saved */
        if (U.pending_new && G.profile) {
            U.pending_new = 0;
            *G.profile = U.newp;
            uint32_t d = EAGL_PROFILE_NODEV;
            memcpy(G.profile->b + PRF_DEVICE, &d, 4);
            if (G.profile_applied) G.profile_applied(G.u);
        }
        cb_call(cb, 0, NULL);
        return;
    }
    if (!strcmp(name, "choseContinueWithoutSave") || !strcmp(name, "restoreSPProfile")) return;
    if (!strcmp(name, "getSlots")) { /* the memory units */
        U.last_ok = 1;
        U.last_err = 0;
        /* a flag a device of _global.slotnames, 1: there (pgProSv's receiveSlots; the XBOX set's one, the hard drive,
         * stands for the Vita's memory card, device 0). ("0" before: no device, Continue Without Saving alone) */
        cb_later(cb, 1, "1");
        return;
    }
    if (!strcmp(name, "setDifficultyLevel")) {
        int d = (int)(strtol(arg ? arg : "", NULL, 10) & 0xff); /* _atol (an empty or missing argument: 0) */
        /* (One Life Mode: currentLevel to 1_99's record) */
        if (G.profile) eagl_profile_set_difficulty(G.profile, d);
        /* the DifficultyTuning set in force (extern.difficultyLevel) */
        G.difficulty = d;
        ui_log("ui: difficulty %d%s", d, d == 3 ? " (One Life Mode)" : "");
        if (G.options_changed) G.options_changed(G.u); /* (GERA: the profile marked for the autosave) */
        return;
    }
    if (!strcmp(name, "inUnlocks")) {
        U.in_unlocks = arg && strtol(arg, NULL, 10) == 1;
        U.last_ok = 1;
        U.last_err = 0;
        return;
    }
    if (!strcmp(name, "getAllUnlocks") || !strcmp(name, "getNewUnlocks") || !strcmp(name, "getLockedLevels")) {
        char out[1024] = "";
        unlock_list(name, out, sizeof out);
        U.last_ok = 1;
        U.last_err = 0;
        const char *a[1] = { out };
        cb_call(cb, 1, a);
        return;
    }
    /* "id:button:...," of the cheats (none in GERA yet) */
    if (!strcmp(name, "getCheatCodes")) {
        U.last_ok = 1;
        U.last_err = 0;
        const char *a[1] = { "" };
        cb_call(cb, 1, a);
        return;
    }
    if (!strcmp(name, "setCheatCode")) {
        ui_log("ui: setCheatCode %s (the cheats are not ported)", arg ? arg : "");
        return;
    }
    if (!strcmp(name, "getKeyBinding")) {
        U.last_ok = 1;
        U.last_err = 0;
        const char *a[1] = { "0" };
        cb_call(cb, 1, a);
        return;
    }
    ui_log("ui: FSCommand %s not handled", name);
}

/* ---------------------------------------------------------------- API */
int eagl_ui_init(const EaglUiGame *g, AptHost *h, const uint8_t *ttf, uint32_t ttf_size) {
    G = *g;
    memset(&U, 0, sizeof U);
    U.next_mission = U.next_level = -1;
    U.thumbstick = 1;
    if (g->profile) {
        U.prev_sfx = eagl_profile_f(g->profile, PRF_SFXVOL);
        U.prev_mus = eagl_profile_f(g->profile, PRF_MUSICVOL);
    }
    h->fscommand = on_fscommand;
    h->extern_get = ext_get;
    h->loadvars = loadvars;
    return apt_open(h, ttf, ttf_size);
}
void eagl_ui_set_game(const EaglUiGame *g) {
    G = *g;
}
int eagl_ui_active(void) {
    return apt_active();
}
int eagl_ui_open_pause(const char *flash_file, int player) {
    if (apt_active()) return 0;
    U.state = 2;
    U.player = player;
    U.unload = 0;
    U.next_mission = U.next_level = -1;
    /* GERA: the pause menu's Options opens an options list, the front end's Profile Options (pgProOp: A/V Options,
     * Controller Options, Debug Menu, Save Profile; Change Profile greyed, eagl_ui_frame) in place of the controller
     * screen alone (pgPsOpt). pgProOp makes its own back history {pgMnMnu, pgProOp}: its Back loads the main menu,
     * which in the pause menu is the pause screen (snPause). Its Stats entry is Vita Options: the stats screen's load
     * reloads the list, under the Vita Options menu the host opens; its Save Profile entry is the Debug Menu (fsc)
     * ("Options list") */
    static const char *const REMAP[] = { "scr/pgPsOpt.swf", "scr/pgProOp.swf", "scr/pgMnMnu.swf",
                                         "scr/snPause.swf", "scr/pgStats.swf", "scr/pgProOp.swf" };
    apt_url_remap(REMAP, 3);
    if (apt_start(flash_file && *flash_file ? flash_file : "pgmain.swf")) {
        ui_log("ui: ** Could not load pause menu SWF ** (%s)", flash_file ? flash_file : "");
        U.state = 0;
        return -1;
    }
    return 0;
}
/* the stats screen. The level's PauseMenu (the first AptObject whose is 0) loaded into _level0
 * with the UI state 3 (single player; 4 multiplayer): pgmain.swf shows snBG and snStaSp. The movie reads LoadVars
 * "Player0Stats" (eagl_stats_screen's variables), extern.getOctopusScores and getNewUnlocks, and leaves through
 * unloadScreen (its exit state: 9 unloadStats) */
int eagl_ui_open_stats(const char *flash_file, int player) {
    if (apt_active()) return 0;
    U.state = 3;
    U.player = player;
    U.unload = 0;
    U.next_mission = U.next_level = -1;
    apt_url_remap(NULL, 0);
    if (apt_start(flash_file && *flash_file ? flash_file : "pgmain.swf")) {
        ui_log("ui: ** Could not load stats screen menu SWF ** (%s)", flash_file ? flash_file : "");
        U.state = 0;
        return -1;
    }
    return 0;
}
/* the front end's AptObject "Shell" (on a front-end level; +0x98 1 at the first boot) */
int eagl_ui_open_shell(const char *flash_file, int boot) {
    if (apt_active()) return 0;
    U.state = boot ? 1 : 0;
    U.player = 0;
    U.unload = 0;
    U.next_mission = U.next_level = -1;
    static const char *const REMAP[] = { "scr/pgStats.swf", "scr/pgProOp.swf" }; /* GERA: Stats is Vita Options */
    apt_url_remap(REMAP, 1);
    if (apt_start(flash_file && *flash_file ? flash_file : "pgmain.swf")) {
        ui_log("ui: ** Could not load the shell SWF ** (%s)", flash_file ? flash_file : "");
        return -1;
    }
    return 0;
}
/* GERA (the debug menu's Jump to Checkpoint): the movie closed now, as a Resume does (exit state 0) */
static void finish(void);
void eagl_ui_close(void) {
    if (apt_active()) {
        U.unload = 1;
        U.exit_state = 0;
        finish();
    }
}
static void finish(void) {
    if (!U.unload) return;
    int st = U.exit_state;
    U.unload = 0;
    apt_stop(); /* the AptObject's */
    U.state = 0;
    ui_log("ui: the movie is gone, exit state %d (next level %d_%d)", st, U.next_mission, U.next_level);
    if (G.exit_state) G.exit_state(G.u, st, U.next_mission, U.next_level);
}
void eagl_ui_key(int code, int down) {
    if (!apt_active()) return;
    if (U.kb_open && down) return; /* (the system keyboard has the pad; releases still reach the movie) */
    int pl = U.player >= 0 ? U.player : 0;
    static const char *const CLIP[2] = { "_level0.mcGUI0", "_level0.mcGUI1" };
    if (down && code == 303) {
        /* GERA (autosave everything): Back on an options screen keeps the changes, as DONE
         * does: Controller Options (pgConOp) and A/V Options (pgAVOp) press their DONE (button7 / button8 .confirm ->
         * doConfirm: the options sent, then back), the Button Layout page (pgButOp) its spinner's confirm (the layout
         * taken, then back). The options are written to the card at once (the host's options_changed) */
        for (int c = 0; c < 2; c++)
            if (apt_clip_call(CLIP[c], "scr/pgConOp.swf", "button7.confirm") ||
                apt_clip_call(CLIP[c], "scr/pgAVOp.swf", "button8.confirm") ||
                apt_clip_call(CLIP[c], "scr/pgButOp.swf", "spinner1.confirm")) {
                finish();
                return;
            }
    }
    apt_key(code, pl, down); /* (+0x330, else every pad by its port: GERA's one, 0) */
    if (down && (code == 37 || code == 39)) {
        /* GERA: the Button Layout page (pgButOp, either GUI clip) skips the stick-click layouts Precision V2 and Lefty
         * Precision V2 (the Vita has no thumbstick clicks): landing on one, the spinner moves on once more the same way
         * (they are never next to each other, so its index never rests on one and confirming never picks one) */
        char lb[64];
        for (int c = 0; c < 2; c++)
            if (apt_child_label(CLIP[c], "scr/pgButOp.swf", "spinner1", lb, sizeof lb) &&
                (!strcmp(lb, "$Precision_V2") || !strcmp(lb, "$Lefty_Precision_V2"))) {
                apt_key(code, pl, 0);
                apt_key(code, pl, 1);
                break;
            }
    }
    finish();
}
int eagl_ui_thumbstick(void) {
    return U.thumbstick;
}
/* GERA: the movies' on-screen keyboard (the active screen's mcKeyBoard: the profile name at the first start and in
 * Create Profile) is the system's (G.text_begin / text_poll), opened on the keyboard's word and limits. Done: the word
 * set and the keyboard's OK run as its OK button does (_global.doOk, `this` the keyboard: the screen's strConfirm).
 * Cancelled: Back pressed for a frame, as the player cancels on the movies' keyboard (Create Profile returns to the
 * profile list; the first start's keyboard ignores it and stays; the keyboards' strCancel is not reached by the
 * player). A keyboard still up half a second later (a screen that leaves has gone by then) opens it again. */
#define KB "_global.activeGUI.mcKeyBoard"
static void kb_frame(void) {
    if (!G.text_begin || !G.text_poll) return;
    if (U.kb_back) {
        U.kb_back = 0;
        eagl_ui_key(303, 0);
    }
    if (U.kb_open) {
        char text[64];
        int r = G.text_poll(G.u, text, sizeof text);
        if (!r) return;
        U.kb_open = 0;
        U.kb_wait = 15;
        ui_log("ui: system keyboard %s%s", r > 0 ? "done: " : "cancelled", r > 0 ? text : "");
        if (r > 0) {
            apt_path_set_str(KB, "word", text);
            apt_path_call("_global.doOk", KB);
        } else {
            eagl_ui_key(303, 1);
            U.kb_back = 1;
        }
        return;
    }
    if (U.kb_wait > 0) {
        U.kb_wait--;
        return;
    }
    char confirm[64], vis[8], word[64] = "", max[16] = "", pw[8] = "", sp[8] = "";
    /* (set up: its confirm given, and in sight) */
    if (!apt_path_str(KB ".strConfirm", confirm, sizeof confirm) || !confirm[0]) return;
    if (!apt_path_str(KB "._visible", vis, sizeof vis) || strcmp(vis, "true")) return;
    apt_path_str(KB ".word", word, sizeof word);
    apt_path_str(KB ".maxCharacters", max, sizeof max);
    apt_path_str(KB ".isPassword", pw, sizeof pw);
    apt_path_str(KB ".allowSpaces", sp, sizeof sp);
    int n = atoi(max);
    if (n < 1 || n > 32) n = 8; /* (none or out of range: a profile name's 8) */
    U.kb_open = G.text_begin(G.u, word, n, !strcmp(pw, "true"), !strcmp(sp, "true"));
    if (U.kb_open)
        ui_log("ui: system keyboard for %s (\"%s\", at most %d)", confirm, word, n);
    else
        U.kb_wait = 15; /* (it could not open: the movie's own keyboard is there; tried again later) */
}
#undef KB
void eagl_ui_frame(float dt) {
    if (!apt_active()) return;
    if (U.nq) {
        run_later();
        finish();
        if (!apt_active()) return;
    }
    apt_tick(dt);
    if (U.state == 0 && apt_active()) {
        /* GERA: the main menu's Splitscreen (button2) and Xbox Live (button4) are off for good (no multiplayer, no Xbox
         * Live): greyed as pgMnMnu itself greys Splitscreen with one controller (_alpha 40) and Xbox Live on a PS2
         * without a network adaptor (_alpha 50), their neighbours linked past them. Again every frame, after the
         * movie's own onEnterFrame (which restores Splitscreen while 2+ controllers are reported). System Link
         * (button3) greys itself: networkCableUnplugged is 1. */
        static const char *const SPLIT[] = { "button2" }, *const LIVE[] = { "button4" };
        static const char *const GUI[2] = { "_level0.mcGUI0", "_level0.mcGUI1" }; /* (loadScreen alternates them) */
        for (int c = 0; c < 2; c++) {
            apt_disable_buttons(GUI[c], "scr/pgMnMnu.swf", SPLIT, 1, 40.0f);
            apt_disable_buttons(GUI[c], "scr/pgMnMnu.swf", LIVE, 1, 50.0f);
        }
    }
    if (apt_active()) {
        /* GERA: Profile Options' Stats (button5) is Vita Options and its Save Profile (button6, not needed: every
         * change is saved at once) is the Debug Menu, moved down a slot for Vita Options, in the
         * front end and in the pause menu's options list; pgProOp is loaded into either GUI clip (loadScreen alternates
         * them). button6's own handler sends saveProfile "-1:-1" (fsc opens the Debug Menu for it); it does not set
         * _global.optionsButton, so the list's first focus stays the entry last chosen before it. Without a debug_menu
         * (vita.cfg has no gera_debug=1) button6 is hidden: alpha 0, and the focus skips it */
        static const char *const CLIP[2] = { "_level0.mcGUI0", "_level0.mcGUI1" };
        static const char *const DEBUG[] = { "button6" };
        for (int c = 0; c < 2; c++) {
            apt_button_label(CLIP[c], "scr/pgProOp.swf", "button5", "Vita Options");
            if (G.debug_menu)
                apt_button_label(CLIP[c], "scr/pgProOp.swf", "button6", "Debug Menu");
            else
                apt_disable_buttons(CLIP[c], "scr/pgProOp.swf", DEBUG, 1, 0.0f);
        }
        /* GERA (autosave, and Change Profile is only reachable from the main menu): no
         * "Are you sure you want to change your profile? All unsaved changes will be lost." page. pgProSe (No / Yes) is
         * answered Yes the frame it loads: its button2.confirm sends loadProfileList and loads the profile list
         * (pgProCr), as choosing Yes does; pgProSe never enters the back history, so Back there returns to pgProOp */
        /* Once per load: loadScreen alternates the GUI clips, and pgProSe stays in its clip while pgProCr comes in
         * through the other. The Yes's own ButtonPress_Forward is not played: Change Profile's just was. */
        static int yes_done[2];
        for (int c = 0; c < 2; c++) {
            if (!apt_clip_holds(CLIP[c], "scr/pgProSe.swf")) {
                yes_done[c] = 0;
                continue;
            }
            if (yes_done[c]) continue;
            U.mute_sound = 1; /* (until its buttons exist the call fails: tried again) */
            yes_done[c] = apt_clip_call(CLIP[c], "scr/pgProSe.swf", "button2.confirm");
            U.mute_sound = 0;
        }
        /* GERA (progress is always autosaved): no "Would you like to save your game?" page
         * after the stats screen. pgGamSv (No / Yes, Yes focused) is answered Yes once its buttons are set up: its
         * button1.confirm sends saveProfile:confirmSaveProfile and unloadScreen, as choosing Yes does. Once per load,
         * the Yes's ButtonPress_Forward not played (Continue's just was) */
        static int save_done[2], save_frames[2];
        for (int c = 0; c < 2; c++) {
            if (!apt_clip_holds(CLIP[c], "scr/pgGamSv.swf")) {
                save_done[c] = 0;
                save_frames[c] = 0;
                continue;
            }
            /* (never seen: hidden from its first frame to its unload) */
            apt_clip_alpha(CLIP[c], "scr/pgGamSv.swf", 0.0f);
            /* (its buttons are made over its first frames, button1's set-up last: the call waits two frames) */
            if (save_done[c] || ++save_frames[c] < 3) continue;
            U.mute_sound = 1;
            save_done[c] = apt_clip_call(CLIP[c], "scr/pgGamSv.swf", "button1.confirm");
            U.mute_sound = 0;
        }
        /* GERA (one save location, the memory card): no "Save Profile To:" device page after a new profile is named.
         * pgProSv (one button a device, getSlots, then Continue Without Saving) is answered with the device once its
         * buttons are set up: button1 (focused) is made device 0's (slot 0, cont not 1) and its confirm sends
         * saveProfile, which sends saveNewProfile "0:0" and leaves for the screen in _global.parameter, as choosing the
         * Xbox's hard drive does. Hidden while it runs. If the save fails the page is shown (the movie's own failure
         * path returns to its list), button1 as "Try Again" beside Continue Without Saving. (The set-up labels button1
         * by `slots[i] == "continue"`, which holds for slot 0 in this VM: its label, slot and cont are set here) */
        static int sv_done[2], sv_hidden[2];
        if (!apt_clip_holds(CLIP[0], "scr/pgProSv.swf") && !apt_clip_holds(CLIP[1], "scr/pgProSv.swf")) U.sv_failed = 0;
        for (int c = 0; c < 2; c++) {
            if (!apt_clip_holds(CLIP[c], "scr/pgProSv.swf")) {
                if (sv_hidden[c]) apt_clip_alpha(CLIP[c], NULL, 100.0f); /* (the clip's next movie shown) */
                sv_done[c] = sv_hidden[c] = 0;
                continue;
            }
            char b1[64], path[80], v[16];
            snprintf(b1, sizeof b1, "%s.button1", CLIP[c]);
            snprintf(path, sizeof path, "%s.slot", b1);
            int set_up = apt_path_str(path, v, sizeof v); /* (set by the set-up, with the focus) */
            if (U.sv_failed) {
                if (sv_hidden[c]) apt_clip_alpha(CLIP[c], "scr/pgProSv.swf", 100.0f);
                sv_hidden[c] = 0;
                if (set_up) { /* (again each frame: the list's set-up runs again when the movie returns to it) */
                    apt_path_set_str(b1, "slot", "0");
                    apt_path_set_str(b1, "cont", "0");
                    apt_button_label(CLIP[c], "scr/pgProSv.swf", "button1", "Try Again");
                }
                continue;
            }
            apt_clip_alpha(CLIP[c], "scr/pgProSv.swf", 0.0f);
            sv_hidden[c] = 1;
            if (sv_done[c] || !set_up) continue;
            apt_path_set_str(b1, "slot", "0");
            apt_path_set_str(b1, "cont", "0");
            U.mute_sound = 1;
            sv_done[c] = apt_clip_call(CLIP[c], "scr/pgProSv.swf", "button1.confirm");
            U.mute_sound = 0;
        }
        /* GERA: in the pause menu the dark backdrop snPause draws stays under the other screens (the options list and
         * its screens draw none of their own): a black backdrop at snPause's darkening (x 0.3 measured) whenever
         * snPause is not on */
        /* snPause is "on" when it is the active screen: the menus' loadScreen keeps the previous screen in the other
         * GUI clip (_global.inactiveGUI), so Options opened from snPause left it in its clip, undrawn, and the list had
         * no backdrop until a sub-screen replaced it. Before the movies set _global.activeGUI: either clip holding it.
         */
        int on_pause = 0;
        if (apt_global_clip_holds("activeGUI", NULL))
            on_pause = apt_global_clip_holds("activeGUI", "scr/snPause.swf");
        else
            for (int c = 0; c < 2; c++) on_pause |= apt_clip_holds(CLIP[c], "scr/snPause.swf");
        apt_set_backdrop(U.state == 2 && !on_pause ? 0.7f : 0.0f);
        if (U.state == 2) {
            /* the pause menu's options list (eagl_ui_open_pause): Change Profile (button1) greyed as the main menu's
             * Splitscreen (_alpha 40, the neighbours linked past it). Its first focus is _global.optionsButton's button
             * when that is set (the entry last chosen), else button1: kept on an entry that can be chosen, A/V Options
             * (2) unless another was the last one */
            static const char *const OFF[] = { "button1" };
            for (int c = 0; c < 2; c++) apt_disable_buttons(CLIP[c], "scr/pgProOp.swf", OFF, 1, 40.0f);
            double ob = 0;
            if (!apt_global_num("optionsButton", &ob) || (ob != 2 && ob != 3 && ob != 5 && ob != 6))
                apt_global_set_num("optionsButton", 2);
        }
        if (apt_url_remap_taken("scr/pgStats.swf") && G.graphics_menu) G.graphics_menu(G.u);
        kb_frame();
    }
    finish();
}

/* the level's teardown: the level's movie stopped and freed if one is still up; the
 * runtime (the manager U, the font, the atlas) is the start-up's and stays */
void eagl_ui_level_free(void) {
    apt_stop();
    apt_url_remap(NULL, 0);
    U.state = 0;
    U.unload = 0;
    U.exit_state = 0;
    U.nq = 0;
    U.player = 0;
    U.next_mission = U.next_level = -1;
}
