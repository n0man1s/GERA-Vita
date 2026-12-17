/* GERA: the render queue (rq.c) -- vitaGL driven from a render thread (core 1).
 *
 * vitaGL is not thread-safe, but it does not have to run on the thread that initialised it: it only has to be driven
 * from one thread at a time. In threaded mode the main thread records the frame's GL calls into a ring (rq.c) and the
 * render thread replays them into vitaGL in the same order, while the main thread goes on with the next frame's
 * update. So vitaGL's per-call cost (state validation, the shader patcher's lookups, uniform copies, sceGxmDraw) and
 * its waits on the GPU (sceGxmBeginScene, the display queue) leave core 0.
 *
 * Three kinds of call (rq.c has the full list):
 *  - recorded: state, binds, uniforms (the values copied), draws from bound buffers, glBufferData / glBufferSubData
 *    (the data copied), deletes, swaps, rq_call;
 *  - synchronous: anything that returns a value or reads GL state (glGen*, shader / program set-up and queries,
 *    glGetUniformLocation on a cache miss, glIsEnabled, glReadPixels, texture uploads, vglAlloc / vglMemFree ...):
 *    the queue is drained first (the render thread idle), then the call runs on the main thread itself;
 *  - main-thread-owned: vitaGL's fixed-function matrix stack (glMatrixMode, glLoadIdentity, glFrustum, glRotatef,
 *    glTranslatef, glLoadMatrixf, glGetFloatv of GL_*_MATRIX). GERA uses it only as a calculator for the camera
 *    (glGetFloatv right after); no GERA shader uses the built-in matrices and GERA draws nothing with the fixed
 *    function, so no recorded call reads it (traced in vitaGL 2bdbe89: matrices.c writes modelview / projection,
 *    mvp_modified and dirty_vert_unifs, read only by ffp.c and HAVE_FFP_SHADER_SUPPORT's upload, not built). These
 *    run directly, without a drain.
 *
 * Direct mode (rq_direct): every call goes straight to vitaGL, as without the queue. The main loop turns threaded
 * mode on at each frame's start (rq_frame_begin); loads, movies and the loading screen turn it off (a drain), so
 * code that paces itself on the display or hands the display to another thread runs exactly as before.
 *
 * Code that must read vitaGL's own state when the GPU work is built (the display buffer index, a texture's GXM
 * descriptor) goes into an rq_call: fn(copy of arg) runs on the render thread in the calls' order (in direct mode at
 * once). Inside such a function call vitaGL with the name in parentheses, e.g. (vglOverloadTexDataPointer)(...): the
 * real function, not the queue's macro.
 *
 * Builds without GERA_RENDER_THREAD: no macros, rq_call runs fn at once, rq_threaded() is 0. */
#ifndef GERA_RQ_H
#define GERA_RQ_H
#include <stdint.h>
#include <vitaGL.h>
#if defined(__vita__) || defined(GERA_HOST)
#define RQ_GXM 1 /* (the GXM calls GERA makes: also in the host harness, tools/levelhost) */
#include <psp2/gxm.h>
#endif

#ifndef GERA_RT_CORE
#define GERA_RT_CORE 1 /* (CMake GERA_RT_CORE) */
#endif
#ifndef GERA_RT_PRIO
#define GERA_RT_PRIO                                                                                                   \
    0xa2 /* (CMake GERA_RT_PRIO) just below the default user priority 0xa0 (the main thread, the                       \
          * particle workers); the mixer is 0x40, the core-1 physics worker 0x48 */
#endif

typedef void (*RqFn)(void *arg);
typedef struct {
    uint32_t frames_threaded, frames_direct; /* rq_frame_begin's frames in each mode */
    /* recorded commands; drains for a synchronous call; rq_calls; presents */
    uint32_t cmds, syncs, calls, presents;
    uint64_t words; /* ring words recorded (4 bytes each) */
    /* the main thread's waits: drains, one frame ahead, ring full */
    uint64_t sync_wait_us, throttle_wait_us, space_wait_us;
    /* the render thread's time replaying (vitaGL's work and its GPU waits) */
    uint64_t rt_busy_us;
    uint32_t ring_peak_words; /* the most words in the ring at once */
    uint32_t big_direct;      /* calls too big to record (run after a drain) */
    /* client-memory vertex / index arrays seen (threaded mode off for the frame) */
    uint32_t client_arrays;
} RqStats;

