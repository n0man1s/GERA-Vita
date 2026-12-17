/* .aso animation graphs as the engine instantiates and runs them: Sequence, Random, Script (Lua 5.0 choice),
 * LinearBlend and MatrixBlend operators over AnimationOperation playbacks. Original GERA code. */
#pragma once
#include <stdint.h>
#include "anim/eagl_anim.h"
#include "anim/eagl_lua.h"

typedef struct {
    const EaglAnimBank *bank;
    const EaglSkel *skel;
    EaglLuaHost lua;                       /* script functions and blend variables */
    void (*msg)(void *u, const char *msg); /* MessageOperation reached (optional) */
    /* MessageOperations as the engine runs them: IsPlaying is always
     * true; the first update sends the message, then every update evaluates the operand before it in its
     * Sequence (given to it at instantiation) with dt 0: its last pose is held. So an entry
     * [animation, message] ends with its message and never stops playing (its track does not loop it). 0 = GERA's
     * older handling (messages passed over at once; the viewmodel still uses it). */
    int msg_hold;
    /* animation timed events (optional) */
    EaglEventFn ev;
    void *evctx;
    /* the track's pose state (+0x34 of the track: the last c811 value its graph reported; 99 = none). Optional. */
    int *state;
    /* a TransitionOperation with a cross-fade: play entry idx of the file on the
     * track with that blend (seconds). The track applies it after the update. Optional. */
    void (*play)(void *ctx, const uint8_t *aso, uint32_t size, int idx, float blend);
    void *playctx;
    int noeval; /* the component's +0x1a clear: blend parameters not re-evaluated */
    /* the engine's message routing, when set (used in place of msg): a MessageOperation goes up the
     * parents to the first node holding a listener (+0x10, set by the Play on its
     * new root) and is that listener's (its slot 0); with none on the way (a root re-made after it stopped,
     * an authored transition's graph) it is lost. listener: the value given to eagl_graph_set_listener. */
    void (*msg_l)(void *u, const char *msg, int listener);
    /* written just before play is called: the listener a TransitionOperation with a fade passes to
     * the entry it plays (the nearest one up its parents; 0 none) */
    int *play_lis;
} EaglGraphEnv;

typedef struct EaglGNode EaglGNode;

/* Instantiates an entry point (all choices are made now, depth first, as the engine's operators do).
 * *approx is set when an operator GERA does not run yet took its operand 0. NULL if the entry is missing. */
EaglGNode *eagl_graph_start(const uint8_t *aso, uint32_t size, const char *entry, const EaglGraphEnv *env, int *approx);
/* One step: advances by dt; with a pose, evaluates into it (the node vtable's +0x10 Update(dt, pose)) */
void eagl_graph_update(EaglGNode *n, const EaglGraphEnv *env, float dt, EaglJointPose *pose);
int eagl_graph_playing(const EaglGNode *n);
/* an entry's index in the file's table (+0x28; NULL / "": 0), -1 if missing; an entry instantiated by index */
int eagl_graph_entry_index(const uint8_t *aso, uint32_t size, const char *entry);
EaglGNode *eagl_graph_start_index(const uint8_t *aso, uint32_t size, int idx, const EaglGraphEnv *env, int *approx);
/* the entry the graph's TransitionOperations have moved it to (the last one reached), -1 if none: the entry a
 * track loops (re-instantiates its root's entry, +0x18, when the root stops playing) */
int eagl_graph_entry_now(const EaglGNode *n);
void eagl_graph_free(EaglGNode *n);
/* the node's pose state (+0x34; 99 when no c811 event has reached it) */
int eagl_graph_state(const EaglGNode *n);
/* the track's Play cross-fade: blend >= 0 the plain one (the old side frozen, StaticPose), < 0
 * the authored one (the new side's first pose frozen too, its progress added on top). Takes both. */
EaglGNode *eagl_graph_xfade(EaglGNode *old, EaglGNode *nw, float blend);
/* a cross-fade root that has not advanced yet (+0x48 <= +0x44): its old side, else NULL */
EaglGNode *eagl_graph_xfade_unstarted_old(EaglGNode *root);
/* Sequence[a, b] (x 2); takes both */
EaglGNode *eagl_graph_seq2(EaglGNode *a, EaglGNode *b);
EaglGNode *eagl_graph_seq_new(void); /* an empty Sequence, to be the listener of what follows */
void eagl_graph_seq_add(EaglGNode *seq, EaglGNode *n);
/* an authored transition in a transitions file from pose state `from` to `to`, its
 * nodes reporting to `listener` (a Sequence, or NULL for the track); NULL when the file has none */
EaglGNode *eagl_graph_authored(const uint8_t *aso, uint32_t size, int from, int to, EaglGNode *listener,
                               const EaglGraphEnv *env, int *approx);
void eagl_graph_ref(EaglGNode *n);
/* the listener a Play gives its new root (root +0x10); 0 none */
void eagl_graph_set_listener(EaglGNode *n, int listener);
/* the listener of a track's root, which the original gives the root it makes again after a stop */
int eagl_graph_root_listener(const EaglGNode *n);
/* what plays: e.g. "MB(2:1.00 0:0.00 4:0.00)[LB(0.000)[anim be4f41da]]" */
void eagl_graph_describe(const EaglGNode *n, char *out, int size);
void eagl_graph_level_free(void); /* the level's teardown: its state as at the start-up */
