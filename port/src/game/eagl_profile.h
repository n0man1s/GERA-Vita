/* The player profile (SPlayerProfile, 0x1038 bytes) and its save data, ported from the original game. Original GERA
 * code.
 *
 *  - The game keeps its settings in SCoreGameSettings (0x6630 bytes at *, a block the loader reserves across
 *    the executable's restarts): the profiles at +4 + i x 0x1038 (four players and a spare at +0x40e4), each player's
 *    profile slot at +0x6314 + player, the game state at +0x511c (0xcb4 bytes) ... The profile of player p is
 *    settings + 4 + slot x 0x1038. GERA keeps player 0's profile only.
 *  - It is written whole to the memory card: the 0x1038 bytes, the CRC-32 of the first 0x1037 of
 *    them (the standard table, init ~0, final ~; its loop never reaches the last byte) and the version 412
 *    (atoi("412")): the 0x1040-byte file "DATA" of an Xbox save game named after the profile
 *    . A load takes it only when both match, then sets the device.
 *    GERA: ux0:data/GERA/SAVE/<name>/DATA, the same bytes.
 *
 * Offsets below are from the profile (pointer; the settings record is 4 bytes earlier). */
#ifndef EAGL_PROFILE_H
#define EAGL_PROFILE_H
#include <stdint.h>

#define EAGL_PROFILE_SIZE    0x1038
#define EAGL_PROFILE_VERSION 412   /* atoi("412") */
#define EAGL_PROFILE_NODEV   0xbad /* +0xc: no device (never saved: SaveAllActiveProfiles skips it) */

enum {
    PRF_NAME = 0x000,   /* char[8] + 0 (strncpy 8; also clears +8 and +0xc..+0xf) */
    PRF_DEVICE = 0x00c, /* u32: the memory unit, 0xbad none ("slot") */
    /* u8 buttonConfig: 0..7 the built-in configurations, >= 8 the custom ones below */
    PRF_BUTTONS = 0x010,
    PRF_SFXVOL = 0x014,   /* f32 soundFXVolume 0..1 (0.8) */
    PRF_MUSICVOL = 0x018, /* f32 musicVolume (0.8; GERA 0.75) */
    PRF_CINEVOL = 0x01c,  /* f32 cinematicVolume (0.8) -> the movies' volume ((int)(v x 127) / 127) */
    PRF_SPEAKERS = 0x020, /* u8: 0 / 1 / 2 (from XGetAudioFlags: stereo 0, surround 1, mono 2) */
    PRF_OPTIONS = 0x024,  /* the six option dwords the controller copies, below */
    /* f32 (0.3): the look sticks' response exponent 3 - 2 x max(v, 0.01); no UI name */
    PRF_CURVE = 0x024,
    PRF_GAIN = 0x028,  /* f32 (0.5): the look sticks' gain; no UI name */
    PRF_YSENS = 0x02c, /* f32 ySensitivity (1.0): the look's up / down (arg 4) */
    PRF_XSENS = 0x030, /* f32 xSensitivity (1.0): the turn (arg 5) */
    PRF_OPT10 = 0x034, /* u32 (0): no reader found */
    /* u8: bit 0 isAutoAimOn (player +0x284), bit 1 isAutoLevelOn (+0x285) */
    PRF_AIMBITS = 0x038,
    PRF_INVERT = 0x039,  /* u8 isYAxisInverted (negates the look's up / down) */
    PRF_VIBRATE = 0x03a, /* u8 isVibrationOn (1) */
    /* u32: bit 0 subtitles, bit 1 wideScreen, bits 9..11 the difficulty,
     * 12..17 highestLevel, 18..23 currentLevel; default 0x240 | subtitles */
    PRF_FLAGS = 0x03c,
    PRF_CUSTOM = 0x040,  /* 2 x 0x1e bytes: the custom button configurations 8 / 9 (15 u16 codes each) */
    PRF_MISSION = 0x07c, /* u8 (1): the selected mission */
    PRF_LEVEL = 0x07d,   /* u8 (1): the selected level */
    /* 0xcb4: a game-state block (type, as settings +0x511c); only its stats are used */
    PRF_STATE = 0x080,
    PRF_LVSTATS = 0x0c8, /* = PRF_STATE + 0x48: the stats at the start of the furthest level */
    PRF_STATS = 0xd34,   /* 0x1d8: the cumulative stats (type; "cumulativeStats") */
    /* 25 x {u16 flags, u16 score}: flags bits 0..2 mission, 3..9 level, 10..11 the best
     * difficulty completed, 12 completed; score the best */
    PRF_RECORDS = 0xf0c,
    PRF_ARRAYS = 0xf70,     /* 5 x 32 bytes: the unlock screens' */
    PRF_UNLOCKED = 0x1014,  /* u32: single-player unlocks */
    PRF_ENABLED = 0x1018,   /* u32: the unlocks switched on -> the cheats */
    PRF_MPMISSION = 0x101c, /* u8 (2) / +0x101d (1): the multiplayer selection; +0x1020 its unlocks, +0x1036 (0xf) */
};
#define EAGL_PROFILE_NREC 25

