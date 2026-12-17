/* Compartment streaming: request manager, loader. Original GERA code; see
 * eagl_stream.h. */
#include "world/eagl_stream.h"
#include "core/viv.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAXQ   5 /* request nodes (+0x118: the list is built with 5) */
#define MAXRES 64

/* loader states (request +0x10) */
enum {
    S_SLOT = 0,    /* pooled: a free slot, or a deleted compartment to reclaim */
    S_AIRLOCK = 1, /* airlock mode, airlock: wait until every resident airlock is deleted, switch them off */
    S_AIRLOCK_FREE = 2,
    S_ARENA = 3, /* airlock mode, arena chunk */
    S_ARENA_FREE = 4,
    S_POOL_FREE = 5,
    S_CPT = 6, /* 6..10: the .cpt opened, read (64 KB blocks, callback), closed */
    S_CPT_WAIT = 9,
    S_RTC = 11, /* 0xb..0xf: the .rtc; missing: straight to 0x10 */
    S_RTC_WAIT = 14,
    S_BUILD = 16, /* 0x10 */
    S_CDB = 17,   /* 0x11..0x15: the .cdb */
    S_CDB_WAIT = 20,
    S_DONE = 22,      /* 0x16 */
    S_CANCEL_IO = 23, /* 0x17: a cancelled request's read finishing */
    S_CANCEL = 24     /* 0x18 */
};

typedef struct {
    int32_t chunk;
    int del, on;
} Comp; /* +0xc4, +0xe1, +0xe0 */
typedef struct {
    int32_t chunk;
    int state, ready, sender;
    int cancelled; /* +0x26 (sets the request's +0x1e) */
    int reclaim;   /* +0x25 */
    int slot;      /* +0x28: memory taken */
    int built;     /* +0x38: the compartment object exists */
    int target;    /* pooled: the deleted compartment being reclaimed (+0x38 before the build), its chunk */
    int has_target;
    int reading; /* a read in flight (+0x20) */
    int file;
    int due;    /* no host: the step its read completes */
    int waited; /* "Waiting for ... slot" logged */
    int vis;    /* +0x24: the render node's state once loaded (1; the original sets it) */
} Req;

struct EaglStream {
    int airlock; /* +0xe8 != 0: the airlock buffer exists (an airarenaID.log was read) */
    int nchunks;
    /* +0x104 list */
    Comp res[MAXRES];
    int nres;
    /* +0x124 list, +0x114 */
    Req q[MAXQ];
    int nq;
    int32_t saved[4];      /* +0x101a4: the last arena request */
    int first_done;        /* +0x188: the shared compartment */
    int slots, slots_used; /* pooled: +0xcc, +0xd0 */
    /* +0x180, +0x184 */
    float progress;
    int files;
    int step;
    EaglStreamHost h;
    int has_host;
    EaglStreamMsgs m;
};

