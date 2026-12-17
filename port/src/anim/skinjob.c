/* GERA: the soldiers' skin stage on a worker thread. See skinjob.h. */
#include "anim/skinjob.h"
#include <stdlib.h>
#include <string.h>

#define SKJ_SLOTS 24 /* (a fight has up to ~10 soldiers; more: the rest on the main thread) */
#ifdef SKJ_TEST_HOOK /* (tools/tests/skinjob_test.c only: delays in the worker, a broken copy) */
int skj_test_hook(int where);
#endif
typedef struct {
    int st;   /* see skinjob.h */
    SkjReq r; /* the request as submitted (its targets: the main thread's buffers) */
    /* each mesh's rows / methods */
    uint32_t rows[SKJ_NMESH];
    int nm[SKJ_NMESH];
    float (*W)[16], (*S)[16]; /* the slot's own copies and results */
    float (*pal[SKJ_NMESH])[4];
    uint32_t *off[SKJ_NMESH];
    /* their sizes (grown by skj_submit while the slot is free;
     * a buffer handed over at the sync is replaced by the target's, of the request's size) */
    int capW, capS, capnm[SKJ_NMESH];
    uint32_t caprows[SKJ_NMESH];
} SkjSlot;

int skj_on;
int skj_swap_off;
SkjStats skj_stats;
static SkjSlot g_slot[SKJ_SLOTS];
static int g_used;  /* (main) slots 0 .. g_used - 1 may hold this frame's requests */
static int g_pub;   /* (atomic) the worker scans slots below this */
static int g_ready; /* skj_reset ran for the level */
static void (*g_kick)(void), (*g_yield)(void);
static uint64_t (*g_clock)(void);

void skj_set_hooks(void (*kick)(void), void (*yield)(void), uint64_t (*clock)(void)) {
    g_kick = kick;
    g_yield = yield;
    g_clock = clock;
}

static void stage(const SkjReq *r, int with_opt) {
    eagl_skin_matrices(r->ib, r->W, r->nb, r->S);
    for (int k = 0; k < SKJ_NMESH; k++)
        if (r->mesh[k].m && (with_opt || !r->mesh[k].opt))
            eagl_skin_palettes(r->mesh[k].m, (const float (*)[16])r->S, r->nb, r->mesh[k].pal, r->mesh[k].off);
}
void skj_stage(const SkjReq *r) {
    stage(r, 0);
}

/* the slot's request with its own buffers in place of the targets */
static void slot_run(SkjSlot *s) {
    SkjReq w = s->r;
    w.W = (const float (*)[16])s->W;
    w.S = s->S;
    for (int k = 0; k < SKJ_NMESH; k++) {
        w.mesh[k].pal = s->pal[k];
        w.mesh[k].off = s->off[k];
    }
#ifdef SKJ_TEST_HOOK
    skj_test_hook(0);
#endif
    stage(&w, 1);
#ifdef SKJ_TEST_HOOK
    skj_test_hook(1);
#endif
}

