/* AI path planning on the navigation mesh (eagl_nav.h): the A* of CAreaSearchNode (a 512-node pool
 * a binary heap, expansion, node setup), the path smoothing
 * (with the direct-walk test) and the network path finder's request (from the AI movement component's).
 * Original GERA code. */
#pragma once
#include "ai/eagl_nav.h"

/* with the A* file loaded: over the loaded zones, the BSP area that contains the point (2D)
 * with the smallest |z - its mean height|; -1 for none */
int eagl_path_area(const EaglNav *n, const float p[3]);
/* the world's resident compartments in list order (world +0x104, each compartment's +0xc4 = its chunk id,
 * airlocks with bit 31): the zones searches. Without a provider (host tools) every zone of the file is
 * searched in file order */
void eagl_path_set_zones(int (*zones)(void *ctx, int32_t *ids, int max), void *ctx);
/* on the network (an area contains it) */
int eagl_path_on_net(const EaglNav *n, const float p[3]);

typedef struct {         /* the network path finder (AI +?) */
    int have_start;      /* +0x14 */
    float last_start[3]; /* +0x20: the last start position found on the network */
    int last_area;       /* +0x50 (0 = none) */
    int keep_valid;      /* GERA: +0x50 is set (the engine tests the pointer) */
    int keep;            /* +0x44 */
    int partial_ok;      /* +0x5c */
} EaglPather;

/* (the finder's part): forget the fallback start */
void eagl_path_reset(EaglPather *pf);
/* (first in the AI update): the owner's area, kept while it contains the owner; the fallback start */
void eagl_path_track(EaglPather *pf, const EaglNav *n, const float pos[3]);
/* from `start` (the owner's position) to dest; on success the path (points
 * {x, y, z}, at most 64) is rebuilt: start, the smoothed portal points pushed 0.45 m on, the end point.
 * Returns 1, -1 (no path / off the network), -2 (already there). */
int eagl_path_find(EaglPather *pf, const EaglNav *n, const float start[3], const float dest[3], int partial_ok,
                   float (*path)[3], int *npath, int maxpath);
void eagl_path_level_free(void); /* the level's teardown: its state as at the start-up */
