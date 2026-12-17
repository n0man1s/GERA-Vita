/* The NPC state machine and the AI's behaviour framework, as the Xbox
 * executable runs them for NPC soldiers. Original GERA
 * code.
 *
 * The state machine is a hierarchical state machine of the bus framework (dispatch: the active leaf's
 * message map first, then its parents'). CNPCStateMachine's Init adds 12 children directly under the
 * root; GERA has CIdleState, CAlertState and CAttackState. Message maps are built at start-up: the rows go into the map
 * passed on the stack (so the root's map gets table
 * CIdleState's gets, CAlertState's gets, CAttackState's
 * gets).
 *
 * Behaviours (bus objects with their own small state machine at +0x18) live in the AI controller
 * and are grouped into behaviour sets by AI mode: mode 1 idle (+0x2270), 3 alert (+0x2378), 4 attack
 * (+0x2588), 6 (+0x2480, empty), 7 meat shield (+0x2d04). Times are in v-blanks (the game's frame step). */
#pragma once
#include "ai/eagl_percept.h"
#include "ai/eagl_squad.h"
#include "char/eagl_eye.h"
#include "world/eagl_timer.h"

enum {                              /* message ids (numeric as in the executable; named ones are CRCs there) */
       NPCSM_CREATE = 0x4e,         /* the creation telegram */
       NPCSM_HEARD_65 = 0x65,       /* stimulus: type 0x65 */
       NPCSM_HEARD_66 = 0x66,       /* stimulus types 1..4 / 0x66 */
       NPCSM_TARGET_NEWS = 0x80,    /* the encounter table gained / regained an entry */
       NPCSM_REEVALUATE = 0x167,    /* the behaviour set asks for a new choice */
       NPCSM_BEHAVIOR_DONE = 0x245, /* a behaviour finished */
       NPCSM_MOVE_DONE = 0xef,      /* the character action's move request completed (token 0xef) */
       NPCSM_BEH_TIMER = 0x8a,      /* behaviour timers (AlertStand / AlertTakeCover, 60 v-blanks) */
       NPCSM_WEAPON_FIRE = 0xce,    /* animation event c804 (character -> +0x14c): value = hand */
       NPCSM_GAG_ANIM_DONE = 0x17c, /* a gag's PlayAnimation finished (request 0x1e's token, CGagState) */
       NPCSM_CHOOSE = 0x1000,       /* "ChooseBehavior" */
       NPCSM_SURPRISE_DONE,         /* "SurpriseAnimationDone" */
       NPCSM_SPOOFED,               /* "HaveSpoofedTarget" */
       NPCSM_ALERT_REST,            /* "AlertRestOfSquad" */
       NPCSM_FAILED_TOO_MANY,       /* "FailedTooManyBehaviors" */
       NPCSM_BUMPED,                /* "BumpedByPlayer" */
       /* "FailedToMakeProgressDuringMove" (the move action's stuck notice) */
       NPCSM_FAILED_PROGRESS,
       /* melee */
       NPCSM_STRIKE_DONE,  /* "MeleeStrikeDone": request 0xd's token */
       NPCSM_MADE_CONTACT, /* "NPCMadeMeleeContact": the strike's event cb1e to the behaviour */
       NPCSM_STUN_TIMER,   /* "StunnedState": CMeleeStunnedState's timer */
       /* a melee hit (event cb0b / cb1e -> the target agent's): data = EaglNpcMelee */
       NPCSM_MELEE_HIT = 0x37,
       NPCSM_ACTION_22 = 0x22,  /* the token of the hit reaction / melee death requests (0xf / 0x1a with 0x22) */
       NPCSM_BULLET_HIT = 0x2e, /* the damage telegram (here only as CTakeMeleeHitState sees it) */
       /* animation event c80a (+0x14c; CAttackState: to a behaviour taking
        * kind 6): value = the hand */
       NPCSM_GRENADE_HAND = 0xfe,
       NPCSM_DIVE_DONE = 0xc2,  /* the grenade dive's token (request 0x25) */
       NPCSM_FIRE_DONE = 0x241, /* the token of CMoveThenFireBehavior's last fire request: fire again */
       /* the meat shield */
       NPCSM_MS_GRAB = 0x3f, /* grabbed (root 0x3f / 0x39 -> CMeatshieldedState): data = EaglNpcMsGrab */
       NPCSM_MS_GRAB2 = 0x39,
       NPCSM_MS_HOLD = 0x40, /* the captor holds it (the player's right idle): the struggle */
       /* let go (the arms' cb0f / cb11; the player's DeadState): CMeleeStunnedState */
       NPCSM_MS_FREE = 0x41,
       NPCSM_MS_FREE2 = 0x3a,      /* the captor's link replaced */
       NPCSM_MS_NECKSNAP = 0x42,   /* the arms' cb12 / the captor's MeatShieldKill cb1c: CMeleeFatalState NeckSnap */
       NPCSM_MS_SUFFOCATED = 0x43, /* (to a captor) its hostage suffocated: the player's ReleaseSuffocated */
       NPCSM_MS_HIT = 0x44,        /* the player's shield took a hit: MeatShieldHit */
       /* the shield ran out (cb13): CMeleeFatalState Meatshield; to a captor: its hostage died */
       NPCSM_MS_DEATH = 0x45,
       NPCSM_MS_HOSTAGE_HIT = 0x47, /* (to a captor) its hostage was shot */
       NPCSM_MS_SUFFOCATE = 0x48,   /* the captor's MeatShieldKill cb1d: CMeleeFatalState Suffocate */
       NPCSM_MS_TOKEN_40 = 0x40,    /* the token of the MeatShieldHit request (0x15): the struggle again */
       NPCSM_MS_GRAB_DONE =
           0x1100,         /* "MeatShieldGrabDone": the captor's request 0x1f (MeatShieldGrab) ended */
       NPCSM_MS_KILL_DONE, /* "KillMeatShieldDone": the captor's request 0x21 (MeatShieldKill) ended */
       NPCSM_MS_GRAB_MSG,  /* "GrabMeatShield": the grab now */
       /* the explosions' knock-back */
       /* "KnockbackAnimDone": request 0x27's token (CKnockBackState Enter:
          was 0x1200, the same value as ForceBehavior) */
       NPCSM_KNOCK_DONE = 0x1250,

