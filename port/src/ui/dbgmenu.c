/* GERA's debug menu: the menu itself (see dbgmenu.h). Original GERA code. */
#include "ui/dbgmenu.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#include "../../third_party/stb/stb_truetype.h"
#pragma GCC diagnostic pop

/* ---------------------------------------------------------------- the font: printable ASCII baked once at FONT_PX, a
 * white block under the glyphs for the panel's shapes */
#define FONT_PX 32.0f
#define ATLAS_W 512
#define ATLAS_H 256 /* the glyphs; WHITE_H more rows hold the white block */
#define WHITE_H 4
static stbtt_bakedchar g_cd[95];
static uint32_t g_tex;
static int g_font_ok;
static DbgMenuGfx g_gfx;

int dbg_menu_init(const DbgMenuGfx *g, const uint8_t *ttf, uint32_t ttf_size) {
    g_gfx = *g;
    if (!ttf || !ttf_size) return -1;
    const int h = ATLAS_H + WHITE_H;
    uint8_t *a = calloc(ATLAS_W * ATLAS_H, 1), *rgba = malloc(ATLAS_W * h * 4);
    if (!a || !rgba) {
        free(a);
        free(rgba);
        return -1;
    }
    int r = stbtt_BakeFontBitmap(ttf, 0, FONT_PX, a, ATLAS_W, ATLAS_H, 32, 95, g_cd);
    for (int i = 0; i < ATLAS_W * h; i++) {
        uint8_t v = i < ATLAS_W * ATLAS_H ? a[i] : 255;
        rgba[4 * i] = rgba[4 * i + 1] = rgba[4 * i + 2] = 255;
        rgba[4 * i + 3] = v;
    }
    free(a);
    if (r != 0) g_tex = g_gfx.tex_rgba(g_gfx.u, ATLAS_W, h, rgba); /* (r <= 0: not every glyph fitted) */
    free(rgba);
    g_font_ok = r > 0 && g_tex;
    return g_font_ok ? 0 : -1;
}

/* ---------------------------------------------------------------- the triangles of one frame */
#define MAXV 6 * 1024
static float g_xyuv[MAXV * 4];
static uint8_t g_rgba[MAXV * 4];
static int g_nv;
typedef struct {
    uint8_t r, g, b, a;
} Col;
static void push_vertex(float x, float y, float u, float v, Col c) {
    if (g_nv >= MAXV) return;
    float *p = &g_xyuv[4 * g_nv];
    p[0] = x;
    p[1] = y;
    p[2] = u;
    p[3] = v;
    uint8_t *q = &g_rgba[4 * g_nv];
    q[0] = c.r;
    q[1] = c.g;
    q[2] = c.b;
    q[3] = c.a;
    g_nv++;
}
static void quad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, Col c) {
    push_vertex(x0, y0, u0, v0, c);
    push_vertex(x1, y0, u1, v0, c);
    push_vertex(x1, y1, u1, v1, c);
    push_vertex(x0, y0, u0, v0, c);
    push_vertex(x1, y1, u1, v1, c);
    push_vertex(x0, y1, u0, v1, c);
}
static void rect(float x0, float y0, float x1, float y1, Col c) { /* the white block's middle */
    const float u = (ATLAS_W - 2) / (float)ATLAS_W, v = (ATLAS_H + WHITE_H / 2) / (float)(ATLAS_H + WHITE_H);
    quad(x0, y0, x1, y1, u, v, u, v, c);
}
static float text_w(const char *s, float px) {
    float w = 0;
    for (; *s; s++)
        if (*s >= 32 && *s < 127) w += g_cd[*s - 32].xadvance;
    return w * px / FONT_PX;
}
/* the text with its baseline at y; align 0 left of x, 1 centred on x, 2 right of x */
static void text(const char *s, float x, float y, float px, int align, Col c) {
    float k = px / FONT_PX;
    if (align) x -= text_w(s, px) * (align == 1 ? 0.5f : 1.0f);
    float cx = 0, cy = 0;
    const float ih = 1.0f / (float)(ATLAS_H + WHITE_H);
    for (; *s; s++) {
        if (*s < 32 || *s >= 127) continue;
        stbtt_aligned_quad q;
        stbtt_GetBakedQuad(g_cd, ATLAS_W, ATLAS_H, *s - 32, &cx, &cy, &q, 1);
        /* (the atlas is ATLAS_H + WHITE_H high: the v from the bake's ATLAS_H rescaled) */
        quad(x + q.x0 * k, y + q.y0 * k, x + q.x1 * k, y + q.y1 * k, q.s0, q.t0 * ATLAS_H * ih, q.s1,
             q.t1 * ATLAS_H * ih, c);
    }
}

