/* GERA audio runtime (see snd.h). Reimplementation after the executable:
 *   alias choice (chance, variation groups, weighted pick), instance fields,
 *   3D volume, volume to SndLib (x127 + 0.5), SndLib's volume table
 *   (20 log10(v / 127)) and stereo pan table (sine / cosine between speakers at 90 and 270 degrees,
 *   in 1/255 steps); banks: Scr.abk + one level bank; streams: Str.ast entries;
 *   the output stage (snd_out.h: SndLib's voice pools, its software mix's 16-bit output, the VP's
 *   saturating sum with the hardware voices).
 *   SndLib's voice manager: 176 hardware and 12 software voice
 *   records, one per channel, allocated with the header's priority (streams 0x65) and voice stealing.
 * Not traced / simplified (gaps): the hardware sample-rate converter (linear interpolation
 * here). (Mix states and stream channels are ported.) */
#include "audio/snd.h"
#include "audio/snd_codec.h"
#include "audio/snd_stream.h"
#include "audio/snd_path.h"
#include "audio/snd_feed.h"
#include "audio/snd_internal.h"
#include "audio/snd_vehicle.h"
#include "audio/snd_out.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <pthread.h>
#ifdef __vita__
#include <psp2/audioout.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#include "movie/movie.h"
#ifdef GERA_PROF
#include "render/rq.h"
#endif
#endif

#define OUT_RATE  48000
#define GRAIN     256 /* mix step (the music ticks every 10 ms of it) */
#define OUT_GRAIN 512 /* output buffer: 10.7 ms */
#define MAXV      160 /* the alias layer's instance pools: 150 RAM sounds, 10 streams; a new */
#define MAXRAM    150 /* instance is refused when its pool is full (no stealing at that layer) */
#define MAXSTREAM 10

/* ------------------------------------------------------------------ alias table (audio.ubr) */
typedef struct {
    uint32_t hash;
    int type, off;
} UField;
typedef struct {
    uint8_t *d;
    size_t n;
    int nf, nr, rs;
    size_t base;
    int key;
    UField f[40];
} Ubr;

enum {
    F_CURVE,
    F_GROUP,
    F_WEIGHT,
    F_CHANCE,
    F_VMIN,
    F_VMAX,
    F_LIMIT,
    F_POS,
    F_PMIN,
    F_PMAX,
    F_DMIN,
    F_DMAX,
    F_INDEX,
    F_BANKS,
    F_ALIAS,
    F_BUS,
    F_N
};
static const uint32_t FHASH[F_N] = { 0xeec5bfe7, 0xc016bada, 0xa9b0ac1e, 0x32b69800, 0xceb353d1, 0xf2be6c88,
                                     0xff3a7b97, 0xf33d5c14, 0xa2bf7614, 0x9eb2494d, 0xe3c7a1d0, 0xc60922ed,
                                     0xbc1069ff, 0x7fff5f24, 0x20ad4490, 0xc6d01e9f };

static int ubr_load(Ubr *u, uint8_t *d, size_t n) {
    memset(u, 0, sizeof *u);
    if (!d || n < 0x20 || (memcmp(d, "UBER", 4) && memcmp(d, "UBUS", 4))) {
        free(d);
        return -1;
    }
    u->d = d;
    u->n = n;
    memcpy(&u->nf, d + 0x10, 4);
    memcpy(&u->nr, d + 0x14, 4);
    memcpy(&u->rs, d + 0x18, 4);
    if (u->nf > 40) u->nf = 40;
    for (int i = 0; i < u->nf; i++) {
        uint32_t w[3];
        memcpy(w, d + 0x20 + 12 * i, 12);
        u->f[i].hash = w[0];
        u->f[i].type = (int)w[1];
        u->f[i].off = (int)w[2];
        if (w[1] == 7) u->key = (int)w[2];
    }
    u->base = 0x20 + 12 * (size_t)u->nf;
    if (u->base + (size_t)u->nr * u->rs > n) u->nr = (int)((n - u->base) / u->rs);
    return 0;
}

static const uint8_t *ubr_rec(const Ubr *u, int i) {
    return u->d + u->base + (size_t)i * u->rs;
}
static uint32_t ubr_key(const Ubr *u, int i) {
    uint32_t k;
    memcpy(&k, ubr_rec(u, i) + u->key, 4);
    return k;
}

/* field value by name hash (types: 0 char, 1 bool, 2 short, 5 int, 7/8/9 CRC) */
static int ubr_get(const Ubr *u, const uint8_t *r, uint32_t hash, int dflt) {
    for (int i = 0; i < u->nf; i++) {
        if (u->f[i].hash != hash) continue;
        const uint8_t *p = r + u->f[i].off;
        switch (u->f[i].type) {
            case 0: return (int8_t)p[0];
            case 1: return p[0];
            case 2:
            case 3: return (int16_t)(p[0] | p[1] << 8);
            default: {
                int32_t v;
                memcpy(&v, p, 4);
                return v;
            }
        }
    }
    return dflt;
}

static int ubr_first(const Ubr *u, uint32_t alias) /* binary search, then the first equal */
{
    int lo = 0, hi = u->nr - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        uint32_t k = ubr_key(u, m);
        if (k == alias) {
            while (m > 0 && ubr_key(u, m - 1) == alias) m--;
            return m;
        }
        if (alias < k)
            hi = m - 1;
        else
            lo = m + 1;
    }
    return -1;
}

/* ------------------------------------------------------------------ banks */
typedef struct {
    int id; /* 1..30 level banks, 31 = Scr.abk */
    /* resident, compressed, as the original keeps it */
    uint8_t *d;
    size_t n;
    int count;
} Bank;

static int bank_open(Bank *b, int id, const char *path) {
    memset(b, 0, sizeof *b);
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    /* unbuffered: newlib's default 1 KB buffer made the bank's one fread ~1,100 sceIoRead calls for 1_40's
     * L1.abk (1.1 MB), ~0.4 s on the main thread at the restart (snd_bank_load); the same bytes in one read */
    setvbuf(f, NULL, _IONBF, 0);
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    b->d = malloc((size_t)n);
    if (!b->d || fread(b->d, 1, (size_t)n, f) != (size_t)n) {
        fclose(f);
        free(b->d);
        b->d = NULL;
        return -1;
    }
    fclose(f);
    b->n = (size_t)n;
    b->id = id;
    b->count = snd_bank_count(b->d, b->n);
    return 0;
}

static void bank_close(Bank *b) {
    free(b->d);
    memset(b, 0, sizeof *b);
}

/* A RAM sound decoded as it plays (the original keeps its banks compressed: DirectSound plays Xbox ADPCM itself and
 * SndLib decodes its own codecs while the sound plays). Each voice has its decoder and a buffer of the sound's frames,
 * filled by the mixer just ahead of the playhead, so the game thread never decodes a whole sound. The frames are the
 * decoders' floats rounded to 16 bits, the same values as a whole-sound decode (snd_decode_ram). */
typedef struct {
    SndBankSound bs;
    int codec, ch;
    uint32_t total; /* the header's sample count */
    int dry;        /* the data ran out: the voice's frames are what was decoded */
    size_t xoff;    /* Xbox ADPCM: the next 36 x channels byte block */
    /* EA-XA */
    const uint8_t *xp;
    SndXA xa;
    SndMT mt; /* MicroTalk */
} RamDec;

/* ------------------------------------------------------------------ voices */
typedef struct {
    uint32_t handle;
    int bankid; /* RAM voice: the bank it plays from */
    const int16_t *pcm;
    uint32_t frames;
    int ch;
    int32_t loop_start, loop_end;
    /* stream voice: decoded ahead by the feeder */
    SndFeed *st;
    float sbuf[2 * 4096];
    int sfill, spos;
    int sloop;
    int chan;
    int amb; /* the ambient track: its own reserved stream slot (amb_restart) */
    double pos, step;
    float gl, gr, tl, tr; /* current / target gains */
    int positional, has_pos;
    float wp[3];
    int track3d; /* 9f89304e (+8): updates recompute the 3D volume (else the base volume) */
    float delay; /* +0x34: v-blanks of frame step before the instance starts */
    int az;      /* the last pan (kept by updates without 3D) */
    float vol, vmax;
    int curve;
    float dmin, dmax;
    int rate, pitch;
    uint32_t bus;   /* the alias's bus (c6d01e9f): its mix factors */
    float user_vol; /* ambient volume */
    /* RAM voice: its frames decoded so far (rd: NULL once complete) */
    int16_t *own;
    RamDec *rd;
    uint32_t dec_n;
    int alive, started;
    float peak; /* the loudest source sample since snd_peak (the HUD's lip sync tap) */
    /* an instance with no owner whose distance (+0x44) and azimuth (+0x48) were set at the request:
     * its 3D volume and pan use them for good (no tracker: the original follows only +0x40) */
    int fixed;
    float fdist;
    int faz;
    /* the owner (+0x40 / +0x74, the object the instance follows) and 016db2d0 (stop when the owner goes) */
    const void *owner;
    int owner_stop;
    /* the character lip sync's stream filter (+0xa0; the character's +0xf04 callbacks): channel 0's |samples| summed
     * per decoded block; at 2940 samples the weight
     * min(1, 1.5 x mean / 32768) */
    /* lip_w's version (odd while written) and the last read */
    int lip;
    float lip_sum, lip_n, lip_w;
    uint32_t lip_seq, lip_seen;
    uint32_t sub_alias; /* a script sound event: its subtitle when it starts (flag 1) */
    /* playing when held the sounds (silences the voices it finds) */
    int held;
    /* a vehicle sound's instance (snd_vehicle.c): its updates set pitch, volume, azimuth and distance together
     * (flags 8 / 1 / 4 / 2), so the original applies the pan from +0x48 even
     * when the record is not positional */
    int veh, veh_upd;
    /* SndLib's voice pool (snd_out.h snd_pool_hw): 1 a hardware voice (summed by the VP), 0 the software
     * mix (summed and clipped to 16 bits first). A stream's is known once its header is (mix) */
    int hw;
    float last_l, last_r; /* the last frame mixed, before the gains (+0x3c; 0 at the start) */
    /* SndLib's voice records it holds (one per channel of its header; snd.c "voice records"), and the
     * header they were allocated from (a bank sound's: kept for a delayed start) */
    int16_t rec[8];
    int nrec;
    SndHeader vh;
    /* its SndLib start failed (no record free or stealable): the instance's done flag
       (+0x3c, after < 0); freed at the next update */
    int dead;
} Voice;

/* ------------------------------------------------------------------ SndLib's voice records */
/* 0x90-byte records, one per channel (a stereo sound takes two), zeroed at the start. The first
 * 0xb0 - (never written: 176) are the hardware voices, the rest the software mix's:, 32
 * by default but 12 after the game's at its sound = 188 in all. Per record: +0x6d in use, +0x2a its priority (a byte),
 * +0x2c the
 * service tick (+1 at the start of every SndLib service pass, every 10 ms) of its last allocation
 * or release. */
#define NHWV        176
#define NSWV        12
#define NVREC       (NHWV + NSWV)
#define PRIO_STREAM 0x65 /* streams; never stolen */
enum { VR_FREE, VR_VOICE, VR_MUSIC, VR_MOVIE };
typedef struct {
    uint8_t busy, prio, kind;
    uint32_t t;
    void *v;
} VRec;

/* ------------------------------------------------------------------ buses and mix states (audio.bus) */
/* A mix state sets, per bus, a volume offset A and a pitch offset B (x0.01), reached over `fade` frame-step
 * v-blanks (record, start, tick); an instance plays at volume x (1 + A)
 * and pitch x (1 + B). */
typedef struct {
    uint32_t bus;
    float a, b, ta, tb, ra, rb, t, fade;
    int fading;
} BusState;
#define MAXBUS      32
#define MIX_DEFAULT 0xb852fc5eu /* "Defult_Mix" (sic) */

static struct {
    pthread_mutex_t mu;
    int up, quit;
    pthread_t th;
    int port;
    Ubr ubr;
    Bank scr, lvl;
    char dir[256];
    FILE *ast;
    uint8_t *ast_hdr;
    size_t ast_hdr_len;
    SndPath *music;
    double music_pos;
    float mprev[2], mcur[2];
    int music_acc;
    int32_t music_ticks; /* the 100 Hz timer, counted in 10 ms of output */
    /* PathFinder's ' ' timer task: next tick, on */
    int32_t music_due;
    int music_timer;
    /* mixer thread timing (us) */
    uint32_t perf_wait, perf_mix, perf_over, perf_n;
    uint64_t perf_sum;
    uint32_t mov_dbg_wait, mov_dbg_mix, mov_dbg_over, mov_dbg_empty; /* (measurement: snd_movie_diag) */
    Voice v[MAXV];
    uint32_t next_handle;
    float lp[3], lf[3], lr[3];
    SndRandFn rnd;
    void *rctx;
    uint8_t pan[2][256]; /* stereo tables */
    float dbtab[128];    /* as linear gains */
    uint32_t amb;
    float amb_vol;
    int amb_pos_on;
    float amb_pos[3];
    int combat_last; /* the last combat intensity applied; 0 at level load */
    /* the last music event index sent, -1 none (the checkpoint
       save reads it) */
    int music_last;
    int music_held; /* the music paused (the random events wait) */
    Ubr bus;        /* audio.bus records */
    BusState bs[MAXBUS];
    int nbs;
    uint32_t mix_slot[4], mix_cur; /* the game's mix stack (the lowest set slot wins), applied */
    /* the profile's volumes: SFX master +0x80b8, music */
    float sfx_vol, music_opt, music_frac;
    /* the random-event countdown (v-blanks) */
    int music_on;
    int64_t music_count;
    int paused; /* every game sound held (around a movie) */
    /* the movie's soundtrack (the player's own SndLib stream): decoded by the feeder, resampled here */
    SndFeed *mov;
    int mov_ch, mov_rate, mov_fill, mov_end;
    double mov_pos;
    uint64_t mov_base;
    float mov_vol; /* snd_movie_volume (1.0 until set) */
    int mov_mute;  /* snd_movie_mute (until the next snd_movie_open) */
    int mov_hw;    /* its pool (every movie's soundtrack has a GSTR header: the software mix) */
    float mov_buf[2 * 4096];
    /* the output stage's two sums (snd_out.h), stereo */
    float *bus_hw, *bus_sw;
    int bus_cap;
    float res[2]; /* the software mix's de-click residual per channel */
    /* the movie's last frame (pre-gain); its residual given */
    float mov_last[2];
    int mov_res;
    /* snd_play_fixed's overrides for the voices start_record makes */
    int fix_on;
    float fix_dist;
    int fix_az;
    int amb_on;  /* amb_restart's play: the stream takes the ambience's reserved slot */
    int fix_veh; /* (snd_vehi_start: the voices are a vehicle sound's) */
    /* SndLib's voice records and its service tick */
    VRec vrec[NVREC];
    uint32_t vtick;
    int vtick_acc;
    /* the records the music's segment streams hold (snd_path_channels) */
    int16_t mus_rec[8];
    int mus_n, mus_want;
    /* the movie soundtrack's */
    int16_t mov_rec[8];
    int mov_n;
    /* (diagnostics) voices stolen; bank / stream / music-movie starts refused */
    uint32_t vr_steal, vr_fail, vr_sfail, vr_xfail;
    int vr_hw_max, vr_sw_max; /* (diagnostics) the most hardware / software records in use */
} G;

/* GERA: the position updates queued without the lock. snd_owner_pos (every soldier and every script sound
 * owner, every frame) and snd_set_pos waited for G.mu, which the mixer holds for each whole mix step (up to ~5 ms with
 * ~40 voices): 1_3's fights spent 3-11 ms a frame there. Now the caller appends the update
 * to g_pq and goes on; whichever thread takes G.mu next (lock(): the mixer at its next step, or any other caller)
 * applies every queued update first, in the order they were made. So an update still lands before the next mix step
 * and before any later locked call (a play, a stop, an owner's removal, snd_update's 3D pass), exactly where the
 * waiting call used to land: at a step boundary, after the step in progress. A full queue falls back to the locked call
 * (which applies the queue first, so the order holds). */
enum { PQ_OWNER, PQ_HANDLE, PQ_STOP };
static void stop_apply(uint32_t h);
typedef struct {
    int kind, has;
    const void *owner;
    uint32_t h;
    float pos[3];
} PosOp;
#define PQ_N 512
static PosOp g_pq[PQ_N];
static volatile uint32_t g_pq_head, g_pq_tail; /* head: written by the producers (g_pq_mu); tail: under G.mu */
static pthread_mutex_t g_pq_mu = PTHREAD_MUTEX_INITIALIZER;
static void pos_owner_apply(const void *owner, const float pos[3]) {
    for (Voice *v = G.v; v < G.v + MAXV; v++)
        if (v->alive && v->owner == owner) {
            memcpy(v->wp, pos, 12);
            v->has_pos = 1;
        }
}
static void pos_handle_apply(uint32_t h, const float *pos) {
    for (Voice *v = G.v; v < G.v + MAXV; v++)
        if (h && v->alive && v->handle == h) {
            if (pos) {
                memcpy(v->wp, pos, 12);
                v->has_pos = 1;
            } else
                v->has_pos = 0;
        }
}
#ifdef GERA_PROF
/* (profile builds) the mix step split: one clock read at each change of section (laps,
 * so the sections add up to the whole step); everything here is written while holding G.mu. mxp_cur: the step under
 * way, mxp_sum: the window, mxp_worst: the window's longest step. */