       NPCSM_FORCE_BEHAVIOR = 0x1200, /* "ForceBehavior": value = the behaviour's CRC */
       NPCSM_FORCE_TARGET,            /* "NPCForceTarget": value = the encounter slot */
       NPCSM_ORDER_TO_FIRE,           /* "OrderToFire" (GroupFire's timer) */
       NPCSM_FAILED_START_GFAA,       /* "FailedToStartGroupFireAndAdvance" */
       NPCSM_DUCK_TIMER_DONE,         /* "DuckTimerDone": Action_AttachedDuckAndCover's timer */
       NPCSM_TIMER_8E = 0x8e,         /* CallOutPlayerLocation's timer */
       /* Action_UseInteractiveObject */
       NPCSM_UIO_EXIT_DONE = 0x23, /* the token of its exit animation request (0x1f with 0x23) */
       /* the interactive objects' scheduler lets go of it */
       NPCSM_UIO_CANCEL = 0xc0,
       NPCSM_CSA_COMPLETE = 0x1300, /* "CSA_Complete" */
       /* the eye powers, the NPC side */
       NPCSM_EYE_SHOCK = 0x57, /* an eye shield's discharge at this NPC: data = EaglNpcMelee */
       /* the EM hack: data = float[2] {v-blanks, AccuracyModifier} */
       NPCSM_EYE_HACK = 0xdc,
       NPCSM_EYE_HACK_END = 0x8c,  /* its timer */
       NPCSM_SHIELD_DOWN = 0x1400, /* "OnSendDeactivateEyeShield" */
       /* "PlayerWeaponUpdateEvent": src the player's agent,
          value the voice type: 0x1f a power selected, 0x20 the shield on, 0x1d a reload,
          0x16 now dual-wielding, 0x17..0x21 the picked-up weapon's AIVoiceCallOnPickup,
          0x22 a hostage taken */
       NPCSM_PLAYER_WEAPON,
       /* the Magnetic Field */
       /* a fast ragdoll's bump: root -> CKnockBackState; data = float[3] its
          key body's velocity (the knock-back's direction) */
       NPCSM_FIELD_BUMP = 0x58,
       /* the field takes it: root -> CMagneticFieldState; src the player */
       NPCSM_FIELD_GRAB = 0x59,
       /* the throw: root -> CThrownState; data = float[5] {dir, 1, power} */
       NPCSM_FIELD_THROW = 0x3e,
       NPCSM_FIELD_RELEASE = 0x5e, /* let go: CMagneticFieldState */
       NPCSM_TOKEN_24 = 0x24,      /* the token of request 0xe */
       NPCSM_FIELD_READY = 0x1500, /* "EyePowerTargetReady" (CMagneticFieldState's timer) */
       /* "MiniBossDied" (CRC 0xe5c9c27a, the miniboss NPCMutator's death through):
        * data = float* MinibossPanicTime; root */
       NPCSM_MINIBOSS_DIED = 0x1600,
};
typedef struct {     /* the grab telegram's payload (bytes [0] / [1]) */
    uint8_t player;  /* 1: a player grabbed it (request 0x12, PVN), 0: an NPC (request 0x11) */
    uint8_t forward; /* the grabber faces it: the Front entries, a half turn */
} EaglNpcMsGrab;

typedef struct {          /* the melee hit message */
    float damage;         /* +0x18 */
    const char *reaction; /* +0x14: the hit reaction's entry (MeleeRight, JabbedLeft ...) */
    int type;             /* +0x1c: the punch type (the event's value: 0 / 1 the hands; 8 / 9 special) */
    int player;           /* +8: the attacker's player index, -1 for an NPC (0xff) */
    EaglAgent *attacker;  /* +0xc: the attacker's AI */
    uint32_t wtype;       /* +0x10: the attacker's weapon type */
} EaglNpcMelee;

typedef struct {
    int id;
    EaglAgent *src;   /* the sender / stimulus source (msg +0xc), or NULL */
    uint32_t value;   /* a telegram's parameter (msg +0xc: 0xce's hand) */
    const void *data; /* 0x37: the EaglNpcMelee */
} EaglNpcMsg;

typedef struct EaglNpcSM EaglNpcSM;
typedef struct EaglBeh EaglBeh;

