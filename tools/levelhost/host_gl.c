/* Level-cycle host harness: vitaGL as bookkeeping only. Every GL object GERA makes is counted (live textures,
 * buffers, programs, shaders, framebuffers, vglAlloc blocks) and stamped with the session (level) that made it, so the
 * harness can list what a level left behind after its teardown (host_report in host_track.c). Draws do nothing. */
#include <vitaGL.h>
#include <vitashark.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "host_track.h"

#define GLMAX 65536
/* HOST_GLTRACE=<file>: every GL call GERA makes, with its arguments and a hash of any data it passes, to
 * compare the render queue's replay (rq.h) with direct calls; the matrix stack is left out (the main thread's own).
 * HOST_GL_ENTER also catches two threads inside "vitaGL" at once. */
#include <stdarg.h>
#include <pthread.h>
static FILE *g_htf; static int g_ht_init, g_ht_in, g_ht_overlap;
static uint32_t host_h(const void *p, size_t n) { const uint8_t *b = p; uint32_t h = 2166136261u; while (n--) h = (h ^ *b++) * 16777619u; return h; }
/* one line per frame (between swaps): the calls and a hash of them; HOST_GLTRACE_FULL=a-b: every call of swaps a..b */
static uint32_t g_ht_hash = 2166136261u, g_ht_n, g_ht_swap; static int g_ht_fa = -1, g_ht_fb = -1;
static void host_gltrace(const char *fmt, ...) {
    if (!g_ht_init) {
        g_ht_init = 1; const char *f = getenv("HOST_GLTRACE"); if (f) g_htf = fopen(f, "w");
        const char *r = getenv("HOST_GLTRACE_FULL"); if (r) sscanf(r, "%d-%d", &g_ht_fa, &g_ht_fb);
    }
    if (!g_htf) return;
    char b[512]; va_list ap; va_start(ap, fmt); int n = vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    if (n > (int)sizeof b - 1) n = sizeof b - 1;
    for (int i = 0; i < n; i++) g_ht_hash = (g_ht_hash ^ (uint8_t)b[i]) * 16777619u;
    g_ht_hash = (g_ht_hash ^ '\n') * 16777619u; g_ht_n++;
    if ((int)g_ht_swap >= g_ht_fa && (int)g_ht_swap <= g_ht_fb) fprintf(g_htf, "  %s\n", b);
    if (!strncmp(b, "vglSwapBuffers", 14)) {
        fprintf(g_htf, "swap %u: %u calls, %08x\n", g_ht_swap, g_ht_n, g_ht_hash);
        g_ht_swap++; g_ht_n = 0; g_ht_hash = 2166136261u;
    }
}
static void host_gl_leave(int *x) { (void)x; __atomic_sub_fetch(&g_ht_in, 1, __ATOMIC_SEQ_CST); }
static int host_gl_enter(const char *fn) {
    if (__atomic_add_fetch(&g_ht_in, 1, __ATOMIC_SEQ_CST) != 1 && g_ht_overlap++ < 20) fprintf(stderr, "host_gl: two threads in vitaGL (%s)\n", fn);
    return 0;
}
int host_gl_overlaps(void) { return g_ht_overlap; }

/* HOST_GLTRACE_SEM=1: the buffers' contents are kept (glBufferData / glBufferSubData / glMapBufferRange's
 * memory) and every draw is traced with a hash of the vertex data it reads (each enabled attribute's bytes for each
 * index, in index order) instead of the buffer calls behind it (binds, data, attribute pointers: left out of the
 * trace). Two ways of getting the same vertices to the same draws then trace the same (main.c's particle ring). */