enum {
    MX_SETUP,
    MX_MOVIE,
    MX_MUSTICK,
    MX_SCAN,
    MX_RAM1,
    MX_RAM2,
    MX_STREAM,
    MX_SILENT,
    MX_DXA,
    MX_DMT,
    MX_DEA,
    MX_DS16,
    MX_FEED,
    MX_MUSREAD,
    MX_MUSMIX,
    MX_OUT,
    MX_PROF,
    MX_NT,
    MX_VRAM1 = MX_NT,
    MX_VRAM2,
    MX_VSTREAM,
    MX_VSILENT,
    MX_VFLAT,
    MX_NDEC,
    MX_FDEC,
    MX_SILDEC,
    MX_LAPS,
    MX_N
};
static const char *const MX_NAME[MX_NT] = { "set-up",
                                            "movie",
                                            "music tick",
                                            "voice scan",
                                            "mono sounds",
                                            "stereo sounds",
                                            "streams",
                                            "silent voices",
                                            "decode Xbox ADPCM",
                                            "decode MicroTalk",
                                            "decode EA-XA",
                                            "decode 16-bit",
                                            "stream reads",
                                            "music reads",
                                            "music resample",
                                            "output stage",
                                            "(the profiler's own clipping count)" };
static uint32_t mxp_cur[MX_N], mxp_worst[MX_N], mxp_worst_us, mxp_steps, mxp_vmax;
static uint64_t mxp_sum[MX_N], mxp_last;
#define MXP_HIST 9
/* buffers (512 frames) by their mixing time, 1 ms each, the last: more */
static uint32_t mxp_hist[MXP_HIST];
/* queued position updates applied: [0] by the mixer, [1] by the others */
static uint32_t mxp_pq_n[2], mxp_pq_us[2];
static int mxp_pq_mix;                                                       /* the mixer is the one in lock() */
static uint32_t mxp_conv_us, mxp_rt_full, mxp_rt_part, mxp_rt_n, mxp_rt_max; /* (the mixer's own: see mix_thread) */
#ifdef __vita__
static uint64_t mxp_now(void) {
    return sceKernelGetProcessTimeWide();
}
#else
#include <time.h>
static uint64_t mxp_now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000;
}
#endif
static void mxp_lap(int sec) {
    uint64_t t = mxp_now();
    mxp_cur[sec] += (uint32_t)(t - mxp_last);
    mxp_last = t;
    mxp_cur[MX_LAPS]++;
}
static int mxp_dec_sec(int codec) {
    return codec == SND_CODEC_XBOXADPCM ? MX_DXA
           : codec == SND_CODEC_EAXA    ? MX_DEA
           : codec == SND_CODEC_S16     ? MX_DS16
                                        : MX_DMT;
}
static void mxp_begin(void) {
    memset(mxp_cur, 0, sizeof mxp_cur);
    mxp_last = mxp_now();
}
static void mxp_end(void) {
    uint32_t us = 0, v = mxp_cur[MX_VRAM1] + mxp_cur[MX_VRAM2] + mxp_cur[MX_VSTREAM] + mxp_cur[MX_VSILENT];
    for (int i = 0; i < MX_N; i++) {
        mxp_sum[i] += mxp_cur[i];
        if (i < MX_NT) us += mxp_cur[i];
    }
    mxp_steps++;
    if (v > mxp_vmax) mxp_vmax = v;
    if (us > mxp_worst_us) {
        mxp_worst_us = us;
        memcpy(mxp_worst, mxp_cur, sizeof mxp_worst);
    }
}
#define MXP_LAP(sec)    mxp_lap(sec)
#define MXP_COUNT(i, n) (mxp_cur[i] += (uint32_t)(n))
#else
#define MXP_LAP(sec)    ((void)0)
#define MXP_COUNT(i, n) ((void)0)
#endif
static void pq_apply(void) /* (holding G.mu) */
{
    uint32_t t = g_pq_tail, hd = __atomic_load_n(&g_pq_head, __ATOMIC_ACQUIRE);
    if (t == hd) return;
#ifdef GERA_PROF
    uint64_t pt0 = mxp_now();
    uint32_t pn = hd - t;
#endif
    for (; t != hd; t++) {
        const PosOp *o = &g_pq[t % PQ_N];
        if (o->kind == PQ_OWNER)
            pos_owner_apply(o->owner, o->pos);
        else if (o->kind == PQ_STOP)
            stop_apply(o->h);
        else
            pos_handle_apply(o->h, o->has ? o->pos : NULL);
    }
    __atomic_store_n(&g_pq_tail, t, __ATOMIC_RELEASE);
#ifdef GERA_PROF
    {
        int o = !mxp_pq_mix;
        mxp_pq_n[o] += pn;
        mxp_pq_us[o] += (uint32_t)(mxp_now() - pt0);
    }
#endif
}
static int pq_push(int kind, const void *owner, uint32_t h, const float *pos) /* 0: full (the caller locks instead) */
{
    pthread_mutex_lock(&g_pq_mu);
    uint32_t hd = g_pq_head;
    if (hd - __atomic_load_n(&g_pq_tail, __ATOMIC_ACQUIRE) >= PQ_N) {
        pthread_mutex_unlock(&g_pq_mu);
        return 0;
    }
    PosOp *o = &g_pq[hd % PQ_N];
    o->kind = kind;
    o->owner = owner;
    o->h = h;
    o->has = pos != NULL;
    if (pos) memcpy(o->pos, pos, 12);
    __atomic_store_n(&g_pq_head, hd + 1, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&g_pq_mu);
    return 1;
}

#ifdef __vita__
/* GERA: the other threads waiting for G.mu (g_lk_wait) and the times one took it (g_lk_seq), so the mixer
 * can hand the lock over between its mix steps (mix_thread): it has the higher priority and would take the lock
 * straight back, leaving a waiter blocked for the whole buffer */
static volatile int g_mix_tid = -1, g_lk_wait;
static volatile uint32_t g_lk_seq;
#ifdef GERA_PROF
/* (profile builds) how long the other threads wait for G.mu: the total, the longest, the waits over 0.5 ms, the locks
 * taken (written while holding G.mu); the mixer's hand-overs and the time they took (snd_prof_lock) */
static uint64_t g_pfl_us, g_pfh_us;
static uint32_t g_pfl_max, g_pfl_long, g_pfl_n, g_pfh_n, g_pfh_to;
/* the mixer's buffers: those whose lock wait + mixing went over the buffer's length, the longest, the mixer's longest
 * lock wait; the output gaps (sceAudioOutOutput returning over 1.5 buffers after the previous one) and the longest */
static volatile uint32_t g_pfm_late, g_pfm_max, g_pfm_wmax, g_pfm_gap, g_pfm_gmax, g_pfm_n;
void snd_prof_mixer(uint32_t *n, uint32_t *late, uint32_t *max_us, uint32_t *wait_max_us, uint32_t *gaps,
                    uint32_t *gap_max_us) {
    *n = g_pfm_n;
    *late = g_pfm_late;
    *max_us = g_pfm_max;
    *wait_max_us = g_pfm_wmax;
    *gaps = g_pfm_gap;
    *gap_max_us = g_pfm_gmax;
    g_pfm_n = g_pfm_late = g_pfm_max = g_pfm_wmax = g_pfm_gap = g_pfm_gmax = 0;
}
#endif
static void lock(void) {
#ifdef GERA_PROF
    if (sceKernelGetThreadId() == g_mix_tid) {
        pthread_mutex_lock(&G.mu);
        mxp_pq_mix = 1;
        pq_apply();
        mxp_pq_mix = 0;
        return;
    }
#else
    if (sceKernelGetThreadId() == g_mix_tid) {
        pthread_mutex_lock(&G.mu);
        pq_apply();
        return;
    }
#endif
#ifdef GERA_PROF
    uint64_t t0 = sceKernelGetProcessTimeWide();
#endif
    __atomic_add_fetch(&g_lk_wait, 1, __ATOMIC_SEQ_CST);
    pthread_mutex_lock(&G.mu);
    __atomic_sub_fetch(&g_lk_wait, 1, __ATOMIC_SEQ_CST);
    __atomic_add_fetch(&g_lk_seq, 1, __ATOMIC_SEQ_CST);
    pq_apply();
#ifdef GERA_PROF
    uint32_t w = (uint32_t)(sceKernelGetProcessTimeWide() - t0);
    g_pfl_us += w;
    if (w > g_pfl_max) g_pfl_max = w;
    if (w > 500) g_pfl_long++;
    g_pfl_n++;
#endif
}
#ifdef GERA_PROF
void snd_prof_lock(uint64_t *wait_us, uint32_t *max_us, uint32_t *long_n, uint32_t *n) {
    pthread_mutex_lock(&G.mu);
    *wait_us = g_pfl_us;
    *max_us = g_pfl_max;
    *long_n = g_pfl_long;
    *n = g_pfl_n;
    g_pfl_us = 0;
    g_pfl_max = g_pfl_long = g_pfl_n = 0;
    pthread_mutex_unlock(&G.mu);
}
void snd_prof_handover(uint32_t *n, uint32_t *timeouts, uint64_t *us) {
    *n = g_pfh_n;
    *timeouts = g_pfh_to;
    *us = g_pfh_us;
    g_pfh_n = g_pfh_to = 0;
    g_pfh_us = 0;
}
#endif
#else
static void lock(void) {
    pthread_mutex_lock(&G.mu);
    pq_apply();
}
#endif
#ifdef GERA_PROF
static volatile uint32_t snd_pfc_soft, snd_pfc_hw, snd_pfc_n, snd_pfc_steps;
static volatile float snd_pfc_peak;
void snd_prof_clip(uint32_t *soft, uint32_t *hw, uint32_t *samples, uint32_t *steps, float *peak) {
    *soft = snd_pfc_soft;
    *hw = snd_pfc_hw;
    *samples = snd_pfc_n;
    *steps = snd_pfc_steps;
    *peak = snd_pfc_peak;
    snd_pfc_soft = snd_pfc_hw = snd_pfc_n = snd_pfc_steps = 0;
    snd_pfc_peak = 0.0f;
}
#endif
static void unlock(void) {
    pthread_mutex_unlock(&G.mu);
}

static uint32_t rnd(void) {
    return G.rnd ? G.rnd(G.rctx) : (uint32_t)rand();
}
static int rnd_range(int lo, int hi)
{
    int64_t r = rnd() & 0x7fffffff;
    return (int)(lo + ((r * ((int64_t)hi - lo + 1)) >> 31));
}

static void tables_init(void) {
    snd_xima_init();
    static const int16_t mb[128] = {
        -10000, -4200, -3700, -3300, -3000, -2800, -2615, -2458, -2353, -2260, -2175, -2098, -2027, -1962, -1901, -1843,
        -1790,  -1739, -1691, -1646, -1602, -1561, -1522, -1484, -1448, -1413, -1380, -1347, -1316, -1286, -1257, -1229,
        -1202,  -1175, -1150, -1125, -1100, -1077, -1054, -1031, -1009, -988,  -967,  -947,  -927,  -907,  -888,  -870,
        -851,   -834,  -816,  -799,  -782,  -765,  -749,  -733,  -717,  -702,  -687,  -672,  -657,  -643,  -629,  -615,
        -601,   -588,  -574,  -561,  -548,  -535,  -523,  -510,  -498,  -486,  -474,  -462,  -451,  -439,  -428,  -417,
        -406,   -395,  -384,  -374,  -363,  -353,  -343,  -333,  -323,  -313,  -303,  -293,  -284,  -274,  -265,  -255,
        -246,   -237,  -228,  -219,  -210,  -202,  -193,  -185,  -176,  -168,  -159,  -151,  -143,  -135,  -127,  -119,
        -111,   -103,  -95,   -88,   -80,   -73,   -65,   -58,   -50,   -43,   -36,   -29,   -22,   -14,   -7,    0
    };
    for (int i = 0; i < 128; i++) G.dbtab[i] = i == 0 ? 0.0f : powf(10.0f, (float)mb[i] / 2000.0f);
    /* speakers: 0 at 90 degrees, 1 at 270 (2 speakers); x = t * pi/2 */
    for (int a = 0; a < 256; a++) {
        float f = (float)(a << 8) * 0.0054931640625f, x, s0, s1;
        if (f <= 90.0f)
            x = (f + 90.0f) / 180.0f;
        else if (f >= 270.0f)
            x = (f - 360.0f + 90.0f) / 180.0f;
        else
            x = (270.0f - f) / 180.0f;
        x *= 1.5707963f;
        s0 = sinf(x);
        s1 = cosf(x);
        G.pan[0][a] = (uint8_t)lrintf(s0 * 255.0f);
        G.pan[1][a] = (uint8_t)lrintf(s1 * 255.0f);
    }
}

/* volume (0..1) and azimuth byte -> left / right gains, as SndLib sets the mix bins */
static void gains(float vol, int az, float *l, float *r) {
    float v = vol * 127.0f + 0.5f;
    if (v > 127.0f) v = 127.0f;
    if (v < 0.0f) v = 0.0f;
    int c = (int)v; /* the instance's char volume */
    float m = (float)c + 0.5f;
    /* speaker 0 (90 degrees) is the right channel: azimuths run clockwise from straight ahead */
    int ir = (int)((float)G.pan[0][az & 255] / 255.0f * m), il = (int)((float)G.pan[1][az & 255] / 255.0f * m);
    if (ir > 127) ir = 127;
    if (il > 127) il = 127;
    *l = G.dbtab[il];
    *r = G.dbtab[ir];
}

static float rolloff(const Voice *v, float dist)
{
    float out = v->vol;
    if (dist > 0.0f && v->curve != 0) {
        if (v->dmin <= dist) {
            if (v->dmax < dist)
                out = 0.0f;
            else {
                float span = v->dmax - v->dmin, t = 0.0f;
                if (span != 0.0f) t = 1.0f - (dist - v->dmin) / span;
                switch (v->curve) {
                    case 2: out = (float)(0.3010299956639812 * log2(1.0 - (double)t) * v->vmax * -1.0); break;
                    case 3: out = t * t * v->vmax; break;
                    case 4: out = t * t * t * v->vmax; break;
                    case 5: out = t * t * t * t * v->vmax; break;
                    default: out = v->vmax * t; break;
                }
            }
        }
    }
    if (v->vmax <= out) out = v->vmax;
    return out;
}

static const BusState *bus_of(uint32_t bus) {
    if (bus)
        for (int i = 0; i < G.nbs; i++)
            if (G.bs[i].bus == bus) return &G.bs[i];
    return NULL;
}
static void voice_step(Voice *v) {
    const BusState *b = bus_of(v->bus);
    int pitch = (int)((float)v->pitch * (b ? 1.0f + b->b : 1.0f)); /* pitch x (1 + B), truncated */
    v->step = (double)v->rate * pitch / 4096.0 / OUT_RATE;
}
/* initial: the start (3D volume and pan if positional). Later updates: a
 * positional instance re-reads its distance and azimuth each frame; the pan follows, the volume is the 3D one
 * only with track3d (+8), else the base volume */
static void voice_targets_x(Voice *v, int initial) {
    const BusState *b = bus_of(v->bus);
    float bv = b ? 1.0f + b->a : 1.0f;
    if (v->rate) voice_step(v);
    bv *= G.sfx_vol; /* the SFX master */
    float vol = v->vol * v->user_vol * bv;
    int az = initial ? 0 : v->az;
    if (v->positional && v->fixed) { /* on +0x44 / +0x48 */
        if (initial || v->track3d) vol = rolloff(v, v->fdist) * v->user_vol * bv;
        az = v->faz;
    } else if (v->veh && v->veh_upd && !initial) { /* bit 4: the pan from +0x48 */
        az = v->faz;
    } else if (v->positional && v->has_pos) {
        float d[3] = { v->wp[0] - G.lp[0], v->wp[1] - G.lp[1], v->wp[2] - G.lp[2] };
        float dist = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (initial || v->track3d) vol = rolloff(v, dist) * v->user_vol * bv;
        float x = d[0] * G.lr[0] + d[1] * G.lr[1] + d[2] * G.lr[2];
        float z = d[0] * G.lf[0] + d[1] * G.lf[1] + d[2] * G.lf[2];
        if (x * x + z * z > 0.0001f) {
            float a = atan2f(x, z); /* clockwise from ahead */
            if (a < 0) a += 6.2831853f;
            az = (int)(a * (65536.0f / 6.2831853f)) >> 8;
        }
    }
    v->az = az;
    gains(vol, az, &v->tl, &v->tr);
}

static void voice_targets(Voice *v) {
    voice_targets_x(v, 0);
}

/* ------------------------------------------------------------------ SndLib's voice allocator */
static void voice_free(Voice *v);
/* a record released (each channel of a stopped or ended voice): free, stamped with the tick. (Its
 * voice-group branch, +0x26, only serves plays of several patches: no campaign bank sound has more than one.) */
