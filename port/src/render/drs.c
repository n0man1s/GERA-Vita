/* GERA: dynamic resolution, the controller and the GPU frame timer (see drs.h). Original GERA code. */
#include "render/drs.h"

const DrsSize drs_size[DRS_LEVELS] = { { 960, 544 }, { 720, 408 } };
static const double PIX[DRS_LEVELS] = { 960.0 * 544.0, 720.0 * 408.0 };

/* ---------------------------------------------------------------- the controller
 * Budgets: one v-blank (60 FPS Mode) or two (59.94 Hz).
 *  - Drop: the GPU over the budget for 2 (60) / 4 (30) samples in a row with 1 (60) / 2 (30) of those frames presented
 *    late, or over 130 % once (60) / 125 % twice (30) with a late one; and only while the GPU is the limit (its time
 *    over the main thread's smoothed CPU time: a CPU-bound frame gains nothing from fewer pixels). With 60 FPS Mode off
 *    a further drop waits a second (30 samples) after the last change. Nothing drops while the frames are on time.
 *  - Raise: over a window of 60 (60) / 150 (30) samples, the native GPU time predicted (each sample x the learned
 *    native / low ratio) averages under 90 % (60) / 92 % (30) of the budget and is over the budget in at most a tenth
 *    of them (the ratio is the scene's on average: a heavier scene scales a little more), and at most a tenth of its
 *    frames were presented late for any reason (a CPU-bound fight gains nothing from native and, run 3, flipped
 *    between the levels every few seconds); the window doubles (up to x4)
 *    after a raise that had to be undone within that many samples, back to x1 after a long steady stretch (8 x).
 *  - The ratio: the mean of the newest samples at the old level (a drop: those over the line that made it, up to 4; a
 *    raise: the last 4) against the mean of the first RATIO_N samples at the new one; averaged into the previous value
 *    when within [1.10, the pixel ratio], else dropped as a scene change (run 3: a drop on the frame after an in-game
 *    movie learned 87 ms against 30, clamped to 1.78, and held the resolution down). Probed on the
 *    Vita: 1.26-1.42 (1_3, 1_31); the first rules' all-fill guess was the pixel ratio, 1.78. */
_Static_assert(DRS_LEVELS == 2, "the ratio is native / the one lower level");
static const DrsParams P60 = { 16683, 21688, 2, 1, 1, 0, 60, 0.90f };
static const DrsParams P30 = { 33367, 41709, 4, 2, 2, 30, 150, 0.92f };
const DrsParams *drs_params(int mode60) {
    return mode60 ? &P60 : &P30;
}
enum { RATIO_N = 12 };
#define RATIO_MIN 1.10f
#define RATIO_MAX ((float)(PIX[0] / PIX[1]))

static void win_clear(DrsCtl *c) {
    c->win_n = c->win_over = c->win_late = 0;
    c->win_sum = 0;
}
static void counters_clear(DrsCtl *c) {
    c->over = c->over_late = c->spike = c->spike_late = 0;
    win_clear(c);
}
void drs_ctl_reset(DrsCtl *c) {
    *c = (DrsCtl){ 0 };
    c->since_change = 1u << 30;
    c->backoff = 1;
    c->ratio = DRS_RATIO0;
}
/* npre: the newest samples that stand for the old level's scene (a drop: those over the line that made it, as the
 * scene has just got heavier; a raise: the last 4) */
static void changed(DrsCtl *c, int to, int npre) {
    c->pre_us = 0;
    if (npre > 4) npre = 4;
    if (npre > 0 && c->last_n >= (uint32_t)npre) {
        float sum = 0;
        for (int i = 1; i <= npre; i++) sum += c->last_us[(c->last_n - (uint32_t)i) & 3];
        c->pre_us = sum / npre;
    }
    counters_clear(c);
    c->pre_level = c->level;
    c->post_sum = 0;
    c->post_n = 0;
    c->last_n = 0;
    c->level = to;
    c->since_change = 0;
    c->steady = 0;
}