static int g_sem = -1;
static int sem_on(void) { if (g_sem < 0) g_sem = getenv("HOST_GLTRACE_SEM") != NULL; return g_sem; }
#define host_gltrace_b(...) do { if (!sem_on()) host_gltrace(__VA_ARGS__); } while (0)
static struct { uint8_t *p; size_t n; } hs[GLMAX];
static GLuint hs_arr, hs_elem;
static struct { int on; GLuint buf; uintptr_t ofs; int size; GLenum type; int stride; } ha[16];
static void hs_bind(GLenum t, GLuint b) { if (t == GL_ARRAY_BUFFER) hs_arr = b; else if (t == GL_ELEMENT_ARRAY_BUFFER) hs_elem = b; }
static GLuint hs_cur(GLenum t) { return t == GL_ARRAY_BUFFER ? hs_arr : t == GL_ELEMENT_ARRAY_BUFFER ? hs_elem : 0; }
static void hs_data(GLenum t, GLsizei s, const void *d) {
    GLuint b = hs_cur(t); if (!b || b >= GLMAX || s < 0) return;
    uint8_t *p = realloc(hs[b].p, s ? (size_t)s : 1); if (!p) return;
    hs[b].p = p; hs[b].n = (size_t)s;
    if (d) memcpy(p, d, (size_t)s); else memset(p, 0, (size_t)s);
}
static void hs_sub(GLenum t, GLintptr o, GLsizeiptr s, const void *d) {
    GLuint b = hs_cur(t); if (!b || b >= GLMAX) return;
    if (o < 0 || (size_t)(o + s) > hs[b].n) { host_problem("glBufferSubData past the buffer's end (%ld + %ld > %zu)", (long)o, (long)s, hs[b].n); return; }
    memcpy(hs[b].p + o, d, (size_t)s);
}
static void *hs_map(GLenum t, GLintptr o) {
    GLuint b = hs_cur(t); if (!b || b >= GLMAX || !hs[b].p) return NULL;
    return hs[b].p + o;
}
static void hs_draw_any(GLenum m, int elements, uintptr_t idx_ofs, uint32_t first, uint32_t count) {
    if (!sem_on() || !g_htf) return;
    const uint8_t *ib = NULL;
    if (elements) {
        if (!hs_elem || hs_elem >= GLMAX || !hs[hs_elem].p || idx_ofs + (size_t)count * 2 > hs[hs_elem].n) { host_gltrace("draw %lu %u: NO INDEX DATA", (unsigned long)m, count); return; }
        ib = hs[hs_elem].p + idx_ofs;
    }
    uint32_t h = 2166136261u, bad = 0;
    for (uint32_t k = 0; k < count; k++) {
        uint32_t v = ib ? (uint32_t)(ib[k * 2] | ib[k * 2 + 1] << 8) : first + k;
        for (int a = 0; a < 16; a++) {
            if (!ha[a].on) continue;
            int es = ha[a].size * (ha[a].type == GL_FLOAT ? 4 : 1), st = ha[a].stride ? ha[a].stride : es;
            GLuint b = ha[a].buf; size_t o = ha[a].ofs + (size_t)v * st;
            if (!b || b >= GLMAX || !hs[b].p || o + es > hs[b].n) { bad++; continue; }
            for (int i = 0; i < es; i++) h = (h ^ hs[b].p[o + i]) * 16777619u;
            h = (h ^ (uint32_t)a) * 16777619u;
        }
    }
    host_gltrace("draw %lu %u %08x%s", (unsigned long)m, count, h, bad ? " (attributes outside their buffers)" : "");
}

