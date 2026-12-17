/* AI hearing (see eagl_hear.h). Original GERA code. */
#include "ai/eagl_hear.h"
#include "core/step60.h"
#include "core/eagl_reset.h"
#include "ai/eagl_percept.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static EaglHearWorld W;
void eagl_hear_world(const EaglHearWorld *w) {
    if (w)
        W = *w;
    else
        memset(&W, 0, sizeof(W));
}

static void hearing_log(const char *fmt, ...) {
    if (!W.log) return;
    char b[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    W.log(b);
}
static const char *agent_name(const EaglAgent *a) {
    return a ? (a->name ? a->name : "?") : "none";
}

void eagl_hear_init(EaglHearing *h, EaglAgent *ai) {
    memset(h, 0, sizeof(*h));
    h->ai = ai;
    if (ai) ai->hear = h;
}

int eagl_hear_hostile(int listener_team, int src_team) { /* (listener +0xb4c, a byte) */
    int t = listener_team & 0xff, s = src_team;
    switch (t) {
        case 0: return s >= 1 && s <= 2;
        case 1: return s == 2;
        case 2: return s == 1;
        default: return 0;
    }
}

/* ---- the memory */
static float base_value(int kind) {
    switch (kind) {
        case 1: return 4.0f;
        case 3: return 5.0f;
        case 4: return 3.0f;
        case 5: return 2.0f;
        /* (2: 0) */
        case 6: return 6.0f;
        case 7: return 1.0f;
        default: return 0.0f;
    }
}
typedef struct {
    float pos[3];
    int kind;
    const EaglAgent *src;
    uint8_t on_net;
} Noise;                                         /* the static */
static int add(EaglHearing *h, const Noise *n) {
    for (int i = 0; i < EAGL_HEAR_N; i++) {
        EaglStim *e = &h->e[i];
        int fresh = !e->used;
        if (!fresh && !(e->rank == 0 && h->count == EAGL_HEAR_N)) continue; /* full: the rank-0 entry is replaced */
        e->used = 1;
        memcpy(e->pos, n->pos, 12);
        e->kind = n->kind;
        e->src = n->src;
        e->on_net = n->on_net;
        /* (+0x38 = 0 too) */
        e->rank = 0;
        e->told = 0;
        e->value = 0.0f;
        if (fresh) h->count++;
        return i;
    }
    return 0; /* (no slot: entry 0, unchanged) */
}
static void value(EaglHearing *h, int i) {
    EaglStim *e = &h->e[i];
    float v = base_value(e->kind); /* (x87, stored as a float) */
    e->value = v;
    if (!e->on_net && v > 2.0f) e->value = 2.0f;
    const float *p = h->ai->pos;                 /* the listener (+8 -> +0x10) */
    double dx = (double)p[0] - e->pos[0], dy = (double)p[1] - e->pos[1], dz = (double)p[2] - e->pos[2];
    float d = (float)((dx * dx + dy * dy) + dz * dz); /* (x87), rounded to float */
    float c = 10000.0f;
    if (!(d > c)) c = d;
    e->value = c * 9.999999747378752e-05f + e->value;
}
/* the CRT's qsort (Visual Studio 2003 library: median of three, CUTOFF 8, shortsort) */
static int cmp(const EaglStim *a, const EaglStim *b) {
    float d = a->value - b->value;
    if (0.0f > d) return -1;
    if (d > 0.0f) return 1;
    return 0;
}
static void swap_stims(EaglStim *a, EaglStim *b) {
    if (a != b) {
        EaglStim t = *a;
        *a = *b;
        *b = t;
    }
}
static void shortsort(EaglStim *lo, EaglStim *hi) {
    while (hi > lo) {
        EaglStim *max = lo;
        for (EaglStim *p = lo + 1; p <= hi; p++)
            if (cmp(p, max) > 0) max = p;
        swap_stims(max, hi);
        hi--;
    }
}
static void msvc_qsort(EaglStim *base, int num) {
    EaglStim *lostk[30], *histk[30];
    int stk = 0;
    if (num < 2) return;
    EaglStim *lo = base, *hi = base + (num - 1);
recurse:;
    int size = (int)(hi - lo) + 1;
    if (size <= 8)
        shortsort(lo, hi);
    else {
        EaglStim *mid = lo + size / 2;
        if (cmp(lo, mid) > 0) swap_stims(lo, mid);
        if (cmp(lo, hi) > 0) swap_stims(lo, hi);
        if (cmp(mid, hi) > 0) swap_stims(mid, hi);
        EaglStim *lg = lo, *hg = hi;
        for (;;) {
            if (mid > lg) {
                do lg++;
                while (lg < mid && cmp(lg, mid) <= 0);
            }
            if (mid <= lg) {
                do lg++;
                while (lg <= hi && cmp(lg, mid) <= 0);
            }
            do hg--;
            while (hg > mid && cmp(hg, mid) > 0);
            if (hg < lg) break;
            swap_stims(lg, hg);
            if (mid == hg) mid = lg;
        }
        hg++;
        if (mid < hg) {
            do hg--;
            while (hg > mid && cmp(hg, mid) == 0);
        }
        if (mid >= hg) {
            do hg--;
            while (hg > lo && cmp(hg, mid) == 0);
        }
        if (hg - lo >= hi - lg) {
            if (lo < hg) {
                lostk[stk] = lo;
                histk[stk] = hg;
                stk++;
            }
            if (lg < hi) {
                lo = lg;
                goto recurse;
            }
        } else {
            if (lg < hi) {
                lostk[stk] = lg;
                histk[stk] = hi;
                stk++;
            }
            if (lo < hg) {
                hi = hg;
                goto recurse;
            }
        }
    }
    if (--stk >= 0) {
        lo = lostk[stk];
        hi = histk[stk];
        goto recurse;
    }
}
static void sort(EaglHearing *h) {
    msvc_qsort(h->e, EAGL_HEAR_N);
    int r = 0;
    for (int i = 0; i < EAGL_HEAR_N; i++)
        if (h->e[i].used) {
            h->top = &h->e[i];
            h->e[i].rank = r++;
        } /* (no used entry: top unchanged) */
}
static void tell(EaglHearing *h, EaglStim *e) {
    if (h->ai->mode != 3) return;               /* AI */
    int id = (e->kind == 1 || e->kind == 3 || e->kind == 6) ? 0x22c : 0x22b;
    /* no object of the game handles 0x22b / 0x22c */
    static int n;
    if (++n <= 40)
        hearing_log(
            "hearing: %s reports a noise (kind %d, value %.2f) at (%.2f %.2f %.2f) from %s: telegram %#x (no handler)",
            agent_name(h->ai), e->kind, e->value, e->pos[0], e->pos[1], e->pos[2], agent_name(e->src), id);
    e->told = 1;
}
void eagl_hear_mode(EaglHearing *h, int old_mode, int mode) {
    (void)old_mode;
    if (h && h->top && mode == 3) tell(h, h->top);
}
/* GERA: a removed soldier's agent is freed, so no memory entry may keep pointing at it. The engine keeps the source's
 * value at +0x24 (no pointer to follow); GERA keeps the agent, read only by the hearing log (tell / hear) */
void eagl_hear_forget(const EaglAgent *gone) {
    if (!gone) return;
    for (EaglAgent *a = eagl_percept_agents(); a; a = a->next)
        if (a->hear)
            for (int i = 0; i < EAGL_HEAR_N; i++)
                if (a->hear->e[i].src == gone) a->hear->e[i].src = NULL;
}
void eagl_hear_step(EaglHearing *h, float vb) { /* (its dt argument is not read) */
    if (!h) return;
    /* (GERA, 60 fps) 0.01 a call is one update's fading: a step shorter than 2 v-blanks takes that fraction of it */
    const float fade = step_is_short(vb) ? 0.009999999776482582f * step_fraction(vb) : 0.009999999776482582f;
    for (int i = 0; i < EAGL_HEAR_N; i++) {
        EaglStim *e = &h->e[i];
        e->value = e->value - fade;
        if (e->value < 0.0f) {
            if (e->used) h->count--;
            e->value = 0.0f;
            e->used = 0;
            e->told = 0;
            if (h->top == e) h->top = NULL;
        }
    }
}

/* the component hears a noise */
static void hear(EaglHearing *h, int type, float radius, const float pos[3], EaglAgent *src, uint8_t on_net) {
    EaglAgent *ai = h->ai;
    if (src && !eagl_hear_hostile(ai->team, src->team & 0xff)) return; /* AI */
    float dx = ai->pos[0] - pos[0], dy = ai->pos[1] - pos[1], dz = ai->pos[2] - pos[2];
    float d2 = dx * dx + dy * dy + dz * dz;
    if (!(radius * radius > d2)) return;
    int kind;
    switch (type) {
        /* (src is never NULL here) */
        case 1: kind = (src && eagl_hear_hostile(ai->team, src->team & 0xff)) ? 6 : 5; break;
        case 2: kind = 4; break;
        case 3: kind = 3; break;
        case 4: kind = 7; break;
        case 0x65: kind = 2; break;
        default: kind = 1; break;
    }
    Noise n;
    memcpy(n.pos, pos, 12);
    n.kind = kind;
    n.src = src;
    n.on_net = on_net;
    int id = ((type >= 1 && type <= 4) || type == 0x66) ? 0x66 : 0x65;
    {
        static int k;
        if (++k <= 60)
            hearing_log("hearing: %s (mode %d) hears type %d at %.2f m (radius %.1f) from %s: message %#x",
                        agent_name(ai), ai->mode, type, (double)sqrtf(d2), radius, agent_name(src), id);
    }
    if (W.deliver) W.deliver(W.ctx, ai, id, src); /* AI, at once */
    int i = add(h, &n);
    value(h, i);
    sort(h);
    if (h->top && !h->top->told) tell(h, h->top);
}

#include "ai/eagl_npcsm.h"
void eagl_hear_noise(EaglAgent *src, const float pos[3], int type, float radius) {
#ifdef GERA_LOG
    eagl_wd_ai = "hearing: the broadcast";
    eagl_wd_ai_n++;
#endif
    uint8_t on_net = W.on_net ? (uint8_t)(W.on_net(W.ctx, pos) != 0) : 0; /* once */
    /* (the loop also skips an agent equal to an uninitialised stack slot: never an AI in practice) */
    for (EaglAgent *a = eagl_percept_agents(); a; a = a->next)
        if (a->kind == 0 && a->hear) hear(a->hear, type, radius, pos, src, on_net); /* NPC AIs only */
#ifdef GERA_LOG
    eagl_wd_ai = "hearing: done";
#endif
}

/* the level's teardown: the hearing's world host; every static of the level's as at the process start (eagl_reset.h) */
#define EAGL_HEAR_LEVEL_FREE_INIT(X) X(W)
#define EAGL_HEAR_LEVEL_FREE_ZERO(X)
LEVEL_STATE(EAGL_HEAR_LEVEL_FREE_INIT, EAGL_HEAR_LEVEL_FREE_ZERO)
void eagl_hear_level_free(void) {
    level_state_reset();
}
