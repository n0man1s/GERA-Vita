#include "core/framepace.h"
#include <psp2/display.h>
#include <vitaGL.h>
#include <psp2/kernel/processmgr.h>
#include "render/rq.h"
#include "render/drs.h"
#ifdef GERA_HOST
#include <stdlib.h>
#include <string.h>
#endif

/* fp_vcount: g_vc's low 16 bits follow the system's counter, the rest count its wraps. Each try loads g_vc before
 * reading the counter, so the reading is never older than the one g_vc came from: (uint16_t)(raw - old) is always the
 * true advance (mod 65,536), whatever the counter's width. A thread that loses the race tries again with the newer
 * g_vc. (A gap of more than 65,535 v-blanks between two calls, e.g. a long suspension, loses whole wraps: only the next
 * frame's step sees that, as it would see any long gap.) */
static uint32_t g_vc;
uint32_t fp_vcount(void) {
    for (;;) {
        uint32_t old = __atomic_load_n(&g_vc, __ATOMIC_ACQUIRE);
        uint32_t now = old + (uint16_t)((uint32_t)sceDisplayGetVcount() - old);
        if (now == old || __atomic_compare_exchange_n(&g_vc, &old, now, 0, __ATOMIC_SEQ_CST, __ATOMIC_ACQUIRE))
            return now;
    }
}
int fp_vcount_raw(void) {
    return sceDisplayGetVcount();
}

/* (profiler) frames by v-blanks since the previous frame start (7: 7 or more) */
uint32_t fp_hist[8];
uint32_t fp_presents;

void fp_init(FramePacer *p, int interval) {
    rq_sync(); /* (render thread: a present in flight uses *p; none after the drain) */
    p->interval = interval;
    p->scale = 1.0f; /* the Vita display runs at 59.94 Hz, like NTSC */
    p->last_begin = p->last_flip = fp_vcount();
    /* the original's loading ends with: the v-blank counter = 1, the last frame's mark =
     * 0, so the first game frame's step (counter - mark, at least 1) counts one v-blank more than have passed
     * since then. (With a 1 v-blank first step, a playback's first event dispatch, sees no frame change and
     * fires all its events at once: the Walther's Raise sound twice.) */
    p->last_begin -= 1;
    p->step = (float)interval;
    p->game_time = 0;
    p->frames = p->late = 0;
    p->queued = 0;
    p->common_dialog = 0;
    vglWaitVblankStart(GL_FALSE); /* pacing is done here, not by vitaGL */
}

float fp_begin_frame(FramePacer *p) {
    uint32_t now = fp_vcount();
    /* a queued present (rq.h) returns before its flip, so without this the next frame could start a v-blank
     * after the last one: a 1 v-blank step, as at 60 fps (the double sounds). On the main thread a frame starts after
     * the previous frame's flip, so at least `interval` v-blanks after the previous start: the same rule here. (Not
     * after a direct present: the first frame after fp_init keeps its own step, above.) */
    if (p->queued) {
        uint32_t t = p->last_begin + (uint32_t)p->interval;
        while (fp_vc_diff(now, t) < 0) {
            sceDisplayWaitVblankStart();
            now = fp_vcount();
        }
    }
    int elapsed = fp_vc_diff(now, p->last_begin);
    if (elapsed < 1) elapsed = 1;
#ifdef GERA_HOST
    /* (host: replayable runs) */
    {
        static int fixed = -1;
        if (fixed < 0) fixed = getenv("HOST_FIXED_STEP") != NULL;
        if (fixed) elapsed = p->interval;
    }
    /* (host: HOST_STEP_PATTERN=2,3,4,6 ... cycles the frames' v-blanks, replayable long / odd frames: the soldiers'
     * fixed physics steps) */
    {
        static int pat[32], npat = -1, ip;
        if (npat < 0) {
            npat = 0;
            const char *e = getenv("HOST_STEP_PATTERN");
            while (e && *e && npat < 32) {
                int v = atoi(e);
                if (v > 0) pat[npat++] = v;
                e = strchr(e, ',');
                if (e) e++;
            }
        }
        if (npat > 0) {
            elapsed = pat[ip];
            ip = (ip + 1) % npat;
        }
    }
#endif
    fp_hist[elapsed < 7 ? elapsed : 7]++;
    p->last_begin = now;
    p->step = elapsed * p->scale;
    p->game_time += p->step;
    return p->step;
}

/* the slot's wait and the swap: on the main thread, or (threaded mode, rq.h) on the render thread after the frame's GL
 * calls, which then owns last_flip / late until the next drain (fp_init drains first) */
static void fp_present_now(void *arg) {
    FramePacer *p = arg;
    uint32_t target = p->last_flip + (uint32_t)p->interval;
    const int late = fp_vc_diff(fp_vcount(), target) > 0;
    if (late) p->late++; /* missed its slot: present immediately */
    while (fp_vc_diff(fp_vcount(), target) < 0) sceDisplayWaitVblankStart();
    vglSwapBuffers(p->common_dialog ? GL_TRUE : GL_FALSE);
    drs_timer_present(late); /* (dynamic resolution: the frame's scenes end with this swap's, drs.h) */
    p->last_flip = fp_vcount();
}
void fp_present(FramePacer *p) {
    p->queued = rq_threaded();
    rq_present(fp_present_now, p); /* (direct mode: at once; threaded: queued, at most one frame ahead) */
    p->frames++;
    fp_presents++;
}
