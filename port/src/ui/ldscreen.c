/* The loading screen drawn and presented by a thread of its own (see ldscreen.h). Original GERA code. */
#include "ui/ldscreen.h"
#include "core/stalllog.h"
#include "core/framepace.h"
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <psp2/display.h>
#include <psp2/kernel/threadmgr.h>
#include <vitaGL.h>
#include "render/rq.h"

#define SW          960
#define SH          544
#define LOAD(x)     __atomic_load_n(&(x), __ATOMIC_ACQUIRE)
#define STORE(x, v) __atomic_store_n(&(x), (v), __ATOMIC_RELEASE)

typedef struct {
    int w, h;
    uint8_t *px;
} Img; /* RGBA8, rows top to bottom */
static struct {
    Img bar, ring[3];
    uint8_t *base; /* the cleared screen with the background (RAM, RGBA8) */
    /* the display buffers (vitaGL's phycont / CDRAM pools) */
    void *mem[2];
    uint8_t *fb[2];
    SceUID th;
    volatile int quit, want_pause, idle, active;
    volatile float p;
    float acc[3];
} L;

/* ld_draw's screen mapping: 640 x 480 coordinates x (1.5, 544 / 480) */
static const float KX = 1.5f, KY = 544.0f / 480.0f, YS = 480.0f / 448.0f;
/* a pass of the load loop (a v-blank) */
static const float STEP[3] = { 0.5f, 0.3f, 0.8f };
static const float K[3] = { 0.19039955735206604f, -0.19039955735206604f, 0.19039955735206604f };

static int img_copy(Img *d, const ShpxImage *s) {
    memset(d, 0, sizeof *d);
    if (!s || s->compressed || !s->pixels || !s->width || !s->height) return 0;
    size_t n = (size_t)s->width * s->height * 4;
    if (!(d->px = malloc(n))) return -1;
    memcpy(d->px, s->pixels, n);
    d->w = s->width;
    d->h = s->height;
    return 0;
}
/* GL_LINEAR with GL_CLAMP_TO_EDGE at (u, v) in 0 .. 1 */
static void sample(const Img *t, float u, float v, float out[4]) {
    float s = u * (float)t->w - 0.5f, r = v * (float)t->h - 0.5f;
    int x0 = (int)floorf(s), y0 = (int)floorf(r);
    float fx = s - (float)x0, fy = r - (float)y0;
    int xa = x0 < 0 ? 0 : x0 >= t->w ? t->w - 1 : x0, xb = x0 + 1 < 0 ? 0 : x0 + 1 >= t->w ? t->w - 1 : x0 + 1;
    int ya = y0 < 0 ? 0 : y0 >= t->h ? t->h - 1 : y0, yb = y0 + 1 < 0 ? 0 : y0 + 1 >= t->h ? t->h - 1 : y0 + 1;
    const uint8_t *a = t->px + ((size_t)ya * t->w + xa) * 4, *b = t->px + ((size_t)ya * t->w + xb) * 4;
    const uint8_t *c = t->px + ((size_t)yb * t->w + xa) * 4, *d = t->px + ((size_t)yb * t->w + xb) * 4;
    for (int k = 0; k < 4; k++) {
        float top = a[k] + (b[k] - a[k]) * fx, bot = c[k] + (d[k] - c[k]) * fx;
        out[k] = (top + (bot - top) * fy) * (1.0f / 255.0f);
    }
}
/* GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA onto an RGBA8 pixel (the shader's clamp(texture x 1 + 0)) */
static void blend(uint8_t *px, const float s[4]) {
    float a = s[3] < 0 ? 0 : s[3] > 1 ? 1 : s[3];
    for (int k = 0; k < 3; k++) {
        float c = s[k] < 0 ? 0 : s[k] > 1 ? 1 : s[k];
        float o = c * a * 255.0f + px[k] * (1.0f - a);
        int v = (int)(o + 0.5f);
        px[k] = (uint8_t)(v > 255 ? 255 : v);
    }
}