typedef struct { /* what the state machine needs from its NPC */
    void *u;
    const char *name;
    float (*arch_f)(void *u, const char *field, float d); /* the archetype's fields */
    int (*arch_i)(void *u, const char *field, int d);
    const char *(*npc_s)(void *u, const char *field);     /* the NPC instance's strings */
    int (*npc_b)(void *u, const char *field, int d);
    /* the character action (AI +0x2f7c, interface): +8 post, +4 clear */
    void (*act_post)(void *u, int id, int token, int b, int c);
    void (*act_clear)(void *u);
    /* a message to every member of the encounter's squads */
    void (*broadcast)(void *u, const EaglNpcMsg *m);
    void (*log)(void *u, const char *line);
    /* the archetype's BehaviorFile: a CRC list (-1 without the file) and a float field that
     * may be missing (0 when missing) */
    int (*beh_list)(void *u, const char *list, uint32_t *crc, int max);
    int (*beh_f)(void *u, const char *field, float *v);
    uint32_t (*rnd)(void *u);       /* the game's generator */
    EaglSquadAI *(*squad)(void *u); /* AI +0x1180 (the node set) */
    /* the movement for a MoveBehavior's start: FinalDestination = p, then the path
     * request; returns 1 (a path), -1 (none) or -2 (already there) */
    int (*move_to)(void *u, const float p[3]);
    void (*path_reset)(void *u);
    void (*stance)(void *u, int crouch); /* AI -> movement */
    float difficulty;                    /* DifficultyTuning NPCAggressiveness<level> */
    /* CAttackState 0xce without a behaviour that takes it: the character's hand select,
     * then AI -> character (aim the gun, burst mode) */
    void (*fire_event)(void *u, uint32_t value);
    /* CGagState: its director runs the gag (the level script, eagl_script_npc_gag); 0 none started */
    int (*gag_start)(void *u, const char *gag);
    void (*gag_stop)(void *u);          /* the state left while its gag runs */
    void (*gag_event)(void *u, int id); /* 0x17c / 0xef to the director */
    /* melee */
    /* root: mode 0 health, 1 armour, 2 both */
    void (*damage)(void *u, float dmg, int mode);
    float (*health)(void *u); /* root -> +0 */
    float (*now)(void *u);    /* the game time, seconds */
    /* CMeleeFatalState's Enter: the soldier is dead (GERA) */
    void (*melee_fatal)(void *u);
    /* CMeleeStunnedState: character +0xa94 / +0xd1c, (0 on Enter, 1 on Exit); speech
     * */
    void (*stunned)(void *u, int on);
    float health_mult; /* NPCHealth<difficulty> */
    /* the character's voice line (AI -> character, VoiceType): the behaviours'
     * starts ask for 0x10 (MoveThenFire), 0x13 (MoveBehavior), 0x27 (MoveWhileShooting) */
    void (*speech)(void *u, int type);
    /* the meat shield. AI: the partner +0xd00, the offset +0xd10 (a half turn
     * about z when flip, translation t), the character's placement mode +0x230 (4 turn only, 1 / 2 turn and place) and
     * +0x234 = 0; outside modes 0 / 2 / 4 the collision layer is kept (+0x33ec) and set to 0x2a, the hit body to 0x1d.
     * AI: no partner, mode 0, the kept layer back while alive (health > 0.1) */
    void (*ms_attach)(void *u, EaglAgent *partner, int mode, int flip, const float t[3]);
    void (*ms_detach)(void *u);
    /* character (the proxy's layer): 3 / 10, or (-1) the hostage's set of the player's grab
     * (the hit body 0xff) */
    void (*ms_layer)(void *u, int layer);
    void (*ms_flags)(void *u, int on);          /* +0xa94 CanForceAim, +0xd1c HeadTrackPlayer */
    void (*ms_hide)(void *u, int hide);         /* the guns hidden */
    void (*set_health)(void *u, float h);       /* root -> +0 */
    void (*user_msg)(void *u, const char *msg); /* a user message to the level */
    void (*dmg_msg)(void *u);                   /* root: the NPC's NPCDamageMessage list */
    /* a telegram from this NPC to an agent (the player's FirstPersonViewScript or a soldier's AI) */
    void (*send)(void *u, EaglAgent *to, int id);
    int (*is_player)(void *u, const EaglAgent *a);
    void (*target_clear)(void *u); /* AI */
    /* the action's accept with a field name as the parameter (requests 0x15 MeatShieldHit, 0x1f
     * MeatShieldGrab) */
    void (*act_accept_field)(void *u, int id, int token, int b, const char *field);
    void (*act_accept)(void *u, int id, int token, int b, int c);
    void (*act_end_entry)(void *u);                               /* event 0x28 into the action's queue */
    /* an NPC agent's state machine, NULL others */
    struct EaglNpcSM *(*npc_sm)(void *u, const EaglAgent *a);
    void (*collide_pair)(void *u, EaglAgent *other, int on); /* (0: no collision between the two) */
    /* the hostage placed in front of its captor (mode 6: moved there over 20 v-blanks) */
    void (*ms_place)(void *u, EaglAgent *captor);
    void (*aim_joints)(void *u, int on); /* the aim joints (JO_aim / JO_thoracic / JO_lumbar1) */
    /* AI (the blackboard is the state machine's
       bb; this only tells the host: the log) */
    void (*var)(void *u, const char *name, float v);

    /* character +0xa94 (CanForceAim) alone */
    void (*force_aim)(void *u, int on);
    int (*speaking)(void *u);               /* the speech manager has an entry for it */
    int (*player_pos)(void *u, float p[3]); /* player 0's position; 0 none */
    /* the PlayerLocationTriggers (list, creation order): the first the player is in (+0x4d), not spent (+0x4c)
     * and whose PlaySoundSample (+0x48) is not "none": its index and alias, or -1; spent: OneShotAudio -> +0x4c = 0 */
    int (*callout_plt)(void *u, uint32_t *alias);
    void (*callout_spent)(void *u, int plt);
    void (*say_alias)(void *u, uint32_t alias); /* character */
    /* Action_UseInteractiveObject. The scheduler of the soldier's encounter (eagl_script.h): its weight
     * for it, the claim (the trigger and its use spot; -1 none), the use, the trigger's
     * animation fields and the zone's line */
    float (*uio_weight)(void *u);
    int (*uio_claim)(void *u, float spot[3]);
    void (*uio_use)(void *u, int trig);
    const char *(*uio_anim)(void *u, int trig, int exit);
    uint32_t (*uio_alias)(void *u, int trig);
    void (*act_post_field)(void *u, int id, int token, int b, const char *field); /* with a field name */
    void (*say_owned)(void *u, uint32_t alias); /* character (attached to it) */
    /* the eye powers. The NPC shield object (AI +0x2fe0): (NPC_Eye_Shield_On
     * and NPC_Eye_Energy_Loop on the character, +0x1d0 / +0x1e0) and */
    void (*shield_snd)(void *u, int on);
    /* root (the NPC instance) field ->: its user-message list to the level
     * (OnShieldDeactivate) */
    void (*msg_list)(void *u, const char *field);
    /* a discharge (0x57 with the melee message) to an agent: the player's FirstPersonViewScript or an NPC's
     * root */
    void (*shock)(void *u, EaglAgent *to, const EaglNpcMelee *m);
    /* CKnockBackState Enter's entry choice for a direction */
    int (*knock_entry)(void *u, const float d[3]);
    void (*hack_end)(void *u); /* guns: (the hack's ParticleForNPCs list) */
    /* the root's display telegram 0x8e with the shield up: the shield's hit particles (overlay, gated by its +0x1c4) at
     * the character's world matrix moved half a metre from it toward
     * player 0's world translation (+0x40: the player node's matrix) and 1 m up */
    void (*shield_display)(void *u);
    /* CThrownState's Enter after AI mode 8 (the character's part: +0xa94 / +0xd1c off, the ragdoll
     * impulse from JO_lumbar2 - 0.5 x the direction, health 0, the stimulus, DEATH, then CFatalState: the host
     * calls its death path), and its Exit (+0xa94 / +0xd1c on, +0x282 = 0, the action cleared) */
    void (*thrown)(void *u, const float dir[3], float power);
    void (*thrown_exit)(void *u);
    /* the grenade and RPG behaviours. slot_radius: the BlastRadius of the archetype's weapon slot ("GrenadeSlot"
     * / "WeaponSlot1":, the slot weapon's BulletType's ThrownBulletTuning +0x68; 0 without one);
     * max_throw: GlobalAITuning's MaxGrenadeThrowDistance (15 without the object, 0 without the field) */
    float (*slot_radius)(void *u, const char *slot);
    float (*max_throw)(void *u);
    /* loop over the AI list: an NPC AI other than this one, not hostile to its team
     * not attached to a partner, whose position is within r of t
     * (x87: r x r > the squared distance) */
    int (*friend_near)(void *u, const float t[3], float r);
    /* the Havok world ray on layer 0x21 from a to b with the character's own collidable off:
     * 1 when something is hit, the hit's fraction in *f */
    int (*ray21)(void *u, const float a[3], const float b[3], float *f);
    /* AI: on 1 the GrenadeSlot's weapon into hand (2 lt_hand, else rt_hand)
     * and the hand's gun hidden; on 0 the guns back (lt_hand / rt_hand) */
    void (*grenade_hand)(void *u, int on, uint32_t hand);
    /* AI after the AP state's: (the hand's gun at
     * the target with the power as its damage: the GrenadeSlot's in mode 3) */
    void (*fire_power)(void *u, float power);
    /* character +0xaa0 (the head tracker's look point while +0xab0), +0xab0 (on; request: after it),
     * +0xd1c (HeadTrackPlayer) alone */
    void (*head_point)(void *u, const float p[3]);
    void (*head_hold)(void *u, int on, int request);
    void (*head_track)(void *u, int on);
    int (*anim_state)(void *u); /* character +0x320 (c811's pose state) */
    /* test: p on the AI network and in the same zone (+7) as the AI's position */
    int (*nav_point_ok)(void *u, const float p[3]);
    /* the live grenades (filled by the thrown objects): the i-th id, its
     * position, velocity per v-blank (+0x2b0), BlastRadius and the thrower's AI team
     * (-1 without an AI). grenade_get: 0 when the id is gone */
    int (*grenade_count)(void *u);
    int (*grenade_at)(void *u, int i);
    int (*grenade_get)(void *u, int id, float pos[3], float v[3], float *radius, int *team);
    /* FinalDestination p with its target mode / lead (movement +0x894 = lead when lead >= 0), then
     * the path request: 1 a path, -1 none, -2 already there */
    int (*move_to_ex)(void *u, const float p[3], int target_mode, float lead, int partial_ok);
    int (*char_pos)(void *u, float p[3]); /* AI: the character's */
    /* the NPCMutator (AI +0x2fd4): its (0 = not to be lifted; 1 without a mutator), its aim
     * offset (0 without one), the bonus effects listed on the squad and its encounter and the aggression's
     * bonus scale */
    int (*mut_field)(void *u);
    int (*mut_offset)(void *u, float off[3]);
    int (*be_count)(void *u);
    double (*aggr_bonus)(void *u); /* (the x87 sum, unrounded) */
    void (*mut_death)(void *u);    /* its (CMeleeFatalState Enter end) */
    /* PlayerShotFriendly {my team, my squad's encounter, the attacker} on the bus (with; root
     * at every listener): CMeleeStunnedState's killing punch by a player */
    void (*shot_friendly)(void *u);
    /* CIdlePatrolBehavior's leg: the CommandPoint "<EncounterName>_CP_<letter>" of the
     * NPC's encounter, its position; 0 when the map has none */
    int (*cmd_point)(void *u, int letter, float out[3]);
    /* CGagState 0xce (its member-pointer table filled at start-up): AI (the
     * character) (aim the gun, burst mode) - no hand select, unlike
     * CAttackState's. A gag animation's c804 events (with cb32 / cb33 around them) fire this way. */
    void (*fire_setup)(void *u);
} EaglNpcHost;

