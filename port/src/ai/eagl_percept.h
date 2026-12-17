/* AI perception: the AI agents' list, the encounters' shared target tables, the vision sensor and the AI's
 * target object, as the Xbox executable runs them for NPC soldiers.
 * Original GERA code.
 *
 * Every AI controller (NPC AI, AIPlayer, AIVehicle) is linked into one list
 * (newest first, next at +0x1c). Each NPC AI owns a vision sensor (+0xb14, pool) that
 * sweeps that list a little every AI step (with 0.1); what it sees and loses goes to the encounter's
 * target table (encounter +0x60) and to the AI's own "visible" bits (target object +0x118).
 * The AI's target object (+0xb0) holds the chosen target and its last known position. */
#pragma once
#include <stdint.h>

typedef struct EaglAgent EaglAgent;

typedef struct { /* a target handle: {type, agent, script target} */
    int type;    /* 0 an AI agent, 1 a script target (none in the campaign's levels) */
    EaglAgent *agent;
    void *target;
} EaglTHandle;

typedef struct { /* an encounter target-table entry (0x40 bytes) */
    EaglTHandle h;
    float pos[3]; /* +0x10: where it was when first (re)seen */
    float eye[3]; /* +0x20: its eye there (+1.5, crouched +0.8) */
    int refs;     /* +0x30: how many of the encounter's AIs see it now */
} EaglTEntry;

#define EAGL_TTAB_MAX 20 /* 0x500 bytes of entries; the engine does not check the bound */
typedef struct {         /* the Encounter object's target table (+0x60) and what reads it */
    EaglTEntry e[EAGL_TTAB_MAX];
    int used;    /* +0x560 (table +0x500): entries added; "engaged" when >= 1 */
    int hw;      /* +0x564: slots in use (entries are never removed) */
    int team;    /* +0x5dc: the encounter's Team */
    int id;      /* GERA: the script's encounter index */
    int started; /* ran (flags 2 / 4) */
} EaglEncTable;

typedef struct {    /* the sensor's filter (sensor +0x1c, configured) */
    uint32_t flags; /* 1 field of view, 2 line of sight, 4 team, 8 health, 0x10 depth, 0x20 self */
    /* +4 .. */
    float cos_h, cos_v, fov_inv;
    int fov_mode;
    float fov_w;
    /* +0x18 .. */
    uint32_t team_mask;
    int team_inv;
    float team_w;
    /* +0x24 .. */
    float hp_thr;
    int hp_mode;
    float hp_w;
    /* +0x30 */
    int los_inv;
    float los_w;
    /* +0x38 .. */
    int depth_mode;
    float depth2, depth_inv2, depth_w;
} EaglFilter;

typedef struct { /* the vision sensor */
    EaglFilter f;
    int mode;          /* +0x74: 2 = report each candidate seen / lost (the only mode NPC AIs use) */
    int configured;    /* GERA: a state's Enter set it up; the callback +0x7c is set */
    float budget;      /* +0x84 */
    EaglAgent *cursor; /* +0x9c: the sweep's place in the AI list */
    int count;         /* +0xcc: candidates left in this sweep */
    float revalidate;  /* +0xd8 */
} EaglSensor;

typedef struct {   /* the AI's target object (AI +0xb0) */
    EaglTHandle h; /* +0x10 */
    float last[3]; /* +0x20: last known position */
    float eye[3];  /* +0x30 */
    float known_t; /* +0x40 */
    int known;     /* +0x44 */
    /* the aim model (each AI step, on a new target; the "springs" are plain copies) */
    float aim_pos[3];   /* +0x50: where the target is aimed at (its position, or the entry's while unseen) */
    float aim[3];       /* +0x80: the aim point: +0x50 + its eye height + +0x90 x the distance */
    float off[3];       /* +0x90: the aim offset (per metre of distance) */
    float rnd[3];       /* +0xc0: the random part of the offset */
    float rel[3];       /* +0xd0: the target's step displacement minus the AI's (the target's) */
    uint8_t lead_inacc; /* +0x100: lead by the inaccuracy instead of BlindFiringAccuracy (never set: 0) */
    uint8_t fired;      /* +0x101: set after a shot; the next re-rolls +0xc0 */
    /* +0x108: level (0 / 1 / 2 -> 10 / 25 / 50); its setter has no
       callers and the constructor leaves it: 0 (GERA assumption, zeroed memory) */
    int chance;
    float aim_t;     /* +0x104: the AI clock at the last aim update */
    float seen_t;    /* +0x10c: time the target has been seen (aim ramp), up to TimeUntilBestAim */
    EaglTEntry *ent; /* +0x114 */
    uint32_t vis;    /* +0x118: one bit per encounter-table slot, "this AI sees it" */
    int idx;         /* +0x11c */
    /* +0x120: inaccuracy multiplier, 1 (root telegram 0xdc changes it for a
       while, 0x8c restores 1; sent by player code: not ported) */
    float mul;
} EaglTargetInfo;

