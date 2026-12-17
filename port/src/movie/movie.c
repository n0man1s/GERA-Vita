/* Pre-rendered movie playback (see movie.h. Original GERA code. */
#include "movie/movie.h"
#include "core/stalllog.h"
#include "movie/movie_data.h"
#include "audio/snd.h"
#include "movie/movie_yuv.h"
#include "render/eagl_shpx.h"
#include <vitaGL.h>
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <psp2/ctrl.h>
#include <psp2/display.h>
#include <psp2/gxm.h>
#include <psp2/power.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <malloc.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>
#include <stdint.h>
#include "render/rq.h"
#include "core/bytes.h"
#include "ui/eagl_xfn.h"

#define SCR_W 960.0f
#define SCR_H 544.0f
#define NQ    8 /* decoded frames queued ahead of the display */

static char g_root[128];
static void (*g_log)(const char *);
#ifdef GERA_PROF
extern void (*eagl_prof_mark)(const char *label); /* (profile builds: the movie's stages in the frame's sections) */
#define MPM(l) (eagl_prof_mark ? eagl_prof_mark(l) : (void)0)
/* (profile builds) movie set-ups (tb0 .. tb1), their us, the longest */
uint64_t movie_pf[3];
#else
#define MPM(l) ((void)0)
#endif
static int g_sub_option = 1;

static void logf_(const char *fmt, ...) {
    if (!g_log) return;
    char b[512];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    g_log(b);
}

void movie_init(const char *data_root, void (*log)(const char *line)) {
    snprintf(g_root, sizeof g_root, "%s", data_root);
    g_log = log;
}
void movie_set_subtitle_option(int on) {
    g_sub_option = on != 0;
}

static void movie_path(char *out, int cap, const char *base, const char *ext)
{
    snprintf(out, (size_t)cap, "%sDATA/SHARED/MOVIES/%s.%s", g_root, base, ext);
}

static uint8_t *slurp(const char *p, size_t *n) {
    FILE *f = fopen(p, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long l = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *d = l > 0 ? malloc((size_t)l + 1) : NULL;
    if (d && fread(d, 1, (size_t)l, f) != (size_t)l) {
        free(d);
        d = NULL;
    }
    fclose(f);
    if (d) {
        d[l] = 0;
        *n = (size_t)l;
    }
    return d;
}

int movie_find(const char *name, char *base, int cap) {
    if (!movie_base_name(name, base, cap)) return 0;
    char p[256];
    movie_path(p, sizeof p, base, "vp6");
    FILE *f = fopen(p, "rb");
    if (!f) { /* the movie files are upper case on the disc, the subtitle files lower case; names come in both */
        for (char *c = base; *c; c++)
            if (*c >= 'a' && *c <= 'z') *c -= 32;
        movie_path(p, sizeof p, base, "vp6");
        f = fopen(p, "rb");
    }
    if (!f) return 0;
    fclose(f);
    return 1;
}

/* ------------------------------------------------------------------ input */
static uint32_t g_prev_buttons;
/* GERA: the presences the presenter thread saw (every v-blank) since the last poll: the main thread's polls can be
 * seconds apart beside a load, and a tap between two of them was lost */
static volatile uint32_t g_pres_latch;
static uint32_t skip_mask(int set) {
    uint32_t m = SCE_CTRL_CROSS | SCE_CTRL_SELECT;
    if (set == MOVIE_SKIP_SHELL)
        m |= SCE_CTRL_SQUARE | SCE_CTRL_LTRIGGER | SCE_CTRL_RTRIGGER | SCE_CTRL_START | SCE_CTRL_UP | SCE_CTRL_DOWN |
             SCE_CTRL_LEFT | SCE_CTRL_RIGHT | SCE_CTRL_TRIANGLE;
    return m;
}
int movie_pressed(int set) {
    SceCtrlData pad;
    sceCtrlPeekBufferPositive(0, &pad, 1);
    uint32_t pr = (pad.buttons & ~g_prev_buttons) | __atomic_exchange_n(&g_pres_latch, 0, __ATOMIC_ACQ_REL);
    g_prev_buttons = pad.buttons;
    uint32_t m = skip_mask(set);
    if (pr & m) logf_("movie: skip buttons 0x%08x (held 0x%08x)", (unsigned)(pr & m), (unsigned)pad.buttons);
    return (pr & m) != 0;
}

/* ------------------------------------------------------------------ decode thread */
typedef struct {
    FILE *f;
    MovieHeader h;
    int cw, ch; /* chroma plane size */
    /* the decoder's own frames (references: VP6 decodes each into a new pool buffer) */
    AVFrame *q[NQ];
    int qframe[NQ];
    volatile uint32_t wr, rd; /* frames written (decoder) / taken (display) */
    volatile int eof, stop, error;
    double dec_sum;
    float dec_max;
    int dec_n;
    double wait_ms; /* (measurement) the decoder held by a full queue */
    /* (measurement) the decoder waiting on the read-ahead, the longest wait */
    double read_ms;
    float read_max;
    pthread_t th;
    /* the read-ahead: a thread of its own reads the file in blocks into a fixed ring, so the decoder never waits
     * behind other reads of the memory card (the compartment reader's) */
    uint8_t *ra;
    volatile uint32_t ra_wr, ra_rd;
    volatile int ra_eof;
    SceUID ra_th;
    uint32_t ra_total;
    /* the catch-up: the clock the display follows (ms; -1 not yet), the frames walked so far (decoded or skipped) */
    volatile int clock_ms, nframes;
    int skip_events, skipped; /* (measurement) catch-ups to a key frame, inter frames not decoded */
    struct {
        int from, to, lag_ms, why;
    } cu[8];          /* (measurement) the first catch-ups, logged by movie_end */
    volatile int uid; /* (measurement) its kernel thread id */
} Dec;

#define LOAD(x)     __atomic_load_n(&(x), __ATOMIC_ACQUIRE)
#define STORE(x, v) __atomic_store_n(&(x), (v), __ATOMIC_RELEASE)

static void copy_plane(uint8_t *dst, int w, int h, const uint8_t *src, int ls) {
    for (int y = 0; y < h; y++) memcpy(dst + (size_t)y * w, src + (ptrdiff_t)y * ls, (size_t)w);
}

#define RA_SIZE         (2u << 20) /* 2 MB: about 9 s of the most demanding movie (CREDITS, 0.22 MB/s) */
#define RA_BLOCK        (64u << 10)
/* the catch-up (dec_thread_body): from CATCHUP_MS behind the clock, to a key frame due within CATCHUP_NEAR_MS of the
 * clock (found ahead in the read-ahead), so the picture holds about as long as it lags; from CATCHUP_HARD_MS, to the
 * next key frame wherever it is (up to 4 s on, 120 frames). With no key frame left before the end, it does not skip. */
#define CATCHUP_MS      250
#define CATCHUP_NEAR_MS 300
#define CATCHUP_HARD_MS 1000
static int ra_thread(SceSize argc, void *argp) {
    (void)argc;
    Dec *d = *(Dec **)argp;
    movie_watch_thread("movie read-ahead");
    while (!LOAD(d->stop)) {
        uint32_t wr = d->ra_wr, rd = LOAD(d->ra_rd);
        if (RA_SIZE - (wr - rd) < RA_BLOCK) {
            sceKernelDelayThread(2000);
            continue;
        } /* full: room first */
        uint32_t off = wr % RA_SIZE; /* (a multiple of RA_BLOCK until the last, short block) */
        size_t got = fread(d->ra + off, 1, RA_BLOCK, d->f);
        if (got) {
            d->ra_total += (uint32_t)got;
            STORE(d->ra_wr, wr + (uint32_t)got);
        }
        /* the end of the file (or a read error: the same for the decoder) */
        if (got < RA_BLOCK) break;
    }
    STORE(d->ra_eof, 1);
    return 0;
}
/* n bytes of the file from the read-ahead into dst (NULL: passed over); 0 at its end or when stopped */
static int ra_get(Dec *d, uint8_t *dst, uint32_t n) {
    while (n) {
        uint32_t rd = d->ra_rd, av = LOAD(d->ra_wr) - rd;
        if (!av) {
            if (LOAD(d->stop)) return 0;
            if (LOAD(d->ra_eof) && LOAD(d->ra_wr) == rd) return 0;
            uint64_t w0 = sceKernelGetProcessTimeWide();
            sceKernelDelayThread(1000);
            float wm = (float)(sceKernelGetProcessTimeWide() - w0) / 1000.0f;
            d->read_ms += wm;
            if (wm > d->read_max) d->read_max = wm;
            continue;
        }
        uint32_t off = rd % RA_SIZE, c = av < n ? av : n;
        if (c > RA_SIZE - off) c = RA_SIZE - off;
        if (dst) {
            memcpy(dst, d->ra + off, c);
            dst += c;
        }
        STORE(d->ra_rd, rd + c);
        n -= c;
    }
    return 1;
}

/* n bytes at offset off past the decoder's position, if the read-ahead already holds them */
static int ra_peek(Dec *d, uint32_t off, uint8_t *dst, uint32_t n) {
    uint32_t rd = d->ra_rd;
    if (LOAD(d->ra_wr) - rd < off + n) return 0;
    for (uint32_t i = 0; i < n; i++) dst[i] = d->ra[(rd + off + i) % RA_SIZE];
    return 1;
}
/* the next key frame after the current chunk (its payload of n bytes still unread): its frame index, -1 if the
 * read-ahead does not reach one yet, -2 if none is left before the end of the file */
static int ra_next_key(Dec *d, uint32_t n, int frame) {
    uint32_t off = n;
    for (;;) {
        uint8_t hd[8];
        uint32_t sz;
        if (!ra_peek(d, off, hd, 8)) return LOAD(d->ra_eof) && LOAD(d->ra_wr) - d->ra_rd <= off + 8 ? -2 : -1;
        int k = movie_chunk(hd, &sz);
        if (k < 0 || sz < 8) return -2;
        if (k == MOVIE_CHUNK_KEY) return frame + 1;
        if (k == MOVIE_CHUNK_INTER) frame++;
        off += sz;
    }
}

static void *dec_thread_body(void *arg) {
    Dec *d = arg;
    STORE(d->uid, sceKernelGetThreadId());
    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_VP6);
    AVCodecContext *cx = codec ? avcodec_alloc_context3(codec) : NULL;
    AVPacket *pkt = av_packet_alloc();
    AVFrame *fr = av_frame_alloc();
    uint8_t *buf = NULL;
    size_t cap = 0;
    if (!cx || !pkt || !fr) {
        d->error = 1;
        goto out;
    }
    cx->width = d->h.width;
    cx->height = d->h.height;
    if (avcodec_open2(cx, codec, NULL) < 0) {
        d->error = 2;
        goto out;
    }
    int frame = 0, skipping = 0;
    double fps = (double)d->h.rate_num / d->h.rate_den;
    while (!LOAD(d->stop)) {
        uint8_t hd[8];
        uint32_t sz;
        if (!ra_get(d, hd, 8)) break;
        int k = movie_chunk(hd, &sz);
        /* (SCEl ends the soundtrack only: HO_IG02 has 11 frames after it) */
        if (k < 0 || sz < 8) break;
        if (k != MOVIE_CHUNK_KEY && k != MOVIE_CHUNK_INTER) {
            if (!ra_get(d, NULL, sz - 8)) break;
            continue;
        }
        size_t n = sz - 8;
        /* GERA: the catch-up. Every VP6 frame is the next one's reference (vp56.c: CURRENT becomes PREVIOUS), so a
         * frame can only be left out together with all of them up to the next key frame (at most 120 frames apart in
         * the game's movies). When the next frame is CATCHUP_MS behind the clock, the inter frames are passed over
         * unread by the decoder; the display holds the last frame until the key frame's time. */
        if (k == MOVIE_CHUNK_KEY)
            skipping = 0;
        else if (!skipping) {
            int c = LOAD(d->clock_ms);
            double lag = c >= 0 ? (double)c - frame * 1000.0 / fps : 0;
            if (lag >= CATCHUP_MS) {
                int key = ra_next_key(d, (uint32_t)n, frame), why = 0;
                if (key >= 0 && key * 1000.0 / fps - c <= CATCHUP_NEAR_MS)
                    why = 1; /* a key frame near the clock */
                else if (key != -2 && lag >= CATCHUP_HARD_MS)
                    why = 2; /* far behind: the next one */
                if (why) {
                    skipping = 1;
                    if (d->skip_events < 8) {
                        d->cu[d->skip_events].from = frame;
                        d->cu[d->skip_events].to = key;
                        d->cu[d->skip_events].lag_ms = (int)lag;
                        d->cu[d->skip_events].why = why;
                    }
                    d->skip_events++;
                }
            }
        }
        if (skipping) {
            if (!ra_get(d, NULL, (uint32_t)n)) break;
            frame++;
            d->skipped++;
            STORE(d->nframes, frame);
            continue;
        }
        if (n + AV_INPUT_BUFFER_PADDING_SIZE > cap) {
            cap = n + AV_INPUT_BUFFER_PADDING_SIZE;
            uint8_t *nb = realloc(buf, cap);
            if (!nb) {
                d->error = 3;
                break;
            }
            buf = nb;
        }
        if (!ra_get(d, buf, (uint32_t)n)) break;
        memset(buf + n, 0, AV_INPUT_BUFFER_PADDING_SIZE);
        uint64_t t0 = sceKernelGetProcessTimeWide();
        pkt->data = buf;
        pkt->size = (int)n;
        /* a bad frame: the next one follows */
        if (avcodec_send_packet(cx, pkt) < 0) {
            frame++;
            STORE(d->nframes, frame);
            continue;
        }
        while (avcodec_receive_frame(cx, fr) == 0) {
            float ms = (float)(sceKernelGetProcessTimeWide() - t0) / 1000.0f;
            d->dec_sum += ms;
            d->dec_n++;
            if (ms > d->dec_max) d->dec_max = ms;
            {
                uint64_t w0 = sceKernelGetProcessTimeWide();
                while (LOAD(d->wr) - LOAD(d->rd) >= NQ && !LOAD(d->stop)) sceKernelDelayThread(2000);
                d->wait_ms += (double)(sceKernelGetProcessTimeWide() - w0) / 1000.0;
            }
            if (LOAD(d->stop)) break;
            uint32_t w = LOAD(d->wr) % NQ;
            av_frame_unref(d->q[w]); /* (the display is done with it: rd has passed it) */
            /* no copy: ff_vp56_decode_frame gets a new buffer for each frame */
            av_frame_move_ref(d->q[w], fr);
            d->qframe[w] = frame;
            STORE(d->wr, LOAD(d->wr) + 1);
            t0 = sceKernelGetProcessTimeWide();
        }
        frame++;
        STORE(d->nframes, frame);
    }
out:
    if (cx) avcodec_free_context(&cx);
    av_packet_free(&pkt);
    av_frame_free(&fr);
    free(buf);
    STORE(d->eof, 1);
    return NULL;
}
static void *dec_thread(void *arg) {
    sceKernelChangeThreadCpuAffinityMask(0, SCE_KERNEL_CPU_MASK_USER_0); /* beside the (mostly waiting) display */
    return dec_thread_body(arg);
}