#define HOST_GL_ENTER() __attribute__((cleanup(host_gl_leave))) int host_gl_in_ = host_gl_enter(__func__); (void)host_gl_in_
enum { O_TEX, O_BUF, O_PROG, O_SHADER, O_FBO, O_N };
static const char *okind[O_N] = { "texture", "buffer", "program", "shader", "framebuffer" };
static struct { uint8_t live; uint16_t sess; void *site; } go[O_N][GLMAX];
static GLuint gnext[O_N] = { 1, 1, 1, 1, 1 };
static GLuint bound_tex[32]; static int act_tex;
static GLuint gl_new(int k, void *site) {
    for (GLuint n = 0; n < GLMAX - 1; n++) {
        GLuint i = gnext[k]; gnext[k] = i + 1 >= GLMAX ? 1 : i + 1;
        if (!go[k][i].live) { go[k][i].live = 1; go[k][i].sess = (uint16_t)host_session; go[k][i].site = site; return i; }
    }
    fprintf(stderr, "host_gl: out of %s names\n", okind[k]); abort();
}
static void gl_del(int k, GLuint i, const char *fn) {
    if (!i) return;
    if (i >= GLMAX || !go[k][i].live) { host_problem("%s of a %s %u that is not live", fn, okind[k], i); return; }
    go[k][i].live = 0;
}
int host_gl_report(int sess, int verbose) {
    int n = 0;
    for (int k = 0; k < O_N; k++) {
        int c = 0, all = 0;
        for (int i = 1; i < GLMAX; i++) if (go[k][i].live) {
            all++;
            if (sess >= 0 && go[k][i].sess != sess) continue;
            if (host_site_kept(go[k][i].site)) continue;
            c++;
            if (verbose && c <= 12) { printf("  GL %s", okind[k]); host_site_print(" %d (session %d) made at", i, go[k][i].sess, go[k][i].site); }
        }
        if (c || verbose > 1) printf("  GL %ss live: %d (of the session %d: %d)\n", okind[k], all, sess, c);
        n += c;
    }
    return n;
}
#define SITE __builtin_return_address(0)
void glGenTextures(GLsizei n, GLuint *t) { HOST_GL_ENTER(); host_gltrace("glGenTextures %ld", (long)n); for (int i = 0; i < n; i++) t[i] = gl_new(O_TEX, SITE); }
void glDeleteTextures(GLsizei n, const GLuint *t) { HOST_GL_ENTER(); host_gltrace("glDeleteTextures %ld %08x", (long)n, host_h(t, n * 4)); for (int i = 0; i < n; i++) gl_del(O_TEX, t[i], "glDeleteTextures"); }
void glGenBuffers(GLsizei n, GLuint *b) { HOST_GL_ENTER(); host_gltrace_b("glGenBuffers %ld", (long)n); for (int i = 0; i < n; i++) b[i] = gl_new(O_BUF, SITE); }
void glDeleteBuffers(GLsizei n, const GLuint *b) { HOST_GL_ENTER(); host_gltrace_b("glDeleteBuffers %ld %08x", (long)n, host_h(b, n * 4)); for (int i = 0; i < n; i++) gl_del(O_BUF, b[i], "glDeleteBuffers"); }
void glGenFramebuffers(GLsizei n, GLuint *b) { HOST_GL_ENTER(); host_gltrace("glGenFramebuffers %ld", (long)n); for (int i = 0; i < n; i++) b[i] = gl_new(O_FBO, SITE); }
GLuint glCreateProgram(void) { HOST_GL_ENTER(); host_gltrace("glCreateProgram "); return gl_new(O_PROG, SITE); }
void glDeleteProgram(GLuint p) { HOST_GL_ENTER(); host_gltrace("glDeleteProgram %lu", (unsigned long)p); gl_del(O_PROG, p, "glDeleteProgram"); }
GLuint glCreateShader(GLenum t) { HOST_GL_ENTER(); host_gltrace("glCreateShader %lu", (unsigned long)t); (void)t; return gl_new(O_SHADER, SITE); }
void glDeleteShader(GLuint s) { HOST_GL_ENTER(); host_gltrace("glDeleteShader %lu", (unsigned long)s); gl_del(O_SHADER, s, "glDeleteShader"); }
void glBindTexture(GLenum t, GLuint x) { HOST_GL_ENTER(); host_gltrace("glBindTexture %lu %lu", (unsigned long)t, (unsigned long)x);
    (void)t;
    if (x && (x >= GLMAX || !go[O_TEX][x].live)) host_problem("glBindTexture of a texture %u that is not live", x);
    bound_tex[act_tex & 31] = x;
}
void glActiveTexture(GLenum t) { HOST_GL_ENTER(); host_gltrace("glActiveTexture %lu", (unsigned long)t); act_tex = (int)(t - GL_TEXTURE0); }
void glBindBuffer(GLenum t, GLuint b) { HOST_GL_ENTER(); host_gltrace_b("glBindBuffer %lu %lu", (unsigned long)t, (unsigned long)b); hs_bind(t, b); (void)t; if (b && (b >= GLMAX || !go[O_BUF][b].live)) host_problem("glBindBuffer of a buffer %u that is not live", b); }
void glUseProgram(GLuint p) { HOST_GL_ENTER(); host_gltrace("glUseProgram %lu", (unsigned long)p); if (p && (p >= GLMAX || !go[O_PROG][p].live)) host_problem("glUseProgram of a program %u that is not live", p); }
void glBindFramebuffer(GLenum t, GLuint f) { HOST_GL_ENTER(); host_gltrace("glBindFramebuffer %lu %lu", (unsigned long)t, (unsigned long)f); (void)t; (void)f; }
void glFramebufferTexture2D(GLenum a, GLenum b, GLenum c, GLuint t, GLint l) { HOST_GL_ENTER(); host_gltrace("glFramebufferTexture2D %lu %lu %lu %lu %ld", (unsigned long)a, (unsigned long)b, (unsigned long)c, (unsigned long)t, (long)l); (void)a; (void)b; (void)c; (void)t; (void)l; }
void glAttachShader(GLuint p, GLuint s) { HOST_GL_ENTER(); host_gltrace("glAttachShader %lu %lu", (unsigned long)p, (unsigned long)s); (void)p; (void)s; }
void glBindAttribLocation(GLuint p, GLuint i, const GLchar *n) { HOST_GL_ENTER(); host_gltrace("glBindAttribLocation %lu %lu %s", (unsigned long)p, (unsigned long)i, n); (void)p; (void)i; (void)n; }
void glCompileShader(GLuint s) { HOST_GL_ENTER(); host_gltrace("glCompileShader %lu", (unsigned long)s); (void)s; }
void glShaderSource(GLuint s, GLsizei c, const GLchar *const *str, const GLint *l) { HOST_GL_ENTER(); host_gltrace("glShaderSource %lu %ld %08x", (unsigned long)s, (long)c, host_h(str[0], strlen(str[0]))); (void)s; (void)c; (void)str; (void)l; }
void glLinkProgram(GLuint p) { HOST_GL_ENTER(); host_gltrace("glLinkProgram %lu", (unsigned long)p); (void)p; }
void glGetProgramiv(GLuint p, GLenum n, GLint *v) { HOST_GL_ENTER(); host_gltrace("glGetProgramiv %lu %lu", (unsigned long)p, (unsigned long)n); (void)p; (void)n; *v = 1; }
void glGetShaderiv(GLuint s, GLenum n, GLint *v) { HOST_GL_ENTER(); host_gltrace("glGetShaderiv %lu %lu", (unsigned long)s, (unsigned long)n); (void)s; *v = n == GL_INFO_LOG_LENGTH ? 0 : 1; }
void glGetShaderInfoLog(GLuint s, GLsizei m, GLsizei *l, GLchar *i) { HOST_GL_ENTER(); host_gltrace("glGetShaderInfoLog %lu %ld", (unsigned long)s, (long)m); (void)s; (void)m; if (l) *l = 0; if (i && m) i[0] = 0; }
GLint glGetUniformLocation(GLuint p, const GLchar *n) { HOST_GL_ENTER(); host_gltrace("glGetUniformLocation %lu %s", (unsigned long)p, n); (void)p; (void)n; return 1; }
void glBlendEquation(GLenum m) { HOST_GL_ENTER(); host_gltrace("glBlendEquation %lu", (unsigned long)m); (void)m; }
void glBlendFunc(GLenum a, GLenum b) { HOST_GL_ENTER(); host_gltrace("glBlendFunc %lu %lu", (unsigned long)a, (unsigned long)b); (void)a; (void)b; }
void glBufferData(GLenum t, GLsizei s, const void *d, GLenum u) { HOST_GL_ENTER(); host_gltrace_b("glBufferData %lu %ld %lu %08x", (unsigned long)t, (long)s, (unsigned long)u, d ? host_h(d, s) : 0); (void)t; (void)s; (void)d; (void)u;  hs_data(t, s, d); }
void glBufferSubData(GLenum t, GLintptr o, GLsizeiptr s, const void *d) { HOST_GL_ENTER(); host_gltrace_b("glBufferSubData %lu %ld %ld %08x", (unsigned long)t, (long)o, (long)s, host_h(d, s)); (void)t; (void)o; (void)s; (void)d;  hs_sub(t, o, s, d); }
void glClear(GLbitfield m) { HOST_GL_ENTER(); host_gltrace("glClear %lu", (unsigned long)m); (void)m; }
void glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { HOST_GL_ENTER(); host_gltrace("glClearColor %a %a %a %a", (double)r, (double)g, (double)b, (double)a); (void)r; (void)g; (void)b; (void)a; }
void glClearStencil(GLint s) { HOST_GL_ENTER(); host_gltrace("glClearStencil %ld", (long)s); (void)s; }
void glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) { HOST_GL_ENTER(); host_gltrace("glColorMask %lu %lu %lu %lu", (unsigned long)r, (unsigned long)g, (unsigned long)b, (unsigned long)a); (void)r; (void)g; (void)b; (void)a; }
void glCompressedTexImage2D(GLenum t, GLint l, GLenum f, GLsizei w, GLsizei h, GLint b, GLsizei s, const void *d) { HOST_GL_ENTER(); host_gltrace("glCompressedTexImage2D %lu %ld %lu %ld %ld %ld %ld %08x", (unsigned long)t, (long)l, (unsigned long)f, (long)w, (long)h, (long)b, (long)s, host_h(d, s)); (void)t; (void)l; (void)f; (void)w; (void)h; (void)b; (void)s; (void)d; }
void glCullFace(GLenum m) { HOST_GL_ENTER(); host_gltrace("glCullFace %lu", (unsigned long)m); (void)m; }
void glDepthFunc(GLenum f) { HOST_GL_ENTER(); host_gltrace("glDepthFunc %lu", (unsigned long)f); (void)f; }
void glDepthMask(GLboolean f) { HOST_GL_ENTER(); host_gltrace("glDepthMask %lu", (unsigned long)f); (void)f; }
void glDepthRangef(GLfloat a, GLfloat b) { HOST_GL_ENTER(); host_gltrace("glDepthRangef %a %a", (double)a, (double)b); (void)a; (void)b; }
void glDisable(GLenum c) { HOST_GL_ENTER(); host_gltrace("glDisable %lu", (unsigned long)c); (void)c; }
void glEnable(GLenum c) { HOST_GL_ENTER(); host_gltrace("glEnable %lu", (unsigned long)c); (void)c; }
void glDisableVertexAttribArray(GLuint i) { HOST_GL_ENTER(); host_gltrace_b("glDisableVertexAttribArray %lu", (unsigned long)i); (void)i;  if (i < 16) ha[i].on = 0; }
void glEnableVertexAttribArray(GLuint i) { HOST_GL_ENTER(); host_gltrace_b("glEnableVertexAttribArray %lu", (unsigned long)i); (void)i;  if (i < 16) ha[i].on = 1; }
void glDrawArrays(GLenum m, GLint f, GLsizei c) { HOST_GL_ENTER(); host_gltrace("glDrawArrays %lu %ld %ld", (unsigned long)m, (long)f, (long)c); (void)m; (void)f; (void)c;  hs_draw_any(m, 0, 0, (uint32_t)f, (uint32_t)c); }
void glDrawElements(GLenum m, GLsizei c, GLenum t, const void *i) { HOST_GL_ENTER(); host_gltrace("glDrawElements %lu %ld %lu %lx", (unsigned long)m, (long)c, (unsigned long)t, (unsigned long)(uintptr_t)i); (void)m; (void)c; (void)t; (void)i;  hs_draw_any(m, 1, (uintptr_t)i, 0, (uint32_t)c); }
void glFinish(void) { HOST_GL_ENTER(); host_gltrace("glFinish ");}
void glFrontFace(GLenum m) { HOST_GL_ENTER(); host_gltrace("glFrontFace %lu", (unsigned long)m); (void)m; }
/* the matrix stack's two matrices (they read back as zeros before, so the camera's matrices were 0 on the host) */
static float hm_m[2][16]; static int hm_i;             /* 0 modelview, 1 projection; column-major */
static void hm_mul(const float *b) {                   /* current = current x b */
    float *a = hm_m[hm_i], o[16];
    for (int c = 0; c < 4; c++) for (int r = 0; r < 4; r++) {
        float v = 0; for (int k = 0; k < 4; k++) v += a[k * 4 + r] * b[c * 4 + k];
        o[c * 4 + r] = v;
    }
    memcpy(a, o, sizeof o);
}
void glFrustum(GLdouble l, GLdouble r, GLdouble b, GLdouble t, GLdouble n, GLdouble f) {
    float m[16] = { 0 };
    m[0] = (float)(2 * n / (r - l)); m[5] = (float)(2 * n / (t - b)); m[8] = (float)((r + l) / (r - l)); m[9] = (float)((t + b) / (t - b));
    m[10] = (float)(-(f + n) / (f - n)); m[11] = -1; m[14] = (float)(-2 * f * n / (f - n));
    hm_mul(m);
}
static void host_getf(GLenum p, GLfloat *d) { HOST_GL_ENTER(); host_gltrace("glGetFloatv %lu", (unsigned long)p); memset(d, 0, 16 * sizeof(float)); }
void glGetFloatv(GLenum p, GLfloat *d) {   /* (the matrix stack: the main thread's own, rq.h; not traced) */
    if (p != GL_MODELVIEW_MATRIX && p != GL_PROJECTION_MATRIX) { host_getf(p, d); return; }
    memcpy(d, hm_m[p == GL_PROJECTION_MATRIX], 16 * sizeof(float));
}
void glLoadIdentity(void) { for (int i = 0; i < 16; i++) hm_m[hm_i][i] = i % 5 == 0; }
void glLoadMatrixf(const GLfloat *m) { memcpy(hm_m[hm_i], m, 16 * sizeof(float)); }
void glMatrixMode(GLenum m) { hm_i = m == GL_PROJECTION; }
void glPolygonOffset(GLfloat f, GLfloat u) { HOST_GL_ENTER(); host_gltrace("glPolygonOffset %a %a", (double)f, (double)u); (void)f; (void)u; }
void glReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum t, void *d) { HOST_GL_ENTER(); host_gltrace("glReadPixels %ld %ld %ld %ld %lu %lu", (long)x, (long)y, (long)w, (long)h, (unsigned long)f, (unsigned long)t); (void)x; (void)y; (void)f; (void)t; memset(d, 0, (size_t)w * h * 4); }
void glRotatef(GLfloat a, GLfloat x, GLfloat y, GLfloat z) {   /* (a unit axis) */
    float g = a * 0.017453292519943295f, c = cosf(g), s = sinf(g), k = 1 - c;
    float m[16] = { x * x * k + c, y * x * k + z * s, x * z * k - y * s, 0, x * y * k - z * s, y * y * k + c, y * z * k + x * s, 0,
                    x * z * k + y * s, y * z * k - x * s, z * z * k + c, 0, 0, 0, 0, 1 };
    hm_mul(m);
}
void glTranslatef(GLfloat x, GLfloat y, GLfloat z) { float m[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, y, z, 1 }; hm_mul(m); }
void glStencilFunc(GLenum f, GLint r, GLuint m) { HOST_GL_ENTER(); host_gltrace("glStencilFunc %lu %ld %lu", (unsigned long)f, (long)r, (unsigned long)m); (void)f; (void)r; (void)m; }
void glStencilMask(GLuint m) { HOST_GL_ENTER(); host_gltrace("glStencilMask %lu", (unsigned long)m); (void)m; }
void glStencilOp(GLenum a, GLenum b, GLenum c) { HOST_GL_ENTER(); host_gltrace("glStencilOp %lu %lu %lu", (unsigned long)a, (unsigned long)b, (unsigned long)c); (void)a; (void)b; (void)c; }
void glTexImage2D(GLenum t, GLint l, GLint i, GLsizei w, GLsizei h, GLint b, GLenum f, GLenum ty, const void *d) { HOST_GL_ENTER(); host_gltrace("glTexImage2D %lu %ld %ld %ld %ld %ld %lu %lu %08x", (unsigned long)t, (long)l, (long)i, (long)w, (long)h, (long)b, (unsigned long)f, (unsigned long)ty, d ? host_h(d, (size_t)w * h * 4) : 0); (void)t; (void)l; (void)i; (void)w; (void)h; (void)b; (void)f; (void)ty; (void)d; }
void glTexSubImage2D(GLenum t, GLint l, GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum ty, const void *d) { HOST_GL_ENTER(); host_gltrace("glTexSubImage2D %lu %ld %ld %ld %ld %ld %lu %lu %08x", (unsigned long)t, (long)l, (long)x, (long)y, (long)w, (long)h, (unsigned long)f, (unsigned long)ty, host_h(d, (size_t)w * h * (f == GL_RGBA ? 4 : 1))); (void)t; (void)l; (void)x; (void)y; (void)w; (void)h; (void)f; (void)ty; (void)d; }
void glTexParameterf(GLenum t, GLenum p, GLfloat v) { HOST_GL_ENTER(); host_gltrace("glTexParameterf %lu %lu %a", (unsigned long)t, (unsigned long)p, (double)v); (void)t; (void)p; (void)v; }
void glTexParameteri(GLenum t, GLenum p, GLint v) { HOST_GL_ENTER(); host_gltrace("glTexParameteri %lu %lu %ld", (unsigned long)t, (unsigned long)p, (long)v); (void)t; (void)p; (void)v; }
void glUniform1f(GLint l, GLfloat a) { HOST_GL_ENTER(); host_gltrace("glUniform1f %ld %a", (long)l, (double)a); (void)l; (void)a; }
void glUniform1i(GLint l, GLint a) { HOST_GL_ENTER(); host_gltrace("glUniform1i %ld %ld", (long)l, (long)a); (void)l; (void)a; }
void glUniform2f(GLint l, GLfloat a, GLfloat b) { HOST_GL_ENTER(); host_gltrace("glUniform2f %ld %a %a", (long)l, (double)a, (double)b); (void)l; (void)a; (void)b; }
void glUniform3fv(GLint l, GLsizei c, const GLfloat *v) { HOST_GL_ENTER(); host_gltrace("glUniform3fv %ld %ld %08x", (long)l, (long)c, host_h(v, c * 12)); (void)l; (void)c; (void)v; }
void glUniform4f(GLint l, GLfloat a, GLfloat b, GLfloat c, GLfloat d) { HOST_GL_ENTER(); host_gltrace("glUniform4f %ld %a %a %a %a", (long)l, (double)a, (double)b, (double)c, (double)d); (void)l; (void)a; (void)b; (void)c; (void)d; }
void glUniform4fv(GLint l, GLsizei c, const GLfloat *v) { HOST_GL_ENTER(); host_gltrace("glUniform4fv %ld %ld %08x", (long)l, (long)c, host_h(v, c * 16)); (void)l; (void)c; (void)v; }
void glUniformMatrix4fv(GLint l, GLsizei c, GLboolean t, const GLfloat *v) { HOST_GL_ENTER(); host_gltrace("glUniformMatrix4fv %ld %ld %lu %08x", (long)l, (long)c, (unsigned long)t, host_h(v, c * 64)); (void)l; (void)c; (void)t; (void)v; }
void glVertexAttribPointer(GLuint i, GLint s, GLenum t, GLboolean n, GLsizei st, const void *p) { HOST_GL_ENTER(); host_gltrace_b("glVertexAttribPointer %lu %ld %lu %lu %ld %lx", (unsigned long)i, (long)s, (unsigned long)t, (unsigned long)n, (long)st, (unsigned long)(uintptr_t)p); (void)i; (void)s; (void)t; (void)n; (void)st; (void)p;  if (i < 16) { ha[i].buf = hs_arr; ha[i].ofs = (uintptr_t)p; ha[i].size = s; ha[i].type = t; ha[i].stride = st; } }
void glViewport(GLint x, GLint y, GLsizei w, GLsizei h) { HOST_GL_ENTER(); host_gltrace("glViewport %ld %ld %ld %ld", (long)x, (long)y, (long)w, (long)h); (void)x; (void)y; (void)w; (void)h; }

