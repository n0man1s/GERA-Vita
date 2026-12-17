/* Level-cycle host harness: the Vita kernel / display / input calls GERA makes, on pthreads. Threads, semaphores and
 * mutexes are counted and stamped with the session that made them (a level's reader or loading-screen thread still
 * alive after its teardown is reported). The display's v-blank counter is virtual: the main thread's waits and swaps
 * advance it at once, so the game runs at its logical 30 fps as fast as the host allows. */
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/display.h>
#include <psp2/ctrl.h>
#include <psp2/touch.h>
#include <psp2/power.h>
#include <psp2/appmgr.h>
#include <psp2/audioout.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "host_track.h"

static pthread_t main_th;
__attribute__((constructor)) static void host_main_thread(void) { main_th = pthread_self(); }
static volatile int vcount;
extern int rq_on_render_thread(void) __attribute__((weak));   /* (the render thread presents in threaded mode: rq.h) */
void host_vblank(int n) {
    if (pthread_equal(pthread_self(), main_th) || (rq_on_render_thread && rq_on_render_thread())) __atomic_add_fetch(&vcount, n, __ATOMIC_SEQ_CST);
    else usleep(1000);
}

#define KMAX 256
typedef struct { int kind; int live; int sess; char name[32]; void *site;
                 SceKernelThreadEntry entry; pthread_t th; int started, ended, ret; void *argbuf;
                 pthread_mutex_t m; pthread_cond_t c; int count, max; } KObj;
