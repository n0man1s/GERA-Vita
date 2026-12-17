/* The single-player stats and scoring: CStatsTracker, its StatsTuning, CGameSettings' stats blocks (SavePlayerStats,
 * RestorePlayerStats
 * the cumulative stats), the game variable containers the UI reads and the
 * UnlockManager's score side (the mission goals, the unlocks a level's score earns
 * getOctopusScores). Platform independent. Original GERA code.
 *
 *  - The tracker (0x48 bytes, singleton) keeps a CStatsObject (0x148) per player; single player has object 0,
 *    "Player0Stats" (at the level's load and restart). GERA keeps object 0 only.
 *  - An object: +0x24 + 4 id the counters by stat id (below), +0x7c the hit regions (8), +0xb4 the weapon
 *    records (0x18 each: {type CRC, attacks, hits, kills, kill points, ScoreMultiplier}), +0xe8 the kill points,
 *    +0xec the skill points, +0xf0 + 4 id the skill points by stat.
 *  - The settings' stats blocks (0x1d8 bytes, the profile's cumulative stats' type): the game state's
 *    (SCoreGameSettings +0x5164 = state +0x48, saved with the checkpoint) and the level-start one (+0x5dd0: the stats
 * of the earlier parts of a multi-level mission). Offsets below are the block's. */
#ifndef EAGL_STATS_H
#define EAGL_STATS_H
#include <stdint.h>

/* the stat ids: 0..0xc the skills (their multiplier + 4 id, their HUD icon), then the counts */
enum {
    ST_PERFECT = 0,    /* PerfectShot ("bullseye"): a one-hit head kill */
    ST_DEATHTRAP = 1,  /* DeathTrap ("trap"): a direct-damage kill, a Deathtrap weapon kill */
    ST_MELEETHROW = 2, /* MeleeThrow ("nosedive"): the player's neck snap of a hostage */
    ST_HOSTAGE = 3,    /* Hostage ("sandbag"): the player's meat shield killed */
    ST_INTIMIDATE = 4, /* Intimidation ("chicken"): a soldier grabbed his own man as a meat shield */
    ST_KNOCKDOWN = 5,  /* Knockdown ("bonks"): a melee kill */
    /* DriveBy ("drivebys"): a kill while on a zip line or a moving object, not by grenade */
    ST_DRIVEBY = 6,
    ST_EXPLOSIVE = 7,     /* Explosive ("boomer"): an explosion kill */
    ST_SURRENDER = 8,     /* Surrender (no icon): no single-player case */
    ST_EYESHIELD = 9,     /* EyeShield ("bash"): the shield's discharge kill */
    ST_EYEFIELD = 0xa,    /* EyeField ("toss"): the magnetic field's throw */
    ST_THROUGHWALL = 0xb, /* ShotThroughWall ("cheapshot"): a kill of damage type 0x21 */
    ST_EMHACK = 0xc,      /* EMHackedMachine ("hack"): a hacked turret's kill */
    ST_STREAK = 0xd,      /* (the "streak" icon only) */
    ST_KILLS = 0x11,      /* +0x68 the kills (iKills_Total) */
    ST_ATTACKS = 0x12,    /* +0x6c the attacks (iAccuracy_TotalAttacks) */
    ST_HITS = 0x13,       /* +0x70 the enemy hits (iAccuracy_TotalEnemyHits) */
    ST_DEATHS = 0x14,     /* +0x74 the deaths */
    ST_SPAWNED = 0x15,    /* +0x78 the enemies spawned */
    ST_SUICIDE = 0x17,    /* the kills less one (unless level info +0x248 bit 3) */
};
#define EAGL_STATS_NCOUNT 22 /* the counters by id the blocks keep (0..0x15) */

/* the weapon events: 0 an attack, 1 an enemy hit, 2 a kill, 4 a suicide */
enum { SW_ATTACK = 0, SW_HIT = 1, SW_KILL = 2, SW_SUICIDE = 4 };

#define EAGL_STATS_BLOCK 0x1d8
/* the block's fields (type; the profile's PRF_STATS / PRF_LVSTATS and the checkpoint state's CK_STATS) */
enum {
    SB_REGION = 0x00e,   /* u16 x 8 the hit regions */
    SB_WPN = 0x024,      /* 16 x {u32 type, u16 attacks, u16 hits, u16 kills, u16, f32 kill points} (0x10 each) */
    SB_COUNT = 0x124,    /* u16 x 22 the counters by stat id */
    SB_SKILL = 0x150,    /* f32 x 22 the skill points by stat id */
    SB_KILLPTS = 0x1a8,  /* f32 */
    SB_SKILLPTS = 0x1ac, /* f32 */
    SB_PREC = 0x1b0,     /* i32 the accuracy (0 .. 100) */
    SB_TARGET = 0x1b4,   /* i32 the difficulty's accuracy target (20 / 35 / 45 / 45) */
    SB_PRECBON = 0x1b8,  /* i32 the precision bonus */
    SB_DIFFBON = 0x1bc,  /* i32 the difficulty bonus */
    SB_TOTAL = 0x1c0,    /* i32 the total experience (the score) */
    SB_GAMES = 0x1c4,    /* i32 the levels added (the cumulative stats) */
    SB_PLAYED = 0x1ca,   /* u16 GamePlayed (multiplayer) */
    SB_WINPCT = 0x1cc,   /* f32 WinPercent (multiplayer) */
    SB_POINTS = 0x1d0,   /* u16 Points (multiplayer) */
    SB_STOLEN = 0x1d2,   /* u16 PointStolen (multiplayer) */
};