GLboolean glIsEnabled(GLenum c) { HOST_GL_ENTER(); host_gltrace("glIsEnabled %lu", (unsigned long)c); (void)c; return GL_FALSE; }
void glGetBooleanv(GLenum p, GLboolean *v) { HOST_GL_ENTER(); host_gltrace("glGetBooleanv %lu", (unsigned long)p); (void)p; *v = GL_FALSE; }
static uint8_t host_map[1 << 20];
void * glMapBufferRange(GLenum t, GLintptr o, GLsizeiptr l, GLbitfield a) { HOST_GL_ENTER(); host_gltrace_b("glMapBufferRange %lu %ld %ld %lu", (unsigned long)t, (long)o, (long)l, (unsigned long)a); (void)l; (void)a; return hs_map(t, o); }
GLboolean glUnmapBuffer(GLenum t) { HOST_GL_ENTER(); host_gltrace_b("glUnmapBuffer %lu", (unsigned long)t); (void)t; return GL_TRUE; }
void * vglGetTexDataPointer(GLenum t) { HOST_GL_ENTER(); host_gltrace("vglGetTexDataPointer %lu", (unsigned long)t); (void)t; return NULL; }

/* vitaGL's own */
int DISPLAY_STRIDE = 960;
unsigned int gxm_back_buffer_index;
static uint8_t host_bb[2][960 * 544 * 4];
void *gxm_color_surfaces_addr[3] = { host_bb[0], host_bb[1], host_bb[0] };
unsigned int gxm_front_buffer_index;   /* vitaGL's queued buffer: 0 */
SceGxmDepthStencilSurface gxm_depth_stencil_surface;
static struct { void *p; uint16_t sess; void *site; } va[4096];
void * vglAlloc(uint32_t size, vglMemType type) { HOST_GL_ENTER(); host_gltrace("vglAlloc %lu %lu", (unsigned long)size, (unsigned long)type);
    (void)type;
    void *p = calloc(1, size);
    for (int i = 0; i < 4096; i++) if (!va[i].p) { va[i].p = p; va[i].sess = (uint16_t)host_session; va[i].site = SITE; return p; }
    return p;
}
void vglFree(void *a) { HOST_GL_ENTER(); host_gltrace("vglFree %lx", (unsigned long)(uintptr_t)a);
    if (!a) return;
    for (int i = 0; i < 4096; i++) if (va[i].p == a) { va[i].p = NULL; free(a); return; }
    host_problem("vglFree of a block it did not allocate (%p)", a);
}
int host_vgl_report(int sess) {
    int c = 0;
    for (int i = 0; i < 4096; i++) if (va[i].p && (sess < 0 || va[i].sess == sess)) { c++; host_site_print("  vglAlloc block (session %d%.0d) made at", va[i].sess, 0, va[i].site); }
    return c;
}
size_t vglMemFree(vglMemType t) { HOST_GL_ENTER(); host_gltrace("vglMemFree %lu", (unsigned long)t); (void)t; return 64u << 20; }
size_t vglMemTotal(vglMemType t) { HOST_GL_ENTER(); host_gltrace("vglMemTotal %lu", (unsigned long)t); (void)t; return 128u << 20; }
void vglOverloadTexDataPointer(GLenum t, void *d) { HOST_GL_ENTER(); host_gltrace("vglOverloadTexDataPointer %lu %lx", (unsigned long)t, (unsigned long)(uintptr_t)d); (void)t; (void)d; }
static SceGxmTexture host_gt;
SceGxmTexture * vglGetGxmTexture(GLenum t) { HOST_GL_ENTER(); host_gltrace("vglGetGxmTexture %lu", (unsigned long)t); (void)t; return &host_gt; }
void * sceGxmTextureGetData(const SceGxmTexture *t) { HOST_GL_ENTER(); host_gltrace("sceGxmTextureGetData "); (void)t; return NULL; }
int sceGxmTextureSetData(SceGxmTexture *t, const void *d) { HOST_GL_ENTER(); host_gltrace("sceGxmTextureSetData %lx %lx", (unsigned long)(uintptr_t)t, (unsigned long)(uintptr_t)d); (void)t; (void)d; return 0; }
int sceGxmTransferFinish(void) { HOST_GL_ENTER(); host_gltrace("sceGxmTransferFinish "); return 0; }
int sceGxmDisplayQueueFinish(void) { HOST_GL_ENTER(); host_gltrace("sceGxmDisplayQueueFinish "); return 0; }
/* dynamic resolution's calls (main.c rs_make: never reached on the host, which stays native) */
void glGenRenderbuffers(GLsizei n, GLuint *b) { HOST_GL_ENTER(); host_gltrace("glGenRenderbuffers %ld", (long)n); for (int i = 0; i < n; i++) b[i] = 0; }
void glBindRenderbuffer(GLenum t, GLuint b) { HOST_GL_ENTER(); host_gltrace("glBindRenderbuffer %lu %lu", (unsigned long)t, (unsigned long)b); }
void glRenderbufferStorage(GLenum t, GLenum f, GLsizei w, GLsizei h) { HOST_GL_ENTER(); host_gltrace("glRenderbufferStorage %lu %lu %ld %ld", (unsigned long)t, (unsigned long)f, (long)w, (long)h); }
void glFramebufferRenderbuffer(GLenum t, GLenum a, GLenum rt, GLuint b) { HOST_GL_ENTER(); host_gltrace("glFramebufferRenderbuffer %lu %lu %lu %lu", (unsigned long)t, (unsigned long)a, (unsigned long)rt, (unsigned long)b); }
GLenum glCheckFramebufferStatus(GLenum t) { HOST_GL_ENTER(); host_gltrace("glCheckFramebufferStatus %lu", (unsigned long)t); (void)t; return GL_FRAMEBUFFER_COMPLETE; }
SceGxmDepthStencilSurface *vglGetFramebufferDepthStencil(GLuint f) { HOST_GL_ENTER(); host_gltrace("vglGetFramebufferDepthStencil %lu", (unsigned long)f); (void)f; return NULL; }
void (*vgl_scene_end_cb)(uint32_t fence_value);
SceGxmContext *gxm_context;   /* (vitaGL's; the host has none) */
void sceGxmSetRegionClip(SceGxmContext *c, SceGxmRegionClipMode m, unsigned int x0, unsigned int y0, unsigned int x1, unsigned int y1) { HOST_GL_ENTER(); host_gltrace("sceGxmSetRegionClip %d %u %u %u %u", (int)m, x0, y0, x1, y1); (void)c; }
void sceGxmDepthStencilSurfaceSetForceLoadMode(SceGxmDepthStencilSurface *s, SceGxmDepthStencilForceLoadMode m) { HOST_GL_ENTER(); host_gltrace("sceGxmDepthStencilSurfaceSetForceLoadMode %lx %lu", (unsigned long)(uintptr_t)s, (unsigned long)m); (void)s; (void)m; }
void sceGxmDepthStencilSurfaceSetForceStoreMode(SceGxmDepthStencilSurface *s, SceGxmDepthStencilForceStoreMode m) { HOST_GL_ENTER(); host_gltrace("sceGxmDepthStencilSurfaceSetForceStoreMode %lx %lu", (unsigned long)(uintptr_t)s, (unsigned long)m); (void)s; (void)m; }
GLboolean vglInitWithCustomThreshold(int pool, int w, int h, int ram, int cdram, int phy, int cdlg, SceGxmMultisampleMode msaa) {
    (void)pool; (void)w; (void)h; (void)ram; (void)cdram; (void)phy; (void)cdlg; (void)msaa; return GL_TRUE;
}
void vglSetupRuntimeShaderCompiler(shark_opt opt_level, int32_t use_fastmath, int32_t use_fastprecision, int32_t use_fastint) { (void)opt_level; (void)use_fastmath; (void)use_fastprecision; (void)use_fastint; }
void vglSwapBuffers(GLboolean h) { HOST_GL_ENTER(); host_gltrace("vglSwapBuffers %lu", (unsigned long)h); (void)h; host_vblank(1); }
void vglWaitVblankStart(GLboolean e) { HOST_GL_ENTER(); host_gltrace("vglWaitVblankStart %lu", (unsigned long)e); (void)e; }
void shark_install_log_cb(void (*cb)(const char *msg, shark_log_level msg_level, int line)) { (void)cb; }