/* the rectangles drawn each frame (the bar's at full length; the rings' bounding circle) */
static int bx0, by0, bx1, by1, rx0, ry0, rx1, ry1;
static void rects(void) {
    float y0 = 385.0f * YS, y1 = 5.0f * YS + y0;
    bx0 = (int)floorf(217.0f * KX) - 1;
    bx1 = (int)ceilf(423.0f * KX) + 1;
    by0 = (int)floorf(y0 * KY) - 1;
    by1 = (int)ceilf(y1 * KY) + 1;
    float cx = 321.0f, cy = 80.0f * YS, hx = 16.0f, hy = 16.0f * YS, rr = sqrtf(hx * hx + hy * hy);
    rx0 = (int)floorf((cx - rr) * KX) - 1;
    rx1 = (int)ceilf((cx + rr) * KX) + 1;
    ry0 = (int)floorf((cy - rr) * KY) - 1;
    ry1 = (int)ceilf((cy + rr) * KY) + 1;
    if (bx0 < 0) {
        bx0 = 0;
    }
    if (by0 < 0) {
        by0 = 0;
    }
    if (bx1 > SW) {
        bx1 = SW;
    }
    if (by1 > SH) {
        by1 = SH;
    }
    if (rx0 < 0) {
        rx0 = 0;
    }
    if (ry0 < 0) {
        ry0 = 0;
    }
    if (rx1 > SW) {
        rx1 = SW;
    }
    if (ry1 > SH) {
        ry1 = SH;
    }
}
/* one frame's changing parts into fb (written only: the display buffers are uncached), the rest as made at start */
static void draw(uint8_t *fb) {
    uint8_t row[SW * 4];
    float p = L.p;
    /* the bar: x 217 .. 217 + 206 p, y 385 .. 390 (x 480 / 448), u 0 .. p */
    {
        float x0 = 217.0f, y0 = 385.0f * YS, x1 = 206.0f * p + x0, y1 = 5.0f * YS + y0;
        for (int y = by0; y < by1; y++) {
            memcpy(row, L.base + ((size_t)y * SW + bx0) * 4, (size_t)(bx1 - bx0) * 4);
            float qy = ((float)y + 0.5f) / KY;
            if (L.bar.px && p > 0.0f && qy >= y0 && qy < y1)
                for (int x = bx0; x < bx1; x++) {
                    float qx = ((float)x + 0.5f) / KX;
                    if (qx < x0 || qx >= x1) continue;
                    float s[4];
                    sample(&L.bar, p * (qx - x0) / (x1 - x0), (qy - y0) / (y1 - y0), s);
                    blend(row + (size_t)(x - bx0) * 4, s);
                }
            memcpy(fb + ((size_t)y * SW + bx0) * 4, row, (size_t)(bx1 - bx0) * 4);
        }
    }
    /* the rings: 32 x 32 (+-16 x the 640 / 480 x 448 scale) around (321, 80 x 480 / 448), each turned by its angle */
    float cs[3], sn[3];
    for (int r = 0; r < 3; r++) {
        float a = L.acc[r] * K[r];
        cs[r] = cosf(a);
        sn[r] = sinf(a);
    }
    const float cx = 321.0f, cy = 80.0f * YS, hx = 16.0f, hy = 16.0f * YS;
    for (int y = ry0; y < ry1; y++) {
        memcpy(row, L.base + ((size_t)y * SW + rx0) * 4, (size_t)(rx1 - rx0) * 4);
        float dy = ((float)y + 0.5f) / KY - cy;
        for (int x = rx0; x < rx1; x++) {
            float dx = ((float)x + 0.5f) / KX - cx;
            for (int r = 0; r < 3; r++) {
                if (!L.ring[r].px) continue;
                /* the inverse of (x c - y s, x s + y c): the quad's own coordinates, its corners +-(hx, hy) */
                float lx = dx * cs[r] + dy * sn[r], ly = -dx * sn[r] + dy * cs[r];
                float u = (lx / hx + 1.0f) * 0.5f, v = (ly / hy + 1.0f) * 0.5f;
                if (u < 0.0f || u >= 1.0f || v < 0.0f || v >= 1.0f) continue;
                float s[4];
                sample(&L.ring[r], u, v, s);
                blend(row + (size_t)(x - rx0) * 4, s);
            }
        }
        memcpy(fb + ((size_t)y * SW + rx0) * 4, row, (size_t)(rx1 - rx0) * 4);
    }
}