/* ------------------------------------------------------------------ drawing */
typedef struct {
    GLuint p;
    GLint scr;
} MProg;
static MProg g_yuv, g_txt;
static GLuint g_tex[3];
static int g_gl_ready;
static const char *VS =
    "attribute vec2 aPos; attribute vec2 aUv0; attribute vec4 aCol; uniform vec2 scr;\n"
    "varying vec2 vUv; varying vec4 vCol;\n"
    "void main() { gl_Position = vec4(aPos.x / scr.x * 2.0 - 1.0, 1.0 - aPos.y / scr.y * 2.0, 0.0, 1.0); vUv = aUv0; vCol = aCol; }\n";
/* full-range factors */
static const char *FS_YUV =
    "uniform sampler2D ty; uniform sampler2D tu; uniform sampler2D tv; varying vec2 vUv; varying vec4 vCol;\n"
    "void main() { float y = texture2D(ty, vUv).r; float u = texture2D(tu, vUv).r - 0.501961; float v = texture2D(tv, vUv).r - 0.501961;\n"
    "  gl_FragColor = vec4(clamp(vec3(y + 1.402 * v, y - 0.3441 * u - 0.7141 * v, y + 1.772 * u), 0.0, 1.0), 1.0); }\n";
static const char *FS_TXT = "uniform sampler2D tex0; varying vec2 vUv; varying vec4 vCol;\n"
                            "void main() { gl_FragColor = texture2D(tex0, vUv) * vCol; }\n";

static MProg prog(const char *vs, const char *fs) {
    MProg m;
    GLuint v = glCreateShader(GL_VERTEX_SHADER), f = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(v, 1, &vs, NULL);
    glCompileShader(v);
    glShaderSource(f, 1, &fs, NULL);
    glCompileShader(f);
    m.p = glCreateProgram();
    glAttachShader(m.p, v);
    glAttachShader(m.p, f);
    glBindAttribLocation(m.p, 0, "aPos");
    glBindAttribLocation(m.p, 1, "aUv0");
    glBindAttribLocation(m.p, 3, "aCol");
    glLinkProgram(m.p);
    GLint ok = 0;
    glGetProgramiv(m.p, GL_LINK_STATUS, &ok);
    if (!ok) logf_("movie: shader link failed");
    m.scr = glGetUniformLocation(m.p, "scr");
    glUseProgram(m.p);
    const char *s[4] = { "ty", "tu", "tv", "tex0" };
    for (int i = 0; i < 4; i++) {
        GLint l = glGetUniformLocation(m.p, s[i]);
        if (l >= 0) glUniform1i(l, i == 3 ? 0 : i);
    }
    glUseProgram(0);
    return m;
}

typedef struct {
    float x, y, u, v;
    uint32_t c;
} Vtx;
static GLuint g_vbo, g_ibo;
#define MAXQ 512
static void draw_quads(const MProg *m, const Vtx *v, int nq) {
    if (nq > MAXQ) nq = MAXQ;
    if (!g_vbo) {
        glGenBuffers(1, &g_vbo);
        glGenBuffers(1, &g_ibo);
        static uint16_t ix[MAXQ * 6];
        for (int k = 0; k < MAXQ; k++) {
            uint16_t b = (uint16_t)(k * 4);
            ix[k * 6] = b;
            ix[k * 6 + 1] = b + 1;
            ix[k * 6 + 2] = b + 2;
            ix[k * 6 + 3] = b;
            ix[k * 6 + 4] = b + 2;
            ix[k * 6 + 5] = b + 3;
        }
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof ix, ix, GL_STATIC_DRAW);
    }
    glUseProgram(m->p);
    glUniform2f(m->scr, SCR_W, SCR_H);
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(3);
    glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(nq * 4 * sizeof(Vtx)), v, GL_DYNAMIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vtx), (void *)0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Vtx), (void *)8);
    glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vtx), (void *)16);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_ibo);
    glDrawElements(GL_TRIANGLES, nq * 6, GL_UNSIGNED_SHORT, (void *)0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glUseProgram(0);
}
static void quad(Vtx *o, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, uint32_t c) {
    o[0] = (Vtx){ x0, y0, u0, v0, c };
    o[1] = (Vtx){ x1, y0, u1, v0, c };
    o[2] = (Vtx){ x1, y1, u1, v1, c };
    o[3] = (Vtx){ x0, y1, u0, v1, c };
}

/* ---- the subtitle font (DATA/LANGFONT.xfn: level cfg movie_font "data\LANGFONT.sfn", extension -> xfn;
 * the format: eagl_xfn.h) */