typedef struct {  /* the AI's aim tuning (target object +8 = AI +0xc00) */
    float inacc;  /* +0xc: the current inaccuracy (radians per metre, x 0.05 when used) */
    float lo, hi; /* +0x10 / +0x14: InaccuracyLowest / InaccuracyHighest x NPCAccuracy<difficulty> */
    float blind;  /* +0x1c: BlindFiringAccuracy (the lead factor, x 0.1) */
} EaglAimTuning;

typedef struct {                /* a player's pressure volume (AIPlayer +0xd70; from PlayerTuning) */
    float cos_h, cos_v;         /* [0] cos(PressureVolumeHFov / 2), [1] cos(PressureVolumeVFov / 2) */
    float dmin, dmax, corridor; /* [2] PressureMinDistance, [3] PressureMaxDistance, [4] PressureCorridorStart */
    float scale;                /* [5] (+0x14): 1 */
    float falloff;              /* [6] PressureFalloffStartAngle (rad) */
    float circle;               /* [7] PressureCircleRadius */
    float aggr_r2, aggr_mod;    /* [8] AggressionCircleRadius^2, [9] AggressionCircleModifier */
    float last;                 /* [10] (+0x28): the last value x 0.66 + 0.34 (1 inside the circle, 0 outside) */
    float m[4][3];              /* +0x40: right, forward, up, origin (each AIPlayer step) */
    int on;
} EaglPVol;

struct EaglAgent {
    EaglAgent *next; /* +0x1c */
    int kind;        /* 0 NPC AI, 1 AIPlayer */
    int team;        /* +0xb4c: the encounter's Team / the Player object's Team */
    int mode;        /* +0x28: 1 idle, 3 alert, 4 attack */
    /* the AI's copy of its character (+0x30 block): position +0x10, axes +0x30 / +0x40 / +0x50 (right,
     * forward, up), the step's displacement +0x70 and its length +0x60 */
    float pos[3], right[3], fwd[3], up[3], disp[3], speed;
    int have_pos;
    float hp, hp_max;    /* +0xd60 / +0xd64 */
    int crouch;          /* (NPC AI: always 0) */
    int attackers;       /* +0xbfc: AIs that chose it as their target */
    EaglEncTable *enc;   /* AI +0x1180 -> squad -> encounter */
    float time_best_aim; /* archetype TimeUntilBestAim (target object +8 -> +0x18) */
    EaglAimTuning aimt;
    /* AI +0xb50: the facing position (the target object's +0x50 while it has a
       target; character) */
    float face[3];
    int have_face;
    EaglSensor sen;
    EaglTargetInfo ti;
    EaglPVol pv; /* players: the pressure volume (agent; NPC AIs return none) */
    /* the hearing component (NPC AI +0xda0; eagl_hear.h), NULL others */
    struct EaglHearing *hear;
    /* kind 3 (the vehicle AI): its sensor's callback lost a target (event 2 with
       the visible bit changed): the 300 v-blank 0x8a timer follows (eagl_vehai.c) */
    uint8_t lost;
    void *u;
    const char *name;
    /* (kind 2 the turret AI, kind 3 the vehicle AI) its composite's object + 1 (0 none): the
       sight ray ignores the composite's own parts */
    int self_obj1;
};

/* the world the sensor needs: the AI line-of-sight ray (with layer 32: blocked by static collision of
 * filter type 0 or without bit 2), the AI clock, PlayerTuning's PlayerTargetBias, and the log */