typedef struct { /* a behaviour class (vtable) */
    const char *name;
    int id;
    float (*score)(EaglBeh *b);
    int (*period)(EaglBeh *b);       /* v-blanks between checks */
    int (*check)(EaglBeh *b);        /* 1 = ask for a new choice */
    int (*start)(EaglBeh *b);
    void (*stop)(EaglBeh *b);
    void (*msg)(EaglBeh *b, int id); /* its own state machine's map (+0x18) */
    int (*ap)(EaglBeh *b, int code); /* aggression / pressure changed; 1 = re-choose */
    int kind;                        /* GERA: 1 MoveBehavior (Move_Cover / Move_ShiftPosition) */
    /* its state machine takes the weapon telegram 0xce */
    int fire_msg;
    /* GERA: the subclass's (MoveThenFire: the burst 0 short / 1 medium / 2 long;
       MoveWhileShooting: 1 to cover, 2 parallel, 3 retreat, 4 parallel to cover;
       Peek: 1 lean out, 2 blind shot, 3 pop up) */
    int sub;
    int (*takes)(EaglBeh *b, int kind); /* when it depends on the behaviour's state (NULL: fire_msg) */
    void (*cool_start)(EaglBeh *b);     /* when it is not (NULL: the cooldown always starts) */
} EaglBehClass;