static int thread_fn(SceSize args, void *argp) {
    (void)args;
    (void)argp;
    int cur = 0, have_last = 0;
    unsigned last = 0;
    while (!LOAD(L.quit)) {
        if (LOAD(L.want_pause)) {
            STORE(L.idle, 1);
            sceKernelDelayThread(2000);
            have_last = 0;
            continue;
        }
        STORE(L.idle, 0);
        unsigned vc = fp_vcount(); /* (framepace.h: the system's counter wraps at 16 bits) */
        float vb = have_last ? (float)(vc - last) : 2.0f;
        if (vb > 6.0f) vb = 6.0f; /* (as ld_frame) */
        last = vc;
        have_last = 1;
        for (int r = 0; r < 3; r++) L.acc[r] += STEP[r] * vb;
        draw(L.fb[cur]);
        SceDisplayFrameBuf f = { sizeof f, L.fb[cur], SW, SCE_DISPLAY_PIXELFORMAT_A8B8G8R8, SW, SH };
        sceDisplaySetFrameBuf(&f, SCE_DISPLAY_SETBUF_NEXTFRAME);
        STALL_BEAT_AUX();
        cur ^= 1;
        sceDisplayWaitVblankStartMulti(2); /* 30 frames a second, as the game presents */
    }
    STORE(L.idle, 1);
    return 0;
}

int lds_start(const ShpxImage *bg, const ShpxImage *bar, const ShpxImage *const ring[3]) {
    if (L.active) return 0;
    memset(&L, 0, sizeof L);
    size_t fsz = (size_t)SW * SH * 4;
    Img b;
    if (img_copy(&b, bg) || img_copy(&L.bar, bar)) goto fail;
    for (int r = 0; r < 3; r++)
        if (img_copy(&L.ring[r], ring ? ring[r] : NULL)) goto fail;
    if (!(L.base = malloc(fsz))) goto fail;
    for (int y = 0; y < SH; y++) /* glClear black, then the background over the whole screen */
        for (int x = 0; x < SW; x++) {
            uint8_t *o = L.base + ((size_t)y * SW + x) * 4;
            o[0] = o[1] = o[2] = 0;
            o[3] = 255;
            if (b.px) {
                float s[4];
                sample(&b, ((float)x + 0.5f) / SW, ((float)y + 0.5f) / SH, s);
                blend(o, s);
            }
        }
    free(b.px);
    b.px = NULL;
    for (int i = 0; i < 2; i++) {
        L.mem[i] = vglAlloc((uint32_t)fsz + 4096, VGL_MEM_PHYCONT);
        if (!L.mem[i]) L.mem[i] = vglAlloc((uint32_t)fsz + 4096, VGL_MEM_VRAM);
        if (!L.mem[i]) goto fail;
        L.fb[i] = (uint8_t *)(((uintptr_t)L.mem[i] + 4095) & ~(uintptr_t)4095);
        memcpy(L.fb[i], L.base, fsz);
    }
    rects();
    L.th = sceKernelCreateThread("gera_ldscreen", thread_fn, 0x70, 0x10000, 0, SCE_KERNEL_CPU_MASK_USER_1, NULL);
    if (L.th < 0) goto fail;
    L.active = 1;
    sceKernelStartThread(L.th, 0, NULL);
    return 0;
fail:
    free(b.px);
    for (int r = 0; r < 3; r++) free(L.ring[r].px);
    free(L.bar.px);
    free(L.base);
    for (int i = 0; i < 2; i++)
        if (L.mem[i]) vglFree(L.mem[i]);
    memset(&L, 0, sizeof L);
    return -1;
}
int lds_active(void) {
    return L.active;
}
void lds_set_progress(float p) {
    if (p > L.p) L.p = p > 1.0f ? 1.0f : p;
}
int lds_thread(void) {
    return L.th > 0 ? (int)L.th : -1;
} /* (measurement) its thread, -1 none */
void lds_pause(int on) {
    if (!L.active) return;
    if (on) {
        STORE(L.want_pause, 1);
        while (!LOAD(L.idle)) sceKernelDelayThread(1000);
    } else
        STORE(L.want_pause, 0);
}
void lds_stop(void) {
    if (!L.active) return;
    STORE(L.quit, 1);
    SceUInt to = 1000000;
    sceKernelWaitThreadEnd(L.th, NULL, &to);
    sceKernelDeleteThread(L.th);
    L.active = 0;
}
void lds_free(void) {
    if (L.active) lds_stop();
    for (int i = 0; i < 2; i++)
        if (L.mem[i]) {
            vglFree(L.mem[i]);
            L.mem[i] = NULL;
        }
    for (int r = 0; r < 3; r++) {
        free(L.ring[r].px);
        L.ring[r].px = NULL;
    }
    free(L.bar.px);
    L.bar.px = NULL;
    free(L.base);
    L.base = NULL;
}