typedef struct {
    int (*los_blocked)(void *ctx, const float a[3], const float b[3]);
    void *ctx;
    float player_target_bias;
    void (*log)(const char *line);
    /* telegram 0x80 to every member of an encounter's squads: an entry was added or seen again */
    void (*enc_telegram)(void *ctx, EaglEncTable *t, int msg);
    /* the game's random generator, for the aim offsets */
    uint32_t (*rand)(void *ctx);
    /* the encounter's investigate point (its ThreatPoints, eagl_script_enc_threat_point); 0 none */
    int (*threat_point)(void *ctx, int enc, float out[3]);
    /* the sight ray with an object's own parts ignored; NULL: los_blocked */
    int (*los_blocked_skip)(void *ctx, const float a[3], const float b[3], int skip_obj);
} EaglPerceptWorld;

void eagl_percept_world(const EaglPerceptWorld *w);
void eagl_percept_reset(void);                          /* a new level: no agents, no tables */
EaglEncTable *eagl_percept_encounter(int id, int team); /* the encounter's table (made on first use) */
/* (Encounter start, first time only): StartAwareOfPlayer adds every player of another team to the table
 * (added, then released: known to the encounter, seen by nobody) */
void eagl_percept_encounter_start(EaglEncTable *t, int aware);
/* that StartAwareOfPlayer part alone (the table's started flag untouched) */
void eagl_percept_enc_learn_hostiles(EaglEncTable *t);
/* a stimulus position noted in the encounter's table (no telegram) */
void eagl_percept_enc_note(EaglEncTable *t, EaglAgent *src, const float pos[3]);
/* (encounter vt): a random investigate point of the encounter (ThreatPoints); 0 none */
int eagl_percept_enc_threat_point(const EaglEncTable *t, float out[3]);
void eagl_percept_enc_refresh(int id); /* the referenced entries re-placed (each encounter's AI update) */
/* the agent becomes known to the encounter (telegram 0x80 if new), seen by nobody */
void eagl_percept_enc_learn(EaglEncTable *t, EaglAgent *a);

void eagl_percept_agent_init(EaglAgent *a, int kind, int team, EaglEncTable *enc, float hp, void *u, const char *name);
void eagl_percept_agent_link(EaglAgent *a);
/* NPCDied (a gun death's CFatalState): out of the encounters' target tables, the AIs holding it drop it */
void eagl_percept_npc_died(EaglAgent *dead);
/* NPCChangedTeam {the member's AI}: out of every encounter's target table */
void eagl_percept_changed_team(EaglAgent *a);
/* start: the encounter's Team (+0x5dc) and its target table emptied */
void eagl_percept_enc_set_team(EaglEncTable *t, int team);
/* the NPC AI's SetTeam, its perception parts: the target cleared, +0xb4c, the sensor's team mask */
void eagl_percept_set_team(EaglAgent *a, int team);
void eagl_percept_release_seen(EaglAgent *a); /* (CFatalState's Enter, the AI's destructor) */
void eagl_percept_agent_unlink(EaglAgent *a); /* the AI's destructor:; GERA also drops references */
/* the AI's copy of its character this step (facing: GERA yaw, forward (-sin, cos)) */
void eagl_percept_kin(EaglAgent *a, const float pos[3], float facing, int crouch);

/* the AI update: the target object (before the movement) and the vision sweep. clock: the AI clock. */
void eagl_percept_think(EaglAgent *a, float dt, float clock);
void eagl_percept_sense(EaglAgent *a, float clock, float vb); /* vb: the update's v-blanks (60 fps, step60.h) */

/* vision set-up as the states' Enter run it */
void eagl_percept_vision(EaglAgent *a, float depth, int fov, int fov_vert);
/* the vehicle AI's vision (mode 2, the callback; FOV(fov rad, 0, 0.8, ratio 1),
 * LOS(0, 1), depth(D, 0, 1.2), team(1 << team, inverted, 1); no health filter) */
void eagl_percept_vision_vehicle(EaglAgent *a, float depth, float fov_deg, int team);
/* the vehicle state machine's 0x8a: the target's encounter slot marked seen again (and referenced) */
void eagl_percept_resee(EaglAgent *a);
/* the target object's +0x30 (the target's eye where it was last known); 0 without a target */
int eagl_percept_aim_pos(const EaglAgent *a, float out[3]);
/* choose the target from the encounter's table; 1 when one was chosen */
int eagl_percept_select(EaglAgent *a);
void eagl_percept_clear(EaglAgent *a);
/* NPCForceTarget: the encounter's entry at slot as the target */
void eagl_percept_force_target(EaglAgent *a, int slot);

