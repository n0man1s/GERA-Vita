/* PathFinder 5 music player (see snd_path.h). Behaviour after the executable:
 *   map loader; node; event lookup (searched from the last event);
 *   branch choice; node walk; remap; advance;
 *   segment queueing -> PathTrackSndStream; scheduler (normal mode);
 *   event queue; action VM (BRANCHTO = case 4);
 *   volume fade; master volume; intensity; latency.
 * The scheduler runs in two modes: 'B' from SndLib's service thread every 10 ms (a
 * callback of) steps the fades and advances only beat-synced tracks (+8 bit 27); ' ' from the game's timer
 * task (every 5 ticks of the 100 Hz timer, run from the main loop's) runs
 * the event queue, steps the fades and advances the other tracks. The game's one track is never beat-synced
 * (leaves bit 27 clear and the maps have no action that sets it), so its segments and events only move on
 * the ' ' tick. The pause of every track (with track -1) sets, which stops both ticks. */
#include "audio/snd_path.h"
#include "audio/snd_out.h"
#include "audio/snd_stream.h"
#include "audio/snd_feed.h"
#include <stdlib.h>
#include <string.h>
#include "core/bytes.h"

void (*snd_path_trace)(int, int, uint32_t);

#define MAXQ  3  /* stream queue slots (3) */
#define MAXEV 16 /* event queue */

typedef struct {
    int node;        /* the segment node */
    int dur_ms;      /* table duration (slot[0]) */
    SndFeed *fd;     /* decoded ahead by the feeder (snd_feed.h) */
    uint32_t played; /* frames played */
} QSeg;

typedef struct {
    const uint8_t *ev; /* event record in the map */
    int nact, pos;
    uint32_t t0, t1; /* queued, last progress (ms) */
    uint8_t done[32];
} QEvent;

typedef struct {
    int active;
    int node;        /* +4 current node, -1 none */
    int repeat_node; /* +6 */
    int repeat_cnt;  /* +8 bits 16..19 (4-bit signed) */
    int intensity;   /* +1 */
    int latency;     /* +8 low 16 bits */
    int master;      /* +2, 0..100 */
    int vol;         /* +3, 0..127 target volume */
    int stream_vol;  /* the stream's volume (PathTrackSndStream +0x14) */
    int section;     /* +0x34 section node, -1 none */
    int paused;      /* +8 bit 25 */
    int beat;        /* +8 bit 27: beat-synced (advanced by the 'B' tick); never set for the game's track */
    /* volume fade (+0x10 start, +0x14 ms, +0x18 from, +0x19 curve, +0x1a to) */
    int fade_on, fade_from, fade_to, fade_curve;
    uint32_t fade_t0, fade_ms;
    QSeg q[MAXQ];
    int nq;
    /* the playing segment's last frame (before the stream volume) and that volume: each segment is a SndLib software
     * stream, whose stop or end leaves last x gain in the software mix's de-click residual */
    float last[2], last_g;
} Track;

struct SndPath {
    uint8_t *d;
    size_t n;
    int nnodes, nevents, bank;
    uint32_t off[9];
    char mus[512];
    FILE *mf;
    long mus_len;
    int rate;
    uint32_t now;
    Track trk[24];
    int gpause; /* every track paused; no tick runs */
    QEvent evq[MAXEV];
    int nev;
    float buf[2 * 1024];
    float res[2]; /* the residual of the segments stopped since snd_path_take_res */
};

/* ------------------------------------------------------------------ map access */
static const uint8_t *node(const SndPath *p, int i)
{
    if (i < 0 || i > p->nnodes) return NULL;
    size_t a = (size_t)rd16s(p->d + p->off[0] + 2 * (size_t)i) * 4;
    return a + 0x20 <= p->n ? p->d + a : NULL;
}
static int nkind(const uint8_t *n) {
    return rd16s(n);
}
static int nslot(const uint8_t *n) {
    return n[2] & 0x1f;
}
static int nsection(const uint8_t *n) {
    return (int)(rd32(n) >> 21 & 0x3f);
}
static int nbranches(const uint8_t *n) {
    return (int)(rd32(n + 4) >> 12 & 0x1f);
}

