/* EA Apt, the original's Flash-derived UI player, as GERA runs it
 * for the in-game pause menu: the movies (DATA/SHARED/UI/FE/<name>.big: <name>.apt / .const, the shapes' EAGL models
 * <name>.o, the bitmaps <name>.xsh), their timelines, the ActionScript interpreter, text fields with the menu's
 * TrueType font (FE/FONTS/eurostib.ttf, FE/fonts.txt) and a draw list for the renderer. Platform independent.
 * Original GERA code. */
#pragma once
#include <stdint.h>
#include "render/eagl_shpx.h"

typedef struct {
    /* a file under DATA/SHARED/UI/FE (e.g. "pgmain.big", "scr/snPause.big"): malloc'd data, 0 on success */
    int (*read)(void *u, const char *path, uint8_t **data, uint32_t *size);
    /* an .xsh image as a texture; returns a handle > 0 (0 = failed) */
    int (*tex_image)(void *u, const ShpxImage *img);
    /* an RGBA8 texture, created (handle 0) or replaced; returns the handle */
    int (*tex_rgba)(void *u, int handle, int w, int h, const uint8_t *rgba);
    void (*tex_free)(void *u, int handle);
    /* GetURL "FSCommand:<cmd>" with its argument */
    void (*fscommand)(void *u, const char *cmd, const char *arg);
    /* extern.<name>: the value as a string, NULL / "" for none */
    const char *(*extern_get)(void *u, const char *name, char *buf, int cap);
    /* a text key ("PAUSE" for "$PAUSE") as UTF-8, NULL when the string tables have none */
    const char *(*localize)(void *u, const char *key, char *buf, int cap);
    void (*trace)(void *u, const char *s);
    /* LoadVars.load(url): "name=value&..." into buf, NULL when there is nothing by that name */
    const char *(*loadvars)(void *u, const char *url, char *buf, int cap);
    /* UI sound: "playSound" goes through fscommand; nothing else */
    void *u;
} AptHost;

int apt_open(const AptHost *h, const uint8_t *ttf, uint32_t ttf_size); /* once; keeps h and the font data */
int apt_start(const char *swf); /* a session: loads the movie into _level0 ("_level0") */
void apt_stop(void);            /* the session ends: everything freed (the AptObject's) */
int apt_active(void);
/* a controller key (pgmain's KEYCODE table, the XBOX set: 37..40 the pad's arrows, 300 Back, 301 Start, 302 A, 303 B,
 * 304 Y, 305 X, 306 L, 307 R, 308 Black, 309 White, 310 / 311 the sticks' clicks): the clips' keyDown / keyUp events
 * with Key.getCode / Key.getController */
void apt_key(int code, int controller, int down);
/* advances the movies by dt seconds (frames at the movie's rate, 33 ms) */
void apt_tick(float dt);
/* calls the function `fn` looked up from _level0 with string arguments */
int apt_disable_buttons(const char *clip_path, const char *url, const char *const *names, int n, float alpha);
void apt_call_root(const char *fn, int argc, const char *const *argv);
void apt_url_remap(const char *const *pairs, int n); /* GERA: {from, to} url pairs loaded in place (0: none) */
int apt_url_remap_taken(const char *from);           /* 1 once after a load of `from` was redirected */
int apt_button_label(const char *clip_path, const char *url, const char *button, const char *text);
/* GERA: <clip_path>.<child>.label as a string into out (1) when the clip holds the movie `url` */
int apt_child_label(const char *clip_path, const char *url, const char *child, char *out, int cap);
/* GERA: calls <clip_path>.<fn> (fn "name" or "child.name", `this` the clip or the child) with no arguments when the
 * clip holds the movie `url` and the function is there; 1 when called */
int apt_clip_call(const char *clip_path, const char *url, const char *fn);
/* GERA: 1 when the clip at clip_path holds the movie `url` */
int apt_clip_holds(const char *clip_path, const char *url);
/* the clip's own _alpha (0..100); url NULL: any */
int apt_clip_alpha(const char *clip_path, const char *url, float alpha);
/* GERA: a black backdrop under the movie, alpha 0..1 (0: none) */
void apt_set_backdrop(float alpha);
int apt_global_clip_holds(const char *name, const char *url); /* _global.<name> (a clip) holds url */
int apt_global_num(const char *name, double *out);            /* _global.<name>: 1 if set */
void apt_global_set_num(const char *name, double v);
/* GERA: the value at an object path (as "_global.activeGUI.mcKeyBoard.word") as a string into out: 1 when defined */
int apt_path_str(const char *path, char *out, int cap);
/* GERA: <obj_path>.<name> set to a string: 1 when the object is there */
int apt_path_set_str(const char *obj_path, const char *name, const char *val);
/* GERA: calls the function at fn_path with no arguments, `this` the object at this_path: 1 when called */
int apt_path_call(const char *fn_path, const char *this_path);

/* GERA: a named image of a UI .big (big_path as "scr/pgBG.big"), as the movies get it; 0 ok (bootscr.c) */
int apt_ui_image(const char *big_path, const char *name, ShpxImage *out);
typedef struct {
    int tex;             /* a host texture handle, 0 = none (the fill colour alone) */
    int nv;              /* triangles: nv / 3 */
    const float *xyuv;   /* screen pixels and texture coordinates, 4 floats a vertex */
    const uint8_t *rgba; /* per vertex */
    float add[4];        /* the colour transform's add (0..1), applied after the texture x colour */
} AptBatch;
/* the frame's draw list for a sw x sh screen (the 854 x 480 stage fitted, centred) */
int apt_render(int sw, int sh, const AptBatch **out);
