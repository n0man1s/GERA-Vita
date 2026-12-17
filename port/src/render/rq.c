/* GERA: the render queue -- vitaGL driven from a render thread (rq.h explains the model).
 *
 * The ring: words (uint32), one command after another, each starting with a header (opcode << 24 | its length in
 * words, the header included); a command never wraps (a PAD command fills the ring's end). The main thread (the only
 * producer) writes at w and publishes w every RQ_PUB_WORDS words and at every wait; the render thread (the only
 * consumer) replays up to the published position and publishes how far it has replayed (r) after each command's
 * vitaGL call has returned. Both sleep on a semaphore when they must wait; a flag + seq_cst on both sides means no
 * lost wake-up (each side stores its own flag / position, then loads the other's).
 *
 * The main thread may call vitaGL itself only when r == w (everything recorded has been replayed): the render thread
 * then touches nothing but the queue's own variables until more is published. Values a command needs are copied into
 * it when recorded, so the caller's memory can change right after the call returns (uniform arrays, glBufferData). */
#ifndef __vita__
#define _GNU_SOURCE /* (host test: pthread_getattr_np) */
#endif
#define RQ_IMPL
#include "render/rq.h"
#include "core/stalllog.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "core/bytes.h"
#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/display.h>
#else
#include <pthread.h>
#include <semaphore.h>
#include <time.h>
#endif

#ifndef RQ_RING_BYTES
#define RQ_RING_BYTES                                                                                                  \
    (4u << 20) /* 4 MB: a busy frame records ~0.3-1 MB, and the main thread is at most one frame ahead */
#endif
#define RQ_PUB_WORDS  1024 /* publish at least this often (4 KB) */
#define RQ_RPUB_WORDS 4096 /* the render thread's progress published at least this often */

/* ---------------------------------------------------------------- the OS layer (Vita / host test) */
#ifdef __vita__
typedef SceUID rq_sem_t;
static __attribute__((unused)) int sem_mk(rq_sem_t *s, const char *n) {
    *s = sceKernelCreateSema(n, 0, 0, 1, NULL);
    return *s < 0 ? -1 : 0;
}
static void sem_post1(rq_sem_t *s) {
    sceKernelSignalSema(*s, 1);
}
static void sem_wait1(rq_sem_t *s) {
    sceKernelWaitSema(*s, 1, NULL);
}
static uint64_t now_us(void) {
    return sceKernelGetProcessTimeWide();
}
#else
typedef sem_t rq_sem_t;
static int sem_mk(rq_sem_t *s, const char *n) {
    (void)n;
    return sem_init(s, 0, 0);
}
/* (max 1, as the Vita's) */
static void sem_post1(rq_sem_t *s) {
    int v = 0;
    sem_getvalue(s, &v);
    if (v < 1) sem_post(s);
}
static void sem_wait1(rq_sem_t *s) {
    while (sem_wait(s)) {
    }
}
static uint64_t now_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + t.tv_nsec / 1000;
}
#endif

#define LD(x)      __atomic_load_n(&(x), __ATOMIC_SEQ_CST)
#define ST(x, v)   __atomic_store_n(&(x), (v), __ATOMIC_SEQ_CST)
#define XCHG(x, v) __atomic_exchange_n(&(x), (v), __ATOMIC_SEQ_CST)

enum {
    OP_PAD = 1,
    OP_ENABLE,
    OP_DISABLE,
    OP_BLENDFUNC,
    OP_BLENDEQ,
    OP_DEPTHMASK,
    OP_DEPTHFUNC,
    OP_DEPTHRANGE,
    OP_COLORMASK,
    OP_STENCILFUNC,
    OP_STENCILOP,
    OP_STENCILMASK,
    OP_CLEARCOLOR,
    OP_CLEARSTENCIL,
    OP_CLEAR,
    OP_VIEWPORT,
    OP_POLYOFS,
    OP_CULLFACE,
    OP_FRONTFACE,
    OP_USEPROG,
    OP_ACTIVETEX,
    OP_BINDTEX,
    OP_TEXPARAMI,
    OP_TEXPARAMF,
    OP_BINDBUF,
    OP_BINDFB,
    OP_FBTEX2D,
    OP_ENATTR,
    OP_DISATTR,
    OP_ATTRPTR,
    OP_U1F,
    OP_U1I,
    OP_U2F,
    OP_U4F,
    OP_U3FV,
    OP_U4FV,
    OP_UM4FV,
    OP_DRAWEL,
    OP_DRAWARR,
    OP_BUFDATA,
    OP_BUFSUB,
    OP_DELBUF,
    OP_DELTEX,
    OP_SWAP,
    OP_VBLANK,
    OP_PRESENT,
    OP_CALL,
    OP_DSSTORE,
    OP_DSLOAD,
    OP_EXIT
};
#define HDR(op, n) ((uint32_t)(op) << 24 | (uint32_t)(n))
/* on the render thread (an rq_call's or a present's function calling a wrapped name): straight to vitaGL */
#define ON_RT()    ((uintptr_t)__builtin_frame_address(0) - R.rt_lo < R.rt_size)
#define DIRECT()   (ON_RT() || !R.threaded) /* (ON_RT first: the render thread never reads the main thread's flag) */

static struct {
    uint32_t *ring, cap, mask; /* cap words, a power of two */
    uint32_t w, pub_local;     /* (main) written, last published */
    uint32_t pub;              /* published write position (atomic) */
    uint32_t r;                /* replayed position (atomic; the render thread's) */
    uint32_t r_cache;          /* (main) r as last loaded: free space by it is never more than the truth */
    uintptr_t rt_lo, rt_size;  /* the render thread's stack (ON_RT) */
    uint32_t rc;               /* (render) replay position */
    int csleep, pwait;         /* (atomic) the render thread asleep / the main thread waiting */
    rq_sem_t csem, psem;
    uint32_t prec, pdone; /* presents recorded (main) / done (atomic, render) */
    int running, enabled, threaded, exit_req;
    int uid;
    uint32_t arr_buf, elem_buf; /* the bound GL_ARRAY_BUFFER / GL_ELEMENT_ARRAY_BUFFER, as recorded */
    RqStats st;                 /* (main) */
    uint64_t rt_busy_us;        /* (atomic, render) */
} R = { .enabled = 1, .uid = -1 };

