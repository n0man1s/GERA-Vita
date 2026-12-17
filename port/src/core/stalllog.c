/* the stall / freeze log (GERA_STALL_LOG builds): see stalllog.h */
#include "core/stalllog.h"
#ifdef GERA_STALL_LOG
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <malloc.h>
#include <vitaGL.h>
#include "core/framepace.h"

#define ST_DIR         "ux0:data/GERA/"
#define ST_STALL_US    150000u /* a main-thread present gap this long is a STALL line */
#define ST_SAMPLE_US   100000u /* past this, the main thread is sampled every poll */
#define ST_POLL_US     10000u
#define ST_SUSPEND_US  500000u   /* a poll this late: the app was suspended (PS button, sleep), not a stall */
#define ST_WAIT_LOG_US 1000000u  /* a gap covered by the loading screen / a movie: one short line from this long */
#define ST_LONG_US     60000000u /* ... and a full report from this long */

volatile uint32_t gera_beat_main, gera_beat_aux;

/* the modules' watchdog marks (GERA_WD: eagl_char.c, eagl_npcsm.c, eagl_hk.c) */
extern volatile const char *eagl_wd_sol, *eagl_wd_sub, *eagl_wd_ai, *eagl_wd_hk;
extern volatile unsigned eagl_wd_ai_n, eagl_wd_hk_steps;
extern volatile int eagl_wd_hk_a, eagl_wd_hk_b, eagl_wd_hk_nq;
/* SceLibKernel exports with no SDK prototype (SceKernelCondInfo is in psp2common; the lw mutex record as the kernel's)
 */
int sceKernelGetCondInfo(SceUID cond, SceKernelCondInfo *info);
int sceKernelGetLwMutexInfoById(SceUID lwmtx, void *info);

static SceUID g_fd = -1, g_main = -1;
static volatile const char *volatile *g_where;
static volatile int *g_frame;

/* ---- every thread (sceKernelCreateThread wrapped at the link: -Wl,--wrap=sceKernelCreateThread) */
#define ST_NTH 128
static volatile SceUID g_th[ST_NTH];
static volatile int g_th_lock;
SceUID __real_sceKernelCreateThread(const char *name, SceKernelThreadEntry entry, int prio, SceSize stack, SceUInt attr,
                                    int cpu, const SceKernelThreadOptParam *opt);
static void th_add(SceUID u) {
    while (__atomic_exchange_n(&g_th_lock, 1, __ATOMIC_ACQUIRE)) sceKernelDelayThread(100);
    int slot = -1;
    for (int i = 0; i < ST_NTH && slot < 0; i++)
        if (g_th[i] <= 0) slot = i;
    for (int i = 0; i < ST_NTH && slot < 0; i++) { /* full: a thread that is gone */
        SceKernelThreadInfo ti;
        memset(&ti, 0, sizeof ti);
        ti.size = sizeof ti;
        if (sceKernelGetThreadInfo(g_th[i], &ti) < 0) slot = i;
    }
    if (slot >= 0) g_th[slot] = u;
    __atomic_store_n(&g_th_lock, 0, __ATOMIC_RELEASE);
}
SceUID __wrap_sceKernelCreateThread(const char *name, SceKernelThreadEntry entry, int prio, SceSize stack, SceUInt attr,
                                    int cpu, const SceKernelThreadOptParam *opt) {
    SceUID u = __real_sceKernelCreateThread(name, entry, prio, stack, attr, cpu, opt);
    if (u >= 0) th_add(u);
    return u;
}

