/* GERA: the GPU profiler (see gpuprof.h). Original GERA code. */
#include "core/gpuprof.h"
#ifdef GERA_GPUPROF
#include <string.h>
#include <psp2/gxm.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#include <vitaGL.h>

#define GP_NLAB 48
#define GP_RING 256
static const char *g_lab[GP_NLAB];
static volatile int g_nlab;
static volatile const char *g_cur = "start", *g_tag;
typedef struct {
    uint64_t sub;
    volatile uint32_t *addr;
    uint32_t val;
    int lab, frame;
} GpScene;
static GpScene g_ring[GP_RING];
static volatile uint32_t g_head, g_tail;
/* the poller's sums (exchanged by the report) */
static uint64_t g_busy[GP_NLAB], g_busy_all, g_lat_sum, g_frag_max;
static uint32_t g_nsc[GP_NLAB], g_ndone, g_lat_max, g_dropped, g_untimed;
static uint64_t g_last_done;
/* the main thread's (draws, CPU waits in GXM) */
static uint32_t g_draws[GP_NLAB], g_idx[GP_NLAB];
static uint64_t g_wait_begin, g_wait_queue;
static uint32_t g_wait_begin_max, g_wait_queue_max;
static uint32_t g_pollers_core;
/* per frame (a ring of 256 by frame number): the scenes' GPU time, count, the first 8 by label */
#define GP_FR 256
typedef struct {
    int frame;
    uint32_t busy, n;
    uint16_t lab[16];
    uint32_t us[16];
} GpFrame; /* (the first 16 scenes)*/
static GpFrame g_fr[GP_FR];
/* the main thread's frame; the frame of the last scene done */
static volatile int g_cur_frame = -1, g_done_frame = -1;
static uint32_t g_nprog, g_prog_us, g_ntex, g_tex_us; /* this frame's (main thread and vitaGL's on it) */

static int lab_index(const char *l) { /* (the main thread only adds labels) */
    int n = g_nlab;
    for (int i = 0; i < n; i++)
        if (g_lab[i] == l) return i;
    if (n == GP_NLAB) return GP_NLAB - 1;
    g_lab[n] = l;
    __sync_synchronize();
    g_nlab = n + 1;
    return n;
}
void gp_section(const char *label) {
    g_cur = label;
}
void gp_tag_next_scene(const char *label) {
    g_tag = label;
}

int __real_sceGxmEndScene(SceGxmContext *c, const SceGxmNotification *vn, const SceGxmNotification *fn);
int __wrap_sceGxmEndScene(SceGxmContext *c, const SceGxmNotification *vn, const SceGxmNotification *fn) {
    uint64_t t = sceKernelGetProcessTimeWide();
    const char *l = (const char *)(g_tag ? g_tag : g_cur);
    g_tag = NULL;
    int r = __real_sceGxmEndScene(c, vn, fn);
    if (r < 0 || !fn || !fn->address) {
        g_untimed++;
        return r;
    }
    uint32_t h = g_head;
    if (h - g_tail >= GP_RING) {
        g_dropped++;
        return r;
    }
    GpScene *s = &g_ring[h % GP_RING];
    s->sub = t;
    s->addr = fn->address;
    s->val = fn->value;
    s->lab = lab_index(l);
    s->frame = g_cur_frame;
    __sync_synchronize();
    g_head = h + 1;
    return r;
}
int __real_sceGxmBeginScene(SceGxmContext *c, unsigned int fl, const SceGxmRenderTarget *rt,
                            const SceGxmValidRegion *vr, SceGxmSyncObject *vs, SceGxmSyncObject *fs,
                            const SceGxmColorSurface *cs, const SceGxmDepthStencilSurface *ds);
int __wrap_sceGxmBeginScene(SceGxmContext *c, unsigned int fl, const SceGxmRenderTarget *rt,
                            const SceGxmValidRegion *vr, SceGxmSyncObject *vs, SceGxmSyncObject *fs,
                            const SceGxmColorSurface *cs, const SceGxmDepthStencilSurface *ds) {
    uint64_t t = sceKernelGetProcessTimeWide();
    int r = __real_sceGxmBeginScene(c, fl, rt, vr, vs, fs, cs, ds);
    uint32_t d = (uint32_t)(sceKernelGetProcessTimeWide() - t);
    g_wait_begin += d;
    if (d > g_wait_begin_max) g_wait_begin_max = d;
    return r;
}
int __real_sceGxmDisplayQueueAddEntry(SceGxmSyncObject *o, SceGxmSyncObject *n, const void *cb);
int __wrap_sceGxmDisplayQueueAddEntry(SceGxmSyncObject *o, SceGxmSyncObject *n, const void *cb) {
    uint64_t t = sceKernelGetProcessTimeWide();
    int r = __real_sceGxmDisplayQueueAddEntry(o, n, cb);
    uint32_t d = (uint32_t)(sceKernelGetProcessTimeWide() - t);
    g_wait_queue += d;
    if (d > g_wait_queue_max) g_wait_queue_max = d;
    return r;
}
/* the game's draw calls (main.c and the modules; vitaGL's own internal draws are not wrapped) */
void __real_glDrawElements(GLenum m, GLsizei n, GLenum ty, const void *p);
void __wrap_glDrawElements(GLenum m, GLsizei n, GLenum ty, const void *p) {
    int i = lab_index((const char *)g_cur);
    g_draws[i]++;
    g_idx[i] += (uint32_t)n;
    __real_glDrawElements(m, n, ty, p);
}
void __real_glDrawArrays(GLenum m, GLint f, GLsizei n);
void __wrap_glDrawArrays(GLenum m, GLint f, GLsizei n) {
    int i = lab_index((const char *)g_cur);
    g_draws[i]++;
    g_idx[i] += (uint32_t)n;
    __real_glDrawArrays(m, f, n);
}