static int seg_info(const SndPath *p, int idx, uint32_t *off, uint32_t *ms)
{
    const uint8_t *n = node(p, idx);
    if (!n || nkind(n) <= 0) return -1;
    size_t a = p->off[8] + 8 * (size_t)(nkind(n) - 1);
    if (a + 8 > p->n) return -1;
    *off = rd32(p->d + a);
    *ms = rd32(p->d + a + 4);
    return 0;
}

static int remap(const SndPath *p, int cur, int x)
{
    if (cur < 0) return x;
    const uint8_t *n = node(p, cur);
    if (!n || !n[4]) return x;
    const uint8_t *t = p->d + p->off[5] + (size_t)n[4] * 4;
    int lo = (int)rd32(t - 4), hi = (int)rd32(t);
    for (int k = lo; k < hi; k++) {
        uint32_t w = rd32(p->d + (size_t)k * 4);
        if ((int)((int32_t)w >> 16) == x) x = (int)(w & 0xffff);
    }
    return x;
}

static int closest(const uint8_t *br, int nb, int v)
{
    if (nb < 1) return -1;
    int best = 0x7f;
    const uint8_t *pick = br;
    for (int k = 0; k < nb; k++, br += 4) {
        int a = (int8_t)br[0] - v, b = (int8_t)br[1] - v;
        if (a < 0) a = -a;
        if (b < 0) b = -b;
        if (b <= a) a = b;
        if (a < best) {
            pick = br;
            best = a;
        }
    }
    return pick[2] | pick[3] << 8; /* unsigned 16 (0xffff = no node) */
}

static int branch(SndPath *p, int idx, int v, int commit)
{
    if (idx < 0) return -1;
    const uint8_t *n = node(p, idx);
    if (!n) return -1;
    Track *t = &p->trk[nslot(n)];
    if (t->repeat_node == idx) {
        int cnt = t->repeat_cnt;
        v = (cnt & 0xff) & 0x7f;
        if ((int32_t)(rd32(n) & 0xf8000000) > 0 && commit) {
            t->repeat_cnt = ((cnt - 1) << 28) >> 28;
            if (cnt == 0) t->repeat_node = -1;
        }
    }
    int nb = nbranches(n);
    const uint8_t *br = n + 0x10;
    for (int k = 0; k < nb; k++) {
        if ((int8_t)br[4 * k] <= v && v <= (int8_t)br[4 * k + 1]) {
            int tgt = rd16s(br + 4 * k + 2);
            if (tgt >= 0) return tgt;
            break;
        }
    }
    return closest(br, nb, v);
}

static uint32_t path_rand(void) /* a 192-bit add-with-carry generator */
{
    static uint32_t s[6] = { 0, 0, 0, 0, 0, 0 }; /* .. (zero-initialised data) */
    uint32_t a = s[4] + s[5], c = (a < s[5]) || (a < s[4]);
    uint32_t b = a + c + s[3];
    uint32_t c2 = b < s[3];
    uint32_t d = b + c2 + s[2];
    uint32_t c3 = d < s[2];
    uint32_t e = d + c3 + s[1];
    uint32_t c4 = e < s[1];
    s[0] = s[0] + e + c4;
    s[5]++;
    s[1] = e;
    s[2] = d;
    s[3] = b;
    s[4] = a;
    if (s[5] == 0 && ++s[4] == 0 && ++s[3] == 0 && ++s[2] == 0 && ++s[1] == 0) s[0]++;
    return s[0];
}

static int walk(SndPath *p, int cur, int next, int v, int commit)
{
    if (next < 0) return -1;
    int i = remap(p, cur, next);
    const uint8_t *n;
    while (i >= 0 && (n = node(p, i)) != NULL) {
        int k = nkind(n);
        if (k > 0) return remap(p, cur, i);
        Track *t = &p->trk[nslot(n)];
        int u = v;
        if (commit) {
            if (k == 0) {
                t->section = i;
                if ((rd32(n + 4) & 0xe0000) == 0x20000) u = (int)(path_rand() & 0x7f);
            } else if (k == -1) {
                uint32_t w = rd32(n);
                if ((w & 0xf8000000) && i != t->repeat_node) {
                    t->repeat_node = i;
                    t->repeat_cnt = ((int32_t)(((int32_t)w >> 11) & 0xf0000) << 12) >> 28;
                }
            } else if (k == -2) {
                u = (int)(path_rand() & 0x7f);
            }
            /* k == -3 (event node) does not occur in the game's maps */
        }
        i = branch(p, i, u, commit);
        if (i < 0) return -1;
        i = remap(p, cur, i);
    }
    return -1;
}