/* after vitaGL's init: the render thread (GERA_RENDER_THREAD builds); 0 when running */
int rq_init(void);
void rq_set_enabled(int on); /* threaded frames allowed (default on); off takes effect at the next frame start */
int rq_enabled(void);
int rq_running(void);      /* the render thread exists */
void rq_frame_begin(void); /* the main loop's frame start: threaded mode if enabled */
void rq_direct(void);      /* drain; GL calls go straight to vitaGL until the next rq_frame_begin */
void rq_sync(void);        /* drain, the mode kept */
int rq_threaded(void);
void rq_call(RqFn fn, const void *arg, uint32_t size); /* fn(a copy of arg) in GL order */
/* framepace.c: fn(arg) (wait for the slot, swap) on the render thread; at most one
 * frame recorded ahead of the one on screen */
void rq_present(RqFn fn, void *arg);
void rq_stats(RqStats *s, int reset);
int rq_thread_uid(void); /* (measurement) the render thread's id, -1 none */

#if defined(GERA_RENDER_THREAD) && !defined(RQ_IMPL)
/* recorded */
void rq_glEnable(GLenum cap);
void rq_glDisable(GLenum cap);
void rq_glBlendFunc(GLenum s, GLenum d);
void rq_glBlendEquation(GLenum m);
void rq_glDepthMask(GLboolean f);
void rq_glDepthFunc(GLenum f);
void rq_glDepthRangef(GLfloat n, GLfloat f);
void rq_glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a);
void rq_glStencilFunc(GLenum f, GLint ref, GLuint mask);
void rq_glStencilOp(GLenum a, GLenum b, GLenum c);
void rq_glStencilMask(GLuint m);
void rq_glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a);
void rq_glClearStencil(GLint s);
void rq_glClear(GLbitfield m);
void rq_glViewport(GLint x, GLint y, GLsizei w, GLsizei h);
void rq_glPolygonOffset(GLfloat f, GLfloat u);
void rq_glCullFace(GLenum m);
void rq_glFrontFace(GLenum m);
void rq_glUseProgram(GLuint p);
void rq_glActiveTexture(GLenum t);
void rq_glBindTexture(GLenum t, GLuint tex);
void rq_glTexParameteri(GLenum t, GLenum p, GLint v);
void rq_glTexParameterf(GLenum t, GLenum p, GLfloat v);
void rq_glBindBuffer(GLenum t, GLuint b);
void rq_glBindFramebuffer(GLenum t, GLuint f);
void rq_glFramebufferTexture2D(GLenum t, GLenum a, GLenum tt, GLuint tex, GLint l);
void rq_glEnableVertexAttribArray(GLuint i);
void rq_glDisableVertexAttribArray(GLuint i);
void rq_glVertexAttribPointer(GLuint i, GLint size, GLenum type, GLboolean norm, GLsizei stride, const void *p);
void rq_glUniform1f(GLint l, GLfloat a);
void rq_glUniform1i(GLint l, GLint a);
void rq_glUniform2f(GLint l, GLfloat a, GLfloat b);
void rq_glUniform4f(GLint l, GLfloat a, GLfloat b, GLfloat c, GLfloat d);
void rq_glUniform3fv(GLint l, GLsizei n, const GLfloat *v);
void rq_glUniform4fv(GLint l, GLsizei n, const GLfloat *v);
void rq_glUniformMatrix4fv(GLint l, GLsizei n, GLboolean tr, const GLfloat *v);
#ifdef GERA_PROF
extern int rq_unif_model_on; /* profile builds: the uniform model for main.c's skip check (rq.c) */
void rq_unif_model_reset(void);
int rq_unif_model_holds(GLint l, const void *v, uint32_t bytes); /* 1 holds, 0 differs, -1 unknown */
#endif
void rq_glDrawElements(GLenum m, GLsizei n, GLenum type, const GLvoid *idx);
void rq_glDrawArrays(GLenum m, GLint first, GLsizei n);
void rq_glBufferData(GLenum t, GLsizei size, const GLvoid *data, GLenum usage);
void rq_glBufferSubData(GLenum t, GLintptr off, GLsizeiptr size, const void *data);
void rq_glDeleteBuffers(GLsizei n, const GLuint *b);
void rq_glDeleteTextures(GLsizei n, const GLuint *t);
void rq_vglSwapBuffers(GLboolean cd);
void rq_vglWaitVblankStart(GLboolean on);
#ifdef RQ_GXM
void rq_sceGxmDepthStencilSurfaceSetForceStoreMode(SceGxmDepthStencilSurface *s, SceGxmDepthStencilForceStoreMode m);
void rq_sceGxmDepthStencilSurfaceSetForceLoadMode(SceGxmDepthStencilSurface *s, SceGxmDepthStencilForceLoadMode m);
#endif
/* synchronous */
GLint rq_glGetUniformLocation(GLuint p, const GLchar *n);
void rq_glGenBuffers(GLsizei n, GLuint *b);
void rq_glGenTextures(GLsizei n, GLuint *t);
void rq_glGenFramebuffers(GLsizei n, GLuint *f);
GLuint rq_glCreateShader(GLenum t);
GLuint rq_glCreateProgram(void);
void rq_glShaderSource(GLuint s, GLsizei n, const GLchar *const *str, const GLint *len);
void rq_glCompileShader(GLuint s);
void rq_glAttachShader(GLuint p, GLuint s);
void rq_glBindAttribLocation(GLuint p, GLuint i, const GLchar *n);
void rq_glLinkProgram(GLuint p);
void rq_glGetShaderiv(GLuint s, GLenum pn, GLint *v);
void rq_glGetProgramiv(GLuint p, GLenum pn, GLint *v);
void rq_glGetShaderInfoLog(GLuint s, GLsizei max, GLsizei *len, GLchar *log);
void rq_glDeleteShader(GLuint s);
void rq_glDeleteProgram(GLuint p);
void rq_glTexImage2D(GLenum t, GLint l, GLint ifmt, GLsizei w, GLsizei h, GLint b, GLenum fmt, GLenum type,
                     const GLvoid *d);