static struct {
    EaglXfn x;
    size_t n; /* the file's size */
    int aw, ah;
    GLuint tex;
    int ok, tried;
    uint8_t *rgba;
} F;
static void font_load(void) {
    if (F.tried) return;
    F.tried = 1;
    char p[256];
    snprintf(p, sizeof p, "%sDATA/LANGFONT.xfn", g_root);
    uint8_t *d = slurp(p, &F.n);
    if (!d || F.n < 0x20 || memcmp(d, "FntX", 4)) {
        logf_("movie: no subtitle font %s", p);
        free(d);
        return;
    }
    eagl_xfn_init(&F.x, d);
    /* the atlas through the SHPX decoder: LANGFONT.xfn's is type 0x7b (P8, a 16-colour palette record 0x2a: index 0
     * clear, 1..8 a black outline of rising alpha, 9..15 grey to white) with header flag 0x2000 (swizzled); the HUD's
     * fonts are A8 (0x64), linear, taken as white with that alpha. */
    ShpxImage I;
    uint32_t io = rd32(d + 0x1c);
    int r = io < F.n ? shpx_decode_at(d, (uint32_t)F.n, io, &I) : -1;
    if (r || I.compressed) {
        logf_("movie: subtitle font %s: atlas not decoded (%d, type %#x)", p, r, (unsigned)I.type);
        if (!r) shpx_free(&I);
        return;
    }
    F.aw = I.width;
    F.ah = I.height;
    uint8_t *rgba = malloc((size_t)F.aw * F.ah * 4);
    if (!rgba) {
        shpx_free(&I);
        return;
    }
    memcpy(rgba, I.pixels, (size_t)F.aw * F.ah * 4);
    if (I.type == SHPX_A8)
        for (int i = 0; i < F.aw * F.ah; i++) rgba[i * 4] = rgba[i * 4 + 1] = rgba[i * 4 + 2] = 255;
    shpx_free(&I);
    glGenTextures(1, &F.tex);
    glBindTexture(GL_TEXTURE_2D, F.tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, F.aw, F.ah, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    F.rgba = rgba; /* (kept: the presenter's subtitles) */
    F.ok = 1;
    logf_("movie: subtitle font %s, %d glyphs, atlas %dx%d (type %#x%s)", p, F.x.n, F.aw, F.ah, (unsigned)d[io],
          rd32(d + io + 12) & SHPX_SWIZZLED ? ", swizzled" : "");
}
static const uint8_t *glyph(uint32_t c) { /* (no case fallback: 0x7f) */
    const uint8_t *g = eagl_xfn_find(&F.x, c);
    if (g) return g;
    return c != 0x7f ? glyph(0x7f) : NULL;
}
/* lays out one line at the pen (x, y) at scale s; out == NULL: measures (extent of the glyph boxes) */
static int text_line(const char *t, int len, float x, float y, float s, uint32_t col, Vtx *out, int max, float *w,
                     float *h) {
    float pen = 0, mx = 1e30f, my = 1e30f, Mx = -1e30f, My = -1e30f;
    uint32_t prev = 0;
    int n = 0;
    for (int i = 0; i < len; i++) {
        uint32_t c = (uint8_t)t[i];
        const uint8_t *g = glyph(c);
        if (!g) continue;
        pen += (float)eagl_xfn_kern(&F.x, g, prev);
        float x0 = pen + (int8_t)g[9], y0 = (float)(int8_t)g[10];
        if (x0 < mx) mx = x0;
        if (y0 < my) my = y0;
        if (x0 + g[2] > Mx) Mx = x0 + g[2];
        if (y0 + g[3] > My) My = y0 + g[3];
        if (out && n < max && g[2] && g[3]) {
            float gx = (float)(g[4] | g[5] << 8), gy = (float)(g[6] | g[7] << 8);
            quad(out + n * 4, x + x0 * s, y + y0 * s, x + (x0 + g[2]) * s, y + (y0 + g[3]) * s, gx / F.aw, gy / F.ah,
                 (gx + g[2]) / F.aw, (gy + g[3]) / F.ah, col);
            n++;
        }
        pen += (float)eagl_xfn_advance(&F.x, g);
        prev = g[0] | g[1] << 8;
    }
    if (w) *w = mx < Mx ? Mx : 0;
    if (h) *h = my < My ? My : 0;
    return n;
}

/* width of a string at scale 1 (the glyph boxes' right extent), the widest of its '\n' lines */
static float text_width(const char *t) {
    float wmax = 0;
    for (const char *p = t;;) {
        const char *e = strchr(p, '\n');
        int len = e ? (int)(e - p) : (int)strlen(p);
        float w, h;
        text_line(p, len, 0, 0, 1, 0, NULL, 0, &w, &h);
        if (w > wmax) wmax = w;
        if (!e) break;
        p = e + 1;
    }
    return wmax;
}
static int fits(const char *t, float W) {
    return W > text_width(t);
} /* (strictly wider) */
/* RCMP::WordWrapString, the rows' 8-bit strings at their set-up (the box width +8 as a float,
 * the copy kept at the row's +0x30 and drawn instead of +0x2c): NULL when the string fits as it is. The line grows a
 * word at a time (its next space ended, tested); a line that stops fitting breaks at the space before; a first word
 * that does not fit alone is broken by characters (a '\n' inserted before the first character that overflows, at
 * least one character a line), the space positions moved on by the inserted byte. */
static char *word_wrap(const char *src, float W) {
    if (fits(src, W)) return NULL;
    size_t len = strlen(src);
    char *buf = malloc(len * 2 + 3);
    if (!buf) return NULL;
    memcpy(buf, src, len + 1);
    int n = 0;
    for (const char *p = buf; *p; p++)
        if (*p == ' ') n++;
    char **sp = malloc((size_t)(n ? n : 1) * sizeof *sp);
    if (!sp) {
        free(buf);
        return NULL;
    }
    n = 0;
    for (char *p = buf; *p; p++)
        if (*p == ' ') sp[n++] = p;
    char *line = buf;
    int k = 0, c = 0;
    for (;;) {
        if (k < n) *sp[k] = 0;
        c++;
        if (fits(line, W)) {
            if (k >= n) break;
            /* the next word joins the line */
            *sp[k] = ' ';
            k++;
            continue;
        }
        if (c == 1) { /* the first word alone is too wide */
            if (k < n) *sp[k] = ' ';
            size_t L = strlen(line);
            for (size_t e = 1; e < L + 1; e++) {
                char ch = line[e];
                line[e] = 0;
                int f = fits(line, W);
                line[e] = ch;
                if (f) continue;
                /* one byte opened before character e - 1 */
                memmove(line + e, line + e - 1, L + 2 - e);
                if (e == 1) {
                    line[1] = '\n';
                    line += 2;
                } else {
                    line[e - 1] = '\n';
                    line += e;
                }
                for (int j = k; j < n; j++) sp[j]++;
                c = 0;
                break;
            }
            continue;
        }
        *sp[k - 1] = '\n'; /* the line ends at the space before */
        if (k < n) *sp[k] = ' ';
        line = sp[k - 1] + 1;
        c = 0;
    }
    free(sp);
    return buf;
}
/* the row's text in its box (movie pixels, scaled and offset like the picture), justified, ARGB colour.
 * Lines split at '\n', the string word-wrapped to the box (S->wrap). SHAPE (a background image, whose width would
 * be the wrap's) is unused by the game's tables. */
static int sub_quads(const MovieSubs *S, const MovieSubRow *r, float ox, float oy, float sc, Vtx *v) {
    const char *t = movie_subs_text(S, r);
    if (r && S->wrap && S->wrap[r - S->rows]) t = S->wrap[r - S->rows];
    if (!*t || !F.ok || r->a == 0) return 0;
    int nq = 0, lines = 0;
    float lh = (float)eagl_xfn_line_height(&F.x);
    for (const char *p = t; *p; lines++) {
        const char *e = strchr(p, '\n');
        p = e ? e + 1 : p + strlen(p);
    }
    float bx = ox + r->x * sc, by = oy + r->y * sc, bw = r->w * sc, bh = r->h * sc;
    float th = lines * lh * sc, y;
    if (r->justify_y == MOVIE_JUSTIFY_TOP)
        y = by;
    else if (r->justify_y == MOVIE_JUSTIFY_BOTTOM)
        y = by + bh - th;
    else
        y = by + (bh - th) * 0.5f;
    /* RGBA bytes */
    uint32_t col = (uint32_t)r->r | (uint32_t)r->g << 8 | (uint32_t)r->b << 16 | (uint32_t)r->a << 24;
    for (const char *p = t; *p;) {
        const char *e = strchr(p, '\n');
        int len = e ? (int)(e - p) : (int)strlen(p);
        float w, h;
        text_line(p, len, 0, 0, 1, 0, NULL, 0, &w, &h);
        w *= sc;
        float x = r->justify_x == MOVIE_JUSTIFY_LEFT    ? bx
                  : r->justify_x == MOVIE_JUSTIFY_RIGHT ? bx + bw - w
                                                        : bx + (bw - w) * 0.5f;
        nq += text_line(p, len, x, y, sc, col, v + nq * 4, MAXQ - nq, NULL, NULL);
        y += lh * sc;
        p = e ? e + 1 : p + len;
    }
    return nq;
}
static void draw_sub(const MovieSubs *S, const MovieSubRow *r, float ox, float oy, float sc) {
    static Vtx v[4 * MAXQ];
    int nq = sub_quads(S, r, ox, oy, sc, v);
    if (!nq) return;
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, F.tex);
    draw_quads(&g_txt, v, nq);
    glDisable(GL_BLEND);
}