/* ---- the text: only the watcher writes it (no malloc, no floating point: the main thread may hold newlib's locks) */
#define ST_TXT      (256 * 1024)
#define ST_FLUSH_AT (48 * 1024)
static char g_txt[ST_TXT];
static uint32_t g_ntxt, g_lost;
static void out(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void out(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    uint32_t room = ST_TXT - g_ntxt;
    int n = room > 1 ? vsnprintf(g_txt + g_ntxt, room, fmt, ap) : -1;
    va_end(ap);
    if (n < 0 || (uint32_t)n >= room) {
        g_lost++;
        g_txt[g_ntxt] = 0;
        return;
    } /* (dropped whole) */
    g_ntxt += (uint32_t)n;
}
static void flush(void) {
    if (g_fd < 0) {
        g_ntxt = 0;
        return;
    }
    if (g_lost) {
        char b[64];
        int n = snprintf(b, sizeof b, "(stall.log: %u lines dropped, the buffer was full)\n", (unsigned)g_lost);
        g_lost = 0;
        if (g_ntxt + (uint32_t)n < ST_TXT) {
            memcpy(g_txt + g_ntxt, b, (size_t)n);
            g_ntxt += (uint32_t)n;
        }
    }
    if (g_ntxt) {
        sceIoWrite(g_fd, g_txt, g_ntxt);
        sceIoSyncByFd(g_fd, 0);
    }
    g_ntxt = 0;
}
static uint64_t now_us(void) {
    return sceKernelGetProcessTimeWide();
}
#define SEC(t) (unsigned)((t) / 1000000u), (unsigned)((t) / 10000u % 100u) /* "%u.%02u s" */
static const char *or_dash(volatile const char *s) {
    return s ? (const char *)s : "-";
}
static void copy_name(char *d, size_t n, volatile const char *s) { /* (a soldier's name: level data, may be freed) */
    size_t i = 0;
    if (s)
        for (; i + 1 < n && s[i]; i++) d[i] = (s[i] >= 32 && s[i] < 127) ? s[i] : '?';
    d[i] = 0;
}

/* a wait object by name; a mutex's / lw mutex's owner thread by name */
static void thread_name(SceUID u, char *d, size_t n) {
    SceKernelThreadInfo ti;
    memset(&ti, 0, sizeof ti);
    ti.size = sizeof ti;
    if (u > 0 && sceKernelGetThreadInfo(u, &ti) >= 0)
        snprintf(d, n, "%.31s", ti.name);
    else
        snprintf(d, n, "%x", (unsigned)u);
}
static void wait_obj(SceUID w, char *d, size_t n) {
    d[0] = 0;
    if (w <= 0) return;
    char own[40];
    SceKernelSemaInfo si;
    memset(&si, 0, sizeof si);
    si.size = sizeof si;
    SceKernelMutexInfo mi;
    memset(&mi, 0, sizeof mi);
    mi.size = sizeof mi;
    SceKernelEventFlagInfo ei;
    memset(&ei, 0, sizeof ei);
    ei.size = sizeof ei;
    SceKernelCondInfo ci;
    memset(&ci, 0, sizeof ci);
    ci.size = sizeof ci;
    /* SceKernelLwMutexInfo: size, id, name[32], attr, work, init, count, owner, waiting */
    uint32_t lw[64];
    memset(lw, 0, sizeof lw);
    lw[0] = 0x40;
    if (sceKernelGetSemaInfo(w, &si) >= 0)
        snprintf(d, n, "sema %.31s (count %d, waiting %d)", si.name, si.currentCount, si.numWaitThreads);
    else if (sceKernelGetMutexInfo(w, &mi) >= 0) {
        thread_name(mi.currentOwnerId, own, sizeof own);
        snprintf(d, n, "mutex %.31s (owner %s, count %d, waiting %d)", mi.name, own, mi.currentCount,
                 mi.numWaitThreads);
    } else if (sceKernelGetEventFlagInfo(w, &ei) >= 0)
        snprintf(d, n, "evf %.31s (bits %x, waiting %d)", ei.name, (unsigned)ei.currentPattern, ei.numWaitThreads);
    else if (sceKernelGetCondInfo(w, &ci) >= 0)
        snprintf(d, n, "cond %.31s (mutex %x, waiting %d)", ci.name, (unsigned)ci.mutexId, ci.numWaitThreads);
    else if (sceKernelGetLwMutexInfoById(w, lw) >= 0) {
        char nm[33];
        memcpy(nm, &lw[2], 32);
        nm[32] = 0;
        thread_name((SceUID)lw[13], own, sizeof own);
        snprintf(d, n, "lwmutex %s (owner %s, count %d, waiting %u)", nm, own, (int)lw[12], (unsigned)lw[14]);
    }
}

/* ---- every thread's state (a freeze, a long wait): the first pass keeps each one's run clocks, the second prints */
static uint64_t g_run0[ST_NTH + 1];
static void threads(int second) {
    for (int i = -1; i < ST_NTH; i++) {
        SceUID u = i < 0 ? g_main : g_th[i];
        if (u <= 0 || (i >= 0 && u == g_main)) continue;
        SceKernelThreadInfo ti;
        memset(&ti, 0, sizeof ti);
        ti.size = sizeof ti;
        if (sceKernelGetThreadInfo(u, &ti) < 0) continue;
        uint64_t *r0 = &g_run0[i + 1];
        if (!second) {
            *r0 = (uint64_t)ti.runClocks;
            continue;
        }
        char wo[112];
        wo[0] = 0;
        if (ti.status == SCE_THREAD_WAITING) wait_obj(ti.waitId, wo, sizeof wo);
        out("  %-24.31s status %x prio %x cpu %d (mask %x) wait type %x id %x%s%s; ran %u ms of the last second, %u ms in all\n",
            ti.name, (unsigned)ti.status, (unsigned)ti.currentPriority, (int)ti.currentCpuId,
            (unsigned)ti.currentCpuAffinityMask, (unsigned)ti.waitType, (unsigned)ti.waitId, wo[0] ? ": " : "", wo,
            (unsigned)(((uint64_t)ti.runClocks - *r0) / 1000u), (unsigned)((uint64_t)ti.runClocks / 1000u));
    }
}

/* ---- what the main thread did during a gap: 10 ms samples grouped */
#define ST_NG 24
typedef struct {
    volatile const char *where, *sub, *ai, *hk;
    uint32_t st, wt;
    SceUID wid;
    int n;
    char sol[24];
} Group;
static Group g_grp[ST_NG];
static int g_ngrp, g_nother;
static uint64_t g_run_gap0;
static uint32_t g_pre0;
static int g_have0;
static void gap_reset(void) {
    g_ngrp = g_nother = 0;
    g_have0 = 0;
}
static void sample(void) {
    SceKernelThreadInfo ti;
    memset(&ti, 0, sizeof ti);
    ti.size = sizeof ti;
    if (sceKernelGetThreadInfo(g_main, &ti) < 0) return;
    if (!g_have0) {
        g_have0 = 1;
        g_run_gap0 = (uint64_t)ti.runClocks;
        g_pre0 = ti.threadPreemptCount;
    }
    Group k;
    memset(&k, 0, sizeof k);
    k.where = *g_where;
    k.sub = eagl_wd_sub;
    k.ai = eagl_wd_ai;
    k.hk = eagl_wd_hk;
    k.st = ti.status;
    k.wt = ti.status == SCE_THREAD_WAITING ? ti.waitType : 0;
    k.wid = ti.status == SCE_THREAD_WAITING ? ti.waitId : 0;
    for (int i = 0; i < g_ngrp; i++) {
        Group *g = &g_grp[i];
        if (g->where == k.where && g->sub == k.sub && g->ai == k.ai && g->hk == k.hk && g->st == k.st &&
            g->wt == k.wt && g->wid == k.wid) {
            g->n++;
            return;
        }
    }
    if (g_ngrp == ST_NG) {
        g_nother++;
        return;
    }
    k.n = 1;
    copy_name(k.sol, sizeof k.sol, eagl_wd_sub ? eagl_wd_sol : NULL);
    g_grp[g_ngrp++] = k;
}
static void groups(void) {
    for (int i = 0; i < g_ngrp; i++) {
        Group *g = &g_grp[i];
        char wo[112] = "";
        if (g->wid > 0) wait_obj(g->wid, wo, sizeof wo);
        out("  x%-3d %s", g->n, or_dash(g->where));
        if (g->sub) out(" [soldier %s: %s]", g->sol[0] ? g->sol : "-", or_dash(g->sub));
        if (g->ai) out(" [AI %s]", or_dash(g->ai));
        if (g->hk) out(" [physics %s]", or_dash(g->hk));
        if (g->st == SCE_THREAD_WAITING)
            out(" -- waiting (type %x, id %x%s%s)\n", (unsigned)g->wt, (unsigned)g->wid, wo[0] ? ": " : "", wo);
        else
            out(" -- %s\n", g->st == SCE_THREAD_RUNNING ? "running"
                            : g->st == SCE_THREAD_READY ? "ready (no CPU)"
                                                        : "other state");
    }
    if (g_nother) out("  x%-3d (other)\n", g_nother);
}
/* the main thread's CPU time and preemptions since the gap's first sample */
static void main_run(char *d, size_t n) {
    SceKernelThreadInfo ti;
    memset(&ti, 0, sizeof ti);
    ti.size = sizeof ti;
    if (!g_have0 || sceKernelGetThreadInfo(g_main, &ti) < 0) {
        d[0] = 0;
        return;
    }
    snprintf(d, n, "; main thread ran %u ms of it from the first sample, preempted %u times",
             (unsigned)(((uint64_t)ti.runClocks - g_run_gap0) / 1000u), (unsigned)(ti.threadPreemptCount - g_pre0));
}

/* ---- the main thread's events: level starts, memory lines, exit */
#define ST_NMEM 8
static struct {
    const char *when;
    char level[16];
    int session;
    uint32_t heap, arena, freeb, vram, ram, phy;
    int vc;
    uint32_t vce;
    uint64_t t;
} g_mem[ST_NMEM];
static volatile uint32_t g_mem_w, g_flush_req, g_exit_req, g_exit_ack;
static uint32_t g_mem_r;
static char g_level[16];
static int g_session = -1;
void stall_mem(const char *when) {
    struct mallinfo mi = mallinfo();
    uint32_t w = g_mem_w;
    if (w - g_mem_r >= ST_NMEM) return; /* (the watcher is behind: skip) */
    int k = (int)(w % ST_NMEM);
    g_mem[k].when = when;
    memcpy(g_mem[k].level, g_level, sizeof g_level);
    g_mem[k].session = g_session;
    g_mem[k].heap = (uint32_t)(mi.uordblks >> 10);
    g_mem[k].arena = (uint32_t)(mi.arena >> 10);
    g_mem[k].freeb = (uint32_t)(mi.fordblks >> 10);
    g_mem[k].vram = (uint32_t)(vglMemFree(VGL_MEM_VRAM) >> 10);
    g_mem[k].ram = (uint32_t)(vglMemFree(VGL_MEM_RAM) >> 10);
    g_mem[k].phy = (uint32_t)(vglMemFree(VGL_MEM_PHYCONT) >> 10);
    g_mem[k].vc = fp_vcount_raw();
    g_mem[k].vce = fp_vcount();
    g_mem[k].t = now_us();
    __atomic_store_n(&g_mem_w, w + 1, __ATOMIC_RELEASE);
}
void stall_session(const char *level, int session) {
    snprintf(g_level, sizeof g_level, "%s", level);
    g_session = session;
    stall_mem("session start");
    __atomic_store_n(&g_flush_req, 1, __ATOMIC_RELEASE);
}
void stall_exit(void) {
    if (g_main < 0) return;
    __atomic_store_n(&g_exit_req, 1, __ATOMIC_RELEASE);
    for (int i = 0; i < 100 && !g_exit_ack; i++) sceKernelDelayThread(10000);
}
static void events(void) {
    uint32_t w = __atomic_load_n(&g_mem_w, __ATOMIC_ACQUIRE);
    for (; g_mem_r != w; g_mem_r++) {
        int k = (int)(g_mem_r % ST_NMEM);
        out("[%u.%02u s] memory (%s, level %s, session %d): newlib heap %u KB in use, %u KB free in its %u KB arena; vitaGL free VRAM %u KB, RAM %u KB, phycont %u KB; v-count %d (carried on: %u)\n",
            SEC(g_mem[k].t), g_mem[k].when, g_mem[k].level, g_mem[k].session, (unsigned)g_mem[k].heap,
            (unsigned)g_mem[k].freeb, (unsigned)g_mem[k].arena, (unsigned)g_mem[k].vram, (unsigned)g_mem[k].ram,
            (unsigned)g_mem[k].phy, g_mem[k].vc, (unsigned)g_mem[k].vce);
    }
    if (__atomic_exchange_n(&g_flush_req, 0, __ATOMIC_ACQ_REL) || g_ntxt >= ST_FLUSH_AT) flush();
    if (g_exit_req && !g_exit_ack) {
        out("[%u.%02u s] exit\n", SEC(now_us()));
        flush();
        g_exit_ack = 1;
    }
}

static void head(const char *what, uint64_t t, uint64_t gap) {
    out("[%u.%02u s] %s %u ms (level %s, session %d, level frame %d)", SEC(t), what, (unsigned)(gap / 1000u), g_level,
        g_session, *g_frame);
}
static void report(const char *what, uint64_t t, uint64_t gap) { /* a freeze / long wait: everything */
    head(what, t, gap);
    out(": main thread's marks: section %s; soldier step %s; AI %s (%u calls); physics %s (bodies %d / %d, last triangle query %d, %u world steps)\n",
        or_dash(*g_where), or_dash(eagl_wd_sub), or_dash(eagl_wd_ai), (unsigned)eagl_wd_ai_n, or_dash(eagl_wd_hk),
        eagl_wd_hk_a, eagl_wd_hk_b, eagl_wd_hk_nq, (unsigned)eagl_wd_hk_steps);
    {
        char sol[24];
        copy_name(sol, sizeof sol, eagl_wd_sub ? eagl_wd_sol : NULL);
        if (sol[0]) out("  (soldier being updated: %s)\n", sol);
    }
    out("  the gap's main-thread samples (10 ms each):\n");
    groups();
    out("  threads (states now; CPU time over the second before):\n");
    threads(0);
    flush();
    sceKernelDelayThread(1000000);
    threads(1);
    flush();
}

static int watcher(SceSize args, void *argp) {
    (void)args;
    (void)argp;
    uint64_t t = now_us(), last = t, tm = t, ta = t;
    uint32_t bm = gera_beat_main, ba = gera_beat_aux;
    int lvl = 0, aux_in_gap = 0;
    static const uint32_t FREEZE_US[3] = { 3000000u, 10000000u, 30000000u };
    gap_reset();
    for (;;) {
        sceKernelDelayThread(ST_POLL_US);
        t = now_us();
        uint32_t m = gera_beat_main, a = gera_beat_aux;
        if (t - last > ST_SUSPEND_US) { /* suspended: start the gap over */
            out("[%u.%02u s] (the watcher slept %u ms: suspended? timing restarted)\n", SEC(t),
                (unsigned)((t - last) / 1000u));
            last = tm = ta = t;
            bm = m;
            ba = a;
            lvl = 0;
            aux_in_gap = 0;
            gap_reset();
            continue;
        }
        events();
        /* (a write in events() is not a suspension) */
        t = now_us();
        last = t;
        if (a != ba) {
            ba = a;
            ta = t;
            aux_in_gap = 1;
        }
        if (m != bm) { /* the main thread presented: the gap ends */
            uint64_t gap = t - tm;
            if (!aux_in_gap && gap >= ST_STALL_US) {
                char mr[96];
                main_run(mr, sizeof mr);
                head(lvl ? "END OF FREEZE after" : "STALL", t, gap);
                out("%s\n", mr);
                groups();
                if (lvl) flush();
            } else if (aux_in_gap && gap >= ST_WAIT_LOG_US) {
                head("WAIT (the loading screen / a movie on screen)", t, gap);
                out("\n");
            }
            bm = m;
            tm = t;
            lvl = 0;
            aux_in_gap = 0;
            gap_reset();
            continue;
        }
        uint64_t gap = t - tm;
        if (gap >= ST_SAMPLE_US) sample();
        if (t - ta >= FREEZE_US[0] && lvl < 3 && gap >= FREEZE_US[lvl] && t - ta >= FREEZE_US[lvl]) {
            report(lvl == 0 ? "FREEZE: nothing presented for" : "FREEZE: still nothing presented after", t, gap);
            lvl++;
#ifdef GERA_STALL_DUMP
            /* 30 s: a core dump of every thread (a .psp2dmp in ux0:data) */
            if (lvl == 3) {
                out("[%u.%02u s] forcing a crash for the core dump (GERA_STALL_DUMP)\n", SEC(now_us()));
                flush();
                sceIoClose(g_fd);
                g_fd = -1;
                *(volatile int *)0 = 0;
            }
#endif
            /* (the report's second) */
            t = now_us();
            last = t;
        } else if (aux_in_gap && lvl == 0 && gap >= ST_LONG_US) {
            report("LONG WAIT: the main thread has not presented (the loading screen / a movie on screen) for", t, gap);
            lvl = 3; /* (once per gap) */
            t = now_us();
            last = t;
        }
    }
    return 0;
}

void stall_boot(void) {
    sceIoRemove(ST_DIR "stall-prev.log");
    sceIoRename(ST_DIR "stall.log", ST_DIR "stall-prev.log");
    g_fd = sceIoOpen(ST_DIR "stall.log", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
    out("GERA stall / freeze log (build %s %s): STALL = the main thread presented nothing for >= %u ms; FREEZE = no thread presented for >= 3 s\n",
        __DATE__, __TIME__, ST_STALL_US / 1000u);
    flush();
}
void stall_start(volatile const char *volatile *where, volatile int *frame) {
    g_where = where;
    g_frame = frame;
    g_main = sceKernelGetThreadId();
    out("[%u.%02u s] start-up done; watcher on; v-count %d\n", SEC(now_us()), fp_vcount_raw());
    /* above the game's threads (the main thread 0xa0) so it runs while they are stuck; it sleeps 10 ms between polls */
    SceUID th =
        sceKernelCreateThread("gera_stallwd", watcher, 0x10000100 - 8, 0x4000, 0, SCE_KERNEL_CPU_MASK_USER_ALL, NULL);
    if (th < 0 || sceKernelStartThread(th, 0, NULL) < 0) {
        out("watcher thread not started (%x)\n", (unsigned)th);
        flush();
    }
}
#endif
