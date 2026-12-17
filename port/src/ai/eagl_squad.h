/* The squads' AI nodes: the node records (NavNode / PeekNode / VehicleNode, registered by group), each squad's
 * node groups (set by the GEARS node-group actions) and node set (the squad centre and the container of the
 * NavNodes of its groups nearest to it, each with its cover against the encounter's targets), and the node
 * queries the behaviours run on it (filters, scorers, the pick, the claim).
 * Original GERA code. */
#pragma once
#include <stdint.h>
#include "ai/eagl_percept.h"
#include "core/eagl_bpd.h"
#include "ai/eagl_nav.h"

typedef struct {    /* a node record (NavNode, PeekNode, Vehicle(Ground)Node) */
    uint32_t group; /* +0x10: CRC-32 of Group */
    float pos[3];   /* +0x20 */
    float dir[3];   /* PeekNode +0x40 */
    int type;       /* +0x30: 0 NavNode, 1 PeekNode, 2 vehicle */
    int state;      /* +0x34: 1 free, 2 claimed, 0 off */
    int snapped;    /* +0x39: put on the ground */
    const char *name;
} EaglNode;

typedef struct {        /* a container entry (0x34 bytes) */
    EaglNode *n;        /* +4 */
    uint8_t cov[15][2]; /* +8: per encounter slot {standing, crouched}: 0 / 1 blocked, 2 clear, 3 mixed */
    uint8_t slot;       /* +0x26: the slot evaluated last */
    float d2;           /* +0x28: distance^2 to the squad centre when it was (re)added */
    float w;            /* +0x2c (1) */
    int on_net;         /* +0x30 */
    /* container B's entries (PeekNodes, 0x124 bytes): +0x34 per encounter slot
     * {standing {left, right}, crouched {left, right}}: the lean-out points' rays, 1 blocked, 2 clear, 3 unknown */
    uint8_t pk[15][2][2];
} EaglNodeEnt;

#define EAGL_NODESET_MAX 64
/* container A (squad node set +0x10) or B (+0xd48,
   PeekNodes, 32 entries, the peek rays) */
typedef struct {
    int type;           /* +8: the record type it holds (A 0 NavNodes, B 1 PeekNodes) */
    int cap;            /* 0x40 (A) / 0x20 (B) */
    int scan_g, scan_k; /* +0x14..+0x28: the scan over (groups x that type's records) */
    int active;         /* +0x2c */
    float acc;          /* +0x30: starts random 0..1 */
    EaglNodeEnt e[EAGL_NODESET_MAX];
    int n; /* +0xd34 */
} EaglNodeSet;

typedef struct EaglSquadAI { /* the squad and its node set */
    uint32_t crc;
    const char *name;
    int32_t groups[10]; /* +0x18: group CRCs, -1 empty */
    int ngroups, hw;    /* +0x40 / +0x44 */
    int mode;           /* +0x64: 0x27 / 0x28 / 0x29 (CAttackAndTakeNodeGroupsAction's IsAdvancing) */
    int active;         /* +0x4a: the node set exists (the first member joined) */
    float center[3];    /* node set */
    EaglNodeSet nav;    /* node set +0x10 (container A: NavNodes; AI) */
    EaglNodeSet peek;   /* node set +0xd48 (container B: PeekNodes; AI) */
    /* node set +0x3200 */
    EaglAgent *mem[32];
    int nmem;
    EaglEncTable *enc; /* squad +0x50 */
} EaglSquadAI;

typedef struct { /* what the node code needs from the world */
    /* the AI ray (layer 32): 1 when blocked; dist = distance from a to the hit (or |b - a|) */
    int (*ray)(void *ctx, const float a[3], const float b[3], float *dist);
    /* the ground snap's ray: the highest floor between ztop and zbot */
    int (*ground)(float x, float y, float ztop, float zbot, float *z);
    const EaglNav *nav;
    uint32_t (*rnd)(void *ctx); /* the game's generator */
    void *ctx;
    void (*log)(const char *line);
    /* a ForceBehavior telegram to a member's state machine */
    void (*force)(void *ctx, EaglAgent *member, uint32_t crc);
    /* (GERA) the same AI ray when only blocked / clear is wanted: the first hit ends it (optional; NULL:
     * `ray`). Blocked exactly when `ray` says so */
    int (*blocked)(void *ctx, const float a[3], const float b[3]);
} EaglSquadWorld;

