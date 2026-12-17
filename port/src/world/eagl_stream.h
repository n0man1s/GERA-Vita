/* Compartment streaming: the world object's request manager and loader, as the Xbox executable
 * runs them. Original GERA code.
 *
 * A compartment ("chunk") is the level's <m>_<l>_Art_c<N>.cpt + .rtc + _C_c<N>.cdb in comp.viv. Chunk ids >= 0 are
 * arena chunks; an airlock is requested as id | 0x80000000. The level's <m>_<l>_P_airarenaID.log ("Arena a b c",
 * "Airlock n" lines) puts the manager in airlock mode (every campaign level); without it (the front end)
 * it runs the pooled mode (up to 4 slots).
 *
 *  - request: arena request = every resident arena chunk is marked deleted (MSGID_CompartmentDelete) and
 *    each requested chunk is queued (MSGID_CompartmentCreate); airlock request = the other airlocks marked deleted,
 *    the airlock queued. A deleted compartment stays drawn and solid until a later load reclaims its memory.
 *  - loader, one request at a time, once per game step: reclaim (arena: every deleted arena
 *    compartment; airlock: every deleted airlock, after waiting while one is not deleted; pooled: a free slot or a
 *    deleted compartment), read the .cpt, the .rtc, create + initialise the compartment, read
 *    the .cdb, then activate it, add its collision, make it resident, send the requester its
 *    ready telegram and broadcast CompartmentDoneLoadingMessage.
 * The host does the reads and builds / frees the compartments (EaglStreamHost); without a host every read takes one
 * step (the host checks' deterministic model). */
#pragma once
#include <stdint.h>

#define EAGL_STREAM_AIRLOCK 0x80000000u

typedef struct EaglStream EaglStream;

typedef struct {
    void *ctx;
    /* starts reading one of the chunk's files (0 .cpt, 1 .rtc, 2 .cdb; chunk without the airlock bit): 0 started,
     * -1 no such file */
    int (*read)(void *ctx, int32_t chunk, int file);
    /* the read started last: 1 done, 0 still reading; wait != 0: block until done */
    int (*poll)(void *ctx, int32_t chunk, int file, int wait);
    void (*discard)(void *ctx, int32_t chunk);         /* a cancelled request: drop what was read */
    void (*build)(void *ctx, int32_t chunk);           /* create + initialise the compartment from its .cpt / .rtc */
    void (*active)(void *ctx, int32_t chunk, int on);  /* the render node on / off */
    void (*collide)(void *ctx, int32_t chunk, int on); /* its collision added / removed (destructor) */
    void (*destroy)(void *ctx, int32_t chunk);         /* the compartment destroyed */
} EaglStreamHost;

typedef struct {
    void *ctx;
    void (*group)(void *ctx, int create, int32_t chunk);            /* MSGID_CompartmentCreate / Delete */
    void (*ready)(void *ctx, int sender, int ready, int32_t chunk); /* the requester's telegram */
    void (*done)(void *ctx, int32_t chunk);                         /* CompartmentDoneLoadingMessage */
    void (*log)(void *ctx, const char *line);
} EaglStreamMsgs;

/* the level's comp.viv (viv.h): its <m>_<l>_P_airarenaID.log text into info (empty: none, the pooled mode) and the
 * compartment count (the highest c<N> + 1); the original reads the file, the sizes */
int eagl_stream_viv_info(const void *comp_viv, char *info, int cap);
/* info: the airarenaID.log text (NULL / "Not ..." = pooled mode); nchunks: the level's compartment count */
EaglStream *eagl_stream_new(const char *info, int nchunks, const EaglStreamMsgs *m);
void eagl_stream_set_host(EaglStream *st, const EaglStreamHost *h);
void eagl_stream_free(EaglStream *st);
/* req[4] chunks, ready[4] the requester's ready codes (-1 none), sender (-1 none); reset: the progress
 * counters (0x180 / 0x184); force: queued / resident chunks still get MSGID_CompartmentCreate */
void eagl_stream_request(EaglStream *st, const int32_t req[4], const int ready[4], int sender, int reset, int force);
/* one step of the loader */
void eagl_stream_update(EaglStream *st);
/* the loops of: run the loader until no request is left (reads waited for) */
void eagl_stream_finish(EaglStream *st);
/* the level restart's reset: the queue and every resident compartment gone, with no message sent */
void eagl_stream_reset(EaglStream *st);
int eagl_stream_pending(const EaglStream *st);                 /* requests in the queue (+0x114) */
int eagl_stream_resident(const EaglStream *st, int32_t chunk); /* in the resident list (deleted or not) */
/* CompartmentVisibility: the compartment's render node on /
 * off now, or once its queued request loads */
void eagl_stream_set_visible(EaglStream *st, int32_t id, int vis);
/* the resident list in order: chunk ids, deleted flags; returns the count */
int eagl_stream_list(const EaglStream *st, int32_t *chunk, int *deleted, int max);
int eagl_stream_queued(const EaglStream *st, int32_t *chunk, int max); /* uncancelled requests (checkpoint) */