static void vrec_release(int i) {
    VRec *r = &G.vrec[i];
    r->busy = 0;
    r->kind = VR_FREE;
    r->v = NULL;
    r->t = G.vtick;
}
static int vrec_chosen(const int16_t *idx, int n, int i)
{
    for (int k = 0; k < n; k++)
        if (idx[k] == i) return 1;
    return 0;
}
/* n records of [lo, hi) for one start, else -9 and nothing changes.
 *   1. n times: the free record released longest ago (+0x2c, unsigned <: the first such in index order).
 *   2. for the rest, one at a time: the busy record of the lowest priority below 0x65 that is not above the start's
 *      (is 1: default, never changed, so an equal priority is stolen too), among equals the one
 *      allocated longest ago, then the first in index order.
 *   3. all n found: sorted (bubble sort), and each in turn: a record still in use has its whole voice stopped first
 *      (on its handle: every channel released, the software ones' residual left), then it is
 *      taken (+0x6d 1, +0x2c the tick, +0x2a the priority's low byte).
 * Returns the number taken (n) or -9; `idx` gets them in index order. The caller says who holds them. */
static int vrec_alloc(int n, int prio, int lo, int hi, int16_t *idx) {
    if (n < 1 || n > 8) return -9;
    int got = 0;
    for (int k = 0; k < n; k++) {
        uint32_t bt = 0xffffffffu;
        int b = -1;
        for (int i = lo; i < hi; i++) {
            if (G.vrec[i].busy || vrec_chosen(idx, got, i)) continue;
            if (G.vrec[i].t < bt) {
                bt = G.vrec[i].t;
                b = i;
            }
        }
        if (b >= 0) idx[got++] = (int16_t)b;
    }
    for (int k = got; k < n && got < n; k++) {
        int lim = prio;
        uint32_t bt = 0xffffffffu;
        int b = -1;
        for (int i = lo; i < hi; i++) {
            if (vrec_chosen(idx, got, i)) continue;
            int pr = G.vrec[i].prio;
            if (pr >= 0x65) continue;
            if (pr < lim) {
                lim = pr;
                bt = G.vrec[i].t;
                b = i;
            } else if (pr == lim && G.vrec[i].t < bt) {
                bt = G.vrec[i].t;
                b = i;
            }
        }
        if (b >= 0) idx[got++] = (int16_t)b;
    }
    if (got != n) return -9;
    for (int a = 0; a < n; a++)
        for (int b = a + 1; b < n; b++)
            if (idx[b] < idx[a]) {
                int16_t t = idx[a];
                idx[a] = idx[b];
                idx[b] = t;
            }
    for (int k = 0; k < n; k++) {
        VRec *r = &G.vrec[idx[k]];
        if (r->busy) {
            G.vr_steal++;
            /* (music / movie / streams: 0x65, never here) */
            if (r->kind == VR_VOICE && r->v)
                voice_free((Voice *)r->v);
            else
                vrec_release(idx[k]);
        }
        r->busy = 1;
        r->t = G.vtick;
        r->prio = (uint8_t)prio;
    }
    int hw = 0, sw = 0;
    for (int i = 0; i < NVREC; i++)
        if (G.vrec[i].busy) {
            if (i < NHWV)
                hw++;
            else
                sw++;
        }
    if (hw > G.vr_hw_max) G.vr_hw_max = hw;
    if (sw > G.vr_sw_max) G.vr_sw_max = sw;
    return n;
}
/* a start's records by the header's pools (in turn, range; a failed allocation tries
 * the next pool that fits): one per header channel. Returns 1 hardware / 0 software, -1 refused (nothing taken). */
static int vrec_start(const SndHeader *h, int prio, int kind, void *who, int16_t *idx, int *nidx) {
    int k = 0, n = h->channels;
    uint32_t m;
    *nidx = 0;
    while ((m = snd_pool_next(h, &k)) != 0) {
        int lo, hi;
        if (m & 0x400u) {
            lo = 0;
            hi = NHWV;
        }
        else if (m & 4u) {
            lo = NHWV;
            hi = NVREC;
        } else
            continue; /* (no range: no campaign mask) */
        if (vrec_alloc(n, prio, lo, hi, idx) < 0) continue;
        for (int i = 0; i < n; i++) {
            G.vrec[idx[i]].kind = (uint8_t)kind;
            G.vrec[idx[i]].v = who;
        }
        *nidx = n;
        return lo == 0;
    }
    return -1;
}
static void vrec_drop(int16_t *idx, int *nidx) {
    for (int i = 0; i < *nidx; i++) vrec_release(idx[i]);
    *nidx = 0;
}
/* a bank sound's SndLib start (at its header's priority, tag 0x06 read
 * as a signed byte: -> +0xc, movsx); a refused start leaves the instance done */
static void voice_sndlib_start(Voice *v) {
    int pool = vrec_start(&v->vh, (int8_t)v->vh.priority, VR_VOICE, v, v->rec, &v->nrec);
    if (pool < 0) {
        v->dead = 1;
        G.vr_fail++;
        return;
    }
    v->hw = pool;
}

static Voice *voice_new(void) {
    for (int i = 0; i < MAXV; i++)
        if (!G.v[i].alive) {
            Voice *v = &G.v[i];
            memset(v, 0, sizeof *v);
            v->alive = 1;
            v->handle = ++G.next_handle;
            v->user_vol = 1.0f;
            v->chan = -1;
            if (!v->handle) v->handle = ++G.next_handle;
            return v;
        }
    return NULL;
}

static void voice_free(Voice *v) {
    /* a software voice leaves its last frame x its current gains in the residual */
    if (v->alive && !v->hw) {
        snd_declick_add(&G.res[0], v->gl, v->last_l);
        snd_declick_add(&G.res[1], v->gr, v->last_r);
    }
    vrec_drop(v->rec, &v->nrec); /* each channel's record */
    if (v->st) snd_feed_close(v->st);
    free(v->own);
    free(v->rd);
    v->st = NULL;
    v->own = NULL;
    v->rd = NULL;
    v->pcm = NULL;
    v->alive = 0;
}

/* decodes the next chunk of a RAM voice into its buffer: one ADPCM block (64 frames), one MicroTalk frame (432) or 16
 * EA-XA frames of 28; at most up to the header's count. Returns 0 when nothing more can be decoded. */
static int ram_chunk(int16_t *dst, RamDec *r, uint32_t *n) {
    if (r->dry || *n >= r->total) {
        r->dry = 1;
        return 0;
    }
    uint32_t got = 0, want = r->total - *n;
    if (r->codec == SND_CODEC_XBOXADPCM && r->ch == (r->bs.data1 ? 2 : 1)) {
        /* mono, or planar stereo (tag 0x89, a mono block of each channel): every bank sound of this codec */
        if (r->xoff + 36 > r->bs.data_len || (r->bs.data1 && r->xoff + 36 > r->bs.data1_len)) {
            r->dry = 1;
            return 0;
        }
        /* (the last block: cut to the count) */
        int16_t last[64 * 2], *d = want >= 64 ? dst + (size_t)*n * r->ch : last;
        snd_xima_block_s16(r->bs.data + r->xoff, d, r->ch);
        if (r->bs.data1) snd_xima_block_s16(r->bs.data1 + r->xoff, d + 1, r->ch);
        r->xoff += 36;
        if (want < 64) memcpy(dst + (size_t)*n * r->ch, last, (size_t)want * r->ch * sizeof(int16_t));
        *n += want < 64 ? want : 64;
        return 1;
    }
    float tmp[448 * 2];
    switch (r->codec) {
        case SND_CODEC_XBOXADPCM: { /* blocks while a whole one is left (snd_xima_decode) */
            if (r->bs.data1) {      /* planar stereo (tag 0x89): a mono block of each channel */
                if (r->xoff + 36 > r->bs.data_len || r->xoff + 36 > r->bs.data1_len) break;
                float t1[64];
                uint32_t g0 = (uint32_t)snd_xima_decode(r->bs.data + r->xoff, 36, 1, t1, 64);
                for (uint32_t i = 0; i < g0; i++) tmp[2 * i] = t1[i];
                uint32_t g1 = (uint32_t)snd_xima_decode(r->bs.data1 + r->xoff, 36, 1, t1, 64);
                for (uint32_t i = 0; i < g1; i++) tmp[2 * i + 1] = t1[i];
                got = g0 < g1 ? g0 : g1;
                r->xoff += 36;
                break;
            }
            size_t blk = 36u * (size_t)r->ch;
            if (r->ch > 2 || r->xoff + blk > r->bs.data_len) break;
            got = (uint32_t)snd_xima_decode(r->bs.data + r->xoff, blk, r->ch, tmp, 64);
            r->xoff += blk;
            break;
        }
        case SND_CODEC_MT10:
        case SND_CODEC_MT5:
            if (r->ch == 1) got = (uint32_t)snd_mt_decode(&r->mt, tmp, (int)(want < 432 ? want : 432));
            break;
        case SND_CODEC_EAXA:
            if (r->ch == 1) got = (uint32_t)snd_xa_decode(&r->xa, &r->xp, r->bs.data + r->bs.data_len, tmp, 16 * 28);
            break;
        case SND_CODEC_S16: {
            uint32_t k = want < 448 ? want : 448;
            for (uint32_t i = 0; i < k * (uint32_t)r->ch; i++) {
                size_t b = 2 * ((size_t)*n * r->ch + i);
                tmp[i] = b + 1 < r->bs.data_len ? (float)(int16_t)(r->bs.data[b] | r->bs.data[b + 1] << 8) : 0.0f;
            }
            got = k; /* (the whole-sound decode counts every sample) */
            break;
        }
        default: break;
    }
    if (!got) {
        r->dry = 1;
        return 0;
    }
    if (got > want) got = want;
    for (uint32_t i = 0; i < got * (uint32_t)r->ch; i++) dst[(size_t)*n * r->ch + i] = snd_f2s(tmp[i]);
    *n += got;
    return 1;
}
/* the voice's frames up to `want` (or all there are); once complete its frame count is final and the decoder goes */
static void ram_need(Voice *v, uint32_t want) {
    RamDec *r = v->rd;
    if (!r) return;
    while (v->dec_n < want && ram_chunk(v->own, r, &v->dec_n)) {
    }
    if (r->dry || v->dec_n >= r->total) {
        v->frames = v->dec_n;
        free(r);
        v->rd = NULL;
    }
}

/* ------------------------------------------------------------------ Str.ast */
static SndFeed *ast_open(int index) {
    if (!G.ast || !G.ast_hdr) return NULL;
    const uint8_t *d = G.ast_hdr;
    size_t n = G.ast_hdr_len;
    uint32_t cnt = (uint32_t)d[8] << 24 | d[9] << 16 | d[10] << 8 | d[11];
    size_t o = 16;
    for (uint32_t i = 0; i < cnt && o + 8 < n; i++) {
        uint32_t off = (uint32_t)d[o] << 24 | d[o + 1] << 16 | d[o + 2] << 8 | d[o + 3];
        uint32_t sz = (uint32_t)d[o + 4] << 24 | d[o + 5] << 16 | d[o + 6] << 8 | d[o + 7];
        size_t l = strnlen((const char *)d + o + 8, n - o - 8);
        /* opened by the feeder */
        if ((int)i == index) return sz ? snd_feed_new(G.ast, (long)off, (long)sz, 0) : NULL;
        o += 8 + l + 1;
    }
    return NULL;
}

/* ------------------------------------------------------------------ alias playback */
/* the bank of a RAM sound. Mask bit k-1 = slot k (L1.abk .., 31 Scr.abk, 32 the streams), taken in
 * slot order; each flagged slot that is not loaded before the loaded one counts in `variant` (+0xac) */
static Bank *pick_bank(int banks, int *variant) {
    *variant = 0;
    for (int k = 1; k < 33; k++) {
        if (!((uint32_t)banks & (1u << (k - 1)))) continue;
        Bank *b = k == 31 ? &G.scr : (G.lvl.d && G.lvl.id == k) ? &G.lvl : NULL;
        if (b && b->d) return b;
        (*variant)++;
    }
    return NULL;
}
static int count_voices(int stream) {
    int n = 0;
    for (int i = 0; i < MAXV; i++)
        if (G.v[i].alive && (G.v[i].st != NULL) == stream) n++;
    return n;
}
static int count_streams(int amb) {
    int n = 0;
    for (int i = 0; i < MAXV; i++)
        if (G.v[i].alive && G.v[i].st && G.v[i].amb == amb) n++;
    return n;
}
/* draws for one chosen record: the volume (vol min .. max / 100) and the pitch (4.12) */
static void setup_pick(SndPick *p, int rec) {
    const Ubr *u = &G.ubr;
    const uint8_t *r = ubr_rec(u, rec);
    p->rec = rec;
    int vmin = ubr_get(u, r, FHASH[F_VMIN], 100), vmax = ubr_get(u, r, FHASH[F_VMAX], 100);
    p->vol = (float)rnd_range(vmin, vmax) * 0.01f;
    int pmin = ubr_get(u, r, FHASH[F_PMIN], 0x1000), pmax = ubr_get(u, r, FHASH[F_PMAX], 0x1000);
    p->pitch = pmin;
    if (pmax != -1 && pmin != -1) p->pitch = rnd_range(pmin, pmax);
    if (p->pitch <= 0) p->pitch = 0x1000;
}
/* GERA: one record's instance made and started under a single take of G.mu (it took the lock twice: the voice, then
 * its start; snd_i_start a third time for a handle or a subtitle). The mixer holds G.mu for each whole mix step, so
 * every take could wait up to a step. The record's fields are read before the lock (the table never changes); the
 * voice is filled, aimed and started in the one locked section, so the mixer never sees it half set up, and it starts
 * at the step boundary where the first take used to land. handle: the play's first instance (0: this is the first);
 * sub: the subtitle of the play's first instance (*sub_now = 1: it started at once) */
static Voice *start_record(const SndPick *p, const float *pos, const void *owner, uint32_t handle, uint32_t sub,
                           int *sub_now) {
    const Ubr *u = &G.ubr;
    const uint8_t *r = ubr_rec(u, p->rec);
    int banks = ubr_get(u, r, FHASH[F_BANKS], 0), index = ubr_get(u, r, FHASH[F_INDEX], 0);
    int curve = ubr_get(u, r, FHASH[F_CURVE], 1), dmin = ubr_get(u, r, FHASH[F_DMIN], 0),
        dmax = ubr_get(u, r, FHASH[F_DMAX], 0), positional = ubr_get(u, r, FHASH[F_POS], 0) != 0,
        bus = ubr_get(u, r, FHASH[F_BUS], 0), track3d = ubr_get(u, r, 0x9f89304e, 0) != 0,
        owner_stop = ubr_get(u, r, 0x016db2d0, 0) != 0, d0 = ubr_get(u, r, 0x4045bdb6, -1),
        d1 = ubr_get(u, r, 0x7c4882ef, -1);
    Voice *v = NULL;
    if (banks < 0) { /* bit 31: streamed from Str.ast (entry = index) */
        int chan = ubr_get(u, r, FHASH[F_LIMIT], -1), amb = G.amb_on;
        SndFeed *st = ast_open(index);
        if (!st) return NULL;
        lock();
        /* One of the MAXSTREAM slots is the ambient track's (GERA's adaptation of the base engine: its ambience takes
         * a stream slot at priority 0 and protects it, so no
         * other stream can take it): the other streams share the rest, never replace the ambience, and the
         * ambience's start replaces none of theirs. (The original has 2 slots, not 10.) */
        if (chan >= 0 && !amb)
            for (int i = 0; i < MAXV; i++)
                if (G.v[i].alive && G.v[i].st && !G.v[i].amb && G.v[i].chan == chan) voice_free(&G.v[i]);
        v = (amb ? count_streams(1) < 1 : count_streams(0) < MAXSTREAM - 1) ? voice_new() : NULL;
        if (!v) {
            unlock();
            snd_feed_close(st);
            return NULL;
        }
        v->st = st;
        v->chan = chan;
        v->hw = 0;
        v->amb = amb;
        /* known once the feeder has opened it (mix) */
        v->ch = 0;
        v->rate = 0;
    } else {
        int variant;
        Bank *b = pick_bank(banks, &variant);
        if (!b) return NULL;
        int nvar = ubr_get(u, r, 0x55c19453, 1); /* +0x98: the number of banks holding the sound */
        if (nvar > 1) {                          /* their indices: a u16 table after the records */
            size_t t = u->base + (size_t)u->nr * u->rs + 2 * (size_t)(index + variant);
            if (t + 2 > u->n) return NULL;
            index = u->d[t] | u->d[t + 1] << 8;
        }
        /* the sound's header: a decoder and a buffer; its first chunk decoded here (an empty or undecodable
         * sound plays nothing, as before) */
        RamDec *r = calloc(1, sizeof *r);
        if (!r) return NULL;
        if (snd_bank_sound(b->d, b->n, index, &r->bs) < 0) {
            free(r);
            return NULL;
        }
        const SndHeader *h = &r->bs.h;
        r->codec = h->codec;
        r->ch = h->channels;
        r->total = h->samples;
        r->xp = r->bs.data;
        if (r->codec == SND_CODEC_MT10 || r->codec == SND_CODEC_MT5)
            snd_mt_start(&r->mt, r->bs.data, r->bs.data + r->bs.data_len, 1);
        uint32_t cap = r->total + 1; /* (a loop end past the data reads silence) */
        if (h->loop_end >= 0 && (uint32_t)h->loop_end + 2 > cap) cap = (uint32_t)h->loop_end + 2;
        int16_t *own = r->ch > 0 && r->ch <= 2 ? calloc((size_t)cap * r->ch, sizeof(int16_t)) : NULL;
        uint32_t n0 = 0;
        if (!own || !ram_chunk(own, r, &n0)) {
            free(own);
            free(r);
            return NULL;
        }
        lock();
        v = count_voices(0) < MAXRAM ? voice_new() : NULL;
        if (!v) {
            unlock();
            free(own);
            free(r);
            return NULL;
        }
        v->own = own;
        v->pcm = own;
        v->rd = r;
        v->dec_n = n0;
        v->frames = r->total;
        v->hw = 0;
        v->vh = *h;
        v->ch = h->channels;
        v->rate = h->rate;
        v->bankid = b->id;
        v->loop_start = h->loop_start;
        v->loop_end = h->loop_end;
        if (r->dry || n0 >= r->total) {
            v->frames = n0;
            free(r);
            v->rd = NULL;
        }
    }
    /* (still holding G.mu; the draws were made at the choice) */
    v->vol = v->vmax = p->vol;
    v->pitch = p->pitch;
    v->curve = curve;
    v->dmin = (float)dmin;
    v->dmax = (float)dmax;
    v->positional = positional;
    v->bus = (uint32_t)bus;
    v->track3d = track3d;
    v->owner = owner;
    v->owner_stop = owner_stop;
    v->delay = d0 != -1 && d1 != -1 ? (float)d1 : 0; /* the second field, once both are set */
    if (pos) {
        memcpy(v->wp, pos, 12);
        v->has_pos = 1;
    }
    if (G.fix_on) {
        v->fixed = 1;
        v->fdist = G.fix_dist;
        v->faz = G.fix_az;
        v->veh = G.fix_veh;
    }
    voice_targets_x(v, 1);
    v->gl = v->tl;
    v->gr = v->tr;
    /* SndLib's start comes with the instance's (the frame update, once its delay has run out): a
     * bank sound takes its voice records now or at its delayed start (snd_update); a stream once its header is in
     * (mix). A refused start leaves the instance done (v->dead): it still counts, its handle is valid until the next
     * update, and its start callback (the subtitle) has fired. */
    v->started = v->delay <= 0;
    if (v->started && !v->st) voice_sndlib_start(v);
    if (handle) /* every instance of a play carries the first one's handle */
        v->handle = handle;
    else if (sub) {
        if (v->started)
            *sub_now = 1;
        else
            v->sub_alias = sub;
    }
    unlock();
    return v;
}