enum { K_THREAD = 1, K_SEMA, K_MUTEX };
static KObj ko[KMAX];
static pthread_mutex_t kl = PTHREAD_MUTEX_INITIALIZER;
static SceUID k_new(int kind, const char *name, void *site) {
    pthread_mutex_lock(&kl);
    for (int i = 1; i < KMAX; i++) if (!ko[i].live && !ko[i].kind) {
        KObj *o = &ko[i]; memset(o, 0, sizeof *o);
        o->kind = kind; o->live = 1; o->sess = host_session; o->site = site;
        snprintf(o->name, sizeof o->name, "%s", name ? name : "?");
        pthread_mutex_init(&o->m, NULL); pthread_cond_init(&o->c, NULL);
        pthread_mutex_unlock(&kl); return 0x1000 + i;
    }
    pthread_mutex_unlock(&kl); fprintf(stderr, "host_sce: out of kernel objects\n"); abort();
}
static KObj *k_get(SceUID id, int kind, const char *fn) {
    int i = id - 0x1000;
    if (i <= 0 || i >= KMAX || !ko[i].live || ko[i].kind != kind) { host_problem("%s on a dead or wrong object %#x", fn, id); return NULL; }
    return &ko[i];
}
int host_kobj_report(int sess) {
    static const char *kn[] = { "", "thread", "semaphore", "mutex" };
    int c = 0;
    for (int i = 1; i < KMAX; i++) {
        KObj *o = &ko[i];
        if (!o->live || (sess >= 0 && o->sess != sess)) continue;
        if (o->kind == K_THREAD && o->ended) continue;   /* (ended and never deleted: counted below) */
        c++;
        printf("  kernel %s \"%s\" (session %d) still live%s\n", kn[o->kind], o->name, o->sess, o->kind == K_THREAD && o->started ? ", running" : "");
    }
    for (int i = 1; i < KMAX; i++) {
        KObj *o = &ko[i];
        if (o->live && o->kind == K_THREAD && o->ended && (sess < 0 || o->sess == sess)) { c++; printf("  kernel thread \"%s\" (session %d) ended but not deleted\n", o->name, o->sess); }
    }
    return c;
}
static void *th_main(void *a) {
    KObj *o = a;
    int r = o->entry(o->argbuf ? (SceSize)o->count : 0, o->argbuf);
    pthread_mutex_lock(&o->m); o->ended = 1; o->ret = r; pthread_cond_broadcast(&o->c); pthread_mutex_unlock(&o->m);
    return NULL;
}
SceUID sceKernelCreateThread(const char *name, SceKernelThreadEntry entry, int prio, SceSize stack, SceUInt attr, int cpu, const SceKernelThreadOptParam *opt) {
    (void)prio; (void)stack; (void)attr; (void)cpu; (void)opt;
    SceUID id = k_new(K_THREAD, name, __builtin_return_address(0));
    ko[id - 0x1000].entry = entry; return id;
}
int sceKernelStartThread(SceUID id, SceSize len, void *argp) {
    KObj *o = k_get(id, K_THREAD, "sceKernelStartThread"); if (!o) return -1;
    if (len && argp) { o->argbuf = malloc(len); memcpy(o->argbuf, argp, len); o->count = (int)len; }
    o->started = 1;
    pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 8u << 20);
    pthread_create(&o->th, &at, th_main, o);
    return 0;
}
int sceKernelWaitThreadEnd(SceUID id, int *stat, SceUInt *timeout) {
    KObj *o = k_get(id, K_THREAD, "sceKernelWaitThreadEnd"); if (!o) return -1;
    (void)timeout;
    if (o->started) { pthread_join(o->th, NULL); o->started = 0; }
    if (stat) *stat = o->ret;
    return 0;
}
int sceKernelDeleteThread(SceUID id) {
    KObj *o = k_get(id, K_THREAD, "sceKernelDeleteThread"); if (!o) return -1;
    if (o->started && !o->ended) host_problem("sceKernelDeleteThread on the running thread \"%s\"", o->name);
    if (o->started) pthread_join(o->th, NULL);
    free(o->argbuf); o->live = 0; o->kind = 0; return 0;
}
int sceKernelChangeThreadCpuAffinityMask(SceUID id, int m) { (void)id; (void)m; return 0; }
int sceKernelChangeThreadPriority(SceUID id, int p) { (void)id; (void)p; return 0; }
SceUID sceKernelGetThreadId(void) { return 1; }
int sceKernelGetThreadInfo(SceUID id, SceKernelThreadInfo *i) { (void)id; memset(i, 0, sizeof *i); return 0; }
SceUID sceKernelCreateSema(const char *name, SceUInt attr, int init, int max, SceKernelSemaOptParam *opt) {
    (void)attr; (void)opt;
    SceUID id = k_new(K_SEMA, name, __builtin_return_address(0));
    ko[id - 0x1000].count = init; ko[id - 0x1000].max = max; return id;
}
int sceKernelDeleteSema(SceUID id) { KObj *o = k_get(id, K_SEMA, "sceKernelDeleteSema"); if (!o) return -1; o->live = 0; o->kind = 0; return 0; }
int sceKernelWaitSema(SceUID id, int n, SceUInt *timeout) {
    KObj *o = k_get(id, K_SEMA, "sceKernelWaitSema"); if (!o) return -1;
    pthread_mutex_lock(&o->m);
    int r = 0;
    if (timeout) {
        struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
        uint64_t ns = (uint64_t)ts.tv_nsec + (uint64_t)*timeout * 1000; ts.tv_sec += ns / 1000000000; ts.tv_nsec = ns % 1000000000;
        while (o->count < n && !r) r = pthread_cond_timedwait(&o->c, &o->m, &ts);
        if (r) { pthread_mutex_unlock(&o->m); return 0x80028148; }   /* SCE_KERNEL_ERROR_WAIT_TIMEOUT */
    } else while (o->count < n) pthread_cond_wait(&o->c, &o->m);
    o->count -= n;
    pthread_mutex_unlock(&o->m); return 0;
}
int sceKernelPollSema(SceUID id, int n) {
    KObj *o = k_get(id, K_SEMA, "sceKernelPollSema"); if (!o) return -1;
    pthread_mutex_lock(&o->m); int ok = o->count >= n; if (ok) o->count -= n; pthread_mutex_unlock(&o->m);
    return ok ? 0 : 0x80028149;
}
int sceKernelSignalSema(SceUID id, int n) {
    KObj *o = k_get(id, K_SEMA, "sceKernelSignalSema"); if (!o) return -1;
    pthread_mutex_lock(&o->m); o->count += n; pthread_cond_broadcast(&o->c); pthread_mutex_unlock(&o->m); return 0;
}
SceUID sceKernelCreateMutex(const char *name, SceUInt attr, int init, SceKernelMutexOptParam *opt) {
    (void)attr; (void)opt; SceUID id = k_new(K_MUTEX, name, __builtin_return_address(0)); ko[id - 0x1000].count = init; return id;
}
int sceKernelDeleteMutex(SceUID id) { KObj *o = k_get(id, K_MUTEX, "sceKernelDeleteMutex"); if (!o) return -1; o->live = 0; o->kind = 0; return 0; }
int sceKernelLockMutex(SceUID id, int n, unsigned int *timeout) {
    (void)timeout; KObj *o = k_get(id, K_MUTEX, "sceKernelLockMutex"); if (!o) return -1;
    pthread_mutex_lock(&o->m); while (o->count > 0 && !pthread_equal(o->th, pthread_self())) pthread_cond_wait(&o->c, &o->m);
    o->count += n; o->th = pthread_self(); pthread_mutex_unlock(&o->m); return 0;
}
int sceKernelUnlockMutex(SceUID id, int n) {
    KObj *o = k_get(id, K_MUTEX, "sceKernelUnlockMutex"); if (!o) return -1;
    pthread_mutex_lock(&o->m); o->count -= n; if (o->count <= 0) { o->count = 0; pthread_cond_broadcast(&o->c); } pthread_mutex_unlock(&o->m); return 0;
}
int sceKernelDelayThread(SceUInt us) { usleep(us > 20000 ? 20000 : us); return 0; }
SceUInt64 sceKernelGetProcessTimeWide(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (SceUInt64)ts.tv_sec * 1000000u + (SceUInt64)ts.tv_nsec / 1000u;
}
int sceKernelExitProcess(int res) { host_exit(res); exit(res); }
int sceAppMgrLoadExec(const char *path, char *const argv[], const SceAppMgrExecOptParam *opt) {
    (void)opt; printf("[host] sceAppMgrLoadExec(%s", path);
    for (int i = 0; argv && argv[i]; i++) printf(" %s", argv[i]);
    printf(")\n"); host_problem("the app relaunched itself (sceAppMgrLoadExec)"); host_exit(0); exit(0);
}
/* as the Vita's: 16 bits, so it wraps; started 600 v-blanks short of the wrap so
 * every host run crosses it within its first ~300 frames */