struct EaglBeh { /* behaviour base */
    const EaglBehClass *c;
    EaglNpcSM *sm;     /* +4: the AI (here: its state machine) */
    int elapsed;       /* +8: v-blanks since the last check */
    int enabled;       /* +0xc */
    float cool;        /* +0x10: cooldown left (-1 when done) */
    float cool_dur;    /* +0x14: <Name>_CoolDown x 60 */
    float score_v;     /* class data: patrol +0x38, take cover +0x54 */
    int flag;          /* class data: take cover +0x3c */
    EaglTimer t;       /* the class's timer (AlertStand +0x38, AlertTakeCover / patrol +0x18) */
    EaglNodeEnt *node; /* MoveBehavior +0x38 */
    int moving;        /* MoveBehavior +0x3c; MoveThenFire / MoveWhileShooting +0x54 */
    /* MoveThenFire +0x56: the burst's first 0xce restarted the timer; GroupFire +0x40 ordered */
    uint8_t first_shot;
    int phase;      /* CHideAndCampBehavior +0x5c */
    int dbg_nonode; /* (GERA logging builds) MoveThenFire's empty picks, for its rate-limited log */
    /* GrenadeBehavior +0x41 / CRPGMoveThenFireOnceBehavior +0x41 (fired: the cooldown is due);
     * CGrenadeResponseBehavior / CGrenadeDiveBehavior +0x54 the grenade (the thrown object's id; the observer +0x40
     * drops it when the object goes), +0x59 diving, +0x70 the dive's direction (0 / 4 / 2 / 6), +0x74 a dive found */
    uint8_t fired, diving, dive_ok;
    int gren, dive_dir;
    /* CIdlePatrolBehavior +0x3c reversed (PatrolType 2), +0x3d PauseDuringPatrol, +0x40 the index into
     * +0x44 CommandPointList, +0x50 the leg's CommandPoint position */
    uint8_t pt_rev, pt_pause;
    int pt_idx;
    const char *pt_list;
    float pt_pos[3];
};

#define EAGL_BSET_MAX 32
typedef struct {
    EaglBeh *b[EAGL_BSET_MAX];
    float w[EAGL_BSET_MAX];
    int n;
} EaglBehSet;

typedef struct {       /* the attack set (AI +0x2588) */
    EaglBehSet hp;     /* +4: HighPriorityBehaviors */
    float hp_last;     /* +4 +0x108: the score chosen last */
    EaglBehSet ap[6];  /* +0x114 +4: AP{Low,High}{Low,Med,High}Behaviors */
    float aggr, press; /* +0x114 +0x64c / +0x650: the AP state as seen last */
    int band;          /* +0x654 */
    int rechoose;      /* +0x65c */
    float chosen;      /* +0x660 */
} EaglAttackSet;

typedef struct { /* aggression and pressure (AI +0x2f30;, step) */
    float tick_press, tick_press_blind, tick_aggr; /* [0] [1] [2] (x difficulty) */
    float dmg_press, fired_aggr, grenade_aggr, melee_aggr, expl_press, max_targeted, firing_press; /* [3]..[9] */
    float aggr, press, hold; /* +0x2c / +0x30 / +0x34 */
} EaglApState;

enum {
    NPCSM_NONE,
    NPCSM_IDLE,
    NPCSM_ALERT,
    NPCSM_ATTACK,
    NPCSM_GAG, /* NPCSM_GAG: CGagState */
    NPCSM_TAKE_MELEE_HIT,
    NPCSM_MELEE_STUNNED,
    NPCSM_MELEE_FATAL,
    NPCSM_FATAL,        /* CFatalState */
    NPCSM_MEATSHIELDED, /* CMeatshieldedState */
    NPCSM_KNOCKBACK,    /* CKnockBackState */
    /* CMagneticFieldState, CThrownState
     * */
    NPCSM_MAGFIELD,
    NPCSM_THROWN
};