/* ------------------------------------------------------------------ the stream player */
static void q_drop(Track *t, int k) {
    snd_feed_close(t->q[k].fd);
    memmove(&t->q[k], &t->q[k + 1], (size_t)(t->nq - k - 1) * sizeof t->q[0]);
    t->nq--;
}
/* the playing segment stopped (a cut): its last frame x its volume into the residual; a segment
 * that has not played has no frame */
static void seg_cut(SndPath *p, Track *t) {
    if (t->nq && t->q[0].played) {
        snd_declick_add(&p->res[0], t->last_g, t->last[0]);
        snd_declick_add(&p->res[1], t->last_g, t->last[1]);
    }
    t->last[0] = t->last[1] = 0;
}
void snd_path_take_res(SndPath *p, float res[2]) {
    if (!p) return;
    res[0] += p->res[0];
    res[1] += p->res[1];
    p->res[0] = p->res[1] = 0;
}

/* PathTrackSndStream +0x3c, refreshed by its update before each tick: no segment may be waiting
 * to start, and the playing one must be fully buffered (a 5 s stream buffer). */
#define BUFFER_MS 5000
static uint32_t seg_left_ms(const SndPath *p, const QSeg *s) {
    uint32_t played = (uint32_t)((uint64_t)s->played * 1000 / (uint32_t)p->rate);
    return (uint32_t)s->dur_ms > played ? (uint32_t)s->dur_ms - played : 0;
}
static int can_queue(const SndPath *p, const Track *t) {
    if (t->nq == 0) return 1;
    if (t->nq >= 2 || t->nq >= MAXQ) return 0;
    return seg_left_ms(p, &t->q[0]) <= BUFFER_MS;
}

static uint32_t remaining_ms(const SndPath *p, const Track *t)
{
    uint32_t r = 0;
    for (int k = 0; k < t->nq; k++) r += seg_left_ms(p, &t->q[k]);
    return r;
}

static int play_node(SndPath *p, Track *t)
{
    if (t->node < 0) {
        t->node = -1;
        t->section = -1;
        return 0;
    }
    const uint8_t *n = node(p, t->node);
    t->section = (int)(rd32(n + 8) & 0xffff);
    uint32_t off, ms;
    if (seg_info(p, t->node, &off, &ms) < 0 || !p->mf || t->nq >= MAXQ) return -1;
    long at = (long)off * 128;
    if (at >= p->mus_len) return -1;
    SndFeed *fd = snd_feed_new(p->mf, at, p->mus_len - at, 0); /* opened and decoded by the feeder */
    if (!fd) return -1;
    QSeg *s = &t->q[t->nq++];
    s->node = t->node;
    s->dur_ms = (int)ms;
    s->fd = fd;
    s->played = 0;
    if (snd_path_trace) snd_path_trace((int)(t - p->trk), t->node, p->now);
    return 0;
}

static void advance(SndPath *p, Track *t)
{
    if (t->node < 0) return;
    Track save = *t;
    int nxt = branch(p, t->node, t->intensity, 1);
    if (nxt >= 0) nxt = walk(p, t->node, nxt, t->intensity, 1);
    t->node = nxt;
    if (play_node(p, t) < 0) {
        QSeg q[MAXQ];
        int nq = t->nq;
        memcpy(q, t->q, sizeof q);
        *t = save;
        memcpy(t->q, q, sizeof q);
        t->nq = nq;
    }
}

/* ------------------------------------------------------------------ events */
static const uint8_t *find_event(const SndPath *p, uint32_t id)
{
    for (int k = p->nevents - 1; k >= 0; k--) {
        const uint8_t *e = p->d + (size_t)rd16s(p->d + p->off[2] + 2 * (size_t)k) * 4;
        if ((rd32(e + 0xc) & 0xffffff) == id) return e;
    }
    return NULL;
}

static uint32_t operand(int v, int type) /* for the operand types the maps use (3 = constant) */
{
    (void)type;
    return (uint32_t)v;
}

