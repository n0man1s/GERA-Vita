/* GERA stream feeder (see snd_feed.h) */
#include "audio/snd_feed.h"
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <pthread.h>
#include <unistd.h>
#ifdef __vita__
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#include "movie/movie.h"
#endif

#define RING  32768 /* frames per stream (0.74 s at 44.1 kHz): covers memory-card stalls of ~0.25 s */
#define SLOTS 64
#define FILL  4096 /* frames decoded per stream per pass, so every stream is served in turn */

struct SndFeed {
    FILE *f;
    long off, len;
    int loop;
    SndStream *st;
    SndHeader h;
    int ch;          /* 0 opening, -1 failed (written by the feeder) */
    int eof;         /* the decoder reached the end (feeder) */
    int dead;        /* closed by the consumer */
    uint32_t wr, rd; /* frame counters: wr by the feeder, rd by the consumer */
    float *ring;     /* RING x 2 floats */
};

static SndFeed *g_slot[SLOTS];
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_t g_th;
static volatile int g_run, g_quit;
static float g_tmp[FILL * 2];
static uint32_t g_under; /* reads that found an opened, unfinished stream empty */

#define LOAD(x)     __atomic_load_n(&(x), __ATOMIC_ACQUIRE)
#define STORE(x, v) __atomic_store_n(&(x), (v), __ATOMIC_RELEASE)

SndFeed *snd_feed_new(FILE *f, long offset, long len, int loop) {
    if (!f || len <= 0) return NULL;
    SndFeed *fd = calloc(1, sizeof *fd);
    if (!fd) return NULL;
    fd->ring = malloc(RING * 2 * sizeof(float));
    if (!fd->ring) {
        free(fd);
        return NULL;
    }
    fd->f = f;
    fd->off = offset;
    fd->len = len;
    fd->loop = loop;
    pthread_mutex_lock(&g_mu);
    int i = 0;
    while (i < SLOTS && g_slot[i]) i++;
    if (i < SLOTS) g_slot[i] = fd;
    pthread_mutex_unlock(&g_mu);
    if (i == SLOTS) {
        free(fd->ring);
        free(fd);
        return NULL;
    }
    return fd;
}

void snd_feed_set_loop(SndFeed *fd, int loop) {
    if (fd) STORE(fd->loop, loop);
}
int snd_feed_channels(const SndFeed *fd) {
    return fd ? LOAD(fd->ch) : -1;
}
const SndHeader *snd_feed_header(const SndFeed *fd) {
    return &fd->h;
}

int snd_feed_read(SndFeed *fd, float *out, int n) {
    int ch = LOAD(fd->ch);
    if (ch <= 0 || n <= 0) return 0;
    uint32_t rd = fd->rd, wr = LOAD(fd->wr);
    uint32_t have = wr - rd;
    if (!have && !LOAD(fd->eof)) g_under++;
    if ((uint32_t)n > have) n = (int)have;
    for (int k = 0; k < n;) {
        uint32_t at = (rd + (uint32_t)k) % RING, run = RING - at;
        if (run > (uint32_t)(n - k)) run = (uint32_t)(n - k);
        memcpy(out + (size_t)k * ch, fd->ring + (size_t)at * ch, run * (size_t)ch * sizeof(float));
        k += (int)run;
    }
    STORE(fd->rd, rd + (uint32_t)n);
    return n;
}

int snd_feed_ended(const SndFeed *fd) {
    return LOAD(fd->ch) > 0 && LOAD(fd->eof) && LOAD(fd->wr) == fd->rd;
}

uint32_t snd_feed_underruns(void) {
    uint32_t u = g_under;
    g_under = 0;
    return u;
}
/* (measurement) the longest stream read and the longest time between the feeder's passes, in us, since the last call */
static volatile uint32_t g_read_max, g_loop_max, g_prof_gap;
/* (profile builds) the longest time between passes since the last call, us: its own maximum, so the movie
 * diagnostics' snd_feed_timing keeps its own */
uint32_t snd_feed_prof_gap(void) {
    uint32_t g = g_prof_gap;
    g_prof_gap = 0;
    return g;
}
void snd_feed_timing(uint32_t *read_max, uint32_t *loop_max) {
    *read_max = g_read_max;
    *loop_max = g_loop_max;
    g_read_max = g_loop_max = 0;
}

void snd_feed_close(SndFeed *fd) {
    if (fd) STORE(fd->dead, 1);
}