static void gl_setup(int w, int h, int cw, int ch) {
    if (!g_gl_ready) {
        g_yuv = prog(VS, FS_YUV);
        g_txt = prog(VS, FS_TXT);
        glGenTextures(3, g_tex);
        g_gl_ready = 1;
    }
    int ww[3] = { w, cw, cw }, hh[3] = { h, ch, ch };
    for (int i = 0; i < 3; i++) {
        glBindTexture(GL_TEXTURE_2D, g_tex[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, ww[i], hh[i], 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
}

static void black(int n) /* the screen cleared and presented (twice there) */
{
    for (int i = 0; i < n; i++) {
        glViewport(0, 0, (GLsizei)SCR_W, (GLsizei)SCR_H);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        vglSwapBuffers(GL_FALSE);
    }
}

/* ------------------------------------------------------------------ (measurement) the threads' CPU time */
#define MAXWATCH 8
static struct {
    const char *volatile name;
    volatile int uid;
} g_watch[MAXWATCH];
void movie_watch_thread(const char *name) {
    int id = sceKernelGetThreadId();
    for (int i = 0; i < MAXWATCH; i++) {
        const char *n = LOAD(g_watch[i].name);
        if (n && !strcmp(n, name)) {
            STORE(g_watch[i].uid, id);
            return;
        }
    }
    for (int i = 0; i < MAXWATCH; i++) {
        const char *none = NULL;
        if (__atomic_compare_exchange_n(&g_watch[i].name, &none, name, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            STORE(g_watch[i].uid, id);
            return;
        }
    }
}
int movie_watch_uid(const char *name) /* (measurement) a watched thread's id by name; 0 none */
{
    for (int i = 0; i < MAXWATCH; i++) {
        const char *n = LOAD(g_watch[i].name);
        if (n && !strcmp(n, name)) return LOAD(g_watch[i].uid);
    }
    return 0;
}
static uint64_t run_us(int uid) /* a thread's CPU time so far (us); 0 if gone */
{
    if (uid <= 0) return 0;
    SceKernelThreadInfo ti;
    memset(&ti, 0, sizeof ti);
    ti.size = sizeof ti;
    return sceKernelGetThreadInfo(uid, &ti) < 0 ? 0 : (uint64_t)ti.runClocks;
}

/* ------------------------------------------------------------------ the player loop */
static void (*g_overlay)(void);
void movie_set_overlay(void (*fn)(void)) {
    g_overlay = fn;
}
struct MovieSession {
    int aff0, aff_set; /* the calling thread's CPU mask before movie_begin freed it (movie_end restores) */
    Dec *d;
    MovieStats *st;
    MovieStats own;
    MovieSubs subs;
    FILE *af;
    int have_audio, started;
    double fps;
    float sc, ox, oy;
    char base[64];
    uint64_t t0, twall0;
    int shown, use_wall, done;
    /* (measurement) the gaps between steps (presentations): the longest, those over 50 / 100 ms, the time lost past
     * a frame's 33.4 ms; the steps that found the queue empty while the next frame was due (the decoder behind) */
    uint64_t last_step;
    float gap_max;
    int gap50, gap100;
    double gap_lost;
    int starved, steps;
    double last_clock;
    /* beside: the level's load runs (movie_load_done clears it: the load is over) */
    int beside, pres;
    uint8_t *stage;      /* (the GL path) a frame's planes packed for the upload */
    uint64_t drained_at; /* the decoder done and its queue empty since */
    double first_clock;
    float first_ms;
    /* (measurement) the clock when the first frame went up, ms after movie_begin */ /* beside the level's load; the
                                                                                        presenter thread draws (else
                                                                                        the GL path) */
    struct {
        /* the display buffers; the one on screen */
        void *mem[2];
        uint32_t *fb[2];
        int disp;
        SceUID th;
        volatile int uid, quit, fin, wall_note;
        MovieYuv yuv;
        int bb[2][4]; /* per buffer: the box its subtitles were drawn in (x0, y0, x1, y1) */
        /* the subtitle row on screen as recorded blends (movie_txt_ops, once per row) and its box; the box's
         * screen rows are drawn in cached RAM (txs: the picture, then the blends) and copied to the display buffer, so
         * the blends never read the uncached display memory */
        const MovieSubRow *tx_row;
        MovieTxtOps tx;
        int tx_bb[4], tx_ok;
        uint32_t *txs;
        int txs_rows;
        /* (measurement) the records the presenter made itself */
        double txb_sum;
        float txb_max;
        int txb_n;
        /* the next row recorded ahead by a thread of its own (core 2, priority 0x70: below the feeder, the
         * read-ahead and the compartment reader, above the main thread), so the presenter only swaps it in at the row
         * change. sub_state 0 idle, 1 recording, 2 ready (sub_row, sub_r, sub_ops, sub_bb); sub_want: the row index the
         * presenter is at (-1 none), whose next row to record. Only the helper writes the slot while 0 / 1, only the
         * presenter while 2. A row not ready in time (or skipped past) is recorded by the presenter as before. */
        SceUID sub_th, sub_sema;
        volatile int sub_quit, sub_state, sub_want;
        const MovieSubRow *sub_row;
        int sub_r, sub_bb[4];
        MovieTxtOps sub_ops;
        /* (measurement) rows taken from it; its records' ms */
        int sub_taken, sub_n;
        double sub_sum;
        float sub_max;
        /* (measurement) a frame's picture and subtitles drawn */
        double conv_sum;
        float conv_max;
        int conv_n;
        /* (measurement) the decoded frames waiting, at each v-blank */
        double q_sum;
        int q_n, q_min;
        uint64_t last_new;
        /* (measurement) the long gaps, logged by movie_end (main thread) */
        char gapmsg[8][300];
        int ngap;
        uint32_t prev, seen;        /* the buttons at the last v-blank; every press seen since the movie began */
        volatile uint32_t now_mask; /* movie_skip_now: these presses stop the picture and the sound at once */
        volatile int skip_hit;      /* ... done: black, the soundtrack muted; the next movie_step ends the movie */
        float hit_s;                /* (measurement) when, s after movie_begin */
    } P;
    /* (measurement) at movie_begin */
    uint64_t cpu_t0;
    int cpu_uid0[MAXWATCH + 3];
    uint64_t cpu_run0[MAXWATCH + 3];
};
static void *dec_thread_bg(void *arg) {
    sceKernelChangeThreadCpuAffinityMask(0, SCE_KERNEL_CPU_MASK_USER_1); /* (see movie_begin) */
    return dec_thread_body(arg);
}
/* the movie's end (no next frame): the decoder done and its queue empty. GERA: and the clock at the last
 * frame's time, so that frames the catch-up left out at the end do not cut the soundtrack short (without a skip the
 * last frame was shown at its time: the same moment as before); at most 5 s more; or the soundtrack over */
static int end_due(MovieSession *m, double t) {
    Dec *d = m->d;
    if (!(LOAD(d->eof) && LOAD(d->rd) == LOAD(d->wr))) {
        m->drained_at = 0;
        return 0;
    }
    uint64_t now = sceKernelGetProcessTimeWide();
    if (!m->drained_at) m->drained_at = now;
    double last = (LOAD(d->nframes) - 1) / m->fps;
    return m->use_wall || t >= last || now - m->drained_at > 5000000 || snd_movie_state() == 2;
}

/* ---- GERA: the presenter thread. vitaGL's calls stay on the main thread, which may be busy (the level's load beside
 * an intro, the skip poll's compartment builds beside an in-game movie): the picture is drawn in software into two
 * display buffers of the movie's own and flipped at the v-blank (as ldscreen.c), on core 0 above the main thread's
 * priority, so the frames follow the soundtrack's clock whatever the main thread does. The decoder runs on core 1;
 * core 2 is left to the sound feeder and the compartment reader. The frame choice is the GL path's (movie_step). */
#define PW 960
#define PH 544
/* the buffer to draw next: the one not on screen */
static int pres_pick(MovieSession *m) {
    return m->P.disp ^ 1;
}
/* a subtitle row's blends recorded into o and its box into bb (sub_quads' glyph quads, movie_txt_ops; v the
 * caller's quad buffer): 1 something to draw, 0 nothing (no row, nothing visible), -1 out of memory */
static int tx_record(MovieSession *m, const MovieSubRow *row, MovieTxtOps *o, int bb[4], Vtx *v) {
    o->n = 0;
    int nq = row ? sub_quads(&m->subs, row, m->ox, m->oy, m->sc, v) : 0;
    if (!nq) return 0;
    int x0 = PW, y0 = PH, x1 = 0, y1 = 0;
    for (int q = 0; q < nq; q++) {
        const Vtx *a = v + q * 4, *c = a + 2; /* (quad(): corner 0 top left, 2 bottom right) */
        if (movie_txt_ops(o, PW, PW, PH, F.rgba, F.aw, F.ah, a->x, a->y, c->x, c->y, a->u, a->v, c->u, c->v, a->c)) {
            o->n = 0;
            return -1;
        }
        int qx0 = (int)floorf(a->x), qy0 = (int)floorf(a->y), qx1 = (int)ceilf(c->x) + 1, qy1 = (int)ceilf(c->y) + 1;
        if (qx0 < x0) x0 = qx0;
        if (qy0 < y0) y0 = qy0;
        if (qx1 > x1) x1 = qx1;
        if (qy1 > y1) y1 = qy1;
    }
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > PW) x1 = PW;
    if (y1 > PH) y1 = PH;
    if (!(x0 < x1 && y0 < y1) || !o->n) return 0;
    bb[0] = x0;
    bb[1] = y0;
    bb[2] = x1;
    bb[3] = y1;
    return 1;
}
/* the row whose blends the helper records after the row index w (-1: the first): the row in effect at the next row's
 * start frame (movie_subs_at: the last row starting there); NULL none */
static const MovieSubRow *sub_next(MovieSession *m, int w) {
    if (w + 1 >= m->subs.nrows) return NULL;
    return movie_subs_at(&m->subs, m->subs.rows[w + 1].frame);
}
static int sub_thread(SceSize argc, void *argp) {
    (void)argc;
    MovieSession *m = *(MovieSession **)argp;
    static Vtx v[4 * MAXQ]; /* (its own: the presenter's tx_build has another) */
    while (!LOAD(m->P.sub_quit)) {
        sceKernelWaitSema(m->P.sub_sema, 1, NULL);
        if (LOAD(m->P.sub_quit)) break;
        if (LOAD(m->P.sub_state) != 0) continue; /* (a ready row the presenter has not looked at yet) */
        const MovieSubRow *r = sub_next(m, LOAD(m->P.sub_want));
        if (!r) continue;
        STORE(m->P.sub_state, 1);
        uint64_t t0 = sceKernelGetProcessTimeWide();
        m->P.sub_r = tx_record(m, r, &m->P.sub_ops, m->P.sub_bb, v);
        m->P.sub_row = r;
        float ms = (float)(sceKernelGetProcessTimeWide() - t0) / 1000.0f;
        m->P.sub_sum += ms;
        m->P.sub_n++;
        if (ms > m->P.sub_max) m->P.sub_max = ms;
        STORE(m->P.sub_state, 2);
    }
    return 0;
}
/* the presenter at a row change: the helper's record if it is this row, else its own; then the next row asked for.
 * tx_ok 0: nothing to draw; tx_row -1: out of memory (the old path from then on) */
static void tx_build(MovieSession *m, const MovieSubRow *row) {
    static Vtx v[4 * MAXQ];
    int r = -2;
    if (m->P.sub_th > 0 && LOAD(m->P.sub_state) == 2) {
        if (m->P.sub_row == row) { /* taken: the two op lists swap (the helper reuses ours) */
            MovieTxtOps t = m->P.tx;
            m->P.tx = m->P.sub_ops;
            m->P.sub_ops = t;
            memcpy(m->P.tx_bb, m->P.sub_bb, sizeof m->P.tx_bb);
            r = m->P.sub_r;
            m->P.sub_taken++;
        }
        STORE(m->P.sub_state, 0); /* (taken, or a row skipped past: dropped) */
    }
    if (r == -2) {
        uint64_t t0 = sceKernelGetProcessTimeWide();
        r = tx_record(m, row, &m->P.tx, m->P.tx_bb, v);
        if (row) {
            float ms = (float)(sceKernelGetProcessTimeWide() - t0) / 1000.0f;
            m->P.txb_sum += ms;
            m->P.txb_n++;
            if (ms > m->P.txb_max) m->P.txb_max = ms;
        }
    }
    m->P.tx_row = row;
    m->P.tx_ok = 0;
    if (m->P.sub_th > 0) { /* the next row, ahead of time */
        STORE(m->P.sub_want, row ? (int)(row - m->subs.rows) : -1);
        sceKernelSignalSema(m->P.sub_sema, 1);
    }
    if (r < 0) {
        logf_("movie: %s subtitles: out of memory for the blends (the old path)", m->base);
        m->P.tx.n = 0;
        m->P.tx_row = (const MovieSubRow *)-1;
        return;
    }
    if (!r) return;
    int y0 = m->P.tx_bb[1], y1 = m->P.tx_bb[3];
    if (y1 - y0 > m->P.txs_rows) {
        uint32_t *nb = memalign(32, (size_t)(y1 - y0) * PW * 4);
        if (!nb) {
            logf_("movie: %s subtitles: out of memory for the box (the old path)", m->base);
            m->P.tx_row = (const MovieSubRow *)-1;
            return;
        }
        free(m->P.txs);
        m->P.txs = nb;
        m->P.txs_rows = y1 - y0;
    }
    m->P.tx_ok = 1;
}
/* the frame k drawn into a buffer not on screen; returns that buffer */
static int pres_frame(MovieSession *m, uint32_t k) {
    Dec *d = m->d;
    int b = pres_pick(m), *bb = m->P.bb[b];
    uint32_t *fb = m->P.fb[b];
    uint64_t t0 = sceKernelGetProcessTimeWide(), chk_us = 0;
    if (bb[0] < bb[2]) /* the last subtitles drawn here: black again (the clear) */
        for (int y = bb[1]; y < bb[3]; y++)
            for (int x = bb[0]; x < bb[2]; x++) fb[y * PW + x] = 0xff000000u;
    bb[0] = bb[1] = bb[2] = bb[3] = 0;
    const AVFrame *q = d->q[k % NQ];
    MovieYuv *s = &m->P.yuv;
    const uint8_t *P0 = q->data[0], *P1 = q->data[1], *P2 = q->data[2];
    int L0 = q->linesize[0], L1 = q->linesize[1], L2 = q->linesize[2];
    uint32_t *dst = fb + (size_t)s->py0 * PW + s->px0;
    const MovieSubRow *row = m->subs.nrows && F.rgba ? movie_subs_at(&m->subs, d->qframe[k % NQ]) : NULL;
    if (row != m->P.tx_row && m->P.tx_row != (const MovieSubRow *)-1) tx_build(m, row);
    int newpath = m->P.tx_ok, oldpath = row && m->P.tx_row == (const MovieSubRow *)-1; /* (old: out of memory only) */
    if (newpath) {
        /* the picture's rows outside the box straight into the display buffer, the box's rows into cached RAM (black
         * where the picture is not, as the cleared display buffer), the blends there, then the rows copied */
        int y0 = m->P.tx_bb[1], y1 = m->P.tx_bb[3];
        int ra = y0 - s->py0, rb = y1 - s->py0;
        if (ra < 0) ra = 0;
        if (ra > s->ph) ra = s->ph;
        if (rb < ra) rb = ra;
        if (rb > s->ph) rb = s->ph;
        if (ra > 0) movie_yuv_draw_opt(s, P0, L0, P1, L1, P2, L2, dst, PW, 0, ra);
        if (rb < s->ph) movie_yuv_draw_opt(s, P0, L0, P1, L1, P2, L2, dst + (size_t)rb * PW, PW, rb, s->ph);
        uint32_t *t = m->P.txs;
        for (size_t i = 0; i < (size_t)(y1 - y0) * PW; i++) t[i] = 0xff000000u;
        if (ra < rb)
            movie_yuv_draw_opt(s, P0, L0, P1, L1, P2, L2, t + (size_t)(s->py0 + ra - y0) * PW + s->px0, PW, ra, rb);
        movie_txt_apply(&m->P.tx, t, y0 * PW);
        memcpy(fb + (size_t)y0 * PW, t, (size_t)(y1 - y0) * PW * 4);
        memcpy(bb, m->P.tx_bb, sizeof m->P.tx_bb);
    } else {
        movie_yuv_draw_opt(s, P0, L0, P1, L1, P2, L2, dst, PW, 0, s->ph);
        if (oldpath) { /* (the old path: the out-of-memory fallback) */
            static Vtx v[4 * MAXQ];
            int nq = sub_quads(&m->subs, row, m->ox, m->oy, m->sc, v);
            int x0 = PW, y0 = PH, x1 = 0, y1 = 0;
            for (int qq = 0; qq < nq; qq++) {
                const Vtx *a = v + qq * 4, *c = a + 2;
                movie_txt_quad(fb, PW, PW, PH, F.rgba, F.aw, F.ah, a->x, a->y, c->x, c->y, a->u, a->v, c->u, c->v,
                               a->c);
                int qx0 = (int)floorf(a->x), qy0 = (int)floorf(a->y), qx1 = (int)ceilf(c->x) + 1,
                    qy1 = (int)ceilf(c->y) + 1;
                if (qx0 < x0) x0 = qx0;
                if (qy0 < y0) y0 = qy0;
                if (qx1 > x1) x1 = qx1;
                if (qy1 > y1) y1 = qy1;
            }
            if (x0 < 0) x0 = 0;
            if (y0 < 0) y0 = 0;
            if (x1 > PW) x1 = PW;
            if (y1 > PH) y1 = PH;
            if (x0 < x1 && y0 < y1) {
                bb[0] = x0;
                bb[1] = y0;
                bb[2] = x1;
                bb[3] = y1;
            }
        }
    }
    float ms = (float)(sceKernelGetProcessTimeWide() - t0 - chk_us) / 1000.0f;
    m->P.conv_sum += ms;
    m->P.conv_n++;
    if (ms > m->P.conv_max) m->P.conv_max = ms;
    return b;
}
static int pres_thread(SceSize argc, void *argp) {
    (void)argc;
    MovieSession *m = *(MovieSession **)argp;
    Dec *d = m->d;
    MovieStats *st = m->st;
    STORE(m->P.uid, sceKernelGetThreadId());
    /* (held from before: not a press) */
    {
        SceCtrlData pad;
        sceCtrlPeekBufferPositive(0, &pad, 1);
        m->P.prev = pad.buttons;
    }
    __atomic_store_n(&g_pres_latch, 0, __ATOMIC_RELEASE);
    while (!LOAD(m->P.quit)) {
        SceDisplayFrameBuf f = { sizeof f, m->P.fb[m->P.disp], PW, SCE_DISPLAY_PIXELFORMAT_A8B8G8R8, PW, PH };
        sceDisplaySetFrameBuf(&f, SCE_DISPLAY_SETBUF_NEXTFRAME);
        STALL_BEAT_AUX();
        sceDisplayWaitVblankStart(); /* the buffer drawn last is on screen; the other is free */
        if (LOAD(m->P.quit)) break;
        { /* the buttons every v-blank: new presses kept for the main thread's next poll (movie_pressed) */
            SceCtrlData pad;
            sceCtrlPeekBufferPositive(0, &pad, 1);
            uint32_t nw = pad.buttons & ~m->P.prev;
            m->P.prev = pad.buttons;
            if (nw) {
                __atomic_fetch_or(&g_pres_latch, nw, __ATOMIC_ACQ_REL);
                m->P.seen |= nw;
            }
        }
        if (LOAD(m->P.skip_hit)) continue;     /* skipped: the black buffer stays up until movie_end */
        if (m->P.seen & LOAD(m->P.now_mask)) { /* movie_skip_now: black and silent at once */
            int b = pres_pick(m);
            for (size_t k = 0; k < (size_t)PW * PH; k++) m->P.fb[b][k] = 0xff000000u;
            m->P.disp = b; /* (on screen from the next v-blank) */
            snd_movie_mute();
            m->P.hit_s = (float)(sceKernelGetProcessTimeWide() - m->t0) / 1e6f;
            STORE(m->P.skip_hit, 1);
            continue;
        }
        uint64_t now = sceKernelGetProcessTimeWide();
        {
            uint32_t q = LOAD(d->wr) - LOAD(d->rd);
            m->P.q_sum += q;
            m->P.q_n++;
            if (m->P.q_n == 1 || (int)q < m->P.q_min) m->P.q_min = (int)q;
        }
        if (!m->use_wall) {
            int s = snd_movie_state();
            if (s < 0 || (s == 0 && now - m->t0 > 3000000)) {
                m->use_wall = 1;
                STORE(m->P.wall_note, 1);
            }
        }
        double t;
        if (m->use_wall) {
            if (!m->twall0 && m->shown >= 0) m->twall0 = now;
            t = m->twall0 ? (now - m->twall0) / 1e6 : 0;
        } else
            t = snd_movie_time();
        if (m->shown >= 0) STORE(d->clock_ms, (int)(t * 1000.0)); /* (the decoder's catch-up) */
        /* the frames that are due (as movie_step's GL path): the latest goes up, earlier due ones are passed over */
        uint32_t rd = LOAD(d->rd), wr = LOAD(d->wr), last = UINT32_MAX;
        for (uint32_t k = rd; k < wr; k++) {
            if (m->shown >= 0 && d->qframe[k % NQ] / m->fps > t) break;
            last = k;
            if (m->shown < 0) break;
        }
        if (last == UINT32_MAX && rd == wr && m->shown >= 0 && !LOAD(d->eof) && (m->shown + 1) / m->fps <= t)
            m->starved++;
        if (last != UINT32_MAX) {
            m->P.disp = pres_frame(m, last); /* (on screen from the next v-blank) */
            st->late += (int)(last - rd);
            if (m->shown < 0) {
                m->first_clock = t;
                m->first_ms = (float)(now - m->t0) / 1000.0f;
            }
            m->shown = d->qframe[last % NQ];
            STORE(d->rd, last + 1);
            st->frames_shown++;
            /* (measurement) the gaps between new frames */
            uint64_t tn = sceKernelGetProcessTimeWide();
            if (m->P.last_new) {
                float g = (float)(tn - m->P.last_new) / 1000.0f;
                if (g > m->gap_max) m->gap_max = g;
                if (g >= 50.0f) m->gap50++;
                if (g >= 100.0f) m->gap100++;
                if (g > 33.4f) m->gap_lost += g - 33.4f;
                if (g >= 200.0f && m->P.ngap < 8) {
                    char dg[200];
                    snd_movie_diag(dg, sizeof dg);
                    double c = m->use_wall ? -1.0 : snd_movie_time();
                    snprintf(m->P.gapmsg[m->P.ngap++], sizeof m->P.gapmsg[0],
                             "gap %.0f ms at %.2f s (frame %d): the clock went "
                             "%.2f -> %.2f s, queue %u; %s",
                             g, (double)(tn - m->t0) / 1e6, m->shown, m->last_clock, c,
                             (unsigned)(LOAD(d->wr) - LOAD(d->rd)), dg);
                }
            }
            m->P.last_new = tn;
            m->last_clock = m->use_wall ? -1.0 : snd_movie_time();
        }
        if (end_due(m, t)) STORE(m->P.fin, 1);
    }
    return 0;
}
static void pres_free(MovieSession *m) {
    movie_yuv_free(&m->P.yuv);
    for (int i = 0; i < 2; i++)
        if (m->P.mem[i]) {
            vglFree(m->P.mem[i]);
            m->P.mem[i] = NULL;
        }
    movie_txt_ops_free(&m->P.tx);
    movie_txt_ops_free(&m->P.sub_ops);
    free(m->P.txs);
    m->P.txs = NULL;
    m->P.txs_rows = 0;
}
static int pres_start(MovieSession *m) /* the buffers, the converter, the thread created */
{
    Dec *d = m->d;
    size_t fsz = (size_t)PW * PH * 4;
    for (int i = 0; i < 2; i++) {
        m->P.mem[i] = vglAlloc((uint32_t)fsz + 4096, VGL_MEM_PHYCONT);
        if (!m->P.mem[i]) m->P.mem[i] = vglAlloc((uint32_t)fsz + 4096, VGL_MEM_VRAM);
        if (!m->P.mem[i]) {
            pres_free(m);
            return -1;
        }
        m->P.fb[i] = (uint32_t *)(((uintptr_t)m->P.mem[i] + 4095) & ~(uintptr_t)4095);
        for (size_t k = 0; k < (size_t)PW * PH; k++) m->P.fb[i][k] = 0xff000000u; /* (black, as the clear) */
    }
    if (movie_yuv_init(&m->P.yuv, d->h.width, d->h.height, d->cw, d->ch, m->ox, m->oy, m->sc, PW, PH)) {
        pres_free(m);
        return -1;
    }
    m->P.tx_row = NULL; /* (no row recorded yet: tx_build at the first subtitle) */
    m->P.th = sceKernelCreateThread("gera_movie_pres", pres_thread, 0x58, 0x10000, 0, SCE_KERNEL_CPU_MASK_USER_0, NULL);
    if (m->P.th < 0) {
        pres_free(m);
        return -1;
    }
    return 0; /* (started by pres_go) */
}
static int pres_go(MovieSession *m) {
    if (sceKernelStartThread(m->P.th, sizeof m, &m) < 0) {
        sceKernelDeleteThread(m->P.th);
        pres_free(m);
        return -1;
    }
    /* the subtitle helper, with the first row asked for (none: the presenter records) */
    if (m->subs.nrows && F.rgba) {
        m->P.sub_sema = sceKernelCreateSema("gera_movie_subs", 0, 0, 64, NULL);
        m->P.sub_th = m->P.sub_sema < 0 ? -1
                                        : sceKernelCreateThread("gera_movie_subs", sub_thread, 0x70, 0x10000, 0,
                                                                SCE_KERNEL_CPU_MASK_USER_2, NULL);
        STORE(m->P.sub_want, -1);
        if (m->P.sub_th < 0 || sceKernelStartThread(m->P.sub_th, sizeof m, &m) < 0) {
            if (m->P.sub_th >= 0) sceKernelDeleteThread(m->P.sub_th);
            if (m->P.sub_sema >= 0) sceKernelDeleteSema(m->P.sub_sema);
            m->P.sub_th = 0;
            logf_("movie: %s: no subtitle helper thread (the presenter records the rows)", m->base);
        } else
            sceKernelSignalSema(m->P.sub_sema, 1);
    }
    return 0;
}
static void pres_stop(MovieSession *m) {
    STORE(m->P.quit, 1);
    SceUInt to = 2000000;
    sceKernelWaitThreadEnd(m->P.th, NULL, &to);
    sceKernelDeleteThread(m->P.th);
    if (m->P.sub_th > 0) { /* (after the presenter: it posts to the helper) */
        STORE(m->P.sub_quit, 1);
        sceKernelSignalSema(m->P.sub_sema, 1);
        SceUInt to2 = 2000000;
        sceKernelWaitThreadEnd(m->P.sub_th, NULL, &to2);
        sceKernelDeleteThread(m->P.sub_th);
        sceKernelDeleteSema(m->P.sub_sema);
        m->P.sub_th = 0;
    }
    __atomic_store_n(&g_pres_latch, 0, __ATOMIC_RELEASE); /* (a press at its last v-blank: not the next movie's) */
}
/* after vitaGL's own present (black): its buffer on screen, not ours, before they are freed */
static void pres_release(MovieSession *m) {
    /* (as ld_end: vitaGL's black frame queued and shown first) */
    glFinish();
    sceGxmDisplayQueueFinish();
    for (int n = 0; n < 60; n++) {
        SceDisplayFrameBuf a, b;
        memset(&a, 0, sizeof a);
        memset(&b, 0, sizeof b);
        a.size = b.size = sizeof a;
        sceDisplayGetFrameBuf(&a, SCE_DISPLAY_SETBUF_IMMEDIATE);
        sceDisplayGetFrameBuf(&b, SCE_DISPLAY_SETBUF_NEXTFRAME);
        int ours = 0;
        for (int i = 0; i < 2; i++) ours |= a.base == m->P.fb[i] || b.base == m->P.fb[i];
        if (!ours) {
            pres_free(m);
            return;
        }
        sceDisplayWaitVblankStart();
    }
    logf_("movie: the display still shows the presenter's buffer: not freed"); /* (kept: a leak, not a fault) */
    movie_yuv_free(&m->P.yuv);
}

static void session_free(MovieSession *m) {
    Dec *d = m->d;
    if (m->started) snd_movie_close();
    if (m->af) fclose(m->af);
    movie_subs_free(&m->subs);
    if (d && d->ra_th > 0) { /* (the file is the read-ahead's until it has ended) */
        STORE(d->stop, 1);
        sceKernelWaitThreadEnd(d->ra_th, NULL, NULL);
        sceKernelDeleteThread(d->ra_th);
    }
    if (d) {
        for (int i = 0; i < NQ; i++) av_frame_free(&d->q[i]);
        if (d->f) fclose(d->f);
        free(d->ra);
        free(d);
    }
    free(m->stage);
    free(m);
}
static void cpu_sample(MovieSession *m, int *uid, uint64_t *run) /* main, decoder, presenter, the watched threads */
{
    uid[0] = m->cpu_uid0[0];
    uid[1] = LOAD(m->d->uid);
    uid[2] = LOAD(m->P.uid);
    for (int i = 0; i < MAXWATCH; i++) uid[3 + i] = LOAD(g_watch[i].name) ? LOAD(g_watch[i].uid) : 0;
    for (int i = 0; i < MAXWATCH + 3; i++) run[i] = run_us(uid[i]);
}
MovieSession *movie_begin(const char *name, int subtitles, MovieStats *st, int beside_load) {
    MPM("movie: opening (file, read-ahead, subtitles)");
    MovieSession *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    m->st = st ? st : &m->own;
    memset(m->st, 0, sizeof *m->st);
    char p[256];
    if (!movie_find(name, m->base, sizeof m->base)) {
        logf_("movie: %s not found", name ? name : "(null)");
        free(m);
        return NULL;
    }
    movie_path(p, sizeof p, m->base, "vp6");
    Dec *d = m->d = calloc(1, sizeof *d);
    if (!d) {
        free(m);
        return NULL;
    }
    d->f = fopen(p, "rb");
    uint8_t mh[32];
    if (!d->f || fread(mh, 1, 32, d->f) != 32 || movie_header_parse(mh, 32, &d->h)) {
        logf_("movie: %s: not an EA VP6 movie", p);
        session_free(m);
        return NULL;
    }
    uint32_t mvhd = mh[4] | mh[5] << 8 | mh[6] << 16 | (uint32_t)mh[7] << 24;
    fseek(d->f, (long)mvhd, SEEK_SET);
    d->cw = (d->h.width + 1) / 2;
    d->ch = (d->h.height + 1) / 2;
    size_t fsz = (size_t)d->h.width * d->h.height + 2 * (size_t)d->cw * d->ch;
    for (int i = 0; i < NQ; i++)
        if (!(d->q[i] = av_frame_alloc())) {
            logf_("movie: out of memory");
            session_free(m);
            return NULL;
        }
    d->clock_ms = -1;
    if (!(d->ra = malloc(RA_SIZE))) {
        logf_("movie: out of memory");
        session_free(m);
        return NULL;
    }
    /* the read-ahead: core 2 (core 1 is the decoder's, beside the mixer), between the sound feeder (0x5c) and the
     * compartment reader (0x60); it mostly waits on the card */
    d->ra_th = sceKernelCreateThread("gera_movie_read", ra_thread, 0x5e, 0x10000, 0, SCE_KERNEL_CPU_MASK_USER_2, NULL);
    if (d->ra_th < 0 || sceKernelStartThread(d->ra_th, sizeof d, &d) < 0) {
        logf_("movie: no read-ahead thread");
        if (d->ra_th >= 0) sceKernelDeleteThread(d->ra_th);
        d->ra_th = 0;
        session_free(m);
        return NULL;
    }
    m->fps = (double)d->h.rate_num / d->h.rate_den;
    m->st->frames_total = (int)d->h.frames;

    /* subtitles when the .stf, the .loc and the font are there (mode 1, or 0 with the profile's option) */
    int want_sub = subtitles == 1 || (subtitles != 2 && g_sub_option);
    if (want_sub) {
        char lb[64];
        snprintf(lb, sizeof lb, "%s", m->base);
        for (char *c = lb; *c; c++)
            if (*c >= 'A' && *c <= 'Z') *c += 32;
        char ps[256], pl[256];
        size_t ns = 0, nl = 0;
        movie_path(ps, sizeof ps, m->base, "stf");
        movie_path(pl, sizeof pl, m->base, "loc");
        uint8_t *stf = slurp(ps, &ns), *loc = slurp(pl, &nl);
        if (!stf) {
            movie_path(ps, sizeof ps, lb, "stf");
            stf = slurp(ps, &ns);
        }
        if (!loc) {
            movie_path(pl, sizeof pl, lb, "loc");
            loc = slurp(pl, &nl);
        }
        if (stf && loc) {
            font_load();
            if (movie_subs_parse(&m->subs, (const char *)stf, ns, loc, nl, 0) == 0) {
                int nw = 0;
                if (F.ok && (m->subs.wrap = calloc((size_t)m->subs.nrows, sizeof(char *))))
                    for (int i = 0; i < m->subs.nrows; i++) {
                        const char *t = movie_subs_text(&m->subs, &m->subs.rows[i]);
                        if (*t && (m->subs.wrap[i] = word_wrap(t, (float)m->subs.rows[i].w))) nw++;
                    }
                logf_("movie: %s subtitles: %d rows, %d strings, %d word-wrapped", m->base, m->subs.nrows, m->subs.nstr,
                      nw);
            }
        }
        free(stf);
        free(loc);
    } else
        logf_("CMoviePlayer:  Subtitles disabled.  Subtitles will not be displayed.");

    m->started = 1;
    uint64_t tb0 = sceKernelGetProcessTimeWide();
    /* gl_setup (the GL path's two programs, compiled at run time on the first movie of a boot, and its
     * three planes) only when the GL path draws: the presenter draws in software and never binds them. The first
     * movie's set-up took ~0.9 s (THX 898 ms at boot, 1_3's FK_IG02 899 / 920 ms as the session's first; the next
     * movies 1 ms) */
    MPM("movie: two black frames");
    black(2);
    MPM("movie: set-up after the black frames");
    m->sc = SCR_W / d->h.width;
    if (SCR_H / d->h.height < m->sc) m->sc = SCR_H / d->h.height;
    m->ox = (SCR_W - m->sc * d->h.width) * 0.5f;
    m->oy = (SCR_H - m->sc * d->h.height) * 0.5f;
    m->beside = beside_load;
    movie_pressed(0);            /* presses from before the movie do not count */
    vglWaitVblankStart(GL_TRUE); /* one loop per v-blank (the game paces itself: framepace.c) */
    uint64_t tb1 = sceKernelGetProcessTimeWide();
    m->shown = -1;
    m->cpu_uid0[0] = sceKernelGetThreadId();
    MPM("movie: presenter buffers");
    m->pres = pres_start(m) == 0; /* (else the GL path: the buffers could not be had) */
    if (!m->pres) logf_("movie: no presenter (display buffers or thread): the GL path");
    if (!m->pres) gl_setup(d->h.width, d->h.height, d->cw, d->ch); /* (the GL path: its programs and planes) */
    if (!m->pres && !(m->stage = malloc(fsz))) {
        logf_("movie: out of memory");
        session_free(m);
        return NULL;
    }
    /* the decoder: with the presenter (core 0) on core 1; the GL path: beside the (mostly waiting) display on core 0,
     * or on core 1 beside the level's load (the main thread busy on core 0) */
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 512 * 1024);
    if (pthread_create(&d->th, &at, beside_load || m->pres ? dec_thread_bg : dec_thread, d)) {
        logf_("movie: no decode thread");
        d->th = 0;
        /* (created, not started: the display untouched) */
        if (m->pres) {
            sceKernelDeleteThread(m->P.th);
            pres_free(m);
        }
        session_free(m);
        return NULL;
    }
    /* GERA: the soundtrack (the movie's clock) starts once the first frame is decoded, so the picture and the sound
     * start together. It used to start before the set-up (the clears, the buffers, the threads), which took up to
     * 0.9 s beside an in-game warp: the clock was that far ahead at the first frame and the decoder never got it
     * back (FK_IG02: frames passed over as late; with the catch-up, a hold at the start). At most 1.5 s. */
    MPM("movie: waiting for the first frame");
    while (!LOAD(d->wr) && !LOAD(d->eof) && sceKernelGetProcessTimeWide() - tb1 < 1500000) sceKernelDelayThread(1000);
    MPM("movie: soundtrack open, presenter start");
    uint64_t tb2 = sceKernelGetProcessTimeWide();
#ifdef GERA_PROF
    {
        extern uint64_t movie_pf[3];
        movie_pf[0]++;
        movie_pf[1] += tb1 - tb0;
        if (tb1 - tb0 > movie_pf[2]) movie_pf[2] = tb1 - tb0;
    }
#endif
    m->af = fopen(p, "rb"); /* its own handle on the file (the SCHl chunk follows MVhd) */
    long flen = 0;
    if (m->af) {
        fseek(m->af, 0, SEEK_END);
        flen = ftell(m->af);
    }
    m->have_audio = m->af && snd_movie_open(m->af, (long)mvhd, flen - (long)mvhd) == 0;
    m->t0 = sceKernelGetProcessTimeWide();
    m->twall0 = 0;
    m->use_wall = !m->have_audio;
    if (m->pres && pres_go(m)) { /* (the thread would not start: the GL path) */
        m->pres = 0;
        logf_("movie: the presenter thread did not start: the GL path");
        gl_setup(d->h.width, d->h.height, d->cw, d->ch);
        if (!(m->stage = malloc(fsz))) {
            logf_("movie: out of memory");
            STORE(d->stop, 1);
            pthread_join(d->th, NULL);
            session_free(m);
            return NULL;
        }
    }
    logf_("movie: %s set-up %.0f ms, the first frame decoded %.0f ms after it%s", name ? name : "",
          (tb1 - tb0) / 1000.0, (tb2 - tb1) / 1000.0, LOAD(d->wr) ? "" : " (none yet: started anyway)");
    logf_("movie: %s %dx%d, %u frames at %.3f fps, %s, shown %.0fx%.0f at (%.0f, %.0f)%s, %s", m->base, d->h.width,
          d->h.height, d->h.frames, m->fps, m->have_audio ? "soundtrack" : "no soundtrack", m->sc * d->h.width,
          m->sc * d->h.height, m->ox, m->oy, beside_load ? ", while the level loads" : "",
          m->pres ? "presenter thread (core 0), decoder on core 1" : "GL path");
    cpu_sample(m, m->cpu_uid0, m->cpu_run0); /* (the decoder's and the presenter's own start from 0) */
    m->cpu_run0[1] = m->cpu_run0[2] = 0;
    m->cpu_t0 = sceKernelGetProcessTimeWide();
    /* GERA pins the main thread to core 0 in play (main.c main_core): while a movie plays it may use any
     * user core again, as before the pin: the presenter (priority 0x58) takes core 0, and beside a level load the
     * load moves to the free cores. movie_end puts the mask back. */
    {
        SceKernelThreadInfo ti;
        memset(&ti, 0, sizeof ti);
        ti.size = sizeof ti;
        if (sceKernelGetThreadInfo(sceKernelGetThreadId(), &ti) >= 0 &&
            ti.currentCpuAffinityMask != SCE_KERNEL_CPU_MASK_USER_ALL &&
            sceKernelChangeThreadCpuAffinityMask(0, SCE_KERNEL_CPU_MASK_USER_ALL) >= 0) {
            m->aff0 = ti.currentCpuAffinityMask;
            m->aff_set = 1;
        }
    }
    MPM("movie: playing");
    return m;
}
void movie_load_done(MovieSession *m) {
    if (m) STORE(m->beside, 0);
}
void movie_skip_now(MovieSession *m, int set) {
    if (m && m->pres) STORE(m->P.now_mask, skip_mask(set));
}
int movie_step(MovieSession *m, MovieSkipFn skip, void *ctx) {
    if (!m || m->done) return 0;
    Dec *d = m->d;
    MovieStats *st = m->st;
    if (m->pres) {                                   /* the presenter draws: the skip poll and the end only */
        STALL_BEAT_MAIN();                           /* (the main thread's movie loop is alive) */
        if (!m->beside) sceDisplayWaitVblankStart(); /* (one pass per v-blank, as the GL path's present) */
        m->steps++;
        if (LOAD(m->P.wall_note) == 1) {
            STORE(m->P.wall_note, 2);
            logf_("movie: soundtrack missing, wall clock");
        }
        if (skip && !skip(ctx)) {
            m->done = 1;
            st->skipped = 1;
        } /* +0x9c */
        MPM("movie: playing");                 /* (the skip poll may step the streaming: its own marks) */
        if (LOAD(m->P.skip_hit) && !m->done) { /* (its press taken by another poll meanwhile: still a skip) */
            m->done = 1;
            st->skipped = 1;
        }
        if (LOAD(m->P.skip_hit) && m->done == 1) {
            logf_("movie: %s skipped by the presenter at %.2f s, ended by the poll at %.2f s", m->base, m->P.hit_s,
                  (double)(sceKernelGetProcessTimeWide() - m->t0) / 1e6);
            m->done = 2;
        }
        if (LOAD(m->P.fin)) m->done = 1;
        return !m->done;
    }
    {
        uint64_t now = sceKernelGetProcessTimeWide();
        if (m->last_step) {
            float g = (float)(now - m->last_step) / 1000.0f;
            if (g > m->gap_max) m->gap_max = g;
            if (g >= 50.0f) m->gap50++;
            if (g >= 100.0f) m->gap100++;
            if (g > 33.4f) m->gap_lost += g - 33.4f;
            if (g >= 200.0f) { /* (measurement) what the soundtrack did meanwhile */
                char dg[256];
                snd_movie_diag(dg, sizeof dg);
                double c = m->use_wall ? -1.0 : snd_movie_time();
                logf_(
                    "movie: %s gap %.0f ms at %.2f s (frame %d): the clock went %.2f -> %.2f s (%.0f ms of it), queue %u; %s",
                    m->base, g, (double)(now - m->t0) / 1e6, m->shown, m->last_clock, c, (c - m->last_clock) * 1000.0,
                    (unsigned)(LOAD(m->d->wr) - LOAD(m->d->rd)), dg);
            }
        }
        if (!m->use_wall) m->last_clock = snd_movie_time();
        m->last_step = now;
        m->steps++;
    }
    if (!m->use_wall) {
        int s = snd_movie_state();
        if (s < 0 || (s == 0 && sceKernelGetProcessTimeWide() - m->t0 > 3000000)) {
            m->use_wall = 1;
            logf_("movie: soundtrack missing, wall clock");
        }
    }
    double t;
    if (m->use_wall) {
        if (!m->twall0 && m->shown >= 0) m->twall0 = sceKernelGetProcessTimeWide();
        t = m->twall0 ? (sceKernelGetProcessTimeWide() - m->twall0) / 1e6 : 0;
    } else
        t = snd_movie_time();
    if (m->shown >= 0) STORE(d->clock_ms, (int)(t * 1000.0)); /* (the decoder's catch-up) */
    /* the frames that are due (the next frame once its time has come; the first at once): the latest
     * goes up, earlier due ones are passed over (counted: the decoder fell behind) */
    uint32_t rd = LOAD(d->rd), wr = LOAD(d->wr), last = UINT32_MAX;
    for (uint32_t k = rd; k < wr; k++) {
        if (m->shown >= 0 && d->qframe[k % NQ] / m->fps > t) break;
        last = k;
        if (m->shown < 0) break;
    }
    if (last == UINT32_MAX && rd == wr && m->shown >= 0 && !LOAD(d->eof) && (m->shown + 1) / m->fps <= t) m->starved++;
    if (last != UINT32_MAX) {
        const AVFrame *q = d->q[last % NQ];
        uint8_t *y = m->stage; /* (glTexSubImage2D wants packed rows) */
        copy_plane(y, d->h.width, d->h.height, q->data[0], q->linesize[0]);
        copy_plane(y + d->h.width * d->h.height, d->cw, d->ch, q->data[1], q->linesize[1]);
        copy_plane(y + d->h.width * d->h.height + d->cw * d->ch, d->cw, d->ch, q->data[2], q->linesize[2]);
        int ww[3] = { d->h.width, d->cw, d->cw }, hh[3] = { d->h.height, d->ch, d->ch };
        const uint8_t *pl[3] = { y, y + d->h.width * d->h.height, y + d->h.width * d->h.height + d->cw * d->ch };
        for (int i = 0; i < 3; i++) {
            glBindTexture(GL_TEXTURE_2D, g_tex[i]);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, ww[i], hh[i], GL_LUMINANCE, GL_UNSIGNED_BYTE, pl[i]);
        }
        st->late += (int)(last - rd);
        if (m->shown < 0) {
            m->first_clock = t;
            m->first_ms = (float)(sceKernelGetProcessTimeWide() - m->t0) / 1000.0f;
        }
        m->shown = d->qframe[last % NQ];
        STORE(d->rd, last + 1);
        st->frames_shown++;
    }
    glViewport(0, 0, (GLsizei)SCR_W, (GLsizei)SCR_H);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_BLEND);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if (m->shown >= 0) {
        for (int i = 0; i < 3; i++) {
            glActiveTexture(GL_TEXTURE0 + i);
            glBindTexture(GL_TEXTURE_2D, g_tex[i]);
        }
        Vtx v[4];
        quad(v, m->ox, m->oy, m->ox + m->sc * d->h.width, m->oy + m->sc * d->h.height, 0, 0, 1, 1, 0xffffffffu);
        draw_quads(&g_yuv, v, 1);
        for (int i = 2; i >= 0; i--) {
            glActiveTexture(GL_TEXTURE0 + i);
            glBindTexture(GL_TEXTURE_2D, 0);
        }
        if (m->subs.nrows) draw_sub(&m->subs, movie_subs_at(&m->subs, m->shown), m->ox, m->oy, m->sc);
    }
    if (g_overlay) g_overlay();
    vglSwapBuffers(GL_FALSE);
    if (skip && !skip(ctx)) {
        m->done = 1;
        st->skipped = 1;
    } /* +0x9c */
    MPM("movie: playing");
    if (end_due(m, t)) m->done = 1; /* no next frame */
    return !m->done;
}
int movie_end(MovieSession *m) {
    if (!m) return 0;
    Dec *d = m->d;
    MovieStats *st = m->st;
    int uid1[MAXWATCH + 3];
    uint64_t run1[MAXWATCH + 3], wall = sceKernelGetProcessTimeWide() - m->cpu_t0;
    cpu_sample(m, uid1, run1); /* (before the threads end) */
    MPM("movie: end: the presenter stopped");
    if (m->pres) pres_stop(m);
    MPM("movie: end: the decoder stopped");
    STORE(d->stop, 1);
    pthread_join(d->th, NULL);
    MPM("movie: end: a black frame");
    black(1);
    MPM("movie: end: the display back");
    if (m->pres) pres_release(m);
    MPM("movie: end: the rest");
    vglWaitVblankStart(GL_FALSE);
    st->frames_decoded = d->dec_n;
    st->decode_ms_mean = d->dec_n ? (float)(d->dec_sum / d->dec_n) : 0;
    st->decode_ms_max = d->dec_max;
    st->seconds = (float)((sceKernelGetProcessTimeWide() - m->t0) / 1e6);
    logf_("movie: %s %s: %d frames shown, %d decoded (mean %.2f ms, max %.2f ms), %d late, %.2f s%s", m->base,
          st->skipped ? "skipped" : "ended", st->frames_shown, st->frames_decoded, st->decode_ms_mean,
          st->decode_ms_max, st->late, st->seconds, d->error ? " (decoder error)" : "");
    logf_(
        "movie: %s timing: %d steps, longest gap %.1f ms, %d gaps >= 50 ms, %d >= 100 ms, %.2f s lost past 33.4 ms a frame; "
        "%d steps starved",
        m->base, m->steps, m->gap_max, m->gap50, m->gap100, m->gap_lost / 1000.0, m->starved);
    logf_(
        "movie: %s decoder: held by a full queue %.2f s, waiting on the read-ahead %.2f s (longest %.1f ms; %u KB read); "
        "first frame up %.0f ms after the start at clock %.3f s",
        m->base, d->wait_ms / 1000.0, d->read_ms / 1000.0, d->read_max, d->ra_total >> 10, m->first_ms, m->first_clock);
    logf_("movie: %s catch-ups: %d, %d frames not decoded", m->base, d->skip_events, d->skipped);
    for (int i = 0; i < d->skip_events && i < 8; i++)
        logf_("movie: %s catch-up %d: frame %d -> key frame %d, %d ms behind (%s)", m->base, i + 1, d->cu[i].from,
              d->cu[i].to, d->cu[i].lag_ms, d->cu[i].why == 1 ? "key frame near the clock" : "far behind");
    for (int i = 0; i < m->P.ngap; i++) logf_("movie: %s %s", m->base, m->P.gapmsg[i]);
    if (m->pres && (m->P.txb_n || m->P.sub_n))
        logf_("movie: %s subtitles: %d rows recorded by the presenter (mean %.1f ms, max %.1f ms), %d blends now",
              m->base, m->P.txb_n, m->P.txb_n ? m->P.txb_sum / m->P.txb_n : 0.0, m->P.txb_max, m->P.tx.n);
    if (m->pres && m->P.sub_n)
        logf_("movie: %s subtitles: %d rows recorded ahead by the helper (mean %.1f ms, max %.1f ms), %d taken",
              m->base, m->P.sub_n, m->P.sub_sum / m->P.sub_n, m->P.sub_max, m->P.sub_taken);
    if (m->pres)
        logf_(
            "movie: %s presenter: %d frames drawn (mean %.2f ms, max %.2f ms); decoded frames waiting at a v-blank: mean %.2f, "
            "min %d (of %d)",
            m->base, m->P.conv_n, m->P.conv_n ? m->P.conv_sum / m->P.conv_n : 0.0, m->P.conv_max,
            m->P.q_n ? m->P.q_sum / m->P.q_n : 0.0, m->P.q_min, NQ);
    /* (measurement) the CPU each thread used while the movie played, % of the wall time (a thread started during
     * the movie: since its start) */
    {
        char b[400];
        int n = 0;
        static const char *nm3[3] = { "main", "decoder", "presenter" };
        for (int i = 0; i < MAXWATCH + 3 && n < (int)sizeof b - 40; i++) {
            if (uid1[i] <= 0 || !run1[i]) continue;
            const char *nm = i < 3 ? nm3[i] : LOAD(g_watch[i - 3].name);
            uint64_t r0 = uid1[i] == m->cpu_uid0[i] && run1[i] >= m->cpu_run0[i] ? m->cpu_run0[i] : 0;
            n += snprintf(b + n, sizeof b - n, "%s%s %.1f%%", n ? ", " : "", nm,
                          wall ? 100.0 * (double)(run1[i] - r0) / (double)wall : 0.0);
        }
        logf_("movie: %s CPU over %.2f s: %s", m->base, wall / 1e6, n ? b : "(none)");
    }
    int r = st->frames_shown > 0;
    if (st == &m->own) r = m->own.frames_shown > 0;
    if (m->aff_set) sceKernelChangeThreadCpuAffinityMask(0, m->aff0); /* the mask before movie_begin */
    MPM("movie: end: freed (soundtrack, read-ahead)");
    session_free(m);
    return r;
}
int movie_play(const char *name, int subtitles, MovieSkipFn skip, void *ctx, MovieStats *st) {
    MovieStats dummy;
    if (!st) st = &dummy;
    MovieSession *m = movie_begin(name, subtitles, st, 0);
    if (!m) return 0;
    while (movie_step(m, skip, ctx)) {
    }
    return movie_end(m);
}