#define PUTPTR(dst, p)                                                                                                 \
    do {                                                                                                               \
        uint32_t w_[2] = { 0, 0 };                                                                                     \
        memcpy(w_, &(p), sizeof(p));                                                                                   \
        memcpy((dst), w_, 8);                                                                                          \
    } while (0) /* 2 words */
static inline uint32_t float_bits(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

/* ---------------------------------------------------------------- the main thread's side */
static void wake_render(void) {
    if (LD(R.csleep) && XCHG(R.csleep, 0)) sem_post1(&R.csem);
}
static void publish(void) {
    ST(R.pub, R.w);
    R.pub_local = R.w;
    wake_render();
    R.r_cache = LD(R.r); /* (fresher free space, and the peak statistic) */
}
/* wait (asleep) until cond holds; the render thread posts psem after each progress while pwait is set */
#define WAIT_UNTIL(cond, acc)                                                                                          \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            uint64_t t0_ = now_us();                                                                                   \
            for (;;) {                                                                                                 \
                ST(R.pwait, 1);                                                                                        \
                if (cond) {                                                                                            \
                    ST(R.pwait, 0);                                                                                    \
                    break;                                                                                             \
                }                                                                                                      \
                sem_wait1(&R.psem);                                                                                    \
                if (cond) break;                                                                                       \
            }                                                                                                          \
            (acc) += now_us() - t0_;                                                                                   \
        }                                                                                                              \
    } while (0)

static void drain(uint64_t *acc) {
    publish();
    WAIT_UNTIL(LD(R.r) == R.w, *acc);
    R.r_cache = R.w;
}
/* n words at the write position (contiguous); the caller fills them and calls commit(n) */
static uint32_t *reserve(uint32_t n) {
    uint32_t off = R.w & R.mask;
    uint32_t need = off + n > R.cap ? R.cap - off + n : n;
    if (R.cap - (R.w - R.r_cache) < need) {
        R.r_cache = LD(R.r);
        if (R.cap - (R.w - R.r_cache) < need) {
            publish();
            WAIT_UNTIL(R.cap - (R.w - (R.r_cache = LD(R.r))) >= need, R.st.space_wait_us);
        }
    }
    if (off + n > R.cap) { /* the end of the ring: a PAD up to it */
        R.ring[off] = HDR(OP_PAD, R.cap - off);
        R.w += R.cap - off;
        off = 0;
    }
    return &R.ring[off];
}
static inline void commit(uint32_t n) {
    R.w += n;
    R.st.cmds++;
    R.st.words += n;
    uint32_t used = R.w - R.r_cache;
    if (used > R.st.ring_peak_words) R.st.ring_peak_words = used;
    if (R.w - R.pub_local >= RQ_PUB_WORDS) publish();
}
/* payload <= an eighth of the ring */
static inline int recordable(uint32_t bytes) {
    return bytes <= (R.cap / 8) * 4;
}