/* a new level: the records of every NavNode / PeekNode / VehicleNode / VehicleGroundNode in .bpd order */
void eagl_squads_level(const Bpd *bpd, const EaglSquadWorld *w);
#ifdef GERA_LOG
/* (logging builds) describes what a blocked cover ray hits */
extern void (*eagl_squad_ray_why)(const float a[3], const float b[3], char *out, int n);
#endif
int eagl_squads_node_count(void);
int eagl_nodes_group_off(uint32_t crc); /* the group's node records off (+0x34 = 0); returns how many */
/* the group's records of a type (lists, registration order), and a record by its object's name */
int eagl_nodes_count(uint32_t crc, int type);
EaglNode *eagl_nodes_at(uint32_t crc, int type, int k);
EaglNode *eagl_nodes_named(const char *name);

void eagl_squad_init(EaglSquadAI *q, uint32_t crc, const char *name); /* no groups */
/* the SquadDef's StartingNodeGroup, StartingNodeGroup2 .. StartingNodeGroup10: slot k = the
 * name's hash, -1 when empty; +0x40 the count, +0x44 the highest slot + 1 */
void eagl_squad_starting_groups(EaglSquadAI *q, const char *const names[10]);
/* CReplaceNodeGroupsAction / CAttackAndTakeNodeGroupsAction; crc 0 entries are skipped by the
 * caller ("<not set>") */
void eagl_squad_set_groups(EaglSquadAI *q, const uint32_t *g, int n);
void eagl_squad_attack_and_take(EaglSquadAI *q, const uint32_t *g, int n, int advancing);
/* a member joins (the first one creates the node set and starts its scans) */
void eagl_squad_add(EaglSquadAI *q, EaglAgent *a);
void eagl_squad_remove(EaglSquadAI *q, EaglAgent *a);
/* the squad update's node part: the centre, then the container's update */
void eagl_squad_update(EaglSquadAI *q);

/* ---------------------------------------------------------------- node queries */
typedef int (*EaglNodeFilterFn)(const void *ctx, const EaglNodeEnt *e);
/* a scorer's result is the x87 value it leaves on the stack (unrounded; the pick rounds once) */
typedef double (*EaglNodeScoreFn)(const void *ctx, const EaglNodeEnt *e);
typedef struct {
    int nf;
    struct {
        EaglNodeFilterFn fn;
        const void *ctx;
    } f[10];
    int ns;
    struct {
        EaglNodeScoreFn fn;
        const void *ctx;
    } s[10];
    float w[10];
} EaglNodeQuery;
void eagl_nodeq_reset(EaglNodeQuery *q);
void eagl_nodeq_filter(EaglNodeQuery *q, EaglNodeFilterFn fn, const void *ctx);
void eagl_nodeq_score(EaglNodeQuery *q, EaglNodeScoreFn fn, const void *ctx, float w);
int eagl_nodeq_passes(const EaglNodeQuery *q, const EaglNodeEnt *e);
EaglNodeEnt *eagl_nodeq_pick(const EaglNodeQuery *q, EaglNodeSet *s);

/* the filters and scorers */
typedef struct {
    EaglNodeEnt *const *claimed;
} EaglNqClaim; /* (AI +0x1184) */
int eagl_nq_claim(const void *ctx, const EaglNodeEnt *e);
typedef struct {
    const EaglAgent *me;
    float spacing2;
} EaglNqSpacing;
double eagl_nq_spacing(const void *ctx, const EaglNodeEnt *e);
typedef struct {
    float me[3], target[3];
} EaglNqToward;
int eagl_nq_not_toward(const void *ctx, const EaglNodeEnt *e);
typedef struct {
    int slot;
} EaglNqCover;
int eagl_nq_cover(const void *ctx, const EaglNodeEnt *e);
typedef struct {
    const EaglAgent *me;
} EaglNqNear;
double eagl_nq_near(const void *ctx, const EaglNodeEnt *e); /* (2500 - d2) x 0.0004 */
typedef struct {
    float c[3], r2;
} EaglNqAway;
double eagl_nq_away(const void *ctx, const EaglNodeEnt *e);