/* ---------------------------------------------------------------- the menu */
static const char *const LABEL[DBG_NITEMS] = { "Take Screenshot",
                                               "Jump to Level",
                                               "Jump to Next Level",
                                               "Jump to Checkpoint",
                                               "Spawn Weapon",
                                               "Unlock All Extras",
                                               "God Mode",
                                               "Infinite Reserve Ammo",
                                               "Infinite Eye Powers",
                                               "Stop Enemy AI",
                                               "Fly Camera",
                                               "Memory Overlay",
#ifdef THIRDPERSON_EXPERIMENT
                                               "MP Avatar",
                                               "Third Person Camera",
#endif
                                               "Back" };
/* the Vita Options page: switches, then the sticks' values, the eye powers' button and the rear touch dead zone
 * (dbgmenu.h) */
static const char *const GLABEL[GFX_NITEMS] = { "60 FPS Mode",
                                                "Character Shadows",
                                                "Dynamic Resolution",
                                                "Glow / Heat Haze Effects",
                                                "Move Stick Dead Zone",
                                                "Look Stick Dead Zone",
                                                "Look Curve",
                                                "Eye Power Button",
                                                "Rear Touch Dead Zone",
                                                "Back" };
static const char *const GHELP[GFX_NITEMS] = { "Experimental: up to 60 fps. Best with Dynamic Resolution on",
                                               "The shadows the characters cast on the floor and walls",
                                               "Lowers the 3D resolution in heavy scenes to hold the frame rate",
                                               "Light bloom and heat distortion (off: faster in effect-heavy scenes)",
                                               "How far the move stick tilts before the player moves",
                                               "How far the look stick tilts before the view turns",
                                               "Higher: finer aim near the centre, the same top turn speed",
                                               "What switches the selected eye power on and off",
                                               "Rear touches this close to the panel's edges are ignored",
                                               "" };

static struct {
    int on, page; /* page: 0 the debug menu, 1 Vita Options */
    DbgMenuHost h;
    int sel, choice[2][DBG_NITEMS], keep[2]; /* (choice and keep per page) */
    uint32_t prev; /* the keys held last frame (all at the open: nothing new yet) */
    /* a held direction repeats */
    int rep_key;
    float rep_t;
    char status[96];
    float status_t;
} M;

static int nitems(void) {
    return M.page ? GFX_NITEMS : DBG_NITEMS;
}
static int back_item(void) {
    return M.page ? GFX_BACK : DBG_BACK;
}
_Static_assert((int)GFX_NITEMS <= (int)DBG_NITEMS, "M.choice holds a page's items");
static int is_switch(int i) {
    return M.page ? i <= GFX_GLOW_HAZE : i >= DBG_GOD && i <= DBG_MEMORY;
}
static int is_value(int i) {
#ifdef THIRDPERSON_EXPERIMENT
    return M.page ? i >= GFX_MOVE_DZ && i <= GFX_REAR_DZ : i >= DBG_AVATAR && i <= DBG_THIRD;
#else
    return M.page && i >= GFX_MOVE_DZ && i <= GFX_REAR_DZ; /* (the debug menu has none) */
#endif
}
static int has_choices(int i) {
    return is_value(i) || (!M.page && (i == DBG_LEVEL || i == DBG_CKPT || i == DBG_WEAPON));
}
static int enabled(int i) {
    return i == back_item() || !M.h.enabled || M.h.enabled(M.h.u, i);
}
static int nchoices(int i) {
    return has_choices(i) && M.h.nchoices ? M.h.nchoices(M.h.u, i) : 0;
}