/* ---------------------------------------------------------------- the render thread */
static void replay(const uint32_t *c) {
    switch (c[0] >> 24) {
        case OP_PAD: break;
        case OP_ENABLE: glEnable(c[1]); break;
        case OP_DISABLE: glDisable(c[1]); break;
        case OP_BLENDFUNC: glBlendFunc(c[1], c[2]); break;
        case OP_BLENDEQ: glBlendEquation(c[1]); break;
        case OP_DEPTHMASK: glDepthMask((GLboolean)c[1]); break;
        case OP_DEPTHFUNC: glDepthFunc(c[1]); break;
        case OP_DEPTHRANGE: glDepthRangef(bits_float(c[1]), bits_float(c[2])); break;
        case OP_COLORMASK: glColorMask((GLboolean)c[1], (GLboolean)c[2], (GLboolean)c[3], (GLboolean)c[4]); break;
        case OP_STENCILFUNC: glStencilFunc(c[1], (GLint)c[2], c[3]); break;
        case OP_STENCILOP: glStencilOp(c[1], c[2], c[3]); break;
        case OP_STENCILMASK: glStencilMask(c[1]); break;
        case OP_CLEARCOLOR: glClearColor(bits_float(c[1]), bits_float(c[2]), bits_float(c[3]), bits_float(c[4])); break;
        case OP_CLEARSTENCIL: glClearStencil((GLint)c[1]); break;
        case OP_CLEAR: glClear(c[1]); break;
        case OP_VIEWPORT: glViewport((GLint)c[1], (GLint)c[2], (GLsizei)c[3], (GLsizei)c[4]); break;
        case OP_POLYOFS: glPolygonOffset(bits_float(c[1]), bits_float(c[2])); break;
        case OP_CULLFACE: glCullFace(c[1]); break;
        case OP_FRONTFACE: glFrontFace(c[1]); break;
        case OP_USEPROG: glUseProgram(c[1]); break;
        case OP_ACTIVETEX: glActiveTexture(c[1]); break;
        case OP_BINDTEX: glBindTexture(c[1], c[2]); break;
        case OP_TEXPARAMI: glTexParameteri(c[1], c[2], (GLint)c[3]); break;
        case OP_TEXPARAMF: glTexParameterf(c[1], c[2], bits_float(c[3])); break;
        case OP_BINDBUF: glBindBuffer(c[1], c[2]); break;
        case OP_BINDFB: glBindFramebuffer(c[1], c[2]); break;
        case OP_FBTEX2D: glFramebufferTexture2D(c[1], c[2], c[3], c[4], (GLint)c[5]); break;
        case OP_ENATTR: glEnableVertexAttribArray(c[1]); break;
        case OP_DISATTR: glDisableVertexAttribArray(c[1]); break;
        case OP_ATTRPTR:
            glVertexAttribPointer(c[1], (GLint)c[2], c[3], (GLboolean)c[4], (GLsizei)c[5],
                                  (const void *)(uintptr_t)c[6]);
            break;
        case OP_U1F: glUniform1f((GLint)c[1], bits_float(c[2])); break;
        case OP_U1I: glUniform1i((GLint)c[1], (GLint)c[2]); break;
        case OP_U2F: glUniform2f((GLint)c[1], bits_float(c[2]), bits_float(c[3])); break;
        case OP_U4F:
            glUniform4f((GLint)c[1], bits_float(c[2]), bits_float(c[3]), bits_float(c[4]), bits_float(c[5]));
            break;
        case OP_U3FV: glUniform3fv((GLint)c[1], (GLsizei)c[2], (const GLfloat *)&c[3]); break;
        case OP_U4FV: glUniform4fv((GLint)c[1], (GLsizei)c[2], (const GLfloat *)&c[3]); break;
        case OP_UM4FV: glUniformMatrix4fv((GLint)c[1], (GLsizei)c[2], (GLboolean)c[3], (const GLfloat *)&c[4]); break;
        case OP_DRAWEL: glDrawElements(c[1], (GLsizei)c[2], c[3], (const GLvoid *)(uintptr_t)c[4]); break;
        case OP_DRAWARR: glDrawArrays(c[1], (GLint)c[2], (GLsizei)c[3]); break;
        case OP_BUFDATA: glBufferData(c[1], (GLsizei)c[2], c[4] ? (const GLvoid *)&c[5] : NULL, c[3]); break;
        case OP_BUFSUB: glBufferSubData(c[1], (GLintptr)c[2], (GLsizeiptr)c[3], (const void *)&c[4]); break;
        case OP_DELBUF: glDeleteBuffers((GLsizei)c[1], (const GLuint *)&c[2]); break;
        case OP_DELTEX: glDeleteTextures((GLsizei)c[1], (const GLuint *)&c[2]); break;
        case OP_SWAP: vglSwapBuffers((GLboolean)c[1]); break;
        case OP_VBLANK: vglWaitVblankStart((GLboolean)c[1]); break;
        case OP_PRESENT: {
            RqFn fn;
            void *a;
            memcpy(&fn, &c[1], sizeof fn);
            memcpy(&a, &c[3], sizeof a);
            fn(a);
            ST(R.pdone, c[5]);
            break;
        }
        case OP_CALL: {
            RqFn fn;
            memcpy(&fn, &c[1], sizeof fn);
            fn((void *)&c[4]);
            break;
        }
#ifdef RQ_GXM
        case OP_DSSTORE: {
            SceGxmDepthStencilSurface *s;
            memcpy(&s, &c[1], sizeof s);
            sceGxmDepthStencilSurfaceSetForceStoreMode(s, (SceGxmDepthStencilForceStoreMode)c[3]);
            break;
        }
        case OP_DSLOAD: {
            SceGxmDepthStencilSurface *s;
            memcpy(&s, &c[1], sizeof s);
            sceGxmDepthStencilSurfaceSetForceLoadMode(s, (SceGxmDepthStencilForceLoadMode)c[3]);
            break;
        }
#endif
        case OP_EXIT: ST(R.exit_req, 1); break;
        default: break;
    }
}
static void wake_main(void) {
    if (LD(R.pwait) && XCHG(R.pwait, 0)) sem_post1(&R.psem);
}
static void render_loop(void) {
    uint32_t last = 0;
    for (;;) {
        uint32_t p = LD(R.pub);
        if (R.rc == p) {
            ST(R.csleep, 1);
            if (R.rc == LD(R.pub)) sem_wait1(&R.csem);
            ST(R.csleep, 0);
            continue;
        }
        uint64_t t0 = now_us();
        while (R.rc != p) {
            const uint32_t *c = &R.ring[R.rc & R.mask];
            uint32_t n = c[0] & 0xffffffu;
            replay(c);
            R.rc += n;
            if (c[0] >> 24 == OP_PRESENT || R.rc - last >= RQ_RPUB_WORDS) {
                ST(R.r, R.rc);
                last = R.rc;
                wake_main();
            }
        }
        __atomic_add_fetch(&R.rt_busy_us, now_us() - t0, __ATOMIC_RELAXED);
        ST(R.r, R.rc);
        last = R.rc;
        wake_main();
        if (LD(R.exit_req)) return;
    }
}
#ifdef __vita__
static __attribute__((unused)) int render_thread(SceSize args, void *argp) {
    (void)args;
    (void)argp;
    render_loop();
    return 0;
}
#else
static void *render_thread(void *a) {
    (void)a;
    pthread_attr_t at;
    void *lo = NULL;
    size_t sz = 0;
    if (!pthread_getattr_np(pthread_self(), &at)) {
        pthread_attr_getstack(&at, &lo, &sz);
        pthread_attr_destroy(&at);
    }
    R.rt_lo = (uintptr_t)lo;
    __atomic_store_n(&R.rt_size, (uintptr_t)sz, __ATOMIC_SEQ_CST);
    render_loop();
    return NULL;
}
#endif

