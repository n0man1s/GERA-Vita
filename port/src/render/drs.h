/* GERA: dynamic resolution. Not in the original: a GERA addition, switched
 * from Profile Options -> Vita Options -> Dynamic Resolution (on by default).
 *
 * The display stays at 960 x 544. In GPU-heavy moments the 3D world (everything up to the HUD) is drawn into an
 * off-screen target of 720 x 408, then scaled to the display with a bilinear pass (an 800 x 500 middle
 * step saved ~2.5 ms against ~7 ms for 720 x 408, so 720 x 408 is used); the HUD, the
 * fades, the motion blur and the menus are drawn at 960 x 544 over it. At level 0 the world is drawn straight to the
 * display, exactly as without the feature (no extra pass).
 *
 * Two parts:
 *  - the GPU frame timer (Vita): every GPU scene vitaGL submits is timed from its submission (or the previous scene's
 *    end, whichever is later) to the moment the GPU writes its fence, by a small polling thread; a frame's GPU time is
 *    the sum over its scenes (the GPU profiler's measure, gpuprof.c, without its labels). The frame's last scene is
 *    the one its present ends; the present hook closes the frame.
 *  - the controller (pure logic, host-tested by tools/drstest.c): one decision per gameplay frame from the newest
 *    finished frame measured at the level in use, against the frame budget of the frame-rate mode (60 FPS Mode: one
 *    v-blank, 16.7 ms; otherwise two, 33.4 ms). It drops only when frames are actually presented late while the GPU is
 *    over the budget and is the limit (its time above the main thread's CPU time), quicker with 60 FPS Mode on. It
 *    raises when the GPU time predicted at native (the low level's time x a native / low ratio learned from the samples
 *    on both sides of each change, 1.35 until then) fits with a margin over a calm window; a raise that had
 *    to be undone soon after needs a longer window next time. (the first rules
 *    dropped before any frame was late and predicted native as if all of the GPU time scaled with the pixels.) */
#pragma once
#include <stdint.h>

enum { DRS_LEVELS = 2 };
typedef struct {
    int w, h;
} DrsSize;
extern const DrsSize drs_size[DRS_LEVELS]; /* 960 x 544, 720 x 408 */

/* ---------------------------------------------------------------- the controller */
typedef struct {
    int level;             /* the level the next frames use (0: native) */
    int mode60;            /* the mode the counters below were made under */
    int over, over_late;   /* consecutive samples over the budget; how many of them were presented late */
    int spike, spike_late; /* consecutive samples over the spike line; late ones among them */
    /* the raise's calm window: samples in it; those whose native prediction is over the budget */
    uint32_t win_n, win_over;
    /* the window's frames presented late (for any reason: a raise waits for on-time frames) */
    uint32_t win_late;
    double win_sum;        /* the window's native predictions summed */
    uint32_t since_change; /* samples taken at this level since the last change */
    uint32_t up_at;        /* nonzero: the last change was a raise not yet confirmed (to see a quick fall back) */
    int backoff;           /* 1, 2, 4: the calm window is multiplied (a raised level that failed soon after) */
    uint32_t steady;       /* samples without a change (the back-off decays after a long steady stretch) */
    float cpu_us;          /* the main thread's CPU time a frame, smoothed (0: unknown) */
    float last_us[4];      /* the newest GPU samples at this level (last_n of them, up to 4) */
    uint32_t last_n;
    float pre_us; /* their mean at the old level when the level changed (0: too few samples) */
    int pre_level;
    double post_sum; /* the first samples at the new level, for the ratio */
    uint32_t post_n;
    float ratio;            /* GPU time native / low, learned (DRS_RATIO0 until the first change completes) */
    uint32_t drops, raises; /* (log) */
} DrsCtl;
void drs_ctl_reset(DrsCtl *c);
/* one frame: enabled (the option), mode60 (60 FPS Mode), the main thread's CPU time of the last frame (0: unknown),
 * and, when a new frame's GPU measure is in (sample_level >= 0), the level it was drawn at, its GPU time and whether
 * its present missed its slot. Returns the level for the next frame. */
int drs_ctl_step(DrsCtl *c, int enabled, int mode60, uint32_t cpu_us, int sample_level, uint32_t gpu_us, int late);
/* the thresholds by mode (drs.c), for the log and the test: the budget; a drop after drop_n samples over it in a row
 * with late_n late presents among them (and hold_drop samples after a change), or spike_n over spike_us with a late
 * one; a raise after a window of calm_n samples (x the back-off) whose native predictions average under up_frac of the
 * budget, with at most a tenth of them over the budget and at most a tenth of its frames late */
typedef struct {
    uint32_t budget_us, spike_us;
    int drop_n, late_n, spike_n;
    uint32_t hold_drop, calm_n;
    float up_frac;
} DrsParams;
const DrsParams *drs_params(int mode60);
#define DRS_RATIO0 1.35f /* native / 720 x 408 GPU time before one is learned (probed: 1.26-1.42, §10 / run 2) */

/* ---------------------------------------------------------------- the GPU frame timer (no-ops on the host) */
void drs_timer_init(void);     /* after vitaGL's init: the scene hook and the polling thread */
void drs_timer_enable(int on); /* timing on / off (off: nothing recorded, the poller asleep: no cost) */
/* the level of the frame being built: call where vitaGL's calls run (rq_call) */
void drs_timer_level(int level);
/* right after the frame's vglSwapBuffers, on the thread that made it; late: its present missed its slot */
void drs_timer_present(int late);
/* the newest finished frame: 1 and its level, GPU time and lateness when it is newer than the last one taken, else 0 */
int drs_timer_take(int *level, uint32_t *gpu_us, int *late);
/* (measurement, GERA_DRS_PROBE) the timer's own counters since the last reset: frames closed, scenes, the poller's
 * wake-ups (semaphore or poll), the GPU time summed, the GPU's idle gaps between a scene's end and the next scene's
 * submission, the GPU time of each frame's last scene (the one its present ends); the poller thread (-1 none) */
typedef struct {
    uint32_t frames, scenes, wakes;
    uint64_t busy_us, idle_us, last_us;
} DrsTimerStats;
void drs_timer_stats(DrsTimerStats *s, int reset);
int drs_timer_thread(void);