int drs_ctl_step(DrsCtl *c, int enabled, int mode60, uint32_t cpu_us, int sample_level, uint32_t gpu_us, int late) {
    if (!enabled) {
        uint32_t d = c->drops, r = c->raises;
        float q = c->ratio;
        drs_ctl_reset(c);
        c->mode60 = mode60;
        c->drops = d;
        c->raises = r;
        c->ratio = q;
        return 0;
    }
    const DrsParams *p = drs_params(mode60);
    if (mode60 != c->mode60) {
        c->mode60 = mode60;
        counters_clear(c);
        c->backoff = 1;
    } /* (the level is kept) */
    if (cpu_us) { /* (a long stall counts as 4 budgets at most) */
        float x = cpu_us < 4 * p->budget_us ? (float)cpu_us : 4.0f * p->budget_us;
        c->cpu_us = c->cpu_us > 0 ? c->cpu_us + (x - c->cpu_us) * 0.25f : x;
    }
    /* only a frame drawn at the level in use says anything about it (the first frames after a change are the old
     * level's, still in flight) */
    if (sample_level < 0 || sample_level != c->level) return c->level;
    const float g = (float)gpu_us;
    if (c->since_change < (1u << 30)) c->since_change++;
    c->steady++;
    if (c->steady >= 8 * p->calm_n) c->backoff = 1;
    c->last_us[c->last_n++ & 3] = g;
    if (c->pre_us > 0 && c->post_n < RATIO_N) { /* the ratio, from both sides of the last change */
        c->post_sum += g;
        if (++c->post_n == RATIO_N) {
            float post = (float)(c->post_sum / RATIO_N);
            float r = c->pre_level < c->level ? c->pre_us / post : post / c->pre_us; /* native / low */
            /* outside what fewer pixels can do: the scene changed across the change (a one-off hitch, a movie's end,
             * a fight starting or ending): not learned (NaN included) */
            if (r >= RATIO_MIN && r <= RATIO_MAX) c->ratio = 0.5f * (c->ratio + r);
            c->pre_us = 0;
        }
    }
    if (c->level < DRS_LEVELS - 1) {
        c->over = g > p->budget_us ? c->over + 1 : 0;
        c->over_late = c->over ? c->over_late + (late != 0) : 0;
        c->spike = g > p->spike_us ? c->spike + 1 : 0;
        c->spike_late = c->spike ? c->spike_late + (late != 0) : 0;
        const int gpu_bound = !(c->cpu_us > 0) || g > c->cpu_us;
        if (gpu_bound && ((c->spike >= p->spike_n && c->spike_late) ||
                          (c->over >= p->drop_n && c->over_late >= p->late_n && c->since_change > p->hold_drop))) {
            /* a raise undone this soon: the next raise needs a longer calm */
            if (c->up_at && c->since_change <= p->calm_n * (uint32_t)c->backoff && c->backoff < 4) c->backoff *= 2;
            c->up_at = 0;
            c->drops++;
            changed(c, c->level + 1, c->over >= p->drop_n ? c->over : c->spike);
            return c->level;
        }
    }
    if (c->level > 0) {
        const uint32_t need = p->calm_n * (uint32_t)c->backoff;
        const float pred = g * c->ratio;
        c->win_n++;
        c->win_sum += pred;
        if (pred >= p->budget_us) c->win_over++;
        if (late) c->win_late++;
        if (c->win_over * 10 > need || c->win_late * 10 > need)
            win_clear(c); /* (this window can no longer pass) */
        else if (c->win_n >= need && c->win_sum / c->win_n >= p->up_frac * p->budget_us)
            win_clear(c);
        else if (c->win_n >= need) {
            c->raises++;
            changed(c, c->level - 1, 4);
            c->up_at = 1;
            return c->level;
        }
    }
    if (c->up_at && c->since_change > p->calm_n * (uint32_t)c->backoff) c->up_at = 0; /* (the raise held) */
    return c->level;
}

/* ---------------------------------------------------------------- the GPU frame timer */
#if defined(GERA_HOST) || !defined(__vita__) || !defined(GERA_DRS) /* (GERA_DRS: CMake, needs GERA's vitaGL) */
void drs_timer_init(void) {}
void drs_timer_enable(int on) {
    (void)on;
}
void drs_timer_level(int level) {
    (void)level;
}
void drs_timer_present(int late) {
    (void)late;
}
int drs_timer_take(int *level, uint32_t *gpu_us, int *late) {
    (void)level;
    (void)gpu_us;
    (void)late;
    return 0;
}
void drs_timer_stats(DrsTimerStats *s, int reset) {
    (void)reset;
    *s = (DrsTimerStats){ 0 };
}
int drs_timer_thread(void) {
    return -1;
}
#else
#include <psp2/gxm.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#include <vitaGL.h>

extern SceGxmNotification query_fence; /* vitaGL's scene fence (buffers.c): every scene ends with value + 1 */
/* GERA's vitaGL (tools/vitagl-drs.patch): after each scene's end */
extern void (*vgl_scene_end_cb)(uint32_t fence_value);

/* the scenes and the frames' ends, in submission order: one producer at a time (whichever thread drives vitaGL: the
 * render thread, or the main thread in direct mode; rq.h hands over with a drain), one consumer (the poller) */
