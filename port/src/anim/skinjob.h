/* GERA: the soldiers' skin stage on a worker thread.
 *
 * The stage: the skin matrices S[b] = inverse bind[b] x W[b] (eagl_skin_matrices), then the palette rows of the drawn
 * body and head (eagl_skin_palettes), from the joints' model matrices W that the soldier's own step has just made. It
 * changes no game state; its only readers are the draws (the shadow silhouettes, the characters, the MRI ghosts, the
 * held soldiers drawn with the viewmodel), so it may finish any time before the first of those (skj_sync).
 *
 * skj_submit copies W into a slot the worker owns and queues it; the worker computes into the slot's own buffers; at
 * skj_sync the main thread copies the finished slots' results into the soldiers' buffers and computes, itself, every
 * slot the worker has not finished (queued or in progress: never a wait). The same two functions run on both threads,
 * with the same inputs, so the results are bit-identical (tools/tests/skinjob_test.c; the Vita pause test).
 *
 * Slot states: 0 free, 1 queued, 2 the worker's, 3 done by the worker, 4 the main thread's, 5 abandoned (the main
 * thread took it over while the worker was still on it: the worker finishes into the slot's buffers, discards them and
 * frees the slot). The main thread writes a slot only while it is free, reads its buffers only after it is done; the
 * worker touches a slot only after taking it (1 -> 2). A slot's buffers grow (realloc) only while it is free (0: the
 * worker is out of it); skj_free (the worker idle first) releases them at the level's end.
 * A request's ib and meshes (the character type's data) must stay valid until skj_idle (a worker taken over at a sync
 * may still be reading them); its W is copied, its targets are written only by the main thread. */
#pragma once
#include <stdint.h>
#include "anim/eagl_skin.h"

typedef struct {
    const EaglSkinModel *m; /* NULL: no palettes for this mesh (not loaded) */
    float (*pal)[4];        /* its eagl_skin_palette_rows(m) rows */
    uint32_t *off;          /* its m->nrm_ method offsets */
    /* optional: only the worker makes it (skj_stage and the sync's take-over leave it); *done = 1 when the
     * sync copied the worker's rows in (the caller sets it to 0 at the queueing and makes the rows itself otherwise) */
    uint8_t opt, *done;
    /* optional: the fields that hold pal / off. While they still hold them at the sync, a finished slot's
     * buffers are handed over (swapped with pal / off) instead of copied: the same bytes, no copy. The caller must sync
     * before those fields move (their struct copied, its array reallocated) */
    float (**palp)[4];
    uint32_t **offp;
} SkjMesh;
#define SKJ_NMESH 4
typedef struct {
    const float (*ib)[16]; /* inverse bind (the character type's: constant for the level) */
    const float (*W)[16];  /* the joints' model matrices (copied by skj_submit) */
    int nb;
    float (*S)[16];          /* out */
    float (**Sp)[16];        /* optional: the field that holds S (see SkjMesh.palp) */
    SkjMesh mesh[SKJ_NMESH]; /* soldiers: body, head, then optional: the shadow silhouette's body and head */
} SkjReq;

/* the stage on the calling thread: S, then the required meshes' palettes in order (mesh 0, then 1: the order
 * eagl_char.c always used); optional meshes are left alone */
void skj_stage(const SkjReq *r);
/* queue r (1), or 0: not queued (off, no worker, no free slot, over the level's sizes): the caller runs skj_stage */
int skj_submit(const SkjReq *r);
/* every queued request's results in place (copied or handed over, or computed here); no waiting on the worker */
void skj_sync(void);
/* only the queued request whose S target is S (if any): its results in place as skj_sync puts them; the
 * others stay queued for a later sync */
void skj_sync_target(const void *S);
/* 1: finished slots copied into the targets, never handed over (tools/tests/skinjob_test.c) */
extern int skj_swap_off;
/* (before the level's character types are freed) skj_sync, then until the worker is out of every slot */
void skj_idle(void);
/* the level's start: skj_free, then requests are taken (each slot's buffers grow to its requests' sizes) */
void skj_reset(void);
void skj_free(void);
/* the worker thread's body: runs every queued slot; returns when it finds none */
int skj_work(void);
/* kick: wake the worker (main thread, after a queue); yield: sleep a little (skj_idle); clock: microseconds (profiling,
 * NULL: no timing) */
void skj_set_hooks(void (*kick)(void), void (*yield)(void), uint64_t (*clock)(void));
extern int skj_on; /* 1: requests go to the worker (needs the hooks and skj_reset) */

typedef struct {
    uint64_t queued;             /* requests queued */
    uint64_t by_worker;          /* copied from the worker's result */
    uint64_t main_queued;        /* still queued at the sync: computed by the main thread */
    uint64_t main_running;       /* the worker's at the sync: abandoned, computed by the main thread */
    uint64_t not_queued;         /* skj_submit refused (no free slot, too big, off) */
    uint64_t submit_us, sync_us; /* main thread time in skj_submit / skj_sync (with the clock hook) */
    uint64_t slots_busy;         /* free slots skipped because an abandoned job still held them */
    uint64_t handed, copied;     /* finished buffers handed over / copied at the sync (S and each mesh's) */
    uint64_t early;              /* requests put in place by skj_sync_target */
} SkjStats;
extern SkjStats skj_stats;