int snd_has_alias(uint32_t alias) {
    return G.ubr.d && ubr_first(&G.ubr, alias) >= 0;
}
/* then each chosen record's +9 (the record field 0x016db2d0, a looping sound): the
 * ImpactComponent's check before it plays an alias. The choice draws as a play's does. */
int snd_alias_loops(uint32_t alias) {
    SndPick p[32];
    int n = snd_i_choose(alias, p, 32);
    for (int i = 0; i < n; i++)
        if (ubr_get(&G.ubr, ubr_rec(&G.ubr, p[i].rec), 0x016db2d0, 0) != 0) return 1;
    return 0;
}
/* the alias's records (one chance roll per alias; one record per variation group by weight; a
 * record whose bank is not loaded is skipped), each set up (its volume and pitch drawn): no instance is
 * started here */
int snd_i_choose(uint32_t alias, SndPick *out, int max) {
    if (!G.ubr.d || !alias) return 0;
    const Ubr *u = &G.ubr;
    int i = ubr_first(u, alias), n = 0;
    if (i < 0) return 0;
    const uint8_t *r0 = ubr_rec(u, i);
    int chance = ubr_get(u, r0, FHASH[F_CHANCE], 100);
    if (chance < 1) chance = 100;
    if (chance < rnd_range(0, 100)) return 0; /* rolled once per alias */
    while (i < u->nr && ubr_key(u, i) == alias) {
        int group = ubr_get(u, ubr_rec(u, i), FHASH[F_GROUP], 0);
        int pick = i, j = i;
        if (group >= 1) { /* consecutive records of the group: weighted choice */
            int w[128], idx[128], m = 0;
            while (j < u->nr && ubr_key(u, j) == alias && ubr_get(u, ubr_rec(u, j), FHASH[F_GROUP], 0) == group) {
                const uint8_t *r = ubr_rec(u, j);
                int banks = ubr_get(u, r, FHASH[F_BANKS], 0);
                int vv, avail = banks < 0 || pick_bank(banks, &vv) != NULL;
                if (avail && m < 128) {
                    w[m] = ubr_get(u, r, FHASH[F_WEIGHT], 0);
                    idx[m] = j;
                    m++;
                }
                j++;
            }
            if (!m) {
                i = j;
                continue;
            }
            int k = 0;
            if (m >= 2) {
                int sum = 0;
                for (int q = 0; q < m; q++) sum += w[q];
                int rr = sum > 0 ? rnd_range(0, sum) : 0, lo = 0, cum = w[0];
                for (k = 1; k < m; k++) {
                    if (lo <= rr && rr <= cum) break;
                    lo = cum;
                    cum += w[k];
                }
                k--;
            }
            pick = idx[k];
        } else {
            j = i + 1;
            const uint8_t *r = ubr_rec(u, i);
            int banks = ubr_get(u, r, FHASH[F_BANKS], 0), vv;
            if (!(banks < 0 || pick_bank(banks, &vv) != NULL)) {
                i = j;
                continue;
            } /* -1, skipped */
        }
        if (n < max) setup_pick(&out[n++], pick);
        i = j;
    }
    return n;
}
static void sub_post(uint32_t alias);
/* the chosen records started; one play is one instance: every voice of the alias carries the first one's
 * handle, and stopping the handle stops them all (stops each playing instance whose +0x4c is the handle; e.g.
 * WpnFire_PC_P90_LP has two records in two groups: two looping layers) */
uint32_t snd_i_start(const SndPick *p, int n, const float *pos, const void *owner, uint32_t sub) {
    uint32_t first = 0;
    int now = 0;
    for (int k = 0; k < n; k++) {
        /* (the first instance's handle, and its subtitle: set in start_record's locked section) */
        Voice *v = start_record(&p[k], pos, owner, first, first ? 0 : sub, &now);
        if (v && !first) first = v->handle;
    }
    if (now) sub_post(sub);
    return first;
}
uint32_t snd_play(uint32_t alias, const float *pos) {
    SndPick p[32];
    int n = snd_i_choose(alias, p, 32);
    return snd_i_start(p, n, pos, NULL, 0);
}
uint32_t snd_play_owned(uint32_t alias, const float *pos, const void *owner, int subtitle) {
    SndPick p[32];
    int n = snd_i_choose(alias, p, 32);
    return snd_i_start(p, n, pos, owner, subtitle ? alias : 0);
}
/* playback (the movement sounds): on each alias in turn until one chooses records (a missing
 * alias, a failed chance roll or no loaded bank tries the next); then each chosen record: its
 * volume and maximum (+0x14 / +0x18) x vol (x87, stored as a float) unless vol is 1, its pitch
 * (+0x10) = (short)(int)(pitch x (float)pitch) (in single, truncated) unless pitch is 1; then at pos
 * (the owner +0x40 from the request's +4: none = 2D, at the listener, with distance +0x44 and azimuth +0x48 0) */
uint32_t snd_play_scaled(const uint32_t *alias, int na, const float *pos, float vol, float pitch) {
    SndPick p[32];
    int n = 0;
    for (int k = 0; k < na && !n; k++) n = snd_i_choose(alias[k], p, 32);
    if (!n) return 0;
    for (int k = 0; k < n; k++) {
        if (vol != 1.0f) p[k].vol = (float)((double)p[k].vol * (double)vol);
        if (pitch != 1.0f) p[k].pitch = (int16_t)(int)(pitch * (float)p[k].pitch);
    }
    return snd_i_start(p, n, pos, NULL, 0);
}
/* with a request whose distance / azimuth are set and no emitter: the first alias with chosen
 * records; each record; then. The pan is the azimuth's high
 * byte, as for the tracked instances. */
uint32_t snd_play_fixed(const uint32_t *alias, int na, float dist, int az16) {
    SndPick p[32];
    int n = 0;
    for (int k = 0; k < na && !n; k++) n = snd_i_choose(alias[k], p, 32);
    if (!n) return 0;
    G.fix_on = 1;
    G.fix_dist = dist;
    G.fix_az = (az16 & 0xffff) >> 8;
    uint32_t h = snd_i_start(p, n, NULL, NULL, 0);
    G.fix_on = 0;
    return h;
}
/* on a record's bank mask (+0x80): Scr.abk -> 0x40000000, a stream -> 0x80000000, else the mask's bit of the
 * first loaded level bank (slots 1..29; 30 when none is loaded) */
void snd_i_pick_key(const SndPick *p, int *idx, uint32_t *mask) {
    const Ubr *u = &G.ubr;
    const uint8_t *r = ubr_rec(u, p->rec);
    *idx = (int16_t)ubr_get(u, r, FHASH[F_INDEX], 0); /* +0x7c (a short) */
    uint32_t m = (uint32_t)ubr_get(u, r, FHASH[F_BANKS], 0);
    if (m & 0x40000000u)
        m = 0x40000000u;
    else if (m & 0x80000000u)
        m = 0x80000000u;
    else {
        int k = G.lvl.d && G.lvl.id >= 1 && G.lvl.id < 30 ? G.lvl.id : 30;
        m &= 1u << (k - 1);
    }
    *mask = m;
}
/* +0x50 */
int snd_i_pick_chan(const SndPick *p) {
    return ubr_get(&G.ubr, ubr_rec(&G.ubr, p->rec), FHASH[F_LIMIT], -1);
}
uint32_t snd_i_rand(void) {
    return rnd();
}
int snd_i_paused(void) {
    return G.paused;
}

static Voice *find(uint32_t h) {
    if (!h) return NULL;
    for (int i = 0; i < MAXV; i++)
        if (G.v[i].alive && G.v[i].handle == h) return &G.v[i];
    return NULL;
}
/* every voice of handle h's instance */
#define FOR_HANDLE(h, v)                                                                                               \
    for (Voice *v = G.v; v < G.v + MAXV; v++)                                                                          \
        if ((h) && v->alive && v->handle == (h))
/* snd_vehicle.c's SndLib side (snd_vehicle.h): the choice, the start with the instance fields set (
 * pitch, volume and maximum, azimuth, distance; no owner: the pan and the 3D
 * volume take them), their updates on every instance of the handle, the stop */
int snd_vehi_choose(uint32_t alias, SndVehPick *out, int max) {
    SndPick p[32];
    if (max > 32) max = 32;
    int n = snd_i_choose(alias, p, max);
    for (int i = 0; i < n; i++) {
        out[i].rec = p[i].rec;
        out[i].vol = p[i].vol;
        out[i].pitch = p[i].pitch;
    }
    return n;
}
uint32_t snd_vehi_start(const SndVehPick *pk, int n, int setpv, int pitch, float vol, int az, float dist) {
    SndPick p[32];
    if (n > 32) n = 32;
    for (int i = 0; i < n; i++) {
        p[i].rec = pk[i].rec;
        p[i].vol = setpv ? vol : pk[i].vol;
        p[i].pitch = setpv ? (int16_t)pitch : pk[i].pitch; /* (+0x10 is a short) */
    }
    G.fix_on = 1;
    G.fix_dist = dist;
    G.fix_az = (az & 0xffff) >> 8;
    G.fix_veh = 1;
    uint32_t h = snd_i_start(p, n, NULL, NULL, 0);
    G.fix_on = 0;
    G.fix_veh = 0;
    return h;
}
void snd_vehi_set(uint32_t h, int setpv, int pitch, float vol, int az, float dist) {
    lock();
    FOR_HANDLE(h, v) {
        if (setpv) {
            v->pitch = (int16_t)pitch;
            v->vol = v->vmax = vol;
        }
        v->fdist = dist;
        v->faz = (az & 0xffff) >> 8;
        v->veh_upd = 1;
        if (v->started) voice_targets(v);
    }
    unlock();
}
void snd_vehi_stop(uint32_t h) {
    snd_stop(h);
}
int snd_vehi_playing(uint32_t h) {
    return snd_playing(h);
}

static void stop_apply(uint32_t h) { /* (holding G.mu: snd_stop, or a queued snd_stop_queued) */
    FOR_HANDLE(h, v) voice_free(v);
}
void snd_stop(uint32_t h) {
    lock();
    stop_apply(h);
    unlock();
}
/* GERA: snd_stop through the position queue (g_pq): the stop lands where the waiting snd_stop did, at the next take of
 * G.mu (the mixer's next step or any later locked call, a play's start included), before anything that lock does */
void snd_stop_queued(uint32_t h) {
    if (!h) return;
    if (!pq_push(PQ_STOP, NULL, h, NULL)) snd_stop(h);
}
int snd_playing(uint32_t h) {
    lock();
    int r = find(h) != NULL;
    unlock();
    return r;
}
float snd_peak(uint32_t h) {
    lock();
    float p = 0;
    FOR_HANDLE(h, v) {
        if (v->peak > p) p = v->peak;
        v->peak = 0;
    }
    unlock();
    return p;
}
void snd_set_pos(uint32_t h, const float *pos) {
    if (!h) return;                               /* (FOR_HANDLE matches nothing for 0) */
    if (pq_push(PQ_HANDLE, NULL, h, pos)) return; /* (applied at the next lock: g_pq) */
    lock();
    pos_handle_apply(h, pos);
    unlock();
}
/* the owner's position each step (SndLib's tracker follows +0x40's object) */
void snd_owner_pos(const void *owner, const float pos[3]) {
    if (!owner) return;
    if (pq_push(PQ_OWNER, owner, 0, pos)) return; /* (applied at the next lock: g_pq) */
    lock();
    pos_owner_apply(owner, pos);
    unlock();
}
/* the owner destroyed: an instance with 016db2d0 stops, the others stay where it was */
void snd_owner_gone(const void *owner) {
    if (!owner) return;
    lock();
    for (Voice *v = G.v; v < G.v + MAXV; v++)
        if (v->alive && v->owner == owner) {
            if (v->owner_stop)
                voice_free(v);
            else
                v->owner = NULL;
        }
    unlock();
}
void snd_i_lip_on(uint32_t h) {
    lock();
    FOR_HANDLE(h, v) {
        v->lip = 1;
        v->lip_sum = v->lip_n = 0;
    }
    unlock();
}
/* GERA: read without G.mu (it waited for the mixer's step, see g_pq). lip_feed (the mixer, under G.mu)
 * publishes lip_w as a seqlock: lip_seq odd while it writes, even again after. A read takes lip_w between two equal
 * even lip_seq loads of a voice whose handle is h before and after (handles are never reused: next_handle), and it is
 * new when that version isn't the one last read (lip_seen, written only here). As under the lock: the latest value,
 * each version handed over once, none lost (a version published during the read is still new for the next read). Under
 * the lock the read saw the voices at a step boundary; now it can see a value published within a step, at most one
 * step sooner. */
int snd_lip(uint32_t h, float *w) {
    int r = 0;
    if (!h) return 0;
    for (Voice *v = G.v; v < G.v + MAXV; v++) {
        if (__atomic_load_n(&v->handle, __ATOMIC_ACQUIRE) != h || !__atomic_load_n(&v->alive, __ATOMIC_ACQUIRE))
            continue;
        for (int tries = 0; tries < 64; tries++) {
            uint32_t s1 = __atomic_load_n(&v->lip_seq, __ATOMIC_ACQUIRE);
            if (s1 & 1) continue; /* (being written: a few stores) */
            float x = v->lip_w;
            __atomic_thread_fence(__ATOMIC_ACQUIRE);
            if (__atomic_load_n(&v->lip_seq, __ATOMIC_RELAXED) != s1) continue;
            if (__atomic_load_n(&v->handle, __ATOMIC_ACQUIRE) != h || !__atomic_load_n(&v->alive, __ATOMIC_ACQUIRE))
                break;
            if (s1 != v->lip_seen) {
                v->lip_seen = s1;
                *w = x;
                r = 1;
            }
            break;
        }
    }
    return r;
}
/* on a decoded block: channel 0 (another channel: "LIPSYNC: Ignoring channel"); the accumulators are the
 * character's (+0xe54 sum, +0xe58 count, floats) */
