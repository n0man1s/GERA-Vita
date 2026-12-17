/* The game's side of the Apt UI for the in-game pause menu: CUIManager's pause paths. Platform independent. Original
 * GERA code.
 *
 *  - Opening: the level's AptObject "PauseMenu" (every campaign level has one: FlashFile
 *    pgmain.swf, ScreenType 0) loaded into _level0, the UI state +0x98 = 2 ("pauseMenu" to the movie), the
 *    pausing player +0x330 / +0x334, the game sub-state 2 (the world update is skipped).
 *  - The movie reads extern.<name> (gPlatform "XBOX", the rest, names compared by their CRC-32,
 *    so with case) and sends FSCommand:<cmd> (unloadScreen / unloadFlash, invertY, restartLevel,
 *    setNextLevel, and the table of 95 commands: requestData, loadProfileOptions, setProfileOptions,
 *    playSound, testVibration, garbageCollect, ...).
 *  - Closing: unloadScreen(exitState) unloads the movie (the AptObject's, +0x94 / +0x98 = 0) and
 *    runs the exit state (the names: none 0, preview 1, restartLevel 2, quitLevel 3, loadLevel 4, ...). */
#pragma once
#include <stdint.h>
#include "ui/eagl_apt.h"
#include "game/eagl_profile.h"

enum {
    UI_EXIT_NONE = 0,
    UI_EXIT_PREVIEW = 1,
    UI_EXIT_RESTART = 2,
    UI_EXIT_QUITLEVEL = 3,
    UI_EXIT_LOADLEVEL = 4,
    UI_EXIT_LOADCOOP = 5,
    UI_EXIT_JOIN = 6,
    UI_EXIT_CREATE = 7,
    UI_EXIT_CYCLE = 8,
    UI_EXIT_UNLOADSTATS = 9
};

typedef struct {
    EaglProfile *profile; /* the pausing player's profile (options read and written) */
    int mission, level;   /* the level played */
    int difficulty;       /* the DifficultyTuning set in force */
    const int *tutorial;  /* (extern.inHelicopter) */
    /* the HUD's objective n (1..10): its text key, shown, completed; 0 past the list */
    int (*objective)(void *u, int n, uint32_t *text, int *shown, int *done);
    int (*text_exists)(void *u, uint32_t key);
    void (*sound)(void *u, const char *alias); /* the UI's sound event */
    /* after the movie is gone; next_* from setNextLevel (the level table), -1 none */
    void (*exit_state)(void *u, int state, int next_mission, int next_level);
    void (*options_changed)(void *u); /* setProfileOptions / invertY */
    void (*log)(void *u, const char *s);
    void *u;
    /* ---- the front end (1_99's Shell); NULL where the level has none */
    void (*play_movie)(void *u, const char *path);           /* playMovie: played through, sounds held */
    void (*music)(void *u, int event);                       /* playMusicEvent; -1 stopMusic */
    int (*profile_list)(void *u, char names[][12], int max); /* the saved profiles (LoadSaveMgr's enumeration) */
    int (*profile_read)(void *u, const char *name, EaglProfile *out); /* 0 read */
    int (*profile_write)(void *u, const EaglProfile *p);              /* 0 written */
    void (*profile_new)(void *u, EaglProfile *out);                   /* a new profile's defaults */
    void (*profile_applied)(void *u);                 /* and the rest: the profile now in use */
    const struct EaglUiUnlocks *unlocks;              /* 1_99's unlock objects */
    void (*volumes)(void *u, float sfx, float music); /* the sound / music volumes now */
    /* ---- GERA */
    /* Profile Options' Debug Menu entry (button6, the Save Profile slot) was chosen; NULL: the entry is hidden */
    void (*debug_menu)(void *u);
    void (*graphics_menu)(void *u); /* Profile Options' Vita Options entry (button5, the Stats slot) was chosen */
    /* the movies' on-screen keyboard (a screen's mcKeyBoard) replaced by the system's: text_begin opens it on the
     * keyboard's word (at most max characters; password: hidden; spaces: allowed) and returns 1 when it is up;
     * text_poll then returns 0 while it is up, 1 when done (out: the text), -1 when cancelled. NULL: the movies' own */
    int (*text_begin)(void *u, const char *text, int max, int password, int spaces);
    int (*text_poll)(void *u, char *out, int cap);
} EaglUiGame;

/* The UnlockManager's five lists (+4 maps, +8 skins, +0xc power-ups, +0x10 art packs, +0x14 modifiers; the
 * loaders by the classes MapUnlock, SkinUnlock, PowerUpUnlock,
 * ArtPackUnlock, ModifierUnlock), in the level data's order; the profile keeps a state byte per item (0 locked, 1 new,
 * 2 seen) at +0xf70 / +0xf90 / +0xfb0 / +0xfd0 /. Every level
 * has them (each level's .bpd); an item's Score is a goal tier, resolved at its load for the level's mission.
 */
enum { UNL_MAP, UNL_SKIN, UNL_POWERUP, UNL_ART, UNL_MODIFIER, UNL_KINDS };
/* the profile's state byte of item i of list `kind` (PRF_ARRAYS: the five lists' 32 bytes each, in UNL_ order) */
static inline int eagl_unl_state_off(int kind, int i) {
    return PRF_ARRAYS + 0x20 * kind + i;
}
typedef struct EaglUiUnlocks {
    int n[UNL_KINDS];
    struct {
        char name[40];            /* +0x14: skin / PowerUp / ArtPack */
        int mission, level;       /* a map's UnlockMission (+0x18) / UnlockLevel (+0x14) */
        int need;                 /* +4: the score */
        int eye;                  /* +0x10 EyePowerPercent */
        int at_level, at_mission; /* +8 Level, +0xc Mission: the level whose score earns it */
        int kind;                 /* a modifier's ModifierType (+0x14) */
    } item[UNL_KINDS][32];
} EaglUiUnlocks;

/* the host's Apt callbacks (files, textures, text, trace) completed with the game's (fscommand, extern) */
int eagl_ui_init(const EaglUiGame *g, AptHost *h, const uint8_t *ttf, uint32_t ttf_size);
void eagl_ui_set_game(const EaglUiGame *g); /* (the level's values change: mission, level, ...) */
void eagl_ui_level_free(void);              /* the level's teardown: its movie stopped (the runtime stays) */
int eagl_ui_open_pause(const char *flash_file, int player); /* 0 when the menu is up */
/* the stats screen (the level's PauseMenu AptObject with the UI state 3, "statsSP": snBG + snStaSp) */
int eagl_ui_open_stats(const char *flash_file, int player);
int eagl_ui_open_shell(const char *flash_file, int boot); /* the front end (the AptObject Shell of 1_99) */
int eagl_ui_active(void);                                 /* the menu is loaded (+0x94) */
void eagl_ui_close(void);     /* GERA (debug menu): the movie closed now, as a Resume does */
int eagl_ui_thumbstick(void); /* enableThumbstick (+0x15b4): the sticks move the menus */
/* one frame of the menu: the keys that changed, then the movie's frames for dt; the movie unloaded and the exit
 * state run when it asked for it (after the actions, never inside one) */
void eagl_ui_key(int code, int down);
void eagl_ui_frame(float dt);