typedef struct {
    uint8_t b[EAGL_PROFILE_SIZE];
} EaglProfile;

/* CRC-32 of the first n - 1 bytes (as the original's loop); 0 for NULL */
uint32_t eagl_profile_crc(const uint8_t *p, uint32_t n);

/* A new profile: (the constructor: the game state, the stats, the records, the unlock
 * arrays) then part for one profile (the custom configurations, "DEFAULT", the first record cleared and
 * records for the single-player levels of the table that game.cfg has), and subtitle
 * option (on only for the multi-language SKU in languages 3, 6, 7). level_exists(ctx, "1_N") is game.cfg's
 * section test. Memory the constructors do not touch is 0. */
void eagl_profile_defaults(EaglProfile *p, int subtitles, int (*level_exists)(void *ctx, const char *section),
                           void *ctx);

/* the file: 0x1040 bytes; load returns 0 and fills p only if the CRC and the version match */
int eagl_profile_write(const EaglProfile *p, const char *path);
int eagl_profile_read(EaglProfile *p, const char *path);

/* fields */
float eagl_profile_f(const EaglProfile *p, int off);
void eagl_profile_set_f(EaglProfile *p, int off, float v);
uint32_t eagl_profile_u32(const EaglProfile *p, int off);
int eagl_profile_difficulty(const EaglProfile *p); /* flags >> 9 & 7 */
int eagl_profile_highest(const EaglProfile *p);    /* flags >> 12 & 0x3f */
int eagl_profile_current(const EaglProfile *p);    /* flags >> 18 & 0x3f */
int eagl_profile_subtitles(const EaglProfile *p);  /* flags bit 0 */
/* the record of (mission, level), -1 none */
int eagl_profile_record(const EaglProfile *p, int mission, int level);
/* SetPlayerControlType: +0x10 = 0 / 2 and the aim bits cleared / set (both, 3), then the original rebinds.
 * keep: the +0x38 bits left as they are (GERA: 3, both: easy aim on, the auto level
 * off by default) */
void eagl_profile_set_control_type(EaglProfile *p, int classic, int keep);
/* SetPlayerInvertFlag: +0x39 */
void eagl_profile_set_invert(EaglProfile *p, int inverted);

/* ---- the difficulty. 0 Easy, 1 Normal ("Medium" in DifficultyTuning), 2 Hard,
 * 3 One Life Mode ("Legendary" in DifficultyTuning); a new profile has 1 (flags 0x240). */
/* setDifficultyLevel's profile part (the front end's pgDifSe): switching into 3 from another puts
 * currentLevel back to 1_99's record (<< 18); then the bits. The caller
 * also makes it the DifficultyTuning set in force. d is the argument's atol & 0xff. */
void eagl_profile_set_difficulty(EaglProfile *p, int d);
/* oneLifeModeOn (the profile info: pgDifSe greys One Life Mode unless 1; currentLevel past 1_11's
 * record reads "1_3" when 1): cheat (the cheat list's entry 1 on; GERA has no cheats yet, 0), else over the
 * 25 records, every campaign one (mission 1, level not 4 / 99) must pass:
 *  - EAGL_OLM_ORIGINAL: its best difficulty (bits 10..11) >= 2, i.e. finished on Hard or One Life Mode;
 *  - EAGL_OLM_GERA (a deliberate departure): completed (bit 12) on
 *    any difficulty, i.e. the whole campaign finished once. */
enum { EAGL_OLM_ORIGINAL = 0, EAGL_OLM_GERA = 1 };
int eagl_profile_one_life(const EaglProfile *p, int cheat, int rule);
/* DeadState's end with the difficulty 3: currentLevel cleared (flags & 0xff03ffff: 1_99's
 * record 0, the next Campaign starts at 1_3). The rest of that path is the game's (main.c: next level 1_99, the save
 * point 0, the Quit bit). */