static void lip_feed(Voice *v, const float *b, int n) {
    v->lip_n += (float)n;
    for (int k = 0; k < n; k++) v->lip_sum += fabsf(b[(size_t)k * v->ch]);
    if ((float)2940 <= v->lip_n) {                                         /* (as a float) */
        float m = v->lip_sum / v->lip_n, w = 1.5f * 3.0517578125e-05f * m; /* x x mean */
        if (w < 0.0f) w = 0.0f;
        if (w > 1.0f) w = 1.0f;                                          /* clamped to [0, 1], into +0xec8 */
        __atomic_store_n(&v->lip_seq, v->lip_seq + 1, __ATOMIC_RELAXED); /* (a seqlock: snd_lip reads without G.mu) */
        __atomic_thread_fence(__ATOMIC_RELEASE);
        v->lip_w = w;
        __atomic_store_n(&v->lip_seq, v->lip_seq + 1, __ATOMIC_RELEASE);
        v->lip_sum = v->lip_n = 0;
    }
}
/* the subtitle of a script sound event (on flag 1: with the instance's alias +0x6c) */
static SndSubFn g_sub_fn;
void snd_set_subtitle_hook(SndSubFn fn) {
    g_sub_fn = fn;
}
static void sub_post(uint32_t alias) {
    if (g_sub_fn && alias) g_sub_fn(alias);
}

/* every bus the mix lists fades from its current offsets to the mix's */
static void mix_apply(uint32_t mix) {
    const Ubr *u = &G.bus;
    for (int i = 0; i < u->nr; i++) {
        const uint8_t *r = ubr_rec(u, i);
        if ((uint32_t)ubr_get(u, r, 0x59d90ecb, 0) != mix) continue;
        uint32_t bus = (uint32_t)ubr_get(u, r, 0xce7edcd6, 0);
        BusState *b = (BusState *)bus_of(bus);
        if (!b) {
            if (G.nbs >= MAXBUS) continue;
            b = &G.bs[G.nbs++];
            memset(b, 0, sizeof *b);
            b->bus = bus;
        }
        b->fade = (float)(uint16_t)ubr_get(u, r, 0x5e598a12, 0);
        b->ta = (float)(int16_t)ubr_get(u, r, 0xbce86dad, 0) * 0.01f;
        b->tb = (float)(int16_t)ubr_get(u, r, 0xcac9a5a6, 0) * 0.01f;
        b->t = 0;
        b->fading = 1;
        if (b->fade > 0) {
            b->ra = ((b->ta + 1) - (b->a + 1)) / b->fade;
            b->rb = ((b->tb + 1) - (b->b + 1)) / b->fade;
        } else {
            b->a = b->ta;
            b->b = b->tb;
            b->fading = 0;
        }
    }
}
/* mix `mix` in slot 0..3 (Defult_Mix clears the slot); the lowest set slot is applied */
static void mix_set_locked(uint32_t mix, int slot) {
    if (slot < 0) slot = 0;
    if (slot > 3) slot = 3;
    G.mix_slot[slot] = mix == MIX_DEFAULT ? 0 : mix;
    if (!G.bus.d) return;
    uint32_t m = MIX_DEFAULT;
    for (int i = 0; i < 4; i++)
        if (G.mix_slot[i]) {
            m = G.mix_slot[i];
            break;
        }
    if (m != G.mix_cur) {
        G.mix_cur = m;
        mix_apply(m);
    }
}
void snd_mix_set(uint32_t mix, int slot) {
    lock();
    mix_set_locked(mix, slot);
    unlock();
}
void snd_mix_clear(uint32_t mix, int slot) /* only if the slot holds that mix */
{
    lock();
    if (slot < 0) slot = 0;
    if (slot > 3) slot = 3;
    if (mix == G.mix_slot[slot]) mix_set_locked(MIX_DEFAULT, slot);
    unlock();
}
static void mix_reset(void) /* all slots clear, Defult_Mix */
{
    memset(G.mix_slot, 0, sizeof G.mix_slot);
    G.mix_cur = 0;
    G.nbs = 0;
    if (G.bus.d) {
        G.mix_cur = MIX_DEFAULT;
        mix_apply(MIX_DEFAULT);
    }
}

static void music_step(float step);
/* PathFinder's time = the 100 Hz timer's ticks / (100) x 1000.0, truncated (x87,
 * truncated): mostly ticks x 10, but 201 ticks give 2009 ms */
static uint32_t music_now(void) {
    return (uint32_t)(int32_t)((double)G.music_ticks / 100.0 * 1000.0);
}
/* the game's timer tasks (run first in every in-game step): PathFinder's ' ' tick when its due tick
 * has come (due <= now), then due = now + 5 */
static void timer_tasks(void) {
    lock();
    if (G.music && G.music_timer && G.music_due <= G.music_ticks) {
        snd_path_tick_main(G.music, music_now());
        G.music_due = G.music_ticks + 5;
    }
    unlock();
}
/* the game step's sound parts in the original's order: SndLib's frame (in the state handler after the
 * world step), then timer tasks (PathFinder's ' ' tick) and the music step */
static void ab_poll(void); /* (the level bank's async load, below) */
void snd_update(const float pos[3], const float fwd[3], const float right[3], float dt) {
    float step = dt * 59.94f; /* the game's frame step in v-blanks */
    uint32_t subs[8];
    int nsub = 0;
    ab_poll(); /* the level bank's load */
    lock();
    memcpy(G.lp, pos, 12);
    memcpy(G.lf, fwd, 12);
    memcpy(G.lr, right, 12);
    for (int i = 0; i < G.nbs; i++) {
        BusState *b = &G.bs[i];
        if (!b->fading) continue;
        b->a += b->ra * step;
        b->b += b->rb * step;
        b->t += step;
        if (b->fade <= b->t) {
            b->fading = 0;
            b->t = b->fade;
            b->a = b->ta;
            b->b = b->tb;
        }
    }
    for (int i = 0; i < MAXV; i++) {
        Voice *v = &G.v[i];
        if (!v->alive) continue;
        if (v->dead) {
            voice_free(v);
            continue;
        } /* a refused SndLib start: the done instance goes */
        if (!v->started) { /* the start delay counts down by the frame step */
            v->delay -= step;
            if (v->delay > 0) continue;
            voice_targets_x(v, 1);
            v->gl = v->tl;
            v->gr = v->tr;
            v->started = 1;
            if (!v->st) voice_sndlib_start(v); /* (its start callback has fired: the subtitle below) */
            if (v->sub_alias && nsub < 8) subs[nsub++] = v->sub_alias;
            v->sub_alias = 0;
            continue;
        }
        voice_targets(v);
    }
    unlock();
    for (int i = 0; i < nsub; i++) sub_post(subs[i]);
    snd_speech_step(step);
    timer_tasks();
    music_step(step);
}

/* ------------------------------------------------------------------ ambient track */
static uint32_t g_amb_handle;
static void amb_restart(void) {
    if (g_amb_handle) snd_stop(g_amb_handle); /* (frees the reserved slot first) */
    G.amb_on = 1;
    g_amb_handle = G.amb ? snd_play(G.amb, G.amb_pos_on ? G.amb_pos : NULL) : 0;
    G.amb_on = 0;
    lock();
    FOR_HANDLE(g_amb_handle, v) {
        v->sloop = 1;
        snd_feed_set_loop(v->st, 1);
        v->user_vol = G.amb_vol;
        if (!G.amb_pos_on) v->positional = 0;
        voice_targets_x(v, 1);
        v->gl = v->tl;
        v->gr = v->tr;
    }
    unlock();
}
void snd_amb_track(uint32_t alias) {
    if (alias != G.amb || !g_amb_handle) {
        G.amb = alias;
        amb_restart();
    }
}
void snd_amb_volume(float vv) {
    G.amb_vol = vv < 0 ? 0 : vv > 1 ? 1 : vv;
    lock();
    FOR_HANDLE(g_amb_handle, v) {
        v->user_vol = G.amb_vol;
        voice_targets(v);
    }
    unlock();
}
void snd_amb_pos(const float *pos) {
    G.amb_pos_on = pos != NULL;
    if (pos) memcpy(G.amb_pos, pos, 12);
    lock();
    FOR_HANDLE(g_amb_handle, v) {
        v->positional = G.amb_pos_on;
        if (pos) {
            memcpy(v->wp, pos, 12);
            v->has_pos = 1;
        }
        voice_targets_x(v, 1);
    }
    unlock();
}

/* ------------------------------------------------------------------ music */
static const uint32_t EVENT_CODE[39] = {
    0x180fb01, 0x141fb01, 0x101fb01, 0x1c0fb01, 0x181fb01, 0x140fb01, 0x100fb01, 0x1c1fb01, 0x181fb01, 0x140fb01,
    0x141d43a, 0x14114fb, 0x14115bb, 0x141d57a, 0x141173b, 0x141d7fa, 0x141d6ba, 0x141167b, 0x141123b, 0x141d2fa,
    0x101d43a, 0x10114fb, 0x10115bb, 0x101d57a, 0x101173b, 0x101d7fa, 0x101d6ba, 0x101167b, 0x101123b, 0x101d2fa,
    0x1c0d43a, 0x1c014fb, 0x1c015bb, 0x1c0d57a, 0x1c0173b, 0x1c0d7fa, 0x1c0d6ba, 0x1c0167b, 0x1c0123b
};
/* the queue flushed, the code sent */
void snd_music_event(int i) {
    if (i < 0) return;
    lock();
    if (G.music) {
        snd_path_flush(G.music);
        if (snd_path_event(G.music, i < 39 ? EVENT_CODE[i] : 0x180fb01) >= 0) G.music_last = i;
    }
    unlock();
}
void snd_music_stop(void) /* every track stopped, the music off */
{
    lock();
    if (G.music) {
        snd_path_stop(G.music);
        snd_path_take_res(G.music, G.res);
        G.mcur[0] = G.mcur[1] = 0; /* the tracks' resampling ends with them: only the residual */
        G.music_on = 0;
        G.music_last = -1;
    }
    unlock();
}
void snd_music_hold(int on) /* the music alone paused */
{
    lock();
    if (G.music) {
        snd_path_pause(G.music, on);
        G.music_held = on != 0;
    }
    unlock();
}
int snd_music_last_event(void) {
    return G.music_last;
}
void snd_music_intensity(int v) {
    if (v < 0) v = 0;
    if (v > 127) v = 127;
    lock();
    snd_path_intensity(G.music, v);
    unlock();
}
void snd_music_latency(int ms) {
    if (ms < 50) ms = 50;
    if (ms > 5000) ms = 5000;
    lock();
    snd_path_latency(G.music, ms);
    unlock();
}
void snd_music_fade(float f, int ms)
{
    if (f > 1) f = 1;
    if (f < 0) f = 0;
    lock();
    G.music_frac = f;
    snd_path_fade(G.music, (int)(1.0f * G.music_opt * f * 127.0f), ms, 1); /* x x f x 127 */
    unlock();
}
void snd_music_combat(int v) /* level, applied when it changes */
{
    if (v < 0 || v == G.combat_last) return; /* -1: no player */
    G.combat_last = v;
    snd_music_intensity(v);
}

static const int MUSIC_TABLE[34] = {
    1,  2,  3,  6,  7,  10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21,
    22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38
};
/* the interval between random music events: 150 .. 240 s in v-blanks (59.94 x 150 / x 240, truncated) */
#define MUSIC_EVERY_LO 8990
#define MUSIC_EVERY_HI 14385
static int64_t rnd_range64(int64_t lo, int64_t hi)
{
    int64_t r = rnd() & 0x7fffffff;
    return lo + ((r * (hi - lo + 1)) >> 31);
}
/* the PathFinder master = (1.0) x the music option x f x 127, clamped to 100. The tracks' volume (+3) is
 * the open's 127, or a fade's (1.0) x option x f x 127, and the stream plays +3 x master / 100: the option counts
 * twice, so the original's music is ~option^2 below ~79 % (a 50 % slider plays it at ~31 %), and a fade with the
 * option at 0 latches +3 at 0 until the next fade (raising the option left the music silent).
 * GERA departure: the option is linear. It goes into +3 only: set here (a running fade's target
 * too) and by a fade as before; the master is f x 127, clamped to 100. A stream plays +3 x master / 100 as ever, which
 * is now the option times what the original plays at the option 100 % (for every fade and fraction), and the music
 * follows the slider at once. */
static void music_level(float f) {
    if (f > 1) f = 1;
    if (f < 0) f = 0;
    if (G.music) {
        snd_path_base(G.music, (int)(1.0f * G.music_opt * f * 127.0f));
        snd_path_master(G.music, (int)(f * 127.0f));
    }
}
static void music_start(void)
{
    if (!G.music || G.music_on) return;
    G.music_on = 1;
    G.music_count = rnd_range64(MUSIC_EVERY_LO, MUSIC_EVERY_HI);
    lock();
    snd_path_intensity(G.music, 0);
    snd_path_latency(G.music, 500);
    music_level(G.music_frac);
    unlock();
    snd_music_event(MUSIC_TABLE[rnd_range(0, 0x21)]);
}
/* every game step (campaign, music started and not paused): when the countdown has
 * run out, a new interval and a new random event; then the countdown loses the frame step.
 * (Its first part, the game's copy of the fade's progress, is read only
 * own rate: nothing else sees it, so GERA keeps only the target, music_frac =.) */
static void music_step(float step) {
    if (!G.music || !G.music_on || G.music_held) return;
    if (G.music_count <= 0) {
        G.music_count = rnd_range64(MUSIC_EVERY_LO, MUSIC_EVERY_HI);
        snd_music_event(MUSIC_TABLE[rnd_range(0, 0x21)]);
    }
    /* (uint) of the step: 2 at 30 fps (dt x 59.94 can land at 1.998) */
    G.music_count -= (int64_t)(uint32_t)(step + 0.01f);
}
void snd_movie_volume(float v)
{
    int i = (int)(v * 127.0f); /* x 127 in double, truncated */
    lock();
    G.mov_vol = (float)i * 0.007874015718698502f;
    unlock();
}

/* as the original: the option kept, then the music's level with the last fade's fraction. (GERA: see
 * music_level: the option sets the tracks' volume too, so the music follows the slider at once, linearly; the
 * original only changed the master, leaving a fade's +3 at the option of its time.) */
void snd_volume(float sfx, float music)
{
    lock();
    G.music_opt = music < 0 ? 0 : music > 1 ? 1 : music;
    G.sfx_vol = sfx < 0 ? 0 : sfx > 1 ? 1 : sfx;
    for (int i = 0; i < MAXV; i++)
        if (G.v[i].alive && G.v[i].started) voice_targets(&G.v[i]);
    music_level(G.music_frac);
    unlock();
}

/* ------------------------------------------------------------------ mixer */
static void mix_movie(float *hw, float *sw, int n);
/* (GERA) a voice's plain frames from frame k on, the same arithmetic as mix()'s loop in
 * the same order: frames that need nothing but the resampler (a RAM voice whose next frame is decoded and before its
 * end or loop end; a stream voice whose window holds the next frame), with the voice's position, gains, peak and last
 * frame kept in registers and stored back after the run. Returns the first frame that needs the general path (a
 * decode ahead, the end, a loop wrap, a window refill), or n. */
#ifdef __ARM_NEON
/* (GERA) the plain frames of a mono RAM voice whose gains stay as they are in
 * this step (dl = dr = 0: the ramp would add 0), four at a time. First the positions, the same serial sum as ever,
 * written down as index and fraction; then the interpolation, peak, gains and sums, with the same operations in the
 * same order per frame (multiply and add apart). `lim`: the first frame whose next one isn't there. Stops a frame or
 * two short of it, so every index is below it whatever the sum rounds to; the caller goes on from there. silent: both
 * gains 0, which adds
 * +-0 to a bus that is never -0: the sums are left out. (Streams too were 10 % slower this way: not done.) */
