/* GERA model viewer: loads EAGL models and SHPX textures from the player's own game data. */
#include <vitaGL.h>
#include <vitashark.h>
#include <psp2/ctrl.h>
#include <psp2/ime_dialog.h>
#include <psp2/touch.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/appmgr.h>
#include <math.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <dirent.h>
#include <time.h>
#include <malloc.h>
#include "core/viv.h"
#include "render/cptjoin.h"
#include "render/eagl_model.h"
#include "render/eagl_shpx.h"
#include "render/eagl_tex.h"
#include "render/eagl_cpt.h"
#include "world/eagl_obj.h"
#include "world/eagl_script.h"
#include "char/eagl_thrown.h"
#include "char/eagl_char.h"
#include "char/eagl_cshake.h"
#include "world/eagl_mvd.h"
#include "ai/eagl_npcsm.h"
#include "ai/eagl_squad.h"
#include "particle/eagl_part.h"
#include "render/eagl_light.h"
#include "ui/eagl_hud.h"
#include "ui/eagl_text.h"
#include "core/framepace.h"
#include "core/step60.h"
#include "phys/eagl_cdb.h"
#include "core/eagl_bpd.h"
#include "ai/eagl_nav.h"
#include "anim/eagl_loco.h"
#include "phys/player.h"
#include "phys/eagl_hk.h"
#include "audio/snd_feed.h"
#include "render/eagl_decal.h"
#include "world/eagl_stream.h"
#include "ui/dbgmenu.h"
#include "game/eagl_ckjump.h"
#include "ai/eagl_path.h"
#include "char/eagl_ladder.h"
#include "char/eagl_move.h"
#include "render/eagl_water.h"
#include "ai/eagl_vehicle.h"
#include "ai/eagl_vehai.h"
#include "world/eagl_destr.h"
#include "world/eagl_impc.h"
#include "audio/eagl_vaudio.h"
#include "world/eagl_spin.h"
#include "world/eagl_koi.h"
#include "audio/snd_vehicle.h"
#include "audio/snd.h"
#include "movie/movie.h"
#include "ui/ldscreen.h"
#include "game/eagl_profile.h"
#include "core/gpuprof.h"
#include "particle/parttrim.h"
#include "anim/skinjob.h"
#include "render/drs.h"
#include "core/bytes.h"
#include "core/vecmath.h"
static int g_pt_on = 1; /* the particle trim (parttrim.h, pt_batch below) */
#ifdef GERA_GPUPROF
static uint32_t g_pt_stat[4]; /* (profile) quads trimmed, kept in a trimmed batch, empty; batches trimmed */
static uint32_t g_pt_total;   /* (profile) quads trimmed so far (never reset) */
static double g_pt_saved;     /* (profile) the trimmed-away area (pixels, unclipped) */
#endif
#include "game/eagl_ckpt.h"
#include "game/eagl_stats.h"
#include "particle/eagl_part.h"
#include "particle/eagl_mpart.h"
#include "ui/eagl_apt.h"
#include "ui/eagl_ui.h"
#include "core/eagl_reset.h"
#include "ai/eagl_hear.h"
#include "anim/eagl_graph.h"
#include "ai/eagl_gear.h"
#include "render/eagl_cptvis.h"
#include "render/eagl_mblur.h"
#ifdef GERA_HOST
#include "host_track.h"
#endif
#include <psp2/display.h>
#include <psp2/gxm.h>
#include <psp2/power.h>
#include <psp2/kernel/threadmgr.h>
#include "particle/partring.h"
#include "render/shclip.h"
#include "core/stalllog.h"
#include "render/rq.h" /* (last: GL calls through the render queue, rq.h) */

/* Level data stays resident (~35 MB for 1_10 plus mesh arrays); the default newlib heap is too small. */
/* 128 MB (was 160): vitaGL's own RAM pool gets the rest. With characters' textures in VRAM, vitaGL's ~16 MB
 * per-frame buffers no longer fit its pools and spilled into this heap (vglUseExtraMem), fragmenting it until an
 * allocation failed (walk test, frames 100-640). The heap peaks near 70 MB without the spills. */
unsigned int _newlib_heap_size_user = 128 * 1024 * 1024;

#ifndef DATA_ROOT
#define DATA_ROOT "ux0:data/GERA/"
#endif
/* the level: a DATA sub-directory, set at configure time (cmake -DGERA_LEVEL=1/1_3); the walk test's route
 * (GERA_WALK_TEST) is 1_10's */
#ifndef GERA_LEVEL
#define GERA_LEVEL "1/1_99"
#endif
/* GERA: the level is chosen at run time. The app starts in GERA_LEVEL (the front end, 1_99, unless a test build sets
 * another) or in the level its command line names: a level switch (the front end's loadLevel, the pause menu's Quit)
 * restarts the app on the new level (level_switch), as the original reloads everything between levels */
static char g_level[16] = GERA_LEVEL; /* "<mission>/<mission>_<level>" */
static char g_lvpath[5][96];
static const char *lv_path(int k, const char *file) {
    snprintf(g_lvpath[k], sizeof g_lvpath[k], DATA_ROOT "DATA/%s/%s", g_level, file);
    return g_lvpath[k];
}
#ifdef THIRDPERSON_EXPERIMENT
/* the MP avatar's divisors (eagl_char.h eagl_chars_avatar_*): PlayerTuning's run and crouch speeds */
#define AV_SPEEDS                                                                                                      \
    { g_tune.run_fwd, g_tune.run_back, g_tune.strafe, g_tune.crouch_fwd, g_tune.crouch_back, g_tune.crouch_strafe }
#endif
#define LEVEL    lv_path(0, "level.viv")
#define COMP     lv_path(1, "comp.viv")
#define SYMBOLS  lv_path(2, "symbols.rtc") /* completes level.viv's .msh objects */
#define ANIMBANK lv_path(3, "anim.bnk")    /* the level's animations (path as the original builds it) */
#define SOUNDDIR lv_path(4, "SOUND/")      /* audio.ubr, the banks, Str.ast, the music */
#define W        960
#define H        544

static FILE *g_log; /* gera.log: GERA_LOG builds only (no memory-card writes otherwise) */
#ifdef GERA_LOG
#include <psp2/kernel/threadmgr.h>
#define LOGRING (2u << 20) /* bytes; a full ring makes the caller wait for the writer */
static char *g_lr;
static volatile uint32_t g_lr_w, g_lr_r; /* written / taken, running byte counts (the ring index is mod LOGRING) */
static SceUID g_lr_mtx = -1;
static void log_sync(void);
static int g_lr_on; /* the writer thread runs: otherwise the callers write directly */
#ifdef GERA_LOG_EYE
/* GERA_LOG_EYE builds: only the eye powers' lines go to the card (anything naming the eye or the magnetic field), the
 * load's [t] marks and the watchdog, so the memory card isn't hammered by the other modules' logging */
static int log_keep(const char *s, size_t n) {
    if (n >= 3 && s[0] == '[' && s[1] == 't' && s[2] == ' ') return 1;
    static const char *const K[] = { "eye", "magnetic", "watchdog" };
    for (size_t i = 0; i < n; i++)
        for (unsigned k = 0; k < sizeof K / sizeof K[0]; k++) {
            const char *w = K[k];
            size_t j = 0;
            while (w[j] && i + j < n && (s[i + j] | 0x20) == w[j]) j++;
            if (!w[j]) return 1;
        }
    return 0;
}
#endif
#ifdef GERA_LOG_VEH
/* GERA_LOG_VEH builds: only the vehicles' / hard points' / their rounds' lines, the load's [t] marks, the level
 * switches and the watchdog (the helicopters' shots) */
static int log_keep_veh(const char *s, size_t n) {
    if (n >= 3 && s[0] == '[' && s[1] == 't' && s[2] == ' ') return 1;
    static const char *const K[] = { "vehicle",       "[veh]",   "hard point", "level switch",
                                     "level restart", "session", "watchdog" };
    for (size_t i = 0; i < n; i++)
        for (unsigned k = 0; k < sizeof K / sizeof K[0]; k++) {
            /* (letters case-folded; '[' | 0x20 would be '{') */
            const char *w = K[k];
            size_t j = 0;
            while (w[j] && i + j < n && ((s[i + j] >= 'A' && s[i + j] <= 'Z') ? s[i + j] | 0x20 : s[i + j]) == w[j])
                j++;
            if (!w[j]) return 1;
        }
    return 0;
}
#endif
#ifdef GERA_LOG_NPC
/* GERA_LOG_NPC builds: only the soldiers' lines (npc_log's "soldier <name>: [c<frame>] ...": the state machine, the
 * behaviours, the movement, the graph), the squads', encounters' and gags' lines, perception / hearing, the player's
 * deaths and checkpoints, the load's [t] marks, the level switches and the watchdog (the soldiers that stand
 * and stare) */
static int log_keep_npc(const char *s, size_t n) {
    if (n >= 3 && s[0] == '[' && s[1] == 't' && s[2] == ' ') return 1;
    static const char *const K[] = { "soldier",      "squad",         "encounter", "npc",         "gag",
                                     "perception",   "hear",          "noise",     "player dies", "checkpoint",
                                     "level switch", "level restart", "session",   "watchdog" };
    for (size_t i = 0; i < n; i++)
        for (unsigned k = 0; k < sizeof K / sizeof K[0]; k++) {
            const char *w = K[k];
            size_t j = 0;
            while (w[j] && i + j < n && ((s[i + j] >= 'A' && s[i + j] <= 'Z') ? s[i + j] | 0x20 : s[i + j]) == w[j])
                j++;
            if (!w[j]) return 1;
        }
    return 0;
}
#endif
#ifdef GERA_LOG_LADDER
/* GERA_LOG_LADDER builds: only the ladders' / zip lines' lines (and the spline table's), the load's [t] marks, the
 * level switches and the watchdog */
static int log_keep_ladder(const char *s, size_t n) {
    if (n >= 3 && s[0] == '[' && s[1] == 't' && s[2] == ' ') return 1;
    static const char *const K[] = { "ladder",  "zip line", "spline",       "level switch",
                                     "session", "watchdog", "player tuning" };
    for (size_t i = 0; i < n; i++)
        for (unsigned k = 0; k < sizeof K / sizeof K[0]; k++) {
            const char *w = K[k];
            size_t j = 0;
            while (w[j] && i + j < n && (s[i + j] | 0x20) == w[j]) j++;
            if (!w[j]) return 1;
        }
    return 0;
}
#endif
static void log_put(const char *s, size_t n) {
#ifdef GERA_LOG_EYE
    if (!log_keep(s, n)) return;
#endif
#ifdef GERA_LOG_LADDER
    if (!log_keep_ladder(s, n)) return;
#endif
#ifdef GERA_LOG_VEH
    if (!log_keep_veh(s, n)) return;
#endif
#ifdef GERA_LOG_NPC
    if (!log_keep_npc(s, n)) return;
#endif
    if (!g_log || !n) return;
    if (!g_lr_on || n > LOGRING / 2) {
        if (g_lr_mtx >= 0) sceKernelLockMutex(g_lr_mtx, 1, NULL);
        if (g_lr_on) log_sync(); /* (an oversized write: keep the order) */
        fwrite(s, 1, n, g_log);
        fflush(g_log);
        if (g_lr_mtx >= 0) sceKernelUnlockMutex(g_lr_mtx, 1);
        return;
    }
    sceKernelLockMutex(g_lr_mtx, 1, NULL);
    while (g_lr_w - g_lr_r + n > LOGRING) {
        sceKernelUnlockMutex(g_lr_mtx, 1);
        sceKernelDelayThread(1000);
        sceKernelLockMutex(g_lr_mtx, 1, NULL);
    }
    uint32_t at = g_lr_w % LOGRING, k = LOGRING - at < n ? LOGRING - at : (uint32_t)n;
    memcpy(g_lr + at, s, k);
    memcpy(g_lr, s + k, n - k);
    __sync_synchronize();
    g_lr_w += (uint32_t)n;
    sceKernelUnlockMutex(g_lr_mtx, 1);
}
static void log_printf(const char *fmt, ...) {
    char b[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n < sizeof b) {
        log_put(b, (size_t)n);
        return;
    }
    char *h = malloc((size_t)n + 1);
    if (!h) {
        log_put(b, sizeof b - 1);
        return;
    }
    va_start(ap, fmt);
    vsnprintf(h, (size_t)n + 1, fmt, ap);
    va_end(ap);
    log_put(h, (size_t)n);
    free(h);
}
static void log_drain(void) { /* the writer: everything taken so far, one write and one flush */
    uint32_t w = g_lr_w, r = g_lr_r;
    __sync_synchronize();
    if (w == r) return;
    while (r != w) {
        uint32_t at = r % LOGRING, k = w - r;
        if (k > LOGRING - at) k = LOGRING - at;
        fwrite(g_lr + at, 1, k, g_log);
        r += k;
    }
    fflush(g_log);
    __sync_synchronize();
    g_lr_r = r;
}
static int log_thread(SceSize args, void *argp) {
    (void)args;
    (void)argp;
    for (;;) {
        log_drain();
        sceKernelDelayThread(4000);
    }
    return 0;
}
static void log_sync(void) { /* wait until the writer has everything (the hang dump, exit) */
    for (int i = 0; i < 2000 && g_lr_on && g_lr_r != g_lr_w; i++) sceKernelDelayThread(1000);
}
static void log_start(void) {
    if (!g_log) return;
    g_lr = malloc(LOGRING);
    g_lr_mtx = sceKernelCreateMutex("gera_log", 0, 0, NULL);
    if (!g_lr || g_lr_mtx < 0) return;
    SceUID th =
        sceKernelCreateThread("gera_log", log_thread, 0x10000100 + 40, 0x4000, 0, SCE_KERNEL_CPU_MASK_USER_ALL, NULL);
    if (th >= 0 && sceKernelStartThread(th, 0, NULL) >= 0) g_lr_on = 1;
}
#endif
#ifdef GERA_PROF
/* the profiler (GERA_PROF builds): each WD() label (and the modules' finer marks, eagl_prof_mark / hk_prof_mark)
 * opens a section that runs to the next label; CPU time per section accumulates and prof_report writes ms per frame
 * to prof.log every 60 frames. The particles' render update and drawing are off in every other window (g_pf_off), to
 * compare the frame time with and without them in the same place. */
#define PF_NLAB 192 /* (was 96, and the creation stages' labels fell past it) */
static const char *g_pf_lab[PF_NLAB];
static uint64_t g_pf_acc[PF_NLAB], g_pf_last, g_pf_t0;
static int g_pf_n, g_pf_cur = -1;
static uint32_t g_pf_lab_lost;
static int g_pf_off, g_pf_win;
static float g_pf_eye[3];
static FILE *g_pf;
/* streaming: the compartment reader (written by its thread) and the main thread's build, by part */
enum {
    SPF_JOBS,
    SPF_PREPS,
    SPF_RWALL,
    SPF_RRUN,
    SPF_RMAX,
    SPF_BUILDS,
    SPF_BUILD,
    SPF_BTEX,
    SPF_BUP,
    SPF_BMINA,
    SPF_BBUF,
    SPF_BSHAD,
    SPF_BMAT,
    SPF_NUP,
    /* the reader's job split: the file read, the .cpt parse, the images (DXT / expanded: time, count,
     * bytes made), the lookups that found nothing, the alpha scan, the vertex arrays */
    SPF_RREAD,
    SPF_PLOAD,
    SPF_PDXT,
    SPF_NDXT,
    SPF_PRAW,
    SPF_NRAW,
    SPF_BRAW,
    SPF_PMISS,
    SPF_PAMIN,
    SPF_PARR,
    SPF_BDRAIN,
    SPF_N
};
static uint64_t g_spf[SPF_N];
/* a streamed slot's texture loop runs (cpt_gpu_build): its uploads are timed */
static int g_spf_build;
extern int tex_pf_on; /* eagl_tex.c: the alpha scan timed while set */
#define SPF_ADD(i, v) __atomic_fetch_add(&g_spf[i], (uint64_t)(v), __ATOMIC_RELAXED)
static uint64_t spf_self_run_us(void) { /* the calling thread's CPU time so far, us (runClocks) */
    SceKernelThreadInfo ti;
    ti.size = sizeof ti;
    return sceKernelGetThreadInfo(sceKernelGetThreadId(), &ti) < 0 ? 0 : (uint64_t)ti.runClocks;
}
/* (profiling) the moving collision hand-off: wall us, the main thread's run us,
 * by ranges, (count), self-checks, differing */
static uint64_t g_ho_pf[6];
static void spf_max(int i, uint64_t v) {
    uint64_t o = __atomic_load_n(&g_spf[i], __ATOMIC_RELAXED);
    while (v > o && !__atomic_compare_exchange_n(&g_spf[i], &o, v, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
    }
}
#ifdef GERA_LOG
static volatile const char *g_wd_pmark; /* the last profiler mark, for the watchdog (logging + profiling builds) */
/* (logging + profiling builds) vitaGL's per-frame circular data pool (vgl.c: 32 MB in one slice per display buffer;
 * a frame past its slice falls back to separate allocations, and when those fail vitaGL sleeps in its garbage
 * collector loop): the bytes each section takes from it, per frame and over the window */
extern uint8_t *circular_data_pool[], *circular_data_pool_ptr[], *circular_data_pool_limit[];
extern int vgl_circular_idx;
static uint64_t g_cp_acc[PF_NLAB];
static uint32_t g_cp_fr[PF_NLAB], g_cp_peak, g_cp_over;
static uint8_t *g_cp_last;
static int g_cp_idx = -1;
static void cp_take(int sec) {
    int i = vgl_circular_idx;
    uint8_t *p = circular_data_pool_ptr[i];
    uint32_t d = i == g_cp_idx && g_cp_last ? (uint32_t)(p - g_cp_last) : (uint32_t)(p - circular_data_pool[i]);
    g_cp_idx = i;
    g_cp_last = p;
    if (sec >= 0) {
        g_cp_acc[sec] += d;
        g_cp_fr[sec] += d;
    }
}
#endif
/* (profiling builds) the stall report: a frame over 300 ms writes one STALL line to prof.log with its wall time, the
 * main thread's own run time (SceKernelThreadInfo runClocks), its preemption / release counts, the sections that took
 * the time and, every 50 ms while the frame was stuck, what the main thread was doing (status, wait type / id,
 * priority, CPU). Wall time much above the run time means the thread was waiting or kept off the CPU, not working. */
static uint64_t g_pf_fr[PF_NLAB], g_pf_fs;
static SceUID g_pf_main = -1;
static SceKernelThreadInfo g_pf_ti0;
#define PF_NSMP 48
static struct {
    uint32_t ms;
    int sec;
    uint32_t st, wt, prio, cpu;
    SceUID wid;
} g_pf_smp[PF_NSMP];
static volatile int g_pf_nsmp;
static int pf_thinfo(SceKernelThreadInfo *ti) {
    memset(ti, 0, sizeof(*ti));
    ti->size = sizeof(*ti);
    return g_pf_main >= 0 ? sceKernelGetThreadInfo(g_pf_main, ti) : -1;
}
/* the soldier creations: while the main thread is in a "characters: a soldier created..." section the
 * sampler looks every 2 ms (status, wait type / id) and prof_frame writes a SPAWN line for a frame with >= 10 ms of
 * them. The stall samples stay every 50 ms past 300 ms. */
#define PS_NSMP 160
static struct {
    uint16_t ms;
    int16_t sec;
    uint32_t st, wt;
    SceUID wid;
} g_ps_smp[PS_NSMP];
static volatile int g_ps_nsmp;
static const char PS_PRE[] = "characters: a soldier created";
static int pf_spawn_sec(int sec) {
    return sec >= 0 && sec < g_pf_n && g_pf_lab[sec] && !strncmp(g_pf_lab[sec], PS_PRE, sizeof(PS_PRE) - 1);
}
static int pf_sampler(SceSize args, void *argp) {
    (void)args;
    (void)argp;
    for (int it = 0;; it++) {
        sceKernelDelayThread(2000);
        uint64_t fs = g_pf_fs, t = sceKernelGetProcessTimeWide();
        int sec = g_pf_cur;
        if (fs && pf_spawn_sec(sec) && g_ps_nsmp < PS_NSMP) {
            SceKernelThreadInfo ti;
            if (pf_thinfo(&ti) >= 0) {
                int k = g_ps_nsmp;
                g_ps_smp[k].ms = (uint16_t)((t - fs) / 1000);
                g_ps_smp[k].sec = (int16_t)sec;
                g_ps_smp[k].st = ti.status;
                g_ps_smp[k].wt = ti.waitType;
                g_ps_smp[k].wid = ti.waitId;
                g_ps_nsmp = k + 1;
            }
        }
        if (it % 25) continue; /* (the stall samples: every 50 ms) */
        if (!fs || t - fs < 300000 || g_pf_nsmp >= PF_NSMP) continue;
        SceKernelThreadInfo ti;
        if (pf_thinfo(&ti) < 0) continue;
        int k = g_pf_nsmp;
        g_pf_smp[k].ms = (uint32_t)((t - fs) / 1000);
        g_pf_smp[k].sec = g_pf_cur;
        g_pf_smp[k].st = ti.status;
        g_pf_smp[k].wt = ti.waitType;
        g_pf_smp[k].wid = ti.waitId;
        g_pf_smp[k].prio = (uint32_t)ti.currentPriority;
        g_pf_smp[k].cpu = (uint32_t)ti.currentCpuId;
        g_pf_nsmp = k + 1;
    }
    return 0;
}
/* every thread's CPU time per window (runClocks), its affinity mask and core moves; for a thread not pinned
 * to one core, the cores it was seen running on (a 2 ms sampler) split its time. prof_report prints them and each
 * core's load: the pinned threads' time plus the unpinned threads' split. */
#define PT_MAX 20
static struct {
    const char *name;
    volatile SceUID uid;
    uint64_t run0;
    int moves0, mask;
    volatile uint32_t smp[4];
} g_pt[PT_MAX];
static volatile int g_npt;
static void prof_watch(const char *name, SceUID uid) { /* (main thread) again by name: the new uid */
    if (uid < 0) return;
    int i = 0;
    while (i < g_npt && strcmp(g_pt[i].name, name)) i++;
    if (i == PT_MAX) return;
    SceKernelThreadInfo ti;
    memset(&ti, 0, sizeof ti);
    ti.size = sizeof ti;
    int ok = sceKernelGetThreadInfo(uid, &ti) >= 0;
    g_pt[i].name = name;
    g_pt[i].run0 = ok ? (uint64_t)ti.runClocks : 0;
    g_pt[i].moves0 = ok ? ti.changeCpuCount : 0;
    g_pt[i].mask = ok ? ti.currentCpuAffinityMask : 0;
    for (int c = 0; c < 4; c++) g_pt[i].smp[c] = 0;
    __sync_synchronize();
    g_pt[i].uid = uid;
    if (i == g_npt) {
        __sync_synchronize();
        g_npt = i + 1;
    }
}
static int pt_pinned(int mask) { /* the one user core a mask allows, else -1 */
    int m = mask & SCE_KERNEL_CPU_MASK_USER_ALL;
    return m == SCE_KERNEL_CPU_MASK_USER_0   ? 0
           : m == SCE_KERNEL_CPU_MASK_USER_1 ? 1
           : m == SCE_KERNEL_CPU_MASK_USER_2 ? 2
                                             : -1;
}
static int pt_sampler(SceSize args, void *argp) { /* the unpinned threads' cores while they run */
    (void)args;
    (void)argp;
    for (;;) {
        sceKernelDelayThread(2000);
        int n = g_npt;
        for (int i = 0; i < n; i++) {
            if (pt_pinned(g_pt[i].mask) >= 0) continue;
            SceKernelThreadInfo ti;
            ti.size = sizeof ti;
            if (sceKernelGetThreadInfo(g_pt[i].uid, &ti) < 0 || ti.status != SCE_THREAD_RUNNING) continue;
            if (ti.currentCpuId >= 0 && ti.currentCpuId < 4) g_pt[i].smp[ti.currentCpuId]++;
        }
    }
    return 0;
}
/* the CPU each core's pinned threads used in each frame (runClocks, from one frame's
 * end to the next), against one v-blank: what a frame would have to fit in at 60 fps. The busiest frames matter there:
 * the mixer works in 10.67 ms buffers, so a 16.7 ms frame holds one or two of them. A thread still running at the
 * reading counts up to its last switch. */
enum { FB_C0, FB_C1, FB_C2, FB_MIX, FB_RT, FB_N };
static const char *const FB_NAME[FB_N] = { "core 0", "core 1", "core 2", "mixer", "render thread" };
#define FB_CAP 64
static uint32_t g_fb[FB_N][FB_CAP];
static int g_fb_n;
static uint32_t g_fb_pre0;
static void fb_frame(void) {
    static struct {
        SceUID uid;
        uint64_t run;
    } last[PT_MAX];
    uint32_t sum[FB_N] = { 0 };
    int fresh = 0;
    for (int i = 0; i < g_npt; i++) {
        int c = pt_pinned(g_pt[i].mask);
        SceUID u = g_pt[i].uid;
        if (c < 0) continue;
        SceKernelThreadInfo ti;
        ti.size = sizeof ti;
        if (sceKernelGetThreadInfo(u, &ti) < 0) continue;
        uint64_t run = (uint64_t)ti.runClocks;
        uint32_t d = (uint32_t)(run - last[i].run);
        if (last[i].uid != u) {
            last[i].uid = u;
            d = 0;
            fresh = 1;
        }
        last[i].run = run;
        sum[FB_C0 + c] += d;
        if (!strcmp(g_pt[i].name, "mixer"))
            sum[FB_MIX] += d;
        else if (!strcmp(g_pt[i].name, "gera_rt"))
            sum[FB_RT] += d;
    }
    if (fresh || g_fb_n >= FB_CAP) return; /* (a thread first seen: no full frame yet) */
    for (int k = 0; k < FB_N; k++) g_fb[k][g_fb_n] = sum[k];
    g_fb_n++;
}
static void fb_report(FILE *f, int fps60) {
    fprintf(f, " 60 FPS Mode %s; frames by v-blanks 1/2/3/4/5+: %u/%u/%u/%u/%u |", fps60 ? "ON" : "OFF",
            (unsigned)fp_hist[1], (unsigned)fp_hist[2], (unsigned)fp_hist[3], (unsigned)fp_hist[4],
            (unsigned)(fp_hist[5] + fp_hist[6] + fp_hist[7]));
#ifndef GERA_GPUPROF
    memset(fp_hist, 0, sizeof(fp_hist)); /* (GPU profile builds: their own line below resets it) */
#endif
    int n = g_fb_n;
    g_fb_n = 0;
    if (n > 0) {
        fprintf(f, " CPU per frame, ms (mean / 95%% / max; frames over 16.68 of %d):", n);
        for (int k = 0; k < FB_N; k++) {
            uint64_t t = 0;
            int over = 0;
            for (int i = 0; i < n; i++) {
                t += g_fb[k][i];
                over += g_fb[k][i] > 16683;
            }
            qsort(g_fb[k], (size_t)n, sizeof(uint32_t), cmp_u32);
            fprintf(f, " %s %.2f / %.2f / %.2f (%d);", FB_NAME[k], t / 1000.0 / n,
                    g_fb[k][(n * 95 + 99) / 100 - 1] / 1000.0, g_fb[k][n - 1] / 1000.0, over);
        }
    }
    SceKernelThreadInfo ti;
    memset(&ti, 0, sizeof ti);
    ti.size = sizeof ti;
    if (rq_thread_uid() >= 0 && sceKernelGetThreadInfo(rq_thread_uid(), &ti) >= 0) {
        fprintf(f, " render thread preempted %u times;", (unsigned)(ti.threadPreemptCount - g_fb_pre0));
        g_fb_pre0 = ti.threadPreemptCount;
    }
    fprintf(f, " |");
}
static void prof_stall_init(void) {
    g_pf_main = sceKernelGetThreadId();
    gp_init();
    prof_watch("main", g_pf_main);
    {
        SceUID th = sceKernelCreateThread("gera_pft", pt_sampler, 0x40, 0x2000, 0, SCE_KERNEL_CPU_MASK_USER_ALL, NULL);
        if (th >= 0 && sceKernelStartThread(th, 0, NULL) >= 0) prof_watch("sampler", th);
    }
    pf_thinfo(&g_pf_ti0);
    g_pf_fs = sceKernelGetProcessTimeWide();
    SceUID th =
        sceKernelCreateThread("gera_pfs", pf_sampler, 0x10000100 - 8, 0x2000, 0, SCE_KERNEL_CPU_MASK_USER_ALL, NULL);
    if (th >= 0 && sceKernelStartThread(th, 0, NULL) >= 0) prof_watch("stall sampler", th);
}
/* prof.log written by a low-priority thread: the reports go into a 512 KB ring (a FILE through fwopen) and
 * the thread writes and flushes them. Written on the main thread, a report's flush waited 2.2 s behind the compartment
 * reader's memory-card reads. A full ring drops the text and counts it. */
#define PFW_N (512 * 1024)
static char *g_pfw;
static volatile uint32_t g_pfw_head, g_pfw_tail, g_pfw_lost;
static FILE *g_pfw_file;
static int pfw_write(void *c, const char *b, int n) {
    (void)c;
    uint32_t h = g_pfw_head, t = __atomic_load_n(&g_pfw_tail, __ATOMIC_ACQUIRE);
    if ((uint32_t)n > PFW_N - (h - t)) {
        g_pfw_lost += (uint32_t)n;
        return n;
    }
    for (int i = 0; i < n; i++) g_pfw[(h + (uint32_t)i) % PFW_N] = b[i];
    __atomic_store_n(&g_pfw_head, h + (uint32_t)n, __ATOMIC_RELEASE);
    return n;
}
static int pfw_thread(SceSize args, void *argp) {
    (void)args;
    (void)argp;
    uint32_t lost = 0;
    for (;;) {
        uint32_t t = g_pfw_tail, h = __atomic_load_n(&g_pfw_head, __ATOMIC_ACQUIRE);
        if (t == h) {
            if (g_pfw_lost != lost) {
                lost = g_pfw_lost;
                fprintf(g_pfw_file, "\n(prof.log: %u bytes dropped, the ring was full)\n", (unsigned)lost);
                fflush(g_pfw_file);
            }
            sceKernelDelayThread(50000);
            continue;
        }
        uint32_t a = t % PFW_N, len = h - t;
        if (a + len > PFW_N) len = PFW_N - a;
        fwrite(g_pfw + a, 1, len, g_pfw_file);
        __atomic_store_n(&g_pfw_tail, t + len, __ATOMIC_RELEASE);
        if (__atomic_load_n(&g_pfw_head, __ATOMIC_ACQUIRE) == t + len) fflush(g_pfw_file);
    }
    return 0;
}
static FILE *pf_open(void) {
    g_pfw_file = fopen("ux0:data/GERA/prof.log", "w");
    if (!g_pfw_file) return NULL;
    g_pfw = malloc(PFW_N);
    SceUID th = g_pfw ? sceKernelCreateThread("gera_pfw", pfw_thread, 0x10000100 + 50, 0x4000, 0,
                                              SCE_KERNEL_CPU_MASK_USER_ALL, NULL)
                      : -1;
    /* (direct) */
    if (th < 0 || sceKernelStartThread(th, 0, NULL) < 0) {
        free(g_pfw);
        g_pfw = NULL;
        return g_pfw_file;
    }
    prof_watch("prof.log writer", th);
    FILE *f = fwopen(NULL, pfw_write);
    if (!f) return g_pfw_file; /* (the thread idles) */
    setvbuf(f, NULL, _IOFBF, 16384);
    return f;
}
#ifdef GERA_GPUPROF
static void gp_spike_frame(int frame, uint64_t wall, uint32_t run_us);
#endif
static void prof_frame(int frame) {
#ifdef GERA_RENDER_THREAD
    /* the next frame's skipped uniforms checked against rq's model of the written values, every 16th frame
     * (render-thread builds: the GL calls go through rq's functions, which keep the model) */
    {
        extern int g_uc_check;
        g_uc_check = (frame + 1) % 16 == 0;
        if (g_uc_check) rq_unif_model_reset();
        rq_unif_model_on = g_uc_check;
    }
#endif
    uint64_t t = sceKernelGetProcessTimeWide(), wall = g_pf_fs ? t - g_pf_fs : 0;
    SceKernelThreadInfo ti;
    int ok = pf_thinfo(&ti) >= 0;
    fb_frame();
    if (wall > 300000) {
        if (!g_pf) {
            g_pf = pf_open();
            g_pf_t0 = t;
            g_pf_win = frame;
        }
        if (g_pf) {
            fprintf(
                g_pf,
                "STALL f%d: wall %.0f ms, main thread run %.0f ms, preempted %u, released %u, cpu moves %d; sections:",
                frame, wall / 1000.0, ok ? (double)(ti.runClocks - g_pf_ti0.runClocks) / 1000.0 : -1.0,
                ok ? ti.threadPreemptCount - g_pf_ti0.threadPreemptCount : 0,
                ok ? ti.threadReleaseCount - g_pf_ti0.threadReleaseCount : 0,
                ok ? ti.changeCpuCount - g_pf_ti0.changeCpuCount : 0);
            for (int i = 0; i < g_pf_n; i++)
                if (g_pf_fr[i] >= 20000) fprintf(g_pf, " %s %.0f;", g_pf_lab[i], g_pf_fr[i] / 1000.0);
            fprintf(g_pf, " | samples (ms: section status/wait type/wait id prio cpu):");
            for (int k = 0; k < g_pf_nsmp; k++)
                fprintf(g_pf, " %u: %s %x/%x/%x %x %u;", (unsigned)g_pf_smp[k].ms,
                        g_pf_smp[k].sec >= 0 && g_pf_smp[k].sec < g_pf_n ? g_pf_lab[g_pf_smp[k].sec] : "-",
                        (unsigned)g_pf_smp[k].st, (unsigned)g_pf_smp[k].wt, (unsigned)g_pf_smp[k].wid,
                        (unsigned)g_pf_smp[k].prio, (unsigned)g_pf_smp[k].cpu);
            fprintf(g_pf, "\n");
            fflush(g_pf);
        }
    }
    { /* SPAWN: a frame with >= 10 ms of soldier creation: its stages and what the main thread did */
        uint64_t sp = 0;
        for (int i = 0; i < g_pf_n; i++)
            if (pf_spawn_sec(i)) sp += g_pf_fr[i];
        if (sp >= 10000) {
            if (!g_pf) {
                g_pf = pf_open();
                g_pf_t0 = t;
                g_pf_win = frame;
            }
            if (g_pf) {
                fprintf(g_pf, "SPAWN f%d: wall %.1f ms, main thread run %.1f ms, creation %.1f ms; stages:", frame,
                        wall / 1000.0, ok ? (double)(ti.runClocks - g_pf_ti0.runClocks) / 1000.0 : -1.0, sp / 1000.0);
                for (int i = 0; i < g_pf_n; i++)
                    if (pf_spawn_sec(i) && g_pf_fr[i] >= 100)
                        fprintf(g_pf, " %s %.2f;",
                                g_pf_lab[i][sizeof(PS_PRE) - 1] == ':' ? g_pf_lab[i] + sizeof(PS_PRE) + 1 : "(lookups)",
                                g_pf_fr[i] / 1000.0);
                /* the 2 ms samples, grouped by stage, status, wait type and wait object (named when it is a semaphore,
                 * mutex or event flag) */
                int n = g_ps_nsmp;
                uint8_t done[PS_NSMP];
                memset(done, 0, sizeof(done));
                fprintf(g_pf, " | samples (2 ms each; stage status/wait type/wait object x count):");
                for (int a = 0; a < n; a++) {
                    if (done[a]) continue;
                    int c = 0;
                    for (int b = a; b < n; b++)
                        if (!done[b] && g_ps_smp[b].sec == g_ps_smp[a].sec && g_ps_smp[b].st == g_ps_smp[a].st &&
                            g_ps_smp[b].wt == g_ps_smp[a].wt && g_ps_smp[b].wid == g_ps_smp[a].wid) {
                            done[b] = 1;
                            c++;
                        }
                    char nm[40] = "";
                    SceUID w = g_ps_smp[a].wid;
                    if (w > 0) {
                        SceKernelSemaInfo si;
                        SceKernelMutexInfo mi;
                        SceKernelEventFlagInfo ei;
                        si.size = sizeof si;
                        mi.size = sizeof mi;
                        ei.size = sizeof ei;
                        if (sceKernelGetSemaInfo(w, &si) >= 0)
                            snprintf(nm, sizeof nm, "sema %s", si.name);
                        else if (sceKernelGetMutexInfo(w, &mi) >= 0)
                            snprintf(nm, sizeof nm, "mutex %s", mi.name);
                        else if (sceKernelGetEventFlagInfo(w, &ei) >= 0)
                            snprintf(nm, sizeof nm, "evf %s", ei.name);
                    }
                    int sec = g_ps_smp[a].sec;
                    const char *l = sec >= 0 && sec < g_pf_n ? g_pf_lab[sec] : "-";
                    if (pf_spawn_sec(sec)) l = l[sizeof(PS_PRE) - 1] == ':' ? l + sizeof(PS_PRE) + 1 : "(lookups)";
                    fprintf(g_pf, " %s %x/%x/%x%s%s x%d;", l, (unsigned)g_ps_smp[a].st, (unsigned)g_ps_smp[a].wt,
                            (unsigned)w, nm[0] ? " " : "", nm, c);
                }
                fprintf(g_pf, "\n");
                fflush(g_pf);
            }
        }
        g_ps_nsmp = 0;
    }
#ifndef GERA_GPUPROF
    /* HITCH: a frame of 100..300 ms (longer: STALL; GPU profile builds: their SPIKE lines) other than a report
     * frame: its wall and run time and its 8 largest sections */
    if (wall >= 100000 && wall < 300000 && frame % 60 > 1) { /* (the report: frames 0 / 1 mod 60) */
        if (!g_pf) {
            g_pf = pf_open();
            g_pf_t0 = t;
            g_pf_win = frame;
        }
        if (g_pf) {
            fprintf(g_pf, "HITCH f%d: wall %.1f ms, main thread run %.1f ms; sections:", frame, wall / 1000.0,
                    ok ? (double)(ti.runClocks - g_pf_ti0.runClocks) / 1000.0 : -1.0);
            uint8_t used[PF_NLAB];
            memset(used, 0, sizeof(used));
            for (int k = 0; k < 8; k++) {
                int b = -1;
                for (int i = 0; i < g_pf_n; i++)
                    if (!used[i] && g_pf_fr[i] && (b < 0 || g_pf_fr[i] > g_pf_fr[b])) b = i;
                if (b < 0 || g_pf_fr[b] < 500) break;
                used[b] = 1;
                fprintf(g_pf, " %s %.1f;", g_pf_lab[b], g_pf_fr[b] / 1000.0);
            }
            fprintf(g_pf, "\n");
            fflush(g_pf);
        }
    }
#endif
#ifdef GERA_GPUPROF
    gp_spike_frame(frame, wall, ok ? (uint32_t)(ti.runClocks - g_pf_ti0.runClocks) : 0);
#endif
    memset(g_pf_fr, 0, sizeof(g_pf_fr));
    g_pf_nsmp = 0;
    if (ok) g_pf_ti0 = ti;
    g_pf_fs = sceKernelGetProcessTimeWide();
}
/* a module's own prof.log line (eagl_script's VOL lines) */
static void prof_note(const char *line) {
    if (!g_pf) {
        g_pf = pf_open();
        g_pf_t0 = sceKernelGetProcessTimeWide();
    }
    if (g_pf) {
        fprintf(g_pf, "%s\n", line);
        fflush(g_pf);
    }
}
static void prof_mark(const char *w) {
    uint64_t t = sceKernelGetProcessTimeWide();
    gp_section(w); /* (GERA_GPUPROF) the GPU profiler's labels */
#ifdef GERA_LOG
    g_wd_pmark = w;
    cp_take(g_pf_cur);
#endif
    if (g_pf_cur >= 0) {
        g_pf_acc[g_pf_cur] += t - g_pf_last;
        g_pf_fr[g_pf_cur] += t - g_pf_last;
    }
    g_pf_last = t;
    int i = 0;
    while (i < g_pf_n && g_pf_lab[i] != w) i++;
    if (i == g_pf_n && g_pf_n < PF_NLAB)
        g_pf_lab[g_pf_n++] = w;
    else if (i == g_pf_n)
        g_pf_lab_lost++; /* (reported in the window line) */
    g_pf_cur = i < PF_NLAB ? i : -1;
}
static unsigned prof_ndyn(void); /* (below: the collision world) */
static uint32_t g_ptw[4];        /* (below: the particle trim) */
/* (below: the particle jobs) jobs, ready (used), made by the draw, run by the draw as jobs, frames
 * with both buffers held,
 * made by the draw after the 3 ms wait, left out (arena) */
static uint32_t g_pj_stat[9];
static int g_nf16, g_nndp; /* (below: the level programs) */
/* (below: the particles' vertex ring) flushes through the ring / through glBufferData */
static uint32_t g_pr_stat[2];
#ifdef GERA_GPUPROF
/* the GPU profile's windows in a cycle (GERA_GPUPROF_AB): 0 as shipped; 1 SPLIT: the display scene ended at
 * the level draw's pass boundaries (gp_split), so each pass's GPU time is its own scene's (each split adds a store and
 * a load of the frame: compare with the normal windows). (the third window, the GPU at 222 MHz, removed: GERA sets no
 * clock.) */
static int g_gp_phase;
/* the particles' fill: each quad of a batch through its pass's mvp (g_gp_mvp), clipped to the near plane
 * and to the screen, its area in pixels: per frame (g_gp_fr_area, for the spike records) and per window by definition
 * (g_gp_pd: ObjectType, texture, RenderType). An upper bound of what the GPU shades: the depth test isn't counted. */
static const float *g_gp_mvp;
static double g_gp_parea, g_gp_pamax, g_gp_fr_area;
static uint32_t g_gp_pq;
#define GP_PD 96
static struct {
    uint32_t def;
    const char *tex;
    int rt;
    uint32_t quads;
    double area;
} g_gp_pd[GP_PD];
static int g_gp_npd;
/* frames over 50 ms (3+ v-blanks): what they did, written at a later report once the GPU has finished them */
#define GP_SP 64
typedef struct {
    int frame;
    uint32_t wall_us, run_us;
    int nsys, nquads, spawned;
    float fill;
    uint32_t nprog, prog_us, ntex, tex_us;
    char top[200];
} GpSpike;
static GpSpike g_gp_sp[GP_SP];
static int g_gp_nsp;
static uint32_t g_gp_sp_lost;
static int g_gp_prev_nsys = -1;
static const char *const g_gp_mode[2] = { "normal", "SPLIT" };
#endif
#ifdef GERA_DRAWPROF
static void dp_report(FILE *f, int n);
#endif
static void prof_report(int frame, int nsys, int nquads, int nsol) {
    uint64_t t = sceKernelGetProcessTimeWide();
    if (!g_pf) {
        g_pf = pf_open();
        g_pf_t0 = t;
        g_pf_win = frame;
        if (g_pf)
            fprintf(g_pf, "shaders: %d of 6 level fragment programs in half precision, %d no-discard twins\n", g_nf16,
                    g_nndp);
        {
            extern void main_core_report(FILE * f);
            if (g_pf) main_core_report(g_pf);
        }
        return;
    }
    int n = frame - g_pf_win;
    if (n <= 0) return;
    double sec = (t - g_pf_t0) / 1e6;
    int hb, ha, hc, hp;
    hk_stats(&hb, &ha, &hc, &hp, NULL);
    unsigned st = hk_pfc[HK_PF_STEPS] ? hk_pfc[HK_PF_STEPS] : 1;
    fprintf(
        g_pf,
        "f%d %s %s %.1f fps (%.1f ms/frame) eye %.1f %.1f %.1f | %d systems %d quads, %d soldiers | physics now %d "
        "bodies (%d active), %d contacts (%d points); per frame %.2f steps; per step %.1f bodies vs world (%.0f triangles), "
        "%.1f pairs (%.0f leaf pairs), %.1f part pairs (%.0f parts), %.0f points |",
        frame, g_pf_off ? "PARTICLES OFF" : "particles on", coll_prof_slow ? "COLL OLD" : "coll new", n / sec,
        sec * 1000.0 / n, g_pf_eye[0], g_pf_eye[1], g_pf_eye[2], nsys, nquads, nsol, hb, ha, hc, hp,
        (double)hk_pfc[HK_PF_STEPS] / n, (double)hk_pfc[HK_PF_STATIC] / st, (double)hk_pfc[HK_PF_TRIS] / st,
        (double)hk_pfc[HK_PF_PAIRS] / st, (double)hk_pfc[HK_PF_LEAVES] / st, (double)hk_pfc[HK_PF_KEYED] / st,
        (double)hk_pfc[HK_PF_KIDS] / st, (double)hk_pfc[HK_PF_POINTS] / st);
    fprintf(
        g_pf,
        " world per step: %.0f moving triangles tested (old path only), %.0f static keys, %.0f agent compares, %.1f agents made, "
        "%.1f refused (full), %.0f pool slot steps, %.0f id map steps; %u moving triangles now |",
        (double)hk_pfc[HK_PF_DYN] / st, (double)hk_pfc[HK_PF_QSTATIC] / st, (double)hk_pfc[HK_PF_AGSCAN] / st,
        (double)hk_pfc[HK_PF_AGNEW] / st, (double)hk_pfc[HK_PF_AGFULL] / st, (double)hk_pfc[HK_PF_SLOT] / st,
        (double)hk_pfc[HK_PF_MAP] / st, prof_ndyn());
    fprintf(g_pf, " islands: %.1f per step |", (double)hk_pfc[HK_PF_ISL] / st);
    memset(hk_pfc, 0, sizeof(hk_pfc));
    fprintf(
        g_pf,
        " particle jobs per frame: %.1f, %.1f used ready-made (%.1f of all jobs run by the draw as jobs), %.1f made in the "
        "draw (%.2f after the 3 ms wait), %.2f frames with both buffers held, %.1f left out (arena) |",
        (double)g_pj_stat[0] / n, (double)g_pj_stat[1] / n, (double)g_pj_stat[3] / n, (double)g_pj_stat[2] / n,
        (double)g_pj_stat[5] / n, (double)g_pj_stat[4] / n, (double)g_pj_stat[6] / n);
    { /* the main thread's cores in this window (main_core_apply) */
        extern int g_main_pin_now(void);
        fprintf(g_pf, " main thread: %s |", g_main_pin_now() ? "pinned to core 0" : "any user core");
    }
    /* the render queue (rq.h): frames recorded for the render thread, per frame its
     * commands / KB, the render thread's replay time (vitaGL's work and its GPU waits), the main thread's waits on it
     * (drains for synchronous calls, one frame ahead, ring full) */
    {
        RqStats q;
        rq_stats(&q, 1);
        uint32_t fr = q.frames_threaded + q.frames_direct;
        double nf = fr ? (double)fr : 1.0;
        fprintf(
            g_pf,
            " render thread: %s, %u of %u frames threaded; per frame %.0f commands, %.0f KB, replay %.2f ms, main waits: "
            "%.1f drains %.2f ms, ahead %.2f ms, ring full %.2f ms; peak %u KB, %u too big, %u client arrays |",
            !rq_running()  ? "not running"
            : rq_enabled() ? "on"
                           : "OFF",
            q.frames_threaded, fr, q.cmds / nf, q.words * 4.0 / 1024.0 / nf, q.rt_busy_us / 1000.0 / nf, q.syncs / nf,
            q.sync_wait_us / 1000.0 / nf, q.throttle_wait_us / 1000.0 / nf, q.space_wait_us / 1000.0 / nf,
            q.ring_peak_words / 256u, q.big_direct, q.client_arrays);
        fprintf(g_pf, " particle vertex ring: %.1f flushes a frame, %.2f by glBufferData (did not fit) |",
                (g_pr_stat[0] + g_pr_stat[1]) / nf, g_pr_stat[1] / nf);
        g_pr_stat[0] = g_pr_stat[1] = 0;
    }
    fprintf(g_pf, " particle systems in pieces: %.2f per frame, %.1f pieces each |", (double)g_pj_stat[7] / n,
            g_pj_stat[7] ? (double)g_pj_stat[8] / g_pj_stat[7] : 0.0);
    fprintf(g_pf, " particle trim per frame: %.1f batches by the jobs (%.1f quads trimmed), %.1f in the draw (%.1f) |",
            (double)g_ptw[0] / n, (double)g_ptw[2] / n, (double)g_ptw[1] / n, (double)g_ptw[3] / n);
    memset(g_ptw, 0, sizeof(g_ptw));
    memset(g_pj_stat, 0, sizeof(g_pj_stat));
    { /* the collision rays: per frame, moving triangles tested per ray, their time */
        extern uint64_t coll_ray_pfc[3];
        fprintf(g_pf, " rays: %.1f per frame, %.0f moving triangles tested each, %.3f ms a frame in all |",
                (double)coll_ray_pfc[0] / n, coll_ray_pfc[0] ? (double)coll_ray_pfc[1] / coll_ray_pfc[0] : 0.0,
                (double)coll_ray_pfc[2] / 1000.0 / n);
        coll_ray_pfc[0] = coll_ray_pfc[1] = coll_ray_pfc[2] = 0;
        /* the rays by caller: per frame rays, ms in all / static bodies / moving triangles,
         * moving triangles tested, static bodies cast and those (ms) beyond the final hit, moving triangles tested in
         * runs beyond it, hits and their mean fraction */
        {
            static const char *const TN[COLL_RAY_TAGS] = { "other",   "HUD aim",           "easy aim",
                                                           "bullets", "NPC sight / cover", "floor" };
            fprintf(
                g_pf,
                " rays by caller (per frame: rays, ms all / static / moving, moving tris, bodies cast, beyond the hit: bodies "
                "(ms), moving tris; hits, mean hit fraction):");
            for (int t = 0; t < COLL_RAY_TAGS; t++) {
                const uint64_t *q = coll_ray_split[t];
                if (!q[0]) continue;
                fprintf(g_pf, " [%s] %.2f, %.3f / %.3f / %.3f, %.0f, %.1f, %.1f (%.3f), %.0f; %.2f, %.3f;", TN[t],
                        (double)q[0] / n, q[1] / 1000.0 / n, q[2] / 1000.0 / n, q[3] / 1000.0 / n, (double)q[4] / n,
                        (double)q[5] / n, (double)q[6] / n, q[7] / 1000.0 / n, (double)q[8] / n, (double)q[9] / n,
                        q[9] ? q[10] / 1000.0 / q[9] : 0.0);
            }
            fprintf(g_pf, " |");
            memset(coll_ray_split, 0, sizeof(coll_ray_split));
        }
    }
    { /* the script's AI update: GEAR conditions and the name lookups behind them */
        extern uint64_t eagl_script_pfc[6], eagl_gear_pfc[2];
        fprintf(
            g_pf,
            " script AI per frame: %.1f GEAR conditions, %.1f name lookups scanning %.0f entities, %.1f GEAR name CRCs "
            "(%.0f characters); %.0f script entities |",
            (double)eagl_script_pfc[0] / n, (double)eagl_script_pfc[1] / n, (double)eagl_script_pfc[3] / n,
            (double)eagl_gear_pfc[0] / n, (double)eagl_gear_pfc[1] / n, (double)eagl_script_pfc[5] / n);
        memset(eagl_script_pfc, 0, sizeof(eagl_script_pfc));
        memset(eagl_gear_pfc, 0, sizeof(eagl_gear_pfc));
        { /* the bullets' update split (eagl_char.c BPF) */
            extern uint64_t eagl_bpf[24];
            const uint64_t *q = eagl_bpf;
            double f = 1000.0 * n;
            fprintf(
                g_pf,
                " bullets per frame: %.2f stepped (the player's %.2f, soldiers' %.2f, others' %.2f), %.2f casts; world ray %.3f ms, "
                "other targets %.3f; world hits %.2f: effects %.3f (%.2f systems), decals %.3f, sounds %.3f, AI noise %.3f; soldier hits %.2f: %.3f, "
                "on the player %.3f, object hits %.2f: %.3f, other hits %.3f; %.1f timed regions |",
                (double)q[10] / n, (double)q[17] / n, (double)q[18] / n, (double)q[19] / n, (double)q[11] / n, q[0] / f,
                q[1] / f, (double)q[12] / n, q[2] / f, (double)q[15] / n, q[3] / f, q[4] / f, q[5] / f,
                (double)q[13] / n, q[6] / f, q[7] / f, (double)q[14] / n, q[8] / f, q[9] / f, (double)q[16] / n);
            memset(eagl_bpf, 0, sizeof(eagl_bpf));
        }
        { /* the script passes' entity lists (elists_check) */
            extern uint32_t eagl_script_list_chk[2];
            fprintf(g_pf, " script entity lists: self-check %u of %u differ |", (unsigned)eagl_script_list_chk[1],
                    (unsigned)eagl_script_list_chk[0]);
        }
    }
    {                         /* the soldiers' skin worker (skinjob.h) */
        static SkjStats last; /* (the window's: the totals minus the last window's) */
        SkjStats k = skj_stats;
        k.queued -= last.queued;
        k.by_worker -= last.by_worker;
        k.main_queued -= last.main_queued;
        k.main_running -= last.main_running;
        k.not_queued -= last.not_queued;
        k.submit_us -= last.submit_us;
        k.sync_us -= last.sync_us;
        k.slots_busy -= last.slots_busy;
        k.handed -= last.handed;
        k.copied -= last.copied;
        k.early -= last.early;
        last = skj_stats;
        fprintf(
            g_pf,
            " skin worker per frame: %.1f queued, %.1f by the worker, %.2f still queued at the draw and %.2f in progress "
            "(both done by the main thread), %.2f not queued, %.2f slots held by abandoned jobs; main thread: queueing %.3f ms, "
            "sync %.3f ms |",
            (double)k.queued / n, (double)k.by_worker / n, (double)k.main_queued / n, (double)k.main_running / n,
            (double)k.not_queued / n, (double)k.slots_busy / n, k.submit_us / 1000.0 / n, k.sync_us / 1000.0 / n);
        fprintf(g_pf,
                " skin sync per frame: %.1f buffers handed over, %.1f copied; %.2f stages put in place early for their "
                "silhouettes |",
                (double)k.handed / n, (double)k.copied / n, (double)k.early / n);
    }
    { /* hud_marks' cell walks (quads whose marks were not kept) and the walk's self-check */
        extern uint32_t g_hm_pf[4];
        fprintf(g_pf, " HUD marks per frame: %.2f quads walked, %.0f cells; self-check: %u cells checked, %u differ |",
                (double)g_hm_pf[0] / n, (double)g_hm_pf[1] / n, (unsigned)g_hm_pf[2], (unsigned)g_hm_pf[3]);
        g_hm_pf[0] = g_hm_pf[1] = 0;
    }
    { /* the level draws' uniforms (cpt_draw_mesh): sent, or skipped where the program held the value */
        extern uint32_t g_uc_pf[6];
        extern int g_unifskip_on;
        fprintf(
            g_pf,
            " level draw uniforms (UNIFSKIP %s) per frame: %.1f sent, %.1f skipped; self-check: %u skips checked, %u differ, "
            "%u unknown |",
            g_unifskip_on ? "on" : "OFF", (double)g_uc_pf[0] / n, (double)g_uc_pf[1] / n, (unsigned)g_uc_pf[2],
            (unsigned)g_uc_pf[3], (unsigned)g_uc_pf[4]);
        g_uc_pf[0] = g_uc_pf[1] = 0; /* (the self-check's counts: the run's) */
    }
    { /* the animated objects' update by part, the material animations ("objects_step") */
        extern uint64_t eagl_obj_pf[24];
        extern int eagl_obj_sleep_off;
        extern uint32_t eagl_obj_sleep_chk[2];
        extern char eagl_obj_sleep_bad[64];
        /* the pose loop timed whole (the per-object marks cost ~1.4 us an object in timer calls); the asleep
         * objects (eagl_obj.c obj_quiet) skipped */
        fprintf(
            g_pf,
            " animated objects per frame (OBJSLEEP %s): poses and repose %.3f ms (%.1f objects visited alive, "
            "%.1f asleep skipped, %.1f re-posed), attachments %.3f, dyn_rebuild %.2f, keyframe %.2f; asleep self-check %u of %u "
            "differ%s%s; material animations %.1f of %d (%.1f the same, %.1f only moved) |",
            eagl_obj_sleep_off ? "OFF" : "ON", eagl_obj_pf[0] / 1000.0 / n, (double)eagl_obj_pf[5] / n,
            (double)eagl_obj_pf[15] / n, (double)eagl_obj_pf[6] / n, eagl_obj_pf[2] / 1000.0 / n,
            eagl_obj_pf[3] / 1000.0 / n, eagl_obj_pf[4] / 1000.0 / n, (unsigned)eagl_obj_sleep_chk[1],
            (unsigned)eagl_obj_sleep_chk[0], eagl_obj_sleep_chk[1] ? ", last " : "",
            eagl_obj_sleep_chk[1] ? eagl_obj_sleep_bad : "", (double)eagl_obj_pf[7] / n, eagl_matanim_count(),
            (double)eagl_obj_pf[8] / n, (double)eagl_obj_pf[9] / n);
        eagl_obj_sleep_chk[0] = eagl_obj_sleep_chk[1] = 0;
        extern uint64_t coll_dyn_pf[4];
        fprintf(
            g_pf,
            " moving collision hand-off per frame: %.1f triangles in, %.1f slots kept, %.1f sin^2 kept; its code %.3f ms "
            "wall, the main thread ran %.3f ms of it |",
            (double)coll_dyn_pf[2] / n, (double)coll_dyn_pf[0] / n, (double)coll_dyn_pf[1] / n, g_ho_pf[0] / 1000.0 / n,
            g_ho_pf[1] / 1000.0 / n);
        fprintf(g_pf,
                " hand-offs by changed ranges: %.2f per frame, %.1f triangles each frame; self-check %u of %u differ |",
                (double)g_ho_pf[2] / n, (double)coll_dyn_pf[3] / n, (unsigned)g_ho_pf[5], (unsigned)g_ho_pf[4]);
        g_ho_pf[0] = g_ho_pf[1] = g_ho_pf[2] = 0;
        memset(coll_dyn_pf, 0, sizeof(coll_dyn_pf));
        { /* the soldiers' graph update split (eagl_anim.h GPF; each timed region costs ~1.4 us of timer calls) */
            extern uint64_t eagl_gpf[20];
            const uint64_t *g = eagl_gpf;
            fprintf(
                g_pf,
                " soldiers' graph per frame: sampling %.3f ms (%.1f samples, %.0f joints from the clip, %.0f from the "
                "skeleton), events %.3f, Lua expressions %.3f (%.1f), blends %.3f (%.0f joints), MotionScale %.3f (%.1f), "
                "playback starts %.3f (%.2f), transitions instantiated %.3f, rest poses %.3f (%.1f); %.1f timed regions |",
                g[0] / 1000.0 / n, (double)g[1] / n, (double)g[2] / n, (double)g[3] / n, g[4] / 1000.0 / n,
                g[5] / 1000.0 / n, (double)g[6] / n, g[7] / 1000.0 / n, (double)g[8] / n, g[9] / 1000.0 / n,
                (double)g[10] / n, g[11] / 1000.0 / n, (double)g[12] / n, g[13] / 1000.0 / n, g[14] / 1000.0 / n,
                (double)g[15] / n, (double)g[16] / n);
            memset(eagl_gpf, 0, sizeof(eagl_gpf));
            { /* the soldiers' physics step split (eagl_proxy.h HKP_NPF) and the removed-soldier passes */
                const uint64_t *q = hkp_npf;
                double st = q[HKP_NPF_STEPS] ? (double)q[HKP_NPF_STEPS] : 1.0;
                extern uint32_t g_rm_stat[2];
                fprintf(
                    g_pf,
                    " soldiers' physics per frame: %.1f steps; support checks %.3f ms (%.2f a step), integrate %.3f ms "
                    "(%.2f iterations, %.2f casts a step): triangles %.3f ms (%.1f keys, %.1f cast a step), bodies %.3f ms "
                    "(%.2f bodies, %.1f children a step); %.1f timed regions | removed-soldier passes: %u skipped, %u full |",
                    (double)q[HKP_NPF_STEPS] / n, q[HKP_NPF_SUP_US] / 1000.0 / n, (double)q[HKP_NPF_SUP] / st,
                    q[HKP_NPF_INT_US] / 1000.0 / n, (double)q[HKP_NPF_ITER] / st, (double)q[HKP_NPF_CASTS] / st,
                    q[HKP_NPF_TRI_US] / 1000.0 / n, (double)q[HKP_NPF_KEYS] / st, (double)q[HKP_NPF_TRIS] / st,
                    q[HKP_NPF_BODY_US] / 1000.0 / n, (double)q[HKP_NPF_BODIES] / st, (double)q[HKP_NPF_CHILDREN] / st,
                    (double)q[HKP_NPF_REG] / n, (unsigned)g_rm_stat[0], (unsigned)g_rm_stat[1]);
                fprintf(
                    g_pf,
                    " body scan (packed copy%s): %u self-checks, %u mismatches, %u slots scanned, %u bodies skipped by "
                    "the layer filter (all casts, the player's too) |",
                    hk_bpk_stat[1] ? ", OFF after a mismatch" : "", (unsigned)hk_bpk_stat[0], (unsigned)hk_bpk_stat[1],
                    (unsigned)hk_bpk_stat[2], (unsigned)hk_bpk_stat[3]);
                {
                    const uint64_t *q = hk_bpk_meas;
                    double k = q[0] ? (double)q[0] : 1.0;
                    fprintf(
                        g_pf,
                        " body scan by part (%u calls): whole %.1f us, self-checks %.1f (%u run), scan %.1f (%.1f groups, "
                        "%.1f slots tested), visits %.1f (%.2f bodies a call) |",
                        (unsigned)q[0], q[1] / k, q[2] / k, (unsigned)q[7], q[3] / k, q[4] / k,
                        (double)hk_bpk_stat[2] / k, q[5] / k, q[6] / k);
                    memset(hk_bpk_meas, 0, sizeof(hk_bpk_meas));
                }
                { /* the world step's split (eagl_hk.h HK_SPF) */
                    const uint64_t *w = hk_spf;
                    double st = w[HK_SPF_STEPS] ? (double)w[HK_SPF_STEPS] : 1.0;
                    double si = w[HK_SPF_ISOLVED] ? (double)w[HK_SPF_ISOLVED] : 1.0;
                    fprintf(
                        g_pf,
                        " world step split per step (%.2f steps a frame): collide_pair %.1f calls; collide_keyed "
                        "%.1f calls (%.1f out at filter / AABB), %.1f (body, group) pairs skipped; islands %.2f (%.2f deactivated, %.2f free, %.2f solved; "
                        "%.1f bodies): deactivation checks %.1f us, gathering %.1f, records + Jacobians %.1f, iterations %.1f, "
                        "results + integration %.1f; per solved island %.1f records, %.1f contacts (%.1f points), %.1f ragdoll "
                        "constraints; moving parts %.1f; %.1f timed regions |",
                        (double)w[HK_SPF_STEPS] / n, w[HK_SPF_PAIR_N] / st, w[HK_SPF_KEY_N] / st,
                        w[HK_SPF_KEY_OUT] / st, w[HK_SPF_KEY_GSKIP] / st, w[HK_SPF_ISL] / st, w[HK_SPF_IDEACT] / st,
                        w[HK_SPF_IFREE] / st, w[HK_SPF_ISOLVED] / st, w[HK_SPF_IBODIES] / st, w[HK_SPF_DEACT_US] / st,
                        w[HK_SPF_GATHER_US] / st, w[HK_SPF_BUILD_US] / st, w[HK_SPF_ITER_US] / st,
                        w[HK_SPF_RESULT_US] / st, w[HK_SPF_RECS] / si, w[HK_SPF_CONS] / si, w[HK_SPF_POINTS] / si,
                        w[HK_SPF_RCONS] / si, w[HK_SPF_KMOVE] / st, w[HK_SPF_REG] / st);
                    memset(hk_spf, 0, sizeof(hk_spf));
                }
                hk_bpk_stat[0] = hk_bpk_stat[2] = hk_bpk_stat[3] = 0; /* ([1] kept: a mismatch stays reported) */
                memset(hkp_npf, 0, sizeof(hkp_npf));
                g_rm_stat[0] = g_rm_stat[1] = 0;
            }
            fprintf(g_pf, " sample cache (ANIMCACHE %s): self-check %u of %u samples differ |", "ON",
                    (unsigned)eagl_anim_chk[1], (unsigned)eagl_anim_chk[0]);
            eagl_anim_chk[0] = eagl_anim_chk[1] = 0;
        }
        /* the material animations whose matrix can't have changed (eagl_obj.c's MaHot), the objects nothing
         * touched (its dirt flags) */
        {
            extern uint32_t eagl_matanim_chk[2], eagl_obj_dirt_chk[4];
            fprintf(g_pf, " material animations unchanged: %.1f skipped; self-check %u of %u differ |",
                    (double)eagl_obj_pf[16] / n, (unsigned)eagl_matanim_chk[1], (unsigned)eagl_matanim_chk[0]);
            fprintf(
                g_pf,
                " unchanged objects: keyframe skipped %.1f, entities copied %.1f; self-checks %u of %u and %u of %u differ |",
                (double)eagl_obj_pf[20] / n, (double)eagl_obj_pf[21] / n, (unsigned)eagl_obj_dirt_chk[1],
                (unsigned)eagl_obj_dirt_chk[0], (unsigned)eagl_obj_dirt_chk[3], (unsigned)eagl_obj_dirt_chk[2]);
        }
        fprintf(g_pf, " keyframe per frame: %.1f parts (%.1f with no drive or motion: no matrix), %.1f Havok drives |",
                (double)eagl_obj_pf[10] / n, (double)eagl_obj_pf[22] / n, (double)eagl_obj_pf[12] / n);
        memset(eagl_obj_pf, 0, sizeof(eagl_obj_pf));
    }
    /* streaming: the reader's jobs (its wall time vs its CPU time: the other core-2 threads' share of the
     * core), the build's parts on the main thread, the feeder's longest gap between passes */
    {
        uint64_t v[SPF_N];
        for (int i = 0; i < SPF_N; i++) v[i] = __atomic_exchange_n(&g_spf[i], 0, __ATOMIC_RELAXED);
        extern uint64_t tex_pf_minalpha_us;
        v[SPF_BMINA] = tex_pf_minalpha_us;
        tex_pf_minalpha_us = 0;
        if (v[SPF_JOBS] || v[SPF_BUILDS])
            fprintf(
                g_pf,
                " streaming: reader %u jobs (%u preparations), busy %.1f ms (CPU %.1f ms), longest job %.1f ms; "
                "%u builds on the main thread %.1f ms: textures %.1f (uploads %.1f for %u, of which the alpha scan %.1f), "
                "buffers %.1f, shadows %.1f, material animations %.1f; the render thread's drain before them %.1f; feeder longest gap %.1f ms |",
                (unsigned)v[SPF_JOBS], (unsigned)v[SPF_PREPS], v[SPF_RWALL] / 1000.0, v[SPF_RRUN] / 1000.0,
                v[SPF_RMAX] / 1000.0, (unsigned)v[SPF_BUILDS], v[SPF_BUILD] / 1000.0, v[SPF_BTEX] / 1000.0,
                v[SPF_BUP] / 1000.0, (unsigned)v[SPF_NUP], v[SPF_BMINA] / 1000.0, v[SPF_BBUF] / 1000.0,
                v[SPF_BSHAD] / 1000.0, v[SPF_BMAT] / 1000.0, v[SPF_BDRAIN] / 1000.0, snd_feed_prof_gap() / 1000.0);
        else
            snd_feed_prof_gap();
        /* the streamed builds' texture uploads (eagl_tex.c): a DXT chain's levels as 0, the wait, the last,
         * the rest */
        {
            extern uint64_t tex_pf_ord[2][4], tex_pf_misc[4], tex_pf_unc[6];
            extern uint32_t tex_pf_chk[2];
            extern char tex_pf_bad[96];
            const uint64_t *a = tex_pf_ord[0], *b = tex_pf_ord[1], *m = tex_pf_misc;
            if (a[0] || b[0] || m[0] || m[2])
                fprintf(
                    g_pf,
                    " texture uploads (TEXORDER %s): DXT chains new order %u (%u levels) calls %.1f ms, waits %.1f; old order "
                    "%u (%u levels) calls %.1f, waits %.1f; one-level DXT %u %.1f ms; uncompressed %u %.1f ms (%u with levels, %u levels "
                    "past the top: the top %.1f, the chain's allocation %.1f, its wait %.1f, the levels %.1f); order self-check %u "
                    "of %u differ%s%s |",
                    "new", (unsigned)a[0], (unsigned)a[1], a[2] / 1000.0, a[3] / 1000.0, (unsigned)b[0], (unsigned)b[1],
                    b[2] / 1000.0, b[3] / 1000.0, (unsigned)m[0], m[1] / 1000.0, (unsigned)m[2], m[3] / 1000.0,
                    (unsigned)tex_pf_unc[0], (unsigned)tex_pf_unc[1], tex_pf_unc[2] / 1000.0, tex_pf_unc[3] / 1000.0,
                    tex_pf_unc[4] / 1000.0, tex_pf_unc[5] / 1000.0, (unsigned)tex_pf_chk[1], (unsigned)tex_pf_chk[0],
                    tex_pf_chk[1] ? ", last " : "", tex_pf_chk[1] ? tex_pf_bad : "");
#ifdef GERA_VGL_NODOWNSCALE
            {
                extern uint32_t tex_pf_uchk[2];
                extern char tex_pf_ubad[96]; /* (eagl_tex.c unc_chain_check) */
                if (a[0] || b[0] || m[0] || m[2])
                    fprintf(
                        g_pf,
                        " uncompressed chains without vitaGL's downscale (NODOWNSCALE): self-check %u of %u differ%s%s |",
                        (unsigned)tex_pf_uchk[1], (unsigned)tex_pf_uchk[0], tex_pf_uchk[1] ? ", last " : "",
                        tex_pf_uchk[1] ? tex_pf_ubad : "");
                tex_pf_uchk[0] = tex_pf_uchk[1] = 0;
            }
#endif
            memset(tex_pf_ord, 0, sizeof(tex_pf_ord));
            memset(tex_pf_misc, 0, sizeof(tex_pf_misc));
            memset(tex_pf_unc, 0, sizeof(tex_pf_unc));
            tex_pf_chk[0] = tex_pf_chk[1] = 0;
            /* (movie.c: each movie's set-up, tb0 .. tb1; the first's held the GL compile) */
            {
                extern uint64_t movie_pf[3];
                if (movie_pf[0])
                    fprintf(g_pf, " movies: %u set-ups, %.1f ms in all, the longest %.1f ms |", (unsigned)movie_pf[0],
                            movie_pf[1] / 1000.0, movie_pf[2] / 1000.0);
                memset(movie_pf, 0, sizeof(movie_pf));
            }
        }
        if (v[SPF_JOBS])
            fprintf(
                g_pf,
                " reader split: reads %.1f ms, parse %.1f, images DXT %.1f (%u), expanded %.1f (%u, %.0f KB), not found %.1f, "
                "alpha scan %.1f, vertex arrays %.1f |",
                v[SPF_RREAD] / 1000.0, v[SPF_PLOAD] / 1000.0, v[SPF_PDXT] / 1000.0, (unsigned)v[SPF_NDXT],
                v[SPF_PRAW] / 1000.0, (unsigned)v[SPF_NRAW], v[SPF_BRAW] / 1024.0, v[SPF_PMISS] / 1000.0,
                v[SPF_PAMIN] / 1000.0, v[SPF_PARR] / 1000.0);
        {
            extern uint64_t eagl_cpt_pf[4];
            uint64_t c[4];
            for (int i = 0; i < 4; i++) c[i] = __atomic_exchange_n(&eagl_cpt_pf[i], 0, __ATOMIC_RELAXED);
            if (v[SPF_JOBS])
                fprintf(
                    g_pf,
                    " parse split: objects joined %.1f ms, ELF open %.1f, render-method count %.1f, parse_object %.1f |",
                    c[0] / 1000.0, c[1] / 1000.0, c[2] / 1000.0, c[3] / 1000.0);
        }
    }
    { /* the threads' CPU time over the window, % of its wall time; the cores' load */
        static const char *const ext[] = { "mixer", "feeder", "movie read-ahead" }; /* (movie.c's watch list) */
        for (int k = 0; k < 3; k++) {
            int u = movie_watch_uid(ext[k]);
            if (u > 0) {
                int i = 0;
                while (i < g_npt && strcmp(g_pt[i].name, ext[k])) i++;
                if (i == g_npt || g_pt[i].uid != u) prof_watch(ext[k], u);
            }
        }
        {
            int u = lds_thread();
            if (u >= 0) {
                int i = 0;
                while (i < g_npt && strcmp(g_pt[i].name, "loading screen")) i++;
                if (i == g_npt || g_pt[i].uid != u) prof_watch("loading screen", u);
            }
        }
        double win = sec * 1e6, core[3] = { 0, 0, 0 };
        fprintf(g_pf, " threads (CPU %% of the window):");
        for (int i = 0; i < g_npt; i++) {
            SceKernelThreadInfo ti;
            memset(&ti, 0, sizeof ti);
            ti.size = sizeof ti;
            if (sceKernelGetThreadInfo(g_pt[i].uid, &ti) < 0) continue; /* (gone: not listed) */
            double pc = win > 0 ? 100.0 * (double)((uint64_t)ti.runClocks - g_pt[i].run0) / win : 0;
            int moves = ti.changeCpuCount - g_pt[i].moves0, pin = pt_pinned(ti.currentCpuAffinityMask);
            g_pt[i].run0 = (uint64_t)ti.runClocks;
            g_pt[i].moves0 = ti.changeCpuCount;
            if (ti.currentCpuAffinityMask != g_pt[i].mask) g_pt[i].mask = ti.currentCpuAffinityMask;
            if (pin >= 0) {
                core[pin] += pc;
                if (pc >= 0.05) fprintf(g_pf, " %s %.1f (core %d);", g_pt[i].name, pc, pin);
                continue;
            }
            uint32_t s[4], tot = 0;
            for (int c = 0; c < 4; c++) {
                s[c] = __atomic_exchange_n(&g_pt[i].smp[c], 0, __ATOMIC_RELAXED);
                tot += s[c];
            }
            for (int c = 0; c < 3; c++)
                if (tot) core[c] += pc * s[c] / tot;
            if (pc >= 0.05 || moves)
                fprintf(g_pf, " %s %.1f (mask %#x, %d core moves; seen on cores 0/1/2/3: %u/%u/%u/%u);", g_pt[i].name,
                        pc, (unsigned)ti.currentCpuAffinityMask, moves, (unsigned)s[0], (unsigned)s[1], (unsigned)s[2],
                        (unsigned)s[3]);
        }
        fprintf(g_pf, " cores busy: 0 %.1f%%, 1 %.1f%%, 2 %.1f%% |", core[0], core[1], core[2]);
    }
    {
        extern int g_prof_fps60(void);
        fb_report(g_pf, g_prof_fps60());
    }
    {
        extern void snd_prof_mix_report(FILE *, double);
        snd_prof_mix_report(g_pf, sec * 1e6);
    }
    { /* the other threads' waits for the sound lock (the mixer holds it for each whole pass) */
        uint64_t w = 0;
        uint32_t mx = 0, ln = 0, nl = 0;
        snd_prof_lock(&w, &mx, &ln, &nl);
        uint32_t hn = 0, hto = 0;
        uint64_t hus = 0;
        snd_prof_handover(&hn, &hto, &hus);
        uint32_t mb = 0, ml = 0, mmax = 0, mwm = 0, mg = 0, mgm = 0;
        snd_prof_mixer(&mb, &ml, &mmax, &mwm, &mg, &mgm);
        fprintf(
            g_pf,
            " mixer: %u buffers, %u late (longest %.2f ms of 10.67, its longest lock wait %.2f ms), %u output gaps (longest %.2f ms) |",
            (unsigned)mb, (unsigned)ml, mmax / 1000.0, mwm / 1000.0, (unsigned)mg, mgm / 1000.0);
        fprintf(
            g_pf,
            " sound lock: other threads waited %.2f ms per frame (longest %.2f ms, %.1f waits over 0.5 ms per frame, %.0f locks per frame);"
            " the mixer handed it over %.1f times per frame (%.0f us each, %u timed out) |",
            w / 1000.0 / n, mx / 1000.0, (double)ln / n, (double)nl / n, (double)hn / n, hn ? (double)hus / hn : 0.0,
            (unsigned)hto);
    }
    { /* the sound output's saturation (the original's: no limiter, the output clips) */
        extern void snd_prof_clip(uint32_t *, uint32_t *, uint32_t *, uint32_t *, float *);
        uint32_t cs = 0, ch = 0, cn = 0, cst = 0;
        float pk = 0.0f;
        snd_prof_clip(&cs, &ch, &cn, &cst, &pk);
        fprintf(
            g_pf,
            " output clipping: %u soft-mix and %u final samples saturated of %u (%u of the 256-frame steps), loudest %.0f of 32767 |",
            (unsigned)cs, (unsigned)ch, (unsigned)cn, (unsigned)cst, pk);
        uint32_t vst = 0, vf = 0, vsf = 0, vxf = 0;
        int vhw = 0, vsw = 0;
        snd_prof_voices(&vst, &vf, &vsf, &vxf, &vhw, &vsw);
        fprintf(
            g_pf,
            " voices: at most %d of 176 hardware and %d of 12 software in use, %u stolen, refused %u bank / %u stream / %u music-movie |",
            vhw, vsw, (unsigned)vst, (unsigned)vf, (unsigned)vsf, (unsigned)vxf);
    }
#ifdef GERA_DRAWPROF
    dp_report(g_pf, n);
#endif
#ifdef GERA_GPUPROF
    fprintf(
        g_pf,
        " window mode: %s; clocks CPU %d, bus %d, GPU %d, GPU xbar %d MHz; frames by v-blanks 1/2/3/4/5+: %u/%u/%u/%u/%u |",
        g_gp_mode[g_gp_phase], scePowerGetArmClockFrequency(), scePowerGetBusClockFrequency(),
        scePowerGetGpuClockFrequency(), scePowerGetGpuXbarClockFrequency(), (unsigned)fp_hist[1], (unsigned)fp_hist[2],
        (unsigned)fp_hist[3], (unsigned)fp_hist[4], (unsigned)(fp_hist[5] + fp_hist[6] + fp_hist[7]));
    memset(fp_hist, 0, sizeof(fp_hist));
    gp_report(g_pf, n, sec * 1e6);
    fprintf(
        g_pf,
        " particle fill (on-screen area, clipped; before the depth test): %.0f quads/frame, %.2f screens/frame (largest "
        "quad %.2f screens); by definition (screens/frame, quads/frame):",
        (double)g_gp_pq / n, g_gp_parea / ((double)W * H) / n, g_gp_pamax / ((double)W * H));
    for (int k = 0; k < 8; k++) { /* the 8 largest */
        int b = -1;
        for (int i = 0; i < g_gp_npd; i++)
            if (g_gp_pd[i].area > 0 && (b < 0 || g_gp_pd[i].area > g_gp_pd[b].area)) b = i;
        if (b < 0) break;
        fprintf(g_pf, " %08x %s rt%d %.2f (%.0f);", (unsigned)g_gp_pd[b].def, g_gp_pd[b].tex ? g_gp_pd[b].tex : "-",
                g_gp_pd[b].rt, g_gp_pd[b].area / ((double)W * H) / n, (double)g_gp_pd[b].quads / n);
        g_gp_pd[b].area = -1;
    }
    fprintf(g_pf, " |");
    g_gp_npd = 0;
    g_gp_parea = g_gp_pamax = 0;
    g_gp_pq = 0;
    fprintf(
        g_pf,
        " particle trim %s: %.1f quads trimmed, %.1f kept in trimmed batches, %.1f empty, %.1f batches a frame; removed %.2f "
        "screens/frame (unclipped estimate) |",
        g_pt_on ? "ON" : "OFF", (double)g_pt_stat[0] / n, (double)g_pt_stat[1] / n, (double)g_pt_stat[2] / n,
        (double)g_pt_stat[3] / n, g_pt_saved / ((double)W * H) / n);
    memset(g_pt_stat, 0, sizeof(g_pt_stat));
    g_pt_saved = 0;
    { /* the spike frames whose GPU work is done (the rest wait for the next report) */
        int keep = 0;
        for (int k = 0; k < g_gp_nsp; k++) {
            GpSpike *S = &g_gp_sp[k];
            uint32_t gb = 0;
            int gn = 0;
            char gd[400];
            if (!gp_frame_gpu(S->frame, &gb, &gn, gd, sizeof gd)) {
                g_gp_sp[keep++] = *S;
                continue;
            }
            fprintf(
                g_pf,
                "\nSPIKE f%d: %.1f ms (main thread ran %.1f); GPU %.1f ms in %d scenes [%s]; particles %d systems (%+d), %d quads, "
                "fill %.2f screens; shader programs made %u (%.1f ms), textures uploaded %u (%.1f ms); sections: %s",
                S->frame, S->wall_us / 1000.0, S->run_us / 1000.0, gb / 1000.0, gn, gd, S->nsys, S->spawned, S->nquads,
                S->fill, (unsigned)S->nprog, S->prog_us / 1000.0, (unsigned)S->ntex, S->tex_us / 1000.0, S->top);
        }
        g_gp_nsp = keep;
        if (g_gp_sp_lost) {
            fprintf(g_pf, "\nSPIKE records lost: %u", (unsigned)g_gp_sp_lost);
            g_gp_sp_lost = 0;
        }
    }
#endif
    for (int i = 0; i < g_pf_n; i++)
        if (g_pf_acc[i] * 20 / n >= 1000 / 10) /* sections of >= 0.1 ms */
            fprintf(g_pf, " %s %.2f;", g_pf_lab[i], g_pf_acc[i] / 1000.0 / n);
    if (g_pf_lab_lost)
        fprintf(g_pf, " (WARNING: %u marks past the section table, their time lost);", (unsigned)g_pf_lab_lost);
#ifdef GERA_LOG
    fprintf(g_pf, " | vitaGL circular pool: peak %u KB of %u KB per frame, %u frames over; KB per frame by section:",
            g_cp_peak >> 10, (unsigned)((circular_data_pool_limit[0] - circular_data_pool[0]) >> 10), g_cp_over);
    for (int i = 0; i < g_pf_n; i++)
        if (g_cp_acc[i] / n >= 16 * 1024) fprintf(g_pf, " %s %.0f;", g_pf_lab[i], g_cp_acc[i] / 1024.0 / n);
    memset(g_cp_acc, 0, sizeof(g_cp_acc));
    g_cp_peak = g_cp_over = 0;
#endif
    fprintf(g_pf, "\n");
    fflush(g_pf);
    memset(g_pf_acc, 0, sizeof(g_pf_acc));
    g_pf_t0 = t;
    g_pf_win = frame;
#if defined(GERA_GPUPROF) && defined(GERA_GPUPROF_AB)
    g_gp_phase = (g_gp_phase + 1) % 2; /* (no GPU-clock window: GERA sets no clock) */
#endif
    /* (the collision A/B, off: to run it, if (!g_pf_off) coll_prof_slow ^= 1;) */
}
#define PROF_MARK(w) prof_mark(w)
#else
#define PROF_MARK(w)     ((void)0)
#define SPF_ADD(i, v)    ((void)0)
#define prof_watch(n, u) ((void)0)
#endif
/* startup phase timer: seconds since process start */
#define TLOG(what)                                                                                                     \
    do {                                                                                                               \
        LOG("[t %.2f s] %s\n", sceKernelGetProcessTimeWide() / 1e6, what);                                             \
        mem_log(what);                                                                                                 \
    } while (0)
#ifdef GERA_LOG
/* gera.log is written by a low-priority thread (log_thread): the callers format into a ring buffer and go on. Writing
 * and flushing each line on the caller (the old LOG) stalled the main thread for 0.1-1.2 s whenever the memory card
 * was busy with the speech / music streams or a compartment read, which read as game stalls in logging builds. */
static void log_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void log_put(const char *s, size_t n);
static void log_sync(void);
#define LOG(...)                                                                                                       \
    do {                                                                                                               \
        if (g_log) log_printf(__VA_ARGS__);                                                                            \
    } while (0)
#define LOGCB(f) (f) /* a module's log callback */
static void part_watch_log(const char *line) {
    LOG("%s\n", line);
}
#else
#define LOG(...)                                                                                                       \
    do {                                                                                                               \
        if (0) fprintf(stderr, __VA_ARGS__);                                                                           \
    } while (0) /* compiled out (arguments still type-checked) */
#define LOGCB(f) (0 ? (f) : NULL) /* no callback (still referenced: no unused warnings) */
#endif
#ifdef GERA_WD
/* the watchdog marks (logging and stall-log builds): the main loop's frame and step, read by the watchdog thread
 * (gera.log) or the stall log's watcher (stalllog.c) */
static volatile int g_wd_frame;
static volatile const char *volatile g_wd_where = "start";
#define WD(w) (g_wd_where = (w), PROF_MARK(w))
#else
#define WD(w) PROF_MARK(w)
#endif

#define g_view 0 /* the level only */
static int g_mode;

/* ---------------------------------------------------------------- level (compartments) */
typedef struct {
    char name[8];
    GLuint tex;
    int refs;
} TexEntry; /* refs: the slots using it (0: free entry) */
static EaglCpt *g_cpt;
static uint32_t g_ncpt;
static TexEntry *g_tex;
static uint32_t g_ntex, g_texcap;
static GLuint **g_meshtex; /* per compartment, per mesh: base texture */
static GLuint **g_meshlm;  /* per compartment, per mesh: lightmap texture (alpha channel), 0 = none */
/* Shaders re-implementing the decoded EAGL main-path combines. */
/* nd: 1 + the index of its no-discard twin in g_ndp, 0 = none */
typedef struct {
    GLuint p;
    GLint mvp, fogcol, fogrange, fogmix, campos, envmode, aref, aout, k[4], fall[4], lgt, irr, nrot, tt[3], rfr, wld,
        rdbg;
    int nd;
} Prog;
/* the same programs without the alpha test's discard (Prog.nd; see mesh_fast) */
static Prog g_ndp[20];
static int g_nndp, g_nf16;
static Prog g_plain, g_lmp, g_lmhalf, g_env, g_two, g_twolm, g_fall1, g_fall2, g_color, g_glow, g_rtex1, g_rlm, g_rfall;
static Prog g_lit[7]; /* variant 4 of K_PLAIN .. K_FALL2 (the compartment families with lights) */
/* VS_ENV_W / VS_ENV_OW: both linked */
static Prog g_envw, g_olenvw;
static int g_envw_ok;
/* variant 4 of the placed objects' Msh_Texture1 (K_PLAIN), Texture1Envmap (K_ENV), Color (K_COLOR) */
static Prog g_olit[8];
static GLuint g_white;
static int g_lm_half;        /* diagnostics: draw lightmaps as a constant 0.5 */
static int g_fog_off;        /* diagnostics: draw without fog */
static int g_no_state;       /* diagnostics: ignore GeoPrimState (no blending / culling, alpha test 0.5) */
static GLuint **g_meshenv;   /* per compartment, per mesh: env-map texture (Texture1Envmap), 0 = none */
static GLuint **g_mesh2nd;   /* per compartment, per mesh: second base texture (Texture2 families), 0 = none */
static uint8_t **g_meshkind; /* per compartment, per mesh: which shader (enum below) */
static uint8_t **g_meshfast; /* per compartment, per mesh: MF_* (mesh_fast) */
enum { K_PLAIN, K_LM, K_ENV, K_TWO, K_TWOLM, K_FALL1, K_FALL2, K_COLOR, K_GLOW, K_RTEX1, K_RLM, K_RFALL, K_NKIND };
/* Level properties from levelfile.lfc. */
typedef struct {
    float fog_rgb[3], fog_start, fog_end, far_clip;
    uint8_t fog_b[3];
    int ok;
} LevelProps;
static LevelProps g_props;
/* Run-time fog. Viewport 0's CFog record (colour bytes +0x40, start +0x48,
 * end +0x50) and camera 0's far clip (+0xc4): the level's LEVELSPECIFICDATA at load and at the restart,
 * changed by FogParams (eagl_script.h), re-applied by the render pass every frame. g_fogu: this frame's
 * values for the programs (CFog::FogColor = byte x 1/255, the device's start / end). */
static EaglFog g_fog;
static float g_far_clip;
static struct {
    float rgb[3], start, end;
} g_fogu;
static void fog_reset(void) {
    for (int k = 0; k < 3; k++) g_fog.rgba[k] = g_props.fog_b[k];
    g_fog.rgba[3] = 0xFF; /* (0xff000000 with the three bytes) */
    g_fog.start = g_props.fog_start;
    g_fog.end = g_props.fog_end;
    g_far_clip = g_props.far_clip; /* each viewport's camera +0xc4 = FarClip */
}
static void fog_frame(void) { /* before the viewport's draw */
    for (int k = 0; k < 3; k++) g_fogu.rgb[k] = (float)g_fog.rgba[k] * (1.0f / 255.0f);
    g_fogu.start = g_fog.start;
    g_fogu.end = g_fog.end;
    if (!(g_fogu.end > g_fogu.start)) g_fogu.end = g_fogu.start + 1e-3f; /* GERA: the shaders divide by the range */
}
static void fh_get(void *c, EaglFog *f) {
    (void)c;
    *f = g_fog;
}
static void fh_set(void *c, const EaglFog *f) {
    (void)c;
    g_fog = *f;
}
/* +0x194: the projection rebuilt */
static void fh_clip(void *c, float clip) {
    (void)c;
    g_far_clip = clip;
}
/* Walkable level: collision (.cdb), property data (.bpd), the player. */
static EaglCdb g_shared_cdb; /* level.viv's shared collision */
static CollWorld g_coll;
#ifdef GERA_PROF
static unsigned prof_ndyn(void) {
    return (unsigned)g_coll.ndyn;
}
#endif
static int npc_ground(float x, float y, float ztop, float zbot, float *z); /* the soldiers' feet (below) */
static int npc_sight(void *ctx, const float a[3], const float b[3]);       /* their sight ray (below) */
/* (a turret: its own composite ignored) */
static int npc_sight_skip(void *ctx, const float a[3], const float b[3], int skip_obj);
static int npc_encounter(void *ctx, const void *npc, int *team);
static void npc_encounter_team(void *ctx, int enc, int team);
static int npc_threat_point(void *ctx, int enc, float out[3]);
static int npc_cmd_point(void *ctx, int enc, int letter, float out[3]);
static struct EaglSquadAI *npc_squad(void *ctx, const void *npc);
static int npc_ray(void *ctx, const float a[3], const float b[3], float *dist);
static void squad_log(const char *line);
static void squad_force(void *ctx, EaglAgent *a, uint32_t crc) {
    (void)ctx;
    eagl_chars_force_behavior(a, crc);
}
static int pk_spawn(void *ctx, uint32_t def, const float M[16], int level, int gravity, int prot, int owner);
static void pk_remove(void *ctx, int h);
static void pk_clear(void *ctx);
static void pk_msg(void *ctx, int owner, uint32_t msg);
#ifdef GERA_LOG
static int wd_thread(SceSize args, void *argp) {
    (void)args;
    (void)argp;
    int last = -1, same = 0;
    for (;;) {
        sceKernelDelayThread(1000000);
        int f = g_wd_frame;
        if (f != last) {
            last = f;
            same = 0;
            continue;
        }
        if (++same != 1 && same != 3 && same % 5 != 0) continue; /* (1 s: short stalls too) */
        LOG("watchdog: frame %d has not ended for %d s: in %s (characters: %s / %s; AI: %s, %u calls)\n", f, same,
            (const char *)g_wd_where, eagl_wd_sol ? (const char *)eagl_wd_sol : "-",
            eagl_wd_sub ? (const char *)eagl_wd_sub : "-", eagl_wd_ai ? (const char *)eagl_wd_ai : "-",
            (unsigned)eagl_wd_ai_n);
#ifdef GERA_PROF
        if (g_wd_pmark) LOG("watchdog:   last profiler mark: %s\n", (const char *)g_wd_pmark);
#endif
        if (eagl_wd_hk) /* the physics world step's stage */
            LOG("watchdog:   physics: %s (bodies %d / %d), last triangle query %d, %u world steps so far\n",
                (const char *)eagl_wd_hk, eagl_wd_hk_a, eagl_wd_hk_b, eagl_wd_hk_nq, (unsigned)eagl_wd_hk_steps);
#ifdef GERA_HANG_DUMP
        /* (diagnostic builds) a frame stuck 10 s in the draw or the present: crash this thread on purpose, so the
         * system writes a core dump with every thread's registers and stack (the main thread's wait among them) */
        if (same >= 10 && g_wd_where &&
            (!strncmp((const char *)g_wd_where, "draw", 4) || !strncmp((const char *)g_wd_where, "present", 7))) {
            LOG("watchdog: forcing a core dump (GERA_HANG_DUMP)\n");
            if (g_log) log_sync();
            *(volatile int *)0 = 0;
        }
#endif
    }
    return 0;
}
#endif
static void pl_weapon_visible(void *c, int v);
static void pl_tutorial(void *c, int on);
static void pl_control_type(void *c, int classic);
static void pl_invert(void *c, int inv);
static void pl_camera_shake(void *c, int type);
static void pl_warp(void *c, const float R[9], const float p[3]);
static void pl_invincible(void *c, int on);
static void pl_screen_flash(void *c, uint32_t argb, float in_vb, float out_vb);
static void pl_ladder(void *c, const EaglPrompt *held); /* LadderTrigger / ZipLineTrigger 0x1f7 (eagl_ladder.c) */
static int pl_root(void *c, float M[16]);               /* the player's character_root (AttachObjectTrigger) */
static int ng_anim(void *c, const void *npc, const char *ref, int wait);
static int ng_run_to(void *c, const void *npc, const float p[3], int direct);
static void ng_vanish(void *c, const void *npc);
static void npc_destroyed(void *c, const void *npc);
static void ng_flag(void *c, const void *npc, int what, int v);
static void ng_end(void *c, const void *npc);
static void ng_start(void *c, const void *npc, const char *gag);
static int ng_pos(void *c, const void *npc, float out[3]);
static void ng_line(void *c, const void *npc, uint32_t alias);
static void ng_sound(void *c, const void *npc, uint32_t alias);
/* a script sound event: attached to its owner, its subtitle at the start (flag 1) */
static uint32_t script_play_ev(uint32_t alias, const float *pos, const void *owner) {
    return snd_play_owned(alias, pos, owner, 1);
}
static uint32_t script_play_owned(uint32_t alias, const float *pos, const void *owner) {
    return snd_play_owned(alias, pos, owner, 0);
}
#ifdef GERA_LOG
static void speech_log(const char *fmt, ...);
#else
static void speech_log(const char *fmt, ...) {
    (void)fmt;
}
#endif
static int gh_start(void *c, const void *npc, const char *gag);
static void gh_stop(void *c, const void *npc);
static void gh_event(void *c, const void *npc, int id);
static void gh_user(void *c, uint32_t msg);
static int bullet_ray(void *ctx, const float a[3], const float b[3], uint32_t layer, float *f, float n[3]);
static void hud_level(const Viv *lv);
static void ui_level(void);
static void stats_level(void);
static void ld_begin(int mission, int level); /* the loading screen */
static void ld_progress(float p);
static void ld_tick(void);
static float g_ld_p_next(void); /* the next start compartment's step: 0.8 .. 1.0 */
static void enc_started(void *ctx, int enc, int team, int aware);
static void ck_child_made(void *ctx, int obj);
static Bpd g_bpd;
static EaglNav g_nav;   /* AI navigation mesh (eagl_nav.c) */
static EaglLoco g_loco; /* the move action's locomotion data (eagl_loco.c) */
static PlayerTuning g_tune;
static Player g_player;
static EaglLadder g_lad; /* the player's ladder / zip line (eagl_ladder.c: +0x1080 .. +0x10d8, +0x1170) */
static float g_start_pos[3], g_start_yaw;
static const BpdObject *g_start_obj; /* the player start (its Health / Armor) */
static int g_have_start;
static float g_fovy = 60.0f; /* vertical field of view of the in-level camera */
/* the camera's near clip +0xc0 (0.05 at level load; an AnimatedCameraMech's MovieClipPlane) */
static float g_znear = 0.05f;
/* the AnimatedCameraMech in charge of the camera (eagl_script.h EaglCamHost): the camera
 * on its object (the scene node's matrix = the object's: GERA takes the camera's local matrix +0x30 as the
 * identity), UseMovieCamera's FOV, what kept (+0x20 the FOV, +0x24 the near clip, +0x2c / +0x30 the shear),
 * and the camera's FOV track (+0x3b0, eagl_mvd.h; it outlives the shot) */
static struct {
    int on, obj, movie;
    float fov, saved_near, saved_shear;
} g_cut;
static EaglFvd g_fvd;
static float fov_vertical(float h) {
    return 2.0f * atanf(tanf(h * 0.5f * (float)M_PI / 180.0f) * 3.0f / 4.0f) * 180.0f / (float)M_PI;
}
/* AnimatedCameraMech (eagl_script.h EaglCamHost) */
static void cut_attach(void *c, int obj, int movie, float fov, float clip, int nosheer, const uint8_t *fvd,
                       uint32_t fvd_n) {
    (void)c;
    g_cut.on = 1;
    g_cut.obj = obj;
    g_cut.movie = 0;
    /* +0x24 = the camera's +0xc0 (+0x20, its FOV: see cam_fov_frame) */
    g_cut.saved_near = g_znear;
    /* +0x2c / +0x30 */
    if (nosheer) {
        g_cut.saved_shear = eagl_chars_shear();
        eagl_chars_set_shear(0.0f);
    }
    eagl_fvd_start(&g_fvd, fvd, fvd_n);
    if (movie) {
        g_cut.movie = 1;
        g_cut.fov = fov;
        g_znear = clip;
    } /* +0xc0, +0x194 */
    LOG("cutscene camera: on object %d%s (FOV %.1f, near %.2f)%s%s\n", obj, movie ? ", movie camera" : "",
        movie ? fov : g_tune.fov, g_znear, nosheer ? ", no shear" : "", g_fvd.active ? ", FOV track" : "");
}
static void cut_detach(void *c, int nosheer) { /* the FOV (+0x20) and near (+0x24) back */
    (void)c;
    g_znear = g_cut.saved_near;
    if (nosheer) eagl_chars_set_shear(g_cut.saved_shear);
    g_cut.on = 0;
    g_cut.movie = 0;
    LOG("cutscene camera: back on the player\n");
}
/* the camera target's: 0x80000000, then 0x800000 */
static void cut_lock(void *c, int on) {
    (void)c;
    if (on) {
        eagl_chars_player_set_flags(0x80000000u, 0);
        eagl_chars_player_set_flags(0x800000u, 0);
    } else {
        eagl_chars_player_set_flags(0, 0x80000000u);
        eagl_chars_player_set_flags(0, 0x800000u);
    }
}
/* the camera's FOV each update: its track while active (also outside a shot), else +0x3c0: the
 * player's (+0x1f4, PlayerCameraFOV x 0.5 over the zoom's magnification; a half angle, doubled here) while it
 * holds the camera, UseMovieCamera's MovieFOV while a rig does (a rig without it keeps the player's last FOV) */
static void cam_fov_frame(float vb) {
    float f, fov = 2.0f * eagl_chars_player_fov();
    if (eagl_fvd_step(&g_fvd, vb, &f))
        fov = f;
    else if (g_cut.on && g_cut.movie)
        fov = g_cut.fov;
    g_fovy = fov_vertical(fov);
}
/* GPU buffers per compartment: all meshes packed back to back; per-mesh byte offsets. */
typedef struct {
    GLuint pos, uv, uv2, uv3, col, idx, nrm, envp;
    uint32_t *vofs, *iofs;
    /* GERA, the placed objects only: the meshes eagl_objects_update can rewrite have their positions and
     * env positions in buffers of their own (dpos / denvp at dofs[m]; DOFS_NONE: in pos / envp as the rest). vitaGL's
     * glBufferSubData on a buffer the GPU used in the last frames makes a whole new copy of it (vitaGL buffers.c), so
     * in shared buffers one moving part would copy every placed object's vertices twice a frame */
    GLuint dpos, denvp;
    uint32_t *dofs;
    /* dstat[m] 1: the mesh is GPU-posed (g_objgpu): its bone-local positions in gpos / genvp at dofs[m],
     * never rewritten; 0: in dpos / denvp, rewritten by the update's upload */
    GLuint gpos, genvp;
    uint8_t *dstat;
    /* the streamed compartments only (cptjoin.h): the meshes' strips in one list with container-wide indices
     * (jidx, mesh m at jofs[m]); jn[m] 1: mesh m + 1 has mesh m's draw state in every part that doesn't change at run
     * time (the lights compared when drawn), so a run of them can be one draw. jidx 0: the container's meshes are drawn
     * alone. */
    GLuint jidx;
    uint32_t *jofs;
    uint8_t *jn;
} CptGpu;
#define DOFS_NONE 0xffffffffu
static CptGpu *g_gpu;
static EaglObjWorld *g_objw; /* placed objects with behaviour (doors, animation components) */
static int g_objci = -1;     /* the placed objects' container in g_cpt */
/* the NPC guns' meshes (one per NPC weapon definition, eagl_chars_gun_mesh), in their own model space: a container
 * drawn per gun with its world matrix (eagl_chars_gun_draws) */
static int g_wpnci = -1;
/* the gun being drawn (eagl_chars_gun_draws): its irradiance block when lit (variant 4, the placed objects' lit
 * programs g_olit) and its world matrix (the normals' rotation); NULL: variant 3 */
static const float *g_gun_irr, *g_gun_M;
static struct {
    uint32_t first, count;
} *g_wmesh;
static int g_nwmesh;
/* the bullets' fly-by distortion (gfx; the manager made at level load): 20
 * render nodes (0x110 bytes, a free list +8 and an active list +4, both pushed at the head) sharing the
 * BulletDistortion static object (its render node +0x174). Spawn: the free head (none: no spawn)
 * gets +0xb0 = M, age +0xf0 = 0, delay +0xf4 = 5, hidden, the fade +0xf8 = (2, 0, 20, 0) (out over
 * 20 v-blanks), pushed at the active head. Update (v-blanks), each active one in list
 * order: fade t += dt; age += dt, at 20 it returns to the free list; otherwise delay -=
 * dt down to 0, and +0xb0 = Raxis((0, 1, 0), dt x 0.16) x +0xb0 (then x scale (1, 1, 1)): it spins about the
 * bullet's path. Render: while the delay runs a node is hidden; then the original gives it the
 * shared object, its matrix and the fade's alpha, and its render puts them on the shared node and calls that
 * node's render: the refraction flag sends the translucent model (BulletDistortion has only slot 1) to bucket
 * 0x12, keyed by the distance of its translation (the bullet's earlier position). The fade picks variant 4, whose
 * Msh_Refractive_Falloff program drops GlobalColorScale, the fade's carrier: the
 * alpha does not show. */
typedef struct {
    float age, delay, fade_t, M[16];
    int next;
} Distort;
static Distort g_dst[20];
static int g_dst_act = -1, g_dst_free = -1, g_dst_spawned, g_dst_full;
static uint32_t g_dst_first, g_dst_count; /* the BulletDistortion meshes in the NPC-gun container */
/* the mesh particles' models (MESHPARTICLES Mesh, eagl_mpart.h), per definition: both model slots of the .msh in the
 * NPC-gun container, drawn per particle (with ComputationIndex 3: the plain program) */
static struct {
    uint32_t first, count;
} *g_mpm;
static int g_nmpm;
static void mpart_draw(void *ctx, int model, const float (*M)[16], int n);
static float g_dst_bmin[3], g_dst_bmax[3]; /* their local box */
/* every node pushed on the free list in order */
static void distort_reset(void) {
    g_dst_act = g_dst_free = -1;
    for (int i = 0; i < 20; i++) {
        g_dst[i].next = g_dst_free;
        g_dst_free = i;
    }
}
static void distort_spawn(void *ctx, const float M[16], float len) {
    (void)ctx;
    (void)len;
    if (!g_dst_count) return;
    int i = g_dst_free;
    if (i < 0) {
        g_dst_full++;
        return;
    }
    g_dst_free = g_dst[i].next;
    Distort *d = &g_dst[i];
    memcpy(d->M, M, 64);
    d->age = 0.0f;
    d->delay = 5.0f;
    d->fade_t = 0.0f;
    d->next = g_dst_act;
    g_dst_act = i;
    g_dst_spawned++;
}
static void distort_step(float dt) { /* (dt in v-blanks) */
    float a = dt * 0.16f;
    int q = (int)(a * 2670176.75f); /* about (0, 1, 0): quantised to 2^24 steps a turn */
    double qa = (double)q * (double)3.7450702e-07f;
    float sn = (float)sin(qa), cs = (float)cos(qa);
    const float R[16] = { cs, 0, -sn, 0, 0, 1, 0, 0, sn, 0, cs, 0, 0, 0, 0, 1 };
    for (int *pp = &g_dst_act; *pp >= 0;) {
        Distort *d = &g_dst[*pp];
        d->fade_t += dt;
        d->age = d->age + dt;
        if (!(d->age < 20.0f)) { /* off the active list, onto the free head */
            int i = *pp;
            *pp = d->next;
            d->next = g_dst_free;
            g_dst_free = i;
            continue;
        }
        if (d->delay > 0.0f) {
            d->delay -= dt;
            if (0.0f > d->delay) d->delay = 0.0f;
        }
        float T[16]; /* R x M */
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 4; c++)
                T[r * 4 + c] = R[r * 4] * d->M[c] + R[r * 4 + 1] * d->M[4 + c] + R[r * 4 + 2] * d->M[8 + c] +
                               R[r * 4 + 3] * d->M[12 + c];
        memcpy(d->M, T, 64);
        pp = &d->next;
    }
}
/* ---- the skybox: one singleton render node made at level load and set as the world's sky node (+0xf8), drawn first by
 * the
 * world render. LEVELSPECIFICDATA Skybox_Mesh (none: "no skybox mesh specified", drawing off and
 * the display clears its colour again); Skybox2_Mesh .. Skybox4_Mesh the alternates (+0xd8 + 0x10 k);
 * Skybox_PosX/Y/Z the offset (+0x110's translation). Each model: lit off (variant 3) and its fog flag off
 * (unread by the draw). The draw: the matrix = +0x110 with the camera's position (the view's rigid inverse) added to
 * its translation; the selected model (+0x151 < 0: the main one, else the alternate +0x151) through
 * the static-mesh submit: its opaque model (.msh slot 0) in bucket 0, its translucent
 * one (slot 1) in bucket 1; then the viewport's (depth and stencil cleared to 1.0 / 0)
 * in bucket 2 and again in bucket 0x1d (before the first-person buckets). SkyboxTrigger's enter sets +0x151 =
 * SkyboxIndex
 * - 2; the level restart resets it to -1. */
static int g_skyci = -1; /* the skybox meshes' container in g_cpt */
static int g_sky_on;     /* +0xc4: Skybox_Mesh named */
/* [0] Skybox_Mesh, [1..3] Skybox2..4_Mesh; per .msh slot */
static struct {
    uint32_t first[2], count[2];
    int ok;
} g_skym[4];
static float g_sky_pos[3]; /* Skybox_PosX / Y / Z */
static int g_sky_sel = -1; /* +0x151 (signed char): < 0 the main model, else alternate k */
static GLuint *g_dtex;     /* the decal types' textures */
/* the tracers': [0] BulletTracer, then eagl_chars_tracer_texture's */
static GLuint g_trtex[65];
static int g_ntrtex;
static EaglProjectorDef g_prdef; /* the level's npcshadow PROJECTOR */
/* its TextureName (shadow.xsh: the definition's TAR, clamped, MMM_LINEAR) */
static GLuint g_prtex;
static int g_sh_disable;       /* game.cfg disable_shadows (no level sets it) */
static EaglShadowCpt *g_shcpt; /* per compartment slot: its tree and receiving box */
static uint8_t *g_objdirty;
/* (mesh_box_union, below) */
static float (*g_mbox)[6];
static uint8_t *g_mbox_ok;
static uint32_t g_mbox_n;
static EaglScript *g_script;                              /* the level's triggers, spawners and messages */
static int path_zones(void *ctx, int32_t *ids, int max) { /* the world's resident compartments */
    (void)ctx;
    struct EaglStream *st = g_script ? eagl_script_stream(g_script) : NULL;
    return st ? eagl_stream_list(st, ids, NULL, max) : 0;
}
/* the player profile (eagl_profile.h: player 0's SPlayerProfile, its file ux0:data/GERA/SAVE/<name>/DATA); the gags
 * set its control type (SetPlayerControlType: +0x10, 0 Precision / 2 Classic) and invert (SetPlayerInvertFlag: +0x39,
 * the look's up / down negated). The tutorial flag (no crouch). */
static EaglProfile g_prof;
static char g_prof_path[192];
static EaglAutoLevel g_autolevel; /* the player's */
static float g_hud_acc;           /* (GERA, 60 fps) the HUD update's 30 Hz gate (step60.h) */
/* PlayerTuning +0x17c AutoLevelDelayInTicks, +0x180 AutoLevelRateInRadians */
static float g_al_delay, g_al_rate;
static int g_tutorial;
/* (diagnostics: no button, the D-pad is the eye powers') 0 normal, 1 screen sample, 2 screen coordinate, 3 upside down
 */
static int g_refr_dbg;
static int g_shot_req, g_shot_n; /* the debug menu's Take Screenshot: a screenshot at the frame's end */
/* WarpMovieArenaTrigger: applied after the script step */
static int g_warp;
static float g_warp_pos[3], g_warp_yaw;
static EaglUiUnlocks g_unlocks; /* UnlockManager's lists from the level's .bpd (fe_unlocks) */
/* the debug menu's state (GERA: its section below) */
#define DBG_SHOT_FRAMES 8 /* the frames the menus are hidden for a screenshot (the first one is saved) */
static struct {
    int ingame;                         /* a level is played (not the front end) */
    int god, ammo, eye, noai, fly, mem; /* the switches (eye: infinite eye powers; mem: the memory overlay) */
    /* 60 FPS Mode (GERA, experimental): gameplay frames may last
     * 1 v-blank instead of 2 */
    int fps60;
    int fly_init; /* the fly camera starts at the view of the next frame */
    float fly_p[3], fly_yaw, fly_pitch;
    int shot_hide;      /* frames left with the menus hidden (DBG_SHOT_FRAMES: this one is saved) */
    int nlv, lv[24][2]; /* the campaign levels on the card */
    const char *lvname[24];
    /* the level's weapons with a pickup */
    int nwp;
    uint32_t wp[16];
    char wpname[16][24];
    /* Jump to Checkpoint: the level's save points with a PlayerStart, by id */
    int nck, ck[32];
    char ckname[32][28];
    /* ... the save point chosen (0 none): jumped to in the next game step (objects_step) */
    int ckpt_req;
} g_dbg;
#ifdef GERA_PROF
int g_prof_fps60(void) {
    return g_dbg.fps60;
}
#endif
static void dbg_jump_checkpoint(Player *pl, int id);
static const BpdObject *dbg_ckjump_plan(int id, EaglCkjPlan *plan, int *nt);
static int g_dbg_live; /* the debug menu is up over the running game (Select in gameplay) */
/* (GERA) Profile Options -> Vita Options: Character Shadows and Glow / Heat Haze on by default; 60 FPS Mode
 * (g_dbg.fps60) and Dynamic Resolution off by default; kept in
 * ux0:data/GERA/vita.cfg for every profile (a GERA addition: the original profile has no room for it) and written
 * as soon as one changes (autosave). Read at the start-up; a missing file is written with the defaults, an unreadable
 * value keeps its default. */
static struct {
    /* Character Shadows: the shadow manager's slots and projectors (shadows_frame / _draw) */
    int shadows;
    int drs; /* Dynamic Resolution (drs.h) */
    /* Glow / Heat Haze: the glow filter (buckets 0x14 / 0x15 / 0x18) and the RenderType 3
     * heat haze (0x0e capture for it, 0x0f, its particles, 0x11); refraction models keep
     * their capture */
    int glow_haze;
    /* (Dynamic Resolution off by default, as 60 FPS Mode: the original's
     * full resolution and pacing first, the player's choice to trade them) */
} g_gfx = { 1, 0, 1 };
/* the sticks' values on the same page (eagl_stick_tune; GERA's sticks), kept in the same file: dead zones 0 .. 30 %
 * by 2, the look curve's exponent 1.0 .. 2.4 by 0.1 (2.4: the original's). In the file as whole numbers: the dead
 * zones in percent, the look curve in tenths. */
#define STICK_NDZ   16
#define STICK_NEXPO 15
static float stick_dz(int k) {
    return 0.02f * (float)k;
}
static float stick_expo(int k) {
    return 1.0f + 0.1f * (float)k;
}
static int stick_near(float v, float (*f)(int), int n) { /* the choice nearest to a value */
    int b = 0;
    for (int k = 1; k < n; k++)
        if (fabsf(f(k) - v) < fabsf(f(b) - v)) b = k;
    return b;
}
/* the eye powers' button on the same page (the Xbox's White button has no Vita twin): a new touch on the rear panel
 * (the default) or Select's press. The rear panel ignores a border on each side, where the fingers holding the Vita
 * rest: 0 .. 30 % of its width and height by 5, 15 % by default. In the file as whole numbers: eye_power_button 0 rear
 * touch / 1 Select, rear_touch_dead_zone in percent. */
enum { EYE_BUTTON_REAR_TOUCH, EYE_BUTTON_SELECT, EYE_NBUTTONS };
#define REAR_NDZ 7
static struct {
    int button;
    int rear_dz; /* the choice: rear_dz x 5 % */
} g_eye_in = { EYE_BUTTON_REAR_TOUCH, 3 };
/* the Debug Menu entry in Profile Options: a "gera_debug=1" line in vita.cfg (written back only while it is set, so
 * the players' file never names it). Without it the entry is hidden (eagl_ui's debug_menu NULL). */
static int g_gera_debug;
static int g_gfx_unsaved; /* a value changed on the page: saved when it closes (a held direction repeats) */
#define GFX_PATH DATA_ROOT "vita.cfg"
static void gfx_save(void);
static void gfx_load(void) {
    FILE *f = fopen(GFX_PATH, "r");
    if (!f) {
        LOG("graphics options: no %s, the defaults (60 FPS Mode and Dynamic Resolution off, the rest on)\n", GFX_PATH);
        gfx_save();
        return;
    }
    char line[64];
    while (fgets(line, sizeof line, f)) {
        int v;
        if (sscanf(line, "shadows=%d", &v) == 1)
            g_gfx.shadows = v != 0;
        else if (sscanf(line, "dynamic_resolution=%d", &v) == 1)
            g_gfx.drs = v != 0;
        else if (sscanf(line, "glow_heat_haze=%d", &v) == 1)
            g_gfx.glow_haze = v != 0;
        else if (sscanf(line, "fps60=%d", &v) == 1)
            g_dbg.fps60 = v != 0;
        /* (the sticks' values: on the page's steps, else the default kept) */
        else if (sscanf(line, "move_dead_zone=%d", &v) == 1 && v >= 0 && v <= 30 && v % 2 == 0)
            eagl_stick_tune.move_dz = stick_dz(v / 2);
        else if (sscanf(line, "look_dead_zone=%d", &v) == 1 && v >= 0 && v <= 30 && v % 2 == 0)
            eagl_stick_tune.look_dz = stick_dz(v / 2);
        else if (sscanf(line, "look_curve=%d", &v) == 1 && v >= 10 && v <= 24)
            eagl_stick_tune.expo = stick_expo(v - 10);
        /* (the eye powers' button and the rear touch dead zone: likewise) */
        else if (sscanf(line, "eye_power_button=%d", &v) == 1 && v >= 0 && v < EYE_NBUTTONS)
            g_eye_in.button = v;
        else if (sscanf(line, "rear_touch_dead_zone=%d", &v) == 1 && v >= 0 && v <= 5 * (REAR_NDZ - 1) && v % 5 == 0)
            g_eye_in.rear_dz = v / 5;
        else if (sscanf(line, "gera_debug=%d", &v) == 1)
            g_gera_debug = v != 0;
    }
    fclose(f);
    LOG("graphics options: 60 FPS Mode %d, shadows %d, dynamic resolution %d, glow / heat haze %d\n", g_dbg.fps60,
        g_gfx.shadows, g_gfx.drs, g_gfx.glow_haze);
    LOG("graphics options: sticks: move dead zone %.2f, look dead zone %.2f, look curve %.1f\n",
        (double)eagl_stick_tune.move_dz, (double)eagl_stick_tune.look_dz, (double)eagl_stick_tune.expo);
    LOG("graphics options: eye power button %s, rear touch dead zone %d%%\n",
        g_eye_in.button == EYE_BUTTON_SELECT ? "Select" : "rear touch", 5 * g_eye_in.rear_dz);
    LOG("graphics options: gera_debug %s: the Debug Menu is %s\n", g_gera_debug ? "set" : "not set",
        g_gera_debug ? "shown" : "hidden");
}
static void gfx_save(void) {
    /* (written whole, then put in place: a cut-off write leaves the old) */
    FILE *f = fopen(GFX_PATH ".tmp", "w");
    if (!f) {
        LOG("graphics options: cannot write %s\n", GFX_PATH);
        return;
    }
    int ok = fprintf(f,
                     "fps60=%d\nshadows=%d\ndynamic_resolution=%d\nglow_heat_haze=%d\nmove_dead_zone=%d\n"
                     "look_dead_zone=%d\nlook_curve=%d\neye_power_button=%d\nrear_touch_dead_zone=%d\n",
                     g_dbg.fps60, g_gfx.shadows, g_gfx.drs, g_gfx.glow_haze,
                     2 * stick_near(eagl_stick_tune.move_dz, stick_dz, STICK_NDZ),
                     2 * stick_near(eagl_stick_tune.look_dz, stick_dz, STICK_NDZ),
                     10 + stick_near(eagl_stick_tune.expo, stick_expo, STICK_NEXPO), g_eye_in.button,
                     5 * g_eye_in.rear_dz) > 0;
    if (g_gera_debug) ok = fprintf(f, "gera_debug=1\n") > 0 && ok;
    ok = !fclose(f) && ok;
    if (ok) {
        remove(GFX_PATH);
        ok = !rename(GFX_PATH ".tmp", GFX_PATH);
    } /* (sceIoRename does not replace) */
    else
        remove(GFX_PATH ".tmp");
    LOG("graphics options: %s %s\n", GFX_PATH, ok ? "saved" : "could NOT be saved");
}
/* the eye powers' rear touch (Eye Power Button: Rear Touch): 1 on a frame where a touch begins inside the rear panel's
 * active area less the dead zone's border. A touch is new when its id was not down at the previous frame's sample;
 * after frames without a sample (the pause menu, the debug menu, the fly camera) the touches down are taken as old, so
 * a finger kept on the panel across them does not count. Each touch counts on its own: a finger resting on the panel
 * does not hide another's tap. */
typedef struct {
    uint8_t id[SCE_TOUCH_MAX_REPORT]; /* the touches down at the last sample */
    int n, frame;                     /* (frame: the last sample's; -2 before the first) */
} RearTouch;
static int rear_touch_new(RearTouch *t, int frame) {
    static SceTouchPanelInfo pi;
    static int have_pi; /* 1: pi holds the panel's active area; -1: none (no dead zone then) */
    if (!have_pi) {
        have_pi = sceTouchGetPanelInfo(SCE_TOUCH_PORT_BACK, &pi) >= 0 && pi.maxAaX > pi.minAaX && pi.maxAaY > pi.minAaY
                      ? 1
                      : -1;
        if (have_pi > 0)
            LOG("eye input: rear panel %d..%d x %d..%d\n", pi.minAaX, pi.maxAaX, pi.minAaY, pi.maxAaY);
        else
            LOG("eye input: no rear panel area, the dead zone is not applied\n");
    }
    SceTouchData td;
    const int rc = sceTouchPeek(SCE_TOUCH_PORT_BACK, &td, 1), fresh = frame == t->frame + 1;
    int n = rc > 0 ? (int)td.reportNum : 0, hit = 0;
    if (n > SCE_TOUCH_MAX_REPORT) n = SCE_TOUCH_MAX_REPORT;
    /* the border on each side: rear_dz x 5 % of the active area's width and height */
    const int dz = have_pi > 0 ? g_eye_in.rear_dz : 0, bx = (pi.maxAaX - pi.minAaX) * 5 * dz / 100,
              by = (pi.maxAaY - pi.minAaY) * 5 * dz / 100;
    uint8_t id[SCE_TOUCH_MAX_REPORT];
    for (int i = 0; i < n; i++) {
        const SceTouchReport *r = &td.report[i];
        int old = 0;
        for (int j = 0; j < t->n; j++) old |= t->id[j] == r->id;
        id[i] = r->id;
        if (!fresh || old) continue;
        if (!dz ||
            (r->x >= pi.minAaX + bx && r->x <= pi.maxAaX - bx && r->y >= pi.minAaY + by && r->y <= pi.maxAaY - by))
            hit = 1;
#ifdef GERA_LOG
        else
            LOG("eye input: rear touch at %d, %d in the dead zone, ignored\n", r->x, r->y);
#endif
    }
    memcpy(t->id, id, (size_t)n);
    t->n = n;
    t->frame = frame;
#ifdef GERA_LOG
    { /* (diagnostics: the rear panel's peek result and report count whenever they change) */
        static int last_rc = -99, last_n = -1;
        if (rc != last_rc || n != last_n) {
            LOG("eye input: rear panel peek %d, reports %d f%d\n", rc, n, frame);
            last_rc = rc;
            last_n = n;
        }
    }
#endif
    return hit;
}
/* the world targets' sizes: drs.h's levels, and (measurement builds, GERA_DRS_PROBE) a third, RS_FBO960: the world
 * drawn off-screen at 960 x 544 and scaled 1:1, so the paused probe sees the off-screen path's own cost at the native
 * size */
#define RS_NT     3
#define RS_FBO960 2
static const DrsSize RS_SZ[RS_NT] = { { 960, 544 }, { 720, 408 }, { 960, 544 } };
/* (GERA) dynamic resolution (drs.h): the world's target this frame. Level 0
 * is the display, as always; level 1 is an off-screen target (720 x 408: colour texture + depth /
 * stencil, 2x MSAA as the display) scaled to the display before the HUD (rs_world_end). Every pass of the world uses
 * RS_W x RS_H and rs_bind_world() where it used W x H and the display. */
static struct {
    int level, w, h; /* this frame's world level and size (0: the display, W x H) */
    GLuint fb[RS_NT], tex[RS_NT], rb[RS_NT];
    SceGxmDepthStencilSurface *ds[RS_NT];
    int made[RS_NT]; /* 1 made, -1 could not be made */
    int broken;      /* (a target could not be made: no scaling for the session) */
    /* GPU samples still to drop (after the loop's start, a movie, a pace reset) */
    int skip;
    /* this frame turned the display depth's forced load / store off (rs_world_end) */
    int disp_off;
    int timing; /* the GPU frame timer is on (drs_timer_enable) */
    DrsCtl ctl;
    /* the scale to the display */
    Prog up;
    GLuint up_vbo;
} g_rs = { .w = W, .h = H };
#define RS_W (g_rs.w)
#define RS_H (g_rs.h)
extern SceGxmDepthStencilSurface gxm_depth_stencil_surface; /* vitaGL's display depth / stencil surface */
#ifdef GERA_DRS
/* GERA's vitaGL (tools/vitagl-drs.patch): an FBO's depth / stencil surface, made at once (0: the display's) */
extern SceGxmDepthStencilSurface *vglGetFramebufferDepthStencil(GLuint fb);
#endif
static SceGxmDepthStencilSurface *g_wds = &gxm_depth_stencil_surface; /* the world's depth / stencil this frame */
static void rs_bind_world(void) { /* the world's target and viewport (after an off-screen pass of the world) */
    glBindFramebuffer(GL_FRAMEBUFFER, g_rs.level ? g_rs.fb[g_rs.level] : 0);
    glViewport(0, 0, RS_W, RS_H);
}
static EaglParts *g_parts;   /* the level's particle systems (eagl_part.c), stepped by the script */
static EaglLights *g_lights; /* the dynamic lights (eagl_light.c): DynamicLights, muzzle and explosion lights */
/* compartment variant 4 (eagl_lights_cpt): per compartment, the frame's light data (16 x {rgb / 255, 1 / r^2},
 * {pos, 1}), per mesh its four light indices into it (-1 none: variant 3), and (model, group) -> mesh */
static float (**g_cldata)[8];
static int8_t (**g_mlidx)[4];
/* [ci][model * g_grpn[ci] + group] -> mesh, -1 none */
static int32_t **g_grpmesh;
static uint16_t *g_grpn, *g_grpno;
static int g_lights_off; /* (debug) the dynamic lights not drawn */
static void light_user(void *ctx, uint32_t msg);
static uint32_t g_nchunk; /* (defined with the streaming state below) */
/* the drawing visibility (eagl_cptvis.h): per chunk, it renders this frame (on and
 * its tree's root not wholly outside the camera's ten planes); per chunk its group enables (model x g_grpn + group, 0
 * at the build; the walk keeps them, with the tree's node flags in g_shcpt);
 * g_vis_all: a camera the engine has no culling for (the overview, the non-walking views): every resident group draws
 */
static uint8_t *g_cvis;
static uint8_t **g_cen;
static int g_vis_all = 1;
static int bullet_ray_mat(void *ctx, const float a[3], const float b[3], uint32_t layer, float *f, float n[3], int *mat,
                          int *comp);
static int world_ray_skip(void *ctx, const float a[3], const float b[3], uint32_t layer, int skip_obj, float *f,
                          float n[3]);
static int thrown_world_ray(void *ctx, const float a[3], const float b[3], uint32_t layer, float *f, float n[3],
                            int *mat, int *comp, int *part);
static int thrown_part_frame(void *ctx, int obj, int part, float M[16]);
/* the CharacterProxy objects (eagl_obj.h): their box phantoms in the collision world while alive;
 * each step after the world step (the objects'): v = (1 / s) x (target - the proxy's position) with s = the
 * step's v-blanks / 59.94, integrate {s, 1 / s}: its listener
 * pushes the characters it touches and KillsOnImpact kills them (eagl_char.c box_touch); then the proxy at the target
 * */
static void cproxy_step(float dt) {
    if (!g_objw || !(dt > 0.0f)) return;
    float inv = 1.0f / dt;
    int n = eagl_objects_count(g_objw);
    for (int i = 0; i < n; i++) {
        float t[3];
        int alive = 0;
        HkpProxy *px = eagl_objects_cproxy(g_objw, i, t, &alive);
        if (!px) continue;
        if (!alive) {
            coll_char_remove(&g_coll, px);
            continue;
        }
        coll_char_add(&g_coll, px);
        for (int k = 0; k < 3; k++) {
            px->box_v[k] = inv * (t[k] - px->pos[k]);
            px->vel[k] = px->box_v[k];
        }
        hkp_integrate(px, &g_coll, dt);
        hkp_set_position(px, t);
    }
}
static void obj_pos_q(int obj, float p[3]) {
    eagl_objects_pos(g_objw, obj, p);
}
static int obj_credit_q(int obj) {
    return eagl_objects_credit(g_objw, obj);
}
static int obj_ghost_q(int obj) {
    return eagl_objects_is_cproxy(g_objw, obj);
}
static int obj_bullet(void *ctx, int obj, const EaglObjHit *h, const float dir[3]);
static int obj_explosion(void *ctx, const EaglExplosion *e);
static void mech_explode(void *ctx, const EaglExplosion *e);
static void impact_particles(void *ctx, uint32_t t, const float pos[3], const float n[3]);
static int area_ray(void *ctx, const float *a, const float *b, float *f);
static void area_hit(void *ctx, int k, const float *pos, uint32_t *snd, uint32_t *fx);
#define PJ_QCAP 16383 /* (the particle jobs, below) part_batch draws at most this many quads a system */
static void pj_init(void);
static void pj_clear(void);
static int pj_pregen(void *ctx, int sys, int *n);
static void pt_cells_make(const EaglParts *PS);
static void skw_init(void);
static int g_part_view; /* set for the frame's main view: its draw is the particles' render update */
static int g_frame;
static uint32_t g_dynver;
/* g_coll's moving triangles are the object list's at version g_ho_ver (set by the
 * hand-off below; 0 after anything else gave g_coll its moving triangles) */
static int g_ho_ok;
static uint32_t g_ho_ver;
/* script log lines are buffered and written outside the timed frames (memory-card writes stall frames) */
static char *g_slog;
static size_t g_slog_len, g_slog_cap;
static void script_log(const char *line) {
    size_t l = strlen(line);
    if (g_slog_len + l + 2 > g_slog_cap) {
        size_t cap = g_slog_cap ? g_slog_cap * 2 : 65536;
        while (cap < g_slog_len + l + 2) cap *= 2;
        char *n = realloc(g_slog, cap);
        if (!n) return;
        g_slog = n;
        g_slog_cap = cap;
    }
    memcpy(g_slog + g_slog_len, line, l);
    g_slog_len += l;
    g_slog[g_slog_len++] = '\n';
}
static void script_log_flush(void) {
#ifdef GERA_LOG
    if (g_slog_len && g_log) log_put(g_slog, g_slog_len);
#endif
    g_slog_len = 0;
}
/* 0 normal, 1 lighting only, 2 texture only (diagnostics) */
static float g_lmin[3] = { INFINITY, INFINITY, INFINITY }, g_lmax[3] = { -INFINITY, -INFINITY, -INFINITY };

static GLuint upload(const ShpxImage *img) {
    return tex_upload(img);
} /* every level the image carries */

/* Binds a texture to the active unit with the binding's address mode (bit 0 clamp U, bit 1 clamp V) and its TAR mip
 * mode (TEX_MIP_*; the stage apply writes both per binding). Textures are shared between bindings with
 * different modes, so each is set when it changes. */
static uint8_t g_wrapstate[16384];
static void bind_stage(GLuint t, uint8_t clamp, uint8_t mip) {
    glBindTexture(GL_TEXTURE_2D, t);
    tex_mip_mode(t, mip);
    if (t >= sizeof(g_wrapstate)) return;
    uint8_t want = clamp | 0x80;
    if (g_wrapstate[t] == want) return;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, clamp & 1 ? GL_CLAMP_TO_EDGE : GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, clamp & 2 ? GL_CLAMP_TO_EDGE : GL_REPEAT);
    g_wrapstate[t] = want;
}

static GLuint upload(const ShpxImage *img);
static void *part_tex(void *ctx, const char *name);
static void water_load(const Viv *lv, const EaglCpt *c);

/* level.viv's texture packs (.xsh): placed-object textures live there (e.g. single_frame_textures.xsh) */
static uint8_t **g_lvpack;
static uint32_t *g_lvpack_size, g_nlvpack;

/* The engine registers a compartment's textures by name in one table when it loads (lookup,
 * add if absent) and links the compartment's models through it, so an arena's later chunks use textures of
 * its first chunk's pack (1_3: c13 / c14 take c12's). GERA: an entry per name, held by the slots using it; looked up
 * first, else decoded from the slot's own pack, then a resident compartment's, then level.viv's packs. */
/* per slot: the entries it holds */
static int **g_ctex;
static int *g_nctex, *g_cctex;
typedef struct {
    char name[8];
    ShpxImage img;
    int ok, amin;
} PrepTex; /* amin: tex_upload_min_alpha (the reader) */
/* the images prepared for the slot being built */
static PrepTex *g_pretex;
static uint32_t g_npretex;
static GLuint level_texture(uint32_t ci, const char *name) {
    int idx = -1;
    for (uint32_t i = 0; i < g_ntex; i++)
        if (g_tex[i].refs > 0 && !strcmp(g_tex[i].name, name)) {
            idx = (int)i;
            break;
        }
    if (idx < 0) {
        ShpxImage img;
        int rc = -1, pre = 0, amin = -1;
        for (uint32_t k = 0; k < g_npretex; k++) /* decoded by the reader thread (prep_run) */
            if (!strcmp(g_pretex[k].name, name)) {
                pre = 1;
                if (g_pretex[k].ok) {
                    img = g_pretex[k].img;
                    rc = 0;
                    amin = g_pretex[k].amin;
                }
                break;
            }
        if (!pre && g_cpt[ci].pack) rc = shpx_decode_named(g_cpt[ci].pack, g_cpt[ci].pack_size, name, &img);
        for (uint32_t j = 0; !pre && rc && j < g_ncpt; j++) /* resident compartments only keep their packs */
            if (j != ci && g_cpt[j].pack) rc = shpx_decode_named(g_cpt[j].pack, g_cpt[j].pack_size, name, &img);
        for (uint32_t j = 0; !pre && rc && j < g_nlvpack; j++)
            rc = shpx_decode_named(g_lvpack[j], g_lvpack_size[j], name, &img);
        GLuint t = 0;
#ifdef GERA_PROF
        uint64_t pu0 = sceKernelGetProcessTimeWide();
        tex_pf_on = g_spf_build;
#endif
        if (rc == 0) {
            t = pre ? tex_upload_pre(&img, amin) : upload(&img);
            if (!pre) shpx_free(&img);
        }
#ifdef GERA_PROF
        tex_pf_on = 0;
        if (g_spf_build && rc == 0) {
            SPF_ADD(SPF_BUP, sceKernelGetProcessTimeWide() - pu0);
            SPF_ADD(SPF_NUP, 1);
        }
#endif
        for (uint32_t i = 0; i < g_ntex && idx < 0; i++)
            if (g_tex[i].refs == 0) idx = (int)i;
        if (idx < 0) {
            if (g_ntex == g_texcap) {
                g_texcap = g_texcap ? g_texcap * 2 : 256;
                g_tex = realloc(g_tex, g_texcap * sizeof(TexEntry));
            }
            idx = (int)g_ntex++;
        }
        snprintf(g_tex[idx].name, sizeof(g_tex[idx].name), "%s", name);
        g_tex[idx].tex = t;
        g_tex[idx].refs = 0;
    }
    g_tex[idx].refs++;
    if (g_nctex[ci] == g_cctex[ci]) {
        g_cctex[ci] = g_cctex[ci] ? g_cctex[ci] * 2 : 64;
        g_ctex[ci] = realloc(g_ctex[ci], g_cctex[ci] * sizeof(int));
    }
    g_ctex[ci][g_nctex[ci]++] = idx;
    return g_tex[idx].tex;
}
static void slot_textures_release(uint32_t ci) {
    for (int k = 0; k < g_nctex[ci]; k++) {
        TexEntry *t = &g_tex[g_ctex[ci][k]];
        if (--t->refs > 0) continue;
        if (t->tex) {
            if (t->tex < sizeof(g_wrapstate)) g_wrapstate[t->tex] = 0; /* the name may be handed out again */
            tex_delete(t->tex);
        }
        t->tex = 0;
        t->name[0] = 0;
    }
    g_nctex[ci] = 0;
}

/* Shaders are GLSL: this vitaGL build translates GLSL to the Vita's shader language, compiling at link time. */
/* Shaders re-implementing the decoded EAGL main-path combines. Shared pieces:
 * - fog: linear in eye depth, colour' = mix(colour, fogCol * fogMix.x, (1 - f) * fogMix.y), fogMix being the
 *   per-mesh fog constants;
 * - alpha test (GeoPrimState): discard unless alpha > aRef (aRef < 0: test off);
 * - aOut >= 0 replaces the output alpha: the constant-alpha blend modes (vitaGL has no blend colour) are
 *   drawn as SRC_ALPHA blends with the constant as the fragment's alpha, after the alpha test. */
#define FOG_DECL                                                                                                       \
    "uniform vec3 fogCol; uniform vec2 fogRange; uniform vec2 fogMix; uniform float aRef; uniform float aOut; varying float vDist;\n"
#define FOG_APPLY                                                                                                      \
    "  float f = clamp((fogRange.y - vDist) / (fogRange.y - fogRange.x), 0.0, 1.0);\n"                                 \
    "  c = mix(c, fogCol * fogMix.x, (1.0 - f) * fogMix.y);\n"                                                         \
    "  gl_FragColor = vec4(c, aOut >= 0.0 ? aOut : a); }\n"
#define ATEST "  if (!(a > aRef)) discard;\n"
#define VS_HEAD                                                                                                                                 \
    "attribute vec3 aPos; attribute vec2 aUv0; attribute vec2 aUv1; attribute vec2 aUv2; attribute vec4 aCol;\n"                                \
    "attribute vec3 aNrm; uniform mat4 mvp; varying vec2 vUv0; varying vec2 vUv1; varying vec2 vUv2; varying vec4 vCol; varying float vDist;\n" \
    "uniform vec4 uTm0; uniform vec4 uTm1; uniform vec4 uTm2;\n"
/* uTm0..2: the mesh's texture matrices (EaglCptMesh.texm; identity when it has none): stage 0 rows 0 / 1 in uTm0, row 3
 * in uTm1.xy; stage 1 rows 0 / 1 in uTm2, row 3 in uTm1.zw (uv' = u row0 + v row1 + row3, as the Msh programs).
 * Three uniforms, not a vec4[3]: vitaGL left the array's values unset here (every UV collapsed to one texel), while
 * separate uniforms are what every other per-mesh value uses. */
#define VS_POS                                                                                                         \
    "  gl_Position = mvp * vec4(aPos, 1.0); vUv0 = aUv0.x * uTm0.xy + aUv0.y * uTm0.zw + uTm1.xy; vDist = gl_Position.w;\n"
#define UV1T "aUv1.x * uTm2.xy + aUv1.y * uTm2.zw + uTm1.zw"
static const char *VS_PLAIN = VS_HEAD "void main() {\n" VS_POS "  vCol = aCol; }\n";
static const char *VS_LM = VS_HEAD "void main() {\n" VS_POS "  vUv1 = " UV1T "; vCol = aCol; }\n";
static const char *VS_TWOLM = VS_HEAD "void main() {\n" VS_POS "  vUv1 = " UV1T "; vUv2 = aUv2; vCol = aCol; }\n";
/* Variant 4 of the compartment families (Moh3_Cpt_<family>4): up to four lights from
 * Compartment::Lights by the mesh's ActiveLights, each adding colour x max(1 - d^2 / r^2, 0)^2 x max(L.N, 0) / |L| to
 * the vertex colour (L = light - vertex, world space; the output colour saturates), before the family's own colour
 * work. lgt[2i] = {rgb / 255, 1 / r^2}, lgt[2i + 1] = {position, 1}; unused slots are black. */
#define VS_LGT                                                                                                                    \
    "uniform vec4 lgt[8];\n"                                                                                                      \
    "vec3 dl(vec3 P, vec3 N) { vec3 s = vec3(0.0);\n"                                                                             \
    "  for (int i = 0; i < 4; i++) { vec3 L = lgt[2 * i + 1].xyz - P; float d2 = dot(L, L);\n"                                    \
    "    float a = max(1.0 - d2 * lgt[2 * i].w, 0.0); s += lgt[2 * i].rgb * (a * a * max(dot(L, N), 0.0) * inversesqrt(d2)); }\n" \
    "  return s; }\n"
#define LCOL "  vec4 lc = vec4(clamp(aCol.rgb + dl(aPos, aNrm), 0.0, 1.0), aCol.a);\n"
static const char *VS_PLAIN_L = VS_HEAD VS_LGT "void main() {\n" VS_POS LCOL "  vCol = lc; }\n";
static const char *VS_LM_L = VS_HEAD VS_LGT "void main() {\n" VS_POS LCOL "  vUv1 = " UV1T "; vCol = lc; }\n";
static const char *VS_TWOLM_L =
    VS_HEAD VS_LGT "void main() {\n" VS_POS LCOL "  vUv1 = " UV1T "; vUv2 = aUv2; vCol = lc; }\n";
/* Env-map texture coordinates (Texture1Envmap): reflect the camera-to-vertex direction about the normal and
 * sphere-map it, or (mode >= 0.5) use the view direction's x/z, scaled. */
#define ENV_BODY                                                                                                       \
    "  vec3 V = normalize(aEnvPos - camPos);\n"                                                                        \
    "  vec3 R = V - 2.0 * dot(V, aNrm) * aNrm;\n"                                                                      \
    "  float m = 0.5 * inversesqrt(R.x * R.x + R.y * R.y + (R.z + 1.0) * (R.z + 1.0));\n"                              \
    "  vUv1 = mix(R.xy * m + 0.5, V.xz * 0.875, step(0.5, envMode)); }\n"
static const char *VS_ENV_L = VS_HEAD VS_LGT "uniform vec3 camPos; uniform float envMode; attribute vec3 aEnvPos;\n"
                                             "void main() {\n" VS_POS LCOL "  vCol = lc;\n" ENV_BODY;
static const char *VS_ENV =
    VS_HEAD "uniform vec3 camPos; uniform float envMode; attribute vec3 aEnvPos;\n"
            "void main() {\n" VS_POS "  vCol = aCol;\n"
            "  vec3 V = normalize(aEnvPos - camPos);\n"
            "  vec3 R = V - 2.0 * dot(V, aNrm) * aNrm;\n"
            "  float m = 0.5 * inversesqrt(R.x * R.x + R.y * R.y + (R.z + 1.0) * (R.z + 1.0));\n"
            "  vUv1 = mix(R.xy * m + 0.5, V.xz * 0.875, step(0.5, envMode)); }\n";
/* Variant 4 of the placed-object families (Moh3_Msh_Texture1 / Texture1Envmap / Color / Texture2 4):
 * N = normalize(the model matrix's 3x3 (c[-92..-90]) x the model-space normal); the irradiance block
 * (c[-88..-79] = expansion of the node's sample plus lights) evaluated at N:
 * c0 + c1 x^2 + c2 y^2 + c3 z^2 + c4 xy + c5 zx + c6 yz + c7 x + c8 y + c9 z; oD0.rgb = that x (v_col x
 * GlobalColorScale + offset).rgb, oD0.a = the base alpha, saturated (oD1 = its w, unused by the pixel stages).
 * Everything else as variant 3 (the env coordinates keep the model-space normal). nrot[a] = column a of the
 * row-vector world matrix. */
#define VS_OSH                                                                                                          \
    "uniform vec4 irr[10]; uniform vec4 nrot[3];\n"                                                                     \
    "vec4 ocol() { vec3 n = normalize(vec3(dot(nrot[0].xyz, aNrm), dot(nrot[1].xyz, aNrm), dot(nrot[2].xyz, aNrm)));\n" \
    "  vec3 sq = n * n; vec3 cr = n * n.yzx;\n"                                                                         \
    "  vec3 s = irr[0].xyz + irr[1].xyz * sq.x + irr[2].xyz * sq.y + irr[3].xyz * sq.z + irr[4].xyz * cr.x\n"           \
    "         + irr[5].xyz * cr.z + irr[6].xyz * cr.y + irr[7].xyz * n.x + irr[8].xyz * n.y + irr[9].xyz * n.z;\n"      \
    "  return vec4(clamp(s * aCol.rgb, 0.0, 1.0), clamp(aCol.a, 0.0, 1.0)); }\n"
static const char *VS_PLAIN_O = VS_HEAD VS_OSH "void main() {\n" VS_POS "  vCol = ocol(); }\n";
/* Moh3_Msh_Texture24 */
static const char *VS_TWO_O = VS_HEAD VS_OSH "void main() {\n" VS_POS "  vUv1 = " UV1T "; vCol = ocol(); }\n";
static const char *VS_ENV_O = VS_HEAD VS_OSH "uniform vec3 camPos; uniform float envMode; attribute vec3 aEnvPos;\n"
                                             "void main() {\n" VS_POS "  vCol = ocol();\n" ENV_BODY;
/* the GPU-posed placed objects' env programs (object_gpu): VS_ENV / VS_ENV_O with the env position put through
 * the part's matrix wld, as the CPU re-pose did (its normal was never rotated: aNrm as before); the position goes
 * through mvp = mvp x wld (cpt_draw_mesh) */
#define ENV_BODY_W                                                                                                     \
    "  vec3 V = normalize((wld * vec4(aEnvPos, 1.0)).xyz - camPos);\n"                                                 \
    "  vec3 R = V - 2.0 * dot(V, aNrm) * aNrm;\n"                                                                      \
    "  float m = 0.5 * inversesqrt(R.x * R.x + R.y * R.y + (R.z + 1.0) * (R.z + 1.0));\n"                              \
    "  vUv1 = mix(R.xy * m + 0.5, V.xz * 0.875, step(0.5, envMode)); }\n"
static const char *VS_ENV_W =
    VS_HEAD "uniform vec3 camPos; uniform float envMode; attribute vec3 aEnvPos; uniform mat4 wld;\n"
            "void main() {\n" VS_POS "  vCol = aCol;\n" ENV_BODY_W;
static const char *VS_ENV_OW =
    VS_HEAD VS_OSH "uniform vec3 camPos; uniform float envMode; attribute vec3 aEnvPos; uniform mat4 wld;\n"
                   "void main() {\n" VS_POS "  vCol = ocol();\n" ENV_BODY_W;
/* Falloff families: vertex colour x mix(edge-on colour, facing colour, t), where t is the cubed, offset and
 * scaled cosine between the view direction and the normal, clamped (fall0 = clamp, fall1 = offset .x / scale .w,
 * fall2 = facing colour, fall3 = edge-on colour). */
#define FALLOFF                                                                                                        \
    "  vec3 L = camPos - aPos;\n"                                                                                      \
    "  vec3 R = (2.0 * aNrm * dot(L, aNrm) - L) * inversesqrt(dot(L, L));\n"                                           \
    "  float t = (dot(R, aNrm) - fall1.x) * fall1.w; t = clamp(t * t * t, fall0.x, fall0.y);\n"                        \
    "  vCol = clamp(aCol * mix(fall3, fall2, t), 0.0, 1.0); }\n"
#define FALLOFF_L                                                                                                      \
    "  vec3 L = camPos - aPos;\n"                                                                                      \
    "  vec3 R = (2.0 * aNrm * dot(L, aNrm) - L) * inversesqrt(dot(L, L));\n"                                           \
    "  float t = (dot(R, aNrm) - fall1.x) * fall1.w; t = clamp(t * t * t, fall0.x, fall0.y);\n"                        \
    "  vCol = clamp(vec4(aCol.rgb + dl(aPos, aNrm), aCol.a) * mix(fall3, fall2, t), 0.0, 1.0); }\n"
static const char *VS_FALL1 = VS_HEAD "uniform vec3 camPos; uniform vec4 fall0, fall1, fall2, fall3;\n"
                                      "void main() {\n" VS_POS FALLOFF;
static const char *VS_FALL2 = VS_HEAD "uniform vec3 camPos; uniform vec4 fall0, fall1, fall2, fall3;\n"
                                      "void main() {\n" VS_POS "  vUv1 = " UV1T ";\n" FALLOFF;
static const char *VS_FALL1_L = VS_HEAD VS_LGT "uniform vec3 camPos; uniform vec4 fall0, fall1, fall2, fall3;\n"
                                               "void main() {\n" VS_POS FALLOFF_L;
static const char *VS_FALL2_L = VS_HEAD VS_LGT "uniform vec3 camPos; uniform vec4 fall0, fall1, fall2, fall3;\n"
                                               "void main() {\n" VS_POS "  vUv1 = " UV1T ";\n" FALLOFF_L;
#define FS_HEAD                                                                                                        \
    "uniform sampler2D tex0; uniform sampler2D tex1; uniform sampler2D tex2; uniform vec4 k0, k1, k2, k3;\n"           \
    "varying vec2 vUv0; varying vec2 vUv1; varying vec2 vUv2; varying vec4 vCol;\n" FOG_DECL
/* Msh_Color (placed objects): the vertex colour as is; no texture, no fog (final combiner unused). */
static const char *FS_COLOR =
    FS_HEAD "void main() {\n"
            "  float a = vCol.a;\n" ATEST "  gl_FragColor = vec4(vCol.rgb, aOut >= 0.0 ? aOut : a); }\n";
/* Msh_Glow (the bloom cards, e.g. 1_3's NXM_AtriumBLOOM.msh; Moh3_Msh_Glow0..5: VS position + oD0 = the vertex colour,
 * PS one stage r0.rgb = r0.a = v0.a, final combiner unused, so no fog): the vertex alpha as a grey, the vertex colour's
 * rgb unused; drawn with the method's blend (SRCALPHA, ONE: adds alpha squared), no texture. */
static const char *FS_GLOW =
    FS_HEAD "void main() {\n"
            "  float a = vCol.a;\n" ATEST "  gl_FragColor = vec4(vec3(a), aOut >= 0.0 ? aOut : a); }\n";
/* Msh_Refractive_* (bucket 0x12, after the screen copy; decoded Moh3_Msh_Refractive_Texture13 / Texture1Lightmap3 /
 * Falloff3). The vertex program takes the vertex's screen position (c[-38] / c[-37], the viewport, then ScreenScale
 * (1 / width, 1 / height): u, top = 0), offsets it by d = (u + k.y) x k.z x strength x k.x (k.y = -0.5, k.z = 2: the
 * offset grows from the screen centre) and writes the projective coordinate (u w - d w^2, w): after the divide the
 * screen copy is sampled at u - d w, so the shift also grows with the depth. CRefraction::pScreenTexture is the frame
 * copied and blurred at bucket 0x0e (the haze's 128 x 128 result). vScr is that coordinate in GL's
 * orientation (bottom = 0), divided in the fragment program. Variant 4 only drops GlobalColorScale / Offset, which GERA
 * takes as 1 / 0 as for every placed-object family, so one program serves both variants. */
#define VS_SCR                                                                                                         \
    "uniform vec4 rfr; varying vec3 vScr;\n"                                                                           \
    "vec3 scr(vec4 P) { vec2 u = vec2(0.5 + 0.5 * P.x / P.w, 0.5 - 0.5 * P.y / P.w);\n"                                \
    "  vec2 t = u - (u + rfr.y) * (rfr.z * rfr.w * rfr.x * P.w);\n"                                                    \
    "  return vec3(t.x, 1.0 - t.y, 1.0) * P.w; }\n"
#define SCR "(vScr.xy / vScr.z)"
/* (diagnostics, logging build: D-pad up) 1: the screen sample alone, 2: the screen coordinate as red / green, 3: the
 * screen sampled upside down */
#define RDBG(S)                                                                                                        \
    "  vec2 dq = " SCR "; c = rdbg < 0.5 ? c : rdbg < 1.5 ? sc : rdbg < 2.5 ? vec3(fract(dq), 0.0) : texture2D(" S     \
    ", vec2(dq.x, 1.0 - dq.y)).rgb;\n"
static const char *VS_RTEX1 = VS_HEAD VS_SCR "void main() {\n" VS_POS "  vCol = aCol; vScr = scr(gl_Position); }\n";
static const char *VS_RLM =
    VS_HEAD VS_SCR "void main() {\n" VS_POS "  vUv1 = " UV1T "; vCol = aCol; vScr = scr(gl_Position); }\n";
/* Falloff (BulletDistortion): vertex colour x mix(edge-on c[-63], facing c[-64], t), t from the reflected view vector
 * as the Falloff families, with the model matrix's position (c[-92..-90]) and its 3x3 on the normal (c[-88..-86], not
 * renormalised): wld / nrot. */
static const char *VS_RFALL = VS_HEAD VS_SCR
    "uniform vec3 camPos; uniform vec4 fall0, fall1, fall2, fall3; uniform mat4 wld; uniform vec4 nrot[3];\n"
    "void main() {\n" VS_POS "  vScr = scr(gl_Position);\n"
    "  vec3 N = vec3(dot(nrot[0].xyz, aNrm), dot(nrot[1].xyz, aNrm), dot(nrot[2].xyz, aNrm));\n"
    "  vec3 L = camPos - (wld * vec4(aPos, 1.0)).xyz;\n"
    "  vec3 R = (2.0 * N * dot(L, N) - L) * inversesqrt(dot(L, L));\n"
    "  float t = (dot(R, N) - fall1.x) * fall1.w; t = clamp(t * t * t, fall0.x, fall0.y);\n"
    "  vCol = clamp(aCol * mix(fall3, fall2, t), 0.0, 1.0); }\n";
/* Texture1: r0 = t0.a t0 + (1 - t0.a) screen; x vertex colour x 2; fog (F = c0.a); alpha 1 */
static const char *FS_RTEX1 = FS_HEAD
    "varying vec3 vScr; uniform float rdbg;\nvoid main() {\n"
    "  vec4 t = texture2D(tex0, vUv0); vec3 sc = texture2D(tex1, " SCR ").rgb;\n"
    "  vec3 c = clamp(t.a * t.rgb + sc * (1.0 - t.a), 0.0, 1.0); c = clamp(vCol.rgb * c * 2.0, 0.0, 1.0);\n" RDBG(
        "tex1") "  float a = 1.0;\n" ATEST FOG_APPLY;
/* Texture1Lightmap: as Texture1 with the screen in stage 2, then x the lightmap's alpha (second set); F = 1; alpha 1 */
static const char *FS_RLM = FS_HEAD
    "varying vec3 vScr; uniform float rdbg;\nvoid main() {\n"
    "  vec4 t = texture2D(tex0, vUv0); float lm = texture2D(tex1, vUv1).a; vec3 sc = texture2D(tex2, " SCR ").rgb;\n"
    "  vec3 c = clamp(t.a * t.rgb + sc * (1.0 - t.a), 0.0, 1.0); c = clamp(vCol.rgb * c * 2.0, 0.0, 1.0); c = lm * c;\n" RDBG(
        "tex2") "  float a = 1.0;\n" ATEST FOG_APPLY;
/* Falloff: screen x vertex colour x 4; alpha the vertex alpha; F = c0.a */
static const char *FS_RFALL = FS_HEAD
    "varying vec3 vScr; uniform float rdbg;\nvoid main() {\n"
    "  vec3 sc = texture2D(tex0, " SCR
    ").rgb; vec3 c = clamp(vCol.rgb * sc * 4.0, 0.0, 1.0);\n" RDBG("tex0") "  float a = vCol.a;\n" ATEST FOG_APPLY;
/* Texture1 / Falloff_Texture1: vertex colour x texture x 2 (combiner stages clamp, so the clamps stay). */
static const char *FS_PLAIN = FS_HEAD "void main() {\n"
                                      "  vec4 t = texture2D(tex0, vUv0);\n  float a = vCol.a * t.a;\n" ATEST
                                      "  vec3 c = clamp(vCol.rgb * t.rgb * 2.0, 0.0, 1.0);\n" FOG_APPLY;
/* Texture1Lightmap: base x lightmap.alpha x 2, then x vertex colour x 2. LM_HALF: lightmap fixed at 0.5. */
static const char *FS_LM = FS_HEAD
    "void main() {\n"
    "  vec4 t = texture2D(tex0, vUv0);\n  float lm = texture2D(tex1, vUv1).a;\n  float a = vCol.a * t.a;\n" ATEST
    "  vec3 c = clamp(vCol.rgb * clamp(t.rgb * lm * 2.0, 0.0, 1.0) * 2.0, 0.0, 1.0);\n" FOG_APPLY;
static const char *FS_LM_HALF = FS_HEAD
    "void main() {\n"
    "  vec4 t = texture2D(tex0, vUv0);\n  float lm = 0.5 + 0.0 * texture2D(tex1, vUv1).a;\n  float a = vCol.a * t.a;\n" ATEST
    "  vec3 c = clamp(vCol.rgb * clamp(t.rgb * lm * 2.0, 0.0, 1.0) * 2.0, 0.0, 1.0);\n" FOG_APPLY;
/* Texture1Envmap, k0 = ps0: reflection = env x (base.a x ps0.a + ps0.b); base' = base if ps0.a + ps0.b >= 0.5,
 * else base + env - 0.5; colour = (base' + reflection) x vertex colour x 2. */
static const char *FS_ENV = FS_HEAD
    "void main() {\n"
    "  vec4 t = texture2D(tex0, vUv0);\n  vec3 e = texture2D(tex1, vUv1).rgb;\n  float a = vCol.a * t.a;\n" ATEST
    "  vec3 refl = clamp(e * (t.a * k0.a + k0.b), 0.0, 1.0);\n"
    "  vec3 base = mix(clamp(t.rgb + e - 0.5, -1.0, 1.0), t.rgb, step(0.5, k0.b + k0.a));\n"
    "  vec3 c = clamp(vCol.rgb * clamp(base + refl, -1.0, 1.0) * 2.0, 0.0, 1.0);\n" FOG_APPLY;
/* Texture2 / Falloff_Texture2: cross-fade mix(base, second, second.a x vertex.a) or additive base + second x ps1.a,
 * chosen by ps0.a; then x vertex colour x 2. */
static const char *FS_TWO = FS_HEAD
    "void main() {\n"
    "  vec4 t = texture2D(tex0, vUv0);\n  vec4 second = texture2D(tex1, vUv1);\n  float a = vCol.a * t.a;\n" ATEST
    "  vec3 xfade = mix(t.rgb, second.rgb, second.a * vCol.a);\n"
    "  vec3 xadd = clamp(t.rgb + second.rgb * k1.a, 0.0, 1.0);\n"
    "  vec3 c = clamp(vCol.rgb * mix(xfade, xadd, k0.a) * 2.0, 0.0, 1.0);\n" FOG_APPLY;
/* Texture2Lightmap: (cross-fade(base, second, second.a) x ps1.b + (base + second x ps2.a) x ps1.a) x vertex.a,
 * x lightmap (third UV set) x 2, x vertex colour x 2; alpha is the base's alone. */
static const char *FS_TWOLM = FS_HEAD
    "void main() {\n"
    "  vec4 t = texture2D(tex0, vUv0);\n  vec4 second = texture2D(tex1, vUv1);\n  float lm = texture2D(tex2, vUv2).a;\n"
    "  float a = t.a;\n" ATEST "  vec3 xadd = clamp(t.rgb + second.rgb * k2.a, 0.0, 1.0);\n"
    "  vec3 xfade = mix(t.rgb, second.rgb, second.a);\n"
    "  vec3 sum = clamp(xfade * (k1.b * vCol.a) + xadd * (k1.a * vCol.a), 0.0, 1.0);\n"
    "  sum = clamp(lm * sum * 2.0, 0.0, 1.0);\n"
    "  vec3 c = clamp(vCol.rgb * sum * 2.0, 0.0, 1.0);\n" FOG_APPLY;

/* GPU: the same programs with the colour maths in half precision (fp16, 11-bit significand), where the Vita's
 * compiler takes them (make_program_f16 falls back to the float sources). What stays float: texture coordinates
 * and the fog distance (the varyings and uniforms are untouched), the alpha and its test (ATEST: mesh_fast's flags
 * and the twins rely on the float alpha), the fragment's output alpha, and the env family's step on k0, a threshold.
 * The colour stages work on 8-bit inputs and clamp to [0, 1] (the Xbox's combiners were ~9-bit); fp16 rounding is
 * below 1/8 of a 1/255 step per operation, so the 8-bit result matches except, at most, a 1/255 rounding difference
 * on a few pixels. saturate() = clamp(x, 0, 1). */
#define FOG_APPLY_F16                                                                                                  \
    "  float f = clamp((fogRange.y - vDist) / (fogRange.y - fogRange.x), 0.0, 1.0);\n"                                 \
    "  half3 fc = (half3)(fogCol * fogMix.x); half fw = (half)((1.0 - f) * fogMix.y); c = mix(c, fc, fw);\n"           \
    "  gl_FragColor = vec4(vec3(c), aOut >= 0.0 ? aOut : a); }\n"
static const char *FS_PLAIN_F16 =
    FS_HEAD "void main() {\n"
            "  vec4 t = texture2D(tex0, vUv0);\n  float a = vCol.a * t.a;\n" ATEST
            "  half3 c = saturate((half3)(vCol.rgb) * (half3)(t.rgb) * (half)(2.0));\n" FOG_APPLY_F16;
static const char *FS_LM_F16 = FS_HEAD
    "void main() {\n"
    "  vec4 t = texture2D(tex0, vUv0);\n  half lm = (half)(texture2D(tex1, vUv1).a);\n  float a = vCol.a * t.a;\n" ATEST
    "  half3 c = saturate((half3)(vCol.rgb) * saturate((half3)(t.rgb) * lm * (half)(2.0)) * (half)(2.0));\n" FOG_APPLY_F16;
static const char *FS_LM_HALF_F16 = FS_HEAD
    "void main() {\n"
    "  vec4 t = texture2D(tex0, vUv0);\n  half lm = (half)(0.5 + 0.0 * texture2D(tex1, vUv1).a);\n  float a = vCol.a * t.a;\n" ATEST
    "  half3 c = saturate((half3)(vCol.rgb) * saturate((half3)(t.rgb) * lm * (half)(2.0)) * (half)(2.0));\n" FOG_APPLY_F16;
static const char *FS_ENV_F16 = FS_HEAD
    "void main() {\n"
    "  vec4 t = texture2D(tex0, vUv0);\n  half3 e = (half3)(texture2D(tex1, vUv1).rgb);\n  float a = vCol.a * t.a;\n" ATEST
    "  half3 th = (half3)(t.rgb); half sw = (half)(step(0.5, k0.b + k0.a));\n"
    "  half3 refl = saturate(e * ((half)(t.a) * (half)(k0.a) + (half)(k0.b)));\n"
    "  half3 base = mix(clamp(th + e - (half)(0.5), (half)(-1.0), (half)(1.0)), th, sw);\n"
    "  half3 c = saturate((half3)(vCol.rgb) * clamp(base + refl, (half)(-1.0), (half)(1.0)) * (half)(2.0));\n" FOG_APPLY_F16;
static const char *FS_TWO_F16 = FS_HEAD
    "void main() {\n"
    "  vec4 t = texture2D(tex0, vUv0);\n  vec4 second = texture2D(tex1, vUv1);\n  float a = vCol.a * t.a;\n" ATEST
    "  half3 th = (half3)(t.rgb); half4 sh = (half4)(second); half4 vc = (half4)(vCol);\n"
    "  half xw = sh.a * vc.a; half3 xfade = mix(th, sh.rgb, xw);\n"
    "  half3 xadd = saturate(th + sh.rgb * (half)(k1.a)); half kw = (half)(k0.a);\n"
    "  half3 c = saturate(vc.rgb * mix(xfade, xadd, kw) * (half)(2.0));\n" FOG_APPLY_F16;
static const char *FS_TWOLM_F16 = FS_HEAD
    "void main() {\n"
    "  vec4 t = texture2D(tex0, vUv0);\n  vec4 second = texture2D(tex1, vUv1);\n  half lm = (half)(texture2D(tex2, vUv2).a);\n"
    "  float a = t.a;\n" ATEST "  half3 th = (half3)(t.rgb); half4 sh = (half4)(second); half4 vc = (half4)(vCol);\n"
    "  half3 xadd = saturate(th + sh.rgb * (half)(k2.a));\n"
    "  half3 xfade = mix(th, sh.rgb, sh.a);\n"
    "  half3 sum = saturate(xfade * ((half)(k1.b) * vc.a) + xadd * ((half)(k1.a) * vc.a));\n"
    "  sum = saturate(lm * sum * (half)(2.0));\n"
    "  half3 c = saturate(vc.rgb * sum * (half)(2.0));\n" FOG_APPLY_F16;

static void shader_log(GLuint sh, const char *what) {
    char buf[512] = { 0 };
    GLsizei n = 0;
    glGetShaderInfoLog(sh, sizeof(buf) - 1, &n, buf);
    if (n > 0) LOG("  %s compile log: %s\n", what, buf);
}

static int g_prog_ok; /* make_program: the last program compiled and linked */
#ifdef GERA_LOG
/* (logging builds) the runtime compiler's messages, each written and closed at once: vitaGL compiles inside
 * glLinkProgram, and a failed compile crashes there before gera.log is flushed */
static void shark_msg(const char *msg, shark_log_level lvl, int line) {
    FILE *f = fopen("ux0:data/GERA/shader.log", "a");
    if (f) {
        fprintf(f, "[%d] line %d: %s\n", (int)lvl, line, msg ? msg : "");
        fclose(f);
    }
}
#endif
static Prog make_program(const char *vs_src, const char *fs_src) {
    ld_tick(); /* (the loading screen turns while the shaders compile) */
    Prog pr;
    static int compiler_ready;
    if (!compiler_ready) {
        LOG("shader: setting up runtime compiler\n");
        vglSetupRuntimeShaderCompiler(SHARK_OPT_DEFAULT, SHARK_ENABLE, SHARK_ENABLE, SHARK_ENABLE);
#ifdef GERA_LOG
        shark_install_log_cb(shark_msg);
#endif
        compiler_ready = 1;
    }
    LOG("shader: creating\n");
    GLuint vs = glCreateShader(GL_VERTEX_SHADER), fs = glCreateShader(GL_FRAGMENT_SHADER);
    LOG("shader: compiling vertex\n");
    glShaderSource(vs, 1, &vs_src, NULL);
    glCompileShader(vs);
    LOG("shader: compiling fragment\n");
    glShaderSource(fs, 1, &fs_src, NULL);
    glCompileShader(fs);
    GLint ok_v = 0, ok_f = 0, ok_p = 0;
    glGetShaderiv(vs, GL_COMPILE_STATUS, &ok_v);
    glGetShaderiv(fs, GL_COMPILE_STATUS, &ok_f);
    if (!ok_v) shader_log(vs, "vertex");
    if (!ok_f) shader_log(fs, "fragment");
    LOG("shader: linking\n");
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glBindAttribLocation(p, 0, "aPos");
    glBindAttribLocation(p, 1, "aUv0");
    glBindAttribLocation(p, 2, "aUv1");
    glBindAttribLocation(p, 3, "aCol");
    glBindAttribLocation(p, 4, "aNrm");
    glBindAttribLocation(p, 5, "aUv2");
    glBindAttribLocation(p, 6, "aEnvPos");
    glLinkProgram(p);
    LOG("shader: linked\n");
    glGetProgramiv(p, GL_LINK_STATUS, &ok_p);
    g_prog_ok = ok_v && ok_f && ok_p;
    pr.p = p;
    pr.nd = 0;
    pr.mvp = glGetUniformLocation(p, "mvp");
    pr.fogcol = glGetUniformLocation(p, "fogCol");
    pr.fogrange = glGetUniformLocation(p, "fogRange");
    pr.fogmix = glGetUniformLocation(p, "fogMix");
    pr.campos = glGetUniformLocation(p, "camPos");
    pr.envmode = glGetUniformLocation(p, "envMode");
    pr.aref = glGetUniformLocation(p, "aRef");
    pr.aout = glGetUniformLocation(p, "aOut");
    pr.lgt = glGetUniformLocation(p, "lgt");
    pr.irr = glGetUniformLocation(p, "irr");
    pr.nrot = glGetUniformLocation(p, "nrot");
    pr.tt[0] = glGetUniformLocation(p, "uTm0");
    pr.tt[1] = glGetUniformLocation(p, "uTm1");
    pr.tt[2] = glGetUniformLocation(p, "uTm2");
    pr.rfr = glGetUniformLocation(p, "rfr");
    pr.wld = glGetUniformLocation(p, "wld");
    pr.rdbg = glGetUniformLocation(p, "rdbg");
    for (int i = 0; i < 4; i++) {
        char nm[8];
        snprintf(nm, sizeof(nm), "k%d", i);
        pr.k[i] = glGetUniformLocation(p, nm);
        snprintf(nm, sizeof(nm), "fall%d", i);
        pr.fall[i] = glGetUniformLocation(p, nm);
    }
    LOG("shader: uniforms looked up\n");
    glUseProgram(p);
    GLint t0 = glGetUniformLocation(p, "tex0"), t1 = glGetUniformLocation(p, "tex1"),
          t2 = glGetUniformLocation(p, "tex2");
    if (t0 >= 0) glUniform1i(t0, 0);
    if (t1 >= 0) glUniform1i(t1, 1);
    if (t2 >= 0) glUniform1i(t2, 2);
    glUseProgram(0);
    LOG("shader: samplers bound\n");
    LOG("shader program: vertex %s, fragment %s, link %s, mvp uniform %d\n", ok_v ? "ok" : "FAILED",
        ok_f ? "ok" : "FAILED", ok_p ? "ok" : "FAILED", (int)pr.mvp);
    return pr;
}

/* The program with the half-precision fragment source if it compiles and links, else with the float one; *fs then
 * names the source used, so the program's other pairings and its no-discard twin (make_nd) take the same one. */
/* The fragment source is compiled on its own first: vitaGL links a shader that failed to compile without checking
 * (glLinkProgram reads its NULL program: a data abort in sceGxmProgramGetParameterCount). */
static Prog make_program_f16(const char *vs_src, const char **fs, const char *fs_f16) {
    GLuint t = glCreateShader(GL_FRAGMENT_SHADER);
    GLint ok = 0;
    glShaderSource(t, 1, &fs_f16, NULL);
    glCompileShader(t);
    glGetShaderiv(t, GL_COMPILE_STATUS, &ok);
    if (!ok) shader_log(t, "half-precision fragment");
    glDeleteShader(t);
    if (ok) {
        Prog pr = make_program(vs_src, fs_f16);
        if (g_prog_ok) {
            *fs = fs_f16;
            g_nf16++;
            return pr;
        }
        glDeleteProgram(pr.p);
    }
    LOG("shader: the half-precision fragment program FAILED; using the float one\n");
    return make_program(vs_src, *fs);
}

/* GPU only, no change to the image. The Vita's GPU skips hidden fragments before shading them, except for draws whose
 * fragment program can discard or which blend: those are shaded wherever they cover, hidden or not. Every program here
 * carries the alpha test as a discard (ATEST, off with aRef < 0), so every level draw counted as one that can discard.
 * make_nd makes a program's twin without that line, for the draws whose test cannot fail (mesh_fast): the same output.
 * The source stays allocated (vitaGL compiles at link time). */
static void make_nd(Prog *src, const char *vs_src, const char *fs_src) {
    const char *k = strstr(fs_src, ATEST);
    if (!k || strstr(k + 1, ATEST) || g_nndp >= (int)(sizeof(g_ndp) / sizeof(g_ndp[0]))) return;
    size_t a = (size_t)(k - fs_src), l = strlen(ATEST);
    char *fs = malloc(strlen(fs_src) - l + 1);
    if (!fs) return;
    memcpy(fs, fs_src, a);
    strcpy(fs + a, k + l);
    Prog pr = make_program(vs_src, fs);
    GLint ok = 0;
    glGetProgramiv(pr.p, GL_LINK_STATUS, &ok);
    if (!ok) {
        LOG("shader: no-discard twin FAILED to link; the program keeps its discard\n");
        return;
    }
    /* 1-based: 0 (any Prog never made, too) = none */
    g_ndp[g_nndp++] = pr;
    src->nd = g_nndp;
}

/* levelfile.lfc attributes are records {CRC-32 of the name, type (1 int, 2 float), count, value}. */
static int lfc_get(const uint8_t *d, uint32_t n, const char *name, uint32_t *val) {
    uint32_t h = eagl_crc32(name), w[4];
    for (uint32_t o = 0; o + 16 <= n; o += 4) {
        memcpy(w, d + o, 16);
        /* the record's value word (+0xc) whatever its count, as the engine's attribute reads take it (+0xc:
         * maxSoldiersInExistanceAtOnce, the character pool): 1_80's LEVELSPECIFICDATA has
         * maxSoldiersInExistanceAtOnce with a count of 2 (value 16), which the count-1 test missed (limit 0: no
         * soldier ever spawned) */
        if (w[0] == h && (w[1] == 1 || w[1] == 2) && w[2] >= 1) {
            *val = w[3];
            return 1;
        }
    }
    return 0;
}

/* levelfile.lfc objects: {class CRC, attribute count, offset -> record offsets}; returns the string value of
 * the first attribute of the n-th object of a class (the manifest's file names), or NULL. */
static const char *lfc_class_string(const uint8_t *d, uint32_t size, const char *cls, int nth) {
    uint32_t n, tab, h = eagl_crc32(cls), w[3];
    memcpy(&n, d + 8, 4);
    memcpy(&tab, d + 12, 4);
    for (uint32_t i = 0; i < n && tab + 12 * i + 12 <= size; i++) {
        memcpy(w, d + tab + 12 * i, 12);
        if (w[0] != h || !w[1] || nth-- > 0) continue;
        uint32_t ro, v;
        memcpy(&ro, d + w[2], 4);
        if (ro + 16 > size) return NULL;
        memcpy(&v, d + ro + 12, 4);
        return v < size ? (const char *)(d + v) : NULL;
    }
    return NULL;
}

/* levelfile.lfc: the integer values of an attribute of the first object of a class (records {attribute CRC, type,
 * count, values from +12}); returns how many were stored (at most max), -1 if absent */
static int lfc_class_ints(const uint8_t *d, uint32_t size, const char *cls, const char *attr, int32_t *out, int max) {
    uint32_t n, tab, h = eagl_crc32(cls), ha = eagl_crc32(attr), w[3];
    memcpy(&n, d + 8, 4);
    memcpy(&tab, d + 12, 4);
    for (uint32_t i = 0; i < n && tab + 12 * i + 12 <= size; i++) {
        memcpy(w, d + tab + 12 * i, 12);
        if (w[0] != h) continue;
        for (uint32_t k = 0; k < w[1] && w[2] + 4 * k + 4 <= size; k++) {
            uint32_t ro, rec[3];
            memcpy(&ro, d + w[2] + 4 * k, 4);
            if (ro + 12 > size) return -1;
            memcpy(rec, d + ro, 12);
            if (rec[0] != ha) continue;
            int c = 0;
            for (; c < (int)rec[2] && c < max && ro + 12 + 4 * c + 4 <= size; c++)
                memcpy(&out[c], d + ro + 12 + 4 * c, 4);
            return c;
        }
        return -1;
    }
    return -1;
}
/* (no save point): a new level's first streaming request = 0, 0, 0, 0 with LEVELSPECIFICDATA's Compartment
 * values over its first entries (the level's PlayerStart arena: 1_20 0 1, 1_21 0 1 2) */
static int32_t g_start_cpt[4];

static float tuning_float(const BpdObject *o, const char *field, float dflt) {
    const void *p = o ? bpd_field(&g_bpd, o, field) : NULL;
    float f = dflt;
    if (p) memcpy(&f, p, 4);
    LOG("  tuning %-26s %.4f%s\n", field, f, p ? "" : " (default)");
    return f;
}

/* The shared collision (level.viv's <m>_<l>_C.cdb: the original adds it at the first streaming request, the level
 * load's,
 * and it stays); the compartments' own .cdb come with their streamed loads (sh_collide). Player start and tuning. */
static void level_data_load(Viv *lv, const uint8_t *lfc, uint32_t lfc_size) {
    coll_init(&g_coll);
    {
        int nc = lfc ? lfc_class_ints(lfc, lfc_size, "LEVELSPECIFICDATA", "Compartment", g_start_cpt, 4) : -1;
        for (int k = nc < 0 ? 0 : nc; k < 4; k++) g_start_cpt[k] = 0;
        LOG("level start compartments (LEVELSPECIFICDATA Compartment, %d): %d %d %d %d\n", nc, (int)g_start_cpt[0],
            (int)g_start_cpt[1], (int)g_start_cpt[2], (int)g_start_cpt[3]);
    }
    const char *shared = lfc ? lfc_class_string(lfc, lfc_size, "SHAREDCOLLISION", 0) : NULL;
    const VivEntry *se = shared ? viv_find(lv, shared) : NULL;
    if (se) {
        uint8_t *f = viv_read(lv, se);
        if (f && eagl_cdb_load(&g_shared_cdb, f, se->size) == 0)
            coll_add_cdb(&g_coll, &g_shared_cdb, -1);
        else {
            LOG("shared collision %s: failed\n", shared);
            free(f);
        }
    }
    hk_world_init(&g_coll);               /* the Havok world over the triangles (eagl_hk.c) */
    coll_char_add(&g_coll, &g_player.px); /* the player's phantom */
    eagl_chars_set_world(&g_coll);        /* the soldiers' phantoms */
    LOG("shared collision %s: %u bodies, %u triangles\n", shared ? shared : "(none)", (unsigned)g_coll.nb,
        (unsigned)g_coll.ntri);

    const char *pd = lfc ? lfc_class_string(lfc, lfc_size, "PROPERTYDATA", 0) : NULL;
    const VivEntry *pe = pd ? viv_find(lv, pd) : NULL;
    uint8_t *pf = pe ? viv_read(lv, pe) : NULL;
    if (!pf || bpd_load(&g_bpd, pf, pe->size)) {
        LOG("property data %s: failed\n", pd ? pd : "(none)");
        return;
    }
    /* the level's spline paths (the ladders' and zip lines' PathID) */
#ifdef GERA_LADDER_TRACE
    {
        FILE *f = fopen(DATA_ROOT "ladder.log", "a");
        if (f) {
            fprintf(f, "level %s: loading its splines\n", g_level);
            fclose(f);
        }
    }
#endif
    /* the load outside LOG(): release builds compile LOG's arguments out, so no level had spline paths
     * there (every ladder / zip line sent the player to the origin) */
    int nsp = eagl_spline_load(g_bpd.file, g_bpd.size);
    LOG("spline paths: %d\n", nsp);
    (void)nsp;
    LOG("property data %s: %u strings, %u classes, %u objects\n", pd, (unsigned)g_bpd.nstr, (unsigned)g_bpd.ncls,
        (unsigned)g_bpd.nobj);
    /* the AI navigation mesh: PROPERTYDATA's second file (<level>_P_AStar.bpd),
     * and the move action's locomotion data loco.dat */
    {
        const char *an = lfc ? lfc_class_string(lfc, lfc_size, "PROPERTYDATA", 1) : NULL;
        const VivEntry *ae = an ? viv_find(lv, an) : NULL;
        if (ae && eagl_nav_load(&g_nav, viv_read(lv, ae), ae->size) == 0)
            LOG("navigation %s: %d areas, %d vertices, %d zones\n", an, g_nav.nareas, g_nav.nverts, g_nav.nzones);
        else
            LOG("navigation %s: none\n", an ? an : "(no PROPERTYDATA 1)");
        const VivEntry *ce = viv_find(lv, "loco.dat");
        if (ce && eagl_loco_load(&g_loco, viv_read(lv, ce), ce->size) == 0) {
            int nr = 0;
            for (int i = 0; i < g_loco.n; i++) nr += g_loco.s[i].n;
            LOG("locomotion loco.dat: %d sets, %d records\n", g_loco.n, nr);
        } else
            LOG("locomotion loco.dat: none\n");
    }
    const BpdObject *tu = bpd_find(&g_bpd, "PlayerTuning", NULL);
    g_tune.run_fwd = tuning_float(tu, "PlayerRunForwardSpeed", 4.6f);
    g_tune.run_back = tuning_float(tu, "PlayerRunBackwardSpeed", 4.6f);
    g_tune.strafe = tuning_float(tu, "PlayerStrafeSpeed", 4.4f);
    g_tune.radius = tuning_float(tu, "ClsnRadius", 0.39f);
    g_tune.eye_height = tuning_float(tu, "PlayerCameraStandHeight", 1.778f);
    g_tune.turn_lr = tuning_float(tu, "PlayerAimingLeftRightSpeed", 0.034f);
    g_tune.turn_ud = tuning_float(tu, "PlayerAimingUpDownSpeed", 0.02f);
    g_tune.fov = tuning_float(tu, "PlayerCameraFOV", 70.0f);
    g_tune.land_sound_speed = tuning_float(tu, "PlayerLandSoundSpeed", 0.0f);
    /* +0x17c / +0x180 (the auto level) */
    g_al_delay = tuning_float(tu, "AutoLevelDelayInTicks", 0.0f);
    g_al_rate = tuning_float(tu, "AutoLevelRateInRadians", 0.0f);
    /* the loader: the crouch speeds, PlayerCrouchAnimSpeed x 0.01668335 (per v-blank), the camera heights less
     * PlayerEyeOffset */
    g_tune.crouch_fwd = tuning_float(tu, "PlayerCrouchForwardSpeed", 0.0f);
    g_tune.crouch_back = tuning_float(tu, "PlayerCrouchBackwardSpeed", 0.0f);
    g_tune.crouch_strafe = tuning_float(tu, "PlayerCrouchStrafeSpeed", 0.0f);
    /* x (0x3c88ab86) */
    g_tune.crouch_anim_speed = tuning_float(tu, "PlayerCrouchAnimSpeed", 0.0f) * 0x1.11570cp-6f;
    g_tune.eye_offset = tuning_float(tu, "PlayerEyeOffset", 0.0f);
    g_tune.cam_stand = g_tune.eye_height - g_tune.eye_offset;
    g_tune.cam_crouch = tuning_float(tu, "PlayerCameraCrouchHeight", 0.0f) - g_tune.eye_offset;
    /* +0x18 PlayerMovementFootstepTime, +0x120 .. +0x134 the ladder / zip line (eagl_ladder.c) */
    g_tune.footstep_time = tuning_float(tu, "PlayerMovementFootstepTime", 0.0f);
    g_tune.max_ladder_turn = tuning_float(tu, "MaxLadderTurnAngle", 0.0f);
    g_tune.max_ladder_look = tuning_float(tu, "MaxLadderLookAngle", 0.0f);
    g_tune.ladder_lerp_frames = tuning_float(tu, "LadderLerpToFrames", 0.0f);
    g_tune.zipline_offset = tuning_float(tu, "ZipLineOffset", 0.0f);
    /* the look's turn-velocity curves, X (+0x3c, the look up / down) and Z (+0x54, the turn):
     * {0, turnMinVelocity}, {turnInfluenceTime, turnInfluenceVel}, {turnTimeEnd, turnMaxTurnVel}; +0x74 / +0x78
     * turnMinVelocityX / Z; +0x84 controllerCurveStartX */
    {
        static const char *const AX[2] = { "X", "Z" };
        char nm[40];
        for (int i = 0; i < 2; i++) {
            float *c = g_tune.turn_curve[i];
            snprintf(nm, sizeof nm, "turnMinVelocity%s", AX[i]);
            c[0] = 0.0f;
            c[1] = tuning_float(tu, nm, 0.0f);
            snprintf(nm, sizeof nm, "turnInfluenceTime%s", AX[i]);
            c[2] = tuning_float(tu, nm, 0.0f);
            snprintf(nm, sizeof nm, "turnInfluenceVel%s", AX[i]);
            c[3] = tuning_float(tu, nm, 0.0f);
            snprintf(nm, sizeof nm, "turnTimeEnd%s", AX[i]);
            c[4] = tuning_float(tu, nm, 0.0f);
            snprintf(nm, sizeof nm, "turnMaxTurnVel%s", AX[i]);
            c[5] = tuning_float(tu, nm, 0.0f);
            g_tune.turn_min[i] = c[1];
        }
        g_tune.curve_start = tuning_float(tu, "controllerCurveStartX", 0.0f);
        LOG("player tuning: look curves X {0, %.3f} {%.2f, %.3f} {%.2f, %.3f}, Z {0, %.3f} {%.2f, %.3f} {%.2f, %.3f}, "
            "controllerCurveStartX %.2f (%s)\n",
            g_tune.turn_curve[0][1], g_tune.turn_curve[0][2], g_tune.turn_curve[0][3], g_tune.turn_curve[0][4],
            g_tune.turn_curve[0][5], g_tune.turn_curve[1][1], g_tune.turn_curve[1][2], g_tune.turn_curve[1][3],
            g_tune.turn_curve[1][4], g_tune.turn_curve[1][5], g_tune.curve_start,
            1.0f > g_tune.curve_start ? "the curves" : "turnMinVelocity");
    }
    LOG("player tuning: footsteps every %.2f s; ladders: turn %.1f, look %.1f degrees, lerp %.1f v-blanks; zip line offset %.2f\n",
        g_tune.footstep_time, g_tune.max_ladder_turn, g_tune.max_ladder_look, g_tune.ladder_lerp_frames,
        g_tune.zipline_offset);
    LOG("player tuning: PlayerLandSoundSpeed %.2f; crouch speeds %.2f / %.2f / %.2f, camera %.3f / %.3f (eye offset %.3f), "
        "%.4f per v-blank\n",
        g_tune.land_sound_speed, g_tune.crouch_fwd, g_tune.crouch_back, g_tune.crouch_strafe, g_tune.cam_stand,
        g_tune.cam_crouch, g_tune.eye_offset, g_tune.crouch_anim_speed);
    /* GERA assumptions (not in the tuning data; the engine's character controller is not traced yet) */
    g_tune.gravity = 9.81f;
    g_tune.step = 0.45f;
    g_tune.height = 1.85f;
    g_tune.min_floor_nz = 0.7f;
    /* FOV taken as horizontal at the Xbox's 4:3: the Vita's 16:9 then widens the view horizontally */
    g_fovy = fov_vertical(g_tune.fov);
    /* +0xc0 = 0.05 */
    g_znear = 0.05f;
    memset(&g_cut, 0, sizeof(g_cut));
    memset(&g_fvd, 0, sizeof(g_fvd));
    const BpdObject *ps = eagl_player_start(&g_bpd, 0); /* the level's start (no save games yet) */
    if (ps) {
        memcpy(g_start_pos, ps->pos, 12);
        g_start_obj = ps;
        /* the marker's second axis is taken as its facing */
        g_start_yaw = atan2f(-ps->rot[3], ps->rot[4]) * 180.0f / (float)M_PI;
        g_have_start = 1;
        LOG("player start %s at (%.3f %.3f %.3f), facing yaw %.1f\n", ps->name, ps->pos[0], ps->pos[1], ps->pos[2],
            g_start_yaw);
    } else
        LOG("no player start found\n");
}

static void level_props_load(void) {
    Viv v;
    if (viv_open(&v, LEVEL)) {
        LOG("cannot open %s\n", LEVEL);
        return;
    }
    const VivEntry *e = viv_find(&v, "levelfile.lfc");
    uint8_t *d = e ? viv_read(&v, e) : NULL;
    if (d) {
        uint32_t r = 0, g = 0, b = 0, st = 0, en = 0, fc = 0;
        int ok = lfc_get(d, e->size, "FogColor_R", &r) & lfc_get(d, e->size, "FogColor_G", &g) &
                 lfc_get(d, e->size, "FogColor_B", &b) & lfc_get(d, e->size, "FogStart", &st) &
                 lfc_get(d, e->size, "FogEnd", &en);
        lfc_get(d, e->size, "FarClip", &fc);
        /* the engine hands FogStart / FogEnd to the GPU as raw 32-bit floats whatever the record's type */
        /* (char)value */
        g_props.fog_b[0] = (uint8_t)r;
        g_props.fog_b[1] = (uint8_t)g;
        g_props.fog_b[2] = (uint8_t)b;
        g_props.fog_rgb[0] = (r & 0xFF) / 255.0f;
        g_props.fog_rgb[1] = (g & 0xFF) / 255.0f;
        g_props.fog_rgb[2] = (b & 0xFF) / 255.0f;
        g_props.fog_start = bits_float(st);
        g_props.fog_end = bits_float(en);
        g_props.far_clip = fc ? bits_float(fc) : 0;
        g_props.ok = ok;
        { /* EnableIrradianceAmbience and IrradAmb_* (the character draw's distance ambient) */
            uint32_t on = 0, cr = 0, cg = 0, cb = 0, nr = 0, fr = 0;
            lfc_get(d, e->size, "EnableIrradianceAmbience", &on);
            lfc_get(d, e->size, "IrradAmb_ColorR", &cr);
            lfc_get(d, e->size, "IrradAmb_ColorG", &cg);
            lfc_get(d, e->size, "IrradAmb_ColorB", &cb);
            lfc_get(d, e->size, "IrradAmb_Near", &nr);
            lfc_get(d, e->size, "IrradAmb_Far", &fr);
            float rgb[3] = { bits_float(cr), bits_float(cg), bits_float(cb) };
            eagl_chars_set_irr_amb(on != 0, rgb, bits_float(nr), bits_float(fr));
            LOG("irradiance ambience: %s, colour %.2f %.2f %.2f, near %.1f far %.1f\n", on ? "on" : "off", rgb[0],
                rgb[1], rgb[2], bits_float(nr), bits_float(fr));
        }
        level_data_load(&v, d, e->size);
        LOG("level properties: fog %s, colour (%u %u %u), start %.2f end %.2f, far clip %.2f\n",
            ok ? "found" : "MISSING", (unsigned)(r & 0xFF), (unsigned)(g & 0xFF), (unsigned)(b & 0xFF),
            g_props.fog_start, g_props.fog_end, g_props.far_clip);
        free(d);
    } else
        LOG("levelfile.lfc not found\n");
    viv_close(&v);
}

/* Placed objects: every .bpd instance whose .crp resolves to a STATICOBJECT
 * or SKELETALCOMPOSITEOBJECT in levelfile.lfc, as world-space meshes in one more container after the
 * compartments. Their .msh objects are completed by the level's symbols.rtc; their textures are in
 * level.viv's .xsh packs, which stay loaded for texture lookups. */
static void char_log(const char *s) {
    LOG("%s\n", s);
}
/* ---- the turrets (eagl_vehicle.c): their host is the placed objects, the NPC weapons' projectiles and the sounds */
static void veh_log(const char *s) {
    LOG("%s\n", s);
}
static int move_obstacle(void *c, int *it, float p[3], float *r) {
    (void)c;
    return eagl_objects_obstacle(g_objw, it, p, r);
}
static int veh_obj_of_inst(void *c, uint32_t inst) {
    (void)c;
    return eagl_objects_find_inst(g_objw, inst);
}
static int veh_alive(void *c, int o) {
    (void)c;
    return eagl_objects_alive(g_objw, o);
}
static int veh_joint(void *c, int o, const char *n) {
    (void)c;
    return eagl_objects_joint_index(g_objw, o, n);
}
static const int32_t *veh_parents(void *c, int o, int *n) {
    (void)c;
    return eagl_objects_joint_parents(g_objw, o, n);
}
static int veh_joint_world(void *c, int o, int j, float M[16]) {
    (void)c;
    return eagl_objects_joint_world_at(g_objw, o, j, M);
}
static void veh_matrix(void *c, int o, float M[16]) {
    (void)c;
    eagl_objects_matrix(g_objw, o, M);
}
static int veh_world_box(void *c, int o, float mn[3], float mx[3]) {
    (void)c;
    eagl_objects_world_box(g_objw, o, mn, mx);
    return 1;
}
/* a weapon's tuning, for the vehicle weapons and ProjectileGenerator_MachineGun */
static int weapon_tuning(void *c, const char *crp, EaglWpnTuning *w) {
    (void)c;
    memset(w, 0, sizeof(*w));
    return w->ok = eagl_chars_weapon_tuning(crp, &w->speed, &w->btype, &w->proj, &w->key);
}
static void veh_shot(void *c, int o, const EaglWpnTuning *w, const float pos[3], const float dir[3], uint32_t layer,
                     int decal, const uint32_t *flash, int nflash, const float Mj[16]) {
    (void)c;
    eagl_chars_vehicle_shot(w->btype, w->key, w->ok ? w->proj : 1, o, pos, dir, w->speed, layer, decal, flash, nflash,
                            Mj, eagl_veh_hacker(o));
}
static void veh_flash(void *c, const uint32_t *flash, int nflash, const float Mj[16]) {
    (void)c;
    eagl_chars_muzzle_flashes(flash, nflash, Mj);
}
/* ProjectileGenerator_MachineGun's weapon (eagl_script.h EaglPgenHost): the vehicle weapons' tuning and shot */
static void pg_flash(void *c, uint32_t key, const float M[16]) {
    (void)c;
    eagl_chars_muzzle_flashes(&key, 1, M);
}
static void pg_shot(void *c, const EaglWpnTuning *w, const float pos[3], const float dir[3], uint32_t layer,
                    int decal) {
    (void)c;
    eagl_chars_vehicle_shot(w->btype, w->key, w->ok ? w->proj : 1, -1, pos, dir, w->ok ? w->speed : 5.0f, layer, decal,
                            NULL, 0, NULL, -1);
}
/* positions handed to the sound layer (kept alive) */
static float g_veh_spos[64][3];
static int g_veh_sn;
static void veh_sound(void *c, int o, uint32_t alias) { /* at the object */
    (void)c;
    float *p = g_veh_spos[g_veh_sn++ & 63];
    eagl_objects_pos(g_objw, o, p);
    snd_play(alias, p);
}
static int veh_loop(void *c, int o, uint32_t alias) {
    (void)c;
    float *p = g_veh_spos[g_veh_sn++ & 63];
    eagl_objects_pos(g_objw, o, p);
    return (int)snd_play(alias, p);
}
static void veh_loop_stop(void *c, int h) {
    (void)c;
    if (h) snd_stop((uint32_t)h);
}
static uint32_t veh_rand(void *c) {
    (void)c;
    return eagl_script_rand(g_script);
}
/* ---- the death traps' hosts */
static int trap_npc(void *c, const void *n, int *t, float p[3], int *ok, int *run) {
    (void)c;
    return eagl_chars_trap_npc(n, t, p, ok, run);
}
static void trap_npc_cancel(void *c, const void *n) {
    (void)c;
    eagl_chars_npc_uio_cancel(n);
}
static int trap_npc_shape(void *c, const void *n, float a[3], float b[3], float *r) {
    (void)c;
    return eagl_chars_npc_shape(n, a, b, r);
}
static int trap_player_shape(void *c, float a[3], float b[3], float *r) {
    (void)c;
    return eagl_chars_player_shape(a, b, r);
}
static void trap_npc_direct(void *c, const void *n, const EaglDirectDamage *d) {
    (void)c;
    eagl_chars_npc_direct(n, d->damage, d->type, d->attacker, d->trig);
}
static void trap_player_direct(void *c, const EaglDirectDamage *d) {
    (void)c;
    eagl_chars_player_direct(d->damage, d->type, d->instagib, d->death_sound, d->src, d->trig);
}
static void trap_npc_vaporize(void *c, const void *n, uint32_t f, int dt, int bp) {
    (void)c;
    eagl_chars_npc_vaporize(n, f, dt, bp);
}
static void trap_player_vaporize(void *c) {
    (void)c;
    eagl_chars_player_vaporize();
}
/* the player is a network replica (game object +0 = 2 host / 3 joined client, set, and its +0x11fc net object owned by
 * another machine); 0 offline, so always 0 in the campaign */
static int trap_player_mounted(void *c) {
    (void)c;
    return 0;
}
/* +0x108: made in game modes 4 / 5 only */
static int trap_player_avatar(void *c) {
    (void)c;
    return 0;
}
static void trap_player_death_camera(void *c, int i) {
    (void)c;
    eagl_chars_player_death_camera(i);
}
/* the AABB DirectDamageTrigger's composites (loop over the box phantom's overlaps, third path). The
 * phantom is made on layer 34; an overlapping collidable that is neither a damageable soldier
 * nor a player gets 0xd9 when it answers. Only a composite's bone proxy does (returns the proxy only when its +0x120 is
 * 0x31, i.e. the proxies of vehicle-AI composites and turrets; its handler +0x13c, whose forwards 0xd9 to the
 * composite), and of the
 * composite's components only DestructableComponent takes it. Layer 49 pairs with 34. So 1_31's
 * DirectDamageTrigger01 / 02 (the dragons' fire) damage the MiniOsprey drones flying through them. Each overlapping
 * proxy sends its own 0xd9; the original keeps the largest, so one per composite is the same. (0x80000010 is
 * the shape query's collector capacity, not a filter.) */
static int trap_objects_in_box(void *c, const float mn[3], const float mx[3], const void **o, int max) {
    (void)c;
    int n = 0;
    for (int i = 0; i < eagl_objects_count(g_objw) && n < max; i++) {
        if (!eagl_destr_has(i) || !eagl_objects_box_parts(g_objw, i, mn, mx)) continue;
        uint32_t inst = eagl_objects_inst(g_objw, i);
        if (inst < g_bpd.nobj) o[n++] = &g_bpd.obj[inst];
    }
    return n;
}
static void trap_object_direct(void *c, const void *obj, const EaglDirectDamage *d) {
    (void)c;
    int i = eagl_objects_find_inst(g_objw, (uint32_t)((const BpdObject *)obj - g_bpd.obj));
    if (i >= 0) eagl_destr_direct(i, d->damage);
}
static float uio_weight(void *c, const void *n) {
    return eagl_script_uio_weight(c, n);
}
static int uio_claim(void *c, const void *n, float sp[3]) {
    return eagl_script_uio_claim(c, n, sp);
}
static void uio_use(void *c, const void *n, int t) {
    eagl_script_uio_use(c, n, t);
}
static const char *uio_anim(void *c, int t, int x) {
    return eagl_script_uio_anim(c, t, x);
}
static uint32_t uio_alias(void *c, int t) {
    return eagl_script_uio_alias(c, t);
}
static int trap_on_net(void *c, const float p[3]) {
    (void)c;
    return eagl_path_on_net(&g_nav, p);
}
/* the composite's update: v-blanks x 1/60 */
static int veh_pose_hook(void *c, int o, EaglJointPose *pose, float dt) {
    /* (Stop Enemy AI: held) */
    (void)c;
    float ds = g_dbg.noai ? 0.0f : dt * 59.94f * 0.016666668f;
    int r = eagl_veh_pose(o, pose, ds);
    /* the SpinComponents' controllers run with the animation, not the AI (not held by Stop Enemy AI) */
    r |= eagl_spin_pose(o, pose, dt * 59.94f * 0.016666668f);
    return eagl_vai_pose(o, pose, ds) | r; /* the vehicles' bank controller */
}
static int veh_msg_hook(void *c, int o, uint32_t crc) {
    (void)c;
    /* (the composite's components all take it) */
    eagl_vaudio_message(o, crc);
    int r = eagl_destr_message(o, crc); /* TurnInvulnerabilityOn / OffMessage */
    return eagl_veh_message(o, crc) | r;
}
/* ---- the vehicle AI (eagl_vehai.c): the helicopters and drones on their VehicleNode graphs */
static void vai_set_matrix(void *c, int o, const float M[16]) {
    (void)c;
    eagl_objects_set_matrix(g_objw, o, M);
}
static int vai_play(void *c, int o, const char *ref) {
    (void)c;
    return eagl_objects_vai_play(g_objw, o, ref);
}
static void vai_anim_hook(void *c, int o) {
    (void)c;
    eagl_vai_anim_done(o);
}
static struct EaglSquadAI *vai_squad(void *c, uint32_t crc) {
    (void)c;
    return g_script ? eagl_script_squad_ai(g_script, crc) : NULL;
}
static void *vai_encounter(void *c, uint32_t crc, int *team) {
    (void)c;
    int t = 0, e = g_script ? eagl_script_squad_encounter(g_script, crc, &t) : -1;
    *team = e >= 0 ? t : 0;
    return e >= 0 ? (void *)eagl_percept_encounter(e, t) : NULL;
}
static void vai_fire_all(void *c, int o, const float *target, float lift) {
    (void)c;
    eagl_veh_fire_all(o, target, lift);
}
static void vai_notify(void *c, int o) {
    (void)c;
    eagl_veh_notify_start_firing(o);
}
/* MSGID_IDied: the spawner. The turrets never hear it: an IDied message answers
 * with itself, and the composite's bus listener (+0xec) forwards only messages whose is 0 to its
 * components */
static void vai_died(void *c, int o, struct EaglAgent *a) {
    (void)c;
    (void)a;
    if (g_script) eagl_script_sco_died(g_script, o);
}
/* GERA departure: the vehicles aim at the player's bullet-capsule centre, not its feet (eagl_vehai.c fire_all) */
static float vai_aim_lift(void *c, const struct EaglAgent *t) {
    (void)c;
    if (t && t->kind == 1) return eagl_chars_player_hit_centre();
    return 0.0f;
}
static void vai_joined(void *c, int o) {
    (void)c;
    if (g_script) eagl_script_sco_join(g_script, o);
}
/* ---- the composites' DestructableComponent (eagl_destr.c) */
static void ds_message(void *c, int o, uint32_t crc) { /* the owner's bus, every component of it */
    (void)c;
    eagl_objects_message(g_objw, o, crc);
    if (g_script) eagl_script_obj_component_message(g_script, o, crc); /* its ParticleComponents */
}
static void ds_broadcast(void *c, int o, uint32_t crc) {
    (void)c;
    if (g_script) eagl_script_user_message(g_script, o, crc);
}
static void ds_ragdoll(void *c, int o, float force) { /* SCO EnterRagdoll: the bodies, then the message */
    (void)c;
    eagl_objects_composite_ragdoll(g_objw, o, force, veh_rand, NULL);
    eagl_vai_enter_ragdoll(o);
}
static float ds_energy(void *c, int o) {
    (void)c;
    return eagl_objects_ragdoll_energy(g_objw, o);
}
static void ds_swap(void *c, int o, int death) {
    (void)c;
    eagl_objects_swap_mesh(g_objw, o, death);
}
static void ds_death_state(void *c, int o) {
    (void)c;
    eagl_veh_death_state(o);
}
static void ds_damaged(void *c, int o) {
    (void)c;
    eagl_vai_set_damaged(o);
}
/* the death: the vehicle AI's 0x50; a turret's SCO_EnterDeathState (no more shots; its sensor still runs, as
 * the original's) */
static void ds_died(void *c, int o) {
    (void)c;
    eagl_vai_died(o);
    eagl_veh_death_state(o);
}
static void ds_suicide(void *c, int o) {
    (void)c;
    if (g_script)
        eagl_script_composite_suicide(g_script, o);
    else
        eagl_objects_set_alive(g_objw, o, 0);
}
/* the loading screen's progress at GERA's load stages, on the original's scale (the files to 0.6, the set-up
 * to 0.8, the start compartments to 1.0) */
static void ld_stage(const char *when) {
    static const struct {
        const char *s;
        float p;
    } ST[] = { { "vitaGL up (splash starts)", 0.0f },
               { "shaders compiled", 0.06f },
               { "before particles", 0.2f },
               { "after particles", 0.25f },
               { "before characters", 0.26f },
               { "after characters", 0.4f },
               { "before the HUD", 0.45f },
               { "after the HUD", 0.5f },
               { "placed objects loaded", 0.52f },
               { "placed objects uploaded", 0.6f },
               { "set-up", 0.7f },
               { "start compartments loaded", 1.0f } };
    for (unsigned i = 0; i < sizeof ST / sizeof ST[0]; i++)
        if (!strcmp(when, ST[i].s)) {
            ld_progress(ST[i].p);
            return;
        }
    /* the start compartments, 0.8 .. 1.0 */
    if (!strncmp(when, "after building c", 16)) {
        ld_progress(g_ld_p_next());
        return;
    }
    ld_tick();
}
/* the debug menu's memory overlay: the newlib heap (the game's malloc: _newlib_heap_size_user) and vitaGL's pools
 * (vglMemTotal / vglMemFree: CDRAM, its user RAM, phycont, the CDLG budget; a pool vitaGL did not make is left out),
 * sampled twice a second */
static void mem_overlay_draw(void) {
    if (!g_dbg.mem) return;
    static DbgMemRow rows[5];
    static int n;
    static uint64_t last;
    uint64_t now = sceKernelGetProcessTimeWide();
    if (!last || now - last >= 500000) {
        last = now;
        n = 0;
        struct mallinfo mi = mallinfo();
        rows[n++] = (DbgMemRow){ "Main RAM (heap)", (double)mi.uordblks, (double)_newlib_heap_size_user };
        static const struct {
            vglMemType t;
            const char *l;
        } P[4] = { { VGL_MEM_VRAM, "VRAM (CDRAM)" },
                   { VGL_MEM_RAM, "vitaGL RAM" },
                   { VGL_MEM_PHYCONT, "Phycont RAM" },
                   { VGL_MEM_BUDGET, "CDLG budget" } };
        for (int k = 0; k < 4; k++) {
            size_t tot = vglMemTotal(P[k].t);
            if (!tot) continue;
            size_t fr = vglMemFree(P[k].t);
            rows[n++] = (DbgMemRow){ P[k].l, (double)(tot > fr ? tot - fr : 0), (double)tot };
        }
    }
    dbg_overlay_draw(rows, n);
}
/* the level load's stages for profile and logging builds: the time at each mark (every mem_log / TLOG point
 * and the lt_mark calls in level_load / objects_load); after the load one "LOAD" line gives each stage's seconds
 * (gera.log; prof.log in profile builds). Release builds compile none of it. */
#if defined(GERA_PROF) || defined(GERA_LOG)
#define LT_MAX 64
static struct {
    char w[40];
    uint64_t t;
} g_lt[LT_MAX];
static int g_nlt;
static void lt_mark(const char *w) {
    if (g_nlt >= LT_MAX) return;
    snprintf(g_lt[g_nlt].w, sizeof g_lt[g_nlt].w, "%s", w);
    g_lt[g_nlt++].t = sceKernelGetProcessTimeWide();
}
static void lt_begin(void) {
    /* (+ the characters' stages) */
    g_nlt = 0;
    eagl_chars_load_mark = lt_mark;
#ifdef GERA_PROF
    eagl_chars_load_note = prof_note; /* (the LOADCHARS split) */
#endif
    lt_mark("start");
}
static void lt_report(void) {
    if (g_nlt < 2) return;
    static char lt_line[4096];
    int n = snprintf(lt_line, sizeof lt_line, "LOAD %s %.2f s:", g_level, (g_lt[g_nlt - 1].t - g_lt[0].t) / 1e6);
    for (int i = 1; i < g_nlt && n < (int)sizeof lt_line - 64; i++)
        n += snprintf(lt_line + n, sizeof lt_line - n, "%s %s %.3f", i > 1 ? ";" : "", g_lt[i].w,
                      (g_lt[i].t - g_lt[i - 1].t) / 1e6);
    LOG("%s\n", lt_line);
#ifdef GERA_PROF
    prof_note(lt_line);
#endif
    g_nlt = 0;
}
#else
#define lt_mark(w)  ((void)0)
#define lt_begin()  ((void)0)
#define lt_report() ((void)0)
#endif
static void mem_log(const char *when) {
    lt_mark(when);
    ld_stage(when);
    struct mallinfo mi = mallinfo();
    LOG("memory %s: vitaGL free VRAM %u KB, RAM %u KB, phycont %u KB; newlib heap %u KB of %u KB in use, arena %u KB\n",
        when, (unsigned)(vglMemFree(VGL_MEM_VRAM) >> 10), (unsigned)(vglMemFree(VGL_MEM_RAM) >> 10),
        (unsigned)(vglMemFree(VGL_MEM_PHYCONT) >> 10), (unsigned)(mi.uordblks >> 10), _newlib_heap_size_user >> 10,
        (unsigned)(mi.arena >> 10));
}
/* ---------------------------------------------------------------- game.cfg (the level's movies and fades)
 * DATA/game.cfg: [section] key=value lines; the level's section is "<mission>_<level>". */
static const char *cfg_text(void) {
    static char *cfg;
    static int tried;
    if (!tried) {
        tried = 1;
        FILE *f = fopen(DATA_ROOT "DATA/game.cfg", "rb");
        if (f) {
            fseek(f, 0, SEEK_END);
            long n = ftell(f);
            fseek(f, 0, SEEK_SET);
            cfg = malloc((size_t)n + 1);
            if (cfg && fread(cfg, 1, (size_t)n, f) == (size_t)n)
                cfg[n] = 0;
            else {
                free(cfg);
                cfg = NULL;
            }
            fclose(f);
        }
        if (!cfg) LOG("game.cfg: not found\n");
    }
    return cfg;
}
/* the configuration has a [section] (case-insensitive) */
static int cfg_has_section(void *ctx, const char *section) {
    (void)ctx;
    const char *cfg = cfg_text();
    if (!cfg) return 0;
    for (const char *l = cfg; *l;) {
        const char *e = l;
        while (*e && *e != '\n') e++;
        int len = (int)(e - l);
        while (len && (l[len - 1] == '\r' || l[len - 1] == ' ')) len--;
        if (len && l[0] == '[' && len - 2 == (int)strlen(section) && !strncasecmp(l + 1, section, strlen(section)))
            return 1;
        l = *e ? e + 1 : e;
    }
    return 0;
}
static int cfg_get(const char *section, const char *key, char *out, int cap) {
    const char *cfg = cfg_text();
    if (!cfg) return 0;
    int in = 0;
    size_t kl = strlen(key);
    for (const char *l = cfg; *l;) {
        const char *e = l;
        while (*e && *e != '\n') e++;
        int len = (int)(e - l);
        while (len && (l[len - 1] == '\r' || l[len - 1] == ' ')) len--;
        if (len && l[0] == '[')
            in = len - 2 == (int)strlen(section) && !strncasecmp(l + 1, section, strlen(section));
        else if (in && len > (int)kl && !strncasecmp(l, key, kl) && l[kl] == '=') {
            int n = len - (int)kl - 1;
            if (n >= cap) n = cap - 1;
            memcpy(out, l + kl + 1, (size_t)n);
            out[n] = 0;
            return 1;
        }
        l = *e ? e + 1 : e;
    }
    return 0;
}
static const char *level_section(void) { /* "1/1_3" -> "1_3" */
    const char *sl = strchr(g_level, '/');
    return sl ? sl + 1 : g_level;
}
static float cfg_secs(const char *key, float dflt) { /* the fade times, 0.7 s when absent */
    char v[32];
    return cfg_get(level_section(), key, v, sizeof v) ? (float)atof(v) : dflt;
}

/* ---------------------------------------------------------------- the screen fade (to the colour): +0xd0 = d, +0xd4 =
 * FLT_MAX (hold); (from the colour): +0xd0 = 0, +0xd4 = d; the
 * elapsed time +0xdc = 0 at either. The step advances +0xdc while t < d0, or t < d0 + d4, or (holding)
 * with a second colour's time +0xd8. The draw: t < d0: the colour x t / d0 (every channel, alpha
 * included); holding: the colour; t < d0 + d4: the colour faded to 0 by (t - d0) / d4; then nothing. A screen
 * quad over everything. */
static struct {
    float c[4], d0, d4, t;
    int on;
} g_fade;
static Prog g_fade_prog;
static GLint g_fade_col;
static GLuint g_fade_vbo;
static void fade_set(uint32_t argb, float out_vb, float in_vb) {
    g_fade.c[0] = (float)(argb >> 16 & 0xff);
    g_fade.c[1] = (float)(argb >> 8 & 0xff);
    g_fade.c[2] = (float)(argb & 0xff);
    g_fade.c[3] = (float)(argb >> 24);
    if (out_vb > 0) {
        g_fade.d0 = out_vb;
        g_fade.d4 = 3.4028235e38f;
    } else {
        g_fade.d0 = 0;
        g_fade.d4 = in_vb;
    }
    g_fade.t = 0;
    g_fade.on = 1;
}
/* DeadState's fades (eagl_char.c): a fade held (out, then d4 = FLT_MAX) or a flash;
 * a new fade starts from the current colour level, as the record's fields are simply replaced */
static void scr_fade(uint32_t argb, float out_vb, float in_vb) {
    if (out_vb >= 0) {
        fade_set(argb, out_vb, 0);
        return;
    }
    fade_set(argb, 0, 0);
    g_fade.d0 = -out_vb;
    g_fade.d4 = in_vb;
}
static void fade_step(float vb) {
    if (!g_fade.on) return;
    if (g_fade.t < g_fade.d0 || (g_fade.d4 != 3.4028235e38f && g_fade.t < g_fade.d0 + g_fade.d4)) g_fade.t += vb;
}
/* the fade quad's program and buffer: made at init (see main), not on the first fade's frame */
static void fade_gl_init(void) {
    static const char *vs = "attribute vec2 aPos; void main() { gl_Position = vec4(aPos, 0.0, 1.0); }\n";
    static const char *fs = "uniform vec4 col; void main() { gl_FragColor = col; }\n";
    g_fade_prog = make_program(vs, fs);
    g_fade_col = glGetUniformLocation(g_fade_prog.p, "col");
    static const float q[12] = { -1, -1, 1, -1, 1, 1, -1, -1, 1, 1, -1, 1 };
    glGenBuffers(1, &g_fade_vbo);
    glBindBuffer(GL_ARRAY_BUFFER, g_fade_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof q, q, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}
static void fade_draw(void) {
    if (!g_fade.on) return;
    float k, a;
    if (g_fade.t < g_fade.d0)
        k = g_fade.t / g_fade.d0;
    else if (g_fade.d4 == 3.4028235e38f)
        k = 1;
    else if (g_fade.t < g_fade.d0 + g_fade.d4)
        k = 1 - (g_fade.t - g_fade.d0) / g_fade.d4;
    else {
        g_fade.on = 0;
        return;
    }
    a = g_fade.c[3] * k / 255.0f;
    if (!(a > 0)) return;
    if (!g_fade_vbo) fade_gl_init();
    glUseProgram(g_fade_prog.p);
    glUniform4f(g_fade_col, g_fade.c[0] * k / 255.0f, g_fade.c[1] * k / 255.0f, g_fade.c[2] * k / 255.0f, a);
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glEnableVertexAttribArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, g_fade_vbo);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, (void *)0);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glDisableVertexAttribArray(0);
    glUseProgram(0);
}

/* ---------------------------------------------------------------- the eye powers' overlays (bucket 0x1f)
 * per viewport, each power's overlay owned by the viewer in states 2 / 4 / 5 (eagl_eye_overlay)
 * draws a triangle strip over the viewport, (0, 0) (w, 0) (0, h) (w, h) with uv 0 .. TextureTile, the vertex colour
 * the overlay's, the texture COMMONDATA's EyeFlickerSprite (eye_overlay.xsh, wrapped); the 2D prim's shaders
 * pass the colour through and modulate it by the texture (r0 = v0 x t0); blend 5
 * ONE, ONE, reverse subtract (the screen minus texture x colour); depth ALWAYS, no depth writes. */
static Prog g_eyep;
static GLint g_eye_col;
static GLuint g_eyetex, g_eye_vbo;
static void eye_overlay_gl_init(void) { /* (at the start-up, as the other programs) */
    static const char *vs = "attribute vec2 aPos; attribute vec2 aUv0; varying vec2 vUv;\n"
                            "void main() { vUv = aUv0; gl_Position = vec4(aPos, 0.0, 1.0); }\n";
    static const char *fs = "uniform sampler2D tex; uniform vec4 col; varying vec2 vUv;\n"
                            "void main() { gl_FragColor = texture2D(tex, vUv) * col; }\n";
    g_eyep = make_program(vs, fs);
    g_eye_col = glGetUniformLocation(g_eyep.p, "col");
    glGenBuffers(1, &g_eye_vbo);
}
static void eye_overlay_draw(void) {
    for (int k = 0; k < 4; k++) {
        uint32_t c;
        float tile;
        if (!eagl_eye_overlay(k, 0, &c, &tile) || !g_eyetex) continue;
        if (!g_eyep.p) eye_overlay_gl_init();
        /* the strip in clip space (the viewport's top left first, D3D's y down) with its uv */
        float q[16] = { -1, 1, 0, 0, 1, 1, tile, 0, -1, -1, 0, tile, 1, -1, tile, tile };
        glUseProgram(g_eyep.p);
        glUniform4f(g_eye_col, (float)(c >> 16 & 0xff) / 255.0f, (float)(c >> 8 & 0xff) / 255.0f,
                    (float)(c & 0xff) / 255.0f, (float)(c >> 24) / 255.0f);
        for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
        glBindBuffer(GL_ARRAY_BUFFER, g_eye_vbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof q, q, GL_DYNAMIC_DRAW);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, (void *)0);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, (void *)8);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, g_eyetex);
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        glDisable(GL_CULL_FACE);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        glBlendEquation(GL_FUNC_REVERSE_SUBTRACT);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        glBlendEquation(GL_FUNC_ADD);
        glDisable(GL_BLEND);
        glEnable(GL_DEPTH_TEST);
        glDepthMask(GL_TRUE);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glDisableVertexAttribArray(0);
        glDisableVertexAttribArray(1);
        glUseProgram(0);
    }
}

/* ---------------------------------------------------------------- the Viper stun's screen effects
 * The engine's motion blur (eagl_mblur.c) and the player's render node:
 * its on flag (+0x70 bit 0) and intensity (+0x84 = player +0x12e4) set each step by the player's post-physics pass
 * (the Viper flag +0x11d1; min(stun / 180, 1) x 0.5), its colour (0, 255, 0, 255) from the constructor
 * . */
static EaglMBlur g_mblur;
static int g_viper_on;
static float g_viper_i;
static const uint8_t g_viper_c[4] = { 0, 255, 0, 255 };
/* the load / restart, the reset */
static void viper_fx_reset(void) {
    eagl_mblur_off(&g_mblur);
    g_viper_on = 0;
}

/* ---------------------------------------------------------------- movies (movie.c) */
static int g_pace_reset;
/* the respawn: the loading screen and the restart after the present */
static int g_restart_req;
static int g_as_font = -1;         /* GERA: the notice's font (the HUD's EurostileLTStd12) */
static float g_autosave_t = -1.0f; /* GERA: the "Autosaving..." notice's time shown (s); < 0 off (autosave_draw) */
static char g_obj_font_path[128];
static int g_obj_font = -1; /* COMMONDATA's ObjectivesFont (the loading text) */ /* ends with: the next
                                                                                    step 1.0, the v-blank count reset */
static void movie_log(const char *s) {
    LOG("%s\n", s);
}
/* the game's sound held around a movie as the original's callers do, the movie played, the
 * renderer's state put back */
static int play_movie(const char *name, MovieSkipFn skip, void *ctx) {
    rq_direct(); /* (rq.h: the movie paces and presents itself) */
    snd_pause_all(1);
    MovieStats st;
    int r = movie_play(name, 0, skip, ctx, &st);
    WD("script: after the movie");
    snd_pause_all(0);
    glViewport(0, 0, W, H);
    glClearColor(0x20 / 255.0f, 0x24 / 255.0f, 0x2c / 255.0f, 1);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    g_pace_reset = 1;
    return r;
}
/* the player's +0x81 (skippable), then the buttons. GERA (a deliberate departure): every movie can be
 * skipped, seen or not (the original lets a level's intro / outro be skipped only once the profile has reached the
 * level, and the front end's legal screens not at all), for quicker testing and as modern games do. */
static int skip_level(void *ctx) {
    (void)ctx;
    return !movie_pressed(MOVIE_SKIP_GAME);
}
typedef struct {
    int (*busy)(void *);
    void *bctx;
    int asked;
} TrigSkip;
static int skip_trigger(void *ctx) { /* (without the busy part) */
    TrigSkip *t = ctx;
    /* the warp movie can't stop while its compartments are still streaming in (pumps the loader); GERA keeps a
     * skip pressed meanwhile and stops the movie as soon as the loading is done (the original drops that press) */
    if (movie_pressed(MOVIE_SKIP_GAME)) t->asked = 1;
    if (t->busy && t->busy(t->bctx)) return 1;
    return !t->asked;
}
static int mv_play(void *ctx, const char *name, int (*busy)(void *), void *bctx) {
    (void)ctx;
    TrigSkip t = { busy, bctx, 0 };
    return play_movie(name, skip_trigger, &t);
}
static void mv_fade(void *ctx, uint32_t argb, float out_vb, float in_vb) {
    (void)ctx;
    fade_set(argb, out_vb, in_vb);
}
/* the level's mission and number from g_level ("1/1_3" -> 1, 3) */
static void level_ids(int *mission, int *level) {
    const char *sl = strchr(g_level, '/'), *us = sl ? strchr(sl, '_') : NULL;
    *mission = atoi(g_level);
    *level = us ? atoi(us + 1) : 0;
}
/* (the original's rule for the intro / outro skip: the profile has reached the level; not used,
 * GERA lets every movie be skipped: skip_level) */
/* at the start of the level's load (after the loading screen and the
 * streamer): with a save point no movie (the load alone). Otherwise the level's intro_movie
 * (game.cfg; a missing one: the load alone):
 *   movie_load (level info +0x4a; every campaign level with an intro): the original steps the loader until the
 *     sound is up, then the movie plays with as its per-frame callback - one loader step
 *     then the skip poll - and the original finishes the load behind the loading screen: a skip or the
 *     movie's end goes back to the loading screen while anything is left, and a load done first leaves the movie
 *     to play on to its end;
 *   otherwise: the load, then the movie with the skip poll alone (level_intro below).
 * GERA: intro_begin before the shaders and the load; the loading screen's ticks (ld_frame) step the movie instead
 * of drawing the screen while it plays (GERA's load is one pass: its ticks are the loader's steps); intro_finish
 * after the load plays what is left. The level's sound load (snd_level_load, mid-load) holds its new music under
 * the movie as do. */
static struct {
    MovieSession *m;
    int on;
} g_intro;
/* the load's GL state after a movie step (as ld_draw leaves it) */
static void intro_gl_back(void) {
    glViewport(0, 0, W, H);
    glClearColor(0x20 / 255.0f, 0x24 / 255.0f, 0x2c / 255.0f, 1);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glActiveTexture(GL_TEXTURE0);
}
static void intro_stop(void) {
    if (!g_intro.on) return;
    g_intro.on = 0;
    movie_end(g_intro.m);
    g_intro.m = NULL;
    snd_pause_all(0);
    lds_pause(0); /* the loading screen's thread again */
    intro_gl_back();
    g_pace_reset = 1;
}
static int intro_step(void) { /* one movie loop pass; 0: over */
    if (!g_intro.on) return 0;
    int on = movie_step(g_intro.m, skip_level, NULL);
    intro_gl_back();
    if (!on) {
        intro_stop();
        LOG("level intro movie over: the loading screen\n");
    }
    return on;
}
static int intro_begin(void) {
    char nm[64], v[16];
    if (!cfg_get(level_section(), "movie_load", v, sizeof v) || strcasecmp(v, "true")) return 0;
    if (!cfg_get(level_section(), "intro_movie", nm, sizeof nm)) return 1;
    snd_pause_all(1);
    lds_pause(1); /* the display to the movie (vitaGL) */
    g_intro.m = movie_begin(nm, 0, NULL, 1);
    if (!g_intro.m) lds_pause(0);
    if (!g_intro.m) {
        snd_pause_all(0);
        intro_gl_back();
        return 1;
    }
    g_intro.on = 1;
    movie_skip_now(g_intro.m, MOVIE_SKIP_GAME); /* (the polls are as far apart as the load's ticks) */
    LOG("level intro movie %s while the level loads (movie_load; skippable)\n", nm);
    return 1;
}
static void intro_finish(void) { /* the load done: the movie plays on to its end */
    if (!g_intro.on) return;
    LOG("level loaded: the intro movie plays on\n");
    movie_load_done(g_intro.m); /* one step per v-blank from here: it spun before */
    while (intro_step()) {
    }
}
/* movie_load false (none in the campaign): after the load, the movie with the skip poll alone */
static void level_intro(void) {
    char nm[64];
    if (!cfg_get(level_section(), "intro_movie", nm, sizeof nm)) return;
    LOG("level intro movie %s (skippable)\n", nm);
    play_movie(nm, skip_level, NULL);
}
/* (level complete: game +0x10 bit 0): a 2.0 v-blank fade to black, then the original movies: the level
 * load queued them as game-flow states: [6 outro_movie], [3 the stats screen, with show_stats], [6
 * outro_movie2 then credits_movie: the original plays them only once state 3 has run]. A skip needs the level reached
 * and
 * not the game's +0xef0. pass 0: the fade and outro_movie; pass 1: outro_movie2 and credits_movie. */
static void level_outro(int pass) {
    if (!pass) fade_set(0xff000000u, 2.0f, 0);
    const char *keys[3] = { "outro_movie", "outro_movie2", "credits_movie" };
    for (int i = pass ? 1 : 0; i < (pass ? 3 : 1); i++) {
        char nm[64];
        if (!cfg_get(level_section(), keys[i], nm, sizeof nm)) continue;
        LOG("level outro: %s %s\n", keys[i], nm);
        play_movie(nm, skip_level, NULL);
    }
    LOG("level outro pass %d done\n", pass);
}

/* ---------------------------------------------------------------- the player profile (eagl_profile.h)
 * GERA has no front end yet (the profile screens: CUIManager::LoadProfile / SaveProfile, autoloadProfile): at start
 * the most recently written valid profile ux0:data/GERA/SAVE/<name>/DATA is loaded (device 0), else a new
 * one is made ("DEFAULT"). GERA gives the new one device 0 (the original's default profile has none and is
 * never saved) and takes the autosave (settings +0x6628 bit 0, which the front end sets) as on, so the level ends
 * save it. GERA's new profile has easy aim on (a GERA choice) and the auto level off (the
 * original's default; SetPlayerControlType does not turn it on in GERA). */
#define SAVE_ROOT DATA_ROOT "SAVE/"
/* the difficulty profile_apply last saw (ui_options: One Life Mode chosen) */
static int g_diff_applied = -1;
static void profile_apply(void) {
    g_prof.b[PRF_BUTTONS] = (uint8_t)eagl_profile_layout(g_prof.b[PRF_BUTTONS]);            /* (GERA: no V2 layouts) */
    snd_volume(eagl_profile_f(&g_prof, PRF_SFXVOL), eagl_profile_f(&g_prof, PRF_MUSICVOL));
    snd_movie_volume(eagl_profile_f(&g_prof, PRF_CINEVOL));
    movie_set_subtitle_option(eagl_profile_subtitles(&g_prof));
    eagl_hud_set_subtitle_option(eagl_profile_subtitles(&g_prof));
    eagl_chars_set_difficulty(eagl_profile_difficulty(&g_prof)); /* at the level's load */
    g_diff_applied = eagl_profile_difficulty(&g_prof);
    /* isVibrationOn: GERA has no rumble (the Vita has no vibration motor) */
}
static void profile_path(const char *name) {
    char nm[9];
    int n = 0;
    for (; n < 8 && name[n]; n++) nm[n] = (name[n] == '/' || name[n] == '\\' || name[n] == ':') ? '_' : name[n];
    nm[n] = 0;
    snprintf(g_prof_path, sizeof g_prof_path, SAVE_ROOT "%s/DATA", n ? nm : "DEFAULT");
}
static void profile_boot(void) {
    mkdir(SAVE_ROOT, 0777);
    int ok = 0;
    time_t best = 0;
    DIR *dir = opendir(SAVE_ROOT);
    if (dir) {
        struct dirent *e;
        while ((e = readdir(dir))) {
            if (e->d_name[0] == '.') continue;
            char path[160];
            struct stat st;
            /* (a name too long for a profile path) */
            if (snprintf(path, sizeof path, SAVE_ROOT "%s/DATA", e->d_name) >= (int)sizeof path) continue;
            if (stat(path, &st) || (ok && st.st_mtime <= best)) continue;
            EaglProfile p;
            int r = eagl_profile_read(&p, path);
            if (r) {
                LOG("profile: %s not taken (%s)\n", path, r == -3 ? "CRC or version" : "size");
                continue;
            }
            g_prof = p;
            best = st.st_mtime;
            ok = 1;
            snprintf(g_prof_path, sizeof g_prof_path, "%s", path);
        }
        closedir(dir);
    }
    if (ok) {
        /* the device it came from */
        uint32_t dev = 0;
        memcpy(g_prof.b + PRF_DEVICE, &dev, 4);
        LOG("profile: loaded %s\n", g_prof_path);
    } else {
        /* the subtitles on only for the multi-language SKU in languages 3, 6, 7 (game.cfg's
         * [game] sku; GERA's data is the US one: off) */
        eagl_profile_defaults(&g_prof, 0, cfg_has_section, NULL);
        uint32_t dev = 0;
        memcpy(g_prof.b + PRF_DEVICE, &dev, 4);
        g_prof.b[PRF_AIMBITS] |= 1;
        profile_path((const char *)g_prof.b + PRF_NAME);
        LOG("profile: none saved, a new one (%s)\n", g_prof_path);
    }
    LOG("profile: difficulty %d, highest level %d, current %d, buttons %d, volumes %.2f / %.2f / %.2f, easy aim %d, "
        "auto level %d, invert %d, sensitivity %.2f / %.2f, subtitles %d\n",
        eagl_profile_difficulty(&g_prof), eagl_profile_highest(&g_prof), eagl_profile_current(&g_prof),
        g_prof.b[PRF_BUTTONS], eagl_profile_f(&g_prof, PRF_SFXVOL), eagl_profile_f(&g_prof, PRF_MUSICVOL),
        eagl_profile_f(&g_prof, PRF_CINEVOL), g_prof.b[PRF_AIMBITS] & 1, g_prof.b[PRF_AIMBITS] >> 1 & 1,
        g_prof.b[PRF_INVERT], eagl_profile_f(&g_prof, PRF_XSENS), eagl_profile_f(&g_prof, PRF_YSENS),
        eagl_profile_subtitles(&g_prof));
    profile_apply();
}
static void profile_save(void) { /* (GERA: no memory unit choice, no retry screens) */
    char dir[192];
    snprintf(dir, sizeof dir, "%s", g_prof_path);
    char *sl = strrchr(dir, '/');
    if (sl) *sl = 0;
    mkdir(dir, 0777);
    if (eagl_profile_write(&g_prof, g_prof_path))
        LOG("profile: could not write %s\n", g_prof_path);
    else
        LOG("profile: saved %s\n", g_prof_path);
}
/* the level's end with success (EndTheLevel's victory / SwitchLevelTrigger: the game-state bit 16): the stats screen's
 * and SaveAllActiveProfiles' updates (eagl_profile_level_end) with the tracker's score
 * (mode 1: is 1 in single player). The stats blocks (SCoreGameSettings +0x5164 = the state's CK_STATS
 * and +0x5dd0 = g_st_start, eagl_stats.h): with show_stats the stats screen has added this level into the state's
 * (carry 1) and the profile's cumulative stats; then clears both (and the progressed level-start stats +0xc8
 * are a cleared block); without, saves the tracker added to the level start into the state
 * the level start becomes it and the state is cleared, and the original progressed +0xc8 is it. */
static char g_ck_path[192];
/* the game state (eagl_ckpt.h); the level continued from a checkpoint */
static EaglCkpt g_ck;
static int g_ck_boot;
/* SCoreGameSettings +0x5dd0: the stats at the level's start (the mission's
 * earlier levels; it lives across the level switches) */
static uint8_t g_st_start[EAGL_STATS_BLOCK];
static void profile_level_end(int show) {
    int m, l, prog = 0;
    level_ids(&m, &l);
    int score = eagl_stats_score(0);
    uint8_t *st = g_ck.st + CK_STATS;
    if (show) {
        eagl_stats_block_clear(st);
        eagl_stats_block_clear(g_st_start);
    } /* (show_stats) */
    else {
        eagl_stats_save(st, g_st_start, 1);
        memcpy(g_st_start, st, EAGL_STATS_BLOCK);
        eagl_stats_block_clear(st);
    }
    int w = eagl_profile_level_end(&g_prof, m, l, show, score, show ? NULL : g_st_start, 1, &prog);
    LOG("profile: level %d_%d complete (record %d%s), score %d: highest level %d, current %d%s\n", m, l,
        eagl_profile_record(&g_prof, m, l), show ? ", stats screen" : "", score, eagl_profile_highest(&g_prof),
        eagl_profile_current(&g_prof), prog ? ", progressed" : "");
    if (w) profile_save();
    if (g_ck_path[0] && !remove(g_ck_path)) LOG("checkpoint: %s removed (the level is complete)\n", g_ck_path);
    eagl_ckpt_set_savepoint(&g_ck, 0);
    g_ck.pending = 0;
}
/* GERA: the level-start stats across the app's restart (the original keeps SCoreGameSettings in memory between levels):
 * SAVE/<profile>/START = {"GRST", 1, the level it is for, CRC} + the block. Another level's (or none) reads as a
 * cleared block, as the front end's loadLevel of a level that is not the next one. */
static void stats_screen(void);

/* the level's end with success (game +0x10 bit 0, the victory bit 16): SwitchLevelTrigger or EndTheLevel
 * ran - the carry-over (state +0x511c bit 26 and every player's) unless the level's
 * show_stats (level info +0x49) - and the trigger set the next level (game +0x27c / +0x280) and its save point
 * . The main loop: fade and outro movies, the stats / profile, the unload, then
 * the next level: one the same as this level (EndTheLevel sets none; the game's is the level itself) in mission 1 that
 * is not 99 becomes this mission's game.cfg next_level (level info +0x4c;(mission,
 * it, 0)); then the loading screen and the level's load. GERA restarts the app on it
 * (level_switch); a save point other than 0 (none in the campaign: every SwitchLevelTrigger has 0) is not passed on. */
/* the level carry-over (state +0x220 / +0x18, bit 26) */
static EaglCkptCarry g_carry;
static int g_carry_out, g_carry_in;
static struct {
    int req, fe;
    char lv[24];
} g_sw; /* the next session (level_switch) */
static void level_switch(int mission, int level, int fe);
static void level_end_next(void) {
    int m, l;
    level_ids(&m, &l);
    int nm = m, nl = l, sp = 0;
    int set = eagl_script_next_level(g_script, &nm, &nl, &sp);
    char v[16];
    int stats = cfg_get(level_section(), "show_stats", v, sizeof v) && (!strcasecmp(v, "true") || !strcmp(v, "1"));
    if (!stats) {
        eagl_chars_carry_save(&g_carry);
        g_carry_out = 1;
    } /* (single player) */
    else
        g_carry_out = 0; /* (bit 26 cleared) */
    level_outro(0);
    /* state 3 (and the profile), then outro_movie2 / credits_movie */
    if (stats) {
        stats_screen();
        level_outro(1);
    } else
        profile_level_end(0);
    if (nm == 1 && nl != 99 && nm == m && nl == l) {
        nl = cfg_get(level_section(), "next_level", v, sizeof v) ? atoi(v) : 0;
        LOG("level end: the next level is this one: game.cfg next_level %d\n", nl);
    }
    LOG("level end: %s, the next level %d_%d%s%s\n", set ? "SwitchLevelTrigger" : "EndTheLevel", nm, nl,
        g_carry_out ? ", carry-over" : " (show_stats: no carry-over)",
        sp ? " (its save point is not passed on: GERA)" : "");
    level_switch(nm, nl, nm == 1 && nl == 99);
}
/* the record {name CRC, type, count, value} named `name` of the first object of class `cls`, or NULL (a missing
 * attribute reads a value of 0) */
static const uint8_t *lfc_first_rec(const uint8_t *d, uint32_t size, const char *cls, const char *name) {
    uint32_t n, tab, hc = eagl_crc32(cls), hn = eagl_crc32(name), w[3];
    if (!d || size < 16) return NULL;
    memcpy(&n, d + 8, 4);
    memcpy(&tab, d + 12, 4);
    for (uint32_t i = 0; i < n && tab + 12 * i + 12 <= size; i++) {
        memcpy(w, d + tab + 12 * i, 12);
        if (w[0] != hc) continue;
        for (uint32_t a = 0; a < w[1] && w[2] + 4 * a + 4 <= size; a++) {
            uint32_t ro;
            memcpy(&ro, d + w[2] + 4 * a, 4);
            uint32_t h;
            if (ro + 16 > size) continue;
            memcpy(&h, d + ro, 4);
            if (h == hn) return d + ro;
        }
        return NULL; /* the first object of the class only */
    }
    return NULL;
}
static const char *lfc_first_str(const uint8_t *d, uint32_t size, const char *cls, const char *name) {
    const uint8_t *r = lfc_first_rec(d, size, cls, name);
    uint32_t t, v;
    if (!r) return NULL;
    memcpy(&t, r + 4, 4);
    memcpy(&v, r + 12, 4);
    if ((t != 0 && t != 4) || !v || v >= size || !d[v]) return NULL;
    return (const char *)d + v;
}
/* the skybox's models from LEVELSPECIFICDATA, each .msh's two model slots */
#ifdef GERA_LOG
/* (diagnostics) meshes whose texm is an entry's matrix */
static void matanim_bind_check(const EaglCpt *c, const char *what) {
    int hit = 0, withm = 0, n = eagl_matanim_count();
    for (uint32_t m = 0; m < c->nmesh; m++)
        for (int st = 0; st < 2; st++) {
            const float *t = c->meshes[m].texm[st];
            if (!t) continue;
            withm++;
            for (int i = 0; i < n; i++)
                if (eagl_matanim_target(i) == t) {
                    hit++;
                    break;
                }
        }
    LOG("matanim check (%s): %d mesh texture matrices, %d of them animated (%d entries)\n", what, withm, hit, n);
}
#endif
static void sky_load(const Viv *lv, const uint8_t *lfc, uint32_t size, const uint8_t *rtc, uint32_t rs) {
    static const char *const KEY[4] = { "Skybox_Mesh", "Skybox2_Mesh", "Skybox3_Mesh", "Skybox4_Mesh" };
    memset(g_skym, 0, sizeof(g_skym));
    g_skyci = -1;
    g_sky_sel = -1;
    const char *main_mesh = lfc_first_str(lfc, size, "LEVELSPECIFICDATA", KEY[0]);
    g_sky_on = main_mesh != NULL;
    if (!g_sky_on) {
        LOG("WARNING: no skybox mesh specified in level .crp file. Skybox drawing is disabled.\n");
        return;
    }
    const char *axis[3] = { "Skybox_PosX", "Skybox_PosY", "Skybox_PosZ" };
    for (int a = 0; a < 3; a++) {
        const uint8_t *r = lfc_first_rec(lfc, size, "LEVELSPECIFICDATA", axis[a]);
        uint32_t v = 0;
        if (r) memcpy(&v, r + 12, 4);
        g_sky_pos[a] = bits_float(v); /* (raw bits, as the record's +0xc is read) */
    }
    EaglCpt *c = &g_cpt[g_ncpt];
    eagl_cpt_init(c);
    eagl_matanim_drop(100, 199); /* the skybox models' (a reload) */
    for (int k = 0; k < 4; k++) {
        const char *m = k ? lfc_first_str(lfc, size, "LEVELSPECIFICDATA", KEY[k]) : main_mesh;
        if (!m) continue;
        int got = 0;
        eagl_matanim_set_tag(100 + k); /* its MatAnim entries step while it is the selected model */
        for (int sl = 0; sl < 2; sl++) {
            int rc = eagl_objects_add_mesh_slot(c, lv, m, sl, rtc, rs, &g_skym[k].first[sl], &g_skym[k].count[sl]);
            if (rc < 0)
                LOG("skybox %s slot %d: error %d\n", m, sl, rc);
            else
                got += (int)g_skym[k].count[sl];
        }
        g_skym[k].ok = 1;
        LOG("skybox %s %s: %u opaque + %u translucent meshes\n", KEY[k], m, (unsigned)g_skym[k].count[0],
            (unsigned)g_skym[k].count[1]);
        (void)got;
    }
    eagl_matanim_set_tag(-2);
    if (c->nmesh) g_skyci = (int)g_ncpt++;
    LOG("skybox: offset (%.2f %.2f %.2f), %u meshes\n", g_sky_pos[0], g_sky_pos[1], g_sky_pos[2], (unsigned)c->nmesh);
#ifdef GERA_LOG
    matanim_bind_check(c, "skybox");
#endif
}
static void sky_index(void *ctx, int index) {
    (void)ctx;
    g_sky_sel = (signed char)(index - 2);
}

/* the turrets (VehicleWeaponTurretComponent / HardPoint) and the squads' AI nodes (eagl_squad.c: NavNode / PeekNode
 * records by group; their rays and ground): at the level's load and again at its restart (eagl_ckpt.h) */
static void veh_level(void) {
    static const EaglVehHost vh = { NULL,       veh_obj_of_inst, veh_alive,     veh_joint, veh_parents, veh_joint_world,
                                    veh_matrix, weapon_tuning,   veh_shot,      veh_sound, veh_loop,    veh_loop_stop,
                                    veh_rand,   LOGCB(veh_log),  veh_world_box, veh_flash };
    int nt = eagl_veh_load(&g_bpd, &vh);
    eagl_objects_set_pose_hook(g_objw, veh_pose_hook, NULL);
    eagl_objects_set_msg_hook(g_objw, veh_msg_hook, NULL);
    LOG("turrets: %d\n", nt);
}
static void squads_level(void) {
    EaglSquadWorld sw = { npc_ray,  npc_ground,       &g_nav,      eagl_script_rand,
                          g_script, LOGCB(squad_log), squad_force, npc_sight };
    eagl_squads_level(&g_bpd, &sw);
}
/* the vehicle AI: after the squads (the VehicleNode records) and the script (the squads' encounters); its graphs are
 * the AStar file's header +0x70 / +0x78 (the same file as the navigation mesh) */
static int ic_loops(void *c, uint32_t a) {
    (void)c;
    return snd_alias_loops(a);
}
static void ic_sound(void *c, uint32_t a, const float pos[3]) {
    (void)c;
    snd_play(a, pos);
}
/* the VehicleAudioComponents' destruction sound: at the pivot joint, 2D without one */
static void vau_sound(void *c, uint32_t a, const float *pos) {
    (void)c;
    snd_play(a, pos);
}
/* SCO */
static struct EaglAgent *obj_vai(int o) {
    int v = eagl_vai_index(o);
    return v >= 0 ? eagl_vai_agent(v) : NULL;
}
static int ao_create(void *c, const char *name, const char *crp, const float pos[3], const float rot[9],
                     const char *graph) {
    (void)c;
    return eagl_chars_animobj_new(name, crp, pos, rot, graph);
}
static void ao_destroy(void *c, int h) {
    (void)c;
    eagl_chars_animobj_free(h);
}
static int spin_nocoll(void *c, int o, int j) {
    (void)c;
    return eagl_objects_part_nocoll(g_objw, o, j);
}
/* KillOnImpactComponent (eagl_koi.h): a part's bone, the animation events' telegrams 0x79 / 0x7a */
static int koi_part(void *c, int o, int hk, uint32_t *bone) {
    (void)c;
    return eagl_objects_hk_part(g_objw, o, hk, bone);
}
static void koi_telegram(void *c, int o, int id) {
    (void)c;
    eagl_koi_event(o, id == 0x79);
}
static uint32_t spin_lives(void *c, int o) {
    (void)c;
    return eagl_objects_lives(g_objw, o);
}
static int ds_hitpoints(void *c, int o, float *hp, float *dhp) {
    (void)c;
    return eagl_vai_hitpoints(o, hp, dhp);
}
/* WeaponScoringEvent {2, the weapon type} to the attacker's handler. Its handlers (the MSGID's only two map
 * entries): the player's -> AddWeaponStats(0, type, 2) (its drive-by part needs a
 * player vehicle: never); a turret composite's (EMHack to its hacker), which cannot be reached here: a turret's
 * shots carry no gun (passes 0 to: the bullets' +0x1e0, the thrown objects' +0x1ac), so their weapon
 * type is 0 and the original sends nothing. The soldiers' handlers take no WeaponScoringEvent. */
static void ds_kill_credit(void *c, int o, int attacker, uint32_t wtype) {
    (void)c;
    (void)o;
    if (attacker == EAGL_OWNER_PLAYER) eagl_stats_weapon_event(0, wtype, 2);
}
static void ds_ai_health(void *c, int o, float hp) {
    (void)c;
    eagl_vai_set_health(o, hp);
}
/* CConditionTestSquadHealth's members: a soldier's AI or a composite's vehicle AI */
static int sq_health(void *c, const void *npc, int obj, float *hp, float *mx) {
    (void)c;
    if (npc) return eagl_chars_npc_health(npc, hp, mx);
    return eagl_vai_health(obj, hp, mx);
}
static int sq_living(void *c, const void *npc, int obj) { /* CConditionTestNumInSquad's member test */
    (void)c;
    if (npc) return eagl_chars_npc_squad_alive(npc);
    float hp, mx;
    return eagl_vai_health(obj, &hp, &mx) && 0.0f < hp;
}
static void vai_level(void) {
    static const EaglVaiHost vh = { NULL,      LOGCB(veh_log), veh_rand,       veh_obj_of_inst,
                                    veh_alive, veh_matrix,     vai_set_matrix, vai_play,
                                    vai_squad, vai_encounter,  vai_fire_all,   vai_notify,
                                    vai_died,  vai_joined,     veh_joint,      vai_aim_lift };
    int n = eagl_vai_load(&g_bpd, g_nav.d, g_nav.size, &vh);
    eagl_veh_post_creation(eagl_vai_post_init); /* PostCreationInit to the hard points / turrets */
    eagl_chars_set_object_ai(obj_vai);          /* a vehicle as a thrown object's owner */
    eagl_objects_set_vai_hook(g_objw, vai_anim_hook, NULL);
    static const EaglDestrHost dh = { NULL,           LOGCB(veh_log), veh_obj_of_inst, veh_alive,  veh_matrix,
                                      vai_set_matrix, ds_message,     ds_broadcast,    ds_ragdoll, ds_energy,
                                      ds_swap,        ds_death_state, ds_damaged,      ds_died,    ds_suicide,
                                      ds_hitpoints,   ds_kill_credit, ds_ai_health };
    int nd = eagl_destr_load(&g_bpd, &dh);
    static const EaglImpcHost ih = { NULL, LOGCB(veh_log), veh_obj_of_inst, impact_particles, ic_loops, ic_sound };
    eagl_impc_load(&g_bpd, &ih);
    static const EaglVaudioHost ah = { NULL,      LOGCB(veh_log),  veh_obj_of_inst, veh_alive,
                                       veh_joint, veh_joint_world, vau_sound };
    int na = eagl_vaudio_load(&g_bpd, &ah);
    static const EaglSpinHost sh = { NULL,      LOGCB(veh_log), veh_obj_of_inst, veh_alive,
                                     veh_joint, spin_nocoll,    spin_lives };
    int ns = eagl_spin_load(&g_bpd, &sh);
    static const EaglKoiHost kh = { NULL, LOGCB(veh_log), veh_obj_of_inst, veh_alive, koi_part };
    int nk = eagl_koi_load(&g_bpd, &kh);
    eagl_objects_set_telegram_hook(g_objw, koi_telegram, NULL);
    eagl_chars_set_kill_on_impact(eagl_koi_contact); /* the proxies' 0x7b / 0x7c */
    LOG("vehicle AI: %d, destructible composites: %d, vehicle audio components: %d, spin components: %d, kill-on-impact composites: %d\n",
        n, nd, na, ns, nk);
}
static void eye_mult_hook(void *c, float m) {
    (void)c;
    eagl_eye_set_recharge_mult(m);
}
static void ck_request(void *ctx, int id);
/* the GEARS rule scripts (.grs): the script's for the level's lifetime */
static EaglScriptFile *g_grs;
static int g_ngrs;
static void objects_load(void) {
    Viv lv;
    if (viv_open(&lv, LEVEL)) return;
    const VivEntry *le = viv_find(&lv, "levelfile.lfc");
    uint8_t *lfc = le ? viv_read(&lv, le) : NULL;
    uint8_t *rtc = NULL;
    uint32_t rs = 0;
    FILE *f = fopen(SYMBOLS, "rb");
    if (f) {
        setvbuf(f, NULL, _IONBF, 0); /* whole file in one read, not 1 KB at a time; the same bytes */
        fseek(f, 0, SEEK_END);
        rs = (uint32_t)ftell(f);
        fseek(f, 0, SEEK_SET);
        rtc = malloc(rs);
        if (rtc && fread(rtc, 1, rs, f) != rs) {
            free(rtc);
            rtc = NULL;
        }
        fclose(f);
    }
    if (!lfc || !rtc || !g_bpd.nobj) {
        LOG("placed objects: skipped (%s%s%s)\n", lfc ? "" : "no levelfile.lfc ", rtc ? "" : "no symbols.rtc ",
            g_bpd.nobj ? "" : "no .bpd");
        free(lfc);
        free(rtc);
        viv_close(&lv);
        return;
    }
    lt_mark("levelfile.lfc, symbols.rtc");
    g_lvpack = calloc(lv.count, sizeof(uint8_t *));
    g_lvpack_size = calloc(lv.count, sizeof(uint32_t));
    for (uint32_t i = 0; i < lv.count; i++) {
        const char *n = lv.entries[i].name;
        size_t l = strlen(n);
        if (l < 4 || strcasecmp(n + l - 4, ".xsh")) continue;
        uint8_t *p = viv_read(&lv, &lv.entries[i]);
        if (p && lv.entries[i].size >= 16 && !memcmp(p, "SHPX", 4)) {
            g_lvpack[g_nlvpack] = p;
            g_lvpack_size[g_nlvpack++] = lv.entries[i].size;
        } else
            free(p);
    }
    lt_mark("level.viv's .xsh read");
    EaglCpt *c = &g_cpt[g_ncpt];
    eagl_cpt_init(c);
    uint8_t *bnk = NULL;
    uint32_t bs = 0;
    FILE *bf = fopen(ANIMBANK, "rb");
    if (bf) {
        setvbuf(bf, NULL, _IONBF, 0); /* whole file in one read, not 1 KB at a time; the same bytes */
        fseek(bf, 0, SEEK_END);
        bs = (uint32_t)ftell(bf);
        fseek(bf, 0, SEEK_SET);
        bnk = malloc(bs);
        if (bnk && fread(bnk, 1, bs, bf) != bs) {
            free(bnk);
            bnk = NULL;
        }
        fclose(bf);
    }
    LOG("animation bank %s: %s (%u bytes)\n", ANIMBANK, bnk ? "loaded" : "MISSING", (unsigned)bs);
    EaglObjStats st;
    lt_mark("anim.bnk");
    eagl_matanim_drop(-1, -1); /* the placed objects' (the compartments' stay: 1000 + slot) */
    eagl_objects_load(c, &lv, lfc, le->size, &g_bpd, rtc, rs, bnk, bs, &st, &g_objw);
    lt_mark("eagl_objects_load");
    LOG("material UV animations (MatAnim): %d bound on the placed objects\n", eagl_matanim_count());
#ifdef GERA_LOG
    matanim_bind_check(c, "placed objects");
#endif
    LOG("placed objects: %u instances, %u mesh parts (%u missing), %u meshes, bounds (%.1f %.1f %.1f)-(%.1f %.1f %.1f); %u texture packs; "
        "%u animated (%u doors), %u animations missing\n",
        (unsigned)st.instances, (unsigned)st.parts, (unsigned)st.missing, (unsigned)c->nmesh, c->bmin[0], c->bmin[1],
        c->bmin[2], c->bmax[0], c->bmax[1], c->bmax[2], (unsigned)g_nlvpack, (unsigned)st.animated, (unsigned)st.doors,
        (unsigned)st.anims_missing);
    if (c->nmesh) {
        g_objci = (int)g_ncpt;
        g_objdirty = calloc(c->nmesh, 1);
        g_ncpt++;
    }
    if (st.ncoll) { /* the placed objects' static boxes: GERA's one fixed body for them */
        coll_set_boxes(&g_coll, st.coll, st.ncoll);
        LOG("placed-object collision: %u boxes, %u triangles; collision world now %u triangles\n", (unsigned)st.boxes,
            (unsigned)st.ncoll, (unsigned)g_coll.ntri);
    }
    if (st.mboxes) LOG("composite mesh-part bodies: %u\n", (unsigned)st.mboxes);
    uint32_t nd = 0, nmot = 0;
    const float *dyn = eagl_objects_dyncoll(g_objw, &nd);
    coll_set_dynamic_ex(&g_coll, dyn, nd, eagl_objects_dynbody(g_objw), eagl_objects_dynfilt(g_objw),
                        eagl_objects_dynobj(g_objw));
    CollMotion *mot = eagl_objects_motion(g_objw, &nmot);
    coll_set_motion(&g_coll, mot, nmot); /* the parts' keyframed bodies, for the player's proxy */
    LOG("moving collision (animated objects): %u triangles, %u keyframed parts\n", (unsigned)nd, (unsigned)nmot);
    {
        int kp = 0, kk = 0;
        hk_keyed_stats(&kp, &kk, NULL);
        LOG("placed-object Havok bodies: %d keyframed parts, %d shapes\n", kp, kk);
    }
    free(st.coll);
    lt_mark("objects' collision");
    /* the level script's files: the GEARS rule scripts (.grs) stay loaded for the level's lifetime */
    EaglScriptFile *grs = g_grs = calloc(lv.count + 1, sizeof(EaglScriptFile));
    int ngrs = 0;
    for (uint32_t i = 0; i < lv.count; i++) {
        const char *n = lv.entries[i].name;
        size_t l = strlen(n);
        if (l < 4 || strcasecmp(n + l - 4, ".grs")) continue;
        uint8_t *p = viv_read(&lv, &lv.entries[i]);
        if (p) grs[ngrs++] = (EaglScriptFile){ strdup(lv.entries[i].name), p, lv.entries[i].size };
    }
    g_ngrs = ngrs;
    uint32_t npc_max = 0;
    lfc_get(lfc, le->size, "maxSoldiersInExistanceAtOnce", &npc_max);
    /* the particle definitions (PARTICLE objects) and their textures, while level.viv is open */
    mem_log("before particles");
    g_parts = eagl_parts_init(lfc, le->size, NULL, NULL, part_tex, &lv);
#ifdef GERA_LOG
    eagl_parts_set_watch_log(g_parts, part_watch_log); /* (logging: eagl_parts_watch) */
#endif
    pt_cells_make(g_parts); /* (the trim's polygons, before any job reads them) */
    pj_init();
    skw_init();                            /* (once) the soldiers' skin worker (skinjob.h) */
    eagl_parts_set_qcap(g_parts, PJ_QCAP); /* part_batch draws at most that many: the rest is not made */
    eagl_parts_set_pregen(g_parts, pj_pregen, NULL);
    water_load(&lv, c); /* the stencil water's noise frames, the grid's reset */
    mem_log("after particles");
    LOG("particles: %d definitions\n", eagl_parts_ndefs(g_parts));
    EaglScriptLevel slv = { (int)npc_max, grs, ngrs, g_parts };
    /* characters (soldiers, the viewmodel): types, meshes, textures and animations while level.viv is open */
    { /* StaticScreen's "Loading" draws with COMMONDATA's ObjectivesFont */
        const char *of = eagl_chars_common_str(lfc, le->size, "ObjectivesFont");
        snprintf(g_obj_font_path, sizeof(g_obj_font_path), "%s", of ? of : "");
        /* (COMMONDATA gives the file's name, "objFont.xfn"; the HUD's font loader adds ".xfn" as FONT's ctor does) */
        size_t n = strlen(g_obj_font_path);
        if (n > 4 && !strcasecmp(g_obj_font_path + n - 4, ".xfn")) g_obj_font_path[n - 4] = 0;
    }
    mem_log("before characters");
    /* the impacts' material table */
    eagl_chars_set_materials(g_shared_cdb.file, g_shared_cdb.size);
    /* (the anim.bnk read above, alive in g_objw; copied, not read again) */
    eagl_chars_set_bank_bytes(bnk, bs);
    eagl_chars_init(&lv, lfc, le->size, &g_bpd, ANIMBANK, LOGCB(char_log));
    lt_mark("eagl_chars_init");
    eagl_chars_set_loco(&g_loco); /* the soldiers' move action (eagl_move.c) */
    eagl_chars_set_nav(&g_nav);   /* their path finder (eagl_path.c) */
    eagl_chars_set_ground(npc_ground);
    /* the NPC guns' meshes (the ENEMYWEAPON Mesh of each definition, then the pickups' and the shells'), from level.viv
     * + symbols.rtc */
    {
        EaglCpt *w = &g_cpt[g_ncpt];
        eagl_cpt_init(w);
        g_nwmesh = eagl_chars_gun_mesh_count();
        g_wmesh = calloc((size_t)g_nwmesh + 1, sizeof(*g_wmesh));
        int nok = 0;
#ifdef THIRDPERSON_EXPERIMENT
        /* the MP avatar's gun models come from its map's archive, the multiplayer map DATA/2/2_46 (eagl_avatar.inc
         * AV_MAP): the <gun>MP.msh models in its level.viv, completed by its symbols.rtc (their textures are the
         * campaign guns' images of the same names, already in this level's packs) */
        Viv mpv;
        memset(&mpv, 0, sizeof(mpv));
        uint8_t *mprtc = NULL;
        uint32_t mprs = 0;
        int mpok = 0;
        {
            char vp[200], rp[200];
            if (eagl_chars_avatar_mp_archive(vp, sizeof(vp), rp, sizeof(rp)) && !viv_open(&mpv, vp)) {
                FILE *f = fopen(rp, "rb");
                if (f) {
                    setvbuf(f, NULL, _IONBF, 0); /* whole file in one read, not 1 KB at a time; the same bytes */
                    fseek(f, 0, SEEK_END);
                    mprs = (uint32_t)ftell(f);
                    fseek(f, 0, SEEK_SET);
                    mprtc = malloc(mprs ? mprs : 1);
                    mpok = mprtc && fread(mprtc, 1, mprs, f) == mprs;
                    fclose(f);
                }
                if (!mpok) LOG("avatar gun models: %s unreadable\n", rp);
            }
        }
#endif
        for (int i = 0; i < g_nwmesh; i++) {
            const char *m = eagl_chars_gun_mesh(i);
            if (!m || !*m) continue;
#ifdef THIRDPERSON_EXPERIMENT
            int mp = eagl_chars_gun_mesh_mp(i);
            if (mp && !mpok) continue;
            const Viv *mv = mp ? &mpv : &lv;
            const uint8_t *mr = mp ? mprtc : rtc;
            uint32_t mrs = mp ? mprs : rs;
#else
            const Viv *mv = &lv;
            const uint8_t *mr = rtc;
            uint32_t mrs = rs;
#endif
            int rc = eagl_objects_add_mesh(w, mv, m, mr, mrs, &g_wmesh[i].first, &g_wmesh[i].count);
            if (rc) {
                LOG("npc gun mesh %s: error %d\n", m, rc);
                continue;
            }
            nok++;
            float bn[3] = { INFINITY, INFINITY, INFINITY }, bx[3] = { -INFINITY, -INFINITY, -INFINITY };
            for (uint32_t q = 0; q < g_wmesh[i].count; q++) { /* the model's box (its LOD boxes) */
                const EaglCptMesh *me = &w->meshes[g_wmesh[i].first + q];
                for (uint32_t v = 0; v < me->count; v++)
                    for (int a = 0; a < 3; a++) {
                        float x = me->pos[3 * v + a];
                        if (x < bn[a]) bn[a] = x;
                        if (x > bx[a]) bx[a] = x;
                    }
            }
            /* the union of the model slots' __Model boxes (+0x6c / +0x7c); the vertices only without one */
            float mb[3], xb[3];
            if (eagl_objects_msh_box(mv, m, mr, mrs, mb, xb) && mb[0] <= xb[0]) {
                LOG("npc gun %s: model box (%.3f %.3f %.3f)-(%.3f %.3f %.3f), vertices (%.3f %.3f %.3f)-(%.3f %.3f %.3f)\n",
                    m, mb[0], mb[1], mb[2], xb[0], xb[1], xb[2], bn[0], bn[1], bn[2], bx[0], bx[1], bx[2]);
                eagl_chars_set_gun_bounds(i, mb, xb);
            } else if (bn[0] <= bx[0])
                eagl_chars_set_gun_bounds(i, bn, bx);
        }
        LOG("npc gun meshes: %d of %d definitions, %u meshes\n", nok, g_nwmesh, (unsigned)w->nmesh);
#ifdef THIRDPERSON_EXPERIMENT
        free(mprtc);
        viv_close(&mpv);
#endif
        /* the bullets' fly-by distortion's model ("BulletDistortion", its translucent slot only) */
        distort_reset();
        g_dst_count = 0;
        if (!eagl_objects_add_mesh_slot(w, &lv, "BulletDistortion.msh", 1, rtc, rs, &g_dst_first, &g_dst_count) &&
            g_dst_count) {
            for (int a = 0; a < 3; a++) {
                g_dst_bmin[a] = INFINITY;
                g_dst_bmax[a] = -INFINITY;
            }
            for (uint32_t q = 0; q < g_dst_count; q++) {
                const EaglCptMesh *me = &w->meshes[g_dst_first + q];
                for (uint32_t v = 0; v < me->count; v++)
                    for (int a = 0; a < 3; a++) {
                        float x = me->pos[3 * v + a];
                        if (x < g_dst_bmin[a]) g_dst_bmin[a] = x;
                        if (x > g_dst_bmax[a]) g_dst_bmax[a] = x;
                    }
            }
            eagl_chars_set_distortion(distort_spawn, NULL);
            LOG("bullet distortion: %u meshes (%s), box %.2f %.2f %.2f .. %.2f %.2f %.2f\n", (unsigned)g_dst_count,
                w->meshes[g_dst_first].family, g_dst_bmin[0], g_dst_bmin[1], g_dst_bmin[2], g_dst_bmax[0],
                g_dst_bmax[1], g_dst_bmax[2]);
        } else {
            g_dst_count = 0;
            eagl_chars_set_distortion(NULL, NULL);
            LOG("bullet distortion: no BulletDistortion.msh\n");
        }
        /* the mesh particles' models (the definition's Mesh through, both slots of the static
         * mesh; the bounds read the first slot's __Model +0x98) */
        {
            EaglMParts *mp = eagl_parts_mesh(g_parts);
            free(g_mpm);
            g_nmpm = eagl_mparts_ndefs(mp);
            g_mpm = calloc((size_t)g_nmpm + 1, sizeof(*g_mpm));
            for (int i = 0; i < g_nmpm && g_mpm; i++) {
                const char *mn = eagl_mparts_def_mesh(mp, i);
                if (eagl_mparts_def_model(mp, i) == -2) {
                    LOG("mesh particles %08x: shadowed by a PARTICLE of its CRC\n",
                        (unsigned)eagl_mparts_def_type(mp, i));
                    continue;
                }
                g_mpm[i].first = w->nmesh;
                for (int sl = 0; sl < 2; sl++) {
                    uint32_t f0 = 0, n0 = 0;
                    int rc = eagl_objects_add_mesh_slot(w, &lv, mn, sl, rtc, rs, &f0, &n0);
                    if (rc < 0) {
                        LOG("mesh particles %08x: mesh %s slot %d: error %d\n", (unsigned)eagl_mparts_def_type(mp, i),
                            mn, sl, rc);
                        break;
                    }
                }
                g_mpm[i].count = w->nmesh - g_mpm[i].first;
                float rad = eagl_objects_msh_radius(&lv, mn, rtc, rs);
                eagl_mparts_set_model(mp, i, rad, g_mpm[i].count ? i : -1);
                LOG("mesh particles %08x: %s, %u meshes, radius %.4f\n", (unsigned)eagl_mparts_def_type(mp, i), mn,
                    (unsigned)g_mpm[i].count, rad);
            }
            if (g_nmpm) LOG("mesh particles: %d definitions, a pool of %d systems\n", g_nmpm, eagl_mparts_pool(mp));
        }
        if (w->nmesh) g_wpnci = (int)g_ncpt++;
    }
    mem_log("after characters");
    sky_load(&lv, lfc, le->size, rtc, rs);
    lt_mark("sky");
    { /* the decal manager (at level load): the DECAL definitions and their textures */
        eagl_decals_init(lfc, le->size, NULL, NULL);
        int nt = eagl_decals_ntypes(), nok = 0;
        free(g_dtex);
        g_dtex = calloc(nt ? nt : 1, sizeof(GLuint));
        for (int t = 0; t < nt && g_dtex; t++) {
            const char *tn = eagl_decals_texture(t);
            /* the .xsh's first image, clamped, MMM_LINEAR */
            g_dtex[t] = tn ? (GLuint)(uintptr_t)part_tex(&lv, tn) : 0;
            if (g_dtex[t])
                nok++;
            else
                LOG("WARNING: Cannot find decal texture \"%s\".\n", tn ? tn : "");
        }
        LOG("decals: %d DECAL definitions, %d textures\n", nt, nok);
    }
    /* the tracers' textures: LEVELSPECIFICDATA's BulletTracer (address modes 3) and the guns'
     * ENEMYWEAPON TracerTexture; one that does not load leaves the gun on the default
     */
    {
        int nok = 0;
        for (g_ntrtex = 0; g_ntrtex < 65; g_ntrtex++) {
            const char *tn = eagl_chars_tracer_texture(g_ntrtex);
            if (!tn) break;
            g_trtex[g_ntrtex] = tn[0] ? (GLuint)(uintptr_t)part_tex(&lv, tn) : 0;
            nok += g_trtex[g_ntrtex] != 0;
        }
        LOG("tracers: %d textures (BulletTracer %s)\n", nok, g_trtex[0] ? "loaded" : "missing");
    }
    { /* the eye powers' overlay texture (COMMONDATA's EyeFlickerSprite, its address modes wrap) */
        const char *es = eagl_chars_common_str(lfc, le->size, "EyeFlickerSprite");
        g_eyetex = es && es[0] ? (GLuint)(uintptr_t)part_tex(&lv, es) : 0;
        if (g_eyetex) {
            glBindTexture(GL_TEXTURE_2D, g_eyetex);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
            glBindTexture(GL_TEXTURE_2D, 0);
        }
        LOG("eye: overlay texture %s %s\n", es ? es : "(none)", g_eyetex ? "loaded" : "missing");
    }
    /* the shadows' projector ("shadow.xsh" default;: each PROJECTOR's TextureName TAR, clamped; the
     * shadow's) and game.cfg's disable_shadows */
    {
        g_prtex = 0;
        if (eagl_projector_def(lfc, le->size, "npcshadow", &g_prdef) && g_prdef.texture[0])
            g_prtex = (GLuint)(uintptr_t)part_tex(&lv, g_prdef.texture);
        eagl_chars_shadow_def(&g_prdef);
        char v[16];
        g_sh_disable =
            cfg_get(level_section(), "disable_shadows", v, sizeof v) && (!strcasecmp(v, "true") || !strcmp(v, "1"));
        LOG("shadows: npcshadow %s (texture %s %s, Type %d, %.2f x %.2f, near %.2f far %.2f)%s\n",
            g_prdef.ok ? "found" : "MISSING", g_prdef.texture, g_prtex ? "loaded" : "missing", g_prdef.type,
            g_prdef.width, g_prdef.height, g_prdef.near_, g_prdef.far_, g_sh_disable ? "; disabled by game.cfg" : "");
    }
    lt_mark("decals, tracers, eye, shadows");
    free(lfc);
    free(rtc);
    g_script = eagl_script_init(&g_bpd, g_objw, &slv, LOGCB(script_log));
    lt_mark("eagl_script_init");
    eagl_script_set_ckpt_hook(g_script, ck_request, NULL);   /* SavePoint (eagl_ckpt.h) */
    eagl_script_set_eye_hook(g_script, eye_mult_hook, NULL); /* EyeEffectTrigger -> eye +0x1c */
    /* the turrets: after the perception's level reset (eagl_chars_init) */
    veh_level();
    eagl_path_set_zones(path_zones, NULL);        /* the resident compartments' zones */
    eagl_move_set_obstacles(move_obstacle, NULL); /* the AIObstacleAvoid objects */
    squads_level();
    vai_level();
    /* the level's audio: the alias table, Scr.abk + L1.abk, the streams and the music; the
     * script plays through it and the sound layer shares the script's random generator */
    snd_set_rand(eagl_script_rand, g_script);
    eagl_chars_set_rand(eagl_script_rand, g_script);
    eagl_cshake_set_rand(eagl_script_rand, g_script); /* phases */
    eagl_cshake_reset();
    eagl_decals_set_rand(eagl_script_rand, g_script); /* the game's generator */
    eagl_chars_set_decal_hook(eagl_decals_add);
    eagl_script_set_skybox_hook(g_script, sky_index, NULL);
    { /* FogParams: viewport 0's CFog record and camera 0's far clip */
        static const EaglFogHost fh = { NULL, fh_get, fh_set, fh_clip };
        eagl_script_set_fog_host(g_script, &fh);
    }
    { /* AnimatedCameraMech's camera side */
        static const EaglCamHost ch = { NULL, cut_attach, cut_detach, cut_lock };
        eagl_script_set_cam_host(g_script, &ch);
    }
    { /* eBinding_AnimatedMech's CAnimObjects (BasicAnimatedObject: 1_40's commando ropes) */
        static const EaglAnimObjHost aoh = { NULL, ao_create, ao_destroy };
        eagl_script_set_animobj_host(g_script, &aoh);
    }
    { /* ProjectileGenerator_MachineGun's weapon (1_3's VSMech projectors) */
        static const EaglPgenHost pgh = { NULL, weapon_tuning, pg_flash, pg_shot };
        eagl_script_set_pgen_host(g_script, &pgh);
    }
    eagl_chars_set_particles(g_parts);
    eagl_parts_set_mesh_draw(g_parts, mpart_draw, NULL); /* bucket 0xd: the mesh particles' models */
    eagl_chars_set_screen_fade(scr_fade);
    /* LightFlashTuning templates, the DynamicLights */
    g_lights = eagl_lights_init(&g_bpd);
    eagl_chars_set_lights(g_lights);
    eagl_script_set_user_hook(g_script, light_user, NULL);
    LOG("lights: %d DynamicLights active at the start\n", eagl_lights_active(g_lights));
    eagl_chars_set_audio(snd_play, snd_stop, snd_set_pos, snd_playing);
    eagl_chars_set_audio_stop_queued(snd_stop_queued);
    lt_mark("level set-up before the audio");
    if (snd_level_load(SOUNDDIR, 1)) LOG("audio: no %saudio.ubr\n", SOUNDDIR);
    lt_mark("snd_level_load");
    /* (the new music held under the intro movie) */
    if (g_intro.on) snd_pause_all(1);
    static const EaglAudio au = {
        snd_play,          snd_stop,          snd_playing,   snd_bank_load_async, snd_music_event, snd_music_intensity,
        snd_music_latency, snd_music_fade,    snd_amb_track, snd_amb_volume,      snd_amb_pos,     snd_mix_set,
        script_play_ev,    script_play_owned, snd_owner_pos, snd_owner_gone
    };
    /* the NPC voices (the speech manager), the subtitles of the script sound events */
    static const EaglCharVoice vo = { snd_speech_say,  snd_speech_scripted,     snd_play_owned,    snd_owner_pos,
                                      snd_owner_gone,  snd_speech_speaker_gone, snd_speech_handle, snd_lip,
                                      snd_speech_class };
    eagl_chars_set_voice(&vo);
    eagl_chars_set_callout(eagl_script_plt_callout, eagl_script_plt_spent, g_script); /* CallOutPlayerLocation */
    snd_set_subtitle_hook(eagl_hud_subtitle);
    snd_speech_set_log(LOGCB(speech_log));
    eagl_script_set_audio(g_script, &au);
    { /* the BasicPowerups' pickups and the pickups' messages back to them (eagl_char.c) */
        EaglPickupHost ph = { pk_spawn, pk_remove, NULL, pk_clear };
        eagl_script_set_pickups(g_script, &ph);
        eagl_chars_set_pickup_hook(pk_msg, NULL);
    }
    /* the AI's perception (eagl_percept.c): its sight ray, the soldiers' encounters and the encounters' start */
    eagl_chars_set_sight(npc_sight, NULL);
    eagl_chars_set_sight_skip(npc_sight_skip, NULL);
    eagl_chars_set_world_ray(bullet_ray, NULL);
    eagl_chars_set_world_ray_mat(bullet_ray_mat);
    eagl_chars_set_world_ray_skip(world_ray_skip);
    eagl_chars_set_thrown_world(thrown_world_ray, thrown_part_frame);
    eagl_chars_set_object_hooks(obj_bullet, obj_explosion, NULL);
    eagl_chars_set_object_queries(obj_pos_q, obj_ghost_q); /* KillsOnImpact's position, the CharacterProxy boxes */
    eagl_chars_set_object_credit(obj_credit_q);            /* KillsOnImpact's [2] (the button's user) */
    {
        EaglMechHost mh = { NULL, mech_explode, impact_particles };
        eagl_script_set_mech_host(g_script, &mh);
    }
    eagl_chars_set_alias_query(snd_has_alias);
    eagl_chars_set_audio_scaled(snd_play_scaled);      /* (the movement sounds) */
    eagl_chars_set_audio_fixed(snd_play_fixed);        /* requests (a bullet on a soldier) */
    eagl_chars_set_mix(snd_mix_set, snd_mix_clear);    /* Viper_Hit_Mix */
    player_material_sound = eagl_chars_material_sound; /* for the player's */
    eagl_chars_set_areas(area_ray, area_hit, NULL);
    eagl_chars_set_npc_encounter(npc_encounter, NULL);
    eagl_chars_set_encounter_team_fn(npc_encounter_team, NULL);
    eagl_chars_set_threat_point(npc_threat_point, NULL);
    eagl_chars_set_cmd_point(npc_cmd_point, NULL);
    eagl_chars_set_npc_squad(npc_squad, NULL);
    eagl_script_set_enc_hook(g_script, enc_started, NULL);
    eagl_script_set_ck_child_hook(g_script, ck_child_made, NULL);
    eagl_script_set_health_hook(g_script, sq_health, sq_living, NULL);
    /* the death traps: the script's zones and triggers reach the characters, and
     * Action_UseInteractiveObject reaches the script's schedulers */
    {
        EaglTrapHost th = { NULL,
                            trap_npc,
                            trap_npc_cancel,
                            trap_on_net,
                            trap_npc_shape,
                            trap_player_shape,
                            trap_npc_direct,
                            trap_player_direct,
                            trap_npc_vaporize,
                            trap_player_vaporize,
                            trap_player_mounted,
                            trap_player_avatar,
                            trap_player_death_camera,
                            trap_objects_in_box,
                            trap_object_direct };
        eagl_script_set_trap_host(g_script, &th);
        EaglCharsUio uh = { g_script, uio_weight, uio_claim, uio_use, uio_anim, uio_alias };
        eagl_chars_set_uio(&uh);
    }
    { /* NPC gags: MSGID_StartScriptedGag reaches the soldiers' CGagState; the soldiers report back */
        EaglNpcGagHost ng = {
            NULL, ng_anim, ng_run_to, ng_vanish, ng_flag, ng_end, ng_start, ng_pos, ng_line, ng_sound
        };
        eagl_script_set_npc_gags(g_script, &ng);
        /* MarkForDestroy ->: MSGID_IDied to the spawner */
        eagl_chars_set_destroy_hook(npc_destroyed, NULL);
        EaglCharGagHooks gh = { NULL, gh_start, gh_stop, gh_event, gh_user };
        eagl_chars_set_gag_hooks(&gh);
    }
    {
        EaglPlayerHost ph = { NULL,    pl_weapon_visible, pl_tutorial, pl_control_type, pl_invert,      pl_camera_shake,
                              pl_warp, pl_ladder,         pl_root,     pl_invincible,   pl_screen_flash };
        eagl_script_set_player(g_script, &ph);
        /* the eye powers' sounds, mixes and the hack's switches */
        void eye_host_setup(void);
        eye_host_setup();
        EaglMovieHost mh = { NULL, mv_fade, mv_play, cfg_secs("outro_movie_fade_tomovie_time", 0.7f) };
        eagl_script_set_movies(g_script, &mh);
    }
    mem_log("before the HUD");
    hud_level(&lv);
    ui_level();
    stats_level();
    mem_log("after the HUD");
    viv_close(&lv);
    g_dynver = eagl_objects_dyncoll_version(g_objw) - 1;
    g_ho_ok = 0;
    script_log_flush();
}

/* One slot's textures, shaders and GPU buffers (a streamed compartment when it is built, the placed objects and
 * the NPC guns at the level load). */
/* The textures a mesh binds, by the build's conditions: [0] base, [1] lightmap (the second texture's alpha addressed by
 * the second UV set; Texture2Lightmap: the third texture, third set), [2] environment map (stage 1), [3] second base
 * (Texture2 / Texture2Lightmap / Falloff_Texture2). NULL: none. */
static void mesh_tex_names(const EaglCptMesh *me, const char *n[4]) {
    n[0] = n[1] = n[2] = n[3] = NULL;
    if (me->texture[0] && me->uv) n[0] = me->texture;
    int two = !strcmp(me->family, "Texture2Lightmap");
    if (strstr(me->family, "Lightmap") && me->uv2 && me->ntextures >= 2 && !(two && (me->ntextures < 3 || !me->uv3)))
        n[1] = me->textures[two ? 2 : 1];
    if ((!strcmp(me->family, "Texture1Envmap") || !strcmp(me->family, "Msh_Texture1Envmap")) && me->uv &&
        me->ntextures >= 2)
        n[2] = me->textures[1];
    int twofam = !strcmp(me->family, "Texture2") || !strcmp(me->family, "Msh_Texture2") || two ||
                 !strcmp(me->family, "Falloff_Texture2");
    if (twofam && me->uv2 && me->ntextures >= 2) n[3] = me->textures[1];
}

/* A slot's vertex / index arrays as uploaded (no GL: the reader thread makes them for a streamed compartment). */
typedef struct {
    float *pos, *uv, *uv2, *uv3, *nrm, *envp;
    uint8_t *col;
    uint16_t *idx;
    uint32_t nv, ni, *vofs, *iofs;
    /* jidx / jofs / nj: cptjoin.h (nj 0: none) */
    uint16_t *jidx;
    uint32_t nj, *jofs;
} CptArrays;
static void cpt_arrays(const EaglCpt *c, CptArrays *a) {
    uint32_t nv = 0, ni = 0;
    a->vofs = malloc((c->nmesh + 1) * sizeof(uint32_t));
    a->iofs = malloc((c->nmesh + 1) * sizeof(uint32_t));
    for (uint32_t m = 0; m < c->nmesh; m++) {
        a->vofs[m] = nv;
        a->iofs[m] = ni;
        nv += c->meshes[m].count;
        ni += c->meshes[m].nindices;
    }
    a->nv = nv;
    a->ni = ni;
    a->pos = malloc(nv * 12 + 4);
    a->uv = calloc(nv + 1, 8);
    a->uv2 = calloc(nv + 1, 8);
    a->uv3 = calloc(nv + 1, 8);
    a->nrm = malloc(nv * 12 + 4);
    a->envp = malloc(nv * 12 + 4); /* env-map view-vector position: the vertex itself unless the mesh has its own */
    a->col = malloc(nv * 4 + 4);
    a->idx = malloc(ni * 2 + 2);
    for (uint32_t m = 0; m < c->nmesh; m++) {
        const EaglCptMesh *me = &c->meshes[m];
        memcpy(a->pos + a->vofs[m] * 3, me->pos, me->count * 12);
        memcpy(a->envp + a->vofs[m] * 3, me->envpos ? me->envpos : me->pos, me->count * 12);
        if (me->uv) memcpy(a->uv + a->vofs[m] * 2, me->uv, me->count * 8);
        if (me->uv2) memcpy(a->uv2 + a->vofs[m] * 2, me->uv2, me->count * 8);
        if (me->uv3) memcpy(a->uv3 + a->vofs[m] * 2, me->uv3, me->count * 8);
        memcpy(a->col + a->vofs[m] * 4, me->rgba, me->count * 4);
        for (uint32_t i = 0; i < me->count; i++) eagl_unpack_normal(me->normal[i], a->nrm + (a->vofs[m] + i) * 3);
        memcpy(a->idx + a->iofs[m], me->indices, me->nindices * 2);
    }
    /* the joined index list (cptjoin.h); none when the arrays fail or an index would exceed 0xfffe */
    a->jidx = NULL;
    a->jofs = NULL;
    a->nj = 0;
    uint32_t *nid = malloc((c->nmesh + 1) * sizeof(uint32_t));
    const uint16_t **ip = malloc((c->nmesh + 1) * sizeof(*ip));
    if (nid && ip) {
        for (uint32_t m = 0; m < c->nmesh; m++) {
            nid[m] = c->meshes[m].nindices;
            ip[m] = c->meshes[m].indices;
        }
        uint32_t cap = cj_bound(c->nmesh, nid);
        a->jidx = malloc((size_t)cap * 2 + 2);
        a->jofs = malloc((c->nmesh + 1) * sizeof(uint32_t));
        if (a->jidx && a->jofs)
            a->nj = cj_build(c->nmesh, a->vofs, (const uint16_t *const *)ip, nid, a->jidx, cap, a->jofs);
        if (!a->nj) {
            free(a->jidx);
            free(a->jofs);
            a->jidx = NULL;
            a->jofs = NULL;
        }
    }
    free(nid);
    free(ip);
}
static void cpt_arrays_free(CptArrays *a) {
    free(a->pos);
    free(a->envp);
    free(a->uv);
    free(a->uv2);
    free(a->uv3);
    free(a->nrm);
    free(a->col);
    free(a->idx);
    free(a->vofs);
    free(a->iofs);
    free(a->jidx);
    free(a->jofs);
    memset(a, 0, sizeof(*a));
}

/* What a mesh's draw can drop and still give the same image (GPU cost only), from the programs' own alpha: a =
 * vertex alpha x stage-0 alpha (Texture1 / Lightmap / Envmap / Texture2 programs, lit or not), stage-0 alpha
 * (Texture2Lightmap), vertex alpha (Color); the vertex alphas are static, and tex_min_alpha bounds every sample of the
 * texture. The other kinds (falloff, glow, refraction) keep both.
 * - MF_NOTEST: the alpha test is off, or the smallest alpha passes it with 2 / 255 to spare: the no-discard twin.
 * - MF_OPAQUE: an SRCALPHA / INVSRCALPHA blend whose alpha is exactly 1 everywhere: the blend is a copy (rgb x 1 +
 *   dest x 0, alpha 1 x 1 + dest x 0), so the draw goes without it. 1_3: 53% of the level's triangles (their
 * GeoPrimState is TM_ALPHA, ABM_BLEND, alpha test 240 on fully opaque textures); 69% over the campaign
 * (tools/atestsurvey.py). */
enum { MF_NOTEST = 1, MF_OPAQUE = 2, MF_NOOP = 4 }; /* MF_NOOP: test_is_noop, below */
/* An alpha test at reference 0 ("alpha > 0") on a draw whose failing fragments would change nothing
 * anyway: it fails only where the fragment's alpha is 0, and a SRCALPHA / INVSRCALPHA or SRCALPHA / ONE add blend of an
 * alpha-0 fragment leaves the colour and the destination alpha exactly as they were (src x 0 + dst x 1, the same
 * factors for alpha); with no depth write and no stencil mark (.msh flag 4) nothing else sees the fragment. The
 * constant-alpha modes (the fragment's alpha replaced after the test) and the glow / refraction meshes (flags 1 / 2:
 * other passes and states) keep the test. The Hong Kong sky's eight fade layers (1_30_Skybox.msh slot 1 meshes 1-8). */
enum { g_noop_on = 1 };
static uint32_t g_noop_total; /* draws that went without the test through MF_NOOP */
#define MF_ND(f) ((f) & MF_NOTEST || ((f) & MF_NOOP && g_noop_on)) /* the no-discard twin draws it */
static int test_is_noop(const EaglCptMesh *me) {
    return me->st.aref == 0 && me->st.blend && !me->st.const_alpha && !me->st.zwrite && !(me->mshflags & 7) &&
           me->st.src == 0x302 && (me->st.dst == 0x303 || me->st.dst == 1) && me->st.eq == 0x8006;
}
static uint8_t mesh_fast(const EaglCptMesh *me, int kind, GLuint t0) {
    int tv = kind == K_PLAIN || kind == K_LM || kind == K_ENV || kind == K_TWO;
    if (!tv && kind != K_TWOLM && kind != K_COLOR) return 0;
    int ta = 255, va = 255;
    if (kind != K_COLOR) {
        ta = t0 ? tex_min_alpha(t0) : -1;
        if (ta < 0) return 0;
    }
    if (kind != K_TWOLM)
        for (uint32_t i = 0; i < me->count; i++)
            if (me->rgba[i * 4 + 3] < va) va = me->rgba[i * 4 + 3];
    int ia = ta * va; /* the smallest fragment alpha x 255^2 */
    uint8_t f = 0;
    if (!me->st.atest || ia >= (me->st.aref + 2) * 255) f |= MF_NOTEST;
    if (!(f & MF_NOTEST) && me->st.atest && test_is_noop(me)) f |= MF_NOOP;
    if ((f & MF_NOTEST) && me->st.blend && me->st.src == 0x302 && me->st.dst == 0x303 && me->st.eq == 0x8006 &&
        !me->st.const_alpha && ia == 255 * 255)
        f |= MF_OPAQUE;
    return f;
}
static unsigned g_mf_n[3]; /* meshes built: MF_NOTEST, MF_OPAQUE, all (load log) */

/* One slot's textures, shaders and GPU buffers (a streamed compartment when it is built, the placed objects and
 * the NPC guns at the level load). `pre`: the arrays the reader thread made (consumed), or NULL. */
/* mip: stages whose texture has mips, by TAR mode */
typedef struct {
    uint32_t textured, missing, lit, lm_missing, env, env_missing, two_missing, nkind[K_NKIND], mip[3];
} BuildStats;
/* the placed-object meshes drawn on the GPU from their bone-local vertices with mvp x their part's matrix
 * (eagl_objects_set_gpu); NULL / 0: re-posed on the CPU and uploaded. g_objgpu_off: (A/B) none. */
static uint8_t *g_objgpu;
static int g_objgpu_off;
/* a rewritable placed-object mesh the GPU can pose: drawn only by the main pass (not translucent: slot 1; not
 * refraction / glow: mshflags 1 / 2, whose per-frame boxes read its CPU vertices: trans_build, refr_build, glow_build),
 * and its program reads the position only in VS_POS (not the env / falloff kinds, not the compartment lights) */
static int obj_gpu_ok(uint32_t ci, uint32_t m) {
    const EaglCptMesh *me = &g_cpt[ci].meshes[m];
    if (me->slot != 0 || (me->mshflags & 3)) return 0;
    if (g_mlidx && g_mlidx[ci]) return 0;
    int k = g_meshkind[ci][m];
    return k == K_PLAIN || k == K_LM || k == K_TWO || k == K_TWOLM || k == K_COLOR || (k == K_ENV && g_envw_ok);
}
/* (the shadows, below) */
static void shadows_cpt_build(uint32_t ci);
static void shadows_cpt_free(uint32_t ci);
/* jn[m] for a streamed compartment (CptGpu): 1 when mesh m + 1 gives cpt_draw_mesh exactly mesh m's draw
 * state in everything fixed at the build: its program (kind, the lightmap's half-precision switch is global), textures
 * and their address / mip modes, GeoPrimState, the build's fast flags, the constants (ps, vs, fog, refraction), its
 * model (obj) and the flags; the texture matrices (the material animations write some in place) and the lights (variant
 * 4, set by the visibility walk each frame) are compared when drawn (cpt_join_texm, cpt_join_lights). Meshes with fewer
 * than 3 indices, and the refraction kinds (their screen stage), never join. Called after the textures and kinds. */
static uint8_t *cpt_join_flags(uint32_t ci) {
    const EaglCpt *c = &g_cpt[ci];
    uint8_t *jn = calloc(c->nmesh + 1, 1);
    if (!jn) return NULL;
    for (uint32_t m = 0; m + 1 < c->nmesh; m++) {
        const EaglCptMesh *a = &c->meshes[m], *b = &c->meshes[m + 1];
        int ka = g_meshkind[ci][m];
        if (a->nindices < 3 || b->nindices < 3) continue;
        if (ka != g_meshkind[ci][m + 1] || ka == K_RTEX1 || ka == K_RLM || ka == K_RFALL) continue;
        if (g_meshtex[ci][m] != g_meshtex[ci][m + 1] || g_meshlm[ci][m] != g_meshlm[ci][m + 1] ||
            g_meshenv[ci][m] != g_meshenv[ci][m + 1] || g_mesh2nd[ci][m] != g_mesh2nd[ci][m + 1])
            continue;
        if ((g_meshfast && g_meshfast[ci] ? g_meshfast[ci][m] != g_meshfast[ci][m + 1] : 0)) continue;
        if (memcmp(a->clamp, b->clamp, sizeof a->clamp) || memcmp(a->mip, b->mip, sizeof a->mip)) continue;
        if (a->st.blend != b->st.blend || a->st.atest != b->st.atest || a->st.aref != b->st.aref ||
            a->st.zwrite != b->st.zwrite || a->st.cull != b->st.cull || a->st.const_alpha != b->st.const_alpha ||
            a->st.src != b->st.src || a->st.dst != b->st.dst || a->st.eq != b->st.eq || a->st.colour != b->st.colour)
            continue;
        if (memcmp(a->ps, b->ps, sizeof a->ps) || memcmp(a->vs, b->vs, sizeof a->vs) ||
            memcmp(a->rfr, b->rfr, sizeof a->rfr) || memcmp(&a->fog_c, &b->fog_c, sizeof a->fog_c) ||
            memcmp(&a->fog_k, &b->fog_k, sizeof a->fog_k))
            continue;
        if (a->obj != b->obj || a->mshflags != b->mshflags || a->slot != b->slot) continue;
        jn[m] = 1;
    }
    return jn;
}
/* the texture matrices' uniform values (rows 0, 1, 3 of each; identity for none), as cpt_draw_mesh uploads them */
static inline void mesh_tt(const EaglCptMesh *me, float tt[12]) {
    static const float T0[12] = { 1, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 1 };
    memcpy(tt, T0, sizeof T0);
    const float *a = me->texm[0], *b = me->texm[1];
    if (a) {
        tt[0] = a[0];
        tt[1] = a[1];
        tt[2] = a[4];
        tt[3] = a[5];
        tt[4] = a[12];
        tt[5] = a[13];
    }
    if (b) {
        tt[8] = b[0];
        tt[9] = b[1];
        tt[10] = b[4];
        tt[11] = b[5];
        tt[6] = b[12];
        tt[7] = b[13];
    }
}
/* the run's next mesh e has mesh e - 1's texture-matrix values now (each mesh points at its own matrices in its
 * object's data, mostly equal; the material animations write some of them every frame, so they are compared when drawn)
 */
static inline int cpt_join_texm(uint32_t ci, uint32_t e) {
    float x[12], y[12];
    mesh_tt(&g_cpt[ci].meshes[e - 1], x);
    mesh_tt(&g_cpt[ci].meshes[e], y);
    return !memcmp(x, y, sizeof x);
}
/* the run's next mesh e has the variant-4 lights of mesh e - 1 (both none, or the same records of the same compartment)
 */
static inline int cpt_join_lights(uint32_t ci, uint32_t e) {
    if (!g_mlidx || !g_mlidx[ci]) return 1;
    return !memcmp(g_mlidx[ci][e - 1], g_mlidx[ci][e], sizeof(int8_t[4]));
}
static int g_join_on = 1;
static uint32_t g_join_total; /* (the pause test) meshes drawn in a joined run beyond each run's first */
static void cpt_gpu_build(uint32_t ci, BuildStats *bs, CptArrays *pre) {
    const EaglCpt *c = &g_cpt[ci];
#ifdef GERA_PROF
    uint64_t pf0 = sceKernelGetProcessTimeWide(); /* (streaming: the build's parts, the streamed slots only) */
    g_spf_build = ci < g_nchunk;
#endif
    g_meshtex[ci] = calloc(c->nmesh + 1, sizeof(GLuint));
    g_meshlm[ci] = calloc(c->nmesh + 1, sizeof(GLuint));
    g_meshenv[ci] = calloc(c->nmesh + 1, sizeof(GLuint));
    g_mesh2nd[ci] = calloc(c->nmesh + 1, sizeof(GLuint));
    g_meshkind[ci] = calloc(c->nmesh + 1, 1);
    g_meshfast[ci] = calloc(c->nmesh + 1, 1);
    /* (eagl_tex.c: the transfers waited for once, after the loop) */
    {
        extern int tex_in_build;
        tex_in_build = 1;
    }
    if (ci < g_nchunk && g_mlidx) { /* variant 4: the leaf records' (model, group) -> mesh */
        uint32_t nobj = 0, ng = 0;
        for (uint32_t m = 0; m < c->nmesh; m++) {
            if (c->meshes[m].obj + 1u > nobj) nobj = c->meshes[m].obj + 1u;
            if (c->meshes[m].rmk + 1u > ng) ng = c->meshes[m].rmk + 1u;
        }
        g_grpn[ci] = (uint16_t)ng;
        g_grpno[ci] = (uint16_t)nobj;
        g_grpmesh[ci] = malloc((size_t)(nobj * ng + 1) * sizeof(int32_t));
        for (uint32_t k = 0; g_grpmesh[ci] && k < nobj * ng; k++) g_grpmesh[ci][k] = -1;
        for (uint32_t m = 0; g_grpmesh[ci] && m < c->nmesh; m++)
            g_grpmesh[ci][c->meshes[m].obj * ng + c->meshes[m].rmk] = (int32_t)m;
        /* the models' group enable words: the load's end writes 0 into each (the files hold 1) */
        if (g_cen) {
            free(g_cen[ci]);
            g_cen[ci] = calloc((size_t)nobj * ng + 1, 1);
        }
        g_mlidx[ci] = malloc((c->nmesh + 1) * sizeof(int8_t[4]));
        if (g_mlidx[ci]) memset(g_mlidx[ci], 0xFF, (c->nmesh + 1) * sizeof(int8_t[4]));
        g_cldata[ci] = calloc(16, sizeof(float[8]));
    }
    for (uint32_t m = 0; m < c->nmesh; m++) {
        if (!(m & 15)) ld_tick(); /* (the loading screen keeps turning during the uploads) */
        const EaglCptMesh *me = &c->meshes[m];
        const char *n[4];
        mesh_tex_names(me, n);
        if (n[0]) {
            g_meshtex[ci][m] = level_texture(ci, n[0]);
            if (g_meshtex[ci][m])
                bs->textured++;
            else
                bs->missing++;
        }
        if (n[1]) {
            g_meshlm[ci][m] = level_texture(ci, n[1]);
            if (g_meshlm[ci][m])
                bs->lit++;
            else
                bs->lm_missing++;
        }
        if (n[2]) {
            g_meshenv[ci][m] = level_texture(ci, n[2]);
            if (g_meshenv[ci][m])
                bs->env++;
            else
                bs->env_missing++;
        }
        if (n[3]) {
            g_mesh2nd[ci][m] = level_texture(ci, n[3]);
            if (!g_mesh2nd[ci][m]) bs->two_missing++;
        }
        /* stages that will sample mips: the stage's texture carries a chain, by the binding's mode (cf. bind_stage) */
        {
            int two2 = !strcmp(me->family, "Texture2Lightmap");
            GLuint st[3] = { g_meshtex[ci][m],
                             g_meshenv[ci][m]   ? g_meshenv[ci][m]
                             : g_mesh2nd[ci][m] ? g_mesh2nd[ci][m]
                             : two2             ? 0
                                                : g_meshlm[ci][m],
                             two2 ? g_meshlm[ci][m] : 0 };
            for (int q = 0; q < 3; q++)
                if (st[q] && tex_levels(st[q]) > 1) bs->mip[me->mip[q] < 3 ? me->mip[q] : 2]++;
        }
        /* the shader each mesh uses */
        int two = !strcmp(me->family, "Texture2Lightmap");
        int k = K_PLAIN;
        /* Msh_Color (placed objects) and the compartments' Color (Moh3_Cpt_Color0..5, eaglrm.o): every
         * variant is the same pair, oPos = v0 x c[-96..-93], oD0 = v1; PS one stage r0 = v0, final combiner unused: the
         * vertex colour as is, no texture, no fog, no dynamic lights in variant 4 (K_COLOR is outside the lit kinds) */
        if (!strcmp(me->family, "Msh_Color") || !strcmp(me->family, "Color"))
            k = K_COLOR;
        else if (!strcmp(me->family, "Msh_Glow"))
            k = K_GLOW;
        else if (!strcmp(me->family, "Msh_Refractive_Texture1"))
            k = K_RTEX1;
        else if (!strcmp(me->family, "Msh_Refractive_Texture1Lightmap") && g_meshlm[ci][m])
            k = K_RLM;
        else if (!strcmp(me->family, "Msh_Refractive_Falloff"))
            k = K_RFALL;
        else if (g_meshenv[ci][m])
            k = K_ENV;
        else if (two && g_meshlm[ci][m] && g_mesh2nd[ci][m])
            k = K_TWOLM;
        else if ((!strcmp(me->family, "Texture2") || !strcmp(me->family, "Msh_Texture2")) && g_mesh2nd[ci][m])
            k = K_TWO;
        else if (!strcmp(me->family, "Falloff_Texture2") && g_mesh2nd[ci][m])
            k = K_FALL2;
        else if (!strcmp(me->family, "Falloff_Texture1"))
            k = K_FALL1;
        else if (g_meshlm[ci][m] && !two)
            k = K_LM;
        g_meshkind[ci][m] = (uint8_t)k;
        bs->nkind[k]++;
        if (g_meshfast[ci]) {
            uint8_t f = mesh_fast(me, k, g_meshtex[ci][m]);
            g_meshfast[ci][m] = f;
            g_mf_n[0] += f & MF_NOTEST ? 1 : 0;
            g_mf_n[1] += f & MF_OPAQUE ? 1 : 0;
            g_mf_n[2]++;
        }
        if ((int)ci == g_objci) /* (diagnostics) every placed-object mesh once */
            LOG("placed mesh %u: %s, texture %s%s, kind %d, blend %d src %#x dst %#x eq %#x, atest %d/%d, zwrite %d, %u vertices\n",
                (unsigned)m, me->family, n[0] ? n[0] : "-", n[0] && !g_meshtex[ci][m] ? " (missing)" : "", k,
                me->st.blend, (unsigned)me->st.src, (unsigned)me->st.dst, (unsigned)me->st.eq, me->st.atest,
                me->st.aref, me->st.zwrite, (unsigned)me->count);
    }
    /* the texture uploads' swizzling transfers done: eagl_tex.c no longer waits after each DXT level, only
     * before the chain's one realloc (dxt_chain), so the levels after it end here */
    sceGxmTransferFinish();
    {
        extern int tex_in_build;
        tex_in_build = 0;
    }
#ifdef GERA_PROF
    uint64_t pf1 = sceKernelGetProcessTimeWide();
    if (g_spf_build) SPF_ADD(SPF_BTEX, pf1 - pf0);
    g_spf_build = 0;
#endif
    /* Geometry uploaded once: drawing from client arrays re-copies every vertex each frame. */
    CptGpu *g = &g_gpu[ci];
    CptArrays a;
    if (pre) {
        a = *pre;
        memset(pre, 0, sizeof(*pre));
    } else
        cpt_arrays(c, &a);
    uint32_t nv = a.nv, ni = a.ni;
    g->vofs = a.vofs;
    g->iofs = a.iofs;
    a.vofs = a.iofs = NULL;
    GLuint b[8];
    glGenBuffers(8, b);
    g->pos = b[0];
    g->uv = b[1];
    g->col = b[2];
    g->idx = b[3];
    g->uv2 = b[4];
    g->nrm = b[5];
    g->uv3 = b[6];
    g->envp = b[7];
    glBindBuffer(GL_ARRAY_BUFFER, g->envp);
    glBufferData(GL_ARRAY_BUFFER, nv * 12, a.envp, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, g->uv3);
    glBufferData(GL_ARRAY_BUFFER, nv * 8, a.uv3, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, g->nrm);
    glBufferData(GL_ARRAY_BUFFER, nv * 12, a.nrm, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, g->uv2);
    glBufferData(GL_ARRAY_BUFFER, nv * 8, a.uv2, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, g->pos);
    glBufferData(GL_ARRAY_BUFFER, nv * 12, a.pos, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, g->uv);
    glBufferData(GL_ARRAY_BUFFER, nv * 8, a.uv, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, g->col);
    glBufferData(GL_ARRAY_BUFFER, nv * 4, a.col, GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g->idx);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, ni * 2, a.idx, GL_STATIC_DRAW);
    if (ci < g_nchunk && a.nj && (g->jn = cpt_join_flags(ci))) { /* the joined list (cptjoin.h) */
        glGenBuffers(1, &g->jidx);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g->jidx);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, a.nj * 2, a.jidx, GL_STATIC_DRAW);
        g->jofs = a.jofs;
        a.jofs = NULL;
    }
    if ((int)ci == g_objci && g_objw && c->nmesh) { /* the rewritable meshes' own position buffers (CptGpu) */
        uint8_t *fl = calloc(c->nmesh, 1);
        uint32_t *dofs = malloc(c->nmesh * sizeof(uint32_t)), ndv = 0, nrw = 0;
        uint8_t *dstat = calloc(c->nmesh + 1, 1);
        if (fl && dofs && dstat && (nrw = eagl_objects_posable_meshes(g_objw, fl, c->nmesh))) {
            /* the GPU-posed meshes (obj_gpu_ok): their bone-local vertices, drawn with mvp x their part's
             * matrix (cpt_draw_mesh), in a pair of buffers never rewritten (gpos / genvp, dstat 1); the meshes still
             * re-posed on the CPU in their own pair (dpos / denvp), so the copy vitaGL makes when one is rewritten
             * covers only them. eagl_objects_set_gpu keeps those meshes it can (one posing part). dofs: the offset in
             * its pair. */
            free(g_objgpu);
            g_objgpu = calloc(c->nmesh + 1, 1);
            if (g_objgpu && !g_objgpu_off) {
                uint8_t *want = calloc(c->nmesh + 1, 1);
                for (uint32_t m = 0; want && m < c->nmesh; m++) want[m] = fl[m] && obj_gpu_ok(ci, m);
                if (want) eagl_objects_set_gpu(g_objw, want, c->nmesh);
                free(want);
            }
            uint32_t ngv = 0, ngpu = 0;
            for (uint32_t m = 0; m < c->nmesh; m++) {
                dofs[m] = DOFS_NONE;
                if (!fl[m]) continue;
                const float *lb, *le;
                if (g_objgpu && eagl_objects_mesh_gpu(g_objw, m) && eagl_objects_mesh_local(g_objw, m, &lb, &le)) {
                    dstat[m] = 1;
                    dofs[m] = ngv;
                    ngv += c->meshes[m].count;
                    ngpu++;
                } else {
                    dofs[m] = ndv;
                    ndv += c->meshes[m].count;
                }
            }
            float *dp = malloc((size_t)ndv * 12 + 4), *de = malloc((size_t)ndv * 12 + 4);
            float *gp = malloc((size_t)ngv * 12 + 4), *ge = malloc((size_t)ngv * 12 + 4);
            if (dp && de && gp && ge) {
                for (uint32_t m = 0; m < c->nmesh; m++) {
                    if (dofs[m] == DOFS_NONE) continue;
                    if (dstat[m]) { /* (bone-local) */
                        const float *lb, *le;
                        eagl_objects_mesh_local(g_objw, m, &lb, &le);
                        memcpy(gp + dofs[m] * 3, lb, c->meshes[m].count * 12);
                        memcpy(ge + dofs[m] * 3, le ? le : lb, c->meshes[m].count * 12);
                        g_objgpu[m] = 1;
                    } else { /* (the same bytes as in pos / envp) */
                        memcpy(dp + dofs[m] * 3, a.pos + g->vofs[m] * 3, c->meshes[m].count * 12);
                        memcpy(de + dofs[m] * 3, a.envp + g->vofs[m] * 3, c->meshes[m].count * 12);
                    }
                }
                GLuint d4[4];
                glGenBuffers(4, d4);
                g->dpos = d4[0];
                g->denvp = d4[1];
                g->gpos = d4[2];
                g->genvp = d4[3];
                glBindBuffer(GL_ARRAY_BUFFER, g->dpos);
                glBufferData(GL_ARRAY_BUFFER, ndv * 12 + 4, dp, GL_STATIC_DRAW);
                glBindBuffer(GL_ARRAY_BUFFER, g->denvp);
                glBufferData(GL_ARRAY_BUFFER, ndv * 12 + 4, de, GL_STATIC_DRAW);
                glBindBuffer(GL_ARRAY_BUFFER, g->gpos);
                glBufferData(GL_ARRAY_BUFFER, ngv * 12 + 4, gp, GL_STATIC_DRAW);
                glBindBuffer(GL_ARRAY_BUFFER, g->genvp);
                glBufferData(GL_ARRAY_BUFFER, ngv * 12 + 4, ge, GL_STATIC_DRAW);
                g->dofs = dofs;
                dofs = NULL;
                g->dstat = dstat;
                dstat = NULL;
                LOG("placed objects: %u of the rewritable meshes drawn on the GPU with their part's matrix\n",
                    (unsigned)ngpu);
#ifdef GERA_LOG
                { /* why the other rewritable meshes stay on the CPU: meshes / vertices by reason */
                    static const char *const KN[K_NKIND] = { "plain", "lm",    "env",  "two",   "twolm", "fall1",
                                                             "fall2", "color", "glow", "rtex1", "rlm",   "rfall" };
                    uint32_t rn[6 + K_NKIND] = { 0 }, rv[6 + K_NKIND] = { 0 }, gv = 0;
                    for (uint32_t m = 0; m < c->nmesh; m++) {
                        if (!fl[m]) continue;
                        const EaglCptMesh *me = &c->meshes[m];
                        if (g_objgpu[m]) {
                            gv += me->count;
                            continue;
                        }
                        int r = g_objgpu_off               ? 0
                                : me->slot != 0            ? 1
                                : (me->mshflags & 1)       ? 2
                                : (me->mshflags & 2)       ? 3
                                : (g_mlidx && g_mlidx[ci]) ? 4
                                : obj_gpu_ok(ci, m)        ? 5
                                                           : 6 + g_meshkind[ci][m];
                        rn[r]++;
                        rv[r] += me->count;
                    }
                    static const char *const RN[6] = { "the A/B switch",     "translucent (slot 1)",
                                                       "refraction flag",    "glow flag",
                                                       "compartment lights", "more than one posing part" };
                    char b[600];
                    int o = snprintf(b, sizeof b,
                                     "placed objects on the CPU, by reason (meshes / vertices; the GPU's: %u / %u):",
                                     (unsigned)ngpu, (unsigned)gv);
                    for (int r = 0; r < 6 + K_NKIND && o < (int)sizeof b - 60; r++)
                        if (rn[r])
                            o += snprintf(b + o, sizeof b - o, " %s%s %u / %u;", r < 6 ? RN[r] : "kind ",
                                          r < 6 ? "" : KN[r - 6], (unsigned)rn[r], (unsigned)rv[r]);
                    LOG("%s\n", b);
                }
#endif
                LOG("placed objects: %u of %u meshes rewritable, %u vertices in the rewritten pair, %u in the GPU-posed pair (of %u)\n",
                    (unsigned)nrw, (unsigned)c->nmesh, (unsigned)ndv, (unsigned)ngv, (unsigned)nv);
                /* (no own buffers: every mesh re-posed on the CPU again) */
            } else {
                eagl_objects_set_gpu(g_objw, NULL, 0);
                if (g_objgpu) memset(g_objgpu, 0, c->nmesh + 1);
            }
            free(dp);
            free(de);
            free(gp);
            free(ge);
        }
        free(fl);
        free(dofs);
        free(dstat);
    }
    cpt_arrays_free(&a);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
#ifdef GERA_PROF
    uint64_t pf2 = sceKernelGetProcessTimeWide();
    if (ci < g_nchunk) SPF_ADD(SPF_BBUF, pf2 - pf1);
#endif
    if (ci < g_nchunk) shadows_cpt_build(ci); /* after the group -> mesh table */
#ifdef GERA_PROF
    if (ci < g_nchunk) SPF_ADD(SPF_BSHAD, sceKernelGetProcessTimeWide() - pf2);
#endif
}
static void cpt_gpu_free(uint32_t ci) {
    if (ci < g_nchunk) shadows_cpt_free(ci);
    CptGpu *g = &g_gpu[ci];
    if (g->vofs) {
        GLuint b[8] = { g->pos, g->uv, g->col, g->idx, g->uv2, g->nrm, g->uv3, g->envp };
        glDeleteBuffers(8, b);
    }
    if (g->dofs) {
        GLuint d4[4] = { g->dpos, g->denvp, g->gpos, g->genvp };
        glDeleteBuffers(4, d4);
    }
    if (g->jidx) glDeleteBuffers(1, &g->jidx);
    free(g->vofs);
    free(g->iofs);
    free(g->dofs);
    free(g->dstat);
    free(g->jofs);
    free(g->jn);
    memset(g, 0, sizeof(*g));
    free(g_meshtex[ci]);
    free(g_meshlm[ci]);
    free(g_meshenv[ci]);
    free(g_mesh2nd[ci]);
    free(g_meshkind[ci]);
    free(g_meshfast[ci]);
    if (g_mlidx) {
        free(g_mlidx[ci]);
        free(g_cldata[ci]);
        free(g_grpmesh[ci]);
        g_mlidx[ci] = NULL;
        g_cldata[ci] = NULL;
        g_grpmesh[ci] = NULL;
    }
    if (g_cen) {
        free(g_cen[ci]);
        g_cen[ci] = NULL;
    }
    if (g_cvis && ci < g_nchunk) g_cvis[ci] = 0;
    g_meshtex[ci] = g_meshlm[ci] = g_meshenv[ci] = g_mesh2nd[ci] = NULL;
    g_meshkind[ci] = NULL;
    g_meshfast[ci] = NULL;
    slot_textures_release(ci);
}

/* ---------------------------------------------------------------- compartment streaming: the host (eagl_stream.h)
 * Slots 0 .. g_nchunk - 1 are the chunks by id; a compartment exists while it is resident. The engine reads its
 * files asynchronously in 64 KB blocks while the game runs;
 * GERA's reader thread reads one whole file at a time from comp.viv and the loader polls it once per step; with the
 * .rtc it also parses the compartment, decodes its images and makes its vertex arrays (prep_run), so the build
 * (state 0x10) on the main thread, inside the game step as the engine's, only registers and uploads. The
 * destruction runs there too. */
static Viv g_cv;          /* comp.viv's directory (the reader thread has its own file) */
static char g_lvname[16]; /* "<m>_<l>": the files' prefix ("%d_%d_Art_c%d.cpt") */
static uint32_t g_nchunk;
static uint8_t *g_cdraw; /* per chunk: its render node is on */
static EaglCdb *g_ccdb;  /* per chunk: its .cdb while resident (relocates it in the slot) */
/* the head request's files: .cpt, .rtc, .cdb */
static uint8_t *g_rbuf[3];
static uint32_t g_rsize[3];
static uint64_t g_rt0;     /* when the head request's .cpt read started */
static SceUID g_rsem = -1; /* signalled per read job */
/* 0 idle, 1 queued, 2 done (a read's result in g_rres, a preparation's in g_prep) */
static volatile int g_rjob;
static volatile int g_rkind; /* the job: 0 read a file, 1 read the .rtc and prepare the compartment */
static uint32_t g_roff, g_rlen;
static uint8_t *volatile g_rres;
static int g_rorphan; /* the job in flight belongs to a discarded request: dropped when done */
/* a read asked for meanwhile */
static int g_rpend, g_rpend_file;
static int32_t g_rpend_c;

/* The build's CPU half, on the reader thread once the .rtc is read: the compartment parsed (eagl_cpt_load), the images
 * its meshes bind decoded (its own pack, then the other resident compartments', then level.viv's, as level_texture
 * looks them up) and its vertex arrays made. The main thread's build (sh_build) only registers and uploads. */
static struct {
    volatile int done;
    int rc;
    EaglCpt cpt;
    CptArrays arr;
    PrepTex *tex;
    uint32_t ntex;
} g_prep;
/* the .cpt, handed over with the job */
static uint8_t *g_pcpt;
static uint32_t g_pcpt_size;
/* resident packs when the job started */
static const uint8_t **g_ppack;
static uint32_t *g_ppack_size, g_nppack;
static void prep_run(uint8_t *rtc, uint32_t rtc_size) {
#ifdef GERA_PROF
    uint64_t q0 = sceKernelGetProcessTimeWide();
#endif
    g_prep.rc = rtc && g_pcpt ? eagl_cpt_load(&g_prep.cpt, g_pcpt, g_pcpt_size, rtc, rtc_size) : -1;
#ifdef GERA_PROF
    SPF_ADD(SPF_PLOAD, sceKernelGetProcessTimeWide() - q0);
#endif
    if (g_pcpt && !rtc) free(g_pcpt); /* eagl_cpt_load owns the .cpt */
    g_pcpt = NULL;
    if (g_prep.rc) {
        memset(&g_prep.cpt, 0, sizeof(EaglCpt));
        return;
    }
    const EaglCpt *c = &g_prep.cpt;
    uint32_t cap = 0;
    for (uint32_t m = 0; m < c->nmesh; m++) {
        const char *n[4];
        mesh_tex_names(&c->meshes[m], n);
        for (int k = 0; k < 4; k++) {
            if (!n[k]) continue;
            uint32_t i;
            for (i = 0; i < g_prep.ntex && strncmp(g_prep.tex[i].name, n[k], 7); i++) {
            }
            if (i < g_prep.ntex) continue;
            if (g_prep.ntex == cap) {
                cap = cap ? cap * 2 : 32;
                g_prep.tex = realloc(g_prep.tex, cap * sizeof(PrepTex));
            }
            PrepTex *t = &g_prep.tex[g_prep.ntex++];
            memset(t, 0, sizeof(*t));
            snprintf(t->name, sizeof(t->name), "%s", n[k]);
            int rc = -1;
#ifdef GERA_PROF
            uint64_t d0 = sceKernelGetProcessTimeWide();
#endif
            if (c->pack) rc = shpx_decode_named(c->pack, c->pack_size, t->name, &t->img);
            for (uint32_t j = 0; rc && j < g_nppack; j++)
                rc = shpx_decode_named(g_ppack[j], g_ppack_size[j], t->name, &t->img);
            for (uint32_t j = 0; rc && j < g_nlvpack; j++)
                rc = shpx_decode_named(g_lvpack[j], g_lvpack_size[j], t->name, &t->img);
            t->ok = rc == 0;
#ifdef GERA_PROF
            uint64_t d1 = sceKernelGetProcessTimeWide();
            if (!t->ok)
                SPF_ADD(SPF_PMISS, d1 - d0);
            else if (t->img.compressed) {
                SPF_ADD(SPF_PDXT, d1 - d0);
                SPF_ADD(SPF_NDXT, 1);
            } else {
                SPF_ADD(SPF_PRAW, d1 - d0);
                SPF_ADD(SPF_NRAW, 1);
                SPF_ADD(SPF_BRAW, t->img.size);
            }
#endif
            t->amin = t->ok ? tex_upload_min_alpha(&t->img) : -1; /* (the upload's alpha scan, off the main thread) */
#ifdef GERA_PROF
            SPF_ADD(SPF_PAMIN, sceKernelGetProcessTimeWide() - d1);
#endif
        }
    }
#ifdef GERA_PROF
    uint64_t a0 = sceKernelGetProcessTimeWide();
#endif
    cpt_arrays(c, &g_prep.arr);
#ifdef GERA_PROF
    SPF_ADD(SPF_PARR, sceKernelGetProcessTimeWide() - a0);
#endif
}
static void prep_free(void) {
    for (uint32_t i = 0; i < g_prep.ntex; i++)
        if (g_prep.tex[i].ok) shpx_free(&g_prep.tex[i].img);
    free(g_prep.tex);
    cpt_arrays_free(&g_prep.arr);
    if (g_prep.cpt.cpt || g_prep.cpt.meshes) eagl_cpt_free(&g_prep.cpt);
    memset(&g_prep, 0, sizeof(g_prep));
}

static volatile int g_rquit; /* the reader ends (the level's teardown: reader_stop) */
static SceUID g_rth = -1;
static int reader_thread(SceSize args, void *argp) {
    (void)args;
    (void)argp;
    movie_watch_thread("reader"); /* (measurement: the movie log's CPU line) */
    FILE *f = fopen(COMP, "rb");
    /* (whole files in one read, not 1 KB at a time; the same bytes) */
    if (f) setvbuf(f, NULL, _IONBF, 0);
    for (;;) {
        if (sceKernelWaitSema(g_rsem, 1, NULL) < 0) {
            sceKernelDelayThread(1000);
            continue;
        }
        __sync_synchronize();
        if (g_rquit) break;
#ifdef GERA_PROF
        uint64_t j0 = sceKernelGetProcessTimeWide(), r0 = spf_self_run_us();
        int prep = g_rkind == 1;
#endif
        uint32_t off = g_roff, len = g_rlen;
        uint8_t *b = malloc(len ? len : 1);
        if (b && (!f || fseek(f, off, SEEK_SET) || fread(b, 1, len, f) != len)) {
            free(b);
            b = NULL;
        }
#ifdef GERA_PROF
        SPF_ADD(SPF_RREAD, sceKernelGetProcessTimeWide() - j0);
#endif
        if (g_rkind == 1) {
            prep_run(b, len);
            free(b);
            b = NULL;
            g_prep.done = 1;
        }
#ifdef GERA_PROF
        { /* (before the hand-over below: the main thread may start the next job at once) */
            uint64_t jw = sceKernelGetProcessTimeWide() - j0;
            SPF_ADD(SPF_JOBS, 1);
            SPF_ADD(SPF_PREPS, prep);
            SPF_ADD(SPF_RWALL, jw);
            SPF_ADD(SPF_RRUN, spf_self_run_us() - r0);
            spf_max(SPF_RMAX, jw);
        }
#endif
        g_rres = b;
        __sync_synchronize();
        g_rjob = 2;
    }
    if (f) fclose(f);
    return 0;
}
/* the level's teardown: the job in flight finished, the thread ended and deleted, its semaphore deleted */
static void reader_stop(void) {
    if (g_rth >= 0) {
        while (g_rjob == 1) sceKernelDelayThread(500);
        g_rquit = 1;
        __sync_synchronize();
        sceKernelSignalSema(g_rsem, 1);
        sceKernelWaitThreadEnd(g_rth, NULL, NULL);
        sceKernelDeleteThread(g_rth);
    }
    if (g_rsem >= 0) sceKernelDeleteSema(g_rsem);
    g_rth = g_rsem = -1;
    g_rquit = 0;
    free(g_rres);
    g_rres = NULL;
    g_rjob = 0;
    g_rkind = 0;
    g_rorphan = 0;
    g_rpend = 0;
    g_rpend_c = 0;
    g_rpend_file = 0;
    for (int i = 0; i < 3; i++) {
        free(g_rbuf[i]);
        g_rbuf[i] = NULL;
        g_rsize[i] = 0;
    }
    g_roff = g_rlen = 0;
    g_rt0 = 0;
    if (g_pcpt) {
        free(g_pcpt);
        g_pcpt = NULL;
    }
    g_pcpt_size = 0;
    prep_free();
    free(g_ppack);
    free(g_ppack_size);
    g_ppack = NULL;
    g_ppack_size = NULL;
    g_nppack = 0;
}
static const VivEntry *chunk_entry(int32_t c, int file) {
    char n[64];
    snprintf(n, sizeof(n),
             file == 0   ? "%s_Art_c%d.cpt"
             : file == 1 ? "%s_Art_c%d.rtc"
                         : "%s_C_c%d.cdb",
             g_lvname, (int)c);
    return viv_find(&g_cv, n);
}
static void reader_dispatch(int32_t c, int file) {
    const VivEntry *e = chunk_entry(c, file);
    g_rkind = 0;
    if (file == 1 && g_rbuf[0]) { /* the .rtc: read and prepare */
        g_rkind = 1;
        g_pcpt = g_rbuf[0];
        g_pcpt_size = g_rsize[0];
        g_rbuf[0] = NULL;
        g_nppack = 0;
        for (uint32_t j = 0; j < g_nchunk; j++)
            if ((int32_t)j != c && g_cpt[j].pack) {
                g_ppack[g_nppack] = g_cpt[j].pack;
                g_ppack_size[g_nppack++] = g_cpt[j].pack_size;
            }
        g_prep.done = 0;
    }
    g_roff = e->offset;
    g_rlen = e->size;
    g_rjob = 1;
    __sync_synchronize();
    sceKernelSignalSema(g_rsem, 1);
    g_rsize[file] = e->size;
    LOG("stream: reading %s (%u bytes)%s\n", e->name, (unsigned)e->size, g_rkind ? ", preparing" : "");
}
/* a discarded request's job, done: dropped, and a read asked for meanwhile started */
static void reader_collect_orphan(void) {
    __sync_synchronize();
    if (!g_rorphan || g_rjob != 2) return;
    free(g_rres);
    g_rres = NULL;
    prep_free();
    g_rorphan = 0;
    g_rjob = 0;
    if (g_rpend) {
        g_rpend = 0;
        reader_dispatch(g_rpend_c, g_rpend_file);
    }
}
static int sh_read(void *ctx, int32_t c, int file) {
    (void)ctx;
    if (!chunk_entry(c, file)) return -1;
    if (file == 0) g_rt0 = sceKernelGetProcessTimeWide();
    WD("stream: read requested");
    reader_collect_orphan();
    /* after the orphan */
    if (g_rjob == 1) {
        g_rpend = 1;
        g_rpend_c = c;
        g_rpend_file = file;
        WD("script: after a stream callback");
        return 0;
    }
    reader_dispatch(c, file);
    WD("script: after a stream callback");
    return 0;
}
static int sh_poll(void *ctx, int32_t c, int file, int wait) {
    (void)ctx;
    (void)c;
#ifdef GERA_HOST
    /* (host: replayable runs) */
    {
        static int sync = -1;
        if (sync < 0) sync = getenv("HOST_SYNC_STREAM") != NULL;
        if (sync) wait = 1;
    }
#endif
    WD(wait ? "stream: waiting for a read" : "stream: polling");
    for (;;) {
        reader_collect_orphan();
        if (g_rjob == 2 && !g_rorphan) break;
        if (!wait || g_rjob == 0) {
            WD("script: after a stream callback");
            return 0;
        }
        sceKernelDelayThread(1000);
    }
    __sync_synchronize();
    free(g_rbuf[file]);
    g_rbuf[file] = g_rres;
    g_rres = NULL;
    g_rjob = 0;
    WD("script: after a stream callback");
    return 1;
}
static void sh_discard(void *ctx, int32_t c) {
    (void)ctx;
    (void)c;
    WD("stream: discarding a request");
    for (int i = 0; i < 3; i++) {
        free(g_rbuf[i]);
        g_rbuf[i] = NULL;
    }
    g_rpend = 0;
    if (g_rjob == 1)
        g_rorphan = 1; /* not waited for: dropped when it is done */
    else {
        if (g_rjob == 2) {
            free(g_rres);
            g_rres = NULL;
            g_rjob = 0;
        }
        prep_free();
    }
    WD("script: after a stream callback");
}
static void sh_build(void *ctx, int32_t c) {
    (void)ctx;
    uint64_t t0 = sceKernelGetProcessTimeWide();
    if (c < 0 || (uint32_t)c >= g_nchunk) {
        sh_discard(NULL, c);
        return;
    }
    EaglCpt *cp = &g_cpt[c];
    memset(cp, 0, sizeof(*cp));
    int rc;
    if (g_prep.done) { /* prepared by the reader */
        rc = g_prep.rc;
        if (!rc) {
            *cp = g_prep.cpt;
            memset(&g_prep.cpt, 0, sizeof(EaglCpt));
        }
    } else {
        WD("stream: parsing a compartment");
        rc = g_rbuf[0] && g_rbuf[1] ? eagl_cpt_load(cp, g_rbuf[0], g_rsize[0], g_rbuf[1], g_rsize[1]) : -1;
        if (g_rbuf[0] && !g_rbuf[1]) free(g_rbuf[0]); /* eagl_cpt_load owns the .cpt */
        g_rbuf[0] = NULL;
    }
    free(g_rbuf[1]);
    g_rbuf[1] = NULL;
    if (rc) {
        LOG("compartment c%d: error %d\n", (int)c, rc);
        memset(cp, 0, sizeof(*cp));
        prep_free();
        return;
    }
    BuildStats bs;
    memset(&bs, 0, sizeof(bs));
    WD("stream: uploading a compartment");
#ifdef GERA_PROF
    uint64_t pd0 = sceKernelGetProcessTimeWide();
#endif
    rq_direct(); /* (rq.h: the build's many synchronous calls in one drain) */
#ifdef GERA_PROF
    SPF_ADD(SPF_BDRAIN, sceKernelGetProcessTimeWide() - pd0);
#endif
    g_pretex = g_prep.tex;
    g_npretex = g_prep.ntex;
    cpt_gpu_build((uint32_t)c, &bs, g_prep.done ? &g_prep.arr : NULL);
    g_pretex = NULL;
    g_npretex = 0;
#ifdef GERA_PROF
    uint64_t pm0 = sceKernelGetProcessTimeWide();
#endif
    eagl_matanim_drop(1000 + (int)c, 1000 + (int)c);
    int nma = eagl_matanim_load_cpt(cp, 1000 + (int)c); /* its material UV animations */
#ifdef GERA_PROF
    SPF_ADD(SPF_BMAT, sceKernelGetProcessTimeWide() - pm0);
#endif
    if (nma) LOG("compartment c%d: %d material UV animations\n", (int)c, nma);
    prep_free();
#ifdef GERA_PROF
    SPF_ADD(SPF_BUILDS, 1);
    SPF_ADD(SPF_BUILD, sceKernelGetProcessTimeWide() - t0);
#endif
    WD("stream: compartment built");
    unsigned tu, tc, tb;
    tex_stats(&tu, &tc, &tb);
    LOG("compartment c%d built: %u meshes, %u textured (%u missing), %u lightmapped, %u env-mapped; read %.0f ms, built %.0f ms; "
        "%u texture entries; mips: %u stage bindings mip-filtered (%u nearest, %u linear); textures so far %u, %u with mips "
        "(+%u KB)\n",
        (int)c, (unsigned)cp->nmesh, (unsigned)bs.textured, (unsigned)bs.missing, (unsigned)bs.lit, (unsigned)bs.env,
        (t0 - g_rt0) / 1000.0, (sceKernelGetProcessTimeWide() - t0) / 1000.0, (unsigned)g_ntex, bs.mip[1] + bs.mip[2],
        bs.mip[1], bs.mip[2], tu, tc, tb >> 10);
    LOG("meshes built so far: %u, %u without the discard, %u of them without the blend (mesh_fast)\n", g_mf_n[2],
        g_mf_n[0], g_mf_n[1]);
#ifdef GERA_LOG
    /* (eagl_tex.c: the reader's alpha scans checked on upload) */
    {
        extern unsigned tex_amin_checked, tex_amin_mismatch;
        LOG("textures: %u alpha scans made by the reader checked so far, %u different\n", tex_amin_checked,
            tex_amin_mismatch);
    }
#endif
    char w[48];
    snprintf(w, sizeof(w), "after building c%d", (int)c);
    mem_log(w);
    WD("script: after a stream callback");
}
static void sh_active(void *ctx, int32_t c, int on) {
    (void)ctx;
    if (c >= 0 && (uint32_t)c < g_nchunk) g_cdraw[c] = (uint8_t)(on != 0);
    WD("script: after a stream callback");
}
/* at the load's end: one fixed body per .cdb section; the destructor's: removed from the world
 * (hkWorld::removeEntity: their contact constraints and the proxies' manifold points on them go) */
static void sh_collide(void *ctx, int32_t c, int on) {
    (void)ctx;
    if (c < 0 || (uint32_t)c >= g_nchunk) return;
    WD(on ? "stream: adding a compartment's collision" : "stream: removing a compartment's collision");
    if (on) {
        if (!g_rbuf[2]) {
            LOG("compartment c%d: no .cdb\n", (int)c);
            return;
        }
        if (eagl_cdb_load(&g_ccdb[c], g_rbuf[2], g_rsize[2])) {
            LOG("compartment c%d: bad .cdb\n", (int)c);
            free(g_rbuf[2]);
            g_rbuf[2] = NULL;
            memset(&g_ccdb[c], 0, sizeof(EaglCdb));
            return;
        }
        g_rbuf[2] = NULL; /* owned by g_ccdb[c] */
        int nb = coll_add_cdb(&g_coll, &g_ccdb[c], (int)c);
        LOG("compartment c%d collision: %d fixed bodies, world %u bodies / %u triangles\n", (int)c, nb,
            (unsigned)g_coll.nb, (unsigned)g_coll.ntri);
    } else {
        uint32_t ids[64];
        /* the compartment's destructor (the scene node's): its children, the charges stuck to it,
         * go */
        eagl_thrown_parent_gone(EAGL_ATT_COMP, (int)c);
        int n = coll_remove_comp(&g_coll, (int)c, ids, 64);
        for (int i = 0; i < n && i < 64; i++) hk_fixed_body_removed(ids[i]);
        eagl_cdb_free(&g_ccdb[c]);
        if (n)
            LOG("compartment c%d collision removed: %d fixed bodies, world %u triangles\n", (int)c, n,
                (unsigned)g_coll.ntri);
    }
    WD("script: after a stream callback");
}
static void sh_destroy(void *ctx, int32_t c) {
    (void)ctx;
    if (c < 0 || (uint32_t)c >= g_nchunk) return;
    g_cdraw[c] = 0;
    /* a cancelled request's preparation may still be reading the resident packs (g_ppack) */
    if (g_rjob == 1 && g_rkind == 1) {
        WD("stream: waiting for a preparation");
        while (g_rjob == 1) sceKernelDelayThread(500);
    }
    WD("stream: freeing a compartment");
    cpt_gpu_free((uint32_t)c);
    eagl_matanim_drop(1000 + (int)c, 1000 + (int)c); /* its entries point into the data freed next */
    eagl_cpt_free(&g_cpt[c]);
    memset(&g_cpt[c], 0, sizeof(EaglCpt));
    char w[48];
    snprintf(w, sizeof(w), "after freeing c%d", (int)c);
    mem_log(w);
    WD("script: after a stream callback");
}

static void level_load(void) {
    viper_fx_reset();
    level_props_load();
    lt_mark("level_props_load");
    fog_reset();
    /* comp.viv: the streaming info and the compartment count; the compartments stream (eagl_stream.c) */
    char *info = calloc(1, 4096);
    if (viv_open(&g_cv, COMP)) {
        LOG("cannot open %s\n", COMP);
        free(info);
        return;
    }
    g_nchunk = (uint32_t)eagl_stream_viv_info(&g_cv, info, 4096);
    {
        const char *l = strrchr(g_level, '/');
        snprintf(g_lvname, sizeof(g_lvname), "%s", l ? l + 1 : g_level);
    }
    uint32_t nslot = g_nchunk + 3; /* + placed objects, + the NPC guns, + the skybox */
    g_cpt = calloc(nslot, sizeof(EaglCpt));
    g_ncpt = g_nchunk;
    g_meshtex = calloc(nslot, sizeof(GLuint *));
    g_meshlm = calloc(nslot, sizeof(GLuint *));
    g_meshenv = calloc(nslot, sizeof(GLuint *));
    g_mesh2nd = calloc(nslot, sizeof(GLuint *));
    g_meshkind = calloc(nslot, sizeof(uint8_t *));
    g_meshfast = calloc(nslot, sizeof(uint8_t *));
    g_gpu = calloc(nslot, sizeof(CptGpu));
    g_cldata = calloc(nslot, sizeof(*g_cldata));
    g_mlidx = calloc(nslot, sizeof(*g_mlidx));
    g_grpmesh = calloc(nslot, sizeof(int32_t *));
    g_grpn = calloc(nslot, sizeof(uint16_t));
    g_grpno = calloc(nslot, sizeof(uint16_t));
    g_shcpt = calloc(nslot, sizeof(EaglShadowCpt)); /* the shadows' receivers (shadows_cpt_build) */
    g_ctex = calloc(nslot, sizeof(int *));
    g_nctex = calloc(nslot, sizeof(int));
    g_cctex = calloc(nslot, sizeof(int));
    g_cdraw = calloc(g_nchunk + 1, 1);
    g_cvis = calloc(g_nchunk + 1, 1);
    g_cen = calloc(nslot, sizeof(uint8_t *));
    g_ccdb = calloc(g_nchunk + 1, sizeof(EaglCdb));
    /* the level's bounds (the free-fly and diagnostic cameras): <m>_<l>_WBS.log, "minx miny minz\tmaxx maxy maxz" */
    {
        char n[64];
        snprintf(n, sizeof(n), "%s_WBS.log", g_lvname);
        const VivEntry *we = viv_find(&g_cv, n);
        uint8_t *d = we ? viv_read(&g_cv, we) : NULL;
        if (d) {
            char t[128];
            uint32_t k = we->size < 127 ? we->size : 127;
            memcpy(t, d, k);
            t[k] = 0;
            free(d);
            sscanf(t, "%f %f %f %f %f %f", &g_lmin[0], &g_lmin[1], &g_lmin[2], &g_lmax[0], &g_lmax[1], &g_lmax[2]);
        }
    }
    LOG("level: %u compartments streamed (%s mode), bounds (%.0f %.0f %.0f)-(%.0f %.0f %.0f)\n", (unsigned)g_nchunk,
        *info && strncmp(info, "Not", 3) ? "airlock" : "pooled", g_lmin[0], g_lmin[1], g_lmin[2], g_lmax[0], g_lmax[1],
        g_lmax[2]);
    lt_mark("comp.viv, the level's tables");
    objects_load();
    TLOG("placed objects loaded");

    BuildStats bs;
    memset(&bs, 0, sizeof(bs));
    /* placed objects, NPC guns: resident */
    for (uint32_t ci = g_nchunk; ci < g_ncpt; ci++) cpt_gpu_build(ci, &bs, NULL);
    LOG("placed-object / gun textures: %u meshes textured, %u missing, %u env-mapped; %u texture entries; "
        "%u stage bindings mip-filtered (%u nearest, %u linear)\n",
        (unsigned)bs.textured, (unsigned)bs.missing, (unsigned)bs.env, (unsigned)g_ntex, bs.mip[1] + bs.mip[2],
        bs.mip[1], bs.mip[2]);
    LOG("meshes built so far: %u, %u without the discard, %u of them without the blend (mesh_fast)\n", g_mf_n[2],
        g_mf_n[0], g_mf_n[1]);
    TLOG("placed objects uploaded");

    { /* the reader: core 2 beside the sound feeder (snd_feed.c), at its priority */
        g_rsem = sceKernelCreateSema("gera_cpt_sema", 0, 0, 1000, NULL);
        g_ppack = calloc(g_nchunk + 1, sizeof(*g_ppack));
        g_ppack_size = calloc(g_nchunk + 1, sizeof(uint32_t));
        g_rth =
            sceKernelCreateThread("gera_cpt_reader", reader_thread, 0x60, 0x40000, 0, SCE_KERNEL_CPU_MASK_USER_2, NULL);
        if (g_rsem < 0 || g_rth < 0 || sceKernelStartThread(g_rth, 0, NULL) < 0)
            LOG("compartment reader thread: not started\n");
        else
            prof_watch("reader", g_rth);
    }
    mem_log("set-up");
    eagl_script_stream_config(g_script, info, (int)g_nchunk);
    free(info);
    static const EaglStreamHost host = {
        NULL, sh_read, sh_poll, sh_discard, sh_build, sh_active, sh_collide, sh_destroy
    };
    eagl_stream_set_host(eagl_script_stream(g_script), &host);
    /* a checkpoint continued: the state's compartments */
    if (g_ck_boot) {
        int32_t ids[4];
        uint8_t done[4];
        for (int k = 0; k < 4; k++) {
            ids[k] = (int32_t)eagl_ckpt_u32(&g_ck, CK_CPT + 4 * k);
            done[k] = g_ck.st[CK_CPT_DONE + k];
        }
        eagl_script_start_saved(g_script, ids, done, (const char *)g_ck.st + CK_CPT_NAME);
        /* before the first frame */
    } else
        eagl_script_start_cpts(g_script, g_start_cpt);
    script_log_flush();
    TLOG("start compartments loaded");
}

/* use_m: m = rows right, forward, up, position; fly: the debug menu's fly camera (no arms, no HUD); tp: the Third
 * Person / death camera's view (viewport -1: no arms or first-person muzzle effects; THIRDPERSON_EXPERIMENT builds) */
typedef struct {
    float x, y, z, yaw, pitch;
    int topdown;
    int walk;
    int use_m;
    float m[16];
    int fly;
#ifdef THIRDPERSON_EXPERIMENT
    int tp;
#endif
} Cam;
#ifdef THIRDPERSON_EXPERIMENT
#define CAM_TP(c) ((c)->tp)
#else
#define CAM_TP(c) 0
#endif

static __attribute__((unused)) void log_line(const char *s) {
    LOG("%s\n", s);
}
/* one game step of the level script and the placed objects: messages, spawns, behaviour, animation, re-posed
 * meshes to the GPU, moving collision; a grounded player rides what it stands on */
/* the bus's other handlers: the lights, the soldiers */
static void light_user(void *ctx, uint32_t msg) {
    (void)ctx;
    eagl_lights_user(g_lights, msg);
    /* the KillOnImpactComponents' Start / EndKillPlayerOnContactMsg */
    eagl_koi_user(msg);
    eagl_chars_user_message(msg);
}
/* ---------------------------------------------------------------- placed-object lighting (variant 4)
 * Per light unit (eagl_obj.h: a CStaticObj's RigidRenderNode or a composite part's bone-proxy node): the node's
 * light-volume sampler (+0xc0), fed by the IrradianceVolumeTriggers' 0x247 / 0x248 through the object's /
 * +0x180 (CStaticObj -> +0x174; bone proxy -> +0xe0) at the proximity
 * position, its transition stepped by the object's update, and at draw
 * expansion plus the visible lights
 * reaching the node's origin. GERA: the units' enters at the first step (the proximity registration of the
 * engine's level load), the moving parts re-tracked whenever re-posed; the block made once a frame per drawn
 * unit. Not ported: the fade test (objects that fade; none in GERA), the owner path (+0x188: set only
 * for an NPC's gun, eagl_char.c gun_owner_light) and the override ambient (+0x18d: the eye-power pickups' colours). */
static const EaglObjLight *g_olu;
static const int32_t *g_olmesh;
static int g_oln, g_olit_off;
static EaglIrrSampler *g_olsamp;
static float (*g_olblk)[10][4];
static int *g_olstamp;
static uint32_t *g_olmoved;
static void olight_step(float dt) {
    const EaglIrr *x = eagl_chars_irr();
    if (!g_objw || !x) return;
    if (!g_olsamp) {
        int n = 0;
        g_olu = eagl_objects_lights(g_objw, &n);
        g_olmesh = eagl_objects_mesh_light(g_objw);
        g_olsamp = calloc(n ? n : 1, sizeof(EaglIrrSampler));
        g_olblk = calloc(n ? n : 1, sizeof(*g_olblk));
        g_olstamp = malloc((n ? n : 1) * sizeof(int));
        g_olmoved = calloc(n ? n : 1, sizeof(uint32_t));
        if (!g_olsamp || !g_olblk || !g_olstamp || !g_olmoved || !g_olu) {
            g_olu = NULL;
            return;
        }
        int lit = 0, cached = 0, inside = 0;
        for (int u = 0; u < n; u++) {
            eagl_irr_reset(&g_olsamp[u]); /* (the node's constructor) */
            g_olstamp[u] = -1;
            g_olmoved[u] = g_olu[u].moved;
            inside += eagl_irr_track(x, &g_olsamp[u], &g_olu[u].M[12]) > 0;
            lit += g_olu[u].lit;
            cached += g_olu[u].cache;
        }
        g_oln = n;
        LOG("placed-object lighting: %d units (%d lit, %d cached CStaticObj nodes, %d composite parts), %d in irradiance volumes at the start\n",
            n, lit, cached, n - cached, inside);
    }
    for (int u = 0; u < g_oln; u++) {
        /* the node's proximity follows it only while its entity is updated: a static's while its
         * mover plays (the only time it moves), a composite part's only with the composite's CanMove (+0x125);
         * otherwise its volumes stay those of its creation update */
        if (g_olu[u].dynamic && g_olu[u].moved != g_olmoved[u] &&
            (g_olu[u].cache || eagl_objects_can_move(g_objw, g_olu[u].obj))) {
            g_olmoved[u] = g_olu[u].moved;
            eagl_irr_track(x, &g_olsamp[u], &g_olu[u].M[12]);
        }
        eagl_irr_update(&g_olsamp[u], dt * 59.94f); /* in the object's update */
    }
}
/* the unit's irradiance block (c[-88..-79]) for this frame: at the node's origin */
static const float *olight_block(int u) {
    if (g_olstamp[u] != g_frame) {
        const float *c = eagl_irr_sample_cached(eagl_chars_irr(), &g_olsamp[u], &g_olu[u].M[12], g_olu[u].cache);
        eagl_irr_expand(c, g_olblk[u]);
        eagl_lights_sh(g_lights_off ? NULL : g_lights, &g_olu[u].M[12], 1.0f, g_olblk[u]);
        g_olstamp[u] = g_frame;
    }
    return &g_olblk[u][0][0];
}
/* the MatAnim entries the frame steps: every placed object's (its node's update, tag -1) and the selected skybox
 * model's (the model at +0xc8, or the alternate +0x151) */
static int ma_want(void *ctx, int tag) {
    (void)ctx;
    /* placed objects; loaded compartments (1000 + slot) */
    if (tag == -1 || tag >= 1000) return 1;
    return tag >= 100 && tag - 100 == (g_sky_sel < 0 ? 0 : g_sky_sel + 1);
}
/* dt: the frame's step (the script / triggers and their timers, run on it); wdt: the world
 * update's (clamps the v-blanks to 6, for every object-manager node's update, the player's and the
 * placed objects' included, the physics step and the post-physics pass) */
/* the soldiers' positions for the script and the doors this step (the callees keep the pointers until the next) */
static const void *g_step_npc[64], *g_step_pid[64];
static float g_step_np[64 * 3], g_step_pp[64 * 3];
static uint8_t g_step_pal[64], g_step_pkn[64], g_step_nkn[64];
/* the vehicle sounds' listener: the player's last position (its step) */
static float g_va_prev[3];
static int g_va_have;
static void objects_step(float dt, float wdt, Player *pl, int use) {
    eagl_matanim_step(dt * 59.94f, ma_want, NULL); /* (dt in v-blanks) */
#ifdef GERA_LOG
    { /* (diagnostics) every ~10 s: the step's input and the first entries' row 3 */
        static float acc;
        static int nlog;
        acc += dt;
        if (acc > 10.0f && nlog < 12) {
            acc = 0;
            nlog++;
            int n = eagl_matanim_count(), pick[4] = { 0, 1, n / 2, n - 1 };
            for (int q = 0; q < 4 && n > 0; q++) {
                int i = pick[q];
                const float *t = eagl_matanim_target(i);
                /* (an entry with none, e.g. its compartment out) */
                if (!t) {
                    LOG("matanim e%d: dt %.4f s, no target\n", i, dt);
                    continue;
                }
                LOG("matanim e%d: dt %.4f s, row3 %.4f %.4f, row0 %.4f %.4f\n", i, dt, t[12], t[13], t[0], t[1]);
            }
        }
    }
#endif
    if (!g_objw || g_objci < 0) return;
    float *player = pl ? pl->pos : NULL;
    WD("script: NPC proximity"); /* (profiling: its own section) */
    {                            /* GERA: the soldiers' positions for the script's NPC proximity (ParticleArea 0x15e) */
        const void **npc = g_step_npc;
        float *np = g_step_np;
        uint8_t *nkn = g_step_nkn;
        int n = eagl_chars_npc_positions(npc, np, nkn, 64);
        eagl_script_npc_positions(g_script, npc, np, nkn, n);
        /* the doors' NPC proximity (0x15e / 0x15f), every soldier until destroyed */
        const void **pid = g_step_pid;
        float *pp = g_step_pp;
        uint8_t *pal = g_step_pal, *pkn = g_step_pkn;
        int pn = eagl_chars_npc_proximity(pid, pp, pal, pkn, 64);
        eagl_objects_set_npcs(g_objw, pid, pp, pal, pkn, pn);
        eagl_script_npc_proximity(g_script, pid, pp, pkn, pn); /* the trap volumes' 0x15e / 0x15f */
        /* the placed objects' entities (composite bones with CanMove, moving mechs, a wreck's type-2 bones), the
         * thrown objects' (type 2, registered at their init, updated every pass at their matrix's translation, removed
         * with no exit) and the characters' module's (the player's guns, shells, dump objects; type 2): 0x15e / 0x15f,
         * 0x247 / 0x248 */
        {
            static uint32_t *ok;
            static float *opos;
            static uint8_t *oup;
            static int ocap;
            int want = 4096;
            if (ocap < want) {
                uint32_t *a = realloc(ok, want * sizeof(uint32_t));
                float *b = realloc(opos, want * 12);
                uint8_t *c = realloc(oup, want);
                if (a) ok = a;
                if (b) opos = b;
                if (c) oup = c;
                if (a && b && c) ocap = want;
            }
            WD("script: object proximity");
            int on = ocap ? eagl_objects_npc_entities(g_objw, ok, opos, oup, ocap) : 0;
            on = eagl_thrown_entities(ok, opos, oup, on, ocap);
            on = eagl_chars_entities(ok, opos, oup, on, ocap);
            eagl_script_obj_proximity(g_script, ok, opos, oup, on);
        }
        if (pl) {
            float e[3];
            eagl_chars_player_eye(pl->pos, pl->yaw, pl->cam_h, g_tune.cam_stand, g_tune.eye_offset, e);
            eagl_script_set_camera(g_script, e);
        }
    }
    WD("script_step"); /* (the stream update; then the script's own stage marks) */
#ifdef GERA_LOG
    uint64_t lf_t0 = sceKernelGetProcessTimeWide();
#endif
    eagl_script_step(g_script, player, use, dt, g_frame);
    /* the world update starts here: the triggers' activations above stand for the game step's bus timers and
     * proximity tick, whose scene adds are immediate (+0x13c
     * is 0 then), so their mesh systems update in this step; adds from here on are pending until the next */
    eagl_parts_world_begin(g_parts);
    eagl_chars_world_begin(); /* last step's released bullets leave the pool */
    WD("objects after script");
#ifdef GERA_LOG
    uint64_t lf_t1 = sceKernelGetProcessTimeWide();
#endif
    if (g_warp && pl) { /* the player at the NavPoint */
        g_warp = 0;
        player_spawn(pl, &g_coll, &g_tune, g_warp_pos, g_warp_yaw);
        LOG("player warped to (%.3f %.3f %.3f), yaw %.1f\n", g_warp_pos[0], g_warp_pos[1], g_warp_pos[2], g_warp_yaw);
    }
    /* the debug menu's Jump to Checkpoint, where the warp is done
     * (the loads in the game step, after the script step, as) */
    if (g_dbg.ckpt_req && pl) {
        int id = g_dbg.ckpt_req;
        g_dbg.ckpt_req = 0;
        dbg_jump_checkpoint(pl, id);
    }
    EaglCpt *c = &g_cpt[g_objci];
    WD("vehicle AI");
    if (!g_dbg.noai) eagl_vai_step(wdt * 59.94f);
#ifdef GERA_LOG
    /* (logging builds) the vehicles' state every 60 steps */
    {
        static int vd;
        if (++vd % 60 == 0) eagl_vai_describe(veh_log);
    }
#endif /* the composites': the vehicles move and pick                                                \
        * their behaviours (before their hard points' timers) */
    /* the SpinComponents made with their composites */
    eagl_spin_step();
    eagl_destr_step(wdt * 59.94f); /* the DestructableComponents' update and timers */
    WD("turrets");
    /* the turret / hard-point components' and their timers
     * (the debug menu's Stop Enemy AI holds them) */
    if (!g_dbg.noai) eagl_veh_step(wdt * 59.94f);
    WD("animated placed objects"); /* (profiling: was billed to "turrets") */
    if (eagl_objects_update(g_objw, c, wdt, player, pl && pl->grounded, g_objdirty)) {
        WD("animated placed objects: GL upload");
        const CptGpu *g = &g_gpu[g_objci];
        for (uint32_t m = 0; m < c->nmesh; m++) {
            if (!g_objdirty[m]) continue;
            /* (its vertices rewritten: the view lists' box made again) */
            if (g_mbox_ok && m < g_mbox_n) g_mbox_ok[m] = 0;
#ifdef GERA_HOST
            {
                static unsigned k;
                if (g_mbox_ok && m < g_mbox_n && ++k % 500 == 1)
                    LOG("mbox check: %u invalidations (mesh %u)\n", k, (unsigned)m);
            }
#endif
            /* (bone-local on the GPU: never rewritten) */
            if ((g_objgpu && g_objgpu[m]) || (g->dstat && g->dstat[m])) {
                g_objdirty[m] = 0;
                continue;
            }
            const EaglCptMesh *me = &c->meshes[m];
            int own = g->dofs && g->dofs[m] != DOFS_NONE; /* (its own buffers: see CptGpu) */
            uint32_t vo = own ? g->dofs[m] : g->vofs[m];
            glBindBuffer(GL_ARRAY_BUFFER, own ? g->dpos : g->pos);
            glBufferSubData(GL_ARRAY_BUFFER, vo * 12, me->count * 12, me->pos);
            glBindBuffer(GL_ARRAY_BUFFER, own ? g->denvp : g->envp);
            glBufferSubData(GL_ARRAY_BUFFER, vo * 12, me->count * 12, me->envpos ? me->envpos : me->pos);
            g_objdirty[m] = 0;
        }
        glBindBuffer(GL_ARRAY_BUFFER, 0);
    }
    WD("vehicle audio"); /* (profiling: was billed to the GL upload) */
    /* the VehicleAudioComponents (the composites' -> their, in v-blanks), after the
     * joints' matrices of this step; the listener of: player 0's node and its step */
    {
        float d[3] = { 0.0f, 0.0f, 0.0f };
        if (g_va_have)
            for (int k = 0; k < 3; k++) d[k] = g_player.pos[k] - g_va_prev[k];
        memcpy(g_va_prev, g_player.pos, 12);
        g_va_have = 1;
        snd_veh_listener(1, g_player.pos, g_player.yaw, d);
        eagl_vaudio_step(wdt * 59.94f, 1);
    }
    WD("placed-object lighting");
    olight_step(dt);
    WD("characters: npc list and viewmodel input");
    /* the living soldiers (characters drawn at their spawners until NPC AI exists) and the viewmodel */
    {
        const BpdObject *np[64];
        int nn = g_script ? eagl_script_npcs(g_script, np, 64) : 0;
        const Player *vp = pl ? pl : &g_player; /* the viewmodel follows the player's camera */
        if (pl)
            eagl_chars_vm_input(pl->cmd_speed, g_tune.strafe, pl->look_x, pl->look_y, wdt * 59.94f);
        else
            eagl_chars_vm_input(0, g_tune.strafe, 0, 0, wdt * 59.94f);
        WD("chars_update");
        float eye[3];
        eagl_chars_player_eye(vp->pos, vp->yaw, vp->cam_h, g_tune.cam_stand, g_tune.eye_offset, eye);
        WD("distortion");
        /* the distortion manager's in the world update */
        distort_step(wdt * 59.94f);
#ifdef GERA_LOG
        uint64_t lf_t2 = sceKernelGetProcessTimeWide();
#endif
        eagl_chars_update((const void *const *)np, nn, vp->pos, vp->yaw, vp->pitch, eye, g_tune.cam_stand, wdt);
        WD("mesh particles");
        /* the mesh particle systems' first pass: the scene tree's pre-order (
         * appends a parentless node as the root's last child: creation order); made by the script during play, they
         * come after the level's start objects and the characters spawned before them (GERA: after every character) */
        eagl_parts_mesh_update(g_parts, (float)(int)(wdt * 59.94f + 0.5f));
        WD("chars_physics");
#ifdef GERA_LOG
        uint64_t lf_t3 = sceKernelGetProcessTimeWide();
#endif
        eagl_chars_physics(wdt);
        /* the CharacterProxy objects', after the step */
        cproxy_step(wdt);
#ifdef GERA_LOG
        { /* (diagnostics) a long update: which stage (script + streaming, objects, characters, physics) */
            uint64_t t4 = sceKernelGetProcessTimeWide();
            if (t4 - lf_t0 > 100000)
                LOG("long update f%d (step %.1f v-blanks): script %.1f ms, objects %.1f, characters %.1f, physics %.1f\n",
                    g_frame, dt * 59.94f, (lf_t1 - lf_t0) / 1e3, (lf_t2 - lf_t1) / 1e3, (lf_t3 - lf_t2) / 1e3,
                    (t4 - lf_t3) / 1e3);
        }
#endif
        WD("chars_post_physics");
        eagl_chars_post_physics();
        WD("objects_step rest"); /* the soldiers' */
    }
    WD("lights_step");
    /* the light nodes' in the world update, v-blanks */
    eagl_lights_step(g_lights, wdt * 59.94f);
    WD("moving collision hand-off"); /* (profiling: its own section) */
#ifdef GERA_PROF
    uint64_t ho_w0 = sceKernelGetProcessTimeWide(), ho_r0 = spf_self_run_us();
#endif
    if (eagl_objects_dyncoll_version(g_objw) != g_dynver) {
        g_dynver = eagl_objects_dyncoll_version(g_objw);
        uint32_t nd = 0;
        const float *dyn = eagl_objects_dyncoll(g_objw, &nd);
        const uint32_t *db = eagl_objects_dynbody(g_objw), *df = eagl_objects_dynfilt(g_objw);
        const int32_t *dob = eagl_objects_dynobj(g_objw);
        /* only the parts written since the last hand-off, when the list says which */
        static uint32_t rng[2 * 256];
        int nr = g_ho_ok ? eagl_objects_dyn_changed(g_objw, g_ho_ver, rng, 256) : -1;
        int done = nr >= 0 && coll_update_dynamic(&g_coll, dyn, nd, db, df, dob, rng, nr);
        if (!done) coll_set_dynamic_ex(&g_coll, dyn, nd, db, df, dob);
        g_ho_ok = 1;
        g_ho_ver = g_dynver;
#ifdef GERA_PROF
        g_ho_pf[2] += done;
        /* (self-check, 1 in 64: the full hand-off into a spare world) */
        if (done && ++g_ho_pf[3] % 64 == 1) {
            CollWorld t;
            coll_init(&t);
            coll_set_dynamic_ex(&t, dyn, nd, db, df, dob);
            int bad = t.ndyn != g_coll.ndyn || t.nrun != g_coll.nrun ||
                      memcmp(t.dyn, g_coll.dyn, (size_t)t.ndyn * 48) || memcmp(t.dynbody, g_coll.dynbody, t.ndyn * 4) ||
                      memcmp(t.dynfilt, g_coll.dynfilt, t.ndyn * 4) || memcmp(t.dynobj, g_coll.dynobj, t.ndyn * 4) ||
                      (t.dyns2 && memcmp(t.dyns2, g_coll.dyns2, t.ndyn * 4)) ||
                      (t.run && memcmp(t.run, g_coll.run, t.nrun * sizeof(*t.run))) ||
                      (t.rrun && g_coll.rrun && memcmp(t.rrun, g_coll.rrun, t.nrun * sizeof(*t.rrun)));
            g_ho_pf[4]++;
            g_ho_pf[5] += bad;
            if (bad) LOG("f%d: moving collision hand-off self-check differs\n", g_frame);
            coll_free(&t);
        }
#endif
    }
#ifdef GERA_PROF
    { /* this section's wall time against the main thread's own run time in it */
        uint64_t w1 = sceKernelGetProcessTimeWide(), r1 = spf_self_run_us();
        g_ho_pf[0] += w1 - ho_w0;
        g_ho_pf[1] += r1 - ho_r0;
    }
    WD("objects_step end");
#endif
#ifdef GERA_HOST
    /* (host check, HOST_SIGHT_CHECK=1) npc_sight against npc_ray on random segments around the player (within 30 m
     * across, 6 m up and down; half of them from near the floor), every frame: blocked exactly when the nearest
     * hit is < 1 */
    {
        static int on = -1;
        static unsigned n, bad, hits;
        static uint32_t rs = 12345;
        if (on < 0) on = getenv("HOST_SIGHT_CHECK") != NULL;
        if (on && player) {
            for (int i = 0; i < 400; i++) {
                float a[3], b[3];
                for (int k = 0; k < 3; k++) {
                    rs = rs * 1664525u + 1013904223u;
                    float u = (float)(rs >> 8) / 16777216.0f - 0.5f;
                    rs = rs * 1664525u + 1013904223u;
                    float v = (float)(rs >> 8) / 16777216.0f - 0.5f;
                    a[k] = player[k] + u * (k == 2 ? 12.0f : 60.0f);
                    b[k] = player[k] + v * (k == 2 ? 12.0f : 60.0f);
                }
                if (i & 1) a[2] = player[2] + 1.0f;
                float d = 0.0f;
                int r1 = npc_ray(NULL, a, b, &d), r2 = npc_sight(NULL, a, b);
                n++;
                hits += r1 != 0;
                if ((r1 != 0) != (r2 != 0)) {
                    bad++;
                    if (bad <= 20)
                        LOG("sight check: (%.2f %.2f %.2f)-(%.2f %.2f %.2f) ray %d blocked %d\n", a[0], a[1], a[2],
                            b[0], b[1], b[2], r1, r2);
                }
            }
            if (n % 40000 == 0)
                LOG("sight check: %u rays, %u blocked, %u differ (%u moving triangles)\n", n, hits, bad,
                    (unsigned)g_coll.ndyn);
        }
    }
#endif
}

/* the soldiers' feet: the collision floor under them (GERA stands in for the Havok character proxy) */
static int npc_ground(float x, float y, float ztop, float zbot, float *z) {
    return coll_floor(&g_coll, x, y, ztop, zbot, &g_tune, z);
}
/* the soldiers' sight and the squads' cover / peek rays that need no distance: the sight bodies and the sight-blocking
 * moving triangles as npc_ray, stopped at the first hit (coll_sight_blocked: blocked exactly when coll_sight_ray's
 * nearest hit is < 1; host check HOST_SIGHT_CHECK) */
static int npc_sight(void *ctx, const float a[3], const float b[3]) {
    (void)ctx;
    COLL_RAY_TAG(4);
    int r = coll_sight_blocked(&g_coll, a, b);
    COLL_RAY_TAG(0);
    return r;
}
static int npc_sight_skip(void *ctx, const float a[3], const float b[3], int skip_obj) {
    (void)ctx;
    COLL_RAY_TAG(4);
    int r = coll_sight_blocked_skip(&g_coll, a, b, skip_obj);
    COLL_RAY_TAG(0);
    return r;
}
#if defined(GERA_LOG) && !defined(GERA_PROF)
static void ray_log_line(const char *line) {
    LOG("%s\n", line);
} /* (player.c's ray cull self-check) */
#endif
static int npc_encounter(void *ctx, const void *npc, int *team) {
    (void)ctx;
    return g_script ? eagl_script_npc_encounter(g_script, npc, team) : -1;
}
static void npc_encounter_team(void *ctx, int enc, int team) {
    (void)ctx;
    if (g_script) eagl_script_set_encounter_team(g_script, enc, team);
}
static int npc_threat_point(void *ctx, int enc, float out[3]) {
    (void)ctx;
    return g_script ? eagl_script_enc_threat_point(g_script, enc, out) : 0;
}
static int npc_cmd_point(void *ctx, int enc, int letter, float out[3]) {
    (void)ctx;
    return g_script ? eagl_script_enc_cmd_point(g_script, enc, letter, out) : 0;
}
static struct EaglSquadAI *npc_squad(void *ctx, const void *npc) {
    (void)ctx;
    return g_script ? eagl_script_npc_squad(g_script, npc) : NULL;
}
static int npc_ray(void *ctx, const float a[3], const float b[3], float *dist) {
    (void)ctx;
    COLL_RAY_TAG(4);
    int r = coll_sight_ray(&g_coll, a, b, dist);
    COLL_RAY_TAG(0);
    return r;
}
/* the bullets' Havok ray cast on a layer: the static and moving triangles */
static int bullet_ray(void *ctx, const float a[3], const float b[3], uint32_t layer, float *f, float n[3]) {
    (void)ctx;
    return coll_layer_ray(&g_coll, a, b, layer, f, n);
}
/* the eye powers (eagl_eye.c): the mixes, and the EM hack's switches in the level script */
static void eye_mix_set(void *c, uint32_t m, int slot) {
    (void)c;
    snd_mix_set(m, slot);
}
static void eye_mix_clear(void *c, uint32_t m, int slot) {
    (void)c;
    snd_mix_clear(m, slot);
}
static int eye_clear(void *c, const float a[3], const float b[3]) { /* no hit */
    float f, n[3];
    (void)c;
    return !coll_layer_ray(&g_coll, a, b, 0x1fu, &f, n);
}
static int eye_hack_find(void *c, const float L[16], float range, float fw, float fh) {
    (void)c;
    return g_script ? eagl_script_hack_find(g_script, L, range, fw, fh, eye_clear, NULL) : -1;
}
static void eye_hack_use(void *c, int t) {
    (void)c;
    if (g_script) eagl_script_hack_use(g_script, t);
}
/* the EM hack's turrets (eagl_vehicle.c:, the activation's team / layer) */
static int eye_hack_turret(void *c, const float L[16], float range, float fw, float fh) {
    (void)c;
    return eagl_veh_hack_find(L, range, fw, fh, eagl_chars_hack_clear);
}
static void eye_hack_turret_use(void *c, int t) {
    (void)c;
    eagl_veh_hack(t);
}
static void eye_hack_prompt(void *c, int t, int offer) {
    (void)c;
    if (g_script) eagl_script_hack_prompt(g_script, t, offer, eagl_chars_hand_pending());
}
/* the hack reticle's mechs (map value [0], Range, flag a = the switch target's group
 * unless already flagged) and EyeSensitive turrets (TurretRange, a = the turret target unless flagged, c =
 * team 1): their models' local boxes at their world matrices; out NULL: the On's target position
 * (the switch's, the turret's pivot) */
static int eye_hack_objs(void *c, int trig, int tur, int *found, EaglHackObj *out, int max, float pos[3]) {
    (void)c;
    if (!out) {
        if (trig >= 0) return g_script && eagl_script_ent_pos(g_script, trig, pos);
        if (tur >= 0) return eagl_veh_turret_pos(tur, pos);
        return 0;
    }
    float range = 0, trange = 0;
    eagl_eye_hack_ranges(&range, &trange);
    int n = 0;
    if (g_script && g_objw) {
        int ob[32];
        uint32_t key[32];
        uint32_t tk = trig >= 0 ? eagl_script_eye_key(g_script, trig) : 0;
        int m = eagl_script_eye_mechs(g_script, ob, key, 32);
        for (int i = 0; i < m && n < max; i++) {
            EaglHackObj *o = &out[n++];
            eagl_objects_obb_box(g_objw, ob[i], o->mn, o->mx);
            eagl_objects_matrix(g_objw, ob[i], o->M);
            o->range = range;
            o->c = 0;
            o->a = !*found && tk && key[i] == tk;
            if (o->a) *found = 1;
        }
    }
    if (g_objw) {
        int ix[16], ob[16];
        uint8_t t1[16];
        int m = eagl_veh_eye_turrets(ix, ob, t1, 16);
        for (int i = 0; i < m && n < max; i++) {
            EaglHackObj *o = &out[n++];
            /* (the turret parts' bounds class: not traced) */
            eagl_objects_model_box(g_objw, ob[i], o->mn, o->mx);
            eagl_objects_matrix(g_objw, ob[i], o->M);
            o->range = trange;
            o->c = t1[i];
            o->a = !*found && ix[i] == tur;
            if (o->a) *found = 1;
        }
    }
    return n;
}
static int pr_state(void *c, int *hack, uint32_t *text) {
    (void)c;
    return eagl_script_prompt_state(g_script, hack, text);
}
static void pr_drop(void *c) {
    (void)c;
    eagl_script_prompt_drop(g_script);
}
void eye_host_setup(void) {
    eagl_chars_set_prompt_host(pr_state, pr_drop, NULL); /* the CSA box's prompt */
    EaglEyeHost h;
    memset(&h, 0, sizeof(h));
    h.mix_set = eye_mix_set;
    h.mix_clear = eye_mix_clear;
    h.hack_find = eye_hack_find;
    h.hack_use = eye_hack_use;
    h.hack_prompt = eye_hack_prompt;
    h.hack_turret = eye_hack_turret;
    h.hack_turret_use = eye_hack_turret_use;
    eagl_chars_set_hack_objs(eye_hack_objs, NULL);
    eagl_chars_eye_host(&h);
}
static int area_ray(void *ctx, const float *a, const float *b, float *f) {
    (void)ctx;
    return eagl_script_parea_ray(g_script, a, b, f);
}
static void area_hit(void *ctx, int k, const float *pos, uint32_t *snd, uint32_t *fx) {
    (void)ctx;
    eagl_script_parea_bullet(g_script, k, pos, snd, fx);
}
/* also the hit body's owner: comp = its compartment (the streaming host's), -1 the shared .cdb (the
 * world node's), -2 a placed object's box, -3 a moving part */
static int bullet_ray_mat(void *ctx, const float a[3], const float b[3], uint32_t layer, float *f, float n[3], int *mat,
                          int *comp) {
    (void)ctx;
    uint32_t key = 0;
    int r = coll_layer_ray_key(&g_coll, a, b, layer, f, n, &key, mat, -1);
    uint32_t id = r ? coll_tri_body(&g_coll, key) : 0xffffffffu;
    int32_t ob = r ? coll_tri_obj(&g_coll, key) : -1;
    /* comp: -1 none, a compartment's chunk, -2 the placed objects' static boxes, -3 a moving part, -10 - i placed
     * object i's triangles */
    if (comp)
        *comp = !r                  ? -1
                : ob >= 0           ? -10 - ob
                : id == 0xfffffffeu ? -2
                : id >= 0x40000000u ? -3
                : id < g_coll.nb    ? g_coll.b[id].comp
                                    : -1;
    return r;
}
/* the thrown objects' world ray (a sticking detonator charge's parent): bullet_ray_mat's comp and material,
 * and a moving triangle's collision part */
static int thrown_world_ray(void *ctx, const float a[3], const float b[3], uint32_t layer, float *f, float n[3],
                            int *mat, int *comp, int *part) {
    (void)ctx;
    uint32_t key = 0;
    int r = coll_layer_ray_key(&g_coll, a, b, layer, f, n, &key, mat, -1);
    uint32_t id = r ? coll_tri_body(&g_coll, key) : 0xffffffffu;
    int32_t ob = r ? coll_tri_obj(&g_coll, key) : -1, dy = r ? coll_tri_dyn(&g_coll, key) : -1;
    *comp = !r                  ? -1
            : ob >= 0           ? -10 - ob
            : id == 0xfffffffeu ? -2
            : id >= 0x40000000u ? -3
            : id < g_coll.nb    ? g_coll.b[id].comp
                                : -1;
    *part = ob >= 0 && dy >= 0 ? eagl_objects_dyn_part(g_objw, (uint32_t)dy) : -1;
    return r;
}
static int thrown_part_frame(void *ctx, int obj, int part, float M[16]) {
    (void)ctx;
    return g_objw && eagl_objects_part_frame(g_objw, obj, part, M);
}
static int world_ray_skip(void *ctx, const float a[3], const float b[3], uint32_t layer, int skip_obj, float *f,
                          float n[3]) {
    (void)ctx;
    uint32_t key = 0;
    return coll_layer_ray_key(&g_coll, a, b, layer, f, n, &key, NULL, skip_obj);
}
/* the placed objects' side of bullets and explosions (eagl_char.c -> eagl_script.c) */
static int obj_bullet(void *ctx, int obj, const EaglObjHit *h, const float dir[3]) {
    (void)ctx;
    if (eagl_objects_is_composite(g_objw, obj)) {
        /* a bone proxy's: only the 0x2e record to the composite's handlers (+0x38 VehicleDamageMultiplier, +0x60 the
         * hit, +0x70 its normal): no material effect or decal of the
         * world's, no AI stimulus (the BasicDoors' leaves are the same proxies) */
        /* +8, +0x50 */
        if (eagl_destr_has(obj)) eagl_destr_damage(obj, h->type, h->damage, h->veh, h->attacker, h->wtype);
        eagl_impc_damage(obj, h->pos, h->n); /* ImpactComponent */
        if (eagl_script_obj_script(g_script, obj)) {
            EaglObjHit r = *h;
            float M[16];
            eagl_objects_matrix(g_objw, obj, M);
            r.sector = eagl_chars_hit_sector(dir, M + 4, M); /* (rows 1 / 0) */
            eagl_script_obj_bullet(g_script, obj, &r);
        }
        return 1;
    }
    /* CStaticObj's: the force on its body (a fixed or keyframed one here: nothing); with a script
     * (+0x100) the record as 0x2e (eagl_script_obj_bullet), then the AI stimulus(0, the bullet owner's
     * AI, the object's, 4, 6.0, 0, 2) (GERA: after the script's damage states, which do not touch it). No world
     * material effect, decal or sound: the hit is the object's either way */
    EaglObjHit r = *h;
    float M[16];
    eagl_objects_matrix(g_objw, obj, M);
    r.sector = eagl_chars_hit_sector(dir, M + 4, M); /* (rows 1 / 0) */
    if (eagl_script_obj_bullet(g_script, obj, &r)) eagl_chars_noise(h->attacker, M + 12, 4, 6.0f);
    return 1;
}
static int obj_explosion(void *ctx, const EaglExplosion *e) {
    (void)ctx;
    int got = 0;
    /* the destructible composites' bone proxies in the blast (each a target with a handler, the
     * composite's, closeable, no body: the distance from its position): the 0x2e record to the
     * composite each time (the DestructableComponent keeps the largest; the vehicle AI's CAttackState knocks once) */
    for (int i = 0; i < eagl_objects_count(g_objw); i++) {
        if (!(eagl_destr_has(i) || eagl_impc_has(i)) || !eagl_objects_alive(g_objw, i) || e->ignore_obj1 == i + 1)
            continue;
        /* the blast phantom's layer (wrecks: 3 no) */
        if (!coll_filter(34u, eagl_objects_filter(g_objw, i))) continue;
        float P[32][3];
        float M[16];
        eagl_objects_matrix(g_objw, i, M);
        int np = eagl_objects_blast_parts(g_objw, i, e->center, e->radius, P, 32);
        for (int k = 0; k < np; k++) {
            EaglExplTarget t;
            memset(&t, 0, sizeof(t));
            t.id = -1;
            memcpy(t.pos, P[k], 12);
            memcpy(t.fwd, M + 4, 12);
            t.closeable = 1;
            t.dispatch = 1;
            t.obj = i;
            EaglExplDamage d;
            if (eagl_explosion_hit(e, &t, &d) != 1) continue;
            /* +0x30 x +0x38, type +0x44, +8, +0x50 */
            eagl_destr_damage(i, d.type, d.damage, d.veh_mult, d.attacker, d.wtype);
            eagl_vai_damage_msg(i, d.type, d.pos); /* the record's +0x20: the blast's centre */
            eagl_impc_damage(i, NULL, NULL);       /* +0x60 / +0x70 left at the ctor's */
            got++;
        }
    }
    return got + eagl_script_explosion_objects(g_script, e);
}
static void mech_explode(void *ctx, const EaglExplosion *e) {
    (void)ctx;
    eagl_chars_explode(e);
}
/* the impact particles of the vehicles' ImpactComponents and of the mechanical AI */
static void impact_particles(void *ctx, uint32_t t, const float pos[3], const float n[3]) {
    (void)ctx;
    eagl_chars_impact_fx(t, pos, n);
}
static void squad_log(const char *line) {
    LOG("%s\n", line);
}
#ifdef GERA_LOG
/* (logging builds) what a blocked cover ray hits: a static section (its slot, compartment, filter value,
 * material) or a moving triangle (its placed object and filter), the hit point and the triangle */
static void squad_ray_why(const float a[3], const float b[3], char *out, int n) {
    float f = 1.0f;
    uint32_t key = 0;
    if (!coll_sight_ray_why(&g_coll, a, b, &f, &key)) {
        snprintf(out, n, "no hit found on recheck");
        return;
    }
    float d[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] }, L = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    float h[3] = { a[0] + d[0] * f, a[1] + d[1] * f, a[2] + d[2] * f };
    const float *t = coll_tri(&g_coll, key);
    int m = 0;
    if (key & COLL_DYN) {
        int32_t o = coll_tri_obj(&g_coll, key);
        m = snprintf(out, n, "dynamic tri %u obj %d '%s' filter 0x%x body 0x%x", (unsigned)(key & ~COLL_DYN), (int)o,
                     o >= 0 && g_objw ? eagl_objects_name(g_objw, o) : "-", (unsigned)coll_tri_type(&g_coll, key),
                     (unsigned)coll_tri_body(&g_coll, key));
    } else {
        const CollBody *bd = &g_coll.b[key >> COLL_SLOT_SHIFT];
        m = snprintf(out, n, "static slot %u tri %u comp %d filter 0x%x mat %d", (unsigned)(key >> COLL_SLOT_SHIFT),
                     (unsigned)(key & ((1u << COLL_SLOT_SHIFT) - 1)), bd->comp, (unsigned)bd->ftype,
                     coll_tri_material(&g_coll, key));
    }
    if (m < 0 || m >= n) return;
    snprintf(
        out + m, n - m,
        " at %.2f of %.2f m, hit (%.2f %.2f %.2f); tri (%.2f %.2f %.2f)(%.2f %.2f %.2f)(%.2f %.2f %.2f) n (%.2f %.2f %.2f)",
        f * L, L, h[0], h[1], h[2], t[0], t[1], t[2], t[3], t[4], t[5], t[6], t[7], t[8], t[9], t[10], t[11]);
}
#endif
static int pk_spawn(void *ctx, uint32_t def, const float M[16], int level, int gravity, int prot, int owner) {
    (void)ctx;
    return eagl_chars_pickup_spawn(def, M, level, gravity, prot, owner);
}
static void pk_remove(void *ctx, int h) {
    (void)ctx;
    eagl_chars_pickup_remove(h);
}
static void pk_clear(void *ctx) {
    (void)ctx;
    eagl_chars_dump_clear();
}
static void pk_msg(void *ctx, int owner, uint32_t msg) {
    (void)ctx;
    eagl_script_pickup_msg(g_script, owner, msg);
}
/* the gag actions' player side (eagl_script.h EaglPlayerHost) */
static void pl_weapon_visible(void *c, int v) {
    (void)c;
    eagl_chars_player_weapon_visible(v);
}
static void pl_tutorial(void *c, int on) {
    (void)c;
    g_tutorial = on;
    LOG("tutorial flag %d (the crouch action ignored while set)\n", on);
}
static void pl_control_type(void *c, int classic) {
    (void)c;
    /* profile +0x10 = 0 / 2, the options' auto-aim and auto-level bits (+0x38 bits 0 / 1) cleared / set, then
     * rebinds the gameplay actions from configuration 0 / 2: 2 swaps 0xd (strafe) and 0xe (turn), so
     * the left stick turns and the right stick strafes (the stick loop below). The HUD's images use the same number.
     * (GERA: both bits are left as they are: easy aim on, the auto level off by default) */
    eagl_profile_set_control_type(&g_prof, classic, 3);
    eagl_hud_set_controller_config(g_prof.b[PRF_BUTTONS]);
    LOG("control type %s (auto level %d)\n", classic ? "Classic" : "Precision", g_prof.b[PRF_AIMBITS] >> 1 & 1);
}
static void pl_invert(void *c, int inv) {
    (void)c;
    eagl_profile_set_invert(&g_prof, inv);
    LOG("look invert %d\n", inv);
}
/* Gag CameraShake */
static void pl_camera_shake(void *c, int type) {
    (void)c;
    eagl_cshake_type(type, NULL);
}
/* +0x240 bit 6 */
static void pl_invincible(void *c, int on) {
    (void)c;
    eagl_chars_player_invulnerable(on);
}
/* Action_ScreenFlash (with the every-viewport flag): the record's colour, +0xd0 = in, +0xd4 = out, +0xdc = 0
 */
static void pl_screen_flash(void *c, uint32_t argb, float in_vb, float out_vb) {
    (void)c;
    fade_set(argb, 0, 0);
    g_fade.d0 = in_vb;
    g_fade.d4 = out_vb;
}
/* the ladder / zip line (eagl_ladder.c): 0x1f7 from a LadderTrigger / ZipLineTrigger, and the player's side */
static void pl_ladder(void *c, const EaglPrompt *held) {
    (void)c;
    eagl_ladder_start(&g_lad, &g_player, &g_tune, held);
}
/* the player's matrix (+0x80, of its +0x10 node): yaw-only at the proxy position, the feet (forward
 * (-sin, cos)). AttachObjectTrigger attaches to it directly: that node has no skeleton (return 0),
 * so the original finds no AttachPoint joint and the systems follow the node's own matrix */
static int pl_root(void *c, float M[16]) {
    (void)c;
    float a = g_player.yaw * (float)M_PI / 180.0f, cs = cosf(a), sn = sinf(a);
    const float R[16] = {
        cs, sn, 0, 0, -sn, cs, 0, 0, 0, 0, 1, 0, g_player.pos[0], g_player.pos[1], g_player.pos[2], 1
    };
    memcpy(M, R, 64);
    return 1;
}
/* bit 2: grounded */
static uint32_t lad_flags(void *c) {
    (void)c;
    return eagl_chars_player_flags() | (g_player.grounded ? 4u : 0u);
}
static void lad_set_flags(void *c, uint32_t set, uint32_t clear) {
    (void)c;
    eagl_chars_player_set_flags(set, clear);
}
static void lad_fpv(void *c, int id) {
    (void)c;
    eagl_chars_fpv_telegram(id);
}
static void lad_zoom_off(void *c) {
    (void)c;
    eagl_chars_zoom_off();
}
/* with the new bits: crouched cleared, the shape kept */
static void lad_crouch(void *c) {
    (void)c;
    player_crouch_toggle(&g_player, &g_coll, eagl_chars_player_flags());
    eagl_chars_player_set_crouched(g_player.crouched);
}
static uint32_t lad_sound(void *c, uint32_t a) {
    (void)c;
    return eagl_chars_player_sound(a);
}
static void lad_sound_stop(void *c, uint32_t h) {
    (void)c;
    eagl_chars_player_sound_stop(h);
}
static void lad_rearm(void *c) {
    (void)c;
    eagl_script_prompt_rearm(g_script);
}
static void lad_step(void *c, int kind, int mat, float vol, float pitch) {
    (void)c;
    eagl_chars_player_step_sound(kind, mat, vol, pitch);
}
static void lad_log(const char *fmt, ...) {
    char b[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    LOG("%s\n", b);
    (void)b;
}
static const EaglPrompt *lad_prompt(void) {
    static EaglPrompt none;
    const EaglPrompt *r = g_script ? eagl_script_prompt(g_script) : NULL;
    return r ? r : &none;
}
static void pl_warp(void *c, const float R[9], const float p[3]) {
    (void)c;
    memcpy(g_warp_pos, p, 12);
    g_warp_yaw = atan2f(-R[3], R[4]) * 180.0f / (float)M_PI; /* the marker's second axis, as the start's */
    g_warp = 1;
}
/* NPC gags: the soldiers (eagl_char.c) and the script's directors (eagl_script.c) */
static int ng_anim(void *c, const void *npc, const char *ref, int wait) {
    (void)c;
    return eagl_chars_npc_gag_anim(npc, ref, wait);
}
static int ng_run_to(void *c, const void *npc, const float p[3], int direct) {
    (void)c;
    return eagl_chars_npc_run_to(npc, p, direct);
}
static void npc_destroyed(void *c, const void *npc) {
    (void)c;
    float p[3]; /* MSGID_IDied also reaches the doors */
    if (eagl_chars_npc_pos(npc, p))
        eagl_objects_npc_died(g_objw, npc, p);
    else
        eagl_objects_npc_died(g_objw, npc, NULL);
    eagl_script_npc_destroyed(g_script, npc);
}
static void ng_vanish(void *c, const void *npc) {
    (void)c;
    eagl_chars_npc_vanish(npc); /* the spawner's removal takes it out */
}
static void ng_flag(void *c, const void *npc, int what, int v) {
    (void)c;
    eagl_chars_npc_gag_flag(npc, what, v);
}
static void ng_end(void *c, const void *npc) {
    (void)c;
    eagl_chars_npc_gag_end(npc);
}
static void ng_start(void *c, const void *npc, const char *gag) {
    (void)c;
    eagl_chars_npc_start_gag(npc, gag);
}
static int ng_pos(void *c, const void *npc, float out[3]) {
    (void)c;
    return eagl_chars_npc_pos(npc, out);
}
static void ng_line(void *c, const void *npc, uint32_t alias) {
    (void)c;
    eagl_chars_npc_line(npc, alias);
}
static void ng_sound(void *c, const void *npc, uint32_t alias) {
    (void)c;
    eagl_chars_npc_sound(npc, alias);
}
#ifdef GERA_LOG
static void speech_log(const char *fmt, ...) { /* the speech manager's decisions (snd_speech.c) */
    if (!g_log) return;
    char b[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b - 1, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof b - 2) n = (int)sizeof b - 2;
    b[n++] = '\n';
    log_put(b, (size_t)n);
}
#endif
static int gh_start(void *c, const void *npc, const char *gag) {
    (void)c;
    return eagl_script_npc_gag(g_script, npc, gag);
}
static void gh_stop(void *c, const void *npc) {
    (void)c;
    eagl_script_npc_gag_stop(g_script, npc);
}
static void gh_event(void *c, const void *npc, int id) {
    (void)c;
    eagl_script_npc_event(g_script, npc, id);
}
static void gh_user(void *c, uint32_t msg) {
    (void)c;
    eagl_script_post_user(g_script, msg);
}
static void enc_started(void *ctx, int enc, int team, int aware) {
    (void)ctx;
    eagl_chars_encounter_start(enc, team, aware);
}
static void ck_child_made(void *ctx, int obj) { /* (GERA departure: eagl_vai_ckpt_restored) */
    (void)ctx;
    eagl_vai_ckpt_restored(obj);
}

/* ---------------------------------------------------------------- the HUD (eagl_hud.c)
 * Loaded with the level (mission and level from g_level "<m>/<m>_<l>"; the "Widescreen" tag at 960 x 544), its texture
 * pages and font atlases uploaded once; updated after the player's post-physics step; drawn last, in screen pixels: no
 * depth, texture x vertex colour (255 = 1), alpha blended. The alpha meters (aref > 0) draw with colour writes off
 * and the alpha test at aref (render state 0 / 0x01010101): their mask, kept in the stencil here, keeps
 * the quads drawn after them off those pixels. */
static GLuint g_hud_tex[32];
static int g_hud_ntex, g_hud_ok;
static Prog g_hud_prog;
static GLint g_hud_scr, g_hud_aref;
/* GPU only, the same image: the colour quads (no alpha reference: their test only
 * drops alpha-0 fragments, which their SRCALPHA / INVSRCALPHA blend would leave unchanged, and they write no stencil)
 * draw with a twin program without the discard, and a large screen-aligned colour quad is drawn as the cells of a grid
 * whose texels can show: a dropped cell's every sample (with the bilinear reach and a pixel's margin) has alpha 0.
 * The eye frame's rings on the levels with the eye (8 quads, ~60 % of the screen; 1_31: 6-7 ms GPU at 111 MHz). */
static Prog g_hud_nd;
static GLint g_hud_nd_scr;
/* the marks' program: no texture, a constant (colour writes off) */
static Prog g_hud_mk;
static GLint g_hud_mk_scr;
/* per HUD image: the summed-area table of its 8 x 8 texel blocks holding an alpha
 * > 0 texel, (bw+1) x (bh+1) (per texel, 1 MB for a 512 page, cost
 * ~7.6 ms a frame in cache misses on the Vita; the blocks' 8 KB stay in cache) */
static uint16_t *g_hud_sat[32];
#define HUD_BLK 3                                                           /* log2 of the block's side in texels */
static void hud_memo_clear(void); /* (hud_marks' kept rectangles, below) */ /* per HUD image: the summed-area table of
                                                                               its alpha > 0 texels, (w+1) x (h+1) */
enum { g_hudtrim_on = 2 };
static uint32_t g_hudtrim_total; /* cells left out (the pause test's count) */
static GLuint g_hud_vbo, g_hud_cbo, g_hud_ibo;
static const char *VS_HUD =
    "attribute vec3 aPos; attribute vec2 aUv0; attribute vec4 aCol; uniform vec2 scr;\n"
    "varying vec2 vUv0; varying vec4 vCol;\n"
    "void main() { gl_Position = vec4(aPos.x / scr.x * 2.0 - 1.0, 1.0 - aPos.y / scr.y * 2.0, 0.0, 1.0); vUv0 = aUv0; vCol = aCol; }\n";
static const char *FS_HUD =
    "uniform sampler2D tex0; uniform float aref; varying vec2 vUv0; varying vec4 vCol;\n"
    "void main() { vec4 c = texture2D(tex0, vUv0) * vCol; if (aref >= 0.0) { if (!(c.a * 255.0 > aref)) discard; }\n"
    "  else if (!(c.a > 0.0)) discard; gl_FragColor = c; }\n";
static const char *FS_HUD_ND = "uniform sampler2D tex0; varying vec2 vUv0; varying vec4 vCol;\n"
                               "void main() { gl_FragColor = texture2D(tex0, vUv0) * vCol; }\n";
static const char *FS_HUD_MK = "void main() { gl_FragColor = vec4(0.0); }\n";
static void hud_log(const char *s) {
    LOG("%s\n", s);
}
/* the HUD's panels: an action pressed this frame (the Vita's buttons by the Xbox positions: 18 Accept = cross,
 * 19 Cancel = circle; the gameplay actions as the controls use them), a dismissed message's action into the level */
static uint32_t g_pad_pressed;
/* the debug menu's Take Screenshot: the frame as ux0:data/GERA/shot<n>.bmp (24-bit, bottom row first) */
/* the bound framebuffer's (0, 0, w, h) as a 24-bit BMP; alpha_as_grey: each pixel's alpha as grey (the shadow atlases)
 */
static int bmp_dump(const char *path, int w, int h, int alpha_as_grey) {
    uint8_t *px = malloc((size_t)w * h * 4);
    if (!px) return 0;
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
    FILE *f = fopen(path, "wb");
    if (f) {
        uint32_t row = (uint32_t)w * 3, size = 54 + row * h;
        uint8_t hd[54] = { 'B', 'M' };
        memcpy(hd + 2, &size, 4);
        hd[10] = 54;
        hd[14] = 40;
        int32_t ww = w, hh = h;
        memcpy(hd + 18, &ww, 4);
        memcpy(hd + 22, &hh, 4);
        hd[26] = 1;
        hd[28] = 24;
        fwrite(hd, 1, 54, f);
        uint8_t *line = malloc(row);
        for (int y = 0; line && y < h; y++) {
            for (int x = 0; x < w; x++) {
                const uint8_t *p = px + ((size_t)y * w + x) * 4;
                if (alpha_as_grey)
                    line[x * 3] = line[x * 3 + 1] = line[x * 3 + 2] = p[3];
                else {
                    line[x * 3] = p[2];
                    line[x * 3 + 1] = p[1];
                    line[x * 3 + 2] = p[0];
                }
            }
            fwrite(line, 1, row, f);
        }
        free(line);
        fclose(f);
    }
    free(px);
    return f != NULL;
}
static void screenshot(void) {
    char path[96];
    snprintf(path, sizeof(path), DATA_ROOT "shot%d.bmp", g_shot_n++);
    if (bmp_dump(path, W, H, 0)) LOG("screenshot: %s (refraction diagnostics mode %d)\n", path, g_refr_dbg);
}
static int hud_pressed(int a) {
    /* (the Xbox ControllerConfigs give Action the image of ActionR / Accept (A) and Crouch that of Cancel (B); GERA
     * draws them as the PS2's cross / circle, the Vita's buttons below) */
    static const uint32_t B[20] = { SCE_CTRL_RTRIGGER,
                                    SCE_CTRL_TRIANGLE,
                                    SCE_CTRL_LTRIGGER,
                                    SCE_CTRL_CROSS,
                                    SCE_CTRL_SQUARE,
                                    SCE_CTRL_CROSS,
                                    SCE_CTRL_LTRIGGER,
                                    0,
                                    0,
                                    0,
                                    0,
                                    0,
                                    0,
                                    0,
                                    0,
                                    0,
                                    SCE_CTRL_CIRCLE,
                                    0,
                                    SCE_CTRL_CROSS,
                                    SCE_CTRL_CIRCLE };
    return a >= 0 && a < 20 && B[a] && (g_pad_pressed & B[a]) != 0;
}
static void hud_post(uint32_t msg) {
    if (g_script) eagl_script_post_user(g_script, msg);
}
static uint32_t hud_play(uint32_t alias) {
    return snd_play(alias, NULL);
}
static int hud_waypoint(void *ctx, float pos[3], int *type) {
    return eagl_script_waypoint((const EaglScript *)ctx, pos, type);
}
/* ---------------------------------------------------------------- the pause menu (eagl_ui.h / eagl_apt.h).
 * The original runs its menus in EA's Apt player: the level's AptObject
 * "PauseMenu" (FlashFile pgmain.swf on every campaign level) loaded on Start, its movies from
 * DATA/SHARED/UI/FE (<name>.big), drawn last over the frozen frame. */
/* +1: the menu holds the game (sub-state 2: the original skips the world) */
static int g_paused;
static int g_ui_ok;          /* the runtime and the level's AptObject are there */
static char g_pause_swf[64]; /* its FlashFile */
static int g_ui_exit = -1;   /* an exit state from the menu, handled by the main loop */
static int g_ui_dirty;       /* the profile's options changed in the menu (saved when it closes: GERA) */
static int g_quit_req;       /* the menu's Quit: back to the front end (1_99) */
static int g_restart_fresh;  /* Restart Level: from the level's start (no save point) */
static Prog g_apt_prog;
static GLint g_apt_scr, g_apt_add;
static GLuint g_apt_vbo, g_apt_cbo;
#ifdef GERA_PROF
/* (profile builds) the pause menu's open, frame by frame: its file reads (from the
 * card or the cache), bitmap uploads, the open call and the menu's draw */
static uint64_t g_uip_rd_us, g_uip_tx_us, g_uip_open_us, g_uip_draw_us, g_uip_t0;
static uint32_t g_uip_rd_n, g_uip_rd_b, g_uip_tx_n;
static int g_uip_frames = -1, g_uip_opens;
#endif
/* the UI's files (the Flash movies' .big: pgmain, snPause, the option screens, the libraries) are read once
 * and kept: the runtime frees a movie when its menu closes (apt_stop), and each pause used to read pgmain.big and
 * scr/snPause.big from the card again, ~40-65 ms a file on the Vita however small. The caller
 * gets its own malloc'd copy of the same bytes, as from the card (game data does not change while the game runs). Only
 * the main thread runs the UI. The reads themselves are unbuffered (newlib's 1 KB buffer split them;
 * the same bytes either way). */
typedef struct {
    char path[96];
    uint8_t *d;
    uint32_t n;
} UiFile;
static UiFile g_uif[48];
static int g_nuif;
static uint32_t g_uif_bytes;
static int ui_read(void *u, const char *path, uint8_t **data, uint32_t *size) {
    (void)u;
#ifdef GERA_PROF
    uint64_t r0 = sceKernelGetProcessTimeWide();
#endif
    int cached = 0;
    for (int i = 0; i < g_nuif; i++)
        if (!strcmp(g_uif[i].path, path)) {
            *data = malloc(g_uif[i].n ? g_uif[i].n : 1);
            if (!*data) return -1;
            memcpy(*data, g_uif[i].d, g_uif[i].n);
            *size = g_uif[i].n;
            cached = 1;
            break;
        }
    if (!cached) {
        char p[256];
        snprintf(p, sizeof p, DATA_ROOT "DATA/SHARED/UI/FE/%s", path);
        FILE *f = fopen(p, "rb");
        if (!f) {
            LOG("ui: %s not found\n", p);
            return -1;
        }
        setvbuf(f, NULL, _IONBF, 0);
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        *data = n > 0 ? malloc((size_t)n) : NULL;
        if (!*data) {
            fclose(f);
            return -1;
        }
        *size = (uint32_t)fread(*data, 1, (size_t)n, f);
        fclose(f);
        /* kept: files up to 1 MB, 8 MB in all (the UI's are tens of KB) */
        if (g_nuif < (int)(sizeof g_uif / sizeof g_uif[0]) && strlen(path) < sizeof g_uif[0].path &&
            *size <= (1u << 20) && g_uif_bytes + *size <= (8u << 20)) {
            uint8_t *k = malloc(*size ? *size : 1);
            if (k) {
                memcpy(k, *data, *size);
                snprintf(g_uif[g_nuif].path, sizeof g_uif[0].path, "%s", path);
                g_uif[g_nuif].d = k;
                g_uif[g_nuif].n = *size;
                g_nuif++;
                g_uif_bytes += *size;
            }
        }
    }
#ifdef GERA_PROF
    g_uip_rd_us += sceKernelGetProcessTimeWide() - r0;
    g_uip_rd_n++;
    g_uip_rd_b += *size;
    if (g_pf && g_uip_frames >= 0) { /* (the bytes' FNV-1a: the cache must give what the card does) */
        uint32_t h = 2166136261u;
        for (uint32_t i = 0; i < *size; i++) h = (h ^ (*data)[i]) * 16777619u;
        fprintf(g_pf, "PAUSEREAD open %d (%s): %s %u bytes, fnv %08x, %.2f ms\n", g_uip_opens,
                cached ? "cache" : "card", path, (unsigned)*size, (unsigned)h,
                (sceKernelGetProcessTimeWide() - r0) / 1000.0);
    }
#endif
    return 0;
}
static int ui_tex_image(void *u, const ShpxImage *img) { /* the movies' bitmaps (DXT5): the TAR clamps them */
    (void)u;
#ifdef GERA_PROF
    uint64_t t0 = sceKernelGetProcessTimeWide();
#endif
    GLuint t = tex_upload(img);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
#ifdef GERA_PROF
    g_uip_tx_us += sceKernelGetProcessTimeWide() - t0;
    g_uip_tx_n++;
#endif
    return (int)t;
}
static int ui_tex_rgba(void *u, int handle, int w, int h, const uint8_t *rgba) { /* the text's glyph atlas */
    (void)u;
#ifdef GERA_PROF
    uint64_t t0 = sceKernelGetProcessTimeWide();
    g_uip_tx_n++;
#endif
    GLuint t = (GLuint)handle;
    if (!t) glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
#ifdef GERA_PROF
    g_uip_tx_us += sceKernelGetProcessTimeWide() - t0;
#endif
    return (int)t;
}
static void ui_tex_free(void *u, int handle) {
    (void)u;
    if (handle > 0) tex_delete((GLuint)handle);
}
/* ---- LoadSaveMgr's special keys: the hard disk device.
 * "Harddrive" is the device's name (+0x18), "DEVICE_STATUS" its status line. */
#ifndef GERA_HOST
#include <psp2/io/devctl.h>
#endif
static uint8_t *g_sgloc[2];
static long g_sgloc_n[2];
static int g_sgloc_tried;
/* a string of the save library's .loc by id. LOCH {+4 header size, +8 flags (bit 0: a LOCI table), +0xc u16
 * count, +0xe u16 the language, +0x10 the LOCL offsets}; LOCI {+8 n, +0x10 n {u16 id, u16 index}, sorted: bsearch};
 * LOCL {+0xc n, +0x10 offsets from the LOCL}: UTF-16 strings. Without a LOCI the id is the index. */
static const uint8_t *savegame_string(int f, unsigned id) { /* (the string's UTF-16LE bytes) */
    const uint8_t *d = g_sgloc[f];
    long n = g_sgloc_n[f];
    if (!d || n < 0x14 || memcmp(d, "LOCH", 4)) return NULL;
    uint32_t hs, fl, lo;
    uint16_t cnt, lang;
    memcpy(&hs, d + 4, 4);
    memcpy(&fl, d + 8, 4);
    memcpy(&cnt, d + 0xc, 2);
    memcpy(&lang, d + 0xe, 2);
    long idx = (long)id;
    if (fl & 1) {
        if ((long)hs + 0x10 > n) return NULL;
        uint32_t ni;
        memcpy(&ni, d + hs + 8, 4);
        if ((long)hs + 0x10 + 4L * ni > n) return NULL;
        long a = 0, b = (long)ni - 1;
        idx = -1;
        while (a <= b) {
            long m = (a + b) / 2;
            uint16_t mid;
            memcpy(&mid, d + hs + 0x10 + 4 * m, 2);
            if (mid == id) {
                uint16_t ix;
                memcpy(&ix, d + hs + 0x10 + 4 * m + 2, 2);
                idx = ix;
                break;
            }
            if (mid < id)
                a = m + 1;
            else
                b = m - 1;
        }
    }
    if (idx < 0 || lang >= cnt || 0x10 + 4L * cnt > n) return NULL;
    memcpy(&lo, d + 0x10 + 4 * lang, 4);
    if ((long)lo + 0x10 > n) return NULL;
    uint32_t ns;
    memcpy(&ns, d + lo + 0xc, 4);
    if ((uint32_t)idx >= ns || (long)lo + 0x10 + 4L * ns > n) return NULL;
    uint32_t so;
    memcpy(&so, d + lo + 0x10 + 4 * idx, 4);
    if ((long)lo + so + 2 > n) return NULL;
    const uint8_t *q = d + lo + so; /* (terminated inside the file, else not used) */
    for (const uint8_t *e = q; e + 1 < d + n; e += 2)
        if (!e[0] && !e[1]) return q;
    return NULL;
}
static const uint8_t *sg_string(unsigned id) { /* SaveGame.loc, then sg_misc.loc */
    if (!g_sgloc_tried) {
        g_sgloc_tried = 1;
        static const char *const F[2] = { DATA_ROOT "DATA/SAVEGAME/SaveGame.loc",
                                          DATA_ROOT "DATA/SAVEGAME/sg_misc.loc" };
        for (int i = 0; i < 2; i++) {
            FILE *fp = fopen(F[i], "rb");
            if (!fp) {
                LOG("ui: %s not found\n", F[i]);
                continue;
            }
            fseek(fp, 0, SEEK_END);
            long sz = ftell(fp);
            fseek(fp, 0, SEEK_SET);
            g_sgloc[i] = sz > 0 && sz < (1 << 20) ? malloc((size_t)sz) : NULL;
            if (g_sgloc[i] && fread(g_sgloc[i], 1, (size_t)sz, fp) == (size_t)sz)
                g_sgloc_n[i] = sz;
            else {
                free(g_sgloc[i]);
                g_sgloc[i] = NULL;
            }
            fclose(fp);
        }
    }
    const uint8_t *s = savegame_string(0, id);
    return s ? s : savegame_string(1, id);
}
static int utf16_to_utf8(const uint16_t *s, char *buf, int cap) {
    int n = 0;
    for (; *s && n < cap - 4; s++) {
        uint32_t c = *s;
        if (c < 0x80)
            buf[n++] = (char)c;
        else if (c < 0x800) {
            buf[n++] = (char)(0xc0 | c >> 6);
            buf[n++] = (char)(0x80 | (c & 63));
        } else {
            buf[n++] = (char)(0xe0 | c >> 12);
            buf[n++] = (char)(0x80 | (c >> 6 & 63));
            buf[n++] = (char)(0x80 | (c & 63));
        }
    }
    buf[n] = 0;
    return n;
}
/* "Harddrive": the name the probe copies (wcsncpy 0x3f) from the platform's device name (the hard disk {4, 0} is the
 * save library's string 0x1b, at most 0x42 bytes), U+00A0 -> ' ', then
 * puts 0x7f for characters failing iswctype(c, 0x157) (GERA: the controls below 0x20; the data is "Xbox hard disk") */
static const char *dev_name(char *buf, int cap) {
    const uint8_t *s = sg_string(0x1b);
    uint16_t w[33] = { 0 };
    for (int i = 0; s && i < 32; i++) {
        uint16_t c = (uint16_t)(s[2 * i] | s[2 * i + 1] << 8);
        if (!c) break;
        w[i] = c == 0xa0 ? 0x20 : c < 0x20 ? 0x7f : c;
    }
    utf16_to_utf8(w, buf, cap); /* (no string: the empty name) */
    return buf;
}
/* "DEVICE_STATUS" by the probe's state +0x14: 0 "SAVEGAME_FREESPACE_XBOX" (or _PLUS) with the free blocks
 * +0x98; 5 unformatted, 6 invalid; otherwise (1: not probed yet) " ". The blocks: the free bytes, at most
 * 999,999 clusters, in clusters (16 KB on the Xbox hard disk), then at most 50,000 with the PLUS flag.
 * GERA: the Vita's ux0: in Xbox 16 KB blocks, read again at most once a second (the original keeps the probe's) */
static const char *dev_status(char *buf, int cap) {
    static int state = 1;
    static uint32_t blocks;
    static int plus;
    static uint64_t at;
    uint64_t now = sceKernelGetProcessTimeWide();
    if (state == 1 || now - at > 1000000) {
        struct {
            SceOff max_size, free_size;
            SceSize cluster_size;
            void *unk;
        } info;
        memset(&info, 0, sizeof info);
        at = now;
#ifdef GERA_HOST
        if (0) { /* (the level-cycle host: no ux0:, so " ") */
#else
        if (sceIoDevctl("ux0:", 0x3001, NULL, 0, &info, sizeof info) >= 0 && info.free_size >= 0) {
#endif
            uint64_t f = (uint64_t)info.free_size, cap_b = 16384ull * 999999ull;
            blocks = (uint32_t)((f < cap_b ? f : cap_b) / 16384ull);
            plus = blocks > 50000;
            if (plus) blocks = 50000;
            state = 0;
        } else
            state = 1;
    }
    if (state != 0) {
        snprintf(buf, (size_t)cap, " ");
        return buf;
    }
    const uint16_t *f = eagl_text_get_name(plus ? "SAVEGAME_FREESPACE_XBOX_PLUS" : "SAVEGAME_FREESPACE_XBOX");
    if (!f) return NULL; /* (the original would format a NULL; GERA: the key) */
    char fmt[256];
    utf16_to_utf8(f, fmt, sizeof fmt);
    const char *p = strstr(fmt, "%d"); /* (swprintf with the one %d the strings hold) */
    if (p)
        snprintf(buf, (size_t)cap, "%.*s%u%s", (int)(p - fmt), fmt, (unsigned)blocks, p + 2);
    else
        snprintf(buf, (size_t)cap, "%s", fmt);
    return buf;
}
static const char *ui_localize(void *u, const char *key, char *buf, int cap) { /* "$KEY" */
    (void)u;
    const uint16_t *s = NULL;
    /* a key containing "Objective01".."Objective10" (strstr, in that order) names the HUD objective n
     * . Shown (+6): the text of the entry's own key (+0); not shown: "".
     * This is how snPause's "$<Mission><Level>_Objective0<j>" finds levels whose keys differ
     * (52_Objective01_LocateBomb) */
    int obj = 0;
    for (int n = 1; n <= 10 && !obj; n++) {
        char o[16];
        snprintf(o, sizeof o, "Objective%02d", n);
        if (strstr(key, o)) obj = n;
    }
    if (obj) {
        uint32_t t = 0;
        int shown = 0, done = 0;
        if (!eagl_script_objective(g_script, obj, &t, &shown, &done)) shown = 0; /* (no script: entries all clear) */
        if (shown != 1) {
            buf[0] = 0;
            return buf;
        } /* "" */
        s = eagl_text_get(t);
    } else if (!strcmp(key, "Harddrive"))
        return dev_name(buf, cap); /* (exact names) */
    else if (!strcmp(key, "DEVICE_STATUS"))
        return dev_status(buf, cap);
    else
        s = eagl_text_get_name(key);
    if (!s) return NULL;             /* the key itself, '$' included */
    utf16_to_utf8(s, buf, cap);
    return buf;
}
static void ui_trace(void *u, const char *s) {
    (void)u;
    LOG("apt: %s\n", s);
    (void)s;
}
static int ui_objective(void *u, int n, uint32_t *text, int *shown, int *done) {
    (void)u;
    return eagl_script_objective(g_script, n, text, shown, done);
}
static int ui_text_exists(void *u, uint32_t key) {
    (void)u;
    return eagl_text_get(key) != NULL;
}
/* the alias by its CRC-32 (none in the data: silent) */
static void ui_sound(void *u, const char *alias) {
    (void)u;
    uint32_t a = eagl_crc32(alias);
    if (snd_has_alias(a)) snd_play(a, NULL);
}
static int g_next_m = -1, g_next_l = -1; /* setNextLevel's (+0xb0 / +0xac) */
static void ui_exit_state(void *u, int st, int nm, int nl) {
    (void)u;
    g_ui_exit = st;
    g_next_m = nm;
    g_next_l = nl;
    LOG("ui: exit state %d (next level %d_%d)\n", st, nm, nl);
}
static void ck_path(void);
/* setProfileOptions (the controller's configuration) / invertY; setDifficultyLevel */
static void ui_options(void *u) {
    (void)u;
    if (eagl_profile_difficulty(&g_prof) == 3 && g_diff_applied >= 0 && g_diff_applied != 3) {
        /* One Life Mode chosen (put currentLevel back to 1_99's record: a new campaign from 1_3). GERA: the
         * card's checkpoint removed with it, so the new run can't continue an old one's level */
        ck_path();
        if (g_ck_path[0] && !remove(g_ck_path)) LOG("checkpoint: %s removed (One Life Mode chosen)\n", g_ck_path);
    }
    profile_apply(); /* the volumes, subtitles, difficulty (setAVOptions too) */
    /* the HUD's button images follow buttonConfig */
    eagl_hud_set_controller_config(g_prof.b[PRF_BUTTONS]);
    LOG("ui: options: buttons %d, invert %d, vibration %d, easy aim %d, auto level %d, sensitivity %.2f / %.2f\n",
        g_prof.b[PRF_BUTTONS], g_prof.b[PRF_INVERT], g_prof.b[PRF_VIBRATE], g_prof.b[PRF_AIMBITS] & 1,
        g_prof.b[PRF_AIMBITS] >> 1 & 1, eagl_profile_f(&g_prof, PRF_XSENS), eagl_profile_f(&g_prof, PRF_YSENS));
    /* GERA: every change written to the card at once (autosave) */
    profile_save();
}
static void ui_log(void *u, const char *s) {
    (void)u;
    LOG("%s\n", s);
    (void)s;
}
static const char *VS_APT =
    "attribute vec3 aPos; attribute vec2 aUv0; attribute vec4 aCol; uniform vec2 scr;\n"
    "varying vec2 vUv0; varying vec4 vCol;\n"
    "void main() { gl_Position = vec4(aPos.x / scr.x * 2.0 - 1.0, 1.0 - aPos.y / scr.y * 2.0, 0.0, 1.0); vUv0 = aUv0; vCol = aCol; }\n";
/* GouraudApt / TextureApt: (texture x) the fill colour x ColourModulator + ColourTranslate */
static const char *FS_APT = "uniform sampler2D tex0; uniform vec4 add; varying vec2 vUv0; varying vec4 vCol;\n"
                            "void main() { gl_FragColor = clamp(texture2D(tex0, vUv0) * vCol + add, 0.0, 1.0); }\n";
static void apt_prog_init(void) {
    if (g_apt_vbo) return;
    g_apt_prog = make_program(VS_APT, FS_APT);
    g_apt_scr = glGetUniformLocation(g_apt_prog.p, "scr");
    g_apt_add = glGetUniformLocation(g_apt_prog.p, "add");
    glGenBuffers(1, &g_apt_vbo);
    glGenBuffers(1, &g_apt_cbo);
}
/* Apt batches (screen pixels on 960 x 544, the texture x the vertex colour + the batch's add); their vertices are one
 * array in draw order, as eagl_apt.c's list makes them */
static void apt_tris(const AptBatch *b, int n) {
    apt_prog_init();
    int nv = 0;
    for (int i = 0; i < n; i++) nv += b[i].nv;
    if (!nv) return;
    glUseProgram(g_apt_prog.p);
    glUniform2f(g_apt_scr, 960.0f, 544.0f);
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(3);
    glBindBuffer(GL_ARRAY_BUFFER, g_apt_vbo);
    glBufferData(GL_ARRAY_BUFFER, nv * 16, b[0].xyuv, GL_DYNAMIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, (void *)0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, (void *)8);
    glBindBuffer(GL_ARRAY_BUFFER, g_apt_cbo);
    glBufferData(GL_ARRAY_BUFFER, nv * 4, b[0].rgba, GL_DYNAMIC_DRAW);
    glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, 4, (void *)0);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glDisable(GL_STENCIL_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glBlendEquation(GL_FUNC_ADD);
    glActiveTexture(GL_TEXTURE0);
    int first = 0;
    for (int i = 0; i < n; i++) {
        glBindTexture(GL_TEXTURE_2D, b[i].tex ? (GLuint)b[i].tex : g_white);
        glUniform4f(g_apt_add, b[i].add[0], b[i].add[1], b[i].add[2], b[i].add[3]);
        glDrawArrays(GL_TRIANGLES, first, b[i].nv);
        first += b[i].nv;
    }
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glUseProgram(0);
}
static void ui_draw(void) {
    const AptBatch *b;
    int n = apt_render(960, 544, &b);
    if (n > 0) apt_tris(b, n);
}
/* ---------------------------------------------------------------- the loading screen. At a level's start names the
 * background
 * "LD_<m>_<ll>0.xsh" (data\loading, the language's sub-folder first; else loading.xsh) and loads loadbar.xsh and the
 * three rings GE2load1..3; the original draws the background; then the load loop calls with
 * the progress every pass:
 *  - the bar: loadbar.xsh on the 640 x 480 screen at (217, 385 x 480 / 448), 206 x progress wide, 5 x 480 / 448 high,
 *    u 0 .. progress, colour 0x80808080 (EAGL's 0x80 = 1.0);
 *  - the rings: 32 x 32 (+-16 x the 640 / 480 x 448 scale) around (321, 80 x 480 / 448), each turned by its own angle,
 *    the counters +0.5 / +0.3 / +0.8 a pass, times 0.1904 / -0.1904 / 0.1904 radians.
 * The progress: the files' read 0 .. 0.6 (x 0.6), the twelve set-up steps 0.6 .. 0.8, the start
 * compartments 0.8 .. 1.0 ("Compartments"), then 1.0 ("Finishing").
 * GERA loads in one pass: ld_progress at its stages on the same scale (files and building up to 0.6, set-up to 0.8,
 * the start compartments to 1.0), drawn on 640 x 480 stretched to 960 x 544; the background is drawn every frame (the
 * original draws it once into each display buffer). ld_tick redraws during long stages so the rings keep turning. */
static struct {
    int on;
    GLuint bg, bar, ring[3];
    float p, acc[3];
    int nb;        /* the start compartments built */
    uint64_t last; /* the last frame's time (us) */
} g_ld;
static GLuint ld_tex(const char *name) {
    char path[160];
    snprintf(path, sizeof path, DATA_ROOT "DATA/LOADING/%s", name);
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    setvbuf(f, NULL, _IONBF, 0); /* whole file in one read, not 1 KB at a time; the same bytes */
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = n > 0 ? malloc((size_t)n) : NULL;
    if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) {
        fclose(f);
        free(b);
        return 0;
    }
    fclose(f);
    ShpxImage img;
    GLuint t = 0;
    if (!shpx_decode_index(b, (uint32_t)n, 0, &img)) {
        t = tex_upload(&img);
        glBindTexture(GL_TEXTURE_2D, t);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        shpx_free(&img);
    }
    free(b);
    return t;
}
static void apt_prog_init(void);
static void ld_quad(GLuint tex, const float xy[4][2], const float uv[4][2]) { /* 640 x 480 coordinates */
    float v[6][4];
    static const int I[6] = { 0, 1, 2, 0, 2, 3 };
    for (int k = 0; k < 6; k++) {
        v[k][0] = xy[I[k]][0] * 1.5f;
        v[k][1] = xy[I[k]][1] * (544.0f / 480.0f);
        v[k][2] = uv[I[k]][0];
        v[k][3] = uv[I[k]][1];
    }
    static const uint8_t c[6][4] = { { 255, 255, 255, 255 }, { 255, 255, 255, 255 }, { 255, 255, 255, 255 },
                                     { 255, 255, 255, 255 }, { 255, 255, 255, 255 }, { 255, 255, 255, 255 } };
    glBindTexture(GL_TEXTURE_2D, tex);
    glBindBuffer(GL_ARRAY_BUFFER, g_apt_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof v, v, GL_DYNAMIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, (void *)0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, (void *)8);
    glBindBuffer(GL_ARRAY_BUFFER, g_apt_cbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof c, c, GL_DYNAMIC_DRAW);
    glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, 4, (void *)0);
    glDrawArrays(GL_TRIANGLES, 0, 6);
}
static void ld_draw(void) {
    apt_prog_init();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, W, H);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glUseProgram(g_apt_prog.p);
    glUniform2f(g_apt_scr, 960.0f, 544.0f);
    glUniform4f(g_apt_add, 0, 0, 0, 0);
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(3);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glDisable(GL_STENCIL_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glBlendEquation(GL_FUNC_ADD);
    glActiveTexture(GL_TEXTURE0);
    const float ys = 480.0f / 448.0f; /* (640 / 640) */
    if (g_ld.bg) {                    /* the whole screen, u / v 0 .. 1 */
        static const float xy[4][2] = { { 0, 0 }, { 640, 0 }, { 640, 480 }, { 0, 480 } },
                           uv[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
        ld_quad(g_ld.bg, xy, uv);
    }
    if (g_ld.bar && g_ld.p > 0.0f) {
        float x0 = 217.0f, y0 = 385.0f * ys, x1 = 206.0f * g_ld.p + x0, y1 = 5.0f * ys + y0;
        const float xy[4][2] = { { x0, y0 }, { x1, y0 }, { x1, y1 }, { x0, y1 } },
                    uv[4][2] = { { 0, 0 }, { g_ld.p, 0 }, { g_ld.p, 1 }, { 0, 1 } };
        ld_quad(g_ld.bar, xy, uv);
    }
    static const float K[3] = { 0.19039955735206604f, -0.19039955735206604f, 0.19039955735206604f };
    for (int r = 0; r < 3; r++) {
        if (!g_ld.ring[r]) continue;
        float a = g_ld.acc[r] * K[r], c = cosf(a), sn = sinf(a);
        const float cx = 321.0f, cy = 80.0f * ys, hx = 16.0f, hy = 16.0f * ys;
        static const float S[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
        float xy[4][2];
        for (int k = 0; k < 4; k++) {
            float x = S[k][0] * hx, y = S[k][1] * hy;
            xy[k][0] = x * c - y * sn + cx;
            xy[k][1] = x * sn + y * c + cy;
        }
        static const float uv[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
        ld_quad(g_ld.ring[r], xy, uv);
    }
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glUseProgram(0);
    mem_overlay_draw(); /* (the debug menu's memory overlay) */
    vglSwapBuffers(GL_FALSE);
}
static int intro_step(void);
static int g_intro_on(void);
static void ld_frame(int force) {
    static int busy; /* (ld_draw's first make_program ticks back in here) */
    if (!g_ld.on || busy) return;
    if (g_intro_on()) { /* the intro movie: a step of its loop instead */
        uint64_t now = sceKernelGetProcessTimeWide();
        float vb = g_ld.last ? (float)(now - g_ld.last) * 59.94f / 1e6f : 2.0f;
        if (vb < 1.0f) return; /* (one pass per v-blank at most, as its own loop) */
        g_ld.last = now;
        busy = 1;
        int on = intro_step();
        busy = 0;
        if (on) return;
        force = 1; /* over: the loading screen at once */
    }
    if (lds_active()) return; /* the loading screen's own thread presents it (ldscreen.c) */
    uint64_t now = sceKernelGetProcessTimeWide();
    float vb = g_ld.last ? (float)(now - g_ld.last) * 59.94f / 1e6f : 1.0f;
    if (!force && vb < 2.0f) return; /* (at most 30 frames a second: the load goes on meanwhile) */
    g_ld.last = now;
    /* a pass of the load loop (a v-blank) */
    static const float STEP[3] = { 0.5f, 0.3f, 0.8f };
    if (vb > 6.0f) vb = 6.0f;
    for (int r = 0; r < 3; r++) g_ld.acc[r] += STEP[r] * vb;
    busy = 1;
    ld_draw();
    busy = 0;
}
static int g_intro_on(void) {
    return g_intro.on;
}
static void ld_begin(int mission, int level) {
    rq_direct();                               /* (rq.h: the load draws and presents itself) */
    char nm[32];
    snprintf(nm, sizeof nm, "LD_%d_%.2d0.xsh", mission, level);
    memset(&g_ld, 0, sizeof g_ld);
    g_ld.bg = ld_tex(nm);
    if (!g_ld.bg) g_ld.bg = ld_tex("loading.xsh"); /* fallback */
    g_ld.bar = ld_tex("loadbar.xsh");
    g_ld.ring[0] = ld_tex("GE2load1.xsh");
    g_ld.ring[1] = ld_tex("GE2load2.xsh");
    g_ld.ring[2] = ld_tex("GE2load3.xsh");
    g_ld.on = 1;
    LOG("loading screen: %s%s\n", nm, g_ld.bg ? "" : " (none: loading.xsh missing too)");
    ld_frame(1);
}
static void ld_progress(float p) {
    if (!g_ld.on) return;
    if (p > g_ld.p) g_ld.p = p > 1.0f ? 1.0f : p;
    lds_set_progress(g_ld.p);
    ld_frame(0);
}
/* GERA: the loading screen drawn and presented by its own thread on core 1 (ldscreen.c), so the rings keep turning
 * through the load's long single steps (shader compiles, uploads, parses); the GL path above stays for the frames
 * around it (the first, ld_end's last, level_switch's) and as the fallback */
static int ld_shpx(const char *name, ShpxImage *img) {
    char path[160];
    snprintf(path, sizeof path, DATA_ROOT "DATA/LOADING/%s", name);
    memset(img, 0, sizeof *img);
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    setvbuf(f, NULL, _IONBF, 0); /* whole file in one read, not 1 KB at a time; the same bytes */
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = n > 0 ? malloc((size_t)n) : NULL;
    int r = -1;
    if (b && fread(b, 1, (size_t)n, f) == (size_t)n) r = shpx_decode_index(b, (uint32_t)n, 0, img);
    fclose(f);
    free(b);
    if (r) memset(img, 0, sizeof *img);
    return r;
}
static void ld_thread_start(int mission, int level) {
    rq_direct(); /* (rq.h: the loading screen's thread takes the display) */
    if (!g_ld.on) return;
    char nm[32];
    snprintf(nm, sizeof nm, "LD_%d_%.2d0.xsh", mission, level);
    ShpxImage bg, bar, rg[3];
    if (ld_shpx(nm, &bg)) ld_shpx("loading.xsh", &bg);
    ld_shpx("loadbar.xsh", &bar);
    ld_shpx("GE2load1.xsh", &rg[0]);
    ld_shpx("GE2load2.xsh", &rg[1]);
    ld_shpx("GE2load3.xsh", &rg[2]);
    const ShpxImage *const rp[3] = { rg[0].pixels ? &rg[0] : NULL, rg[1].pixels ? &rg[1] : NULL,
                                     rg[2].pixels ? &rg[2] : NULL };
    int ok = lds_start(bg.pixels ? &bg : NULL, bar.pixels ? &bar : NULL, rp) == 0;
    shpx_free(&bg);
    shpx_free(&bar);
    for (int r = 0; r < 3; r++) shpx_free(&rg[r]);
    LOG("loading screen: %s\n", ok ? "its own thread (core 1)" : "drawn by the load (no display buffers)");
    if (ok) lds_set_progress(g_ld.p);
}
static void sc_frame(void); /* (the shader-caching screen between two compiles: below) */
static void ld_tick(void) {
    ld_frame(0);
    sc_frame();
}
/* 0.8 + 0.2 x the start compartments built of those queued */
static float g_ld_p_next(void) {
    int pend = g_script ? eagl_stream_pending(eagl_script_stream(g_script)) : 0;
    g_ld.nb++;
    return 0.8f + 0.2f * (float)g_ld.nb / (float)(g_ld.nb + (pend > 0 ? pend : 0));
}
static void ld_end(void) { /* the level's first frame (or the intro movie) takes over */
    rq_direct();
    if (!g_ld.on) return;
    int thr = lds_active();
    if (thr) lds_stop(); /* the last frame by GL, then the thread's buffers go back */
    g_ld.p = 1.0f;
    ld_frame(1);
    if (thr) {
        glFinish();
        sceGxmDisplayQueueFinish();
        sceDisplayWaitVblankStartMulti(2);
        lds_free();
    }
    g_ld.on = 0;
    GLuint t[5] = { g_ld.bg, g_ld.bar, g_ld.ring[0], g_ld.ring[1], g_ld.ring[2] };
    for (int i = 0; i < 5; i++)
        if (t[i]) tex_delete(t[i]);
}

/* ---------------------------------------------------------------- the debug menu (GERA: dbgmenu.h).
 * Opened from Profile Options' "Debug Menu" (the Stats entry: eagl_ui.c) in the front end and
 * in the pause menu's options list; the pad is the menu's while it is up. In the front end only the screenshot and the
 * level jump can be chosen. The switches God Mode, Infinite Reserve Ammo and Stop Enemy AI are carried over a level
 * switch (the app's "-dbg" argument); the fly camera is not. */
static void level_switch(int mission, int level, int fe);
/* the campaign in the level table's order (entries 1 .. 20), then the test level */
static const struct {
    int m, l;
    const char *name;
} DBG_LEVELS[] = {
    { 1, 3, "Fort Knox (1_3)" },      { 1, 20, "Auric 1 (1_20)" },      { 1, 21, "Auric 2 (1_21)" },
    { 1, 30, "Hong Kong 1 (1_30)" },  { 1, 31, "Hong Kong 2 (1_31)" },  { 1, 32, "Hong Kong 3 (1_32)" },
    { 1, 33, "Hong Kong 4 (1_33)" },  { 1, 40, "Midas 1 (1_40)" },      { 1, 41, "Midas 2 (1_41)" },
    { 1, 50, "Hoover Dam 1 (1_50)" }, { 1, 51, "Hoover Dam 2 (1_51)" }, { 1, 52, "Hoover Dam 3 (1_52)" },
    { 1, 55, "Hoover Dam 4 (1_55)" }, { 1, 56, "Hoover Dam 5 (1_56)" }, { 1, 80, "Octopus 1 (1_80)" },
    { 1, 81, "Octopus 2 (1_81)" },    { 1, 90, "Crab Key 1 (1_90)" },   { 1, 91, "Crab Key 2 (1_91)" },
    { 1, 10, "Spectre 1 (1_10)" },    { 1, 11, "Spectre 2 (1_11)" },    { 1, 4, "Test Level (1_4)" },
};
static int dbg_level_on_card(int m, int l) {
    char path[128];
    struct stat st;
    snprintf(path, sizeof path, DATA_ROOT "DATA/%d/%d_%d/level.viv", m, m, l);
    return !stat(path, &st);
}
/* the next campaign level on the card after the one played (after the last: the front end); 0 none */
static int dbg_next_level(int *m, int *l) {
    int cm, cl;
    level_ids(&cm, &cl);
    int n = (int)(sizeof DBG_LEVELS / sizeof DBG_LEVELS[0]) - 1; /* (not the test level) */
    int i = 0;
    while (i < n && !(DBG_LEVELS[i].m == cm && DBG_LEVELS[i].l == cl)) i++;
    if (i >= n) return 0;
    for (i++; i < n; i++)
        if (dbg_level_on_card(DBG_LEVELS[i].m, DBG_LEVELS[i].l)) {
            *m = DBG_LEVELS[i].m;
            *l = DBG_LEVELS[i].l;
            return 1;
        }
    *m = 1;
    *l = 99;
    return 1;
}
static void dbg_apply(void) {
    eagl_chars_debug_set(g_dbg.god, g_dbg.ammo, g_dbg.noai);
    eagl_eye_debug_infinite(g_dbg.eye);
}
static void dbg_switch_level(int m, int l) {
    if (g_ui_dirty) {
        g_ui_dirty = 0;
        profile_save();
    } /* (the menu's options, as when it closes) */
    level_switch(m, l, 0);
}
/* a weapon's folder as a name: a few by hand, the rest split at their capitals ("AssaultRifle" -> "Assault Rifle") */
static void dbg_weapon_name(const char *folder, char *out, int cap) {
    static const char *const N[][2] = {
        { "DEagle", "Desert Eagle" }, { "GrenadeHE", "HE Grenade" }, { "RPG", "RPG" }, { "P90", "P90" }
    };
    for (unsigned i = 0; i < sizeof N / sizeof N[0]; i++)
        if (!strcmp(folder, N[i][0])) {
            snprintf(out, (size_t)cap, "%s", N[i][1]);
            return;
        }
    int n = 0;
    for (const char *c = folder; *c && n < cap - 2; c++) {
        if (c != folder && *c >= 'A' && *c <= 'Z' && c[-1] >= 'a' && c[-1] <= 'z') out[n++] = ' ';
        out[n++] = *c;
    }
    out[n] = 0;
}
static int dbg_enabled(void *u, int i) {
    (void)u;
    switch (i) {
        case DBG_SCREENSHOT: return 1;
        case DBG_LEVEL: return g_dbg.nlv > 0;
        case DBG_NEXT_LEVEL: {
            int m, l;
            return g_dbg.ingame && dbg_next_level(&m, &l);
        }
        case DBG_CKPT: return g_dbg.ingame && g_dbg.nck > 0 && eagl_chars_debug_can_warp();
        case DBG_WEAPON: return g_dbg.ingame && g_dbg.nwp > 0;
        case DBG_UNLOCK: return 1;
        case DBG_MEMORY: return 1;
#ifdef THIRDPERSON_EXPERIMENT
        case DBG_AVATAR:
        case DBG_THIRD: return g_dbg.ingame && eagl_chars_avatar_loaded();
#endif
        default: return g_dbg.ingame; /* the switches */
    }
}
static int dbg_nchoices(void *u, int i) {
    (void)u;
#ifdef THIRDPERSON_EXPERIMENT
    return i == DBG_LEVEL    ? g_dbg.nlv
           : i == DBG_WEAPON ? g_dbg.nwp
           : i == DBG_CKPT   ? g_dbg.nck
           : i == DBG_AVATAR ? 3
           : i == DBG_THIRD  ? 2
                             : 0;
#else
    return i == DBG_LEVEL ? g_dbg.nlv : i == DBG_WEAPON ? g_dbg.nwp : i == DBG_CKPT ? g_dbg.nck : 0;
#endif
}
static const char *dbg_choice(void *u, int i, int k) {
    (void)u;
#ifdef THIRDPERSON_EXPERIMENT
    if (i == DBG_AVATAR) {
        static const char *const AV[3] = { "Off", "Body", "Body + Head" };
        return k >= 0 && k < 3 ? AV[k] : "";
    }
    if (i == DBG_THIRD) return k == 1 ? "On" : k == 0 ? "Off" : "";
#endif
    if (i == DBG_LEVEL && k >= 0 && k < g_dbg.nlv) return g_dbg.lvname[k];
    if (i == DBG_WEAPON && k >= 0 && k < g_dbg.nwp) return g_dbg.wpname[k];
    if (i == DBG_CKPT && k >= 0 && k < g_dbg.nck) return g_dbg.ckname[k];
    return "";
}
static int dbg_state(void *u, int i) {
    (void)u;
#ifdef THIRDPERSON_EXPERIMENT
    if (i == DBG_AVATAR) return eagl_chars_avatar_get_mode();
    if (i == DBG_THIRD) return eagl_chars_avatar_get_third_person();
#endif
    /* (the choice it opens on) the save point after the last one taken */
    if (i == DBG_CKPT) {
        int cur = eagl_ckpt_savepoint(&g_ck);
        for (int k = 0; k < g_dbg.nck; k++)
            if (g_dbg.ck[k] > cur) return k;
        return 0;
    }
    return i == DBG_GOD      ? g_dbg.god
           : i == DBG_AMMO   ? g_dbg.ammo
           : i == DBG_EYE    ? g_dbg.eye
           : i == DBG_NOAI   ? g_dbg.noai
           : i == DBG_FLY    ? g_dbg.fly
           : i == DBG_MEMORY ? g_dbg.mem
                             : 0;
}
static void dbg_run(void *u, int i, int k) {
    (void)u;
    int m, l;
    switch (i) {
        case DBG_SCREENSHOT: g_dbg.shot_hide = DBG_SHOT_FRAMES; break;
        case DBG_LEVEL:
            if (k >= 0 && k < g_dbg.nlv) dbg_switch_level(g_dbg.lv[k][0], g_dbg.lv[k][1]);
            break;
        case DBG_NEXT_LEVEL:
            if (dbg_next_level(&m, &l)) dbg_switch_level(m, l);
            break;
        case DBG_CKPT: /* (done in the next game step, once the pause menu is gone) */
            if (k >= 0 && k < g_dbg.nck) {
                EaglCkjPlan plan;
                int nt;
                if (!dbg_ckjump_plan(g_dbg.ck[k], &plan, &nt)) {
                    dbg_menu_status("No floor under %s: not jumped", g_dbg.ckname[k]);
                    break;
                }
                (void)nt;
                g_dbg.ckpt_req = g_dbg.ck[k];
                LOG("debug menu: Jump to Checkpoint %d (%s) asked\n", g_dbg.ck[k], g_dbg.ckname[k]);
                dbg_menu_close();
                eagl_ui_close();
            }
            break;
        case DBG_WEAPON:
            if (k >= 0 && k < g_dbg.nwp) {
                int ok = eagl_chars_debug_spawn_weapon(g_dbg.wp[k]);
                dbg_menu_status(ok ? "Spawned: %s" : "Could not spawn %s", g_dbg.wpname[k]);
            }
            break;
        case DBG_UNLOCK: { /* (GERA's debug aid, not the original's cheats: the state bytes set seen, as getNewUnlocks
                            * leaves them, so Unlocked Content and the other lists show them open; the profile saved) */
            int n = 0;
            for (int t = 0; t < UNL_KINDS; t++)
                for (int j = 0; j < g_unlocks.n[t] && j < 32; j++)
                    if (g_prof.b[eagl_unl_state_off(t, j)] != 2) {
                        g_prof.b[eagl_unl_state_off(t, j)] = 2;
                        n++;
                    }
            if (n) profile_save();
            dbg_menu_status(n ? "Unlocked %d extras (%d art packs)" : "Everything is already unlocked", n,
                            g_unlocks.n[UNL_ART]);
        } break;
        case DBG_GOD:
            g_dbg.god ^= 1;
            dbg_apply();
            break;
        case DBG_AMMO:
            g_dbg.ammo ^= 1;
            dbg_apply();
            break;
        case DBG_EYE:
            g_dbg.eye ^= 1;
            dbg_apply();
            break;
        case DBG_NOAI:
            g_dbg.noai ^= 1;
            dbg_apply();
            break;
        case DBG_FLY:
            g_dbg.fly ^= 1;
            g_dbg.fly_init = g_dbg.fly;
            break;
        case DBG_MEMORY: g_dbg.mem ^= 1; break;
#ifdef THIRDPERSON_EXPERIMENT
        case DBG_AVATAR:
            if (k >= 0 && k < 3) {
                eagl_chars_avatar_mode(k);
                LOG("debug menu: MP avatar draw mode %d\n", k);
            }
            break;
        case DBG_THIRD:
            if (k >= 0 && k < 2) {
                eagl_chars_avatar_third_person(k);
                LOG("debug menu: third person camera %d\n", k);
            }
            break;
#endif
    }
    LOG("debug menu: %d (choice %d): god %d, ammo %d, eye %d, stop AI %d, fly %d\n", i, k, g_dbg.god, g_dbg.ammo,
        g_dbg.eye, g_dbg.noai, g_dbg.fly);
}
/* Jump to Checkpoint (eagl_ckjump.h): run in the game step after the script
 * step, where the warp is done. The streaming triggers the plan names are fired as the player's entering them fires
 * them (their requests with themselves as the senders: their load messages go out), the loads finished at once
 * the player placed at the save point's PlayerStart (as the warp), and the
 * save point taken as if entered (the checkpoint is saved after this world update, as any). What the level's script
 * would have done on the way there is skipped. */
static uint8_t *dbg_read_cdb(void *u, int32_t c, uint32_t *size) {
    (void)u;
    char n[64];
    snprintf(n, sizeof n, "%s_C_c%d.cdb", g_lvname, (int)c);
    const VivEntry *e = viv_find(&g_cv, n);
    if (!e) return NULL;
    *size = e->size;
    /* (comp.viv's main-thread handle; the reader thread has its own) */
    return viv_read(&g_cv, e);
}
static EaglStreamTrig g_ckj_t[128];
/* the plan for save point id (its streaming triggers in g_ckj_t); the PlayerStart, NULL when there is none or no floor
 * under it (1_90's SavePointLastTunnel: its PlayerStart lies outside every compartment) */
static const BpdObject *dbg_ckjump_plan(int id, EaglCkjPlan *plan, int *nt) {
    const BpdObject *ps = eagl_player_start(&g_bpd, id);
    if (!ps || !g_script) return NULL;
    static char info[4096];
    *nt = eagl_script_stream_trigs(g_script, ps->pos, g_ckj_t, 128);
    eagl_stream_viv_info(&g_cv, info, sizeof info);
    if (eagl_ckjump_plan(g_ckj_t, *nt, ps->pos, (int)g_nchunk, info, g_tune.min_floor_nz, dbg_read_cdb, NULL, plan)) {
        LOG("debug menu: Jump to Checkpoint %d (%s): no floor under its PlayerStart\n", id, ps->name);
        return NULL;
    }
    return ps;
}
static void dbg_jump_checkpoint(Player *pl, int id) {
    if (!eagl_chars_debug_can_warp()) {
        LOG("debug menu: Jump to Checkpoint %d: not now\n", id);
        return;
    }
    uint64_t t0 = sceKernelGetProcessTimeWide();
    EaglCkjPlan plan;
    int nt;
    const BpdObject *ps = dbg_ckjump_plan(id, &plan, &nt);
    if (!ps) return;
    const EaglStreamTrig *t = g_ckj_t;
    (void)nt;
    float pos[3];
    memcpy(pos, ps->pos, 12);
    float yaw = atan2f(-ps->rot[3], ps->rot[4]) * 180.0f / (float)M_PI; /* (as the start's, ck_start) */
    LOG("debug menu: Jump to Checkpoint %d: %s at (%.2f %.2f %.2f), floor %+.2f in %d compartment(s) (first c%d); %d trigger(s)\n",
        id, ps->name, pos[0], pos[1], pos[2], plan.floor_z - pos[2], plan.nfloor, (int)plan.floor[0], plan.nfire);
    for (int i = 0; i < plan.nfire; i++) {
        const EaglStreamTrig *q = &t[plan.fire[i]];
        LOG("  fire %s (%s %d %d %d; %s)\n", q->name, q->airlock ? "airlock" : "arena", (int)q->chunk[0],
            (int)q->chunk[1], (int)q->chunk[2], plan.why[i]);
        eagl_script_stream_fire_ent(g_script, q->ent, q->holds);
    }
    eagl_stream_finish(eagl_script_stream(g_script));
    player_spawn(pl, &g_coll, &g_tune, pos, yaw);
    eagl_script_savepoint_take(g_script, id);
    LOG("debug menu: Jump to Checkpoint %d done in %.0f ms: the player at (%.2f %.2f %.2f)%s\n", id,
        (double)(sceKernelGetProcessTimeWide() - t0) / 1000.0, pl->pos[0], pl->pos[1], pl->pos[2],
        pl->grounded ? ", on the floor" : ", NOT on a floor");
}
static void dbg_open(void *u) { /* eagl_ui's debug_menu: Profile Options' Debug Menu chosen */
    (void)u;
    g_dbg.nlv = 0;
    for (unsigned i = 0; i < sizeof DBG_LEVELS / sizeof DBG_LEVELS[0] && g_dbg.nlv < 24; i++)
        if (dbg_level_on_card(DBG_LEVELS[i].m, DBG_LEVELS[i].l)) {
            g_dbg.lv[g_dbg.nlv][0] = DBG_LEVELS[i].m;
            g_dbg.lv[g_dbg.nlv][1] = DBG_LEVELS[i].l;
            g_dbg.lvname[g_dbg.nlv++] = DBG_LEVELS[i].name;
        }
    g_dbg.nwp = 0;
    if (g_dbg.ingame) {
        const char *folder[16];
        g_dbg.nwp = eagl_chars_debug_weapons(g_dbg.wp, folder, 16);
        for (int i = 0; i < g_dbg.nwp; i++) dbg_weapon_name(folder[i], g_dbg.wpname[i], (int)sizeof g_dbg.wpname[i]);
    }
    g_dbg.nck = 0; /* Jump to Checkpoint: the save points with a PlayerStart */
    if (g_dbg.ingame && g_script) {
        int ids[32];
        const char *nm[32];
        int n = eagl_script_savepoints(g_script, ids, nm, 32);
        for (int k = 0; k < n; k++)
            if (eagl_player_start(&g_bpd, ids[k])) {
                g_dbg.ck[g_dbg.nck] = ids[k];
                snprintf(g_dbg.ckname[g_dbg.nck++], 28, "%s", nm[k]);
            }
    }
    static const DbgMenuHost h = { NULL, dbg_enabled, dbg_nchoices, dbg_choice, dbg_state, dbg_run };
    dbg_menu_open(&h);
    LOG("debug menu: opened (%d levels on the card, %d weapons, %d checkpoints)\n", g_dbg.nlv, g_dbg.nwp, g_dbg.nck);
}
/* Profile Options -> Vita Options: the menu's Vita Options page (dbgmenu.h GFX_*), every switch saved at once, the
 * values when the page closes */
static int gfx_enabled(void *u, int i) {
    (void)u;
    return i != GFX_REAR_DZ || g_eye_in.button == EYE_BUTTON_REAR_TOUCH; /* (the dead zone: only with rear touch) */
}
static int gfx_nchoices(void *u, int i) {
    (void)u;
    return i == GFX_MOVE_DZ || i == GFX_LOOK_DZ ? STICK_NDZ
           : i == GFX_LOOK_CURVE                ? STICK_NEXPO
           : i == GFX_EYE_BUTTON                ? EYE_NBUTTONS
           : i == GFX_REAR_DZ                   ? REAR_NDZ
                                                : 0;
}
static const char *gfx_choice(void *u, int i, int k) {
    (void)u;
    static char vb[16];
    if (i == GFX_MOVE_DZ || i == GFX_LOOK_DZ)
        snprintf(vb, sizeof vb, "%d%%", 2 * k);
    else if (i == GFX_LOOK_CURVE)
        snprintf(vb, sizeof vb, "%.1f", (double)stick_expo(k));
    else if (i == GFX_EYE_BUTTON)
        return k == EYE_BUTTON_SELECT ? "Select" : "Rear Touch";
    else if (i == GFX_REAR_DZ)
        snprintf(vb, sizeof vb, "%d%%", 5 * k);
    else
        return "";
    return vb;
}
static int gfx_state(void *u, int i) {
    (void)u;
    return i == GFX_FPS60        ? g_dbg.fps60
           : i == GFX_SHADOWS    ? g_gfx.shadows
           : i == GFX_DRS        ? g_gfx.drs
           : i == GFX_GLOW_HAZE  ? g_gfx.glow_haze
           : i == GFX_MOVE_DZ    ? stick_near(eagl_stick_tune.move_dz, stick_dz, STICK_NDZ)
           : i == GFX_LOOK_DZ    ? stick_near(eagl_stick_tune.look_dz, stick_dz, STICK_NDZ)
           : i == GFX_LOOK_CURVE ? stick_near(eagl_stick_tune.expo, stick_expo, STICK_NEXPO)
           : i == GFX_EYE_BUTTON ? g_eye_in.button
           : i == GFX_REAR_DZ    ? g_eye_in.rear_dz
                                 : 0;
}
static void gfx_run(void *u, int i, int k) {
    (void)u;
    if (i >= GFX_MOVE_DZ && i <= GFX_REAR_DZ) { /* (a value: applied at once, saved when the page closes) */
        if (k < 0 || k >= gfx_nchoices(NULL, i)) return;
        g_gfx_unsaved = 1;
        if (i == GFX_EYE_BUTTON || i == GFX_REAR_DZ) {
            if (i == GFX_EYE_BUTTON)
                g_eye_in.button = k;
            else
                g_eye_in.rear_dz = k;
            LOG("graphics options: eye power button %s, rear touch dead zone %d%%\n",
                g_eye_in.button == EYE_BUTTON_SELECT ? "Select" : "rear touch", 5 * g_eye_in.rear_dz);
            return;
        }
        if (i == GFX_MOVE_DZ)
            eagl_stick_tune.move_dz = stick_dz(k);
        else if (i == GFX_LOOK_DZ)
            eagl_stick_tune.look_dz = stick_dz(k);
        else
            eagl_stick_tune.expo = stick_expo(k);
        LOG("graphics options: sticks: move dead zone %.2f, look dead zone %.2f, look curve %.1f\n",
            (double)eagl_stick_tune.move_dz, (double)eagl_stick_tune.look_dz, (double)eagl_stick_tune.expo);
        return;
    }
    if (i == GFX_FPS60)
        g_dbg.fps60 ^= 1; /* (the main loop's pacer reads it every frame) */
    else if (i == GFX_SHADOWS)
        g_gfx.shadows ^= 1;
    else if (i == GFX_DRS)
        g_gfx.drs ^= 1;
    else if (i == GFX_GLOW_HAZE)
        g_gfx.glow_haze ^= 1;
    else
        return;
    LOG("graphics options: %s %s\n",
        i == GFX_FPS60     ? "60 FPS Mode"
        : i == GFX_SHADOWS ? "Character Shadows"
        : i == GFX_DRS     ? "Dynamic Resolution"
                           : "Glow / Heat Haze",
        gfx_state(NULL, i) ? "on" : "off");
    gfx_save();
}
static void gfx_closed(void *u) {
    (void)u;
    if (!g_gfx_unsaved) return;
    g_gfx_unsaved = 0;
    gfx_save();
}
static void gfx_open(void *u) { /* eagl_ui's graphics_menu: Profile Options' Vita Options chosen */
    (void)u;
    static const DbgMenuHost h = { NULL, gfx_enabled, gfx_nchoices, gfx_choice, gfx_state, gfx_run, gfx_closed };
    dbg_menu_open_graphics(&h);
    LOG("graphics options: menu opened\n");
}
/* the pad as the menu's keys: the d-pad or the left stick past half way, cross, circle */
static uint32_t dbg_keys(const SceCtrlData *pad) {
    uint32_t k = 0, b = pad->buttons;
    if ((b & SCE_CTRL_UP) || pad->ly < 64) k |= DBGK_UP;
    if ((b & SCE_CTRL_DOWN) || pad->ly > 192) k |= DBGK_DOWN;
    if ((b & SCE_CTRL_LEFT) || pad->lx < 64) k |= DBGK_LEFT;
    if ((b & SCE_CTRL_RIGHT) || pad->lx > 192) k |= DBGK_RIGHT;
    if (b & SCE_CTRL_CROSS) k |= DBGK_OK;
    if (b & SCE_CTRL_CIRCLE) k |= DBGK_BACK;
    return k;
}
/* the menus' drawing: the font atlas a texture, the triangles through the Apt program */
static uint32_t dbg_tex(void *u, int w, int h, const uint8_t *rgba) {
    return (uint32_t)ui_tex_rgba(u, 0, w, h, rgba);
}
static void dbg_draw(void *u, uint32_t tex, const float *xyuv, const uint8_t *rgba, int nv) {
    (void)u;
    AptBatch b = { (int)tex, nv, xyuv, rgba, { 0, 0, 0, 0 } };
    apt_tris(&b, 1);
}
/* a frame's screenshot from the menu: the first of DBG_SHOT_FRAMES frames with the menus hidden is saved (the pause
 * menu and the debug menu are left out of it; in the front end the debug menu only). 1 while they are hidden */
static int dbg_shot_frame(void) {
    if (!g_dbg.shot_hide) return 0;
    if (g_dbg.shot_hide == DBG_SHOT_FRAMES) {
        g_shot_req = 1;
        dbg_menu_status("Saved shot%d.bmp", g_shot_n); /* (screenshot()'s name for it) */
    }
    g_dbg.shot_hide--;
    return 1;
}
/* the fly camera's step: the right stick turns and looks (the profile's invert), the left stick moves along the view,
 * L / R go down / up; in units a second */
static void dbg_fly_step(const SceCtrlData *pad, float dt) {
    float ax[4] = { (pad->lx - 128) / 127.0f, (pad->ly - 128) / 127.0f, (pad->rx - 128) / 127.0f,
                    (pad->ry - 128) / 127.0f };
    for (int k = 0; k < 4; k++) { /* a dead zone of 0.2, the rest rescaled */
        float a = fabsf(ax[k]);
        ax[k] = a < 0.2f ? 0.0f : (ax[k] > 0 ? 1.0f : -1.0f) * fminf(1.0f, (a - 0.2f) / 0.8f);
    }
    const float turn = 120.0f, speed = 8.0f; /* degrees a second; units a second */
    g_dbg.fly_yaw -= ax[2] * turn * dt;
    g_dbg.fly_pitch += (g_prof.b[PRF_INVERT] ? ax[3] : -ax[3]) * turn * dt;
    g_dbg.fly_pitch = fmaxf(-89.0f, fminf(89.0f, g_dbg.fly_pitch));
    float y = g_dbg.fly_yaw * (float)M_PI / 180.0f, p = g_dbg.fly_pitch * (float)M_PI / 180.0f;
    float f[3] = { -sinf(y) * cosf(p), cosf(y) * cosf(p), sinf(p) }, r[3] = { cosf(y), sinf(y), 0.0f };
    float up = ((pad->buttons & SCE_CTRL_RTRIGGER) ? 1.0f : 0.0f) - ((pad->buttons & SCE_CTRL_LTRIGGER) ? 1.0f : 0.0f);
    for (int k = 0; k < 3; k++) g_dbg.fly_p[k] += (f[k] * -ax[1] + r[k] * ax[0] + (k == 2 ? up : 0.0f)) * speed * dt;
}

/* ---------------------------------------------------------------- the front end (1_99)
 * The original's front end is the level 1_99: its AptObject "Shell" (pgmain.swf) runs over an empty level, with the
 * profiles, the unlocks and the level table on the game side. GERA runs it in a loop of its own (fe_main): the movie,
 * its sounds and music, the intro movies; a level chosen there restarts the app on that level (level_switch). */
static char g_shell_swf[64]; /* 1_99's AptObject "Shell" FlashFile */
static int g_fe_ok;
static int fe_skip(void *ctx) {
    (void)ctx;
    return !movie_pressed(MOVIE_SKIP_SHELL);
}
static int play_movie(const char *name, MovieSkipFn skip, void *ctx);
static void fe_movie(void *u, const char *path) { /* playMovie: "data\shared\movies\THX.mpc" */
    (void)u;
    char base[64];
    if (!movie_find(path, base, sizeof base)) {
        LOG("ui: movie %s: none\n", path);
        return;
    }
    play_movie(base, fe_skip, NULL);
}
static void fe_music(void *u, int ev) { /* playMusicEvent / stopMusic */
    (void)u;
    if (ev < 0)
        snd_music_stop();
    else
        snd_music_event(ev);
    LOG("ui: music %s %d\n", ev < 0 ? "stop" : "event", ev);
}
/* the saved profiles (SAVE/<name>/DATA; the original's LoadSaveMgr enumerates the device's save games), newest first */
static int fe_plist(void *u, char names[][12], int max) {
    (void)u;
    int n = 0;
    time_t t[32];
    DIR *d = opendir(SAVE_ROOT);
    if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d)) && n < max && n < 32) {
        if (e->d_name[0] == '.' || strlen(e->d_name) > 8) continue;
        char path[160];
        struct stat st;
        EaglProfile p;
        snprintf(path, sizeof path, SAVE_ROOT "%s/DATA", e->d_name);
        if (stat(path, &st) || eagl_profile_read(&p, path)) continue;
        int k = n++;
        while (k > 0 && t[k - 1] < st.st_mtime) {
            memcpy(names[k], names[k - 1], 12);
            t[k] = t[k - 1];
            k--;
        }
        snprintf(names[k], 12, "%s", e->d_name);
        t[k] = st.st_mtime;
    }
    closedir(d);
    return n;
}
static int fe_pread(void *u, const char *name, EaglProfile *out) {
    (void)u;
    char path[160];
    snprintf(path, sizeof path, SAVE_ROOT "%s/DATA", name);
    EaglProfile p;
    int r = eagl_profile_read(&p, path);
    LOG("profile: %s %s\n", path, r ? "not read" : "read");
    if (r) return r;
    /* the device it came from */
    uint32_t dev = 0;
    memcpy(p.b + PRF_DEVICE, &dev, 4);
    *out = p;
    if (out == &g_prof) snprintf(g_prof_path, sizeof g_prof_path, "%s", path);
    return 0;
}
static int fe_pwrite(void *u, const EaglProfile *p) {
    (void)u;
    char nm[9];
    memcpy(nm, p->b + PRF_NAME, 8);
    nm[8] = 0;
    char dir[160], path[176];
    snprintf(dir, sizeof dir, SAVE_ROOT "%s", nm[0] ? nm : "DEFAULT");
    snprintf(path, sizeof path, "%s/DATA", dir);
    mkdir(SAVE_ROOT, 0777);
    mkdir(dir, 0777);
    int r = eagl_profile_write(p, path);
    LOG("profile: %s %s\n", path, r ? "could not be written" : "saved");
    return r;
}
static void fe_pnew(void *u, EaglProfile *out) { /* (GERA: easy aim on) */
    (void)u;
    eagl_profile_defaults(out, 0, cfg_has_section, NULL);
    uint32_t dev = 0;
    memcpy(out->b + PRF_DEVICE, &dev, 4);
    out->b[PRF_AIMBITS] |= 1;
}
/* (the preview) */
static void fe_volumes(void *u, float sfx, float music) {
    (void)u;
    snd_volume(sfx, music);
}
/* the profile in use: its path, volumes, options (...) */
static void fe_papplied(void *u) {
    (void)u;
    profile_path((const char *)g_prof.b + PRF_NAME);
    profile_apply();
    LOG("profile: %.8s in use (%s)\n", (const char *)g_prof.b + PRF_NAME, g_prof_path);
}
/* the movies' keyboard as the system's (eagl_ui text_begin / text_poll): sceImeDialog, Latin letters. The movies the
 * Vita reaches use it only for a profile name (the others are the online pages). The text kept is what the movies'
 * keyboard can type: letters, digits, _ - . @ and, where allowed, spaces. While it is up the front end's swaps update
 * it (FramePacer common_dialog) and the movie gets no presses. */
static struct {
    int on, spaces, max;
    SceWChar16 init[33], text[33];
} g_ime;
static int fe_text_begin(void *u, const char *text, int max, int password, int spaces) {
    (void)u;
#ifdef GERA_HOST
    (void)text, (void)max, (void)password, (void)spaces;
    return 0; /* (the host harness: the movies' own keyboard) */
#else
    static const SceWChar16 TITLE[] = { 'P', 'r', 'o', 'f', 'i', 'l', 'e', ' ', 'N', 'a', 'm', 'e', 0 };
    if (g_ime.on) return 0;
    if (max > 32) max = 32;
    int n = 0;
    for (; n < max && text[n]; n++) g_ime.init[n] = (unsigned char)text[n];
    g_ime.init[n] = 0;
    memset(g_ime.text, 0, sizeof g_ime.text);
    SceImeDialogParam p;
    sceImeDialogParamInit(&p);
    p.supportedLanguages = SCE_IME_LANGUAGE_ENGLISH;
    p.languagesForced = SCE_TRUE;
    p.type = SCE_IME_TYPE_BASIC_LATIN;
    p.textBoxMode = password ? SCE_IME_DIALOG_TEXTBOX_MODE_PASSWORD : SCE_IME_DIALOG_TEXTBOX_MODE_DEFAULT;
    p.title = TITLE;
    p.maxTextLength = (SceUInt32)max;
    p.initialText = g_ime.init;
    p.inputTextBuffer = g_ime.text;
    int r = sceImeDialogInit(&p);
    LOG("ui: system keyboard: sceImeDialogInit 0x%08x\n", (unsigned)r);
    if (r < 0) return 0;
    g_ime.on = 1;
    g_ime.spaces = spaces;
    g_ime.max = max;
    return 1;
#endif
}
static int fe_text_poll(void *u, char *out, int cap) {
    (void)u;
#ifdef GERA_HOST
    (void)out, (void)cap;
    return -1;
#else
    if (!g_ime.on) return -1;
    if (sceImeDialogGetStatus() != SCE_COMMON_DIALOG_STATUS_FINISHED) return 0;
    SceImeDialogResult res;
    memset(&res, 0, sizeof res);
    sceImeDialogGetResult(&res);
    sceImeDialogTerm();
    g_ime.on = 0;
    if (res.button != SCE_IME_DIALOG_BUTTON_ENTER) return -1;
    int n = 0;
    for (int i = 0; g_ime.text[i] && n < g_ime.max && n < cap - 1; i++) {
        SceWChar16 c = g_ime.text[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
            c == '.' || c == '@' || (c == ' ' && g_ime.spaces))
            out[n++] = (char)c;
    }
    out[n] = 0;
    return 1;
#endif
}
/* UnlockManager's objects (..., rebuilt with every level's .bpd), in the level data's
 * order: Score (a goal tier: the score it needs for this level's mission), EyePowerPercent, Level, Mission
 * (the level whose score earns it); a map's UnlockLevel / UnlockMission (the map), ArtPackUnlock ArtPack, SkinUnlock
 * skin, PowerUpUnlock PowerUp (strings), ModifierUnlock ModifierType. The integer fields are raw (type 1). Needs the
 * level's StatsTuning (the goals, eagl_stats_tuning) first. */
static void fe_unlocks(void) {
    static const struct {
        const char *cls, *field;
        int kind;
    } U[] = { { "MapUnlock", NULL, UNL_MAP },
              { "ArtPackUnlock", "ArtPack", UNL_ART },
              { "PowerUpUnlock", "PowerUp", UNL_POWERUP },
              { "SkinUnlock", "skin", UNL_SKIN },
              { "ModifierUnlock", NULL, UNL_MODIFIER } };
    int m, l;
    level_ids(&m, &l);
    memset(&g_unlocks, 0, sizeof g_unlocks);
    for (uint32_t i = 0; i < g_bpd.nobj; i++) {
        const BpdObject *o = &g_bpd.obj[i];
        for (unsigned k = 0; k < sizeof U / sizeof U[0]; k++) {
            if (strcmp(o->cls, U[k].cls)) continue;
            int t = U[k].kind, n = g_unlocks.n[t];
            if (n >= 32) break;
            uint32_t w;
            const void *v;
            if (U[k].field && (v = bpd_field(&g_bpd, o, U[k].field))) {
                memcpy(&w, v, 4);
                snprintf(g_unlocks.item[t][n].name, sizeof g_unlocks.item[t][n].name, "%s",
                         w < g_bpd.nstr ? g_bpd.strs[w] : "");
            }
            g_unlocks.item[t][n].need = eagl_stats_unlock_goal(bpd_get_int(&g_bpd, o, "Score", 0), m, l);
            g_unlocks.item[t][n].eye = bpd_get_int(&g_bpd, o, "EyePowerPercent", 0);
            g_unlocks.item[t][n].at_level = bpd_get_int(&g_bpd, o, "Level", 0);
            g_unlocks.item[t][n].at_mission = bpd_get_int(&g_bpd, o, "Mission", 0);
            if (t == UNL_MAP) {
                g_unlocks.item[t][n].level = bpd_get_int(&g_bpd, o, "UnlockLevel", 0);
                g_unlocks.item[t][n].mission = bpd_get_int(&g_bpd, o, "UnlockMission", 0);
            }
            if (t == UNL_MODIFIER) g_unlocks.item[t][n].kind = bpd_get_int(&g_bpd, o, "ModifierType", 0);
            g_unlocks.n[t]++;
        }
    }
    LOG("unlocks: %d maps, %d skins, %d power-ups, %d art packs, %d modifiers\n", g_unlocks.n[UNL_MAP],
        g_unlocks.n[UNL_SKIN], g_unlocks.n[UNL_POWERUP], g_unlocks.n[UNL_ART], g_unlocks.n[UNL_MODIFIER]);
}
/* the stats screen's: each list's new state (0 -> 1) for the items this level's score earns. The lists
 * order: maps, skins, art packs, power-ups, modifiers */
static void stats_unlocks(void *c, int score) {
    (void)c;
    static const int ORD[UNL_KINDS] = { UNL_MAP, UNL_SKIN, UNL_ART, UNL_POWERUP, UNL_MODIFIER };
    int m, l;
    level_ids(&m, &l);
    for (int k = 0; k < UNL_KINDS; k++) {
        int t = ORD[k];
        for (int i = 0; i < g_unlocks.n[t] && i < 32; i++) {
            const typeof(g_unlocks.item[0][0]) *it = &g_unlocks.item[t][i];
            if (eagl_stats_unlock_earned(&g_prof.b[eagl_unl_state_off(t, i)], 0, it->need, it->at_level, it->at_mission, l, m, score))
                LOG("stats: unlocked list %d item %d (%s, needs %d)\n", t, i, it->name, it->need);
        }
    }
}
static void stats_icon(void *c, const char *t) {
    (void)c;
    if (g_hud_ok) eagl_hud_command_name("KillIcon0", 1, 0, t);
}
static void stats_log(void *c, const char *t) {
    (void)c;
    LOG("%s\n", t);
}
static int stats_drive_by(void *c, uint32_t wtype) {
    (void)c;
    if (!(eagl_chars_player_flags() & 0x10000000u) && !g_player.px.riding) return 0;
    uint32_t g;
    if (!eagl_chars_grenade_type(&g) || g == wtype) return 0;
    LOG("stats: drive-by (%s, weapon type %08x)\n", g_player.px.riding ? "on a moving object" : "on a zip line",
        (unsigned)wtype);
    return 1;
}
static void stats_log_line(const char *t) {
    LOG("%s\n", t);
}
static int stats_tune_i(void *c, const char *name, int *v) {
    const void *p = c ? bpd_field(&g_bpd, (const BpdObject *)c, name) : NULL;
    if (!p) return 0;
    memcpy(v, p, 4);
    return 1;
}
/* the level's StatsTuning (with the .bpd) and the unlock objects; the tracker's host */
static void stats_level(void) {
    static const EaglStatsHost h = { NULL, stats_icon, stats_unlocks, stats_log, stats_drive_by };
    eagl_stats_set_host(&h);
    const BpdObject *st = bpd_find(&g_bpd, "StatsTuning", NULL);
    if (!st) LOG("stats: the level has no StatsTuning\n");
    eagl_stats_tuning(stats_tune_i, (void *)st, &g_prof);
    eagl_stats_set_cumulative(g_prof.b + PRF_STATS);
    fe_unlocks();
}

/* the UI runtime (the start-up's, as the original's Apt runtime: the font from FE/fonts.txt) and the debug menu */
static int g_ui_init_ok;
/* (the runtime keeps it: the shader-caching screen's text, bootscr.c) */
static const uint8_t *g_ui_ttf;
static void ui_startup(void) {
    /* FE/fonts.txt lists the movies' TrueType fonts */
    char fn[64] = "eurostib.ttf";
    FILE *f = fopen(DATA_ROOT "DATA/SHARED/UI/FE/fonts.txt", "rb");
    if (f) { /* (the names run together: "eurostib.ttfcomic.ttf"; the first is the movies' Eurostile) */
        char line[64] = "";
        size_t n = fread(line, 1, sizeof line - 1, f);
        line[n] = 0;
        fclose(f);
        for (size_t k = 0; k + 4 <= n; k++)
            if (!strncasecmp(line + k, ".ttf", 4)) {
                line[k + 4] = 0;
                snprintf(fn, sizeof fn, "%s", line);
                break;
            }
    }
    char path[160];
    snprintf(path, sizeof path, DATA_ROOT "DATA/SHARED/UI/FE/FONTS/%s", fn);
    uint8_t *ttf = NULL;
    uint32_t tn = 0;
    f = fopen(path, "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        ttf = n > 0 ? malloc((size_t)n) : NULL;
        if (ttf) tn = (uint32_t)fread(ttf, 1, (size_t)n, f);
        fclose(f);
    }
    if (!ttf) LOG("ui: the font %s is missing (the menu's text will not show)\n", path);
    g_ui_ttf = ttf;
    static AptHost h;
    h.read = ui_read;
    h.tex_image = ui_tex_image;
    h.tex_rgba = ui_tex_rgba;
    h.tex_free = ui_tex_free;
    h.localize = ui_localize;
    h.trace = ui_trace;
    EaglUiGame gm = { &g_prof,
                      1,
                      99,
                      eagl_profile_difficulty(&g_prof),
                      &g_tutorial,
                      ui_objective,
                      ui_text_exists,
                      ui_sound,
                      ui_exit_state,
                      ui_options,
                      ui_log,
                      NULL,
                      fe_movie,
                      fe_music,
                      fe_plist,
                      fe_pread,
                      fe_pwrite,
                      fe_pnew,
                      fe_papplied,
                      &g_unlocks,
                      fe_volumes,
                      g_gera_debug ? dbg_open : NULL,
                      gfx_open,
                      fe_text_begin,
                      fe_text_poll };
    int r = eagl_ui_init(&gm, &h, ttf, tn); /* (the font data stays with the runtime) */
    static const DbgMenuGfx dg = { NULL, dbg_tex, dbg_draw };
    if (dbg_menu_init(&dg, ttf, tn)) LOG("debug menu: no font, it will not show\n");
    g_ui_init_ok = 1;
    LOG("ui: Apt runtime up (font %s, %u bytes%s)\n", fn, tn, r ? ", not loaded" : "");
}
/* the level's AptObject "PauseMenu" (by Name; FlashFile); the runtime's game side */
static void ui_level(void) {
    int m, l;
    level_ids(&m, &l);
    EaglUiGame gm = { &g_prof,
                      m,
                      l,
                      eagl_profile_difficulty(&g_prof),
                      &g_tutorial,
                      ui_objective,
                      ui_text_exists,
                      ui_sound,
                      ui_exit_state,
                      ui_options,
                      ui_log,
                      NULL,
                      fe_movie,
                      fe_music,
                      fe_plist,
                      fe_pread,
                      fe_pwrite,
                      fe_pnew,
                      fe_papplied,
                      &g_unlocks,
                      fe_volumes,
                      g_gera_debug ? dbg_open : NULL,
                      gfx_open,
                      fe_text_begin,
                      fe_text_poll };
    g_pause_swf[0] = 0;
    g_shell_swf[0] = 0;
    for (uint32_t i = 0; i < g_bpd.nobj; i++) {
        const BpdObject *o = &g_bpd.obj[i];
        if (strcmp(o->cls, "AptObject")) continue;
        const void *pn = bpd_field(&g_bpd, o, "Name"), *pf = bpd_field(&g_bpd, o, "FlashFile");
        uint32_t sn = 0, sf = 0;
        if (pn) memcpy(&sn, pn, 4);
        if (pf) memcpy(&sf, pf, 4);
        const char *nm = sn < g_bpd.nstr ? g_bpd.strs[sn] : "", *ff = sf < g_bpd.nstr ? g_bpd.strs[sf] : "";
        /* (on a front-end level) */
        if (!strcmp(nm, "Shell")) snprintf(g_shell_swf, sizeof g_shell_swf, "%s", ff);
        if (strcmp(nm, "PauseMenu")) continue;
        snprintf(g_pause_swf, sizeof g_pause_swf, "%s", ff);
    }
    eagl_ui_set_game(&gm);
    g_ui_ok = g_ui_init_ok && g_pause_swf[0];
    g_fe_ok = g_ui_init_ok && g_shell_swf[0];
    LOG("ui: the pause menu %s%s\n", g_ui_ok ? "is " : "is not available",
        g_ui_ok ? g_pause_swf : " (no AptObject PauseMenu)");
}
static void hud_level(const Viv *lv) {
    int mission = 1, level = 0;
    const char *sl = strchr(g_level, '/'), *us = sl ? strchr(sl, '_') : NULL;
    mission = atoi(g_level);
    if (us) level = atoi(us + 1);
    /* the text tables: DATA/SHARED/LANG/Eng/shareeng.txt, then the level's <m><l>eng.txt */
    eagl_text_load(DATA_ROOT "DATA/SHARED/LANG/Eng/", "eng", mission, level, hud_log);
    g_hud_ok = !eagl_hud_load(lv, mission, level, 960.0f, 544.0f, 1, hud_log);
    if (!g_hud_ok) {
        LOG("hud: not loaded\n");
        return;
    }
    /* the level's HudEyeFrameTweakInfo / HudSniperScopeTweakInfo */
    eagl_hud_frame_tweaks(&g_bpd);
    /* the controller image map: the Xbox ControllerConfig objects (Platform 1), 20 actions each (GERA: their
     * images drawn as the PS2's in the same place on the pad, eagl_hud.c ps2_image) */
    {
        static const char *const ACT[20] = { "Shoot",    "Reload",        "Grenade",     "Action", "ActionL",
                                             "ActionR",  "ActivateScope", "ActivateEye", "Move",   "Strafe",
                                             "Turn",     "AimUpDown",     "Shield",      "MRI",    "Hack",
                                             "EyeThrow", "Crouch",        "Melee",       "Accept", "Cancel" };
        int n = 0;
        for (uint32_t i = 0; i < g_bpd.nobj; i++) {
            const BpdObject *o = &g_bpd.obj[i];
            if (strcmp(o->cls, "ControllerConfig")) continue;
            const void *pp = bpd_field(&g_bpd, o, "Platform"), *pc = bpd_field(&g_bpd, o, "Configuration");
            int32_t plat = 0, conf = 0;
            if (pp) memcpy(&plat, pp, 4);
            if (pc) memcpy(&conf, pc, 4);
            if (plat != 1) continue;
            for (int a = 0; a < 20; a++) {
                const void *f = bpd_field(&g_bpd, o, ACT[a]);
                uint32_t im = 0;
                if (f) memcpy(&im, f, 4);
                eagl_hud_image_map_add(eagl_crc32(ACT[a]), conf, im);
                n++;
            }
        }
        eagl_hud_set_controller_config(g_prof.b[PRF_BUTTONS]); /* the profile's buttonConfig */
        LOG("hud: %d controller image entries\n", n);
    }
    static EaglHudHost hh;
    hh.text = eagl_text_get;
    hh.play = hud_play;
    hh.playing = snd_playing;
    hh.peak = snd_peak;
    hh.mix_set = snd_mix_set;
    hh.mix_clear = snd_mix_clear;
    hh.rand = eagl_script_rand;
    hh.rand_ctx = g_script;
    hh.pressed = hud_pressed;
    hh.post = hud_post;
    eagl_hud_set_host(&hh);
    eagl_chars_set_waypoint(hud_waypoint, g_script);
    g_obj_font = eagl_hud_font_load(lv, g_obj_font_path); /* (its atlas joins the images uploaded below) */
    if (g_obj_font < 0) LOG("hud: ObjectivesFont '%s' not loaded: no loading text\n", g_obj_font_path);
    g_as_font = eagl_hud_font_load(lv, "EurostileLTStd12"); /* (the HUD's own, already loaded: its index) */
    if (g_as_font < 0) LOG("hud: EurostileLTStd12 not loaded: no autosave notice\n");
    g_hud_ntex = 0;
    for (int i = 0; i < eagl_hud_image_count() && i < 32; i++) {
        const EaglHudImage *im = eagl_hud_image(i);
        GLuint t;
        glGenTextures(1, &t);
        glBindTexture(GL_TEXTURE_2D, t);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, im->w, im->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, im->rgba);
        if (g_hud_ntex == 0) hud_memo_clear(); /* (the tables made again: the kept marks with them) */
        free(g_hud_sat[g_hud_ntex]);
        g_hud_sat[g_hud_ntex] = NULL;
        int bw = (im->w + (1 << HUD_BLK) - 1) >> HUD_BLK, bh = (im->h + (1 << HUD_BLK) - 1) >> HUD_BLK;
        uint16_t *sat = (size_t)bw * bh <= 65535 ? calloc((size_t)(bw + 1) * (bh + 1), sizeof(uint16_t)) : NULL;
        uint8_t *blk = sat ? calloc((size_t)bw * bh, 1) : NULL;
        /* (the trim's blocks with an alpha > 0 texel, rows top first as uploaded) */
        if (blk) {
            for (int y = 0; y < im->h; y++)
                for (int x = 0; x < im->w; x++)
                    if (im->rgba[((size_t)y * im->w + x) * 4 + 3] > 0)
                        blk[(size_t)(y >> HUD_BLK) * bw + (x >> HUD_BLK)] = 1;
            for (int y = 0; y < bh; y++) {
                uint16_t row = 0;
                for (int x = 0; x < bw; x++) {
                    row = (uint16_t)(row + blk[(size_t)y * bw + x]);
                    sat[(size_t)(y + 1) * (bw + 1) + x + 1] = (uint16_t)(sat[(size_t)y * (bw + 1) + x + 1] + row);
                }
            }
            free(blk);
            /* (no table: the image's quads are drawn untrimmed) */
        } else {
            free(sat);
            sat = NULL;
        }
        g_hud_sat[g_hud_ntex] = sat;
        g_hud_tex[g_hud_ntex++] = t;
    }
    eagl_chars_hud_bind();
    LOG("hud: mission %d level %d, %d images\n", mission, level, g_hud_ntex);
}
/* the HUD's program and buffers: made at init (see main), not on the first HUD frame */
static void hud_gl_init(void) {
    g_hud_prog = make_program(VS_HUD, FS_HUD);
    g_hud_scr = glGetUniformLocation(g_hud_prog.p, "scr");
    g_hud_aref = glGetUniformLocation(g_hud_prog.p, "aref");
    g_hud_nd = make_program(VS_HUD, FS_HUD_ND);
    {
        GLint ok = 0;
        glGetProgramiv(g_hud_nd.p, GL_LINK_STATUS, &ok);
        if (!ok) {
            LOG("shader: the HUD's no-discard twin FAILED to link; the HUD keeps its discard\n");
            g_hud_nd.p = 0;
        }
    }
    g_hud_nd_scr = g_hud_nd.p ? glGetUniformLocation(g_hud_nd.p, "scr") : -1;
    g_hud_mk = make_program(VS_HUD, FS_HUD_MK);
    {
        GLint ok = 0;
        glGetProgramiv(g_hud_mk.p, GL_LINK_STATUS, &ok);
        if (!ok) {
            LOG("shader: the HUD's mark program FAILED to link\n");
            g_hud_mk.p = 0;
        }
    }
    g_hud_mk_scr = g_hud_mk.p ? glGetUniformLocation(g_hud_mk.p, "scr") : -1;
    glGenBuffers(1, &g_hud_vbo);
    glGenBuffers(1, &g_hud_cbo);
    glGenBuffers(1, &g_hud_ibo);
    uint16_t *ix = malloc(4096 * 6 * 2);
    for (int k = 0; ix && k < 4096; k++) {
        uint16_t v0 = (uint16_t)(k * 4);
        ix[k * 6] = v0;
        ix[k * 6 + 1] = v0 + 1;
        ix[k * 6 + 2] = v0 + 2;
        ix[k * 6 + 3] = v0;
        ix[k * 6 + 4] = v0 + 2;
        ix[k * 6 + 5] = v0 + 3;
    }
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_hud_ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, 4096 * 6 * 2, ix, GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    free(ix);
}
static void hud_quads_draw(const EaglHudQuad *q, int n);
static void hud_draw(void) {
    if (!g_hud_ok) return;
    /* region +0x14 = -the shear (drawn only with the in-game camera) */
    eagl_hud_set_view_offset(-eagl_chars_shear());
    const EaglHudQuad *q;
    int n = eagl_hud_render(&q);
    PROF_MARK("draw: hud: GL (hud_quads_draw)");
    hud_quads_draw(q, n);
}
/* one axis of the test "any alpha > 0 texel of image img in texels [x0, x1] x [y0, y1]", by the 8 x 8 blocks covering
 * them: the texel range [a, b] on an axis n texels long as block indices [*b0, *b1]; 0 for an empty range (a > b: the
 * cell holds nothing for certain). A block with any such texel counts, so "none" is certain (the test only ever keeps
 * more). Texels outside the image are its edge texels, as the HUD textures' GL_CLAMP_TO_EDGE samples them: both ends
 * are clamped into the image, so a range wholly past an edge tests that edge's row / column (the scope's BlackMask
 * corners run their uvs past 1 by design: their outer cells show the edge texels, opaque black; the old "past
 * the edge = empty" marked them away). (split per axis from the old per-cell hud_sat_any; the same ranges) */
static int hud_blk_range(int a, int b, int n, int *b0, int *b1) {
    if (a > b) return 0;
    if (a < 0)
        a = 0;
    else if (a > n - 1)
        a = n - 1;
    if (b < 0)
        b = 0;
    else if (b > n - 1)
        b = n - 1;
    *b0 = a >> HUD_BLK;
    *b1 = b >> HUD_BLK;
    return 1;
}
#ifdef GERA_PROF
/* (profile builds) the old per-cell test, for hud_marks' self-check; g_hm_pf: quads walked, cells
 * walked, cells checked, cells that differ (the checks' counts: the run's) */
uint32_t g_hm_pf[4];
static int hud_sat_any_chk(int img, int x0, int y0, int x1, int y1) {
    const EaglHudImage *im = eagl_hud_image(img);
    const uint16_t *s = g_hud_sat[img];
    if (x0 > x1 || y0 > y1) return 0;
    if (x0 < 0)
        x0 = 0;
    else if (x0 > im->w - 1)
        x0 = im->w - 1;
    if (y0 < 0)
        y0 = 0;
    else if (y0 > im->h - 1)
        y0 = im->h - 1;
    if (x1 < 0)
        x1 = 0;
    else if (x1 > im->w - 1)
        x1 = im->w - 1;
    if (y1 < 0)
        y1 = 0;
    else if (y1 > im->h - 1)
        y1 = im->h - 1;
    x0 >>= HUD_BLK;
    y0 >>= HUD_BLK;
    x1 >>= HUD_BLK;
    y1 >>= HUD_BLK;
    size_t W1 = (size_t)((im->w + (1 << HUD_BLK) - 1) >> HUD_BLK) + 1;
    return s[(y1 + 1) * W1 + x1 + 1] - s[y0 * W1 + x1 + 1] - s[(y1 + 1) * W1 + x0] + s[y0 * W1 + x0] != 0;
}
#endif
static inline int hud_floor(float x) {
    int i = (int)x;
    return i - (x < (float)i);
} /* floorf for |x| < 2^31 */
/* the HUD's large colour quads drawn as they are (the same vertices: the same interpolation), with the
 * grid cells whose texels cannot show (with the bilinear reach and a pixel's margin, see g_hud_nd) marked in a stencil
 * bit first, so the GPU rejects those fragments before shading them; a mark changes nothing it covers (alpha 0 there).
 * A quad's mark bit is one of 0x02..0x80 that no earlier marked quad overlapping it holds (marks are never undone), the
 * stencil masks (aref > 0) keep bit 0x01 only (they were 0 / 1 before), the colour quads test bit 0x01 plus their own
 * mark bit. Fills hm (per quad: first mark, count, bit) and the mark rectangles (x0 y0 x1 y1); returns the mark count.
 */
typedef struct {
    int first, count;
    uint8_t bit;
} HudMark;
/* a quad's mark rectangles depend only on its image, screen box and uv box (the images' tables are fixed
 * once the HUD is up), and the eye frame's quads are the same every frame, so they are kept: the cell walk over the
 * summed-area table cost ~7.9 ms a frame on the Vita's CPU (cache misses across a 1 MB table).
 * Cleared when the tables are made again (hud init). */
typedef struct {
    uint32_t key[9];
    int n;
    float (*r)[4];
} HudMemo;
static HudMemo g_hmemo[32];
static int g_nhmemo, g_hmemo_next;
static void hud_memo_clear(void) {
    for (int i = 0; i < g_nhmemo; i++) free(g_hmemo[i].r);
    memset(g_hmemo, 0, sizeof g_hmemo);
    g_nhmemo = g_hmemo_next = 0;
}
static int hud_marks(const EaglHudQuad *q, int n, HudMark *hm, float (*mr)[4], int cap) {
    enum { CELL = 16 };
    int nm = 0, nmq = 0;
    /* the marked quads so far: their boxes, bits */
    static int mq[256];
    static float mqb[256][4];
    static uint8_t mqbit[256];
    for (int i = 0; i < n; i++) {
        const EaglHudQuad *a = &q[i];
        hm[i].first = nm;
        hm[i].count = 0;
        hm[i].bit = 0;
        if (a->aref > 0 || !(a->argb >> 24)) continue;
        float w = a->x[1] - a->x[0], h = a->y[3] - a->y[0];
        int img = a->img;
        if (!(img >= 0 && img < g_hud_ntex && g_hud_sat[img] && w >= 4 * CELL && h >= 4 * CELL && a->x[3] == a->x[0] &&
              a->x[2] == a->x[1] && a->y[1] == a->y[0] && a->y[2] == a->y[3] && a->u[3] == a->u[0] &&
              a->u[2] == a->u[1] && a->v[1] == a->v[0] && a->v[2] == a->v[3]))
            continue;
        uint8_t used = 0x01;
        for (int k = 0; k < nmq; k++)
            if (!(mqb[k][2] <= a->x[0] || mqb[k][0] >= a->x[1] || mqb[k][3] <= a->y[0] || mqb[k][1] >= a->y[3]))
                used |= mqbit[k];
        uint8_t bit = 0;
        for (int b = 1; b < 8; b++)
            if (!(used & (1 << b))) {
                bit = (uint8_t)(1 << b);
                break;
            }
        if (!bit || nmq >= 256) continue;
        uint32_t key[9];
        key[0] = (uint32_t)img;
        memcpy(&key[1], &a->x[0], 4);
        memcpy(&key[2], &a->x[1], 4);
        memcpy(&key[3], &a->y[0], 4);
        memcpy(&key[4], &a->y[3], 4);
        memcpy(&key[5], &a->u[0], 4);
        memcpy(&key[6], &a->u[1], 4);
        memcpy(&key[7], &a->v[0], 4);
        memcpy(&key[8], &a->v[3], 4);
        int hit = -1;
        for (int k = 0; k < g_nhmemo; k++)
            if (!memcmp(g_hmemo[k].key, key, sizeof key)) {
                hit = k;
                break;
            }
        if (hit >= 0) { /* the same quad as before: its rectangles again */
            const HudMemo *me = &g_hmemo[hit];
            if (nm + me->n > cap) continue;
            memcpy(mr[nm], me->r, (size_t)me->n * sizeof mr[0]);
            if (me->n) {
                hm[i].first = nm;
                hm[i].count = me->n;
                hm[i].bit = bit;
                nm += me->n;
                mq[nmq] = i;
                mqb[nmq][0] = a->x[0];
                mqb[nmq][1] = a->y[0];
                mqb[nmq][2] = a->x[1];
                mqb[nmq][3] = a->y[3];
                mqbit[nmq++] = bit;
            }
            g_hudtrim_total += (uint32_t)me->n;
            continue;
        }
        const EaglHudImage *im = eagl_hud_image(img);
        int gx = (int)ceilf(w / CELL), gy = (int)ceilf(h / CELL);
        if (gx > 64) gx = 64;
        if (gy > 64) gy = 64;
        float xs[65], ys[65], us[65], vs[65];
        for (int c = 0; c <= gx; c++) {
            xs[c] = a->x[0] + w * c / gx;
            us[c] = a->u[0] + (a->u[1] - a->u[0]) * c / gx;
        }
        for (int r = 0; r <= gy; r++) {
            ys[r] = a->y[0] + h * r / gy;
            vs[r] = a->v[0] + (a->v[3] - a->v[0]) * r / gy;
        }
        xs[gx] = a->x[1];
        us[gx] = a->u[1];
        ys[gy] = a->y[3];
        vs[gy] = a->v[3];
        float tpx = fabsf(a->u[1] - a->u[0]) * im->w / w, tpy = fabsf(a->v[3] - a->v[0]) * im->h / h;
        int mx = (int)ceilf(tpx) + 2, my = (int)ceilf(tpy) + 2;
        int first = nm;
        /* a cell's texel range is a column's range by a row's: each worked out once per column / row (the
         * same expressions as before, then hud_blk_range), and a cell is the table's four reads. The per-cell float
         * maths and calls cost ~0.8 us a cell on the Vita: 1.4 - 3 ms a frame while the eye frame scales (level start).
         */
#ifdef GERA_PROF
        static uint32_t hm_walks;
        int hm_chk = (hm_walks++ & 15) == 0;
        g_hm_pf[0]++;
        g_hm_pf[1] += (uint32_t)(gx * gy);
#endif
        const uint16_t *sat = g_hud_sat[img];
        size_t W1 = (size_t)((im->w + (1 << HUD_BLK) - 1) >> HUD_BLK) + 1;
        int cx0[64], cx1[64];
        uint8_t cok[64];
        size_t ry0[64], ry1[64];
        uint8_t rok[64];
        for (int c = 0; c < gx; c++) {
            float ua = fminf(us[c], us[c + 1]) * im->w - 0.5f, ub = fmaxf(us[c], us[c + 1]) * im->w - 0.5f;
            int b0 = 0, b1 = 0;
            cok[c] = (uint8_t)hud_blk_range(hud_floor(ua) - mx, hud_floor(ub) + 1 + mx, im->w, &b0, &b1);
            cx0[c] = b0;
            cx1[c] = b1 + 1;
        }
        for (int r = 0; r < gy; r++) {
            float va = fminf(vs[r], vs[r + 1]) * im->h - 0.5f, vb = fmaxf(vs[r], vs[r + 1]) * im->h - 0.5f;
            int b0 = 0, b1 = 0;
            rok[r] = (uint8_t)hud_blk_range(hud_floor(va) - my, hud_floor(vb) + 1 + my, im->h, &b0, &b1);
            ry0[r] = (size_t)b0 * W1;
            ry1[r] = (size_t)(b1 + 1) * W1;
        }
        for (int r = 0; r < gy; r++) {
            int run = -1; /* a row's empty cells as runs */
            const uint16_t *s0 = sat + ry0[r], *s1 = sat + ry1[r];
            for (int c = 0; c <= gx; c++) {
                int empty = 0;
                if (c < gx) empty = !(rok[r] && cok[c] && s1[cx1[c]] - s0[cx1[c]] - s1[cx0[c]] + s0[cx0[c]] != 0);
#ifdef GERA_PROF
                if (c < gx && hm_chk) { /* (the self-check: the old per-cell test, 1 walk in 16) */
                    float ua = fminf(us[c], us[c + 1]) * im->w - 0.5f, ub = fmaxf(us[c], us[c + 1]) * im->w - 0.5f;
                    float va = fminf(vs[r], vs[r + 1]) * im->h - 0.5f, vb = fmaxf(vs[r], vs[r + 1]) * im->h - 0.5f;
                    g_hm_pf[2]++;
                    if (empty != !hud_sat_any_chk(img, hud_floor(ua) - mx, hud_floor(va) - my, hud_floor(ub) + 1 + mx,
                                                  hud_floor(vb) + 1 + my))
                        g_hm_pf[3]++;
                }
#endif
                if (empty && run < 0) run = c;
                if (!empty && run >= 0) {
                    if (nm >= cap) {
                        nm = first;
                        goto none;
                    }
                    mr[nm][0] = xs[run];
                    mr[nm][1] = ys[r];
                    mr[nm][2] = xs[c];
                    mr[nm][3] = ys[r + 1];
                    nm++;
                    g_hudtrim_total += (uint32_t)(c - run);
                    run = -1;
                }
            }
        }
        if (nm > first) {
            hm[i].count = nm - first;
            hm[i].bit = bit;
            mq[nmq] = i;
            mqb[nmq][0] = a->x[0];
            mqb[nmq][1] = a->y[0];
            mqb[nmq][2] = a->x[1];
            mqb[nmq][3] = a->y[3];
            mqbit[nmq++] = bit;
        }
        { /* kept for the next frames (a quad with no empty cell too: nothing to walk again) */
            HudMemo *me = &g_hmemo[g_nhmemo < (int)(sizeof g_hmemo / sizeof g_hmemo[0])
                                       ? g_nhmemo++
                                       : g_hmemo_next++ % (int)(sizeof g_hmemo / sizeof g_hmemo[0])];
            free(me->r);
            me->r = NULL;
            me->n = 0;
            memcpy(me->key, key, sizeof key);
            if (nm > first && (me->r = malloc((size_t)(nm - first) * sizeof mr[0]))) {
                memcpy(me->r, mr[first], (size_t)(nm - first) * sizeof mr[0]);
                me->n = nm - first;
            } else if (nm > first)
                memset(me->key, 0xff, sizeof key); /* (no memory: not kept) */
        }
        continue;
    none:
        hm[i].first = nm;
        hm[i].count = 0;
    }
    (void)mq;
    return nm;
}
static void hud_quads_draw(const EaglHudQuad *q, int n) {
    if (n <= 0) return;
    if (n > 4096) n = 4096;
    /* (g_hud_nd / hud_marks) the colour quads with alpha 0 throughout left out (every fragment discarded) */
    static EaglHudQuad tq[4096];
    static HudMark hm[4096];
    static float mr[4096][4];
    int nm = 0;
    if (g_hudtrim_on && g_hud_nd.p) {
        int k = 0;
        for (int i = 0; i < n; i++) {
            if (q[i].aref <= 0 && !(q[i].argb >> 24)) {
                g_hudtrim_total++;
                continue;
            }
            tq[k++] = q[i];
        }
        q = tq;
        n = k;
        if (n <= 0) return;
        PROF_MARK("draw: hud: marks (hud_marks)");
        if (g_hudtrim_on >= 2 && g_hud_mk.p) nm = hud_marks(q, n, hm, mr, 4096 - n);
        PROF_MARK("draw: hud: GL (hud_quads_draw)");
    }
    if (!nm)
        for (int i = 0; i < n; i++) hm[i].count = 0;
    static float *v;
    static uint8_t *c;
    static int cap;
    int nv = n + nm;
    if (nv > cap) {
        free(v);
        free(c);
        v = malloc((size_t)nv * 4 * 5 * sizeof(float));
        c = malloc((size_t)nv * 16);
        cap = v && c ? nv : 0;
        if (!cap) return;
    }
    for (int i = 0; i < nm; i++) /* the marks after the quads: rectangles, no uv / colour */
        for (int k = 0; k < 4; k++) {
            float *o = v + ((n + i) * 4 + k) * 5;
            o[0] = k == 1 || k == 2 ? mr[i][2] : mr[i][0];
            o[1] = k >= 2 ? mr[i][3] : mr[i][1];
            o[2] = 0;
            o[3] = 0;
            o[4] = 0;
            memset(c + ((n + i) * 4 + k) * 4, 0, 4);
        }
    for (int i = 0; i < n; i++)
        for (int k = 0; k < 4; k++) {
            float *o = v + (i * 4 + k) * 5;
            uint8_t *cc = c + (i * 4 + k) * 4;
            o[0] = q[i].x[k];
            o[1] = q[i].y[k];
            o[2] = 0;
            o[3] = q[i].u[k];
            o[4] = q[i].v[k];
            cc[0] = (uint8_t)(q[i].argb >> 16);
            cc[1] = (uint8_t)(q[i].argb >> 8);
            cc[2] = (uint8_t)q[i].argb;
            cc[3] = (uint8_t)(q[i].argb >> 24);
        }
    if (!g_hud_vbo) hud_gl_init();
    if (g_hud_nd.p) {
        glUseProgram(g_hud_nd.p);
        glUniform2f(g_hud_nd_scr, 960.0f, 544.0f);
    }
    if (g_hud_mk.p) {
        glUseProgram(g_hud_mk.p);
        glUniform2f(g_hud_mk_scr, 960.0f, 544.0f);
    }
    glUseProgram(g_hud_prog.p);
    glUniform2f(g_hud_scr, 960.0f, 544.0f);
    GLuint cur = g_hud_prog.p;
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(3);
    glBindBuffer(GL_ARRAY_BUFFER, g_hud_vbo);
    glBufferData(GL_ARRAY_BUFFER, nv * 4 * 20, v, GL_DYNAMIC_DRAW);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 20, (void *)0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 20, (void *)12);
    glBindBuffer(GL_ARRAY_BUFFER, g_hud_cbo);
    glBufferData(GL_ARRAY_BUFFER, nv * 16, c, GL_DYNAMIC_DRAW);
    glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, 4, (void *)0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_hud_ibo);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glBlendEquation(GL_FUNC_ADD);
    glClearStencil(0);
    glStencilMask(0xff);
    glClear(GL_STENCIL_BUFFER_BIT);
    glEnable(GL_STENCIL_TEST);
    if (nm) glStencilMask(0x01); /* the masks write bit 0x01 only (values 0 / 1 as before) */
    glActiveTexture(GL_TEXTURE0);
    for (int i = 0; i < n;) {
        int j = i + 1;
        while (j < n && !hm[i].count && !hm[j].count && q[j].img == q[i].img && (q[j].aref > 0) == (q[i].aref > 0) &&
               q[j].aref == q[i].aref)
            j++;
        /* its marks: stencil bit hm.bit only, no colour, the trivial program */
        if (hm[i].count) {
            glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
            glStencilMask(hm[i].bit);
            glStencilFunc(GL_ALWAYS, hm[i].bit, 0xff);
            glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
            if (cur != g_hud_mk.p) {
                glUseProgram(g_hud_mk.p);
                cur = g_hud_mk.p;
            }
            glDrawElements(GL_TRIANGLES, hm[i].count * 6, GL_UNSIGNED_SHORT,
                           (void *)(uintptr_t)((n + hm[i].first) * 12));
            glStencilMask(0x01);
        }
        glBindTexture(GL_TEXTURE_2D, q[i].img >= 0 && q[i].img < g_hud_ntex ? g_hud_tex[q[i].img] : 0);
        if (q[i].aref > 0) { /* the mask: no colour, stencil 1 where the alpha test passes */
            glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
            glStencilFunc(GL_ALWAYS, 1, 0xff);
            glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
            if (cur != g_hud_prog.p) {
                glUseProgram(g_hud_prog.p);
                cur = g_hud_prog.p;
            }
            glUniform1f(g_hud_aref, (float)q[i].aref);
        } else {
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            /* bit 0x01 (the masks) and its own mark bit; the other quads' marks are not its business */
            glStencilFunc(GL_EQUAL, 0, nm ? 0x01 | hm[i].bit : 0xff);
            glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
            GLuint want = g_hudtrim_on && g_hud_nd.p ? g_hud_nd.p : g_hud_prog.p;
            if (cur != want) {
                glUseProgram(want);
                cur = want;
            }
            if (want == g_hud_prog.p) glUniform1f(g_hud_aref, -1.0f);
        }
        glDrawElements(GL_TRIANGLES, (j - i) * 6, GL_UNSIGNED_SHORT, (void *)(uintptr_t)(i * 12));
        i = j;
    }
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glStencilMask(0xff);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glUseProgram(0);
}

/* ---------------------------------------------------------------- particles (eagl_part.c)
 * A definition's TextureName is an .xsh of level.viv; the engine takes the file's first image (header +0x14) with
 * clamped addressing (its TAR fields set to 3). */
/* mask / cells: the particle trim (parttrim.h): the texture's alpha > 0 texels (uncompressed images) and
 * the trim polygons of its uv cells. (the cells of every definition made once at the level's load,
 * pt_cells_make, and only read after it: the particle workers trim too. Before, at a cell's first use.) */
typedef struct {
    float u0, v0, u1, v1;
    PtFit p;
} PtCell;
/* trims: a cell has a usable polygon */
static struct {
    char name[64];
    GLuint t;
    PtMask mask;
    PtCell *cell;
    int ncell, trims;
} g_ptex[256];
static int g_nptex;
static void *part_tex(void *ctx, const char *name) {
    const Viv *lv = ctx;
    for (int i = 0; i < g_nptex; i++)
        if (!strcasecmp(g_ptex[i].name, name)) return (void *)(uintptr_t)g_ptex[i].t;
    const VivEntry *e = NULL;
    for (uint32_t i = 0; i < lv->count && !e; i++)
        if (!strcasecmp(lv->entries[i].name, name)) e = &lv->entries[i];
    uint8_t *b = e ? viv_read(lv, e) : NULL;
    ShpxImage img;
    GLuint t = 0;
    PtMask pm = { 0, 0, NULL };
    if (b && !shpx_decode_index(b, e->size, 0, &img)) {
        t = upload(&img);
        /* (the trim: one level, RGBA) */
        if (!img.compressed && img.levels <= 1) pt_mask_make(&pm, img.pixels, img.width, img.height);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        tex_mip_mode(t, TEX_MIP_DEFAULT); /* the particle TAR is the constructor's: MMM_LINEAR */
        shpx_free(&img);
    } else
        LOG("particles: texture %s %s\n", name, b ? "not decoded" : "missing");
    free(b);
    if (g_nptex < 256) {
        snprintf(g_ptex[g_nptex].name, sizeof(g_ptex[0].name), "%s", name);
        g_ptex[g_nptex].mask = pm;
        g_ptex[g_nptex++].t = t;
    } else
        pt_mask_free(&pm);
    return (void *)(uintptr_t)t;
}
/* texture x vertex colour (the engine's colours are already doubled, 128 = 1), alpha test > 0 */
static const char *VS_PART = "attribute vec3 aPos; attribute vec2 aUv0; attribute vec4 aCol; uniform mat4 mvp;\n"
                             "varying vec2 vUv0; varying vec4 vCol;\n"
                             "void main() { gl_Position = mvp * vec4(aPos, 1.0); vUv0 = aUv0; vCol = aCol; }\n";
static const char *FS_PART =
    "uniform sampler2D tex0; varying vec2 vUv0; varying vec4 vCol;\n"
    "void main() { vec4 c = texture2D(tex0, vUv0) * vCol; if (!(c.a > 0.0)) discard; gl_FragColor = c; }\n";
/* the same without the a > 0 test's discard, for the blended RenderTypes (part_flush): there a fragment
 * with a = 0 leaves the target as it was (0 x src + 1 x dst for ADD / SRC_ALPHA, ONE_MINUS_SRC_ALPHA, dst + 0 x src for
 * SRC_ALPHA, ONE and dst - 0 x src for its reverse subtract; colour and alpha alike: glBlendFunc, not Separate), depth
 * writes are off and no stencil test runs, so dropping the discard changes no pixel, and a discard is costly on this
 * GPU. RenderType 3 (alpha only) is blended MAX (GERA departure, part_flush): there max(dst, 0) = dst. The decals keep
 * FS_PART. */
static const char *FS_PART_ND = "uniform sampler2D tex0; varying vec2 vUv0; varying vec4 vCol;\n"
                                "void main() { gl_FragColor = texture2D(tex0, vUv0) * vCol; }\n";
static Prog g_part_prog;
static int g_part_prog_ok;
static int g_part_quads;
/* the twin (0: none), its switch, its quads */
static Prog g_part_nd;
static int g_pnd_on = 1;
static uint32_t g_pnd_total;
static float g_part_mvp[16]; /* part_state's matrix (the twin gets it when part_flush binds it) */
static int g_part_amask;     /* the haze mask is in the destination alpha: other batches leave it alone */
/* a frame pass's quads, collected per batch in draw order, then uploaded once (vertex buffer: pos xyz + uv, colour
 * bytes; a shared index buffer of quads) and drawn batch by batch */
typedef struct {
    int first, n, rt;
    GLuint tex;
    int oct;
#ifdef GERA_PASS_PROBE
    const char *tn; /* (the probe: its TextureName) */
#endif
} PartDraw; /* oct: 8 vertices a quad (parttrim.h) */
static float *g_pv;
static uint8_t *g_pc;
static int g_pcap, g_pnv;
static PartDraw *g_pd;
static int g_npd, g_cappd;
static GLuint g_pvbo, g_pcbo, g_pibo, g_pibo8;
/* the particle vertices' ring. part_flush used to hand each pass's vertices to
 * glBufferData (GL_DYNAMIC_DRAW): vitaGL then allocates a new block, copies, and queues the old block for its garbage
 * collector, twice a flush (positions, colours). Instead two buffers are made once and kept mapped (vitaGL's
 * glMapBufferRange returns the buffer's memory itself, unsynchronised; nothing reallocates it later), and each flush
 * copies its vertices into the next free range: one copy, no allocation. A range is reused only PR_KEEP presents after
 * the frame that wrote it: vitaGL keeps up to its 3 display buffers' frames of data in flight (its own circular pool
 * relies on the same), the render thread adds one (rq.h), so 8 leaves a margin. A flush that doesn't fit falls back to
 * glBufferData as before. The GPU reads the same bytes from the same kind of memory: the same image. */
#define PR_NV (384u * 1024u) /* the ring's vertices: 7.5 MB of positions + uvs, 1.5 MB of colours */
#ifdef __vita__
#include <psp2/kernel/clib.h>
#define PR_COPY sceClibMemcpy /* (vitaGL's own copy into its buffers: vgl_fast_memcpy) */
#else
#define PR_COPY memcpy
#endif
/* 0 not made, 1 on, -1 off */
static GLuint g_prv, g_prc;
static uint8_t *g_prv_p, *g_prc_p;
static int g_pr_state;
/* flushes through the ring / through glBufferData (also declared above, for the profiler) */
static uint32_t g_pr_stat[2];
static PrRing g_pr; /* the ranges (partring.h) */
static void pr_init(void) {
    g_pr_state = -1;
#ifdef GERA_HOST
    if (getenv("HOST_PR_OFF")) {
        LOG("host: particle vertex ring off (HOST_PR_OFF)\n");
        return;
    }
#endif
    glGenBuffers(1, &g_prv);
    glGenBuffers(1, &g_prc);
    glBindBuffer(GL_ARRAY_BUFFER, g_prv);
    glBufferData(GL_ARRAY_BUFFER, PR_NV * 20, NULL, GL_DYNAMIC_DRAW);
    g_prv_p = glMapBufferRange(GL_ARRAY_BUFFER, 0, PR_NV * 20, GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
    glUnmapBuffer(GL_ARRAY_BUFFER);
    glBindBuffer(GL_ARRAY_BUFFER, g_prc);
    glBufferData(GL_ARRAY_BUFFER, PR_NV * 4, NULL, GL_DYNAMIC_DRAW);
    g_prc_p = glMapBufferRange(GL_ARRAY_BUFFER, 0, PR_NV * 4, GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
    glUnmapBuffer(GL_ARRAY_BUFFER);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    if (g_prv_p && g_prc_p) g_pr_state = 1;
    LOG("particles: vertex ring %s (%u vertices)\n", g_pr_state > 0 ? "made" : "NOT made: glBufferData per flush",
        PR_NV);
}
/* a system's quads into the vertex format: world positions (p x the system's world rows), uvs, colour bytes */
static void part_xform(const EaglPartQuad *Q0, int nq, const float *Wm, float *pv, uint8_t *pc) {
    for (int q = 0; q < nq; q++) {
        const EaglPartQuad *Q = &Q0[q];
        for (int k = 0; k < 4; k++) {
            float *o = pv + (q * 4 + k) * 5;
            const float *p = Q->p[k];
            for (int c = 0; c < 3; c++) o[c] = p[0] * Wm[c] + p[1] * Wm[4 + c] + p[2] * Wm[8 + c] + Wm[12 + c];
            o[3] = Q->uv[k][0];
            o[4] = Q->uv[k][1];
            uint8_t *cc = pc + (q * 4 + k) * 4;
            cc[0] = (uint8_t)(Q->argb >> 16);
            cc[1] = (uint8_t)(Q->argb >> 8);
            cc[2] = (uint8_t)Q->argb;
            cc[3] = (uint8_t)(Q->argb >> 24);
        }
    }
}
/* the particle trim (parttrim.h; -DGERA_PART_TRIM=OFF: none). The level view's pass sets the eye, the
 * forward axis and the pixels a unit at depth 1 (pt_view); a batch whose texture has a mask and one of whose quads has
 * a trim polygon for its cell gets 8 vertices a quad (pt_any, pt_make): its trimmed quads the polygon, the others their
 * own two triangles. g_pt_on: the profile builds' A/B and the pause screenshot test switch it. */
typedef struct {
    float eye[3], fwd[3], fpx;
    int on;
} PtView;
static PtView g_pt_v;
static void pt_view(const float *P, const float *V, const float eye[3]) {
    for (int k = 0; k < 3; k++) {
        g_pt_v.eye[k] = eye[k];
        g_pt_v.fwd[k] = -V[4 * k + 2];
    }
    /* (the smaller of the two axes' pixels a unit, at the world's
     * resolution: the trim's pixel margin, parttrim.h) */
    float fx = P[0] * RS_W * 0.5f, fy = P[5] * RS_H * 0.5f;
    g_pt_v.fpx = fx < fy ? fx : fy;
    g_pt_v.on = g_pt_v.fpx > 0;
}
static int pt_tex(const void *tex) { /* a texture handle's g_ptex index, -1 none */
    GLuint t = (GLuint)(uintptr_t)tex;
    for (int i = 0; t && i < g_nptex; i++)
        if (g_ptex[i].t == t) return i;
    return -1;
}
/* (the level's load, the workers idle) the trim polygons of every uv cell the definitions' quads can have */
static void pt_cells_make(const EaglParts *PS) {
#ifdef GERA_PART_TRIM
    void *tex;
    int h, v;
    for (int d = 0; eagl_parts_def_grid(PS, d, &tex, &h, &v); d++) {
        int ti = pt_tex(tex);
        if (ti < 0 || !g_ptex[ti].mask.a || h < 1 || v < 1 || h > 64 || v > 64) continue;
        for (int q = 0; q < h * v; q++) {
            float uv[4];
            int k = 0;
            eagl_parts_uv_cell(h, v, q, uv);
            while (k < g_ptex[ti].ncell && memcmp(&g_ptex[ti].cell[k], uv, 16)) k++; /* (u0 v0 u1 v1) */
            if (k < g_ptex[ti].ncell) continue;
            PtCell *c = realloc(g_ptex[ti].cell, (size_t)(k + 1) * sizeof(PtCell));
            if (!c) break; /* (a cell not in the table: its quads are not trimmed) */
            g_ptex[ti].cell = c;
            c += k;
            c->u0 = uv[0];
            c->v0 = uv[1];
            c->u1 = uv[2];
            c->v1 = uv[3];
            pt_fit(&g_ptex[ti].mask, uv[0], uv[1], uv[2], uv[3], &c->p);
            if (c->p.any) g_ptex[ti].trims = 1;
            g_ptex[ti].ncell = k + 1;
        }
    }
#else
    (void)PS;
#endif
}
static const PtCell *pt_cell(int ti, const float *v4) { /* (any thread: reads only) */
    float u0, v0, u1, v1;
    if (!pt_quad_cell(v4, &u0, &v0, &u1, &v1)) return NULL;
    for (int i = 0; i < g_ptex[ti].ncell; i++) {
        const PtCell *c = &g_ptex[ti].cell[i];
        if (c->u0 == u0 && c->v0 == v0 && c->u1 == u1 && c->v1 == v1) return c;
    }
    return NULL;
}
/* the cell's two polygons for a quad of vertex alpha va (parttrim.h: its opacity); RenderType 3 as if opaque */
static const PtPoly *pt_lod(const PtCell *c, int va, int rt) {
    static const PtPoly none[2]; /* (n 0: nothing shows) */
    /* (pt_level + 1; any thread may fill it in, all with the same) */
    static uint8_t lev[256];
    if (!c) return NULL;
    if (rt == 3) return c->p.p[0];
    if (va <= 0) return none;
    int l = __atomic_load_n(&lev[va], __ATOMIC_RELAXED);
    if (!l) {
        l = pt_level(va) + 1;
        __atomic_store_n(&lev[va], (uint8_t)l, __ATOMIC_RELAXED);
    }
    return c->p.p[l - 1];
}
/* could the quad be near enough to be trimmed (pt_quad's PT_MIN_PPT along its first edge alone, a little lenient)? */
static int pt_near(const PtMask *m, const PtView *w, const float *v4) {
    float l2 = 0, z = 0;
    for (int k = 0; k < 3; k++) {
        float e = v4[5 + k] - v4[k];
        l2 += e * e;
        z += (v4[k] - w->eye[k]) * w->fwd[k];
    }
    const float need = PT_MIN_PPT * 0.99f * (v4[8] - v4[3]) * (float)m->w * z; /* (the edge x fpx, at least) */
    return l2 * w->fpx * w->fpx >= need * need;
}
/* any of nq quads (v: 4 vertices of 5 floats each) with a usable polygon (and, with a view, near enough for it: a batch
 * of small sparks keeps its 4 vertices a quad)? Consecutive quads mostly share their cell: the cell (corner 0's and
 * corner 2's uv bits) is looked up only when it changes. A wrong answer only costs time: pt_quad checks every quad
 * itself. (any thread) */
static int pt_any(int ti, int rt, const PtView *w, const float *v, const uint8_t *c, int nq) {
    uint32_t last[4] = { 0, 0, 0, 0 };
    int have = 0;
    const PtCell *cell = NULL;
    if (!g_ptex[ti].trims) return 0;
    for (int q = 0; q < nq; q++) {
        const float *v4 = v + (size_t)q * 20;
        uint32_t k[4];
        memcpy(&k[0], v4 + 3, 8);
        memcpy(&k[2], v4 + 13, 8);
        if (!have || k[0] != last[0] || k[1] != last[1] || k[2] != last[2] || k[3] != last[3]) {
            memcpy(last, k, 16);
            have = 1;
            cell = pt_cell(ti, v4);
        }
        if (!cell || !cell->p.any) continue;
        if (!w) return 1;
        const PtPoly *p = pt_lod(cell, c[(size_t)q * 16 + 3], rt);
        if ((p[0].n != -1 || p[1].n != -1) && pt_near(&g_ptex[ti].mask, w, v4)) return 1;
    }
    return 0;
}
/* nq quads (v, c: 4 vertices each) into 8 vertices each (ov, oc; may be v, c themselves: from the last quad, so a
 * quad's 8 never overwrite an earlier quad's 4). Returns how many were trimmed. (any thread) */
static int pt_make(int ti, int rt, const PtView *w, const float *v, const uint8_t *c, int nq, float *ov, uint8_t *oc) {
    const PtMask *m = &g_ptex[ti].mask;
    int nt = 0;
    /* (the cell looked up when it changes: pt_any) */
    uint32_t last[4] = { 0, 0, 0, 0 };
    int have = 0;
    const PtCell *cell = NULL;
    for (int q = nq - 1; q >= 0; q--) {
        float v4[20], o8[40];
        uint32_t c4[4], c8[8], k4[4];
        memcpy(v4, v + (size_t)q * 20, 80);
        memcpy(c4, c + (size_t)q * 16, 16);
        const PtPoly *p = NULL;
        int r = 0;
        if (c4[0] == c4[1] && c4[0] == c4[2] && c4[0] == c4[3]) { /* (one colour; its 4th byte the alpha) */
            memcpy(&k4[0], v4 + 3, 8);
            memcpy(&k4[2], v4 + 13, 8);
            if (!have || k4[0] != last[0] || k4[1] != last[1] || k4[2] != last[2] || k4[3] != last[3]) {
                memcpy(last, k4, 16);
                have = 1;
                cell = pt_cell(ti, v4);
            }
            p = pt_lod(cell, (int)(c4[0] >> 24), rt);
        }
        /* most quads of a busy batch are too small: kept without pt_quad's checks (what it would answer, parttrim.h) */
        if (p && (p[0].n != -1 || p[1].n != -1) && pt_near(m, w, v4))
            r = pt_quad(v4, p, m->w, m->h, w->eye, w->fwd, w->fpx, o8);
        else {
            memcpy(o8, v4, 80);
            for (int k = 4; k < 8; k++) memcpy(o8 + 5 * k, v4 + 15, 20);
        }
        if (r == 0) {
            c8[0] = c4[0];
            c8[1] = c4[1];
            c8[2] = c4[2];
            for (int k = 3; k < 8; k++) c8[k] = c4[3];
        } else
            for (int k = 0; k < 8; k++) c8[k] = c4[0];
        memcpy(ov + (size_t)q * 40, o8, 160);
        memcpy(oc + (size_t)q * 32, c8, 32);
        nt += r != 0;
#ifdef GERA_GPUPROF
        /* (there only the main thread trims: PT_WORKERS) */
        g_pt_stat[r == 1 ? 0 : r == 0 ? 1 : 2]++;
        g_pt_total += r == 1;
        /* (the area removed, unclipped: |e1 x e2| (fpx / z)^2 (1 - frac)) */
        if (r) {
            double e1[3], e2[3], z = 0;
            for (int k = 0; k < 3; k++) {
                e1[k] = v4[5 + k] - v4[k];
                e2[k] = v4[15 + k] - v4[k];
                z += (v4[k] - w->eye[k]) * w->fwd[k];
            }
            double cx = e1[1] * e2[2] - e1[2] * e2[1], cy = e1[2] * e2[0] - e1[0] * e2[2],
                   cz = e1[0] * e2[1] - e1[1] * e2[0];
            double kk = w->fpx / z, area = sqrt(cx * cx + cy * cy + cz * cz) * kk * kk;
            double kept = 0; /* (the fan's own area, in the uv cell) */
            for (int k = 1; r == 1 && k < 7; k++)
                kept += (o8[5 * k + 3] - o8[3]) * (o8[5 * k + 9] - o8[4]) -
                        (o8[5 * k + 8] - o8[3]) * (o8[5 * k + 4] - o8[4]);
            g_pt_saved += area * (1.0 - fabs(kept) * 0.5 / ((v4[13] - v4[3]) * (v4[14] - v4[4])));
        }
#endif
    }
#ifdef GERA_GPUPROF
    g_pt_stat[3]++;
#endif
    return nt;
}
/* room for n more vertices in the frame pass's arrays; 0: no memory */
static int pv_room(int n) {
    if (g_pnv + n <= g_pcap) return 1;
    int c = g_pcap ? g_pcap : 4096;
    while (c < g_pnv + n) c *= 2;
    float *v = realloc(g_pv, c * 5 * sizeof(float));
    uint8_t *col = realloc(g_pc, c * 4);
    if (v) g_pv = v;
    if (col) g_pc = col;
    if (!v || !col) return 0;
    g_pcap = c;
    return 1;
}
#ifdef GERA_PROF
/* batches trimmed by a job / by the draw, quads trimmed in the jobs' batches / the draw's */
static uint32_t g_ptw[4];
#endif
/* the batch's nq quads at g_pnv (4 vertices each) made 8 vertices a quad, in place; 1 if done */
static int pt_batch(const EaglPartBatch *b, int nq) {
    if (!g_pt_on || !g_pt_v.on || nq > 8192 || g_pnv + nq * 8 > 65536) return 0;
    int ti = pt_tex(b->tex);
    if (ti < 0 || !pt_any(ti, b->render_type, &g_pt_v, g_pv + (size_t)g_pnv * 5, g_pc + (size_t)g_pnv * 4, nq) ||
        !pv_room(nq * 8))
        return 0;
    float *v = g_pv + (size_t)g_pnv * 5;
    uint8_t *c = g_pc + (size_t)g_pnv * 4;
    int nt = pt_make(ti, b->render_type, &g_pt_v, v, c, nq, v, c);
    if (!nt) { /* (none trimmed after all: back to 4 vertices a quad) */
        for (int q = 1; q < nq; q++) {
            memmove(v + (size_t)q * 20, v + (size_t)q * 40, 80);
            memmove(c + (size_t)q * 16, c + (size_t)q * 32, 16);
        }
        return 0;
    }
#ifdef GERA_PROF
    g_ptw[1]++;
    g_ptw[3] += (uint32_t)nt;
#endif
    return 1;
}
/* ---------------------------------------------------------------- (GERA) the particle quads on the worker cores
 * After the frame's render update (eagl_parts_frame), pj_start snapshots the level view's sprite systems (buckets
 * 0..0x1c) in the draw's order (eagl_parts_order) into one of two job buffers and wakes the idle workers (cores 1 and
 * 2). A worker takes the next free job, generates its quads (eagl_parts_job_gen, the draw's own generator) and
 * transforms them (part_xform) into the job's place in the buffer's arena (pj_run). The draw asks pj_pregen for each
 * system: a finished job's vertices are copied; a free one the draw claims and generates as before; for one a worker is
 * still on, the draw runs the next free jobs itself (pj_run) and then takes it, or makes it itself after 3 ms.
 * Same snapshot, same code, same FPSCR (copied from the main thread): the same vertices either way. Nothing in the
 * draw changes a system between pj_start and its batch (only the game update does).
 * pj_start runs at the level view's start (particles_frame), and a job also trims its quads (pt_make) when
 * its texture has trim polygons and the buffer room: the same 8 vertices a quad pt_batch makes.
 * The main thread never waits for a worker during play (a worker starved on core 2 by the compartment
 * reader had held it for seconds): each worker is given a frame only when it is idle, and pj_start takes the buffer no
 * busy worker holds; with both held, that frame's quads are all made in the draw. Only the level's eagl_parts_free
 * (pj_clear) waits for the workers (the snapshots point at the definitions). -DGERA_PART_THREADS=OFF: no workers. */
#define PJ_MAX   128
#define PJ_ARENA 16384 /* quads in an arena (a frame pass holds 65536 vertices) */
#define PJ_OCT   4096  /* quads in a buffer's trimmed arena (0.8 MB) */
#define PJ_NW    2
#define PJ_NB    2
/* a system with at least PJ_SPLIT quads, all of its particles under the limit (eagl_parts_job_whole), is
 * made in up to PJ_PARTS jobs of about PJ_PIECE particles each (eagl_parts_job_gen_range), in consecutive places of
 * the arena; the draw packs the pieces' quads together once all are done (pj_pregen). Before, one big system was one
 * job: a worker on it held the draw up to 3 ms, after which the draw made the whole system again itself */
#define PJ_SPLIT 256
#define PJ_PIECE 192
#define PJ_PARTS 4
#define PJ_MAXJ  (PJ_MAX + 96) /* jobs in a buffer (the pieces included) */
/* st: 0 free, 1 claimed (a worker or the draw as a job), 2 done (n quads), 3 the draw's. A piece: p0 .. p1 of its
 * system's particles (p1 0: the whole system); head: the system's first job, np its jobs (the head's); snap: its
 * snapshot */
typedef struct {
    int sys, first, cap, n, st, p0, p1, head, np, snap;
    /* the trim: its texture, its place in v8 / c8 (-1: left to the
     * draw), then: 1 its quads are there with 8 vertices, 0 none needs it,
     * -1 (a system in pieces that differ) the draw's; nt: quads trimmed */
    int ti, first8, oct, nt;
} PJob;
typedef struct {
    PJob job[PJ_MAXJ];
    int njob, next;
    uint8_t *snap; /* PJ_MAX x eagl_parts_job_size() */
    /* the arena: PJ_ARENA x 4 vertices (5 floats; 4 colour bytes) */
    float *v;
    uint8_t *c;
    /* the trimmed batches': PJ_OCT x 8 vertices (NULL: the draw trims) */
    float *v8;
    uint8_t *c8;
    PtView ptv; /* the view they are trimmed for */
} PJBuf;
typedef struct {
    SceUID sema;
    int buf, busy;
} PJWorker; /* busy: given buffer buf, until it is out of its jobs */
/* the frame's buffer (-1: none) */
static PJBuf g_pb[PJ_NB];
static int g_cb = -1;
static PJWorker g_pw[PJ_NW];
static int g_pj_of[PJ_MAX]; /* system slot -> job in g_pb[g_cb] (-1 none) */
/* (the last: the main thread's) */
static EaglPartQuad *g_pj_scr[PJ_NW + 1];
static int g_pj_scrcap[PJ_NW + 1];
static int g_pj_on;
static unsigned g_pj_fpscr;
static const EaglPartJob *pj_snap(const PJBuf *B, int j) {
    return (const EaglPartJob *)(B->snap + (size_t)j * eagl_parts_job_size());
}
/* the jobs' part in the trim: PT_WORKERS 0 in the GPU profile builds (their trim counts are the main thread's) */
#if defined(GERA_PART_TRIM) && !defined(GERA_GPUPROF)
#define PT_WORKERS 1
#else
#define PT_WORKERS 0
#endif
static void pj_run(PJBuf *B, int j, int w) { /* job j (claimed: st 1) into the arena with scratch w; st 2 */
    PJob *J = &B->job[j];
    const EaglPartJob *S = pj_snap(B, J->snap);
    int n = J->p1 ? eagl_parts_job_gen_range(S, J->p0, J->p1, g_pj_scr[w]) : eagl_parts_job_gen(S, g_pj_scr[w]);
    part_xform(g_pj_scr[w], n, eagl_parts_job_world(S), B->v + (size_t)J->first * 20, B->c + (size_t)J->first * 16);
    J->n = n;
    J->oct = J->nt = 0;
    /* the trim, as pt_batch would make it (a piece: without the size check, so that a system's pieces agree; one with
     * nothing trimmed in any of them is drawn with 4 vertices: pj_pregen_pieces) */
    if (J->first8 >= 0 && pt_any(J->ti, eagl_parts_job_rt(S), J->p1 ? NULL : &B->ptv, B->v + (size_t)J->first * 20,
                                 B->c + (size_t)J->first * 16, n)) {
        J->nt =
            pt_make(J->ti, eagl_parts_job_rt(S), &B->ptv, B->v + (size_t)J->first * 20, B->c + (size_t)J->first * 16, n,
                    B->v8 + (size_t)J->first8 * 40, B->c8 + (size_t)J->first8 * 32);
        J->oct = J->p1 || J->nt;
    }
    __atomic_store_n(&J->st, 2, __ATOMIC_RELEASE);
}
static int pj_take(PJBuf *B) { /* the next free job of B, claimed (st 1); -1: none left */
    for (;;) {
        int j = __atomic_fetch_add(&B->next, 1, __ATOMIC_ACQ_REL);
        if (j >= __atomic_load_n(&B->njob, __ATOMIC_ACQUIRE)) return -1; /* (pj_end: 0) */
        int e = 0;
        if (__atomic_compare_exchange_n(&B->job[j].st, &e, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return j;
    }
}
#ifdef GERA_PART_THREADS
static int pj_thread(SceSize args, void *argp) {
    (void)args;
    int w = *(const int *)argp;
    PJWorker *me = &g_pw[w]; /* (W is the screen width) */
    for (;;) {
        if (sceKernelWaitSema(me->sema, 1, NULL) < 0) break;
        __builtin_arm_set_fpscr(g_pj_fpscr);
        PJBuf *B = &g_pb[__atomic_load_n(&me->buf, __ATOMIC_ACQUIRE)];
        for (int j; (j = pj_take(B)) >= 0;) pj_run(B, j, w);
        __atomic_store_n(&me->busy, 0, __ATOMIC_RELEASE);
    }
    return 0;
}
#endif
static int pj_held(int b) { /* a busy worker still holds buffer b */
    for (int w = 0; w < PJ_NW; w++)
        if (__atomic_load_n(&g_pw[w].busy, __ATOMIC_ACQUIRE) && g_pw[w].buf == b) return 1;
    return 0;
}
static void pj_end(void) { /* after the level view's batches: no more jobs (no wait) */
    if (g_cb >= 0) __atomic_store_n(&g_pb[g_cb].njob, 0, __ATOMIC_RELEASE);
    for (int i = 0; i < PJ_MAX; i++) g_pj_of[i] = -1;
}
static void pj_clear(void) { /* (the level's end) every worker idle */
    pj_end();
    for (int w = 0; w < PJ_NW; w++)
        while (__atomic_load_n(&g_pw[w].busy, __ATOMIC_ACQUIRE)) sceKernelDelayThread(200);
}
static void pj_init(void) {
    if (g_pj_on) return;
    g_pj_on = -1; /* (tried) */
    for (int i = 0; i < PJ_MAX; i++) g_pj_of[i] = -1;
#ifdef GERA_PART_THREADS
    for (int b = 0; b < PJ_NB; b++) {
        g_pb[b].snap = malloc(PJ_MAX * eagl_parts_job_size());
        g_pb[b].v = malloc((size_t)PJ_ARENA * 4 * 20);
        g_pb[b].c = malloc((size_t)PJ_ARENA * 4 * 4);
        if (PT_WORKERS) {
            g_pb[b].v8 = malloc((size_t)PJ_OCT * 8 * 20);
            g_pb[b].c8 = malloc((size_t)PJ_OCT * 8 * 4);
            if (!g_pb[b].v8 || !g_pb[b].c8) {
                free(g_pb[b].v8);
                free(g_pb[b].c8);
                g_pb[b].v8 = NULL;
                g_pb[b].c8 = NULL;
            }
        }
        if (!g_pb[b].snap || !g_pb[b].v || !g_pb[b].c) {
            LOG("particles: worker threads not started (memory)\n");
            return;
        }
    }
    static const int ids[PJ_NW] = { 0, 1 };
    int ok = 0;
    for (int w = 0; w < PJ_NW; w++) {
        g_pw[w].sema = sceKernelCreateSema(w ? "gera_pj2s" : "gera_pj1s", 0, 0, 1, NULL);
        SceUID th = g_pw[w].sema < 0
                        ? -1
                        : sceKernelCreateThread(w ? "gera_pj2" : "gera_pj1", pj_thread, 0x10000100, 0x8000, 0,
                                                w ? SCE_KERNEL_CPU_MASK_USER_2 : SCE_KERNEL_CPU_MASK_USER_1, NULL);
        if (th >= 0 && sceKernelStartThread(th, sizeof(int), (void *)&ids[w]) >= 0) {
            ok++;
            prof_watch(w ? "gera_pj2" : "gera_pj1", th);
        }
    }
    if (ok != PJ_NW) {
        LOG("particles: %d of %d worker threads started: generating in the draw\n", ok, PJ_NW);
        return;
    }
    g_pj_on = 1;
    LOG("particles: %d worker threads (cores 1 and 2)\n", PJ_NW);
#endif
}
static void pj_start(EaglParts *PS) { /* (the jobs trim for the view g_pt_v: pt_view first) */
    pj_end();
    g_cb = -1;
    if (g_pj_on != 1 || !PS) return;
    static int last_b = 1; /* a buffer no busy worker holds: the other one first */
    int b = !pj_held(last_b ^ 1) ? last_b ^ 1 : !pj_held(last_b) ? last_b : -1;
    if (b < 0) { /* both held by starved workers: this frame in the draw */
#ifdef GERA_PROF
        g_pj_stat[4]++;
#endif
        return;
    }
    last_b = b;
    PJBuf *B = &g_pb[b];
    int order[PJ_MAX], no = eagl_parts_order(PS, 0, 0x1c, order, PJ_MAX), used = 0, need = 0, nj = 0, ns = 0, used8 = 0;
    B->ptv = g_pt_v;
    const int trim = PT_WORKERS && g_pt_on && g_pt_v.on && B->v8;
    for (int k = 0; k < no; k++) {
        int sys = order[k];
        if (sys < 0 || sys >= PJ_MAX || g_pj_of[sys] >= 0) continue;
        EaglPartJob *S = (EaglPartJob *)(B->snap + (size_t)ns * eagl_parts_job_size());
        int cap = eagl_parts_job_snap(PS, sys, S, PJ_QCAP);
        if (cap <= 0) continue; /* nothing to make: the draw's quick 0 */
        if (used + cap > PJ_ARENA) {
#ifdef GERA_PROF
            g_pj_stat[6]++;
#endif
            continue;
        }
        int np = 1;
        if (cap >= PJ_SPLIT && eagl_parts_job_whole(S)) {
            np = (cap + PJ_PIECE - 1) / PJ_PIECE;
            if (np > PJ_PARTS) np = PJ_PARTS;
        }
        if (nj + np > PJ_MAXJ) np = 1;
        if (nj + np > PJ_MAXJ) break;
        int ti = trim ? pt_tex(eagl_parts_job_tex(S)) : -1, f8 = -1;
        if (ti >= 0 && g_ptex[ti].trims && used8 + cap <= PJ_OCT) {
            f8 = used8;
            used8 += cap;
        }
        for (int q = 0; q < np; q++) { /* (np 1: the whole system, the job as before) */
            int p0 = (int)((long long)cap * q / np), p1 = (int)((long long)cap * (q + 1) / np);
            B->job[nj + q] = (PJob){
                sys, used + p0, p1 - p0, 0, 0, np > 1 ? p0 : 0, np > 1 ? p1 : 0, nj, np, ns, ti, f8 < 0 ? -1 : f8 + p0,
                0,   0
            };
            if (p1 - p0 > need) need = p1 - p0;
        }
        g_pj_of[sys] = nj;
        nj += np;
        ns++;
        used += cap;
#ifdef GERA_PROF
        if (np > 1) {
            g_pj_stat[7]++;
            g_pj_stat[8] += np;
        }
#endif
    }
    if (!nj) {
        for (int i = 0; i < PJ_MAX; i++) g_pj_of[i] = -1;
        return;
    }
    if (g_pj_scrcap[PJ_NW] < need) { /* the main thread's scratch */
        EaglPartQuad *q = realloc(g_pj_scr[PJ_NW], (size_t)need * sizeof(EaglPartQuad));
        if (!q) {
            for (int i = 0; i < PJ_MAX; i++) g_pj_of[i] = -1;
            return;
        }
        g_pj_scr[PJ_NW] = q;
        g_pj_scrcap[PJ_NW] = need;
    }
    B->next = 0;
    __atomic_store_n(&B->njob, nj, __ATOMIC_RELEASE);
    g_cb = b;
#ifdef GERA_PROF
    g_pj_stat[0] += nj;
#endif
    g_pj_fpscr = __builtin_arm_get_fpscr();
    for (int w = 0; w < PJ_NW; w++) { /* the idle workers get this frame (their scratch first) */
        if (__atomic_load_n(&g_pw[w].busy, __ATOMIC_ACQUIRE)) continue;
        if (g_pj_scrcap[w] < need) {
            EaglPartQuad *q = realloc(g_pj_scr[w], (size_t)need * sizeof(EaglPartQuad));
            if (!q) continue;
            g_pj_scr[w] = q;
            g_pj_scrcap[w] = need;
        }
        g_pw[w].buf = b;
        __atomic_store_n(&g_pw[w].busy, 1, __ATOMIC_RELEASE);
        sceKernelSignalSema(g_pw[w].sema, 1);
    }
}
/* a system in pieces: the draw runs its free pieces itself (the main thread's scratch), meanwhile the next free jobs of
 * the buffer, then packs the pieces' vertices together at the head's place (in order: the whole system's quads, the
 * pieces being consecutive particle ranges); not all done within 3 ms: the draw makes the system itself (0), as for a
 * whole job */
static int pj_pregen_pieces(PJBuf *B, int head, int *n) {
    PJob *hj = &B->job[head];
    int np = hj->np;
    for (int q = 0; q < np; q++) { /* its own pieces first */
        int e = 0;
        if (__atomic_compare_exchange_n(&B->job[head + q].st, &e, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            pj_run(B, head + q, PJ_NW);
#ifdef GERA_PROF
            g_pj_stat[3]++;
#endif
        }
    }
#ifdef GERA_PROF
    PROF_MARK("particles: running jobs in the draw");
#endif
    uint64_t t0 = sceKernelGetProcessTimeWide();
    for (;;) {
        int left = 0;
        for (int q = 0; q < np; q++) left += __atomic_load_n(&B->job[head + q].st, __ATOMIC_ACQUIRE) != 2;
        if (!left) break;
        int j = pj_take(B);
        if (j >= 0) {
            pj_run(B, j, PJ_NW);
#ifdef GERA_PROF
            g_pj_stat[3]++;
#endif
            continue;
        }
        if (sceKernelGetProcessTimeWide() - t0 > 3000) {
#ifdef GERA_PROF
            g_pj_stat[2]++;
            g_pj_stat[5]++;
            PROF_MARK("particles: generate in the draw");
#endif
            return 0;
        }
    }
#ifdef GERA_PROF
    PROF_MARK("particles: pregen (pieces joined)");
#endif
    int dst = hj->first, n8 = 0, n4 = 0, nt = 0; /* quads in pieces made with 8 vertices / 4 */
    if (hj->first8 >= 0)
        for (int q = 0; q < np; q++) {
            const PJob *pq = &B->job[head + q];
            if (pq->oct)
                n8 += pq->n;
            else
                n4 += pq->n;
            nt += pq->nt;
        }
    if (!nt) n8 = 0;
    if (n8 && !n4) /* (both kinds: the draw trims the joined quads, as ever) */
        for (int q = 0, d8 = hj->first8; q < np; q++) {
            const PJob *pq = &B->job[head + q];
            if (pq->n && pq->first8 != d8) {
                memmove(B->v8 + (size_t)d8 * 40, B->v8 + (size_t)pq->first8 * 40, (size_t)pq->n * 160);
                memmove(B->c8 + (size_t)d8 * 32, B->c8 + (size_t)pq->first8 * 32, (size_t)pq->n * 32);
            }
            d8 += pq->n;
        }
    for (int q = 0; q < np; q++) { /* (the places only move down: memmove) */
        const PJob *pq = &B->job[head + q];
        if (pq->first != dst) {
            memmove(B->v + (size_t)dst * 20, B->v + (size_t)pq->first * 20, (size_t)pq->n * 80);
            memmove(B->c + (size_t)dst * 16, B->c + (size_t)pq->first * 16, (size_t)pq->n * 16);
        }
        dst += pq->n;
    }
    hj->n = dst - hj->first;
    /* (pq->oct is done with) */
    hj->oct = n8 ? n4 ? -1 : 1 : 0;
    hj->nt = nt;
#ifdef GERA_PROF
    g_pj_stat[1]++;
#endif
    *n = hj->n;
    return 1;
}
/* eagl_parts_set_pregen: a finished job's quads, or the draw's */
static int pj_pregen(void *ctx, int sys, int *n) {
    (void)ctx;
    if (g_cb < 0 || sys < 0 || sys >= PJ_MAX || g_pj_of[sys] < 0) {
        PROF_MARK("particles: generate in the draw");
        return 0;
    }
    PJBuf *B = &g_pb[g_cb];
    PJob *J = &B->job[g_pj_of[sys]];
    if (J->np > 1) return pj_pregen_pieces(B, g_pj_of[sys], n);
    int e = 0;
    if (__atomic_compare_exchange_n(&J->st, &e, 3, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
#ifdef GERA_PROF
        g_pj_stat[2]++;
        PROF_MARK("particles: generate in the draw");
#endif
        return 0;
    }
    if (e == 2) {
#ifdef GERA_PROF
        g_pj_stat[1]++;
        PROF_MARK("particles: pregen (a finished job)");
#endif
        *n = J->n;
        return 1;
    }
    /* claimed (a worker is on it): meanwhile the draw runs the next free jobs itself (into the arena, as a worker
     * would), then takes this one's quads; it makes them itself only if they aren't done within 3 ms */
#ifdef GERA_PROF
    PROF_MARK("particles: running jobs in the draw");
#endif
    uint64_t t0 = sceKernelGetProcessTimeWide();
    for (;;) {
        if (__atomic_load_n(&J->st, __ATOMIC_ACQUIRE) == 2) {
#ifdef GERA_PROF
            g_pj_stat[1]++;
#endif
            *n = J->n;
            return 1;
        }
        int j = pj_take(B);
        if (j >= 0) {
            pj_run(B, j, PJ_NW);
#ifdef GERA_PROF
            g_pj_stat[3]++;
#endif
            continue;
        }
        if (sceKernelGetProcessTimeWide() - t0 > 3000) break;
    }
#ifdef GERA_PROF
    g_pj_stat[2]++;
    g_pj_stat[5]++;
    PROF_MARK("particles: generate in the draw");
#endif
    return 0;
}
/* the soldiers' skin worker (skinjob.h): one thread on core 2 below the sound feeder
 * (0x5c), the compartment reader (0x60) and the particle worker (0xa0). The characters'
 * update queues each soldier's skin stage (skin matrices, palette rows) on it; the first draw that reads them
 * (eagl_char.c chars_skin_sync) copies the finished ones and computes the rest itself: a busy core 2 only brings the
 * main thread back to doing the stage itself. -DGERA_SKINW_OFF: no thread, the stage on the main thread. */
#define SKW_PRIO 0xa4
static SceUID g_skw_sema = -1;
static unsigned g_skw_fpscr;
static int skw_thread(SceSize args, void *argp) {
    (void)args;
    (void)argp;
    for (;;) {
        if (sceKernelWaitSema(g_skw_sema, 1, NULL) < 0) break;
        /* (the main thread's: the same results) */
        __builtin_arm_set_fpscr(__atomic_load_n(&g_skw_fpscr, __ATOMIC_ACQUIRE));
        skj_work();
    }
    return 0;
}
static void skw_kick(void) {
    __atomic_store_n(&g_skw_fpscr, __builtin_arm_get_fpscr(), __ATOMIC_RELEASE);
    sceKernelSignalSema(g_skw_sema, 1); /* (at its maximum 1 already: refused, the worker is awake) */
}
static void skw_yield(void) {
    sceKernelDelayThread(200);
}
#ifdef GERA_PROF
static uint64_t skw_clock(void) {
    return sceKernelGetProcessTimeWide();
}
#endif
static void skw_init(void) {
    static int tried;
    if (tried) return;
    tried = 1;
    g_skw_sema = sceKernelCreateSema("gera_skws", 0, 0, 1, NULL);
    SceUID th = g_skw_sema < 0 ? -1
                               : sceKernelCreateThread("gera_skw", skw_thread, SKW_PRIO, 0x4000, 0,
                                                       SCE_KERNEL_CPU_MASK_USER_2, NULL);
    if (th < 0 || sceKernelStartThread(th, 0, NULL) < 0) {
        LOG("characters: skin worker not started: the skin stage on the main thread\n");
        return;
    }
    prof_watch("gera_skw", th);
#ifdef GERA_PROF
    skj_set_hooks(skw_kick, skw_yield, skw_clock);
#else
    skj_set_hooks(skw_kick, skw_yield, NULL);
#endif
    skj_on = 1;
    LOG("characters: skin worker thread (core 2, priority 0x%x)\n", SKW_PRIO);
}
#ifdef GERA_GPUPROF
/* (GPU profile builds) a batch's quads (world space, 5 floats a vertex) through g_gp_mvp: each clipped to w >= 1e-3
 * in clip space, then to the screen in pixels (Sutherland-Hodgman), its area by the shoelace formula */
static int gp_clip(float (*in)[2], int n, float (*out)[2], int axis, float lim, int keep_lt) {
    int m = 0;
    for (int i = 0; i < n; i++) {
        const float *a = in[i], *b = in[(i + 1) % n];
        int ia = keep_lt ? a[axis] <= lim : a[axis] >= lim, ib = keep_lt ? b[axis] <= lim : b[axis] >= lim;
        if (ia) {
            out[m][0] = a[0];
            out[m][1] = a[1];
            m++;
        }
        if (ia != ib) {
            float t = (lim - a[axis]) / (b[axis] - a[axis]);
            out[m][0] = a[0] + t * (b[0] - a[0]);
            out[m][1] = a[1] + t * (b[1] - a[1]);
            m++;
        }
    }
    return m;
}
#ifdef GERA_PASS_PROBE
static int pp_filling(void);
static void pp_fill_add(const EaglPartBatch *b, int nq, double area);
#endif
static __attribute__((unused)) void gp_batch_area(const EaglPartBatch *b, const float *v, int nq) {
    const float *m = g_gp_mvp;
    if (!m) return;
#ifdef GERA_PASS_PROBE
    if (!pp_filling()) return; /* (there only the frozen frame's: ~5 us a quad) */
#endif
    double tot = 0;
    for (int q = 0; q < nq; q++) {
        float c[4][4], h[8][4];
        int nh = 0;
        for (int k = 0; k < 4; k++) {
            const float *p = v + (size_t)(q * 4 + k) * 5;
            for (int r = 0; r < 4; r++) c[k][r] = m[r] * p[0] + m[4 + r] * p[1] + m[8 + r] * p[2] + m[12 + r];
        }
        for (int k = 0; k < 4; k++) { /* clip to w >= 1e-3 (homogeneous) */
            const float *a = c[k], *bb = c[(k + 1) % 4];
            const float e = 1e-3f;
            int ia = a[3] >= e, ib = bb[3] >= e;
            if (ia) {
                memcpy(h[nh++], a, 16);
            }
            if (ia != ib) {
                float t = (e - a[3]) / (bb[3] - a[3]);
                for (int r = 0; r < 4; r++) h[nh][r] = a[r] + t * (bb[r] - a[r]);
                nh++;
            }
        }
        g_gp_pq++;
        if (nh < 3) continue;
        float s0[12][2], s1[12][2];
        int ns = nh;
        for (int k = 0; k < nh; k++) {
            s0[k][0] = h[k][0] / h[k][3] * (W * 0.5f);
            s0[k][1] = h[k][1] / h[k][3] * (H * 0.5f);
        }
        ns = gp_clip(s0, ns, s1, 0, -W * 0.5f, 0);
        ns = gp_clip(s1, ns, s0, 0, W * 0.5f, 1);
        ns = gp_clip(s0, ns, s1, 1, -H * 0.5f, 0);
        ns = gp_clip(s1, ns, s0, 1, H * 0.5f, 1);
        double a = 0;
        for (int k = 0; k < ns; k++)
            a += (double)s0[k][0] * s0[(k + 1) % ns][1] - (double)s0[(k + 1) % ns][0] * s0[k][1];
        a = fabs(a) * 0.5;
        tot += a;
        if (a > g_gp_pamax) g_gp_pamax = a;
    }
#ifdef GERA_PASS_PROBE
    pp_fill_add(b, nq, tot);
#endif
    g_gp_parea += tot;
    g_gp_fr_area += tot;
    int i = 0;
    while (i < g_gp_npd &&
           !(g_gp_pd[i].def == b->def && g_gp_pd[i].tex == b->texture && g_gp_pd[i].rt == b->render_type))
        i++;
    if (i == g_gp_npd) {
        if (i == GP_PD) return;
        g_gp_npd++;
        g_gp_pd[i].def = b->def;
        g_gp_pd[i].tex = b->texture;
        g_gp_pd[i].rt = b->render_type;
        g_gp_pd[i].quads = 0;
        g_gp_pd[i].area = 0;
    }
    g_gp_pd[i].quads += (uint32_t)nq;
    g_gp_pd[i].area += tot;
}
#ifdef GERA_GPUPROF_FILL
#define GP_BATCH_AREA(b, v, nq) gp_batch_area(b, v, nq)
#else
#define GP_BATCH_AREA(b, v, nq) ((void)0)
#endif
#else
#define GP_BATCH_AREA(b, v, nq) ((void)0)
#endif
static void part_batch(void *ctx, const EaglPartBatch *b) {
    (void)ctx;
    PROF_MARK("particles: batch");
    if (b->n <= 0) return;
    if (b->render_type == 7 || b->render_type == 8) {
        /* alpha-test types 7 / 8 (+0x2a7 bit 3: bucket 0x14's item): no campaign definition uses them */
        static int once;
        if (!once) {
            once = 1;
            LOG("particles: RenderType %d not ported (unused by the campaign data)\n", b->render_type);
        }
        return;
    }
    int nq = b->n > PJ_QCAP ? PJ_QCAP : b->n;
    if (g_pnv + nq * 4 > 65536) return; /* one frame pass: at most 65536 vertices */
    g_part_quads += nq;
    if (!pv_room(nq * 4)) return;
    /* 8 vertices a quad: 1 yes (a job made them), 0 no, -1 pt_batch says */
    int oct = -1;
    if (g_npd == g_cappd) {
        int c = g_cappd ? g_cappd * 2 : 64;
        PartDraw *d = realloc(g_pd, c * sizeof(PartDraw));
        if (!d) return;
        g_pd = d;
        g_cappd = c;
    }
    if (!b->q) { /* a worker's (pj_pregen): its vertices as they are */
        const PJBuf *B = g_cb >= 0 ? &g_pb[g_cb] : NULL;
        const PJob *J = B && b->sys >= 0 && b->sys < PJ_MAX && g_pj_of[b->sys] >= 0 ? &B->job[g_pj_of[b->sys]] : NULL;
        if (!J) return;
        if (J->first8 >= 0) oct = J->oct;
        /* (pt_batch's limits) */
        if (oct == 1 && (nq != J->n || nq > 8192 || g_pnv + nq * 8 > 65536 || !pv_room(nq * 8))) oct = -1;
        if (oct == 1) {
            memcpy(g_pv + (size_t)g_pnv * 5, B->v8 + (size_t)J->first8 * 40, (size_t)nq * 160);
            memcpy(g_pc + (size_t)g_pnv * 4, B->c8 + (size_t)J->first8 * 32, (size_t)nq * 32);
#ifdef GERA_PROF
            g_ptw[0]++;
            g_ptw[2] += (uint32_t)J->nt;
#endif
        } else {
            memcpy(g_pv + (size_t)g_pnv * 5, B->v + (size_t)J->first * 20, (size_t)nq * 80);
            memcpy(g_pc + (size_t)g_pnv * 4, B->c + (size_t)J->first * 16, (size_t)nq * 16);
        }
    } else
        part_xform(b->q, nq, b->world, g_pv + (size_t)g_pnv * 5, g_pc + (size_t)g_pnv * 4);
#if defined(GERA_GPUPROF) && defined(GERA_GPUPROF_FILL)
    PROF_MARK("profiler: particle fill (not game work)");
    GP_BATCH_AREA(b, g_pv + (size_t)g_pnv * 5, nq); /* (before the trim: the quads' own area) */
#endif
#ifdef GERA_PART_TRIM
    if (oct < 0) {
        PROF_MARK("particles: trim");
        oct = pt_batch(b, nq);
    }
#else
    oct = 0;
#endif
    g_pd[g_npd++] = (PartDraw){ g_pnv, nq, b->render_type, b->tex ? (GLuint)(uintptr_t)b->tex : g_white, oct };
#ifdef GERA_PASS_PROBE
    g_pd[g_npd - 1].tn = b->texture;
#endif
    g_pnv += nq * (oct ? 8 : 4);
    PROF_MARK("particles: emit loop"); /* (the emit's own work up to the next system's batch) */
}
/* GERA_PASS_PROBE: a pass left out of the frozen frame (a paused frame redrawn) to measure its GPU time;
 * PPS(bit) is 0 in every other build */
#ifdef GERA_PASS_PROBE
enum {
    PP_SKY = 1,
    PP_CPT = 2,
    PP_GUNS = 4,
    PP_CHARS = 8,
    PP_DECALS = 0x10,
    PP_TRANS = 0x20,
    PP_SHADOWS = 0x40,
    PP_PART = 0x80,
    PP_HAZE = 0x100,
    PP_HZBLUR = 0x200,
    PP_GLOW = 0x400,
    PP_VM = 0x800,
    PP_HUD = 0x1000,
    PP_SHFRAME = 0x2000,
    PP_SHSIL = 0x4000,
    PP_SHBLUR = 0x8000,
    PP_SHPNC = 0x10000,
    PP_GLCOMP = 0x20000,
    PP_GLCLR = 0x40000,
    PP_HZCOMP = 0x80000,
    PP_HZCLR = 0x100000, /* (the shadow, glow and haze passes' parts) */
    PP_SKYOPQ = 0x200000,
    PP_SKYTRN = 0x400000,
    PP_SKYCLR = 0x800000,
    PP_SKYNAT = 0x1000000,
    PP_SKYNBL = 0x2000000,
    PP_SKYLATE = 0x4000000
}; /* (the skybox's parts; 1_31 sky 17-19 ms) */
static uint64_t g_pp_skip;
/* the glow / haze parts and the cost of a display split */
#define PP_GLMASK  (1ull << 32) /* the glow objects' alpha writes (bucket 0x15) left out */
#define PP_GLCOPY  (1ull << 33) /* the glow's 256 copy of the back buffer: 1 pixel (its scene kept) */
#define PP_GLDOWN  (1ull << 34) /* the glow's 3 downsamples: 1 pixel each (their scenes kept) */
#define PP_HZCOPY  (1ull << 35) /* the haze's 256 copy: 1 pixel (its scene kept) */
#define PP_HZBLURT (1ull << 36) /* the haze's 4 blurs: 1 pixel each (their scenes kept) */
#define PP_SPLIT1  (1ull << 37) /* one more display scene split (a 16 x 16 target, cleared), before the particles */
#define PP_SPLIT0  (1ull << 38) /* the same right after the frame clear (an almost empty first scene) */
#define PP_SPLIT2  (1ull << 39) /* the same before the HUD (after the frame's last split: no depth store) */
/* the particle quads' parts */
#define PP_PQ0     (1ull << 41) /* the quads before the haze copy (buckets < 0x0e) */
#define PP_PQ1     (1ull << 42) /* between it and the glow filter */
#define PP_PQ2     (1ull << 43) /* after the glow filter (0x18 ..) */
#define PP_PQADD   (1ull << 44) /* the additive / subtractive ones (RenderType 0, 1, 4, 5) */
#define PP_PQMIX   (1ull << 45) /* the alpha-blended ones (2, 6) */
#define PP_PQ1PX   (1ull << 46) /* every quad into 1 pixel: their fill gone, their vertices and draws kept */
#define PP_VMPRIME (1ull << 47) /* the viewmodel's depth first, so the last quads behind the gun are hidden */
/* the frozen frame's textures with the most fill, each left out in turn (bits 48..) */
#define PP_TOPN    7
#define PP_TOP(k)  (1ull << (48 + (k)))
static const char *g_pp_top[PP_TOPN];
static double g_pp_topa[PP_TOPN];
static int g_pp_grp;        /* the quads being drawn: 0, 1, 2 as above, 3 the viewmodel's */
static int g_pp_fill;       /* this frame's fill goes into the probe's table */
static const void *g_pp_cv; /* (PP_VMPRIME) level_draw's EaglCharView */
#define PPF_N 64
static struct {
    const char *tex;
    int rt, bucket, grp;
    uint32_t q;
    double area;
} g_ppf[PPF_N];
static int g_nppf;
#define PP_GLNODEPTH                                                                                                   \
    (1ull << 40) /* the display scene ending at the glow copy stores no depth, the composite's loads none */
/* (the probe: the frozen frame had a haze capture: its resume is the scene before the glow) */
static int g_pp_hzlast;
static void pp_dummy_split(void) {
    static GLuint pfb, ptx;
    if (!pfb) {
        glGenTextures(1, &ptx);
        glBindTexture(GL_TEXTURE_2D, ptx);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glBindTexture(GL_TEXTURE_2D, 0);
        glGenFramebuffers(1, &pfb);
        glBindFramebuffer(GL_FRAMEBUFFER, pfb);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ptx, 0);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, pfb);
    glViewport(0, 0, 16, 16);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    rs_bind_world();
    glClearColor(0x20 / 255.0f, 0x24 / 255.0f, 0x2c / 255.0f, 1);
}
static int pp_filling(void) {
    return g_pp_fill;
}
static void pp_fill_add(const EaglPartBatch *b, int nq, double area) {
    int i = 0;
    while (i < g_nppf && !(g_ppf[i].tex == b->texture && g_ppf[i].rt == b->render_type &&
                           g_ppf[i].bucket == b->bucket && g_ppf[i].grp == g_pp_grp))
        i++;
    if (i == PPF_N) return;
    if (i == g_nppf) {
        g_nppf++;
        g_ppf[i].tex = b->texture;
        g_ppf[i].rt = b->render_type;
        g_ppf[i].bucket = b->bucket;
        g_ppf[i].grp = g_pp_grp;
        g_ppf[i].q = 0;
        g_ppf[i].area = 0;
    }
    g_ppf[i].q += (uint32_t)nq;
    g_ppf[i].area += area;
}
/* the fill table by texture name, the largest first (every definition has its own copy of the name) */
static void pp_rank(void) {
    static uint8_t used[PPF_N];
    memset(used, 0, sizeof used);
    for (int r = 0; r < PP_TOPN; r++) {
        int best = -1;
        double ba = 0;
        for (int i = 0; i < g_nppf; i++) {
            if (used[i] || !g_ppf[i].tex) continue;
            double a = 0;
            for (int j = 0; j < g_nppf; j++)
                if (g_ppf[j].tex && !strcmp(g_ppf[i].tex, g_ppf[j].tex)) a += g_ppf[j].area;
            if (a > ba) {
                ba = a;
                best = i;
            }
        }
        g_pp_top[r] = best < 0 ? NULL : g_ppf[best].tex;
        g_pp_topa[r] = ba;
        for (int j = 0; best >= 0 && j < g_nppf; j++)
            if (g_ppf[j].tex && !strcmp(g_ppf[best].tex, g_ppf[j].tex)) used[j] = 1;
    }
}
static int pp_top_out(const char *tn) {
    for (int k = 0; k < PP_TOPN; k++)
        if ((g_pp_skip & PP_TOP(k)) && tn && g_pp_top[k] && !strcmp(tn, g_pp_top[k])) return 1;
    return 0;
}
static int pp_pq_out(int rt) { /* a batch of the pass under way left out */
    int grp = g_pp_grp == 0   ? !!(g_pp_skip & PP_PQ0)
              : g_pp_grp == 1 ? !!(g_pp_skip & PP_PQ1)
              : g_pp_grp == 2 ? !!(g_pp_skip & PP_PQ2)
                              : 0;
    return grp || ((g_pp_skip & PP_PQADD) && (rt == 0 || rt == 1 || rt == 4 || rt == 5)) ||
           ((g_pp_skip & PP_PQMIX) && (rt == 2 || rt == 6));
}
static void pp_tiny(int on) {
    if (on) {
        glEnable(GL_SCISSOR_TEST);
        glScissor(0, 0, 1, 1);
    } else
        glDisable(GL_SCISSOR_TEST);
}
static int g_pp_insky;                       /* 1 + the skybox's model slot being drawn, 0 outside sky_draw */
#define PPSKY(b) (g_pp_insky == 2 && PPS(b)) /* a skybox translucent-slot variant */
/* haze copies made, draws sampling the copy's result (refr_screen_tex, the water) */
static uint32_t g_pp_cap, g_pp_use;
#define PPS(b)   (g_pp_skip & (b))
#define PP_USE() (g_pp_use++)
#else
#define PPS(b)         0
#define pp_pq_out(rt)  0
#define pp_top_out(tn) 0
#define pp_tiny(on)    ((void)0)
#define PPSKY(b)       0
#define PP_USE()       ((void)0)
#endif
static void part_flush(void) {
    if (!g_npd) return;
    PROF_MARK("particles: GL upload and draws");
    if (!g_pvbo) {
        glGenBuffers(1, &g_pvbo);
        glGenBuffers(1, &g_pcbo);
        glGenBuffers(1, &g_pibo);
        uint16_t *ix = malloc(16383 * 6 * 2);
        for (int q = 0; ix && q < 16383; q++) {
            uint16_t v0 = (uint16_t)(q * 4);
            ix[q * 6] = v0;
            ix[q * 6 + 1] = v0 + 1;
            ix[q * 6 + 2] = v0 + 2;
            ix[q * 6 + 3] = v0;
            ix[q * 6 + 4] = v0 + 2;
            ix[q * 6 + 5] = v0 + 3;
        }
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_pibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, 16383 * 6 * 2, ix, GL_STATIC_DRAW);
        free(ix);
    }
    if (!g_pibo8) { /* (the trim: 8 vertices a quad, a fan of 6 triangles) */
        glGenBuffers(1, &g_pibo8);
        uint16_t *ix = malloc(8192 * 18 * 2);
        for (int q = 0; ix && q < 8192; q++)
            for (int k = 0; k < 6; k++) {
                ix[q * 18 + k * 3] = (uint16_t)(q * 8);
                ix[q * 18 + k * 3 + 1] = (uint16_t)(q * 8 + k + 1);
                ix[q * 18 + k * 3 + 2] = (uint16_t)(q * 8 + k + 2);
            }
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_pibo8);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, 8192 * 18 * 2, ix, GL_STATIC_DRAW);
        free(ix);
    }
    if (!g_pr_state) pr_init();
    int base = g_pr_state > 0 ? pr_ring_alloc(&g_pr, fp_presents, (uint32_t)g_pnv, PR_NV) : -1;
    GLuint vb = g_pvbo, cb = g_pcbo;
    if (base >= 0) { /* the ring (above) */
        /* (uncached memory: written in order, never read) */
        PR_COPY(g_prv_p + (size_t)base * 20, g_pv, (size_t)g_pnv * 20);
        PR_COPY(g_prc_p + (size_t)base * 4, g_pc, (size_t)g_pnv * 4);
        vb = g_prv;
        cb = g_prc;
        g_pr_stat[0]++;
    } else {
        base = 0;
        g_pr_stat[1]++;
        glBindBuffer(GL_ARRAY_BUFFER, g_pvbo);
        glBufferData(GL_ARRAY_BUFFER, g_pnv * 20, g_pv, GL_DYNAMIC_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER, g_pcbo);
        glBufferData(GL_ARRAY_BUFFER, g_pnv * 4, g_pc, GL_DYNAMIC_DRAW);
    }
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_pibo);
    if (PPS(PP_PQ1PX)) pp_tiny(1);
    /* the no-discard twin for every batch (part_state left FS_PART bound) */
    const int nd = g_pnd_on && g_part_nd.p;
    if (nd) {
        glUseProgram(g_part_nd.p);
        glUniformMatrix4fv(g_part_nd.mvp, 1, GL_FALSE, g_part_mvp);
    }
    for (int i = 0; i < g_npd; i++) {
        const PartDraw *d = &g_pd[i];
        if (nd) g_pnd_total += (uint32_t)d->n;
        /* 0x1000000, no blend: the alpha written and a = 0 discarded, so a pixel kept its last-drawn a > 0 layer, every
         * layer shaded with the discard (costly on this GPU; the eye shield's rings: tens of screen-sized layers).
         * GERA departure: blended MAX into the alpha that bucket 0x0f's clear left at 0, without the discard: an a = 0
         * fragment leaves max(dst, 0) = dst, so a pixel keeps its largest a > 0 layer, the same where layers do not
         * overlap (the rings' GPU time a screen about a third) */
        if (d->rt == 3) {
            glEnable(GL_BLEND);
            glBlendFunc(GL_ONE, GL_ONE); /* (max(src, dst) whether or not the MAX applies the factors) */
            glBlendEquation(GL_MAX);
            glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_TRUE);
        } else if (i && g_pd[i - 1].rt == 3)
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        if (d->rt != 3 && g_part_amask && (i == 0 || g_pd[i - 1].rt == 3))
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
        switch (d->rt) { /* blend by RenderType */
            case 3: break;
            case 0:
            case 4:
                glBlendFunc(GL_SRC_ALPHA, GL_ONE);
                glBlendEquation(GL_FUNC_ADD);
                break;
            case 1:
            case 5:
                glBlendFunc(GL_SRC_ALPHA, GL_ONE);
                glBlendEquation(GL_FUNC_REVERSE_SUBTRACT);
                break;
            default:
                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                glBlendEquation(GL_FUNC_ADD);
                break;
        }
        glBindTexture(GL_TEXTURE_2D, d->tex);
        glBindBuffer(GL_ARRAY_BUFFER, vb);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 20, (void *)(uintptr_t)((base + d->first) * 20));
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 20, (void *)(uintptr_t)((base + d->first) * 20 + 12));
        glBindBuffer(GL_ARRAY_BUFFER, cb);
        glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, 4, (void *)(uintptr_t)((base + d->first) * 4));
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, d->oct ? g_pibo8 : g_pibo);
        /* (RenderType 3 writes the haze mask's alpha only; with Glow / Heat Haze off there is no composite to read it,
         * and the glow pass clears the alpha before its own masks: not drawn, the same picture) */
        if (d->rt == 3 && !g_gfx.glow_haze) continue;
        if (!PPS(PP_PART) && !pp_pq_out(d->rt) && !pp_top_out(d->tn))
            glDrawElements(GL_TRIANGLES, d->n * (d->oct ? 18 : 6), GL_UNSIGNED_SHORT, (void *)0);
    }
    if (PPS(PP_PQ1PX)) pp_tiny(0);
    /* (the equation back to ADD: later blended draws set their own factors, but the screen fade and the movies don't
     * set the equation) */
    if (g_pd[g_npd - 1].rt == 3) glBlendEquation(GL_FUNC_ADD);
    if (nd) glUseProgram(g_part_prog.p); /* (as before: FS_PART bound after the flush) */
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    g_npd = 0;
    g_pnv = 0;
}

/* GERA: the frame's depth buffer kept across render-target switches. vitaGL ends the GPU scene when the target
 * changes, and by default neither stores the display's depth at the scene's end nor loads it when the next scene on
 * the display begins, so anything depth-tested after an off-screen pass (the haze copy, the glow filter) drew as if
 * the depth were cleared. Forcing the store and the load on vitaGL's display depth surface keeps it, so those passes
 * run at the engine's place in the bucket order. */
extern SceGxmDepthStencilSurface gxm_depth_stencil_surface; /* vitaGL's display depth / stencil surface */
static int g_depth_reload, g_depth_stage;
/* Store first, load two frames later. With the load forced, a scene starts from the surface's memory instead of its
 * background values, and that includes the DF32M mask bit, which glClear leaves alone. Memory that no scene has stored
 * yet holds whatever was there: on 1_10, after the level-intro movie, it most likely held a mask that rejected every
 * fragment, so nothing more was drawn and the display kept cycling the movie's last frames (the flicker; 1_3 plays no
 * movie and its memory happened to be harmless). Letting normal scenes (loads off: background depth and mask) store
 * their result first makes the first loaded scene start from a frame vitaGL drew itself. vitaGL begins the next scene
 * inside vglSwapBuffers, so a mode set now applies from the scene after the next swap: the store from this frame + 1,
 * the load from this frame + 2 on top of a stored frame. (GERA keeps the deferred haze order until then.) */
static void depth_reload_init(void) {
    if (g_depth_stage == 0) {
        sceGxmDepthStencilSurfaceSetForceStoreMode(&gxm_depth_stencil_surface,
                                                   SCE_GXM_DEPTH_STENCIL_FORCE_STORE_ENABLED);
        LOG("depth buffer: force store on (the load follows in two frames)\n");
    }
    if (++g_depth_stage < 3) return;
    sceGxmDepthStencilSurfaceSetForceLoadMode(&gxm_depth_stencil_surface, SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_ENABLED);
    g_depth_reload = 1;
    LOG("depth buffer kept across render-target switches (force load / store)\n");
}
/* the forced load / store only where a scene needs it. On the
 * world's depth / stencil (g_wds): the display's, or with dynamic resolution the off-screen target's (rs_world_begin),
 * which gets the same per-frame modes; its first scene of a frame loads nothing either. */
/* the forced load / store only where a scene needs it. GXM takes a depth
 * surface's force-load / force-store modes when a scene begins (vitaGL begins the display's scene at the first draw
 * after a target change or a swap; depth_reload_init's two-frame staging relies on the same), so per frame:
 *  - the frame's first display scene (begun by the frame clear) loads nothing: the clear replaces the depth at once and
 *    the stencil is cleared after the sky, before any stencil use (sky_draw); its depth then starts from the surface's
 *    background values. Later display scenes (after a capture) load what the
 *    scene before them stored in this same frame: never memory that no scene wrote (that showed as movie flicker);
 *  - once no capture can follow (after the glow filter, bucket 0x18, the frame's last render-target switch; or after
 *    the haze / refraction copy, 0x0e, in a frame without the glow filter), the display scene begun next is the
 *    frame's last: it stores nothing (no scene reads it: the next frame's first scene loads nothing);
 *  - after the present, both modes on again, as before, for everything that draws outside the play loop's frame.
 * GPU profile builds: off in the SPLIT windows (their extra
 * splits come after the glow filter). */
static int g_dls_on = 1;
static uint32_t g_dls_total; /* (test) frames whose last scene stored nothing */
/* this frame's first scene begun without the load (the frame's modes are ours) */
static int g_dls_frame;
static void depth_frame_begin(void) { /* before the frame clear */
    g_dls_frame = 0;
#ifdef GERA_HOST
    /* (host: the A/B) */
    {
        static int o = -1;
        if (o < 0) {
            o = getenv("HOST_DLS_OFF") != NULL;
            if (o) g_dls_on = 0;
        }
    }
#endif
    if (!g_depth_reload || !g_dls_on) return;
    sceGxmDepthStencilSurfaceSetForceStoreMode(g_wds, SCE_GXM_DEPTH_STENCIL_FORCE_STORE_ENABLED);
    sceGxmDepthStencilSurfaceSetForceLoadMode(g_wds, SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_DISABLED);
    g_dls_frame = 1;
}
static void depth_frame_started(void) { /* right after the frame clear: the first scene has begun */
    if (!g_dls_frame) return;
    sceGxmDepthStencilSurfaceSetForceLoadMode(g_wds, SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_ENABLED);
}
static void depth_last_split(void) { /* no render-target switch follows in this frame */
    if (!g_dls_frame) return;
#ifdef GERA_GPUPROF
    if (g_gp_phase == 1) return; /* (SPLIT windows: more scenes follow) */
#endif
    sceGxmDepthStencilSurfaceSetForceStoreMode(g_wds, SCE_GXM_DEPTH_STENCIL_FORCE_STORE_DISABLED);
    g_dls_total++;
}
static void depth_frame_end(void) { /* after the present: both modes on again */
    /* (dynamic resolution: the display's own, turned off for the scaled frame's last
     * scene by rs_world_end) back as outside play */
    if (g_rs.disp_off) {
        g_rs.disp_off = 0;
        sceGxmDepthStencilSurfaceSetForceStoreMode(&gxm_depth_stencil_surface,
                                                   SCE_GXM_DEPTH_STENCIL_FORCE_STORE_ENABLED);
        sceGxmDepthStencilSurfaceSetForceLoadMode(&gxm_depth_stencil_surface, SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_ENABLED);
    }
    if (!g_dls_frame) return;
    g_dls_frame = 0;
    sceGxmDepthStencilSurfaceSetForceStoreMode(g_wds, SCE_GXM_DEPTH_STENCIL_FORCE_STORE_ENABLED);
    sceGxmDepthStencilSurfaceSetForceLoadMode(g_wds, SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_ENABLED);
}
/* ---------------------------------------------------------------- (GERA) dynamic resolution's targets and the
 * scale to the display (drs.h) */
static const char *VS_RSUP = "attribute vec2 aPos; varying vec2 vUv;\n"
                             "void main() { gl_Position = vec4(aPos, 0.0, 1.0); vUv = aPos * 0.5 + 0.5; }\n";
static const char *FS_RSUP = "uniform sampler2D tex0; varying vec2 vUv;\n"
                             "void main() { gl_FragColor = texture2D(tex0, vUv); }\n";
/* level l's target: an RGBA texture (bilinear, clamped: the scale's edges stay inside the picture) as the colour, and
 * a depth / stencil renderbuffer (the water's stencil mark), both at its size; vitaGL makes the FBO's render target
 * with the display's 2x MSAA. Its depth / stencil surface is made at once (vglGetFramebufferDepthStencil, GERA's vitaGL
 * patch) so the frame's force-load / store modes (depth_frame_begin ...) apply from its first scene. Made in direct
 * mode (rq_direct: the renderbuffer calls and the surface are not in the queue) the first time the level is needed
 * (~4 / 6 MB of VRAM each: none is taken in a session that never needs it), then kept for the session. */
static void rs_prog_init(void) { /* the scale's program and quad (start-up) */
    g_rs.up = make_program(VS_RSUP, FS_RSUP);
    static const float q[12] = { -1, -1, 1, -1, 1, 1, -1, -1, 1, 1, -1, 1 };
    glGenBuffers(1, &g_rs.up_vbo);
    glBindBuffer(GL_ARRAY_BUFFER, g_rs.up_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof q, q, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}
static int rs_make(int l) {
    if (l <= 0 || l >= RS_NT) return 0;
    if (g_rs.made[l]) return g_rs.made[l] > 0;
#if defined(GERA_HOST) || !defined(GERA_DRS)
    /* (the host harness, or a build without GERA's vitaGL: native) */
    g_rs.made[l] = -1;
    return 0;
#else
    uint64_t t0 = sceKernelGetProcessTimeWide();
    rq_direct();
    const int w = RS_SZ[l].w, h = RS_SZ[l].h;
    size_t vram0 = vglMemFree(VGL_MEM_VRAM);
    glGenTextures(1, &g_rs.tex[l]);
    glBindTexture(GL_TEXTURE_2D, g_rs.tex[l]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    int ok = vglGetTexDataPointer(GL_TEXTURE_2D) != NULL;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    glGenFramebuffers(1, &g_rs.fb[l]);
    glBindFramebuffer(GL_FRAMEBUFFER, g_rs.fb[l]);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_rs.tex[l], 0);
    glGenRenderbuffers(1, &g_rs.rb[l]);
    glBindRenderbuffer(GL_RENDERBUFFER, g_rs.rb[l]);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, w, h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, g_rs.rb[l]);
    ok = ok && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    g_rs.ds[l] = ok ? vglGetFramebufferDepthStencil(g_rs.fb[l]) : NULL;
    ok = ok && g_rs.ds[l] && g_rs.ds[l]->depthData;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    ok = ok && g_rs.up.p && g_rs.up_vbo; /* (the scale, rs_prog_init) */
    g_rs.made[l] = ok ? 1 : -1;
    LOG("dynamic resolution: the %d x %d target %s (%.1f ms, VRAM %u KB -> %u KB free)\n", w, h,
        ok ? "made" : "could NOT be made", (sceKernelGetProcessTimeWide() - t0) / 1000.0, (unsigned)(vram0 >> 10),
        (unsigned)(vglMemFree(VGL_MEM_VRAM) >> 10));
    return ok;
#endif
}
/* a target given back: its colour texture, MSAA colour surface and depth go through vitaGL's
 * deferred free (glDeleteFramebuffers at 2bdbe89: the texture once unreferenced and dirty, mark_rt_as_dirty,
 * mark_as_dirty of depthData); its stencil, which vitaGL's delete leaves behind (init_depth_stencil_buffer allocates it
 * apart), is given to vglLazyFree the same way. Renderbuffers hold no storage in vitaGL. Direct mode: nothing of the
 * target is still queued. */
static void rs_free(int l) {
    if (l <= 0 || l >= RS_NT || g_rs.made[l] <= 0) return;
#if !defined(GERA_HOST) && defined(GERA_DRS)
    rq_direct();
    size_t vram0 = vglMemFree(VGL_MEM_VRAM);
    void *stencil = g_rs.ds[l] ? g_rs.ds[l]->stencilData : NULL;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteTextures(1, &g_rs.tex[l]); /* (still the framebuffer's: marked dirty, freed with it) */
    glDeleteFramebuffers(1, &g_rs.fb[l]);
    glDeleteRenderbuffers(1, &g_rs.rb[l]);
    if (stencil) vglLazyFree(stencil);
    LOG("dynamic resolution: the %d x %d target given back (VRAM %u KB free before; the deferred frees follow in a few frames)\n",
        RS_SZ[l].w, RS_SZ[l].h, (unsigned)(vram0 >> 10));
#endif
    g_rs.fb[l] = g_rs.tex[l] = g_rs.rb[l] = 0;
    g_rs.ds[l] = NULL;
    g_rs.made[l] = 0;
}
/* whether the scaled world can be used now: the option on, the targets working, the per-frame depth modes in use */
static int rs_wanted(void) {
    return g_gfx.drs && !g_rs.broken && g_depth_reload && g_dls_on;
}
/* the 720 x 408 target exists exactly while the option is on in a level: made at the level's
 * start (under its load, not at the first drop in a fight: 45 ms on the Vita in run 4), made or given back the frame
 * after the option is switched in the pause menu, given back at the level's end. Switching it off also puts the world
 * back at 960 x 544 that frame (drs_ctl_step disabled answers level 0). */
static void rs_sync(void) {
    if (rs_wanted() && !g_rs.made[1]) {
        if (!rs_make(1)) {
            g_rs.broken = 1;
            LOG("dynamic resolution: off for this session (no target)\n");
        }
    } else if (!rs_wanted()) {
        for (int l = 1; l < RS_NT; l++) rs_free(l);
    }
}
static void rs_free_all(void) {
    for (int l = 1; l < RS_NT; l++) rs_free(l);
}
static void rs_level_rt(void *a) {
    drs_timer_level(*(const int *)a);
} /* (in GL order: the frame's scenes' level) */
/* the loop's start, a movie, a pace reset: the next GPU samples measure frames that are not this level's play
 * (the movie's or the load's scenes end up in the first frame's total) */
static void rs_settle(void) {
    g_rs.skip = 20;
}
/* before the frame clear: this frame's level (the controller, from the newest finished frame), the world's target
 * bound, its depth surface for depth_frame_* */
#ifdef GERA_DRS_PROBE
/* (measurement builds) what the first Vita run could not show.
 *  - A "drs:" line every second of play: the frames by world target, the wall frame time and its v-blanks, late
 *    presents, the GPU time by target (the timer's samples), the timer's own counters (scenes, the GPU's busy time and
 * its idle gaps, the last scene's share, the poller's wake-ups and CPU), the main thread's CPU a frame, the render
 * thread's replay and the main thread's waits on it, the controller's state.
 *  - Paused: the same frozen frame drawn in turn natively, off-screen at 960 x 544 (RS_FBO960: the off-screen path's
 * own cost) and at 720 x 408, DP_PHASE frames each, the first DP_SETTLE of a phase dropped (frames in flight); a "drs
 * probe:" line per cycle with each one's GPU ms (min / mean / max).
 */
#define DP_PHASE  45
#define DP_SETTLE 12
#define DP_AB     150
static const int DP_ORDER[RS_NT] = { 0, RS_FBO960, 1 };
static struct {
    uint64_t t0, main0, poll0; /* the second's start: time, the main thread's and the poller's CPU (us) */
    /* frames by target; by v-blanks (5: 5+); fp's late at the start */
    uint32_t frames, nlv[RS_NT], vb[6], late0, wmax;
    double wsum; /* v-blanks summed */
    double gsum[RS_NT];
    uint32_t gn[RS_NT], gmax[RS_NT];
    int ph, pf; /* paused: the phase (DP_ORDER index) and its frame */
    double ps[RS_NT];
    uint32_t pn[RS_NT], pmin[RS_NT], pmax[RS_NT], cycles;
    /* playing: frames into the A/B turn; the timer off in this turn */
    uint32_t abf;
    int ab_off;
} g_dp;
/* (log arguments: a target's paused min / mean / max / n, and a target's mean / max / n this second) */
#define DPV(l)                                                                                                         \
    g_dp.pn[l] ? g_dp.pmin[l] / 1000.0 : 0.0, g_dp.pn[l] ? g_dp.ps[l] / g_dp.pn[l] / 1000.0 : 0.0,                     \
        g_dp.pmax[l] / 1000.0, g_dp.pn[l]
#define DPG(l) g_dp.gn[l] ? g_dp.gsum[l] / g_dp.gn[l] / 1000.0 : 0.0, g_dp.gmax[l] / 1000.0, g_dp.gn[l]
static uint64_t dp_run_us(int uid) { /* a thread's CPU time so far (runClocks, us) */
    SceKernelThreadInfo ti;
    ti.size = sizeof ti;
    return uid < 0 || sceKernelGetThreadInfo(uid, &ti) < 0 ? 0 : (uint64_t)ti.runClocks;
}
static void dp_probe_reset(void) {
    g_dp.ph = g_dp.pf = 0;
    for (int i = 0; i < RS_NT; i++) {
        g_dp.ps[i] = 0;
        g_dp.pn[i] = 0;
        g_dp.pmin[i] = UINT32_MAX;
        g_dp.pmax[i] = 0;
    }
}
static void dp_sample(int lvl, uint32_t us) { /* a finished frame's GPU time, at its target */
    g_dp.gsum[lvl] += us;
    g_dp.gn[lvl]++;
    if (us > g_dp.gmax[lvl]) g_dp.gmax[lvl] = us;
    if (g_paused && lvl == DP_ORDER[g_dp.ph] && g_dp.pf >= DP_SETTLE) {
        g_dp.ps[lvl] += us;
        g_dp.pn[lvl]++;
        if (us < g_dp.pmin[lvl]) g_dp.pmin[lvl] = us;
        if (us > g_dp.pmax[lvl]) g_dp.pmax[lvl] = us;
    }
}
static int dp_paused_target(void) { /* paused: this frame's target (and the cycle's line at its end) */
    if (++g_dp.pf > DP_PHASE) {
        g_dp.pf = 1;
        if (++g_dp.ph == RS_NT) {
            g_dp.cycles++;
            LOG("drs probe (paused frame, cycle %u, %s): GPU ms min / mean / max (n): native %.1f / %.1f / %.1f (%u), off-screen 960x544 "
                "%.1f / %.1f / %.1f (%u), 720x408 %.1f / %.1f / %.1f (%u)\n",
                g_dp.cycles, g_dbg.fps60 ? "60 FPS Mode" : "30 fps", DPV(0), DPV(RS_FBO960), DPV(1));
            dp_probe_reset();
            g_dp.pf = 1;
        }
    }
    return DP_ORDER[g_dp.ph];
}
/* once per play frame (after fp_begin_frame): the second's counters, its line when a second has passed */
static void dp_frame(float step, uint32_t late) {
    uint64_t now = sceKernelGetProcessTimeWide();
    if (!g_dp.t0) {
        g_dp.t0 = now;
        g_dp.late0 = late;
        g_dp.main0 = dp_run_us(sceKernelGetThreadId());
        g_dp.poll0 = dp_run_us(drs_timer_thread());
        DrsTimerStats d;
        drs_timer_stats(&d, 1);
        RqStats q;
        rq_stats(&q, 1);
        return;
    }
    int vb = (int)(step + 0.5f);
    if (vb < 0) vb = 0;
    g_dp.vb[vb < 5 ? vb : 5]++;
    g_dp.wsum += step;
    if ((uint32_t)vb > g_dp.wmax) g_dp.wmax = (uint32_t)vb;
    g_dp.frames++;
    if (now - g_dp.t0 < 1000000) return;
    double sec = (now - g_dp.t0) / 1e6, n = g_dp.frames ? g_dp.frames : 1;
    uint64_t mr = dp_run_us(sceKernelGetThreadId()), pr = dp_run_us(drs_timer_thread());
    DrsTimerStats d;
    drs_timer_stats(&d, 1);
    RqStats q;
    rq_stats(&q, 1);
    double tf = d.frames ? d.frames : 1;
    const DrsCtl *c = &g_rs.ctl;
    LOG("drs f%d: %s%s, timer %s, Dynamic Resolution %s; frames %u (960 / 720 / fbo960: %u / %u / %u), wall %.1f ms mean, "
        "max %u v-blanks, by v-blanks 1/2/3/4/5+ %u/%u/%u/%u/%u, late %u | GPU ms mean / max (n): 960 %.1f / %.1f (%u), "
        "720 %.1f / %.1f (%u), fbo960 %.1f / %.1f (%u) | timer: %u frames, %.1f scenes, busy %.1f ms (last scene %.1f), idle gaps %.1f ms a frame; "
        "poller %.0f wakes / s, CPU %.2f ms / s | main CPU %.1f ms a frame; render thread replay %.1f ms a frame, main waits ahead %.2f ms, drains %.2f ms | "
        "controller level %d, over %d (late %d), spike %d (late %d), calm window %u (over %u, late %u), backoff %d, since change %u, "
        "main CPU smoothed %.1f ms, ratio %.2f\n",
        g_frame, g_paused ? "PAUSED" : "playing", g_dbg.fps60 ? ", 60 FPS Mode" : ", 30 fps",
        g_rs.timing ? "on" : "OFF", g_gfx.drs ? "on" : "off", g_dp.frames, g_dp.nlv[0], g_dp.nlv[1],
        g_dp.nlv[RS_FBO960], g_dp.wsum / n * 1000.0 / 59.94, g_dp.wmax, g_dp.vb[1], g_dp.vb[2], g_dp.vb[3], g_dp.vb[4],
        g_dp.vb[5], late - g_dp.late0, DPG(0), DPG(1), DPG(RS_FBO960), d.frames, d.scenes / tf, d.busy_us / tf / 1000.0,
        d.last_us / tf / 1000.0, d.idle_us / tf / 1000.0, d.wakes / sec, (pr - g_dp.poll0) / 1000.0 / sec,
        (mr - g_dp.main0) / 1000.0 / n, q.rt_busy_us / 1000.0 / n, q.throttle_wait_us / 1000.0 / n,
        q.sync_wait_us / 1000.0 / n, c->level, c->over, c->over_late, c->spike, c->spike_late, c->win_n, c->win_over,
        c->win_late, c->backoff, c->since_change, c->cpu_us / 1000.0, c->ratio);
    uint32_t abf = g_dp.abf;
    int ab = g_dp.ab_off, ph = g_dp.ph, pf = g_dp.pf;
    double ps[RS_NT];
    uint32_t pn[RS_NT], pmin[RS_NT], pmax[RS_NT], cy = g_dp.cycles;
    memcpy(ps, g_dp.ps, sizeof ps);
    memcpy(pn, g_dp.pn, sizeof pn);
    memcpy(pmin, g_dp.pmin, sizeof pmin);
    memcpy(pmax, g_dp.pmax, sizeof pmax);
    memset(&g_dp, 0, sizeof g_dp); /* (the next second; the probe's and the A/B's state kept) */
    g_dp.abf = abf;
    g_dp.ab_off = ab;
    g_dp.ph = ph;
    g_dp.pf = pf;
    g_dp.cycles = cy;
    memcpy(g_dp.ps, ps, sizeof ps);
    memcpy(g_dp.pn, pn, sizeof pn);
    memcpy(g_dp.pmin, pmin, sizeof pmin);
    memcpy(g_dp.pmax, pmax, sizeof pmax);
    g_dp.t0 = now;
    g_dp.late0 = late;
    g_dp.main0 = mr;
    g_dp.poll0 = pr;
}
#endif
/* the main thread's CPU time since the last call (runClocks, us; 0: not measured: off, paused, or the first call
 * after); one sceKernelGetThreadInfo a frame, only while dynamic resolution is on */
static uint32_t rs_main_cpu_us(int on) {
#if defined(__vita__) && !defined(GERA_HOST)
    static uint64_t prev;
    if (!on) {
        prev = 0;
        return 0;
    }
    SceKernelThreadInfo ti;
    ti.size = sizeof ti;
    if (sceKernelGetThreadInfo(sceKernelGetThreadId(), &ti) < 0) {
        prev = 0;
        return 0;
    }
    const uint64_t now = (uint64_t)ti.runClocks, d = prev ? now - prev : 0;
    prev = now;
    return d < 0xffffffffu ? (uint32_t)d : 0xffffffffu;
#else
    (void)on;
    return 0;
#endif
}
static void rs_world_begin(void) {
    /* scaled frames need the depth kept across the world's target switches the same way as the display's (the
     * per-frame modes, depth_frame_begin) */
    rs_sync(); /* (the target made / given back with the option) */
    int on = rs_wanted();
    int tim = on;                         /* the timer this frame */
    if (tim && !g_rs.timing) rs_settle(); /* (just switched on: the samples so far are partial or old) */
    /* (off: the timer records nothing, no cost) */
    if (tim != g_rs.timing) {
        g_rs.timing = tim;
        drs_timer_enable(tim);
    }
    int lvl = -1, late = 0;
    uint32_t us = 0;
    int got = drs_timer_take(&lvl, &us, &late) && lvl >= 0 && lvl < RS_NT;
    if (got && g_rs.skip > 0) {
        g_rs.skip--;
        got = 0;
    }
#ifdef GERA_DRS_PROBE
    if (got) dp_sample(lvl, us);
#endif
    if (g_paused) got = 0;     /* (the frozen frame: held, as it was) */
    int prev = g_rs.ctl.level; /* (g_rs.level is 0 between frames: rs_world_end) */
    const uint32_t cpu = rs_main_cpu_us(on && !g_paused);
    int want = drs_ctl_step(&g_rs.ctl, on, g_dbg.fps60, cpu, got ? lvl : -1, us, late);
    if (want && !rs_make(want)) {
        g_rs.broken = 1;
        want = 0;
        drs_ctl_step(&g_rs.ctl, 0, g_dbg.fps60, 0, -1, 0, 0);
        LOG("dynamic resolution: off for this session (no target)\n");
    }
    if (want != prev)
        LOG("dynamic resolution: %d x %d -> %d x %d (the GPU's last frame %.1f ms at %d x %d%s, main CPU %.1f ms a frame, "
            "native / low ratio %.2f; %s)\n",
            RS_SZ[prev].w, RS_SZ[prev].h, RS_SZ[want].w, RS_SZ[want].h, us / 1000.0, got ? RS_SZ[lvl].w : 0,
            got ? RS_SZ[lvl].h : 0, late ? ", late" : "", g_rs.ctl.cpu_us / 1000.0, g_rs.ctl.ratio,
            g_dbg.fps60 ? "60 FPS Mode" : "30 fps");
#ifdef GERA_DRS_PROBE
    /* (the paused probe: the frozen frame at each target in turn) */
    if (g_paused && on) {
        if (!g_dp.pf && !g_dp.ph) dp_probe_reset(); /* (a new pause: the sums cleared, the minima at their start) */
        int t = dp_paused_target();
        if (t && !rs_make(t)) t = 0;
        want = t;
    } else if (g_dp.pf || g_dp.ph)
        dp_probe_reset();
    g_dp.nlv[want]++;
#endif
    g_rs.level = want;
    g_rs.w = RS_SZ[want].w;
    g_rs.h = RS_SZ[want].h;
    g_wds = want ? g_rs.ds[want] : &gxm_depth_stencil_surface;
    rq_call(rs_level_rt, &want, sizeof want);
    rs_bind_world();
}
/* after the world (the eye overlays and the Viper tint included), before the HUD: a scaled world drawn over the whole
 * display (bilinear), then the display at W x H for the rest of the frame. The display's scene begun here is the
 * frame's last and reads nothing earlier: no forced depth load or store (depth_frame_end puts them back). Its alpha is
 * the world's, as the display's would be (nothing after reads it). */
static void rs_world_end(void) {
    if (!g_rs.level) return;
    const GLuint tex = g_rs.tex[g_rs.level];
    g_rs.level = 0;
    g_rs.w = W;
    g_rs.h = H;
    sceGxmDepthStencilSurfaceSetForceLoadMode(&gxm_depth_stencil_surface, SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_DISABLED);
    sceGxmDepthStencilSurfaceSetForceStoreMode(&gxm_depth_stencil_surface, SCE_GXM_DEPTH_STENCIL_FORCE_STORE_DISABLED);
    g_rs.disp_off = 1;
    rs_bind_world();
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glDisable(GL_STENCIL_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glUseProgram(g_rs.up.p);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glEnableVertexAttribArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, g_rs.up_vbo);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, (void *)0);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glDisableVertexAttribArray(0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glUseProgram(0);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
}
/* GERA: the back buffer sampled in place. glCopyTexSubImage2D on vitaGL waits for the GPU and copies the frame on the
 * CPU (100 ms a frame on the Vita); instead a texture's data pointer is aimed at vitaGL's current display colour
 * buffer (linear RGBA, DISPLAY_STRIDE pixels a row, top row first). It is only sampled from another target's scene,
 * after the display's scene has ended and been stored. */
extern void *gxm_color_surfaces_addr[];
extern unsigned int gxm_back_buffer_index;
extern int DISPLAY_STRIDE;
static GLuint g_bb_tex;
static int g_bb_w;
/* the bound texture's data aimed at vitaGL's current back buffer. vitaGL's own state, so read where the calls are
 * replayed (rq.h: the render thread in threaded mode) */
static void bb_point(void *unused) {
    (void)unused;
    void *bb = gxm_color_surfaces_addr[gxm_back_buffer_index];
    vglOverloadTexDataPointer(GL_TEXTURE_2D, bb);
    /* and the GXM texture the GPU samples: the overload alone left the descriptor on the first allocation (zeros:
     * the copy read transparent black although vglGetTexDataPointer gave the display buffer) */
    SceGxmTexture *gt = vglGetGxmTexture(GL_TEXTURE_2D);
    if (gt && sceGxmTextureGetData(gt) != bb) sceGxmTextureSetData(gt, bb);
}
static GLuint backbuffer_tex(void) {
    /* (dynamic resolution: the world's own target, a plain texture) */
    if (g_rs.level) {
        glBindTexture(GL_TEXTURE_2D, g_rs.tex[g_rs.level]);
        return g_rs.tex[g_rs.level];
    }
    if (!g_bb_tex) {
        g_bb_w = DISPLAY_STRIDE > 0 ? DISPLAY_STRIDE : W;
        glGenTextures(1, &g_bb_tex);
        glBindTexture(GL_TEXTURE_2D, g_bb_tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, g_bb_w, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        LOG("back buffer texture: stride %d\n", g_bb_w);
    }
    glBindTexture(GL_TEXTURE_2D, g_bb_tex);
    /* (the render thread's back buffer, when the GPU work is built) */
    rq_call(bb_point, NULL, 0);
    return g_bb_tex;
}
/* the world's picture as glf_quad's uv rectangle (u0, v0, u1, v1; v0 at the destination's top): the display's rows run
 * top-down in memory and only W of its g_bb_w columns are the picture; an off-screen target's (vitaGL's FBOs, flipped)
 * run bottom-up over its whole texture. Call after backbuffer_tex (g_bb_w). */
static void bb_uvr(float r[4]) {
    if (g_rs.level) {
        r[0] = 0;
        r[1] = 0;
        r[2] = 1;
        r[3] = 1;
    } else {
        r[0] = 0;
        r[1] = 1;
        r[2] = (float)W / (float)g_bb_w;
        r[3] = 0;
    }
}
/* The Viper tint (bucket 0x21): while the node is on and the viewport is the player's camera's
 * (+0x12e8), a quad over the viewport in the colour (255 - c) x a x intensity / 255 x 0.5 (alpha 0xff), blend 5
 * (ONE, ONE, reverse subtract), depth ALWAYS, no depth writes: the frame minus about 63 of its red and blue
 * at the stun's start, fading with the stun. GERA: skipped when its RGB is 0 (it would only zero the destination
 * alpha, which nothing after bucket 0x21 reads). */
static void viper_tint_draw(void) {
    if (!g_viper_on) return;
    uint32_t c = eagl_viper_tint_argb(g_viper_c, g_viper_i);
    if (!(c & 0xffffffu)) return;
    if (!g_fade_vbo) fade_gl_init();
    glUseProgram(g_fade_prog.p);
    glUniform4f(g_fade_col, (float)(c >> 16 & 0xff) / 255.0f, (float)(c >> 8 & 0xff) / 255.0f,
                (float)(c & 0xff) / 255.0f, 1.0f);
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glEnableVertexAttribArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, g_fade_vbo);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, (void *)0);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glBlendEquation(GL_FUNC_REVERSE_SUBTRACT);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBlendEquation(GL_FUNC_ADD);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glDisableVertexAttribArray(0);
    glUseProgram(0);
}
/* The motion blur's pass (first in the present, so after the HUD): while 0.1 < a <= 1,
 * the front buffer (the device's +0x148 = GetBackBuffer2(-1), the last frame presented) drawn over the
 * viewport, colour 0x00ffffff | (int)(a x 255) << 24, blend CONSTANTALPHA / INVCONSTANTALPHA: a of the last frame shown
 * over 1 - a of this one. As each frame keeps the last one's blend, the ghosts trail off.
 * GERA: vitaGL's front buffer (gxm_front_buffer_index: the one queued by the last vglSwapBuffers; three buffers, so
 * never the one drawn now) sampled in place, 1:1 with nearest filtering (the Xbox's 1:1 quad samples texel centres);
 * the alpha as the fragment's (GXM has no constant blend factor): the same blend. No copy and no scene split. */
extern unsigned int gxm_front_buffer_index;
static Prog g_mbp;
static GLint g_mb_a;
static GLuint g_mb_tex, g_mb_vbo;
static int g_mb_w;
static void mblur_gl_init(void) {
    static const char *vs = "attribute vec2 aPos; attribute vec2 aUv0; varying vec2 vUv;\n"
                            "void main() { vUv = aUv0; gl_Position = vec4(aPos, 0.0, 1.0); }\n";
    static const char *fs = "uniform sampler2D tex; uniform float a; varying vec2 vUv;\n"
                            "void main() { gl_FragColor = vec4(texture2D(tex, vUv).rgb, a); }\n";
    g_mbp = make_program(vs, fs);
    g_mb_a = glGetUniformLocation(g_mbp.p, "a");
    g_mb_w = DISPLAY_STRIDE > 0 ? DISPLAY_STRIDE : W;
    glGenTextures(1, &g_mb_tex);
    glBindTexture(GL_TEXTURE_2D, g_mb_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, g_mb_w, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    /* the display buffer's top row first: clip y +1 at v 0 */
    float u1 = (float)W / (float)g_mb_w;
    const float q[24] = { -1, 1, 0, 0, 1, 1, u1, 0, -1, -1, 0, 1, 1, 1, u1, 0, 1, -1, u1, 1, -1, -1, 0, 1 };
    glGenBuffers(1, &g_mb_vbo);
    glBindBuffer(GL_ARRAY_BUFFER, g_mb_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof q, q, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}
/* the bound texture's data aimed at vitaGL's front buffer (vitaGL's state: read where the calls are replayed, rq.h) */
static void mblur_point(void *unused) {
    (void)unused;
    void *fb = gxm_color_surfaces_addr[gxm_front_buffer_index];
    vglOverloadTexDataPointer(GL_TEXTURE_2D, fb);
    SceGxmTexture *gt = vglGetGxmTexture(GL_TEXTURE_2D); /* (the descriptor too, as backbuffer_tex) */
    if (gt && sceGxmTextureGetData(gt) != fb) sceGxmTextureSetData(gt, fb);
}
static void mblur_draw(void) {
    int al;
    if (!eagl_mblur_pass_alpha(&g_mblur, &al)) return;
    if (!g_mbp.p) mblur_gl_init();
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_mb_tex);
    rq_call(mblur_point, NULL, 0); /* (the front buffer when the GPU work is built: rq.h) */
    glUseProgram(g_mbp.p);
    glUniform1f(g_mb_a, (float)al / 255.0f);
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glBindBuffer(GL_ARRAY_BUFFER, g_mb_vbo);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, (void *)0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, (void *)8);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glBlendEquation(GL_FUNC_ADD);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glDisableVertexAttribArray(0);
    glDisableVertexAttribArray(1);
    glBindTexture(GL_TEXTURE_2D, 0);
    glUseProgram(0);
}
static void glow_gl_init(void);
static void glf_quad(int k, GLuint src, int dw, int dh, float u0, float v0, float u1, float v1, float w);
static Prog g_glf[3];
static int g_glf_ok;
static int glow_build(const float *mvp);
static void glow_masks(const float *mvp, const float eye[3]);
static void glow_filter(void);
static void vp_alpha_clear(void);
/* ---------------------------------------------------------------- heat haze (RenderType 3; gfx)
 * Scheduled by a visible RenderType 3 system, once per frame:
 *  - bucket 0x0e: the frame so far copied into a 256 x 256 target (a bilinear quad, blending
 *    off), then four separable blur passes into the two 128 x 128 targets (vertical
 *    from the 256 copy, horizontal, vertical, horizontal); the result becomes;
 *  - bucket 0x10: the RenderType 3 particles write destination alpha only (colour mask 0x1000000, alpha
 *    test > 0, no blending);
 *  - bucket 0x11: a full-screen quad of, RGB only, blended DESTALPHA / INVDESTALPHA.
 * The TextureBlur method (eaglrm.o TextureBlur0, the parameters): the vertex program adds BlurOffset1.xy
 * / .zw and BlurOffset2.xy / .zw to the uv (t0..t3, all the same texture, clamped, bilinear); the combiners sum
 * WeightConst0..3 (0.2019, 0.3, 0.3, 0.202) x t0..t3. The offsets are (1 / source size) x (-1.5, -0.5, +0.5, +1.5)
 * along x (pass 0) or y (pass 1).
 * Bucket 0x0f (scheduled with the composite) clears the frame's destination alpha: the viewport's
 * a full-screen quad of colour 0 with colour writes 0x1000000 (alpha only), depth ALWAYS, opaque. */
static const char *VS_HZ =
    "attribute vec2 aPos; uniform vec4 off1; uniform vec4 off2; varying vec2 vUv0; varying vec2 vUv1;\n"
    "varying vec2 vUv2; varying vec2 vUv3;\n"
    "void main() { gl_Position = vec4(aPos, 0.0, 1.0); vec2 uv = aPos * 0.5 + 0.5;\n"
    "  vUv0 = uv + off1.xy; vUv1 = uv + off1.zw; vUv2 = uv + off2.xy; vUv3 = uv + off2.zw; }\n";
static const char *FS_HZ_BLUR =
    "uniform sampler2D tex0; varying vec2 vUv0; varying vec2 vUv1; varying vec2 vUv2; varying vec2 vUv3;\n"
    "void main() {\n"
    "  vec4 r0 = clamp(0.2019 * texture2D(tex0, vUv0) + 0.3 * texture2D(tex0, vUv1), 0.0, 1.0);\n"
    "  vec4 r1 = clamp(0.3 * texture2D(tex0, vUv2) + 0.202 * texture2D(tex0, vUv3), 0.0, 1.0);\n"
    "  gl_FragColor = clamp(r0 + r1, 0.0, 1.0); }\n";
static const char *FS_HZ_COPY =
    "uniform sampler2D tex0; varying vec2 vUv0; varying vec2 vUv1; varying vec2 vUv2; varying vec2 vUv3;\n"
    "void main() { gl_FragColor = texture2D(tex0, vUv0); }\n";
static Prog g_hz_blur, g_hz_copy;
static GLint g_hz_off1[2], g_hz_off2[2];
static GLuint g_hz_tex[3], g_hz_fb[3], g_hz_vbo; /* 0: 256 copy, 1:, 2 */
static int g_hz_ok, g_hz_frames;
static void heat_haze_tex_init(GLuint t, int w, int h) {
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}
static void haze_gl_init(void) { /* (the targets and the TextureBlur parameters) */
    g_hz_blur = make_program(VS_HZ, FS_HZ_BLUR);
    g_hz_copy = make_program(VS_HZ, FS_HZ_COPY);
    g_hz_off1[0] = glGetUniformLocation(g_hz_blur.p, "off1");
    g_hz_off2[0] = glGetUniformLocation(g_hz_blur.p, "off2");
    g_hz_off1[1] = glGetUniformLocation(g_hz_copy.p, "off1");
    g_hz_off2[1] = glGetUniformLocation(g_hz_copy.p, "off2");
    glGenTextures(3, g_hz_tex);
    glGenFramebuffers(3, g_hz_fb);
    for (int i = 0; i < 3; i++) {
        int sz = i ? 128 : 256;
        heat_haze_tex_init(g_hz_tex[i], sz, sz);
        glBindFramebuffer(GL_FRAMEBUFFER, g_hz_fb[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_hz_tex[i], 0);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    static const float q[12] = { -1, -1, 1, -1, 1, 1, -1, -1, 1, 1, -1, 1 };
    glGenBuffers(1, &g_hz_vbo);
    glBindBuffer(GL_ARRAY_BUFFER, g_hz_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof q, q, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, 0);
    g_hz_ok = 1;
}
static void hz_quad(void) {
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glEnableVertexAttribArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, g_hz_vbo);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, (void *)0);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glDisableVertexAttribArray(0);
}
/* one blur pass of src (size x size) into the bound 128 x 128 target, along y (dir 1) or x (dir 0) */
static void hz_blur(GLuint src, int size, int dir) {
    float f2 = 1.0f / (float)size * 1.5f, f3 = 1.0f / (float)size * 0.5f;
    float o1[4], o2[4];
    if (dir == 0) {
        o1[0] = -f2;
        o1[1] = 0;
        o1[2] = -f3;
        o1[3] = 0;
        o2[0] = f3;
        o2[1] = 0;
        o2[2] = f2;
        o2[3] = 0;
    } else {
        o1[0] = 0;
        o1[1] = -f2;
        o1[2] = 0;
        o1[3] = -f3;
        o2[0] = 0;
        o2[1] = f3;
        o2[2] = 0;
        o2[3] = f2;
    }
    glUniform4fv(g_hz_off1[0], 1, o1);
    glUniform4fv(g_hz_off2[0], 1, o2);
    glBindTexture(GL_TEXTURE_2D, src);
    hz_quad();
}
/* the viewport's alpha clear: bucket 0x0f for the haze, 0x14 for the glow */
static void vp_alpha_clear(void) {
    if (!g_fade_vbo) fade_gl_init();
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glUseProgram(g_fade_prog.p);
    glUniform4f(g_fade_col, 0, 0, 0, 0);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_TRUE);
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glEnableVertexAttribArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, g_fade_vbo);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, (void *)0);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glDisableVertexAttribArray(0);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
}
/* bucket 0x0e. With the depth kept across target switches (depth_reload_init) it runs there, as on the
 * Xbox. Without it (GERA fallback): after bucket 0x1c, as vitaGL would otherwise lose the depth (particles drawn after
 * the blur passes showed through walls); the buckets 0x11..0x1c drawn before it are then in the copy and keep the
 * mask's alpha (their alpha writes are masked). */
static void haze_capture(void) {
    if (!g_hz_ok) haze_gl_init();
    if (!g_glf_ok) glow_gl_init();
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glActiveTexture(GL_TEXTURE0);
    glBindFramebuffer(GL_FRAMEBUFFER, g_hz_fb[0]);
    glViewport(0, 0, 256, 256);
    glUseProgram(g_glf[1].p); /* (256, 256, the back buffer, 0): a plain copy */
#ifdef GERA_PASS_PROBE
    pp_tiny(PPS(PP_HZCOPY) != 0);
#endif
    {
        GLuint src = backbuffer_tex();
        float r[4];
        bb_uvr(r); /* (backbuffer_tex first: g_bb_w) */
        glf_quad(1, src, 256, 256, r[0], r[1], r[2], r[3], 1.0f);
    }
#ifdef GERA_PASS_PROBE
    pp_tiny(PPS(PP_HZBLURT) != 0);
#endif
    glUseProgram(g_hz_blur.p);
    glViewport(0, 0, 128, 128);
    /* is a blur source through its own wrapper */
    glBindTexture(GL_TEXTURE_2D, g_hz_tex[2]);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if (!PPS(PP_HZBLUR)) {
        glBindFramebuffer(GL_FRAMEBUFFER, g_hz_fb[1]);
        hz_blur(g_hz_tex[0], 256, 1);
        glBindFramebuffer(GL_FRAMEBUFFER, g_hz_fb[2]);
        hz_blur(g_hz_tex[1], 128, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, g_hz_fb[1]);
        hz_blur(g_hz_tex[2], 128, 1);
        glBindFramebuffer(GL_FRAMEBUFFER, g_hz_fb[2]);
        hz_blur(g_hz_tex[1], 128, 0);
    }
#ifdef GERA_PASS_PROBE
    pp_tiny(0);
#endif
    /* the result is then sampled through CRefraction::pScreenTexture (the constructor wrap
     * addressing, never changed): the refraction programs, the haze composite and the water's t1 */
    glBindTexture(GL_TEXTURE_2D, g_hz_tex[2]);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glBindTexture(GL_TEXTURE_2D, 0);
    rs_bind_world();
    g_hz_frames++;
#ifdef GERA_PASS_PROBE
    if (PPS(PP_GLNODEPTH) && g_depth_reload) /* (the resume: the scene before the glow copy) */
        sceGxmDepthStencilSurfaceSetForceStoreMode(g_wds, SCE_GXM_DEPTH_STENCIL_FORCE_STORE_DISABLED);
#endif
#ifdef GERA_PASS_PROBE
    g_pp_cap++;
#endif
}
/* bucket 0x11 */
static void haze_composite(void) {
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA);
    glBlendEquation(GL_FUNC_ADD);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE); /* 0x10101 */
    glUseProgram(g_hz_copy.p);
    {
        const float z[4] = { 0, 0, 0, 0 };
        glUniform4fv(g_hz_off1[1], 1, z);
        glUniform4fv(g_hz_off2[1], 1, z);
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_hz_tex[2]);
    hz_quad();
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
}
/* the buckets lo..hi with the projection P and view V (column-major); frame: the frame's render update first */
/* bucket 0xd's translucent models (trans_build / trans_item, after cpt_draw_mesh) */
static EaglPartExt *g_tr;
static int g_ntr, g_ctr;
static const float *g_tr_mvp;
static const float *g_tr_eye;
static int g_tr_amask;
static int trans_build(const float *mvp, const float eye[3]);
static int box_in_view(const float *mvp, const float mn[3], const float mx[3]);
static int refr_build(const float *mvp, const float eye[3]);
static void refr_draw(const float *mvp, const float eye[3]);
static int g_refr_items;
static void trans_item(void *ctx, int id);
static int tracers_build(const float *V, const float eye[3], int ntr);
static void mpart_draw(void *ctx, int model, const float (*M)[16], int n);
static void part_state(const float *mvp, int amask) { /* the particle draw's state */
    glUseProgram(g_part_prog.p);
    glUniformMatrix4fv(g_part_prog.mvp, 1, GL_FALSE, mvp);
    memcpy(g_part_mvp, mvp, sizeof(g_part_mvp));
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(3);
    for (int i = 2; i < 8; i++)
        if (i != 3) glDisableVertexAttribArray(i);
    glActiveTexture(GL_TEXTURE0);
    /* depth test, no writes, no culling */
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    g_part_amask = amask; /* (fallback) after the mask: the alpha stays the mask's */
}
#ifdef GERA_GPUPROF
/* (GPU profile builds) the SPLIT windows: the display scene ended here by a clear of a 16 x 16 target (vitaGL's
 * scene_reset ends the display's scene when the target changes), so the passes before and after are separate GPU
 * scenes. The depth is kept (force store / load: depth_reload_init) and the colour is stored and loaded back; with 2x
 * MSAA the earlier passes' edges are resolved and reloaded, so their anti-aliasing can differ slightly in those
 * windows. */
static GLuint g_gp_fb, g_gp_tex;
static void gp_split_l(const char *label) {
    if (g_gp_phase != 1 || !g_depth_reload) return;
    if (!g_gp_fb) {
        glGenTextures(1, &g_gp_tex);
        glBindTexture(GL_TEXTURE_2D, g_gp_tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glBindTexture(GL_TEXTURE_2D, 0);
        glGenFramebuffers(1, &g_gp_fb);
        glBindFramebuffer(GL_FRAMEBUFFER, g_gp_fb);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_gp_tex, 0);
    } else
        glBindFramebuffer(GL_FRAMEBUFFER, g_gp_fb);
    glViewport(0, 0, 16, 16);
    if (label) gp_tag_next_scene(label); /* (else the section that ran) */
    /* ends the display's scene (labelled with the section that ran) */
    glClear(GL_COLOR_BUFFER_BIT);
    gp_tag_next_scene("(split: 16 x 16 target)");
    rs_bind_world();
}
#define GP_SPLIT()      gp_split_l(NULL)
#define GP_SPLITL(l)    gp_split_l(l)
#define GP_PART_AREA(m) (g_gp_mvp = (m))
#else
#define GP_SPLIT()      ((void)0)
#define GP_SPLITL(l)    ((void)0)
#define GP_PART_AREA(m) ((void)0)
#endif
#ifdef GERA_GPUPROF
/* (GPU profile builds) a frame over 50 ms: its record (prof_frame, before its sections are cleared) */
static void gp_spike_frame(int frame, uint64_t wall, uint32_t run_us) {
    {
        int nsys = eagl_parts_count(g_parts);
        uint32_t np = 0, pu = 0, nt = 0, tu = 0;
        gp_frame_cpu(&np, &pu, &nt, &tu);
        if (wall > 50000 && wall < 300000) { /* (longer ones: the STALL lines) */
            if (g_gp_nsp == GP_SP)
                g_gp_sp_lost++;
            else {
                GpSpike *S = &g_gp_sp[g_gp_nsp++];
                S->frame = frame;
                S->wall_us = (uint32_t)wall;
                S->run_us = run_us;
                S->nsys = nsys;
                S->spawned = g_gp_prev_nsys >= 0 ? nsys - g_gp_prev_nsys : 0;
                S->nquads = g_part_quads;
                S->fill = (float)(g_gp_fr_area / ((double)W * H));
                S->nprog = np;
                S->prog_us = pu;
                S->ntex = nt;
                S->tex_us = tu;
                int o = 0;
                S->top[0] = 0;
                for (int k = 0; k < 6; k++) { /* the frame's 6 largest sections */
                    int b = -1;
                    for (int i = 0; i < g_pf_n; i++)
                        if (g_pf_fr[i] && (b < 0 || g_pf_fr[i] > g_pf_fr[b])) b = i;
                    if (b < 0 || g_pf_fr[b] < 1000) break;
                    int c = snprintf(S->top + o, sizeof(S->top) - o, "%s %.1f; ", g_pf_lab[b], g_pf_fr[b] / 1000.0);
                    g_pf_fr[b] = 0;
                    if (c < 0 || (o += c) >= (int)sizeof(S->top) - 1) break;
                }
            }
        }
        g_gp_prev_nsys = nsys;
        g_gp_fr_area = 0;
    }
}
#endif
/* the level view's particle frame - the render update (eagl_parts_frame), the
 * quads' jobs - at the start of level_draw instead of just before the particles' buckets: the workers make the quads
 * while the main thread draws the sky, the compartments, the characters and the shadows. Nothing in between changes a
 * system, a parent's matrix or the fog (host check). */
#ifdef GERA_PROF
#define PARTS_ON() (g_pf_off ? NULL : g_parts) /* (profiler A/B) the particles off in every other window */
#else
#define PARTS_ON() g_parts
#endif
static void particles_frame(EaglParts *PS, const float *P, const float *V, const float eye[3]) {
    EaglPartCam c;
    memset(&c, 0, sizeof(c));
    for (int k = 0; k < 3; k++) {
        c.right[k] = V[4 * k];
        c.up[k] = V[4 * k + 1];
        c.fwd[k] = -V[4 * k + 2];
        c.pos[k] = eye[k];
    }
    c.fog_on = g_props.ok && !g_fog_off;
    c.fog_start = g_fogu.start;
    c.fog_end = g_fogu.end;
    float m[16]; /* the view frustum, outward planes (Gribb / Hartmann, negated) */
    for (int col = 0; col < 4; col++)
        for (int r = 0; r < 4; r++) {
            float v = 0;
            for (int k = 0; k < 4; k++) v += P[k * 4 + r] * V[col * 4 + k];
            m[col * 4 + r] = v;
        }
    for (int i = 0; i < 6; i++) {
        int axis = i / 2;
        float sg = i & 1 ? -1.0f : 1.0f, pl[4];
        for (int k = 0; k < 4; k++) pl[k] = m[k * 4 + 3] + sg * m[k * 4 + axis];
        float L = sqrtf(pl[0] * pl[0] + pl[1] * pl[1] + pl[2] * pl[2]);
        if (L > 0)
            for (int k = 0; k < 4; k++) pl[k] /= L;
        c.planes[i][0] = -pl[0];
        c.planes[i][1] = -pl[1];
        c.planes[i][2] = -pl[2];
        c.planes[i][3] = pl[3];
    }
    /* the near plane does not cull the particles (the viewmodel's muzzle effects sit inside the level view's) */
    c.planes[4][0] = c.planes[4][1] = c.planes[4][2] = 0;
    c.planes[4][3] = 1e30f;
    c.have_planes = 1;
    WD("particles: generate");
    eagl_parts_frame(PS, &c);
    WD("particles: worker jobs");
    pt_view(P, V, eye); /* (the trim: this view's eye, axis, scale) */
    pj_start(PS);       /* (GERA) the level view's quads on the worker cores */
    WD("particles: submit");
}
static void particles_draw(const float *P, const float *V, const float eye[3], int frame, int lo, int hi) {
    EaglParts *PS = PARTS_ON();
#ifdef GERA_PROF
    if (frame) {
        g_pf_eye[0] = eye[0];
        g_pf_eye[1] = eye[1];
        g_pf_eye[2] = eye[2];
    }
#endif
    float vp[16]; /* the view's mvp (P x V) for the nodes' view test */
    for (int col = 0; col < 4; col++)
        for (int r = 0; r < 4; r++) {
            float v = 0;
            for (int k = 0; k < 4; k++) v += P[k * 4 + r] * V[col * 4 + k];
            vp[col * 4 + r] = v;
        }
    /* (profiling builds) the steps of this section as sections of their own */
    PROF_MARK("draw: particles: glow list");
    /* a glow object is drawn in this view (the first one scheduled 0x14 item) */
    int glow = g_gfx.glow_haze && lo <= 0x14 && hi >= 0x18 && glow_build(vp); /* (Vita Options -> Glow / Heat Haze) */
    PROF_MARK("draw: particles: translucent list");
    int ntr = lo <= 0x0d && 0x0d <= hi ? trans_build(vp, eye) : 0; /* the translucent models in bucket 0xd */
    PROF_MARK("draw: particles: tracers list");
    if (lo <= 0x0d && 0x0d <= hi) ntr = tracers_build(V, eye, ntr); /* and the bullet tracers */
    PROF_MARK("draw: particles: refraction list");
    int nrf = lo <= 0x0e && 0x12 <= hi ? refr_build(vp, eye) : 0; /* the refraction-flag models in bucket 0x12 */
    PROF_MARK("draw: particles: the rest");
    if (lo <= 0x12 && 0x12 <= hi && !nrf) g_refr_items = 0; /* (the viewmodel's call, 0x1d.., has no bucket 0x12) */
    if (!PS && !glow && !ntr && !nrf) return;
    if (!g_part_prog_ok) {
        g_part_prog = make_program(VS_PART, FS_PART);
        g_part_nd = make_program(VS_PART, FS_PART_ND);
        g_part_prog_ok = 1;
    }
    pt_view(P, V, eye); /* (the trim: this pass's eye, axis, scale) */
    float mvp[16];
    for (int col = 0; col < 4; col++)
        for (int r = 0; r < 4; r++) {
            float v = 0;
            for (int k = 0; k < 4; k++) v += P[k * 4 + r] * V[col * 4 + k];
            mvp[col * 4 + r] = v;
        }
    /* the buckets in index order; the items other systems schedule between the particle buckets:
     *  0x0e haze copy and blur, 0x0f alpha clear, 0x11 haze composite;
     *  0x14 alpha clear, 0x15 the glow objects' alpha, 0x18 the post
     *  filters (the glow filter) */
    /* (Vita Options -> Glow / Heat
     * Haze: off, no capture for it, no 0x0f / 0x11, its particles not
     * drawn; a refraction model keeps its capture) */
    int haze = g_gfx.glow_haze && PS && lo <= 0x0e && hi >= 0x11 && eagl_parts_haze(PS);
    int late = haze && !g_depth_reload; /* GERA fallback: the haze copy after everything (above) */
    /* scheduled 0x0e (a RenderType 3 system, a refraction node) */
    int cap = (haze && !late) || nrf;
    for (int b = lo, amask = 0; b <= hi;) {
        int e = b; /* particles in [b, e] up to the next item */
        while (e < hi && !(cap && e + 1 == 0x0e) && !(haze && (e + 1 == 0x0f || e + 1 == 0x11)) &&
               !(nrf && e + 1 == 0x12) && !(glow && (e + 1 == 0x14 || e + 1 == 0x18)))
            e++;
        PROF_MARK("draw: particles: the passes between buckets");
        /* (no display draw in haze_capture after
         * its last target switch; the glow filter, if any, comes later) */
        if (cap && b == 0x0e) {
            if (!PPS(PP_HAZE)) haze_capture();
            if (!glow) depth_last_split();
        }
        if (haze && b == 0x0f && !PPS(PP_HZCLR)) vp_alpha_clear();
        if (haze && b == 0x11) {
            if (late)
                amask = 1;
            else if (!PPS(PP_HAZE) && !PPS(PP_HZCOMP))
                haze_composite();
        }
        if (nrf && b == 0x12) {
            PROF_MARK("draw: particles: refraction draw");
            refr_draw(mvp, eye);
        }
        if (glow && b == 0x14 && !PPS(PP_GLOW)) {
            PROF_MARK("draw: particles: glow masks");
            if (!PPS(PP_GLCLR)) vp_alpha_clear();
            if (!PPS(PP_GLMASK)) glow_masks(mvp, eye);
        }
        if (glow && b == 0x18) {
            PROF_MARK("draw: particles: glow filter");
            if (PPS(PP_GLOW))
                depth_last_split();
            else
                glow_filter(); /* (depth_last_split inside: before its composite draw) */
        }
        PROF_MARK("draw: particles: the rest");
        if (PS || (ntr && b <= 0x0d && 0x0d <= e)) {
            GP_SPLITL("particles: before the quads (haze / refraction / glow passes, clears, earlier passes)");
#ifdef GERA_PASS_PROBE
            g_pp_grp = !frame ? 3 : b < 0x0e ? 0 : b < 0x18 ? 1 : 2;
            GP_PART_AREA(mvp); /* (the fill table: this pass's matrix before its batches) */
            if (frame && PPS(PP_VMPRIME) && e >= 0x1a && g_pp_cv) {
                glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
                eagl_chars_draw_viewmodel(g_pp_cv);
                for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
                glActiveTexture(GL_TEXTURE0);
                glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            }
#endif
            part_state(mvp, amask);
            g_tr_mvp = mvp;
            g_tr_eye = eye;
            g_tr_amask = amask;
            eagl_parts_emit_ext(PS, b, e, part_batch, NULL, 0x0d, g_tr, ntr, trans_item);
            GP_PART_AREA(mvp);
            part_flush();
            GP_SPLITL("particles: the quads (+ bucket 0xd models, tracers)");
            g_part_amask = 0;
        }
        b = e + 1;
    }
    PROF_MARK("draw: particles: the end (jobs, state)");
    if (frame) pj_end(); /* (the first-person buckets are made in the draw) */
    if (late) {
        haze_capture();
        haze_composite();
    } /* (fallback) 0x0e's copy and blur, 0x11's composite */
    glDisable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glDepthMask(GL_TRUE);
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glUseProgram(0);
}

static int g_glow_pass; /* glow_masks is drawing: the glow-flag meshes are drawn */
/* the uniform values cpt_draw_mesh last set on the program ds->cur in this pass (bit set: the value held).
 * A uniform keeps its value in its program until written (GL; vitaGL stores it in the program's own buffer, the
 * location naming that program's uniform), and only cpt_draw_mesh writes the level programs' uniforms (main.c: the
 * other programs' writers use their own Prog / locations), so while ds->cur stays the program, a value equal to the one
 * held need not be sent again: the draw reads the same uniforms. Forgotten when the program changes (the cache is that
 * program's), and by a caller whose code between draws may have changed state (the refraction pass's water). */
enum {
    UC_TT0 = 1,
    UC_AREF = 8,
    UC_AOUT = 16,
    UC_FOGMIX = 32,
    UC_K0 = 64,
    UC_FALL0 = 1024,
    UC_ENV = 16384,
    UC_LGT = 32768,
    UC_RFR = 65536
};
typedef struct {
    uint32_t ok;
    float tt[3][4], aref, aout, fogmix[2], k[4][4], fall[4][4], env, lgt[8][4], rfr[4];
} UnifCache;
/* the level programs' draw state across meshes */
typedef struct {
    const Prog *cur;
    int st_blend, st_cull, st_zw, mvp_dirty;
    uint32_t st_func;
    /* jon: cpt_draw_mesh draws meshes [m, jend) from the joined list (jidx bound) */
    int jon;
    uint32_t jend;
    UnifCache uc;
} DrawState;
int g_unifskip_on = 1; /* 0: every uniform sent at every draw, as before */
uint32_t g_uc_total;   /* (the pause test's count: uniforms skipped) */
#ifdef GERA_PROF
/* the window's: uniforms sent, skipped; self-check skips checked, differing, unknown */
uint32_t g_uc_pf[6];
int g_uc_check; /* this frame's skips checked against rq's uniform model (every 16th frame) */
#endif
/* 1: v (n bytes) is what the program ds->cur holds in this slot (skip the upload); 0: send it (the slot now holds v) */
static inline int uc_held(DrawState *ds, uint32_t bit, void *slot, const void *v, size_t n, GLint loc) {
    (void)loc;
    if (!g_unifskip_on) return 0;
    if ((ds->uc.ok & bit) && !memcmp(slot, v, n)) {
#ifdef GERA_PROF
        g_uc_pf[1]++;
#ifdef GERA_RENDER_THREAD
        if (g_uc_check && loc != -1) {
            int h = rq_unif_model_holds(loc, v, (uint32_t)n);
            g_uc_pf[2]++;
            if (h == 0)
                g_uc_pf[3]++;
            else if (h < 0)
                g_uc_pf[4]++;
        }
#endif
#endif
        g_uc_total++;
        return 1;
    }
    memcpy(slot, v, n);
    ds->uc.ok |= bit;
#ifdef GERA_PROF
    g_uc_pf[0]++;
#endif
    return 0;
}
/* one mesh of container ci with the given MVP (column-major), the render state as its method sets it */
static int g_trans_pass;             /* drawing bucket 0xd's translucent models (trans_item) */
static int g_refr_pass;              /* drawing bucket 0x12's refraction-flag models (refr_draw) */
static GLuint refr_screen_tex(void); /* CRefraction::pScreenTexture: the 0x0e copy's blurred result */
static const float *g_rf_world;      /* refr_draw: a bullet distortion's model matrix (row vectors), else NULL */
static int g_trans_off;              /* (diagnostics) the translucent models not drawn */
#ifdef GERA_DRAWPROF
/* GERA_DRAWPROF: the CPU cost of cpt_draw_mesh's draws, by profiler section: GERA's own state setup (the
 * calls before glDrawElements), vitaGL's glDrawElements, and sceGxmDraw inside it; the shader patcher's program
 * creates; and how many draws have exactly the previous draw's state (program, matrix, every uniform value, textures
 * and their modes, blend / depth / cull, buffers): the room for joining draws without changing what is drawn. A
 * measurement only: nothing is drawn differently. */
typedef struct {
    uint32_t ci, uniq;
    const void *pr;
    float mvp[16];
    int32_t blend, zw, cull, own, stat, kind, olu;
    uint32_t fn;
    float tt[12], aref, aout, fog[2], k[4][4], fall[4][4], env, rfr[4];
    int32_t li[4];
    GLuint t[3];
    uint32_t cm[6];
} DpSig;
#define DP_NS 96
typedef struct {
    uint64_t setup, draw, gxm, frag_us, vprog_us;
    uint32_t n, same, adj, prog, frag, vprog, idx;
} DpSec;
static DpSec g_dp[DP_NS];
static DpSig g_dp_sig, g_dp_prev;
static uint32_t g_dp_prev_ci, g_dp_prev_m;
static int g_dp_prev_ok, g_dp_prev_sec;
static int g_dp_in; /* cpt_draw_mesh's glDrawElements runs (the wraps attribute to it) */
static uint64_t g_dp_gxm_all, g_dp_gxm_in;
static uint32_t g_dp_gxm_n, g_dp_uniq, g_dp_other;
static double g_dp_tcal = -1; /* microseconds per sceKernelGetProcessTimeWide call */
static inline int dp_sec(void) {
    return g_pf_cur >= 0 && g_pf_cur < DP_NS ? g_pf_cur : 0;
}
int __real_sceGxmDraw(SceGxmContext *c, SceGxmPrimitiveType p, SceGxmIndexFormat f, const void *d, unsigned int n);
int __wrap_sceGxmDraw(SceGxmContext *c, SceGxmPrimitiveType p, SceGxmIndexFormat f, const void *d, unsigned int n) {
    uint64_t t = sceKernelGetProcessTimeWide();
    int r = __real_sceGxmDraw(c, p, f, d, n);
    uint64_t e = sceKernelGetProcessTimeWide() - t;
    g_dp_gxm_all += e;
    g_dp_gxm_n++;
    /* another path drew: the next mesh doesn't follow a mesh */
    if (g_dp_in)
        g_dp_gxm_in += e;
    else
        g_dp_prev_ok = 0;
    if (!g_dp_in) g_dp_other++;
    return r;
}
int __real_sceGxmShaderPatcherCreateFragmentProgram(SceGxmShaderPatcher *sp, SceGxmShaderPatcherId id,
                                                    SceGxmOutputRegisterFormat of, SceGxmMultisampleMode ms,
                                                    const SceGxmBlendInfo *bi, const SceGxmProgram *vp,
                                                    SceGxmFragmentProgram **out);
int __wrap_sceGxmShaderPatcherCreateFragmentProgram(SceGxmShaderPatcher *sp, SceGxmShaderPatcherId id,
                                                    SceGxmOutputRegisterFormat of, SceGxmMultisampleMode ms,
                                                    const SceGxmBlendInfo *bi, const SceGxmProgram *vp,
                                                    SceGxmFragmentProgram **out) {
    uint64_t t = sceKernelGetProcessTimeWide();
    int r = __real_sceGxmShaderPatcherCreateFragmentProgram(sp, id, of, ms, bi, vp, out);
    if (g_dp_in) {
        DpSec *s = &g_dp[dp_sec()];
        s->frag++;
        s->frag_us += sceKernelGetProcessTimeWide() - t;
    }
    return r;
}
int __real_sceGxmShaderPatcherCreateVertexProgram(SceGxmShaderPatcher *sp, SceGxmShaderPatcherId id,
                                                  const SceGxmVertexAttribute *a, unsigned int na,
                                                  const SceGxmVertexStream *s, unsigned int ns,
                                                  SceGxmVertexProgram **out);
int __wrap_sceGxmShaderPatcherCreateVertexProgram(SceGxmShaderPatcher *sp, SceGxmShaderPatcherId id,
                                                  const SceGxmVertexAttribute *a, unsigned int na,
                                                  const SceGxmVertexStream *s, unsigned int ns,
                                                  SceGxmVertexProgram **out) {
    uint64_t t = sceKernelGetProcessTimeWide();
    int r = __real_sceGxmShaderPatcherCreateVertexProgram(sp, id, a, na, s, ns, out);
    if (g_dp_in) {
        DpSec *q = &g_dp[dp_sec()];
        q->vprog++;
        q->vprog_us += sceKernelGetProcessTimeWide() - t;
    }
    return r;
}
static void dp_report(FILE *f, int n) {
    if (g_dp_tcal < 0) { /* the timer's own cost, once */
        uint64_t a = sceKernelGetProcessTimeWide(), b = a;
        for (int i = 0; i < 2000; i++) b = sceKernelGetProcessTimeWide();
        g_dp_tcal = (double)(b - a) / 2000.0;
    }
    fprintf(
        f,
        " draw cost (GERA_DRAWPROF; timer %.3f us a call, 4-5 calls a draw; per frame): sceGxmDraw %.1f calls %.2f ms in all, "
        "%.1f outside cpt_draw_mesh;",
        g_dp_tcal, (double)g_dp_gxm_n / n, g_dp_gxm_all / 1000.0 / n, (double)g_dp_other / n);
    for (int i = 0; i < DP_NS; i++) {
        DpSec *s = &g_dp[i];
        if (!s->n) continue;
        fprintf(
            f,
            " [%s] %.1f draws (%.0f indices), GERA setup %.2f ms, glDrawElements %.2f ms (sceGxmDraw %.2f), program setups %.1f, "
            "patcher creates frag %.2f (%.2f ms) vert %.2f (%.2f ms), same state as the previous draw %.1f (next mesh %.1f);",
            i < g_pf_n ? g_pf_lab[i] : "-", (double)s->n / n, (double)s->idx / n, s->setup / 1000.0 / n,
            s->draw / 1000.0 / n, s->gxm / 1000.0 / n, (double)s->prog / n, (double)s->frag / n,
            s->frag_us / 1000.0 / n, (double)s->vprog / n, s->vprog_us / 1000.0 / n, (double)s->same / n,
            (double)s->adj / n);
    }
    fprintf(f, " |");
    memset(g_dp, 0, sizeof(g_dp));
    g_dp_gxm_all = 0;
    g_dp_gxm_n = 0;
    g_dp_other = 0;
}
#define DPS(st) (st)
#else
#define DPS(st) ((void)0)
#endif
static void cpt_draw_mesh(uint32_t ci, uint32_t m, const float *mvp, const float eye[3], DrawState *ds) {
    static const Prog *const KPROG[K_NKIND] = { &g_plain, &g_lmp,   &g_env,  &g_two,   &g_twolm, &g_fall1,
                                                &g_fall2, &g_color, &g_glow, &g_rtex1, &g_rlm,   &g_rfall };
    const CptGpu *g = &g_gpu[ci];
    const EaglCptMesh *me = &g_cpt[ci].meshes[m];
    /* a joined run (ds->jon): container-wide indices, so the attributes from the buffers' start */
    uintptr_t v = ds->jon ? 0 : g->vofs[m];
    int kind = g_meshkind[ci][m];
#ifdef GERA_DRAWPROF
    memset(&g_dp_sig, 0, sizeof g_dp_sig);
    g_dp_sig.ci = ci;
    g_dp_sig.kind = kind;
    uint64_t dp_t0 = sceKernelGetProcessTimeWide();
#endif
    /* placed objects with the glow flag (.msh +0x44 bit 1; the bloom cards, family Msh_Glow) draw only in bucket 0x15,
     * into the destination alpha (glow_masks) */
    /* placed objects with the refraction flag (.msh +0x44 bit 0, tested before the glow flag):
     * both models only in bucket 0x12 (refr_draw) */
    if ((int)ci == g_objci && (me->mshflags & 1) != (g_refr_pass != 0)) return;
    if (me->mshflags & 2 && !(me->mshflags & 1) && !g_glow_pass) return;
    /* a placed object's translucent model (.msh slot 1, the definition's +0x24) draws in bucket 0xd (trans_draw) */
    if ((int)ci == g_objci && !g_glow_pass && !g_refr_pass && (me->slot == 1) != g_trans_pass) return;
    const Prog *pr = kind == K_LM && g_lm_half ? &g_lmhalf : KPROG[kind];
    /* variant 4 (wrote 4 into the group's ComputationIndex and its ActiveLights): the lit program */
    const int8_t *li = g_mlidx && g_mlidx[ci] ? g_mlidx[ci][m] : NULL;
    int lit = li && li[0] >= 0 && kind <= K_FALL2 && !g_lights_off;
    if (lit) pr = &g_lit[kind];
    /* a placed object's node with its model lit (variant 4) */
    int olu = -1;
    if ((int)ci == g_objci && g_olu && g_olmesh && !g_olit_off &&
        (kind == K_PLAIN || kind == K_ENV || kind == K_COLOR || kind == K_TWO)) {
        int u = g_olmesh[m];
        if (u >= 0 && u < g_oln && g_olu[u].lit) {
            olu = u;
            pr = &g_olit[kind];
        }
    }
    /* a gun, shell or thrown object with its model lit (variant 4) */
    int gunlit = (int)ci == g_wpnci && g_gun_irr && !g_olit_off &&
                 (kind == K_PLAIN || kind == K_ENV || kind == K_COLOR || kind == K_TWO);
    if (gunlit) pr = &g_olit[kind];
    /* GPU only (mesh_fast): no discard where the test cannot fail; no blend where it is a copy */
    uint8_t fast = g_meshfast && g_meshfast[ci] && !g_no_state ? g_meshfast[ci][m] : 0;
    if (MF_ND(fast) && pr->nd > 0) {
        pr = &g_ndp[pr->nd - 1];
        g_noop_total += !(fast & MF_NOTEST);
    }
    if (PPSKY(PP_SKYNAT) && pr->nd > 0) pr = &g_ndp[pr->nd - 1]; /* (the probe: the sky's layers without the test) */
    if (kind == K_ENV && (int)ci == g_objci && g_objgpu && g_objgpu[m]) { /* its env position through wld */
        pr = olu >= 0 ? &g_olenvw : &g_envw;
        if (MF_ND(fast) && pr->nd > 0) pr = &g_ndp[pr->nd - 1];
    }
    int uses_uv1 = kind == K_LM || kind == K_TWO || kind == K_TWOLM || kind == K_FALL2 || kind == K_RLM;
    int uses_nrm = kind == K_ENV || kind == K_FALL1 || kind == K_FALL2 || kind == K_RFALL || lit || olu >= 0 || gunlit;
    if (pr != ds->cur || ds->mvp_dirty) {
        if (uses_uv1)
            glEnableVertexAttribArray(2);
        else
            glDisableVertexAttribArray(2);
        if (uses_nrm)
            glEnableVertexAttribArray(4);
        else
            glDisableVertexAttribArray(4);
        if (kind == K_TWOLM)
            glEnableVertexAttribArray(5);
        else
            glDisableVertexAttribArray(5);
        if (kind == K_ENV)
            glEnableVertexAttribArray(6);
        else
            glDisableVertexAttribArray(6);
        glUseProgram(pr->p);
        glUniformMatrix4fv(pr->mvp, 1, GL_FALSE, mvp);
        glUniform3fv(pr->fogcol, 1, g_fogu.rgb);
        glUniform2f(pr->fogrange, g_fogu.start, g_fogu.end);
        if (pr->campos >= 0) glUniform3fv(pr->campos, 1, eye);
        if (pr != ds->cur) ds->uc.ok = 0; /* another program: its values are not known */
        ds->cur = pr;
        ds->mvp_dirty = 0;
        DPS(g_dp[dp_sec()].prog++);
    }
    DPS((g_dp_sig.pr = pr, memcpy(g_dp_sig.mvp, mvp, sizeof g_dp_sig.mvp), g_dp_sig.olu = olu));
    /* render state (GeoPrimState) */
    int blend = me->st.blend && !g_no_state && !(fast & MF_OPAQUE) && !PPSKY(PP_SKYNBL);
    if (blend != ds->st_blend) {
        if (blend)
            glEnable(GL_BLEND);
        else
            glDisable(GL_BLEND);
        ds->st_blend = blend;
    }
    if (blend) {
        /* constant-alpha factors become SRC_ALPHA with the constant written as the fragment alpha */
        GLenum sf = me->st.src == 0x8003 ? GL_SRC_ALPHA : me->st.src, df = me->st.dst == 0x8003 ? GL_SRC_ALPHA
                                                                           : me->st.dst == 0x8004
                                                                               ? GL_ONE_MINUS_SRC_ALPHA
                                                                               : me->st.dst;
        uint32_t fn = (uint32_t)sf << 16 ^ (uint32_t)df << 4 ^ me->st.eq;
        if (fn != ds->st_func) {
            glBlendFunc(sf, df);
            glBlendEquation(me->st.eq);
            ds->st_func = fn;
        }
        DPS(g_dp_sig.fn = fn);
    }
    int zw = me->st.zwrite || g_no_state;
    if (zw != ds->st_zw) {
        glDepthMask(zw ? GL_TRUE : GL_FALSE);
        ds->st_zw = zw;
    }
    int cull = me->st.cull && !g_no_state;
    if (cull != ds->st_cull) {
        if (cull)
            glEnable(GL_CULL_FACE);
        else
            glDisable(GL_CULL_FACE);
        ds->st_cull = cull;
    }
    DPS((g_dp_sig.blend = blend, g_dp_sig.zw = zw, g_dp_sig.cull = cull));
    /* the per-draw uniforms below: each sent unless the program already holds its value (uc_held) */
    if (pr->tt[0] >= 0) { /* the texture matrices (rows 0, 1, 3) */
        float tt[12];
        mesh_tt(me, tt);
        for (int q = 0; q < 3; q++)
            if (pr->tt[q] >= 0 && !uc_held(ds, UC_TT0 << q, ds->uc.tt[q], tt + 4 * q, 16, pr->tt[q]))
                glUniform4fv(pr->tt[q], 1, tt + 4 * q);
        DPS(memcpy(g_dp_sig.tt, tt, sizeof tt));
    }
    if (pr->aref >= 0) {
        float ar = g_no_state ? 0.5f : me->st.atest && !PPSKY(PP_SKYNAT) ? me->st.aref / 255.0f : -1.0f;
        if (!uc_held(ds, UC_AREF, &ds->uc.aref, &ar, 4, pr->aref)) glUniform1f(pr->aref, ar);
    }
    {
        float ao = blend && me->st.const_alpha ? (me->st.colour >> 24) / 255.0f : -1.0f;
        if (!uc_held(ds, UC_AOUT, &ds->uc.aout, &ao, 4, pr->aout)) glUniform1f(pr->aout, ao);
        const float fm[2] = { me->fog_c, g_fog_off || !g_props.ok ? 0.0f : me->fog_k };
        if (!uc_held(ds, UC_FOGMIX, ds->uc.fogmix, fm, 8, pr->fogmix)) glUniform2f(pr->fogmix, fm[0], fm[1]);
    }
    DPS((g_dp_sig.aref = pr->aref >= 0 ? (g_no_state     ? 0.5f
                                          : me->st.atest ? me->st.aref / 255.0f
                                                         : -1.0f)
                                       : 0.0f,
         g_dp_sig.aout = blend && me->st.const_alpha ? (me->st.colour >> 24) / 255.0f : -1.0f,
         g_dp_sig.fog[0] = me->fog_c, g_dp_sig.fog[1] = g_fog_off || !g_props.ok ? 0.0f : me->fog_k));
    for (int i = 0; i < 4; i++) {
        if (pr->k[i] >= 0) { /* constants enter the combiners through unsigned mappings: clamp to [0, 1] */
            float kk[4];
            for (int a2 = 0; a2 < 4; a2++) kk[a2] = fminf(fmaxf(me->ps[i][a2], 0.0f), 1.0f);
            if (!uc_held(ds, UC_K0 << i, ds->uc.k[i], kk, 16, pr->k[i])) glUniform4fv(pr->k[i], 1, kk);
            DPS(memcpy(g_dp_sig.k[i], kk, sizeof kk));
        }
        if (pr->fall[i] >= 0) {
            if (!uc_held(ds, UC_FALL0 << i, ds->uc.fall[i], me->vs[i], 16, pr->fall[i]))
                glUniform4fv(pr->fall[i], 1, me->vs[i]);
            DPS(memcpy(g_dp_sig.fall[i], me->vs[i], 16));
        }
    }
    if (kind == K_ENV) {
        if (!uc_held(ds, UC_ENV, &ds->uc.env, &me->vs[0][0], 4, pr->envmode)) glUniform1f(pr->envmode, me->vs[0][0]);
        DPS(g_dp_sig.env = me->vs[0][0]);
    }
    if ((int)ci == g_objci && g_objgpu && g_objgpu[m]) { /* its part's matrix: mvp x M */
        const float *M = eagl_objects_mesh_matrix(g_objw, m);
        float P[16];
        for (int c2 = 0; c2 < 4; c2++)
            for (int r = 0; r < 4; r++)
                P[c2 * 4 + r] = mvp[r] * M[c2 * 4] + mvp[4 + r] * M[c2 * 4 + 1] + mvp[8 + r] * M[c2 * 4 + 2] +
                                mvp[12 + r] * M[c2 * 4 + 3];
        glUniformMatrix4fv(pr->mvp, 1, GL_FALSE, P);
        if (kind == K_ENV) glUniformMatrix4fv(pr->wld, 1, GL_FALSE, M);
        ds->mvp_dirty = 1;                /* (the next mesh sets the caller's mvp again) */
        DPS(g_dp_sig.uniq = ++g_dp_uniq); /* (its own matrix: counted as never the same) */
#ifdef GERA_LOG
        static int warned; /* (obj_gpu_ok's kinds: the position only in VS_POS) */
        if (!warned && (lit || (kind != K_PLAIN && kind != K_LM && kind != K_TWO && kind != K_TWOLM &&
                                kind != K_COLOR && !(kind == K_ENV && pr->wld >= 0)))) {
            warned = 1;
            LOG("placed objects: GPU mesh %u drawn with kind %d (lit %d): its program reads world positions\n",
                (unsigned)m, kind, lit);
        }
#endif
    }
    if (pr->rfr >= 0) {
        if (!uc_held(ds, UC_RFR, ds->uc.rfr, me->rfr, 16, pr->rfr)) glUniform4fv(pr->rfr, 1, me->rfr);
        DPS(memcpy(g_dp_sig.rfr, me->rfr, 16));
    }
    DPS(g_dp_sig.uniq = kind == K_RFALL || kind == K_RTEX1 || kind == K_RLM ? ++g_dp_uniq : g_dp_sig.uniq);
    if (pr->rdbg >= 0) glUniform1f(pr->rdbg, (float)g_refr_dbg);
    /* the model matrix: a bullet distortion's (g_rf_world); a placed object's mesh: world
     * positions, the unit's rotation on the normal */
    if (kind == K_RFALL) {
        static const float I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
        int u = (int)ci == g_objci && g_olmesh && g_olu ? g_olmesh[m] : -1;
        const float *M = g_rf_world ? g_rf_world : u >= 0 && u < g_oln ? g_olu[u].M : I;
        float nr[12] = { M[0], M[4], M[8], 0, M[1], M[5], M[9], 0, M[2], M[6], M[10], 0 };
        glUniformMatrix4fv(pr->wld, 1, GL_FALSE, g_rf_world ? g_rf_world : I);
        glUniform4fv(pr->nrot, 3, nr);
    }
    if (lit) { /* Compartment::Lights through ActiveLights (c[-59]) */
        float lg[8][4];
        for (int k = 0; k < 4; k++) {
            const float *e = li[k] >= 0 ? g_cldata[ci][li[k]] : NULL;
            for (int a = 0; a < 4; a++) {
                lg[2 * k][a] = e ? e[a] : 0.0f;
                lg[2 * k + 1][a] = e ? e[4 + a] : 1e6f;
            }
        }
        if (!uc_held(ds, UC_LGT, ds->uc.lgt, lg, sizeof lg, pr->lgt)) glUniform4fv(pr->lgt, 8, &lg[0][0]);
        DPS((g_dp_sig.li[0] = li[0], g_dp_sig.li[1] = li[1], g_dp_sig.li[2] = li[2], g_dp_sig.li[3] = li[3]));
    }
    if (olu >= 0 || gunlit) {
        const float *M = gunlit ? g_gun_M : g_olu[olu].M;
        float nr[12] = { M[0], M[4], M[8], 0, M[1], M[5], M[9], 0, M[2], M[6], M[10], 0 };
        glUniform4fv(pr->irr, 10, gunlit ? g_gun_irr : olight_block(olu));
        glUniform4fv(pr->nrot, 3, nr);
    }
    GLuint t1 = kind == K_ENV                                           ? g_meshenv[ci][m]
                : kind == K_LM || kind == K_RLM                         ? g_meshlm[ci][m]
                : (kind == K_TWO || kind == K_TWOLM || kind == K_FALL2) ? g_mesh2nd[ci][m]
                                                                        : 0;
    /* texture stages with each binding's own address mode (wrap / clamp) */
    if (t1) {
        glActiveTexture(GL_TEXTURE1);
        bind_stage(t1, me->clamp[1], me->mip[1]);
    }
    if (kind == K_TWOLM) {
        glActiveTexture(GL_TEXTURE2);
        bind_stage(g_meshlm[ci][m], me->clamp[2], me->mip[2]);
    }
    /* the refraction programs' screen stage (Texture1: 1, Texture1Lightmap: 2, Falloff: 0): its own clamped, bilinear,
     * unmipped target */
    if (kind == K_RTEX1) {
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, refr_screen_tex());
    }
    if (kind == K_RLM) {
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, refr_screen_tex());
    }
    glActiveTexture(GL_TEXTURE0);
    if (kind == K_RFALL)
        glBindTexture(GL_TEXTURE_2D, refr_screen_tex());
    else
        bind_stage(g_meshtex[ci][m] ? g_meshtex[ci][m] : g_white, me->clamp[0], me->mip[0]);
    DPS((g_dp_sig.t[0] = g_meshtex[ci][m] ? g_meshtex[ci][m] : g_white, g_dp_sig.t[1] = t1,
         g_dp_sig.t[2] = kind == K_TWOLM ? g_meshlm[ci][m] : 0, g_dp_sig.cm[0] = me->clamp[0],
         g_dp_sig.cm[1] = me->clamp[1], g_dp_sig.cm[2] = me->clamp[2], g_dp_sig.cm[3] = me->mip[0],
         g_dp_sig.cm[4] = me->mip[1], g_dp_sig.cm[5] = me->mip[2]));
    /* the positions (and env positions) of a rewritable placed-object mesh from its own buffers (CptGpu); every other
     * attribute from the shared ones */
    int own = g->dofs && g->dofs[m] != DOFS_NONE, stat = own && g->dstat && g->dstat[m];
    uintptr_t pv = own ? g->dofs[m] : v;
    glBindBuffer(GL_ARRAY_BUFFER, stat ? g->gpos : own ? g->dpos : g->pos);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, (void *)(pv * 12));
    glBindBuffer(GL_ARRAY_BUFFER, g->uv);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 0, (void *)(v * 8));
    if (uses_uv1) {
        glBindBuffer(GL_ARRAY_BUFFER, g->uv2);
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 0, (void *)(v * 8));
    }
    if (kind == K_TWOLM) {
        glBindBuffer(GL_ARRAY_BUFFER, g->uv3);
        glVertexAttribPointer(5, 2, GL_FLOAT, GL_FALSE, 0, (void *)(v * 8));
    }
    if (kind == K_ENV) {
        glBindBuffer(GL_ARRAY_BUFFER, stat ? g->genvp : own ? g->denvp : g->envp);
        glVertexAttribPointer(6, 3, GL_FLOAT, GL_FALSE, 0, (void *)(pv * 12));
    }
    if (uses_nrm) {
        glBindBuffer(GL_ARRAY_BUFFER, g->nrm);
        glVertexAttribPointer(4, 3, GL_FLOAT, GL_FALSE, 0, (void *)(v * 12));
    }
    glBindBuffer(GL_ARRAY_BUFFER, g->col);
    glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, 0, (void *)(v * 4));
#ifdef GERA_DRAWPROF
    g_dp_sig.own = own;
    g_dp_sig.stat = stat;
    uint64_t dp_t1 = sceKernelGetProcessTimeWide(), dp_g0 = g_dp_gxm_in;
    g_dp_in = 1;
#endif
    if (ds->jon)
        glDrawElements(GL_TRIANGLE_STRIP,
                       (GLsizei)(g->jofs[ds->jend - 1] + g_cpt[ci].meshes[ds->jend - 1].nindices - g->jofs[m]),
                       GL_UNSIGNED_SHORT, (void *)(uintptr_t)(g->jofs[m] * 2));
    else
        glDrawElements(GL_TRIANGLE_STRIP, me->nindices, GL_UNSIGNED_SHORT, (void *)(uintptr_t)(g->iofs[m] * 2));
#ifdef GERA_DRAWPROF
    g_dp_in = 0;
    uint64_t dp_t2 = sceKernelGetProcessTimeWide();
    {
        int s = dp_sec();
        DpSec *q = &g_dp[s];
        q->n++;
        q->idx += ds->jon ? g->jofs[ds->jend - 1] + g_cpt[ci].meshes[ds->jend - 1].nindices - g->jofs[m] : me->nindices;
        q->setup += dp_t1 - dp_t0;
        q->draw += dp_t2 - dp_t1;
        q->gxm += g_dp_gxm_in - dp_g0;
        if (g_dp_prev_ok && g_dp_prev_sec == s && !memcmp(&g_dp_sig, &g_dp_prev, sizeof g_dp_sig)) {
            q->same++;
            if (g_dp_prev_ci == ci && m == g_dp_prev_m + 1) q->adj++;
        }
        g_dp_prev = g_dp_sig;
        g_dp_prev_ok = 1;
        g_dp_prev_sec = s;
        g_dp_prev_ci = ci;
        g_dp_prev_m = m;
    }
#endif
}
/* ---------------------------------------------------------------- the translucent bucket (0xd)
 * A placed object's RigidRenderNode submits its translucent model (the definition's +0x24, .msh slot 1) to
 * the node's +0x94 bucket (0xd; 0x12 with the refraction flag, 0x15 with the glow flag) keyed by int(|node
 * origin - camera|^2) (the node's +0x50, the camera's +0xa0), with (lit variant 4 as the opaque model). The
 * bucket is one max-heap with the particles (RenderType 0-2) on the unsigned key, then the second word (the particles'
 * 0): far to near. GERA: one item per light unit (= render node) with its slot-1 meshes in order; the key from the
 * unit's origin. The glow-flag ones are glow_masks', the refraction-flag ones (.msh +0x44 bit 0) refr_draw's (bucket
 * 0x12, after the screen copy). */
static int tr_cmp(const void *a, const void *b) {
    const EaglPartExt *x = a, *y = b;
    if (x->key != y->key) return x->key < y->key ? 1 : -1;
    if (x->key2 != y->key2) return x->key2 < y->key2 ? 1 : -1;
    return x->id - y->id;
}
/* the placed objects' meshes' boxes for the per-frame view lists (glow_build, trans_build, refr_build):
 * each mesh's box made once from its vertices and kept until repose rewrites them (the
 * update's dirty marks clear it, eagl_objects_update's caller); a run's box is the union of its meshes' boxes in the
 * same order with the same comparisons, so it is the box the vertex loop over the run gives, bit for bit */
static void mesh_box_union(const EaglCpt *c, uint32_t m, float mn[3], float mx[3]) {
    const EaglCptMesh *me = &c->meshes[m];
    if (!g_mbox && c->nmesh) {
        g_mbox = malloc(c->nmesh * sizeof(*g_mbox));
        g_mbox_ok = calloc(c->nmesh, 1);
        g_mbox_n = c->nmesh;
        if (!g_mbox || !g_mbox_ok) {
            free(g_mbox);
            free(g_mbox_ok);
            g_mbox = NULL;
            g_mbox_ok = NULL;
            g_mbox_n = 0;
        }
    }
    if (!g_mbox || m >= g_mbox_n) { /* (no cache: the vertex loop as before) */
        for (uint32_t v = 0; v < me->count; v++)
            for (int a = 0; a < 3; a++) {
                float x = me->pos[v * 3 + a];
                if (x < mn[a]) mn[a] = x;
                if (x > mx[a]) mx[a] = x;
            }
        return;
    }
    float *b = g_mbox[m];
    if (!g_mbox_ok[m]) {
        for (int a = 0; a < 3; a++) {
            b[a] = INFINITY;
            b[3 + a] = -INFINITY;
        }
        for (uint32_t v = 0; v < me->count; v++)
            for (int a = 0; a < 3; a++) {
                float x = me->pos[v * 3 + a];
                if (x < b[a]) b[a] = x;
                if (x > b[3 + a]) b[3 + a] = x;
            }
        g_mbox_ok[m] = 1;
    }
#ifdef GERA_HOST
    { /* (host check, HOST_MBOX_CHECK=1) the kept box against the vertices as they are now, bit for bit */
        static int on = -1;
        static unsigned n, bad, inval;
        if (on < 0) on = getenv("HOST_MBOX_CHECK") != NULL;
        if (on) {
            float f[6];
            for (int a = 0; a < 3; a++) {
                f[a] = INFINITY;
                f[3 + a] = -INFINITY;
            }
            for (uint32_t v = 0; v < me->count; v++)
                for (int a = 0; a < 3; a++) {
                    float x = me->pos[v * 3 + a];
                    if (x < f[a]) f[a] = x;
                    if (x > f[3 + a]) f[3 + a] = x;
                }
            n++;
            if (memcmp(f, b, sizeof f)) {
                bad++;
                if (bad <= 20) LOG("mbox check: mesh %u's kept box differs\n", (unsigned)m);
            }
            if (n % 20000 == 0) LOG("mbox check: %u boxes checked, %u differ\n", n, bad);
            (void)inval;
        }
    }
#endif
    for (int a = 0; a < 3; a++) {
        if (b[a] < mn[a]) mn[a] = b[a];
        if (b[3 + a] > mx[a]) mx[a] = b[3 + a];
    }
}
/* the objects' slot-1 meshes (not glow-flagged), in mesh order */
static int32_t *g_trmesh;
static int g_ntrmesh = -1;
static int trans_build(const float *mvp, const float eye[3]) {
    g_ntr = 0;
    if (g_objci < 0 || g_trans_off) return 0;
    const EaglCpt *c = &g_cpt[g_objci];
    if (g_ntrmesh < 0) {
        g_trmesh = malloc((c->nmesh ? c->nmesh : 1) * sizeof(int32_t));
        g_ntrmesh = 0;
        for (uint32_t m = 0; g_trmesh && m < c->nmesh; m++)
            if (c->meshes[m].slot == 1 && !(c->meshes[m].mshflags & 3)) g_trmesh[g_ntrmesh++] = (int32_t)m;
        LOG("translucent models: %d placed-object meshes (.msh slot 1; refraction and glow ones excluded)\n",
            g_ntrmesh);
    }
    const uint8_t *hidden = eagl_objects_hidden(g_objw);
    for (int i = 0; i < g_ntrmesh;) { /* runs of meshes of one unit (node) */
        int m = g_trmesh[i], u = g_olmesh ? g_olmesh[m] : -1, j = i + 1;
        while (j < g_ntrmesh && u >= 0 && g_olmesh[g_trmesh[j]] == u) j++;
        /* the engine submits a node when the scene graph finds it in the view: GERA tests its meshes' box (as
         * refr_build) */
        float mn[3] = { INFINITY, INFINITY, INFINITY }, mx[3] = { -INFINITY, -INFINITY, -INFINITY };
        for (int q = i; q < j; q++) {
            if (hidden && hidden[g_trmesh[q]]) continue;
            mesh_box_union(c, (uint32_t)g_trmesh[q], mn, mx);
        }
        if (mn[0] <= mx[0] && box_in_view(mvp, mn, mx)) {
            float o[3];
            if (u >= 0 && u < g_oln) memcpy(o, &g_olu[u].M[12], 12);
            /* (no unit: a vertex) */
            else {
                const EaglCptMesh *me = &c->meshes[m];
                o[0] = me->pos[0];
                o[1] = me->pos[1];
                o[2] = me->pos[2];
            }
            float dx = o[0] - eye[0], dy = o[1] - eye[1], dz = o[2] - eye[2];
            float d = dx * dx;
            d = d + dy * dy;
            d = d + dz * dz;
            if (g_ntr == g_ctr) {
                g_ctr = g_ctr ? g_ctr * 2 : 64;
                EaglPartExt *g = realloc(g_tr, g_ctr * sizeof(EaglPartExt));
                if (!g) break;
                g_tr = g;
            }
            g_tr[g_ntr++] = (EaglPartExt){ (uint32_t)(int32_t)d, 0, i | (j - i) << 20 };
        }
        i = j;
    }
    qsort(g_tr, g_ntr, sizeof(EaglPartExt), tr_cmp);
    return g_ntr;
}
/* ---------------------------------------------------------------- the bullet tracers (bucket 0xd)
 * ProjectileBullet's render node submits to bucket 0xd keyed by int(|bullet
 * +0xa0 - camera +0xa0|^2), second word 0, in the same heap as the particles and the translucent models; its draw
 * emits one triangle strip through the tracer's immediate renderer:
 * the gun's texture (else BulletTracer), colour 0x80ffffff, blend SRC_ALPHA / INV_SRC_ALPHA, depth LEQUAL without
 * writes, no culling, alpha test ALWAYS (0x207, ref 0), no fog. GERA: one particle-batch quad (render type 2, the
 * same blend), its corners in the order that keeps the strip's diagonal v1-v2 (and its two triangles). */
static EaglTracerDraw *g_trd;
static int g_ntrd, g_ctrd;
static int tracers_build(const float *V, const float eye[3], int ntr) {
    int pool = eagl_chars_tracers(NULL, 0, NULL, NULL, NULL); /* one per bullet at most */
    if (pool <= 0) return ntr;
    if (g_ctrd < pool) {
        EaglTracerDraw *t = realloc(g_trd, (size_t)pool * sizeof(*g_trd));
        if (!t) return ntr;
        g_trd = t;
        g_ctrd = pool;
    }
    float fwd[3], up[3]; /* the camera's world rows 1 / 2, as the particles take them */
    for (int k = 0; k < 3; k++) {
        up[k] = V[4 * k + 1];
        fwd[k] = -V[4 * k + 2];
    }
    g_ntrd = eagl_chars_tracers(g_trd, g_ctrd, eye, fwd, up);
    if (!g_ntrd) return ntr;
    for (int i = 0; i < g_ntrd; i++) {
        if (g_ntr == g_ctr) {
            g_ctr = g_ctr ? g_ctr * 2 : 64;
            EaglPartExt *g = realloc(g_tr, g_ctr * sizeof(EaglPartExt));
            if (!g) break;
            g_tr = g;
        }
        g_tr[g_ntr++] = (EaglPartExt){ g_trd[i].key, 0, -1 - i };
    }
    qsort(g_tr, g_ntr, sizeof(EaglPartExt), tr_cmp);
    return g_ntr;
}
static void tracer_item(int i) {
    if (i < 0 || i >= g_ntrd) return;
    const EaglTracerDraw *t = &g_trd[i];
    static const float I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    GLuint tx = t->tex > 0 && t->tex < g_ntrtex && g_trtex[t->tex] ? g_trtex[t->tex] : g_trtex[0];
    EaglPartQuad q; /* fan v1 v0 v2 v3 = the strip's (v1 v0 v2), (v1 v2 v3) */
    static const int ord[4] = { 1, 0, 2, 3 };
    static const float uv[4][2] = { { 0, 0 }, { 0, 1 }, { 1, 0 }, { 1, 1 } }; /* v0 .. v3 */
    for (int k = 0; k < 4; k++) {
        memcpy(q.p[k], t->v[ord[k]], 12);
        q.uv[k][0] = uv[ord[k]][0];
        q.uv[k][1] = uv[ord[k]][1];
    }
    q.argb = 0x80ffffffu;
    EaglPartBatch b;
    memset(&b, 0, sizeof(b));
    b.q = &q;
    b.n = 1;
    b.world = I;
    b.render_type = 2;
    b.bucket = 0x0d;
    b.tex = (void *)(uintptr_t)tx;
    if (tx) part_batch(NULL, &b); /* (BulletTracer exists on every campaign level) */
}
static void trans_item(void *ctx, int id) {
    (void)ctx;
    PROF_MARK("particles: bucket 0xd models and tracers");
    if (id < 0) {
        tracer_item(-1 - id);
        return;
    } /* a tracer (tracers_build) */
    int i = id & 0xFFFFF, n = id >> 20;
    part_flush();
    const uint8_t *hidden = eagl_objects_hidden(g_objw);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(3);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_gpu[g_objci].idx);
    DrawState ds = { NULL, -1, -1, -1, 1, 0 };
    g_trans_pass = 1;
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    for (int q = i; q < i + n; q++)
        if (!hidden || !hidden[g_trmesh[q]])
            cpt_draw_mesh((uint32_t)g_objci, (uint32_t)g_trmesh[q], g_tr_mvp, g_tr_eye, &ds);
    g_trans_pass = 0;
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    part_state(g_tr_mvp, g_tr_amask);
}
/* a mesh particle system's item in bucket 0xd: per particle, oldest first, the model's opaque slot then its
 * translucent one (with ComputationIndex 3, no light unit), at the particle's matrix (gpModelMatrix = the
 * matrix: the model's own GeoPrimState decides the blend and the depth writes) */
static void mpart_draw(void *ctx, int model, const float (*M)[16], int n) {
    (void)ctx;
    PROF_MARK("particles: mesh particles");
    if (g_wpnci < 0 || model < 0 || model >= g_nmpm || !g_mpm || !g_mpm[model].count || !g_tr_mvp) return;
    part_flush();
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(3);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_gpu[g_wpnci].idx);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    DrawState ds = { NULL, -1, -1, -1, 1, 0 };
    for (int i = 0; i < n; i++) {
        float im[16]; /* mvp x the particle's world (rows: GL's column-major) */
        for (int c = 0; c < 4; c++)
            for (int r = 0; r < 4; r++) {
                float v = 0;
                for (int k = 0; k < 4; k++) v += g_tr_mvp[k * 4 + r] * M[i][c * 4 + k];
                im[c * 4 + r] = v;
            }
        ds.mvp_dirty = 1;
        for (uint32_t m = 0; m < g_mpm[model].count; m++)
            cpt_draw_mesh((uint32_t)g_wpnci, g_mpm[model].first + m, im, g_tr_eye, &ds);
    }
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    part_state(g_tr_mvp, g_tr_amask);
}
/* ---------------------------------------------------------------- refraction (bucket 0x12; CRefraction, gfx) A placed
 * object whose .msh flags have bit 0 (69 campaign meshes: 1_3's corridor glass, the atrium
 * / vault floor overlays; 1_80 / 1_81's pools; BulletDistortion) submits both its models to bucket 0x12 instead of 4 /
 * 0xd (the static-mesh path likewise), each time also calling: once a frame that
 * schedules bucket 0x0e's frame copy and blur (shared with the heat haze) and bucket 0x13's reset (the current-target
 * index back to -1). The draw callback is the models' usual, so the
 * mesh's own method draws it: Msh_Refractive_* sample CRefraction::pScreenTexture (which the original points at
 * its result through) at the offset screen position; other families (the 1_80 pools' Msh_Texture1 /
 * Texture2) just draw after the copy.
 * Keys: the translucent model's int(|node +0x50 - camera +0xa0|^2); the opaque model's item leaves its key word
 * unwritten (stack contents), so its place among bucket 0x12's items is not defined. GERA: both models of a node keyed
 * by the node's distance, far to near (the bucket's max-heap), the opaque one first.
 * Visibility: the engine submits a node only when the scene graph finds it in the view; GERA tests the node's meshes'
 * box against the clip volume, so the copy (about 3.5 fps on the Vita) runs only when one is in view.
 * Stencil-flag meshes (bit 2, with bit 0: 1_10's sanded glass, 1_33's sauna glass, 1_81's DB_Water02) also mark the
 * stencil and get water surface (CRefraction::WaterMat ...) inside the mark: water_draw below. */
static EaglPartExt *g_rf;
static int g_nrf, g_crf;
/* the objects' refraction-flag meshes, both slots, in mesh order */
static int32_t *g_rfmesh;
static int g_nrfmesh = -1;
/* g_refr_items: (diagnostics) the items drawn in the last frame */
static GLuint refr_screen_tex(void) {
    PP_USE();
    return g_hz_ok ? g_hz_tex[2] : g_white;
}
/* ---------------------------------------------------------------- the stencil water (CRefraction, flag 4 ->
 * the grid and constants in eagl_water.c)
 * A model whose .msh flags have bit 2 (with bit 0, so in bucket 0x12: 1_10's NRM_Sanded_Glass_01..03 (slot 0), 1_33's
 * DMW_BH_SaunaGlass / Crack and 1_81's NXM_OR_DB_Water02 (slot 1)) is drawn inside a stencil mark:
 * ref = ++0x8ef624 (a byte; on its wrap the viewport's stencil is cleared and ref = 1), func ALWAYS, ops KEEP (fail) /
 * KEEP (z-fail) / REPLACE (pass), enabled; the model with its own method; then func EQUAL and(viewport, the
 * node matrix's z): the Moh3_Msh_Water method over the screen grid, opaque (no blending), depth ALWAYS, no z-writes, no
 * culling, a quad list; then func ALWAYS and the test off.
 * Moh3_Msh_Water0 (eaglrm.o; decoded): the grid vertex x WaterMatWorld -> r7 (the water plane, y up, plane y = 0);
 * oPos = r7 x WaterMat; t0 = the noise (WorldTexMat's x / z of the grid vertex x WaterScale.x + .y, wrap, anisotropic,
 * the file's 8 mip levels, trilinear; COLORSIGN R / G / B from the 'i' block's flag 2: du = B, dv = G signed); t1 =
 * bump-env(pScreenTexture, the screen position with VPAdjust + BUMPENVMAT1 (du, dv)); t2 = bump-env(stage 2, the screen
 * position + 0.5 (du, dv)): the method binds only stages 0 and 1, so stage 2 is still last blur source
 * (GERA g_hz_tex[1]) with its wrapper's matrix (0.5, 0, 0, 0.5) and clamp; oD0 = LightReflectDir; oD1 = lit's
 * specular max(N.H, 0)^32 (N = up, H = the eye vector + LightDir.xyz, normalised). Combiners: d = (2 oD0 - 1) . (2 t2 -
 * 1), a = max(d, 0)^8; r0 = max((a - 0.5) + (oD1 - 0.5), 0); out = t1.rgb + r0, alpha t1.a (no fog: the program has no
 * oFog). pScreenTexture's wrapper keeps the constructor's wrap addressing: nothing sets
 * it. GERA deviations: the camera's field of view and aspect are the Vita's (W x H, g_fovy); NV2A signed texels taken
 * as byte / 127; quads drawn as triangles (0, 1, 2) (0, 2, 3); the noise frames are loaded only on levels with a flag-4
 * mesh (the engine loads them on every level). */
static const char *VS_WATER =
    "attribute vec4 aPos; uniform mat4 wWorld; uniform mat4 wMat; uniform mat4 wTex;\n"
    "uniform vec4 wEye; uniform vec4 wLDir; uniform vec4 wScale; uniform vec4 wVP;\n"
    "varying vec2 vT0; varying vec2 vT1; varying vec2 vT2; varying float vSpec;\n"
    "void main() {\n"
    "  vec4 r7 = wWorld * aPos; vec4 r0 = wMat * r7;\n"
    "  gl_Position = vec4(r0.x, r0.y, 2.0 * r0.z - r0.w, r0.w);\n" /* D3D clip z [0, w] -> GL [-w, w] */
    "  float rw = 1.0 / (r0.w + r0.w);\n"
    "  vec2 r11 = wVP.zw * vec2(r0.x + r0.w, r0.y - r0.w) + wVP.xy * r0.w;\n"
    /* oT1: the screen with VPAdjust (top 0) */
    "  vT1 = vec2(r11.x, -r11.y) * rw;\n"
    "  vT2 = vec2(r0.x + r0.w, r0.w - r0.y) * rw;\n" /* oT2: the screen (top 0) */
    "  vec3 r3 = wEye.xyz - r7.xyz; r3 = r3 * inversesqrt(dot(r3, r3));\n"
    "  vec3 h = r3 + wLDir.xyz; float nh = h.y * inversesqrt(dot(h, h));\n"
    "  vSpec = clamp(nh > 0.0 ? pow(nh, wLDir.w) : 0.0, 0.0, 1.0);\n" /* lit (x = 32 > 0): max(N.H, 0)^w */
    "  vec4 r8 = wTex * aPos; vT0 = vec2(r8.x, r8.z) * wScale.x + wScale.y; }\n";
/* (diagnostics, logging build: D-pad up) 1: t1 alone, 2: the noise's (du, dv) x 4 + 0.5 as red / green, 3: the specular
 * sum */
static const char *FS_WATER =
    "uniform sampler2D tex0; uniform sampler2D tex1; uniform sampler2D tex2;\n"
    "uniform vec4 wBump1; uniform vec4 wBump2; uniform vec4 wLRefl; uniform float rdbg;\n"
    "varying vec2 vT0; varying vec2 vT1; varying vec2 vT2; varying float vSpec;\n"
    "void main() {\n"
    "  vec4 n = texture2D(tex0, vT0);\n"
    "  vec2 d = clamp((vec2(n.b, n.g) * 255.0 - 128.0) / 127.0, -1.0, 1.0);\n" /* signed B / G, stored + 128 */
    "  vec2 u1 = vT1 + vec2(wBump1.x * d.x + wBump1.z * d.y, wBump1.y * d.x + wBump1.w * d.y);\n"
    "  vec2 u2 = vT2 + vec2(wBump2.x * d.x + wBump2.z * d.y, wBump2.y * d.x + wBump2.w * d.y);\n"
    "  vec4 t1 = texture2D(tex1, vec2(u1.x, 1.0 - u1.y));\n"
    "  vec3 t2 = texture2D(tex2, vec2(u2.x, 1.0 - u2.y)).rgb;\n"
    "  float a = clamp(dot(2.0 * wLRefl.rgb - 1.0, 2.0 * t2 - 1.0), -1.0, 1.0);\n"
    "  a = max(a, 0.0); a = a * a; a = a * a; a = a * a;\n"
    "  vec3 s = max(clamp(vec3(a - 0.5) + (vSpec - 0.5), -1.0, 1.0), 0.0);\n"
    "  vec3 c = clamp(t1.rgb + s, 0.0, 1.0);\n"
    "  c = rdbg < 0.5 ? c : rdbg < 1.5 ? t1.rgb : rdbg < 2.5 ? vec3(clamp(d * 4.0 + 0.5, 0.0, 1.0), 0.0) : s;\n"
    "  gl_FragColor = vec4(c, t1.a); }\n";
static EaglWater g_water;
static GLuint g_wnoise[WATER_FRAMES];
static int g_wnoise_n;
static Prog g_wprog;
static int g_wgl_ok;
static GLuint g_wvbo, g_wibo;
static GLint g_wu_world, g_wu_mat, g_wu_tex, g_wu_eye, g_wu_ldir, g_wu_scale, g_wu_vp, g_wu_b1, g_wu_b2, g_wu_lrefl;
static uint8_t g_stencil_ref;
static float g_cam_fwd[3], g_cam_tan_y = 0.5f; /* the frame's camera (level_draw): forward, tan of the half fov up */
static int g_water_draws;                      /* (diagnostics) water surfaces drawn since the level started */
/* the noise frames w00..w16_bump.xsh (wrap, 128 x 128 ARGB with 8 levels); the signed B / G
 * stored + 128 so that bilinear filtering of the bytes is the filtering of the signed values */
static void water_load(const Viv *lv, const EaglCpt *c) {
    int n4 = 0;
    for (uint32_t m = 0; c && m < c->nmesh; m++) n4 += (c->meshes[m].mshflags & 5) == 5;
    eagl_water_level(&g_water);
    g_water_draws = 0;
    for (int k = 0; k < g_wnoise_n; k++)
        if (g_wnoise[k]) tex_delete(g_wnoise[k]);
    g_wnoise_n = 0;
    if (!n4) {
        LOG("stencil water: no flag-4 meshes\n");
        return;
    }
    int ok = 0;
    for (int k = 0; k < WATER_FRAMES; k++) {
        char nm[16];
        snprintf(nm, sizeof nm, "w%02d_bump.xsh", k);
        const VivEntry *e = viv_find(lv, nm);
        uint8_t *b = e ? viv_read(lv, e) : NULL;
        ShpxImage img;
        g_wnoise[k] = 0;
        if (b && !shpx_decode_index(b, e->size, 0, &img)) {
            if (!img.compressed)
                for (int L = 0; L < img.levels; L++)
                    for (uint32_t i = 0; i + 3 < img.level_size[L]; i += 4) {
                        img.pixels[img.level_off[L] + i + 1] ^= 0x80;
                        img.pixels[img.level_off[L] + i + 2] ^= 0x80;
                    }
            g_wnoise[k] = upload(&img);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
            tex_mip_mode(g_wnoise[k], TEX_MIP_LINEAR);                           /* +0x1c = 2 */
            glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, 4.0f); /* +0x14 = 3, max anisotropy 4 */
            ok += img.type == SHPX_ARGB && img.width == 128 && img.height == 128;
            if (k == 0)
                LOG("stencil water: noise %s %ux%u type 0x%02x, %d levels\n", nm, img.width, img.height, img.type,
                    img.levels);
            shpx_free(&img);
        } else
            LOG("stencil water: %s %s\n", nm, b ? "not decoded" : "missing");
        free(b);
    }
    g_wnoise_n = WATER_FRAMES;
    glBindTexture(GL_TEXTURE_2D, 0);
    LOG("stencil water: %d flag-4 meshes; %d of %d noise frames 128 x 128 ARGB\n", n4, ok, WATER_FRAMES);
}
static void water_gl_init(void) {
    g_wprog = make_program(VS_WATER, FS_WATER);
    GLuint p = g_wprog.p;
    g_wu_world = glGetUniformLocation(p, "wWorld");
    g_wu_mat = glGetUniformLocation(p, "wMat");
    g_wu_tex = glGetUniformLocation(p, "wTex");
    g_wu_eye = glGetUniformLocation(p, "wEye");
    g_wu_ldir = glGetUniformLocation(p, "wLDir");
    g_wu_scale = glGetUniformLocation(p, "wScale");
    g_wu_vp = glGetUniformLocation(p, "wVP");
    g_wu_b1 = glGetUniformLocation(p, "wBump1");
    g_wu_b2 = glGetUniformLocation(p, "wBump2");
    g_wu_lrefl = glGetUniformLocation(p, "wLRefl");
    glGenBuffers(1, &g_wvbo);
    glGenBuffers(1, &g_wibo);
    g_wgl_ok = 1;
}
/* inside the mark (the caller has set the stencil func EQUAL) */
static void water_draw(const float eye[3], float z) {
    if (!g_wnoise_n || !g_hz_ok) return;
    if (!g_wgl_ok) water_gl_init();
    float tx = g_cam_tan_y * (float)W / (float)H;
    EaglWaterCam c = { { eye[0], eye[1], eye[2] },
                       { g_cam_fwd[0], g_cam_fwd[1], g_cam_fwd[2] },
                       tx,
                       g_cam_tan_y,
                       0.0f,
                       0.0f,
                       (float)RS_W,
                       (float)RS_H,
                       (float)RS_W,
                       (float)RS_H }; /* (the world's viewport) */
    int rebuild = !g_water.built;
    eagl_water_draw_setup(&g_water, &c, z);
    if (rebuild) { /* the grid: its quads as two triangles each */
        static uint16_t tri[WATER_MAX_QUADS * 6];
        for (int q = 0; q < g_water.nquad; q++) {
            const uint16_t *s = &g_water.quad[q * 4];
            uint16_t *t = &tri[q * 6];
            t[0] = s[0];
            t[1] = s[1];
            t[2] = s[2];
            t[3] = s[0];
            t[4] = s[2];
            t[5] = s[3];
        }
        glBindBuffer(GL_ARRAY_BUFFER, g_wvbo);
        glBufferData(GL_ARRAY_BUFFER, g_water.nvert * 16, g_water.vert, GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_wibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, g_water.nquad * 12, tri, GL_STATIC_DRAW);
        LOG("stencil water: grid %d vertices, %d quads (fov %.4f, aspect %.4f)\n", g_water.nvert, g_water.nquad,
            g_water.grid_fov, g_water.grid_aspect);
    }
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_ALWAYS);
    glDepthMask(GL_FALSE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glUseProgram(g_wprog.p);
    /* row-vector arrays as GL's column-major: v x M */
    glUniformMatrix4fv(g_wu_world, 1, GL_FALSE, g_water.mat_world);
    glUniformMatrix4fv(g_wu_mat, 1, GL_FALSE, g_water.mat);
    glUniformMatrix4fv(g_wu_tex, 1, GL_FALSE, g_water.tex_mat);
    glUniform4fv(g_wu_eye, 1, g_water.eye);
    glUniform4fv(g_wu_ldir, 1, EAGL_WATER_LIGHT_DIR);
    glUniform4fv(g_wu_scale, 1, EAGL_WATER_SCALE);
    glUniform4fv(g_wu_vp, 1, g_water.vp_adjust);
    glUniform4fv(g_wu_b1, 1, g_water.bump1);
    glUniform4fv(g_wu_b2, 1, EAGL_WATER_BUMP2);
    glUniform4fv(g_wu_lrefl, 1, EAGL_WATER_LIGHT_REFLECT);
    if (g_wprog.rdbg >= 0) glUniform1f(g_wprog.rdbg, (float)g_refr_dbg);
    int fr = g_water.frame < 0 ? 0 : g_water.frame >= WATER_FRAMES ? WATER_FRAMES - 1 : g_water.frame;
    /* stage 2 */
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, g_hz_tex[1]);
    /* pScreenTexture (wraps) */
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, g_hz_tex[2]);
    PP_USE();
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_wnoise[fr] ? g_wnoise[fr] : g_white);
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glEnableVertexAttribArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, g_wvbo);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 16, (void *)0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_wibo);
    glDrawElements(GL_TRIANGLES, g_water.nquad * 6, GL_UNSIGNED_SHORT, (void *)0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glDisableVertexAttribArray(0);
    glDepthFunc(GL_LEQUAL);
    g_water_draws++;
#ifdef GERA_LOG
    if (g_water_draws == 1 || g_water_draws % 600 == 0)
        LOG("stencil water: draw %d at z %.2f (eye height %.2f, noise frame %d, stencil ref %d)\n", g_water_draws, z,
            g_water.eye[1], g_water.frame, g_stencil_ref);
#endif
}
/* the box [mn, mx] against the clip volume of mvp (column-major): 0 when all corners are outside one plane */
static int box_in_view(const float *mvp, const float mn[3], const float mx[3]) {
    float cl[8][4];
    for (int i = 0; i < 8; i++) {
        float p[3] = { i & 1 ? mx[0] : mn[0], i & 2 ? mx[1] : mn[1], i & 4 ? mx[2] : mn[2] };
        for (int r = 0; r < 4; r++) cl[i][r] = mvp[r] * p[0] + mvp[4 + r] * p[1] + mvp[8 + r] * p[2] + mvp[12 + r];
    }
    for (int pl = 0; pl < 6; pl++) {
        int a = pl >> 1, out = 0;
        for (int i = 0; i < 8; i++) {
            float v = pl & 1 ? cl[i][3] - cl[i][a] : cl[i][3] + cl[i][a];
            if (v < 0) out++;
        }
        if (out == 8) return 0;
    }
    return 1;
}
static int refr_item(uint32_t key, int id) {
    if (g_nrf == g_crf) {
        int cc = g_crf ? g_crf * 2 : 32;
        EaglPartExt *g = realloc(g_rf, cc * sizeof(EaglPartExt));
        if (!g) return 0;
        g_rf = g;
        g_crf = cc;
    }
    g_rf[g_nrf++] = (EaglPartExt){ key, 0, id };
    return 1;
}
static int refr_build(const float *mvp, const float eye[3]) {
    g_nrf = 0;
    if (!g_depth_reload) return 0; /* (the copy needs the depth kept across target switches) */
    /* the bullets' fly-by distortions past their delay, their box in view; id bit 30 */
    for (int i = g_dst_act; g_dst_count && g_wpnci >= 0 && i >= 0; i = g_dst[i].next) {
        const Distort *d = &g_dst[i];
        if (0.0f < d->delay) continue;
        float mn[3] = { INFINITY, INFINITY, INFINITY }, mx[3] = { -INFINITY, -INFINITY, -INFINITY };
        for (int k = 0; k < 8; k++) {
            float p[3] = { k & 1 ? g_dst_bmax[0] : g_dst_bmin[0], k & 2 ? g_dst_bmax[1] : g_dst_bmin[1],
                           k & 4 ? g_dst_bmax[2] : g_dst_bmin[2] };
            for (int a = 0; a < 3; a++) {
                float w = p[0] * d->M[a] + p[1] * d->M[4 + a] + p[2] * d->M[8 + a] + d->M[12 + a];
                if (w < mn[a]) mn[a] = w;
                if (w > mx[a]) mx[a] = w;
            }
        }
        if (!box_in_view(mvp, mn, mx)) continue;
        float dx = d->M[12] - eye[0], dy = d->M[13] - eye[1], dz = d->M[14] - eye[2];
        float dd = dx * dx;
        dd = dd + dy * dy;
        dd = dd + dz * dz;
        if (!refr_item((uint32_t)(int32_t)dd, 1 << 30 | i)) break;
    }
    if (g_objci < 0) {
        qsort(g_rf, g_nrf, sizeof(EaglPartExt), tr_cmp);
        return g_nrf;
    }
    const EaglCpt *c = &g_cpt[g_objci];
    if (g_nrfmesh < 0) {
        g_rfmesh = malloc((c->nmesh ? c->nmesh : 1) * sizeof(int32_t));
        g_nrfmesh = 0;
        int nk[3] = { 0 };
        for (uint32_t m = 0; g_rfmesh && m < c->nmesh; m++)
            if (c->meshes[m].mshflags & 1) {
                g_rfmesh[g_nrfmesh++] = (int32_t)m;
                int k = g_meshkind[g_objci][m];
                if (k >= K_RTEX1) nk[k - K_RTEX1]++;
            }
        LOG("refraction: %d placed-object meshes with the refraction flag (Refractive_Texture1 %d, _Texture1Lightmap %d, "
            "_Falloff %d; the rest their own family)\n",
            g_nrfmesh, nk[0], nk[1], nk[2]);
    }
    const uint8_t *hidden = eagl_objects_hidden(g_objw);
    for (int i = 0; i < g_nrfmesh;) { /* runs of meshes of one unit (node) */
        int m = g_rfmesh[i], u = g_olmesh ? g_olmesh[m] : -1, j = i + 1;
        while (j < g_nrfmesh && u >= 0 && g_olmesh[g_rfmesh[j]] == u) j++;
        float mn[3] = { INFINITY, INFINITY, INFINITY }, mx[3] = { -INFINITY, -INFINITY, -INFINITY };
        for (int q = i; q < j; q++) {
            if (hidden && hidden[g_rfmesh[q]]) continue;
            mesh_box_union(c, (uint32_t)g_rfmesh[q], mn, mx);
        }
        if (mn[0] <= mx[0] && box_in_view(mvp, mn, mx)) {
            float o[3];
            if (u >= 0 && u < g_oln)
                memcpy(o, &g_olu[u].M[12], 12);
            else {
                const EaglCptMesh *me = &c->meshes[m];
                o[0] = me->pos[0];
                o[1] = me->pos[1];
                o[2] = me->pos[2];
            }
            float dx = o[0] - eye[0], dy = o[1] - eye[1], dz = o[2] - eye[2];
            float d = dx * dx;
            d = d + dy * dy;
            d = d + dz * dz;
            if (!refr_item((uint32_t)(int32_t)d, i | (j - i) << 20)) break;
        }
        i = j;
    }
    qsort(g_rf, g_nrf, sizeof(EaglPartExt), tr_cmp);
    return g_nrf;
}
/* bucket 0x12: the items far to near, each mesh with its method's state */
static void refr_draw(const float *mvp, const float eye[3]) {
    const uint8_t *hidden = g_objci >= 0 ? eagl_objects_hidden(g_objw) : NULL;
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(3);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    DrawState ds = { NULL, -1, -1, -1, 1, 0 };
    g_refr_pass = 1;
    int bound = -1; /* the container whose index buffer is bound */
    for (int k = 0; k < g_nrf; k++) {
        if (g_rf[k].id & 1 << 30) { /* a bullet distortion: the gun container's meshes at its matrix */
            const Distort *d = &g_dst[g_rf[k].id & 0xFFFF];
            if (bound != g_wpnci) {
                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_gpu[g_wpnci].idx);
                bound = g_wpnci;
            }
            /* mvp x the instance's world (its row-vector array is GL's column-major) */
            float im[16];
            for (int c = 0; c < 4; c++)
                for (int r = 0; r < 4; r++) {
                    float v = 0;
                    for (int q = 0; q < 4; q++) v += mvp[q * 4 + r] * d->M[c * 4 + q];
                    im[c * 4 + r] = v;
                }
            g_rf_world = d->M;
            ds.mvp_dirty = 1;
            for (uint32_t q = 0; q < g_dst_count; q++) cpt_draw_mesh((uint32_t)g_wpnci, g_dst_first + q, im, eye, &ds);
            g_rf_world = NULL;
            ds.mvp_dirty = 1;
            continue;
        }
        int i = g_rf[k].id & 0xFFFFF, n = g_rf[k].id >> 20;
        if (bound != g_objci) {
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_gpu[g_objci].idx);
            bound = g_objci;
        }
        if (!(g_cpt[g_objci].meshes[g_rfmesh[i]].mshflags & 4)) {
            for (int q = i; q < i + n; q++)
                if (!hidden || !hidden[g_rfmesh[q]])
                    cpt_draw_mesh((uint32_t)g_objci, (uint32_t)g_rfmesh[q], mvp, eye, &ds);
            continue;
        }
        /* the stencil water (flag 4): per model (slot), the mark, then at the node's z */
        int u = g_olmesh && g_olu ? g_olmesh[g_rfmesh[i]] : -1;
        float z = u >= 0 && u < g_oln ? g_olu[u].M[14] : 0.0f; /* the item's matrix +0x38 */
        for (int slot = 0; slot < 2; slot++) {
            int any = 0;
            for (int q = i; q < i + n; q++)
                any |= g_cpt[g_objci].meshes[g_rfmesh[q]].slot == slot && (!hidden || !hidden[g_rfmesh[q]]);
            if (!any) continue;
            if (++g_stencil_ref == 0) { /* the byte wrapped: the viewport's stencil cleared, ref 1 */
                glStencilMask(0xFF);
                glClearStencil(0);
                glClear(GL_STENCIL_BUFFER_BIT);
                g_stencil_ref = 1;
            }
            glEnable(GL_STENCIL_TEST);
            glStencilMask(0xFF);
            glStencilFunc(GL_ALWAYS, g_stencil_ref, 0xFF);
            glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
            for (int q = i; q < i + n; q++)
                if (g_cpt[g_objci].meshes[g_rfmesh[q]].slot == slot && (!hidden || !hidden[g_rfmesh[q]]))
                    cpt_draw_mesh((uint32_t)g_objci, (uint32_t)g_rfmesh[q], mvp, eye, &ds);
            glStencilFunc(GL_EQUAL, g_stencil_ref, 0xFF);
            water_draw(eye, z);
            glStencilFunc(GL_ALWAYS, g_stencil_ref, 0xFF);
            glDisable(GL_STENCIL_TEST);
            /* the meshes' state again (the water program, buffers and depth test were changed) */
            glEnableVertexAttribArray(0);
            glEnableVertexAttribArray(1);
            glEnableVertexAttribArray(3);
            glEnable(GL_DEPTH_TEST);
            glDepthFunc(GL_LEQUAL);
            ds.cur = NULL;
            ds.st_blend = -1;
            ds.st_cull = -1;
            ds.st_zw = -1;
            ds.st_func = ~0u;
            ds.mvp_dirty = 1;
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_gpu[g_objci].idx);
            bound = g_objci;
        }
    }
    g_refr_pass = 0;
#ifdef GERA_LOG
    { /* (diagnostics) the first items of each kind, and changes in the count */
        static int last = -1, nlog;
        if (g_nrf != last && nlog < 300) {
            nlog++;
            last = g_nrf;
            char b[256];
            int o = 0;
            for (int k = 0; k < g_nrf && k < 6 && o < 200; k++) {
                int id = g_rf[k].id;
                if (id & 1 << 30)
                    o += snprintf(b + o, sizeof(b) - o, " distortion%d", id & 0xFFFF);
                else
                    o += snprintf(b + o, sizeof(b) - o, " m%d(%s)", g_rfmesh[id & 0xFFFFF],
                                  g_cpt[g_objci].meshes[g_rfmesh[id & 0xFFFFF]].family + 4);
            }
            LOG("refraction: %d items:%s; copy frames %d\n", g_nrf, b, g_hz_frames);
        }
    }
#endif
    g_refr_items = g_nrf;
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_FALSE);
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glActiveTexture(GL_TEXTURE0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
}
/* ---------------------------------------------------------------- glow
 * The bloom cards are placed objects whose .msh flags have bit 1 (68 meshes in the campaign: NXM_AtriumBLOOM,
 * NXM_Vault_GoldBloom, NXA_Glow_base, ...; nearly all family Msh_Glow, whose output is the vertex alpha, 1).
 *  - (static object) / (static mesh): instead of buckets 4 / 0xd, both of the object's models go to
 *    bucket 0x15; the first glow object of a viewport in a frame also schedules in bucket 0x14 (the
 *    viewport's: destination alpha cleared to 0) and sets the viewport's flag.
 *  - draws a glow object with colour writes 0x1000000 (alpha only) and its own GeoPrimState (the cards: no
 *    transparency method, depth test, no depth writes), so the frame's alpha is 1 where a card is visible.
 *  - Bucket 0x18 runs the post filters; the only one is the glow filter (made at level
 *    load: targets 128, 64, 32, the back buffer's format). Its apply runs when
 * the viewport's flag is set, with fog off, and clears the flag:
 *      1. (256, 256, fmt, 1): the frame drawn into a 256 x 256 target cleared to 0xff000000 (bilinear,
 *         clamped), blended SRCALPHA / ZERO with alpha test >= 1 and colour writes RGB only: rgb = frame.rgb x
 *         frame.alpha, alpha 1;
 *      2. three times (256 -> 128 -> 64 -> 32): the target cleared to 0, then nine quads of the source added
 *         with blend CONSTANTALPHA / ONE, the constant alpha (int)(255 x 1/16, 1/8, 1/4) = 15, 31, 63: the corners at
 *         (+-2, +-2) source texels, the edges at (+-2, 0) / (0, +-2), the centre; the base rectangle u, v from
 *         1.5 / size to 1 + 0.5 / size;
 *      3.: the 32 x 32 result over the viewport, depth ALWAYS, blend SRCALPHA / ONE (opaque when, a
 *         debug flag), alpha test > 1, all colour writes.
 * GERA: the composite's alpha test (> 1) is done as an output of 0 under the same blend (it then adds nothing): a
 * discard over the whole screen costs the Vita's hidden-surface removal.
 * The quads follow D3D's pixel centres (a pixel samples at its corner): the vertex program below shifts the uv by
 * half a destination pixel so each pixel samples where the Xbox's does. */
static const char *VS_GLF =
    "attribute vec2 aPos; uniform vec4 uvr; uniform vec2 dst; varying vec2 vUv;\n"
    "void main() { gl_Position = vec4(aPos, 0.0, 1.0);\n"
    "  float xd = (aPos.x * 0.5 + 0.5) * dst.x - 0.5, yd = (0.5 - aPos.y * 0.5) * dst.y - 0.5;\n"
    "  vUv = vec2(uvr.x + (uvr.z - uvr.x) * xd / dst.x, 1.0 - (uvr.y + (uvr.w - uvr.y) * yd / dst.y)); }\n";
static const char *FS_GLF_MASK =
    "uniform sampler2D tex0; uniform float w; varying vec2 vUv;\n"
    "void main() { vec4 c = texture2D(tex0, vUv);\n"
    "  gl_FragColor = c.a >= 0.5 / 255.0 ? vec4(c.rgb * c.a, 1.0) : vec4(0.0, 0.0, 0.0, 1.0); }\n";
static const char *FS_GLF_TAP = "uniform sampler2D tex0; uniform float w; varying vec2 vUv;\n"
                                "void main() { gl_FragColor = texture2D(tex0, vUv) * w; }\n";
static const char *FS_GLF_COMP =
    "uniform sampler2D tex0; uniform float w; varying vec2 vUv;\n"
    "void main() { vec4 c = texture2D(tex0, vUv); gl_FragColor = c.a > 1.5 / 255.0 ? c : vec4(0.0); }\n";
static GLint g_glf_uvr[3], g_glf_dst[3], g_glf_w[3];
/* 256, 128 / 64 / 32 (filter +0x14 / +0x18 / +0x1c) */
static GLuint g_glf_tex[4], g_glf_fb[4];
static int g_glf_frames;
/* the glow-flag meshes of the placed objects */
static int32_t *g_glowm;
static int g_nglowm = -1;
static void glow_gl_init(void) {
    const char *fs[3] = { FS_GLF_MASK, FS_GLF_TAP, FS_GLF_COMP };
    for (int i = 0; i < 3; i++) {
        g_glf[i] = make_program(VS_GLF, fs[i]);
        g_glf_uvr[i] = glGetUniformLocation(g_glf[i].p, "uvr");
        g_glf_dst[i] = glGetUniformLocation(g_glf[i].p, "dst");
        g_glf_w[i] = glGetUniformLocation(g_glf[i].p, "w");
    }
    glGenTextures(4, g_glf_tex);
    glGenFramebuffers(4, g_glf_fb);
    for (int i = 0; i < 4; i++) {
        heat_haze_tex_init(g_glf_tex[i], 256 >> i, 256 >> i);
        glBindFramebuffer(GL_FRAMEBUFFER, g_glf_fb[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_glf_tex[i], 0);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, 0);
    g_glf_ok = 1;
}
/* this frame's glow meshes in view (indices into g_glowm) */
static int *g_glv;
static int g_nglv;
static int g_glow_runs; /* (log) frames the pass ran since the last stats line */
/* the glow objects in the view: submit a glow object's models to bucket 0x15 only when the scene
 * graph finds its render node in the view, and the first one schedules the 0x14 clear and the 0x18 filter. GERA tests
 * each node's meshes' box (as trans_build / refr_build); 0 when none is in view, so the pass is skipped */
static int glow_build(const float *mvp) {
    g_nglv = 0;
    if (g_objci < 0) return 0;
    const EaglCpt *c = &g_cpt[g_objci];
    if (g_nglowm < 0) {
        g_nglowm = 0;
        g_glowm = malloc((c->nmesh ? c->nmesh : 1) * sizeof(int32_t));
        g_glv = malloc((c->nmesh ? c->nmesh : 1) * sizeof(int));
        if (!g_glv) {
            free(g_glowm);
            g_glowm = NULL;
        }
        for (uint32_t m = 0; g_glowm && m < c->nmesh; m++)
            if ((c->meshes[m].mshflags & 3) == 2) g_glowm[g_nglowm++] = (int32_t)m;
        LOG("glow: %d placed-object meshes with the glow flag\n", g_nglowm);
    }
    const uint8_t *hidden = eagl_objects_hidden(g_objw);
    for (int i = 0; i < g_nglowm;) { /* runs of meshes of one unit (node) */
        int m = g_glowm[i], u = g_olmesh ? g_olmesh[m] : -1, j = i + 1;
        while (j < g_nglowm && u >= 0 && g_olmesh[g_glowm[j]] == u) j++;
        float mn[3] = { INFINITY, INFINITY, INFINITY }, mx[3] = { -INFINITY, -INFINITY, -INFINITY };
        for (int q = i; q < j; q++) {
            if (hidden && hidden[g_glowm[q]]) continue;
            mesh_box_union(c, (uint32_t)g_glowm[q], mn, mx);
        }
        if (mn[0] <= mx[0] && box_in_view(mvp, mn, mx))
            for (int q = i; q < j; q++)
                if (!hidden || !hidden[g_glowm[q]]) g_glv[g_nglv++] = q;
        i = j;
    }
    if (g_nglv) g_glow_runs++;
    return g_nglv;
}
/* buckets 0x14 / 0x15 (after vp_alpha_clear): the glow objects into the destination alpha */
static void glow_masks(const float *mvp, const float eye[3]) {
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_gpu[g_objci].idx);
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(3);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_TRUE);
    DrawState ds = { NULL, -1, -1, -1, 0, 0 };
    g_glow_pass = 1;
    for (int i = 0; i < g_nglv; i++) cpt_draw_mesh((uint32_t)g_objci, (uint32_t)g_glowm[g_glv[i]], mvp, eye, &ds);
    g_glow_pass = 0;
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_FALSE);
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
}
static void glf_quad(int k, GLuint src, int dw, int dh, float u0, float v0, float u1, float v1, float w) {
    glUniform4f(g_glf_uvr[k], u0, v0, u1, v1);
    glUniform2f(g_glf_dst[k], (float)dw, (float)dh);
    glUniform1f(g_glf_w[k], w);
    glBindTexture(GL_TEXTURE_2D, src);
    hz_quad();
}
/* src (size x size) into the bound target (size / 2), cleared first */
static void glf_down(GLuint src, int size) {
    int d = size / 2;
    glViewport(0, 0, d, d);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    /* square: the v terms are equal */
    float du = 1.0f / (float)size, a = du * 1.5f, b = du * 0.5f + 1.0f, e = du * 2.0f;
    const float wc = 15 / 255.0f, we = 31 / 255.0f, wm = 63 / 255.0f; /* (int)(255 x 1/16, 1/8, 1/4) */
    glUseProgram(g_glf[1].p);
    glf_quad(1, src, d, d, a - e, a - e, b - e, b - e, wc);
    glf_quad(1, src, d, d, a + e, a + e, b + e, b + e, wc);
    glf_quad(1, src, d, d, a - e, a + e, b - e, b + e, wc);
    glf_quad(1, src, d, d, a + e, a - e, b + e, b - e, wc);
    glf_quad(1, src, d, d, a - e, a, b - e, b, we);
    glf_quad(1, src, d, d, a + e, a, b + e, b, we);
    glf_quad(1, src, d, d, a, a - e, b, b - e, we);
    glf_quad(1, src, d, d, a, a + e, b, b + e, we);
    glf_quad(1, src, d, d, a, a, b, b, wm);
}
/* bucket 0x18: the glow filter's apply */
static void glow_filter(void) {
    if (!g_glf_ok) glow_gl_init();
    if (!g_hz_ok) haze_gl_init();
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glActiveTexture(GL_TEXTURE0);
    /* (256, 256, fmt, 1) */
    glBindFramebuffer(GL_FRAMEBUFFER, g_glf_fb[0]);
    glViewport(0, 0, 256, 256);
    glUseProgram(g_glf[0].p);
#ifdef GERA_PASS_PROBE
    pp_tiny(PPS(PP_GLCOPY) != 0);
#endif
    {
        GLuint src = backbuffer_tex();
        float r[4];
        bb_uvr(r); /* (backbuffer_tex first: g_bb_w) */
        glf_quad(0, src, 256, 256, r[0], r[1], r[2], r[3], 1);
    }
#ifdef GERA_PASS_PROBE
    pp_tiny(PPS(PP_GLDOWN) != 0);
#endif
    /* CONSTANTALPHA x src (the shader), ONE */
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glBlendEquation(GL_FUNC_ADD);
    for (int i = 1; i < 4; i++) {
        glBindFramebuffer(GL_FRAMEBUFFER, g_glf_fb[i]);
        glf_down(g_glf_tex[i - 1], 512 >> i);
    }
#ifdef GERA_PASS_PROBE
    pp_tiny(0);
#endif
    rs_bind_world();
    /* (the frame's last target switch: the display scene the composite
     * below begins is the frame's last) */
    depth_last_split();
#ifdef GERA_PASS_PROBE
    if (PPS(PP_GLNODEPTH) && g_depth_reload)
        sceGxmDepthStencilSurfaceSetForceLoadMode(g_wds, SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_DISABLED);
#endif
    glClearColor(0x20 / 255.0f, 0x24 / 255.0f, 0x2c / 255.0f, 1); /* GERA's frame clear colour (init) */
    glBlendFunc(GL_SRC_ALPHA, GL_ONE);                            /* ABM 2 */
    glUseProgram(g_glf[2].p);
    /* (the world's target, rs_bind_world) */
    if (!PPS(PP_GLCOMP)) glf_quad(2, g_glf_tex[3], RS_W, RS_H, 0, 0, 1, 1, 1);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glBindTexture(GL_TEXTURE_2D, 0);
    if (!g_glf_frames++) LOG("glow: first glow filter pass\n");
}
/* leaf writes: the group's variant and ActiveLights (eagl_lights_cpt) */
static uint32_t g_lci;
static void cpt_light_rec(void *ctx, int model, int group, int variant, const int idx[4]) {
    (void)ctx;
    uint32_t ci = g_lci, ng = g_grpn[ci];
    if (!g_grpmesh[ci] || group < 0 || (uint32_t)group >= ng) return;
    uint32_t k = (uint32_t)model * ng + (uint32_t)group;
    if ((uint32_t)model >= g_grpno[ci]) return;
    int32_t m = g_grpmesh[ci][k];
    if (m < 0) return;
    for (int j = 0; j < 4; j++) g_mlidx[ci][m][j] = (int8_t)(variant == 4 ? idx[j] : -1);
}
/* the view frustum's outward planes from a column-major MVP (Gribb / Hartmann, normalised, negated): n.x - d <= 0
 * inside, as the camera's +0x1a0 planes */
static void frustum_planes(const float *mvp, float pl[6][4]) {
    for (int i = 0; i < 6; i++) {
        int axis = i / 2;
        float sg = i & 1 ? -1.0f : 1.0f, q[4];
        for (int k = 0; k < 4; k++) q[k] = mvp[k * 4 + 3] + sg * mvp[k * 4 + axis];
        float L = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
        if (L > 0)
            for (int k = 0; k < 4; k++) q[k] /= L;
        pl[i][0] = -q[0];
        pl[i][1] = -q[1];
        pl[i][2] = -q[2];
        pl[i][3] = q[3];
    }
}
static struct {
    float n, f, t, sh;
} g_fr; /* cam_matrices' last frustum: near, far, half height at near, shear */
static void cam_matrices(const Cam *cam, float P[16], float M[16], float mvp[16], float eye[3]);
/* a mesh's group is enabled (draws a model's enabled groups): compartments only, while culling */
static inline int cpt_mesh_on(uint32_t ci, uint32_t m) {
    if (g_vis_all || ci >= g_nchunk || !g_cen || !g_cen[ci]) return 1;
    const EaglCptMesh *me = &g_cpt[ci].meshes[m];
    return g_cen[ci][(uint32_t)me->obj * g_grpn[ci] + me->rmk];
}
/* the drawing walk's light side (eagl_cptvis.h): through the compartment's list */
typedef struct {
    int list[32], nlist;
} VisLights;
static uint32_t vis_narrow(void *ctx, const uint8_t *node, uint32_t mask) {
    const VisLights *v = ctx;
    return eagl_lights_cpt_narrow(g_lights, v->list, v->nlist, node, mask);
}
/* the world render's frame before its buckets: the visible lights (+0x10c's into +0x148), then the
 * scene's render nodes in list order; a compartment's node renders when it is on and its tree's root is not wholly
 * outside the camera's ten planes, and its render lists the lights that reach it and
 * walks its tree: the group enables that buckets 3 and 9 draw by, the variants (4: the lit program) and the
 * node flags 0x800 the shadows' marks read. Runs before shadows_frame, as the scene walk runs before
 * . GERA's views with no engine counterpart (the overview, not walking) draw every resident group. */
static void vis_frame(const Cam *cam) {
    float P[16], M[16], mvp[16], eye[3];
    cam_matrices(cam, P, M, mvp, eye);
    float pl6[6][4];
    frustum_planes(mvp, pl6);
    eagl_lights_frame(g_lights, pl6);
    int nvl = g_lights ? eagl_lights_nvisible(g_lights) : 0;
    g_vis_all = cam->topdown || !cam->walk;
    float pl[10][4];
    if (!g_vis_all) /* the camera's as GERA projects */
        eagl_cptvis_planes(M, g_fr.n, g_fr.f, g_fr.t * W / H / g_fr.n, (g_fr.t - g_fr.sh) / g_fr.n,
                           (g_fr.t + g_fr.sh) / g_fr.n, pl);
    for (uint32_t ci = 0; ci < g_nchunk && ci < g_ncpt; ci++) {
        if (g_mlidx && g_mlidx[ci]) memset(g_mlidx[ci], 0xFF, (g_cpt[ci].nmesh + 1) * sizeof(int8_t[4]));
        if (!g_cvis) break;
        g_cvis[ci] = 0;
        if (!g_cdraw[ci] || !g_mlidx || !g_mlidx[ci]) continue;
        g_lci = ci;
        EaglShadowCpt *t = g_shcpt ? &g_shcpt[ci] : NULL;
        /* (no tree: GERA draws it all; never in the data) */
        if (g_vis_all || !t || !t->nnode || !g_cen || !g_cen[ci]) {
            g_cvis[ci] = 1;
            if (!g_vis_all && g_cen && g_cen[ci]) memset(g_cen[ci], 1, (size_t)g_grpno[ci] * g_grpn[ci]);
            if (nvl)
                eagl_lights_cpt(g_lights, g_cpt[ci].cpt, g_cpt[ci].cpt_size, pl6, g_cldata[ci], cpt_light_rec, NULL);
            continue;
        }
        VisLights vl;
        vl.nlist = 0;
        uint32_t mask = 0;
        if (nvl) eagl_lights_cpt_list(g_lights, t->cpt + t->off[0], g_cldata[ci], vl.list, &vl.nlist, &mask);
        /* (with no light in the mask every record's variant is 3: the meshes stay unlit, as memset above) */
        EaglVisLights L = { vis_narrow, mask ? cpt_light_rec : NULL, &vl, vl.nlist };
        g_cvis[ci] = (uint8_t)eagl_cptvis_walk(t, g_cen[ci], g_grpno[ci], g_grpn[ci], pl, mask, &L);
    }
#ifdef GERA_LOG
    static int n;
    if (n++ % 120 == 0) { /* (log) what the lights reach, what draws */
        int lit = 0, cv = 0, ce = 0, cg = 0;
        for (uint32_t ci = 0; ci < g_nchunk && ci < g_ncpt; ci++) {
            if (g_mlidx && g_mlidx[ci])
                for (uint32_t m = 0; m < g_cpt[ci].nmesh; m++) lit += g_mlidx[ci][m][0] >= 0;
            if (!g_cvis || !g_cvis[ci]) continue;
            cv++;
            for (uint32_t m = 0; m < g_cpt[ci].nmesh; m++) {
                cg++;
                if (cpt_mesh_on(ci, m)) ce++;
            }
        }
        LOG("lights f%d: %d in the world, %d visible, %d compartment meshes lit (variant 4)%s\n", g_frame,
            eagl_lights_active(g_lights), eagl_lights_nvisible(g_lights), lit, g_lights_off ? " (drawing off)" : "");
        LOG("visibility f%d: %d compartments render, %d of their %d groups enabled%s\n", g_frame, cv, ce, cg,
            g_vis_all ? " (this view: no culling)" : "");
    }
#endif
}
/* ---------------------------------------------------------------- the skybox and the decals */
/* buckets 0 / 1 (the selected model's opaque, then translucent meshes at the camera) and 2 (depth and
 * stencil cleared) */
static void sky_draw(const float *mvp, const float eye[3], DrawState *ds) {
    if (!g_sky_on) return;
    int k = g_sky_sel < 0 ? 0 : g_sky_sel + 1;
    if (g_skyci >= 0 && k < 4 && g_skym[k].ok) { /* (an alternate never named draws nothing, as the empty model) */
        float t[3] = { g_sky_pos[0] + eye[0], g_sky_pos[1] + eye[1], g_sky_pos[2] + eye[2] };
        float im[16]; /* mvp x T(t) */
        memcpy(im, mvp, 64);
        for (int r = 0; r < 4; r++) im[12 + r] = mvp[r] * t[0] + mvp[4 + r] * t[1] + mvp[8 + r] * t[2] + mvp[12 + r];
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_gpu[g_skyci].idx);
        ds->mvp_dirty = 1;
        for (int sl = 0; sl < 2; sl++) {
#ifdef GERA_PASS_PROBE
            if (PPS(sl ? PP_SKYTRN : PP_SKYOPQ)) continue;
            g_pp_insky = 1 + sl;
#endif
            for (uint32_t m = 0; m < g_skym[k].count[sl]; m++)
                cpt_draw_mesh((uint32_t)g_skyci, g_skym[k].first[sl] + m, im, eye, ds);
        }
#ifdef GERA_PASS_PROBE
        g_pp_insky = 0;
#endif
        ds->mvp_dirty = 1;
    }
#ifdef GERA_PASS_PROBE
    if (PPS(PP_SKYCLR | PP_SKYLATE)) return; /* (the probe: the clear left out, or made by the caller) */
#endif
    glDepthMask(GL_TRUE);
    ds->st_zw = 1;
    glClear(GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
}
/* bucket 8 through the immediate renderer: per DECAL type in order, its texture and the type's
 * decals as a triangle list, colour 0x80808080 (the program: colour x texture, = the particles');
 * the manager's state: blend SRC_ALPHA / INV_SRC_ALPHA, alpha test > 0, depth LEQUAL without writes, no
 * culling, polygon offset Z -500 */
static GLuint g_dvbo, g_dcbo;
static uint32_t g_dver = 0xffffffffu;
static int (*g_drange)[2];
static int g_dntype;
static __attribute__((noinline)) void decals_draw(const float *mvp) {
    if (!eagl_decals_drawable() || !g_part_prog_ok) return; /* +0x158 */
    int nt = eagl_decals_ntypes();
    enum { NV = 256 * 6 };
    if (!g_dvbo) {
        glGenBuffers(1, &g_dvbo);
        glGenBuffers(1, &g_dcbo);
        uint8_t *c = malloc(NV * 4);
        if (c) memset(c, 0x80, NV * 4);
        glBindBuffer(GL_ARRAY_BUFFER, g_dcbo);
        glBufferData(GL_ARRAY_BUFFER, NV * 4, c, GL_STATIC_DRAW);
        free(c);
    }
    if (eagl_decals_version() != g_dver || g_dntype != nt) {
        static float pos[NV * 3], uv[NV * 2], vb[NV * 5];
        free(g_drange);
        g_drange = calloc(nt ? nt : 1, sizeof(*g_drange));
        g_dntype = nt;
        int tot = 0;
        for (int t = 0; t < nt && g_drange; t++) {
            int n = eagl_decals_type_verts(t, pos + tot * 6 * 3, uv + tot * 6 * 2, 256 - tot);
            g_drange[t][0] = tot * 6;
            g_drange[t][1] = n * 6;
            tot += n;
        }
        for (int i = 0; i < tot * 6; i++) {
            memcpy(vb + i * 5, pos + i * 3, 12);
            memcpy(vb + i * 5 + 3, uv + i * 2, 8);
        }
        glBindBuffer(GL_ARRAY_BUFFER, g_dvbo);
        glBufferData(GL_ARRAY_BUFFER, (tot ? tot : 1) * 6 * 20, vb, GL_DYNAMIC_DRAW);
        g_dver = eagl_decals_version();
    }
    if (!g_drange) return;
    glUseProgram(g_part_prog.p);
    glUniformMatrix4fv(g_part_prog.mvp, 1, GL_FALSE, mvp);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(3);
    for (int i = 2; i < 8; i++)
        if (i != 3) glDisableVertexAttribArray(i);
    glBindBuffer(GL_ARRAY_BUFFER, g_dvbo);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 20, (void *)0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 20, (void *)12);
    glBindBuffer(GL_ARRAY_BUFFER, g_dcbo);
    glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, 4, (void *)0);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glBlendEquation(GL_FUNC_ADD);
    /* D3DRS_POLYGONOFFSETZOFFSET -500 */
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(0.0f, -500.0f);
    glActiveTexture(GL_TEXTURE0);
    for (int t = 0; t < nt; t++) {
        if (!g_drange[t][1]) continue;
        /* (GERA: a type whose texture is missing is skipped; the engine would keep the last bound one. Every campaign
         * DECAL texture exists.) */
        if (!g_dtex || !g_dtex[t]) continue;
        glBindTexture(GL_TEXTURE_2D, g_dtex[t]);
        glDrawArrays(GL_TRIANGLES, g_drange[t][0], g_drange[t][1]);
    }
    glDisable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(0.0f, 0.0f);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

/* the frame's camera: GL's projection and modelview set up as the draw uses them, read back (column-major), their
 * product, the eye; also the camera globals reads (level_draw, and the shadows before the frame) */
static void cam_matrices(const Cam *cam, float P[16], float M[16], float mvp[16], float eye[3]) {
    float cx = (g_lmin[0] + g_lmax[0]) * 0.5f, cy = (g_lmin[1] + g_lmax[1]) * 0.5f;
    float ex = (g_lmax[0] - g_lmin[0]) * 0.5f, ey = (g_lmax[1] - g_lmin[1]) * 0.5f;
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    /* the camera's near clip +0xc0 = 0.05 (set with the far clip; the projection): the meat-shield hostage's head sits
     * 0.42 in front of the eye, walls closer than 0.5 */
    const float znear = cam->walk && !cam->topdown && !cam->fly ? g_znear : 0.05f;
    float t = znear * tanf((cam->topdown || !cam->walk ? 30.0f : g_fovy * 0.5f) * (float)M_PI / 180.0f);
    /* the game's far clip applies to the in-level view; the overview keeps a far plane that fits it all */
    float zfar = !cam->topdown && g_far_clip > 1.0f ? g_far_clip : 4000.0f;
    /* the in-game camera's projection shear (eagl_char.h): the view centre sits
     * shear x half the height above the middle; the overview and free-fly views stay centred */
    float sh = cam->walk && !cam->topdown ? eagl_chars_shear() * t : 0.0f;
    glFrustum(-t * W / H, t * W / H, -t - sh, t - sh, znear, zfar);
    g_fr.n = znear;
    g_fr.f = zfar;
    g_fr.t = t;
    g_fr.sh = sh;
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    if (cam->topdown) {
        /* straight down from above the level, far enough to see all of it (Z-up data, eye looks along -Z) */
        float fit = fmaxf(ex / (tanf(30.0f * (float)M_PI / 180.0f) * W / H), ey / tanf(30.0f * (float)M_PI / 180.0f));
        eye[0] = cx;
        eye[1] = cy;
        eye[2] = g_lmax[2] + fit * 1.05f;
        glTranslatef(-eye[0], -eye[1], -eye[2]);
    } else {
        if (cam->use_m) { /* a full camera matrix (the player's death camera) */
            const float *r = cam->m, *f = cam->m + 4, *u = cam->m + 8, *p = cam->m + 12;
            float V[16] = { r[0],
                            u[0],
                            -f[0],
                            0,
                            r[1],
                            u[1],
                            -f[1],
                            0,
                            r[2],
                            u[2],
                            -f[2],
                            0,
                            -(r[0] * p[0] + r[1] * p[1] + r[2] * p[2]),
                            -(u[0] * p[0] + u[1] * p[1] + u[2] * p[2]),
                            f[0] * p[0] + f[1] * p[1] + f[2] * p[2],
                            1 };
            glLoadMatrixf(V);
        } else {
            glRotatef(-cam->pitch, 1, 0, 0);
            glRotatef(-90, 1, 0, 0);
            glRotatef(-cam->yaw, 0, 0, 1);
            glTranslatef(-cam->x, -cam->y, -cam->z);
        }
        eye[0] = cam->x;
        eye[1] = cam->y;
        eye[2] = cam->z;
    }
    /* mvp = projection x modelview, from the camera set up above (column-major). */
    glGetFloatv(GL_PROJECTION_MATRIX, P);
    glGetFloatv(GL_MODELVIEW_MATRIX, M);
    /* the camera as the original reads it: forward = minus the view's third row, tan of the half fov up */
    g_cam_fwd[0] = -M[2];
    g_cam_fwd[1] = -M[6];
    g_cam_fwd[2] = -M[10];
    g_cam_tan_y = 2.0f * t;
    for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++) {
            float v = 0;
            for (int k = 0; k < 4; k++) v += P[k * 4 + r] * M[c * 4 + k];
            mvp[c * 4 + r] = v;
        }
}
/* ---------------------------------------------------------------- character shadows (eagl_shadow.h).
 * The CPU side (the slots, the projectors, the compartments' marks) is the engine's frame order;
 * GERA draws the silhouettes (bucket 0x0a) before the frame's scene starts instead of between buckets 9 and 0x0b: their
 * inputs (the poses, the projectors, the marks) are all known then, so the targets hold the same images, and the
 * display's scene is not split for them (vitaGL ends the scene at a target switch and stores / reloads the depth
 * buffer, as the haze and glow passes cost). The projection (bucket 0x0b) draws in its place, after the decals. */
/* the eight 128 x 128 slot targets and the blur target as 128 x 128 tiles of three 512 x 256
 * atlases (GERA): [0] the silhouettes, [1] the blurs, [2] the blurred slots' copies back. One render-target
 * scene each per frame instead of up to three per shadow; every read of a tile clamps to its own edge texels, as the
 * clamp-addressed 128 x 128 targets (address mode 3) do. Slot i is the tile at (128 (i & 3), 128 (i >> 2)). */
enum { SH_ATW = 512, SH_ATH = 256 };
static GLuint g_shtex[3], g_shfb[3];
static uint8_t g_sh_blurred[EAGL_SHADOW_SLOTS]; /* slot i's copy is in atlas [2] this frame */
/* the projectors' clip. A Type 3 projector's pixel is its blend's no-op (the
 * neutral k1 or a texel of 0) except where 0 <= s, t, r, q and its slot tile's texel there is not 0: the clamp to the
 * tile's edge texels is 0 too when the silhouette, blurred and copied, stays clear of the tile's edges. g_sh_win[i]:
 * slot i's window (s / q from, to, t / q from, to) holding every texel that can be non-zero, when its silhouette's box
 * (eagl_chars_silhouette_box) proves that; then each item draws inside the screen box of {window} x {its receiving
 * meshes' boxes} (sceGxmSetRegionClip, whole tiles: the draws themselves unchanged). */
static uint8_t g_sh_winok[EAGL_SHADOW_SLOTS];
static float g_sh_win[EAGL_SHADOW_SLOTS][4];
static int g_shclip_on = 1;
/* (sh_clip) the item's projector constants (PM, column-major) */
static float g_shclip_pm[16];
static int g_shclip_r[4];
/* items clipped, items with nothing to draw, unclipped */
static uint32_t g_shclip_total, g_shclip_skip, g_shclip_full;
static uint32_t g_sh_nowin[2]; /* slots without a window: no silhouette box, the box near the tile's edge */
/* unclipped because: no window, outside the compartments, a Color group, a mesh with no box, behind the eye / NaN /
 * whole display, not Type 3 */
static uint32_t g_shclip_why[6];

static int g_sh_gl;
/* a bucket 0x0b item (compartment, projector, bit) */
typedef struct {
    uint32_t ci;
    int k;
    uint32_t bit;
} ShItem;
static ShItem g_shq[128];
static int g_nshq;
static int g_sh_draws, g_sh_sil, g_sh_blur, g_sh_meshes; /* (log) this frame */
/* the projection (variant 5 of the compartment families, Moh3_Cpt_<family>5): world position;
 * (s, t, r, q) = position x gMOHProjectorMatrix (oT0 for the clip-plane stage, oTn for the projected stage); the band
 * oD0 = (Cz - z >= -2) x (Cz - z < 1) from CasterPosition.z and the (0, 1, 2, 255) constant; the pixel: the projected
 * texture (s / q, t / q) x ProjectionInfo (pixel c0 through the stage's constant mapping) x the band, no fog; the clip
 * plane (texture mode 5, compare mode 0) kills it where s, t, r or q < 0. GERA: instead of the kill the pixel writes
 * the blend's neutral output (k1: alpha 0 for Type 3's SRC_ALPHA / INV_SRC_ALPHA), the same image without a discard.
 * The position is the same expression as VS_POS, so the depth test (LEQUAL) passes on the receivers' own depth. */
static const char *VS_SHP =
    "attribute vec3 aPos; uniform mat4 mvp; uniform vec4 pm0; uniform vec4 pm1; uniform vec4 pm2; uniform vec4 pm3;\n"
    "uniform vec4 caster; varying vec4 vT; varying float vBand;\n"
    "void main() {\n  gl_Position = mvp * vec4(aPos, 1.0);\n  vec4 p = vec4(aPos, 1.0);\n"
    "  vT = vec4(dot(p, pm0), dot(p, pm1), dot(p, pm2), dot(p, pm3));\n"
    "  float dz = caster.z - aPos.z;\n  vBand = step(-2.0, dz) * (1.0 - step(1.0, dz)); }\n";
/* (GERA, the atlases: `tile` / `lim` map a slot's projected coordinate into its tile, clamped to the tile's edge
 * texels; (0, 0, 1, 1) and a wide `lim` for the definition's own texture) */
static const char *FS_SHP =
    "uniform sampler2D tex0; uniform vec4 k0; uniform vec4 k1; uniform vec4 tile; uniform vec2 lim;\n"
    "varying vec4 vT; varying float vBand;\n"
    "void main() {\n  vec2 uv = tile.xy + clamp(vec2(vT.x / vT.w, 1.0 - vT.y / vT.w), lim.x, lim.y) * tile.zw;\n"
    "  vec4 c = clamp(texture2D(tex0, uv) * k0, 0.0, 1.0) * vBand;\n"
    "  float kill = (vT.x < 0.0 || vT.y < 0.0 || vT.z < 0.0 || vT.w < 0.0) ? 1.0 : 0.0;\n"
    "  gl_FragColor = mix(c, k1, kill); }\n";
/* half precision for the colour (8-bit texture x 8-bit constants x 0 / 1: the 8-bit result is the float one); the
 * projective coordinates, their division and the clip test stay float (as the level programs' texture coordinates) */
static const char *FS_SHP_F16 =
    "uniform sampler2D tex0; uniform vec4 k0; uniform vec4 k1; uniform vec4 tile; uniform vec2 lim;\n"
    "varying vec4 vT; varying float vBand;\n"
    "void main() {\n  vec2 uv = tile.xy + clamp(vec2(vT.x / vT.w, 1.0 - vT.y / vT.w), lim.x, lim.y) * tile.zw;\n"
    "  half4 t = (half4)(texture2D(tex0, uv)); half4 kc = (half4)(k0); half b = (half)(vBand);\n"
    "  half4 c = saturate(t * kc) * b;\n"
    "  half kill = (half)((vT.x < 0.0 || vT.y < 0.0 || vT.z < 0.0 || vT.w < 0.0) ? 1.0 : 0.0);\n"
    "  gl_FragColor = vec4(mix(c, (half4)(k1), kill)); }\n";
/* the blur (TextureBlur0) and the copy back (through the immediate renderer: vertex colour 1 x the
 * texture): full-target quads whose pixel (i, j) samples at (i, j) / 128 in D3D's corner convention, i.e. GL's
 * ((x - 0.5) / 128, (y + 0.5) / 128) with the target's rows bottom up; the blur adds the four diagonal taps
 * (BlurOffset1 / 2: +-1/128) x WeightConst0..3 (0.25) */
static const char *VS_SHQ =
    "attribute vec2 aPos; varying vec2 vUv;\n"
    "void main() { gl_Position = vec4(aPos, 0.0, 1.0); vUv = vec2((aPos.x + 1.0) * 0.5 - 0.00390625, (aPos.y + 1.0) * 0.5 + 0.00390625); }\n";
/* (GERA, the atlases: a tile-local coordinate clamped to the tile's edge texel centres, then into the atlas by `tile`
 * = (origin, size)) */
#define SH_TILE(u) "(tile.xy + clamp(" u ", 0.00390625, 0.99609375) * tile.zw)"
static const char *FS_SHBLUR =
    "uniform sampler2D tex0; uniform vec4 tile; varying vec2 vUv;\n"
    "void main() { float d = 0.0078125;\n"
    "  vec4 s = texture2D(tex0, " SH_TILE("vUv + vec2(-d, d)") ") * 0.25 + texture2D(tex0, " SH_TILE(
        "vUv + vec2(d, d)") ") * 0.25;\n"
                            "  vec4 r = texture2D(tex0, " SH_TILE("vUv + vec2(d, -d)") ") * 0.25 + texture2D(tex0, " SH_TILE(
                                "vUv + vec2(-d, -d)") ") * 0.25;\n"
                                                      "  gl_FragColor = clamp(clamp(s, 0.0, 1.0) + clamp(r, 0.0, 1.0), 0.0, 1.0); }\n";
static const char *FS_SHBLUR_F16 =
    "uniform sampler2D tex0; uniform vec4 tile; varying vec2 vUv;\n"
    "void main() { float d = 0.0078125; half w = (half)(0.25);\n"
    "  half4 a = (half4)(texture2D(tex0, " SH_TILE("vUv + vec2(-d, d)") ")); half4 b = (half4)(texture2D(tex0, " SH_TILE(
        "vUv + vec2(d, d)") "));\n"
                            "  half4 c = (half4)(texture2D(tex0, " SH_TILE("vUv + vec2(d, -d)") ")); half4 e = (half4)(texture2D(tex0, " SH_TILE(
                                "vUv + vec2(-d, -d)") "));\n"
                                                      "  half4 s = saturate(a * w + b * w); half4 r = saturate(c * w + e * w);\n"
                                                      "  gl_FragColor = vec4(saturate(s + r)); }\n";
static const char *FS_SHCOPY = "uniform sampler2D tex0; uniform vec4 tile; varying vec2 vUv;\n"
                               "void main() { gl_FragColor = texture2D(tex0, " SH_TILE("vUv") "); }\n";
static Prog g_shp, g_shblur, g_shcopy;
/* variant 5 of the compartments' Color family (Moh3_Cpt_Color5 = Color3: the vertex colour, no projected texture, no
 * texkill, so no band or clip plane): a receiving Color group is redrawn whole in its vertex colour under the
 * projector's blend. VS_PLAIN, the main pass's own vertex program, so the depth is the same as the group's. */
static const char *FS_SHCOL = FS_HEAD "void main() { gl_FragColor = vCol; }\n";
static Prog g_shcol;
static GLint g_shp_pm[4], g_shp_caster, g_shp_tile, g_shp_lim, g_shblur_tile, g_shcopy_tile;
static void shadows_gl_init(void) {
    const char *fs = FS_SHP;
    g_shp = make_program_f16(VS_SHP, &fs, FS_SHP_F16);
    for (int i = 0; i < 4; i++) {
        char nm[4] = { 'p', 'm', (char)('0' + i), 0 };
        g_shp_pm[i] = glGetUniformLocation(g_shp.p, nm);
    }
    g_shp_caster = glGetUniformLocation(g_shp.p, "caster");
    g_shp_tile = glGetUniformLocation(g_shp.p, "tile");
    g_shp_lim = glGetUniformLocation(g_shp.p, "lim");
    const char *fb = FS_SHBLUR;
    g_shblur = make_program_f16(VS_SHQ, &fb, FS_SHBLUR_F16);
    g_shcopy = make_program(VS_SHQ, FS_SHCOPY);
    g_shcol = make_program(VS_PLAIN, FS_SHCOL);
    g_shblur_tile = glGetUniformLocation(g_shblur.p, "tile");
    g_shcopy_tile = glGetUniformLocation(g_shcopy.p, "tile");
    LOG("shadows: projection program %s, blur %s (half precision where it compiled)\n",
        fs == FS_SHP_F16 ? "half" : "float", fb == FS_SHBLUR_F16 ? "half" : "float");
    eagl_chars_shadow_gl_init();
    glGenTextures(3, g_shtex);
    glGenFramebuffers(3, g_shfb);
    for (int i = 0; i < 3; i++) { /* x 8 + 1, as tiles */
        heat_haze_tex_init(g_shtex[i], SH_ATW, SH_ATH);
        glBindFramebuffer(GL_FRAMEBUFFER, g_shfb[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_shtex[i], 0);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, 0);
    g_sh_gl = 1;
}
/* a group's bounds (the box stored with the group; GERA: its mesh's vertices) */
static uint32_t g_shbox_ci;
static int sh_group_box(void *ctx, int model, int group, float mn[3], float mx[3]) {
    (void)ctx;
    uint32_t ci = g_shbox_ci, ng = g_grpn[ci];
    if (!g_grpmesh[ci] || model < 0 || (uint32_t)model >= g_grpno[ci] || group < 0 || (uint32_t)group >= ng) return 0;
    int32_t m = g_grpmesh[ci][(uint32_t)model * ng + (uint32_t)group];
    if (m < 0) return 0;
    const EaglCptMesh *me = &g_cpt[ci].meshes[m];
    if (!me->count) return 0;
    for (int a = 0; a < 3; a++) {
        mn[a] = INFINITY;
        mx[a] = -INFINITY;
    }
    for (uint32_t v = 0; v < me->count; v++)
        for (int a = 0; a < 3; a++) {
            float x = me->pos[3 * v + a];
            if (x < mn[a]) mn[a] = x;
            if (x > mx[a]) mx[a] = x;
        }
    return 1;
}
static void shadows_cpt_build(uint32_t ci) { /* at the compartment's build */
    if (!g_shcpt || ci >= g_nchunk) return;
    g_shbox_ci = ci;
    if (eagl_shadow_cpt_init(&g_shcpt[ci], g_cpt[ci].cpt, g_cpt[ci].cpt_size, sh_group_box, NULL))
        LOG("shadows: compartment %u: no visibility tree\n", (unsigned)ci);
}
static void shadows_cpt_free(uint32_t ci) {
    if (g_shcpt && ci < g_nchunk) eagl_shadow_cpt_free(&g_shcpt[ci]);
}
/* gluLookAt / gluPerspective as column-major GL matrices: the silhouette camera (forward = normalize(eye -
 * target), right = up x forward, up' = forward x right; D3DXMatrixPerspectiveFovRH, the same x / y scales) */
static void sh_lookat(const float e[3], const float a[3], const float up[3], float V[16]) {
    float f[3] = { e[0] - a[0], e[1] - a[1], e[2] - a[2] };
    float l = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    if (l > 0)
        for (int k = 0; k < 3; k++) f[k] /= l;
    float r[3] = { up[1] * f[2] - up[2] * f[1], up[2] * f[0] - up[0] * f[2], up[0] * f[1] - up[1] * f[0] };
    l = sqrtf(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
    if (l > 0)
        for (int k = 0; k < 3; k++) r[k] /= l;
    float u[3] = { f[1] * r[2] - f[2] * r[1], f[2] * r[0] - f[0] * r[2], f[0] * r[1] - f[1] * r[0] };
    float m[16] = { r[0],
                    u[0],
                    f[0],
                    0,
                    r[1],
                    u[1],
                    f[1],
                    0,
                    r[2],
                    u[2],
                    f[2],
                    0,
                    -(r[0] * e[0] + r[1] * e[1] + r[2] * e[2]),
                    -(u[0] * e[0] + u[1] * e[1] + u[2] * e[2]),
                    -(f[0] * e[0] + f[1] * e[1] + f[2] * e[2]),
                    1 };
    memcpy(V, m, 64);
}
static void sh_perspective(float fovy_deg, float n, float f, float P[16]) {
    float ys = 1.0f / tanf(fovy_deg * 0.017453292f * 0.5f);
    float m[16] = { ys, 0, 0, 0, 0, ys, 0, 0, 0, 0, -(f + n) / (f - n), -1, 0, 0, -2 * f * n / (f - n), 0 };
    memcpy(P, m, 64);
}
static void sh_tile(int i, float t[4]) { /* slot i's tile: origin and size in atlas coordinates */
    t[0] = (float)(128 * (i & 3)) / SH_ATW;
    t[1] = (float)(128 * (i >> 2)) / SH_ATH;
    t[2] = 128.0f / SH_ATW;
    t[3] = 128.0f / SH_ATH;
}
static void sh_quad(const Prog *pr, GLint tile_loc, int i, GLuint src) { /* into slot i's tile of the bound atlas */
    float t[4];
    sh_tile(i, t);
    glViewport(128 * (i & 3), 128 * (i >> 2), 128, 128);
    glUseProgram(pr->p);
    glUniform4fv(tile_loc, 1, t);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, src);
    hz_quad();
}
/* the frame's shadow work before the scene: / the shadows' render / (eagl_chars_shadow_frame), the
 * compartments' marks, then bucket 0x0a */
static void shadows_frame(const Cam *cam) {
    g_nshq = 0;
    g_sh_sil = g_sh_blur = 0;
    /* (and
     * Vita Options -> Character Shadows off: no slot, nothing in 0x0b) */
    if (g_sh_disable || !g_gfx.shadows || !g_prdef.ok || !g_sh_gl || !g_shcpt || cam->topdown || !cam->walk) return;
    float P[16], M[16], mvp[16];
    EaglShadowView v;
    cam_matrices(cam, P, M, mvp, v.eye);
    frustum_planes(mvp, v.pl);
    if (!eagl_chars_shadow_frame(&v)) return; /* no slot in use: is not called */
    EaglShadowFrame *F = eagl_chars_shadow_slots_data();
    if (!F->nlist) return; /* the viewport's projector list is empty */
    /* the visible compartments with receivers */
    for (uint32_t ci = 0; ci < g_nchunk && ci < g_ncpt; ci++) {
        EaglShadowCpt *t = &g_shcpt[ci];
        if (!g_cdraw[ci] || !t->recv || !g_grpmesh[ci] || !g_grpno[ci]) continue;
        /* its node rendered (vis_frame); the tree's
         * 0x800 flags are the walk's */
        if (!g_cvis[ci]) continue;
        int cnt = 0; /* +0xa4: the bit per active projector, from 13 */
        for (int j = 0; j < F->nlist; j++) {
            EaglShadow *s = eagl_chars_shadow(F->list[j]);
            if (!s || !s->pr.active) continue;
            const EaglShadowCaster *c = eagl_chars_shadow_caster(F->list[j]);
            uint32_t bit = cnt + 13 < 32 ? 1u << (cnt + 13) : 0;
            /* an NPC's (type 2) projector only where the compartment's receiving box holds its shadow point
             */
            if (bit && eagl_shadow_cpt_holds(t, c->spt) && eagl_shadow_cpt_mark(t, s->pr.pl, bit) && g_nshq < 128) {
                s->pr.queued = 1; /* +0xc8 */
                g_shq[g_nshq].ci = ci;
                g_shq[g_nshq].k = F->list[j];
                g_shq[g_nshq].bit = bit;
                g_nshq++;
            }
            cnt++;
        }
    }
    if (!g_nshq) return;
    /* bucket 0x0a: the slots' silhouettes from the light (eye = the shadow point + (0, 4, 6),
     * up (0, 1, 0)), cleared to 0, blurred when the shadow's alpha is over 0.58 */
    WD("draw: shadow silhouettes");
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glBindFramebuffer(GL_FRAMEBUFFER, g_shfb[0]);
    glViewport(0, 0, SH_ATW, SH_ATH);
    /* every slot target cleared to 0 */
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    int nblur = 0;
    for (int i = 0; i < EAGL_SHADOW_SLOTS; i++) {
        g_sh_blurred[i] = 0;
        g_sh_winok[i] = 0;
        if (!F->on[i]) continue;
        int k = F->slot[i];
        EaglShadow *s = eagl_chars_shadow(k);
        if (!s || !s->pr.queued) continue;
        const EaglShadowCaster *c = eagl_chars_shadow_caster(k);
        float eye[3], at[3], fov, up[3] = { 0, 1, 0 }, SV[16], SP[16];
        eagl_shadow_camera(s, c->spt, eagl_chars_shadow_radius(k), eye, at, &fov);
        if (!(fov > 0.0f)) continue;
        sh_lookat(eye, at, up, SV);
        sh_perspective(fov, 1.0f, 10.0f, SP);
        glViewport(128 * (i & 3), 128 * (i >> 2), 128, 128);
        if (!PPS(PP_SHSIL)) eagl_chars_draw_silhouette(k, SP, SV);
        /* (the projectors' clip) the texels this silhouette can reach: its box, +1 for the raster and the 2x MSAA
         * samples, +3 for the blur (diagonal taps a texel away, sampled at texel corners) and the copy's corner
         * sample; usable when texels 0, 1, 126 and 127 stay 0 in both directions */
        {
            float bx[4];
            if (eagl_chars_silhouette_box(k, SP, SV, bx)) {
                float x0 = floorf(bx[0]) - 4.0f, y0 = floorf(bx[1]) - 4.0f, x1 = ceilf(bx[2]) + 4.0f,
                      y1 = ceilf(bx[3]) + 4.0f;
                if (x0 >= 2.0f && y0 >= 2.0f && x1 <= 126.0f && y1 <= 126.0f) {
                    /* the projector reads texel column s / q x 128 and row (1 - t / q) x 128 (rows from the bottom, as
                     * the viewport's y): one texel more each way for the bilinear filter */
                    g_sh_win[i][0] = (x0 - 1.0f) / 128.0f;
                    g_sh_win[i][1] = (x1 + 1.0f) / 128.0f;
                    g_sh_win[i][2] = 1.0f - (y1 + 1.0f) / 128.0f;
                    g_sh_win[i][3] = 1.0f - (y0 - 1.0f) / 128.0f;
                    g_sh_winok[i] = 1;
                } else
                    g_sh_nowin[1]++;
            } else
                g_sh_nowin[0]++;
        }
        s->tex = s->pr.tex = 1 + i;
        g_sh_sil++;
        if (s->alpha > eagl_shadow_blur_min()) {
            g_sh_blurred[i] = 1;
            nblur++;
        }
    }
    if (nblur && !PPS(PP_SHBLUR)) { /* the blur, then back */
        WD("draw: shadow silhouettes: blur");
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
        glBindFramebuffer(GL_FRAMEBUFFER, g_shfb[1]);
        glViewport(0, 0, SH_ATW, SH_ATH);
        /* 0 */
        glClearColor(0, 0, 0, 0);
        glClear(GL_COLOR_BUFFER_BIT);
        for (int i = 0; i < EAGL_SHADOW_SLOTS; i++)
            if (g_sh_blurred[i]) sh_quad(&g_shblur, g_shblur_tile, i, g_shtex[0]);
        glBindFramebuffer(GL_FRAMEBUFFER, g_shfb[2]);
        glViewport(0, 0, SH_ATW, SH_ATH);
        /* 0xff000000 */
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        for (int i = 0; i < EAGL_SHADOW_SLOTS; i++)
            if (g_sh_blurred[i]) {
                sh_quad(&g_shcopy, g_shcopy_tile, i, g_shtex[1]);
                g_sh_blur++;
            }
    }
#ifdef GERA_LOG
    if (g_shot_req) { /* (diagnostics) with a screenshot: the atlases' alpha */
        static const char *nm[3] = { "sil", "blur", "copy" };
        for (int a = 0; a < 3; a++) {
            char path[96];
            snprintf(path, sizeof(path), DATA_ROOT "shot%d_%s.bmp", g_shot_n, nm[a]);
            glBindFramebuffer(GL_FRAMEBUFFER, g_shfb[a]);
            if (bmp_dump(path, SH_ATW, SH_ATH, 1)) LOG("screenshot: %s (shadow atlas, alpha as grey)\n", path);
        }
    }
#endif
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, W, H);
    glClearColor(0x20 / 255.0f, 0x24 / 255.0f, 0x2c / 255.0f, 1); /* GERA's frame clear colour (init) */
    glBindTexture(GL_TEXTURE_2D, 0);
    glUseProgram(0);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
}
/* bucket 0x0b: each item per model of its compartment, the receiving groups of the marked leaves under the
 * projector's state: Type 3 SRC_ALPHA / INV_SRC_ALPHA, 2 ZERO /
 * SRC_ALPHA, 1 the subtract mode (ONE / ONE, reverse), else SRC_ALPHA / ONE; blending on, alpha test off; the group's
 * depth test and culling. GERA leaves the depth writes off: the receivers' own depth, rewritten, would change nothing.
 * enables a receiving record's group whatever its family: a Color group (34 of the campaign's 95 model-0 Color
 * groups are receivers, tools/cptcolorrecv.c) draws its variant 5, the vertex colour alone (g_shcol), over the whole
 * group. Its vertex alpha is 1 on all of them, so under Type 3 it repaints the group's own main-pass colour, wiping
 * what buckets 8 / 9 (decals, the models 1..) blended over it, as on the Xbox. */
/* (the projectors' clip) the GPU's region clip: whole tiles outside r = (x0, y0, x1, y1) (display pixels from the top
 * left, inclusive) are not drawn; NULL: the whole display, the state vitaGL leaves (update_scissor_test). Recorded
 * like the GL calls (rq_call): it applies to the draws after it. */
#ifdef RQ_GXM
extern SceGxmContext *gxm_context;
#endif
static void sh_region_now(void *a) {
    const int *r = a;
#ifdef RQ_GXM
    sceGxmSetRegionClip(gxm_context, SCE_GXM_REGION_CLIP_OUTSIDE, (unsigned)r[0], (unsigned)r[1], (unsigned)r[2],
                        (unsigned)r[3]);
#else
    (void)r;
#endif
}
static void sh_region(const int r[4]) {
    int full[4] = { 0, 0, RS_W - 1, RS_H - 1 }, f[4];
    if (r && g_rs.level) {
        /* (dynamic resolution) an off-screen target's rows run bottom-up (vitaGL's flipped FBOs: the picture's top is
         * memory row RS_H - 1) and its tiles count from memory row 0: the rows flipped, then out to whole tiles again
         * (the clip only skips tiles; a larger one draws the same) */
        int y0 = RS_H - 1 - r[3], y1 = RS_H - 1 - r[1];
        f[0] = r[0];
        f[2] = r[2];
        f[1] = y0 & ~31;
        f[3] = ((y1 + 32) & ~31) - 1;
        if (f[3] > RS_H - 1) f[3] = RS_H - 1;
        r = f;
    }
    rq_call(sh_region_now, r ? r : full, sizeof full);
}
/* a compartment mesh's box (its vertices, world space), made once (the receivers are the compartments' static
 * meshes; a rewritable placed-object mesh moves: none) */
static float (*g_shmb[1024])[6];
static uint32_t g_shmbn[1024];
static const void *g_shmbm[1024];
static const float *sh_mesh_box(uint32_t ci, int32_t mi) {
    if (ci >= 1024 || mi < 0 || (uint32_t)mi >= g_cpt[ci].nmesh) return NULL;
    const CptGpu *g = &g_gpu[ci];
    if (g->dofs && g->dofs[mi] != DOFS_NONE) return NULL;
    if (g_shmb[ci] && (g_shmbn[ci] != g_cpt[ci].nmesh || g_shmbm[ci] != (const void *)g_cpt[ci].meshes)) {
        /* (the compartment was loaded again: made again) */
        free(g_shmb[ci]);
        g_shmb[ci] = NULL;
    }
    if (!g_shmb[ci]) {
        g_shmb[ci] = malloc(g_cpt[ci].nmesh * sizeof(*g_shmb[ci]));
        if (!g_shmb[ci]) return NULL;
        g_shmbn[ci] = g_cpt[ci].nmesh;
        g_shmbm[ci] = g_cpt[ci].meshes;
        for (uint32_t m = 0; m < g_cpt[ci].nmesh; m++) g_shmb[ci][m][0] = NAN; /* (not made yet) */
    }
    float *b = g_shmb[ci][mi];
    if (b[0] != b[0]) {
        const EaglCptMesh *me = &g_cpt[ci].meshes[mi];
        if (!me->count || !me->pos) return NULL;
        for (int a = 0; a < 3; a++) {
            b[a] = INFINITY;
            b[3 + a] = -INFINITY;
        }
        for (uint32_t v = 0; v < me->count; v++)
            for (int a = 0; a < 3; a++) {
                float x = me->pos[3 * v + a];
                if (x < b[a]) b[a] = x;
                if (x > b[3 + a]) b[3 + a] = x;
            }
    }
    return b;
}
static void sh_clip_reset(void) { /* (a level's compartments go: their boxes too) */
    for (int i = 0; i < 1024; i++) {
        free(g_shmb[i]);
        g_shmb[i] = NULL;
    }
}
/* the item's clip: the vertices of {window} x {the meshes' union box} (every three of its 12 planes meeting at a point
 * that keeps to all 12, with a tolerance), through the view to display pixels, out to whole 32 x 32 tiles plus a
 * margin. 1: clip set (sh_region); 0: draw unclipped (no box, a vertex at or behind the eye plane, a degenerate case);
 * -1: the region is empty (nothing to draw). */
#ifdef GERA_HOST
/* (host, HOST_SHCLIP_CHECK=1) the clip's claim checked on the receivers' triangles: every point (45 a triangle) where
 * 0 <= s, t, r, q and s / q, t / q fall in the window, in front of the eye, projects inside the box found (before the
 * margin); a point outside is logged as a violation. */
static uint64_t g_shc_pts, g_shc_bad, g_shc_items;
static int sh_clip_check(uint32_t ci, const int32_t *ml, int nml, float pm[4][4], const float *w, const float *mvp,
                         double x0, double y0, double x1, double y1) {
    static int on = -1;
    if (on < 0) on = getenv("HOST_SHCLIP_CHECK") != NULL;
    if (!on) return 0;
    g_shc_items++;
    int bad = 0;
    for (int i = 0; i < nml; i++) {
        const EaglCptMesh *me = &g_cpt[ci].meshes[ml[i]];
        for (uint32_t k = 0; k + 2 < me->nindices; k++) {
            uint16_t a = me->indices[k], b = me->indices[k + 1], c = me->indices[k + 2];
            if (a == b || b == c || a == c || a >= me->count || b >= me->count || c >= me->count) continue;
            const float *A = &me->pos[3 * a], *B = &me->pos[3 * b], *C = &me->pos[3 * c];
            for (int u = 0; u <= 8; u++)
                for (int v = 0; u + v <= 8; v++) {
                    float fu = u / 8.0f, fv = v / 8.0f, fw = 1.0f - fu - fv, p[3];
                    for (int e = 0; e < 3; e++) p[e] = A[e] * fw + B[e] * fu + C[e] * fv;
                    float st[4];
                    for (int m = 0; m < 4; m++) st[m] = p[0] * pm[m][0] + p[1] * pm[m][1] + p[2] * pm[m][2] + pm[m][3];
                    if (st[0] < 0 || st[1] < 0 || st[2] < 0 || !(st[3] > 0)) continue;
                    float sq = st[0] / st[3], tq = st[1] / st[3];
                    if (sq < w[0] || sq > w[1] || tq < w[2] || tq > w[3]) continue;
                    double cw = mvp[3] * p[0] + mvp[7] * p[1] + mvp[11] * p[2] + mvp[15];
                    if (!(cw > 1e-6)) continue;
                    double px = ((mvp[0] * p[0] + mvp[4] * p[1] + mvp[8] * p[2] + mvp[12]) / cw * 0.5 + 0.5) * RS_W;
                    double py = (0.5 - (mvp[1] * p[0] + mvp[5] * p[1] + mvp[9] * p[2] + mvp[13]) / cw * 0.5) * RS_H;
                    if (px < -1 || px > RS_W + 1 || py < -1 || py > RS_H + 1) continue; /* (off the screen) */
                    g_shc_pts++;
                    if (px < x0 - 0.5 || px > x1 + 0.5 || py < y0 - 0.5 || py > y1 + 0.5) {
                        g_shc_bad++;
                        if (bad++ < 3)
                            LOG("shclip check: ci %u mesh %d point (%.3f %.3f %.3f) at (%.1f, %.1f) outside (%.1f %.1f %.1f %.1f)\n",
                                ci, ml[i], p[0], p[1], p[2], px, py, x0, y0, x1, y1);
                    }
                }
        }
    }
    return bad;
}
#endif
static int sh_clip(uint32_t ci, const int32_t *ml, int nml, int slot, const float *mvp) {
    if (slot < 0 || slot >= EAGL_SHADOW_SLOTS || !g_sh_winok[slot]) {
        g_shclip_why[0]++;
        return 0;
    }
    if (ci >= g_nchunk || (int)ci == g_objci) {
        g_shclip_why[1]++;
        return 0;
    } /* (the level's compartments only) */
    int ncol = 0;
    float bx[6] = { INFINITY, INFINITY, INFINITY, -INFINITY, -INFINITY, -INFINITY };
    for (int i = 0; i < nml; i++) {
        /* a Color group is redrawn whole in its vertex colour (g_shcol: no projected texture): never a no-op, so it
         * is drawn unclipped (shadows_draw) and left out of the box */
        if (!strcmp(g_cpt[ci].meshes[ml[i]].family, "Color")) {
            ncol++;
            continue;
        }
        const float *b = sh_mesh_box(ci, ml[i]);
        if (!b) {
            g_shclip_why[3]++;
            return 0;
        }
        for (int a = 0; a < 3; a++) {
            if (b[a] < bx[a]) bx[a] = b[a];
            if (b[3 + a] > bx[3 + a]) bx[3 + a] = b[3 + a];
        }
    }
    if (ncol == nml) {
        g_shclip_why[2]++;
        return 0;
    } /* (only Color groups) */
    if (!(bx[0] <= bx[3] && bx[1] <= bx[4] && bx[2] <= bx[5])) return 0;
    float pm[4][4]; /* s, t, r, q as dot(p, pm[k]) (VS_SHP) */
    for (int k = 0; k < 4; k++)
        for (int c = 0; c < 4; c++) pm[k][c] = g_shclip_pm[c * 4 + k];
    const float *w = g_sh_win[slot];
    int r[4];
    double raw[4];
    int res = shclip_rect((const float (*)[4])pm, w, bx, mvp, RS_W, RS_H, r, raw); /* (the world's pixels) */
#ifdef GERA_HOST
    sh_clip_check(ci, ml, nml, pm, w, mvp, raw[0], raw[1], raw[2], raw[3]);
#endif
    if (res == 0) g_shclip_why[4]++;
    if (res <= 0) return res;
    memcpy(g_shclip_r, r, sizeof r);
    return 1;
}
static void shadows_draw(const float *mvp) {
    g_sh_draws = g_sh_meshes = 0;
    if (!g_nshq) return;
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glEnableVertexAttribArray(0);
    glUseProgram(g_shp.p);
    glUniformMatrix4fv(g_shp.mvp, 1, GL_FALSE, mvp);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glActiveTexture(GL_TEXTURE0);
    if (g_shcol.p) {
        glUseProgram(g_shcol.p);
        glUniformMatrix4fv(g_shcol.mvp, 1, GL_FALSE, mvp);
        glUseProgram(g_shp.p);
    }
    /* (probe: the projectors' blending off) */
    if (PPS(PP_SHPNC)) glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    int curcol = 0; /* g_shcol is the current program (a Color group's variant 5) */
    static uint8_t on[4096];
    for (int q = 0; q < g_nshq; q++) {
        const ShItem *it = &g_shq[q];
        if (curcol) {
            glUseProgram(g_shp.p);
            glDisableVertexAttribArray(3);
            curcol = 0;
        } /* (its constants follow) */
        EaglShadow *s = eagl_chars_shadow(it->k);
        const EaglShadowCaster *c = eagl_chars_shadow_caster(it->k);
        if (!s || !c) continue;
        EaglProjector *p = &s->pr;
        if (p->slot == -1) p->tex = 0;
        float PM[16], info[4];
        eagl_projector_constants(p, PM, info);
        memcpy(g_shclip_pm, PM, sizeof PM);    /* (sh_clip) */
        /* the columns */
        for (int k = 0; k < 4; k++) glUniform4f(g_shp_pm[k], PM[k], PM[4 + k], PM[8 + k], PM[12 + k]);
        /* Shadow::CasterPosition (+0xd0's) */
        glUniform4f(g_shp_caster, c->pos[0], c->pos[1], c->pos[2], 1.0f);
        glUniform4fv(g_shp.k[0], 1, info); /* CProjector::ProjectionInfo */
        float neutral[4] = { 0, 0, 0, p->type == 2 ? 1.0f : 0.0f };
        glUniform4fv(g_shp.k[1], 1, neutral);
        if (p->type == 1) {
            glBlendFunc(GL_ONE, GL_ONE);
            glBlendEquation(GL_FUNC_REVERSE_SUBTRACT);
        } else if (p->type == 2) {
            glBlendFunc(GL_ZERO, GL_SRC_ALPHA);
            glBlendEquation(GL_FUNC_ADD);
        } else if (p->type == 3) {
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glBlendEquation(GL_FUNC_ADD);
        } else {
            glBlendFunc(GL_SRC_ALPHA, GL_ONE);
            glBlendEquation(GL_FUNC_ADD);
        }
        if (p->tex && p->type == 3) { /* +0x290 when Type 3: the slot's target (its tile) */
            int i = p->tex - 1;
            float t[4];
            sh_tile(i, t);
            glBindTexture(GL_TEXTURE_2D, g_shtex[g_sh_blurred[i] ? 2 : 0]);
            glUniform4fv(g_shp_tile, 1, t);
            glUniform2f(g_shp_lim, 0.00390625f, 0.99609375f);
        } else {
            glBindTexture(GL_TEXTURE_2D, g_prtex);
            glUniform4f(g_shp_tile, 0, 0, 1, 1);
            glUniform2f(g_shp_lim, -65536.0f, 65536.0f);
        }
        uint32_t ci = it->ci, ng = g_grpn[ci];
        if (ng > sizeof(on)) ng = sizeof(on);
        const CptGpu *g = &g_gpu[ci];
        /* the receiving meshes in draw order (per model, then the enabled groups), gathered first
         * for the clip (sh_clip); then drawn in the same order as before */
        static int32_t ml[4096];
        int nml = 0;
        for (uint32_t m = 0; m < g_grpno[ci]; m++) {
            if (!eagl_shadow_cpt_groups(&g_shcpt[ci], it->bit, (int)m, on, (int)ng)) continue;
            for (uint32_t gi = 0; gi < ng && nml < 4096; gi++) { /* the enabled groups in order */
                if (!on[gi]) continue;
                int32_t mi = g_grpmesh[ci][m * ng + gi];
                if (mi < 0) continue;
                ml[nml++] = mi;
            }
        }
        int clip = 0;
        if (nml && g_shclip_on && p->type == 3 && p->tex) {
            clip = sh_clip(ci, ml, nml, p->tex - 1, mvp);
            /* (every pixel of its non-Color meshes is the blend's no-op) */
            if (clip < 0) g_shclip_skip++;
        }
        if (clip > 0)
            g_shclip_total++;
        else if (!clip && nml) {
            g_shclip_full++;
            if (!(p->type == 3 && p->tex)) g_shclip_why[5]++;
        }
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g->idx);
        glBindBuffer(GL_ARRAY_BUFFER, g->pos);
        int drew = 0, rgn = 0; /* (rgn: the clip region is set) */
        {
            for (int li = 0; li < nml; li++) {
                int32_t mi = ml[li];
                const EaglCptMesh *me = &g_cpt[ci].meshes[mi];
                int col = !strcmp(me->family, "Color");
                if (col && !g_shcol.p) continue;
                if (clip < 0 && !col) continue; /* (all its pixels the blend's no-op: not drawn) */
                /* (Color: unclipped) */
                if (clip > 0 && (!col) != rgn) {
                    rgn = !col;
                    sh_region(rgn ? g_shclip_r : NULL);
                }
                if (col != curcol) {
                    glUseProgram(col ? g_shcol.p : g_shp.p);
                    if (col)
                        glEnableVertexAttribArray(3);
                    else
                        glDisableVertexAttribArray(3);
                    curcol = col;
                }
                if (col) { /* the vertex colours (cpt_draw_mesh's binding) */
                    glBindBuffer(GL_ARRAY_BUFFER, g->col);
                    glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, 0, (void *)(uintptr_t)(g->vofs[mi] * 4));
                    glBindBuffer(GL_ARRAY_BUFFER, g->pos);
                }
                if (me->st.cull && !g_no_state)
                    glEnable(GL_CULL_FACE);
                else
                    glDisable(GL_CULL_FACE);
                /* (GPU-posed: bone-local, no matrix here; not reached: objects
                 * receive no shadows) */
                if (g->dstat && g->dstat[mi]) continue;
                /* (a rewritable placed-object mesh: its own buffer, CptGpu) */
                if (g->dofs && g->dofs[mi] != DOFS_NONE) {
                    glBindBuffer(GL_ARRAY_BUFFER, g->dpos);
                    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, (void *)(uintptr_t)(g->dofs[mi] * 12));
                    glBindBuffer(GL_ARRAY_BUFFER, g->pos);
                } else
                    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, (void *)(uintptr_t)(g->vofs[mi] * 12));
                glDrawElements(GL_TRIANGLE_STRIP, me->nindices, GL_UNSIGNED_SHORT,
                               (void *)(uintptr_t)(g->iofs[mi] * 2));
                g_sh_meshes++;
                drew = 1;
            }
        }
        if (rgn) sh_region(NULL); /* (the whole screen again) */
        g_sh_draws += drew;
    }
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glDisable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_TRUE);
    if (PPS(PP_SHPNC)) glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDisableVertexAttribArray(0);
    glDisableVertexAttribArray(3);
    glBindTexture(GL_TEXTURE_2D, 0);
    glUseProgram(0);
#ifdef GERA_LOG
    static int n;
    if (n++ % 120 == 0) {
        EaglShadowFrame *F = eagl_chars_shadow_slots_data();
        LOG("shadows f%d: %d slots on, %d projectors in the view, %d items, %d silhouettes (%d blurred), %d receiving meshes; "
            "clip (so far): %u items clipped, %u with nothing to draw, %u unclipped (no window %u, not a compartment %u, "
            "Color group %u, no mesh box %u, behind the eye / whole display %u, not Type 3 %u); slots without a window: no box %u, near the edge %u\n",
            g_frame, F->non, F->nlist, g_nshq, g_sh_sil, g_sh_blur, g_sh_meshes, (unsigned)g_shclip_total,
            (unsigned)g_shclip_skip, (unsigned)g_shclip_full, (unsigned)g_shclip_why[0], (unsigned)g_shclip_why[1],
            (unsigned)g_shclip_why[2], (unsigned)g_shclip_why[3], (unsigned)g_shclip_why[4], (unsigned)g_shclip_why[5],
            (unsigned)g_sh_nowin[0], (unsigned)g_sh_nowin[1]);
#ifdef GERA_HOST
        if (g_shc_items)
            LOG("shclip check: %llu items, %llu points in the window, %llu outside the box\n",
                (unsigned long long)g_shc_items, (unsigned long long)g_shc_pts, (unsigned long long)g_shc_bad);
#endif
    }
#endif
}
/* ---------------------------------------------------------------- bucket 9: the compartments' models 1..
 * A compartment's render node copies the compartment's
 * model list (+0xe4: each object's "Model", .cpt object-table order, empty entries skipped), runs the
 * visibility walk, then submits model 0 to bucket 3 and each further model to bucket 9, keyed
 * int(|model +0x8c - camera +0xa0|^2) (single precision, (dx^2 + dy^2) + dz^2), second word the model. The item's
 * callback loads the compartment's lights and draws the model.
 * Buckets drain in index order, each a max-heap on the unsigned key, then the second word: so bucket 9 runs far to near
 * after the opaque objects (4), the characters (5) and the decals (8), before the shadow projection (0x0b) and the
 * translucent objects and particles (0xd). Campaign data (tools/cptmodels.py): 256 compartments, 201 with a model 1
 * and none with more; 1,538 of its 1,539 render methods have no depth writes (1,532 blended): the light cones,
 * holograms, glass and glows. GERA: a mesh's `obj` is its model index (the empty table entries are always the last,
 * so the indices agree); ties on the key go to the higher compartment index first (the engine compares the models'
 * addresses). */
typedef struct {
    uint32_t key;
    uint32_t ci, first, end;
} CptTr;
static int ctr_cmp(const void *a, const void *b) {
    const CptTr *x = a, *y = b;
    if (x->key != y->key) return x->key < y->key ? 1 : -1;
    if (x->ci != y->ci) return x->ci < y->ci ? 1 : -1;
    return x->first < y->first ? 1 : x->first > y->first ? -1 : 0;
}
static __attribute__((noinline)) void cpt_trans_draw(const float *mvp, const float eye[3]) {
    static CptTr *it;
    static uint32_t cap;
    uint32_t n = 0;
    for (uint32_t ci = 0; ci < g_nchunk; ci++) {
        if (!g_cdraw[ci] || !g_cvis[ci]) continue; /* (the node rendered: its models 1.. were submitted) */
        const EaglCpt *c = &g_cpt[ci];
        uint32_t m = 0;
        while (m < c->nmesh && !c->meshes[m].obj) m++;
        while (m < c->nmesh) { /* one item per model 1.. (its meshes are contiguous) */
            uint32_t k = c->meshes[m].obj, e = m;
            while (e < c->nmesh && c->meshes[e].obj == k) e++;
            const float *o = c->ocentre && k < c->nobj ? c->ocentre[k] : NULL;
            float dx = (o ? o[0] : 0) - eye[0], dy = (o ? o[1] : 0) - eye[1], dz = (o ? o[2] : 0) - eye[2];
            float d = dx * dx;
            d = d + dy * dy;
            d = d + dz * dz;
            /* truncated as the x86 does: NaN or out of range give 0x80000000 */
            uint32_t key = d == d && d < 2147483648.0f ? (uint32_t)(int32_t)d : 0x80000000u;
            if (n == cap) {
                uint32_t nc = cap ? cap * 2 : 32;
                CptTr *g = realloc(it, nc * sizeof(CptTr));
                if (!g) break;
                it = g;
                cap = nc;
            }
            it[n++] = (CptTr){ key, ci, m, e };
            m = e;
        }
    }
    if (!n) return;
    qsort(it, n, sizeof(CptTr), ctr_cmp);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(3);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    DrawState ds = { NULL, -1, -1, -1, 0, 0 };
    for (uint32_t i = 0; i < n; i++) {
        uint32_t ci = it[i].ci;
        /* runs of meshes with one draw state as one draw (cptjoin.h, cpt_join_flags), within the model */
        int jon = g_join_on && ci < g_nchunk && g_gpu[ci].jidx;
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, jon ? g_gpu[ci].jidx : g_gpu[ci].idx);
        ds.jon = jon;
        for (uint32_t m = it[i].first; m < it[i].end; m++) {
            if (!cpt_mesh_on(ci, m)) continue;
            uint32_t e = m + 1;
            if (jon)
                while (e < it[i].end && g_gpu[ci].jn[e - 1] && cpt_mesh_on(ci, e) && cpt_join_lights(ci, e) &&
                       cpt_join_texm(ci, e))
                    e++;
            ds.jend = e;
            cpt_draw_mesh(ci, m, mvp, eye, &ds);
            g_join_total += e - m - 1;
            m = e - 1;
        }
        ds.jon = 0;
    }
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_TRUE);
    for (int i = 0; i < 7; i++) glDisableVertexAttribArray(i);
    glUseProgram(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
}

static void level_draw(const Cam *cam) {
    /* not at vglInit: vitaGL's splash thread is still drawing to the display then, and with the modes set the splash
     * and the level-intro movie that follows never showed; and the store before the load (depth_reload_init) */
    if (!g_depth_reload) depth_reload_init();
    fog_frame(); /* the viewport's CFog record */
    float P[16], M[16], mvp[16], eye[3];
    cam_matrices(cam, P, M, mvp, eye);
    if (g_part_view && PARTS_ON()) {
        particles_frame(PARTS_ON(), P, M, eye);
        WD("draw");
    }
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(3);
    DrawState ds = { NULL, -1, -1, -1, 0, 0 };
    /* buckets 0 / 1 / 2 (the overview: none) */
    if (!cam->topdown && !PPS(PP_SKY | PP_SKYLATE)) {
        WD("draw: skybox");
        sky_draw(mvp, eye, &ds);
    }
#ifdef GERA_PASS_PROBE
    if (!cam->topdown && PPS(PP_SKYLATE) && g_sky_on) {
        glDepthMask(GL_TRUE);
        ds.st_zw = 1;
        glClear(GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    }
#endif
    GP_SPLIT();
    /* (the uniforms known from the sky's draws: not relied on past
     * the probes' splits and clears above) */
    ds.uc.ok = 0;
    WD("draw: compartments");
    /* Draw order as the engine's model draw: each model's render methods in index order, one visibility
     * group per method. A compartment's node submits only its model 0 here
     * (bucket 3); its models 1.. (the translucent layer: cones, holograms, glass) go to bucket 9 (cpt_trans_draw).
     * The placed objects (bucket 4) follow the compartments. */
    for (uint32_t ci = 0; ci < g_ncpt; ci++) {
        /* the NPC guns: per instance, below; the skybox: above */
        if ((int)ci == g_wpnci || (int)ci == g_skyci) continue;
        if (PPS(PP_CPT)) break;
        if (ci < g_nchunk && !g_cdraw[ci]) continue; /* a compartment draws while resident and on */
        /* ... and its node rendered this frame (vis_frame) */
        if (ci < g_nchunk && !g_cvis[ci]) continue;
        const uint8_t *hidden = (int)ci == g_objci ? eagl_objects_hidden(g_objw) : NULL;
        /* runs of meshes with one draw state as one draw (cptjoin.h, cpt_join_flags: the same model too) */
        int jon = g_join_on && ci < g_nchunk && g_gpu[ci].jidx && !hidden;
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, jon ? g_gpu[ci].jidx : g_gpu[ci].idx);
        ds.jon = jon;
        for (uint32_t m = 0; m < g_cpt[ci].nmesh; m++) {
            if (hidden && hidden[m]) continue;                   /* an object that does not exist (yet) */
            if (ci < g_nchunk && g_cpt[ci].meshes[m].obj) break; /* models 1.. (they follow model 0): bucket 9 */
            if (!cpt_mesh_on(ci, m)) continue;                   /* its group is disabled (the tree walk) */
            uint32_t e = m + 1;
            if (jon)
                while (e < g_cpt[ci].nmesh && g_gpu[ci].jn[e - 1] && cpt_mesh_on(ci, e) && cpt_join_lights(ci, e) &&
                       cpt_join_texm(ci, e))
                    e++;
            ds.jend = e;
            cpt_draw_mesh(ci, m, mvp, eye, &ds);
            g_join_total += e - m - 1;
            m = e - 1;
        }
        ds.jon = 0;
    }
    WD("draw: npc guns");
    if (g_wpnci >= 0 && !PPS(PP_GUNS)) { /* the NPC guns at their attach matrices (eagl_char.h) */
        static EaglGunDraw gd[160];
        int ng = eagl_chars_gun_draws(gd, 160);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_gpu[g_wpnci].idx);
        for (int i = 0; i < ng; i++) {
            if (gd[i].mesh < 0 || gd[i].mesh >= g_nwmesh || !g_wmesh[gd[i].mesh].count) continue;
            /* mvp x the gun's world (its row-vector array is GL's column-major) */
            float im[16];
            for (int c = 0; c < 4; c++)
                for (int r = 0; r < 4; r++) {
                    float v = 0;
                    for (int k = 0; k < 4; k++) v += mvp[k * 4 + r] * gd[i].M[c * 4 + k];
                    im[c * 4 + r] = v;
                }
            ds.mvp_dirty = 1;
            g_gun_irr = gd[i].lit ? &gd[i].irr[0][0] : NULL;
            g_gun_M = gd[i].M;
            for (uint32_t m = 0; m < g_wmesh[gd[i].mesh].count; m++)
                cpt_draw_mesh((uint32_t)g_wpnci, g_wmesh[gd[i].mesh].first + m, im, eye, &ds);
        }
        g_gun_irr = g_gun_M = NULL;
        ds.mvp_dirty = 1;
    }
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_TRUE);
    for (int i = 0; i < 7; i++) glDisableVertexAttribArray(i);
    glUseProgram(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    /* characters in the level's depth buffer, then the viewmodel in the walking view */
    EaglCharView cv;
    memcpy(cv.P, P, sizeof(P));
    memcpy(cv.V, M, sizeof(M));
    memcpy(cv.eye, eye, sizeof(cv.eye));
    memcpy(cv.fog_rgb, g_fogu.rgb, 12);
    cv.fog_start = g_fogu.start;
    cv.fog_end = g_fogu.end;
    cv.fog_on = g_props.ok && !g_fog_off;
    cv.vw = W;
    cv.vh = H;
    cv.fovy = g_fovy;
    GP_SPLIT();
    WD("draw: characters");
    if (!PPS(PP_CHARS)) eagl_chars_draw(&cv);
    GP_SPLIT();
#ifdef GERA_PASS_PROBE
    /* (the probe: the skybox after the opaque world, at the far plane, depth-tested) */
    if (!cam->topdown && PPS(PP_SKYLATE)) {
        DrawState d2 = { NULL, -1, -1, -1, 0, 0 };
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
        glEnableVertexAttribArray(3);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glDepthRangef(1.0f, 1.0f);
        sky_draw(mvp, eye, &d2);
        glDepthRangef(0.0f, 1.0f);
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
        glDepthMask(GL_TRUE);
        for (int i = 0; i < 7; i++) glDisableVertexAttribArray(i);
        glUseProgram(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    }
#endif
    WD("draw: decals");
    if (!PPS(PP_DECALS)) decals_draw(mvp); /* bucket 8 */
    WD("draw: compartment translucent models");
    if (!PPS(PP_TRANS)) cpt_trans_draw(mvp, eye); /* bucket 9 */
    WD("draw: shadows");
    if (!PPS(PP_SHADOWS)) shadows_draw(mvp); /* bucket 0x0b (0x0a ran before the scene: shadows_frame) */
    /* the particle buckets before the viewmodel's (0x1d): 0x0d, 0x10, 0x1a ... */
    GP_SPLIT();
#ifdef GERA_PASS_PROBE
    if (PPS(PP_SPLIT1)) pp_dummy_split(); /* (the probe: one more display scene split) */
#endif
    WD("draw: particles 0..0x1c");
#ifdef GERA_PASS_PROBE
    g_pp_cv = cam->walk && !cam->topdown && !cam->fly ? &cv : NULL;
#endif
    particles_draw(P, M, eye, g_part_view, 0, 0x1c);
#ifdef GERA_PASS_PROBE
    g_pp_cv = NULL;
#endif
    /* bucket 0x1c */
    if (cam->walk && !cam->topdown && !cam->fly) eagl_chars_draw_hack_reticle(&cv);
    if (g_sky_on && cam->walk && !cam->topdown) { /* bucket 0x1d: the skybox's second (depth, stencil) */
        glDepthMask(GL_TRUE);
        glClear(GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    }
    GP_SPLIT();
    WD("draw: viewmodel");
    /* (owner-only) */
    if (cam->walk && !cam->topdown && !cam->fly && !CAM_TP(cam) && !PPS(PP_VM)) eagl_chars_draw_viewmodel(&cv);
    /* the first-person muzzle effects (0x20), with the viewmodel's
     * projection (owner-only: not in the Third Person / death camera's view) */
    if (cam->walk && !cam->topdown && !cam->fly && !CAM_TP(cam)) {
        float VP[16] = { 0 }, n = 0.05f, f = 50.0f, t2 = tanf(g_fovy * 0.5f * (float)M_PI / 180.0f);
        VP[0] = 1.0f / (t2 * W / H);
        VP[5] = 1.0f / t2;
        VP[10] = -(f + n) / (f - n);
        VP[11] = -1;
        VP[14] = -2 * f * n / (f - n);
        VP[9] = -eagl_chars_shear(); /* the projection shear (eagl_char.h) */
        glDepthRangef(0.0f, 0.02f);
        WD("draw: particles 0x1d..");
        particles_draw(VP, M, eye, 0, 0x1d, 0x22);
        glDepthRangef(0.0f, 1.0f);
    }
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glActiveTexture(GL_TEXTURE0);
}

/* ---------------------------------------------------------------- the checkpoint (eagl_ckpt.h).
 * The original: a SavePoint entered marks one pending; the gameplay
 * state's update saves it once every player is alive: the sound, the HUD's
 * objectives, the players' carry-over, the compartments, the fog and every script object's 0x207, then the
 * whole state copied aside. The player's death (DeadState: the mission failed) leaves the gameplay loop; the
 * main loop restarts the level in place, the copy taken back, the compartments requested
 * again, the bitstream read back, the sound and the carry-over. GERA extension: every save is written to
 * SAVE/<profile>/CKPT, a death takes the checkpoint from there,
 * and a boot with one for this level continues at it. */
static void ck_path(void) { /* the profile's folder, file CKPT */
    snprintf(g_ck_path, sizeof g_ck_path, "%s", g_prof_path);
    char *sl = strrchr(g_ck_path, '/');
    if (sl) snprintf(sl + 1, sizeof g_ck_path - (size_t)(sl + 1 - g_ck_path), "CKPT");
}
/* a valid SavePointID (a PlayerStart binding with it) -> the state's +4 and
 * CGameSettings +0x9c */
static void ck_request(void *ctx, int id) {
    (void)ctx;
    if (!eagl_player_start(&g_bpd, id)) {
        LOG("checkpoint: SavePointID %d has no PlayerStart: ignored\n", id);
        return;
    }
    eagl_ckpt_set_savepoint(&g_ck, id);
    g_ck.pending = 1;
    LOG("checkpoint: save point %d reached (saved once the player is alive)\n", id);
}
static void ck_carry_put(const EaglCkptCarry *cc) { /* player 0's (the others 0) */
    eagl_ckpt_set_f(&g_ck, CK_PLAYERS + 0, cc->health);
    eagl_ckpt_set_f(&g_ck, CK_PLAYERS + 4, cc->armor);
    eagl_ckpt_set_f(&g_ck, CK_PLAYERS + 8, cc->eye);
    for (int k = 0; k < 4; k++)
        for (int j = 0; j < 3; j++) eagl_ckpt_set_u32(&g_ck, CK_WEAPONS + 12 * k + 4 * j, (uint32_t)cc->w[k][j]);
    eagl_ckpt_set_u32(&g_ck, CK_EYEBITS, 0);
}
static void ck_carry_get(EaglCkptCarry *cc) {
    cc->health = eagl_ckpt_f(&g_ck, CK_PLAYERS + 0);
    cc->armor = eagl_ckpt_f(&g_ck, CK_PLAYERS + 4);
    cc->eye = eagl_ckpt_f(&g_ck, CK_PLAYERS + 8);
    for (int k = 0; k < 4; k++)
        for (int j = 0; j < 3; j++) cc->w[k][j] = (int32_t)eagl_ckpt_u32(&g_ck, CK_WEAPONS + 12 * k + 4 * j);
}
/* the fog's part of the stream: start and end (32 bits each), then R, G, B, A (9 bits each); read back into every
 * viewport's CFog record (GERA: the one) */
static void ck_fog(void) {
    uint32_t a, b;
    memcpy(&a, &g_fog.start, 4);
    memcpy(&b, &g_fog.end, 4);
    int rd = eagl_ckpt_reading(&g_ck);
    uint8_t c[4] = { 0, 0, 0, 0xff };
    if (!rd) memcpy(c, g_fog.rgba, 4);
    eagl_ckpt_word(&g_ck, &a);
    eagl_ckpt_word(&g_ck, &b);
    for (int k = 0; k < 4; k++) eagl_ckpt_u8(&g_ck, &c[k]);
    if (rd) {
        memcpy(&g_fog.start, &a, 4);
        memcpy(&g_fog.end, &b, 4);
        memcpy(g_fog.rgba, c, 4);
    }
}
/* the sound fields; with a save point the bitstream; the copy. GERA: the copy also to the card. */
/* (the tracker made again: the level's load and the restart), then weapon records
 * (the player's init); the profile's difficulty */
static void stats_begin(void) {
    eagl_stats_reset(eagl_profile_difficulty(&g_prof));
    eagl_chars_stats_weapons();
}
static void ck_save(void) {
    int bank, mus;
    uint32_t amb, av;
    float avf;
    snd_ckpt_get(&bank, &amb, &avf, &mus);
    memcpy(&av, &avf, 4);
    eagl_ckpt_set_u32(&g_ck, CK_BANK, (uint32_t)bank);
    eagl_ckpt_set_u32(&g_ck, CK_AMB, amb);
    eagl_ckpt_set_u32(&g_ck, CK_AMBVOL, av);
    eagl_ckpt_set_u32(&g_ck, CK_MUSIC, (uint32_t)mus);
    int sp = eagl_ckpt_savepoint(&g_ck);
    if (sp) {
        g_ck.mode = 1;
        eagl_bits_wbegin(&g_ck, g_ck.st + CK_STREAM);
        eagl_script_ckpt_hud(g_script, &g_ck);
        /* (read back and dropped) */
        int32_t np = 1;
        eagl_ckpt_int(&g_ck, &np, 4);
        /* per player */
        EaglCkptCarry cc;
        eagl_chars_carry_save(&cc);
        ck_carry_put(&cc);
        eagl_stats_save(g_ck.st + CK_STATS, g_st_start, 0);
        int32_t ids[4];
        uint8_t done[4];
        char nm[64];
        int nc = eagl_script_ckpt_cpts(g_script, ids, done, nm);
        /* the slots past the count take the last id (0 with none), their flags kept */
        for (int k = 0; k < 4; k++) {
            if (k >= nc) {
                ids[k] = nc ? ids[nc - 1] : 0;
                done[k] = g_ck.st[CK_CPT_DONE + k];
            }
            eagl_ckpt_set_u32(&g_ck, CK_CPT + 4 * k, (uint32_t)ids[k]);
            g_ck.st[CK_CPT_DONE + k] = done[k];
        }
        snprintf((char *)g_ck.st + CK_CPT_NAME, 0x40, "%s", nm);
        ck_fog();
        eagl_script_ckpt_objects(g_script, &g_ck); /* telegram 0x207 */
        LOG("checkpoint: save point %d saved: %u of %u stream bytes; health %.1f, armour %.1f, right weapon %08x (clip %d, %d more); "
            "compartments %d %d %d %d (%d%d%d%d)\n",
            sp, (unsigned)eagl_bits_used(&g_ck), (unsigned)CK_STREAM_SIZE, cc.health, cc.armor, (unsigned)cc.w[0][0],
            cc.w[0][1], cc.w[0][2], ids[0], ids[1], ids[2], ids[3], done[0], done[1], done[2], done[3]);
        g_ck.mode = 0;
    }
    eagl_ckpt_keep(&g_ck);
    if (sp) {
        char dir[192];
        snprintf(dir, sizeof dir, "%s", g_ck_path);
        char *sl = strrchr(dir, '/');
        if (sl) *sl = 0;
        mkdir(SAVE_ROOT, 0777);
        mkdir(dir, 0777);
        if (eagl_ckpt_file_write(&g_ck, g_ck_path, g_level))
            LOG("checkpoint: could not write %s\n", g_ck_path);
        else {
            LOG("checkpoint: written to %s\n", g_ck_path);
            g_autosave_t = 0.0f;
        } /* (the notice) */
    }
}
/* part: a pending save point saved once every player's health is above 0 */
static void ck_step(void) {
    if (!g_ck.pending || !eagl_chars_player_alive()) return;
    ck_save();
    g_ck.pending = 0;
    if (g_ck.pending2) g_ck.pending2 = 0;
}
/* (mode 2): the HUD's objectives, the dropped 4 bits, the fog, every script object's 0x207, then
 * 0x189 (the save point) to the groups (nothing in GERA takes it) */
static void ck_restore_stream(void) {
    int sp = eagl_ckpt_savepoint(&g_ck);
    if (!sp) return;
    g_ck.mode = 2;
    eagl_bits_rbegin(&g_ck, g_ck.st + CK_STREAM);
    eagl_script_ckpt_hud(g_script, &g_ck);
    (void)eagl_bits_read(&g_ck, 4);
    ck_fog();
    eagl_script_ckpt_objects(g_script, &g_ck);
    LOG("checkpoint: save point %d restored: %u stream bytes read; fog %.1f .. %.1f (%u %u %u)\n", sp,
        (unsigned)g_ck.rbyte + (g_ck.rbits < 8), g_fog.start, g_fog.end, g_fog.rgba[0], g_fog.rgba[1], g_fog.rgba[2]);
    g_ck.mode = 0;
}
/* (the restart's / the checkpointed start's sound): the ambient track, its volume, the last music event */
static void ck_sound(void) {
    uint32_t amb = eagl_ckpt_u32(&g_ck, CK_AMB), av = eagl_ckpt_u32(&g_ck, CK_AMBVOL);
    float avf;
    memcpy(&avf, &av, 4);
    if (amb) snd_amb_track(amb);
    snd_amb_volume(avf);
    snd_music_event((int)eagl_ckpt_u32(&g_ck, CK_MUSIC));
}
/* the player at the state's save point (0: the level's start) */
static const BpdObject *ck_start(void) {
    const BpdObject *ps = eagl_player_start(&g_bpd, eagl_ckpt_savepoint(&g_ck));
    if (!ps) ps = eagl_player_start(&g_bpd, 0);
    if (ps) {
        memcpy(g_start_pos, ps->pos, 12);
        g_start_obj = ps;
        g_start_yaw = atan2f(-ps->rot[3], ps->rot[4]) * 180.0f / (float)M_PI;
    }
    return ps;
}
/* the death (DeadState over, the mission failed): the level restarted in place, the checkpoint
 * taken back. GERA: from the card (the file of the last save; the copy in memory if it cannot be read). */
/* StaticScreen's "Loading" (before the restart): the text table's "Loading" in COMMONDATA's
 * ObjectivesFont, colour 0xff41acff (R ff G ac B 41), the font scaled, drawn
 * at (55, x 390) through (the TV safe area: 1 - 2 x 0.075, 0.06 in widescreen, and
 * the offset; region scale) on 3 frames of nothing else (begin / draw / end / present).
 * first clears the viewports' fades, so the frames are the cleared (black) screen and the text.
 * GERA: the position worked out on the Xbox's 640 x 480 backbuffer (widescreen, as the HUD), then scaled to 960 x 544,
 * the glyphs' x by 0.75 as the HUD's (the anamorphic 640 on 16:9). */
/* StaticScreen's "Loading" text: the string s in COMMONDATA's ObjectivesFont, its colour with
 * the alpha given, at its place on the screen. 0 quads without the HUD or the font */
static int obj_text_quads_at(int font, const uint16_t *s, const uint8_t col[4], float dy, const EaglHudQuad **q) {
    if (!g_hud_ok || font < 0 || !s) return 0;
    {
        const float BW = 640.0f, BH = 480.0f, ux = BW / 640.0f, uy = BH / 448.0f;
        const float m = 0.06f;                                                    /* (widescreen) */
        float iw = (float)(int)(BW - BW * m), ih = (float)(int)(BH - BH * m);
        float kx = (iw - (float)(int)(BW * m)) / BW, ky = (ih - (float)(int)(BH * m)) / BH; /* / 74 */
        float ox = iw - BW * kx, oy = ih - BH * ky;
        float rx = ux, ry = uy;                     /* on the full region (aspect 0.75: no bars) */
        float px = floorf(kx * (rx * 55.0f) + ox + 0.5f), py = floorf(ky * (ry * (uy * 390.0f)) + oy + 0.5f);
        float gx = rx * kx * ux, gy = ry * ky * uy;
        const float SX = 960.0f / BW, SY = 544.0f / BH;
        return eagl_hud_text_quads(font, s, px * SX, py * SY + dy, gx * SX * 0.75f, gy * SY, col, q);
    }
}
static int obj_text_quads(const uint16_t *s, uint8_t alpha, const EaglHudQuad **q) {
    const uint8_t col[4] = { 0xff, 0xac, 0x41, alpha };
    return obj_text_quads_at(g_obj_font, s, col, 0.0f, q);
}
/* GERA: "Autosaving..." after a checkpoint is written to the card, in the style and place
 * of StaticScreen's "Loading" (obj_text_quads_at), in the HUD's Eurostile and grey: faded in over 0.2 s, held, faded
 * out over 0.5 s (2.2 s in all). Real time, counted only while it is drawn (the gameplay view) */
static void autosave_draw(void) {
    static uint64_t last;
    uint64_t now = sceKernelGetProcessTimeWide();
    if (g_autosave_t < 0.0f) {
        last = 0;
        return;
    }
    float dt = last ? (float)(now - last) * 1e-6f : 0.0f;
    last = now;
    if (dt > 0.1f) dt = 0.1f; /* (a hitch or a pause in between does not eat the notice) */
    g_autosave_t += dt;
    const float IN = 0.2f, HOLD = 1.5f, OUT = 0.5f;
    float t = g_autosave_t, a;
    if (t >= IN + HOLD + OUT) {
        g_autosave_t = -1.0f;
        last = 0;
        return;
    }
    a = t < IN ? t / IN : t < IN + HOLD ? 1.0f : 1.0f - (t - IN - HOLD) / OUT;
    static const char TXT[] = "Autosaving...";
    uint16_t w[sizeof TXT];
    for (size_t k = 0; k < sizeof TXT; k++) w[k] = (uint8_t)TXT[k];
    /* the HUD's font and its grey text (FONT records' dcdcdc), distinct from the gold counters, at most 185 alpha; 34
     * pixels above the Loading text's place, clear of the ammo counter and of the top of the red "no left hand" sign
     * (weaponType 1, two-handed: its sprite spans y 471.7-542.1; the text's quads end at 467.2) */
    const uint8_t col[4] = { 0xdc, 0xdc, 0xdc, (uint8_t)(a * 185.0f + 0.5f) }; /* (at most 185: less distracting) */
    const EaglHudQuad *q = NULL;
    int n = obj_text_quads_at(g_as_font, w, col, -34.0f, &q);
    if (n) hud_quads_draw(q, n);
}
static void loading_screen(void) {
    rq_direct();                                              /* (rq.h: presents itself) */
    g_fade.on = 0;
    const uint16_t *s = eagl_text_get(eagl_crc32("Loading"));
    const EaglHudQuad *q = NULL;
    int n = obj_text_quads(s, 0xff, &q);
    if (!n) LOG("loading screen: no text (%s)\n", !s ? "no \"Loading\" string" : "no ObjectivesFont");
    for (int f = 0; f < 3; f++) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, 960, 544);
        glDisable(GL_SCISSOR_TEST);
        glClearColor(0, 0, 0, 1);
        glDepthMask(GL_TRUE);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
        hud_quads_draw(q, n);
        vglSwapBuffers(GL_FALSE);
    }
}
/* DeadState's end in One Life Mode (single player, the profile's difficulty 3), instead of the restart (+0x10
 * bit 0 and): currentLevel cleared (& 0xff03ffff: 1_99's record, so the next Campaign starts at 1_3), the
 * next level 1_99 (on the game's +0x10: +0x27c / +0x280, and: the state's save point 0)
 * and the game's +4 bit 0 (the Quit bit: the original ends the gameplay loop, does not restart, makes no
 * profile update). The switch to 1_99 is the pause menu's Quit's (main menu). GERA (its autosave and its checkpoints on
 * the card): the profile is written at once and the card's CKPT removed, else the level would continue. */
static void one_life_over(void) {
    eagl_profile_one_life_death(&g_prof);
    eagl_ckpt_set_savepoint(&g_ck, 0);
    g_ck.pending = 0;
    ck_path();
    if (g_ck_path[0] && !remove(g_ck_path)) LOG("checkpoint: %s removed (One Life Mode)\n", g_ck_path);
    profile_save();
    LOG("One Life Mode: the player died; currentLevel cleared, back to the front end\n");
    g_next_m = 1;
    g_next_l = 99;
    g_quit_req = 1;
}
static void level_restart(void) {
    WD("restart: the world's dynamic parts");
    LOG("level restart\n");
    viper_fx_reset();
    int r = g_ck_path[0] ? eagl_ckpt_file_read(&g_ck, g_ck_path, g_level) : -1;
    LOG("checkpoint: %s\n", r == 0    ? "taken from the card"
                            : r == -1 ? "none on the card (the copy in memory)"
                                      : "the card's file not taken (the copy in memory)");
    /* the world's dynamic parts (decals, the sky, the distortions, the particles, the sound) */
    eagl_decals_clear();
    g_sky_sel = -1;
    distort_reset();
    eagl_parts_clear(g_parts);
    snd_restart();
    /* the level's objects destroyed and made again: characters first (they hold the
     * squads), the placed objects, the turrets, the lights, then the level script */
    WD("restart: characters, objects, vehicles, lights made again");
    eagl_vai_reset(); /* (the vehicles' agents out of the AI list first) */
    eagl_destr_reset();
    eagl_impc_reset();
    eagl_vaudio_reset();
    eagl_spin_reset();
    eagl_koi_reset();
    eagl_veh_reset(); /* (the turrets' sensors out before the perception's reset) */
    eagl_chars_restart(NULL);
    /* the compartments go before the objects are made again and without MSGID_CompartmentDelete. Left
     * resident, the request below marked them deleted, and their triggers' OnArenaUnloaded / OnAirlockUnloaded reached
     * the new objects (1_10's HUB elevator: SuicideMessage "023 unload") */
    WD("restart: the compartments freed");
    eagl_stream_reset(eagl_script_stream(g_script));
    eagl_objects_restart(g_objw);
    veh_level();
    eagl_lights_free(g_lights);
    g_lights = eagl_lights_init(&g_bpd);
    eagl_chars_set_lights(g_lights);
    WD("restart: the level script made again");
    eagl_script_restart(g_script);
    WD("restart: squads, AI, fog");
    squads_level();
    vai_level();
    eagl_cshake_reset();
    eagl_ladder_reset(&g_lad);
    fog_reset(); /* the level's fog and far clip */
    WD("restart: the HUD made again");
    /* a new camera and HUD: the radio
     * boxes, the CSA box, the subtitle and the meters start fresh */
    if (g_hud_ok) eagl_hud_restart();
    WD("restart: the compartments requested");
    /* (a save point; else compartments) */
    eagl_ckpt_take(&g_ck);
    int sp = eagl_ckpt_savepoint(&g_ck);
    if (sp) {
        int32_t ids[4];
        uint8_t done[4];
        for (int k = 0; k < 4; k++) {
            ids[k] = (int32_t)eagl_ckpt_u32(&g_ck, CK_CPT + 4 * k);
            done[k] = g_ck.st[CK_CPT_DONE + k];
        }
        eagl_script_start_saved(g_script, ids, done, (const char *)g_ck.st + CK_CPT_NAME);
        int bank = (int)eagl_ckpt_u32(&g_ck, CK_BANK);
        WD("restart: the sound bank");
        if (bank >= 0) snd_bank_load(bank);
    } else {
        eagl_script_start_cpts(g_script, g_start_cpt);
        WD("restart: the sound bank");
        snd_bank_load(1);
    }
    WD("restart: the checkpoint's stream and sound");
    script_log_flush();
    ck_restore_stream();
    ck_sound();
    WD("restart: the player and the avatar");
    const BpdObject *ps = ck_start(); /* the player at the save point */
    player_spawn(&g_player, &g_coll, &g_tune, g_start_pos, g_start_yaw);
    eagl_chars_player_spawn(ps);
#ifdef THIRDPERSON_EXPERIMENT
    /* avatar part */
    {
        const float sp[6] = AV_SPEEDS;
        eagl_chars_avatar_spawn(g_player.pos, g_player.yaw, sp);
    }
#endif
    WD("restart: stats, carry-over, level start");
    /* after the objects are made again (their spawns wiped),
     * the player's weapon records (its init) */
    stats_begin();
    if (sp) {
        EaglCkptCarry cc;
        ck_carry_get(&cc);
        eagl_chars_carry_restore(&cc);
        eagl_stats_restore(g_ck.st + CK_STATS); /* the stats at the save point */
    } else if (g_carry_in) {
        /* runs at every attempt without a save point while the state's bit 26 is set (it stays set
         * all through a level entered with the carry-over): the level's carry-over again. After a save
         * point the state's carry fields hold the save's, but Restart Level (case 2) puts back
         * the copy took of the incoming carry-over at the level's first save (game +0x9d); GERA
         * keeps that carry-over in g_carry, apart from the checkpoint's */
        eagl_chars_carry_restore_level(&g_carry, eagl_player_start(&g_bpd, 0));
    }
    eagl_chars_level_start(); /* (16da00's raise; the level's start sends it too) */
    script_log_flush();
    g_pace_reset = 1; /* step 1.0, the v-blank count reset */
    LOG("level restart done: the player at %s (save point %d)\n", ps ? ps->name : "(none)", sp);
    WD("restart: done");
}

/* the pause menu's input (each frame on the pausing player's pad, bits: pressed / released since
 * the last frame): the d-pad, else either stick past 0.8 (+0x15b4, set by default; resetSPPort is not used by the
 * pause movies) as the d-pad; A B X Y, Black White, the triggers and the thumbs as Apt's keys (pgmain's KEYCODE
 * XBOX: 37..40 the arrows, 302 A, 303 B, 304 Y, 305 X, 306 / 307 the triggers, 308 / 309 Black / White, 310 / 311
 * the thumbs), press and release; Start (301) and Back (300) on their press only. Vita by the Xbox positions: cross
 * A, circle B, square X, triangle Y, L / R the triggers (no Black, White or thumbs; Select unused) */
enum {
    UIK_UP = 1,
    UIK_DOWN = 2,
    UIK_LEFT = 4,
    UIK_RIGHT = 8,
    UIK_A = 0x10,
    UIK_X = 0x20,
    UIK_Y = 0x40,
    UIK_B = 0x80,
    UIK_START = 0x100,
    UIK_LT = 0x1000,
    UIK_RT = 0x2000
};
static uint32_t ui_bits(const SceCtrlData *p) {
    uint32_t b = 0, k = p->buttons;
    if (k & SCE_CTRL_UP) b |= UIK_UP;
    if (k & SCE_CTRL_DOWN) b |= UIK_DOWN;
    if (k & SCE_CTRL_LEFT) b |= UIK_LEFT;
    if (k & SCE_CTRL_RIGHT) b |= UIK_RIGHT;
    if (k & SCE_CTRL_START) b |= UIK_START;
    if (k & SCE_CTRL_CROSS) b |= UIK_A;
    if (k & SCE_CTRL_CIRCLE) b |= UIK_B;
    if (k & SCE_CTRL_SQUARE) b |= UIK_X;
    if (k & SCE_CTRL_TRIANGLE) b |= UIK_Y;
    if (k & SCE_CTRL_LTRIGGER) b |= UIK_LT;
    if (k & SCE_CTRL_RTRIGGER) b |= UIK_RT;
    /* the sticks as {x, y up} in -1..1: the right stick first, then the left
     * (order; +0x15b4, enableThumbstick) */
    if (!(b & 0xf) && eagl_ui_thumbstick()) {
        float rx = (p->rx - 128) / 127.0f, ry = (127 - p->ry) / 127.0f, lx = (p->lx - 128) / 127.0f,
              ly = (127 - p->ly) / 127.0f;
        if (rx > 0.8f)
            b |= UIK_RIGHT;
        else if (rx < -0.8f)
            b |= UIK_LEFT;
        else if (lx > 0.8f)
            b |= UIK_RIGHT;
        else if (lx < -0.8f)
            b |= UIK_LEFT;
        else if (ry > 0.8f)
            b |= UIK_UP;
        else if (ry < -0.8f)
            b |= UIK_DOWN;
        else if (ly > 0.8f)
            b |= UIK_UP;
        else if (ly < -0.8f)
            b |= UIK_DOWN;
    }
    return b;
}
static void ui_input(uint32_t now, uint32_t was) {
    static const struct {
        uint32_t bit;
        int code;
    } K[] = { { UIK_A, 302 },   { UIK_X, 305 },   { UIK_Y, 304 },    { UIK_B, 303 },  { UIK_UP, 38 },
              { UIK_DOWN, 40 }, { UIK_LEFT, 37 }, { UIK_RIGHT, 39 }, { UIK_LT, 306 }, { UIK_RT, 307 } };
    uint32_t pr = now & ~was, rl = was & ~now;
    for (unsigned i = 0; i < sizeof K / sizeof K[0]; i++) {
        if (pr & K[i].bit)
            eagl_ui_key(K[i].code, 1);
        else if (rl & K[i].bit)
            eagl_ui_key(K[i].code, 0);
    }
    if (pr & UIK_START) eagl_ui_key(301, 1);
}

/* the switch to the next level (after the attempts' loop; the front end's loadLevel, the pause menu's Quit,
 * the level's end): the request for the next session, taken when the loop running now returns (main). fe: to the front
 * end from a level (its UI state 0, not the boot's). A level missing on the card sends the player to the front end. */
static void level_switch(int mission, int level, int fe) {
    char lv[24], path[128];
    struct stat st;
    snprintf(lv, sizeof lv, "%d/%d_%d", mission, mission, level);
    snprintf(path, sizeof path, DATA_ROOT "DATA/%s/level.viv", lv);
    if (stat(path, &st)) {
        LOG("level switch: %s is not on the card, back to the front end\n", path);
        snprintf(lv, sizeof lv, "1/1_99");
        fe = 1;
    }
    LOG("level switch: %s%s\n", lv, fe ? " (the front end)" : "");
    snprintf(g_sw.lv, sizeof g_sw.lv, "%s", lv);
    g_sw.fe = fe;
    g_sw.req = 1;
}

/* ---------------------------------------------------------------- the level's teardown
 * Everything the level's load made goes, in the original's order where it shows: first (the sounds stopped:
 * the music, the streams and the voices, the HUD's state), then the original subsystems (the
 * particles, the message bus, the render nodes and refraction, the HUD, the shadows'
 * projectors, the decals, the distortions, the placed objects, the characters and
 * the AI, the sound's banks, the stats tuning and tracker
 * the unlocks, the text, the compartments' requests without a save point, the level
 * file set, the textures). Kept: the start-up's state (the programs, the UI runtime, the sound output), the
 * profile, the settings and the game state (g_carry, g_st_start, g_ck's carried part: SCoreGameSettings) and the
 * debug menu's switches. */
static void main_level_state_reset(void);
static void level_unload(void) {
    sh_clip_reset(); /* (the projectors' clip: the compartments' boxes) */
    rq_direct();     /* (rq.h: nothing of the level's left in the queue) */
#ifdef GERA_WD
    /* the watchdog's pointers into the level's data (the soldier's name, the AI's state): gone before the data */
    g_wd_where = "level unload";
    eagl_wd_sol = eagl_wd_sub = NULL;
    eagl_wd_ai = NULL;
    eagl_wd_hk = NULL;
    eagl_wd_ai_n = 0;
    eagl_wd_hk_a = eagl_wd_hk_b = eagl_wd_hk_nq = 0;
    eagl_wd_hk_steps = 0;
#endif
    LOG("level unload: %s\n", g_level);
    /* (dynamic resolution's target: made again at the next level's start) */
    rs_free_all();
    mem_log("level unload: start");
    /* the sounds; the level's banks, music and ambience */
    snd_level_unload();
    reader_stop(); /* (GERA: the compartment reader, before what it reads goes) */
    /* the vehicles, their AI and the components (before the perception and the characters they point into) */
    eagl_vai_level_free();
    eagl_destr_level_free();
    eagl_impc_level_free();
    eagl_vaudio_level_free();
    eagl_spin_level_free();
    eagl_koi_level_free();
    eagl_veh_level_free();
    eagl_chars_free();        /* the soldiers, the player's weapons, the AI (eagl_char.c) */
    eagl_thrown_level_free(); /* the thrown objects' pool */
    eagl_npcsm_level_free();
    eagl_squads_level_free();
    eagl_percept_level_free();
    eagl_hear_level_free();
    eagl_move_level_free();
    eagl_path_level_free();
    eagl_graph_level_free();
    eagl_eye_level_free(); /* the eye powers' manager */
    eagl_cshake_level_free();
    eagl_ladder_level_free();
    /* the triggers, the spawners, the bus, the streaming */
    eagl_script_free(g_script);
    g_script = NULL;
    /* the placed objects */
    eagl_objects_free(g_objw);
    g_objw = NULL;
    /* the dynamic lights */
    eagl_lights_free(g_lights);
    g_lights = NULL;
    pj_clear(); /* (the workers read the definitions) */
    /* the particle systems */
    eagl_parts_free(g_parts);
    g_parts = NULL;
    eagl_decals_free(); /* the decals */
    /* the distortions */
    memset(g_dst, 0, sizeof g_dst);
    g_dst_act = g_dst_free = -1;
    g_dst_count = g_dst_first = 0;
    g_dst_spawned = g_dst_full = 0;
    /* the render side: every slot's buffers, textures and arrays (...), the compartments */
    for (uint32_t ci = 0; ci < g_ncpt; ci++) {
        cpt_gpu_free(ci);
        if (g_cpt[ci].cpt || g_cpt[ci].meshes) eagl_cpt_free(&g_cpt[ci]);
    }
    for (uint32_t ci = 0; g_shcpt && ci < g_ncpt; ci++) eagl_shadow_cpt_free(&g_shcpt[ci]);
    for (uint32_t i = 0; i < g_ntex; i++)
        if (g_tex[i].tex) tex_delete(g_tex[i].tex);
    free(g_tex);
    g_tex = NULL;
    g_ntex = g_texcap = 0;
    for (uint32_t ci = 0; g_ctex && ci < g_ncpt; ci++) free(g_ctex[ci]);
    free(g_ctex);
    free(g_nctex);
    free(g_cctex);
    g_ctex = NULL;
    g_nctex = g_cctex = NULL;
    free(g_cpt);
    g_cpt = NULL;
    g_ncpt = 0;
    free(g_meshtex);
    free(g_meshlm);
    free(g_meshenv);
    free(g_mesh2nd);
    free(g_meshkind);
    free(g_meshfast);
    g_meshtex = g_meshlm = g_meshenv = g_mesh2nd = NULL;
    g_meshkind = g_meshfast = NULL;
    free(g_gpu);
    g_gpu = NULL;
    free(g_cldata);
    free(g_mlidx);
    free(g_grpmesh);
    free(g_grpn);
    free(g_grpno);
    g_cldata = NULL;
    g_mlidx = NULL;
    g_grpmesh = NULL;
    g_grpn = g_grpno = NULL;
    free(g_shcpt);
    g_shcpt = NULL;
    for (uint32_t c = 0; g_ccdb && c < g_nchunk; c++) eagl_cdb_free(&g_ccdb[c]);
    free(g_cdraw);
    free(g_ccdb);
    g_cdraw = NULL;
    g_ccdb = NULL;
    free(g_cvis);
    g_cvis = NULL;
    if (g_cen)
        for (uint32_t c = 0; c < g_nchunk + 3; c++) free(g_cen[c]);
    free(g_cen);
    g_cen = NULL;
    for (uint32_t i = 0; i < g_nlvpack; i++) free((void *)g_lvpack[i]);
    free(g_lvpack);
    free(g_lvpack_size);
    g_lvpack = NULL;
    g_lvpack_size = NULL;
    g_nlvpack = 0;
    viv_close(&g_cv);
    memset(&g_cv, 0, sizeof g_cv);
    /* the collision and the physics world (...) */
    hk_world_free(); /* the physics world */
    coll_free(&g_coll);
    eagl_cdb_free(&g_shared_cdb);
    memset(&g_shared_cdb, 0, sizeof g_shared_cdb);
    /* the level's tables: the navigation, the locomotion, the property data, the text, the HUD */
    eagl_nav_free(&g_nav);
    eagl_loco_free(&g_loco);
    bpd_free(&g_bpd);
    eagl_text_free();
    eagl_hud_free();
    eagl_stats_level_free();
    eagl_ui_level_free();    /* the level's movie (the runtime stays) */
    memset(g_pause_swf, 0, sizeof g_pause_swf);
    memset(g_shell_swf, 0, sizeof g_shell_swf);
    g_ui_ok = g_fe_ok = 0;
    memset(&g_unlocks, 0, sizeof g_unlocks); /* the level's unlock objects (fe_unlocks) */
    memset(g_ck_path, 0, sizeof g_ck_path);
    for (int i = 0; i < g_hud_ntex; i++) tex_delete(g_hud_tex[i]);
    g_hud_ntex = 0;
    /* the debug menu: its switches stay (god mode, infinite ammo / eye powers, no AI, the memory overlay, 60 FPS
     * Mode); the rest is the level's */
    {
        int god = g_dbg.god, ammo = g_dbg.ammo, eye = g_dbg.eye, noai = g_dbg.noai, mem = g_dbg.mem,
            fps60 = g_dbg.fps60;
        memset(&g_dbg, 0, sizeof g_dbg);
        g_dbg.god = god;
        g_dbg.ammo = ammo;
        g_dbg.eye = eye;
        g_dbg.noai = noai;
        g_dbg.mem = mem;
        g_dbg.fps60 = fps60;
        if (dbg_menu_active()) dbg_menu_close();
    }
    eagl_objects_level_free(); /* the material UV animations */
    eagl_gear_level_free();
    eagl_script_level_free();
    snd_veh_level_free();
    snd_speech_level_free();
    main_level_state_reset();
    mem_log("level unload: done");
}

/* the stats screen (game-flow state 3; single player): its variables (the state's block
 * carries the tracker added to the level start, the unlocks its total earns, the profile's cumulative stats), then the
 * level's PauseMenu movie in UI state 3 until it unloads (cleared; exit state 9 "unloadStats") */
static void stats_screen(void) {
    /* on opening (game-flow state 3, its +0x98 not yet 3 / 4 / 5), before anything else: every SndLib sound
     * stopped, the music stopped (music off, last event -1), every sound
     * held. The level music resumed after the outro movie (play_movie's release) used to play
     * on under the screen. unloadStats (exit state 9) releases nothing: the next movie's hold / release
     * or the next level's sound load (snd_level_load) does. */
    snd_stop_all();
    snd_music_stop();
    snd_pause_all(1);
    int fav = eagl_eye_favorite(eagl_stats_fav_activation());
    eagl_stats_describe(stats_log_line);
    int total = eagl_stats_screen(g_ck.st + CK_STATS, g_st_start, g_prof.b + PRF_STATS, fav);
    LOG("stats screen: total %d, favourite eye power %d\n", total, fav);
    /* profile updates (and, GERA: memory only until the save) before the movie,
     * whose save screen (pgGamSv: saveProfile) writes them */
    profile_level_end(1);
    if (!g_ui_ok || eagl_ui_open_stats(g_pause_swf, 0)) {
        LOG("stats screen: no PauseMenu movie, skipped\n");
        return;
    }
    FramePacer fp;
    fp_init(&fp, 2);
    uint32_t prev = ui_bits(&(SceCtrlData){ 0 });
    for (int frame = 0; eagl_ui_active(); frame++) {
        float step = fp_begin_frame(&fp), dt = step / 59.94f;
        SceCtrlData pad;
        sceCtrlPeekBufferPositive(0, &pad, 1);
        uint32_t now = ui_bits(&pad);
        ui_input(now, prev);
        prev = now;
        eagl_ui_frame(dt);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, W, H);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        ui_draw();
        {
            float lp[3] = { 0, 0, 0 }, lf[3] = { 0, 1, 0 }, lr[3] = { 1, 0, 0 };
            snd_update(lp, lf, lr, dt);
        }
        fp_present(&fp);
#ifdef GERA_HOST
        if (frame >= 30) {
            eagl_ui_level_free();
            break;
        } /* (the host's level cycle: nobody presses a button) */
#endif
        (void)frame;
    }
    LOG("stats screen: closed (exit state %d)\n", g_ui_exit);
    g_ui_exit = -1;
    if (g_ui_dirty) {
        g_ui_dirty = 0;
        profile_save();
    }
}

/* the front end's loop (1_99): the Shell's movie over a black screen (1_99 has no scenery: an empty art .cpt), its
 * keys, sounds and music; at the first boot UI state 1 ("boot": legal screens, intro movies, press start),
 * otherwise 0 (the main menu) */
static void fe_main(int boot) {
    int m, l;
    level_ids(&m, &l);
    { /* the level's .bpd (the AptObjects, the unlock objects) */
        Viv lv;
        if (viv_open(&lv, LEVEL)) {
            LOG("cannot open %s\n", LEVEL);
            return;
        }
        const VivEntry *e = viv_find(&lv, "levelfile.lfc");
        uint8_t *lfc = e ? viv_read(&lv, e) : NULL;
        const char *pd = lfc ? lfc_class_string(lfc, e->size, "PROPERTYDATA", 0) : NULL;
        const VivEntry *pe = pd ? viv_find(&lv, pd) : NULL;
        uint8_t *pf = pe ? viv_read(&lv, pe) : NULL;
        if (!pf || bpd_load(&g_bpd, pf, pe->size)) LOG("property data %s: failed\n", pd ? pd : "(none)");
        free(lfc);
        viv_close(&lv);
    }
    ld_progress(0.3f); /* (the loading screen's files, 0 .. 0.6) */
    eagl_text_load(DATA_ROOT "DATA/SHARED/LANG/Eng/", "eng", m, l, hud_log);
    ld_progress(0.4f);
    if (snd_level_load(SOUNDDIR, 1)) LOG("audio: no %saudio.ubr\n", SOUNDDIR);
    ld_progress(0.6f);
    stats_level();
    ld_progress(0.8f);
    ui_level();
    ld_end();
    if (!g_fe_ok || eagl_ui_open_shell(g_shell_swf, boot)) {
        LOG("front end: no Shell (AptObject) to run\n");
        return;
    }
    LOG("front end: %s, UI state %d\n", g_shell_swf, boot);
    FramePacer fp;
    fp_init(&fp, 2);
    uint32_t prev = ui_bits(&(SceCtrlData){ 0 });
    for (int frame = 0;; frame++) {
        float step = fp_begin_frame(&fp), dt = step / 59.94f;
        if (g_pace_reset) {
            g_pace_reset = 0;
            fp_init(&fp, 2);
        }
        SceCtrlData pad;
        sceCtrlPeekBufferPositive(0, &pad, 1);
        uint32_t now = ui_bits(&pad);
        if (dbg_menu_active())
            dbg_menu_input(dbg_keys(&pad), dt); /* (the debug menu has the pad while it is up) */
        else
            ui_input(now, prev);
        prev = now;
        eagl_ui_frame(dt);
        /* unloadScreen: the original holds the state for a 125-tick music
         * fade, then */
        if (!eagl_ui_active()) {
            int ex = g_ui_exit;
            g_ui_exit = -1;
            LOG("front end: the Shell is gone, exit state %d (next level %d_%d)\n", ex, g_next_m, g_next_l);
            if (g_ui_dirty) {
                g_ui_dirty = 0;
                profile_save();
            }
            snd_music_fade(0.0f, 2083); /* (125 v-blanks) */
            for (int k = 0; k < 125; k += 2) {
                glClearColor(0, 0, 0, 1);
                glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
                vglSwapBuffers(GL_FALSE);
                float lp[3] = { 0, 0, 0 }, lf[3] = { 0, 1, 0 }, lr[3] = { 1, 0, 0 };
                snd_update(lp, lf, lr, 2.0f / 59.94f);
            }
            if (ex == UI_EXIT_LOADLEVEL && g_next_m > 0) {
                /* case 4: the level-start stats are the profile's (+0xc8) for the level after the highest
                 * (or 1_11's record), else cleared */
                int rec = eagl_profile_record(&g_prof, g_next_m, g_next_l);
                if (rec == eagl_profile_highest(&g_prof) + 1 || rec == eagl_profile_record(&g_prof, 1, 11))
                    memcpy(g_st_start, g_prof.b + PRF_LVSTATS, EAGL_STATS_BLOCK);
                else
                    eagl_stats_block_clear(g_st_start);
                level_switch(g_next_m, g_next_l, 0);
                return;
            }
            if (ex == UI_EXIT_RESTART) {
                level_switch(m, l, 1);
                return;
            }
            LOG("front end: exit state %d has nothing to run in GERA, the Shell again\n", ex);
            if (eagl_ui_open_shell(g_shell_swf, 0)) return;
            continue;
        }
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, W, H);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        ui_draw();
        if (!dbg_shot_frame()) {
            dbg_menu_draw();
            mem_overlay_draw();
        } /* (a screenshot from it leaves them out) */
        {
            float lp[3] = { 0, 0, 0 }, lf[3] = { 0, 1, 0 }, lr[3] = { 1, 0, 0 };
            snd_update(lp, lf, lr, dt);
        }
        if (g_shot_req) {
            g_shot_req = 0;
            screenshot();
        }
        fp.common_dialog = g_ime.on; /* (the system keyboard drawn over the frame) */
        fp_present(&fp);
        /* the debug menu's Jump to Level from the front end: the switch is
         * the session loop's (main), as from gameplay (the loop's end) */
        if (g_sw.req) {
            LOG("front end: the debug menu's level switch to %s\n", g_sw.lv);
            return;
        }
#ifdef GERA_HOST
        if (frame + 1 >= host_frames()) { /* (the host's level cycle: the front end's loadLevel) */
            const char *n = getenv("HOST_FE_NEXT");
            int nm = 1, nl = 3;
            if (n) sscanf(n, "%d_%d", &nm, &nl);
            LOG("host: the front end loads %d_%d after %d frames\n", nm, nl, frame + 1);
            level_switch(nm, nl, 0);
            return;
        }
#endif
    }
}

/* ---------------------------------------------------------------- the start-up and the level sessions
 * The original runs every level inside one: the process's start-up once (the
 * sound, the renderer, the controllers, the random generator's seed), then per level its loading screen, its load,
 * the attempts loop (a failure restarts in place), and after a victory the switch: next level, its
 * loading screen (the sounds stopped, the HUD's state), (the next level made
 * the current one) and the teardown (every level-made subsystem freed), then the next level from the top.
 * SCoreGameSettings (the game state with the carry-over and the level-start stats, the profiles, the settings) and
 * the start-up's state survive. GERA does the same: startup once, then session_run per level and level_unload
 * between them. */
static int g_session; /* the sessions run so far */
/* the next level's loading screen is up (put there by the switch) */
static int g_ld_up;
static void game_main(void);
static void level_unload(void);
/* GERA sets no clock: the CPU / GPU clocks are the player's (their own plugins); the start logs the clocks found. */
/* ---------------------------------------------------------------- GERA: the shader cache
 * vitaGL compiles every program's GLSL pair at each boot (~0.7 s a pair, ~45 s in all). GERA's vitaGL
 * (tools/vitagl-shadercache.patch) keeps each compiled pair on the card, keyed by both sources and the compiler's
 * settings, in one file, ux0:data/GERA/shadercache.bin, whose checksums are seeded with the vitaGL library's own id
 * (GERA_VGL_ID: a rebuilt library's pairs never check out, so they compile again), so any change to a shader's text
 * compiles that pair again and nothing else is ever reused. A file is only taken whole (size and XXH64 checked); a bad
 * or missing one is compiled again. Pairs compiled since the file was made wait as single files in a work folder
 * (ux0:data/GERA/shadercache/), gathered into the file at a quiet moment (sc_pack), after which the folder goes. While
 * pairs compile, a screen of the front end's look says so (bootscr.c), drawn and presented by the loading screen's
 * thread with its progress bar. */
#if defined(GERA_SHADER_CACHE) && !defined(GERA_HOST)
#include "ui/bootscr.h"
#include <psp2/io/dirent.h>
#include <psp2/io/stat.h>
#include <psp2/io/fcntl.h>
/* (the patch: 0 a pair from the cache, 1 a pair to compile, 2 compiled, 3 none to do) */
extern void (*vgl_shader_cache_cb)(int event);
extern void (*vgl_boot_mark)(const char *step); /* (the patch: vitaGL's start-up steps) */
/* (the patch: pairs compiled since into the pack, with the note (the start-up's program count); 0 none, -1 failed) */
extern int vglShaderCachePack(uint32_t note);
extern uint32_t vglShaderCacheNote(void);   /* (the pack's note; 0: no pack) */
extern uint64_t vgl_shader_cache_seed;      /* (every cache file's XXH64 seed: this vitaGL build's id) */
#define SC_PATH DATA_ROOT "shadercache"     /* the work folder; the cache itself is SC_PATH ".bin" */
static struct {
    int done, cached, compiled, expected, ended;
    uint64_t t0, tc, first_ms;
} g_sc;
static void sc_rmtree(const char *dir, int depth);
static void sc_pack(const char *when) { /* (a quiet moment: nothing is written unless something compiled) */
    uint64_t t0 = sceKernelGetProcessTimeWide();
    int n = vglShaderCachePack((uint32_t)g_sc.expected);
    if (n)
        LOG("shader cache: %s: %s (%.0f ms)\n", when,
            n > 0 ? "new pairs packed" : "packing FAILED (the single files stay)",
            (sceKernelGetProcessTimeWide() - t0) / 1000.0);
    if (n > 0) LOG("shader cache: %d pairs added to " SC_PATH ".bin\n", n);
    /* every pair is in the pack: the work folder goes (with anything a cut-off write or another vitaGL build left there,
     * and the folders of the cache's earlier layout, shadercache/<id>/) */
    if (n >= 0) sc_rmtree(SC_PATH, 0);
}
static void sc_boot_mark(const char *step) {
    LOG("[t %.2f s] vitaGL: %s\n", sceKernelGetProcessTimeWide() / 1e6, step);
}
/* the screen, drawn with GL by the main thread between two programs (make_program's ld_tick: never inside vitaGL's
 * link), with the front end's own Apt program (the first program compiled, apt_prog_init) and apt_tris, as the menus
 * draw: the layout's batches with the UI images as textures, the text as one overlay texture, the bar in the pill */
static struct {
    int built, failed, frames;
    GLuint tex[32], text, bar, white;
    float barr[4];
    float build_ms;
} g_scr;
static void sc_screen_build(void) {
    uint64_t t0 = sceKernelGetProcessTimeWide();
    const BsBatch *b;
    const BsTexName *tn;
    const float (*xyuv)[4];
    const unsigned char (*rgba)[4];
    int nb, nt, pill;
    bootscr_layout(&b, &nb, &tn, &nt, &xyuv, &rgba, &pill);
    for (int i = 1; i < nt && i < 32; i++) {
        ShpxImage im;
        if (!apt_ui_image(tn[i].big, tn[i].name, &im)) {
            g_scr.tex[i] = (GLuint)ui_tex_image(NULL, &im);
            shpx_free(&im);
        }
    }
    static const uint8_t white[4] = { 255, 255, 255, 255 };
    glGenTextures(1, &g_scr.white);
    glBindTexture(GL_TEXTURE_2D, g_scr.white);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white);
    static const char *const body[] = { "Compiling the game's shaders for your PS Vita",
                                        "and saving them to the memory card.",
                                        "This happens on the first start and after an", "update that changes them." };
    BsText t = { "PREPARING SHADERS", "One moment, please", body, 4 };
    uint8_t *ov = malloc((size_t)BS_W * BS_H * 4);
    if (ov) {
        bootscr_text(ov, g_ui_ttf, &t);
        glGenTextures(1, &g_scr.text);
        glBindTexture(GL_TEXTURE_2D, g_scr.text);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, BS_W, BS_H, 0, GL_RGBA, GL_UNSIGNED_BYTE, ov);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        free(ov);
    }
    g_scr.bar = ld_tex("loadbar.xsh");
    bootscr_bar_rect(g_scr.barr);
    g_scr.built = 1;
    g_scr.build_ms = (float)(sceKernelGetProcessTimeWide() - t0) / 1000.0f;
}
/* a white quad, u 0 .. u1, v 0 .. 1 */
static void sc_quad(GLuint tex, float x0, float y0, float x1, float y1, float u1) {
    float v[6][4] = { { x0, y0, 0, 0 }, { x1, y0, u1, 0 }, { x1, y1, u1, 1 },
                      { x0, y0, 0, 0 }, { x1, y1, u1, 1 }, { x0, y1, 0, 1 } };
    uint8_t c[6][4];
    memset(c, 255, sizeof c);
    AptBatch q = { (int)tex, 6, &v[0][0], &c[0][0], { 0, 0, 0, 0 } };
    apt_tris(&q, 1);
}
static void sc_frame(void) { /* (make_program's ld_tick, outside the link) */
    if (!g_sc.tc || g_sc.ended || g_scr.failed || !g_apt_prog.p) return;
    if (!g_scr.built) sc_screen_build();
    const BsBatch *b;
    const BsTexName *tn;
    const float (*xyuv)[4];
    const unsigned char (*rgba)[4];
    int nb, nt, pill;
    bootscr_layout(&b, &nb, &tn, &nt, &xyuv, &rgba, &pill);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, W, H);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    for (int i = 0; i < nb; i++) { /* (one batch at a time: an image not found leaves its batch out) */
        GLuint tx = b[i].tex ? (b[i].tex < 32 ? g_scr.tex[b[i].tex] : 0) : g_scr.white;
        if (!tx) continue;
        AptBatch q = { (int)tx, b[i].nv, &xyuv[b[i].first][0], &rgba[b[i].first][0], { 0, 0, 0, 0 } };
        apt_tris(&q, 1);
    }
    if (g_scr.text) sc_quad(g_scr.text, 0, 0, BS_W, BS_H, 1.0f);
    float p = (float)g_sc.done / (float)g_sc.expected;
    if (p > 0.98f) p = 0.98f;
    if (g_scr.bar && p > 0)
        sc_quad(g_scr.bar, g_scr.barr[0], g_scr.barr[1], g_scr.barr[0] + (g_scr.barr[2] - g_scr.barr[0]) * p,
                g_scr.barr[3], p);
    vglSwapBuffers(GL_FALSE);
    g_scr.frames++;
}
static void sc_event(int e) {
    if (g_sc.ended) return;
    /* (the screen from the next ld_tick) */
    if (e == 1) {
        if (!g_sc.tc) {
            g_sc.tc = sceKernelGetProcessTimeWide();
            uint32_t n = vglShaderCacheNote(); /* (the last boot's count, kept in the pack: the bar's full length) */
            if (n > 0 && n < 1000) g_sc.expected = (int)n;
        }
        return;
    }
    if (e == 0) g_sc.cached++;
    /* (the first one includes starting the compiler: vitaGL loads it on demand) */
    else if (e == 2) {
        if (!g_sc.compiled) {
            g_sc.first_ms = (sceKernelGetProcessTimeWide() - g_sc.tc) / 1000;
            LOG("shader cache: the first pair compiled in %u ms (with the compiler's start)\n",
                (unsigned)g_sc.first_ms);
        }
        g_sc.compiled++;
    }
    g_sc.done++;
}
#if defined(GERA_LOG) && defined(GERA_RENDER_THREAD)
/* (logging builds) each start-up program's state as vitaGL holds it after the link, hashed: the attribute table and,
 * per stage, its matrix uniforms (as a set: a cached shader rebuilds that list in reverse) and its GXP program
 * (glGetProgramBinary's layout: u32 attributes used, 16 x 8-byte SceGxmVertexAttribute, then per stage u32 size, u32
 * matrices, their indices, the GXP). A boot that compiled and one that read the cache must log the same list. */
extern void (*rq_link_cb)(GLuint p);
static void sc_digest(GLuint p) {
    if (g_sc.ended) return;
    GLint len = 0;
    glGetProgramiv(p, GL_PROGRAM_BINARY_LENGTH, &len);
    uint8_t *b = len > 0 ? malloc((size_t)len) : NULL;
    if (!b) return;
    GLsizei n = 0;
    GLenum fmt = 0;
    glGetProgramBinary(p, len, &n, &fmt, b);
    uint32_t h = 2166136261u;
#define SCH(ptr, cnt)                                                                                                  \
    do {                                                                                                               \
        const uint8_t *q_ = (const uint8_t *)(ptr);                                                                    \
        for (size_t i_ = 0; i_ < (size_t)(cnt); i_++) h = (h ^ q_[i_]) * 16777619u;                                    \
    } while (0)
    size_t o = 4 + 16 * 8;
    SCH(b, o < (size_t)n ? o : (size_t)n);
    int nm[2] = { -1, -1 };
    for (int st = 0; st < 2 && o + 8 <= (size_t)n; st++) {
        uint32_t sz, m;
        memcpy(&sz, b + o, 4);
        memcpy(&m, b + o + 4, 4);
        if (o + 4 + sz > (size_t)n || 4 + (size_t)m * 4 > sz) break;
        uint32_t *ix = (uint32_t *)malloc((size_t)m * 4 + 4);
        if (!ix) break;
        memcpy(ix, b + o + 8, (size_t)m * 4);
        for (uint32_t i = 1; i < m; i++)
            for (uint32_t j = i; j > 0 && ix[j - 1] > ix[j]; j--) {
                uint32_t t = ix[j];
                ix[j] = ix[j - 1];
                ix[j - 1] = t;
            }
        SCH(&m, 4);
        SCH(ix, (size_t)m * 4);
        free(ix);
        SCH(b + o + 8 + (size_t)m * 4, sz - 4 - (size_t)m * 4);
        nm[st] = (int)m;
        o += 4 + sz;
    }
#undef SCH
    free(b);
    LOG("SCDIGEST %d %08x (%d bytes, matrices %d / %d)\n", g_sc.done, (unsigned)h, (int)n, nm[0], nm[1]);
}
#endif
static void sc_init(void) { /* before vglInit: vitaGL reads the path there */
    vglSetShaderCachePath(SC_PATH);
    uint64_t seed = 0; /* GERA_VGL_ID: the first 12 hex digits of the library's MD5 */
    for (const char *c = GERA_VGL_ID; *c; c++)
        seed = seed << 4 | (uint64_t)(*c <= '9' ? *c - '0' : (*c | 0x20) - 'a' + 10);
    vgl_shader_cache_seed = seed;
    g_sc.expected = 80; /* (the last boot's count once known: the pack's note, read at the first pair to compile) */
    g_sc.t0 = sceKernelGetProcessTimeWide();
    vgl_shader_cache_cb = sc_event;
    vgl_boot_mark = sc_boot_mark;
#if defined(GERA_LOG) && defined(GERA_RENDER_THREAD)
    rq_link_cb = sc_digest;
#endif
}
/* the cache's work folder, once its pairs are packed: its files and folders */
static void sc_rmtree(const char *dir, int depth) {
    SceUID d = sceIoDopen(dir);
    if (d < 0) return;
    SceIoDirent e;
    char p[256];
    while (memset(&e, 0, sizeof e), sceIoDread(d, &e) > 0) {
        if (!strcmp(e.d_name, ".") || !strcmp(e.d_name, "..")) continue;
        if (snprintf(p, sizeof p, "%s/%s", dir, e.d_name) >= (int)sizeof p) continue; /* (never a truncated path) */
        if (SCE_S_ISDIR(e.d_stat.st_mode)) {
            if (depth < 3) sc_rmtree(p, depth + 1);
        } else
            sceIoRemove(p);
    }
    sceIoDclose(d);
    sceIoRmdir(dir);
}
static void sc_end(void) { /* the start-up's programs are all linked */
    g_sc.ended = 1;
    if (g_scr.built) { /* the screen's textures go (the loading screen's GL frame follows) */
        for (int i = 0; i < 32; i++)
            if (g_scr.tex[i]) tex_delete(g_scr.tex[i]);
        GLuint t[3] = { g_scr.text, g_scr.bar, g_scr.white };
        for (int i = 0; i < 3; i++)
            if (t[i]) tex_delete(t[i]);
        LOG("shader cache: the caching screen: %d frames, its textures and text set up in %.0f ms\n", g_scr.frames,
            g_scr.build_ms);
        memset(&g_scr, 0, sizeof g_scr);
    }
    if (g_sc.done > 0) g_sc.expected = g_sc.done; /* (the pack's note: rewritten only if the count changed) */
    sc_pack("after the start-up programs");
    LOG("shader cache (%s): %d programs, %d from the cache, %d compiled; %.2f s since vitaGL's start%s\n", SC_PATH ".bin",
        g_sc.done, g_sc.cached, g_sc.compiled, (sceKernelGetProcessTimeWide() - g_sc.t0) / 1e6,
        g_sc.tc ? "" : " (nothing compiled)");
}
#else
static void sc_init(void) {}
static void sc_end(void) {}
static void sc_frame(void) {}
static void sc_pack(const char *when) {
    (void)when;
}
#endif

static void startup(void) {
    if (snd_init()) LOG("audio: no output port\n");
    /* (not TLOG: its memory line reads vitaGL, not up yet) */
    LOG("[t %.2f s] audio up\n", sceKernelGetProcessTimeWide() / 1e6);
#ifndef GERA_HOST
    /* srand once per process (the host keeps
     * seed 1: its runs repeat) */
    eagl_crt_srand(sceKernelGetProcessTimeLow());
#endif
    LOG("clocks: CPU %d MHz, bus %d, GPU %d, GPU crossbar %d (set by the system or the user's plugins)\n",
        scePowerGetArmClockFrequency(), scePowerGetBusClockFrequency(), scePowerGetGpuClockFrequency(),
        scePowerGetGpuXbarClockFrequency());
    /* the argument is vitaGL's immediate-mode (glBegin / glVertex / glRect) vertex pool, which GERA never uses: at
     * every scene start vitaGL reserves it from the frame's slice of the 32 MB circular data pool (10.9 MB with three
     * display buffers). 16 MB here overran the slice every frame, so each frame fell back to a fresh 16 MB allocation
     * that the garbage collector freed a few frames later: stalls, and a hang when no 16 MB block was free (vitaGL's
     * allocator then sleeps in its retry loop). 0: none reserved (scene_reset skips it). vglInitWithCustomThreshold
     * with vglInit's own values (960x544, 16 MB RAM threshold, CDRAM / phycont 0, CDLG; from libvitaGL.a's
     * vglInit), except the MSAA mode: vglInit uses 4x; GERA ships with 2x. */
    sc_init(); /* the shader cache's folder: before vglInit */
    LOG("[t %.2f s] before vitaGL\n", sceKernelGetProcessTimeWide() / 1e6);
    vglInitWithCustomThreshold(0, 960, 544, 0x1000000, 0, 0, 0x8c6000, SCE_GXM_MULTISAMPLE_2X);
    TLOG("vitaGL up (splash starts)");
    /* (dynamic resolution's GPU frame timer: vitaGL's scene hook, drs.h) */
    drs_timer_init();
    gfx_load(); /* (Profile Options -> Vita Options, vita.cfg) */
#if defined(GERA_SHADER_CACHE) && !defined(GERA_HOST)
    /* (GERA's vitaGL has no boot splash, so its first frames are GERA's: black until the caching screen or the loading
     * screen) */
    for (int i = 0; i < 2; i++) {
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        vglSwapBuffers(GL_FALSE);
    }
#endif
#ifdef GERA_RENDER_THREAD
    /* the render thread; the queue stays in direct mode until play's first frame */
    if (rq_init())
        LOG("render thread: not started (GL on the main thread)\n");
    else {
        LOG("render thread: core %d, priority 0x%x\n", GERA_RT_CORE, GERA_RT_PRIO);
        prof_watch("gera_rt", rq_thread_uid());
    }
#ifdef GERA_HOST
    if (getenv("HOST_RT") && !atoi(getenv("HOST_RT"))) {
        rq_set_enabled(0);
        LOG("host: render thread off (HOST_RT=0)\n");
    }
#endif
#endif
    movie_init(DATA_ROOT, movie_log);
    movie_set_overlay(mem_overlay_draw); /* (the memory overlay over the movies too) */
    profile_boot();                      /* the player profile (eagl_profile.h), before the level's load */
    LOG("[t %.2f s] profile read\n", sceKernelGetProcessTimeWide() / 1e6);
    ui_startup(); /* the UI runtime and the debug menu (once) */
    LOG("[t %.2f s] UI runtime up\n", sceKernelGetProcessTimeWide() / 1e6);
    (void)cfg_text(); /* game.cfg (the levels' info): read once */
    apt_prog_init();
    LOG("[t %.2f s] the first program (the Apt program) linked\n", sceKernelGetProcessTimeWide() / 1e6);
    /* the level's programs (once: GERA's renderer keeps them as the original's device keeps its shaders) */
    LOG("creating shader programs before loading the level\n");
    /* (the first program of each family settles its fragment source for the rest: make_program_f16) */
    g_plain = make_program_f16(VS_PLAIN, &FS_PLAIN, FS_PLAIN_F16);
    g_lmp = make_program_f16(VS_LM, &FS_LM, FS_LM_F16);
    g_lmhalf = make_program_f16(VS_LM, &FS_LM_HALF, FS_LM_HALF_F16);
    g_env = make_program_f16(VS_ENV, &FS_ENV, FS_ENV_F16);
    g_two = make_program_f16(VS_LM, &FS_TWO, FS_TWO_F16);
    g_twolm = make_program_f16(VS_TWOLM, &FS_TWOLM, FS_TWOLM_F16);
    LOG("shader: %d of 6 level fragment programs in half precision\n", g_nf16);
    g_fall1 = make_program(VS_FALL1, FS_PLAIN);
    g_fall2 = make_program(VS_FALL2, FS_TWO);
    /* the particles' program too: compiled lazily at the first particle draw it cost ~0.55 s inside the first game
     * frames (the level-start raise was skipped through) */
    g_part_prog = make_program(VS_PART, FS_PART);
    g_part_prog_ok = 1;
    g_part_nd = make_program(VS_PART, FS_PART_ND); /* (its no-discard twin, part_flush) */
    LOG("shader: particle program %u, no-discard twin %u\n", g_part_prog.p, g_part_nd.p);
    /* likewise the HUD's and the screen fade's: compiled lazily, they cost ~1 s on the first game frame (after the
     * level intro), during which the level-start RaiseRight ran out unseen */
    hud_gl_init();
    fade_gl_init();
    eye_overlay_gl_init();
    mblur_gl_init();
    haze_gl_init(); /* the heat haze's programs and targets, likewise */
    /* the glow filter's three programs and its targets, and the stencil water's program: compiled lazily, the four
     * cost > 1 s on the frame a compartment with water / glow first drew (1_10 HUB lift, c2 at f198) */
    glow_gl_init();
    water_gl_init();
    /* the shadows' programs and their eight targets (after the haze's quad) */
    shadows_gl_init();
    /* MRI vision's and the hack reticle's, likewise (~0.4-0.5 s each at first use) */
    eagl_chars_eye_gl_init();
    g_color = make_program(VS_PLAIN, FS_COLOR);
    g_glow = make_program(VS_PLAIN, FS_GLOW);
    g_rtex1 = make_program(VS_RTEX1, FS_RTEX1);
    g_rlm = make_program(VS_RLM, FS_RLM);
    g_rfall = make_program(VS_RFALL, FS_RFALL);
    g_lit[K_PLAIN] = make_program(VS_PLAIN_L, FS_PLAIN);
    g_lit[K_LM] = make_program(VS_LM_L, FS_LM);
    g_lit[K_ENV] = make_program(VS_ENV_L, FS_ENV);
    g_lit[K_TWO] = make_program(VS_LM_L, FS_TWO);
    g_lit[K_TWOLM] = make_program(VS_TWOLM_L, FS_TWOLM);
    g_lit[K_FALL1] = make_program(VS_FALL1_L, FS_PLAIN);
    g_lit[K_FALL2] = make_program(VS_FALL2_L, FS_TWO);
    g_olit[K_PLAIN] = make_program(VS_PLAIN_O, FS_PLAIN);
    g_olit[K_ENV] = make_program(VS_ENV_O, FS_ENV);
    g_olit[K_COLOR] = make_program(VS_PLAIN_O, FS_COLOR);
    g_olit[K_TWO] = make_program(VS_TWO_O, FS_TWO);
    /* the no-discard twins of the kinds mesh_fast handles */
    make_nd(&g_plain, VS_PLAIN, FS_PLAIN);
    make_nd(&g_lmp, VS_LM, FS_LM);
    make_nd(&g_lmhalf, VS_LM, FS_LM_HALF);
    make_nd(&g_env, VS_ENV, FS_ENV);
    make_nd(&g_two, VS_LM, FS_TWO);
    make_nd(&g_twolm, VS_TWOLM, FS_TWOLM);
    make_nd(&g_color, VS_PLAIN, FS_COLOR);
    make_nd(&g_lit[K_PLAIN], VS_PLAIN_L, FS_PLAIN);
    make_nd(&g_lit[K_LM], VS_LM_L, FS_LM);
    make_nd(&g_lit[K_ENV], VS_ENV_L, FS_ENV);
    make_nd(&g_lit[K_TWO], VS_LM_L, FS_TWO);
    make_nd(&g_lit[K_TWOLM], VS_TWOLM_L, FS_TWOLM);
    make_nd(&g_olit[K_PLAIN], VS_PLAIN_O, FS_PLAIN);
    make_nd(&g_olit[K_ENV], VS_ENV_O, FS_ENV);
    make_nd(&g_olit[K_COLOR], VS_PLAIN_O, FS_COLOR);
    make_nd(&g_olit[K_TWO], VS_TWO_O, FS_TWO);
    { /* the GPU-posed objects' env programs: FS_ENV as g_env / g_olit[K_ENV] got it (make_program_f16) */
        g_envw = make_program(VS_ENV_W, FS_ENV);
        int ok1 = g_prog_ok && g_envw.wld >= 0;
        g_olenvw = make_program(VS_ENV_OW, FS_ENV);
        int ok2 = g_prog_ok && g_olenvw.wld >= 0;
        g_envw_ok = ok1 && ok2;
        if (g_envw_ok) {
            make_nd(&g_envw, VS_ENV_W, FS_ENV);
            make_nd(&g_olenvw, VS_ENV_OW, FS_ENV);
        }
        LOG("shader: the GPU-posed objects' env programs %s\n",
            g_envw_ok ? "linked" : "FAILED: env meshes stay on the CPU path");
    }
    LOG("shader: %d no-discard twins\n", g_nndp);
    /* (dynamic resolution's scale: with the start-up's, so its first use
     * in play never waits for a compile) */
    rs_prog_init();
    sc_end(); /* (the shader cache's count; its screen ends) */
    TLOG("shaders compiled");
    { /* the 1 x 1 white texture (the untextured meshes' stage) */
        static const uint8_t white[4] = { 255, 255, 255, 255 };
        glGenTextures(1, &g_white);
        glBindTexture(GL_TEXTURE_2D, g_white);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white);
    }
#ifdef GERA_LOG
    { /* the watchdog: a frame that does not end within 3 s is logged with the step it is in */
        SceUID th =
            sceKernelCreateThread("gera_wd", wd_thread, 0x10000100, 0x4000, 0, SCE_KERNEL_CPU_MASK_USER_ALL, NULL);
        if (th >= 0 && sceKernelStartThread(th, 0, NULL) >= 0) prof_watch("watchdog", th);
    }
#endif
#ifdef GERA_STALL_LOG
    stall_start(&g_wd_where, &g_wd_frame);
#endif
}
/* one level: its loading screen (unless the switch put it up), its game state and checkpoint, then the front end's
 * loop or the level's own; both return once level_switch asked for the next session */
static void session_run(int fe_return) {
    rq_direct();
    int m, l;
    level_ids(&m, &l);
    LOG("session %d: level %s\n", g_session, g_level);
#ifdef GERA_STALL_LOG
    stall_session(g_level, g_session);
#endif
    if (!g_ld_up) ld_begin(m, l);
    g_ld_up = 0;
    ld_thread_start(m, l);
    /* the profile's options (the original: the volumes at each
     * attempt, the difficulty at the load; is the player
     * table's, not this) */
    profile_apply();
    g_ck_boot = 0;
    /* the level's game state (no save point) and, GERA, a checkpoint of this level on the card (eagl_ckpt.h)
     */
    {
        int m, l;
        level_ids(&m, &l);
        eagl_ckpt_clear(&g_ck, m, l);
        ck_path();
#ifdef GERA_FRESH_START
        /* (test builds) the app's first level starts from its beginning: the card's checkpoint is not read (nor
         * removed) */
        int r = g_session == 0 ? -1 : eagl_ckpt_file_read(&g_ck, g_ck_path, g_level);
#else
        int r = eagl_ckpt_file_read(&g_ck, g_ck_path, g_level);
#endif
        if (!r) {
            eagl_ckpt_take(&g_ck);
            g_ck_boot = eagl_ckpt_savepoint(&g_ck) != 0;
        }
        if (!g_ck_boot) eagl_ckpt_clear(&g_ck, m, l);
        LOG("checkpoint: %s %s%s\n", g_ck_path,
            r == 0    ? "found"
            : r == -1 ? "none"
            : r == -4 ? "of another level"
                      : "not taken",
            g_ck_boot ? ": the level continues at its save point" : "");
        if (g_ck_boot) LOG("checkpoint: save point %d\n", eagl_ckpt_savepoint(&g_ck));
    }
    /* a front-end level (level info +0x23c == 2): the Shell */
    if (m == 1 && l == 99) {
        fe_main(g_session == 0 && !fe_return);
        LOG("front end: ended\n");
        return;
    }
    game_main();
}
/* the main thread on core 0 alone. Unpinned it ran on core 1 for ~18 % of its time in 1_40's fights
 * (b67fa25's per-thread profile), where the mixer (priority 0x40, above the main thread's) preempts it; core 0 has no
 * other GERA thread outside the movies (whose presenter is on core 0: movie_begin frees the main thread for the movie,
 * movie_end restores this mask). The GERA threads created after this ask for their cores explicitly. */
static SceUID g_main_uid = -1;
static int g_main_pin = 1;
static void main_core_apply(void) {
#ifndef GERA_HOST
    if (g_main_uid < 0) return;
    int r = sceKernelChangeThreadCpuAffinityMask(g_main_uid, g_main_pin ? SCE_KERNEL_CPU_MASK_USER_0
                                                                        : SCE_KERNEL_CPU_MASK_USER_ALL);
    if (r < 0) LOG("main thread: the CPU mask could not be set (%#x)\n", (unsigned)r);
#endif
}
#ifdef GERA_PROF
static int main_core_probe_fn(SceSize a, void *p) {
    (void)a;
    (void)p;
    return 0;
}
static int g_main_probe_mask = -1, g_main_mask0 = -1; /* (prof.log's first line) */
#endif
static void main_core_init(void) {
#ifndef GERA_HOST
    g_main_uid = sceKernelGetThreadId();
    main_core_apply();
    SceKernelThreadInfo ti;
    memset(&ti, 0, sizeof ti);
    ti.size = sizeof ti;
    if (sceKernelGetThreadInfo(g_main_uid, &ti) >= 0)
        LOG("main thread: CPU mask %#x, priority %#x\n", (unsigned)ti.currentCpuAffinityMask,
            (unsigned)ti.currentPriority);
#ifdef GERA_PROF
    { /* (check) the mask a thread created now with mask 0 gets: the pin must not pass to it */
        SceUID th = sceKernelCreateThread("gera_maskprobe", (SceKernelThreadEntry)main_core_probe_fn, 0x10000100,
                                          0x1000, 0, 0, NULL);
        SceKernelThreadInfo pi;
        memset(&pi, 0, sizeof pi);
        pi.size = sizeof pi;
        if (th >= 0) {
            if (sceKernelGetThreadInfo(th, &pi) >= 0) g_main_probe_mask = pi.currentCpuAffinityMask;
            sceKernelDeleteThread(th);
        }
        g_main_mask0 = ti.currentCpuAffinityMask;
    }
#endif
#endif
}
int g_main_pin_now(void) {
    return g_main_pin;
}
void main_core_report(FILE *f) {
#ifdef GERA_PROF
    fprintf(
        f, "main thread: CPU mask %#x after the pin; a thread created after it with mask 0 got %#x (must not be %#x)\n",
        (unsigned)g_main_mask0, (unsigned)g_main_probe_mask, (unsigned)SCE_KERNEL_CPU_MASK_USER_0);
#else
    (void)f;
#endif
}
int main(int argc, char **argv) {
    uint64_t t_main = sceKernelGetProcessTimeWide(); /* (the boot's steps before vitaGL, below) */
    mkdir(DATA_ROOT, 0777);
#ifdef GERA_STALL_LOG
    stall_boot();
#endif
#ifdef GERA_LOG
    g_log = fopen(DATA_ROOT "gera.log", "w");
    log_start();
#ifndef GERA_PROF
    {
        extern void (*coll_ray_log)(const char *);
        coll_ray_log = ray_log_line;
    }
#endif
    eagl_squad_ray_why = squad_ray_why;
#endif
    int fe_return = 0;
    for (int i = 0; i < argc; i++) { /* (a development boot: -level m/m_l [-fe]) */
        if (!strcmp(argv[i], "-level") && i + 1 < argc)
            snprintf(g_level, sizeof g_level, "%s", argv[++i]);
        else if (!strcmp(argv[i], "-fe"))
            fe_return = 1;
    }
    LOG("GERA: level %s%s\n", g_level, fe_return ? " (back to the front end)" : "");
    LOG("[t %.2f s] main() entered (the system's load of the app before it); the log open %.0f ms later\n",
        t_main / 1e6, (sceKernelGetProcessTimeWide() - t_main) / 1000.0);
    (void)t_main;

    startup();
#ifdef GERA_HOST
    host_startup_done();
#endif
    main_core_init(); /* the main thread on core 0 */
    for (;; g_session++) {
#ifdef GERA_HOST
        if (g_session == 0) host_level_begin(g_level);
#endif
        memset(&g_sw, 0, sizeof g_sw);
        session_run(fe_return);
        if (!g_sw.req) break; /* (a loop that ended without a switch: the app ends) */
        /* the switch (after the attempts loop): the next level's loading screen at once, the sounds stopped,
         * the level torn down, then the next level from the top */
        char old[16];
        snprintf(old, sizeof old, "%s", g_level);
#ifdef GERA_HOST
        host_level_begin(g_sw.lv);
#endif
        {
            int nm = atoi(g_sw.lv);
            const char *us = strchr(g_sw.lv, '_');
            ld_begin(nm, us ? atoi(us + 1) : 0);
            ld_frame(1);
            g_ld_up = 1;
        }
        level_unload();
#ifdef GERA_HOST
        host_level_end(old, g_session + 1);
#endif
        g_carry_in = g_carry_out && !g_sw.fe; /* at the next play's begin: bit 26 */
        g_carry_out = 0;
        fe_return = g_sw.fe;
        /* (as snprintf: cut to fit) */
        {
            size_t n = strnlen(g_sw.lv, sizeof g_level - 1);
            memcpy(g_level, g_sw.lv, n);
            g_level[n] = 0;
        }
        LOG("level switch: now %s%s\n", g_level, g_carry_in ? " (with the carry-over)" : "");
    }
    LOG("exit\n");
#ifdef GERA_STALL_LOG
    stall_exit();
#endif
#ifdef GERA_LOG
    log_sync();
#endif
    if (g_log) fclose(g_log);
    sceKernelExitProcess(0);
    return 0;
}

/* a level's play (not the front end): its load, the attempts' loop (do .. while: failures restart in place),
 * until level_switch asks for the next session */
static void game_main(void) {
    lt_begin();
    int intro_with_load = !g_ck_boot && intro_begin(); /* (movie_load): the intro while the level loads */
    glClearColor(0x20 / 255.0f, 0x24 / 255.0f, 0x2c / 255.0f, 1);
    glEnable(GL_DEPTH_TEST);
    /* Culling, blending, alpha test and depth writes are per mesh (GeoPrimState). The engine's cull direction
     * is always its default (D3D CCW); with GERA's right-handed GL camera the level's front faces come out
     * clockwise on screen: 96-97% of the triangles kept this way have vertex normals facing the camera. */
    glFrontFace(GL_CW);
    glDepthFunc(GL_LEQUAL); /* the engine's default depth test (GeoPrimState constructor) */
    glCullFace(GL_BACK);

    lt_mark("intro movie set-up");
    eagl_water_init(&g_water);
    level_load();
    sc_pack("after the level's load"); /* (the characters' programs link during the load) */
    lt_mark("shader pack");
    stats_begin(); /* the stats tracker (after the load, before play) */
    TLOG("level loaded (splash ends at the first frame)");
    lt_report();
    intro_finish(); /* (a movie still playing plays to its end) */
    /* (100 %: "Finishing"; the intro movie or the first frame follows) */
    ld_end();
    /* the debug menu's gameplay items; its switches carried over */
    g_dbg.ingame = 1;
    dbg_apply();
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START); /* melee: a front touch */
    sceTouchSetSamplingState(SCE_TOUCH_PORT_BACK, SCE_TOUCH_SAMPLING_STATE_START);  /* the eye powers: a rear touch */

    /* The end of loading. vitaGL defers the GPU side of the level's uploads to the first scene: its first glClear
     * waits about a second. Do that here, behind the splash, so it is not counted as game time: the original's
     * loading ends with (step 1.0, v-blank counter reset) and its first game frame has a normal
     * step. The pacer below starts counting afterwards. */
    {
        uint64_t w0 = sceKernelGetProcessTimeWide();
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glFinish();
        LOG("GPU warm-up before the first frame: %.0f ms\n", (sceKernelGetProcessTimeWide() - w0) / 1000.0);
    }
    /* 30 fps pacing as on the Xbox; log pacing statistics every 2 seconds. */
    FramePacer fp;
    fp_init(&fp, 2);
    /* dynamic resolution: native at the level's start; its target made now while the option is on */
    drs_ctl_reset(&g_rs.ctl);
    rs_settle();
    rs_sync();
    float hz = 0;
    sceDisplayGetRefreshRate(&hz);
    LOG("frame pacing: display %.3f Hz, presenting every %d v-blanks\n", hz, fp.interval);

    /* Free-fly camera starts above the level centre; the diagnostic frames use the top-down view. */
    Cam cam = { (g_lmin[0] + g_lmax[0]) * 0.5f, (g_lmin[1] + g_lmax[1]) * 0.5f, g_lmax[2] + 5, 0, -20, 1, 0 };
    int walk = g_have_start; /* first-person play from the first frame */
    int level_started = 0;   /* GERA: the level-start draw is sent when first-person play begins */
    {                        /* the player's ladder / zip line (eagl_ladder.c) */
        EaglLadderHost lh = { NULL,           lad_flags, lad_set_flags, lad_fpv, lad_crouch,  lad_sound,
                              lad_sound_stop, lad_rearm, lad_step,      lad_log, lad_zoom_off };
        eagl_ladder_set_host(&lh);
        eagl_ladder_reset(&g_lad);
    }
    if (g_ck_boot) { /* after the load, then the sound */
        ck_start();
        int bank = (int)eagl_ckpt_u32(&g_ck, CK_BANK);
        if (bank >= 0) snd_bank_load(bank); /* (the level's audio load takes the saved bank) */
        ck_restore_stream();
        ck_sound();
        script_log_flush();
    }
    if (g_have_start) {
        player_spawn(&g_player, &g_coll, &g_tune, g_start_pos, g_start_yaw);
        LOG("player spawned at (%.3f %.3f %.3f) %s\n", g_player.pos[0], g_player.pos[1], g_player.pos[2],
            g_player.grounded ? "on the floor" : "NOT on a floor");
    }
    /* none at a save point; movie_load's played during the load */
    if (!g_ck_boot && !intro_with_load) level_intro();
    eagl_chars_player_spawn(g_start_obj); /* health and armour */
#ifdef THIRDPERSON_EXPERIMENT
    /* its avatar part */
    {
        const float sp[6] = AV_SPEEDS;
        eagl_chars_avatar_spawn(g_player.pos, g_player.yaw, sp);
    }
#endif
    /* also fades the view in from black: intro_movie_fade_togame_time (level +0x22c, 0.7 s if absent) x
     * 59.94 v-blanks, 15 when that is under 1 */
    {
        float d = cfg_secs("intro_movie_fade_togame_time", 0.7f) * 59.94f;
        fade_set(0xff000000u, 0, d < 1.0f ? 15.0f : d);
    }
    fp_init(&fp, 2); /* the pacing starts after the intro movie */
#ifdef GERA_PROF
    eagl_prof_mark = prof_mark;
    hk_prof_mark = prof_mark;
    eagl_prof_note = prof_note;
    prof_stall_init();
#endif

    uint32_t prev = 0;
    uint32_t ui_prev = 0; /* (the per-level input edges: the pause menu's, the touches) */
    int was_touch = 0;
    RearTouch rear = { .frame = -2 };
#ifdef GERA_LOG
    int cl_last = -2;
#endif
    for (int frame = 0;; frame++) {
#ifdef GERA_WD
        g_wd_frame = frame;
#endif
#ifdef GERA_STALL_LOG
        if (frame % 1800 == 1799) stall_mem("in play, every 1800 frames"); /* (~1 ms of mallinfo once a minute) */
#endif
        WD("frame start");
#ifdef GERA_PROF
        { /* the previous frame's pause-open costs, for the first 20 frames after an open */
            uint64_t now = sceKernelGetProcessTimeWide();
            if (g_uip_frames >= 0 && g_pf) {
                fprintf(
                    g_pf,
                    "PAUSEOPEN open %d frame +%d: wall %.1f ms; open call %.1f; reads %u (%u KB) %.1f; bitmap / atlas uploads %u %.1f; menu draw %.1f\n",
                    g_uip_opens, g_uip_frames, (now - g_uip_t0) / 1000.0, g_uip_open_us / 1000.0, (unsigned)g_uip_rd_n,
                    (unsigned)(g_uip_rd_b / 1024), g_uip_rd_us / 1000.0, (unsigned)g_uip_tx_n, g_uip_tx_us / 1000.0,
                    g_uip_draw_us / 1000.0);
                g_uip_rd_us = g_uip_tx_us = g_uip_open_us = g_uip_draw_us = 0;
                g_uip_rd_n = g_uip_rd_b = g_uip_tx_n = 0;
                if (++g_uip_frames > 20) {
                    g_uip_frames = -1;
                    fflush(g_pf);
                }
            }
            g_uip_t0 = now;
        }
#endif
#ifdef GERA_HOST
        /* (host: mode switches) */
        {
            static int tg = -1;
            if (tg < 0) tg = getenv("HOST_RT_TOGGLE") ? atoi(getenv("HOST_RT_TOGGLE")) : 0;
            if (tg > 0 && frame % tg == 0) rq_set_enabled(!rq_enabled());
        }
#endif
        /* (rq.h) this frame's GL through the render thread, if enabled */
        rq_frame_begin();
        gp_frame(frame); /* (GPU profile builds) this frame's scenes */
        g_frame = frame;
        if (g_pace_reset) {
            g_pace_reset = 0;
            fp_init(&fp, 2);
            rs_settle();
        } /* after a movie */
        /* (GERA) the debug menu's 60 FPS Mode: frames of 1 v-blank allowed (the original presents every second one) */
        fp.interval = g_dbg.fps60 ? 1 : 2;
        float step = fp_begin_frame(&fp); /* time step for this frame's update, in v-blanks */
#ifdef GERA_DRS_PROBE
        dp_frame(step, fp.late); /* (dynamic resolution's measurement line, once a second) */
#endif
        eagl_anim_short_steps = step < 2.0f; /* (the first event dispatch) */
        float dt = step / 59.94f;
        /* the world update's step (the v-blanks clamped to 6): the player node's update and physics
         * (keeps it at +0x248 for), the placed objects, the characters, the Havok steps. A long frame
         * (a stall) slows the world down instead of moving it further than its bodies are stepped */
        float wstep = step > 6.0f ? 6.0f : step, wdt = wstep / 59.94f;
        SceCtrlData pad;
        sceCtrlPeekBufferPositive(0, &pad, 1);
        uint32_t pressed = pad.buttons & ~prev;
        prev = pad.buttons;
        g_pad_pressed = pressed;
        /* Select: in gameplay the eye powers' activation (below); otherwise nothing. Screenshots come from the debug
         * menu's Take Screenshot only */
        g_dbg_live = !g_paused && dbg_menu_active();
        if (g_dbg_live) {
            dbg_menu_input(dbg_keys(&pad), dt);
            if (!dbg_menu_active()) LOG("debug menu: closed (gameplay) at f%d\n", frame);
            /* the player stands while it is up (as with the fly camera): no sticks, buttons or touches; Start does
             * not pause */
            pad.lx = pad.ly = pad.rx = pad.ry = 128;
            pad.buttons = 0;
            pressed = 0;
        }
        /* the pause menu while it is up (sub-state 2: the original skips the world update; the original runs the movie
         * its keys); once the movie is gone resumes the sounds has run the exit
         * state. The PS button leaves the app */
        uint32_t ui_now = ui_bits(&pad);
        int ui_closed = 0; /* (the Start that resumed is not a new pause) */
        if (g_paused) {
            /* (the debug menu has the pad while it is up) */
            if (dbg_menu_active())
                dbg_menu_input(dbg_keys(&pad), dt);
            else
                ui_input(ui_now, ui_prev);
            eagl_ui_frame(dt);
            if (!eagl_ui_active()) {
                g_paused = 0;
                ui_closed = 1;
                snd_pause_all(0);
                /* GERA: the options written when the menu closes */
                if (g_ui_dirty) {
                    g_ui_dirty = 0;
                    profile_save();
                }
                int ex = g_ui_exit;
                g_ui_exit = -1;
                if (ex == UI_EXIT_RESTART) {
                    g_restart_fresh = 1;
                    g_restart_req = 1;
                } /* Restart Level */
                /* Quit: setNextLevel 0, 1_99 */
                else if (ex == UI_EXIT_LOADLEVEL || ex == UI_EXIT_QUITLEVEL)
                    g_quit_req = 1;
                LOG("pause menu closed at f%d (exit state %d)\n", frame, ex);
            }
        }
        /* play begins: the weapons' raise telegram goes out before the player's first update */
        if (walk && !level_started) {
            level_started = 1;
            if (g_ck_boot) {
                EaglCkptCarry cc;
                ck_carry_get(&cc);
                eagl_chars_carry_restore(&cc);
                eagl_stats_restore(g_ck.st + CK_STATS);
            }
            else if (g_carry_in)
                eagl_chars_carry_restore_level(&g_carry, eagl_player_start(&g_bpd, 0));
            eagl_chars_level_start();
        }
        if (g_dbg.fly_init) { /* the debug menu's fly camera starts at the view */
            g_dbg.fly_init = 0;
            g_dbg.fly_p[0] = cam.x;
            g_dbg.fly_p[1] = cam.y;
            g_dbg.fly_p[2] = cam.z;
            g_dbg.fly_yaw = cam.yaw;
            g_dbg.fly_pitch = cam.pitch;
        }
        if (g_view == 0 && walk && !g_paused && (eagl_chars_player_flags() & 0x80000000u)) {
            /* the controller returns at once while the player's +0x240 bit 31 is set (an
             * AnimatedCameraMech's shot): no moves, looks or actions; Start still pauses */
            pad.lx = pad.ly = pad.rx = pad.ry = 128;
            pad.buttons &= SCE_CTRL_START | SCE_CTRL_SELECT;
            pressed &= SCE_CTRL_START | SCE_CTRL_SELECT;
        }
        if (g_view == 0 && walk && !g_paused && g_dbg.fly) {
            /* the debug menu's fly camera: the pad moves the camera; the player stands, the world goes on */
            dbg_fly_step(&pad, dt);
            pad.lx = pad.ly = pad.rx = pad.ry = 128;
            pad.buttons &= SCE_CTRL_START | SCE_CTRL_SELECT;
            pressed &= SCE_CTRL_START | SCE_CTRL_SELECT;
        }
        /* the blur's step before the world update (the frame's v-blanks unclamped); a
         * frame without the world update hides it */
        if (g_view == 0 && !g_paused)
            eagl_mblur_step(&g_mblur, step);
        else
            eagl_mblur_hide(&g_mblur);
        if (g_view == 0 && walk && !g_paused) {
            /* walking: left stick moves, right stick looks; R fires, triangle reloads (the PS2's button; Xbox Y) */
            /* the controller with GERA's sticks (a deliberate departure; the
             * original's per-axis dead zones 38 / 35 of 127, its look curve pow(d, 2.4) and diagonal boost
             * are replaced): each stick as its pad byte - 0x80 (up and right
             * positive), a radial dead zone, the configuration's stick per action (Precision 0xc
             * forward = left Y, 0xd strafe = left X, 0xe turn = right X, 0xf look = right Y; Classic 0xd = right X,
             * 0xe = left X), a gentler curve on the look, the move at most 1 long */
            int stick[4] = { pad.rx - 128, 127 - pad.ry, pad.lx - 128, 127 - pad.ly }; /* codes 0x10 .. 0x13 */
            float act[4];
            /* [0] 0xc forward, [1] 0xf look, [2] 0xe turn, [3] 0xd strafe */
            eagl_sticks_actions(&g_prof, stick, act);
            float my = act[0], mx = act[3], lx = act[2], ly = act[1];
            /* the profile's invert (+0x39): the original negates the look's up / down */
            if (g_prof.b[PRF_INVERT]) ly = 0.0f - ly;
            /* keeps them (+0x29c / +0x2a0) before the sensitivities */
            float look_raw[2] = { ly, lx };
            /* the look x ySensitivity, the turn x xSensitivity (the controller options' Y / X sliders); these
             * feed the turn-velocity curves below, so a slider scales both the rate and how fast the curve builds up */
            ly *= eagl_profile_f(&g_prof, PRF_YSENS);
            lx *= eagl_profile_f(&g_prof, PRF_XSENS);
            /* every step copies the options: isAutoAimOn -> player */
            eagl_chars_set_auto_aim(g_prof.b[PRF_AIMBITS] & 1);
            /* the controller (not with player bit 31, nor past this point with bit 12): while the tutorial
             * flag is set a crouched player is stood up, otherwise the crouch action
             * 0x11 (Xbox B: circle, on its press) toggles it */
            if (!(eagl_chars_player_flags() & 0x80001000u)) {
                /* the eye powers (before the crouch): actions 0x85..0x88 = the Xbox D-pad up / down / left /
                 * right (logical codes 0x200 / 0x100 / 0x400 / 0x800) select slots 0..3:
                 * the EM hack, the shield, the MRI, the magnetic field */
                float hp_now;
                eagl_chars_player_stats(&hp_now, NULL, NULL);
#ifdef GERA_LOG_EYE
                if (pressed & (SCE_CTRL_UP | SCE_CTRL_DOWN | SCE_CTRL_LEFT | SCE_CTRL_RIGHT))
                    LOG("eye input: d-pad %s (health %.1f)\n",
                        pressed & SCE_CTRL_UP     ? "up"
                        : pressed & SCE_CTRL_DOWN ? "down"
                        : pressed & SCE_CTRL_LEFT ? "left"
                                                  : "right",
                        hp_now);
#endif
                if (pressed & SCE_CTRL_UP) eagl_eye_select(0, hp_now);
                if (pressed & SCE_CTRL_DOWN) eagl_eye_select(1, hp_now);
                if (pressed & SCE_CTRL_LEFT) eagl_eye_select(2, hp_now);
                if (pressed & SCE_CTRL_RIGHT) eagl_eye_select(3, hp_now);
                int crouch = (pressed & SCE_CTRL_CIRCLE) != 0;
                if (g_tutorial ? g_player.crouched : crouch) {
                    int was = g_player.crouched;
                    player_crouch_toggle(&g_player, &g_coll, eagl_chars_player_flags());
                    LOG("player: crouch action f%d: %s -> %s\n", frame, was ? "crouched" : "standing",
                        g_player.crouched ? "crouched"
                        : was             ? "standing"
                                          : "standing (not allowed)");
                    if (was && g_player.crouched) LOG("player: no room to stand up\n");
                }
                eagl_chars_player_set_crouched(g_player.crouched);
            }
            /* the stick as the controller passes it to: its ladder and zip-line branches come
             * first and take the step (eagl_ladder.c; bits 11 / 4 return before them); then the look gate and the
             * clamps for this step and the physics' branch */
            float mx_raw = mx, my_raw = my;
            if (!(eagl_chars_player_flags() & 0x810u) &&
                eagl_ladder_move(&g_lad, &g_player, &g_tune, lad_prompt(), my, wstep)) {
                mx = 0;
                my = 0;
            }
            eagl_ladder_player_state(&g_lad, &g_player, lad_prompt());
            /* a two-handed right weapon scales the standing speeds (StrafeSpeedMod / ForwardSpeedMod) */
            if (!g_player.crouched) {
                float sm, fm;
                if (eagl_chars_player_speed_mods(&sm, &fm)) {
                    mx *= sm;
                    my *= fm;
                }
            }
            /* zoomed with a right weapon, x (1.4 - ScopeStrafeSpeedMod) / (1.4 - ScopeForwardSpeedMod),
             * crouched or not */
            {
                float zs, zf;
                if (eagl_chars_player_zoom_move(&zs, &zf)) {
                    mx *= zs;
                    my *= zf;
                }
            }
            /* the player's update: its health parts (the fall timer, the heartbeat), then this step's stick
             * scales (the stun, DeadState) */
            eagl_chars_player_step(g_player.grounded, wstep);
            {
                float ms, ls;
                eagl_chars_player_move_scale(wstep, &ms, &ls);
                mx *= ms;
                my *= ms;
                /* (not called while bit 31 holds the controller): +0x240 & 0x20201000 or a ladder / zip line
                 * not yet attached zero the look first; then the sensitivities (above), the turn-velocity curves
                 * (the step's v-blanks +0x248), then the rates (the meat shield's TurnRateWhileMeatshielded:
                 * ls, which is 0 with those bits too). The results are this step's angles (radians). */
                if (!(eagl_chars_player_flags() & 0x80000000u)) {
                    if ((eagl_chars_player_flags() & 0x20201000u) || g_player.look_off) {
                        lx = 0.0f;
                        ly = 0.0f;
                    }
                    player_look_rates(&g_player, &g_tune, wstep, &ly, &lx);
                } else {
                    lx = 0.0f;
                    ly = 0.0f;
                }
                lx *= ls;
                ly *= ls;
                /* (GERA, 60 fps) apply the step's angles as they are: one 30 Hz update's turn. A
                 * step shorter than 2 v-blanks turns that fraction of it (step60.h); TurnRight / TurnUp below divide
                 * by the step, so the arms' lean is unchanged */
                if (step_is_short(wstep)) {
                    lx *= step_fraction(wstep);
                    ly *= step_fraction(wstep);
                }
                /* TurnRight / TurnUp (not with easy aim: eagl_chars_vm_input): the step over
                 * PlayerAimingLeftRight / UpDownSpeed x the v-blanks; angle is -lx (GERA's yaw sense):
                 * TurnRight = (-1 / (rate x vb)) x angle, TurnUp = angle / (rate x vb) */
                g_player.look_x = (-1.0f / (g_tune.turn_lr * wstep)) * (0.0f - lx);
                g_player.look_y = ly / (g_tune.turn_ud * wstep);
            }
            g_player.yaw += eagl_chars_melee_turn(wstep); /* on +0x1170: the punch's turn to its target */
            /* the meat shield's parts of the player update: the approach, the pitch blend, the
             * pitch limit, the adrenaline drain */
            {
                float e[3];
                eagl_chars_player_eye(g_player.pos, g_player.yaw, g_player.cam_h, g_tune.cam_stand, g_tune.eye_offset,
                                      e);
                EaglMeatMove mm;
                g_player.pitch += eagl_chars_meat_step(wstep, e, g_player.pitch, &g_player.pitch_lim, &mm);
                /* the physics' xy */
                g_player.ms_move = mm.on;
                g_player.ms_divide = mm.divide;
                g_player.ms_xy[0] = mm.xy[0];
                g_player.ms_xy[1] = mm.xy[1];
            }
            player_update(&g_player, &g_coll, &g_tune, mx, my, lx, ly, wdt);
#ifdef THIRDPERSON_EXPERIMENT
            if (g_player.turn_set) {
                eagl_chars_avatar_turn(g_player.turn_a);
                g_player.turn_set = 0;
            }
#endif
            /* the gun's sway from the step's final strafe / forward amounts (the step returns
             * before it with bits 0x800 / 0x10; the controller skips the step while bit 31 holds) */
            if (!(eagl_chars_player_flags() & 0x80000810u))
                eagl_chars_player_sway_move(g_player.cmd_side, g_player.cmd_fwd, wstep);
            /* the end of the physics step: newly grounded and -(+0x150) above PlayerLandSoundSpeed (tuning
             * +0x160)
             * -> the landing, kind 15 Step_Land on +0x420 (single player: no emitter, 2D, factors 1) */
            if (g_player.landed && g_player.landing > g_tune.land_sound_speed) {
                eagl_chars_player_step_sound(15, g_player.step_mat, 1.0f, 1.0f);
                LOG("player: landing at %.2f m/s (Step_Land, material %d)\n", g_player.landing, g_player.step_mat);
            }
            /* the player update's auto level (player +0x285 = the profile's isAutoLevelOn, each
             * controller step): the move sticks as passed to (+0x2a4 / +0x2a8; 0 with bits 0x800 / 0x10),
             * the look as passed to; the pitch change goes through */
            {
                int still = (eagl_chars_player_flags() & 0x810u) != 0;
                float mv[2] = { still ? 0.0f : mx_raw, still ? 0.0f : my_raw };
                eagl_chars_set_player_move(mv); /* (the eye's Magnetic Field throws along them) */
                float d = eagl_profile_auto_level(
                    &g_autolevel, g_prof.b[PRF_AIMBITS] >> 1 & 1, eagl_chars_player_zoomed(), mv, look_raw,
                    g_player.pitch * ((float)M_PI / 180.0f), g_al_delay, g_al_rate, wstep);
                if (d != 0.0f) player_pitch_add(&g_player, d * (180.0f / (float)M_PI));
            }
            /* the end of the player's physics step: the pickups it touches */
            eagl_chars_player_pickups(g_player.pos, g_player.px.radius, g_player.px.za, g_player.px.zb, wdt);
            /* the node update's footsteps (GERA plays the ladder's, eagl_ladder.c) */
            eagl_ladder_footsteps(&g_lad, &g_player, &g_tune, lad_prompt(), mx_raw, my_raw, eagl_chars_player_alive(),
                                  wstep);
            /* the player update's prompt sound (after the footsteps and the auto level): HUD_PopUp as a
             * weapon pickup, a use prompt or a hostage comes up */
            eagl_chars_player_popup();
            /* the Xbox gameplay table by position: square = the left hand action (0xd2, Xbox X), cross = the
             * right hand action (0xd3, Xbox A) (circle is the crouch, 0x11, Xbox B: above). Both go to player: square
             * takes a weapon pickup into the left hand unless a use is offered (+0x4c8); cross
             * uses the offered object (0x2000000, telegram 0x1f, +0x4c8 cleared), else takes a pickup into the right
             * hand, else still sends the use event (0x162 to the triggers the player is in) */
            int use = 0;
            {
                int sq = (pressed & SCE_CTRL_SQUARE) != 0, cr = (pressed & SCE_CTRL_CROSS) != 0;
                /* 0xd3 path first: a grabbable target (0x35) or a hostage held (0x3b, the neck snap) */
                if (cr && eagl_chars_meat_use()) cr = 0;
                int offer = g_script && eagl_script_use_offered(g_script);
                if (cr && (offer || !eagl_chars_hand_pickup_ready())) {
                    cr = 0;
                    if (eagl_chars_use_ok()) {
                        use = 1;
                        /* (before the use event) */
                        if (offer) eagl_chars_use_offer(eagl_script_use_anim(g_script));
                    }
                }
                if (offer) sq = 0;
                eagl_chars_hand_buttons(sq, cr);
            }
            /* held (actions 0xd4 / 0xd5): the hold drop. The controller's timers add its, set by
             * the player node's update from its own step, which is the world update's clamped one (at most 6 v-blanks,
             * written back over its argument and passed to every node's): wstep. (With the frame's unclamped step a
             * single stall frame of 8+ v-blanks put the
             * timer past 7 at once, so a short cross press on a use prompt across a hitch also dropped the right
             * weapon.) */
            eagl_chars_hand_hold((pad.buttons & SCE_CTRL_SQUARE) != 0, (pad.buttons & SCE_CTRL_CROSS) != 0, wstep);
            /* the right trigger: fire (the game's action 0x13), held; triangle: reload (action 0x14, on its press) */
            {
                int fire = (pad.buttons & SCE_CTRL_RTRIGGER) != 0, reload = (pressed & SCE_CTRL_TRIANGLE) != 0;
                /* the left trigger: the left hand's fire (action 0x1b, held): the grenade's throw */
                int fire_l = (pad.buttons & SCE_CTRL_LTRIGGER) != 0;
                eagl_chars_vm_buttons(fire, reload, fire_l);
                /* ActivateScope (0xd6, the left trigger, on its press; after 0x19): player -> telegram 0x18 to the
                 * FirstPersonViewScript (IdleState: the zoom) */
                if (pressed & SCE_CTRL_LTRIGGER) eagl_chars_fpv_telegram(0x18);
                /* ActivateEye (0xdf, Xbox White, on its press; before 0xe0): the Vita Options' Eye Power Button, a
                 * new touch on the rear panel outside its dead zone or Select's press, toggles the selected power */
                {
                    const int sel = g_eye_in.button == EYE_BUTTON_SELECT;
                    int eye = sel ? (pressed & SCE_CTRL_SELECT) != 0
                                  : !g_dbg.fly && !g_dbg_live && rear_touch_new(&rear, frame);
#ifdef GERA_LOG
                    if (eye)
                        LOG("eye input: %s (player flags %08x%s)\n", sel ? "Select" : "rear touch",
                            (unsigned)eagl_chars_player_flags(),
                            (eagl_chars_player_flags() & 0x80001000u) ? ": blocked by 0x80001000, no toggle" : "");
#endif
                    if (eye && !(eagl_chars_player_flags() & 0x80001000u)) {
                        float hp_now;
                        eagl_chars_player_stats(&hp_now, NULL, NULL);
                        eagl_eye_toggle(hp_now, eagl_chars_player_dead_flag());
                    }
                }
                /* the Melee action (0xe0, on its press): a new touch on the front panel */
                {
                    SceTouchData td;
                    int touch = 0;
                    if (!g_dbg.fly && !g_dbg_live && sceTouchPeek(SCE_TOUCH_PORT_FRONT, &td, 1) > 0)
                        touch = td.reportNum > 0;
                    int melee = touch && !was_touch;
                    was_touch = touch;
                    if (melee) eagl_chars_melee_button();
                }
            }
            WD("objects_step");
            objects_step(dt, wdt, &g_player, use);
            WD("player_post_physics");
            /* the pass's first block: the node on with the Viper flag, its intensity, the blur
             * (passes its step clamped to 6) */
            {
                float stun;
                int v = eagl_chars_player_viper(&stun);
                int was = g_mblur.state;
                g_viper_i = eagl_mblur_viper_post(&g_mblur, v, stun, wstep);
                if (v != g_viper_on) LOG("f%d: Viper tint %s (stun %.1f v-blanks)\n", frame, v ? "on" : "off", stun);
                if (v && was == 0 && g_mblur.state == 1)
                    LOG("f%d: motion blur started (0.4, in %.2f, hold 180)\n", frame, wstep);
                g_viper_on = v;
            }
            player_post_physics(&g_player, &g_coll); /* the player node's, after the world step */
            /* ... its ladder / zip-line block (the lerp onto the path, then the attach), then
             * first test: no health on a ladder or zip line ends it */
            eagl_ladder_post(&g_lad, &g_player, &g_tune, lad_prompt(), wstep);
#ifdef GERA_LOG_LADDER
            if (eagl_chars_player_flags() & 0x10000400u)
                LOG("ladder diag f%d: pos (%.3f %.3f %.3f) yaw %.2f pitch %.2f attached %d t %.4f path %d lerp %d/%d, prompt path %d type %d speed %.3f, proxy (%.3f %.3f %.3f), flags %#x\n",
                    frame, g_player.pos[0], g_player.pos[1], g_player.pos[2], g_player.yaw, g_player.pitch,
                    g_lad.attached, g_lad.t, (int)g_lad.path, g_lad.lerp.turning, g_lad.lerp.moving,
                    (int)lad_prompt()->path, lad_prompt()->type, lad_prompt()->speed, g_player.px.pos[0],
                    g_player.px.pos[1], g_player.px.pos[2], (unsigned)eagl_chars_player_flags());
#endif
#ifdef THIRDPERSON_EXPERIMENT
            if (g_player.turn_set) {
                eagl_chars_avatar_turn(g_player.turn_a);
                g_player.turn_set = 0;
            }
#endif
            if (!eagl_chars_player_alive() && (eagl_chars_player_flags() & 0x10000400u))
                eagl_ladder_detach(&g_lad, &g_player, lad_prompt());
            /* (in the post-physics pass only: its other caller, the player update's
             * is the network replica's): the camera height +0x1f0 eases first, then M160 / M1a0 are rebuilt.
             * So the weapons' aim in this step's update (player = M160 x the node) still used last step's
             * height */
            player_camera_height(&g_player, &g_tune, wstep);
            { /* ... and its camera: the arms at M1a0 x the player's final matrix */
                float e[3];
                eagl_chars_player_eye(g_player.pos, g_player.yaw, g_player.cam_h, g_tune.cam_stand, g_tune.eye_offset,
                                      e);
                eagl_chars_vm_follow(e);
            }
            eagl_chars_vm_sway_post(wstep); /* after in the same pass */
#ifdef THIRDPERSON_EXPERIMENT
            /* the death camera's step (Third Person only) */
            eagl_chars_avatar_cam_step(wstep);
            { /* the MP avatar's node, the scene root's last child: its second pass after the player's */
                const float sp[6] = AV_SPEEDS;
                eagl_chars_avatar_post(g_player.pos, g_player.yaw, sp);
            }
#endif
            /* the player's (called with the clamped step): the eye update
             * the guns' spread, the HUD's variables and the health regeneration
             * all take that step: wstep, not the frame's unclamped step */
            eagl_chars_player_post(wstep);
            /* the state handler's (after the world step and SndLib's frame): the music's combat intensity
             * at the player node's position, applied when it changes */
            {
                int cl = eagl_chars_music_combat(g_player.pos);
                snd_music_combat(cl);
#ifdef GERA_LOG
                if (cl != cl_last) {
                    LOG("music: combat intensity %d at f%d\n", cl, frame);
                    cl_last = cl;
                }
#endif
            }
            WD("hud_update");
            /* the HUD's update. (GERA, 60 fps: its objects animate once per update of the original (the
             * reticle's kick and easing, the radio box's ring, lip sync and fades, ...): run through the 30 Hz gate,
             * step60.h; every frame at 30 fps, as before) */
            {
                float hv = step_gate(&g_hud_acc, step);
                if (hv >= 0.0f) eagl_hud_update(hv);
            }
            fade_step(step); /* the fades */
            /* CRefraction's per-frame update (from the game-state handlers) */
            eagl_water_step(&g_water, step);
            /* a pending save point, every player alive */
            ck_step();
            if (eagl_chars_player_take_respawn()) {                         /* DeadState's end */
                if (eagl_profile_difficulty(&g_prof) == 3) one_life_over(); /* One Life Mode: back to the front end */
                /* the mission failed: the main loop restarts the level after this
                 * frame's present (the loop's next pass) */
                else
                    g_restart_req = 1;
            }
            { /* the level's end: (complete) plays the outro movies */
                int le = eagl_script_level_end(g_script, 1);
                if (le == 1) {
                    LOG("level end: failure (EndTheLevel): the level restarts\n");
                    g_restart_req = 1;
                }
                if (le == 2 || le == 3) level_end_next();
            }
            { /* the render camera: the camera object attached with M160, world = M160 x the player */
                float e[3];
                eagl_chars_player_eye(g_player.pos, g_player.yaw, g_player.cam_h, g_tune.cam_stand, g_tune.eye_offset,
                                      e);
                cam.x = e[0];
                cam.y = e[1];
                cam.z = e[2];
            }
            cam.yaw = g_player.yaw;
            cam.pitch = g_player.pitch;
            cam.topdown = 0;
            cam.walk = 1;
#ifdef GERA_LOG_LADDER
            if (eagl_chars_player_flags() & 0x10000400u)
                LOG("ladder diag f%d: camera (%.3f %.3f %.3f) cam_h %.3f\n", frame, cam.x, cam.y, cam.z,
                    g_player.cam_h);
#endif
            { /* the camera's matrix (rows right, forward, up, position): the hostage's frame */
                float y = cam.yaw * (float)M_PI / 180.0f, pt = cam.pitch * (float)M_PI / 180.0f;
                float cy = cosf(y), sy = sinf(y), cp = cosf(pt), sp = sinf(pt);
                float C[16] = {
                    cy, sy, 0, 0, -sy * cp, cy * cp, sp, 0, sy * sp, -cy * sp, cp, 0, cam.x, cam.y, cam.z, 1
                };
                eagl_chars_set_player_camera(C);
                memcpy(cam.m, C, 64);
            }
            cam.use_m = eagl_chars_player_camera(cam.m); /* DeadState: the arms' JO_meatShieldCam */
#ifdef THIRDPERSON_EXPERIMENT
            /* the debug menu's Third Person camera: the shoulder view, or the multiplayer death camera once dead;
             * a scripted camera rig still wins */
            cam.tp = !(g_cut.on && g_objw) && eagl_chars_avatar_camera(cam.m, wstep);
            if (cam.tp) cam.use_m = 1;
#endif
            /* on the rig */
            if (g_cut.on && g_objw) {
                eagl_objects_matrix(g_objw, g_cut.obj, cam.m);
                cam.use_m = 1;
            }
            cam_fov_frame(step);
            if (eagl_cshake_active()) { /* the camera update's shake */
                if (!cam.use_m) {
                    float y = cam.yaw * (float)M_PI / 180.0f, pt = cam.pitch * (float)M_PI / 180.0f;
                    float cy = cosf(y), sy = sinf(y), cp = cosf(pt), sp = sinf(pt);
                    float C[16] = { cy,      sy,       0,  0, -sy * cp, cy * cp, sp,    0,
                                    sy * sp, -cy * sp, cp, 0, cam.x,    cam.y,   cam.z, 1 };
                    memcpy(cam.m, C, 64);
                }
                eagl_cshake_set_base(cam.m);
                eagl_cshake_apply(step, cam.m);
                cam.use_m = 1;
            }
            /* the camera node's world after its update (M160 x the player node, a rig's, or the
             * death camera's, then the shake in place): what the gun logics read on the next step (FireOneShot's axis)
             */
            eagl_chars_set_camera_node(cam.m);
            if (cam.use_m) {
                /* (the shake keeps the position) */
                cam.x = cam.m[12];
                cam.y = cam.m[13];
                cam.z = cam.m[14];
                cam.yaw = atan2f(-cam.m[4], cam.m[5]) * 180.0f / (float)M_PI;
                cam.pitch = asinf(fmaxf(-1.0f, fminf(1.0f, cam.m[6]))) * 180.0f / (float)M_PI;
            }
            cam.fly = g_dbg.fly; /* the debug menu's fly camera: its own view, no HUD or arms */
#ifdef THIRDPERSON_EXPERIMENT
            if (cam.fly) cam.tp = 0;
            eagl_chars_set_view_own(!cam.tp); /* (the player's own tracers draw in that view) */
#endif
            if (cam.fly) {
                cam.x = g_dbg.fly_p[0];
                cam.y = g_dbg.fly_p[1];
                cam.z = g_dbg.fly_p[2];
                cam.yaw = g_dbg.fly_yaw;
                cam.pitch = g_dbg.fly_pitch;
                cam.use_m = 0;
            }
        } else if (g_view == 0 && !g_paused) {
            objects_step(dt, wdt, NULL, 0);
        }
        /* (the end of): Start's press (the pause allowed, the UI state
         * not 5) plays "PauseButton" (no such alias in the data, silent), holds the sounds and
         * loads the level's PauseMenu; that press is not the movie's */
        if (!g_paused && !ui_closed && g_view == 0 && walk && level_started && g_ui_ok && (pressed & SCE_CTRL_START) &&
            !g_restart_req && eagl_chars_player_alive()) {
            ui_sound(NULL, "PauseButton");
            snd_pause_all(1);
#ifdef GERA_PROF
            g_uip_opens++;
            g_uip_frames = 0;
            g_uip_rd_us = g_uip_tx_us = g_uip_open_us = g_uip_draw_us = 0;
            g_uip_rd_n = g_uip_rd_b = g_uip_tx_n = 0;
            uint64_t uo0 = sceKernelGetProcessTimeWide();
#endif
            int uo = eagl_ui_open_pause(g_pause_swf, 0);
#ifdef GERA_PROF
            g_uip_open_us = sceKernelGetProcessTimeWide() - uo0;
#endif
            if (!uo) {
                g_paused = 1;
                LOG("pause menu opened at f%d (%s)\n", frame, g_pause_swf);
            } else
                snd_pause_all(0);
        }
        ui_prev = ui_now;

        if (g_slog_len) script_log_flush();
        int ts_hide = 0; /* (1: this frame is a test screenshot: the pass probe's) */
#ifdef GERA_PASS_PROBE
        /* the frozen frame's GPU time by pass: 10 frames into a pause, 5 frames with each pass left out
         * (the menus too), the last 4 of each timed; the report once the GPU has finished them (prof.log PASSPROBE) */
        {
            static const struct {
                uint64_t skip;
                const char *name;
            } V[] = { { 0, "baseline" },
                      { PP_SKY, "sky" },
                      { PP_CPT, "compartments" },
                      { PP_GUNS, "npc guns" },
                      { PP_CHARS, "characters" },
                      { PP_DECALS, "decals" },
                      { PP_TRANS, "translucent models (bucket 9)" },
                      { PP_SHFRAME, "shadow slots (before the scene)" },
                      { PP_SHADOWS, "shadow projectors (0x0b)" },
                      { PP_PART, "particle quads" },
                      { PP_HAZE, "haze: copy, blur, composite" },
                      { PP_HZBLUR, "haze: the 4 blurs" },
                      { PP_GLOW, "glow: masks and filter" },
                      { PP_VM, "viewmodel" },
                      { PP_HUD, "HUD" },
                      { PP_PQ0, "quads: before the haze copy (< 0x0e)" },
                      { PP_PQ1, "quads: up to the glow filter" },
                      { PP_PQ2, "quads: after the glow filter" },
                      { PP_PQADD, "quads: additive / subtractive" },
                      { PP_PQMIX, "quads: alpha blended" },
                      { PP_PQ1PX, "quads: into 1 pixel (no fill)" },
                      { PP_VMPRIME, "the gun's depth before the last quads" },
                      { PP_PART | PP_HAZE, "particle quads and haze" },
                      { PP_PART | PP_HAZE | PP_GLOW, "particle quads, haze and glow" },
                      { 0, "baseline, middle" },
                      { PP_GLCOMP, "glow: the composite" },
                      { PP_GLCLR, "glow: the alpha clear" },
                      { PP_HZCOMP, "haze: the composite" },
                      { PP_HZCLR, "haze: the alpha clear" },
                      { PP_GLMASK, "glow: the objects' alpha writes" },
                      { PP_GLCOPY, "glow: the 256 copy, 1 px (scene kept)" },
                      { PP_GLDOWN, "glow: the 3 downsamples, 1 px (kept)" },
                      { PP_HZCOPY, "haze: the 256 copy, 1 px (scene kept)" },
                      { PP_HZBLURT, "haze: the 4 blurs, 1 px (scenes kept)" },
                      { PP_SPLIT1, "one more display split (cost < 0)" },
                      { PP_SPLIT0, "one more split at the frame's start" },
                      { PP_SPLIT2, "one more split before the HUD" },
                      { PP_GLNODEPTH, "glow split without the depth store / load" },
                      { PP_TOP(0), "texture 1" },
                      { PP_TOP(1), "texture 2" },
                      { PP_TOP(2), "texture 3" },
                      { PP_TOP(3), "texture 4" },
                      { PP_TOP(4), "texture 5" },
                      { PP_TOP(5), "texture 6" },
                      { PP_TOP(6), "texture 7" },
                      { 0, "baseline again" } };
            enum { NV = sizeof V / sizeof V[0], PER = 5, T0 = 10, NF = NV * PER };
            static int pp_n, pp_fr[NF];
            static uint32_t pp_cap[NF + 1], pp_use[NF + 1];
            if (g_paused)
                pp_n++;
            else
                pp_n = 0;
            g_pp_skip = 0;
            g_pp_fill = pp_n == T0; /* (the first baseline frame: not a timed one) */
            if (g_pp_fill) g_nppf = 0;
            if (pp_n == T0 + 1) pp_rank();
            if (pp_n >= T0 && pp_n <= T0 + NF) {
                pp_cap[pp_n - T0] = g_pp_cap;
                pp_use[pp_n - T0] = g_pp_use;
            }
            if (pp_n >= T0 && pp_n < T0 + NF) {
                int i = pp_n - T0;
                g_pp_skip = V[i / PER].skip;
                pp_fr[i] = frame;
                ts_hide = 1;
            }
            if (pp_n == T0 + NF + 8 && g_pf) {
                float base = 0;
                int nb = 0;
                double ms[NV];
                double sc[NV];
                for (int v = 0; v < NV; v++) {
                    double t = 0, n = 0;
                    int k = 0;
                    for (int j = 1; j < PER; j++) {
                        uint32_t gb = 0;
                        int gn = 0;
                        char gd[8];
                        if (gp_frame_gpu(pp_fr[v * PER + j], &gb, &gn, gd, 0)) {
                            t += gb;
                            n += gn;
                            k++;
                        }
                    }
                    ms[v] = k ? t / k / 1000.0 : -1;
                    sc[v] = k ? n / k : 0;
                    if (!V[v].skip && k) {
                        base += (float)ms[v];
                        nb++;
                    }
                }
                if (nb) base /= nb;
                fprintf(
                    g_pf,
                    "\nPASSPROBE f%d (paused, the same frame, menus hidden): GPU ms a frame, mean of 4 (scenes); left out -> saves\n",
                    frame);
                for (int v = 0; v < NV; v++) {
                    /* (the haze copies / draws sampling it in the timed frames: the counts' steps) */
                    int f0 = v * PER + 1;
                    fprintf(g_pf, "  %-34s %6.2f ms (%4.1f scenes)  %+6.2f  | haze copies %u, samplers %u\n", V[v].name,
                            ms[v], sc[v], V[v].skip ? base - ms[v] : 0.0, (unsigned)(pp_cap[f0 + PER - 1] - pp_cap[f0]),
                            (unsigned)(pp_use[f0 + PER - 1] - pp_use[f0]));
                }
                for (int k = 0; k < PP_TOPN; k++)
                    if (g_pp_top[k])
                        fprintf(g_pf, "  texture %d = %s, %.2f screens\n", k + 1, g_pp_top[k],
                                g_pp_topa[k] / ((double)W * H));
                _Static_assert(NF + 8 < 256, "gpuprof.c's ring of frames");
                /* a baseline frame's scenes, by the section each ended in */
                {
                    char gd[1024];
                    uint32_t gb = 0;
                    int gn = 0;
                    if (gp_frame_gpu(pp_fr[PER - 1], &gb, &gn, gd, sizeof gd))
                        fprintf(g_pf, "  baseline frame's %d scenes: %s\n", gn, gd);
                    if (gp_frame_gpu(pp_fr[10 * PER + PER - 1], &gb, &gn, gd, sizeof gd))
                        fprintf(g_pf, "  without the haze, %d scenes: %s\n", gn, gd);
                }
                /* the frozen frame's particle fill, in screens (clipped to the screen; before the depth test and the
                 * trim) */
                {
                    static const char *const GN[4] = { "before the haze copy", "up to the glow filter",
                                                       "after the glow filter", "the viewmodel's" };
                    const double scr = (double)W * H;
                    double tot = 0, ga[4] = { 0 };
                    uint32_t gq[4] = { 0 };
                    for (int k = 0; k < g_nppf; k++) {
                        tot += g_ppf[k].area;
                        ga[g_ppf[k].grp] += g_ppf[k].area;
                        gq[g_ppf[k].grp] += g_ppf[k].q;
                    }
                    fprintf(g_pf, "  particle fill: %.2f screens;", tot / scr);
                    for (int k = 0; k < 4; k++)
                        fprintf(g_pf, " %s %.2f (%u quads);", GN[k], ga[k] / scr, (unsigned)gq[k]);
                    fprintf(g_pf, "\n");
                    for (int r = 0; r < 14; r++) {
                        int k = -1;
                        for (int c = 0; c < g_nppf; c++)
                            if (g_ppf[c].area > 0 && (k < 0 || g_ppf[c].area > g_ppf[k].area)) k = c;
                        if (k < 0) break;
                        fprintf(g_pf, "    %-24s RenderType %d bucket %#04x: %5u quads %7.2f screens\n", g_ppf[k].tex,
                                g_ppf[k].rt, (unsigned)g_ppf[k].bucket, (unsigned)g_ppf[k].q, g_ppf[k].area / scr);
                        g_ppf[k].area = 0;
                    }
                }
                fflush(g_pf);
            }
        }
#endif
        /* (the soldiers at their drawn positions until _end: the fixed physics
         * steps) */
        eagl_chars_draw_begin();
        WD("draw: visibility");
        /* the lights, the compartments' trees */
        if (g_view == 0) vis_frame(&cam);
        WD("draw: shadows (before the scene)");
        /* the slots, the marks and bucket 0x0a (eagl_shadow.h) */
        if (g_view == 0 && !PPS(PP_SHFRAME)) shadows_frame(&cam);
        WD("draw");
        rs_world_begin(); /* (dynamic resolution: the world's target this frame, drs.h) */
        depth_frame_begin();
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        depth_frame_started();
#ifdef GERA_PASS_PROBE
        if (PPS(PP_SPLIT0)) {
            glDisable(GL_DEPTH_TEST);
            pp_dummy_split();
            glEnable(GL_DEPTH_TEST);
        }
        /* (no haze: the first scene is the one before the glow) */
        if (PPS(PP_GLNODEPTH) && !g_pp_hzlast && g_depth_reload)
            sceGxmDepthStencilSurfaceSetForceStoreMode(g_wds, SCE_GXM_DEPTH_STENCIL_FORCE_STORE_DISABLED);
        {
            static uint32_t hz0;
            g_pp_hzlast = g_hz_frames != hz0;
            hz0 = g_hz_frames;
        }
#endif
        if (g_view == 0) {
            g_part_view = 1;
            g_part_quads = 0;
            level_draw(&cam);
            g_part_view = 0;
            if (cam.walk && !cam.topdown && !cam.fly) {
                eye_overlay_draw();
                viper_tint_draw();
            }
            /* (dynamic resolution: a scaled world onto the display; the rest at
             * 960 x 544) */
            rs_world_end();
            if (cam.walk && !cam.topdown && !cam.fly) {
                GP_SPLIT();
#ifdef GERA_PASS_PROBE
                if (PPS(PP_SPLIT2)) pp_dummy_split();
#endif
                WD("draw: hud");
                if (!PPS(PP_HUD)) hud_draw();
                PROF_MARK("draw: hud: autosave notice, fade");
                autosave_draw();
            }
            fade_draw();
            WD("draw: motion blur");
            mblur_draw();
        } else
            rs_world_end();
        eagl_chars_draw_end();                          /* (their physics positions back) */
        int menus_hidden = dbg_shot_frame() || ts_hide; /* (a screenshot from the debug menu leaves the menus out) */
        if (g_paused && !menus_hidden) {
            WD("draw: the pause menu");
#ifdef GERA_PROF
            uint64_t ud0 = sceKernelGetProcessTimeWide();
#endif
            ui_draw(); /* the UI last, over the frozen frame */
            dbg_menu_draw();
#ifdef GERA_PROF
            g_uip_draw_us += sceKernelGetProcessTimeWide() - ud0;
#endif
        } else if (!g_paused && dbg_menu_active() && !menus_hidden)
            dbg_menu_draw();                   /* (Select in gameplay) */
        if (!menus_hidden) mem_overlay_draw(); /* the debug menu's memory overlay, over everything */
        { /* the listener: the view position and its horizontal forward / right (Z up, yaw 0 = +Y) */
            float yr = cam.yaw * (float)M_PI / 180.0f;
            float lp[3] = { cam.x, cam.y, cam.z }, lf[3] = { -sinf(yr), cosf(yr), 0 },
                  lr[3] = { cosf(yr), sinf(yr), 0 };
            eagl_script_sound_owners(g_script); /* the objects' attached sounds follow them */
            WD("snd_update");
            snd_update(lp, lf, lr, dt);
            WD("after snd_update");
        }
        g_mode = 0;

        /* Pacing test: on traced frames 100..200, make every 7th frame 45 ms over budget. */
#ifdef GERA_LOG
        if (frame % 30 == 0) /* (diagnostics) the pools and the particle load, once a second */
            LOG("f%d: particles %d systems, %d quads; translucent items %d, refraction items %d (distortions spawned %d, pool full %d); glow items %d (pass in %d frames); vitaGL free VRAM %u KB, RAM %u KB, phycont %u KB\n",
                frame, eagl_parts_count(g_parts), g_part_quads, g_ntr, g_refr_items, g_dst_spawned, g_dst_full, g_nglv,
                g_glow_runs, (unsigned)(vglMemFree(VGL_MEM_VRAM) >> 10), (unsigned)(vglMemFree(VGL_MEM_RAM) >> 10),
                (unsigned)(vglMemFree(VGL_MEM_PHYCONT) >> 10));
        if (frame % 30 == 0) g_glow_runs = 0;
#endif
        if (g_shot_req) {
            g_shot_req = 0;
            screenshot();
        }
#ifdef GERA_PROF
        if (frame % 60 == 0) prof_report(frame, eagl_parts_count(g_parts), g_part_quads, eagl_chars_soldier_count());
        prof_frame(frame);
#endif
        WD("present: vblank wait");
#if defined(GERA_LOG) && defined(GERA_PROF)
        { /* this frame's use of vitaGL's circular pool (the swap in fp_present moves to the next slice) */
            int ci = vgl_circular_idx;
            uint32_t used = (uint32_t)(circular_data_pool_ptr[ci] - circular_data_pool[ci]),
                     slice = (uint32_t)(circular_data_pool_limit[ci] - circular_data_pool[ci]);
            if (used > g_cp_peak) g_cp_peak = used;
            if (used > slice) {
                g_cp_over++;
                LOG("vitaGL circular pool overrun: frame %d used %u KB of %u KB; by section:", frame, used >> 10,
                    slice >> 10);
                for (int i = 0; i < g_pf_n; i++)
                    if (g_cp_fr[i] >= 64 * 1024) LOG(" %s %u KB;", g_pf_lab[i], g_cp_fr[i] >> 10);
                LOG("\n");
            }
            memset(g_cp_fr, 0, sizeof(g_cp_fr));
        }
#endif
        fp_present(&fp);
        depth_frame_end();
        if (g_restart_req) {
            g_restart_req = 0;
            /* the menu's Restart Level (state 2):, no save
             * point: the level from its start (GERA: the card's CKPT removed,
             * the level's fresh state, as at a boot without one) */
            if (g_restart_fresh) {
                int m, l;
                level_ids(&m, &l);
                g_restart_fresh = 0;
                if (g_ck_path[0] && !remove(g_ck_path)) LOG("checkpoint: %s removed (Restart Level)\n", g_ck_path);
                eagl_ckpt_clear(&g_ck, m, l);
                eagl_ckpt_keep(&g_ck);
                g_ck.pending = 0;
                g_ck_boot = 0;
            }
            loading_screen();
            level_restart();  /* and the checkpoint (eagl_ckpt.h) */
            /* (+0x530, the zip line's sound, is kept) */
            g_lad.attached = 0;
            g_lad.path = -1;
            /* the loop's start:: from black back
             * to the game over 30 v-blanks */
            fade_set(0xff000000u, 0, 30.0f);
        }
        if (g_quit_req) { /* state 4: the next level (1_99, the front end) */
            g_quit_req = 0;
            level_switch(g_next_m > 0 ? g_next_m : 1, g_next_m > 0 ? g_next_l : 99, 1);
        }
#ifdef GERA_HOST
        if (getenv("HOST_RESTART_AT") && frame == atoi(getenv("HOST_RESTART_AT"))) {
            LOG("host: a restart at f%d\n", frame);
            g_restart_req = 1;
        }
        /* (host test) the debug menu's weapon spawn */
        if (getenv("HOST_GIVE_AT") && frame == atoi(getenv("HOST_GIVE_AT"))) {
            int k = getenv("HOST_GIVE_K") ? atoi(getenv("HOST_GIVE_K")) : 0;
            {
                const char *folder[16];
                g_dbg.nwp = eagl_chars_debug_weapons(g_dbg.wp, folder, 16);
                for (int i = 0; i < g_dbg.nwp; i++) LOG("host: weapon choice %d: %s\n", i, folder[i]);
            }
            int ok = k >= 0 && k < g_dbg.nwp ? eagl_chars_debug_spawn_weapon(g_dbg.wp[k]) : 0;
            LOG("host: weapon %d spawned: %d\n", k, ok);
        }
        /* (host test) the debug menu's Jump to Checkpoint: every HOST_CKJUMP_EVERY frames the next save point with a
         * PlayerStart (SavePointID order, as the menu lists them); half way to the next, where the player is */
        {
            static int ev = -1, nxt, chk_at = -1, chk_id;
            if (ev < 0) ev = getenv("HOST_CKJUMP_EVERY") ? atoi(getenv("HOST_CKJUMP_EVERY")) : 0;
            if (ev > 0 && frame > 0 && frame % ev == 0 && g_script) {
                int ids[32], id = 0, c = 0;
                const char *nm[32];
                int n = eagl_script_savepoints(g_script, ids, nm, 32);
                for (int k = 0; k < n; k++)
                    if (eagl_player_start(&g_bpd, ids[k])) {
                        if (c == nxt) id = ids[k];
                        c++;
                    }
                if (id) {
                    nxt++;
                    g_dbg.ckpt_req = id;
                    chk_at = frame + ev / 2;
                    chk_id = id;
                    LOG("host: Jump to Checkpoint %d asked at f%d\n", id, frame);
                } else if (nxt == c) {
                    nxt++;
                    LOG("host: Jump to Checkpoint: no more save points at f%d\n", frame);
                }
            }
            if (frame == chk_at)
                LOG("host: Jump to Checkpoint %d check at f%d: the player at (%.2f %.2f %.2f), grounded %d, alive %d\n",
                    chk_id, frame, g_player.pos[0], g_player.pos[1], g_player.pos[2], g_player.grounded,
                    eagl_chars_player_alive());
        }
        /* (host test) Jump to Checkpoint by id: HOST_CKJUMP_AT="f id[,f id...]" */
        if (getenv("HOST_CKJUMP_AT"))
            for (const char *w = getenv("HOST_CKJUMP_AT"); w && *w; w = strchr(w, ',') ? strchr(w, ',') + 1 : NULL) {
                int f, id;
                if (sscanf(w, "%d %d", &f, &id) == 2 && f == frame) g_dbg.ckpt_req = id;
            }
        /* (host test) the player warped: HOST_WARP="f x y z[,f x y z...]" (as WarpMovieArenaTrigger's, yaw 0) */
        if (getenv("HOST_WARP"))
            for (const char *w = getenv("HOST_WARP"); w && *w; w = strchr(w, ',') ? strchr(w, ',') + 1 : NULL) {
                int f;
                float p[3];
                if (sscanf(w, "%d %f %f %f", &f, &p[0], &p[1], &p[2]) == 4 && f == frame) {
                    memcpy(g_warp_pos, p, 12);
                    g_warp_yaw = 0.0f;
                    g_warp = 1;
                }
            }
        /* (the player killed: DeadState's path) */
        if (getenv("HOST_KILL_AT") && frame == atoi(getenv("HOST_KILL_AT"))) {
            LOG("host: the player killed at f%d\n", frame);
            eagl_chars_player_direct(100000.0f, 0, 1, 0, NULL, NULL);
        }
        /* (host test) a user message broadcast: HOST_MSG="f name[,f name...]" */
        if (getenv("HOST_MSG"))
            for (const char *w = getenv("HOST_MSG"); w && *w; w = strchr(w, ',') ? strchr(w, ',') + 1 : NULL) {
                int f;
                char nm[96];
                if (sscanf(w, "%d %95[^,]", &f, nm) == 2 && f == frame) eagl_script_post_user(g_script, eagl_crc32(nm));
            }
        /* (host test) a soldier killed by direct damage: HOST_NPC_KILL="f name[,f name...]" */
        if (getenv("HOST_NPC_KILL"))
            for (const char *w = getenv("HOST_NPC_KILL"); w && *w; w = strchr(w, ',') ? strchr(w, ',') + 1 : NULL) {
                int f;
                char nm[96];
                if (sscanf(w, "%d %95[^,]", &f, nm) == 2 && f == frame) {
                    const BpdObject *o = bpd_by_name(&g_bpd, nm);
                    if (o) eagl_chars_npc_direct(o, 100000.0f, 0, -1, "host");
                }
            }
        if (getenv("HOST_DIFFICULTY") && frame == 0) { /* (the profile's difficulty for this level's test) */
            eagl_profile_set_difficulty(&g_prof, atoi(getenv("HOST_DIFFICULTY")));
            LOG("host: difficulty %d (current level %d)\n", eagl_profile_difficulty(&g_prof),
                eagl_profile_current(&g_prof));
        }
        if (frame + 1 >= host_frames() && !g_sw.req) {
            if (getenv("HOST_QUIT")) {
                LOG("host: the pause menu's Quit after %d frames\n", frame + 1);
                g_quit_req = 1;
            } else {
                LOG("host: level end after %d frames\n", frame + 1);
                level_end_next();
            }
        }
#endif
        if (g_sw.req) break; /* the attempts' loop ends; the switch (main) */
    }
    depth_frame_end(); /* (both depth modes on again, as outside play) */
    if (g_rs.timing) {
        g_rs.timing = 0;
        drs_timer_enable(0);
    } /* (dynamic resolution: no timing outside play) */
    rq_direct(); /* (rq.h: the frames after play draw on this thread again) */
    LOG("level %s: play ends at f%d (next %s)\n", g_level, g_frame, g_sw.lv);
}

/* ---------------------------------------------------------------- the level's state in main.c, put back at its
 * teardown Every file-scope static of the level's (its slots, tables, caches built at the first use, the camera's, the
 * player's, the pacing's requests) as at the process start, after level_unload has freed what they point to. Kept: the
 * start-up's programs, targets and buffers, the profile, the debug switches, the UI runtime's, the log's, the game
 * state carried across levels (g_ck, g_carry*, g_st_start) and the switch's (g_sw, g_level, the next level's loading
 * screen). */
// clang-format off
#define MAIN_LEVEL_STATE(X)                                                                                            \
    X(g_va_prev) X(g_va_have) X(g_props) X(g_fog) X(g_far_clip) X(g_fogu) X(g_dst_free) X(g_dst_act) X(g_dst)          \
    X(g_fade) X(g_sky_sel) X(g_nchunk) X(g_cdraw) X(g_pad_pressed) X(g_lci) X(g_grpn) X(g_grpmesh) X(g_grpno)          \
    X(g_mlidx) X(g_shbox_ci) X(g_cpt) X(g_objw) X(g_script) X(g_coll) X(g_dst_count) X(g_dst_spawned) X(g_dst_full)    \
    X(g_shot_req) X(g_pace_reset) X(g_bpd) X(g_hud_ok) X(g_player) X(g_slog_len) X(g_slog_cap) X(g_slog) X(g_nrf)      \
    X(g_crf) X(g_rf) X(g_tune) X(g_lad) X(g_nav) X(g_veh_sn) X(g_veh_spos) X(g_ui_exit) X(g_next_m) X(g_next_l)        \
    X(g_intro) X(g_tutorial) X(g_pnv) X(g_part_quads) X(g_pcap) X(g_pv) X(g_pc) X(g_npd) X(g_cappd) X(g_pd)            \
    X(g_lights) X(g_part_amask) X(g_meshkind) X(g_objci) X(g_meshfast) X(g_refr_pass) X(g_glow_pass) X(g_trans_pass)   \
    X(g_olu) X(g_olmesh) X(g_oln) X(g_gpu) X(g_cldata) X(g_rf_world) X(g_olstamp) X(g_frame) X(g_olblk) X(g_olsamp)    \
    X(g_meshenv) X(g_meshtex) X(g_meshlm) X(g_mesh2nd) X(g_wpnci) X(g_nmpm) X(g_mpm) X(g_tr_mvp) X(g_tr_eye)           \
    X(g_tr_amask) X(g_cut) X(g_znear) X(g_fvd) X(g_nctex) X(g_shcpt) X(g_tex) X(g_ctex) X(g_rbuf) X(g_ccdb)            \
    X(g_rsize) X(g_fovy) X(g_step_np) X(g_step_npc) X(g_step_pkn) X(g_step_nkn) X(g_step_pal) X(g_step_pp) X(g_step_pid) \
    X(g_parts) X(g_warp) X(g_warp_yaw) X(g_warp_pos) X(g_objdirty) X(g_olmoved) X(g_dynver) X(g_ho_ok) X(g_ho_ver)     \
    X(g_lmin) X(g_lmax) X(g_cam_fwd) X(g_cam_tan_y) X(g_trmesh) X(g_ncpt) X(g_dver) X(g_dntype) X(g_drange)            \
    X(g_dtex) X(g_lvname) X(g_rkind) X(g_roff) X(g_rlen) X(g_rjob) X(g_pcpt) X(g_pcpt_size) X(g_nppack) X(g_ppack)     \
    X(g_ppack_size) X(g_prep) X(g_ntex) X(g_cctex) X(g_npretex) X(g_pretex) X(g_nlvpack) X(g_lvpack_size)              \
    X(g_lvpack) X(g_texcap) X(g_hud_tex) X(g_hud_ntex) X(g_eyetex) X(g_nshq) X(g_sh_blur) X(g_sh_sil)                  \
    X(g_sh_disable) X(g_prdef) X(g_sh_blurred) X(g_start_pos) X(g_start_obj) X(g_start_yaw) X(g_ck_path) X(g_ui_ok)    \
    X(g_pause_swf) X(g_ui_dirty) X(g_shell_swf) X(g_fe_ok) X(g_rres) X(g_rquit) X(g_start_cpt) X(g_shared_cdb)         \
    X(g_al_delay) X(g_al_rate) X(g_have_start) X(g_loco) X(g_rpend) X(g_rorphan) X(g_rpend_file) X(g_rpend_c)          \
    X(g_rt0) X(g_nglv) X(g_nglowm) X(g_glowm) X(g_glv) X(g_ntr) X(g_ntrmesh) X(g_ctr) X(g_tr) X(g_dst_bmin)            \
    X(g_dst_bmax) X(g_nrfmesh) X(g_rfmesh) X(g_refr_items) X(g_dst_first) X(g_stencil_ref) X(g_wnoise_n) X(g_water)    \
    X(g_wnoise) X(g_water_draws) X(g_nptex) X(g_ptex) X(g_ck_boot) X(g_obj_font_path) X(g_nwmesh) X(g_wmesh)           \
    X(g_skym) X(g_skyci) X(g_sky_on) X(g_sky_pos) X(g_prtex) X(g_obj_font) X(g_dbg_live) X(g_paused)                   \
    X(g_restart_fresh) X(g_restart_req) X(g_quit_req) X(g_autolevel) X(g_sh_meshes) X(g_sh_draws) X(g_part_view)       \
    X(g_trtex) X(g_ntrtex) X(g_trd) X(g_ntrd) X(g_ctrd) X(g_mbox) X(g_mbox_ok) X(g_mbox_n) X(g_hud_acc)
// clang-format on
#define MAIN_LEVEL_NONE(X)
LEVEL_STATE(MAIN_LEVEL_STATE, MAIN_LEVEL_NONE)
static void main_level_state_reset(void) {
    /* what the level's draws and steps grew and cached (the build caches: re-made at the next level's first use) */
    /* (g_trtex: g_ptex's) */
    free(g_slog);
    free(g_rf);
    free(g_tr);
    free(g_pv);
    free(g_pc);
    free(g_pd);
    free(g_trd);
    free(g_trmesh);
    free(g_rfmesh);
    free(g_glowm);
    free(g_glv);
    free(g_mbox);
    free(g_mbox_ok);
    free(g_olsamp);
    free(g_olblk);
    free(g_olstamp);
    free(g_olmoved);
    free(g_objdirty);
    free(g_objgpu);
    g_objgpu = NULL;
    free(g_mpm);
    free(g_wmesh);
    free(g_dtex);
    free(g_drange);
    /* the particles', decals', eye's, shadow's */
    for (int i = 0; i < g_nptex; i++) {
        if (g_ptex[i].t) tex_delete(g_ptex[i].t);
        pt_mask_free(&g_ptex[i].mask);
        free(g_ptex[i].cell);
    }
    for (int k = 0; k < g_wnoise_n; k++)
        if (g_wnoise[k]) tex_delete(g_wnoise[k]);
    for (int i = 0; g_grs && i < g_ngrs; i++) {
        free((void *)g_grs[i].name);
        free((void *)g_grs[i].data);
    }
    free(g_grs);
    g_grs = NULL;
    g_ngrs = 0;
    level_state_reset();
}
