/* The character action of EALA::Character: the request queue and hierarchical state
 * machine every NPC runs (Xbox: post, accept, update,
 * processor, handler) and its move sub-object (action +0x150): stand (state 1), start (0x16 /
 * 0x17), moving (2), approach / stop (0x1b), the per-step update and its
 * phase functions (cycle planner, final approach, stop, short move).
 * Original GERA code.
 *
 * The character side is a host: its position and facing, the root motion its animation produced this step
 * (the provider's +0x1c0 / +0x1e0, character) and the motion handed back,
 * the entries it plays, the blackboard values it reads by name, the AI mode and
 * target, and the telegrams sent to the requester. */
#pragma once
#include <stdint.h>
#include "anim/eagl_loco.h"

typedef struct {
    void *u;
    void (*position)(void *u, float p[3]); /* character */
    float (*facing)(void *u);              /* provider: yaw (0 faces +Y, + turns towards -X) */
    void (*motion)(void *u, float m[3]);   /* this step's displacement (world) */
    float (*motion_yaw)(void *u);          /* this step's yaw */
    void (*set_motion)(void *u, const float local[3], float yaw); /* provider: local motion */
    int (*play)(void *u, const char *entry, float blend);         /* 0 when missing */
    float (*fvar)(void *u, const char *name);              /* provider: Stance, Pressure, AllowNudging ... */
    int (*ai_mode)(void *u);                               /* AI: 1 idle, 3 alert, 4 / 6 attack, 7 meat shield */
    int (*has_target)(void *u);                            /* on the AI's target object */
    void (*target)(void *u, float p[3]);                   /* character */
    double (*target_dist)(void *u);                        /* (unrounded: the original compares it on the x87) */
    void (*notify)(void *u, int token);                    /* action: telegram to the requester */
    const char *(*anim_field)(void *u, const char *field); /* the AnimationSet's string field */
    void (*log)(void *u, const char *line);
    /* the character's weapons (character -> the character itself): EAGL_FIRE_* below */
    void (*fire)(void *u, int op, float param);
    int (*anim_state)(void *u); /* character +0x320 (animation event c811's value) */
    /* the death state's entry after DeathAnimation: +0x320 == 4 ->, then */
    void (*death_enter)(void *u);
    /* melee: the AI's "NPCHitReaction" string (AI; the entry the hit reaction (state
     * 0xb) and the melee death (0x14) play in their graphs), and the character's side effects of the melee states:
     * EAGL_MELEE_* below (speech, the melee death's +0xa94 / / +0x14c) */
    const char *(*hit_reaction)(void *u);
    void (*melee)(void *u, int op, int param);
    /* the game's generator (PopUpShoot's) */
    float (*frand)(void *u, float lo, float hi);
    /* (the joint trackers, eagl_track.h): the world matrix's X / Y rows,
     * the trackers' switches (which 0: the aim) / (1: the head), and +0xab0 (set: the head is left
     * alone; only the grenade behaviours set it) */
    void (*axes)(void *u, float x[3], float y[3]);
    void (*track)(void *u, int which, int on);
    int (*head_held)(void *u);
    /* with the listener the Play gives the new root (root +0x10): EAGL_LIS_ACTION (the
     * action's +4: event 0x28) or EAGL_LIS_MOVE (the move: event 0x2b). Set after the
     * initialiser; when NULL, play is used */
    int (*play_l)(void *u, const char *entry, float blend, int listener);
} EaglMoveHost;
enum { EAGL_LIS_NONE, EAGL_LIS_ACTION, EAGL_LIS_MOVE };
enum {
    EAGL_MELEE_SPEECH,      /* character */
    EAGL_MELEE_DEATH_ENTER, /* (the deaths): +0xa94 = 0 */
    EAGL_MELEE_TORSO,       /* character (the shooting states) */
    EAGL_MELEE_A95,         /* character +0xa95 = param */
};
enum {
    EAGL_FIRE_BEGIN, /* +0xea5 = 1 (the guns' NPC burst mode follows) */
    EAGL_FIRE_END,   /* +0xea5 = 0, every gun mode 1 */
    EAGL_FIRE_RIGHT, /* the right gun's mode 0 */
    /* both guns' mode 0; neither cooling down:
       the left gun's cooldown = param (v-blanks) */
    EAGL_FIRE_BOTH
};

