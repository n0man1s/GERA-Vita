/* CRefraction's water surface: the stencil-marked models (.msh flags bit 2, with bit 0) and screen grid
 * drawn inside their mark. Original GERA code.
 * No GL here: the grid, the per-draw constants and the noise animation, so the host check
 * (tools/watertest.c against tools/water.py) runs the same code as the Vita. */
#pragma once
#include <stdint.h>

/* grid: 29 columns, rows from the angle -0.46422627 in steps of 0.03868552 while below 1.5675725 (53),
 * then one more at tan = 258.56 when the last row's tan is below it: 54 rows, 1566 vertices (the buffer holds
 * 0x61e), 53 x 28 quads (0x2e60 bytes of indices) */
#define WATER_COLS      29
#define WATER_MAX_ROWS  54
#define WATER_MAX_VERTS (WATER_COLS * WATER_MAX_ROWS)
#define WATER_MAX_QUADS ((WATER_MAX_ROWS - 1) * (WATER_COLS - 1))
#define WATER_FRAMES    17 /* w00_bump.xsh .. w16_bump.xsh */

/* The camera as the original reads it (the viewport's camera +0xe4; game space, Z up): position (+0xa0..+0xa8), forward
 * (the matrix's second row, +0x80..+0x88), tan of the half field of view across (+0xc8) and up (+0xcc); the viewport
 * rectangle (+0x118..+0x124) and the screen size. */
typedef struct {
    float pos[3], fwd[3], tan_x, tan_y;
    float vp_x, vp_y, vp_w, vp_h, scr_w, scr_h;
} EaglWaterCam;

typedef struct {
    /* the grid (Coordinates: x, 0, tan, 1 in the water plane's camera-yaw frame; Indices: a quad list) */
    int built;        /* inverted: 0 = rebuild at the next draw (set at level load) */
    int nvert, nquad; /* / 4 */
    float vert[WATER_MAX_VERTS * 4];
    uint16_t quad[WATER_MAX_QUADS * 4];
    float grid_fov, grid_aspect; /* the values the grid was built with (never re-checked) */
    /* the draw's named constants, D3D row-vector matrices (v x M) */
    float vp_adjust[4];  /* CRefraction::VPAdjust */
    float eye[4];        /* CRefraction::EyePos: (x, height above the plane, -y, 0.5) */
    float mat_world[16]; /* CRefraction::WaterMatWorld */
    float mat[16];       /* CRefraction::WaterMat (view x projection, D3D clip: z in [0, w]) */
    float tex_mat[16];   /* CRefraction::WorldTexMat */
    float bump1[4];      /* pScreenTexture's BUMPENVMAT00 / 01 / 10 / 11 */
    /* the noise animation */
    float t;
    int frame; /* (-1 before the first step) */
} EaglWater;

/* the fixed constants (Moh3_Msh_Water0's c[-95], c[-94], c[-85], c[-84]) */
extern const float EAGL_WATER_LIGHT_REFLECT[4]; /* CRefraction::LightReflectDir */
extern const float EAGL_WATER_LIGHT_DIR[4];     /* CRefraction::LightDir */
extern const float EAGL_WATER_SAUCE[4];         /* CRefraction::SpecialSauce */
extern const float EAGL_WATER_SCALE[4];         /* CRefraction::WaterScale */
/* the stage-2 texture's bump-environment matrix: the haze blur's (the last thing bound there
 * fourth pass), its constructor's (0.5, 0, 0, 0.5) */
extern const float EAGL_WATER_BUMP2[4];

void eagl_water_init(EaglWater *w);                /* power-on state (0, = -1) */
void eagl_water_level(EaglWater *w);               /* level load (1) */
void eagl_water_step(EaglWater *w, float vblanks); /* the noise frame (and the frame index) */
/* the grid on the first call after a load, then the constants for the plane at height z */
void eagl_water_draw_setup(EaglWater *w, const EaglWaterCam *c, float z);
