/* GERA's debug menu. Not in the original: a GERA addition for every build, opened
 * from Profile Options' "Debug Menu" entry (the front end and the pause menu's options list). Its text is English and
 * written here (no string tables, nothing to put on the card); it is drawn with the movies' font (FE/FONTS) over
 * whatever is on the screen, and driven by the pad while it is up. This module keeps the menu (items, selection,
 * choices, layout); the host draws its triangles and runs the items. */
#pragma once
#include <stdint.h>

enum {
    /* actions (DBG_LEVEL / DBG_CKPT / DBG_WEAPON: a
     * choice; DBG_CKPT's starts at the host's state) */
    DBG_SCREENSHOT,
    DBG_LEVEL,
    DBG_NEXT_LEVEL,
    DBG_CKPT,
    DBG_WEAPON,
    DBG_UNLOCK, /* every unlock list of the profile in use seen (state 2): the extras, art packs, maps, skins... */
    DBG_GOD,
    DBG_AMMO,
    DBG_EYE,
    DBG_NOAI,
    DBG_FLY,
    DBG_MEMORY, /* switches (60 FPS Mode and the sticks' values are on the Vita Options page) */
#ifdef THIRDPERSON_EXPERIMENT
    /* values: a choice applied as soon as it changes (state: its index). The MP avatar's draw in the player's view
     * (off / body / body + head) */
    DBG_AVATAR,
    DBG_THIRD, /* the experimental Third Person camera (off / on; not saved) */
#endif
    DBG_BACK,
    DBG_NITEMS
};

/* the Vita Options page (Profile Options -> Vita Options): the same panel and keys
 * with its own items, opened with dbg_menu_open_graphics; its host sees these item numbers. 60 FPS Mode at the top
 * (moved from the debug menu), then the graphics switches alphabetically, then the sticks' values (moved from the debug
 * menu, in its order), then the eye powers' button and the rear touch dead zone: a choice applied as soon as it changes
 * (state: its index). The host saves them all. */
enum {
    GFX_FPS60,
    GFX_SHADOWS,
    GFX_DRS,
    GFX_GLOW_HAZE, /* switches */
    GFX_MOVE_DZ,
    GFX_LOOK_DZ,
    GFX_LOOK_CURVE,
    GFX_EYE_BUTTON,
    GFX_REAR_DZ, /* values */
    GFX_BACK,
    GFX_NITEMS
};

/* the host's drawing: the font atlas made a texture once; triangles in screen pixels (960 x 544, y down), each vertex
 * x, y, u, v and an RGBA colour (straight alpha), the texture times the colour */
typedef struct {
    void *u;
    uint32_t (*tex_rgba)(void *u, int w, int h, const uint8_t *rgba);
    void (*draw)(void *u, uint32_t tex, const float *xyuv, const uint8_t *rgba, int nverts);
} DbgMenuGfx;

/* the host's items: whether one can be chosen now (0: greyed and skipped), the choices of DBG_LEVEL / DBG_CKPT /
 * DBG_WEAPON and of the values, a switch's state (DBG_CKPT and the values: the choice it opens on), and the item
 * chosen (cross: an action with its choice, or a switch to flip; a value as soon as it changes; DBG_BACK closes the
 * menu before the host is told); closed (may be NULL): the menu was closed, however */
typedef struct {
    void *u;
    int (*enabled)(void *u, int item);
    int (*nchoices)(void *u, int item);
    const char *(*choice)(void *u, int item, int i);
    int (*state)(void *u, int item);
    void (*run)(void *u, int item, int choice);
    void (*closed)(void *u);
} DbgMenuHost;

int dbg_menu_init(const DbgMenuGfx *g, const uint8_t *ttf, uint32_t ttf_size); /* 0: the font is baked */
void dbg_menu_open(const DbgMenuHost *h);
void dbg_menu_open_graphics(const DbgMenuHost *h); /* the Vita Options page (GFX_* items) */
void dbg_menu_close(void);
int dbg_menu_active(void);
/* one frame of input: the keys held (the host maps the pad: the d-pad and the left stick, cross, circle), seconds */
enum { DBGK_UP = 1, DBGK_DOWN = 2, DBGK_LEFT = 4, DBGK_RIGHT = 8, DBGK_OK = 16, DBGK_BACK = 32 };
void dbg_menu_input(uint32_t keys, float dt);
void dbg_menu_draw(void);
void dbg_menu_status(const char *fmt, ...); /* a line under the items for a few seconds */
/* the memory overlay (DBG_MEMORY): a panel in the top-left corner, a row per pool (its label, used / total in MB and a
 * bar: amber from 75 % used, red from 90 %); drawn whether the menu is up or not */
typedef struct {
    const char *label;
    double used, total;
} DbgMemRow;
void dbg_overlay_draw(const DbgMemRow *rows, int n);