struct EaglNpcSM {
    EaglNpcHost h;
    int knock_entry; /* the knock-back's entry: 0 Front 1 Back 2 Right 3 Left 4 InPlace */
    EaglAgent *ag;   /* mode +0x28, the encounter, the target object */
    int state;       /* the active child of the root */
    /* root +0x60: the shield display telegram 0x8e to the root (AI +0x33b0) */
    EaglTimer t_root;
    EaglTimer t_choose[4];  /* each state's +0x20: ChooseBehavior */
    EaglTimer t_alert_rest; /* CAlertState +0x34: AlertRestOfSquad */
    /* the AI's behaviour slots */
    EaglBeh *cur;     /* +0xb1c */
    EaglBeh *last;    /* +0xb18 */
    EaglBeh *pending; /* +0xb20 */
    int forced;       /* +0xb24 (0x10 = none) */
    int busy;         /* +0xb28 */
    int fails;        /* +0xb2c */
    int attached;     /* FailedTooManyBehaviors switched mode 4 to the attached-AI set */
    /* behaviours (AI +0x1328 ...) and sets */
    EaglBeh idle_stand, patrol, alert_stand, alert_cover;
    EaglBeh move_cover, move_shift; /* +0x15f0 Move_Cover, +0x1648 Move_ShiftPosition */
    /* the firing behaviours: CMoveThenFireBehavior +0x1464 Attack_MoveTo_ShortBurst, +0x14bc _MediumBurst,
     * +0x1514 _LongBurst; MoveWhileShootingBehavior +0x1858 Attack_Retreat_WhileBurst, +0x1908 Attack_MoveToCover_
     * WhileBurst, +0x1960 Attack_MoveParallel_WhileBurst, +0x19b8 Attack_MoveParallelToCover_WhileBurst. (+0x18b0
     * Attack_MoveTo_WhileBurst: in no campaign list, not ported) */
    EaglBeh mtf_short, mtf_medium, mtf_long, mws_retreat, mws_cover, mws_parallel, mws_ptc;
    uint32_t fire_value; /* the 0xce telegram's value (+0xc: the hand) for a behaviour that takes it */
    EaglBehSet set_idle, set_alert, set_melee, set_attached; /* +0x2270, +0x2378, +0x2480 (mode 6), +0x2e14 */
    EaglAttackSet atk;                                       /* +0x2588 (mode 4) */
    EaglApState ap;                                          /* +0x2f30 */
    EaglNodeEnt *claim;                                      /* +0x1184: the claimed node */
    int depth;                                               /* GERA: nested dispatch guard for the log */
    /* GERA: set when a 0x239 / 0x23a handler reached the death notice (MSGID_IDied and the object destroyed
     * follow, the host's side); the host clears it before it sends */
    uint8_t notice;
    /* CGagState's sub-state: 0 all interruptions, 1 hit reactions only, 2 none */
    int gag_int;
    /* melee */
    EaglBeh melee_strike;    /* +0x1af0 CMeleeStrikeBehavior (Attack_MeleeStrike) */
    int mstate;              /* AI +0x2fcc: 0, 5 (the player's blocks), 6 stunned */
    uint8_t stunned_flag;    /* AI +0x33d0 */
    uint8_t dmg_msg_sent;    /* root +0x2c (the NPC's NPCDamageMessage, once) */
    char hit_reaction[32];   /* the AI's "NPCHitReaction" string */
    EaglNpcMelee melee_msg;  /* root +0x144: the hit message the states read (+0x20 -> +0xc) */
    char melee_reaction[32]; /* (its string, copied) */
    struct {                 /* CTakeMeleeHitState (+0x24 .. +0x50) */
        int thr[3], cnt[3];  /* +0x24 stun / knock-back / pain hit counts to reach, +0x30 the counts */
        float pct[3];        /* +0x3c their percentages */
        float last_t;        /* +0x48 the game time of the last reaction */
        uint8_t stun;        /* +0x4c a stun is due when the reaction ends */
        int saved;           /* +0x50 AI +0x2fcc on entry */
    } tmh;
    EaglTimer t_stun;    /* CMeleeStunnedState's StunnedState timer */
    float stun_time;     /* CMeleeStunnedState +0x34 (-1: StunTime) */
    uint8_t fatal_done;  /* CMeleeFatalState */
    /* the meat shield: CMeatshieldedState +0x24 the grabber, +0x3c the grab running; AI +0xd00 the
     * partner it is attached to, +0xd04 the grabber kept for the struggle's attach (cb0e); +0x33e8 the link to the
     * other side (a captor's hostage) */
    EaglAgent *ms_grabber, *ms_partner, *ms_saved;
    uint8_t ms_pending;
    struct EaglNpcSM *ms_link;
    /* the captor's behaviours: +0x1bf0 CUseMeatShieldBehavior (CSA_UseMeatShield, in the BehaviorFile's
     * lists), the meat-shield set (+0x2d04, mode 7): +0x1c48 CMeatShieldMoveBehavior, +0x1ca0 CMeatShieldAttack-
     * Behavior, +0x1ce0 CMeatShieldDropBehavior */
    EaglBeh ms_use, ms_move, ms_attack, ms_drop;
    EaglBeh att_fire, att_duck; /* +0x21c8 Attack_AttachedFire, +0x221c Action_AttachedDuckAndCover (set +0x2e14) */
    struct EaglNpcSM *ms_cand;  /* CUseMeatShieldBehavior +0x54: the hostage chosen */
    EaglNodeEnt *ms_node;       /* CMeatShieldMoveBehavior +0x40 */
    EaglBehSet set_meat;        /* +0x2d04 */
    /* the AI's blackboard (AI +0xab0): PeekDirection +0xb70, Pressure +0x2fac,
     * AllowDiveRolls +0x2fb8 (1), AllowNudging +0x2fc4 */
    struct {
        float peek_dir, pressure, dive, nudge;
    } bb;
    /* PeekBehavior: +0x1744 Attack_LeanOut_Shoot, +0x17a0 Attack_BlindShot, +0x17fc Attack_PopUp_Shoot */
    EaglBeh pk_lean, pk_blind, pk_popup;
    /* +0x1280 CCallForHelpBehavior, +0x12d0 CCallOutPlayerLocationBehavior, +0x1d34 CHideAndCampBehavior, +0x2044
     * GroupFireBehavior (Attack_GroupFire), +0x209c CoordinateFireBehavior, +0x20f8 GroupFireAndAdvanceBehavior */
    EaglBeh cfh, callout, hidecamp, groupfire, coordfire, gfaa;
    /* +0x1b90 CUseInteractiveObjectBehavior (Action_UseInteractiveObject): its +0x50 trigger (-1 none),
     * +0x54 the animation field it asked for */
    EaglBeh uio;
    int uio_trig;
    const char *uio_field;
    /* CoordinateFire +0x58: the squad-mates it orders */
    struct EaglNpcSM *cf_list[32];
    int cf_n;
    /* CallOutPlayerLocation +0x38: the PlayerLocationTrigger (its index) */
    int co_plt;
    uint32_t co_alias;
    /* the EM hack's timer and the NPC eye shield (AI
     * +0x33b0 on, +0x33b4 energy, +0x33b8 its maximum (ShieldPoints), +0x33bc ShieldRechargeDelay x 59.94, +0x33c0
     * ShieldRechargeRate / 59.94, +0x33c4 the delay left, +0x33c8 / +0x33cc ShieldDisplayTimerMax / Min x 59.94; the
     * shield object's overlay (+0x1f0: class, the EyeEffectShield record) and whether its sphere is in the
     * world) */
    EaglTimer t_hack;
    /* hits: the overlay's +0x1c4; hits_acc: its
     * 30 Hz gate (GERA, 60 fps, step60.h) */
    struct {
        uint8_t on, bubble;
        float e, max, delay, rate, left, disp_max, disp_min;
        EaglEyeFx fx;
        int hits;
        float hits_acc;
    } sh;
    /* CMagneticFieldState (root +0x1e0): +0x38 the sender of 0x59 (the player), +0x40 ready, its
     * EyePowerTargetReady timer; CThrownState (root +0x3a8): its message's direction and power (+0x20 -> +0x10 / +0x20)
     */
    EaglAgent *mf_src;
    uint8_t mf_ready;
    EaglTimer t_field;
    float th_dir[3], th_power;
    /* +0x1700 GrenadeBehavior (Attack_Grenade), +0x1fd4 CGrenadeResponseBehavior (Action_GrenadeResponse),
     * +0x2150 CGrenadeDiveBehavior (Action_GrenadeDive), +0x156c CRPGMoveThenFireOnceBehavior
     * (Attack_RPG_MoveTo_FireOnce), +0x15b0 CRPGChargeBehavior (Attack_RPG_ChargePlayer) */
    EaglBeh grenade, gren_resp, gren_dive, rpg_mtf, rpg_charge;
};