/* the firing behaviours' parts */
typedef struct {
    int slot;
    int both;
} EaglNqCoverAny; /* +4 slot, +8 both */
/* cover(0) == 2, or both and cover(1) == 2 */
int eagl_nq_cover_any(const void *ctx, const EaglNodeEnt *e);
typedef struct {
    EaglNodeEnt *const *claimed;
} EaglNqNotClaimed;
int eagl_nq_not_claimed(const void *ctx, const EaglNodeEnt *e); /* not the AI's claimed entry */
typedef struct {
    const EaglAgent *me;
} EaglNqParallel;
int eagl_nq_parallel(const void *ctx, const EaglNodeEnt *e); /* |fwd . dir to node| < 0.7071 */
typedef struct {
    const EaglAgent *me;
} EaglNqRetreat;
int eagl_nq_retreat(const void *ctx, const EaglNodeEnt *e); /* fwd . dir to node < -0.7071 */
typedef struct {
    const EaglAgent *me;
    float r, spacing2;
} EaglNqSpacingRange;
double eagl_nq_spacing_range(const void *ctx, const EaglNodeEnt *e);
typedef struct {
    float target[3];
    float r;
} EaglNqPrefRange;
double eagl_nq_pref_range(const void *ctx, const EaglNodeEnt *e);
int eagl_node_cover(const EaglNodeEnt *e, int side, int slot, int stance); /* entry */

/* the Peek behaviours' parts */
typedef struct {
    float t[3];
    float r2min, r2max;
} EaglNqRange;
int eagl_nq_range(const void *ctx, const EaglNodeEnt *e); /* r2min < d2 < r2max */
typedef struct {
    float t[3];
    float r2;
} EaglNqFar;
int eagl_nq_far(const void *ctx, const EaglNodeEnt *e); /* d2 > r2 */
typedef struct {
    const EaglAgent *me;
} EaglNqPeekFacing;
int eagl_nq_peek_facing(const void *ctx, const EaglNodeEnt *e);
typedef struct {
    int slot;
} EaglNqPeekSlot;                                             /* (slot at +8) */
int eagl_nq_peek_slot(const void *ctx, const EaglNodeEnt *e);
typedef struct {
    int slot;
} EaglNqPopUp;
/* crouched blocked, standing clear */
int eagl_nq_popup(const void *ctx, const EaglNodeEnt *e);
/* the PeekNode's direction (record: +0x40) faces the AI's target (its last known position):
 * cos >= 0.9397 */
int eagl_node_peek_faces(const EaglNodeEnt *e, const EaglAgent *me);
/* the lean-out for an encounter slot: none when the target is clear both standing and crouched; stance 1
 * when only standing is clear, else 0; the first clear side (0 left, 1 right) of that stance */
int eagl_node_peek(const EaglNodeEnt *e, int slot, int *stance, int *dir);
int eagl_node_valid(const EaglNodeEnt *e); /* entry */
/* the AI's claim (AI +0x1184) holds an entry, as the engine's: the old entry's record 2 -> 1, the new one's
 * -> 2 (entries move when the container drops one, so the claim follows the slot, not the record) */
void eagl_node_claim(EaglNodeEnt **slot, EaglNodeEnt *e);
/* the entry of a record in a squad's container, NULL when it left */
EaglNodeEnt *eagl_nodeset_find(EaglNodeSet *s, const EaglNode *n);
void eagl_squad_describe(const EaglSquadAI *q, void (*log)(const char *line));

/* ---------------------------------------------------------------- the GEARS bonus effects (the miniboss NPCMutator) */
void eagl_bonus_reset(void); /* a new level */
/* kind 1: the squad's list (squad +0x54); kind 2: its encounter's (squad +0x50 -> +0x5b4) */
void eagl_bonus_add(EaglSquadAI *q, int kind, const void *owner, float armor, float aggr, float dmg);
int eagl_bonus_remove(EaglSquadAI *q, int kind, const void *owner); /* 1 when it was listed */
double eagl_bonus_armor(const EaglSquadAI *q);                      /* (the x87 sum, unrounded) */
double eagl_bonus_damage(const EaglSquadAI *q);
double eagl_bonus_aggr(const EaglSquadAI *q);
int eagl_bonus_count(const EaglSquadAI *q);
void eagl_squads_level_free(void); /* the level's teardown: its state as at the start-up */