static int mix_steady_run(Voice *v, float *out, int k, int n, uint32_t lim, int silent) {
    enum { M = 256 };
    uint32_t ip[M];
    float fr[M];
    int32_t pr[M];
    const int16_t *sp = v->pcm;
    const double step = v->step;
    const float gl = v->gl, gr = v->gr;
    if (!(step > 0.001)) return k;
    while (k < n) {
        double pos = v->pos, room = ((double)lim - 1.0 - pos) / step - 1.0; /* (whole frames left, less one) */
        int m = n - k < M ? n - k : M;
        if (room < (double)m) m = room > 0.0 ? (int)room : 0;
        m &= ~3;
        if (!m) break;
        for (int i = 0; i < m; i++) {
            uint32_t p = (uint32_t)pos;
            ip[i] = p;
            fr[i] = (float)(pos - p);
            pos += step;
        }
        for (int i = 0; i < m; i++) memcpy(&pr[i], sp + ip[i], 4); /* a frame and the next one */
        float *o = out + 2 * k;
        float32x4_t pk = vdupq_n_f32(v->peak), l = pk;
        for (int i = 0; i < m; i += 4) {
            int16x4x2_t s =
                vuzp_s16(vreinterpret_s16_s32(vld1_s32(pr + i)), vreinterpret_s16_s32(vld1_s32(pr + i + 2)));
            float32x4_t x0 = vcvtq_f32_s32(vmovl_s16(s.val[0])), x1 = vcvtq_f32_s32(vmovl_s16(s.val[1]));
            l = vaddq_f32(x0, vmulq_f32(vsubq_f32(x1, x0), vld1q_f32(fr + i)));
            pk = vmaxq_f32(pk, vabsq_f32(l));
            if (silent) continue;
            float32x4x2_t b = vld2q_f32(o + 2 * i);
            b.val[0] = vaddq_f32(b.val[0], vmulq_n_f32(l, gl));
            b.val[1] = vaddq_f32(b.val[1], vmulq_n_f32(l, gr));
            vst2q_f32(o + 2 * i, b);
        }
        float32x2_t p2 = vpmax_f32(vget_low_f32(pk), vget_high_f32(pk));
        v->peak = vget_lane_f32(vpmax_f32(p2, p2), 0);
        v->last_l = v->last_r = vgetq_lane_f32(l, 3);
        v->pos = pos;
        k += m;
    }
    return k;
}
#endif
static int mix_fast_run(Voice *v, float *out, int k, int n, float dl, float dr) {
    if (k >= n) return k;
#ifdef __ARM_NEON
    if (dl == 0.0f && dr == 0.0f && !v->st && v->pcm && v->ch == 1) {
        uint32_t end = v->loop_end >= 0 ? (uint32_t)v->loop_end + 1 : v->frames;
        k = mix_steady_run(v, out, k, n, v->rd && v->dec_n < end ? v->dec_n : end, v->gl == 0.0f && v->gr == 0.0f);
        if (k >= n) return k;
    }
#endif
    const int ch = v->ch;
    double pos = v->pos;
    const double step = v->step;
    float gl = v->gl, gr = v->gr, pk = v->peak, l = 0.0f, r = 0.0f;
    int k0 = k;
    if (v->st) {
        if (!v->ch) return k;
        const float *sb = v->sbuf;
        const uint32_t spos = (uint32_t)v->spos, lim = (uint32_t)v->sfill + spos;
        for (; k < n; k++) {
            uint32_t ip = (uint32_t)pos;
            if (ip + 1 >= lim) break; /* (the refill: general path) */
            float fr = (float)(pos - ip);
            const float *q = sb + (size_t)(ip - spos) * ch;
            float a0 = q[0], a1 = q[ch], b0 = ch > 1 ? q[1] : a0, b1 = ch > 1 ? q[ch + 1] : a1;
            l = a0 + (a1 - a0) * fr;
            r = b0 + (b1 - b0) * fr;
            if (ch == 1) r = l;
            float al = fabsf(l);
            if (al > pk) pk = al;
            out[2 * k] += l * gl;
            out[2 * k + 1] += r * gr;
            gl += dl;
            gr += dr;
            pos += step;
        }
    } else {
        if (!v->pcm) return k;
        uint32_t end = v->loop_end >= 0 ? (uint32_t)v->loop_end + 1 : v->frames;
        uint32_t lim = end;
        if (v->rd && v->dec_n < lim) lim = v->dec_n; /* (ip + 2 <= dec_n: no decode ahead) */
        const int16_t *sp = v->pcm;
        if (ch == 1) {
            for (; k < n; k++) {
                uint32_t ip = (uint32_t)pos;
                if (ip + 1 >= lim) break; /* (a decode ahead, the end, a loop wrap: general path) */
                float fr = (float)(pos - ip);
                float a0 = sp[ip], a1 = sp[ip + 1];
                l = a0 + (a1 - a0) * fr;
                r = l;
                float al = fabsf(l);
                if (al > pk) pk = al;
                out[2 * k] += l * gl;
                out[2 * k + 1] += r * gr;
                gl += dl;
                gr += dr;
                pos += step;
            }
        } else {
            for (; k < n; k++) {
                uint32_t ip = (uint32_t)pos;
                if (ip + 1 >= lim) break;
                float fr = (float)(pos - ip);
                const int16_t *q = sp + (size_t)ip * ch;
                float a0 = q[0], a1 = q[ch], b0 = q[1], b1 = q[ch + 1];
                l = a0 + (a1 - a0) * fr;
                r = b0 + (b1 - b0) * fr;
                float al = fabsf(l);
                if (al > pk) pk = al;
                out[2 * k] += l * gl;
                out[2 * k + 1] += r * gr;
                gl += dl;
                gr += dr;
                pos += step;
            }
        }
    }
    if (k > k0) {
        v->pos = pos;
        v->gl = gl;
        v->gr = gr;
        v->peak = pk;
        v->last_l = l;
        v->last_r = r;
    }
    return k;
}
/* The voices are summed into two stereo buses by their pool (snd_out.h): the software mix's and the
 * hardware voices' (the VP). `out` gets the output stage's 16-bit samples (as floats). */
static void mix(float *out, int n) {
    if (n > G.bus_cap) {
        float *a = realloc(G.bus_hw, (size_t)n * 2 * sizeof(float)),
              *b = a ? realloc(G.bus_sw, (size_t)n * 2 * sizeof(float)) : NULL;
        if (a) G.bus_hw = a;
        if (b) G.bus_sw = b;
        if (!a || !b) {
            memset(out, 0, (size_t)n * 2 * sizeof(float));
            return;
        }
        G.bus_cap = n;
    }
#ifdef GERA_PROF
    mxp_begin();
#endif
    float *hwb = G.bus_hw, *swb = G.bus_sw;
    memset(hwb, 0, (size_t)n * 2 * sizeof(float));
    memset(swb, 0, (size_t)n * 2 * sizeof(float));
    /* the residual of the software voices stopped since the last block, ramped in before any voice */
    snd_declick_ramp(&G.res[0], swb, 2, n);
    snd_declick_ramp(&G.res[1], swb + 1, 2, n);
    G.vtick_acc += n; /* SndLib's service tick: every 10 ms */
    while (G.vtick_acc >= OUT_RATE / 100) {
        G.vtick_acc -= OUT_RATE / 100;
        G.vtick++;
    }
    MXP_LAP(MX_SETUP);
    if (G.mov) {
        mix_movie(hwb, swb, n);
        MXP_LAP(MX_MOVIE);
    }
    /* the 100 Hz timer and SndLib's service thread (its callbacks every 10 ms, among them
     * PathFinder's 'B' tick) keep running while the game's sounds are held; a held PathFinder
     * ignores the tick. GERA counts both in 10 ms of output. */
    if (G.music)
        for (int k = 0; k < n; k += GRAIN) {
            G.music_acc += GRAIN;
            /* pump: host builds only */
            if (G.music_acc >= OUT_RATE / 100) {
                G.music_acc -= OUT_RATE / 100;
                G.music_ticks++;
                snd_path_tick_fast(G.music, music_now());
                snd_feed_pump();
            }
        }
    MXP_LAP(MX_MUSTICK);
    /* held: the voices playing at the time stand still; sounds started since (the pause
     * menu's own) play */
    for (int i = 0; i < MAXV; i++) {
        Voice *v = &G.v[i];
        if (!v->alive || !v->started || v->held || v->dead) continue;
        if (v->st && !v->ch) { /* stream still opening in the feeder */
            int c = snd_feed_channels(v->st);
            if (c < 0) {
                voice_free(v);
                continue;
            }
            if (c == 0) continue;
            v->ch = c;
            v->rate = snd_feed_header(v->st)->rate;
            /* its voice records once the header is in (one per header channel, priority 0x65,
             * stealing bank sounds; every Str.ast stream: mask 4, the software mix). None: the stream ends (its
             * handle at +4 is -9 and the state goes on regardless) */
            v->hw = vrec_start(snd_feed_header(v->st), PRIO_STREAM, VR_VOICE, v, v->rec, &v->nrec);
            if (v->hw < 0) {
                G.vr_sfail++;
                v->hw = 0;
                v->last_l = v->last_r = 0;
                voice_free(v);
                continue;
            }
            voice_step(v);
        }
        float *out = v->hw ? hwb : swb;
        int starve = 0;
        float dl = (v->tl - v->gl) / (float)n, dr = (v->tr - v->gr) / (float)n;
#ifdef GERA_PROF
        MXP_LAP(MX_SCAN); /* (the voices passed over since the last one mixed) */
        /* adds exactly nothing to the bus */
        int msil = v->gl == 0.0f && v->gr == 0.0f && v->tl == 0.0f && v->tr == 0.0f;
        int msec = msil ? MX_SILENT : v->st ? MX_STREAM : v->ch > 1 ? MX_RAM2 : MX_RAM1;
        MXP_COUNT(msil ? MX_VSILENT : v->st ? MX_VSTREAM : v->ch > 1 ? MX_VRAM2 : MX_VRAM1, 1);
        if (!msil && dl == 0.0f && dr == 0.0f) MXP_COUNT(MX_VFLAT, 1);
#endif
        for (int k = 0; k < n; k++) {
            k = mix_fast_run(v, out, k, n, dl, dr); /* (the plain frames; the rest below, as ever) */
            if (k >= n) break;
            uint32_t ip = (uint32_t)v->pos;
            float fr = (float)(v->pos - ip), a0, a1, b0, b1;
            if (v->st) {
                while (ip + 1 >= (uint32_t)v->sfill + v->spos) { /* stream: refill the window */
                    int keep = v->sfill - (int)(ip - v->spos);
                    if (keep < 0) keep = 0;
                    if (keep > 0)
                        memmove(v->sbuf, v->sbuf + (size_t)(v->sfill - keep) * v->ch,
                                (size_t)keep * v->ch * sizeof(float));
                    v->spos += v->sfill - keep;
                    v->sfill = keep;
                    MXP_LAP(msec);
                    int got = snd_feed_read(v->st, v->sbuf + (size_t)v->sfill * v->ch, 4096 - v->sfill);
                    MXP_LAP(MX_FEED);
                    if (got <= 0) {
                        if (snd_feed_ended(v->st)) {              /* loops rewind in the feeder */
                            if (k > 0) v->last_l = v->last_r = 0; /* (the rest of its last block is zero-padded) */
                            voice_free(v);
                        } else
                            starve = 1; /* not decoded yet: silent until it is */
                        break;
                    }
                    if (v->lip) lip_feed(v, v->sbuf + (size_t)v->sfill * v->ch, got);
                    v->sfill += got;
                }
                if (!v->alive || starve) break;
                const float *s = v->sbuf + (size_t)(ip - v->spos) * v->ch;
                a0 = s[0];
                a1 = s[v->ch];
                b0 = v->ch > 1 ? s[1] : a0;
                b1 = v->ch > 1 ? s[v->ch + 1] : a1;
            } else {
#ifdef GERA_PROF
                if (v->rd && ip + 2 > v->dec_n) {
                    int ds = mxp_dec_sec(v->rd->codec);
                    uint32_t dn = v->dec_n, dt;
                    MXP_LAP(msec);
                    dt = mxp_cur[ds];
                    ram_need(v, ip + 2 + 512);
                    MXP_LAP(ds);
                    MXP_COUNT(MX_NDEC, 1);
                    MXP_COUNT(MX_FDEC, v->dec_n - dn);
                    if (msil) MXP_COUNT(MX_SILDEC, mxp_cur[ds] - dt);
                }
#else
                if (v->rd && ip + 2 > v->dec_n) ram_need(v, ip + 2 + 512); /* ahead of the playhead, in chunks */
#endif
                uint32_t end = v->loop_end >= 0 ? (uint32_t)v->loop_end + 1 : v->frames;
                if (ip >= end) {
                    if (v->loop_end >= 0) {
                        v->pos -= (double)(end - (uint32_t)v->loop_start);
                        continue;
                    }
                    /* the end: freed in the next block, its last frame the resampler's padding (0) unless
                     * the data ended with the last block */
                    if (k > 0) v->last_l = v->last_r = 0;
                    voice_free(v);
                    break;
                }
                uint32_t j = ip + 1 < end ? ip + 1 : (v->loop_end >= 0 ? (uint32_t)v->loop_start : ip);
                const int16_t *s = v->pcm;
                a0 = s[ip * v->ch];
                a1 = s[j * v->ch];
                b0 = v->ch > 1 ? s[ip * v->ch + 1] : a0;
                b1 = v->ch > 1 ? s[j * v->ch + 1] : a1;
            }
            float l = a0 + (a1 - a0) * fr, r = b0 + (b1 - b0) * fr;
            if (v->ch == 1) r = l;
            v->last_l = l;
            v->last_r = r;
            {
                float al = fabsf(l);
                if (al > v->peak) v->peak = al;
            }
            out[2 * k] += l * v->gl;
            out[2 * k + 1] += r * v->gr;
            v->gl += dl;
            v->gr += dr;
            v->pos += v->step;
        }
        if (v->alive) {
            v->gl = v->tl;
            v->gr = v->tr;
        }
        MXP_LAP(msec);
    }
    MXP_LAP(MX_SCAN);
    /* music: 44.1 kHz segments resampled to 48 kHz; its streams have GSTR headers (mask 4), so they are
     * software voices */
    /* the music's segment streams hold their records while a segment plays (taken again when the channel count
     * changes; the original releases and retakes them at each queued segment, which keeps
     * the count). (GERA: a refused take, never seen and untraced in its effect, still plays: counted only.) */
    {
        int want = G.music ? snd_path_channels(G.music) : 0;
        if (want != G.mus_want) {
            G.mus_want = want;
            vrec_drop(G.mus_rec, &G.mus_n);
            if (want > 0) {
                /* GSTR: mask 4 */
                SndHeader mh;
                memset(&mh, 0, sizeof mh);
                mh.gstr = 1;
                mh.channels = want;
                if (vrec_start(&mh, PRIO_STREAM, VR_MUSIC, NULL, G.mus_rec, &G.mus_n) < 0) G.vr_xfail++;
            }
        }
    }
    if (G.music) {
        float *out = swb;
        static float mb[2 * 2048];
        int rate = snd_path_rate(G.music);
        double step = (double)rate / OUT_RATE;
        int need = (int)(G.music_pos + step * n) + 2;
        if (need > 2048) need = 2048;
        memset(mb, 0, (size_t)need * 2 * sizeof(float));
        int frames = (int)(G.music_pos + step * n); /* source frames consumed this buffer */
        MXP_LAP(MX_MUSMIX);
        snd_path_render(G.music, mb + 2, frames);
        MXP_LAP(MX_MUSREAD);
        snd_path_take_res(G.music, G.res); /* its segments stopped or ended: their residual, next block */
        mb[0] = G.mcur[0];
        mb[1] = G.mcur[1];
        double p = G.music_pos;
        for (int k = 0; k < n; k++) {
            int ip = (int)p;
            float fr = (float)(p - ip);
            out[2 * k] += mb[2 * ip] + (mb[2 * ip + 2] - mb[2 * ip]) * fr;
            out[2 * k + 1] += mb[2 * ip + 1] + (mb[2 * ip + 3] - mb[2 * ip + 1]) * fr;
            p += step;
        }
        G.mcur[0] = mb[2 * frames];
        G.mcur[1] = mb[2 * frames + 1];
        G.music_pos = p - frames;
    }
    MXP_LAP(MX_MUSMIX);
    /* the output stage (snd_out.h): the software mix's buses to 16 bits, played by the VP beside the
     * hardware voices; the sum saturated and truncated to 16 bits */
#ifdef GERA_PROF
    /* (profile builds) the two places that saturate: the software mix to 16 bits (snd_soft_s16) and the
     * hardware sum to 16 bits (snd_out_s16); the loudest pre-saturation sum */
    {
        uint32_t cs = 0, ch = 0;
        float pk = 0.0f;
        for (int i = 0; i < 2 * n; i++) {
            float t = swb[i] + 12582912.0f;
            uint32_t u;
            memcpy(&u, &t, 4);
            u &= 0xfffffu;
            if (u > 0x7fffu && u < 0xf8000u) cs++;
            float x = hwb[i] + (float)snd_soft_s16(swb[i]);
            if (!(x < 32767.0f) || x <= -32768.0f) ch++;
            float a = fabsf(x);
            if (a > pk) pk = a;
        }
        snd_pfc_soft += cs;
        snd_pfc_hw += ch;
        snd_pfc_n += (uint32_t)(2 * n);
        if (cs || ch) snd_pfc_steps++;
        if (pk > snd_pfc_peak) snd_pfc_peak = pk;
    }
#endif
    MXP_LAP(MX_PROF);
    snd_out_stage(hwb, swb, out, 2 * n);
#ifdef GERA_PROF
    MXP_LAP(MX_OUT);
    mxp_end();
#endif
}
#ifdef GERA_PROF
/* the window's mixer report (prof.log's "mixer split" groups), and the counters reset. us: the window's length */
void snd_prof_mix_report(FILE *f, double us) {
    /* (one caller: the profile report) */
    static uint32_t w[MX_N], hist[MXP_HIST];
    static uint64_t s[MX_N];
    static uint32_t clk; /* 100 clock reads, ns each: the laps' own cost */
    if (!clk) {
        uint64_t t0 = mxp_now();
        for (int i = 0; i < 98; i++) (void)mxp_now();
        clk = (uint32_t)((mxp_now() - t0) * 1000 / 99) + 1;
    }
    pthread_mutex_lock(&G.mu);
    uint32_t steps = mxp_steps, wus = mxp_worst_us, vmax = mxp_vmax, pn[2], pu[2];
    memcpy(w, mxp_worst, sizeof w);
    memcpy(s, mxp_sum, sizeof s);
    memcpy(hist, mxp_hist, sizeof hist);
    memcpy(pn, mxp_pq_n, sizeof pn);
    memcpy(pu, mxp_pq_us, sizeof pu);
    memset(mxp_sum, 0, sizeof mxp_sum);
    memset(mxp_hist, 0, sizeof mxp_hist);
    memset(mxp_pq_n, 0, sizeof mxp_pq_n);
    memset(mxp_pq_us, 0, sizeof mxp_pq_us);
    mxp_steps = mxp_worst_us = mxp_vmax = 0;
    pthread_mutex_unlock(&G.mu);
    uint32_t conv = __atomic_exchange_n(&mxp_conv_us, 0, __ATOMIC_RELAXED),
             rf = __atomic_exchange_n(&mxp_rt_full, 0, __ATOMIC_RELAXED),
             rp = __atomic_exchange_n(&mxp_rt_part, 0, __ATOMIC_RELAXED),
             rn = __atomic_exchange_n(&mxp_rt_n, 0, __ATOMIC_RELAXED),
             rm = __atomic_exchange_n(&mxp_rt_max, 0, __ATOMIC_RELAXED);
    if (!steps || us <= 0) return;
    double st = steps, tot = 0;
    for (int i = 0; i < MX_NT; i++) tot += (double)s[i];
    fprintf(f, " mixer split (%% of core 1 over the window; %u steps of 256 frames, %.0f us a step): all %.2f;",
            (unsigned)steps, tot / st, 100.0 * tot / us);
    for (int i = 0; i < MX_NT; i++)
        if (s[i]) fprintf(f, " %s %.2f;", MX_NAME[i], 100.0 * (double)s[i] / us);
    fprintf(f, " to 16 bits %.2f; clock reads %.2f (inside the sections) |", 100.0 * conv / us,
            100.0 * (double)s[MX_LAPS] * clk / 1000.0 / us);
    double vm = (double)(s[MX_VRAM1] + s[MX_VRAM2] + s[MX_VSTREAM]);
    fprintf(
        f,
        " mixer voices a step: %.1f mono, %.1f stereo, %.1f streams, %.1f silent (decoding for them %.2f%%), at most %u; %.0f%% "
        "of the audible ones at a steady gain; us a voice: mono %.1f, stereo %.1f, stream %.1f, silent %.1f; decodes %.1f a step, "
        "%.0f frames each |",
        s[MX_VRAM1] / st, s[MX_VRAM2] / st, s[MX_VSTREAM] / st, s[MX_VSILENT] / st, 100.0 * (double)s[MX_SILDEC] / us,
        (unsigned)vmax, vm > 0 ? 100.0 * (double)s[MX_VFLAT] / vm : 0.0,
        s[MX_VRAM1] ? (double)s[MX_RAM1] / (double)s[MX_VRAM1] : 0.0,
        s[MX_VRAM2] ? (double)s[MX_RAM2] / (double)s[MX_VRAM2] : 0.0,
        s[MX_VSTREAM] ? (double)s[MX_STREAM] / (double)s[MX_VSTREAM] : 0.0,
        s[MX_VSILENT] ? (double)s[MX_SILENT] / (double)s[MX_VSILENT] : 0.0, s[MX_NDEC] / st,
        s[MX_NDEC] ? (double)s[MX_FDEC] / (double)s[MX_NDEC] : 0.0);
    fprintf(f, " mixer's longest step %.2f ms:", wus / 1000.0);
    for (int i = 0; i < MX_NT; i++)
        if (w[i] >= 50) fprintf(f, " %s %.2f;", MX_NAME[i], w[i] / 1000.0);
    fprintf(f, " %u mono, %u stereo, %u streams, %u silent, %u decodes |", (unsigned)w[MX_VRAM1], (unsigned)w[MX_VRAM2],
            (unsigned)w[MX_VSTREAM], (unsigned)w[MX_VSILENT], (unsigned)w[MX_NDEC]);
    fprintf(f, " mixer buffers by ms (<1, <2 .. 8+):");
    for (int i = 0; i < MXP_HIST; i++) fprintf(f, "%s%u", i ? "/" : " ", (unsigned)hist[i]);
    fprintf(f, " | sound position updates: %u applied by the mixer (%.2f%% of core 1), %u by other threads (%.2f%%) |",
            (unsigned)pn[0], 100.0 * pu[0] / us, (unsigned)pn[1], 100.0 * pu[1] / us);
    fprintf(
        f,
        " render thread held up by the mixer: %.2f%% of the window for certain (%u steps, longest %.2f ms), up to %.2f%% more "
        "(it became ready during the step) |",
        100.0 * rf / us, (unsigned)rn, rm / 1000.0, 100.0 * rp / us);
}
#endif