int eagl_npcsm_uio_state(EaglNpcSM *sm, int *running); /* Action_UseInteractiveObject available / running */
void eagl_npcsm_init(EaglNpcSM *sm, const EaglNpcHost *h, EaglAgent *ag);
/* (logging builds) the AI's last step for the watchdog: what it is doing and a running count of behaviour calls */
extern volatile const char *eagl_wd_ai;
extern volatile unsigned eagl_wd_ai_n;
void eagl_npcsm_send(EaglNpcSM *sm, const EaglNpcMsg *m);
void eagl_npcsm_post(EaglNpcSM *sm, int id);              /* a message without sender */
/* to the current behaviour's own state machine, else to the state machine */
void eagl_npcsm_to_behavior(EaglNpcSM *sm, int id);
/* each AI step, dt in v-blanks: the behaviour set's update, then the timers */
void eagl_npcsm_step(EaglNpcSM *sm, float vb);
/* the AI update's aggression / pressure step (after the movement): dt in v-blanks */
void eagl_npcsm_ap_step(EaglNpcSM *sm, float vb);
/* a shot fired: aggression += deltaAggressionScalerOnIFiredWeapon, both kept in [0, 1] */
void eagl_npcsm_fired(EaglNpcSM *sm);
/* the AP state on its own (the vehicle AI shares it, AI +0x1420): and the step */
void eagl_ap_fired(EaglApState *a, float k);
void eagl_ap_step(EaglApState *a, EaglAgent *me, float dt, double bonus); /* bonus: of the owner's squad */
const char *eagl_npcsm_state_name(const EaglNpcSM *sm);
/* MSGID_StartScriptedGag: CGagState, then its director runs the gag */
void eagl_npcsm_gag(EaglNpcSM *sm, const char *gag);
void eagl_npcsm_gag_end(EaglNpcSM *sm);
/* an explosion's knock-back: the entry the host chose from the blast's direction */
void eagl_npcsm_knockback(EaglNpcSM *sm, int entry); /* the director's end: CIdleState */
/* stun (a type 0x20 hit, or the NPCMutator's damage hook said 1): CMeleeStunnedState +0x34 = the hit weapon's
 * StunTimeInSeconds x 59.94 when it has a bullet (have), then SetState(CMeleeStunnedState) */
void eagl_npcsm_stun(EaglNpcSM *sm, int have, float stun_vb);
void eagl_npcsm_gag_interrupt(EaglNpcSM *sm, int flag); /* Action_SetInterruptibleFlag */
/* a bullet hit (telegram 0x2e) in CGagNoInterruptionState (table: 0x2e / 0x37 / 0x39 / 0x3f / 0x3e ->
 * root alone): the NPCDamageMessage (once) and no damage. Returns 1 when the hit was taken so. */