/* one pass over every stream; returns whether anything was done */
static int pass(void) {
    int busy = 0;
    for (int i = 0; i < SLOTS; i++) {
        SndFeed *fd = g_slot[i];
        if (!fd) continue;
        if (LOAD(fd->dead)) {
            snd_stream_close(fd->st);
            free(fd->ring);
            free(fd);
            pthread_mutex_lock(&g_mu);
            g_slot[i] = NULL;
            pthread_mutex_unlock(&g_mu);
            busy = 1;
            continue;
        }
        if (fd->ch == 0) {
            fd->st = snd_stream_open_file(fd->f, fd->off, fd->len);
            if (fd->st) {
                fd->h = *snd_stream_header(fd->st);
                STORE(fd->ch, fd->h.channels);
            } else
                STORE(fd->ch, -1);
            busy = 1;
        }
        if (fd->ch <= 0 || fd->eof) continue;
        uint32_t wr = fd->wr, room = RING - (wr - LOAD(fd->rd));
        if (room < FILL / 2) continue;
        int want = room < FILL ? (int)room : FILL, ch = fd->ch;
#ifdef __vita__
        uint64_t r0 = sceKernelGetProcessTimeWide();
#endif
        int got = snd_stream_read(fd->st, g_tmp, want);
#ifdef __vita__
        {
            uint32_t rt = (uint32_t)(sceKernelGetProcessTimeWide() - r0);
            if (rt > g_read_max) g_read_max = rt;
        }
#endif
        if (got <= 0) {
            if (LOAD(fd->loop)) {
                snd_stream_rewind(fd->st);
                got = snd_stream_read(fd->st, g_tmp, want);
            }
            if (got <= 0) {
                STORE(fd->eof, 1);
                busy = 1;
                continue;
            }
        }
        for (int k = 0; k < got;) {
            uint32_t at = (wr + (uint32_t)k) % RING, run = RING - at;
            if (run > (uint32_t)(got - k)) run = (uint32_t)(got - k);
            memcpy(fd->ring + (size_t)at * ch, g_tmp + (size_t)k * ch, run * (size_t)ch * sizeof(float));
            k += (int)run;
        }
        STORE(fd->wr, wr + (uint32_t)got);
        busy = 1;
    }
    return busy;
}

static void *feed_thread(void *arg) {
    (void)arg;
#ifdef __vita__
    /* core 2 (the renderer runs on core 0, the mixer on core 1); above the default priority, and above the compartment
     * reader's 0x60 on the same core (main.c): the two at one priority are not time-sliced, so a long read held the
     * feeder off and the music ran dry during loads */
    sceKernelChangeThreadCpuAffinityMask(0, SCE_KERNEL_CPU_MASK_USER_2);
    sceKernelChangeThreadPriority(0, 0x5c);
    movie_watch_thread("feeder"); /* (measurement: the movie log's CPU line) */
#endif
#ifdef __vita__
    uint64_t last = sceKernelGetProcessTimeWide();
#endif
    while (!g_quit) {
        if (!pass()) usleep(2000);
#ifdef __vita__
        uint64_t now = sceKernelGetProcessTimeWide();
        uint32_t g = (uint32_t)(now - last);
        if (g > g_loop_max) g_loop_max = g;
        if (g > g_prof_gap) g_prof_gap = g;
        last = now;
#endif
    }
    return NULL;
}

int snd_feed_start(void) {
    if (g_run) return 0;
    g_quit = 0;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 128 * 1024);
    if (pthread_create(&g_th, &at, feed_thread, NULL)) return -1;
    g_run = 1;
    return 0;
}

void snd_feed_stop(void) {
    if (!g_run) return;
    g_quit = 1;
    pthread_join(g_th, NULL);
    g_run = 0;
    while (pass()) {
    }
}

void snd_feed_pump(void) {
    if (g_run) return;
    for (int k = 0; k < 64 && pass(); k++) {
    }
}

void snd_feed_drain(void) {
    for (;;) {
        int left = 0;
        pthread_mutex_lock(&g_mu);
        for (int i = 0; i < SLOTS; i++)
            if (g_slot[i] && LOAD(g_slot[i]->dead)) left = 1;
        pthread_mutex_unlock(&g_mu);
        if (!left) return;
        if (g_run)
            usleep(1000);
        else
            pass();
    }
}