int rq_init(void) {
#ifdef GERA_RENDER_THREAD
    if (R.running) return 0;
    R.cap = RQ_RING_BYTES / 4;
    R.mask = R.cap - 1;
    R.ring = malloc(R.cap * 4);
    if (!R.ring || sem_mk(&R.csem, "gera_rqc") || sem_mk(&R.psem, "gera_rqp")) {
        free(R.ring);
        R.ring = NULL;
        return -1;
    }
#ifdef __vita__
    SceUID th =
        sceKernelCreateThread("gera_rt", render_thread, GERA_RT_PRIO, 512 * 1024, 0,
                              GERA_RT_CORE == 2 ? SCE_KERNEL_CPU_MASK_USER_2 : SCE_KERNEL_CPU_MASK_USER_1, NULL);
    if (th < 0 || sceKernelStartThread(th, 0, NULL) < 0) {
        free(R.ring);
        R.ring = NULL;
        return -1;
    }
    R.uid = th;
    SceKernelThreadInfo ti;
    memset(&ti, 0, sizeof ti);
    ti.size = sizeof ti;
    /* (the thread waits, unused) */
    if (sceKernelGetThreadInfo(th, &ti) < 0 || !ti.stack || !ti.stackSize) {
        R.running = 0;
        return -1;
    }
    R.rt_lo = (uintptr_t)ti.stack;
    R.rt_size = (uintptr_t)ti.stackSize;
#else
    pthread_t th;
    if (pthread_create(&th, NULL, render_thread, NULL)) {
        free(R.ring);
        R.ring = NULL;
        return -1;
    }
    pthread_detach(th);
    while (!__atomic_load_n(&R.rt_size, __ATOMIC_SEQ_CST)) {
    }
#endif
    R.running = 1;
    return 0;
#else
    return -1;
#endif
}
int rq_thread_uid(void) {
    return R.uid;
}
int rq_on_render_thread(void) {
    return R.rt_size && ON_RT();
} /* (the host harness's clock) */
void rq_set_enabled(int on) {
    R.enabled = on ? 1 : 0;
}
int rq_enabled(void) {
    return R.enabled;
}
int rq_running(void) {
    return R.running;
}
int rq_threaded(void) {
    return R.threaded;
}
void rq_frame_begin(void) {
    if (R.running && R.enabled) {
        R.threaded = 1;
        R.st.frames_threaded++;
    } else {
        if (R.threaded) rq_direct();
        R.st.frames_direct++;
    }
}
void rq_sync(void) {
    if (R.threaded) {
        R.st.syncs++;
        drain(&R.st.sync_wait_us);
    }
}
void rq_direct(void) {
    if (R.threaded) {
        drain(&R.st.sync_wait_us);
        R.threaded = 0;
    }
}
void rq_call(RqFn fn, const void *arg, uint32_t size) {
    if (DIRECT()) {
        void *a = (void *)arg;
        fn(a);
        return;
    } /* (direct: the caller's memory as it is) */
    uint32_t pw = (size + 3) / 4, n = 4 + pw;
    if (!recordable(size)) {
        R.st.big_direct++;
        rq_sync();
        fn((void *)arg);
        return;
    }
    uint32_t *q = reserve(n);
    q[0] = HDR(OP_CALL, n);
    PUTPTR(&q[1], fn);
    q[3] = size;
    if (size) memcpy(&q[4], arg, size);
    commit(n);
    R.st.calls++;
}
void rq_present(RqFn fn, void *arg) {
    if (DIRECT()) {
        fn(arg);
        return;
    }
    uint32_t *q = reserve(6);
    q[0] = HDR(OP_PRESENT, 6);
    PUTPTR(&q[1], fn);
    PUTPTR(&q[3], arg);
    q[5] = ++R.prec;
    commit(6);
    R.st.presents++;
    publish();
    uint32_t k = R.prec; /* one frame ahead at most: the previous present done */
    WAIT_UNTIL((int32_t)(LD(R.pdone) - (k - 1)) >= 0, R.st.throttle_wait_us);
}
void rq_stats(RqStats *s, int reset) {
    R.st.rt_busy_us = __atomic_load_n(&R.rt_busy_us, __ATOMIC_RELAXED);
    *s = R.st;
    if (reset) {
        memset(&R.st, 0, sizeof R.st);
        __atomic_store_n(&R.rt_busy_us, 0, __ATOMIC_RELAXED);
    }
}

/* ---------------------------------------------------------------- the recorded calls */
/* a recorded call with only scalar arguments: direct, or its words into the ring */
#define REC(op, ...)                                                                                                   \
    do {                                                                                                               \
        uint32_t a_[] = { __VA_ARGS__ };                                                                               \
        uint32_t n_ = 1 + sizeof a_ / 4;                                                                               \
        uint32_t *q_ = reserve(n_);                                                                                    \
        q_[0] = HDR(op, n_);                                                                                           \
        memcpy(&q_[1], a_, sizeof a_);                                                                                 \
        commit(n_);                                                                                                    \
    } while (0)
