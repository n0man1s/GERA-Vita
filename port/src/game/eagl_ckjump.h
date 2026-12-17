/* GERA's debug menu: Jump to Checkpoint. Not in the original: a GERA addition.
 * The player is moved to a save point's PlayerStart; this module decides which of the level's streaming triggers
 * (ArenaTrigger / AirlockTrigger) to fire there so that the compartments the player stands in load, as they would
 * have when the player walked there, with the triggers' own load messages (OnFirstChunkLoaded, OnAllChunksLoaded,
 * OnAirlockLoaded: unlocked gates, "X load" groups, ...).
 *
 * Most PlayerStarts of save points lie in no streaming trigger's volume (the triggers sit at the doors), so firing the
 * volumes that hold the start (as a plain Jump to Next Checkpoint would) loaded nothing and the player fell.
 * The plan, from the level's own data (tools/ckjumpsurvey.py checks it on every campaign save point):
 *  1. the floor under the start: every compartment's collision (.cdb), the highest triangle facing up within
 *     CKJ_UP above / CKJ_DOWN below the start; every compartment with a floor within CKJ_SAME of it;
 *  2. the streaming triggers whose volume holds the start (the ones the player's standing there fires), in .bpd order;
 *  3. if none of them asks for a floor compartment: the nearest AirlockTrigger of an airlock floor compartment, then
 *     the nearest ArenaTrigger asking for an arena floor compartment (each kind once);
 *  4. a floor in airlocks only and still no ArenaTrigger: the nearest ArenaTrigger lying in that airlock (a floor of
 *     it under the trigger's centre), the arena the airlock opens on (in the campaign the save points sit at it).
 * "Nearest": the trigger volume's centre to the start. The caller fires them in that order (as the player's entering
 * each does: its request with itself as the sender), finishes the loads, then places the player. */
#pragma once
#include <stdint.h>
#include "world/eagl_script.h"

#define CKJ_UP      1.5f  /* the floor search above the start (GERA: start markers sit up to ~1.2 above the floor) */
#define CKJ_DOWN    6.0f  /* ... and below it (1_3's SavePoint03: 4.7) */
#define CKJ_SAME    0.25f /* floors this close to the highest one are the same floor (a seam between compartments) */
#define CKJ_MAXFIRE 8

/* the level's files: a compartment's collision (.cdb, malloc'd; NULL none) */
typedef uint8_t *(*EaglCkjRead)(void *ctx, int32_t chunk, uint32_t *size);
typedef struct {
    int nfire, fire[CKJ_MAXFIRE]; /* indices into the trigger list, in firing order */
    /* the floor's compartments */
    int nfloor;
    int32_t floor[8];
    float floor_z;
    char why[CKJ_MAXFIRE][16]; /* per fired trigger: "holds", "floor", "airlock arena" */
} EaglCkjPlan;

/* info: the level's airarenaID.log text ("Airlock n" lines: the airlock compartments); min_nz: a floor triangle's
 * least upward normal (PlayerTuning's min_floor_nz). Returns 0, or -1 when there is no floor under the start. */
int eagl_ckjump_plan(const EaglStreamTrig *t, int nt, const float start[3], int nchunks, const char *info, float min_nz,
                     EaglCkjRead read, void *ctx, EaglCkjPlan *out);