/* ------------------------------------------------------------------ movie soundtrack */
/* source frames [mov_base, mov_base + mov_fill) are in mov_buf; mov_pos = the playback position (source frames) */
/* the movie's stream stopping (its end, or the player's stop at the close): the de-click residual, once */
static void mov_release(int padded) {
    vrec_drop(G.mov_rec, &G.mov_n); /* its records */
    if (!G.mov_res && !G.mov_hw) {
        if (padded) G.mov_last[0] = G.mov_last[1] = 0;
        snd_declick_add(&G.res[0], G.mov_vol, G.mov_last[0]);
        snd_declick_add(&G.res[1], G.mov_vol, G.mov_last[1]);
    }
    G.mov_res = 1;
}
static void mix_movie(float *hwb, float *swb, int n) {
    if (G.mov_mute) return; /* (snd_movie_mute: released once, nothing more mixed) */
    if (!G.mov_ch) {
        int c = snd_feed_channels(G.mov);
        if (c < 0) {
            G.mov_end = 1;
            return;
        }
        if (c == 0) return; /* still opening in the feeder */
        G.mov_ch = c;
        G.mov_rate = snd_feed_header(G.mov)->rate;
        /* the player's SndLib stream: its records once the header is in (priority 0x65). (GERA:
         * a refused take, untraced in its effect, still plays: counted only.) */
        int pool = vrec_start(snd_feed_header(G.mov), PRIO_STREAM, VR_MOVIE, NULL, G.mov_rec, &G.mov_n);
        if (pool < 0) {
            G.vr_xfail++;
            pool = snd_pool_hw(snd_feed_header(G.mov));
        }
        G.mov_hw = pool > 0;
    }
    float *out = G.mov_hw ? hwb : swb;
    double step = (double)G.mov_rate / OUT_RATE;
    for (int k = 0; k < n; k++) {
        uint64_t ip = (uint64_t)G.mov_pos;
        float fr = (float)(G.mov_pos - (double)ip);
        while (ip + 1 >= G.mov_base + (uint64_t)G.mov_fill) { /* refill the window */
            int keep = G.mov_fill - (int)(ip - G.mov_base);
            if (keep < 0) keep = 0;
            if (keep > 0)
                memmove(G.mov_buf, G.mov_buf + (size_t)(G.mov_fill - keep) * G.mov_ch,
                        (size_t)keep * G.mov_ch * sizeof(float));
            G.mov_base += (uint64_t)(G.mov_fill - keep);
            G.mov_fill = keep;
            int got = snd_feed_read(G.mov, G.mov_buf + (size_t)G.mov_fill * G.mov_ch, 4096 - G.mov_fill);
            if (got <= 0) { /* not decoded yet: the clock waits */
                if (!snd_feed_ended(G.mov)) G.mov_dbg_empty++;
                if (snd_feed_ended(G.mov)) {
                    G.mov_end = 1;
                    mov_release(k > 0);
                }
                return;
            }
            G.mov_fill += got;
        }
        const float *s = G.mov_buf + (size_t)(ip - G.mov_base) * G.mov_ch;
        float l = s[0] + (s[G.mov_ch] - s[0]) * fr, r = l;
        if (G.mov_ch > 1) r = s[1] + (s[G.mov_ch + 1] - s[1]) * fr;
        G.mov_last[0] = l;
        G.mov_last[1] = r;
        out[2 * k] += l * G.mov_vol;
        out[2 * k + 1] += r * G.mov_vol;
        G.mov_pos += step;
    }
}

/* (the stats screen; the speaker-mode change): with the sound manager up, each
 * sound in its playing list (+0x1c8: every sound started through, bank sounds, streams,
 * speech, the ambient track) stopped by its (SndLib's stop). The music (PathFinder) and
 * the movie are not in it. */
void snd_stop_all(void) {
    lock();
    for (int i = 0; i < MAXV; i++)
        if (G.v[i].alive) voice_free(&G.v[i]);
    unlock();
}

/* (with around the movies): every SndLib sound held, and the music paused */
void snd_pause_all(int on) {
    lock();
    G.paused = on;
    for (int i = 0; i < MAXV; i++)
        if (G.v[i].alive) G.v[i].held = on != 0; /* every voice found */
    if (G.music) {
        snd_path_pause(G.music, on);
        G.music_held = on != 0;
    }
    unlock();
}

int snd_movie_open(FILE *f, long off, long len) {
    SndFeed *fd = snd_feed_new(f, off, len, 0);
    if (!fd) return -1;
    lock();
    vrec_drop(G.mov_rec, &G.mov_n);
    G.mov = fd;
    G.mov_ch = 0;
    G.mov_rate = 0;
    G.mov_fill = 0;
    G.mov_end = 0;
    G.mov_pos = 0;
    G.mov_base = 0;
    G.mov_last[0] = G.mov_last[1] = 0;
    G.mov_res = 0;
    G.mov_hw = 0;
    G.mov_mute = 0;
    unlock();
    return 0;
}

int snd_movie_state(void) {
    lock();
    int st = !G.mov ? -1 : G.mov_end ? 2 : G.mov_ch > 0 ? 1 : snd_feed_channels(G.mov) < 0 ? -1 : 0;
    unlock();
    return st;
}

/* (measurement) the movie soundtrack's state for the player's timing log: the mixer's longest wait for the lock and its
 * longest pass (us), its late passes, the passes the soundtrack had nothing decoded (the clock waited), the feeder's
 * longest read and longest time between passes (us); everything since the last call */
void snd_movie_diag(char *out, int cap) {
    uint32_t rmax = 0, lmax = 0;
    snd_feed_timing(&rmax, &lmax);
    lock();
    uint32_t w = G.mov_dbg_wait, m = G.mov_dbg_mix, o = G.mov_dbg_over, e = G.mov_dbg_empty;
    G.mov_dbg_wait = G.mov_dbg_mix = G.mov_dbg_over = G.mov_dbg_empty = 0;
    unlock();
    snprintf(out, (size_t)cap,
             "mixer lock wait max %.1f ms, mix max %.1f ms, %u late passes, %u empty soundtrack passes; "
             "feeder read max %.1f ms, between passes max %.1f ms",
             w / 1000.0, m / 1000.0, (unsigned)o, (unsigned)e, rmax / 1000.0, lmax / 1000.0);
}
double snd_movie_time(void) {
    lock();
    double t = G.mov && G.mov_rate ? G.mov_pos / G.mov_rate : 0.0;
    unlock();
    return t;
}

/* GERA: the soundtrack silenced at once (a skip seen by the presenter thread): its stream stops as at the close (the
 * de-click residual, once); the close still frees it. Any thread. */
void snd_movie_mute(void) {
    lock();
    if (G.mov && !G.mov_mute) {
        mov_release(0);
        G.mov_mute = 1;
    }
    unlock();
}
void snd_movie_close(void) {
    lock();
    if (G.mov) mov_release(0); /* stopped while playing: its last frame */
    SndFeed *fd = G.mov;
    G.mov = NULL;
    unlock();
    if (fd) {
        snd_feed_close(fd);
        snd_feed_drain();
    }
}

#ifdef __vita__
#ifdef GERA_PROF
/* (profile builds) the render thread (rq.c, core 1 as the mixer, below it) is ready but not running: the mixer keeps it
 * off the core. 0 while it sleeps (no commands, the GPU, a v-blank): the mixer costs it nothing then */
static int mxp_rt_ready(void) {
    int uid = rq_thread_uid();
    if (uid < 0) return 0;
    SceKernelThreadInfo ti;
    ti.size = sizeof ti;
    return sceKernelGetThreadInfo(uid, &ti) >= 0 && ti.status == SCE_THREAD_READY;
}
#endif
static void *mix_thread(void *arg) {
    (void)arg;
    static int16_t buf[2][OUT_GRAIN * 2];
    static float fb[OUT_GRAIN * 2];
    int k = 0;
    /* core 1 (the renderer runs on core 0, the stream feeder on core 2), above the game's threads */
    sceKernelChangeThreadCpuAffinityMask(0, SCE_KERNEL_CPU_MASK_USER_1);
    sceKernelChangeThreadPriority(0, 0x40);
    movie_watch_thread("mixer"); /* (measurement: the movie log's CPU line) */
    g_mix_tid = sceKernelGetThreadId();
    while (!G.quit) {
        /* GERA: the lock is let go between the buffer's mix steps (GRAIN), so another thread's call waits for
         * at most one step instead of the whole buffer. mix() keeps no state across steps (the music's 10 ms tick is
         * counted per step), and the game's calls already landed only at step boundaries (a buffer's start), so a
         * change can now also take effect at the buffer's other step boundary (5.3 ms) */
        uint32_t w = 0, m = 0;
        for (int h = 0; h < OUT_GRAIN; h += GRAIN) {
#ifdef GERA_PROF
            /* the render thread was running here, or about to: this step stops it */
            int rt0 = mxp_rt_ready();
#endif
            uint64_t t0 = sceKernelGetProcessTimeWide();
            lock();
            uint64_t t1 = sceKernelGetProcessTimeWide();
            mix(fb + 2 * h, GRAIN);
            unlock();
            uint64_t t2 = sceKernelGetProcessTimeWide();
            /* (per buffer, as before: both steps) */
            w += (uint32_t)(t1 - t0);
            m += (uint32_t)(t2 - t1);
#ifdef GERA_PROF
            {
                uint32_t su = (uint32_t)(t2 - t0);
                if (rt0) {
                    __atomic_add_fetch(&mxp_rt_full, su, __ATOMIC_RELAXED);
                    __atomic_add_fetch(&mxp_rt_n, 1, __ATOMIC_RELAXED);
                    if (su > __atomic_load_n(&mxp_rt_max, __ATOMIC_RELAXED))
                        __atomic_store_n(&mxp_rt_max, su, __ATOMIC_RELAXED);
                } else if (mxp_rt_ready())
                    __atomic_add_fetch(&mxp_rt_part, su, __ATOMIC_RELAXED);
            }
#endif
            /* the hand-over: between the steps, while another thread waits, the core is yielded (not spun: the waiter
             * may be on this core) until one has taken the lock, at most 0.3 ms. (After the last step the output call
             * below blocks anyway.) */
            if (h + GRAIN < OUT_GRAIN && __atomic_load_n(&g_lk_wait, __ATOMIC_SEQ_CST) > 0) {
                uint32_t s0 = __atomic_load_n(&g_lk_seq, __ATOMIC_SEQ_CST);
                uint64_t ty = sceKernelGetProcessTimeWide(), tn = ty;
                while (__atomic_load_n(&g_lk_seq, __ATOMIC_SEQ_CST) == s0 &&
                       __atomic_load_n(&g_lk_wait, __ATOMIC_SEQ_CST) > 0 &&
                       (tn = sceKernelGetProcessTimeWide()) - ty < 300)
                    sceKernelDelayThread(20);
#ifdef GERA_PROF
                g_pfh_n++;
                g_pfh_us += tn - ty;
                if (tn - ty >= 300) g_pfh_to++;
#endif
            }
        }
#ifdef GERA_PROF
        g_pfm_n++;
        if (w + m > OUT_GRAIN * 1000000u / OUT_RATE) g_pfm_late++;
        if (w + m > g_pfm_max) g_pfm_max = w + m;
        if (w > g_pfm_wmax) g_pfm_wmax = w;
        __atomic_add_fetch(&mxp_hist[m / 1000 < MXP_HIST ? m / 1000 : MXP_HIST - 1], 1, __ATOMIC_RELAXED);
        uint64_t tc = sceKernelGetProcessTimeWide();
#endif
        if (w > G.perf_wait) G.perf_wait = w;
        if (m > G.perf_mix) G.perf_mix = m;
        if (w + m > OUT_GRAIN * 1000000u / OUT_RATE) G.perf_over++;
        if (w > G.mov_dbg_wait) G.mov_dbg_wait = w;
        if (m > G.mov_dbg_mix) G.mov_dbg_mix = m;
        if (w + m > OUT_GRAIN * 1000000u / OUT_RATE) G.mov_dbg_over++;
        G.perf_n++;
        G.perf_sum += m;
        for (int i = 0; i < OUT_GRAIN * 2; i++) buf[k][i] = (int16_t)fb[i]; /* already 16-bit (the output stage) */
#ifdef GERA_PROF
        __atomic_add_fetch(&mxp_conv_us, (uint32_t)(sceKernelGetProcessTimeWide() - tc), __ATOMIC_RELAXED);
#endif
        sceAudioOutOutput(G.port, buf[k]);
#ifdef GERA_PROF
        {
            static uint64_t last;
            uint64_t t = sceKernelGetProcessTimeWide();
            uint32_t gap = last ? (uint32_t)(t - last) : 0;
            last = t;
            if (gap > OUT_GRAIN * 1500000u / OUT_RATE) {
                g_pfm_gap++;
                if (gap > g_pfm_gmax) g_pfm_gmax = gap;
            }
        }
#endif
        k ^= 1;
    }
    return NULL;
}
#endif

