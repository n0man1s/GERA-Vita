/* AI hearing: the stimulus broadcast and each NPC AI's hearing component (the "stimulus memory"), as the Xbox
 * executable runs them. Original GERA code.
 *
 * A noise (a gunshot through, a bullet impact, an explosion, a hit on a character) is offered to every
 * agent of the AI list (newest first) whose answers a hearing component: only NPC AIs (returns
 * itself; AIPlayer and AIVehicle return 0). The component (NPC AI +0xda0, with only a
 * destructor) is told through: a source of a team the listener does not count as an enemy is ignored;
 * otherwise, within the radius (strictly), the listener's state machine gets 0x66 (types 1..4) or 0x65 at once, and
 * the noise goes into a 15-entry memory sorted by a value that is both its priority and its lifetime. While the AI is
 * alert the loudest entry is reported once as telegram 0x22b / 0x22c to the AI's owner: no object in the game handles
 * those (nor 0x22d), and nothing reads the memory's top (have no callers), so the memory has no
 * effect beyond its own state; GERA keeps it, and logs the telegrams. */
#pragma once
#include <stdint.h>

typedef struct EaglAgent EaglAgent;

enum {                           /* type (callers: 1, 2 and 4 only) */
       EAGL_NOISE_SHOT = 1,      /* from the gun's shot: radius = the weapon's Loudness */
       EAGL_NOISE_EXPLOSION = 2, /* radius 40 */
       EAGL_NOISE_IMPACT = 4,    /* bullet impacts (6.0), a character hit or thrown (10.0) */
       EAGL_NOISE_65 = 0x65      /* (handled; no caller) */
};

#define EAGL_HEAR_N 15
typedef struct {          /* a memory entry (0x40 bytes) */
    uint8_t used;         /* +0x00 */
    float pos[3];         /* +0x10 (w +0x1c = 1) */
    int kind;             /* +0x20: mapping of the type (1 .. 7) */
    const EaglAgent *src; /* +0x24: the source's (AI +0x24); here the agent */
    uint8_t on_net;       /* +0x28: the noise is on the AI network */
    int rank;             /* +0x30: its place among the used entries after the sort */
    uint8_t told;         /* +0x34: reported */
    float value;          /* +0x3c: priority and lifetime (0.01 off every AI step) */
} EaglStim;

typedef struct EaglHearing { /* NPC AI +0xda0 */
    EaglAgent *ai;           /* +4 (and +8: its copy of the character, position = ai->pos) */
    EaglStim e[EAGL_HEAR_N]; /* +0x10 */
    int count;               /* +0x3d0 */
    EaglStim *top;           /* +0x3d4: the entry of the highest value (a slot, moved by the sort) */
} EaglHearing;

typedef struct {
    void *ctx;
    int (*on_net)(void *ctx, const float p[3]);
    /* the stimulus message to the listener's state machine: 0x65 / 0x66 with the source */
    void (*deliver)(void *ctx, EaglAgent *listener, int id, EaglAgent *src);
    void (*log)(const char *line);
} EaglHearWorld;

void eagl_hear_world(const EaglHearWorld *w);
void eagl_hear_init(EaglHearing *h, EaglAgent *ai); /* also sets ai->hear */
/* src = the source's AI, NULL for none (an object's
 * shot, a turret); the first and the last two arguments are not read */
void eagl_hear_noise(EaglAgent *src, const float pos[3], int type, float radius);
/* (in the AI update, before the vision sweep) */
void eagl_hear_step(EaglHearing *h, float vb);
void eagl_hear_mode(EaglHearing *h, int old_mode, int mode); /* AI after a mode change */
int eagl_hear_hostile(int listener_team, int src_team);
void eagl_hear_forget(const EaglAgent *gone);                /* GERA: before a removed soldier's agent is freed */
void eagl_hear_level_free(void);                             /* the level's teardown: its state as at the start-up */