/* ---------------------------------------------------------------- the game variable containers */
/* a named container of named values, kept as the game's map by the name's CRC-32 (LoadVars lists them in that order) */
void eagl_vars_clear(const char *container);
void eagl_vars_int(const char *container, const char *name, int v);
void eagl_vars_float(const char *container, const char *name, float v);
void eagl_vars_str(const char *container, const char *name, const char *v); /* (31 characters) */
/* "name=value&..." (%d, the string, %f); -1 no such container */
int eagl_vars_serialize(const char *container, char *out, int cap);
/* LoadVars.load(url) for a container: "cumulativeStats" is filled first from the profile's stats
 */
int eagl_stats_loadvars(const char *url, char *out, int cap);

/* the player's id as a world object's owner (eagl_char.c's OWNER_PLAYER; the attackers of eagl_script's hits) */
#define EAGL_OWNER_PLAYER 100000

/* ---------------------------------------------------------------- the host */
typedef struct {
    void *ctx;
    void (*icon)(void *ctx, const char *text); /* "Command" {KillIcon0, show, -, text} */
    void (*unlocks)(void *ctx, int score);     /* (lists, the profile's state bytes) */
    void (*log)(void *ctx, const char *s);
    /* 1 when the player rides (+0x240 bit 28, the zip line; or +0x12f4, a moving object under the
     * feet) and has the grenade weapon (+0x260) whose gun's type (+0x1e4) is not this kill's weapon type */
    int (*drive_by)(void *ctx, uint32_t wtype);
} EaglStatsHost;
void eagl_stats_set_host(const EaglStatsHost *h);

/* ---------------------------------------------------------------- StatsTuning and the goals */
/* get_i(ctx, name, &v) / get_b: the level's StatsTuning field (0 when missing, as); the profile is
 * player 0's (the goals' level records) */
struct EaglProfile_;
typedef int (*EaglStatsTuneI)(void *ctx, const char *name, int *v);
void eagl_stats_tuning(EaglStatsTuneI get_i, void *ctx, const void *profile);
int eagl_stats_mult(int stat);
int eagl_stats_fav_activation(void); /* FavoriteEyeDeterminedByActivation */ /* + 4 stat (0 .. 0xc) */

/* ---------------------------------------------------------------- the tracker */
/* the level's load / restart: object 0 made again ("Player0Stats", its container cleared, no weapons) and
 * "cumulativeStats" cleared; difficulty: the profile's, level_flag8: level info +0x248 bit 3 (no kill lost
 * by a suicide); single player: not a multiplayer level (+0x23c != 4: the HUD's icons) */
void eagl_stats_reset(int difficulty);
/* (player, from the player's): the weapon records, each type once in this
 * order: the level's PLAYERWEAPON types (+0x264), the hands' (+0x25c), the grenade weapon's (+0x260), the Deathtrap;
 * mult: the type's WeaponTypeTuning ScoreMultiplier (1.0 without one) */
void eagl_stats_add_weapon(uint32_t type, float mult);
/* the events (player: 0, or -1 for nobody) */
void eagl_stats_add(int player, int stat);
void eagl_stats_weapon(int player, uint32_t type, int kind);
void eagl_stats_region(int player, int region);
/* the player's message handlers: WeaponScoringEvent {kind, type} (its drive-by needs a vehicle, none in
 * single player) and ObjectScoringEvent {stat} */
void eagl_stats_weapon_event(int player, uint32_t type, int kind);
void eagl_stats_object_event(int player, int stat);

int eagl_stats_score(int no_precision); /* (mode 1): skill + kill points + the bonuses */
int eagl_stats_count(int stat);
int eagl_stats_accuracy(void);          /* hits / attacks x 100, at most 100 */

/* the settings' side: SavePlayerStats (carry 0 the object alone, 1 added to start) into state; and
 * RestorePlayerStats from it */
void eagl_stats_save(uint8_t *state, const uint8_t *start, int carry);
void eagl_stats_restore(const uint8_t *state);
/* (the 16 weapon keys, the rest 0) */
void eagl_stats_block_clear(uint8_t *b);
/* the block added to the profile's cumulative stats (PRF_STATS), each field capped */
void eagl_stats_cumulate(uint8_t *cum, const uint8_t *state);

/* the stats screen's variables (for object 0): SavePlayerStats(carry) into state, its fields as
 * "Player0Stats", the precision bonus and its total stored back, the unlocks the total earns, the block into
 * the profile's cumulative stats. fav_eye: answer (the power kind, 1 when none). Returns the total.
 */
int eagl_stats_screen(uint8_t *state, const uint8_t *start, uint8_t *cum, int fav_eye);
/* "cumulativeStats" from the profile's cumulative stats (LoadVars asks for it) */
void eagl_stats_cumulative_vars(const uint8_t *cum, int difficulty);
void eagl_stats_set_cumulative(const uint8_t *cum); /* the block reads (the profile's) */

/* ---------------------------------------------------------------- the UnlockManager's score side */
/* a level's unlock object: tier its Score (1..4, the goal of the level's mission, resolved at its load: mission / level
 * the level's), returns the score it needs */
int eagl_stats_unlock_goal(int tier, int mission, int level);
/* "g1,g2,g3,g4," of the mission found (UnlockManager +0, -1 none: "0,0,0,0,") */
void eagl_stats_octopus(char *out, int cap);
/* an unlock's state byte (0 locked) becomes 1 (new) when its Level / Mission are this level's and its
 * score is reached; returns 1 when it changed */
int eagl_stats_unlock_earned(uint8_t *state, int flag, int need, int at_level, int at_mission, int level, int mission,
                             int score);

/* the experience rating: 0 .. 4 upgrades by the LevelExperience thresholds, and its name */
int eagl_stats_rating(int total, const char **name);

/* (log / host checks) */
void eagl_stats_describe(void (*log)(const char *line));
void eagl_stats_level_free(void); /* the level's teardown */
#endif