/* BRANCHTO (case 4). Returns 1 when done. */
static int act_branchto(SndPath *p, const uint8_t *a) {
    uint32_t a1 = rd32(a + 4), a2 = rd32(a + 8);
    Track *t = &p->trk[0]; /* track mask a0: slot 0 */
    int target = (int)operand(rd16s(a + 8), a1 >> 16 & 3);
    int section = (int)operand((int8_t)(a2 >> 16), a1 >> 18 & 3);
    if (target < -1 || target > p->nnodes) target = -1;
    const uint8_t *tn = target >= 1 ? node(p, target) : NULL;
    if (tn && nslot(tn) != 0) return 0;
    if (section >= 0 && target >= 0) { /* the target-th section node of that section */
        int k, cnt = target;
        for (k = 0; k < p->nnodes; k++) {
            const uint8_t *n = node(p, k);
            if (n && nsection(n) == section && nkind(n) == 0) {
                if (--cnt == 0) {
                    target = k;
                    break;
                } /* note: cnt 0 never matches (as the engine) */
            }
        }
        if (k >= p->nnodes) target = -1;
    }
    int cur = t->node;
    if (a2 & 0x1000000) { /* stop first */
        seg_cut(p, t);
        while (t->nq) q_drop(t, 0);
        t->node = -1;
    }
    if (!can_queue(p, t)) return 0;
    Track save = *t;
    t->node = walk(p, cur, target, t->intensity, 1);
    t->active = 1;
    if (play_node(p, t) >= 0 && t->node >= 0) return 1;
    QSeg q[MAXQ];
    int nq = t->nq;
    memcpy(q, t->q, sizeof q);
    *t = save;
    memcpy(t->q, q, sizeof q);
    t->nq = nq;
    return 0;
}

static int run_event(SndPath *p, QEvent *e)
{
    int progress = 0;
    if (p->now < e->t1) return 0;
    while (e->pos < e->nact) {
        const uint8_t *a = e->ev + 0x14 + 12 * (size_t)e->pos;
        int type = (int)(rd32(a + 4) >> 8 & 0x7f);
        int ok = 1;
        if (!e->done[e->pos & 31]) {
            if (type == 4) ok = act_branchto(p, a);
            /* other action types do not occur in the game's maps */
            if (ok) e->done[e->pos & 31] = 1;
        }
        if (!ok) return progress;
        progress++;
        e->pos++;
        e->t1 = p->now;
    }
    return progress;
}

static int run_events(SndPath *p)
{
    int progress = 0;
    for (int i = 0; i < p->nev; i++) {
        QEvent *e = &p->evq[i];
        int remove = e->pos >= e->nact;
        uint32_t tmo = rd32(e->ev + 4);
        if (tmo && e->t0 + tmo < p->now) remove = 1;
        if (!remove)
            progress += run_event(p, e);
        else {
            memmove(e, e + 1, (size_t)(p->nev - i - 1) * sizeof *e);
            p->nev--;
            i--;
        }
    }
    return progress;
}

int snd_path_event(SndPath *p, uint32_t code)
{
    if (!p) return -1;
    if (!((code & 0xf000000) & (0x1000000u << (p->bank & 31)))) return -8;
    const uint8_t *e = find_event(p, code & 0xffffff);
    if (!e) return -8;
    if (e[0x12] & 2) return -0x12;
    if (p->nev >= MAXEV) return -0xd;
    QEvent *q = &p->evq[p->nev++];
    memset(q, 0, sizeof *q);
    q->ev = e;
    q->nact = e[0xf];
    q->t0 = q->t1 = p->now;
    return 0;
}

void snd_path_flush(SndPath *p) {
    if (p) p->nev = 0;
}

/* ------------------------------------------------------------------ control */
static void apply_volume(Track *t, int v) {
    t->stream_vol = v < 0 ? 0 : v > 127 ? 127 : v;
}

