/* The loading screen drawn and presented by a thread of its own (GERA; original GERA code).
 *
 * The original draws its loading screen from its load loop, one pass per v-blank:
 * the loader is time-sliced, so the rings never stop. GERA's load runs in one pass on the main thread (shader
 * compiles, texture uploads and parses that take seconds each), so its loading screen only moved at the load's ticks.
 * This draws the same picture in software (the background, the progress bar and the three rings, the GL quads of
 * main.c's ld_draw: bilinear, clamped, alpha-blended over the cleared screen) into two display buffers of its own and
 * presents them with sceDisplaySetFrameBuf every second v-blank from core 1, while the main thread loads.
 *
 * Only one presenter may own the display: lds_pause(1) hands it back to vitaGL (the intro movie, ld_end's last GL
 * frame) and waits until the thread is idle; lds_pause(0) takes it again. The buffers come from vitaGL's phycont pool
 * (else its CDRAM pool); lds_free gives them back once vitaGL's own frame is on the display. */
#pragma once
#include "render/eagl_shpx.h"

/* the screen's images (RGBA8, as decoded): bg the whole screen, bar the progress bar, ring[3] the rings; any may be
 * NULL. Starts the thread; 0 on success (else nothing is presented and the caller draws with GL as before). */
int lds_start(const ShpxImage *bg, const ShpxImage *bar, const ShpxImage *const ring[3]);
int lds_active(void);           /* started and not stopped */
void lds_set_progress(float p); /* 0 .. 1 (the bar) */
int lds_thread(void);           /* (measurement) the thread's id, -1 none */
/* 1: the display back to vitaGL (blocks until the thread is idle); 0: ours again */
void lds_pause(int on);
void lds_stop(void); /* the thread ends (blocks); the buffers stay until lds_free */
void lds_free(void); /* after vitaGL's frame is shown: the buffers back to vitaGL */