int skj_work(void) {
    int n = 0, any;
    do {
        any = 0;
        int pub = __atomic_load_n(&g_pub, __ATOMIC_ACQUIRE);
        for (int j = 0; j < pub && j < SKJ_SLOTS; j++) {
            SkjSlot *s = &g_slot[j];
            int e = 1;
            if (!__atomic_compare_exchange_n(&s->st, &e, 2, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) continue;
            slot_run(s);
            e = 2;
            if (!__atomic_compare_exchange_n(&s->st, &e, 3, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
                __atomic_store_n(&s->st, 0, __ATOMIC_RELEASE); /* (5) abandoned: discarded, the slot free again */
            n++;
            any = 1;
        }
    } while (any);
    return n;
}

/* (main thread, slot free: the worker is out of it) the slot's buffers at least this big */
static int grow(void **p, size_t need, size_t *have_bytes) {
    if (need <= *have_bytes) return 1;
    void *q = realloc(*p, need);
    if (!q) return 0;
    *p = q;
    *have_bytes = need;
    return 1;
}
static int slot_fit(SkjSlot *s, int nb, const uint32_t *rows, const int *nm) {
    size_t b;
    b = (size_t)s->capW * 64;
    if (!grow((void **)&s->W, (size_t)nb * 64, &b)) return 0;
    if (nb > s->capW) s->capW = nb;
    b = (size_t)s->capS * 64;
    if (!grow((void **)&s->S, (size_t)nb * 64, &b)) return 0;
    if (nb > s->capS) s->capS = nb;
    for (int k = 0; k < SKJ_NMESH; k++) {
        b = (size_t)s->caprows[k] * 16;
        if (!grow((void **)&s->pal[k], (size_t)(rows[k] ? rows[k] : 1) * 16, &b)) return 0;
        if (rows[k] > s->caprows[k]) s->caprows[k] = rows[k] ? rows[k] : 1;
        b = (size_t)s->capnm[k] * sizeof(uint32_t);
        if (!grow((void **)&s->off[k], (size_t)(nm[k] ? nm[k] : 1) * sizeof(uint32_t), &b)) return 0;
        if (nm[k] > s->capnm[k]) s->capnm[k] = nm[k] ? nm[k] : 1;
    }
    return 1;
}

int skj_submit(const SkjReq *r) {
    uint64_t t0 = g_clock ? g_clock() : 0;
    int ok = 0;
    for (int k = 0; k < SKJ_NMESH; k++)
        if (r->mesh[k].opt && r->mesh[k].done) *r->mesh[k].done = 0;
    if (!skj_on || !g_kick || !g_ready || r->nb <= 0 || r->nb > 1024) goto out;
    uint32_t rows[SKJ_NMESH] = { 0 };
    int nm[SKJ_NMESH] = { 0 };
    for (int k = 0; k < SKJ_NMESH; k++)
        if (r->mesh[k].m) {
            rows[k] = eagl_skin_palette_rows(r->mesh[k].m);
            nm[k] = r->mesh[k].m->nrm_;
        }
    int j = 0;
    for (; j < SKJ_SLOTS; j++) {
        int st = __atomic_load_n(&g_slot[j].st, __ATOMIC_ACQUIRE);
        if (st == 0) break;
        if (st == 5) skj_stats.slots_busy++;
    }
    if (j == SKJ_SLOTS) goto out;
    SkjSlot *s = &g_slot[j];
    if (!slot_fit(s, r->nb, rows, nm)) goto out;
    s->r = *r;
    memcpy(s->W, r->W, (size_t)r->nb * 64);
    /* (the main thread's take-over at the sync uses the copy too) */
    s->r.W = (const float (*)[16])s->W;
    memcpy(s->rows, rows, sizeof rows);
    memcpy(s->nm, nm, sizeof nm);
    __atomic_store_n(&s->st, 1, __ATOMIC_RELEASE);
    if (j + 1 > g_used) g_used = j + 1;
    if (j + 1 > __atomic_load_n(&g_pub, __ATOMIC_RELAXED)) __atomic_store_n(&g_pub, j + 1, __ATOMIC_RELEASE);
    g_kick();
    skj_stats.queued++;
    ok = 1;
out:
    if (!ok) skj_stats.not_queued++;
    if (g_clock) skj_stats.submit_us += g_clock() - t0;
    return ok;
}

/* a finished slot's results into place. Where the request names the fields that hold its targets and they
 * still hold them, the slot's buffers are handed over: the field gets the slot's buffer (written whole by the stage:
 * eagl_skin_matrices every joint, eagl_skin_palettes every row below rows and every method's offset), the slot gets the
 * target's old buffer, sized for this request (rows / nm / nb), as its own. Otherwise (no fields, a field changed, or
 * skj_swap_off) the bytes are copied as before. Either way the target then reads the same bytes. */
static void slot_take(SkjSlot *s) {
    int swap = !skj_swap_off;
    if (swap && s->r.Sp && *s->r.Sp == s->r.S && s->r.nb > 0) {
        float (*t)[16] = *s->r.Sp;
        *s->r.Sp = s->S;
        s->S = t;
        s->capS = s->r.nb;
#ifdef SKJ_TEST_HOOK
        /* (negative control: the slot keeps the buffer it gave away) */
        if (skj_test_hook(20) == 4) s->S = *s->r.Sp;
#endif
        skj_stats.handed++;
    } else {
        memcpy(s->r.S, s->S, (size_t)s->r.nb * 64);
        skj_stats.copied++;
    }
    for (int k = 0; k < SKJ_NMESH; k++)
        if (s->r.mesh[k].m) {
            SkjMesh *q = &s->r.mesh[k];
#ifdef SKJ_TEST_HOOK
            {
                int b = skj_test_hook(10 + k); /* (negative controls: 1 nothing copied, 2 "done" without the copy) */
                if (b == 2 && q->opt && q->done) *q->done = 1;
                if (b) continue;
            }
#endif
            if (swap && q->palp && q->offp && *q->palp == q->pal && *q->offp == q->off && s->rows[k] && s->nm[k]) {
                float (*tp)[4] = *q->palp;
                uint32_t *to = *q->offp;
                *q->palp = s->pal[k];
                *q->offp = s->off[k];
                s->pal[k] = tp;
                s->off[k] = to;
                s->caprows[k] = s->rows[k];
                s->capnm[k] = s->nm[k];
                skj_stats.handed++;
            } else {
                memcpy(q->pal, s->pal[k], (size_t)s->rows[k] * 16);
                memcpy(q->off, s->off[k], (size_t)s->nm[k] * sizeof(uint32_t));
                skj_stats.copied++;
            }
            if (q->opt && q->done) *q->done = 1;
        }
}
/* one slot of this frame's at a sync: 1 when it held a request (now in place) */
static int slot_sync(SkjSlot *s) {
    for (;;) {
        int st = __atomic_load_n(&s->st, __ATOMIC_ACQUIRE);
        if (st == 1) { /* not reached: here */
            int e = 1;
            if (!__atomic_compare_exchange_n(&s->st, &e, 4, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) continue;
            skj_stage(&s->r);
            __atomic_store_n(&s->st, 0, __ATOMIC_RELEASE);
            skj_stats.main_queued++;
            return 1;
        } else if (st == 2) { /* the worker's now: taken over, never waited for */
            int e = 2;
            if (!__atomic_compare_exchange_n(&s->st, &e, 5, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) continue;
            skj_stage(&s->r); /* (the worker frees the slot when it is out of it) */
            skj_stats.main_running++;
            return 1;
        } else if (st == 3) { /* done: its results into place */
            slot_take(s);
            __atomic_store_n(&s->st, 0, __ATOMIC_RELEASE);
            skj_stats.by_worker++;
            return 1;
        }
        /* (0: not this frame's, or already put in place; 5: an earlier
         * frame's, abandoned) */
        return 0;
    }
}
void skj_sync(void) {
    if (!g_used) return;
    uint64_t t0 = g_clock ? g_clock() : 0;
    for (int j = 0; j < g_used; j++) slot_sync(&g_slot[j]);
    g_used = 0;
    if (g_clock) skj_stats.sync_us += g_clock() - t0;
}
/* the one request of this frame whose S target is S. A slot's r is written only by skj_submit while the slot
 * is free and read here only while it holds this frame's request (1 / 2 / 3: the worker never writes r), so r.S is
 * stable to compare. Once put in place the slot is free (0) or abandoned (5) and the later full sync passes it by. */
void skj_sync_target(const void *S) {
    if (!g_used || !S) return;
    uint64_t t0 = g_clock ? g_clock() : 0;
    for (int j = 0; j < g_used; j++) {
        SkjSlot *s = &g_slot[j];
        int st = __atomic_load_n(&s->st, __ATOMIC_ACQUIRE);
        if ((st == 1 || st == 2 || st == 3) && (const void *)s->r.S == S) {
            if (slot_sync(s)) skj_stats.early++;
            break;
        }
    }
    if (g_clock) skj_stats.sync_us += g_clock() - t0;
}

void skj_idle(void) {
    skj_sync();
    for (int j = 0; j < SKJ_SLOTS; j++)
        while (__atomic_load_n(&g_slot[j].st, __ATOMIC_ACQUIRE) != 0) {
            if (g_yield) g_yield();
        }
    __atomic_store_n(&g_pub, 0, __ATOMIC_RELEASE);
}

void skj_free(void) {
    skj_idle();
    for (int j = 0; j < SKJ_SLOTS; j++) {
        SkjSlot *s = &g_slot[j];
        free(s->W);
        free(s->S);
        for (int k = 0; k < SKJ_NMESH; k++) {
            free(s->pal[k]);
            free(s->off[k]);
        }
        memset(s, 0, sizeof(*s));
    }
    g_ready = 0;
}

/* (the level's start) the slots empty; their buffers grow to the requests' sizes as they come (skj_submit) */
void skj_reset(void) {
    skj_free();
    g_ready = 1;
}