/* the target object's queries the movement uses */
int eagl_percept_has_target(const EaglAgent *a);
int eagl_percept_last_known(const EaglAgent *a, float out[3]);
int eagl_percept_led(const EaglAgent *a, float lead, float out[3]);
/* the squared distance to the target, unrounded (x87): in 3-D, in the plane (x, y); 1e30 none */
double eagl_percept_d2(const EaglAgent *a);
double eagl_percept_d2_xy(const EaglAgent *a);
float eagl_percept_dist2(const EaglAgent *a);
int eagl_percept_sees(const EaglAgent *a);
void eagl_percept_describe(const EaglAgent *a, void (*log)(const char *line));
/* the player's melee target (query, best-score mode): every other agent within range,
 * inside a cone of half-angle fov_deg / 2 (the AIPlayer's +0xc94 x 2 in degrees, 45 in single player), with a
 * clear line of sight and not self; the best by the filters' mean score. Then the
 * height test (self z - its z <= 0.3). NULL: none. */
EaglAgent *eagl_percept_melee_query(EaglAgent *self, float range, float fov_deg);

/* the aim model. Tuning: lo / hi = InaccuracyLowest / InaccuracyHighest x NPCAccuracy (the current
 * inaccuracy starts at hi), BlindFiringAccuracy; TimeUntilBestAim stays in time_best_aim. */
void eagl_percept_aim_tuning(EaglAgent *a, float lo, float hi, float blind);
int eagl_percept_aim(const EaglAgent *a, float out[3]); /* the aim point +0x80 */
void eagl_percept_aim_fired(EaglAgent *a);              /* a shot: +0x101 = 1 */
int eagl_percept_aim_chance(EaglAgent *a);
/* (in the behaviour-set update): AI +0xb50 = target object +0x50 while it has a target */
void eagl_percept_face_update(EaglAgent *a);
int eagl_percept_face(const EaglAgent *a, float out[3]); /* AI +0xb50; 0 never set */
/* a magnitude in [lo, hi) with a random sign (two draws), lo when lo == hi */
float eagl_percept_rand_signed(float lo, float hi);

/* the AI list (next = a->next); "active" agents are the players (NPC AIs answer 0) */
EaglAgent *eagl_percept_agents(void);
/* the agent's slot in the encounter's table, -1 none; the AI's visible bit for a slot (target +0x118) */
int eagl_percept_enc_slot(const EaglEncTable *t, const EaglAgent *a);
int eagl_percept_sees_slot(const EaglAgent *a, int slot);
/* the encounter's n-th used slot, -1 none; a slot in use (an agent or a target) */
int eagl_percept_enc_nth(const EaglEncTable *t, int n);
int eagl_percept_enc_used(const EaglEncTable *t, int slot);

/* the pressure volume: (fovs and the falloff angle in degrees, as PlayerTuning has them), its matrix
 * (position and forward direction), and its value at a point (also sets pv.last) */
void eagl_percept_pvol_init(EaglAgent *a, float hfov, float vfov, float dmin, float dmax, float corridor, float falloff,
                            float circle, float aggr_r, float aggr_mod);
void eagl_percept_pvol_place(EaglAgent *a, const float pos[3], const float dir[3]);
float eagl_percept_pvol(EaglAgent *a, const float p[3]);

/* ---- the mode-1 sensor: the turret AI's. The viewer is an agent that is not in the AI list
 * (kind 2: its pos / right / fwd / up are the turret's pivot joint; the sight ray starts at its position). */
typedef struct EaglSensor1 {
    EaglFilter f;
    EaglAgent *held;   /* +0x10 */
    float held_score;  /* +0x18 */
    float hyst;        /* +0x78 (0) */
    float budget;      /* +0x84 */
    EaglAgent *cursor; /* +0x9c */
    EaglAgent *best;   /* +0xbc */
    float best_score;  /* +0xc8 */
    int count;         /* +0xcc */
    float reval;       /* +0xd8 */
    int dropped;       /* GERA: the held agent was removed since the owner last looked */
} EaglSensor1;
void eagl_percept_turret_sensor(EaglSensor1 *s, float fov_deg, float depth, int team, float *stagger);
/* 0 nothing new, 1 a target held (the callback's event 0), 2 the held one lost (event 2) */
int eagl_percept_s1_sense(EaglSensor1 *s, EaglAgent *viewer, float amount, float vb);
void eagl_percept_s1_drop(EaglSensor1 *s, EaglAgent *a);
void eagl_percept_s1_unregister(EaglSensor1 *s);
void eagl_percept_level_free(void); /* the level's teardown: its state as at the start-up */