void eagl_profile_one_life_death(EaglProfile *p);

/* The level's end with success (the game-state bit 16; the game's +4 bit 0 clear), for the single player:
 *  - with show_stats (the stats screen, game state 3): (highestLevel up to this level's record,
 *    at most the record of 1_11; *progressed), (currentLevel = this level)
 *    (completed), (the best score), (the best difficulty); progressed: the state's stats into +0xc8;
 *  -: completed, the score and the difficulty again;
 *  - (SaveAllActiveProfiles): if highestLevel is below this level, the level-start stats into +0xc8 and
 *    the profile is written when show_stats or that happened, autosave is on and it has a device.
 * score: the stats tracker's total; stats: the stats object to copy (0x1d8 bytes; NULL: a cleared one).
 * Returns 1 when the original writes the profile to its device. */
int eagl_profile_level_end(EaglProfile *p, int mission, int level, int show_stats, int score, const uint8_t *stats,
                           int autosave, int *progressed);

/* ---- the controller's sticks (analog actions, the default action table) */
/* one signed analog action: raw = the pad byte - 0x80 (-128..127); dz the action's dead zone (0x26 move, 0x23 look);
 * the dead zone rescaled (1), clamped to +-127; curve (flag 8, the look actions 0xe / 0xf) with the
 * profile's PRF_CURVE / PRF_GAIN: pow(|x| / 127, 3 - 2a) x (a^2 / 2 + 0.8725) x s x 127, truncated (0) */
int eagl_profile_axis(const EaglProfile *p, int raw, int dz, int curve);
/* on the look (pitch, turn) after the invert: with both non-zero, both x 2 atan(max / min) (>= pi / 2: a
 * diagonal look is faster), clamped to 0..1 */
void eagl_profile_look_shape(float *pitch, float *turn);
/* / custom: the stick codes of the actions 0xc (forward), 0xf (look), 0xe (turn), 0xd (strafe) for the
 * profile's configuration: 0x10 right X, 0x11 right Y, 0x12 left X, 0x13 left Y */
void eagl_profile_sticks(const EaglProfile *p, int code[4]);
/* GERA: the stick-click layouts (Precision V2 1, Lefty Precision V2 4: the eye and melee on the thumbstick clicks,
 * which the Vita does not have) are off: they read as their base layouts (0 / 3, the same sticks) */
int eagl_profile_layout(int cfg);

/* ---- GERA's sticks (a deliberate departure, replacing per-axis dead zones and
 * response curve, and diagonal boost): a radial dead zone per stick sized for the Vita's small sticks, a
 * gentler look curve on the stick's deflection, and the move vector at most 1 long (no faster diagonals) */
typedef struct {
    float move_dz, look_dz; /* the radial dead zones (fractions of full deflection) */
    float outer;            /* the deflection that counts as full (the Vita's sticks rarely reach 1.0 all round) */
    /* the look: full x d^expo of the deflection d past the dead zone (full: the original's
     * 116 / 127 at full tilt, so the top rates are unchanged) */
    float expo, full;
} EaglStickTune;
extern EaglStickTune eagl_stick_tune;
/* one stick (x right, y up, -128..127) -> its deflection past the dead zone, rescaled to 0..1 along its direction */
void eagl_stick_radial(int x, int y, float dz, float outer, float out[2]);
float eagl_stick_look_curve(float d); /* 0..1 -> 0..full */
/* the four actions from the two sticks (pad bytes - 0x80, the Vita's: rx, ry up, lx, ly up) through the profile's
 * layout: out {0xc forward, 0xf look (up / down), 0xe turn, 0xd strafe}; the look actions curved (on the whole stick
 * when both of its axes look, else per axis), the move (strafe, forward) clamped to length 1 */
void eagl_sticks_actions(const EaglProfile *p, const int stick[4], float out[4]);

/* the player's auto level (the player update): while +0x285 (isAutoLevelOn) and not zoomed: the timer is
 * reset to AutoLevelDelayInTicks while the move sticks rest or the look sticks are used, otherwise counts down by the
 * step; at 0 the pitch moves to 0 by AutoLevelRateInRadians (no overshoot). Returns the pitch change (radians) for
 * . */
typedef struct {
    float timer;
} EaglAutoLevel;
float eagl_profile_auto_level(EaglAutoLevel *a, int on, int zoomed, const float move[2], const float look[2],
                              float pitch, float delay, float rate, float step);
#endif
