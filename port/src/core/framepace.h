/* Frame pacing modelled on the original Xbox game.
 * Original GERA code.
 *   - present on every `interval`-th v-blank (2 = 30 fps), like D3DPRESENT_INTERVAL_TWO
 *   - a frame that misses its slot is presented right away, like the IMMEDIATE flag
 *   - one game update per presented frame; its step = v-blanks elapsed since the previous
 *     frame start (min 1) x scale, in 59.94 Hz v-blank units, like the v-blank counter path */
#pragma once
#include <stdint.h>

typedef struct {
    int interval;          /* v-blanks per presented frame (2 = 30 fps) */
    float scale;           /* 1.0 on a 59.94 Hz display */
    uint32_t last_begin;   /* fp_vcount at the previous frame start */
    uint32_t last_flip;    /* fp_vcount when the previous frame was presented */
    float step;            /* step of the current frame */
    double game_time;      /* sum of steps (in v-blank units) */
    uint32_t frames, late; /* presented frames; frames presented after their slot */
    /* the last present was queued for the render thread (rq.h): it may not have happened yet */
    int queued;
    int common_dialog; /* a system dialog is up (the system keyboard): the swaps update it */
} FramePacer;

/* the v-blank count. The system's counter (sceDisplayGetVcount) wraps at 16 bits:
 * 65,536 v-blanks, 18 min 13 s at 59.94 Hz, which froze the game. fp_vcount carries it on in 32 bits (2.3 years) and is
 * the only reader of the system's counter: the build fails on any other call (cmake/check_vcount.cmake). Any thread.
 * Compare two counts only by their difference, fp_vc_diff (wrap-safe). */
uint32_t fp_vcount(void);
static inline int32_t fp_vc_diff(uint32_t a, uint32_t b) {
    return (int32_t)(a - b);
}
int fp_vcount_raw(void);     /* the system's counter as it is (diagnostics: the stall log) */
extern uint32_t fp_hist[8];  /* (profiler) frames by v-blanks between frame starts */
extern uint32_t fp_presents; /* fp_present's calls since start-up (main thread; main.c's particle ring) */
void fp_init(FramePacer *p, int interval);
float fp_begin_frame(FramePacer *p); /* call once at the start of each frame; returns the step */
void fp_present(FramePacer *p);      /* waits for the frame's slot (unless late) and swaps */
