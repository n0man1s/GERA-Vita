/* The NPC AI controller (character +0xea0): the parts ported so far: its movement
 * component (AI +0x1e0, eagl_move.h EaglMoveComp), its network path finder (eagl_path.h) and the movement steps of
 * its update. Original GERA code. */
#pragma once
#include "char/eagl_move.h"
#include "ai/eagl_path.h"

typedef struct {
    EaglMoveComp mc; /* +0x1e0 */
    EaglPather pf;   /* the network path finder (kind 2 in mc +0x860) */
    EaglAction *act; /* +0x2f7c: the character's action */
    const EaglNav *nav;
    /* the target (AI target object): not ported; return 0 without one */
    int (*target_pos)(void *u, int led, float lead, float out[3]);
    void *u;
} EaglAI;

void eagl_ai_init(EaglAI *ai, const EaglNav *nav, EaglAction *act);
/* FinalDestination and how it follows the target */
void eagl_ai_set_destination(EaglAI *ai, const float p[3], int target_mode, int param);
/* the network path finder's reset: mode 0, the fallback start forgotten, no teleport */
void eagl_ai_finder_reset(EaglAI *ai);
/* a direct move: the planners reset, mode 3, the path = [p] */
void eagl_ai_set_direct(EaglAI *ai, const float p[3]);
/* reset, FinalDestination = p, search (partial ends refused); 0 only for "no result" (as the engine) */
int eagl_ai_find_path(EaglAI *ai, const float pos[3], const float p[3]);
/* reset, refresh FinalDestination by its target mode, search; mode 2 / 0;
 * returns 1, or the search's failure (-1 / -2) */
int eagl_ai_replan(EaglAI *ai, const float pos[3], int partial_ok);
/* teleport (the character update then moves the character there) */
void eagl_ai_teleport(EaglAI *ai, const float p[3]);
/* the movement parts of the AI update (alive only):, then by mode (1, 2: nothing;
 * 3: FinalDestination follows the target, refreshed except once every 0.1 s); clock = the AI clock
 * */
void eagl_ai_update(EaglAI *ai, const float pos[3], float clock);
/* the gag actions RunToPoint / RunToPointDirect: a move to p with token 0xef;
 * 0 when it could not start (the gag's failure callback) */
int eagl_ai_run_to_point(EaglAI *ai, const float pos[3], const float p[3], int direct);
