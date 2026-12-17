/* GERA: the shader-caching screen's picture (bootscr.c): the front end's main menu background, drawn in software from
 * the player's own UI files, with the screen's text in the menus' font. Original GERA code. */
#pragma once
#include <stdint.h>
#include "render/eagl_shpx.h"

#define BS_W 960
#define BS_H 544
/* the UI .big's named image (eagl_apt.c apt_ui_image: pgBG's widened as the menu draws it); 0 ok */
typedef int (*BsImageFn)(const char *big, const char *name, ShpxImage *out);
typedef struct {
    const char *title, *subtitle; /* the menu title's colour; the highlight's amber */
    /* the help text's colour, centred lines */
    const char *const *body;
    int nbody;
} BsText;
/* the layout (bootscr_layout.h): the batches (texture index into tex, first vertex, vertex count), the textures' UI
 * .big and image names (index 0: none), the vertices (screen x, y, u, v) and colours in draw order, the pill's batch */
typedef struct {
    unsigned char tex;
    unsigned short first, nv;
} BsBatch;
typedef struct {
    const char *big, *name;
} BsTexName;
int bootscr_layout(const BsBatch **b, int *nb, const BsTexName **tex, int *ntex, const float (**xyuv)[4],
                   const unsigned char (**rgba)[4], int *pill);
/* the progress bar's rectangle in the help bar's pill (screen x0, y0, x1, y1) */
void bootscr_bar_rect(float bar[4]);
/* the text as an RGBA overlay (BS_W x BS_H: the text's colour, alpha its coverage; clear elsewhere) */
int bootscr_text(uint8_t *ov, const uint8_t *ttf, const BsText *t);
/* (the host preview, tools: the whole picture in software) the picture into rgba (BS_W x BS_H, RGBA8, opaque): the
 * background batches (bootscr_layout.h), then the text with the TrueType font ttf (NULL: no text). bar: the progress
 * bar's rectangle in the help bar's pill (x0, y0, x1, y1). Returns the batches drawn (images missing are left out). */
int bootscr_compose(uint8_t *rgba, BsImageFn img, const uint8_t *ttf, const BsText *t, float bar[4]);