int sceDisplayGetVcount(void) { return (vcount + 65536 - 600) & 0xFFFF; }
int sceDisplayWaitVblankStart(void) { host_vblank(1); return 0; }
int sceDisplayWaitVblankStartMulti(unsigned int n) { host_vblank((int)n); return 0; }
int sceDisplayGetRefreshRate(float *hz) { *hz = 59.94f; return 0; }
int sceDisplaySetFrameBuf(const SceDisplayFrameBuf *f, SceDisplaySetBufSync s) { (void)f; (void)s; return 0; }
uint32_t host_pad;
/* HOST_STICK (tests): "f0-f1:lx,ly,rx,ry,buttons;..." - over the reads f0..f1 (one read a frame) the sticks (0..255) and
 * the buttons (hex, or-ed with host_pad) as given; outside every range the sticks centred */
int sceCtrlPeekBufferPositive(int port, SceCtrlData *d, int n) {
    static int reads; static const char *st; static int st_init;
    if (!st_init) { st_init = 1; st = getenv("HOST_STICK"); }
    (void)port; memset(d, 0, sizeof *d * (size_t)n);
    d->lx = d->ly = d->rx = d->ry = 128; d->buttons = host_pad;
    for (const char *p = st; p && *p; ) {
        int f0, f1, lx, ly, rx, ry; unsigned b = 0;
        if (sscanf(p, "%d-%d:%d,%d,%d,%d,%x", &f0, &f1, &lx, &ly, &rx, &ry, &b) >= 6 && reads >= f0 && reads <= f1) {
            d->lx = (uint8_t)lx; d->ly = (uint8_t)ly; d->rx = (uint8_t)rx; d->ry = (uint8_t)ry; d->buttons |= b;
            break;
        }
        p = strchr(p, ';'); if (p) p++;
    }
    reads++;
    return n;
}
int sceCtrlSetSamplingMode(SceCtrlPadInputMode m) { (void)m; return 0; }
int sceTouchPeek(SceUInt32 port, SceTouchData *d, SceUInt32 n) { (void)port; memset(d, 0, sizeof *d * n); return (int)n; }
int sceTouchSetSamplingState(SceUInt32 port, SceTouchSamplingState s) { (void)port; (void)s; return 0; }
int sceTouchGetPanelInfo(SceUInt32 port, SceTouchPanelInfo *pi) { (void)port; memset(pi, 0, sizeof *pi); return -1; }
int scePowerGetArmClockFrequency(void) { return 333; }
int scePowerGetBusClockFrequency(void) { return 222; }
int scePowerGetGpuClockFrequency(void) { return 111; }
int scePowerGetGpuXbarClockFrequency(void) { return 111; }
int sceAudioOutOpenPort(SceAudioOutPortType t, int len, int freq, SceAudioOutMode m) { (void)t; (void)len; (void)freq; (void)m; return 1; }
int sceAudioOutReleasePort(int p) { (void)p; return 0; }
int sceAudioOutOutput(int p, const void *buf) { (void)p; (void)buf; usleep(5000); return 0; }
int sceAudioOutSetVolume(int p, SceAudioOutChannelFlag f, int *v) { (void)p; (void)f; (void)v; return 0; }