void rq_glCompressedTexImage2D(GLenum t, GLint l, GLenum ifmt, GLsizei w, GLsizei h, GLint b, GLsizei sz,
                               const void *d);
void rq_glTexSubImage2D(GLenum t, GLint l, GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum type,
                        const GLvoid *d);
void rq_glReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum type, GLvoid *d);
GLboolean rq_glIsEnabled(GLenum cap);
void rq_glGetBooleanv(GLenum pn, GLboolean *v);
void rq_glGetFloatv(GLenum pn, GLfloat *v);
void rq_glFinish(void);
void *rq_glMapBufferRange(GLenum t, GLintptr off, GLsizeiptr len, GLbitfield acc);
GLboolean rq_glUnmapBuffer(GLenum t);
size_t rq_vglMemFree(vglMemType t);
size_t rq_vglMemTotal(vglMemType t);
void *rq_vglAlloc(uint32_t size, vglMemType t);
void rq_vglFree(void *a);
void rq_vglOverloadTexDataPointer(GLenum t, void *d);
void *rq_vglGetTexDataPointer(GLenum t);
#ifdef RQ_GXM
SceGxmTexture *rq_vglGetGxmTexture(GLenum t);
int rq_sceGxmTransferFinish(void);
int rq_sceGxmDisplayQueueFinish(void);
int rq_sceGxmTextureSetData(SceGxmTexture *t, const void *d);
void *rq_sceGxmTextureGetData(const SceGxmTexture *t);
#endif