typedef struct {
    int id;
    float f;
    int b, c, tok;
} EaglActEvent; /* {id, dt or 0, b, c}; tok: a request's token */
#define EAGL_ACTQ 32
typedef struct {
    EaglActEvent e[EAGL_ACTQ];
    int head, n;
} EaglActQueue;

/* the AI movement component (AI +0x1e0): its path (+0x10: points 32 bytes apart, count +0x810,
 * current +0x814; the original adds at most 64), FinalDestination (+0x820) with how it follows a target (+0x84c: 0
 * fixed,
 * 1 the target's last known position, 2 that led by its velocity x +0x894; +0x850), the mode (+0x858: 0 none,
 * 1 spline path, 2 network path, 3 direct), the mode-3 refresh time (+0x85c) and a teleport (+0x880 / +0x890) */
typedef struct {
    float p[64][3];
    int n, cur;
} EaglMovePath;
typedef struct EaglMoveComp {
    EaglMovePath path;
    float final_dest[3];
    int target_mode, target_param;
    int mode;
    float refresh_at, lead;
    float teleport[3];
    int teleport_on;
} EaglMoveComp;

typedef struct {   /* the move sub-object (action +0x150); field offsets in the comments */
    int phase;     /* +0xc: 0 stand, 1 start, 2 cycle, 3 approach / stop, 4 short move */
    int gait;      /* +0x10: 0 run, 1 crouch, 2 meat shield, 3 idle walk, 4 slow move */
    int fn;        /* +0x14: the phase function (MF_*) */
    float dest[3]; /* +0x20: the steering point (copy of +0xb0) */
    float face[3]; /* +0x30: the facing target */
    float pos[3];  /* +0x40: the position estimate */
    float prev[3]; /* +0x50: last step's position */
    float facing;  /* +0x60 */
    float stuck;   /* +0x68: time moving too slowly */
    /* +0x6c: 1 face the target, 2 started, 4 stopping, 8 / 0x10 re-plan,
       0x20 the gait has Start records, 0x40 stop clip, 0x80 re-solve */
    uint32_t flags;
    float h_face;                 /* +0x70: heading to the facing target (relative, negated) */
    float steer;                  /* +0x74 */
    float steer_p;                /* +0x78: SteerAngle */
    float h_dest;                 /* +0x7c: heading to the steering point */
    float move_h;                 /* +0x80: heading of the planned velocity */
    float move_p;                 /* +0x84: MoveAngle */
    float speed_scale;            /* +0x88 */
    float speed;                  /* +0x8c: speed factor (MoveSpeed = +0xe0 x +0x8c) */
    float inside;                 /* +0x90 */
    float final_dest[3];          /* +0xa0: the destination (projected) */
    float ground[3];              /* +0xb0: the steering point on the ground */
    float adjust[3];              /* +0xd0: nudging adjustment (per second) */
    float speed_mul;              /* +0xe0 */
    float timer;                  /* +0xe4 */
    float start_dist;             /* +0xec */
    const EaglLocoRec *rec;       /* +0xf0: the record being played */
    const EaglLocoSet *blk[5][5]; /* +0xf4: per gait {type, Start, Cycle, Stop, ShortMove} */
} EaglMove;