static void open_page(const DbgMenuHost *h, int page) {
    if (M.on) M.keep[M.page] = M.sel;
    int keep = M.keep[page]; /* (the page's last selection, while it can be chosen) */
    M.page = page;
    M.h = *h;
    M.on = 1;
    M.prev = ~0u;
    M.rep_key = 0;
    M.status[0] = 0;
    M.status_t = 0;
    M.sel = keep >= 0 && keep < nitems() && enabled(keep) ? keep : 0;
    while (!enabled(M.sel)) M.sel = (M.sel + 1) % nitems();
    int *ch = M.choice[page];
    for (int i = 0; i < nitems(); i++) {
        int n = nchoices(i);
        if (ch[i] >= n) ch[i] = 0;
        /* (the value in use; the
         * checkpoint after the last one) */
        if ((is_value(i) || (!page && i == DBG_CKPT)) && M.h.state) ch[i] = M.h.state(M.h.u, i);
    }
}
void dbg_menu_open(const DbgMenuHost *h) {
    open_page(h, 0);
}
void dbg_menu_open_graphics(const DbgMenuHost *h) {
    open_page(h, 1);
}
static void shut(void) {
    M.keep[M.page] = M.sel;
    M.on = 0;
    if (M.h.closed) M.h.closed(M.h.u);
}
void dbg_menu_close(void) {
    if (M.on) shut();
}
int dbg_menu_active(void) {
    return M.on;
}
void dbg_menu_status(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(M.status, sizeof M.status, fmt, ap);
    va_end(ap);
    M.status_t = 4.0f;
}

static void move(int d) { /* the next item that can be chosen */
    const int n = nitems();
    for (int k = 0; k < n; k++) {
        M.sel = (M.sel + d + n) % n;
        if (enabled(M.sel)) return;
    }
}
void dbg_menu_input(uint32_t keys, float dt) {
    if (!M.on) return;
    if (M.status_t > 0) M.status_t -= dt;
    uint32_t pressed = keys & ~M.prev;
    M.prev = keys;
    /* the directions: on the press, then every 0.1 s after 0.4 s held */
    const uint32_t DIRS = DBGK_UP | DBGK_DOWN | DBGK_LEFT | DBGK_RIGHT;
    uint32_t dir = 0;
    if (pressed & DIRS) {
        dir = pressed & DIRS;
        M.rep_key = (int)dir;
        M.rep_t = 0.4f;
    } else if (M.rep_key && (keys & (uint32_t)M.rep_key) == (uint32_t)M.rep_key) {
        if ((M.rep_t -= dt) <= 0) {
            dir = (uint32_t)M.rep_key;
            M.rep_t = 0.1f;
        }
    } else
        M.rep_key = 0;
    if (dir & DBGK_UP) move(-1);
    if (dir & DBGK_DOWN) move(1);
    int n = nchoices(M.sel), *ch = M.choice[M.page];
    if (n > 0 && (dir & DBGK_LEFT)) ch[M.sel] = (ch[M.sel] + n - 1) % n;
    if (n > 0 && (dir & DBGK_RIGHT)) ch[M.sel] = (ch[M.sel] + 1) % n;
    if (n > 0 && (dir & (DBGK_LEFT | DBGK_RIGHT)) && is_value(M.sel) && enabled(M.sel) && M.h.run)
        M.h.run(M.h.u, M.sel, ch[M.sel]); /* (a value applies at once) */
    if (pressed & DBGK_BACK) {
        shut();
        return;
    }
    if (!(pressed & DBGK_OK) || !enabled(M.sel)) return;
    if (M.sel == back_item()) {
        shut();
        return;
    }
    if (has_choices(M.sel) && n <= 0) return;
    if (M.h.run) M.h.run(M.h.u, M.sel, ch[M.sel]);
}