void snd_path_intensity(SndPath *p, int v) {
    if (p && v >= 0 && v < 0x80)
        for (int i = 0; i < 24; i++) p->trk[i].intensity = v;
}
void snd_path_latency(SndPath *p, int ms) {
    if (p)
        for (int i = 0; i < 24; i++) p->trk[i].latency = ms & 0xffff;
}
void snd_path_master(SndPath *p, int v)
{
    if (!p) return;
    if (v > 100) v = 100;
    if (v < 0) v = 0;
    for (int i = 0; i < 24; i++) {
        Track *t = &p->trk[i];
        t->master = v;
        if (!t->fade_on) apply_volume(t, t->vol * v / 100);
    }
}
void snd_path_fade(SndPath *p, int v, int ms, int curve)
{
    if (!p) return;
    for (int i = 0; i < 24; i++) {
        Track *t = &p->trk[i];
        t->fade_t0 = p->now;
        t->fade_ms = (uint32_t)ms & 0xffff;
        t->fade_curve = curve;
        t->fade_from = t->stream_vol;
        t->fade_to = (int8_t)v;
        t->vol = (int8_t)v;
        t->fade_on = 1;
    }
}
/* (GERA, no original counterpart) the tracks' volume set as a fade to v would leave it, without starting a fade: a
 * running fade keeps its start, length and curve and now ends at v. The volume reaches the stream on the next
 * snd_path_master (not fading) or the fade's next step. */
void snd_path_base(SndPath *p, int v)
{
    if (!p) return;
    for (int i = 0; i < 24; i++) {
        Track *t = &p->trk[i];
        t->vol = (int8_t)v;
        if (t->fade_on) t->fade_to = (int8_t)v;
    }
}
void snd_path_pause(SndPath *p, int on)
{
    if (!p) return;
    p->gpause = on != 0;
    for (int i = 0; i < 24; i++) p->trk[i].paused = on != 0;
}
void snd_path_stop(SndPath *p)
{
    if (!p) return;
    for (int i = 0; i < 24; i++) {
        Track *t = &p->trk[i];
        seg_cut(p, t);
        while (t->nq) q_drop(t, 0);
        t->node = -1;
    }
}

static void fade_step(SndPath *p, Track *t)
{
    float diff = (float)(t->fade_to - t->fade_from);
    int up = diff >= 0.0f;
    float x = t->fade_ms ? (float)(p->now - t->fade_t0) / (float)t->fade_ms : 1.0f;
    if (x < 1.0f) {
        if (up) x = 1.0f - x;
        float f;
        if (t->fade_curve == 1)
            f = 1.0f - x;
        else if (t->fade_curve == 2)
            f = 1.0f - x * x;
        else if (t->fade_curve == 3)
            f = 1.0f / x * 0.0f; /* not used by the game */
        else
            f = -1.0f;
        float lo = (float)(t->fade_to < t->fade_from ? t->fade_to : t->fade_from);
        if (diff < 0) diff = -diff;
        if (f >= 0.0f && f <= 1.0f) apply_volume(t, (int)((f * diff + lo) * (float)t->master * 0.01f));
    } else {
        apply_volume(t, t->fade_to * t->master / 100);
        t->fade_on = 0;
    }
}

static void schedule(SndPath *p, int b) /* b: the 'B' mode */
{
    if (!b) run_events(p); /* ' ' only: the event queue first */
    for (int i = 0; i < 24; i++) {
        Track *t = &p->trk[i];
        if (!t->active) continue;
        int playing = t->node >= 0 && t->section >= 0;
        if (playing && t->fade_on) fade_step(p, t); /* both modes */
        /* the advance: beat-synced tracks on 'B', the others on ' ' (+0x40 == 0: queued audio left <= latency) */
        if (t->beat == b && playing && !t->paused && can_queue(p, t) && remaining_ms(p, t) <= (uint32_t)t->latency)
            advance(p, t);
    }
    if (!b)
        while (run_events(p)) {
        }
}
void snd_path_tick_fast(SndPath *p, uint32_t now)
{
    if (!p || p->gpause) return;
    p->now = now;
    schedule(p, 1);
}
void snd_path_tick_main(SndPath *p, uint32_t now)
{
    if (!p || p->gpause) return;
    p->now = now;
    schedule(p, 0);
}

/* ------------------------------------------------------------------ rendering */
int snd_path_rate(const SndPath *p) {
    return p ? p->rate : 44100;
}