typedef struct EaglAction {
    EaglMoveHost h;
    const EaglLoco *loco;
    int cur, target, trans;         /* processor +4 / +8 / +0xc */
    EaglActQueue iq, xq;            /* internal (+0x1c) and external (+0x78) queues */
    int tokens[0x28];               /* +0xac: each request's token, sent back on completion */
    uint8_t busy74, busy75;         /* +0x74 interrupt, +0x75 a move or other action is running */
    uint8_t f15c, f15d, f15e, f15f; /* +0x15c .. +0x15f */
    /* +0x14c: a death state was entered */
    uint8_t f14c;
    /* the playing entry's listener: 0 the action's (+4: its end is
       0x28), 1 the move's (0x2b, plays) */
    uint8_t listen_move;
    int ai_mode, crouch; /* +0x160 / +0x164: what the idle clip was chosen for */
    /* character +0xab4 SteerAngle, +0xab8 MoveAngle, +0xabc MoveSpeed,
       +0xac0 Acceleration */
    float vars[4];
    EaglMoveComp *mc; /* the AI's movement component (read by name / in the engine) */
    EaglMove m;
    int logged[8];
    char gag_ref[128]; /* state 0x18: the gag animation's reference (request 0x1e's parameter) */
    char field[48];    /* state 0x19: the field name request 0x1f carries (MeatShieldGrab) */
} EaglAction;

/* the character's graph variables written by the move action */
enum { EAGL_VAR_STEER, EAGL_VAR_MOVEANGLE, EAGL_VAR_MOVESPEED, EAGL_VAR_ACCEL };

/* + gait blocks */
void eagl_action_init(EaglAction *a, const EaglMoveHost *h, const EaglLoco *loco, EaglMoveComp *mc);
/* queue a request {id, token, b, c} (1 stand, 2 move, 3 move with the crouch start, ...) */
void eagl_action_post(EaglAction *a, int id, int token, int b, int c);
/* the post with a field name as its parameter (request 0x1f: the AnimationSet field it plays; the original queues the
 * string's pointer, GERA keeps the name until the request is taken) */
void eagl_action_post_field(EaglAction *a, int id, int token, int b, const char *field);
/* the AI's action interface: the request accepted at once (its token, the internal queue, then
 * processed), past the external queue and its busy flags (CFatalState's request 0x1b) */
void eagl_action_accept(EaglAction *a, int id, int token, int b, int c);
void eagl_action_clear(EaglAction *a);
/* the same with a field name as the request's parameter (request 0x1f: state 0x19 plays that field, blend 0.15) */
void eagl_action_accept_field(EaglAction *a, int id, int token, int b, const char *field);
/* accept queued requests, then the state's update (event -3); call after the animation step */
void eagl_action_update(EaglAction *a, float dt);

/* a gag's PlayAnimation on the character: the action reset, then request 0x1e
 * (state 0x18) with the "path/file:entry" reference and the token (0x17c when the gag waits for it, else -1) */
void eagl_action_gag_anim(EaglAction *a, const char *ref, int token);
/* the animation entry the character is playing ended (event 0x28) */
/* the action's own listener (+4): event 0x28 (the ragdoll's finish) */
void eagl_action_entry_done(EaglAction *a);
/* the track's root stopped playing: the listener the entry was played with, 0x28 or the move's 0x2b */
void eagl_action_entry_end(EaglAction *a);
/* a MessageOperation that reached listener l (EAGL_LIS_ACTION: 0x28, EAGL_LIS_MOVE: 0x2b) */
void eagl_action_listener_msg(EaglAction *a, int l);
/* the character's provider (a soldier's): the track's root stopped playing */
void eagl_action_root_stopped(EaglAction *a);
/* the AIObstacleAvoid objects the moving characters steer around: next(ctx, &it, pos,
 * r) gives the next one (it from 0), 0 at the end */
void eagl_move_set_obstacles(int (*next)(void *ctx, int *it, float pos[3], float *r), void *ctx);
const char *eagl_action_state_name(int s);
void eagl_move_level_free(void); /* the level's teardown: its state as at the start-up */