/* ---------------------------------------------------------------- drawing: a dark panel in the middle of the screen,
 * the menus' gold and amber, the selection on an amber bar */
#define PX0 220.0f
#define PX1 740.0f
/* a row's height (the debug menu's 14 items: 82 + 14 x 25 + 70 = 502 of 544 lines, room for a 15th) and its text's
 * baseline below the row's top, centred on the selection bar (ROW - 2 high) */
#define ROW          25.0f
#define ROW_BASELINE (ROW * 0.5f + 7.5f)
void dbg_menu_draw(void) {
    if (!M.on || !g_font_ok) return;
    static const Col DIM = { 0, 0, 0, 120 }, PANEL = { 10, 10, 12, 240 }, EDGE = { 200, 140, 40, 255 },
                     BAR = { 240, 160, 40, 60 }, TITLE = { 245, 190, 70, 255 }, ITEM = { 205, 165, 95, 255 },
                     SEL = { 255, 210, 90, 255 }, OFF = { 140, 130, 120, 110 }, ON = { 255, 210, 90, 255 },
                     HELP = { 170, 160, 150, 255 }, STATUS = { 255, 235, 180, 255 };
    g_nv = 0;
    /* the panel centred on the 544-line screen (its height: ROW's note; the Vita Options page's rows are the same
     * size) */
    const int n = nitems(), back = back_item();
    const float height = 82.0f + n * ROW + 70.0f, top = (544.0f - height) * 0.5f, items_y = top + 82.0f,
                bottom = top + height;
    rect(0, 0, 960.0f, 544.0f, DIM); /* (what is under the menu stays in sight, dimmed) */
    rect(PX0, top, PX1, bottom, PANEL);
    rect(PX0, top, PX1, top + 2, EDGE);
    rect(PX0, bottom - 2, PX1, bottom, EDGE);
    rect(PX0, top, PX0 + 2, bottom, EDGE);
    rect(PX1 - 2, top, PX1, bottom, EDGE);
    text(M.page ? "VITA OPTIONS" : "DEBUG MENU", 480.0f, top + 42.0f, 30.0f, 1, TITLE);
    rect(PX0 + 24, top + 58.0f, PX1 - 24, top + 60.0f, EDGE);
    for (int i = 0; i < n; i++) {
        float y = items_y + i * ROW, base = y + ROW_BASELINE; /* the row's top, its text's baseline */
        int en = enabled(i), sel = i == M.sel;
        if (sel) rect(PX0 + 12, y, PX1 - 12, y + ROW - 2, BAR);
        Col c = !en ? OFF : sel ? SEL : ITEM;
        text(M.page ? GLABEL[i] : LABEL[i], i == back ? 480.0f : PX0 + 30.0f, base, 20.0f, i == back ? 1 : 0, c);
        if (i == back) continue;
        char v[64] = "";
        if (is_switch(i))
            snprintf(v, sizeof v, "%s", M.h.state && M.h.state(M.h.u, i) ? "On" : "Off");
        else if (has_choices(i)) {
            int n = nchoices(i);
            const char *ch = n > 0 && M.h.choice ? M.h.choice(M.h.u, i, M.choice[M.page][i]) : "(none)";
            snprintf(v, sizeof v, sel && n > 1 && en ? "< %s >" : "%s", ch ? ch : "?");
        }
        if (v[0]) text(v, PX1 - 30.0f, base, 20.0f, 2, !en ? OFF : is_switch(i) && M.h.state(M.h.u, i) ? ON : c);
    }
    if (M.status_t > 0 && M.status[0])
        text(M.status, 480.0f, bottom - 38.0f, 18.0f, 1, STATUS);
    else if (M.page) {
        if (GHELP[M.sel][0]) text(GHELP[M.sel], 480.0f, bottom - 38.0f, 16.0f, 1, HELP);
    } else if (is_value(M.sel))
        text("Applies at once; resets when the game restarts", 480.0f, bottom - 38.0f, 16.0f, 1, HELP);
    else if (M.sel == DBG_FLY)
        text("Left stick: move    Right stick: look    L / R: down / up", 480.0f, bottom - 38.0f, 16.0f, 1, HELP);
    else if (M.sel == DBG_EYE)
        text("The eye powers' energy is never used up (the powers you have)", 480.0f, bottom - 38.0f, 16.0f, 1, HELP);
    else if (M.sel == DBG_CKPT)
        text("Loads the save point's area; the level's script in between is skipped", 480.0f, bottom - 38.0f, 16.0f, 1,
             HELP);
    else if (M.sel == DBG_UNLOCK)
        text("Art packs, maps, skins, power-ups, modifiers; saved to the profile", 480.0f, bottom - 38.0f, 16.0f, 1,
             HELP);
    else if (M.sel == DBG_MEMORY)
        text("Main RAM heap and vitaGL's pools, used / total (twice a second)", 480.0f, bottom - 38.0f, 16.0f, 1, HELP);
    text(M.page ? "Up / Down: select    Left / Right: change    Cross: switch    Circle: back"
                : "Up / Down: select    Left / Right: change    Cross: OK    Circle: back",
         480.0f, bottom - 14.0f, 16.0f, 1, HELP);
    if (g_nv) g_gfx.draw(g_gfx.u, g_tex, g_xyuv, g_rgba, g_nv);
}