int snd_path_render(SndPath *p, float *out, int n) {
    if (!p) return 0;
    int any = 0;
    for (int i = 0; i < 24; i++) {
        Track *t = &p->trk[i];
        if (!t->nq || t->paused) continue;
        float g = (float)t->stream_vol * (1.0f / 127.0f);
        int done = 0;
        while (done < n && t->nq) {
            QSeg *s = &t->q[0];
            int want = n - done;
            if (want > 1024) want = 1024;
            int ch = snd_feed_channels(s->fd);
            if (ch < 0) {
                q_drop(t, 0);
                continue;
            } /* the segment could not be opened */
            int got = snd_feed_read(s->fd, p->buf, want);
            if (ch == 1)
                for (int k = 0; k < got; k++) {
                    out[2 * (done + k)] += p->buf[k] * g;
                    out[2 * (done + k) + 1] += p->buf[k] * g;
                }
            else
                for (int k = 0; k < got; k++) {
                    out[2 * (done + k)] += p->buf[2 * k] * g;
                    out[2 * (done + k) + 1] += p->buf[2 * k + 1] * g;
                }
            if (got > 0) {
                t->last[0] = p->buf[(got - 1) * ch];
                t->last[1] = p->buf[(got - 1) * ch + ch - 1];
                t->last_g = g;
            }
            s->played += (uint32_t)got;
            done += got;
            if (got < want) {
                if (!snd_feed_ended(s->fd)) break; /* not decoded yet (an underrun): wait for the feeder */
                /* its end: a residual only when it ended with the previous render (else its last block
                 * was zero-padded) */
                if (done > 0) t->last[0] = t->last[1] = 0;
                seg_cut(p, t);
                q_drop(t, 0); /* gapless: the next queued segment continues */
            }
        }
        if (done) any = 1;
    }
    return any ? n : 0;
}

/* the SndLib voices the tracks' streams hold (the voice manager): each playing track's current segment, once
 * its header is in, takes one voice per channel of its header; a paused track keeps them */
int snd_path_channels(const SndPath *p) {
    if (!p) return 0;
    int n = 0;
    for (int i = 0; i < 24; i++) {
        const Track *t = &p->trk[i];
        if (!t->nq || snd_feed_channels(t->q[0].fd) <= 0) continue;
        n += snd_feed_header(t->q[0].fd)->channels;
    }
    return n;
}

int snd_path_node(const SndPath *p, int *queued) {
    if (queued) *queued = p ? p->trk[0].nq : 0;
    return p ? p->trk[0].node : -1;
}

/* ------------------------------------------------------------------ open / close */
SndPath *snd_path_open(uint8_t *d, size_t n, const char *mus)
{
    if (!d || n < 0x38 || memcmp(d, "xDFP", 4) || d[4] != 5 || d[5] != 0) {
        free(d);
        return NULL;
    }
    SndPath *p = calloc(1, sizeof *p);
    p->d = d;
    p->n = n;
    p->bank = d[0xc];
    p->nevents = d[0xf];
    p->nnodes = d[0x12] | d[0x13] << 8;
    for (int i = 0; i < 9; i++) p->off[i] = rd32(d + 0x14 + 4 * i);
    snprintf(p->mus, sizeof p->mus, "%s", mus);
    p->mf = fopen(mus, "rb");
    if (p->mf) {
        fseek(p->mf, 0, SEEK_END);
        p->mus_len = ftell(p->mf);
    }
    p->rate = 44100;
    if (p->mf) {
        SndStream *s = snd_stream_open_file(p->mf, 0, p->mus_len);
        if (s) {
            p->rate = snd_stream_header(s)->rate;
            snd_stream_close(s);
        }
    }
    for (int i = 0; i < 24; i++) { /* track defaults */
        Track *t = &p->trk[i];
        t->node = -1;
        t->repeat_node = -1;
        t->section = -1;
        t->vol = 0x7f;
        t->master = 100;
        t->stream_vol = 0x7f;
        t->latency = 750;
    }
    p->trk[0].active = 1; /* the game opens one track: 0x11000001 */
    return p;
}

void snd_path_close(SndPath *p) {
    if (!p) return;
    snd_path_stop(p);
    snd_feed_drain(); /* the feeder no longer reads the file */
    if (p->mf) fclose(p->mf);
    free(p->d);
    free(p);
}