static void stream_log(EaglStream *st, const char *fmt, ...) {
    if (!st->m.log) return;
    char b[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    st->m.log(st->m.ctx, b);
}
static const char *chunk_name(int32_t c, char *b) {
    if (c < 0)
        snprintf(b, 24, "%d (airlock)", (int)(c & 0x7FFFFFFF));
    else
        snprintf(b, 24, "%d", (int)c);
    return b;
}
static int32_t file_chunk(int32_t c) {
    return c & 0x7FFFFFFF;
} /* *puVar11 & 0x7fffffff */

EaglStream *eagl_stream_new(const char *info, int nchunks, const EaglStreamMsgs *m) {
    EaglStream *st = calloc(1, sizeof(*st));
    if (!st) return NULL;
    if (m) st->m = *m;
    st->nchunks = nchunks;
    /* the info file unless it starts "Not"; then the pool: min(compartments, 4) slots */
    st->airlock = info && *info && strncmp(info, "Not", 3) != 0;
    st->slots = nchunks < 4 ? nchunks : 4;
    for (int i = 0; i < 4; i++) st->saved[i] = -1;
    return st;
}
void eagl_stream_set_host(EaglStream *st, const EaglStreamHost *h) {
    if (!st) return;
    if (h) {
        st->h = *h;
        st->has_host = 1;
    } else {
        memset(&st->h, 0, sizeof(st->h));
        st->has_host = 0;
    }
}
void eagl_stream_free(EaglStream *st) {
    free(st);
}

int eagl_stream_pending(const EaglStream *st) {
    return st ? st->nq : 0;
}
int eagl_stream_resident(const EaglStream *st, int32_t c) {
    if (!st) return 0;
    for (int i = 0; i < st->nres; i++)
        if (st->res[i].chunk == c) return 1;
    return 0;
}
/* the queued requests not cancelled, in order (second list, +0x124: +0x26 clear) */
int eagl_stream_queued(const EaglStream *st, int32_t *chunk, int max) {
    int n = 0;
    for (int i = 0; st && i < st->nq && n < max; i++)
        if (!st->q[i].cancelled) chunk[n++] = st->q[i].chunk;
    return n;
}
int eagl_stream_list(const EaglStream *st, int32_t *chunk, int *deleted, int max) {
    int n = 0;
    for (int i = 0; st && i < st->nres && n < max; i++, n++) {
        if (chunk) chunk[n] = st->res[i].chunk;
        if (deleted) deleted[n] = st->res[i].del;
    }
    return n;
}

/* ---------------------------------------------------------------- host operations */
static void h_active(EaglStream *st, int32_t c, int on) {
    if (st->has_host && st->h.active) st->h.active(st->h.ctx, file_chunk(c), on);
}
static int file_resident(const EaglStream *st, int32_t c, int32_t *as) { /* GERA: the same file under another ID */
    for (int i = 0; i < st->nres; i++)
        if (st->res[i].chunk != c && file_chunk(st->res[i].chunk) == file_chunk(c)) {
            if (as) *as = st->res[i].chunk;
            return 1;
        }
    return 0;
}
static void destroy(EaglStream *st, int32_t c) { /* the destructor */
    char b[24], b2[24];
    int32_t as;
    if (file_resident(st, c, &as)) { /* GERA: the host's compartment is shared with that ID (see S_CPT): it stays */
        stream_log(st, "chunk %s freed (its compartment stays: resident as %s)", chunk_name(c, b), chunk_name(as, b2));
        return;
    }
    if (st->has_host) {
        if (st->h.active) st->h.active(st->h.ctx, file_chunk(c), 0);   /* the render node off */
        if (st->h.collide) st->h.collide(st->h.ctx, file_chunk(c), 0); /* its rigid bodies removed */
        if (st->h.destroy) st->h.destroy(st->h.ctx, file_chunk(c));
    }
    stream_log(st, "chunk %s freed", chunk_name(c, b));
}
static void res_remove(EaglStream *st, int i) {
    memmove(&st->res[i], &st->res[i + 1], (size_t)(st->nres - i - 1) * sizeof(Comp));
    st->nres--;
}
static int io_read(EaglStream *st, Req *r, int file) {
    r->file = file;
    if (st->has_host && st->h.read) {
        if (st->h.read(st->h.ctx, file_chunk(r->chunk), file) < 0) return -1;
    } else
        r->due = st->step + 1; /* no host: done at the next step */
    r->reading = 1;
    return 0;
}
static int io_done(EaglStream *st, Req *r, int wait) {
    if (!r->reading) return 1;
    int d = st->has_host && st->h.poll ? st->h.poll(st->h.ctx, file_chunk(r->chunk), r->file, wait)
                                       : (wait || st->step >= r->due);
    if (d) r->reading = 0;
    return d;
}

/* ---------------------------------------------------------------- the request list */
static void q_remove(EaglStream *st, int i) { /* (head) / unlink */
    memmove(&st->q[i], &st->q[i + 1], (size_t)(st->nq - i - 1) * sizeof(Req));
    st->nq--;
}
/* CancelRequestImmediately */
static void cancel_now(EaglStream *st, int i) {
    Req *r = &st->q[i];
    char b[24];
    stream_log(st, r->cancelled ? "chunk %s: cancelled request removed" : "chunk %s: request cancelled immediately",
               chunk_name(r->chunk, b));
    if (r->reading) {
        io_done(st, r, 1);
    }
    if (st->has_host && st->h.discard) st->h.discard(st->h.ctx, file_chunk(r->chunk));
    if (r->slot) {
        if (r->built) destroy(st, r->chunk);
        if (!st->airlock && st->slots_used > 0) st->slots_used--;
    }
    q_remove(st, i);
}
/* the request is dropped when it reaches the head (its read finished first) */
static void cancel_later(EaglStream *st, Req *r) {
    char b[24];
    if (r->cancelled) {
        stream_log(st, "chunk %s: request already cancelled", chunk_name(r->chunk, b));
        return;
    }
    r->cancelled = 1;
    r->state = r->reading ? S_CANCEL_IO : S_CANCEL;
    stream_log(st, "chunk %s: request cancelled", chunk_name(r->chunk, b));
}
/* a new request at the end of the list */
static void enqueue(EaglStream *st, int32_t c, int sender, int ready) {
    if (st->nq == MAXQ) /* full: the first cancelled one goes now */
        for (int i = 0; i < st->nq; i++)
            if (st->q[i].cancelled) {
                cancel_now(st, i);
                break;
            }
    if (st->nq == MAXQ) {
        char b[24];
        stream_log(st, "chunk %s: request list full, dropped", chunk_name(c, b));
        return;
    }
    Req *r = &st->q[st->nq++];
    memset(r, 0, sizeof(*r));
    r->chunk = c;
    r->sender = sender;
    r->ready = ready;
    r->vis = 1;
    r->state = !st->airlock ? S_SLOT : c >= 0 ? S_ARENA : S_AIRLOCK; /* ((c >= 0) << 1) | 1 in airlock mode */
    st->files++;
}
static int queued(const EaglStream *st, int32_t c) { /* an uncancelled request for c */
    for (int i = 0; i < st->nq; i++)
        if (st->q[i].chunk == c && !st->q[i].cancelled) return 1;
    return 0;
}
static void group(EaglStream *st, int create, int32_t c) {
    if (st->m.group) st->m.group(st->m.ctx, create, c);
}
static void mark_deleted(EaglStream *st, int i) { /* +0xe1 = 1, MSGID_CompartmentDelete */
    char b[24];
    st->res[i].del = 1;
    stream_log(st, "chunk %s marked deleted", chunk_name(st->res[i].chunk, b));
    group(st, 0, st->res[i].chunk);
}

void eagl_stream_request(EaglStream *st, const int32_t req[4], const int ready[4], int sender, int reset, int force) {
    if (!st) return;
    /* the shared compartment (empty art; its collision is the host's) */
    if (!st->first_done) st->first_done = 1;
    if (reset) {
        st->progress = 0;
        st->files = 0;
    }
    /* (the request and its sender's name kept for the save game; GERA has no saves) */
    if (!st->airlock) {
        /* pooled mode: cancel what is not wanted, delete what is not wanted, load what is missing */
        for (int i = 0; i < st->nq;) {
            Req *r = &st->q[i];
            int want = 0;
            for (int k = 0; k < 4; k++)
                if (r->chunk == req[k]) want = 1;
            if (!r->cancelled && !want) {
                if (st->nq < MAXQ)
                    cancel_later(st, r);
                else {
                    cancel_now(st, i);
                    continue;
                }
            }
            i++;
        }
        for (int i = 0; i < st->nres; i++) {
            /* the compartment the head request is reclaiming is left alone */
            if (st->nq && st->q[0].has_target && st->q[0].target == st->res[i].chunk) continue;
            int want = 0;
            for (int k = 0; k < 4; k++)
                if (st->res[i].chunk == req[k]) want = 1;
            if (!want)
                mark_deleted(st, i); /* +0xe1 = not wanted; the message each time */
            else
                st->res[i].del = 0;
        }
        for (int k = 0; k < 4; k++) {
            if (eagl_stream_resident(st, req[k])) {
                group(st, 1, req[k]);
                continue;
            }
            if (queued(st, req[k])) {
                if (force) group(st, 1, req[k]);
                continue;
            }
            enqueue(st, req[k], sender, ready[k]);
            group(st, 1, req[k]);
        }
        return;
    }
    int neg = 0, have = 1;
    for (int k = 0; k < 4; k++) {
        if (req[k] < 0) neg = 1;
        if (!eagl_stream_resident(st, req[k])) have = 0;
    }
    if (have) return; /* every chunk resident (deleted or not) */
    if (!neg) {
        int k = 0;
        if (!force) {
            while (k < 4 && st->saved[k] == req[k]) k++;
            if (k == 4) return; /* the same arena request again */
        }
        for (; k < 4; k++) st->saved[k] = req[k];
        /* (+0x190 and the tables at +0x194 / +0xc194 cleared) */
        for (int i = 0; i < st->nq;) { /* pending arena requests cancelled */
            Req *r = &st->q[i];
            if (r->chunk >= 0 && !r->cancelled) {
                if (st->nq < MAXQ)
                    cancel_later(st, r);
                else {
                    cancel_now(st, i);
                    continue;
                }
            }
            i++;
        }
        for (int i = 0; i < st->nres; i++) /* every resident arena chunk deleted, wanted or not */
            if (st->res[i].chunk >= 0) mark_deleted(st, i);
        for (int j = 0; j < 4; j++) {
            if (queued(st, req[j])) {
                if (force) group(st, 1, req[j]);
                continue;
            }
            enqueue(st, req[j], sender, ready[j]);
            group(st, 1, req[j]);
        }
        return;
    }
    int32_t c = req[0];
    int found = 0;
    for (int i = 0; i < st->nq; i++) { /* other pending airlocks cancelled */
        Req *r = &st->q[i];
        if (r->chunk == c) {
            if (!r->cancelled) found = 1;
        } else if (r->chunk < 0)
            cancel_later(st, r);
    }
    if (found || eagl_stream_resident(st, c)) {
        if (force) group(st, 1, c);
        return;
    }
    for (int i = 0; i < st->nres; i++)
        if (st->res[i].chunk < 0) mark_deleted(st, i);
    enqueue(st, c, sender, ready[0]);
    group(st, 1, c);
}

/* state 0x16's end: the requester's ready telegram and CompartmentDoneLoadingMessage */
static void loaded_msgs(EaglStream *st, const Req *d) {
    if (d->sender >= 0 && d->ready != -1 && st->m.ready) st->m.ready(st->m.ctx, d->sender, d->ready, d->chunk);
    if (st->m.done) st->m.done(st->m.ctx, d->chunk);
}
static int run(EaglStream *st, int wait) { /* returns 1 when the step ended waiting for something else */
    char b[24];
    for (;;) {
        if (!st->nq) return 0;
        Req *r = &st->q[0];
        switch (r->state) {
            case S_SLOT: /* pooled */
                if (st->slots_used >= st->slots) {
                    int t = -1;
                    for (int i = 0; i < st->nres; i++)
                        if (st->res[i].del) {
                            t = i;
                            break;
                        }
                    if (t < 0) {
                        if (!r->waited) {
                            stream_log(st, "** Waiting for a compartment slot! **");
                            r->waited = 1;
                        }
                        return 1;
                    }
                    r->target = st->res[t].chunk;
                    r->has_target = 1;
                    r->slot = 1;
                    r->reclaim = 1;
                    st->res[t].on = 0;
                    h_active(st, st->res[t].chunk, 0);
                    r->state = S_POOL_FREE;
                    return 1;
                }
                st->slots_used++;
                r->slot = 1;
                r->state = S_POOL_FREE;
                continue;
            case S_AIRLOCK: {
                r->state = S_AIRLOCK_FREE;
                int any = 0, all_del = 1, off = 0;
                for (int i = 0; i < st->nres; i++) {
                    if (st->res[i].chunk >= 0) continue;
                    any = 1;
                    if (!st->res[i].del)
                        all_del = 0;
                    else {
                        r->reclaim = 1;
                        st->res[i].on = 0;
                        h_active(st, st->res[i].chunk, 0);
                        off = 1;
                    }
                }
                if (any && !all_del) {
                    if (!r->waited) {
                        stream_log(st, "** Waiting for an airlock slot! **");
                        r->waited = 1;
                    }
                    r->state = S_AIRLOCK;
                    return 1;
                }
                if (off) return 1; /* freed at the next step */
                continue;
            }
            case S_AIRLOCK_FREE:
                if (r->reclaim)
                    for (int i = 0; i < st->nres;) {
                        if (st->res[i].chunk < 0) {
                            int32_t c = st->res[i].chunk;
                            res_remove(st, i);
                            destroy(st, c);
                            continue;
                        }
                        i++;
                    }
                /* the airlock buffer (+0xe8) */
                r->state = S_CPT;
                r->slot = 1;
                continue;
            case S_ARENA:
                r->state = S_ARENA_FREE;
                r->reclaim = 1;
                continue;
            case S_ARENA_FREE:
                if (r->reclaim)
                    for (int i = 0; i < st->nres;) {
                        if (st->res[i].chunk >= 0 && st->res[i].del) {
                            int32_t c = st->res[i].chunk;
                            res_remove(st, i);
                            destroy(st, c);
                            continue;
                        }
                        i++;
                    }
                /* (the arena buffer's allocator restarts when no arena compartment is left) */
                r->state = S_CPT;
                r->slot = 1;
                continue;
            case S_POOL_FREE:
                if (r->reclaim && r->has_target) {
                    for (int i = 0; i < st->nres; i++)
                        if (st->res[i].chunk == r->target) {
                            res_remove(st, i);
                            destroy(st, r->target);
                            break;
                        }
                    r->has_target = 0;
                }
                r->state = S_CPT;
                continue;
            case S_CPT:
                /* GERA: the engine makes a second compartment object when a chunk is asked for both as an arena chunk
                 * and as an airlock (1_40 / 1_41: the level start's LEVELSPECIFICDATA Compartment list holds 0, which
                 * their airarenaID.log calls Airlock 0, and AirlockTrigger01 then asks for airlock 0). GERA's host
                 * keeps one compartment per file, so the second ID shares the loaded one (the same collision and
                 * drawing) and its request ends as state 0x16 does; destroy() leaves the compartment while either ID is
                 * resident. */
                {
                    int32_t as;
                    if (file_resident(st, r->chunk, &as)) {
                        Req d = *r;
                        char b2[24];
                        if (st->nres < MAXRES) st->res[st->nres++] = (Comp){ d.chunk, 0, d.vis };
                        h_active(st, d.chunk, d.vis);
                        q_remove(st, 0);
                        stream_log(st, "chunk %s loaded (its compartment is resident as %s: shared)",
                                   chunk_name(d.chunk, b), chunk_name(as, b2));
                        loaded_msgs(st, &d);
                        return 0;
                    }
                }
                /* (the engine waits forever) */
                if (io_read(st, r, 0) < 0) {
                    stream_log(st, "chunk %s: no .cpt", chunk_name(r->chunk, b));
                    return 1;
                }
                r->state = S_CPT_WAIT;
                return 1;
            case S_CPT_WAIT:
                if (!io_done(st, r, wait)) return 1;
                r->state = S_RTC;
                continue;
            case S_RTC:
                r->state = io_read(st, r, 1) < 0 ? S_BUILD : S_RTC_WAIT; /* 0xc: no .rtc -> 0x10 */
                if (r->state == S_RTC_WAIT) return 1;
                continue;
            case S_RTC_WAIT:
                if (!io_done(st, r, wait)) return 1;
                r->state = S_BUILD;
                continue;
            case S_BUILD:
                if (st->has_host && st->h.build) st->h.build(st->h.ctx, file_chunk(r->chunk));
                r->built = 1;
                r->state = S_CDB;
                continue;
            case S_CDB:
                if (io_read(st, r, 2) < 0) {
                    r->state = S_DONE;
                    continue;
                }
                r->state = S_CDB_WAIT;
                return 1;
            case S_CDB_WAIT:
                if (!io_done(st, r, wait)) return 1;
                r->state = S_DONE;
                continue;
            case S_DONE: {
                Req d = *r;
                if (st->nres < MAXRES) st->res[st->nres++] = (Comp){ d.chunk, 0, d.vis };
                if (st->has_host) {
                    if (st->h.active) st->h.active(st->h.ctx, file_chunk(d.chunk), d.vis);
                    if (st->h.collide) st->h.collide(st->h.ctx, file_chunk(d.chunk), 1);
                }
                q_remove(st, 0);
                stream_log(st, "chunk %s loaded", chunk_name(d.chunk, b));
                loaded_msgs(st, &d);
                return 0;
            }
            case S_CANCEL_IO:
                if (!io_done(st, r, wait)) return 1;
                r->state = S_CANCEL;
                continue;
            case S_CANCEL: {
                Req d = *r;
                if (st->has_host && st->h.discard) st->h.discard(st->h.ctx, file_chunk(d.chunk));
                if (d.slot) {
                    if (d.built) destroy(st, d.chunk);
                    if (!st->airlock && st->slots_used > 0) st->slots_used--;
                }
                q_remove(st, 0);
                stream_log(st, "chunk %s: cancelled request dropped", chunk_name(d.chunk, b));
                return 0;
            }
            default: return 1;
        }
    }
}

void eagl_stream_update(EaglStream *st) {
    if (!st) return;
    st->step++;
    if (st->nq) run(st, 0);
}

void eagl_stream_finish(EaglStream *st) {
    if (!st) return;
    for (int guard = 0; st->nq && guard < 10000; guard++) {
        st->step++;
        run(st, 1);
    }
    if (st->nq) stream_log(st, "streaming did not finish (%d requests left)", st->nq);
}

/* (the level restart: before the level's objects are made again): every request in the
 * queue cancelled at once, every resident compartment destroyed, the saved request -1. Nothing is
 * broadcast: MSGID_CompartmentDelete is only */
void eagl_stream_reset(EaglStream *st) {
    if (!st) return;
    while (st->nq) cancel_now(st, 0);
    while (st->nres) {
        int32_t c = st->res[0].chunk;
        res_remove(st, 0);
        destroy(st, c);
    }
    st->slots_used = 0; /* (pooled mode: every slot back in the free list) */
    for (int i = 0; i < 4; i++) st->saved[i] = -1;
}

int eagl_stream_viv_info(const void *comp_viv, char *info, int cap) {
    const Viv *v = comp_viv;
    int n = 0;
    if (cap > 0) info[0] = 0;
    for (uint32_t i = 0; v && i < v->count; i++) {
        const char *nm = v->entries[i].name, *c = strstr(nm, "_Art_c");
        size_t l = strlen(nm);
        if (c && l > 4 && !strcmp(nm + l - 4, ".cpt")) {
            int k = atoi(c + 6);
            if (k + 1 > n) n = k + 1;
        }
        if (l > 17 && !strcmp(nm + l - 17, "_P_airarenaID.log") && cap > 0) {
            uint8_t *d = viv_read(v, &v->entries[i]);
            if (d) {
                uint32_t k = v->entries[i].size < (uint32_t)cap - 1 ? v->entries[i].size : (uint32_t)cap - 1;
                memcpy(info, d, k);
                info[k] = 0;
                free(d);
            }
        }
    }
    return n;
}

/* CompartmentVisibilityTrigger / Action_CompartmentVisibility: a resident compartment with this ID
 * (over the resident list, the ID as given, then with the airlock bit) gets its render node switched
 * (+0xe0, node); otherwise the first queued request for it (the airlock bit ignored) keeps
 * the flag for its load (+0x24) */
void eagl_stream_set_visible(EaglStream *st, int32_t id, int vis) {
    if (!st) return;
    for (int pass = 0; pass < 2; pass++) {
        int32_t c = pass ? (int32_t)((uint32_t)id | EAGL_STREAM_AIRLOCK) : id;
        for (int i = 0; i < st->nres; i++)
            if (st->res[i].chunk == c) {
                st->res[i].on = vis != 0;
                h_active(st, c, vis != 0);
                return;
            }
    }
    for (int i = 0; i < st->nq; i++)
        if (((uint32_t)st->q[i].chunk | EAGL_STREAM_AIRLOCK) == ((uint32_t)id | EAGL_STREAM_AIRLOCK)) {
            st->q[i].vis = vis != 0;
            return;
        }
}