#define DRS_RING 256
typedef struct {
    uint64_t sub;
    uint32_t val;
    uint8_t level, end;
} DrsScene; /* end: 1 the present, 3 a late one */
static DrsScene g_ring[DRS_RING];
static volatile uint32_t g_head, g_tail;
static volatile int g_level_rt; /* the level of the frame being built (drs_timer_level, in GL order) */
static volatile int g_on;       /* drs_timer_enable: scenes recorded */
static SceUID g_sema = -1;
/* the newest finished frame: its number << 32 | level << 30 | late << 29 | GPU us */
static uint64_t g_pub;
static uint32_t g_taken; /* the number of the last one taken */
static uint32_t g_full;  /* (never expected) entries lost to a full ring */
static SceUID g_thread = -1;
static DrsTimerStats g_st; /* (the poller's; read racily by drs_timer_stats: measurement only) */

static void push(uint32_t val, int end) {
    if (!g_on) return;
    uint32_t h = g_head;
    if (h - g_tail >= DRS_RING) {
        g_full++;
        return;
    }
    DrsScene *s = &g_ring[h % DRS_RING];
    s->sub = sceKernelGetProcessTimeWide();
    s->val = val;
    s->level = (uint8_t)g_level_rt;
    s->end = (uint8_t)end;
    __sync_synchronize();
    g_head = h + 1;
    sceKernelSignalSema(g_sema, 1);
}
static void scene_end(uint32_t fence_value) {
    push(fence_value, 0);
}
/* (the swap's scene was the last) */
void drs_timer_present(int late) {
    if (g_sema >= 0) push(query_fence.value, late ? 3 : 1);
}
void drs_timer_level(int level) {
    g_level_rt = level;
}
void drs_timer_enable(int on) {
    g_on = on;
}

/* A scene's GPU time: from its submission, or the previous scene's end if that was later, to its fence (fragment work
 * starts at sceGxmEndScene; vertex work done earlier alongside the recording is not counted), as gpuprof.c. Polled
 * every 500 us while a scene is out (a frame's sum is off by about that much at most where the GPU went idle between
 * its scenes); asleep on the semaphore when none is. */
static int poller(SceSize args, void *argp) {
    (void)args;
    (void)argp;
    uint64_t last_done = 0, acc = 0, last_scene = 0;
    uint32_t frame = 0;
    for (;;) {
        uint32_t t = g_tail;
        if (t == g_head) {
            sceKernelWaitSema(g_sema, 1, NULL);
            g_st.wakes++;
            continue;
        }
        __sync_synchronize();
        DrsScene s = g_ring[t % DRS_RING];
        if ((int32_t)(*query_fence.address - s.val) < 0) {
            sceKernelDelayThread(500);
            g_st.wakes++;
            continue;
        }
        if (s.end) { /* the frame's present: its scenes are all done */
            frame++;
            uint64_t us = acc < 0x1fffffffu ? acc : 0x1fffffffu;
            __atomic_store_n(
                &g_pub, (uint64_t)frame << 32 | (uint64_t)(s.level & 3) << 30 | (uint64_t)(s.end >> 1 & 1) << 29 | us,
                __ATOMIC_RELEASE);
            g_st.frames++;
            g_st.busy_us += acc;
            g_st.last_us += last_scene;
            acc = 0;
        } else {
            uint64_t now = sceKernelGetProcessTimeWide(), start = s.sub > last_done ? s.sub : last_done;
            if (last_done && s.sub > last_done) g_st.idle_us += s.sub - last_done;
            last_scene = now > start ? now - start : 0;
            acc += last_scene;
            last_done = now;
            g_st.scenes++;
        }
        __sync_synchronize();
        g_tail = t + 1;
    }
    return 0;
}
void drs_timer_init(void) {
    if (g_sema >= 0) return;
    g_sema = sceKernelCreateSema("gera_drs_sema", 0, 0, 1 << 20, NULL);
    if (g_sema < 0) return;
    /* any of the game's cores (0-2), above the game's threads so a fence is seen within the poll period */
    SceUID th =
        sceKernelCreateThread("gera_drs", poller, 0x10000100 - 16, 0x2000, 0, SCE_KERNEL_CPU_MASK_USER_ALL, NULL);
    if (th < 0 || sceKernelStartThread(th, 0, NULL) < 0) {
        sceKernelDeleteSema(g_sema);
        g_sema = -1;
        return;
    }
    g_thread = th;
    vgl_scene_end_cb = scene_end;
}
void drs_timer_stats(DrsTimerStats *s, int reset) {
    *s = g_st;
    if (reset) g_st = (DrsTimerStats){ 0 };
}
int drs_timer_thread(void) {
    return g_thread;
}
int drs_timer_take(int *level, uint32_t *gpu_us, int *late) {
    uint64_t v = __atomic_load_n(&g_pub, __ATOMIC_ACQUIRE);
    uint32_t f = (uint32_t)(v >> 32);
    if (!f || f == g_taken) return 0;
    g_taken = f;
    *level = (int)(v >> 30 & 3);
    *late = (int)(v >> 29 & 1);
    *gpu_us = (uint32_t)(v & 0x1fffffffu);
    return 1;
}
#endif