#define glEnable(...)                   rq_glEnable(__VA_ARGS__)
#define glDisable(...)                  rq_glDisable(__VA_ARGS__)
#define glBlendFunc(...)                rq_glBlendFunc(__VA_ARGS__)
#define glBlendEquation(...)            rq_glBlendEquation(__VA_ARGS__)
#define glDepthMask(...)                rq_glDepthMask(__VA_ARGS__)
#define glDepthFunc(...)                rq_glDepthFunc(__VA_ARGS__)
#define glDepthRangef(...)              rq_glDepthRangef(__VA_ARGS__)
#define glColorMask(...)                rq_glColorMask(__VA_ARGS__)
#define glStencilFunc(...)              rq_glStencilFunc(__VA_ARGS__)
#define glStencilOp(...)                rq_glStencilOp(__VA_ARGS__)
#define glStencilMask(...)              rq_glStencilMask(__VA_ARGS__)
#define glClearColor(...)               rq_glClearColor(__VA_ARGS__)
#define glClearStencil(...)             rq_glClearStencil(__VA_ARGS__)
#define glClear(...)                    rq_glClear(__VA_ARGS__)
#define glViewport(...)                 rq_glViewport(__VA_ARGS__)
#define glPolygonOffset(...)            rq_glPolygonOffset(__VA_ARGS__)
#define glCullFace(...)                 rq_glCullFace(__VA_ARGS__)
#define glFrontFace(...)                rq_glFrontFace(__VA_ARGS__)
#define glUseProgram(...)               rq_glUseProgram(__VA_ARGS__)
#define glActiveTexture(...)            rq_glActiveTexture(__VA_ARGS__)
#define glBindTexture(...)              rq_glBindTexture(__VA_ARGS__)
#define glTexParameteri(...)            rq_glTexParameteri(__VA_ARGS__)
#define glTexParameterf(...)            rq_glTexParameterf(__VA_ARGS__)
#define glBindBuffer(...)               rq_glBindBuffer(__VA_ARGS__)
#define glBindFramebuffer(...)          rq_glBindFramebuffer(__VA_ARGS__)
#define glFramebufferTexture2D(...)     rq_glFramebufferTexture2D(__VA_ARGS__)
#define glEnableVertexAttribArray(...)  rq_glEnableVertexAttribArray(__VA_ARGS__)
#define glDisableVertexAttribArray(...) rq_glDisableVertexAttribArray(__VA_ARGS__)
#define glVertexAttribPointer(...)      rq_glVertexAttribPointer(__VA_ARGS__)
#define glUniform1f(...)                rq_glUniform1f(__VA_ARGS__)
#define glUniform1i(...)                rq_glUniform1i(__VA_ARGS__)
#define glUniform2f(...)                rq_glUniform2f(__VA_ARGS__)
#define glUniform4f(...)                rq_glUniform4f(__VA_ARGS__)
#define glUniform3fv(...)               rq_glUniform3fv(__VA_ARGS__)
#define glUniform4fv(...)               rq_glUniform4fv(__VA_ARGS__)
#define glUniformMatrix4fv(...)         rq_glUniformMatrix4fv(__VA_ARGS__)
#define glDrawElements(...)             rq_glDrawElements(__VA_ARGS__)
#define glDrawArrays(...)               rq_glDrawArrays(__VA_ARGS__)
#define glBufferData(...)               rq_glBufferData(__VA_ARGS__)
#define glBufferSubData(...)            rq_glBufferSubData(__VA_ARGS__)
#define glDeleteBuffers(...)            rq_glDeleteBuffers(__VA_ARGS__)
#define glDeleteTextures(...)           rq_glDeleteTextures(__VA_ARGS__)
#define vglSwapBuffers(...)             rq_vglSwapBuffers(__VA_ARGS__)
#define vglWaitVblankStart(...)         rq_vglWaitVblankStart(__VA_ARGS__)
#define glGetUniformLocation(...)       rq_glGetUniformLocation(__VA_ARGS__)
#define glGenBuffers(...)               rq_glGenBuffers(__VA_ARGS__)
#define glGenTextures(...)              rq_glGenTextures(__VA_ARGS__)
#define glGenFramebuffers(...)          rq_glGenFramebuffers(__VA_ARGS__)
#define glCreateShader(...)             rq_glCreateShader(__VA_ARGS__)
#define glCreateProgram(...)            rq_glCreateProgram(__VA_ARGS__)
#define glShaderSource(...)             rq_glShaderSource(__VA_ARGS__)
#define glCompileShader(...)            rq_glCompileShader(__VA_ARGS__)
#define glAttachShader(...)             rq_glAttachShader(__VA_ARGS__)
#define glBindAttribLocation(...)       rq_glBindAttribLocation(__VA_ARGS__)
#define glLinkProgram(...)              rq_glLinkProgram(__VA_ARGS__)
#define glGetShaderiv(...)              rq_glGetShaderiv(__VA_ARGS__)
#define glGetProgramiv(...)             rq_glGetProgramiv(__VA_ARGS__)
#define glGetShaderInfoLog(...)         rq_glGetShaderInfoLog(__VA_ARGS__)
#define glDeleteShader(...)             rq_glDeleteShader(__VA_ARGS__)
#define glDeleteProgram(...)            rq_glDeleteProgram(__VA_ARGS__)
#define glTexImage2D(...)               rq_glTexImage2D(__VA_ARGS__)
#define glCompressedTexImage2D(...)     rq_glCompressedTexImage2D(__VA_ARGS__)
#define glTexSubImage2D(...)            rq_glTexSubImage2D(__VA_ARGS__)
#define glReadPixels(...)               rq_glReadPixels(__VA_ARGS__)
#define glIsEnabled(...)                rq_glIsEnabled(__VA_ARGS__)
#define glGetBooleanv(...)              rq_glGetBooleanv(__VA_ARGS__)
#define glGetFloatv(...)                rq_glGetFloatv(__VA_ARGS__)
#define glFinish(...)                   rq_glFinish(__VA_ARGS__)
#define glMapBufferRange(...)           rq_glMapBufferRange(__VA_ARGS__)
#define glUnmapBuffer(...)              rq_glUnmapBuffer(__VA_ARGS__)
#define vglMemFree(...)                 rq_vglMemFree(__VA_ARGS__)
#define vglMemTotal(...)                rq_vglMemTotal(__VA_ARGS__)
#define vglAlloc(...)                   rq_vglAlloc(__VA_ARGS__)
#define vglFree(...)                    rq_vglFree(__VA_ARGS__)
#define vglOverloadTexDataPointer(...)  rq_vglOverloadTexDataPointer(__VA_ARGS__)
#define vglGetTexDataPointer(...)       rq_vglGetTexDataPointer(__VA_ARGS__)
#ifdef RQ_GXM
#define vglGetGxmTexture(...)                           rq_vglGetGxmTexture(__VA_ARGS__)
#define sceGxmTransferFinish(...)                       rq_sceGxmTransferFinish(__VA_ARGS__)
#define sceGxmDisplayQueueFinish(...)                   rq_sceGxmDisplayQueueFinish(__VA_ARGS__)
#define sceGxmTextureSetData(...)                       rq_sceGxmTextureSetData(__VA_ARGS__)
#define sceGxmTextureGetData(...)                       rq_sceGxmTextureGetData(__VA_ARGS__)
#define sceGxmDepthStencilSurfaceSetForceStoreMode(...) rq_sceGxmDepthStencilSurfaceSetForceStoreMode(__VA_ARGS__)
#define sceGxmDepthStencilSurfaceSetForceLoadMode(...)  rq_sceGxmDepthStencilSurfaceSetForceLoadMode(__VA_ARGS__)
#endif
/* main-thread-owned (see above): glMatrixMode, glLoadIdentity, glFrustum, glRotatef, glTranslatef, glLoadMatrixf, and
 * glGetFloatv of GL_MODELVIEW_MATRIX / GL_PROJECTION_MATRIX (rq_glGetFloatv passes those through without a drain) */
#endif /* GERA_RENDER_THREAD */
#endif