int eagl_npcsm_gag_hit(EaglNpcSM *sm);
void eagl_npcsm_damage_message(EaglNpcSM *sm); /* root (once: root +0x2c) */
void eagl_npcsm_describe(const EaglNpcSM *sm, char *out, int n);
/* a bullet hit (the damage telegram 0x2e) while in a melee state: 1 when the state took it (CTakeMeleeHitState
 * 10000 health damage; CMeleeFatalState: swallowed), 0 when the root's 0x2e applies */
int eagl_npcsm_melee_bullet(EaglNpcSM *sm);
/* CFatalState (a bullet / blast death; Enter): the state machine's part: the current behaviour ended
 * and the state entered, which takes no further messages (no behaviour is chosen again). The caller
 * then clears the action and has it accept request 0x1b (token 0x22) at once */
void eagl_npcsm_fatal(EaglNpcSM *sm);
/* a bullet's damage telegram (0x2e) in CMeatshieldedState: the hit's fields and the damage are the caller's
 * (npc_damage); this does the rest: dead (returns 2: the caller goes on as CFatalState) the captor gets 0x45 and the
 * links go, stance 3; alive (1) the captor gets 0x47. 0: not in that state */
int eagl_npcsm_meat_bullet(EaglNpcSM *sm);
/* the meat-shield captors' shared state (the one-at-a-time lock, the cool-down
 * counts it down each world step, v-blanks) */
void eagl_npcsm_meat_step(float vb);
int eagl_npcsm_is_meatshielded(const EaglNpcSM *sm);
int eagl_npcsm_ms_npc_held(EaglNpcSM *sm); /* held by an NPC captor that still links it */
int eagl_npcsm_ms_player_held(EaglNpcSM *sm); /* attached to the player (its partner +0xd00 is the player's AI) */
/* GERA: before a soldier is freed */
void eagl_npcsm_forget(EaglNpcSM *sm, const EaglNpcSM *gone, const EaglAgent *ga);
int eagl_npcsm_cur_takes(const EaglNpcSM *sm, int kind); /* the current behaviour's */
/* the AI's blackboard: AI for the character's variable lookups (what its own
 * map lacks); 0 for a name the AI does not register (it reads 0). bb_step: the AI update's Pressure, after
 * the AP step */
int eagl_npcsm_var(const EaglNpcSM *sm, const char *name, float *v);
/* the script's AI step (v-blanks): the shared timers of CallForHelp, CalloutPlayerLocation
 * and GroupFireAndAdvance's line */
void eagl_npcsm_world_step(float vb);
/* the AI's level start: the grenade warning's shared timer back to 0 */
void eagl_npcsm_level_start(void);
void eagl_npcsm_bb_step(EaglNpcSM *sm);
/* the character's animation events: cb0e the struggle's attach to the player (mode 2), cb1c / cb1d the
 * captor's MeatShieldKill (0x42 / 0x48 to its hostage) */
void eagl_npcsm_meat_anim(EaglNpcSM *sm, int type, uint32_t value);
/* the NPC eye shield.
 *  - init: the end of (ShieldPoints, ShieldRechargeDelay / Rate, ShieldDisplayTimerMin / Max): with points the
 *    shield's (the sounds) and its overlay's On;
 *  - up: (on, alive, not stunned (+0x33d0), not attached to a partner, energy above 0);
 *  - add: (clamped to [0, max]; a loss restarts the delay; reaching 0:, the overlay's Off and
 *    OnSendDeactivateEyeShield to the root, which sends the NPC's OnShieldDeactivate messages);
 *  - restart: +0x33c4 = +0x33bc (every bullet / melee hit);
 *  - step: the AI update part (alive): the delay, the recharge (at 0 energy first and On), then the
 *    overlay's update (the sphere in the world in states 2 / next 2 / (4, 4), then) */
void eagl_npcsm_shield_init(EaglNpcSM *sm, int points, float delay_s, float rate_s, float disp_min, float disp_max);
int eagl_npcsm_shield_up(const EaglNpcSM *sm);
void eagl_npcsm_shield_add(EaglNpcSM *sm, float d);
void eagl_npcsm_shield_restart(EaglNpcSM *sm);
/* CMagneticFieldState's 0x2e: 0 not in that state (the root's applies); 1 not ready (the
 * hit is dropped); 2 ready: the caller applies the hit (the last-hit fields, the damage, the NPCDamageMessage), then
 * eagl_npcsm_field_hit(sm, dead): alive, MagneticFieldTakeHit; dead, health 0 and stance 3, after which the caller
 * enters CFatalState (its death path) and sends 0x5c to eagl_npcsm_field_src */
int eagl_npcsm_field_bullet(const EaglNpcSM *sm);
void eagl_npcsm_field_hit(EaglNpcSM *sm, int dead);
EaglAgent *eagl_npcsm_field_src(const EaglNpcSM *sm); /* CMagneticFieldState +0x38: the 0x59's sender */
int eagl_npcsm_state(const EaglNpcSM *sm);
void eagl_npcsm_shield_step(EaglNpcSM *sm, float vb);
int eagl_npcsm_shield_bubble(const EaglNpcSM *sm);
/* the NPC shield overlay's hit particles: 1 at most once per overlay update (+0x1c4 <= 0, then +1)
 */
int eagl_npcsm_shield_hit_fx(EaglNpcSM *sm);
void eagl_npcsm_level_free(void); /* the level's teardown: its state as at the start-up */
