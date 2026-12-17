/* The in-game HUD (and the HUD object classes, Xbox). Original GERA code.
 *
 * The HUD is data driven: level.viv's gehudimg.hud (texture pages and sprite rectangles) and gehudobj.hud (966
 * object records: sprites, meters, crosshair, fonts, messages, animation keys, links) build a 2D scene graph whose
 * elements read named variables the player publishes (healthPercentage, primaryWeaponClipCount ...). This module is
 * platform independent: it loads the data, runs the objects each step and produces a draw list (quads in the draw
 * manager's order: layer 0 by texture page, layer 1 by texture page, then the text); main.c draws the list. */
#pragma once
#include <stdint.h>
#include "core/viv.h"
#include "core/eagl_bpd.h"

typedef struct {
    int w, h;
    uint8_t *rgba;
} EaglHudImage; /* texture pages (hudP1..3), then font atlases */

/* one quad in screen pixels (corners 0..3: top-left, top-right, bottom-right, bottom-left of the source rect) */
typedef struct {
    int img; /* index into the images */
    float x[4], y[4], u[4], v[4];
    uint32_t argb; /* vertex colour */
    int aref;      /* alpha test: drawn where texel alpha * 255 > aref (the alpha meters) */
} EaglHudQuad;

/* what the HUD reads of the player each step (the AIPlayer vtable calls of the original) */
typedef struct {
    float pos[3], right[3], fwd[3]; /* node, rows 0 / 1 of its matrix */
    float spread;                   /* the larger gun spread (+0x2b0), radians */
    float spread_base;              /* the larger tuning Accuracy (+0x1d0 +0x1c) of the guns held, radians */
    int have_gun;                   /* a right or left gun */
    float draw_distance;            /* PlayerAccuracyDrawDistance */
    /* easy aim on (+0x284: the profile's isAutoAimOn, options +0x3c bit 0, set every
     * controller step through) and not zoomed (+0x541):
     * */
    int hide_crosshair;
    int target;         /* 0 none, 1 an ally, 2 an enemy under the aim (+0x954) */
    int grenade_rounds; /* the grenade weapon's clip + loaded (PRIMARYWEAPONMETER's grenade icons) */
    /* a left weapon that is not the grenade weapon */
    int has_left;
    /* SIMPLEMESSAGE enemy_under_aim: the aimed character's
     * MinibossName (a text key) when its archetype's NPCMutator is 2 or 4; 0 none */
    uint32_t target_name;
    /* EYEFRAME reads: the scope frame (+0x550) and the zoom level (+0x54c);: the eye frame
     * (+0x551), an eye frame just begun (+0x552) and the power's Name CRC (+0x554, -1 none) */
    int scope, scope_level, eye_frame, eye_new;
    uint32_t eye_crc;
} EaglHudPlayer;

/* An InGameMessage object (object +0x24..+0x50): shown through the HUD's message panel when its
 * MessageName arrives, closed by its DeActivateMessageName */
typedef struct {
    uint32_t id;      /* +0x24 CRC of MessageName (the map's key) */
    uint32_t text;    /* +0x28 ToyboxTextKey (a text table key's CRC) */
    uint32_t sound;   /* +0x2c SoundAlias (the talking head's voice) */
    uint32_t icon;    /* +0x30 Icon: 1..4 Goldfinger, Scaramanga, PussyGalore, Informant; 0 none */
    uint32_t style;   /* +0x34 TextBoxStyle: 0 the briefing box, 1 the hint box */
    uint32_t hotkeys; /* +0x38 PAUSE_HotKeys: action bits that dismiss it */
    /* +0x3c Equalizer, +0x3d Scrolling, +0x3e Pause, +0x3f CommRing, +0x40 */
    uint8_t eq, scroll, pause, ring, dismiss;
    float scroll_speed, init_delay, scroll_delay, min_time; /* +0x44 / +0x48 / +0x4c / +0x50 */
    int closing;                                            /* +0x6c: deactivated (closes it once shown) */
} EaglHudIgmDef;

/* what the HUD's panels call out to (the text tables, the sound layer, the game's generator, the controller) */
typedef struct {
    const uint16_t *(*text)(uint32_t key);
    uint32_t (*play)(uint32_t alias);      /* the voice (2D); 0 = not played */
    int (*playing)(uint32_t handle);
    /* the voice's loudest sample since the last call (16-bit scale) */
    float (*peak)(uint32_t handle);
    void (*mix_set)(uint32_t mix, int slot);
    void (*mix_clear)(uint32_t mix, int slot);
    uint32_t (*rand)(void *ctx);
    void *rand_ctx;
    /* action index (18 Accept, 19 Cancel ...) pressed */
    int (*pressed)(int action);
    void (*post)(uint32_t msg); /* a user message to the level */
} EaglHudHost;
void eagl_hud_set_host(const EaglHudHost *h);

typedef void (*EaglHudLog)(const char *line);