void gp_frame(int frame) {
    g_cur_frame = frame;
}
int gp_frame_gpu(int frame, uint32_t *busy_us, int *nsc, char *desc, int len) {
    if (g_done_frame <= frame || frame < 0) return 0; /* (a later frame's scene done: all of this one's are) */
    __sync_synchronize();
    const GpFrame *F = &g_fr[frame % GP_FR];
    if (F->frame != frame) {
        *busy_us = 0;
        *nsc = 0;
        if (len) desc[0] = 0;
        return 1;
    }
    *busy_us = F->busy;
    *nsc = (int)F->n;
    int o = 0;
    if (len) desc[0] = 0;
    for (uint32_t i = 0; i < F->n && i < 16 && o < len - 1; i++) {
        int k = snprintf(desc + o, (size_t)(len - o), "%s%s %.1f", i ? "; " : "", g_lab[F->lab[i]], F->us[i] / 1000.0);
        if (k < 0) break;
        o += k;
    }
    return 1;
}
void gp_frame_cpu(uint32_t *np, uint32_t *pu, uint32_t *nt, uint32_t *tu) {
    *np = g_nprog;
    *pu = g_prog_us;
    *nt = g_ntex;
    *tu = g_tex_us;
    g_nprog = g_prog_us = g_ntex = g_tex_us = 0;
}
/* vitaGL's shader patcher: a program made for a new blend / vertex format (the first draw with it) */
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
    g_nprog++;
    g_prog_us += (uint32_t)(sceKernelGetProcessTimeWide() - t);
    return r;
}
int __real_sceGxmShaderPatcherCreateVertexProgram(SceGxmShaderPatcher *sp, SceGxmShaderPatcherId id,
                                                  const SceGxmVertexAttribute *a, unsigned int na,
                                                  const SceGxmVertexStream *st, unsigned int ns,
                                                  SceGxmVertexProgram **out);
int __wrap_sceGxmShaderPatcherCreateVertexProgram(SceGxmShaderPatcher *sp, SceGxmShaderPatcherId id,
                                                  const SceGxmVertexAttribute *a, unsigned int na,
                                                  const SceGxmVertexStream *st, unsigned int ns,
                                                  SceGxmVertexProgram **out) {
    uint64_t t = sceKernelGetProcessTimeWide();
    int r = __real_sceGxmShaderPatcherCreateVertexProgram(sp, id, a, na, st, ns, out);
    g_nprog++;
    g_prog_us += (uint32_t)(sceKernelGetProcessTimeWide() - t);
    return r;
}
/* the game's texture uploads */
void __real_glTexImage2D(GLenum t, GLint l, GLint inf, GLsizei w, GLsizei h, GLint b, GLenum f, GLenum ty,
                         const void *d);
void __wrap_glTexImage2D(GLenum t, GLint l, GLint inf, GLsizei w, GLsizei h, GLint b, GLenum f, GLenum ty,
                         const void *d) {
    uint64_t t0 = sceKernelGetProcessTimeWide();
    __real_glTexImage2D(t, l, inf, w, h, b, f, ty, d);
    g_ntex++;
    g_tex_us += (uint32_t)(sceKernelGetProcessTimeWide() - t0);
}
void __real_glCompressedTexImage2D(GLenum t, GLint l, GLenum inf, GLsizei w, GLsizei h, GLint b, GLsizei n,
                                   const void *d);
void __wrap_glCompressedTexImage2D(GLenum t, GLint l, GLenum inf, GLsizei w, GLsizei h, GLint b, GLsizei n,
                                   const void *d) {
    uint64_t t0 = sceKernelGetProcessTimeWide();
    __real_glCompressedTexImage2D(t, l, inf, w, h, b, n, d);
    g_ntex++;
    g_tex_us += (uint32_t)(sceKernelGetProcessTimeWide() - t0);
}