int snd_init(void) {
    if (G.up) return 0;
    pthread_mutex_init(&G.mu, NULL);
    tables_init();
    G.amb_vol = 1.0f;
    G.music_last = -1;
    /* 1.0 until a profile sets them */
    G.sfx_vol = 1.0f;
    G.music_opt = 1.0f;
    G.mov_vol = 1.0f;
    G.lf[2] = 1;
    G.lr[0] = 1;
#ifdef __vita__
    G.port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_MAIN, OUT_GRAIN, OUT_RATE, SCE_AUDIO_OUT_MODE_STEREO);
    if (G.port < 0) return G.port;
    int vol[2] = { SCE_AUDIO_VOLUME_0DB, SCE_AUDIO_VOLUME_0DB };
    sceAudioOutSetVolume(G.port, SCE_AUDIO_VOLUME_FLAG_L_CH | SCE_AUDIO_VOLUME_FLAG_R_CH, vol);
    if (snd_feed_start()) return -1;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 256 * 1024);
    if (pthread_create(&G.th, &at, mix_thread, NULL)) return -1;
#endif
    G.up = 1;
    return 0;
}

void snd_shutdown(void) {
    if (!G.up) return;
    G.quit = 1;
#ifdef __vita__
    pthread_join(G.th, NULL);
    sceAudioOutReleasePort(G.port);
#endif
    snd_level_free();
    snd_feed_stop();
    free(G.bus_hw);
    free(G.bus_sw);
    G.bus_hw = G.bus_sw = NULL;
    G.bus_cap = 0;
    G.up = 0;
}

void snd_set_rand(SndRandFn fn, void *ctx) {
    G.rnd = fn;
    G.rctx = ctx;
}

/* host tests: mix without the output thread */
void snd_mix_host(float *out, int n);
void snd_mix_host(float *out, int n) {
    snd_feed_pump();
    lock();
    mix(out, n);
    unlock();
}

static uint8_t *slurp(const char *p, size_t *n) {
    FILE *f = fopen(p, "rb");
    if (!f) return NULL;
    setvbuf(f, NULL, _IONBF, 0); /* (the file in one read, not 1 KB at a time; the same bytes) */
    fseek(f, 0, SEEK_END);
    long l = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *d = malloc((size_t)l);
    if (d && fread(d, 1, (size_t)l, f) != (size_t)l) {
        free(d);
        d = NULL;
    }
    fclose(f);
    *n = (size_t)l;
    return d;
}

/* ---- the level bank. The original loads it asynchronously (state
 * 0 none / 1 loading / 2 loaded, the id last started, one queued request):
 *  - a request for the id last started does nothing;
 *  - while a load runs the request is queued (the latest wins);
 *  - else unloads the loaded bank (SndLib stops every voice playing from it) and the load starts;
 *  - each frame (from the sound update) polls it: done -> loaded, then a queued request starts the
 *    same way;
 *  - the teardown waits for a running load, then unloads.
 * GERA reads the file on a thread of its own and installs the bank (G.lvl) in snd_update once the read is done; until
 * then the level bank's sounds are unavailable, as in the original. The level load and the restart keep reading it
 * before they return (snd_bank_load: behind the loading screen). */
static struct {
    int state, cur, queued;
    volatile int done;
    pthread_t th;
    Bank nb;
    char path[320];
} g_ab = { 0, -1, -1, 0 };
static void *ab_thread(void *arg) {
    (void)arg;
    if (bank_open(&g_ab.nb, g_ab.cur, g_ab.path) < 0) memset(&g_ab.nb, 0, sizeof g_ab.nb);
    __atomic_store_n(&g_ab.done, 1, __ATOMIC_RELEASE);
    return NULL;
}
static void ab_unload(void) /* (a loaded bank only) */
{
    if (g_ab.state != 2) return;
    lock();
    for (int i = 0; i < MAXV; i++)
        if (G.v[i].alive && G.v[i].pcm && G.lvl.d && G.v[i].bankid == G.lvl.id) voice_free(&G.v[i]);
    Bank old = G.lvl;
    memset(&G.lvl, 0, sizeof G.lvl);
    unlock();
    if (old.d) bank_close(&old);
    g_ab.cur = -1;
    g_ab.state = 0;
}
static void ab_start(int bank) /* the read on its thread */
{
    snprintf(g_ab.path, sizeof g_ab.path, "%sL%d.abk", G.dir, bank);
    g_ab.cur = bank;
    g_ab.done = 0;
    /* (the original: no state change) */
    if (pthread_create(&g_ab.th, NULL, ab_thread, NULL)) {
        g_ab.cur = -1;
        return;
    }
    g_ab.state = 1;
}
static void ab_finish(void) /* the read done (joined): the bank installed, state 2 */
{
    pthread_join(g_ab.th, NULL);
    lock();
    G.lvl = g_ab.nb; /* (nothing was loaded: ab_unload ran before the start) */
    unlock();
    memset(&g_ab.nb, 0, sizeof g_ab.nb);
    g_ab.state = 2;
}
static void ab_poll(void) /* every frame */
{
    if (g_ab.state != 1 || !__atomic_load_n(&g_ab.done, __ATOMIC_ACQUIRE)) return;
    ab_finish();
    if (g_ab.queued >= 0) {
        int q = g_ab.queued;
        g_ab.queued = -1;
        ab_unload();
        ab_start(q);
    }
}
/* wait: polled (a queued load starting) until none runs */
static void ab_wait(void) {
    while (g_ab.state == 1) {
        ab_finish(); /* (the join waits for the read) */
        if (g_ab.queued >= 0) {
            int q = g_ab.queued;
            g_ab.queued = -1;
            ab_unload();
            ab_start(q);
        }
    }
}
void snd_bank_load_async(int bank) /* AsyncBankLoadTrigger */
{
    if (bank == g_ab.cur) return;
    if (g_ab.state == 1) {
        g_ab.queued = bank;
        return;
    }
    ab_unload();
    ab_start(bank);
}
/* the level load / restart: read now (one level bank at a time) */
void snd_bank_load(int bank) {
    ab_wait();
    g_ab.queued = -1;
    if (bank == G.lvl.id && G.lvl.d) {
        g_ab.cur = bank;
        g_ab.state = 2;
        return;
    }
    char p[320];
    snprintf(p, sizeof p, "%sL%d.abk", G.dir, bank);
    Bank nb;
    if (bank_open(&nb, bank, p) < 0) return;
    lock();
    for (int i = 0; i < MAXV; i++)
        if (G.v[i].alive && G.v[i].pcm && G.v[i].bankid == G.lvl.id && G.lvl.d) voice_free(&G.v[i]);
    Bank old = G.lvl;
    G.lvl = nb;
    unlock();
    if (old.d) bank_close(&old);
    g_ab.cur = bank;
    g_ab.state = 2;
}

int snd_level_load(const char *dir, int bank) {
    snd_level_free();
    snprintf(G.dir, sizeof G.dir, "%s", dir);
    char p[320];
    size_t n;
    snprintf(p, sizeof p, "%saudio.ubr", dir);
    uint8_t *u = slurp(p, &n); /* n is set by slurp: not in the same call */
    ubr_load(&G.ubr, u, n);
    snprintf(p, sizeof p, "%saudio.bus", dir);
    u = slurp(p, &n);
    ubr_load(&G.bus, u, n);
    mix_reset();
    snprintf(p, sizeof p, "%sScr.abk", dir);
    bank_open(&G.scr, 31, p);
    snd_bank_load(bank > 0 ? bank : 1);
    snprintf(p, sizeof p, "%sStr.ast", dir);
    G.ast = fopen(p, "rb");
    if (G.ast) {
        uint8_t h[16];
        if (fread(h, 1, 16, G.ast) == 16 && !memcmp(h, "BIG4", 4)) {
            G.ast_hdr_len = (size_t)((uint32_t)h[12] << 24 | h[13] << 16 | h[14] << 8 | h[15]);
            G.ast_hdr = malloc(G.ast_hdr_len);
            fseek(G.ast, 0, SEEK_SET);
            if (fread(G.ast_hdr, 1, G.ast_hdr_len, G.ast) != G.ast_hdr_len) {
                free(G.ast_hdr);
                G.ast_hdr = NULL;
            }
        }
    }
    snprintf(p, sizeof p, "%smus_ctrl.mpf", dir);
    uint8_t *m = slurp(p, &n);
    snprintf(p, sizeof p, "%smus_str.mus", dir);
    SndPath *mp = m ? snd_path_open(m, n, p) : NULL;
    /* the track opened, PathFinder's ' ' timer task registered (first due 100 ticks on); the combat level's memory 0,
     * the
     * music not held */
    lock();
    G.music = mp;
    G.music_ticks = 0;
    G.music_pos = 0;
    G.music_acc = 0;
    G.music_on = 0;
    G.music_frac = 1.0f;
    G.music_due = G.music_ticks + 100;
    G.music_timer = mp != NULL;
    G.combat_last = 0;
    G.music_held = 0;
    G.music_last = -1;
    /* (below): the speech manager's hold cleared
     * (G.paused gates it: snd_speech.c); a stats screen with no movie after it
     * (1_21, 1_33, 1_41, 1_56, 1_81, 1_91) leaves its hold set until here */
    G.paused = 0;
    unlock();
    snd_speech_reset(); /* the speech manager emptied */
    snd_veh_reset();    /* (its vehicle list:, handles from 1) */
    music_start();
    return G.ubr.d ? 0 : -1;
}

/* ------------------------------------------------------------------ the checkpoint (eagl_ckpt.h)
 * the level restart's sound: the music stopped, off, no last event; the ambient
 * track gone (-12); the speech manager emptied; every SndLib voice stopped; the music's hold released; the mix stack
 * cleared. The level's banks stay loaded. */
void snd_restart(void) {
    snd_speech_reset();
    snd_veh_reset();
    lock();
    for (int i = 0; i < MAXV; i++)
        if (G.v[i].alive) voice_free(&G.v[i]);
    if (G.music) {
        snd_path_stop(G.music);
        snd_path_take_res(G.music, G.res);
        G.mcur[0] = G.mcur[1] = 0;
        if (G.music_held) snd_path_pause(G.music, 0);
    }
    G.music_on = 0;
    G.music_last = -1;
    G.music_held = 0;
    G.combat_last = 0;
    unlock();
    mix_reset();
    /* (-12; the volume is kept) */
    g_amb_handle = 0;
    G.amb = 0;
}
/* the async bank, the ambient track, its volume, the last music event */
void snd_ckpt_get(int *bank, uint32_t *amb, float *amb_vol, int *music) {
    *bank = g_ab.cur >= 0 ? g_ab.cur : G.lvl.d ? G.lvl.id : 1;
    *amb = G.amb;
    *amb_vol = G.amb_vol;
    *music = G.music_last;
}

void snd_level_free(void) {
    /* a running load waited for */
    ab_wait();
    g_ab.queued = -1;
    snd_speech_reset();
    snd_veh_reset();
    lock();
    for (int i = 0; i < MAXV; i++)
        if (G.v[i].alive) voice_free(&G.v[i]);
    /* the map closed */
    SndPath *mp = G.music;
    G.music = NULL;
    G.music_timer = 0;
    /* (its tracks: their residual) */
    if (mp) {
        snd_path_stop(mp);
        snd_path_take_res(mp, G.res);
        G.mcur[0] = G.mcur[1] = 0;
    }
    unlock();
    snd_path_close(mp);
    g_amb_handle = 0;
    G.amb = 0;
    if (G.scr.d) bank_close(&G.scr);
    if (G.lvl.d) bank_close(&G.lvl);
    g_ab.state = 0;
    g_ab.cur = -1;
    free(G.ubr.d);
    memset(&G.ubr, 0, sizeof G.ubr);
    free(G.bus.d);
    memset(&G.bus, 0, sizeof G.bus);
    G.nbs = 0;
    G.mix_cur = 0;
    snd_feed_drain(); /* the feeder no longer reads Str.ast */
    if (G.ast) fclose(G.ast);
    G.ast = NULL;
    free(G.ast_hdr);
    G.ast_hdr = NULL;
    G.ast_hdr_len = 0;
}
/* the level's teardown: snd_level_free,
 * then the level's side of the state as at the start-up (snd_init), the hooks the level set included; the output, the
 * volumes and the movie's side stay */
void snd_level_unload(void) {
    snd_level_free();
    lock();
    memset(G.dir, 0, sizeof G.dir);
    G.music_pos = 0;
    memset(G.mprev, 0, sizeof G.mprev);
    memset(G.mcur, 0, sizeof G.mcur);
    G.music_acc = 0;
    G.music_ticks = 0;
    G.music_due = 0;
    G.music_timer = 0;
    G.music_on = 0;
    G.music_count = 0;
    G.music_frac = 0;
    G.combat_last = 0;
    G.music_held = 0;
    G.music_last = -1;
    G.amb = 0;
    G.amb_vol = 1.0f;
    G.amb_pos_on = 0;
    memset(G.amb_pos, 0, sizeof G.amb_pos);
    memset(G.bs, 0, sizeof G.bs);
    G.nbs = 0;
    memset(G.mix_slot, 0, sizeof G.mix_slot);
    G.mix_cur = 0;
    G.rnd = NULL;
    G.rctx = NULL;
    g_sub_fn = NULL;
    G.fix_on = 0;
    G.fix_dist = 0;
    G.fix_az = 0;
    G.fix_veh = 0;
    memset(G.v, 0, sizeof G.v); /* (every voice freed above: their records as at the start) */
    G.next_handle = 0;          /* (the handles start again, as at the start-up)  */
    memset(G.lp, 0, sizeof G.lp);
    memset(G.lf, 0, sizeof G.lf);
    memset(G.lr, 0, sizeof G.lr);
    G.lf[2] = 1;
    G.lr[0] = 1;
    unlock();
}

/* (diagnostics) the voice manager since the last call: voices stolen, bank / stream / music-movie starts refused, the
 * most hardware (of 176) and software (of 12) records in use at once */
void snd_prof_voices(uint32_t *steal, uint32_t *fail, uint32_t *sfail, uint32_t *xfail, int *hw_max, int *sw_max) {
    lock();
    *steal = G.vr_steal;
    *fail = G.vr_fail;
    *sfail = G.vr_sfail;
    *xfail = G.vr_xfail;
    *hw_max = G.vr_hw_max;
    *sw_max = G.vr_sw_max;
    G.vr_steal = G.vr_fail = G.vr_sfail = G.vr_xfail = 0;
    int hw = 0, sw = 0;
    for (int i = 0; i < NVREC; i++)
        if (G.vrec[i].busy) {
            if (i < NHWV)
                hw++;
            else
                sw++;
        }
    G.vr_hw_max = hw;
    G.vr_sw_max = sw;
    unlock();
}

void snd_describe(SndLogFn log) {
    /* lines are formatted under the lock and logged after it: the log may write to the memory card */
    static char vl[MAXV][160];
    char l[160];
    int n = 0;
    lock();
    for (int i = 0; i < MAXV; i++)
        if (G.v[i].alive) {
            Voice *v = &G.v[i];
            snprintf(
                vl[n++], sizeof vl[0],
                "[snd] voice %u %s ch %d rate %d pitch %d vol %.2f gains %.3f %.3f%s; %s records %d, priority %d%s",
                (unsigned)v->handle, v->st ? "stream" : "bank", v->ch, v->rate, v->pitch, v->vol, v->tl, v->tr,
                v->sloop ? " loop" : "", v->hw ? "hardware" : "software", v->nrec,
                v->nrec ? G.vrec[v->rec[0]].prio : -1, v->dead ? " (refused)" : "");
        }
    int q = 0, node = G.music ? snd_path_node(G.music, &q) : -1;
    uint32_t pn = G.perf_n, pm = G.perf_mix, pw = G.perf_wait, po = G.perf_over;
    uint64_t ps = G.perf_sum;
    uint32_t pu = snd_feed_underruns();
    G.perf_wait = G.perf_mix = G.perf_over = G.perf_n = 0;
    G.perf_sum = 0;
    unlock();
    for (int i = 0; i < n; i++) log(vl[i]);
    snprintf(l, sizeof l, "[snd] %d voices; music node %d queued %d, combat level %d, last event %d%s; level bank %d",
             n, node, q, G.combat_last, G.music_last, G.music_held ? ", held" : "", G.lvl.id);
    log(l);
    snprintf(
        l, sizeof l,
        "[snd] mixer: %u buffers, mean %.0f us, max %u us, max lock wait %u us, %u late (> %u us), %u stream underruns",
        (unsigned)pn, pn ? (double)ps / pn : 0.0, (unsigned)pm, (unsigned)pw, (unsigned)po,
        (unsigned)(OUT_GRAIN * 1000000u / OUT_RATE), (unsigned)pu);
    log(l);
}