/* Loads the HUD from the level archive. mission / level: game +0x288 +0x234 / +0x238 (the "FortKnox" tag for 1_2 and
 * 1_3). sw / sh: the screen in pixels; widescreen: the "Widescreen" tag and the HUD box at 3/4 of the width. 0 on
 * success. */
/* the level's teardown: everything eagl_hud_load and the play made; the statics as at the
 * start-up */
void eagl_hud_free(void);
int eagl_hud_load(const Viv *lv, int mission, int level, float sw, float sh, int widescreen, EaglHudLog log);
int eagl_hud_image_count(void);
const EaglHudImage *eagl_hud_image(int i);

/* variables: the HUD's float, int and string maps (HeadsUpDisplay +0x50 / +0x5c / +0x68). The player binds its
 * fields once; the HUD reads them every step. */
void eagl_hud_bind_float(const char *name, const float *p);
void eagl_hud_bind_int(const char *name, const int *p);
void eagl_hud_bind_str(const char *name, const char *p);

/* the message panel: definitions (kept across eagl_hud_load), their posts, and text keys for
 * the briefing box (objective and hint prompts:, the time is kept but the box shows for 180 steps) */
void eagl_hud_restart(void); /* the level restart: the HUD objects made again */
void eagl_hud_igm_reset(void);
/* 0 for a MessageName already defined: the object is ignored and listens to neither of its messages */
int eagl_hud_igm_define(const EaglHudIgmDef *d);
void eagl_hud_igm_activate(uint32_t id);
void eagl_hud_igm_deactivate(uint32_t id);
void eagl_hud_igm_text(uint32_t key, float secs);
/* the HUD's "Command" message: the object with the id shown / hidden / given a text (the skills' icons:
 * "KillIcon0" with " <image:bullseye>" ..., eagl_stats.c) */
void eagl_hud_command(uint32_t id, int show, int hide, const char *text);
void eagl_hud_command_name(const char *id, int show, int hide, const char *text);
/* the controller image map (HUDIMAGEMAP, from the level's Xbox ControllerConfig objects) and the profile's
 * configuration (0 Precision, the default) */
void eagl_hud_image_map_add(uint32_t action, int config, uint32_t img);
void eagl_hud_set_controller_config(int config);

/* events */
void eagl_hud_damage_hit(const float attacker[3], float damage); /* "DamageHit" */
void eagl_hud_set_player(const EaglHudPlayer *p);
/* the level's HudEyeFrameTweakInfo / HudSniperScopeTweakInfo for EYEFRAME, after eagl_hud_load */
void eagl_hud_frame_tweaks(const Bpd *b);
/* the main screen region's projection y offset in NDC (second value, region +0x14; -0.333 by default): the
 * 0x800 objects (the crosshair) are raised by half of it times the view's height, onto the camera's aim point */
void eagl_hud_set_view_offset(float y);

/* the subtitle of a sound that started (the alias = its text key's CRC; nothing without such a key) */
void eagl_hud_subtitle(uint32_t alias);
void eagl_hud_update(float vb); /* (v-blanks) */
int eagl_hud_render(const EaglHudQuad **out);
/* "the HUD is on" (static data 1, never reset): the frame's HUD render (its subtitles
 * included), the "OnATopOfEveryThing" objects' passes (none in the data) and the CSA box's driver
 * need it. Cleared by the player's 0x1000 lock and an AnimatedCameraMech without LetterBox
 * set by lifting the lock; an AttachCameraComponent's attach sets it to its LetterBox,
 * its detach and the camera's end restore it. */
int eagl_hud_on(void);
void eagl_hud_set_on(int on);
/* the letterbox on (HUD group 0 hidden; target +0x8e4 = 1) or off (target 0);
 * the bars slide by 0.03 a v-blank */
void eagl_hud_letterbox(int on);
/* a font by its path (FONT's: "<path>.xfn" from the level; its atlas becomes an image), -1 if missing */
int eagl_hud_font_load(const Viv *lv, const char *path);
/* one string's glyph quads (the font driver's draw) at pen (x, y) in screen pixels, glyphs scaled sx / sy,
 * the colour R G B A; replaces the quads eagl_hud_render returned */
/* + the draw manager's flush */
int eagl_hud_text_quads(int font, const uint16_t *s, float x, float y, float sx, float sy, const uint8_t rgba[4],
                        const EaglHudQuad **out);
void eagl_hud_describe(EaglHudLog log); /* the live objects (diagnostics) */
/* the profile's subtitle option (profile +0x3c bit 0): the HUD subtitles of the script sounds */
void eagl_hud_set_subtitle_option(int on);

/* CSABOX: ShowCSABox each step with the prompt (text; icon 0 = the text box, else a weapon icon's CRC;
 * buttons 1 ActionL, 2 ActionR, 4 Action), HideCSABox otherwise; the _key form looks the text up */
void eagl_hud_csa_show(const uint16_t *text, uint32_t icon, uint32_t flags);
void eagl_hud_csa_show_key(uint32_t key, uint32_t icon, uint32_t flags);
void eagl_hud_csa_hide(void);
const uint16_t *eagl_hud_text(uint32_t key);