void rq_glEnable(GLenum cap) {
    if (DIRECT()) {
        glEnable(cap);
        return;
    }
    REC(OP_ENABLE, cap);
}
void rq_glDisable(GLenum cap) {
    if (DIRECT()) {
        glDisable(cap);
        return;
    }
    REC(OP_DISABLE, cap);
}
void rq_glBlendFunc(GLenum s, GLenum d) {
    if (DIRECT()) {
        glBlendFunc(s, d);
        return;
    }
    REC(OP_BLENDFUNC, s, d);
}
void rq_glBlendEquation(GLenum m) {
    if (DIRECT()) {
        glBlendEquation(m);
        return;
    }
    REC(OP_BLENDEQ, m);
}
void rq_glDepthMask(GLboolean f) {
    if (DIRECT()) {
        glDepthMask(f);
        return;
    }
    REC(OP_DEPTHMASK, f);
}
void rq_glDepthFunc(GLenum f) {
    if (DIRECT()) {
        glDepthFunc(f);
        return;
    }
    REC(OP_DEPTHFUNC, f);
}
void rq_glDepthRangef(GLfloat n, GLfloat f) {
    if (DIRECT()) {
        glDepthRangef(n, f);
        return;
    }
    REC(OP_DEPTHRANGE, float_bits(n), float_bits(f));
}
void rq_glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) {
    if (DIRECT()) {
        glColorMask(r, g, b, a);
        return;
    }
    REC(OP_COLORMASK, r, g, b, a);
}
void rq_glStencilFunc(GLenum f, GLint ref, GLuint mask) {
    if (DIRECT()) {
        glStencilFunc(f, ref, mask);
        return;
    }
    REC(OP_STENCILFUNC, f, (uint32_t)ref, mask);
}
void rq_glStencilOp(GLenum a, GLenum b, GLenum c) {
    if (DIRECT()) {
        glStencilOp(a, b, c);
        return;
    }
    REC(OP_STENCILOP, a, b, c);
}
void rq_glStencilMask(GLuint m) {
    if (DIRECT()) {
        glStencilMask(m);
        return;
    }
    REC(OP_STENCILMASK, m);
}
void rq_glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) {
    if (DIRECT()) {
        glClearColor(r, g, b, a);
        return;
    }
    REC(OP_CLEARCOLOR, float_bits(r), float_bits(g), float_bits(b), float_bits(a));
}
void rq_glClearStencil(GLint s) {
    if (DIRECT()) {
        glClearStencil(s);
        return;
    }
    REC(OP_CLEARSTENCIL, (uint32_t)s);
}
void rq_glClear(GLbitfield m) {
    if (DIRECT()) {
        glClear(m);
        return;
    }
    REC(OP_CLEAR, m);
}
void rq_glViewport(GLint x, GLint y, GLsizei w, GLsizei h) {
    if (DIRECT()) {
        glViewport(x, y, w, h);
        return;
    }
    REC(OP_VIEWPORT, (uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h);
}
void rq_glPolygonOffset(GLfloat f, GLfloat u) {
    if (DIRECT()) {
        glPolygonOffset(f, u);
        return;
    }
    REC(OP_POLYOFS, float_bits(f), float_bits(u));
}
void rq_glCullFace(GLenum m) {
    if (DIRECT()) {
        glCullFace(m);
        return;
    }
    REC(OP_CULLFACE, m);
}
void rq_glFrontFace(GLenum m) {
    if (DIRECT()) {
        glFrontFace(m);
        return;
    }
    REC(OP_FRONTFACE, m);
}
void rq_glUseProgram(GLuint p) {
    if (DIRECT()) {
        glUseProgram(p);
        return;
    }
    REC(OP_USEPROG, p);
}
void rq_glActiveTexture(GLenum t) {
    if (DIRECT()) {
        glActiveTexture(t);
        return;
    }
    REC(OP_ACTIVETEX, t);
}
void rq_glBindTexture(GLenum t, GLuint tex) {
    if (DIRECT()) {
        glBindTexture(t, tex);
        return;
    }
    REC(OP_BINDTEX, t, tex);
}
void rq_glTexParameteri(GLenum t, GLenum p, GLint v) {
    if (DIRECT()) {
        glTexParameteri(t, p, v);
        return;
    }
    REC(OP_TEXPARAMI, t, p, (uint32_t)v);
}
void rq_glTexParameterf(GLenum t, GLenum p, GLfloat v) {
    if (DIRECT()) {
        glTexParameterf(t, p, v);
        return;
    }
    REC(OP_TEXPARAMF, t, p, float_bits(v));
}
void rq_glBindFramebuffer(GLenum t, GLuint f) {
    if (DIRECT()) {
        glBindFramebuffer(t, f);
        return;
    }
    REC(OP_BINDFB, t, f);
}
void rq_glFramebufferTexture2D(GLenum t, GLenum a, GLenum tt, GLuint tex, GLint l) {
    if (DIRECT()) {
        glFramebufferTexture2D(t, a, tt, tex, l);
        return;
    }
    REC(OP_FBTEX2D, t, a, tt, tex, (uint32_t)l);
}
void rq_glEnableVertexAttribArray(GLuint i) {
    if (DIRECT()) {
        glEnableVertexAttribArray(i);
        return;
    }
    REC(OP_ENATTR, i);
}
void rq_glDisableVertexAttribArray(GLuint i) {
    if (DIRECT()) {
        glDisableVertexAttribArray(i);
        return;
    }
    REC(OP_DISATTR, i);
}
#ifdef GERA_PROF
/* (profile builds) a model of the uniform values GERA has written, for main.c's check of the skipped uniform
 * uploads (cpt_draw_mesh): while rq_unif_model_on, every write through these functions is noted by its location
 * (vitaGL's location names one program's uniform, whichever program is current). Writes of more than 128 bytes leave
 * the location unknown. Main thread only (the only caller of the rq_ functions). Reset at the start of each checked
 * frame. */
int rq_unif_model_on;
#define UM_N 1024
static struct {
    GLint l;
    uint16_t n;
    uint8_t used, isint;
    uint8_t b[128];
} um[UM_N];
static uint32_t um_count;
void rq_unif_model_reset(void) {
    for (int i = 0; i < UM_N; i++) um[i].used = 0;
    um_count = 0;
}
static int um_slot(GLint l, int add) {
    uint32_t h = ((uint32_t)l * 2654435761u) >> 22; /* (UM_N = 1024 slots) */
    for (uint32_t i = 0; i < UM_N; i++) {
        uint32_t j = (h + i) & (UM_N - 1);
        if (um[j].used && um[j].l == l) return (int)j;
        if (!um[j].used) {
            if (!add || um_count >= UM_N - 1) return -1;
            um[j].used = 1;
            um[j].l = l;
            um_count++;
            return (int)j;
        }
    }
    return -1;
}
static void um_note(GLint l, const void *v, uint32_t bytes, int isint) {
    int j = um_slot(l, 1);
    if (j < 0) return;
    if (bytes > sizeof um[j].b) {
        um[j].n = 0xffff;
        return;
    } /* (unknown) */
    um[j].n = (uint16_t)bytes;
    um[j].isint = (uint8_t)isint;
    memcpy(um[j].b, v, bytes);
}
/* 1: the model holds exactly these bytes at l (written as floats); 0: it holds something else; -1: unknown */
int rq_unif_model_holds(GLint l, const void *v, uint32_t bytes) {
    int j = um_slot(l, 0);
    if (j < 0 || um[j].n == 0xffff) return -1;
    return um[j].n == bytes && !um[j].isint && !memcmp(um[j].b, v, bytes);
}
#define UM_NOTE(l, v, bytes, isint)                                                                                    \
    do {                                                                                                               \
        if (rq_unif_model_on) um_note((l), (v), (bytes), (isint));                                                     \
    } while (0)
#else
#define UM_NOTE(l, v, bytes, isint) ((void)0)
#endif
void rq_glUniform1f(GLint l, GLfloat a) {
    UM_NOTE(l, &a, 4, 0);
    if (DIRECT()) {
        glUniform1f(l, a);
        return;
    }
    REC(OP_U1F, (uint32_t)l, float_bits(a));
}
void rq_glUniform1i(GLint l, GLint a) {
    UM_NOTE(l, &a, 4, 1);
    if (DIRECT()) {
        glUniform1i(l, a);
        return;
    }
    REC(OP_U1I, (uint32_t)l, (uint32_t)a);
}
void rq_glUniform2f(GLint l, GLfloat a, GLfloat b) {
#ifdef GERA_PROF
    {
        const GLfloat v[2] = { a, b };
        UM_NOTE(l, v, 8, 0);
    }
#endif
    if (DIRECT()) {
        glUniform2f(l, a, b);
        return;
    }
    REC(OP_U2F, (uint32_t)l, float_bits(a), float_bits(b));
}
void rq_glUniform4f(GLint l, GLfloat a, GLfloat b, GLfloat c, GLfloat d) {
#ifdef GERA_PROF
    {
        const GLfloat v[4] = { a, b, c, d };
        UM_NOTE(l, v, 16, 0);
    }
#endif
    if (DIRECT()) {
        glUniform4f(l, a, b, c, d);
        return;
    }
    REC(OP_U4F, (uint32_t)l, float_bits(a), float_bits(b), float_bits(c), float_bits(d));
}
void rq_glDrawArrays(GLenum m, GLint first, GLsizei n) {
    if (DIRECT()) {
        glDrawArrays(m, first, n);
        return;
    }
    REC(OP_DRAWARR, m, (uint32_t)first, (uint32_t)n);
}
void rq_vglSwapBuffers(GLboolean cd) {
    STALL_BEAT_MAIN();
    if (DIRECT()) {
        vglSwapBuffers(cd);
        return;
    }
    REC(OP_SWAP, cd);
}
void rq_vglWaitVblankStart(GLboolean on) {
    if (DIRECT()) {
        vglWaitVblankStart(on);
        return;
    }
    REC(OP_VBLANK, on);
}

/* the bound buffers, as recorded (both modes): a vertex / index array in client memory can't be recorded (the draw
 * would read the memory later); GERA draws only from buffers, so one would end threaded mode for the frame */
static void client_array(void) {
    R.st.client_arrays++;
    rq_direct();
}
void rq_glBindBuffer(GLenum t, GLuint b) {
    if (t == GL_ARRAY_BUFFER)
        R.arr_buf = b;
    else if (t == GL_ELEMENT_ARRAY_BUFFER)
        R.elem_buf = b;
    if (DIRECT()) {
        glBindBuffer(t, b);
        return;
    }
    uint32_t *q = reserve(3);
    q[0] = HDR(OP_BINDBUF, 3);
    q[1] = t;
    q[2] = b;
    commit(3);
}
void rq_glVertexAttribPointer(GLuint i, GLint size, GLenum type, GLboolean norm, GLsizei stride, const void *p) {
    if (!DIRECT() && !R.arr_buf) client_array(); /* (ON_RT: never; the render thread doesn't bind in GERA) */
    if (DIRECT()) {
        glVertexAttribPointer(i, size, type, norm, stride, p);
        return;
    }
    uint32_t *q = reserve(7);
    q[0] = HDR(OP_ATTRPTR, 7);
    q[1] = i;
    q[2] = (uint32_t)size;
    q[3] = type;
    q[4] = norm;
    q[5] = (uint32_t)stride;
    q[6] = (uint32_t)(uintptr_t)p;
    commit(7);
}
void rq_glDrawElements(GLenum m, GLsizei n, GLenum type, const GLvoid *idx) {
    if (!DIRECT() && !R.elem_buf) client_array();
    if (DIRECT()) {
        glDrawElements(m, n, type, idx);
        return;
    }
    uint32_t *q = reserve(5);
    q[0] = HDR(OP_DRAWEL, 5);
    q[1] = m;
    q[2] = (uint32_t)n;
    q[3] = type;
    q[4] = (uint32_t)(uintptr_t)idx;
    commit(5);
}
static void uniform_vec(int op, GLint l, GLsizei cnt, GLboolean tr, const GLfloat *v, int per, int with_tr) {
    uint32_t nf = cnt > 0 ? (uint32_t)cnt * per : 0, hd = with_tr ? 4 : 3, n = hd + nf;
    if (!recordable(nf * 4)) {
        R.st.big_direct++;
        rq_sync();
        if (op == OP_U3FV)
            glUniform3fv(l, cnt, v);
        else if (op == OP_U4FV)
            glUniform4fv(l, cnt, v);
        else
            glUniformMatrix4fv(l, cnt, tr, v);
        return;
    }
    uint32_t *q = reserve(n);
    q[0] = HDR(op, n);
    q[1] = (uint32_t)l;
    q[2] = (uint32_t)cnt;
    if (with_tr) q[3] = tr;
    if (nf) memcpy(&q[hd], v, nf * 4);
    commit(n);
}
void rq_glUniform3fv(GLint l, GLsizei n, const GLfloat *v) {
    UM_NOTE(l, v, n > 0 ? (uint32_t)n * 12 : 0, 0);
    if (DIRECT()) {
        glUniform3fv(l, n, v);
        return;
    }
    uniform_vec(OP_U3FV, l, n, 0, v, 3, 0);
}
void rq_glUniform4fv(GLint l, GLsizei n, const GLfloat *v) {
    UM_NOTE(l, v, n > 0 ? (uint32_t)n * 16 : 0, 0);
    if (DIRECT()) {
        glUniform4fv(l, n, v);
        return;
    }
    uniform_vec(OP_U4FV, l, n, 0, v, 4, 0);
}
void rq_glUniformMatrix4fv(GLint l, GLsizei n, GLboolean tr, const GLfloat *v) {
    UM_NOTE(l, v, n > 0 ? (uint32_t)n * 64 : 0, 0); /* (64 bytes and more: unknown, except one matrix: 64) */
    if (DIRECT()) {
        glUniformMatrix4fv(l, n, tr, v);
        return;
    }
    uniform_vec(OP_UM4FV, l, n, tr, v, 16, 1);
}
void rq_glBufferData(GLenum t, GLsizei size, const GLvoid *data, GLenum usage) {
    if (DIRECT()) {
        glBufferData(t, size, data, usage);
        return;
    }
    uint32_t pb = data && size > 0 ? (uint32_t)size : 0;
    if (!recordable(pb)) {
        R.st.big_direct++;
        rq_sync();
        glBufferData(t, size, data, usage);
        return;
    }
    uint32_t n = 5 + (pb + 3) / 4, *q = reserve(n);
    q[0] = HDR(OP_BUFDATA, n);
    q[1] = t;
    q[2] = (uint32_t)size;
    q[3] = usage;
    q[4] = pb ? 1 : 0;
    if (pb) memcpy(&q[5], data, pb);
    commit(n);
}
void rq_glBufferSubData(GLenum t, GLintptr off, GLsizeiptr size, const void *data) {
    if (DIRECT()) {
        glBufferSubData(t, off, size, data);
        return;
    }
    uint32_t pb = size > 0 ? (uint32_t)size : 0;
    if (!recordable(pb)) {
        R.st.big_direct++;
        rq_sync();
        glBufferSubData(t, off, size, data);
        return;
    }
    uint32_t n = 4 + (pb + 3) / 4, *q = reserve(n);
    q[0] = HDR(OP_BUFSUB, n);
    q[1] = t;
    q[2] = (uint32_t)off;
    q[3] = (uint32_t)size;
    if (pb) memcpy(&q[4], data, pb);
    commit(n);
}
static void del_names(int op, GLsizei cnt, const GLuint *v) {
    uint32_t k = cnt > 0 ? (uint32_t)cnt : 0, n = 2 + k, *q = reserve(n);
    q[0] = HDR(op, n);
    q[1] = k;
    if (k) memcpy(&q[2], v, k * 4);
    commit(n);
}
void rq_glDeleteBuffers(GLsizei n, const GLuint *b) {
    for (GLsizei i = 0; i < n; i++) {
        if (b[i] && b[i] == R.arr_buf) R.arr_buf = 0;
        if (b[i] && b[i] == R.elem_buf) R.elem_buf = 0;
    }
    if (DIRECT()) {
        glDeleteBuffers(n, b);
        return;
    }
    if (!recordable((uint32_t)n * 4)) {
        R.st.big_direct++;
        rq_sync();
        glDeleteBuffers(n, b);
        return;
    }
    del_names(OP_DELBUF, n, b);
}
void rq_glDeleteTextures(GLsizei n, const GLuint *t) {
    if (DIRECT()) {
        glDeleteTextures(n, t);
        return;
    }
    if (!recordable((uint32_t)n * 4)) {
        R.st.big_direct++;
        rq_sync();
        glDeleteTextures(n, t);
        return;
    }
    del_names(OP_DELTEX, n, t);
}
#ifdef RQ_GXM
void rq_sceGxmDepthStencilSurfaceSetForceStoreMode(SceGxmDepthStencilSurface *s, SceGxmDepthStencilForceStoreMode m) {
    if (DIRECT()) {
        sceGxmDepthStencilSurfaceSetForceStoreMode(s, m);
        return;
    }
    uint32_t *q = reserve(4);
    q[0] = HDR(OP_DSSTORE, 4);
    PUTPTR(&q[1], s);
    q[3] = (uint32_t)m;
    commit(4);
}
void rq_sceGxmDepthStencilSurfaceSetForceLoadMode(SceGxmDepthStencilSurface *s, SceGxmDepthStencilForceLoadMode m) {
    if (DIRECT()) {
        sceGxmDepthStencilSurfaceSetForceLoadMode(s, m);
        return;
    }
    uint32_t *q = reserve(4);
    q[0] = HDR(OP_DSLOAD, 4);
    PUTPTR(&q[1], s);
    q[3] = (uint32_t)m;
    commit(4);
}
#endif

/* ---------------------------------------------------------------- the synchronous calls: drained, then run here */
#define SYNC()                                                                                                         \
    do {                                                                                                               \
        if (!ON_RT() && R.threaded) {                                                                                  \
            R.st.syncs++;                                                                                              \
            drain(&R.st.sync_wait_us);                                                                                 \
        }                                                                                                              \
    } while (0)
/* glGetUniformLocation: a cache of (program, name) -> location (a program's locations are fixed once linked; entries
 * go when the program is linked again or deleted), so a lookup in a frame needs no drain */
#define UL_N 2048
static struct {
    GLuint prog;
    uint32_t h;
    char *name;
    GLint loc;
} g_ul[UL_N];
static uint32_t ul_hash(GLuint p, const char *s) {
    uint32_t h = 2166136261u ^ p;
    while (*s) h = (h ^ (uint8_t)*s++) * 16777619u;
    return h;
}
static void ul_forget(GLuint p) {
    /* (a tombstone) */
    for (int i = 0; i < UL_N; i++)
        if (g_ul[i].name && g_ul[i].prog == p) g_ul[i].prog = 0xffffffffu;
}
GLint rq_glGetUniformLocation(GLuint p, const GLchar *nm) {
    uint32_t h = ul_hash(p, nm);
    for (int k = 0; k < UL_N; k++) {
        int i = (h + k) & (UL_N - 1);
        if (!g_ul[i].name) break;
        if (g_ul[i].prog == p && g_ul[i].h == h && !strcmp(g_ul[i].name, nm)) return g_ul[i].loc;
    }
    SYNC();
    GLint loc = glGetUniformLocation(p, nm);
    for (int k = 0; k < UL_N; k++) {
        int i = (h + k) & (UL_N - 1);
        if (!g_ul[i].name || g_ul[i].prog == 0xffffffffu) {
            char *c = g_ul[i].name && strlen(g_ul[i].name) >= strlen(nm) ? g_ul[i].name : NULL;
            if (!c) {
                c = malloc(strlen(nm) + 1);
                if (!c) break;
                free(g_ul[i].name);
            }
            strcpy(c, nm);
            g_ul[i].name = c;
            g_ul[i].prog = p;
            g_ul[i].h = h;
            g_ul[i].loc = loc;
            break;
        }
    }
    return loc;
}
#ifndef __vita__
/* (host test) */
void rq_test_ul_clear(void) {
    for (int i = 0; i < UL_N; i++) {
        free(g_ul[i].name);
        g_ul[i].name = NULL;
    }
}
#endif
void (*rq_link_cb)(GLuint p); /* (logging builds: the shader cache's per-program digest, main.c sc_digest) */
void rq_glLinkProgram(GLuint p) {
    SYNC();
    ul_forget(p);
    glLinkProgram(p);
    if (rq_link_cb) rq_link_cb(p);
}
void rq_glDeleteProgram(GLuint p) {
    SYNC();
    ul_forget(p);
    glDeleteProgram(p);
}
void rq_glGenBuffers(GLsizei n, GLuint *b) {
    SYNC();
    glGenBuffers(n, b);
}
void rq_glGenTextures(GLsizei n, GLuint *t) {
    SYNC();
    glGenTextures(n, t);
}
void rq_glGenFramebuffers(GLsizei n, GLuint *f) {
    SYNC();
    glGenFramebuffers(n, f);
}
GLuint rq_glCreateShader(GLenum t) {
    SYNC();
    return glCreateShader(t);
}
GLuint rq_glCreateProgram(void) {
    SYNC();
    return glCreateProgram();
}
void rq_glShaderSource(GLuint s, GLsizei n, const GLchar *const *str, const GLint *len) {
    SYNC();
    glShaderSource(s, n, str, len);
}
void rq_glCompileShader(GLuint s) {
    SYNC();
    glCompileShader(s);
}
void rq_glAttachShader(GLuint p, GLuint s) {
    SYNC();
    glAttachShader(p, s);
}
void rq_glBindAttribLocation(GLuint p, GLuint i, const GLchar *n) {
    SYNC();
    glBindAttribLocation(p, i, n);
}
void rq_glGetShaderiv(GLuint s, GLenum pn, GLint *v) {
    SYNC();
    glGetShaderiv(s, pn, v);
}
void rq_glGetProgramiv(GLuint p, GLenum pn, GLint *v) {
    SYNC();
    glGetProgramiv(p, pn, v);
}
void rq_glGetShaderInfoLog(GLuint s, GLsizei max, GLsizei *len, GLchar *log) {
    SYNC();
    glGetShaderInfoLog(s, max, len, log);
}
void rq_glDeleteShader(GLuint s) {
    SYNC();
    glDeleteShader(s);
}
void rq_glTexImage2D(GLenum t, GLint l, GLint ifmt, GLsizei w, GLsizei h, GLint b, GLenum fmt, GLenum type,
                     const GLvoid *d) {
    SYNC();
    glTexImage2D(t, l, ifmt, w, h, b, fmt, type, d);
}
void rq_glCompressedTexImage2D(GLenum t, GLint l, GLenum ifmt, GLsizei w, GLsizei h, GLint b, GLsizei sz,
                               const void *d) {
    SYNC();
    glCompressedTexImage2D(t, l, ifmt, w, h, b, sz, d);
}
void rq_glTexSubImage2D(GLenum t, GLint l, GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum type,
                        const GLvoid *d) {
    SYNC();
    glTexSubImage2D(t, l, x, y, w, h, fmt, type, d);
}
void rq_glReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum type, GLvoid *d) {
    SYNC();
    glReadPixels(x, y, w, h, fmt, type, d);
}
GLboolean rq_glIsEnabled(GLenum cap) {
    SYNC();
    return glIsEnabled(cap);
}
void rq_glGetBooleanv(GLenum pn, GLboolean *v) {
    SYNC();
    glGetBooleanv(pn, v);
}
void rq_glGetFloatv(GLenum pn, GLfloat *v) {
    /* (the matrix stack: the main thread's own) */
    if (pn != GL_MODELVIEW_MATRIX && pn != GL_PROJECTION_MATRIX) SYNC();
    glGetFloatv(pn, v);
}
void rq_glFinish(void) {
    SYNC();
    glFinish();
}
void *rq_glMapBufferRange(GLenum t, GLintptr off, GLsizeiptr len, GLbitfield acc) {
    SYNC();
    return glMapBufferRange(t, off, len, acc);
}
GLboolean rq_glUnmapBuffer(GLenum t) {
    SYNC();
    return glUnmapBuffer(t);
}
size_t rq_vglMemFree(vglMemType t) {
    SYNC();
    return vglMemFree(t);
}
size_t rq_vglMemTotal(vglMemType t) {
    SYNC();
    return vglMemTotal(t);
}
void *rq_vglAlloc(uint32_t size, vglMemType t) {
    SYNC();
    return vglAlloc(size, t);
}
void rq_vglFree(void *a) {
    SYNC();
    vglFree(a);
}
void rq_vglOverloadTexDataPointer(GLenum t, void *d) {
    SYNC();
    vglOverloadTexDataPointer(t, d);
}
void *rq_vglGetTexDataPointer(GLenum t) {
    SYNC();
    return vglGetTexDataPointer(t);
}
#ifdef RQ_GXM
SceGxmTexture *rq_vglGetGxmTexture(GLenum t) {
    SYNC();
    return vglGetGxmTexture(t);
}
int rq_sceGxmTransferFinish(void) {
    SYNC();
    return sceGxmTransferFinish();
}
int rq_sceGxmDisplayQueueFinish(void) {
    SYNC();
    return sceGxmDisplayQueueFinish();
}
int rq_sceGxmTextureSetData(SceGxmTexture *t, const void *d) {
    SYNC();
    return sceGxmTextureSetData(t, d);
}
void *rq_sceGxmTextureGetData(const SceGxmTexture *t) {
    SYNC();
    return sceGxmTextureGetData(t);
}
#endif