/* ---------------------------------------------------------------- the memory overlay */
void dbg_overlay_draw(const DbgMemRow *rows, int n) {
    if (!g_font_ok || n <= 0) return;
    static const Col PANEL = { 10, 10, 12, 200 }, EDGE = { 200, 140, 40, 255 }, LBL = { 205, 165, 95, 255 },
                     VAL = { 255, 235, 180, 255 }, TRACK = { 255, 255, 255, 40 }, OK = { 110, 200, 90, 255 },
                     WARN = { 240, 170, 40, 255 }, BAD = { 230, 70, 50, 255 };
    const float x0 = 12.0f, x1 = 372.0f, y0 = 12.0f, RH = 30.0f;
    g_nv = 0;
    float y1 = y0 + 12.0f + RH * (float)n;
    rect(x0, y0, x1, y1, PANEL);
    rect(x0, y0, x1, y0 + 1, EDGE);
    rect(x0, y1 - 1, x1, y1, EDGE);
    rect(x0, y0, x0 + 1, y1, EDGE);
    rect(x1 - 1, y0, x1, y1, EDGE);
    for (int i = 0; i < n; i++) {
        float y = y0 + 8.0f + RH * (float)i;
        double tot = rows[i].total, used = rows[i].used;
        double f = tot > 0 ? used / tot : 0;
        if (f < 0) f = 0;
        if (f > 1) f = 1;
        char v[64];
        snprintf(v, sizeof v, "%.1f / %.1f MB (%.0f%%)", used / 1048576.0, tot / 1048576.0, f * 100.0);
        text(rows[i].label, x0 + 10.0f, y + 14.0f, 16.0f, 0, LBL);
        text(v, x1 - 10.0f, y + 14.0f, 16.0f, 2, VAL);
        rect(x0 + 10.0f, y + 19.0f, x1 - 10.0f, y + 24.0f, TRACK);
        rect(x0 + 10.0f, y + 19.0f, x0 + 10.0f + (float)f * (x1 - x0 - 20.0f), y + 24.0f,
             f >= 0.9    ? BAD
             : f >= 0.75 ? WARN
                         : OK);
    }
    if (g_nv) g_gfx.draw(g_gfx.u, g_tex, g_xyuv, g_rgba, g_nv);
}