static int gp_poller(SceSize args, void *argp) {
    (void)args;
    (void)argp;
    for (;;) {
        uint32_t t = g_tail;
        if (t == g_head) {
            sceKernelDelayThread(200);
            continue;
        }
        __sync_synchronize();
        GpScene *s = &g_ring[t % GP_RING];
        if ((int32_t)(*s->addr - s->val) < 0) {
            sceKernelDelayThread(100);
            continue;
        }
        uint64_t now = sceKernelGetProcessTimeWide();
        uint64_t start = s->sub > g_last_done ? s->sub : g_last_done;
        uint64_t busy = now > start ? now - start : 0;
        g_last_done = now;
        __atomic_fetch_add(&g_busy[s->lab], busy, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_nsc[s->lab], 1, __ATOMIC_RELAXED);
        __atomic_fetch_add(&g_busy_all, busy, __ATOMIC_RELAXED);
        uint32_t lat = (uint32_t)(now - s->sub);
        __atomic_fetch_add(&g_lat_sum, (uint64_t)lat, __ATOMIC_RELAXED);
        if (lat > g_lat_max) g_lat_max = lat;
        if (busy > g_frag_max) g_frag_max = busy;
        __atomic_fetch_add(&g_ndone, 1, __ATOMIC_RELAXED);
        if (s->frame >= 0) { /* the frame's record (a new frame number resets its slot) */
            GpFrame *F = &g_fr[s->frame % GP_FR];
            if (F->frame != s->frame) {
                F->frame = s->frame;
                F->busy = 0;
                F->n = 0;
            }
            if (F->n < 16) {
                F->lab[F->n] = (uint16_t)s->lab;
                F->us[F->n] = (uint32_t)busy;
            }
            F->busy += (uint32_t)busy;
            F->n++;
            __sync_synchronize();
            g_done_frame = s->frame;
        }
        __sync_synchronize();
        g_tail = t + 1;
    }
    return 0;
}
void gp_init(void) {
    static int done;
    if (done) return;
    done = 1;
    /* core 3 (CapUnlocker) keeps the 100-200 us polling off the game's cores; else no affinity */
    SceUID th = sceKernelCreateThread("gera_gpu", gp_poller, 0x10000100 - 16, 0x2000, 0, 0x80000, NULL);
    g_pollers_core = 3;
    if (th < 0) {
        th = sceKernelCreateThread("gera_gpu", gp_poller, 0x10000100 - 16, 0x2000, 0, 0, NULL);
        g_pollers_core = 9;
    }
    if (th >= 0 && sceKernelStartThread(th, 0, NULL) < 0) g_pollers_core = 0;
}
void gp_report(FILE *f, int n, double win_us) {
    if (!f || n <= 0) return;
    uint64_t busy = __atomic_exchange_n(&g_busy_all, 0, __ATOMIC_RELAXED),
             ls = __atomic_exchange_n(&g_lat_sum, 0, __ATOMIC_RELAXED);
    uint32_t nd = __atomic_exchange_n(&g_ndone, 0, __ATOMIC_RELAXED), lm = g_lat_max;
    uint64_t fm = g_frag_max;
    g_lat_max = 0;
    g_frag_max = 0;
    fprintf(
        f,
        " GPU: busy %.2f ms/frame (%.0f%% of the window), %.2f scenes/frame, scene latency mean %.2f ms max %.2f ms, longest scene "
        "%.2f ms, pending %u, dropped %u, untimed %u; poller %s; CPU blocked in sceGxmBeginScene %.2f ms/frame (max %.2f), in "
        "DisplayQueueAddEntry %.2f ms/frame (max %.2f); GPU ms/frame by the section a scene ended in (scenes/frame):",
        busy / 1000.0 / n, win_us > 0 ? 100.0 * busy / win_us : 0.0, (double)nd / n, nd ? ls / 1000.0 / nd : 0.0,
        lm / 1000.0, fm / 1000.0, (unsigned)(g_head - g_tail), (unsigned)g_dropped, (unsigned)g_untimed,
        g_pollers_core == 3   ? "core 3"
        : g_pollers_core == 9 ? "any core"
                              : "NOT RUNNING",
        g_wait_begin / 1000.0 / n, g_wait_begin_max / 1000.0, g_wait_queue / 1000.0 / n, g_wait_queue_max / 1000.0);
    g_wait_begin = g_wait_queue = 0;
    g_wait_begin_max = g_wait_queue_max = 0;
    g_dropped = g_untimed = 0;
    int nl = g_nlab;
    for (int i = 0; i < nl; i++) {
        uint64_t b = __atomic_exchange_n(&g_busy[i], 0, __ATOMIC_RELAXED);
        uint32_t c = __atomic_exchange_n(&g_nsc[i], 0, __ATOMIC_RELAXED);
        if (c) fprintf(f, " %s %.2f (%.2f);", g_lab[i], b / 1000.0 / n, (double)c / n);
    }
    fprintf(f, " | draws by section (draws/frame, k indices/frame):");
    for (int i = 0; i < nl; i++) {
        if (g_draws[i]) fprintf(f, " %s %.0f / %.1f;", g_lab[i], (double)g_draws[i] / n, g_idx[i] / 1000.0 / n);
        g_draws[i] = g_idx[i] = 0;
    }
    fprintf(f, " |");
}
#endif
