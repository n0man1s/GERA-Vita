#include "world/eagl_script.h"
#include "world/eagl_volume.h"
#include "world/eagl_idset.h"
#include "core/eagl_reset.h"
#include "core/step60.h"
#include "ai/eagl_squad.h"
#include "ai/eagl_gear.h"
#include "particle/eagl_part.h"
#include "ui/eagl_hud.h"
#include "ui/eagl_text.h"
#include "world/eagl_stream.h"
#include "char/eagl_cshake.h"
#include "ai/eagl_npcsm.h"
#include "game/eagl_ckpt.h"
#include "char/eagl_easyaim.h"
#include "game/eagl_stats.h"
#include "char/eagl_projwpn.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "core/bytes.h"

/* ---------------------------------------------------------------- messages
 * MSGID enum: the executable registers the names in order (static initialisers...), a .bpd group list
 * holds the index. Only the ones a handler below looks at are named here. */
enum {
    MSGID_INITIALIZE = 0,
    MSGID_CREATEGROUPBYID = 4,
    MSGID_COMPARTMENTCREATE = 50,
    MSGID_COMPARTMENTDELETE = 51,
    MSGID_DEACTIVATE = 52,
    MSGID_ACTIVATE = 53,
    MSGID_ENABLE = 326,
    MSGID_DISABLE = 327,
    MSGID_OBJECTIVESEQUENCENEXT = 380,
    MSGID_RESET = 395,
    MSGID_ISUICIDED = 125
};
static const char *msgid_name(uint32_t i) {
    switch (i) {
        case MSGID_INITIALIZE: return "MSGID_Initialize";
        case MSGID_CREATEGROUPBYID: return "MSGID_CreateGroupByID";
        case MSGID_COMPARTMENTCREATE: return "MSGID_CompartmentCreate";
        case MSGID_COMPARTMENTDELETE: return "MSGID_CompartmentDelete";
        case MSGID_DEACTIVATE: return "MSGID_Deactivate";
        case MSGID_ACTIVATE: return "MSGID_Activate";
        case MSGID_ENABLE: return "MSGID_Enable";
        case MSGID_DISABLE: return "MSGID_Disable";
        case MSGID_OBJECTIVESEQUENCENEXT: return "MSGID_ObjectiveSequenceNext";
        case MSGID_RESET: return "MSGID_Reset";
        case 3: return "MSGID_NonVisDestructDirect";
        case 5: return "MSGID_Ping";
        case 28: return "MSGID_IDied";
        case 43: return "MSGID_CommitSuicide";
        case 78: return "MSGID_BlowUpOther01";
        case 99: return "MSGID_CreateBrokenById";
        case 126: return "MSGID_CommitForcedDeath";
        case 127: return "MSGID_CommitForcedDeathGroup";
        case 130: return "MSGID_CommitForcedDeathHearingGroup";
        case 0xef: return "MSGID_ActivateGuns";
        case 0xf0: return "MSGID_DeactivateGuns";
        case 0xf6: return "MSGID_TargetActive";
        case 0xf7: return "MSGID_TargetInactive";
        case 0xf9: return "MSGID_DeactivateGunsPermanently";
        case 0xfa: return "MSGID_ActivateTargets";
        case 255: return "MSGID_Detonate";
    }
    return NULL;
}

enum { M_USER, M_GROUP };
/* user: a group message's as GERA keeps it: 1 + the index of the player whose use
 * (0x162) the message comes from, 0 none. Only a ContextSensitiveObjectTrigger's OnActivate messages set it
 * (the use telegram's +8, its sender); an AnimatedMovingMech keeps it as its kill credit. */
typedef struct {
    int kind;
    uint32_t id;
    int sender;
    int32_t arg;
    int has_xg;
    uint32_t xg;
    int user;
} Msg;
/* sender: entity index or -1; xg: a group message's own group when it has no sender (Action_Message) */

/* telegrams to one object */
enum { T_ENTER = 0x160, T_EXIT = 0x161, T_ACTIVATE = 0x162 };

typedef struct {
    const uint32_t *v;
    uint32_t n;
} List; /* .bpd t6: {count, items} */

enum {
    E_BASIC,
    E_ARENA,
    E_AIRLOCK,
    E_SPAWN,
    E_CSOT,
    E_ENC,
    E_ETRIG,
    E_PLT,
    E_SQUAD,
    E_SBE,
    E_GAG,
    E_GDC,
    E_ACT,
    E_TRIG,
    E_PTRIG,
    E_PCOMP,
    E_OWP,
    E_POWERUP,
    E_PAREA,
    E_LADDER,
    E_ZIP,
    E_CSO,
    E_ACAM,
    E_AOC,
    E_TRC,
    E_PGEN,
    E_NTYPES
};
/* gag actions (Action_*): the ones with behaviour, then (from A_SIMPLE) the ones logged and passed */
enum {
    A_OTHER,
    A_SENDUSER,
    A_MESSAGE,
    A_WAIT,
    A_SOUND,
    A_ANIM,
    A_WAITUSER,
    A_WAITMSG,
    A_HELPCARD,
    A_LABEL,
    A_BRANCH,
    A_SETBRANCH,
    A_GOTO,
    A_RETURN,
    A_ENDLEVEL,
    A_VANISH,
    A_RUNTO,
    A_RUNTODIRECT,
    A_WAITPLAYER,
    A_SIMPLE
};
enum { SP_ONINIT = 1, SP_BYID = 0, SP_ONUSER = 2 }; /* 0x198, set by the factories.. */
enum { SS_WAIT, SS_CREATED, SS_DEAD, SS_NOCHILD };  /* SS_NOCHILD: ChildCreatedState with the child unlinked (0x1da) */

typedef struct {
    int type;
    const BpdObject *o;
    uint32_t inst;
    List group;
    /* ProximityTrigger volume */
    int has_vol, *insp;
    EaglVolume vol;
    /* (insp: the player inside, in the dense array behind s->e, so the volumes' pass reads it without the entity) */
    /* PlayerLocationTrigger: +0x48 PlaySoundSample, +0x4c not spent, OneShotAudio */
    uint32_t plt_alias;
    int plt_on, plt_oneshot;
    /* ArenaTrigger / AirlockTrigger: +0x34 / +0x30 = CRC(LoadMessage), a user-message handler
     * (registered unless 0) calling the same request as entering */
    uint32_t load_crc;
    /* BasicTrigger (states ActiveState / InActiveState) */
    int active, activatable, start_active, oneshot, chk_act, chk_deact;
    List on_enter, on_exit, on_act, u_enter, u_exit, u_act;
    uint32_t enable_crc, disable_crc;
    /* ContextSensitiveObjectTrigger (states ReadyState / SleepingState): active = Ready */
    int available, onetime, use_anim;
    float act_timer, timer_vb;
    uint32_t act_crc, deact_crc, text_key;
    uint8_t acam_lb, acam_look; /* AttachCameraComponent: LetterBox, AllowLook (+0x54) */
    /* AnimatedCameraMech: its state (root; Wait, Move, Stopped
     * Die), the enabled bit (+0xc8 bit 0), the fields read, the HUD
     * flag kept (+0x28) */
    int acm, acm_st, acm_en, acm_beh;
    uint8_t acm_lb, acm_movie, acm_nosheer, acm_onc, acm_flash_b, acm_flash_e, acm_saved, acm_death_msg;
    float acm_fov, acm_clip;
    /* AnimatedMovingMech's bullet side (init, the 0x2e handler, 0x85): hit points +0xe4,
     * CanBeDestroyed +0xe9, dead +0xe8, the 0x85 timer */
    int amm;
    float amm_hp, amm_t;
    uint8_t amm_destr, amm_dead, amm_t_on;
    /* eBinding_AnimatedMech: the spawner's child is a CAnimObject (the host's handle, -1 none) with its own
     * BasicAnimatedObject script: +0x24 suicided, the BasicAnimatedMechTimer */
    int bao, bao_h;
    uint8_t bao_dead, bao_t_on;
    float bao_t;
    /* a BasicNeutralObject instance (its own spawner; the child's script, table): bno_msg */
    uint8_t bno;
    /* its controller (root, StateWait, StateMove,
     * StateStopped, StateDie): the state, +0xd4 (bit 0 enabled, 0x10 SendMessageWhenAnimationDone),
     * +0xe0 Behavior, +0xd0 the activator (a group message's +0x10: Msg.user; the kill credit), +0xdc the
     * activating sender, +0xec the moving sound, the three sound timers (pause, resume, stop), the eye-power
     * map key (+0x12c) */
    int amm_st, amm_beh, amm_snd_sender, amm_credit;
    uint32_t amm_flags, amm_snd, amm_eye_key;
    float amm_tim[3];
    uint8_t amm_tim_on[3];
    /* ArenaTrigger / AirlockTrigger */
    int32_t chunk[3];
    int mode;
    List first, all, unloaded, loaded;
    /* spawner */
    int obj, smode, sstate, active178, pending179, count;
    List som;
    uint32_t suicide;
    int create_at;
    int cgbi; /* the spawner waits in CreateGroupByIdState (StartByIdObject, or re-armed by 0x50) */
    /* dynamic handler map (id -> handler, the last registration wins): Encounter, EncounterTrigger */
    struct Handler *h;
    int nh, caph;
    /* Encounter: flags 1 frozen, 2 active, 4 ended, 8 started */
    const char *ename;
    uint32_t name_crc;
    int eflags, nsq, sq[10], sqmode[10], aware, team;
    /* the executor's rule bits */
    const char *gbpath;
    GearBox *gb;
    uint8_t *rbits;
    struct Listener *lis;
    int nlis, caplis;
    struct Var *var;
    int nvar, capvar;
    /* EncounterTrigger */
    uint32_t enc_crc, squad_crc;
    const char *squad_name;
    int cond, action, enabled, fired;
    /* SquadDef / squad AI */
    int *mem, nmem, capmem, spawn_req, has_members, ai, ai_life, ai_conc, ai_spawned, *alive, nalive, capalive, senc;
    int multi, max_life, max_conc;
    EaglSquadAI *sai; /* the squad's node groups and node set (eagl_squad.h; fixed address) */
    /* StartByEncounter spawner: state 0 NotYetCreated, 1 Alive, 2 Dead */
    int bstate, binding, npc;
    float spawn_pos[3];
    /* GagTrigger / GagDirectorComponent / Action_* */
    const char *script;
    int mine, wfm, wfum, gaction, ignore, running, gstate, gdir, gon;
    uint32_t gmsgid, umsg, smsg;
    int acls, aidx, await, no_reset, received, value, victory, key;
    uint32_t gname, alias, argb;
    float secs, ramp_in, ramp_out;
    List msgs;
    const char *anim, *label, *bvar, *gag_to, *label_to;
    /* the other triggers (trig_init) */
    int tkind, dot, pending, tdon;
    float until, t_act, t_deact;
    /* audio triggers: the playing sound, the players inside (SoundDefTrigger +0x28), flags */
    uint32_t snd_h, snd_alias, u_enable, u_disable, u_start, u_stop;
    int snd_cnt, ign_prox, persist, snd_oneshot;
    /* pending: the delay timer runs; tdon: the deactivation one */
    struct ObjHandler *oh;
    int noh, objn, nprompts;
    List completed, u_completed;
    /* particles: a ParticleTrigger (pmode 0 sprite, 1 multiple / delayed, 2 mesh; pact = +0x24) and its timers
     * (0 the delay -> create, 1 the longest finite lifetime -> 0x8a), a waypoint's markers;
     * ph: the systems kept (the infinite ones), as handles of eagl_part.c */
    int pmode, pact, wtype;
    float pdelay;
    uint32_t react_crc, palias;
    int *ph, nph, capph;
    struct PTimer *ptm;
    int nptm, capptm;
    /* AttachObjectTrigger: +0x3c the target (here: 1 the player), +0x90 attached, the ten slots' objects
     * (+0x40..; eagl_part handles, -1 none) and the 1 v-blank timer 0x92 (-1 off) */
    int ao_tgt, ao_done, ao_h[10];
    float ao_t;
    /* ParticleArea: +0x100 enabled, the spawn flags, its bullet phantom, the NPCs
     * inside (GERA's proximity for 0x15e) */
    int pa_on, pa_npc, pa_player, pa_bullets;
    uint32_t pa_bsnd, pa_bfx;
    EaglPtrSet pa_in;
    /* BasicPowerup (gamescripts:; states WaitToCreate 0, WaitToDelete 1 (the pickup exists,
     * +0xc4), WaitToRespawn 2, done 3) */
    uint32_t pu_def, pu_spawn_msg;
    int pu_level, pu_grav, pu_temp, pu_resp, pu_comp, pu_onuser, pu_state, pu_h;
    float pu_t, pu_resp_t;
    /* Init spawn of a negative CompartmentID done (GERA runs it from the step) */
    int pu_init;
    /* WarpMovieArenaTrigger / SwitchLevelTrigger: the fade to black runs (game state 5), then the 2.0 v-blank
     * timer fires the trigger's second half */
    float fade_wait;
    int fade_self;
    /* FogParams (the machine's states Idle / Transition / Done): the fields (TransitionTime x 30 =
     * the ticks), and the Transition state's +0x34 start, +0x38 end, +0x3c / +0x40 / +0x44 R G B (floats), the deltas
     * per tick in the same order (+0x48 / +0x4c / +0x50 / +0x58 / +0x54), +0x5c the ticks left, +0x20 its
     * FogParamsTimer (2.0 v-blanks) */
    int fg_state, fg_chclip;
    float fg_near, fg_far, fg_rgb[3], fg_time, fg_clip, fg_cur[5], fg_d[5], fg_left, fg_t;
    uint8_t fg_ton;
    /* CameraShakeTrigger (states ActiveState / InActiveState (active); the fields read when
     * used: Intensity, Frequency, Duration, the falloff and its terms; +0xa8 the shake stopped (0x93), inside = the
     * player) */
    float cs_int, cs_freq, cs_dur, cs_q, cs_l, cs_c;
    uint8_t cs_falloff, cs_on_enter, cs_on_act, cs_off_exit, cs_off_deact, cs_stopped;
    /* LadderTrigger (ActiveState / InActiveState: active) and ZipLineTrigger: the record
     * they send (0x1f5 / 0x1f7) */
    int32_t lz_path, lz_step;
    float lz_speed, lz_row1[3];
    uint8_t lz_rail, lz_on_enter;
    /* the death traps. A ContextSensitiveObject (E_CSO; InteractiveObject, its CDeathTrapAction
     * at +0x70): +0x79 io_ready, ReadyState / ActiveState (io_active), +0x74 io_acc (v-blanks), ResetOnTimer
     * +0x7a / ResetTime +0x7c, the action's ResetOnTimer timer (+0x14, 0x8a; io_t < 0 off), +0x80 / action +0x10 the
     * user (io_user: NULL the player), action +0xc an NPC's use, the triggers linked by CSOName (+0x6c list), the
     * action's maps +0x48 team -> count and +0x54 team -> weight (sorted by the team byte) */
    int io_ready, io_active, io_rot, io_npcuse, io_has_user;
    float io_acc, io_rtime, io_t;
    const void *io_user;
    int *io_trig, nio_trig, capio_trig;
    uint8_t io_ck[8];
    int io_cn[8], nio_c;
    uint8_t io_wk[4];
    float io_wv[4];
    int nio_w;
    /* a ContextSensitiveObjectTrigger: its zone (+0x68, -1 none), the use spot (+0x70) and reachability (+0x6c,
     * 100 / 0); its NPC lists (OnNPCEnter / OnNPCExit and the user ones) */
    int cs_zone;
    float cs_spot[3], cs_reach;
    /* the EM hack: CanEyePowerActivate, EyePowerLineOfSightCheck, EyeHackToyboxTextKey, the
     * EyePowerGroup's CRC (+0x84 / +0x88: the box from its mech's model), +0x80 hacked */
    uint8_t eye_ok, eye_los, eye_hacked;
    uint32_t eye_text, eye_group, eye_key;
    /* a OneTimeUse switch that has fired (eagl_script_eye_mechs hides its bracket) */
    uint8_t ot_used;
    /* +0x98 UseDesignerLineOfSightDist, +0x9c DesignerLineOfSightDist */
    uint8_t eye_dlos;
    float eye_dlos_d;
    List n_enter, n_exit, nu_enter, nu_exit;
    /* an Encounter's CInteractiveObjectScheduler (+0x578): map +0x24 zone -> soldier, map +0x30 soldier -> {+0x14
     * claimed, +0x18 the time unclaimed, +0x1c the weight, +0x20 the trigger} */
    struct SchedA *sa;
    int nsa, capsa;
    struct SchedB *sb;
    int nsb, capsb;
    /* the soldiers inside (their proximity entities, GERA's 0x15e / 0x15f) */
    EaglPtrSet nin;
    /* the placed objects' entities inside (composite bones with CanMove, objects with a mover, a ragdolled
     * composite's type-2 bones; keys of eagl_objects_npc_entities) */
    EaglKeySet oin;
    /* VaporizeNPCTrigger: 15 character slots (+0x38 + k x 0x18, the object at +0x14), the player's handle
     * (+0x1a0, set only with KillPlayer) */
    const void *vp_slot[15];
    int vp_player;
    uint32_t vp_pfx;
    int vp_kill_player, vp_dt;
    float eye_mod; /* EyeEffectTrigger: RechargeModifier */
    /* DirectDamageTrigger: TriggerType (+0xc8), Damage (+0xd0), DamageType (+0xd8), the attacker (+0xec), the 15
     * v-blank tick (ActiveState's timer +0x34, 0x8a; < 0 off) */
    int dd_tt, dd_type, dd_att;
    float dd_damage, dd_tick;
    /* Target_RandomCycle / ProjectileGenerator_MachineGun */
    struct Trc *trc;
    struct PGen *pg;
} Ent;
typedef struct SchedA {
    int zone;
    const void *npc;
} SchedA;
typedef struct SchedB {
    const void *npc;
    uint8_t claimed;
    float t, w;
    int trig;
} SchedB;
typedef struct Handler {
    uint32_t id;
    int kind;
} Handler;
/* Objective_Master: 0 add, 1 completed, 2 hint */
typedef struct ObjHandler {
    uint32_t id;
    int kind, n;
} ObjHandler;
typedef struct Listener {
    uint32_t msgid;
    int node, cond;
} Listener;
typedef struct Var {
    char name[64];
    int type;
    int32_t i;
    char s[64];
} Var;
enum { H_CREATE = 1, H_DESTROY, H_GEAR, H_ACTIVATE, H_ENABLE, H_DISABLE };
enum { B_OTHER, B_NPC, B_SCO };
typedef struct {
    const char *path;
    GearBox *gb;
} GbCache;
typedef struct {
    int used;
    char name[64];
    uint32_t crc;
    float left;
    int32_t msg;
} GTimer;

typedef struct {
    uint32_t gname;
    int idx, ent;
} GagAct; /* a gag's action: (GagName, ActionIndex) */
/* gag director */
typedef struct {
    int used, kind, owner, obj;
    uint32_t gag;
    int has_gag, idx;
    int32_t wait;
    uint32_t snd;
} Dir;
/* an Action_Wait; wp: Action_WaitForPlayer's slot */
typedef struct {
    float left;
    int dir, wp, dist;
} GagTimer;
/* a ParticleTrigger's timer */
typedef struct PTimer {
    float left;
    int kind;
} PTimer;
/* a ParticleComponent on one object: its owner's joint and the systems kept */
typedef struct {
    int ent, obj;
    char joint[64];
    int *ph, nph, capph;
    EaglObjWorld *w;
} PInst;

/* the per-frame passes over the entities (elists_make) */
enum { EL_TIMER, EL_BAO, EL_AMM, EL_RC, EL_VOL, EL_NPCV, EL_OBJV, EL_PAREA, EL_SBE, EL_SQUAD, EL_ENC, EL_N };
struct EaglScript {
    const Bpd *b;
    EaglObjWorld *w;
    EaglLogFn log;
    /* SkyboxTrigger enters */
    void (*sky_hook)(void *ctx, int index);
    void *sky_ctx;
    /* other user-message listeners (DynamicLight, eagl_light.h) */
    void (*user_hook)(void *ctx, uint32_t msg);
    void *user_ctx;
    /* (nobj: s->e's capacity; the inside flags, an int each, follow it) */
    Ent *e;
    int n, nobj;
    /* (GERA) the per-frame passes' entities, ascending (elists_make): an entity's class, volume and NPC lists
     * never change after the init, so neither do these. elm: their one allocation, NULL: every pass walks all entities
     */
    int *elm, *el[EL_N], eln[EL_N];
    struct VolB {
        float c[3], r2;
    } *volb; /* EL_VOL's bounding spheres (volb_make); NULL: none */
    /* a spawner's create_at / a trigger's fade_wait may be pending: their passes are due */
    int create_pend, fade_pend;
    int *obj_ent; /* object index -> spawner entity */
    int frame, depth;
    float ai_acc;   /* (GERA, 60 fps) the AI update's 30 Hz gate (step60.h) */
    EaglStream *st; /* the world object's streaming (eagl_stream.c) */
    /* bpd strings by CRC, for the log */
    uint32_t *crcs;
    const char **crcstr;
    uint32_t ncrc;
    int offer; /* the player's use prompt: the trigger that offered it, or -1 */
    /* the record the player keeps (+0x4c0 ..) and the trigger it came from */
    EaglPrompt prompt;
    int prompt_from;
    int prompt_hack; /* +0x4ca: the record's info byte +10 (1: the EM hack's) */
    /* encounters */
    EaglScriptLevel lv;
    int npc_count;
    GbCache gbc[64];
    int ngbc;
    /* GEAR timers, active and free in order */
    GTimer tm[16];
    int act[16], nact, fr[16], nfr;
    /* StartByEncounter composite objects waiting for their timer */
    int sco[64];
    float sco_left[64];
    int nsco;
    /* gags */
    GagAct *ga;
    int nga, ngags;
    Dir *dir;
    int ndir, capdir;
    GagTimer *gt;
    int ngt, capgt;
    int *obj_gdir; /* object -> the director whose animation it plays */
    int level_end; /* Action_EndTheLevel: 1 failure, 2 victory; 3 SwitchLevelTrigger */
    /* SwitchLevelTrigger's: the game's next level (+0x27c / +0x280) and the
     * save point (state +0x5120); -1 none set (the level's own) */
    int next_m, next_l, next_sp;
    /* the CommandPoint objects by the CRC of their Name (the class's creator -> map; the last of a
     * name wins), with their positions (the record's matrix translation): the encounters' threat points */
    uint32_t *cp_crc;
    float (*cp_pos)[3];
    int ncp;
    /* the HUD's objective list */
    struct {
        uint32_t text;
        int done, bonus, shown;
    } obj[10];
    int obj_max;
    /* the sound layer (snd.h) */
    EaglAudio au;
    int has_au;
    /* the objects' attached sounds (eagl_script_sound_owners) */
    struct {
        int obj;
        uint32_t h;
    } osnd[64];
    int nosnd;
    /* the eye-power map (key: the EyePowerGroup's CRC, or the counter for none): value [0] the
     * AnimatedMovingMech (-1 none: an entity), [1] the switch */
    struct EyeEnt {
        uint32_t key;
        int mech, csot;
    } *eyem;
    int neyem, capeyem;
    uint32_t eye_ctr;
    EaglParts *parts; /* the particle systems (eagl_part.c); NULL: logged only */
    /* encounter start (the AI's target tables, eagl_percept.c) */
    EaglEncHook enc_hook;
    void *enc_ctx;
    /* (GERA) a child the checkpoint restore made again */
    EaglCkChildHook ck_child_hook;
    void *ck_child_ctx;
    /* the squad members' AI health (CConditionTestSquadHealth) */
    EaglHealthHook hp_hook;
    void *hp_ctx;
    /* a squad member alive (CConditionTestNumInSquad), with hp_ctx */
    EaglLivingHook live_hook;
    /* the player's feet this step (OrientEmitter faces them) */
    float player[3];
    int has_player;
    /* the active camera's position (the host's) */
    float cam[3];
    int has_cam;
    /* the level's ObjectiveWaypointParticles, the current waypoint */
    int owp;
    int cur_wp;
    /* the waypoints are drawn (1 at start; DrawEnable / DrawDisable) */
    int wp_drawn;
    /* particle components on objects */
    PInst **pi;
    int npi, cappi;
    /* the camera side of AnimatedCameraMech (main.c) */
    EaglCamHost ch;
    int has_ch;
    /* eBinding_AnimatedMech's objects (main.c -> eagl_char.c) */
    EaglAnimObjHost aoh;
    int has_aoh;
    /* ProjectileGenerator_MachineGun's weapon (main.c -> eagl_char.c) */
    EaglPgenHost pgh;
    int has_pgh;
    uint32_t tseq; /* the timer list's order for rc_timers */
    /* AttachCameraComponents (+0x24, +0xa4) */
    struct ACam {
        int ent, obj;
        uint8_t on, saved;
    } *ac;
    int nac, capac;
    /* AttachObjectComponents (+0x68, +0x24) */
    struct AObj {
        int ent, obj, child;
        uint8_t on;
    } *ao;
    int nao, capao;
    /* the pickups (eagl_char.c) */
    EaglPickupHost pk;
    int has_pk;
    /* the soldiers' side of NPC gags (eagl_char.c); none: logged only */
    EaglNpcGagHost ng;
    int has_ng;
    /* the player's side of the gag actions, the warp */
    EaglPlayerHost pl;
    int has_pl;
    /* the movies and the screen fades (movie.c, main.c) */
    EaglMovieHost mv;
    int has_mv;
    /* TweakableExplodingMech: the living scripts, object -> script; the host (blasts, impact effects); the payload of
     * the MSGID_BlowUpOther01 being sent ({attacker, weapon type}); the blast chain's depth */
    struct Mech *mech;
    int nmech, capmech;
    int *obj_mech, nobj_mech;
    EaglMechHost mh;
    int has_mh;
    int blow_attacker;
    uint32_t blow_wtype;
    int has_blow;
    int mdepth;
    uint8_t mech_once[4];
    /* the viewport-0 CFog record's owner (eagl_script.h); fog: no host */
    EaglFogHost fh;
    int has_fh;
    EaglFog fog;
    /* the checkpoint (eagl_ckpt.h): SavePoint's to the host; the last compartment request's sender */
    void (*ck_hook)(void *ctx, int id);
    void *ck_ctx;
    /* EyeEffectTrigger -> the eye manager's +0x1c */
    void (*eye_hook)(void *ctx, float mult);
    void *eye_ctx;
    char req_name[64];
    /* the death traps: the zones by the CRC of their CSOName (map, ascending; the last created
     * of a name wins), the triggers linked (done by the first AI step), the player index whose use
     * is being dispatched (-1), the soldier whose telegram is being dispatched (NULL: the player), the
     * player's Team (the Player object's), the host */
    int *io_map;
    int nio_map, io_linked, activator;
    const void *tele_npc;
    int pl_team;
    EaglTrapHost th;
    int has_th;
};
#define LOG_MECH_ONCE(s, msg)                                                                                          \
    do {                                                                                                               \
        static int once_;                                                                                              \
        if (!once_) {                                                                                                  \
            once_ = 1;                                                                                                 \
            script_log((s), "%s", (msg));                                                                              \
        }                                                                                                              \
    } while (0)

/* for each entity i of pass l, ascending; the passes keep their own tests, so a list may only leave out entities those
 * tests reject (elist_in), and walking every entity (no memory for the lists) does the same */
static inline int el_num(const EaglScript *s, int l) {
    return s->elm ? s->eln[l] : s->n;
}
static inline int el_ent(const EaglScript *s, int l, int k) {
    return s->elm ? s->el[l][k] : k;
}
#define EL_EACH(s, l, i)                                                                                               \
    for (int i##_k = 0, i##_n = el_num(s, l), i; i##_k < i##_n && (i = el_ent(s, l, i##_k), 1); i##_k++)

static void script_log(EaglScript *s, const char *fmt, ...) {
    if (!s->log) return;
    char line[512];
    int k = snprintf(line, sizeof(line), "[script f%d] ", s->frame);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line + k, sizeof(line) - k, fmt, ap);
    va_end(ap);
    s->log(line);
}
static const char *crcname(const EaglScript *s, uint32_t c, char *buf) {
    for (uint32_t i = 0; i < s->ncrc; i++)
        if (s->crcs[i] == c) return s->crcstr[i];
    if (c == eagl_crc32("ChangeFog")) return "ChangeFog"; /* FogParams' own message, not a .bpd string */
    snprintf(buf, 16, "#%08x", (unsigned)c);
    return buf;
}

/* ---------------------------------------------------------------- .bpd fields */
static const void *field_ptr(const EaglScript *s, const BpdObject *o, const char *f) {
    return bpd_field(s->b, o, f);
}
static int field_int(const EaglScript *s, const BpdObject *o, const char *f, int d) {
    return bpd_get_int(s->b, o, f, d);
}
static float field_float(const EaglScript *s, const BpdObject *o, const char *f, float d) {
    return bpd_get_float(s->b, o, f, d);
}
static const char *field_str(const EaglScript *s, const BpdObject *o, const char *f) {
    return bpd_get_str(s->b, o, f);
}
static uint32_t field_crc(const EaglScript *s, const BpdObject *o, const char *f) { /* user message of a t2 field */
    return bpd_get_crc(s->b, o, f); /* an empty name registers nothing */
}
static List flist(const EaglScript *s, const BpdObject *o, const char *f) {
    List l = { NULL, 0 };
    uint32_t t = 0;
    const void *p = bpd_field_typed(s->b, o, f, &t);
    if (!p || t != 6) return l; /* lists only */
    /* file offset (relocates; -1 = empty) */
    uint32_t off;
    memcpy(&off, p, 4);
    if (off == 0xFFFFFFFFu || off + 4 > s->b->size) return l;
    uint32_t n = rd32(s->b->file + off);
    if (off + 4 + 4ull * n > s->b->size) return l;
    l.v = (const uint32_t *)(s->b->file + off + 4);
    l.n = n;
    return l;
}
static uint32_t list_item(const List *l, uint32_t k) {
    uint32_t v;
    memcpy(&v, l->v + k, 4);
    return v;
}

/* ---------------------------------------------------------------- groups */
static int any_common(const List *a, const List *b) {
    for (uint32_t i = 0; i < b->n; i++)
        for (uint32_t k = 0; k < a->n; k++)
            if (list_item(b, i) == list_item(a, k)) return 1;
    return 0;
}
static int has_ns(const List *a, uint32_t ns) {
    for (uint32_t k = 0; k < a->n; k++)
        if ((list_item(a, k) & 0xFFFF0000u) == (ns & 0xFFFF0000u)) return 1;
    return 0;
}
/* receiver r of a group message from the message's sender (any shared group) */
static int list_has(const List *l, uint32_t v) {
    for (uint32_t k = 0; k < l->n; k++)
        if (list_item(l, k) == v) return 1;
    return 0;
}
/* no sender: the message's group */
static int group_match(const EaglScript *s, const Msg *m, const Ent *r) {
    if (m->sender < 0) return m->has_xg && list_has(&r->group, m->xg);
    return any_common(&r->group, &s->e[m->sender].group);
}
/* the spawner's test (with namespace 0x10000: creation groups) */
static int group_match_ns(const EaglScript *s, const Msg *m, const Ent *r, uint32_t ns) {
    if (m->sender < 0)
        return m->has_xg && has_ns(&r->group, ns) && !((m->xg ^ ns) & 0xFFFF0000u) && list_has(&r->group, m->xg);
    const List *sg = &s->e[m->sender].group;
    return has_ns(&r->group, ns) && has_ns(sg, ns) && any_common(&r->group, sg);
}

/* (profiling builds) the trigger volumes' hitch: while the volumes section runs,
 * each volume event's time, each delivered message's inclusive time and the deliveries' time by receiver type; a frame
 * with >= 20 ms of volume events writes a VOL line to prof.log (eagl_prof_note). Timing every receiver adds ~1 us per
 * entity per message to those frames only. */
#ifdef GERA_PROF
#include <psp2/kernel/processmgr.h>
extern void (*eagl_prof_note)(const char *line);
static int g_vp_on;
static uint64_t g_vp_type[E_NTYPES + 2]; /* (+ the mechs' scripts, the soldiers' gags) */
static uint32_t g_vp_ndel;
static struct {
    int kind;
    uint32_t id;
    int depth, sender;
    uint32_t us;
} g_vp_msg[12];
static int g_vp_nmsg;
static struct {
    const char *name;
    int type, ev;
    uint32_t us, ndel;
} g_vp_ev[8];
static int g_vp_nev;
static uint64_t vp_now(void) {
    return sceKernelGetProcessTimeWide();
}
/* per depth: the deliveries its receivers made (inclusive), so a
 * receiver type's time is its own (exclusive of nested messages) */
static uint64_t g_vp_inner[40];
static void vp_msg(const Msg *m, int depth, uint32_t us) { /* the 12 longest deliveries (inclusive) */
    g_vp_ndel++;
    int k = g_vp_nmsg < 12 ? g_vp_nmsg++ : 11;
    if (k == 11 && g_vp_nmsg == 12 && g_vp_msg[11].us >= us) return;
    while (k > 0 && g_vp_msg[k - 1].us < us) {
        g_vp_msg[k] = g_vp_msg[k - 1];
        k--;
    }
    g_vp_msg[k].kind = m->kind;
    g_vp_msg[k].id = m->id;
    g_vp_msg[k].depth = depth;
    g_vp_msg[k].sender = m->sender;
    g_vp_msg[k].us = us;
}
#define VP_DELIVER(s, m)                                                                                               \
    do {                                                                                                               \
        if (g_vp_on) {                                                                                                 \
            uint64_t t0_ = vp_now();                                                                                   \
            deliver(s, m);                                                                                             \
            uint32_t us_ = (uint32_t)(vp_now() - t0_);                                                                 \
            vp_msg(m, (s)->depth, us_);                                                                                \
            if ((s)->depth >= 2 && (s)->depth < 41) g_vp_inner[(s)->depth - 2] += us_;                                 \
        } else                                                                                                         \
            deliver(s, m);                                                                                             \
    } while (0)
#define VP_T0()                                                                                                        \
    int vd_ = s->depth - 1;                                                                                            \
    uint64_t vt0_ = g_vp_on ? vp_now() : 0, vi0_ = g_vp_on && vd_ >= 0 && vd_ < 40 ? g_vp_inner[vd_] : 0
#define VP_T(k)                                                                                                        \
    do {                                                                                                               \
        if (g_vp_on) {                                                                                                 \
            uint64_t vt1_ = vp_now(), vi1_ = vd_ >= 0 && vd_ < 40 ? g_vp_inner[vd_] : 0;                               \
            g_vp_type[k] += (vt1_ - vt0_) - (vi1_ - vi0_);                                                             \
            vt0_ = vt1_;                                                                                               \
            vi0_ = vi1_;                                                                                               \
        }                                                                                                              \
    } while (0)
#else
#define VP_DELIVER(s, m) deliver(s, m)
#define VP_T0()          ((void)0)
#define VP_T(k)          ((void)0)
#endif
/* ---------------------------------------------------------------- sending */
static void deliver(EaglScript *s, const Msg *m);
static void broadcast_user(EaglScript *s, int kind, uint32_t id, int sender, int32_t arg, int user);
static void broadcast(EaglScript *s, int kind, uint32_t id, int sender, int32_t arg) {
    broadcast_user(s, kind, id, sender, arg, 0);
}
static void broadcast_user(EaglScript *s, int kind, uint32_t id, int sender, int32_t arg, int user) {
    if (s->depth > 32) {
        script_log(s, "message nesting too deep, dropped");
        return;
    }
    Msg m = { kind, id, sender, arg, 0, 0, user };
    char b[16];
    const char *from = sender >= 0 ? s->e[sender].o->name : "-";
    if (kind == M_USER)
        script_log(s, "%s sends '%s'", from, crcname(s, id, b));
    else {
        const char *n = msgid_name(id);
        if (n && (id == MSGID_COMPARTMENTCREATE || id == MSGID_COMPARTMENTDELETE))
            script_log(s, "%s sends %s (chunk %d%s)", from, n, (int)(arg & 0x7FFFFFFF), arg < 0 ? ", airlock" : "");
        else if (n)
            script_log(s, "%s sends %s", from, n);
        else
            script_log(s, "%s sends MSGID #%u", from, (unsigned)id);
    }
    s->depth++;
    VP_DELIVER(s, &m);
    s->depth--;
}
static void broadcast_to(EaglScript *s, uint32_t id, uint32_t group, const char *from) {
    if (s->depth > 32) {
        script_log(s, "message nesting too deep, dropped");
        return;
    }
    Msg m = { M_GROUP, id, -1, 0, 1, group };
    const char *n = msgid_name(id);
    if (n)
        script_log(s, "%s sends %s to group #%08x", from, n, (unsigned)group);
    else
        script_log(s, "%s sends MSGID #%u to group #%08x", from, (unsigned)id, (unsigned)group);
    s->depth++;
    VP_DELIVER(s, &m);
    s->depth--;
}
/* (host tests) a sender-less group message to `group`, as an Action_Message sends it */
void eagl_script_group_message(EaglScript *s, uint32_t id, uint32_t group) {
    if (s) broadcast_to(s, id, group, "(host)");
}
static int send_user(EaglScript *s, const List *l, int sender) {
    for (uint32_t k = 0; k < l->n; k++) broadcast(s, M_USER, list_item(l, k), sender, 0);
    return l->n > 0;
}
static int send_group(EaglScript *s, const List *l, int sender) {
    for (uint32_t k = 0; k < l->n; k++) broadcast(s, M_GROUP, list_item(l, k) & 0xFFFF, sender, 0);
    return l->n > 0;
}
/* (a ContextSensitiveObjectTrigger's list): each id through with the use telegram's sender as +0x10 */
static int send_group_use(EaglScript *s, const List *l, int sender, int user) {
    for (uint32_t k = 0; k < l->n; k++) broadcast_user(s, M_GROUP, list_item(l, k) & 0xFFFF, sender, 0, user);
    return l->n > 0;
}

static void gdc_attach(EaglScript *s, int obj);
static void gdc_detach(EaglScript *s, int obj);
static void comp_suicide(EaglScript *s, int obj, const char *why);

/* ---------------------------------------------------------------- spawner */
static void mech_create(EaglScript *s, int obj, int ent, const struct Mech *from);
static struct Mech *mech_of(const EaglScript *s, int obj);
static void mech_free(EaglScript *s, struct Mech *m);
static void acm_create(EaglScript *s, Ent *e);
static void acm_destroyed(EaglScript *s, Ent *e);
static int field_int(const EaglScript *s, const BpdObject *o, const char *f, int d);
static void amm_create(EaglScript *s, Ent *e);
static void amm_destroyed(EaglScript *s, Ent *e);
static int amm_msg(EaglScript *s, Ent *e, const Msg *m);
static void bao_create(EaglScript *s, Ent *e);
static void bao_kill(EaglScript *s, Ent *e, const char *why);
static int bao_msg(EaglScript *s, Ent *e, const Msg *m);
static int bno_msg(EaglScript *s, Ent *e, const Msg *m);
static void spawn_create(EaglScript *s, Ent *e) {
    if (e->sstate != SS_WAIT || e->count <= 0) return;
    e->count--;
    e->pending179 = 0;
    e->sstate = SS_CREATED;
    e->create_at = -1;
    if (e->bao) {
        bao_create(s, e);
        return;
    }
    eagl_objects_set_alive(s->w, e->obj, 1);
    script_log(s, "%s created (%s)", e->o->name, field_str(s, e->o, "TriggerClass"));
    gdc_attach(s, e->obj);
    if (eagl_objects_is_mech(s->w, e->obj)) mech_create(s, e->obj, (int)(e - s->e), NULL);
    if (e->acm) acm_create(s, e);
    if (e->amm) amm_create(s, e);
}
/* VariableSetUp (0x1d9): the creation telegram 0x85 one tick later */
static void spawn_schedule(EaglScript *s, Ent *e) {
    if (e->sstate != SS_WAIT || e->count <= 0 || e->create_at >= 0) return;
    e->create_at = s->frame + 1;
    s->create_pend = 1;
}
static void spawn_destroy(EaglScript *s, Ent *e, const char *why) {
    if (e->sstate != SS_CREATED) return;
    e->sstate = SS_DEAD; /* child died, count 0: ChildDiedState */
    if (e->bao) {
        bao_kill(s, e, why);
        return;
    }
    eagl_objects_set_alive(s->w, e->obj, 0);
    script_log(s, "%s destroyed (%s)", e->o->name, why);
    gdc_detach(s, e->obj);
    struct Mech *mm = mech_of(s, e->obj);
    if (mm) mech_free(s, mm);
    if (e->acm) acm_destroyed(s, e);
    if (e->amm) amm_destroyed(s, e);
}
/* Telegram 0x50 from a skeletal composite that suicides (its SuicideMessage, registered, or
 * SkeletalAnimationComponent's SuicideOnWorkAnimComplete -> the +0xd4 part's): the object sends 0x50
 * to its creator (+0x1d8) and deletes itself; no MSGID_IDied. ChildCreatedState's table runs for
 * it: the child unlinked (+0x188 / +0x18c / +0x194, +0x1a5 = 0, +0x17c = 1) and, count 0, count++ and
 * CreateGroupByIdState, whatever the spawn mode: the next MSGID_CreateGroupByID from a creation-group
 * sender creates it again (1_3's Hide_ / UNHide_ATRIUM_FX pairs). Count above 0 (never seen: creation takes it to 0):
 * count++ and WaitForOpenSlotState, not ported. */
static void spawn_rearm(EaglScript *s, Ent *e, const char *why) {
    if (e->sstate != SS_CREATED) return;
    if (e->obj >= 0) {
        eagl_objects_set_alive(s->w, e->obj, 0);
        gdc_detach(s, e->obj);
        struct Mech *mm = mech_of(s, e->obj);
        if (mm) mech_free(s, mm);
    }
    if (e->acm) acm_destroyed(s, e);
    if (e->amm) amm_destroyed(s, e);
    e->count++;
    e->create_at = -1;
    if (e->count == 1) {
        e->sstate = SS_WAIT;
        e->cgbi = 1;
    } else
        e->sstate = SS_DEAD; /* (WaitForOpenSlotState, not ported) */
    script_log(s, "%s destroyed (%s); its spawner waits for MSGID_CreateGroupByID", e->o->name, why);
}
static void acm_msg(EaglScript *s, Ent *e, const Msg *m);
static void spawn_msg(EaglScript *s, Ent *e, const Msg *m) {
    if (e->bao && bao_msg(s, e, m)) return; /* its child's script first */
    /* its child's script; 1: it is gone */
    if (e->bno && e->sstate == SS_CREATED && bno_msg(s, e, m)) return;
    if (e->acm && e->sstate == SS_CREATED) acm_msg(s, e, m);           /* the object's own controller */
    if (e->amm && e->sstate == SS_CREATED && amm_msg(s, e, m)) return; /* its own controller; 1: it is gone */
    if (m->kind == M_USER) {
        if (e->smode == SP_ONUSER) /* root handlers per StartOnUserMessage */
            for (uint32_t k = 0; k < e->som.n; k++)
                if (list_item(&e->som, k) == m->id) {
                    spawn_schedule(s, e);
                    break;
                }
        if (e->sstate == SS_CREATED) {
            /* (a mechanic's script registers its SuicideMessage itself) */
            if (e->suicide && m->id == e->suicide && !mech_of(s, e->obj)) {
                if (eagl_objects_is_composite(s->w, e->obj))
                    spawn_rearm(s, e, "SuicideMessage");
                else
                    spawn_destroy(s, e, "SuicideMessage");
                return;
            }
            eagl_objects_message(s->w, e->obj, m->id);
        }
        return;
    }
    if (m->id == MSGID_DEACTIVATE && group_match_ns(s, m, e, 0x10000)) e->active178 = 0;
    if (e->sstate == SS_DEAD) { /* ChildDiedState: its table holds MSGID_Reset only */
        if (m->id == MSGID_RESET && group_match_ns(s, m, e, 0x10000)) {
            e->count = 1;
            e->sstate = SS_WAIT;
            e->cgbi = 1;
            e->create_at = -1;
            script_log(s, "%s: its spawner is reset (MSGID_Reset)", e->o->name);
        }
        return;
    }
    /* CreateGroupByIdState */
    if (!e->cgbi || e->sstate != SS_WAIT) return;
    if (m->id == MSGID_CREATEGROUPBYID && group_match_ns(s, m, e, 0x10000)) {
        if (e->active178)
            spawn_schedule(s, e);
        else
            e->pending179 = 1;
    } else if (m->id == MSGID_ACTIVATE && group_match_ns(s, m, e, 0x10000) && !e->active178) {
        e->active178 = 1;
        if (e->pending179) spawn_create(s, e);
    }
}

/* ---------------------------------------------------------------- BasicTrigger */
/* a trigger's ActiveState / InActiveState (the BasicTriggers' and the camera shakes') */
static void trigger_set_active(EaglScript *s, Ent *e, int active) {
    if (e->active != active) script_log(s, "%s -> %s", e->o->name, active ? "ActiveState" : "InActiveState");
    e->active = active;
}
static void bt_deactivate(EaglScript *s, Ent *e, int self) {
    if (!e->activatable) return;
    if (!*e->insp && e->chk_deact) { /* as the executable tests it: player not inside */
        int a = send_group(s, &e->on_exit, self), b = send_user(s, &e->u_exit, self);
        if ((a || b) && e->oneshot) return;
    }
    trigger_set_active(s, e, 0);
}
static void bt_activate(EaglScript *s, Ent *e, int self) {
    if (!e->activatable) return;
    if (*e->insp && e->chk_act) {
        int a = send_group(s, &e->on_enter, self), b = send_user(s, &e->u_enter, self);
        if ((a || b) && e->oneshot) return;
    }
    trigger_set_active(s, e, 1);
}
static void bt_msg(EaglScript *s, Ent *e, int self, const Msg *m) {
    if (e->active) {
        if ((m->kind == M_USER && e->disable_crc && m->id == e->disable_crc) ||
            (m->kind == M_GROUP && m->id == MSGID_DEACTIVATE && group_match(s, m, e)))
            bt_deactivate(s, e, self);
    } else {
        if ((m->kind == M_USER && e->enable_crc && m->id == e->enable_crc) ||
            (m->kind == M_GROUP && m->id == MSGID_ACTIVATE && group_match(s, m, e)))
            bt_activate(s, e, self);
    }
}
static void bt_tele(EaglScript *s, Ent *e, int self, int t) {
    if (t == T_ACTIVATE) { /* ActiveState; InActiveState has no handler */
        if (!e->active) return;
        int a = send_group(s, &e->on_act, self), b = send_user(s, &e->u_act, self);
        if (e->oneshot && (a || b)) trigger_set_active(s, e, 0);
        return;
    }
    if (!e->active) {
        *e->insp = t == T_ENTER;
        return;
    }
    int a, b;
    if (t == T_ENTER) {
        a = send_group(s, &e->on_enter, self);
        b = send_user(s, &e->u_enter, self);
        *e->insp = 1;
    }
    else {
        a = send_group(s, &e->on_exit, self);
        b = send_user(s, &e->u_exit, self);
        *e->insp = 0;
    }
    if (e->oneshot && (a || b)) trigger_set_active(s, e, 0);
}
/* ActiveState's 0x15e / 0x15f, from any type-0 proximity entity (a soldier, a composite's bone, a
 * moving placed object): OnNPCEnter / OnNPCExit through (its +0x10: the telegram's +8, the entity owner's
 * GERA: 0, read only by the trap kill credit, which a soldier or an object never scores), then
 * UserOnNPCEnter / UserOnNPCExit; OneShot and either sent -> InActiveState. Unlike the player's
 * enter / exit they leave +0x7c (the player inside) and +0x80 alone. InActiveState's table
 * (MSGID_Activate patched in at start-up) and the root's have no 0x15e / 0x15f. */
static int bt_has_npc(const Ent *e) {
    return e->n_enter.n || e->n_exit.n || e->nu_enter.n || e->nu_exit.n;
}
static void bt_npc(EaglScript *s, Ent *e, int self, const char *who_, int in) {
    if (!e->active || !bt_has_npc(e)) return;
    script_log(s, "%s %s %s (NPC %s)", who_, in ? "enters" : "leaves", e->o->name, in ? "enter" : "exit");
    int a, b;
    if (in) {
        a = send_group(s, &e->n_enter, self);
        b = send_user(s, &e->nu_enter, self);
    } else {
        a = send_group(s, &e->n_exit, self);
        b = send_user(s, &e->nu_exit, self);
    }
    if (e->oneshot && (a || b)) trigger_set_active(s, e, 0);
}

/* ---------------------------------------------------------------- ContextSensitiveObjectTrigger
 * The prompt (0x1f5 / 0x1f6 to the player): the player keeps the last one offered
 * (CSO offers never outrank: info byte +10 is 0) and any withdrawal clears it. */
static const char *use_anim_name(int a) {
    return a == 0 ? "PushButton" : (a > 0 && a < 3) ? "SurpriseFromBack" : "none";
}
static void offer(EaglScript *s, Ent *e, int self) {
    s->offer = self;
    s->prompt_from = self;
    /* the record copied (a CSO's: its text and eUseAnim; its other words are not modelled: 0) */
    memset(&s->prompt, 0, sizeof(s->prompt));
    s->prompt.text = e->text_key;
    s->prompt.type = e->use_anim;
    s->prompt_hack = 0;
    script_log(s, "%s offers the use prompt (text #%08x, %s%s)", e->o->name, (unsigned)e->text_key,
               use_anim_name(e->use_anim), e->onetime ? ", one-time" : "");
}
static void withdraw(EaglScript *s, Ent *e, int self) {
    (void)self;
    if (s->offer >= 0) script_log(s, "%s withdraws the use prompt", e->o->name);
    s->offer = -1;
    /* +0x4c8 / +0x4ca / +0x4c0 cleared, the rest kept */
    s->prompt.text = 0;
    s->prompt_hack = 0;
}

/* ---------------------------------------------------------------- LadderTrigger and ZipLineTrigger
 * . The ladder: ActiveState (table: 0x160 enter offers its record (type 4: the
 * object's matrix, PathID, StepSound + 1 (0x28 below 0), SpeedMultiplyer, ToyboxTextKey) and records the player inside,
 * 0x161 exit withdraws it, 0x162 use sends the player 0x1f7); InActiveState (only who is
 * inside; its Init / Enter register EnableMessage ->: the record offered to a player inside,
 * then ActiveState). StartActive picks the state. The zip line's one state ("InActiveState"):
 * enter offers its record (type 3: PathID, IsRailSlide, SpeedMultiplyer, the CRCs of Zipline_Mount_Start /
 * Zipline_Dismount_End) and, with StartOnEnter, withdraws it and sends 0x1f7 at once; exit
 * withdraws; use sends 0x1f7. The player starts from the record it holds. */
static void lz_offer(EaglScript *s, Ent *e, int self) {
    offer(s, e, self);
    EaglPrompt *r = &s->prompt;
    r->path = e->lz_path;
    r->speed = e->lz_speed;
    if (e->type == E_LADDER) {
        r->type = 4;
        memcpy(r->row1, e->lz_row1, 12);
        r->step = e->lz_step;
    } else {
        r->type = 3;
        r->rail = e->lz_rail;
        r->mount = eagl_crc32("Zipline_Mount_Start");
        r->dismount = eagl_crc32("Zipline_Dismount_End");
    }
}
static void lz_start(EaglScript *s, Ent *e) { /* 0x1f7 to the player */
    script_log(s, "%s: 0x1f7 to the player (path %d)", e->o->name, (int)e->lz_path);
    if (s->has_pl && s->pl.ladder) s->pl.ladder(s->pl.ctx, &s->prompt);
}
static void ladder_tele(EaglScript *s, Ent *e, int self, int t) {
    if (!e->active) {
        if (t != T_ACTIVATE) *e->insp = t == T_ENTER;
        return;
    }
    if (t == T_ENTER) {
        lz_offer(s, e, self);
        *e->insp = 1;
    }
    else if (t == T_EXIT) {
        withdraw(s, e, self);
        *e->insp = 0;
    }
    else
        lz_start(s, e);
}
static void zip_tele(EaglScript *s, Ent *e, int self, int t) {
    if (t == T_ENTER) {
        lz_offer(s, e, self);
        *e->insp = 1;
        if (e->lz_on_enter) {
            withdraw(s, e, self);
            lz_start(s, e);
        }
    } else if (t == T_EXIT) {
        withdraw(s, e, self);
        *e->insp = 0;
    } else
        lz_start(s, e);
}
/* InActiveState's EnableMessage */
static void ladder_msg(EaglScript *s, Ent *e, int self, const Msg *m) {
    if (e->active || m->kind != M_USER || !e->enable_crc || m->id != e->enable_crc) return;
    if (*e->insp) lz_offer(s, e, self);
    e->active = 1;
    script_log(s, "%s -> ActiveState", e->o->name);
}
static uint32_t au_play(EaglScript *s, uint32_t alias, const float *pos);
static uint32_t au_play_ev(EaglScript *s, uint32_t alias, const float *pos, const void *owner);
static void io_use(EaglScript *s, int zi, const void *npc);
static void csot_state(EaglScript *s, Ent *e, int self, int ready) {
    if (e->active == ready) return;
    e->active = ready;
    script_log(s, "%s -> %s", e->o->name, ready ? "ReadyState" : "SleepingState");
    if (ready && *e->insp) offer(s, e, self); /* ReadyState entry */
}
static void csot_tele(EaglScript *s, Ent *e, int self, int t) {
    if (!e->active) { /* SleepingState: only who is inside */
        if (t != T_ACTIVATE) *e->insp = t == T_ENTER;
        return;
    }
    if (t == T_ENTER) { /* root */
        *e->insp = 1;
        if (e->available) offer(s, e, self);
        send_group(s, &e->on_enter, self);
        send_user(s, &e->u_enter, self);
    } else if (t == T_EXIT) {
        *e->insp = 0;
        withdraw(s, e, self);
        send_group(s, &e->on_exit, self);
        send_user(s, &e->u_exit, self);
        /* ReadyState (the player's, or a soldier's) */
    } else {
        if (!e->available) return;
        /* the OnActivate messages' +0x10 = the use telegram's sender: the player's node (the hack's) for a player's
         * use; a soldier's AI for its (GERA: none; its only reader, an
         * AnimatedMovingMech's kill credit, then targets that soldier, which scores nothing) */
        send_group_use(s, &e->on_act, self, s->activator >= 0 ? 1 + s->activator : 0);
        send_user(s, &e->u_act, self);
        if (e->cs_zone >= 0) io_use(s, e->cs_zone, s->tele_npc); /* the zone's 0x162 */
        {
            uint32_t snd = (uint32_t)field_int(s, e->o, "ActivationSound", 0);
            if (snd) au_play_ev(s, snd, e->o->pos, NULL);
        }
        if (e->onetime) {
            e->ot_used = 1;
            csot_state(s, e, self, 0);
            return;
        }
        if (e->act_timer > 0) { /* unavailable for ActivationTimer s (0x8a) */
            e->available = 0;
            e->timer_vb = e->act_timer * 59.94f;
            script_log(s, "%s unavailable for %.2f s", e->o->name, e->act_timer);
        }
    }
}
static void csot_msg(EaglScript *s, Ent *e, int self, const Msg *m) { /* root handlers added */
    if (m->kind != M_USER) return;
    if (e->deact_crc && m->id == e->deact_crc) {
        if (*e->insp) withdraw(s, e, self);
        csot_state(s, e, self, 0);
    } else if (e->act_crc && m->id == e->act_crc)
        csot_state(s, e, self, 1);
}
/* the soldiers' 0x15e / 0x15f (root; SleepingState's table swallows them): OnNPCEnter / OnNPCExit
 * (group), then UserOnNPCEnter / UserOnNPCExit */
static void csot_npc(EaglScript *s, Ent *e, int self, int in) {
    if (!e->active) return;
    if (in) {
        send_group(s, &e->n_enter, self);
        send_user(s, &e->nu_enter, self);
    } else {
        send_group(s, &e->n_exit, self);
        send_user(s, &e->nu_exit, self);
    }
}
static void csot_timer(EaglScript *s, Ent *e, int self, float vb) { /* then 0x8a */
    if (e->timer_vb <= 0) return;
    e->timer_vb -= vb;
    if (e->timer_vb > 0) return;
    e->timer_vb = 0;
    e->available = 1;
    script_log(s, "%s available again", e->o->name);
    if (*e->insp) offer(s, e, self);
}

/* ================================================================ the death traps
 * ContextSensitiveObject ("Interactive Object", factory): an InteractiveObject (states
 * ReadyState / ActiveState, root) named by its CSOName in the map (operator[]: the
 * last of a name wins), with the CDeathTrapAction its eInteractiveActionType 0 makes (types 1 / 2,
 * are never used by the campaign). Its own volume is the trap's zone: the root's 0x15e..0x161
 * count the characters inside by team. Every 60 v-blanks (from the AI
 * step, after the encounters and the squads) a Ready zone recomputes the teams' weights, its
 * triggers' reachability and sends 0x194 to every encounter's scheduler, which hands the zone to the nearest
 * soldier of a squad whose team has a weight; that soldier's Action_UseInteractiveObject walks to the
 * trigger and presses it (eagl_npcsm.c). A use (0x162: the trigger's forwards it, or the player pressing use
 * inside the zone) makes the zone Active for ResetTime and sends 0x195: the schedulers let go
 * of it. */
static int squad_alive(const Ent *q);
static void push_int(int **a, int *n, int *cap, int v);
static const char *actor_name(const void *npc) {
    return npc ? ((const BpdObject *)npc)->name : "the player";
}
static int npc_team(const EaglScript *s, const void *npc) { /* AI (+0xb4c: the encounter's Team) */
    if (!npc) return s->pl_team;                            /* the player's AI record */
    int t = 0;
    if (s->has_th && s->th.npc) {
        float p[3];
        int ok, run;
        if (s->th.npc(s->th.ctx, npc, &t, p, &ok, &run)) return t & 0xff;
    }
    return eagl_script_npc_encounter(s, npc, &t) >= 0 ? t & 0xff : 0;
}
static int io_ck_find(const Ent *z, int team) {
    for (int i = 0; i < z->nio_c; i++)
        if (z->io_ck[i] == team) return i;
    return -1;
}
static void io_count(Ent *z, int team, int in) { /* (map +0x48: the original inserts) */
    int k = z->nio_c ? io_ck_find(z, team) : -1;
    if (in) {
        if (k >= 0) {
            z->io_cn[k]++;
            return;
        }
        if (z->nio_c >= 8) return;
        int i = z->nio_c++;
        while (i > 0 && z->io_ck[i - 1] > team) {
            z->io_ck[i] = z->io_ck[i - 1];
            z->io_cn[i] = z->io_cn[i - 1];
            i--;
        }
        z->io_ck[i] = (uint8_t)team;
        z->io_cn[i] = 1;
        return;
    }
    if (k < 0) return;
    if (z->io_cn[k] > 0)
        z->io_cn[k]--;
    else
        z->io_cn[k] = 0;
}
/* teams 0..2 get weight 100 when a team counted before them in the map (ascending; the walk stops at their
 * own entry) has someone inside, else 0 */
static void io_weights(Ent *z) {
    for (int t = 0; t < 3; t++) {
        int k = -1;
        for (int i = 0; i < z->nio_w; i++)
            if (z->io_wk[i] == t) k = i;
        if (k < 0) {
            if (z->nio_w >= 4) continue;
            k = z->nio_w++;
            z->io_wk[k] = (uint8_t)t;
        }
        z->io_wv[k] = 0.0f;
        for (int i = 0; i < z->nio_c; i++) {
            if (z->io_ck[i] == t) break;
            if (z->io_cn[i] > 0) {
                z->io_wv[k] = 100.0f;
                break;
            }
        }
    }
}
/* the action's for one of the encounter's squads: the weight of its first living member's team */
static float io_squad_weight(const EaglScript *s, const Ent *z, const Ent *q) {
    if (!squad_alive(q)) return 0.0f;
    int team = npc_team(s, s->e[q->alive[0]].o);
    if (!z->nio_w) return 0.0f;
    for (int i = 0; i < z->nio_w; i++)
        if (z->io_wk[i] == team) return z->io_wv[i];
    return 0.0f;
}
/* the reset timer (ResetOnTimer: ResetTime x 60 v-blanks, telegram 0x8a), the maps +0x48 / +0x54
 * and the list +0x60 emptied (the characters inside are forgotten until they enter again) */
static void io_activate(Ent *z) {
    if (z->io_rot) z->io_t = z->io_rtime * 60.0f;
    z->nio_c = 0;
    z->nio_w = 0;
}
static void sched_zone_msg(EaglScript *s, int id, int zone);
static void io_use(EaglScript *s, int zi, const void *npc) { /* the zone's 0x162 */
    Ent *z = &s->e[zi];
    /* +0x80 = the user's AI */
    z->io_user = npc;
    z->io_has_user = 1;
    int ready = !z->io_active;
    if (!z->io_active) { /* ReadyState */
        z->io_ready = 0;
        z->io_npcuse = npc != NULL; /* action +0x10 / +0xc */
        io_activate(z);             /* (are 1) */
        z->io_active = 1;
        script_log(s, "%s: used by %s -> ActiveState", z->o->name, actor_name(npc));
    } else { /* ActiveState: (1) */
        io_activate(z);
        script_log(s, "%s: used again by %s", z->o->name, actor_name(npc));
    }
    sched_zone_msg(s, 0x195, zi);
    /* the player's AI record gets CSA_Complete at once; the ReadyState's use by a
     * player of a zone whose eInteractiveActionType is 0 (the CDeathTrapAction) is a hit with the Deathtrap's
     * weapon type in that player's stats */
    if (ready && !npc && field_int(s, z->o, "eInteractiveActionType", 0) == 0)
        eagl_stats_weapon(0, 0x3b347e9au, 1); /* (CRC("WEAPON_TYPE_Deathtrap")) */
}
static void io_reset(EaglScript *s, Ent *z, const char *why) { /* ActiveState 0x8a / user Deactivate */
    /* the timer stopped */
    z->io_ready = 1;
    z->io_t = -1.0f;
    /* +0x80 = 0 */
    z->io_has_user = 0;
    z->io_user = NULL;
    z->io_active = 0;
    script_log(s, "%s -> ReadyState (%s)", z->o->name, why);
}
static void io_tele(EaglScript *s, Ent *z, int zi, const void *npc, int t) {
    if (t == T_ACTIVATE) {
        io_use(s, zi, npc);
        return;
    }
    io_count(z, npc_team(s, npc), t == T_ENTER); /* root 0x160 / 0x15e, 0x161 / 0x15f */
}
static void io_timer(EaglScript *s, Ent *z, float vb) {
    if (!(z->io_t >= 0.0f)) return;
    z->io_t -= vb;
    if (z->io_t > 0.0f) return;
    z->io_t = -1.0f;
    if (z->io_active) io_reset(s, z, "reset timer");
}
static void io_msg(EaglScript *s, Ent *z, const Msg *m) { /* ActiveState: the user message Deactivate */
    if (z->io_active && m->kind == M_USER && m->id == eagl_crc32("Deactivate")) io_reset(s, z, "Deactivate");
}
static int io_lookup(const EaglScript *s, uint32_t crc) { /* on */
    for (int k = 0; crc && k < s->nio_map; k++)
        if (s->e[s->io_map[k]].name_crc == crc) return s->io_map[k];
    return -1;
}
/* the first call links every ContextSensitiveObjectTrigger (registered at its Init, instance order)
 * to the zone of its CSOName (the trigger joins the zone's list +0x6c; trigger +0x68 = the zone;
 * none found and CanNPCActivate: only a sprintf'd designer error). Then every zone in the map's order: +0x74 += the
 * step; past 60 v-blanks a Ready zone (+0x79) recomputes its weights, its triggers'
 * reachability (100 when the use spot is on the AI network) and sends 0x194; +0x74 = 0 */
static void io_step(EaglScript *s, float vb) {
    if (!s->io_linked) {
        s->io_linked = 1;
        for (int i = 0; i < s->n; i++) {
            Ent *t = &s->e[i];
            if (t->type != E_CSOT) continue;
            int z = io_lookup(s, field_crc(s, t->o, "CSOName"));
            t->cs_zone = z;
            if (z >= 0) push_int(&s->e[z].io_trig, &s->e[z].nio_trig, &s->e[z].capio_trig, i);
        }
    }
    for (int k = 0; k < s->nio_map; k++) {
        int zi = s->io_map[k];
        Ent *z = &s->e[zi];
        z->io_acc += vb;
        if (!(60.0f < z->io_acc)) continue;
        if (z->io_ready) {
            io_weights(z);
            for (int j = 0; j < z->nio_trig; j++) {
                Ent *t = &s->e[z->io_trig[j]];
                t->cs_reach = s->has_th && s->th.on_net && s->th.on_net(s->th.ctx, t->cs_spot) ? 100.0f : 0.0f;
            }
            sched_zone_msg(s, 0x194, zi);
        }
        z->io_acc = 0.0f;
    }
}

/* ---- CInteractiveObjectScheduler (one per encounter at +0x578, registered at construction:
 * the encounters' instance order). Its table: MSGID_IDied, 0x194, 0x195 */
static int sa_find(const Ent *e, int zone) {
    for (int i = 0; i < e->nsa; i++)
        if (e->sa[i].zone == zone) return i;
    return -1;
}
static int sb_find(const Ent *e, const void *npc) {
    for (int i = 0; i < e->nsb; i++)
        if (e->sb[i].npc == npc) return i;
    return -1;
}
static void sb_erase(Ent *e, int i) {
    memmove(e->sb + i, e->sb + i + 1, (--e->nsb - i) * sizeof(SchedB));
}
static void sa_erase(Ent *e, int i) {
    memmove(e->sa + i, e->sa + i + 1, (--e->nsa - i) * sizeof(SchedA));
}
static int uio_running(const EaglScript *s, const void *npc) {
    int t, ok, run = 0;
    float p[3];
    return s->has_th && s->th.npc && s->th.npc(s->th.ctx, npc, &t, p, &ok, &run) && run;
}
static void uio_cancel(EaglScript *s, const void *npc) { /* AI */
    if (s->has_th && s->th.npc_cancel) s->th.npc_cancel(s->th.ctx, npc);
}
/* (and, the same body for 0x195): the zone's soldier lets go (0xc0 when Action_UseInteractiveObject
 * is its current behaviour), out of both maps */
static void sched_release(EaglScript *s, int enc, int zone) {
    Ent *e = &s->e[enc];
    int a = e->nsa ? sa_find(e, zone) : -1;
    if (a < 0) return;
    const void *npc = e->sa[a].npc;
    if (uio_running(s, npc)) {
        script_log(s, "%s: %s's Action_UseInteractiveObject ends (0xc0)", e->ename, actor_name(npc));
        uio_cancel(s, npc);
    }
    int b = e->nsb ? sb_find(e, npc) : -1;
    if (b >= 0) sb_erase(e, b);
    sa_erase(e, a);
}
/* an unassigned zone goes to the nearest soldier (3D distance to the trigger's position, strictly nearer,
 * within 3.5 m in height) not already assigned whose Action_UseInteractiveObject is available, over the squads whose
 * weight is above 0 and the zone's reachable triggers (+0x6c > 0); the weight and the trigger kept */
static void sched_assign(EaglScript *s, int enc, int zone) {
    Ent *e = &s->e[enc], *z = &s->e[zone];
    if (e->nsa && sa_find(e, zone) >= 0) return;
    double best = 10000.0;
    float bw = 0.0f;
    const void *bn = NULL;
    int bt = -1;
    for (int qi = 0; qi < e->nsq; qi++) {
        const Ent *q = &s->e[e->sq[qi]];
        float w = io_squad_weight(s, z, q);
        if (!(0.0f < w) || !q->ai) continue;
        for (int m = 0; m < q->nalive; m++) {
            const void *npc = s->e[q->alive[m]].o;
            if (sb_find(e, npc) >= 0) continue;
            int team, ok = 0, run;
            float p[3];
            if (!s->has_th || !s->th.npc || !s->th.npc(s->th.ctx, npc, &team, p, &ok, &run) || !ok) continue;
            for (int j = 0; j < z->nio_trig; j++) {
                const Ent *t = &s->e[z->io_trig[j]];
                if (!(0.0f < t->cs_reach)) continue;
                double dx = p[0] - t->o->pos[0], dy = p[1] - t->o->pos[1], dz = p[2] - t->o->pos[2];
                double d = sqrt(dx * dx + dy * dy + dz * dz);
                if (d < best && fabsf(p[2] - t->o->pos[2]) <= 3.5f) {
                    best = d;
                    bn = npc;
                    bt = z->io_trig[j];
                    bw = w;
                }
            }
        }
    }
    if (!bn || bt < 0) return;
    if (e->nsa == e->capsa) {
        e->capsa = e->capsa ? e->capsa * 2 : 4;
        e->sa = realloc(e->sa, e->capsa * sizeof(SchedA));
    }
    e->sa[e->nsa++] = (SchedA){ zone, bn };
    int b = sb_find(e, bn); /* operator[] */
    if (b < 0) {
        if (e->nsb == e->capsb) {
            e->capsb = e->capsb ? e->capsb * 2 : 4;
            e->sb = realloc(e->sb, e->capsb * sizeof(SchedB));
        }
        b = e->nsb++;
    }
    e->sb[b] = (SchedB){ bn, 0, 0.0f, bw, bt };
    script_log(s, "%s: %s gets %s (trigger %s, %.2f m)", e->ename, actor_name(bn), z->o->name, s->e[bt].o->name, best);
}
static void sched_zone_msg(EaglScript *s, int id, int zone) { /* to every scheduler */
    for (int i = 0; i < s->n; i++) {
        if (s->e[i].type != E_ENC) continue;
        if (id == 0x195) {
            sched_release(s, i, zone);
            continue;
        }
        int any = 0;
        for (int qi = 0; qi < s->e[i].nsq && !any; qi++)
            any = 0.0f < io_squad_weight(s, &s->e[zone], &s->e[s->e[i].sq[qi]]);
        if (any)
            sched_assign(s, i, zone);
        else
            sched_release(s, i, zone);
    }
}
static void sched_npc_died(EaglScript *s, const void *npc) { /* MSGID_IDied */
    for (int i = 0; i < s->n; i++) {
        Ent *e = &s->e[i];
        if (e->type != E_ENC || !e->nsb) continue;
        int b = sb_find(e, npc);
        if (b < 0) continue;
        int zone = s->e[e->sb[b].trig].cs_zone;
        sched_release(s, i, zone);
        uio_cancel(s, npc);
    }
}
/* the encounter's per-frame part: an assignment not claimed within 600 v-blanks is dropped */
static void sched_timeout(EaglScript *s, int enc, float vb) {
    Ent *e = &s->e[enc];
    const void *out[24];
    int nout = 0;
    for (int i = 0; i < e->nsb; i++) {
        if (e->sb[i].claimed) continue;
        e->sb[i].t += vb;
        if (600.0f < e->sb[i].t && nout < 24) out[nout++] = e->sb[i].npc;
    }
    for (int k = 0; k < nout; k++) {
        int b = e->nsb ? sb_find(e, out[k]) : -1;
        if (b < 0) continue;
        script_log(s, "%s: %s did not take %s in time", e->ename, actor_name(out[k]),
                   s->e[s->e[e->sb[b].trig].cs_zone].o->name);
        sched_release(s, enc, s->e[e->sb[b].trig].cs_zone);
        uio_cancel(s, out[k]);
    }
}
static void sched_clear(Ent *e) {
    e->nsa = 0;
    e->nsb = 0;
}

/* the behaviour's side (on its encounter's scheduler: AI -> squad +0x50 +0x578) */
float eagl_script_uio_weight(const EaglScript *s, const void *npc) {
    int t, enc = s ? eagl_script_npc_encounter(s, npc, &t) : -1;
    if (enc < 0 || !s->e[enc].nsb) return 0.0f;
    int b = sb_find(&s->e[enc], npc);
    return b < 0 ? 0.0f : s->e[enc].sb[b].w;
}
int eagl_script_uio_claim(EaglScript *s, const void *npc, float spot[3]) {
    int t, enc = s ? eagl_script_npc_encounter(s, npc, &t) : -1;
    if (enc < 0 || !s->e[enc].nsb) return -1;
    int b = sb_find(&s->e[enc], npc);
    if (b < 0) return -1;
    s->e[enc].sb[b].claimed = 1;
    int tr = s->e[enc].sb[b].trig;
    if (spot) memcpy(spot, s->e[tr].cs_spot, 12);
    return tr;
}
static void csot_tele(EaglScript *s, Ent *e, int self, int t);
void eagl_script_uio_use(EaglScript *s, const void *npc, int trig) { /* 0x162 straight to the trigger */
    if (!s || trig < 0 || trig >= s->n || s->e[trig].type != E_CSOT) return;
    script_log(s, "%s uses %s (%s)", actor_name(npc), s->e[trig].o->name,
               s->e[trig].active && s->e[trig].available ? "ready" : "not ready");
    const void *o = s->tele_npc;
    s->tele_npc = npc;
    csot_tele(s, &s->e[trig], trig, T_ACTIVATE);
    s->tele_npc = o;
}
const char *eagl_script_uio_anim(const EaglScript *s, int trig, int exit) { /* (eUseAnim) */
    if (!s || trig < 0 || trig >= s->n) return "";
    int a = s->e[trig].use_anim;
    if (!exit && a == 0) return "PushButton";
    return 0 < a && a < 3 ? "SurpriseFromBack" : "";
}
uint32_t eagl_script_uio_alias(const EaglScript *s, int trig) { /* CDeathTrapAction */
    return s && trig >= 0 && trig < s->n && s->e[trig].cs_zone >= 0 ? eagl_crc32("GF_DTRAPKILL") : 0;
}
void eagl_script_set_trap_host(EaglScript *s, const EaglTrapHost *h) {
    if (s) {
        s->has_th = h != NULL;
        if (h) s->th = *h;
    }
}

/* ---------------------------------------------------------------- streaming (eagl_stream.c) */
static int resident(const EaglScript *s, int32_t c) {
    return eagl_stream_resident(s->st, c);
}
static void stream_request(EaglScript *s, const int32_t req[4], const int ready[4], int ent) {
    /* (0x3f chars) */
    if (ent >= 0 && ent < s->n) snprintf(s->req_name, sizeof s->req_name, "%s", s->e[ent].o->name);
    eagl_stream_request(s->st, req, ready, ent, 0, 0);
}
static void arena_enter(EaglScript *s, Ent *e, int self) {
    int32_t r[4] = { e->chunk[0], e->chunk[1], e->chunk[2], e->chunk[2] };
    int rd[4] = { 1, 2, 3, 3 };
    stream_request(s, r, rd, self);
}
static void airlock_enter(EaglScript *s, Ent *e, int self) {
    int32_t c = (int32_t)((uint32_t)e->chunk[0] | 0x80000000u);
    int32_t r[4] = { c, c, c, c };
    int rd[4] = { 4, 4, 4, 4 };
    stream_request(s, r, rd, self);
}
/* the requester's ready telegram: ArenaTrigger Chunk1Ready .. Chunk3Ready, AirlockTrigger
 * 0x246 */
static void st_ready(void *ctx, int sender, int ready, int32_t chunk) {
    EaglScript *s = ctx;
    (void)chunk;
    if (sender < 0 || sender >= s->n) return;
    Ent *e = &s->e[sender];
    if (e->type == E_AIRLOCK) {
        send_user(s, &e->loaded, sender);
        return;
    }
    if (e->type != E_ARENA) return; /* (WarpMovieArenaTrigger: no ready handler) */
    if (ready == 1) {
        send_user(s, &e->first, sender);
        if (e->mode == 1) send_user(s, &e->all, sender);
    } else if (ready == 2 && e->mode == 2)
        send_user(s, &e->all, sender);
    else if (ready == 3 && e->mode == 3)
        send_user(s, &e->all, sender);
}
static void st_group(void *ctx, int create, int32_t chunk) { /* no sender */
    broadcast(ctx, M_GROUP, create ? MSGID_COMPARTMENTCREATE : MSGID_COMPARTMENTDELETE, -1, chunk);
}
static void st_log(void *ctx, const char *line) {
    script_log(ctx, "%s", line);
}
void eagl_script_stream_config(EaglScript *s, const char *info, int nchunks) {
    if (!s) return;
    eagl_stream_free(s->st);
    EaglStreamMsgs m = { s, st_group, st_ready, NULL, st_log };
    s->st = eagl_stream_new(info, nchunks, &m);
}
EaglStream *eagl_script_stream(EaglScript *s) {
    return s ? s->st : NULL;
}
/* (tests) a streaming trigger fired as the player's entering its volume fires it (the step's): the
 * first ArenaTrigger with chunk among Chunk1..3, or (airlock) the AirlockTrigger of that chunk; its name, NULL if none
 */
const char *eagl_script_stream_fire(EaglScript *s, int32_t chunk, int airlock) {
    if (!s) return NULL;
    for (int i = 0; i < s->n; i++) {
        Ent *e = &s->e[i];
        if (!airlock && e->type == E_ARENA && (e->chunk[0] == chunk || e->chunk[1] == chunk || e->chunk[2] == chunk)) {
            *e->insp = 1;
            script_log(s, "player enters %s (test)", e->o->name);
            arena_enter(s, e, i);
            return e->o->name;
        }
        if (airlock && e->type == E_AIRLOCK && e->chunk[0] == chunk) {
            *e->insp = 1;
            script_log(s, "player enters %s (test)", e->o->name);
            airlock_enter(s, e, i);
            return e->o->name;
        }
    }
    return NULL;
}
/* GERA (the debug menu's Jump to Checkpoint; eagl_ckjump.h). The level's
 * ArenaTriggers / AirlockTriggers: their chunks, their volume's centre and whether it holds p */
static int in_volume(const Ent *e, const float p[3]);
int eagl_script_stream_trigs(const EaglScript *s, const float p[3], EaglStreamTrig *t, int max) {
    int n = 0;
    for (int i = 0; s && i < s->n && n < max; i++) {
        const Ent *e = &s->e[i];
        if (e->type != E_ARENA && e->type != E_AIRLOCK) continue;
        EaglStreamTrig *q = &t[n++];
        q->ent = i;
        q->airlock = e->type == E_AIRLOCK;
        q->name = e->o->name;
        for (int k = 0; k < 3; k++) q->chunk[k] = q->airlock ? e->chunk[0] : e->chunk[k];
        memcpy(q->centre, e->o->pos, 12);
        if (e->has_vol && e->vol.type == 1) q->centre[2] += (e->vol.cyl_bot + e->vol.cyl_top) * 0.5f;
        q->holds = e->has_vol && p && in_volume(e, p);
    }
    return n;
}
/* ... one fired as the player's entering its volume fires it (the step's: its request, itself the
 * sender, so its ready telegram sends its load messages); inside: the player is in its volume now (so the next step
 * neither fires it again nor sees the player leave) */
void eagl_script_stream_fire_ent(EaglScript *s, int ent, int inside) {
    if (!s || ent < 0 || ent >= s->n) return;
    Ent *e = &s->e[ent];
    if (e->type != E_ARENA && e->type != E_AIRLOCK) return;
    *e->insp = inside;
    script_log(s, "%s fired (debug menu: Jump to Checkpoint)", e->o->name);
    if (e->type == E_ARENA)
        arena_enter(s, e, ent);
    else
        airlock_enter(s, e, ent);
}
/* the level load's restore: the saved request with reset and force, then the world updated
 * until it is loaded. A new level's saved request (no save point: before) = 0, 0, 0, 0 with the level's
 * LEVELSPECIFICDATA "Compartment" list over its first entries (1_3: 0; 1_20:
 * 0 1; 1_21: 0 1 2); no sender, so no ready telegram. All non-negative: arena pass, one request. */
void eagl_script_start_cpts(EaglScript *s, const int32_t ids[4]) {
    if (!s) return;
    int32_t r[4] = { 0, 0, 0, 0 };
    int rd[4] = { -1, -1, -1, -1 };
    if (ids)
        for (int k = 0; k < 4; k++) r[k] = ids[k];
    script_log(s, "level start: chunks %d %d %d %d requested", (int)r[0], (int)r[1], (int)r[2], (int)r[3]);
    eagl_stream_request(s->st, r, rd, -1, 1, 1);
    eagl_stream_finish(s->st);
}
void eagl_script_start(EaglScript *s) {
    eagl_script_start_cpts(s, NULL);
}

/* ================================================================ encounters */
static void handler_set(Ent *e, uint32_t id, int kind) { /* map[id] = handler */
    if (!id) return;
    for (int i = 0; i < e->nh; i++)
        if (e->h[i].id == id) {
            e->h[i].kind = kind;
            return;
        }
    if (e->nh == e->caph) {
        e->caph = e->caph ? e->caph * 2 : 4;
        e->h = realloc(e->h, e->caph * sizeof(Handler));
    }
    e->h[e->nh++] = (Handler){ id, kind };
}
static int handler_get(const Ent *e, uint32_t id) {
    for (int i = 0; i < e->nh; i++)
        if (e->h[i].id == id) return e->h[i].kind;
    return 0;
}
static void push_int(int **a, int *n, int *cap, int v) {
    if (*n == *cap) {
        *cap = *cap ? *cap * 2 : 4;
        *a = realloc(*a, *cap * sizeof(int));
    }
    (*a)[(*n)++] = v;
}
#ifdef GERA_PROF
extern void (*eagl_prof_mark)(const char *label);
#define SPM_EARLY(l) (eagl_prof_mark ? eagl_prof_mark(l) : (void)0)
#else
#define SPM_EARLY(l) ((void)0)
#endif
#ifdef GERA_PROF
/* (profile builds) per window: GEAR conditions evaluated, the name lookups (find_squad / find_enc / the
 * player-volume scan), the GEAR name CRCs computed, the entities those lookups scanned, the script's entity count */
uint64_t eagl_script_pfc[6];
#define SPC(i, v) (eagl_script_pfc[i] += (v))
#else
#define SPC(i, v) ((void)0)
#endif
static int find_squad(const EaglScript *s, uint32_t c) {
    SPC(1, 1);
    SPC(3, (uint64_t)el_num(s, EL_SQUAD));
    EL_EACH(s, EL_SQUAD, i) if (s->e[i].type == E_SQUAD && c && s->e[i].name_crc == c) return i;
    return -1;
}
static int find_enc(const EaglScript *s, uint32_t c) {
    SPC(1, 1);
    SPC(3, (uint64_t)el_num(s, EL_ENC));
    EL_EACH(s, EL_ENC, i) if (s->e[i].type == E_ENC && c && s->e[i].name_crc == c) return i;
    return -1;
}

/* ---------------------------------------------------------------- squads */
static void squad_ai(Ent *q) {
    if (q->ai) return;
    q->ai = 1;
    q->ai_life = q->max_life;
    q->ai_conc = q->max_conc;
    q->ai_spawned = 0;
    q->nalive = 0;
}
static int squad_alive(const Ent *q) {
    return q->ai ? q->nalive : 0;
} /* (no damage yet) */
/* CConditionTestSquadHealth's value (compared with HealthPercentage): with no members
 * (+0x4a) 100; else over the squad's member list (+0xc -> +0x3200: the original counts, indexes) the AIs'
 * health and maximum summed as floats, and with a maximum above 0 the health / maximum x 100 (x87:
 * divided, x 100.0, returned unrounded and stored as a float), else 100 */
static float squad_health(EaglScript *s, const Ent *q) {
    if (!q->has_members) return 100.0f;
    float hp = 0.0f, mx = 0.0f;
    for (int k = 0; q->ai && k < q->nalive; k++) {
        const Ent *m = &s->e[q->alive[k]];
        float h = 0.0f, x = 0.0f;
        if (!s->hp_hook || !s->hp_hook(s->hp_ctx, m->npc ? (const void *)m->o : NULL, m->npc ? -1 : m->obj, &h, &x))
            continue;
        hp += h;
        mx += x;
    }
    if (!(mx > 0.0f)) return 100.0f;
    return (float)((double)hp / (double)mx * 100.0);
}
/* CConditionTestNumInSquad's value: the members alive, not the list's size (which the encounter
 * health, CDataSourceNumGuysInSquad and CPlaySoundFromSquadAction count). A member stays in the list until its
 * MSGID_IDied, which for a soldier comes at its MarkForDestroy, seconds after its death: counted by
 * its AI instead, a soldier while it lives (health +0xd60 above 0, not the player's meat shield), a
 * composite while its vehicle AI's +0xe74 is above 0. No hooks (the script's host checks): every member counts */
static int squad_living(EaglScript *s, const Ent *q) {
    if (!q->ai) return 0;
    if (!s->live_hook && !s->hp_hook) return q->nalive;
    int n = 0;
    for (int k = 0; k < q->nalive; k++) {
        const Ent *m = &s->e[q->alive[k]];
        const void *npc = m->npc ? (const void *)m->o : NULL;
        int obj = m->npc ? -1 : m->obj;
        float h = 0.0f, x = 0.0f;
        if (s->live_hook ? s->live_hook(s->hp_ctx, npc, obj) : (s->hp_hook(s->hp_ctx, npc, obj, &h, &x) && 0.0f < h))
            n++;
    }
    return n;
}
static int squad_total(const Ent *q) {
    if (!q->ai) return 0;
    return q->ai_conc == -1 ? q->ai_spawned : q->ai_conc;
}

/* ---------------------------------------------------------------- StartByEncounter spawner */
static void set_alive(EaglScript *s, int obj, int a) {
    eagl_objects_set_alive(s->w, obj, a);
}
static int sbe_create(EaglScript *s, Ent *e, int self) {
    if (e->binding == B_NPC) {
        if (s->npc_count >= s->lv.npc_max) {
            script_log(s, "%s not created: %d soldiers exist", e->o->name, s->npc_count);
            return 0;
        }
        s->npc_count++;
        e->npc = 1;
        int q = find_squad(s, e->squad_crc), team = -1;
        if (q >= 0) {
            Ent *sq = &s->e[q];
            squad_ai(sq);
            push_int(&sq->alive, &sq->nalive, &sq->capalive, self);
            sq->has_members = 1;
            if (sq->senc >= 0) team = s->e[sq->senc].team;
        }
        script_log(s, "%s created at (%.3f, %.3f, %.3f), team %d (%d soldiers)", e->o->name, e->spawn_pos[0],
                   e->spawn_pos[1], e->spawn_pos[2], team, s->npc_count);
        return 1;
    }
    if (e->binding == B_SCO) { /* a 1.0 v-blank timer, then 0x92 */
        if (s->nsco < 64) {
            s->sco[s->nsco] = self;
            s->sco_left[s->nsco++] = 1.0f;
        }
        return 1;
    }
    return 0;
}
/* an encounter's composite (Enc_080_Onatopspry on 1_56, the Ospreys of 1_31 / 1_32 / 1_90, 1_40's helicopter) and its
 * SuicideMessage: the original registers it on the composite itself, whatever made it, and its handler is the suicide
 * telegram 0x50 to the creator, then the object and its components deleted. The creator, the
 * StartByEncounter spawner, takes no 0x50 (its map, from table, holds 0x4e and 0x92 only), so it
 * stays as it is. The deleted vehicle AI is no squad member any more (GERA: out of the squad's list, as at its
 * MSGID_IDied); its perception agent goes with the object (eagl_vehai.c) */
static void sbe_sco_suicide(EaglScript *s, Ent *e, int self) {
    if (e->obj < 0 || !eagl_objects_alive(s->w, e->obj)) return;
    eagl_objects_set_alive(s->w, e->obj, 0);
    gdc_detach(s, e->obj);
    int q = find_squad(s, e->squad_crc);
    if (q >= 0 && s->e[q].ai) {
        Ent *sq = &s->e[q];
        for (int k = 0; k < sq->nalive; k++)
            if (sq->alive[k] == self) {
                memmove(sq->alive + k, sq->alive + k + 1, (--sq->nalive - k) * sizeof(int));
                break;
            }
    }
    script_log(s, "%s destroyed (SuicideMessage); its spawner takes no 0x50", e->o->name);
}
static void sbe_remove(EaglScript *s, Ent *e, int self, const char *why) { /* 0x239 to the object */
    /* its gag goes with it */
    if (e->gdir >= 0) {
        Dir *d = &s->dir[e->gdir];
        d->has_gag = 0;
        d->gag = 0;
        d->idx = -1;
        d->wait = 0;
    }
    if (e->npc) {
        e->npc = 0;
        s->npc_count--;
        int q = find_squad(s, e->squad_crc);
        if (q >= 0 && s->e[q].ai) {
            Ent *sq = &s->e[q];
            for (int i = 0; i < sq->nalive; i++)
                if (sq->alive[i] == self) {
                    memmove(sq->alive + i, sq->alive + i + 1, (--sq->nalive - i) * sizeof(int));
                    break;
                }
        }
        script_log(s, "%s removed (%s, %d soldiers)", e->o->name, why, s->npc_count);
    } else if (e->binding == B_SCO) {
        int k = 0;
        for (int i = 0; i < s->nsco; i++)
            if (s->sco[i] != self) {
                s->sco[k] = s->sco[i];
                s->sco_left[k++] = s->sco_left[i];
            }
        s->nsco = k;
        if (e->obj >= 0 && eagl_objects_alive(s->w, e->obj)) {
            set_alive(s, e->obj, 0);
            gdc_detach(s, e->obj);
            script_log(s, "%s removed (%s)", e->o->name, why);
        }
    }
}
static void sbe_alive(EaglScript *s, Ent *e, int self) { /* AliveState entry */
    e->bstate = 1;
    if (!sbe_create(s, e, self)) e->bstate = 0;
}
enum { SM_SPAWN, SM_KILL, SM_FREEZE, SM_RESET };
static void sbe_msg(EaglScript *s, int self, int m) {
    Ent *e = &s->e[self];
    if (e->bstate == 0) {
        if (m == SM_SPAWN) {
            memcpy(e->spawn_pos, e->o->pos, sizeof(e->spawn_pos));
            sbe_alive(s, e, self);
        }
    } else if (e->bstate == 1) {
        if (m == SM_KILL) {
            sbe_remove(s, e, self, "Kill");
            e->bstate = 2;
        }
        else if (m == SM_FREEZE) {
            sbe_remove(s, e, self, "Freeze");
            e->bstate = 0;
        }
    } else if (m == SM_RESET)
        sbe_alive(s, e, self); /* DeadState */
}
static void squad_msg(EaglScript *s, Ent *q, int m) {
    for (int i = 0; i < q->nmem; i++) sbe_msg(s, q->mem[i], m);
}
static void squad_kill(EaglScript *s, Ent *q) {
    for (int i = 0; i < q->nmem; i++) sbe_msg(s, q->mem[i], SM_KILL);
    if (q->ai && !q->nalive) q->ai = 0;
}
static int cmp_crc_s; /* (qsort context-free sort helpers) */
static const EaglScript *g_sort_s;
static int cmp_by_crc(const void *a, const void *b) {
    uint32_t x = g_sort_s->e[*(const int *)a].name_crc, y = g_sort_s->e[*(const int *)b].name_crc;
    return x < y ? -1 : x > y ? 1 : *(const int *)a - *(const int *)b; /* stable */
}
static int *sorted_by_crc(EaglScript *s, int type, int *n) {
    int *v = malloc((s->n + 1) * sizeof(int)), k = 0;
    int l = type == E_SQUAD ? EL_SQUAD : EL_ENC; /* (its two callers') */
    if (type == E_SQUAD || type == E_ENC) {
        EL_EACH(s, l, i) if (s->e[i].type == type) v[k++] = i;
    } else
        for (int i = 0; i < s->n; i++)
            if (s->e[i].type == type) v[k++] = i;
    g_sort_s = s;
    qsort(v, k, sizeof(int), cmp_by_crc);
    (void)cmp_crc_s;
    *n = k;
    return v;
}
static void squads_update(EaglScript *s) { /* squads in name-CRC order */
    int n, *v = sorted_by_crc(s, E_SQUAD, &n);
    for (int k = 0; k < n; k++) {
        Ent *q = &s->e[v[k]];
        if (!q->spawn_req) continue;
        squad_ai(q);
        script_log(s, "squad %s spawns", q->ename);
        for (int i = 0; i < q->nmem; i++) {
            if (q->ai_life != -1 && q->ai_conc <= q->ai_spawned) break;
            sbe_msg(s, q->mem[i], SM_SPAWN);
            q->ai_spawned++;
        }
        q->spawn_req = 0;
    }
    free(v);
}

/* ---------------------------------------------------------------- GEARS runtime */
static void enc_start(EaglScript *s, int k);
static void enc_kill(EaglScript *s, int k, int force);
static const char *basename_of(const char *p) {
    const char *b = p;
    for (const char *c = p; *c; c++)
        if (*c == '\\' || *c == '/') b = c + 1;
    return b;
}
static GearBox *gear_get(EaglScript *s, const char *path) { /* shared per path */
    for (int i = 0; i < s->ngbc; i++)
        if (!strcmp(s->gbc[i].path, path)) return s->gbc[i].gb;
    const char *fn = basename_of(path);
    GearBox *g = NULL;
    for (int i = 0; i < s->lv.nfiles; i++)
        if (!strcasecmp(s->lv.files[i].name, fn)) {
            g = eagl_gear_load(s->lv.files[i].data, s->lv.files[i].size, fn);
            break;
        }
    if (s->ngbc < 64) s->gbc[s->ngbc++] = (GbCache){ path, g };
    return g;
}
static void listen(EaglScript *s, Ent *e, const GearBox *g, int node, int ob, int cls) {
    if (ob < 0) return;
    GearObj *o = &g->o[ob];
    if (o->cls == cls) {
        handler_set(e, o->msgid, H_GEAR);
        int dup = 0;
        for (int i = 0; i < e->nlis; i++)
            if (e->lis[i].msgid == o->msgid && e->lis[i].cond == ob) dup = 1;
        if (!dup) {
            if (e->nlis == e->caplis) {
                e->caplis = e->caplis ? e->caplis * 2 : 8;
                e->lis = realloc(e->lis, e->caplis * sizeof(Listener));
            }
            e->lis[e->nlis++] = (Listener){ o->msgid, node, ob };
        }
    }
    if (o->cls >= GC_AND && o->cls <= GC_NAND)
        for (int i = 0; i < o->nref; i++) listen(s, e, g, node, o->ref[i], cls);
}
static void gear_load(EaglScript *s, int k) {
    Ent *e = &s->e[k];
    if (e->gb || !e->gbpath || !e->gbpath[0]) return;
    GearBox *g = gear_get(s, e->gbpath);
    if (!g) {
        script_log(s, "%s: GEARBox %s not found", e->ename, e->gbpath);
        return;
    }
    e->gb = g;
    free(e->rbits);
    e->rbits = malloc(g->nnode + 1);
    memset(e->rbits, 1, g->nnode + 1);
    e->nlis = 0;
    script_log(s, "%s runs GEAR %s (%d rules)", e->ename, g->file, g->nnode);
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < g->ngroup; i++)
            listen(s, e, g, g->group[i].first, g->group[i].pred, pass ? GC_ONUSERMSG : GC_ONMSG);
}
static void gabort(Ent *e) {
    e->gb->flags |= 8;
}
static int compare_int(int op, int32_t a, int32_t b) {
    switch (op) {
        case 0: return a == b;
        case 1: return a != b;
        case 2: return a < b;
        case 3: return a <= b;
        case 4: return a > b;
        case 5: return a >= b;
    }
    return 0;
}
static int compare_float(int op, float a, float b) {
    switch (op) {
        case 0: return a == b;
        case 1: return a != b;
        case 2: return a < b;
        case 3: return a <= b;
        case 4: return a > b;
        case 5: return a >= b;
    }
    return 0;
}
/* argument expressions: a literal, or a data source applied to the following chunks */
typedef struct {
    int type;
    int32_t i;
    float f;
    const char *s;
    char buf[64];
} GVal;
static Var *var_find(Ent *e, const char *name) {
    for (int i = 0; i < e->nvar; i++)
        if (!strcmp(e->var[i].name, name)) return &e->var[i];
    return NULL;
}
static void gear_value(EaglScript *s, Ent *e, const GearChunk *c, int n, GVal *v) {
    memset(v, 0, sizeof(*v));
    v->s = "";
    v->type = GT_INT;
    if (n <= 0) return;
    if (c[0].lit) {
        v->type = c[0].type;
        v->i = c[0].i;
        v->f = c[0].f;
        v->s = c[0].s;
        return;
    }
    const char *ds = c[0].s;
    if (!strcmp(ds, "CDataSourceGameVarInt") || !strcmp(ds, "CDataSourceGameVarString")) {
        GVal nm;
        gear_value(s, e, c + 1, n - 1, &nm);
        int want = !strcmp(ds, "CDataSourceGameVarInt") ? 0 : 1;
        Var *x = var_find(e, nm.s);
        if (x && x->type == want) {
            if (want == 0) {
                v->type = GT_INT;
                v->i = x->i;
                v->f = (float)x->i;
            } else {
                v->type = GT_STRING;
                snprintf(v->buf, sizeof(v->buf), "%s", x->s);
                v->s = v->buf;
            }
            return;
        }
        script_log(s, "%s GEAR: no variable %s", e->ename, nm.s);
        gabort(e);
        if (want == 0) {
            v->type = GT_INT;
            v->i = -1;
            v->f = -1;
        } else
            v->type = GT_STRING;
        return;
    }
    if (!strcmp(ds, "CDataSourceNumGuysInSquad")) {
        GVal nm;
        gear_value(s, e, c + 1, n - 1, &nm);
        int q = find_squad(s, eagl_gear_crc(nm.s));
        if (q < 0) {
            gabort(e);
            return;
        }
        v->i = squad_alive(&s->e[q]);
        v->f = (float)v->i;
        return;
    }
    script_log(s, "%s GEAR: data source %s not supported", e->ename, ds);
    gabort(e);
}
static void gear_arg(EaglScript *s, Ent *e, const GearObj *o, int p, GVal *v) {
    gear_value(s, e, o->arg[p].c, o->arg[p].n, v);
}
static int gear_arg_literal(const GearObj *o, int p) {
    return o->arg[p].n == 1 && o->arg[p].c[0].lit;
}
static int timer_find(EaglScript *s, uint32_t c) {
    for (int i = 0; i < s->nact; i++)
        if (s->tm[s->act[i]].crc == c) return s->act[i];
    return -1;
}
static int gear_cond(EaglScript *s, int k, int ob) {
    SPC(0, 1);
    Ent *e = &s->e[k];
    const GearBox *g = e->gb;
    if (ob < 0) return 0;
    GearObj *o = &g->o[ob];
    GVal a, b;
    switch (o->cls) {
        case GC_AND:
        case GC_OR:
        case GC_NOT:
        case GC_NOR:
        case GC_NAND: {
            if (!o->nref) {
                script_log(s, "%s GEAR: '%s' has no operands", e->ename, o->name);
                return 0;
            }
            for (int i = 0; i < o->nref; i++) {
                int r = gear_cond(s, k, o->ref[i]);
                if (o->cls == GC_AND && !r) return 0;
                if (o->cls == GC_OR && r) return 1;
                if ((o->cls == GC_NOT || o->cls == GC_NOR) && r) return 0;
                if (o->cls == GC_NAND && !r) return 1;
            }
            return o->cls == GC_AND || o->cls == GC_NOT || o->cls == GC_NOR;
        }
        case GC_ALWAYS: return 1;
        case GC_ONINIT: return (g->flags & 1) != 0;
        case GC_ONDESTROY: return (g->flags & 4) != 0;
        case GC_ONMSG:
        case GC_ONUSERMSG: {
            int v = o->latch;
            o->latch = 0;
            return v;
        }
        case GC_CMPINT:
            gear_arg(s, e, o, GP_ARG0, &a);
            gear_arg(s, e, o, GP_ARG1, &b);
            return compare_int(o->op, a.i, b.i);
        case GC_NUMINSQUAD:
        case GC_SQUADHEALTH:
        case GC_SQUADSHIELDS: {
            gear_arg(s, e, o, GP_SQUAD, &a);
            int q = find_squad(s, eagl_gear_crc(a.s));
            if (q < 0) {
                script_log(s, "%s GEAR: no squad %s", e->ename, a.s);
                if (gear_arg_literal(o, GP_SQUAD)) {
                    gabort(e);
                    return 0;
                }
                return 1;
            }
            Ent *sq = &s->e[q];
            if (!sq->has_members) gabort(e);
            if (o->cls == GC_NUMINSQUAD) {
                gear_arg(s, e, o, GP_NUMGUYS, &b);
                return compare_int(o->op, squad_living(s, sq), b.i);
            }
            gear_arg(s, e, o, o->cls == GC_SQUADHEALTH ? GP_HEALTH : GP_SHIELD, &b);
            /* (shields: not ported) */
            return compare_float(o->op, o->cls == GC_SQUADHEALTH ? squad_health(s, sq) : 100.0f, b.f);
        }
        case GC_ENCHEALTH: {
            gear_arg(s, e, o, GP_ENC, &a);
            int j = find_enc(s, eagl_gear_crc(a.s));
            if (j < 0) {
                if (gear_arg_literal(o, GP_ENC)) {
                    gabort(e);
                    return 0;
                }
                return 1;
            }
            Ent *x = &s->e[j];
            if (!(x->eflags & 2) || (x->eflags & 4)) {
                gabort(e);
                return 0;
            }
            int alive = 0, tot = 0, any = 0;
            for (int i = 0; i < x->nsq; i++) {
                Ent *sq = &s->e[x->sq[i]];
                if (!sq->has_members) continue;
                if (squad_total(sq)) any = 1;
                alive += squad_alive(sq);
                tot += squad_total(sq);
            }
            if (!any) gabort(e);
            float h = tot ? (float)((double)alive / tot * 100.0) : 100.0f;
            gear_arg(s, e, o, GP_PERCENT, &b);
            return compare_float(o->op, h, b.f);
        }
        case GC_TIMERSTATE: {
            gear_arg(s, e, o, GP_TIMER, &a);
            int t = timer_find(s, eagl_gear_crc(a.s));
            float left = 0.0f;
            if (t < 0)
                gabort(e);
            else
                left = s->tm[t].left;
            gear_arg(s, e, o, GP_TESTTIME, &b);
            return compare_float(o->op, left, b.f);
        }
        case GC_PLAYERINVOL: {
            gear_arg(s, e, o, GP_TRIGGER, &a);
            uint32_t c = eagl_gear_crc(a.s);
            int t = -1;
            SPC(1, 1);
            SPC(3, (uint64_t)s->n);
            for (int i = 0; i < s->n; i++)
                if (s->e[i].type == E_PLT && s->e[i].name_crc == c) {
                    t = i;
                    break;
                }
            if (t < 0) {
                script_log(s, "%s GEAR: no trigger %s", e->ename, a.s);
                return 0;
            }
            gear_arg(s, e, o, GP_PLAYER, &b);
            if (b.i < 0 || b.i > 3) return 0;
            return *s->e[t].insp != o->negate;
        }
    }
    script_log(s, "%s GEAR: condition %s not supported", e->ename, o->clsname);
    return 0;
}
static void gear_action(EaglScript *s, int k, int ob);
static void gear_fire(EaglScript *s, int k, int node) {
    Ent *e = &s->e[k];
    GearBox *g = e->gb;
    const GearNode *nd = &g->node[node];
    const GearObj *r = &g->o[nd->res];
    script_log(s, "%s GEAR: '%s' -> '%s'", e->ename, nd->pname, r->name);
    for (int i = 0; i < r->nact; i++) {
        if (r->act[i] >= 0) gear_action(s, k, r->act[i]);
        if (!e->gb) return;
    }
    if (r->dof) (r->dofe ? e->rbits : g->bits)[nd->idx] = 0;
}
static void gear_try(EaglScript *s, int k, int node) {
    Ent *e = &s->e[k];
    e->gb->flags &= ~8;
    if (gear_cond(s, k, e->gb->node[node].pred) && !(e->gb->flags & 8)) gear_fire(s, k, node);
}
static void gear_eval(EaglScript *s, int k, int flag) {
    Ent *e = &s->e[k];
    GearBox *g = e->gb;
    g->flags |= flag;
    for (int i = 0; i < g->ngroup && e->gb; i++) {
        int h = g->node[g->group[i].first].idx;
        if (!g->bits[h] || !e->rbits[h]) continue;
        for (int j = 0; j < g->group[i].n && e->gb; j++) gear_try(s, k, g->group[i].first + j);
    }
    g->flags &= ~flag;
}
static void gear_message(EaglScript *s, int k, uint32_t mid) {
    Ent *e = &s->e[k];
    if (!e->gb) return;
    int n = e->nlis;
    Listener *l = malloc((n + 1) * sizeof(Listener));
    memcpy(l, e->lis, n * sizeof(Listener));
    for (int i = 0; i < n && e->gb; i++) {
        if (l[i].msgid != mid) continue;
        e->gb->o[l[i].cond].latch = 1;
        int idx = e->gb->node[l[i].node].idx;
        if (e->gb->bits[idx] && e->rbits[idx]) gear_try(s, k, l[i].node);
    }
    free(l);
}
/* the game's random generator: its state is the .data's initial value at the process
 * start and is never seeded or reset (only touches it), so it runs on across the level restarts and the level
 * switches: process-wide here too (not the level script's) */
static uint32_t g_rng[6] = { 0xf22d0e56u, 0x883126e9u, 0xc624dd2fu, 0x0702c49cu, 0x9e353f7du, 0x6fdf3b64u };
static uint32_t script_random(EaglScript *s) {
    (void)s;
    uint32_t *r = g_rng, A = r[0], B = r[1], C = r[2], D = r[3], E = r[4], F = r[5];
    uint32_t u1 = E + F, c = (u1 < F || u1 < E) ? 1 : 0;
    uint32_t u2 = u1 + c + D;
    c = u2 < D;
    uint32_t u3 = u2 + c + C;
    c = u3 < C;
    uint32_t u4 = u3 + c + B;
    c = u4 < B;
    A = A + u4 + c;
    F = F + 1;
    E = u1;
    D = u2;
    C = u3;
    B = u4;
    if (F == 0 && ++E == 0 && ++D == 0 && ++C == 0 && ++B == 0) A++;
    r[0] = A;
    r[1] = B;
    r[2] = C;
    r[3] = D;
    r[4] = E;
    r[5] = F;
    return A;
}
static Var *var_set(Ent *e, const char *name, int type) {
    Var *x = var_find(e, name);
    if (!x) {
        if (e->nvar == e->capvar) {
            e->capvar = e->capvar ? e->capvar * 2 : 8;
            e->var = realloc(e->var, e->capvar * sizeof(Var));
        }
        x = &e->var[e->nvar++];
        memset(x, 0, sizeof(*x));
        snprintf(x->name, sizeof(x->name), "%s", name);
    }
    x->type = type;
    return x;
}
static void gear_action(EaglScript *s, int k, int ob) {
    Ent *e = &s->e[k];
    GearBox *g = e->gb;
    const GearObj *o = &g->o[ob];
    GVal a, b, c, d;
    switch (o->cls) {
        case GC_SPAWNSQUAD: {
            gear_arg(s, e, o, GP_SQUAD, &a);
            int q = find_squad(s, eagl_gear_crc(a.s));
            if (q < 0) {
                script_log(s, "%s GEAR: no squad %s", e->ename, a.s);
                return;
            }
            script_log(s, "%s GEAR: spawn %s", e->ename, a.s);
            s->e[q].spawn_req = 1;
            return;
        }
        case GC_CREATEENC:
        case GC_DESTROYENC: {
            gear_arg(s, e, o, GP_ENC, &a);
            int j = find_enc(s, eagl_gear_crc(a.s));
            if (j < 0) {
                script_log(s, "%s GEAR: no encounter %s", e->ename, a.s);
                return;
            }
            if (o->cls == GC_CREATEENC)
                enc_start(s, j);
            else
                enc_kill(s, j, 0);
            return;
        }
        case GC_SETINT:
        case GC_SETSTR: {
            gear_arg(s, e, o, GP_DEST, &d);
            gear_arg(s, e, o, GP_SOURCE, &a);
            char dn[64];
            snprintf(dn, sizeof(dn), "%s", d.s);
            Var *x = var_set(e, dn, o->cls == GC_SETINT ? 0 : 1);
            if (o->cls == GC_SETINT) {
                x->i = a.i;
                script_log(s, "%s GEAR: %s = %d", e->ename, dn, (int)a.i);
            } else {
                snprintf(x->s, sizeof(x->s), "%s", a.s);
                script_log(s, "%s GEAR: %s = %s", e->ename, dn, x->s);
            }
            return;
        }
        case GC_INTMATH: {
            gear_arg(s, e, o, GP_DEST, &d);
            gear_arg(s, e, o, GP_OPERATOR, &c);
            gear_arg(s, e, o, GP_ARG0, &a);
            gear_arg(s, e, o, GP_ARG1, &b);
            int32_t v = 0;
            switch (c.i) {
                case 0: v = (int32_t)((uint32_t)b.i + (uint32_t)a.i); break;
                case 1: v = (int32_t)((uint32_t)a.i - (uint32_t)b.i); break;
                case 2: v = (int32_t)((uint32_t)b.i * (uint32_t)a.i); break;
                case 3: v = b.i == 0 ? 0 : a.i / b.i; break;
            }
            char dn[64];
            snprintf(dn, sizeof(dn), "%s", d.s);
            var_set(e, dn, 0)->i = v;
            script_log(s, "%s GEAR: %s = %d", e->ename, dn, (int)v);
            return;
        }
        case GC_RANDINT: {
            gear_arg(s, e, o, GP_DEST, &d);
            gear_arg(s, e, o, GP_MAX, &b);
            gear_arg(s, e, o, GP_MIN, &a);
            int64_t r = script_random(s) & 0x7FFFFFFF;
            int32_t v = (int32_t)(a.i + ((r * ((int64_t)b.i - a.i + 1)) >> 31));
            char dn[64];
            snprintf(dn, sizeof(dn), "%s", d.s);
            var_set(e, dn, 0)->i = v;
            script_log(s, "%s GEAR: %s = %d (random %d..%d)", e->ename, dn, (int)v, (int)a.i, (int)b.i);
            return;
        }
        case GC_ENABLERULE: {
            GearBox *gb = g;
            if (o->arg[GP_GBNAME].n) {
                gear_arg(s, e, o, GP_GBNAME, &a);
                if (strcmp(a.s, "<not set>")) {
                    gb = NULL;
                    for (int i = 0; i < s->ngbc; i++)
                        if (s->gbc[i].gb && !strcmp(s->gbc[i].gb->name, a.s)) {
                            gb = s->gbc[i].gb;
                            break;
                        }
                    if (!gb) {
                        script_log(s, "%s GEAR: no GearBox %s", e->ename, a.s);
                        return;
                    }
                }
            }
            gear_arg(s, e, o, GP_RULE, &a);
            gear_arg(s, e, o, GP_ENABLE, &b);
            gear_arg(s, e, o, GP_EXEC, &c);
            int grp = -1;
            for (int i = 0; i < gb->ngroup; i++)
                if (!strcmp(gb->group[i].name, a.s)) {
                    grp = i;
                    break;
                }
            if (grp < 0) {
                script_log(s, "%s GEAR: no rule %s", e->ename, a.s);
                return;
            }
            uint8_t *bits = c.i ? e->rbits : gb->bits;
            bits[gb->node[gb->group[grp].first].idx] = b.i != 0;
            script_log(s, "%s GEAR: rule '%s' %s", e->ename, a.s, b.i ? "enabled" : "disabled");
            return;
        }
        case GC_CREATETIMER: {
            gear_arg(s, e, o, GP_MSGPOST, &c);
            gear_arg(s, e, o, GP_TIMER, &a);
            gear_arg(s, e, o, GP_TIMEOUT, &b);
            if (!s->nfr) {
                script_log(s, "%s GEAR: no free timer", e->ename);
                return;
            }
            int t = s->fr[0];
            memmove(s->fr, s->fr + 1, (--s->nfr) * sizeof(int));
            GTimer *x = &s->tm[t];
            x->used = 1;
            snprintf(x->name, sizeof(x->name), "%s", a.s);
            x->crc = eagl_gear_crc(a.s);
            x->left = b.f;
            x->msg = c.i;
            s->act[s->nact++] = t;
            script_log(s, "%s GEAR: timer %s %.1f", e->ename, x->name, x->left);
            return;
        }
        case GC_RESETTIMER: {
            gear_arg(s, e, o, GP_TIMER, &a);
            int t = timer_find(s, eagl_gear_crc(a.s));
            if (t < 0) {
                script_log(s, "%s GEAR: no timer", e->ename);
                return;
            }
            gear_arg(s, e, o, GP_TIMEOUT, &b);
            s->tm[t].left = b.f;
            return;
        }
        case GC_SENDUSER:
            gear_arg(s, e, o, GP_MSGID, &a);
            broadcast(s, M_USER, eagl_gear_crc(a.s), k, 0);
            return;
        case GC_SENDMSG:
            gear_arg(s, e, o, GP_MSGGROUP, &b);
            gear_arg(s, e, o, GP_MSGID, &a);
            broadcast(s, M_GROUP, (uint32_t)a.i, -1, 0);
            return;
        case GC_DEBUG:
            gear_arg(s, e, o, GP_TEXT, &a);
            script_log(s, "%s GEAR debug: %s", e->ename, a.s);
            return;
        case GC_ATTACKTAKE:
        case GC_REPLACENG: {
            gear_arg(s, e, o, GP_SQUAD, &a);
            int q = find_squad(s, eagl_gear_crc(a.s));
            if (q < 0 || !s->e[q].sai) {
                script_log(s, "%s GEAR: Could not find squad, CRC=0x%08x", e->ename, (unsigned)eagl_gear_crc(a.s));
                return;
            }
            uint32_t g[10], ns = eagl_gear_crc("<not set>");
            int n = 0;
            char names[200];
            int nk = 0;
            names[0] = 0;
            for (int k = 0; k < 10; k++) {
                if (!o->arg[GP_NG0 + k].n) continue;
                gear_arg(s, e, o, GP_NG0 + k, &c);
                uint32_t h = eagl_gear_crc(c.s);
                if (h == ns) continue;
                g[n++] = h;
                if (nk < (int)sizeof(names) - 40) nk += snprintf(names + nk, sizeof(names) - nk, " %s", c.s);
            }
            if (o->cls == GC_REPLACENG) {
                eagl_squad_set_groups(s->e[q].sai, g, n);
                script_log(s, "%s GEAR: %s node groups%s", e->ename, a.s, names);
                return;
            }
            gear_arg(s, e, o, GP_ISADV, &b);
            eagl_squad_attack_and_take(s->e[q].sai, g, n, (int)b.i);
            script_log(s, "%s GEAR: %s attacks and takes%s (advancing %d)", e->ename, a.s, names, (int)b.i);
            return;
        }
        case GC_ADDDELNG: /* only a message */
            script_log(s, "%s GEAR: Currently we cannot completely empty a squad's group list!", e->ename);
            return;
        case GC_PLAYSQ: { /* SoundName, then SquadName */
            gear_arg(s, e, o, GP_SOUND, &b);
            gear_arg(s, e, o, GP_SQUAD, &a);
            char sn[64];
            snprintf(sn, sizeof(sn), "%s", b.s);
            int q = find_squad(s, eagl_gear_crc(a.s));
            if (q < 0) {
                script_log(s, "%s GEAR: Failed to find squad '%s'", e->ename, a.s);
                return;
            }
            if (squad_alive(&s->e[q]) < 1) {
                script_log(s, "%s GEAR: Squad %s has no members from which to play a sound!", e->ename, a.s);
                return;
            }
            const Ent *m = &s->e[s->e[q].alive[0]]; /* the first member's character */
            script_log(s, "%s GEAR: %s plays %s", e->ename, m->o->name, sn);
            if (s->has_ng && s->ng.sound) s->ng.sound(s->ng.ctx, m->o, eagl_gear_crc(sn)); /* attached to it */
            return;
        }
    }
    script_log(s, "%s GEAR: %s '%s' (not simulated)", e->ename, o->clsname, o->name); /* AI movement, squad sounds */
}
static void timers_update(EaglScript *s, float vb) { /* then */
    int out[16], nout = 0, k = 0;
    for (int i = 0; i < s->nact; i++) {
        GTimer *t = &s->tm[s->act[i]];
        t->left -= vb;
        if (!(t->left > 0))
            out[nout++] = s->act[i];
        else
            s->act[k++] = s->act[i];
    }
    s->nact = k;
    for (int i = 0; i < nout; i++) {
        GTimer *t = &s->tm[out[i]];
        t->used = 0;
        s->fr[s->nfr++] = out[i];
        script_log(s, "timer %s expired", t->name);
        if (t->msg) broadcast(s, M_GROUP, (uint32_t)t->msg, -1, 0);
    }
    int exp[64], nexp = 0;
    k = 0;
    for (int i = 0; i < s->nsco; i++) {
        s->sco_left[i] -= vb;
        if (!(s->sco_left[i] > 0))
            exp[nexp++] = s->sco[i];
        else {
            s->sco[k] = s->sco[i];
            s->sco_left[k++] = s->sco_left[i];
        }
    }
    s->nsco = k;
    for (int i = 0; i < nexp; i++) {
        Ent *e = &s->e[exp[i]];
        /* the spawners' creation: the composite with its components (gdc_attach) */
        int was = e->obj >= 0 && eagl_objects_alive(s->w, e->obj);
        if (e->obj >= 0) set_alive(s, e->obj, 1);
        script_log(s, "%s created (StartByEncounter)", e->o->name);
        if (e->obj >= 0 && !was) gdc_attach(s, e->obj);
    }
}

/* ---------------------------------------------------------------- Encounter */
static void enc_start(EaglScript *s, int k) {
    Ent *e = &s->e[k];
    if (e->eflags & 2 || e->eflags & 4) return;
    e->eflags |= 10;
    script_log(s, "%s starts", e->ename);
    gear_load(s, k);
    if (e->aware) script_log(s, "%s: squads start aware of the player", e->ename);
    if (s->enc_hook) s->enc_hook(s->enc_ctx, k, e->team, e->aware); /* the target table's part */
    for (int i = 0; i < e->nsq; i++)
        if (e->sqmode[i] == 1) s->e[e->sq[i]].spawn_req = 1;
    if (!(e->eflags & 1) && e->gb) gear_eval(s, k, 1);       /* OnInit */
    e->eflags &= ~1;
}
static void enc_freeze(EaglScript *s, int k) {
    Ent *e = &s->e[k];
    if (e->eflags & 1 || e->eflags & 4) return;
    script_log(s, "%s freezes", e->ename);
    for (int i = 0; i < e->nsq; i++) squad_msg(s, &s->e[e->sq[i]], SM_FREEZE);
    e->eflags = (e->eflags & ~2) | 1;
}
static void enc_kill(EaglScript *s, int k, int force) {
    Ent *e = &s->e[k];
    if (!(force || ((e->eflags & 8) && !(e->eflags & 4)))) return;
    script_log(s, "%s ends", e->ename);
    for (int i = 0; i < e->nsq; i++) squad_kill(s, &s->e[e->sq[i]]);
    e->nh = 0;
    if (e->gb) {
        gear_eval(s, k, 4);
        e->gb = NULL;
    } /* OnDestroy */
    e->eflags = (e->eflags & ~2) | 4;
}
static void enc_reset(EaglScript *s, int k) {
    Ent *e = &s->e[k];
    if (e->eflags & 4) return;
    script_log(s, "%s resets", e->ename);
    for (int i = 0; i < e->nsq; i++) squad_msg(s, &s->e[e->sq[i]], SM_RESET);
    e->eflags = (e->eflags & ~1) | 2;
    sched_clear(e); /* the scheduler's maps emptied */
}
static void enc_msg(EaglScript *s, int k, uint32_t id) {
    int h = handler_get(&s->e[k], id);
    if (h == H_CREATE)
        enc_start(s, k);
    else if (h == H_DESTROY)
        enc_kill(s, k, 0);
    else if (h == H_GEAR)
        gear_message(s, k, id);
}
static void sched_timeout(EaglScript *s, int enc, float vb);
static void io_step(EaglScript *s, float vb);
/* encounters in name-CRC order */
static void ai_update(EaglScript *s, float vb) {
    int n, *v = sorted_by_crc(s, E_ENC, &n);
    for (int i = 0; i < n; i++) {
        Ent *e = &s->e[v[i]];
        SPM_EARLY("script: AI: GEAR rules"); /* (profiling: the AI update split) */
        if (e->gb && !(e->eflags & 1)) gear_eval(s, v[i], 0);
        eagl_percept_enc_refresh(v[i]); /* (the table at +0x60) */
        SPM_EARLY("script: AI: encounter schedulers");
        sched_timeout(s, v[i], vb); /* (the scheduler at +0x578) */
    }
    free(v);
    SPM_EARLY("script: AI: squad nodes: sort");
    v = sorted_by_crc(s, E_SQUAD, &n); /* every squad's update */
    SPM_EARLY("script: AI: squad nodes: the rest");
    for (int i = 0; i < n; i++)
        if (s->e[v[i]].sai) eagl_squad_update(s->e[v[i]].sai);
    free(v);
    SPM_EARLY("script: AI: interactive objects");
    io_step(s, vb); /* the interactive objects */
}

/* ---------------------------------------------------------------- EncounterTrigger */
static const char *const ACTION_NAME[] = { "start", "freeze", "end", "reset", "spawn squad" };
static void etrig_fire(EaglScript *s, int self) {
    Ent *e = &s->e[self];
    if (e->fired && e->oneshot) return;
    if (!e->enabled) return;
    e->fired = 1;
    int k = find_enc(s, e->enc_crc);
    char what[96];
    if (e->action >= 0 && e->action <= 4)
        snprintf(what, sizeof(what), "%s", ACTION_NAME[e->action]);
    else
        snprintf(what, sizeof(what), "action %d", e->action);
    if (e->action == 4) snprintf(what + strlen(what), sizeof(what) - strlen(what), " %s", e->squad_name);
    script_log(s, "%s fires: %s %s", e->o->name, what, k >= 0 ? s->e[k].ename : "(no encounter)");
    if (k < 0) return;
    if (e->action == 0)
        enc_start(s, k);
    else if (e->action == 1)
        enc_freeze(s, k);
    else if (e->action == 2)
        enc_kill(s, k, 0);
    else if (e->action == 3)
        enc_reset(s, k);
    else if (e->action == 4 && (s->e[k].eflags & 2)) {
        int q = find_squad(s, e->squad_crc);
        if (q >= 0) s->e[q].spawn_req = 1;
    }
}
static void etrig_tele(EaglScript *s, int self, int t) {
    Ent *e = &s->e[self];
    if (t == T_ENTER)
        *e->insp = 1;
    else if (t == T_EXIT)
        *e->insp = 0;
    if ((t == T_ENTER && e->cond == 0) || (t == T_EXIT && e->cond == 1) || (t == T_ACTIVATE && e->cond == 2))
        etrig_fire(s, self);
}
static void etrig_msg(EaglScript *s, int self, uint32_t id) {
    Ent *e = &s->e[self];
    int h = handler_get(e, id);
    if (h == H_ACTIVATE) {
        if (e->cond == 3) etrig_fire(s, self);
    }
    else if (h == H_ENABLE)
        e->enabled = 1;
    else if (h == H_DISABLE)
        e->enabled = 0;
}

/* ---------------------------------------------------------------- scripted gags
 * A gag = the Action_* instances sharing a GagName, keyed by ActionIndex (the last one wins).
 * A director runs one: Run executes the action at an index, Advance the next one;
 * no action at the index ends the gag. Directors: one per GagTrigger (owner: the trigger), one per
 * GagDirectorComponent on each object whose definition it binds to (owner: the component). */
enum { GT_NOTYET, GT_ALREADY, GT_DONE, GT_WAIT };
static const char *const GT_STATE[4] = { "NotYetTriggeredState", "AlreadyTriggeredState", "DoneState",
                                         "WaitForMessageState" };
static int gag_cmp(const void *a, const void *b) { /* (GagName, ActionIndex, .bpd order) */
    const GagAct *x = a, *y = b;
    if (x->gname != y->gname) return x->gname < y->gname ? -1 : 1;
    if (x->idx != y->idx) return x->idx < y->idx ? -1 : 1;
    return x->ent - y->ent;
}
static void gags_build(EaglScript *s) {
    int n = 0;
    for (int i = 0; i < s->n; i++) n += s->e[i].type == E_ACT;
    s->ga = calloc(n ? n : 1, sizeof(GagAct));
    for (int i = 0; i < s->n; i++)
        if (s->e[i].type == E_ACT) s->ga[s->nga++] = (GagAct){ s->e[i].gname, s->e[i].aidx, i };
    qsort(s->ga, s->nga, sizeof(GagAct), gag_cmp);
    int k = 0; /* operator[]: the last insertion of a (gag, index) stays */
    for (int i = 0; i < s->nga; i++) {
        if (i + 1 < s->nga && s->ga[i + 1].gname == s->ga[i].gname && s->ga[i + 1].idx == s->ga[i].idx) continue;
        s->ga[k++] = s->ga[i];
    }
    s->nga = k;
    for (int i = 0; i < s->nga; i++)
        if (!i || s->ga[i].gname != s->ga[i - 1].gname) s->ngags++;
}
static int gag_first(const EaglScript *s, uint32_t g) { /* the gag's first action in the table, or -1 */
    int lo = 0, hi = s->nga;
    while (lo < hi) {
        int m = (lo + hi) / 2;
        if (s->ga[m].gname < g)
            lo = m + 1;
        else
            hi = m;
    }
    return lo < s->nga && s->ga[lo].gname == g ? lo : -1;
}
static Ent *act_at(EaglScript *s, uint32_t g, int k) {
    int i = gag_first(s, g);
    if (i < 0) return NULL;
    for (; i < s->nga && s->ga[i].gname == g; i++)
        if (s->ga[i].idx == k) return &s->e[s->ga[i].ent];
    return NULL;
}
static int new_dir(EaglScript *s, int kind, int owner, int obj) {
    if (s->ndir == s->capdir) {
        s->capdir = s->capdir ? s->capdir * 2 : 32;
        s->dir = realloc(s->dir, s->capdir * sizeof(Dir));
    }
    s->dir[s->ndir] = (Dir){ 1, kind, owner, obj, 0, 0, -1, 0 };
    return s->ndir++;
}
static const char *d_name(const EaglScript *s, const Dir *d) {
    return s->e[d->owner].o->name;
}
static void d_end(EaglScript *s, int di);
static void d_advance(EaglScript *s, int di);
static void act_exec(EaglScript *s, int di, Ent *a);
static void act_exit(EaglScript *s, int di, const Ent *a) { /* the waits unregister (director +0x5c) */
    if (a->acls == A_WAITUSER || a->acls == A_WAITMSG || a->acls == A_HELPCARD) s->dir[di].wait = 0;
}
static void d_run(EaglScript *s, int di, uint32_t g, int k) {
    Dir *d = &s->dir[di];
    if (d->has_gag) {
        Ent *a = act_at(s, d->gag, d->idx);
        if (a) act_exit(s, di, a);
    }
    d->gag = g;
    d->has_gag = 1;
    d->idx = k;
    Ent *a = act_at(s, g, k);
    if (a)
        act_exec(s, di, a);
    else
        d_end(s, di);
}
static void d_goto(EaglScript *s, int di, const char *name) { /* index 0 */
    uint32_t g = eagl_crc32(name);
    if (gag_first(s, g) < 0) {
        script_log(s, "%s: no gag '%s'", d_name(s, &s->dir[di]), name);
        d_end(s, di);
        return;
    }
    d_run(s, di, g, 0);
}
static void d_start(EaglScript *s, int di, const char *name) {
    script_log(s, "Running gag %s ...", name);
    d_goto(s, di, name);
}
static void d_advance(EaglScript *s, int di) {
    Dir *d = &s->dir[di];
    if (!d->used || !d->has_gag) return;
    Ent *a = act_at(s, d->gag, d->idx);
    if (a) act_exit(s, di, a);
    d->idx++;
    a = act_at(s, d->gag, d->idx);
    if (!a)
        d_end(s, di);
    else
        act_exec(s, di, a);
}
static void gag_state(EaglScript *s, Ent *e, int st) {
    if (e->gstate != st) script_log(s, "%s -> %s", e->o->name, GT_STATE[st]);
    e->gstate = st;
}
static void d_end(EaglScript *s, int di) {
    Dir *d = &s->dir[di];
    char b[16];
    if (d->kind == 'N') { /* CIdleState */
        Ent *n = &s->e[d->owner];
        if (d->has_gag) {
            Ent *a = act_at(s, d->gag, d->idx);
            if (a) act_exit(s, di, a);
        }
        script_log(s, "%s gag '%s' ends (CIdleState)", n->o->name, d->has_gag ? crcname(s, d->gag, b) : "-");
        d->has_gag = 0;
        d->gag = 0;
        d->idx = -1;
        d->wait = 0;
        if (s->has_ng && s->ng.gag_end) s->ng.gag_end(s->ng.ctx, n->o);
        return;
    }
    if (d->kind == 'C') { /* nothing but a debug line */
        script_log(s, "%s gag '%s' ends", d_name(s, d), d->has_gag ? crcname(s, d->gag, b) : "-");
        return;
    }
    Ent *e = &s->e[d->owner];
    if (d->has_gag) {
        Ent *a = act_at(s, d->gag, d->idx);
        if (a) act_exit(s, di, a);
        script_log(s, "%s gag '%s' ends", e->o->name, crcname(s, d->gag, b));
    }
    d->has_gag = 0;
    d->gag = 0;
    d->idx = -1;
    e->running = 0;
    gag_state(s, e, e->oneshot ? GT_DONE : e->wfm || e->wfum ? GT_WAIT : GT_NOTYET);
}
/* index 0, 1, 2 ... up to the first gap */
static int label_index(EaglScript *s, uint32_t g, const char *label) {
    for (int k = 0;; k++) {
        Ent *a = act_at(s, g, k);
        if (!a) return -1;
        if (a->acls == A_LABEL && !strcmp(a->label, label)) return k;
    }
}
static void d_branch(EaglScript *s, int di, const char *gname, const char *label) {
    Dir *d = &s->dir[di];
    if (!gname[0]) {
        int k = label_index(s, d->gag, label);
        if (k < 0) {
            script_log(s, "%s: no label '%s'", d_name(s, d), label);
            return;
        }
        d->idx = k;
        d_advance(s, di);
    } else {
        uint32_t g = eagl_crc32(gname);
        int k = label_index(s, g, label);
        if (k < 0) {
            script_log(s, "%s: no label '%s' in gag '%s'", d_name(s, d), label, gname);
            return;
        }
        script_log(s, "Running gag %s ...", gname);
        d_run(s, di, g, k);
    }
}
static void gag_timer_add(EaglScript *s, float t, int di) {
    if (s->ngt == s->capgt) {
        s->capgt = s->capgt ? s->capgt * 2 : 16;
        s->gt = realloc(s->gt, s->capgt * sizeof(GagTimer));
    }
    s->gt[s->ngt++] = (GagTimer){ t, di, 0, 0 };
}
static const void *dir_npc(const EaglScript *s, int di);
static void gag_timers_update(EaglScript *s, float vb) { /* the Wait telegrams */
    GagTimer *out = malloc((s->ngt ? s->ngt : 1) * sizeof(GagTimer));
    int nout = 0, k = 0;
    for (int i = 0; i < s->ngt; i++) {
        s->gt[i].left -= vb;
        if (!(s->gt[i].left > 0))
            out[nout++] = s->gt[i];
        else
            s->gt[k++] = s->gt[i];
    }
    s->ngt = k;
    for (int i = 0; i < nout; i++) {
        int di = out[i].dir;
        if (out[i].wp) {
            /* Action_WaitForPlayer's timer: player 0's character position
             * against the director's character, squared (x87); Distance^2 (an
             * int) > d^2: the slot freed and the director advanced, else 30 more v-blanks */
            float np[3];
            double d2 = -1;
            const void *n = s->dir[di].used ? dir_npc(s, di) : NULL;
            if (n && s->has_player && s->ng.pos && s->ng.pos(s->ng.ctx, n, np))
                d2 = ((double)s->player[0] - np[0]) * ((double)s->player[0] - np[0]) +
                     ((double)s->player[1] - np[1]) * ((double)s->player[1] - np[1]) +
                     ((double)s->player[2] - np[2]) * ((double)s->player[2] - np[2]);
            if (d2 >= 0 && (double)((long long)out[i].dist * out[i].dist) > d2) { /* (imul: the int square) */
                script_log(s, "%s: the player within %d m (%.2f): next action", d_name(s, &s->dir[di]), out[i].dist,
                           sqrt(d2));
                d_advance(s, di);
            } else if (s->dir[di].used) {
                if (s->ngt == s->capgt) {
                    s->capgt = s->capgt ? s->capgt * 2 : 16;
                    s->gt = realloc(s->gt, s->capgt * sizeof(GagTimer));
                }
                s->gt[s->ngt++] = (GagTimer){ 30.0f, di, 1, out[i].dist };
            }
            continue;
        }
        if (s->dir[di].used) d_advance(s, di);
    }
    free(out);
}

static void cvis_set(EaglScript *s, int id, int vf);
static const char *const ACT_NAME[] = {
    "", "SendUserMessage", "Message", "Wait", "PlaySound", "PlayAnimation", "WaitForUserMessage", "WaitForMessage",
    "WaitForHelpCardButtonPress", "Label", "BranchOnVar", "SetBranchVariable", "GotoScriptedGag", "Return",
    "EndTheLevel", "Vanish", "RunToPoint", "RunToPointDirect", "WaitForPlayer",
    /* logged, then the next action (presentation, the player, an NPC's state). VibratController (factory,
     * execute: each player's controller rumble with ShakeType / intensity / duration, then the next
     * action) is stubbed that way on purpose: the Vita has no vibration motor */
    "CameraShake", "VibratController", "ScreenFlash", "SetInterruptibleFlag", "ChangeCollision", "SetGravity",
    "HideWeapon", "SetCanForceAim", "SetCanBePushed", "SetHeadTrackPlayer", "SetPlayerInvincibility",
    "SetPlayerAvatarVisible", "SetTutorialFlag", "SetPlayerControlType", "SetPlayerInvertFlag", "MotionBlur",
    "CameraFOV", "Letterbox", "Fade", "SetRagdoll", "GotoAIState", "AttachPlayer", "DetachPlayer", "SetLocationTarget",
    "StartMotionPlayback", "EnablePlayerWeapon", "DisablePlayerWeapon", "DisableCurrentPlayerWeapon",
    "CompartmentVisibility", "AttachToCompositeObject", NULL
};
static void act_init(EaglScript *s, Ent *e) {
    const BpdObject *o = e->o;
    const char *c = o->cls + 7;
    e->acls = A_OTHER;
    for (int k = 1; ACT_NAME[k]; k++)
        if (!strcmp(c, ACT_NAME[k])) e->acls = k;
    e->gname = eagl_crc32(field_str(s, o, "GagName"));
    e->aidx = field_int(s, o, "ActionIndex", 0);
    switch (e->acls) {
        case A_SENDUSER:
        case A_MESSAGE: e->msgs = flist(s, o, "Messages"); break;
        case A_WAIT: e->secs = field_float(s, o, "Seconds", 0); break;
        case A_SOUND:
            e->alias = (uint32_t)field_int(s, o, "alias", 0);
            e->await = field_int(s, o, "WaitForSoundEnd", 0) & 0xFF;
            break;
        case A_ANIM:
            e->anim = field_str(s, o, "anim");
            e->await = field_int(s, o, "WaitForAnimEnd", 0) & 0xFF;
            break;
        case A_WAITUSER:
            e->umsg = field_crc(s, o, "Message");
            e->no_reset = field_int(s, o, "DoesNotReset", 0) & 0xFF;
            e->received = 0;
            break;
        case A_LABEL: e->label = field_str(s, o, "LabelName"); break;
        case A_BRANCH:
            e->bvar = field_str(s, o, "VariableName");
            e->value = (field_int(s, o, "VariableDefaultsToTrue", 0) & 0xFF) != 0;
            e->gag_to = field_str(s, o, "GagScriptToBranchTo");
            e->label_to = field_str(s, o, "LabelToBranchTo");
            break;
        case A_SETBRANCH:
            e->gag_to = field_str(s, o, "GagScript");
            e->bvar = field_str(s, o, "VariableName");
            e->value = (field_int(s, o, "SetVariableToTrue", 0) & 0xFF) != 0;
            break;
        case A_GOTO: e->gag_to = field_str(s, o, "GagScript"); break;
        case A_ENDLEVEL: e->victory = field_int(s, o, "Victory", 0) & 0xFF; break;
        case A_HELPCARD: e->key = field_int(s, o, "PAUSE_HotKeys", 0); break;
        case A_RUNTO:
        case A_RUNTODIRECT: e->key = field_int(s, o, "NavPoint", 0); break;
        /* the action's +0x14 (field "Distance") */
        case A_WAITPLAYER: e->key = field_int(s, o, "Distance", 0); break;
    }
    /* +0x14 / +0x18 the ramps, +0x1c..+0x24 the colour */
    if (!strcmp(c, "ScreenFlash")) {
        e->ramp_in = field_float(s, o, "RampInDuration", 0);
        e->ramp_out = field_float(s, o, "RampOutDuration", 0);
        /* (the low bytes, A 0x80) */
        e->argb = 0x80000000u | (uint32_t)(field_int(s, o, "Color_Red", 0) & 0xFF) << 16 |
                  (uint32_t)(field_int(s, o, "Color_Green", 0) & 0xFF) << 8 |
                  (uint32_t)(field_int(s, o, "Color_Blue", 0) & 0xFF);
    }
    /* the presentation / character actions' one value (each factory's field at action +0x14) */
    static const struct {
        const char *cls, *field;
        int byte;
    } AF[] = { { "CameraShake", "ShakeType", 0 },
               { "HideWeapon", "Hide", 1 },
               { "SetGravity", "Gravity", 1 },
               { "ChangeCollision", "CollisionType", 0 },
               { "SetCanForceAim", "CanForceAim", 1 },
               { "SetHeadTrackPlayer", "EnableTracking", 1 },
               { "SetInterruptibleFlag", "InterruptibleFlag", 0 },
               { "SetPlayerAvatarVisible", "SetAvatarVisible", 1 },
               { "SetTutorialFlag", "SetTutorialFlag", 1 },
               { "SetPlayerControlType", "ControlTypeClassic", 1 },
               { "SetPlayerInvertFlag", "SetInverted", 1 },
               { "SetPlayerInvincibility", "IsPlayerInvincible", 1 } }; /* (+0x14, a byte) */
    for (size_t k = 0; k < sizeof(AF) / sizeof(AF[0]); k++)
        if (!strcmp(c, AF[k].cls)) {
            e->value = field_int(s, o, AF[k].field, 0);
            if (AF[k].byte) e->value &= 0xFF;
        }
}
/* the controller actions by index (CRC-32s of the names; copied to) */
static const char *const CTL_ACTION[20] = { "Shoot",    "Reload",        "Grenade",     "Action", "ActionL",
                                            "ActionR",  "ActivateScope", "ActivateEye", "Move",   "Strafe",
                                            "Turn",     "AimUpDown",     "Shield",      "MRI",    "Hack",
                                            "EyeThrow", "Crouch",        "Melee",       "Accept", "Cancel" };
/* a NavPoint by its ID (the map -> instance; 0 none) */
static const BpdObject *navpoint(const EaglScript *s, int id) {
    for (uint32_t i = 0; i < s->b->nobj; i++)
        if (!strcmp(s->b->obj[i].cls, "NavPoint") && field_int(s, &s->b->obj[i], "ID", -1) == id) return &s->b->obj[i];
    return NULL;
}
static const void *dir_npc(const EaglScript *s, int di) {
    return s->dir[di].kind == 'N' ? (const void *)s->e[s->dir[di].owner].o : NULL;
}
/* the actions with nothing to wait for that act on the director's character or on the player: their one call, then
 * the next action (each exec ends with director) */
static void act_simple(EaglScript *s, int di, const Ent *a) {
    const char *c = ACT_NAME[a->acls];
    const void *npc = dir_npc(s, di);
    static const struct {
        const char *cls;
        int what;
    } NF[] = { { "SetGravity", EAGL_GAG_GRAVITY },       { "ChangeCollision", EAGL_GAG_COLLISION },
               { "SetCanForceAim", EAGL_GAG_FORCE_AIM }, { "SetHeadTrackPlayer", EAGL_GAG_HEAD_TRACK },
               { "HideWeapon", EAGL_GAG_HIDE_WEAPON },   { "SetInterruptibleFlag", EAGL_GAG_INTERRUPT } };
    for (size_t k = 0; k < sizeof(NF) / sizeof(NF[0]); k++) /* a trigger's / component's director: no character */
        if (!strcmp(c, NF[k].cls) && npc && s->has_ng && s->ng.flag) s->ng.flag(s->ng.ctx, npc, NF[k].what, a->value);
    if (s->has_pl) {
        if (!strcmp(c, "SetPlayerAvatarVisible") && s->pl.weapon_visible)
            s->pl.weapon_visible(s->pl.ctx, a->value != 0);
        else if (!strcmp(c, "SetTutorialFlag") && s->pl.tutorial)
            s->pl.tutorial(s->pl.ctx, a->value != 0);
        else if (!strcmp(c, "SetPlayerControlType") && s->pl.control_type)
            s->pl.control_type(s->pl.ctx, a->value != 0);
        else if (!strcmp(c, "SetPlayerInvertFlag") && s->pl.invert)
            s->pl.invert(s->pl.ctx, a->value != 0);
        else if (!strcmp(c, "CameraShake") && s->pl.camera_shake)
            s->pl.camera_shake(s->pl.ctx, a->value);
        else if (!strcmp(c, "SetPlayerInvincibility") && s->pl.invincible) {
            script_log(s, "  the player %s", a->value ? "invincible" : "no longer invincible");
            s->pl.invincible(s->pl.ctx, a->value != 0);
        } else if (!strcmp(c, "ScreenFlash") && s->pl.screen_flash) {
            script_log(s, "  screen flash %08x, %.1f / %.1f v-blanks", (unsigned)a->argb, a->ramp_in, a->ramp_out);
            s->pl.screen_flash(s->pl.ctx, a->argb, a->ramp_in, a->ramp_out);
        }
    }
    if (!strcmp(c, "CompartmentVisibility")) /* +0x18 the ID, +0x14 the flag */
        cvis_set(s, field_int(s, a->o, "CompartmentID", 0), (field_int(s, a->o, "VisibilityFlag", 0) & 0xFF) != 0);
    d_advance(s, di);
}
static void act_exec(EaglScript *s, int di, Ent *a) {
    /* s->dir may move (a message can create an object, and its components): keep only copies across messages */
    const int owner = s->dir[di].owner, kind = s->dir[di].kind, obj = s->dir[di].obj;
    const uint32_t gag = s->dir[di].gag;
    const char *oname = s->e[owner].o->name;
    char b[16];
    script_log(s, "%s gag '%s' #%d %s", oname, crcname(s, gag, b), s->dir[di].idx,
               a->acls ? ACT_NAME[a->acls] : a->o->cls + 7);
    if (a->acls >= A_SIMPLE) {
        act_simple(s, di, a);
        return;
    }
    switch (a->acls) {
        case A_SENDUSER:
            for (uint32_t k = 0; k < a->msgs.n; k++) broadcast(s, M_USER, list_item(&a->msgs, k), owner, 0);
            d_advance(s, di);
            return;
        case A_MESSAGE: /* to each group, no sender */
            for (uint32_t k = 0; k < a->msgs.n; k++)
                for (uint32_t g = 0; g < a->group.n; g++)
                    broadcast_to(s, list_item(&a->msgs, k) & 0xFFFF, list_item(&a->group, g), oname);
            d_advance(s, di);
            return;
        case A_WAIT: { /* 0x221 ->: Seconds x 60 v-blanks */
            float t = a->secs * 60.0f;
            if (t > 0)
                gag_timer_add(s, t, di);
            else
                d_advance(s, di);
            return;
        }
        case A_SOUND: { /* alias "none" plays nothing */
            if (a->alias == eagl_crc32("none")) {
                if (a->await)
                    script_log(s, "  (alias none: waits for nothing, stalls)");
                else
                    d_advance(s, di);
                return;
            }
            /* where: GagTrigger's director at the trigger's position; the others attached to the owner's object
             * (+0x1c): an NPC's character, a component's object */
            float wp[3];
            const float *pp = NULL;
            const void *own = NULL;
            if (kind == 'T')
                pp = s->e[owner].o->pos;
            else if (kind == 'N') {
                own = s->e[owner].o;
                if (s->has_ng && s->ng.pos && s->ng.pos(s->ng.ctx, own, wp))
                    pp = wp;
                else
                    pp = s->e[owner].o->pos;
            } else if (obj >= 0) {
                eagl_objects_pos(s->w, obj, wp);
                pp = wp;
            }
            uint32_t h = au_play_ev(s, a->alias, pp, own);
            if (!a->await) {
                d_advance(s, di);
                return;
            }
            if (!h) {
                d_advance(s, di);
                return;
            } /* not played -> message 199 at once */
            s->dir[di].snd = h; /* completion message 199 when the sound ends */
            script_log(s, "  waits for the sound");
            return;
        }
        case A_ANIM: {         /* the owner's animation (+0x58) */
            if (kind == 'N') { /* character: request 0x1e, token 0x17c / -1 */
                int ok = s->has_ng && s->ng.anim && s->ng.anim(s->ng.ctx, dir_npc(s, di), a->anim, a->await);
                script_log(s, "  %s plays %s%s", oname, a->anim, !ok ? " (not played)" : a->await ? " (waits)" : "");
                if (!ok || !a->await) d_advance(s, di);
                return;
            }
            if (kind == 'T' || obj < 0) {
                d_advance(s, di);
                return;
            } /* a trigger has none */
            char nm[64];
            eagl_objects_play(s->w, obj, a->anim, a->await, nm, sizeof(nm));
            s->obj_gdir[obj] = di;
            script_log(s, "  %s plays %s%s", eagl_objects_name(s->w, obj), nm, a->await ? " (waits)" : "");
            if (!a->await) d_advance(s, di);
            return;
        }
        case A_WAITUSER:
            if (a->no_reset && a->received) {
                d_advance(s, di);
                return;
            }
            s->dir[di].wait = (int32_t)a->umsg;
            script_log(s, "  waits for '%s'", crcname(s, a->umsg, b));
            return;
        case A_HELPCARD: /* the user message of the action's name */
            s->dir[di].wait = (int32_t)eagl_crc32(a->key >= 0 && a->key < 20 ? CTL_ACTION[a->key] : "");
            script_log(s, "  waits for help-card button %d ('%s')", a->key,
                       a->key >= 0 && a->key < 20 ? CTL_ACTION[a->key] : "?");
            return;
        case A_LABEL: d_advance(s, di); return;
        case A_RETURN: d_end(s, di); return;
        case A_GOTO: d_goto(s, di, a->gag_to); return;
        case A_BRANCH:
            if (a->value)
                d_branch(s, di, a->gag_to, a->label_to);
            else
                d_advance(s, di);
            return;
        case A_SETBRANCH: { /* the first BranchOnVar of that name */
            uint32_t g = a->gag_to[0] ? eagl_crc32(a->gag_to) : gag;
            int i = gag_first(s, g);
            for (; i >= 0 && i < s->nga && s->ga[i].gname == g; i++) {
                Ent *t = &s->e[s->ga[i].ent];
                if (t->acls == A_BRANCH && !strcmp(t->bvar, a->bvar)) {
                    t->value = a->value;
                    break;
                }
            }
            d_advance(s, di);
            return;
        }
        case A_ENDLEVEL:
            s->level_end = 1 + a->victory;
            script_log(s, "  the level ends (%s)", a->victory ? "victory" : "failure");
            return;
        case A_RUNTO:
        case A_RUNTODIRECT:                 /* ScriptedGagRunToPoint(Direct) to the state (+0x38) */
            if (kind == 'N' && s->has_ng) {
                const BpdObject *np = navpoint(s, a->key);
                int ok =
                    np && s->ng.run_to && s->ng.run_to(s->ng.ctx, dir_npc(s, di), np->pos, a->acls == A_RUNTODIRECT);
                script_log(s, "  runs to NavPoint %d%s", a->key,
                           !np  ? " (none: next action)"
                           : ok ? " (waits for the move)"
                                : " (no move: next action)");
                if (!ok) d_advance(s, di);
                return;
            }
            script_log(s, "  (an NPC action: waits for the NPC, not simulated)");
            return;
        case A_VANISH: /* telegram 0x19d (its Fade byte as data) to the director's target */
            /* the GagDirectorComponent's: its host (+0x7c, the owner's:
             * a composite's +0xd4 part) = the composite's suicide
             * (no Fade); the component and its director go with the object */
            if (kind == 'C') {
                int obj = s->dir[di].obj;
                if (obj >= 0 && eagl_objects_is_composite(s->w, obj)) {
                    script_log(s, "  %s vanishes", eagl_objects_name(s->w, obj));
                    comp_suicide(s, obj, "Action_Vanish");
                } else
                    script_log(s, "  (Vanish on a non-composite host: not traced)");
                return;
            }
            if (kind == 'N' && s->has_ng) { /* -> the soldier's */
                Ent *n = &s->e[owner];
                script_log(s, "  %s vanishes (MSGID_IDied, the object destroyed)", n->o->name);
                Dir *d = &s->dir[di];
                d->has_gag = 0;
                d->gag = 0;
                d->idx = -1;
                d->wait = 0;
                if (s->ng.vanish) s->ng.vanish(s->ng.ctx, n->o);
                sbe_remove(s, n, owner, "Vanish");
                n->bstate = 2;
                return;
            }
            script_log(s, "  (an NPC action: waits for the NPC, not simulated)");
            return;
        case A_WAITPLAYER: /* a free slot of the action's 5 (+0x18, 0x20 each) */
            /* takes the director, ActionWaitForPlayerTimer in 30 v-blanks */
            if (kind == 'N' && s->has_ng) {
                if (s->ngt == s->capgt) {
                    s->capgt = s->capgt ? s->capgt * 2 : 16;
                    s->gt = realloc(s->gt, s->capgt * sizeof(GagTimer));
                }
                s->gt[s->ngt++] = (GagTimer){ 30.0f, di, 1, a->key };
                script_log(s, "  waits for the player within %d m", a->key);
                return;
            }
            script_log(s, "  (an NPC action: waits for the NPC, not simulated)");
            return;
        case A_WAITMSG: /* (no campaign use): ScriptedGagSetWaitForMessage */
            script_log(s, "  (an NPC action: waits for the NPC, not simulated)");
            return;
        default:
            script_log(s, "  (not implemented)");
            d_advance(s, di);
            return;
    }
}

/* GagTrigger. States (the trigger's own objects): NotYetTriggered (+0x8c, table) and AlreadyTriggered (+0xac): 0x160 /
 * 0x161 / 0x15e / 0x15f / 0x162 by Action (the NPC ones also
 * want the NPC in its Group; GERA: NPCs do not enter triggers yet), 0x207 the checkpoint restore;
 * Done (+0xcc): 0x207, 0x162 swallowed; WaitForMessageState (+0x54): only 0x207
 * no proximity at all. Its Message / UserMessage handlers are set up and registered in its own map, so they act only
 * while it is current. */
static void gag_init(EaglScript *s, Ent *e, int self) {
    const BpdObject *o = e->o;
    e->script = field_str(s, o, "GagScript");
    e->mine = field_int(s, o, "RunGagOnMyself", 0) & 0xFF;
    e->wfm = field_int(s, o, "WaitForMessageInstead", 0) & 0xFF;
    e->wfum = field_int(s, o, "WaitForUserMessageInstead", 0) & 0xFF;
    e->gaction = field_int(s, o, "Action", 0);
    e->oneshot = field_int(s, o, "OneShot", 0) & 0xFF;
    e->ignore = field_int(s, o, "IgnoreActivationWhileActive", 0) & 0xFF;
    e->gmsgid = (uint32_t)field_int(s, o, "Message", 0) & 0xFFFF;
    e->umsg = field_crc(s, o, "UserMessage");
    e->gstate = e->wfm || e->wfum ? GT_WAIT : GT_NOTYET;
    e->running = 0;
    e->gdir = new_dir(s, 'T', self, -1);
}
static void gag_run(EaglScript *s, Ent *e) {
    if (e->ignore && e->running) return;
    e->running = 1;
    if (e->mine) {
        script_log(s, "Starting Gag '%s' activated by player 0", e->script);
        d_start(s, e->gdir, e->script);
    } else if (!s->has_ng)
        script_log(s, "%s sends MSGID_StartScriptedGag '%s' (to NPCs: not simulated)", e->o->name, e->script);
    else { /* to the soldiers of its Group */
        script_log(s, "%s sends MSGID_StartScriptedGag '%s'", e->o->name, e->script);
        for (int i = 0; i < s->n; i++) {
            Ent *n = &s->e[i];
            if (n->type != E_SBE || !n->npc || !any_common(&n->group, &e->group)) continue;
            if (s->ng.start)
                s->ng.start(s->ng.ctx, n->o, e->script);
            else
                eagl_script_npc_gag(s, n->o, e->script);
        }
    }
}
static void gag_tele(EaglScript *s, Ent *e, int t) { /* (0x15e / 0x15f: NPCs) */
    if (e->gstate != GT_NOTYET && e->gstate != GT_ALREADY) return;
    if (e->gaction != (t == T_ENTER ? 2 : t == T_EXIT ? 3 : 4)) return;
    gag_run(s, e);
    gag_state(s, e, e->oneshot ? GT_DONE : GT_ALREADY);
}
static void gag_msg(EaglScript *s, Ent *e, const Msg *m) {
    int di = e->gdir;
    if (m->kind == M_USER && s->dir[di].wait && m->id == (uint32_t)s->dir[di].wait) {
        d_advance(s, di);
        return;
    }
    if (e->gstate != GT_WAIT) return;
    if ((m->kind == M_USER && e->wfum && e->umsg && m->id == e->umsg) ||
        (m->kind == M_GROUP && e->wfm && m->id == e->gmsgid && group_match(s, m, e))) {
        gag_run(s, e);
        gag_state(s, e, e->oneshot ? GT_DONE : GT_ALREADY);
    }
}

/* GagDirectorComponent (created with each object of its definition, Init). The instance's
 * table: ScriptedGagSetWaitForMessage (the user handler),
 * ScriptedGagWaitForMessageDone, GagDirectorComponentAnimDone and ScriptedGagTimerDone -> its director's
 * advance, 0x221 the Wait's timer, 0x19d Vanish -> the host's (a
 * composite's suicide, see A_VANISH; only 1_33's ospreyFiringGAG ends with it). PlayAnimation asks for
 * GagDirectorComponentAnimDone when it waits (the 0x17c token only says that it waits):
 * EAGL_EV_GAG_ANIM_DONE. */
static void pc_attach(EaglScript *s, int obj, const char *ct);
static void pc_detach(EaglScript *s, int obj);
static void acam_attach(EaglScript *s, int obj, const char *ct);
static void acam_detach(EaglScript *s, int obj);
static void aobj_attach(EaglScript *s, int obj, const char *ct);
static void aobj_detach(EaglScript *s, int obj);
static void gdc_attach(EaglScript *s, int obj) {
    uint32_t inst = eagl_objects_inst(s->w, obj);
    if (inst >= s->b->nobj) return;
    const char *ct = field_str(s, &s->b->obj[inst], "ChildType");
    if (!ct[0]) return;
    pc_attach(s, obj, ct);
    acam_attach(s, obj, ct);
    aobj_attach(s, obj, ct);
    for (int i = 0; i < s->n; i++) {
        Ent *c = &s->e[i];
        if (c->type != E_GDC || strcmp(field_str(s, c->o, "ObjectDefBinding"), ct)) continue;
        int di = new_dir(s, 'C', i, obj);
        if (c->gon == 0) {
            script_log(s, "%s on %s runs gag '%s'", c->o->name, eagl_objects_name(s->w, obj), c->script);
            d_goto(s, di, c->script);
        }
    }
}
static void gdc_detach(EaglScript *s, int obj) {
    pc_detach(s, obj);
    acam_detach(s, obj);
    aobj_detach(s, obj);
    for (int i = 0; i < s->ndir; i++)
        if (s->dir[i].used && s->dir[i].kind == 'C' && s->dir[i].obj == obj) s->dir[i].used = 0;
}
static void gdc_msg(EaglScript *s, int self, const Msg *m) {
    Ent *e = &s->e[self];
    if (m->kind != M_USER) return;
    int n = s->ndir;
    for (int i = 0; i < n; i++) {
        Dir *d = &s->dir[i];
        if (!d->used || d->kind != 'C' || d->owner != self) continue;
        if (d->wait && m->id == (uint32_t)d->wait)
            d_advance(s, i);
        else if (e->gon == 1 && e->smsg && m->id == e->smsg) {
            script_log(s, "%s on %s runs gag '%s'", e->o->name, eagl_objects_name(s->w, d->obj), e->script);
            d_goto(s, i, e->script);
        }
    }
}

/* ---------------------------------------------------------------- particles (ParticleComponent, the waypoints'
 * markers); the systems are eagl_part.c's */
static List fpaths(const EaglScript *s, const BpdObject *o, const char *f) { /* a t13 list {count, string indices} */
    List l = { NULL, 0 };
    uint32_t t = 0;
    const void *p = bpd_field_typed(s->b, o, f, &t);
    if (!p || (t != 13 && t != 6)) return l;
    uint32_t off;
    memcpy(&off, p, 4);
    if (off == 0xFFFFFFFFu || off + 4 > s->b->size) return l;
    uint32_t n = rd32(s->b->file + off);
    if (off + 4 + 4ull * n > s->b->size) return l;
    l.v = (const uint32_t *)(s->b->file + off + 4);
    l.n = n;
    return l;
}
static const char *pool_str(const EaglScript *s, uint32_t i) {
    return i < s->b->nstr ? s->b->strs[i] : "";
}
/* the definition of a .crp path = CRC-32 of its base name without the extension */
static uint32_t part_type(const char *path, char *name, size_t n) {
    const char *b = path;
    for (const char *p = path; *p; p++)
        if (*p == '\\' || *p == '/') b = p + 1;
    const char *dot = strrchr(b, '.');
    size_t l = dot ? (size_t)(dot - b) : strlen(b);
    if (l >= n) l = n - 1;
    memcpy(name, b, l);
    name[l] = 0;
    return eagl_crc32(name);
}
static void ph_push(int **a, int *n, int *cap, int h) {
    push_int(a, n, cap, h);
}
static void obj_matrix(const BpdObject *o, float M[16]) {
    const float W[16] = { o->rot[0], o->rot[1], o->rot[2], 0, o->rot[3], o->rot[4], o->rot[5], 0,
                          o->rot[6], o->rot[7], o->rot[8], 0, o->pos[0], o->pos[1], o->pos[2], 1 };
    memcpy(M, W, 64);
}
/* creates one system and logs it; returns the handle or -1. out: its finite lifetime, -1 when infinite,
 * unchanged when nothing was created */
static int part_new(EaglScript *s, const char *who, const char *path, int *infinite, float *out) {
    char nm[96];
    uint32_t t = part_type(path, nm, sizeof(nm));
    *infinite = 0;
    if (!path[0]) return -1;
    if (!s->parts) {
        script_log(s, "%s: particles %s (no particle system)", who, nm);
        return -1;
    }
    int mesh = eagl_parts_is_mesh(s->parts, t); /* the map's entry is a MESHPARTICLES one */
    if (!mesh && !eagl_parts_has_def(s->parts, t)) {
        script_log(s, "%s: particles %s (no definition)", who, nm);
        return -1;
    }
    int h = eagl_parts_create(s->parts, t, 0);
    if (h < 0) {
        script_log(s, "%s: %sparticles %s (refused by the pool)", who, mesh ? "mesh " : "", nm);
        return -1;
    }
    if (mesh) {
        *infinite = eagl_parts_infinite(s->parts, h);
        if (out) *out = -1.0f; /* 0: no definition lifetime, no timer */
        script_log(s, "%s: mesh particles %s%s", who, nm, *infinite ? " (until stopped)" : "");
        return h;
    }
    *infinite = eagl_parts_infinite(s->parts, h);
    if (*infinite) {
        if (out) *out = -1.0f;
        script_log(s, "%s: particles %s (until stopped)", who, nm);
    } else {
        float L = eagl_parts_lifetime(s->parts, h);
        if (out) *out = L;
        script_log(s, "%s: particles %s (%.3f s)", who, nm, L);
    }
    return h;
}
static void ptimer_add(Ent *e, float left, int kind) {
    if (e->nptm == e->capptm) {
        int c = e->capptm ? e->capptm * 2 : 4;
        PTimer *t = realloc(e->ptm, c * sizeof(PTimer));
        if (!t) return;
        e->ptm = t;
        e->capptm = c;
    }
    e->ptm[e->nptm++] = (PTimer){ left, kind };
}
/* for each system of the trigger at its matrix: OrientEmitter definitions face the player; the infinite ones
 * are kept for the deactivation, the finite ones only time it */
static void ptrig_one(EaglScript *s, Ent *e, const char *path, const float M[16], float *out) {
    int inf, h = part_new(s, e->o->name, path, &inf, out);
    if (h < 0) return;
    eagl_parts_set_matrix(s->parts, h, M);
    if (s->has_player) eagl_parts_orient(s->parts, h, s->player);
    if (inf) ph_push(&e->ph, &e->nph, &e->capph, h);
}
static void ptrig_create(EaglScript *s, Ent *e) {
    float M[16];
    obj_matrix(e->o, M);
    if (e->palias) au_play_ev(s, e->palias, e->o->pos, NULL); /* the Sound, at the trigger */
    float out = -1.0f, mx = -1.0f;
    if (e->pmode == 0) {
        ptrig_one(s, e, field_str(s, e->o, "Particles"), M, &out);
        if (out > mx) mx = out;
    } else if (e->pmode == 1)
        for (int k = 1; k <= 5; k++) {
            char f[16];
            snprintf(f, sizeof(f), "UseParticle_%d", k);
            if (!(field_int(s, e->o, f, 0) & 0xFF)) continue;
            snprintf(f, sizeof(f), "Particle_%d", k);
            ptrig_one(s, e, field_str(s, e->o, f), M, &out);
            if (out > mx) mx = out;
        }
    List l = fpaths(s, e->o, "MultipleParticles");
    for (uint32_t k = 0; k < l.n; k++) {
        ptrig_one(s, e, pool_str(s, list_item(&l, k)), M, &out);
        if (out > mx) mx = out;
    }
    if (mx > 0.0f) ptimer_add(e, (float)((double)mx * (double)59.93999481201172f), 1);
}
static void ptrig_activate(EaglScript *s, Ent *e, int re) { /* (re: ReactivateMsg, no check) */
    if (!re && e->pact) return;
    e->pact = 1;
    double d = (double)e->pdelay * 60.0;
    if (d > 0.0) {
        script_log(s, "%s activates in %.2f s", e->o->name, e->pdelay);
        ptimer_add(e, (float)d, 0);
        return;
    }
    script_log(s, "%s activates", e->o->name);
    ptrig_create(s, e);
}
static void ptrig_deactivate(EaglScript *s, Ent *e, const char *why) {
    if (!e->pact) {
        e->nph = 0;
        return;
    }
    e->pact = 0;
    script_log(s, "%s deactivates (%s): %d systems stop emitting", e->o->name, why, e->nph);
    for (int i = 0; i < e->nph; i++) eagl_parts_stop(s->parts, e->ph[i]);
    /* x 2 */
    e->nph = 0;
    e->nptm = 0;
}
/* ---- ParticleArea's spawn at the entering object's position: each Particles
 * entry at an identity matrix there (OrientEmitter definitions face the camera; an infinite one
 * is refused: "Infinite lifetime particles are not supported", destroyed at once), then its Sound there (not
 * when a variant loops: "Attempting to play a Looping sound", GERA: not checked) */
static void parea_spawn(EaglScript *s, Ent *e, const float pos[3], const char *who) {
    if (!e->pa_on) return;
    List l = fpaths(s, e->o, "Particles");
    float M[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, pos[0], pos[1], pos[2], 1 };
    int made = 0;
    for (uint32_t k = 0; k < l.n && s->parts; k++) {
        char nm[96];
        uint32_t t = part_type(pool_str(s, list_item(&l, k)), nm, sizeof(nm));
        int h = eagl_parts_create(s->parts, t, 0);
        if (h < 0) continue;
        eagl_parts_set_matrix(s->parts, h, M);
        if (s->has_cam) eagl_parts_orient(s->parts, h, s->cam);
        if (eagl_parts_infinite(s->parts, h)) {
            script_log(s, "%s: infinite particles %s refused", e->o->name, nm);
            eagl_parts_kill(s->parts, h);
            continue;
        }
        made++;
    }
    if (e->palias && e->palias != eagl_crc32("none")) au_play_ev(s, e->palias, pos, NULL);
    script_log(s, "%s: %s enters at (%.2f %.2f %.2f): %d systems", e->o->name, who, pos[0], pos[1], pos[2], made);
}
/* ---------------------------------------------------------------- BasicPowerup: the pickup at the object's matrix:
 * ChildType's definition, DropCountAmount, Gravity, protected
 * unless Temporary, the powerup as its owner. Init: SpawnOnUserMessageInstead -> WaitToCreate (spawned by
 * PowerupSpawnUserMessage); else a negative CompartmentID spawns at once (WaitToDelete), otherwise
 * WaitToCreate until the compartment's message 0x207 (GERA: the compartment chunk being resident).
 * WaitToDelete: 0xc1 picked up (the handle cleared, Respawnable -> WaitToRespawn else done),
 * PowerupAmmoTaken (Respawnable -> WaitToRespawn, the pickup kept), InternalUserMessageWeaponWasPickedUp
 * (OnPlayerPickupUserMessage; sent by the weapon swap, not ported); 0x50 (recycled) -> done.
 * WaitToRespawn: a TimeUntilRespawn x 60 v-blank timer -> PowerupRespawn: an old pickup is removed
 * and the respawn retried after 1 v-blank, else spawn -> WaitToDelete. */
static void pu_spawn(EaglScript *s, Ent *e, int idx) {
    if (!s->has_pk || !s->pk.spawn) {
        e->pu_state = 0;
        return;
    }
    float M[16];
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) M[4 * r + c] = e->o->rot[3 * r + c];
        M[4 * r + 3] = 0;
    }
    M[12] = e->o->pos[0];
    M[13] = e->o->pos[1];
    M[14] = e->o->pos[2];
    M[15] = 1;
    e->pu_h = s->pk.spawn(s->pk.ctx, e->pu_def, M, e->pu_level, e->pu_grav, !e->pu_temp, idx);
    e->pu_state = e->pu_h >= 0 ? 1 : 0;
    script_log(s, "%s: powerup %s (%s)", e->o->name, e->pu_h >= 0 ? "spawned" : "spawn failed",
               e->pu_h >= 0 ? "WaitToDelete" : "WaitToCreate");
}
static void pu_respawn_wait(EaglScript *s, Ent *e) {
    e->pu_state = 2;
    e->pu_t = e->pu_resp_t * 60.0f;
    script_log(s, "%s: WaitToRespawn (%.0f v-blanks)", e->o->name, e->pu_t);
}
static void pu_step(EaglScript *s, Ent *e, int idx, float vb) {
    if (e->pu_state == 0 && !e->pu_onuser && e->pu_comp >= 0 && resident(s, e->pu_comp)) pu_spawn(s, e, idx);
    if (e->pu_state == 0 && !e->pu_init && !e->pu_onuser && e->pu_comp < 0 && e->pu_comp != -1000) pu_spawn(s, e, idx);
    /* (retried until it spawns, as before) */
    if (e->pu_comp < 0 && e->pu_comp != -1000 && e->pu_h >= 0) e->pu_init = 1;
    if (e->pu_state == 2 && (e->pu_t -= vb) <= 0.0f) { /* PowerupRespawn */
        if (e->pu_h >= 0) {
            if (s->has_pk && s->pk.remove) s->pk.remove(s->pk.ctx, e->pu_h);
            e->pu_h = -1;
            e->pu_t = 1.0f;
        } else
            pu_spawn(s, e, idx);
    }
}
static void pu_msg(EaglScript *s, Ent *e, int idx, const Msg *m) {
    if (m->kind == M_USER && e->pu_state == 0 && e->pu_onuser && e->pu_spawn_msg && m->id == e->pu_spawn_msg)
        pu_spawn(s, e, idx);
}
void eagl_script_set_pickups(EaglScript *s, const EaglPickupHost *h) {
    if (s && h) {
        s->pk = *h;
        s->has_pk = 1;
    }
}
void eagl_script_pickup_msg(EaglScript *s, int owner, uint32_t msg) {
    if (!s || owner < 0 || owner >= s->n) return;
    Ent *e = &s->e[owner];
    if (e->type != E_POWERUP) return;
    if (msg == 0xc1 && e->pu_state == 1) {
        e->pu_h = -1;
        script_log(s, "%s: picked up", e->o->name);
        if (e->pu_resp)
            pu_respawn_wait(s, e);
        else
            e->pu_state = 3;
    } else if (msg == eagl_crc32("PowerupAmmoTaken") && e->pu_state == 1) {
        script_log(s, "%s: ammo taken", e->o->name);
        if (e->pu_resp) pu_respawn_wait(s, e);
    } else if (msg == 0x50) {
        e->pu_h = -1;
        e->pu_state = 3;
        script_log(s, "%s: its pickup was recycled", e->o->name);
    }
}

static void ptrig_msg(EaglScript *s, Ent *e, const Msg *m) {
    if (m->kind == M_GROUP) {
        if (m->id == MSGID_ACTIVATE && group_match(s, m, e)) ptrig_activate(s, e, 0);
        else if (m->id == MSGID_DEACTIVATE && group_match(s, m, e))
            ptrig_deactivate(s, e, "MSGID_Deactivate");
        return;
    }
    /* the handler map: the last registration wins */
    if (e->react_crc && m->id == e->react_crc)
        ptrig_activate(s, e, 1);
    else if (e->deact_crc && m->id == e->deact_crc)
        ptrig_deactivate(s, e, "DeactivateMsg");
    else if (e->act_crc && m->id == e->act_crc)
        ptrig_activate(s, e, 0);
}
static void ptrig_timer(EaglScript *s, Ent *e, float vb) {
    for (int i = 0; i < e->nptm;) {
        e->ptm[i].left -= vb;
        if (e->ptm[i].left > 0) {
            i++;
            continue;
        }
        int kind = e->ptm[i].kind;
        memmove(e->ptm + i, e->ptm + i + 1, (--e->nptm - i) * sizeof(PTimer));
        if (kind == 0)
            ptrig_create(s, e); /* ParticleTriggerTimer */
        else {
            ptrig_deactivate(s, e, "lifetime over");
            i = 0;
        } /* 0x8a */
    }
}
/* ---- particle components: systems at a joint of the object the component's definition binds to */
/* the joint's bone proxy */
static int pc_parent(void *ctx, float M[16]) {
    PInst *p = ctx;
    return eagl_objects_proxy_world(p->w, p->obj, p->joint, M);
}
static void pc_start(EaglScript *s, PInst *p) {
    Ent *c = &s->e[p->ent];
    int has = eagl_objects_has_joint(s->w, p->obj, p->joint);
    char who[160];
    snprintf(who, sizeof(who), "%s on %s", c->o->name, eagl_objects_name(s->w, p->obj));
    if (!has) script_log(s, "%s: no joint '%s'", who, p->joint);
    List l = fpaths(s, c->o, "Particle");
    for (uint32_t k = 0; k < l.n; k++) {
        int inf, h = part_new(s, who, pool_str(s, list_item(&l, k)), &inf, NULL);
        if (h < 0) continue;
        /* (no joint: the system stays at the origin) */
        if (has) eagl_parts_attach(s->parts, h, pc_parent, p);
        if (inf) ph_push(&p->ph, &p->nph, &p->capph, h);
        /* (logging) the joint's frame, and the system's render state */
        if (s->log) {
            static int nw;
            float J[16];
            if (++nw <= 40) {
                eagl_parts_watch(s->parts, h, 0xb0000000u | (uint32_t)nw);
                float O[16];
                eagl_objects_matrix(s->w, p->obj, O);
                if (has && pc_parent(p, J))
                    script_log(
                        s,
                        "%s: watch b%07x; joint %s rows x (%.2f %.2f %.2f) y (%.2f %.2f %.2f) z (%.2f %.2f %.2f) at (%.2f %.2f %.2f); "
                        "the object's rows y (%.2f %.2f %.2f) z (%.2f %.2f %.2f) at (%.2f %.2f %.2f)",
                        who, (unsigned)nw, p->joint, J[0], J[1], J[2], J[4], J[5], J[6], J[8], J[9], J[10], J[12],
                        J[13], J[14], O[4], O[5], O[6], O[8], O[9], O[10], O[12], O[13], O[14]);
            }
        }
    }
}
static void pc_stop(EaglScript *s, PInst *p, const char *why) { /* detached and removed at once */
    if (p->nph)
        script_log(s, "%s on %s: %d systems removed (%s)", s->e[p->ent].o->name, eagl_objects_name(s->w, p->obj),
                   p->nph, why);
    for (int i = 0; i < p->nph; i++) eagl_parts_kill(s->parts, p->ph[i]);
    p->nph = 0;
}
/* a message on one composite's own component bus (the owner's +0x4c host, where the original registers StartMessage /
 * StopMessage): its DestructableComponent's OnEnterDamageState / OnDie (the owner's
 * receiver). Only that object's ParticleComponents take it (level-wide user messages reach them through pc_msg). */
void eagl_script_obj_component_message(EaglScript *s, int obj, uint32_t crc) {
    if (!s || !crc) return;
    for (int i = 0; i < s->npi; i++) {
        PInst *p = s->pi[i];
        if (p->obj != obj) continue;
        Ent *c = &s->e[p->ent];
        if (c->deact_crc && crc == c->deact_crc)
            pc_stop(s, p, "StopMessage");
        else if (!c->active && c->act_crc && crc == c->act_crc) {
            script_log(s, "%s on %s: StartMessage #%08x from its object", c->o->name, eagl_objects_name(s->w, obj),
                       (unsigned)crc);
            pc_start(s, p);
        }
    }
}
static void pc_attach(EaglScript *s, int obj, const char *ct) { /* the object is created with its components */
    for (int i = 0; i < s->n; i++) {
        Ent *c = &s->e[i];
        if (c->type != E_PCOMP || strcmp(field_str(s, c->o, "ObjectDefBinding"), ct)) continue;
        PInst *p = calloc(1, sizeof(PInst));
        if (!p) continue;
        p->ent = i;
        p->obj = obj;
        p->w = s->w;
        snprintf(p->joint, sizeof(p->joint), "%s", field_str(s, c->o, "AttachJoint"));
        if (s->npi == s->cappi) {
            int cp = s->cappi ? s->cappi * 2 : 16;
            PInst **a = realloc(s->pi, cp * sizeof(PInst *));
            if (!a) {
                free(p);
                continue;
            }
            s->pi = a;
            s->cappi = cp;
        }
        s->pi[s->npi++] = p;
        if (c->active) pc_start(s, p); /* StartOnInitialize */
    }
}
static void pc_detach(EaglScript *s, int obj) {
    for (int i = 0; i < s->npi; i++) {
        PInst *p = s->pi[i];
        if (p->obj != obj) continue;
        pc_stop(s, p, "the object is destroyed");
        free(p->ph);
        free(p);
        s->pi[i--] = s->pi[--s->npi];
    }
}
/* ---- AttachCameraComponent (created with each object of its ObjectDefBinding): the
 * AttachMessage and DetachMessage handlers. Campaign: only 1_40's elevatorA_Down_Pause_Fall_20
 * (AttachCamCompRight / Left: AllowLook 1, LetterBox 0, FOV 70), so the whole HUD and the CSA box are off between
 * its attach and detach. Ported: the HUD flag (eagl_hud_on). Logged only: the player's 0x10 lock, the
 * camera put on AttachJoint and taken back, the FOV (FOV x, restored), the letterbox and the 0x1000 lock when AllowLook
 * is 0. */
static void acam_attach(EaglScript *s, int obj, const char *ct) {
    for (int i = 0; i < s->n; i++) {
        Ent *c = &s->e[i];
        if (c->type != E_ACAM || strcmp(field_str(s, c->o, "ObjectDefBinding"), ct)) continue;
        if (s->nac == s->capac) {
            int cp = s->capac ? s->capac * 2 : 8;
            struct ACam *a = realloc(s->ac, cp * sizeof(*a));
            if (!a) continue;
            s->ac = a;
            s->capac = cp;
        }
        s->ac[s->nac++] = (struct ACam){ i, obj, 0, 1 };
    }
}
static void acam_detach(EaglScript *s, int obj) { /* the component goes with its object (no detach handler runs) */
    for (int i = 0; i < s->nac; i++)
        if (s->ac[i].obj == obj) s->ac[i--] = s->ac[--s->nac];
}
static void acam_msg(EaglScript *s, int self, const Msg *m) {
    Ent *c = &s->e[self];
    if (m->kind != M_USER) return;
    for (int i = 0; i < s->nac; i++) {
        struct ACam *a = &s->ac[i];
        if (a->ent != self) continue;
        if (c->act_crc && m->id == c->act_crc) {
            a->on = 1;
            /* AllowLook: (1); else (0) */
            eagl_hud_set_on(c->acam_look);
            a->saved = (uint8_t)eagl_hud_on(); /* +0xa4 */
            eagl_hud_set_on(c->acam_lb);       /* LetterBox: 1 (and the letterbox), else 0 */
            script_log(
                s,
                "%s on %s: attached (AllowLook %d, LetterBox %d): the HUD %s; the camera on '%s', FOV %.1f: not ported",
                c->o->name, eagl_objects_name(s->w, a->obj), c->acam_look, c->acam_lb,
                c->acam_lb ? "stays on" : "is off", field_str(s, c->o, "AttachJoint"), field_float(s, c->o, "FOV", 0));
        } else if (c->deact_crc && m->id == c->deact_crc && a->on) { /* (only when attached) */
            a->on = 0;
            if (!c->acam_look) eagl_hud_set_on(1);
            eagl_hud_set_on(a->saved);
            script_log(s, "%s on %s: detached: the HUD %s", c->o->name, eagl_objects_name(s->w, a->obj),
                       a->saved ? "is back on" : "stays off");
        }
    }
}
/* ---- AttachObjectComponent (create, instance; created with each object of its
 * ObjectDefBinding). Enter: AttachLinkMessage ->, DetachMessage -> (when set), AttachJoint
 * looked up on the owner.: the message's object (a TweakableExplodingMech's: AttachMessage sends
 * {AttachLinkMessage, its object}) is linked (+0x54 entry), +0x24 = 1, moved after the
 * owner in the update order; every update puts it on the joint (eagl_objects_attach).:
 * +0x24 = 0 (the object stays where it is). Campaign: 1_40's elevator cars (their inner doors and windows). */
static void aobj_attach(EaglScript *s, int obj, const char *ct) {
    for (int i = 0; i < s->n; i++) {
        Ent *c = &s->e[i];
        if (c->type != E_AOC || strcmp(field_str(s, c->o, "ObjectDefBinding"), ct)) continue;
        if (s->nao == s->capao) {
            int cp = s->capao ? s->capao * 2 : 8;
            struct AObj *a = realloc(s->ao, cp * sizeof(*a));
            if (!a) continue;
            s->ao = a;
            s->capao = cp;
        }
        s->ao[s->nao++] = (struct AObj){ i, obj, -1, 0 };
    }
}
/* the component goes with its owner; an attached object stays put */
static void aobj_detach(EaglScript *s, int obj) {
    for (int i = 0; i < s->nao; i++) {
        struct AObj *a = &s->ao[i];
        if (a->obj != obj) continue;
        if (a->on && a->child >= 0 && eagl_objects_attached(s->w, a->child) == obj)
            eagl_objects_attach(s->w, a->child, -1, NULL);
        s->ao[i--] = s->ao[--s->nao];
    }
}
/* link message: every AttachObjectComponent instance registered for it (broadcasts by id) */
static void aobj_link(EaglScript *s, uint32_t link, int child) {
    for (int i = 0; i < s->nao; i++) {
        struct AObj *a = &s->ao[i];
        Ent *c = &s->e[a->ent];
        if (!c->act_crc || c->act_crc != link || !eagl_objects_alive(s->w, a->obj)) continue;
        const char *j = field_str(s, c->o, "AttachJoint");
        int ok = eagl_objects_attach(s->w, child, a->obj, j);
        a->child = child;
        a->on = 1;
        script_log(s, "%s on %s: %s attached to %s%s", c->o->name, eagl_objects_name(s->w, a->obj),
                   eagl_objects_name(s->w, child), j, ok ? "" : " (no such joint: the object's own matrix)");
    }
}
static void aobj_msg(EaglScript *s, int self, const Msg *m) { /* DetachMessage */
    Ent *c = &s->e[self];
    if (m->kind != M_USER || !c->deact_crc || m->id != c->deact_crc) return;
    for (int i = 0; i < s->nao; i++) {
        struct AObj *a = &s->ao[i];
        if (a->ent != self || !a->on) continue;
        a->on = 0;
        if (a->child >= 0 && eagl_objects_attached(s->w, a->child) == a->obj)
            eagl_objects_attach(s->w, a->child, -1, NULL);
        script_log(s, "%s on %s: detached", c->o->name, eagl_objects_name(s->w, a->obj));
    }
}
/* StartMessage (not with StartOnInitialize), StopMessage */
static void pc_msg(EaglScript *s, int self, const Msg *m) {
    Ent *c = &s->e[self];
    if (m->kind != M_USER) return;
    for (int i = 0; i < s->npi; i++) {
        PInst *p = s->pi[i];
        if (p->ent != self) continue;
        if (c->deact_crc && m->id == c->deact_crc)
            pc_stop(s, p, "StopMessage");
        else if (!c->active && c->act_crc && m->id == c->act_crc)
            pc_start(s, p);
    }
}
/* ---- the current waypoint's markers: ObjectiveWaypointParticles' Particles at the waypoint */
static void wp_clear(EaglScript *s, Ent *e) {
    if (!e->nph) return;
    script_log(s, "%s: %d marker systems stop emitting", e->o->name, e->nph);
    for (int i = 0; i < e->nph; i++) eagl_parts_stop(s->parts, e->ph[i]);
    e->nph = 0;
}
static void wp_create(EaglScript *s, Ent *e) {
    if (s->owp < 0) return;
    float M[16];
    obj_matrix(e->o, M);
    List l = fpaths(s, s->e[s->owp].o, "Particles");
    for (uint32_t k = 0; k < l.n; k++) {
        int inf, h = part_new(s, e->o->name, pool_str(s, list_item(&l, k)), &inf, NULL);
        /* finite ones stay at the origin */
        if (h >= 0 && inf) {
            ph_push(&e->ph, &e->nph, &e->capph, h);
            eagl_parts_set_matrix(s->parts, h, M);
        }
    }
}

/* ---------------------------------------------------------------- other level triggers: Waypoint,
 * SavePoint, SwitchLevelTrigger, DirectDamageTrigger, DisableMultiSpawnTrigger
 * InGameMessage; the presentation ones (compartment visibility, fog, sky, movies ...) are logged */
enum {
    TR_OBJM,
    TR_OBJSEQ,
    TR_WAYPOINT,
    TR_SAVE,
    TR_SWITCH,
    TR_DDT,
    TR_DMS,
    TR_IGM,
    TR_PATHF,
    TR_AMB,
    TR_ABANK,
    TR_SDEF,
    TR_BUSS,
    TR_WARP,
    TR_CVIS,
    TR_SKY,
    TR_FOG,
    TR_CSHAKE,
    TR_PSNPC,
    TR_AOT,
    TR_CLEARDUMP,
    TR_VAPOR,
    TR_EYE,
    TR_PRESENT
};
static const char *const TRIG_CLS[] = { "Objective_Master",
                                        "ObjectiveSequence",
                                        "Waypoint",
                                        "SavePoint",
                                        "SwitchLevelTrigger",
                                        "DirectDamageTrigger",
                                        "DisableMultiSpawnTrigger",
                                        "InGameMessage",
                                        "PathFinderTrigger",
                                        "AmbienceTrigger",
                                        "AsyncBankLoadTrigger",
                                        "SoundDefTrigger",
                                        "SoundBussTrigger",
                                        "WarpMovieArenaTrigger",
                                        "CompartmentVisibilityTrigger",
                                        "SkyboxTrigger",
                                        "FogParams",
                                        "CameraShakeTrigger",
                                        "PlaySoundOnNPC_Trigger",
                                        "AttachObjectTrigger",
                                        "ClearDumpObjectsTrigger",
                                        "VaporizeNPCTrigger",
                                        "EyeEffectTrigger",
                                        "BroadcastZone",
                                        NULL };
static int trig_kind(const char *cls) {
    for (int k = 0; TRIG_CLS[k]; k++)
        if (!strcmp(cls, TRIG_CLS[k])) return k < TR_PRESENT ? k : TR_PRESENT;
    return -1;
}
/* CompartmentVisibilityTrigger (and Action_CompartmentVisibility): CompartmentID's render node on / off
 * by VisibilityFlag, now or when its request loads (eagl_stream_set_visible) */
static void cvis_set(EaglScript *s, int id, int vf) {
    script_log(s, "Compartment Visibility triggered: ID=%i, VF=%s", id, vf ? "true" : "false");
    eagl_stream_set_visible(s->st, id, vf);
}
static void cvis_fire(EaglScript *s, Ent *e) {
    cvis_set(s, e->key, e->enabled);
}
static void trig_init(EaglScript *s, Ent *e) {
    const BpdObject *o = e->o;
    switch (e->tkind) {
        /* handlers (n = 1..10: add, completed, hint) */
        case TR_OBJM:
            e->oh = calloc(30, sizeof(ObjHandler));
            e->noh = 0;
            for (int n = 1; n <= 10; n++) {
                static const char *const F[3] = { "AddObjMsg%02d", "CompletedObjMsg%02d", "HintMsg%02d" };
                for (int k = 0; k < 3; k++) {
                    char f[32];
                    snprintf(f, sizeof(f), F[k], n);
                    uint32_t h = field_crc(s, o, f);
                    if (h && e->oh) e->oh[e->noh++] = (ObjHandler){ h, k, n };
                }
            }
            break;
        case TR_OBJSEQ: /* root: MSGID_ObjectiveSequenceNext */
            e->objn = field_int(s, o, "Objectivcrcber", 0);
            e->nprompts = field_int(s, o, "NumberOfPrompts", 0);
            e->value = field_int(s, o, "ObjectiveIsBonus", 0) & 0xFF;
            e->count = 0;
            e->fired = 0;
            e->completed = flist(s, o, "CompletedMessage");
            e->u_completed = flist(s, o, "UserCompletedMessage");
            break;
        case TR_WAYPOINT:
            e->on_enter = flist(s, o, "OnPlayerEnter");
            e->on_exit = flist(s, o, "OnPlayerExit");
            e->on_act = flist(s, o, "OnActivate");
            e->oneshot = field_int(s, o, "OneShot", 0) & 0xFF;
            e->fired = 0;
            e->act_crc = field_crc(s, o, "Activate");
            e->enable_crc = field_crc(s, o, "DrawEnable");
            e->disable_crc = field_crc(s, o, "DrawDisable");
            e->wtype = field_int(s, o, "Type", 0);
            break;
        case TR_SAVE:
            e->enabled = (field_int(s, o, "StartEnabled", 0) & 0xFF) != 0;
            e->fired = 0;
            e->key = field_int(s, o, "SavePointID", 0);
            e->enable_crc = field_crc(s, o, "SavePointEnableMsg");
            e->disable_crc = field_crc(s, o, "SavePointDisableMsg");
            break;
        case TR_SWITCH:
            e->active = 1;
            e->act_crc = field_crc(s, o, "ActivateMsg");
            break;
        case TR_DDT:
            e->on_enter = flist(s, o, "OnPlayerEnter");
            e->on_exit = flist(s, o, "OnPlayerExit");
            e->n_enter = flist(s, o, "OnNPCEnter");
            e->n_exit = flist(s, o, "OnNPCExit");
            /* TriggerType (+0xc8; the ctor's 2), DamageType (+0xd8), Damage (+0xd0: x 0.25 per tick for type
             * 0, as is for type 1, the ctor's 0 otherwise); the attacker +0xec (the ctor's -1) */
            e->dd_tt = field_int(s, o, "TriggerType", 2);
            e->dd_type = field_int(s, o, "DamageType", 2);
            e->dd_damage = e->dd_tt == 0   ? field_float(s, o, "Damage", 0) * 0.25f
                           : e->dd_tt == 1 ? field_float(s, o, "Damage", 0)
                                           : 0.0f;
            e->dd_att = -1;
            e->dd_tick = -1.0f;
            e->act_crc = field_crc(s, o, "ActivationMsg");
            e->deact_crc = field_crc(s, o, "DeactivationMsg");
            e->secs = field_float(s, o, "DelayBeforeActivation", 0);
            e->dot = field_int(s, o, "DeactivateOnTimer", 0) & 0xFF;
            /* x 60 kept as a float (+0xe8) */
            e->until = field_float(s, o, "TimeUntilDeactivation", 0) * 60.0f;
            e->pending = 0;
            e->tdon = 0;
            e->active = 0;
            break;
        case TR_EYE: /* EyeEffectTrigger */
            /* its fields: DrainEyePower and DisablePowers are registered but
             * never read; RechargeModifier is read only by the enter handler */
            e->eye_mod = field_float(s, o, "RechargeModifier", 0.0f);
            break;
        /* VaporizeNPCTrigger; Init registers ActivateMessage */
        case TR_VAPOR:
            e->act_crc = field_crc(s, o, "ActivateMessage");
            {
                char nm[96];
                e->vp_pfx = part_type(pool_str(s, (uint32_t)field_int(s, o, "ParticleFX", -1)), nm, sizeof(nm));
            }
            e->vp_kill_player = field_int(s, o, "KillPlayer", 0) & 0xFF;
            e->vp_dt = field_int(s, o, "IsDeathTrap", 0) & 0xFF;
            break;
        /* DisableOnUserMessage registers, the enter's 0x160 handler */
        case TR_DMS:
            e->squad_name = field_str(s, o, "SquadName");
            e->disable_crc = field_crc(s, o, "DisableOnUserMessage");
            break;
        case TR_IGM: { /* the HUD's definition */
            e->act_crc = field_crc(s, o, "MessageName");
            e->deact_crc = field_crc(s, o, "DeActivateMessageName");
            e->text_key = (uint32_t)field_int(s, o, "ToyboxTextKey", 0);
            EaglHudIgmDef d;
            memset(&d, 0, sizeof(d));
            d.id = e->act_crc;
            d.text = e->text_key;
            d.sound = (uint32_t)field_int(s, o, "SoundAlias", 0);
            d.icon = (uint32_t)field_int(s, o, "Icon", 0);
            d.style = (uint32_t)field_int(s, o, "TextBoxStyle", 0);
            d.eq = field_int(s, o, "Equalizer", 0) & 0xFF;
            d.scroll = field_int(s, o, "Scrolling", 0) & 0xFF;
            d.pause = field_int(s, o, "Pause", 0) & 0xFF;
            d.ring = field_int(s, o, "CommRing", 0) & 0xFF;
            d.dismiss = field_int(s, o, "Dismissible", 0) & 0xFF;
            d.scroll_speed = field_float(s, o, "ScrollSpeed", 0);
            d.init_delay = field_float(s, o, "InitialScrollDelay", 0);
            d.scroll_delay = field_float(s, o, "ScrollDelay", 0);
            d.min_time = field_float(s, o, "MinDisplayTime", 0);
            List hk = flist(s, o, "PAUSE_HotKeys"); /* the action indices as bits */
            for (uint32_t k = 0; k < hk.n; k++) d.hotkeys |= 1u << (list_item(&hk, k) & 0x1f);
            /* a second object with the same MessageName is ignored (the first one's definition stays): it
             * listens to neither name, so its posts don't queue the message a second time */
            if (!eagl_hud_igm_define(&d)) e->act_crc = e->deact_crc = 0;
            break;
        }
        case TR_PATHF: /* 0x160, MSGID_Activate */
        case TR_AMB:   /* 0x160 */
            e->oneshot = field_int(s, o, "OneShot", 0) & 0xFF;
            e->fired = 0;
            e->enabled = (field_int(s, o, "OnPlayerEnter", 0) & 0xFF) != 0;
            e->act_crc = field_crc(s, o, "ActivateMessage");
            break;
        /* 0x160 */
        case TR_ABANK: e->key = field_int(s, o, "BankID", 0); break;
        /* SkyboxTrigger */
        case TR_SKY: e->key = field_int(s, o, "SkyboxIndex", 0); break;
        case TR_FOG: /* FogParams */
            /* the reads (the raw float whatever the tag, 0.0 if absent;: the first byte) */
            e->fg_near = field_float(s, o, "NearDistance", 0);
            e->fg_far = field_float(s, o, "FarDistance", 0);
            e->fg_rgb[0] = field_float(s, o, "Red", 0);
            e->fg_rgb[1] = field_float(s, o, "Green", 0);
            e->fg_rgb[2] = field_float(s, o, "Blue", 0);
            e->fg_time = field_float(s, o, "TransitionTime", 0);
            e->fg_clip = field_float(s, o, "ClipDistance", 0);
            e->fg_chclip = (field_int(s, o, "ChangeClipDistance", 0) & 0xFF) != 0;
            /* Idle's handler (registered by its enter) */
            e->act_crc = field_crc(s, o, "ActivateMessage");
            /* the machine starts in Idle */
            e->fg_state = 0;
            e->fg_ton = 0;
            break;
        /* CameraShakeTrigger */
        case TR_CSHAKE:
            e->active = (field_int(s, o, "StartActive", 0) & 0xFF) != 0; /* ActiveState / InActiveState */
            e->oneshot = (field_int(s, o, "OneShot", 0) & 0xFF) != 0;
            e->cs_on_enter = (field_int(s, o, "StartShakeOnPlayerEnter", 0) & 0xFF) != 0;
            e->cs_on_act = (field_int(s, o, "StartShakeOnActivate", 0) & 0xFF) != 0;
            e->cs_off_exit = (field_int(s, o, "StopShakeOnPlayerExit", 0) & 0xFF) != 0;
            e->cs_off_deact = (field_int(s, o, "StopShakeOnDeactivate", 0) & 0xFF) != 0;
            e->cs_falloff = (field_int(s, o, "DoDistanceIntensityFalloff", 0) & 0xFF) != 0;
            e->cs_int = field_float(s, o, "Intensity", 0);
            e->cs_freq = field_float(s, o, "Frequency", 0);
            e->cs_dur = field_float(s, o, "Duration", 0);
            e->cs_q = field_float(s, o, "DistFalloff_QuadTerm", 0);
            e->cs_l = field_float(s, o, "DistFalloff_LinTerm", 0);
            e->cs_c = field_float(s, o, "DistFalloff_ConstTerm", 0);
            e->cs_stopped = 0;
            *e->insp = 0;
            break;
        case TR_CVIS: /* UserMessageForActivate (non-empty) */
            e->act_crc = field_crc(s, o, "UserMessageForActivate");
            e->key = field_int(s, o, "CompartmentID", 0);
            e->enabled = (field_int(s, o, "VisibilityFlag", 0) & 0xFF) != 0;
            break;
        /* UserMessageForActivate's handler, else +0x44 */
        case TR_WARP:
            e->act_crc = field_crc(s, o, "UserMessageForActivate");
            e->key = field_int(s, o, "NavPointID", 0);
            e->chunk[0] = field_int(s, o, "Compartment0", -1);
            e->chunk[1] = field_int(s, o, "Compartment1", -1);
            e->chunk[2] = field_int(s, o, "Compartment2", -1);
            break;
        case TR_BUSS: /* 0x160 (OnPlayerEnter), ActivateMessage */
            e->enabled = (field_int(s, o, "OnPlayerEnter", 0) & 0xFF) != 0;
            e->act_crc = field_crc(s, o, "ActivateMessage");
            e->key = field_int(s, o, "BUSSCHOICE", 0);
            break;
        case TR_AOT: /* nothing attached, no target */
            e->ao_tgt = 0;
            e->ao_done = 0;
            e->ao_t = -1.0f;
            for (int k = 0; k < 10; k++) e->ao_h[k] = -1;
            break;
        /* +0x24 = StartActive; Action, Sound, Group, OneShot */
        case TR_PSNPC:
            e->enabled = (field_int(s, o, "StartActive", 0) & 0xFF) != 0;
            e->gaction = field_int(s, o, "Action", 0);
            e->palias = (uint32_t)field_int(s, o, "Sound", 0);
            e->oneshot = field_int(s, o, "OneShot", 0) & 0xFF;
            /* ActivateMessage -> (+0x24 = 1), then DeactivateMessage -> (+0x24 = 0), both
             * through the handler map (the later registration wins a shared name) */
            e->act_crc = field_crc(s, o, "ActivateMessage");
            e->deact_crc = field_crc(s, o, "DeactivateMessage");
            break;
        case TR_SDEF: /* enter, exit, user / group handlers */
            e->enabled = (field_int(s, o, "StartEnabled", 0) & 0xFF) != 0;
            e->fired = 0;
            e->snd_alias = (uint32_t)field_int(s, o, "MovingSound", 0);
            e->snd_oneshot = field_int(s, o, "OneShotSound", 0) & 0xFF;
            e->ign_prox = field_int(s, o, "IgnoreProximity", 0) & 0xFF;
            e->persist = field_int(s, o, "PersistAfterExit", 0) & 0xFF;
            e->u_enable = field_crc(s, o, "UserEnable");
            e->u_disable = field_crc(s, o, "UserDisable");
            e->u_start = field_crc(s, o, "UserStartSound");
            e->u_stop = field_crc(s, o, "UserStopSound");
            e->snd_h = 0;
            e->snd_cnt = 0;
            break;
    }
}
/* ---------------------------------------------------------------- audio triggers */
/* a script sound event (callback: the subtitle at its start) */
static uint32_t au_play_ev(EaglScript *s, uint32_t alias, const float *pos, const void *owner) {
    if (!alias || alias == eagl_crc32("none")) return 0;
    uint32_t h = !s->has_au      ? 0
                 : s->au.play_ev ? s->au.play_ev(alias, pos, owner)
                 : s->au.play    ? s->au.play(alias, pos)
                                 : 0;
    script_log(s, "  sound #%08x%s", (unsigned)alias, h ? "" : (s->has_au ? " (not played)" : " (no audio)"));
    return h;
}
static uint32_t au_play(EaglScript *s, uint32_t alias, const float *pos) {
    if (!alias || alias == eagl_crc32("none")) return 0;
    uint32_t h = s->has_au && s->au.play ? s->au.play(alias, pos) : 0;
    script_log(s, "  sound #%08x%s", (unsigned)alias, h ? "" : (s->has_au ? " (not played)" : " (no audio)"));
    return h;
}
static void buss_fire(EaglScript *s, Ent *e) { /* BUSSCHOICE into mix slot 1 */
    if (!e->key) return;
    script_log(s, "%s: mix #%08x", e->o->name, (unsigned)e->key);
    if (s->has_au && s->au.mix) s->au.mix((uint32_t)e->key, 1);
}
static void pathf_fire(EaglScript *s, Ent *e) { /* the player only */
    const BpdObject *o = e->o;
    if (e->fired) return;
    char l[160];
    int k = 0;
    if (field_int(s, o, "ChangeVolume", 0) & 0xFF) {
        int pc = field_int(s, o, "MusicPercent", 0), ms = field_int(s, o, "FadeMS", 0);
        if (s->has_au && s->au.music_fade) s->au.music_fade((float)pc * 0.01f, ms);
        k += snprintf(l + k, sizeof(l) - k, " volume %d%% in %d ms", pc, ms);
    }
    if (field_int(s, o, "SendEvent", 0) & 0xFF) {
        int ev = field_int(s, o, "EventID", 0);
        if (s->has_au && s->au.music_event) s->au.music_event(ev);
        k += snprintf(l + k, sizeof(l) - k, " event %d", ev);
    }
    if (field_int(s, o, "SetLevel", 0) & 0xFF) {
        int v = field_int(s, o, "Intensity", 0);
        if (s->has_au && s->au.music_intensity) s->au.music_intensity(v);
        k += snprintf(l + k, sizeof(l) - k, " intensity %d", v);
    }
    if (field_int(s, o, "SetLatency", 0) & 0xFF) {
        int v = field_int(s, o, "PathfinderLatency", 0);
        if (s->has_au && s->au.music_latency) s->au.music_latency(v);
        k += snprintf(l + k, sizeof(l) - k, " latency %d ms", v);
    }
    script_log(s, "%s: music%s", o->name, k ? l : " (nothing)");
    if (e->oneshot) e->fired = 1; /* -> "Done" */
}
static void amb_fire(EaglScript *s, Ent *e) {
    const BpdObject *o = e->o;
    if (e->fired) return;
    char l[160];
    int k = 0;
    if (field_int(s, o, "ChangeTrack", 0) & 0xFF) {
        uint32_t a = (uint32_t)field_int(s, o, "AmbientTrack", 0);
        if (s->has_au && s->au.amb_track) s->au.amb_track(a);
        k += snprintf(l + k, sizeof(l) - k, " track #%08x", (unsigned)a);
    }
    if (field_int(s, o, "ChangeVolume", 0) & 0xFF) { /* AmbienceVolume x 0.01, 0..1 */
        float v = (float)field_int(s, o, "AmbienceVolume", 0) * 0.01f;
        if (v > 1) v = 1;
        if (v < 0) v = 0;
        if (s->has_au && s->au.amb_volume) s->au.amb_volume(v);
        k += snprintf(l + k, sizeof(l) - k, " volume %.2f", v);
    }
    if (field_int(s, o, "ChangeAz", 0) & 0xFF) { /* at the trigger, or centred */
        int az = field_int(s, o, "AmbienceAzimuth", 0);
        if (s->has_au && s->au.amb_pos) s->au.amb_pos(az ? o->pos : NULL);
        k += snprintf(l + k, sizeof(l) - k, az ? " at the trigger" : " centred");
    }
    script_log(s, "%s: ambience%s", o->name, k ? l : " (nothing)");
    if (e->oneshot) e->fired = 1;
}
static void sdef_start(EaglScript *s, Ent *e) { /* MovingSound at the trigger */
    if (e->snd_h) return;
    script_log(s, "%s starts its sound", e->o->name);
    e->snd_h = au_play_ev(s, e->snd_alias, e->o->pos, NULL); /* (callback: the subtitle at its start) */
    if (!e->snd_h) e->snd_h = 0xFFFFFFFFu;                   /* nothing to stop, but started */
}
static void sdef_stop(EaglScript *s, Ent *e) {
    if (!e->snd_h) return;
    if (e->snd_h != 0xFFFFFFFFu && s->has_au && s->au.stop) s->au.stop(e->snd_h);
    e->snd_h = 0;
    script_log(s, "%s stops its sound", e->o->name);
}
/* the sound's end (event bit 2): the state's +0x2c handle cleared, so a later enter starts it again */
static void sdef_ended(EaglScript *s, Ent *e) {
    if (e->snd_h && e->snd_h != 0xFFFFFFFFu && s->has_au && s->au.playing && !s->au.playing(e->snd_h)) e->snd_h = 0;
}
/* NotYetTriggeredState (map, table: 0x160, 0x161) holds the handlers, and its Enter
 * registers the four user messages on that state's own map. DoneState and
 * the root have no rows, so once a OneShotSound trigger is done ("DoneState") the dispatch
 * finds nothing: exits and user messages are ignored and the sound plays to its end. */
static void sdef_tele(EaglScript *s, Ent *e, int t) {
    if (e->fired) return; /* DoneState */
    sdef_ended(s, e);
    if (t == T_ENTER) {
        if (e->enabled && !e->snd_h) sdef_start(s, e);
        e->snd_cnt++;
        if (e->snd_oneshot) e->fired = 1; /* -> DoneState */
    } else if (t == T_EXIT) {
        if (e->ign_prox || e->persist) return;
        e->snd_cnt--;
        if (e->snd_cnt <= 0) {
            e->snd_cnt = 0;
            sdef_stop(s, e);
        }
    }
}
/* objectives */
static void obj_set(EaglScript *s, int n, uint32_t text, int bonus, int shown, int done) {
    if (n >= 1 && n <= 10) {
        s->obj[n - 1].text = text;
        s->obj[n - 1].done = done;
        s->obj[n - 1].bonus = bonus;
        s->obj[n - 1].shown = shown;
    }
    if (n > s->obj_max) s->obj_max = n;
}
static uint32_t obj_text(EaglScript *s, const Ent *e, const char *fmt, int n) {
    char f[32];
    snprintf(f, sizeof(f), fmt, n);
    return (uint32_t)field_int(s, e->o, f, 0);
}
static void obj_master_init(EaglScript *s, Ent *e) { /* Init */
    for (int n = 1; n <= 10; n++) {
        char f[32];
        snprintf(f, sizeof(f), "ShowOnStartObj%02d", n);
        obj_set(s, n, obj_text(s, e, "Objective%02d", n), 0, (field_int(s, e->o, f, 0) & 0xFF) != 0, 0);
    }
    char l[64];
    int k = 0;
    l[0] = 0;
    for (int n = 1; n <= 10; n++)
        if (s->obj[n - 1].shown) k += snprintf(l + k, sizeof(l) - k, "%s%d", k ? " " : "", n);
    script_log(s, "%s: objectives %s shown at the start", e->o->name, k ? l : "none");
}
static void obj_master_msg(EaglScript *s, Ent *e, uint32_t id) {
    const ObjHandler *h = NULL;
    for (int i = 0; i < e->noh; i++)
        if (e->oh[i].id == id) h = &e->oh[i]; /* the last registration wins */
    if (!h) return;
    int n = h->n;
    uint32_t key;
    if (h->kind == 0) { /* shown, AddedPromptNN for 10 s */
        s->obj[n - 1].shown = 1;
        key = obj_text(s, e, "AddedPrompt%02d", n);
        script_log(s, "%s: objective %d added (prompt #%08x)", e->o->name, n, (unsigned)key);
    } else if (h->kind == 1) {
        if (s->obj[n - 1].done) return;
        s->obj[n - 1].done = 1;
        key = obj_text(s, e, "CompletedPrompt%02d", n);
        script_log(s, "%s: objective %d completed (prompt #%08x)", e->o->name, n, (unsigned)key);
    } else {
        key = obj_text(s, e, "Hint%02d", n);
        script_log(s, "%s: hint %d (#%08x)", e->o->name, n, (unsigned)key);
    }
    if (eagl_text_get(key)) eagl_hud_igm_text(key, 10.0f); /* then */
}
static void obj_seq_next(EaglScript *s, Ent *e, int self) {
    e->count++;
    if (e->count == 1) obj_set(s, e->objn, obj_text(s, e, "Prompt%d", 1), e->value != 0, 1, 0);
    else if (e->objn <= s->obj_max && e->objn >= 1 && e->objn <= 10)
        s->obj[e->objn - 1].text = obj_text(s, e, "Prompt%d", e->count);
    script_log(s, "%s: objective %d step %d of %d", e->o->name, e->objn, e->count, e->nprompts);
    if (e->count == e->nprompts) {
        send_group(s, &e->completed, self);
        send_user(s, &e->u_completed, self);
        e->fired = 1;
    }
}
static void ddt_tick(EaglScript *s, Ent *e);
static void ddt_state(EaglScript *s, Ent *e, int a) {
    if (e->active != a) script_log(s, "%s -> %s", e->o->name, a ? "ActiveState" : "InactiveState");
    e->active = a;
    if (a) {                               /* ActiveState entry */
        if (e->dd_tt == 0) ddt_tick(s, e); /* TriggerType 0: the first tick at once */
        if (e->dot) {
            e->t_deact = e->until;
            e->tdon = 1;
        }
    } else
        e->dd_tick = -1.0f; /* the exit stops both timers (+0x34, +0x20) */
}
static void ddt_deactivate(EaglScript *s, Ent *e) {
    e->tdon = 0;
    e->pending = 0;
    ddt_state(s, e, 0);
}
static void ddt_activate(EaglScript *s, Ent *e) {
    if (e->pending) return;
    e->dd_att = s->activator; /* the player whose use this is (-1 none) */
    float d = e->secs * 60.0f;
    if (!(d > 0)) {
        ddt_state(s, e, 1);
        return;
    }
    e->t_act = d;
    e->pending = 1;
}
static void ddt_timer(EaglScript *s, Ent *e, float vb) { /* the delay, then 0x8b */
    if (e->pending) {
        e->t_act -= vb;
        if (!(e->t_act > 0)) {
            e->tdon = 0;
            e->pending = 0;
            ddt_state(s, e, 1);
        }
    }
    if (e->tdon) {
        e->t_deact -= vb;
        if (!(e->t_deact > 0)) {
            script_log(s, "%s deactivation timer", e->o->name);
            ddt_deactivate(s, e);
        }
    }
    if (e->active && e->dd_tick >= 0.0f) { /* the tick 0x8a (ActiveState +0x34) */
        e->dd_tick -= vb;
        if (!(e->dd_tick > 0.0f)) {
            e->dd_tick = -1.0f;
            ddt_tick(s, e);
        }
    }
}
/* ---- DirectDamageTrigger's damage. The record of telegram 0xd9 {+0xd0 Damage, +0xd4 (the ticks'
 * PlayerInstaGib), +0xd8 DamageType, +0xec the attacker, PlayerDeathSound unless "none"} goes to the character's
 * telegram target: an NPC's root (the armour / health as the
 * type says, no hostage; at 0 health (the player's kill credit, not ported) and CFatalState; CFatalState
 * swallows it), the FirstPersonViewScript's root (the record as a 0x2e message: [0xc] damage, [0x13] the type
 * as the application, [0x15] bit 0 the instagib byte, [8..10] the trigger's position, [0x20] the sound
 * only: no hit reaction; DeadState swallows it). The player's death presentation set on the way (PlayerDeathAnimation
 * on its body, RagdollOnPlayer, DeathCameraIndex) is not
 * ported. */
static void ddt_record(EaglScript *s, Ent *e, EaglDirectDamage *d, int tick) {
    memset(d, 0, sizeof(*d));
    d->damage = e->dd_damage;
    d->type = e->dd_type;
    d->attacker = e->dd_att;
    d->instagib = tick ? (uint8_t)(field_int(s, e->o, "PlayerInstaGib", 0) & 0xFF) : 0;
    uint32_t snd = (uint32_t)field_int(s, e->o, "PlayerDeathSound", 0);
    d->death_sound = snd != eagl_crc32("none") ? snd : 0; /* +0xe0 (the ctor's 0) unless "none" */
    memcpy(d->src, e->o->pos, 12);
    d->trig = e->o->name;
}
static void ddt_player(EaglScript *s, const EaglDirectDamage *d) {
    script_log(s, "%s: direct damage %.2f (type %d%s) to the player", d->trig, d->damage, d->type,
               d->instagib ? ", instagib" : "");
    if (s->has_th && s->th.player_direct) s->th.player_direct(s->th.ctx, d);
}
/* ---- the player's trap death presentation. With the player's avatar (+0x108,
 * multiplayer / co-op only) and unless its +0x1d8 bit 5: RagdollOnPlayer -> the avatar body's ragdoll (+0x2ec: unless
 * JO_thoracic + 1 up), else a non-empty PlayerDeathAnimation -> avatar +0x300 and the
 * body's; then. GERA's single player has no avatar, as the game's campaign */
static int ddt_mounted(const EaglScript *s) {
    return s->has_th && s->th.player_mounted && s->th.player_mounted(s->th.ctx);
}
static void ddt_death_camera(EaglScript *s, Ent *e) {
    int idx = field_int(s, e->o, "DeathCameraIndex", 0);
    script_log(s, "%s: the player's death camera %d", e->o->name, idx);
    if (s->has_th && s->th.player_death_camera) s->th.player_death_camera(s->th.ctx, idx);
}
static void ddt_avatar(EaglScript *s, Ent *e) {
    if (!(s->has_th && s->th.player_avatar && s->th.player_avatar(s->th.ctx))) return; /* +0x108 == 0 */
    int rag = field_int(s, e->o, "RagdollOnPlayer", 0) & 0xFF;
    const char *anim = pool_str(s, (uint32_t)field_int(s, e->o, "PlayerDeathAnimation", 0));
    script_log(s, "%s: the player's avatar: %s (not ported: no avatar in single player)", e->o->name,
               rag       ? "ragdoll"
               : anim[0] ? anim
                         : "no death animation");
    ddt_death_camera(s, e);
}
static void ddt_npc(EaglScript *s, const void *npc, const EaglDirectDamage *d) {
    script_log(s, "%s: direct damage %.2f (type %d) to %s", d->trig, d->damage, d->type, actor_name(npc));
    if (s->has_th && s->th.npc_direct) s->th.npc_direct(s->th.ctx, npc, d);
}
/* the enter (ActiveState 0x160 / 0x15e): TriggerType 1 damages a soldier (DamagesNPCs) or the player
 * (DamagesPlayers) once; then OnNPCEnter / OnPlayerEnter (group) for every type */
static void ddt_enter(EaglScript *s, Ent *e, int self, const void *npc) {
    if (e->dd_tt == 1) {
        int npcs = field_int(s, e->o, "DamagesNPCs", 0) & 0xFF, pls = field_int(s, e->o, "DamagesPlayers", 0) & 0xFF;
        /* a player (damaged or not) with an avatar: as a network replica nothing at all (no damage,
         * no lists); else the presentation, then the damage */
        if (!npc && s->has_th && s->th.player_avatar && s->th.player_avatar(s->th.ctx)) {
            if (ddt_mounted(s)) return;
            ddt_avatar(s, e);
        }
        if (npc ? npcs : pls) {
            EaglDirectDamage d;
            ddt_record(s, e, &d, 0);
            if (npc)
                ddt_npc(s, npc, &d);
            else
                ddt_player(s, &d);
        }
    }
    send_group(s, npc ? &e->n_enter : &e->on_enter, self);
}
/* the characters' collidable AABBs (hkShape::getAabb with the world's tolerance 0.1) and the triggers' */
static void seg_aabb(const float a[3], const float b[3], float r, float mn[3], float mx[3]) {
    for (int k = 0; k < 3; k++) {
        mn[k] = fminf(a[k], b[k]) - r;
        mx[k] = fmaxf(a[k], b[k]) + r;
    }
}
static float seg_seg_d2(const float p1[3], const float q1[3], const float p2[3], const float q2[3]) {
    float d1[3], d2[3], r[3];
    for (int k = 0; k < 3; k++) {
        d1[k] = q1[k] - p1[k];
        d2[k] = q2[k] - p2[k];
        r[k] = p1[k] - p2[k];
    }
    float a = d1[0] * d1[0] + d1[1] * d1[1] + d1[2] * d1[2], e = d2[0] * d2[0] + d2[1] * d2[1] + d2[2] * d2[2];
    float f = d2[0] * r[0] + d2[1] * r[1] + d2[2] * r[2], sc, tc;
    if (a <= 1e-12f && e <= 1e-12f)
        sc = tc = 0.0f;
    else if (a <= 1e-12f) {
        sc = 0.0f;
        tc = fminf(fmaxf(f / e, 0.0f), 1.0f);
    } else {
        float c = d1[0] * r[0] + d1[1] * r[1] + d1[2] * r[2];
        if (e <= 1e-12f) {
            tc = 0.0f;
            sc = fminf(fmaxf(-c / a, 0.0f), 1.0f);
        } else {
            float bb = d1[0] * d2[0] + d1[1] * d2[1] + d1[2] * d2[2], den = a * e - bb * bb;
            sc = den > 1e-12f ? fminf(fmaxf((bb * f - c * e) / den, 0.0f), 1.0f) : 0.0f;
            tc = (bb * sc + f) / e;
            if (tc < 0.0f) {
                tc = 0.0f;
                sc = fminf(fmaxf(-c / a, 0.0f), 1.0f);
            } else if (tc > 1.0f) {
                tc = 1.0f;
                sc = fminf(fmaxf((bb - c) / a, 0.0f), 1.0f);
            }
        }
    }
    float x[3];
    for (int k = 0; k < 3; k++) x[k] = p1[k] + d1[k] * sc - (p2[k] + d2[k] * tc);
    return x[0] * x[0] + x[1] * x[1] + x[2] * x[2];
}
/* test for one character: VolumeType 2's AABB phantom (pos -/+ |BoxX..Z|, no rotation) must hold the
 * character's AABB; VolumeType 0 / 1's shape phantom (a sphere of Radius, or a capsule from
 * CylinderTop - Radius down to CylinderBottom + Radius, at the trigger's position, unrotated) must penetrate it
 * and hold its AABB */
static int ddt_holds(const Ent *e, const float a[3], const float b[3], float r) {
    float cmn[3], cmx[3];
    seg_aabb(a, b, r + 0.1f, cmn, cmx);
    const float *p = e->o->pos;
    float tmn[3], tmx[3];
    if (e->vol.type == 2) {
        for (int k = 0; k < 3; k++) {
            tmn[k] = p[k] - fabsf(e->vol.box[k]);
            tmx[k] = p[k] + fabsf(e->vol.box[k]);
        }
    } else if (e->vol.type == 0 || e->vol.type == 1) {
        float ta[3] = { p[0], p[1], p[2] }, tb[3] = { p[0], p[1], p[2] };
        if (e->vol.type == 1) {
            ta[2] = p[2] + e->vol.cyl_top - e->vol.radius;
            tb[2] = p[2] + e->vol.cyl_bot + e->vol.radius;
        }
        float rr = e->vol.radius + r;
        if (!(seg_seg_d2(a, b, ta, tb) < rr * rr)) return 0;
        seg_aabb(ta, tb, e->vol.radius + 0.1f, tmn, tmx);
    } else
        return 0;
    for (int k = 0; k < 3; k++)
        if (!(tmn[k] <= cmn[k] && cmx[k] <= tmx[k])) return 0;
    return 1;
}
/* the tick (TriggerType 0, every 15 v-blanks while Active): every character whose collidable the trigger's
 * phantom holds; the player first, then the soldiers in creation order (GERA's order for the phantom's overlap list) */
static void ddt_tick(EaglScript *s, Ent *e) {
    if (e->vol.type >= 0 && e->vol.type <= 2 && s->has_th) {
        EaglDirectDamage d;
        ddt_record(s, e, &d, 1);
        float a[3], b[3], r;
        if ((field_int(s, e->o, "DamagesPlayers", 0) & 0xFF) && s->th.player_shape &&
            s->th.player_shape(s->th.ctx, a, b, &r) && ddt_holds(e, a, b, r)) {
            /* the AABB phantom:, then (>= 500) the avatar, then 0xd9 */
            if (e->vol.type == 2) {
                if (!ddt_mounted(s)) {
                    if (d.damage >= 500.0f) ddt_avatar(s, e);
                    ddt_player(s, &d);
                }
                /* the shape phantom: 0xd9, then (>= 500) for any player */
            } else {
                ddt_player(s, &d);
                if (d.damage >= 500.0f) ddt_death_camera(s, e);
            }
        }
        if ((field_int(s, e->o, "DamagesNPCs", 0) & 0xFF) && s->th.npc_shape)
            for (int i = 0; i < s->n; i++) {
                const Ent *n = &s->e[i];
                if (n->type != E_SBE || !n->npc) continue;
                if (s->th.npc_shape(s->th.ctx, n->o, a, b, &r) && ddt_holds(e, a, b, r)) ddt_npc(s, n->o, &d);
            }
        /* the third path: composites */
        if (e->vol.type == 2 && s->th.objects_in_box && s->th.object_direct) {
            const float *p = e->o->pos;
            float mn[3], mx[3];
            const void *obj[32];
            for (int k = 0; k < 3; k++) {
                mn[k] = p[k] - fabsf(e->vol.box[k]);
                mx[k] = p[k] + fabsf(e->vol.box[k]);
            }
            int no = s->th.objects_in_box(s->th.ctx, mn, mx, obj, 32);
            for (int k = 0; k < no; k++) {
                script_log(s, "%s: direct damage %.2f (type %d) to the composite %s", e->o->name, d.damage, d.type,
                           ((const BpdObject *)obj[k])->name);
                s->th.object_direct(s->th.ctx, obj[k], &d);
            }
        }
    }
    e->dd_tick = 15.0f; /* again (the original re-arms always) */
}
/* ---- VaporizeNPCTrigger (root table only: 0x15e / 0x15f the soldiers'
 * slots, 0x160 / 0x161 the player's handle with KillPlayer). Its ActivateMessage: each
 * slot's character is vaporized (with the ParticleFX definition, IsDeathTrap and the attacker: the player
 * whose use is being dispatched), then the player inside gets the 0x2e kill */
static void vapor_npc(EaglScript *s, Ent *e, const void *npc, int in) {
    int k;
    if (in) { /* the first free slot; none free: nothing */
        for (k = 0; k < 15 && e->vp_slot[k]; k++) {
        }
        if (k < 15) e->vp_slot[k] = npc;
        return;
    }
    for (k = 0; k < 15; k++)
        if (e->vp_slot[k] == npc) {
            e->vp_slot[k] = NULL;
            return;
        }
}
static void vapor_fire(EaglScript *s, Ent *e) {
    int by_player = s->activator >= 0, n = 0;
    for (int k = 0; k < 15; k++)
        if (e->vp_slot[k]) n++;
    script_log(s, "%s vaporizes %d soldier%s%s", e->o->name, n, n == 1 ? "" : "s",
               e->vp_player ? " and the player" : "");
    for (int k = 0; k < 15; k++) {
        if (!e->vp_slot[k]) continue;
        if (s->has_th && s->th.npc_vaporize)
            s->th.npc_vaporize(s->th.ctx, e->vp_slot[k], e->vp_pfx, e->vp_dt, by_player);
    }
    if (e->vp_player && s->has_th && s->th.player_vaporize) s->th.player_vaporize(s->th.ctx);
}
/* the next level set, the game's level-complete flag (+0x10 bit 0: the main loop's fades
 * out and plays the level's outro movies, then the level switches) */
static void switch_level(EaglScript *s, Ent *e) {
    s->level_end = 3;
    s->next_m = field_int(s, e->o, "SwitchToMission", 0);
    s->next_l = field_int(s, e->o, "SwitchToLevel", 0);
    s->next_sp = field_int(s, e->o, "SavePointID", 0) & 0xFF;
    script_log(s, "%s: the level ends, switching to mission %d level %d (save point %d)", e->o->name,
               field_int(s, e->o, "SwitchToMission", 0), field_int(s, e->o, "SwitchToLevel", 0),
               field_int(s, e->o, "SavePointID", 0));
}
/* the fade to black of: game state 5 (black over d v-blanks, done when
 * its counter reaches d) and the 2.0 v-blank timer of the trigger's second half. GERA: the world keeps running
 * during the fade (state 5's update was not traced). */
static int fade_begin(EaglScript *s, Ent *e, int self, float d) {
    if (!(d >= 1.0f)) return 0; /* (shorter: the second half at once) */
    if (s->has_mv && s->mv.fade) s->mv.fade(s->mv.ctx, 0xff000000u, d, 0);
    e->fade_wait = d + 2.0f;
    e->fade_self = self;
    s->fade_pend = 1;
    script_log(s, "%s: fade to black over %.1f v-blanks", e->o->name, d);
    return 1;
}
/* outro_movie_fade_tomovie_time (level +0x230) */
static void switch_begin(EaglScript *s, Ent *e, int self) {
    e->active = 0;
    if (!fade_begin(s, e, self, (s->has_mv ? s->mv.outro_fade_secs : 0.7f) * 59.94f)) switch_level(s, e);
}
static void disable_multispawn(EaglScript *s, Ent *e) { /* the squad AI's spawn limits -> -1 */
    int k = e->squad_name[0] ? find_squad(s, eagl_crc32(e->squad_name)) : -1;
    if (k >= 0 && s->e[k].ai) {
        s->e[k].ai_life = s->e[k].ai_conc = -1;
        script_log(s, "%s: squad %s multi-spawn off", e->o->name, e->squad_name);
    }
}
/* WarpMovieArenaTrigger: FadeOutToMovie_Secs x 59.94 >= 1 fades to black first, then:
 * Compartment0..2 requested as an arena, the movie (MovieFilename played to its end
 * with the skip poll: while the streaming has requests it runs the loader (and the sound step) and no skip
 * is taken; then cross / select stop it; after it, the fade from black over FadeInFromMovieEnd_Secs x 59.94, at least
 * 1 v-blank), the streaming finished (the loop on +0x114), then the player at the NavPoint's transform
 * */
static int warp_busy(void *ctx) { /* first half */
    EaglScript *s = ctx;
    if (!eagl_stream_pending(s->st)) return 0;
    eagl_stream_update(s->st);
    return 1;
}
static void warp_fire(EaglScript *s, Ent *e, int self) {
    int32_t r[4] = { e->chunk[0], e->chunk[1], e->chunk[2], e->chunk[2] };
    int rd[4] = { 1, 2, 3, 3 };
    stream_request(s, r, rd, self);
    const char *mv = field_str(s, e->o, "MovieFilename");
    if (s->has_mv && s->mv.play && s->mv.play(s->mv.ctx, mv, warp_busy, s)) {
        float d = field_float(s, e->o, "FadeInFromMovieEnd_Secs", 0) * 59.94f;
        if (d < 1.0f) d = 1.0f;
        if (s->mv.fade) s->mv.fade(s->mv.ctx, 0xff000000u, 0, d);
        script_log(s, "%s: movie %s played, fade from black over %.1f v-blanks", e->o->name, mv, d);
    } else
        script_log(s, "%s: movie %s not played", e->o->name, mv);
    eagl_stream_finish(s->st); /* the loop on +0x114 */
    SPM_EARLY("script: the warp after its loads");
    const BpdObject *np = navpoint(s, e->key);
    if (!np) {
        script_log(s, "%s: no NavPoint %d", e->o->name, e->key);
        return;
    }
    script_log(s, "%s: player warped to %s (%.3f, %.3f, %.3f)", e->o->name, np->name, np->pos[0], np->pos[1],
               np->pos[2]);
    if (s->has_pl && s->pl.warp) s->pl.warp(s->pl.ctx, np->rot, np->pos);
}
static void warp_begin(EaglScript *s, Ent *e, int self) { /* (input reset: no player input during the fade) */
    if (e->fade_wait > 0) return;
    if (!fade_begin(s, e, self, field_float(s, e->o, "FadeOutToMovie_Secs", 0) * 59.94f)) warp_fire(s, e, self);
}
static void fade_timers(EaglScript *s, float vb) {
    /* (GERA: no fade_begin since the last pass left none waiting) */
    if (!s->fade_pend) return;
    s->fade_pend = 0;
    for (int i = 0; i < s->n; i++) {
        Ent *e = &s->e[i];
        if (e->type != E_TRIG || !(e->fade_wait > 0)) continue;
        e->fade_wait -= vb;
        if (e->fade_wait > 0) {
            s->fade_pend = 1;
            continue;
        }
        e->fade_wait = 0;
        if (e->tkind == TR_WARP)
            warp_fire(s, e, e->fade_self);
        else if (e->tkind == TR_SWITCH)
            switch_level(s, e);
    }
}
/* ---- FogParams. The machine has three states: Idle (table: 0x160 ->, and while it is current
 * the ActivateMessage handler), Transition (enter; table: FogParamsTimer) and
 * Done. A message to a state that is not current goes to the current one, so the timer
 * of a transition that was left only acts if it comes back to Transition first. ChangeFog from another FogParams sends
 * this one to Idle from any state, so at most one runs and each can run again after another has. */
enum { FG_IDLE, FG_TRANS, FG_DONE };
static void fog_get(EaglScript *s, EaglFog *f) {
    if (s->has_fh && s->fh.get)
        s->fh.get(s->fh.ctx, f);
    else
        *f = s->fog;
}
static void fog_set(EaglScript *s, const EaglFog *f) {
    if (s->has_fh && s->fh.set)
        s->fh.set(s->fh.ctx, f);
    else
        s->fog = *f;
}
static void fog_begin(EaglScript *s, Ent *e, int self) { /* Transition's enter */
    EaglFog f;
    fog_get(s, &f);
    e->fg_state = FG_TRANS; /* (current before the enter runs) */
    float *c = e->fg_cur, *d = e->fg_d;
    c[0] = f.start;
    c[1] = f.end;
    c[2] = (float)f.rgba[0];
    c[3] = (float)f.rgba[1];
    c[4] = (float)f.rgba[2];
    /* x87: TransitionTime x 30.0 stored as a float, the unrounded product compared with 1.0 (the same outcome) */
    float t = e->fg_time * 30.0f;
    e->fg_left = (double)e->fg_time * 30.0 < 1.0 ? 1.0f : t;
    float inv = 1.0f / e->fg_left;
    d[0] = (e->fg_near - c[0]) * inv;
    d[1] = (e->fg_far - c[1]) * inv;
    d[2] = (e->fg_rgb[0] - c[2]) * inv;
    d[3] = (e->fg_rgb[1] - c[3]) * inv;
    d[4] = (e->fg_rgb[2] - c[4]) * inv;
    script_log(s, "%s: fog from (%.3f %.3f; %u %u %u) to (%.3f %.3f; %.3f %.3f %.3f) over %.3f ticks", e->o->name, c[0],
               c[1], f.rgba[0], f.rgba[1], f.rgba[2], e->fg_near, e->fg_far, e->fg_rgb[0], e->fg_rgb[1], e->fg_rgb[2],
               e->fg_left);
    broadcast(s, M_USER, eagl_crc32("ChangeFog"), self, 0); /* the other FogParams to Idle */
    /* camera 0: +0xc4, +0x192/3 = 0, +0x194 = 1 */
    if (e->fg_chclip) {
        script_log(s, "%s: far clip %.3f", e->o->name, e->fg_clip);
        if (s->has_fh && s->fh.far_clip) s->fh.far_clip(s->fh.ctx, e->fg_clip);
    }
    e->fg_t = 2.0f;
    e->fg_ton = 1;
}
static float fog_clamp(float v) {
    return 0.0f > v ? 0.0f : v > 255.0f ? 255.0f : v;
} /* (a NaN passes through) */
static void fog_tick(EaglScript *s, Ent *e) {
    float *c = e->fg_cur, *d = e->fg_d;
    c[0] += d[0];
    c[1] += d[1];
    c[2] += d[2];
    c[3] += d[3];
    c[4] += d[4];
    /* stored back clamped */
    c[2] = fog_clamp(c[2]);
    c[3] = fog_clamp(c[3]);
    c[4] = fog_clamp(c[4]);
    EaglFog f; /* the bytes truncated, alpha 0xff */
    f.rgba[0] = (uint8_t)(int)c[2];
    f.rgba[1] = (uint8_t)(int)c[3];
    f.rgba[2] = (uint8_t)(int)c[4];
    f.rgba[3] = 0xFF;
    /* on, then +0x48 / +0x50 and the device */
    f.start = c[0];
    f.end = c[1];
    fog_set(s, &f);
    e->fg_left -= 1.0f;
    if (0.0f < e->fg_left) {
        e->fg_t = 2.0f;
        e->fg_ton = 1;
        return;
    }
    e->fg_state = FG_DONE; /* -> Done */
    script_log(s, "%s: fog transition done (%.3f %.3f; %u %u %u)", e->o->name, f.start, f.end, f.rgba[0], f.rgba[1],
               f.rgba[2]);
}
static void fog_timer(EaglScript *s, Ent *e, float vb) { /* FogParamsTimer to the current state */
    if (!e->fg_ton || (e->fg_t -= vb) > 0.0f) return;
    e->fg_ton = 0;
    if (e->fg_state == FG_TRANS) fog_tick(s, e); /* (Idle and Done do not handle it) */
}
/* CameraShakeTrigger. The players inside are kept in a list of up to 8
 * (+0x68, count +0x64; one here: *e->insp).: a player's camera (the player's) gets the shake {Intensity, Frequency,
 * Duration}, with
 * DoDistanceIntensityFalloff the trigger's position and the terms (Quad, Lin, Const), else none (0, 0, 1).
 * stops it: the same start with a duration of 0 (its frequency slot is left unset: GERA passes 0; the start still
 * draws its three random phases). */
static void cshake_start(EaglScript *s, Ent *e) {
    EaglShakeParams p = { e->cs_int, e->cs_freq, e->cs_dur, { 0, 0, 0 }, { 0, 0, 1 } };
    if (e->cs_falloff) { /* the trigger's placement */
        memcpy(p.src, e->o->pos, 12);
        p.att[0] = e->cs_q;
        p.att[1] = e->cs_l;
        p.att[2] = e->cs_c;
    }
    script_log(s, "%s: camera shake (intensity %.2f, frequency %.2f, duration %.1f%s)", e->o->name, e->cs_int,
               e->cs_freq, e->cs_dur, e->cs_falloff ? ", distance falloff" : "");
    eagl_cshake_start(&p, NULL);
}
static void cshake_stop(EaglScript *s, Ent *e) {
    EaglShakeParams p = { e->cs_int, 0.0f, 0.0f, { 0, 0, 0 }, { 0, 0, 1 } };
    script_log(s, "%s: camera shake stopped", e->o->name);
    eagl_cshake_start(&p, NULL);
}
static void cshake_tele(EaglScript *s, Ent *e, int t) {
    /* InActiveState: 0x160 / 0x161 keep the list */
    if (!e->active) {
        if (t == T_ENTER)
            *e->insp = 1;
        else if (t == T_EXIT)
            *e->insp = 0;
        return;
    }
    if (t == T_ENTER) {
        if (e->cs_on_enter && !e->cs_stopped) cshake_start(s, e);
        *e->insp = 1;
        if (e->oneshot) trigger_set_active(s, e, 0);
    } else if (t == T_EXIT) {
        *e->insp = 0;
        if (e->cs_off_exit) cshake_stop(s, e);
        if (e->oneshot) trigger_set_active(s, e, 0);
    } else { /* 0x162 (also ActiveState's MSGID_Activate) */
        e->cs_stopped = 0;
        if (!e->oneshot && e->cs_on_act && *e->insp) cshake_start(s, e);
    }
}
static void cshake_msg(EaglScript *s, Ent *e, const Msg *m) {
    if (m->kind != M_GROUP) return;
    if (e->active) {
        if (m->id == MSGID_ACTIVATE)
            cshake_tele(s, e, T_ACTIVATE);    /* (no group test) */
        else if (m->id == MSGID_DEACTIVATE) {
            e->cs_stopped = 0;
            if (!group_match(s, m, e)) return;
            if (e->cs_off_deact && *e->insp) cshake_stop(s, e);
            trigger_set_active(s, e, 0);
        }
        /* (0x93: with StopShakeOnDeactivate the shake stops and +0xa8 is set; nothing in GERA sends 0x93 to a
         * trigger) */
    } else if (m->id == MSGID_ACTIVATE && group_match(s, m, e)) {
        if (e->cs_on_act && !e->cs_stopped && *e->insp) cshake_start(s, e);
        trigger_set_active(s, e, 1);
    }
}
/* PlaySoundOnNPC_Trigger: MSGID_PlaySoundOnNPC {p3 Sound, p4 the group}, without a sender, once per Group entry
 * (none: group 0); a soldier takes it when the group is one of its own and says
 * the line. OneShot: disabled (+0x24) */
static void psnpc_fire(EaglScript *s, Ent *e) {
    uint32_t ng = e->group.n ? e->group.n : 1;
    for (uint32_t g = 0; g < ng; g++) {
        uint32_t grp = e->group.n ? list_item(&e->group, g) : 0;
        if (!s->has_ng) {
            script_log(s, "%s sends MSGID_PlaySoundOnNPC #%08x to group %x (to NPCs: not simulated)", e->o->name,
                       (unsigned)e->palias, (unsigned)grp);
            continue;
        }
        script_log(s, "%s sends MSGID_PlaySoundOnNPC #%08x to group %x", e->o->name, (unsigned)e->palias,
                   (unsigned)grp);
        for (int i = 0; i < s->n; i++) {
            const Ent *n = &s->e[i];
            if (n->type != E_SBE || !n->npc || !grp || !list_has(&n->group, grp)) continue;
            script_log(s, "  %s says #%08x", n->o->name, (unsigned)e->palias);
            if (s->ng.line) s->ng.line(s->ng.ctx, n->o, e->palias);
        }
    }
    if (e->oneshot) e->enabled = 0;
}
/* ---- AttachObjectTrigger: Use<n> / RunTimeBinding<n> /
 * AttachAsset<n> / AttachPoint<n> (n = 1..10) objects made and attached to a joint of the target. Campaign: 1_21's
 * three player snow triggers (Flo_Auric_snow00) and 1_30's player rain (Flo_HK_playerrain), all eBinding_Particle on
 * the player; 1_3's Electrical_Attach_Trig (OnNpcEnter, no Use set: it attaches nothing). The player's target
 * (its FirstPersonViewScript; = the player's +0x10 node) has no skeleton
 * (return 0), so the AttachPoint (character_root) finds no joint: the systems follow the player's
 * matrix (+0x80: yaw-only, at the feet).
 *   0x160: AttachToPlayer -> the target is player 0 and the 1 v-blank timer
 *         0x92; otherwise OnPlayerEnter -> MSGID_Ping to its own groups (the trigger the sender);
 *   0x15e: an NPC of its groups with OnNpcEnter -> the NPC the target, the timer (aot_npc: the
 *         group test is ported; the campaign's trigger has no Group, so no NPC passes); 0x225: its sender the
 * target, the timer (the TweakableExplodingMechs' answer to the ping; no campaign trigger pings); 0x92
 * once (+0x90): each Use<n> slot's object (eBinding_Particle: the system at the
 *         trigger's matrix, an OrientEmitter one facing player 0) attached to the
 *         target node's AttachPoint<n> joint;
 *   MSGID_Activate from a sender sharing a group of namespace 1 or 6 (0x10000 / 0x60000):
 *         OnActivate -> MSGID_Ping to its own groups; MSGID_Deactivate (the same test) -> every slot's object
 *         let go (a particle system stops emitting) and +0x90 cleared;
 *   0x207: the checkpoint restore (GERA: no checkpoint reload yet). */
static int ns_common(const List *r, const List *sg, uint32_t ns);
static int aot_parent(void *ctx, float M[16]) { /* the player's matrix (no joint: see main.c pl_root) */
    EaglScript *s = ctx;
    if (s->has_pl && s->pl.root) return s->pl.root(s->pl.ctx, M);
    if (!s->has_player) return 0;
    static const float I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    memcpy(M, I, 64);
    M[12] = s->player[0];
    M[13] = s->player[1];
    M[14] = s->player[2];
    return 1;
}
/* a
 * TweakableExplodingMech answers 0x225 */
static void aot_ping(EaglScript *s, Ent *e, int self) {
    (void)e;
    broadcast(s, M_GROUP, 5, self, 0);
}
static void aot_attach(EaglScript *s, Ent *e) {
    if (!e->ao_tgt && (field_int(s, e->o, "AttachToPlayer", 0) & 0xFF)) e->ao_tgt = 1;
    if (e->ao_done) return;
    e->ao_done = 1;
    float M[16];
    obj_matrix(e->o, M);
    static const float I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    for (int k = 0; k < 10; k++) {
        char f[24];
        snprintf(f, sizeof(f), "Use%d", k + 1);
        if (!(field_int(s, e->o, f, 0) & 0xFF)) continue;
        snprintf(f, sizeof(f), "RunTimeBinding%d", k + 1);
        uint32_t bind = (uint32_t)field_int(s, e->o, f, 0);
        snprintf(f, sizeof(f), "AttachAsset%d", k + 1);
        const char *asset = field_str(s, e->o, f);
        snprintf(f, sizeof(f), "AttachPoint%d", k + 1);
        uint32_t joint = (uint32_t)field_int(s, e->o, f, 0);
        if (bind != eagl_crc32("eBinding_Particle")) {
            script_log(s, "%s: slot %d: binding #%08x (not ported)", e->o->name, k + 1, (unsigned)bind);
            continue;
        }
        int inf, h = part_new(s, e->o->name, asset, &inf, NULL);
        if (h < 0) continue;
        eagl_parts_set_matrix(s->parts, h, M);
        if (s->has_player) eagl_parts_orient(s->parts, h, s->player);
        if (e->ao_tgt == 1) {
            eagl_parts_set_matrix(s->parts, h, I); /* the local matrix reset */
            eagl_parts_attach(s->parts, h, aot_parent, s);
            script_log(s, "%s: slot %d attached to the player's matrix (AttachPoint #%08x: no joint on the player)",
                       e->o->name, k + 1, (unsigned)joint);
        }
        e->ao_h[k] = h;
    }
}
static void aot_detach(EaglScript *s, Ent *e) {
    int n = 0;
    for (int k = 0; k < 10; k++)
        if (e->ao_h[k] >= 0) {
            eagl_parts_stop(s->parts, e->ao_h[k]);
            e->ao_h[k] = -1;
            n++;
        }
    e->ao_done = 0;
    script_log(s, "%s: %d attached systems let go (stop emitting)", e->o->name, n);
}
static void aot_timer(EaglScript *s, Ent *e, float vb) { /* the 0x92 timer (1 v-blank) */
    if (!(e->ao_t >= 0.0f)) return;
    e->ao_t -= vb;
    if (e->ao_t > 0.0f) return;
    e->ao_t = -1.0f;
    aot_attach(s, e);
}
static void aot_tele(EaglScript *s, Ent *e, int self, int t) { /* (0x160) */
    if (t != T_ENTER) return;
    if (field_int(s, e->o, "AttachToPlayer", 0) & 0xFF) {
        e->ao_tgt = 1;
        e->ao_t = 1.0f;
        script_log(s, "%s: the player enters (attach in 1 v-blank)", e->o->name);
    } else if (field_int(s, e->o, "OnPlayerEnter", 0) & 0xFF)
        aot_ping(s, e, self);
}
/* 0x15e (the only NPC row of table; no 0x15f): the original needs
 * the telegram's +8 (the entity owner's: a character's +0x14c, whose +4 is its instance) to share a Group
 * with the trigger, then OnNpcEnter: +0x3c = that sender, the 1.0 v-blank timer 0x92
 * . A composite's bone (0) never passes. The campaign's only one (1_3's
 * Electrical_Attach_Trig) has an empty Group, so nothing passes; attaching to an NPC is therefore not modelled. */
static void aot_npc(EaglScript *s, Ent *e, const void *npc) {
    if (!npc) return;
    List g = flist(s, (const BpdObject *)npc, "Group");
    if (!any_common(&g, &e->group)) return;
    if (!(field_int(s, e->o, "OnNpcEnter", 0) & 0xFF)) return;
    script_log(
        s,
        "%s: %s enters with OnNpcEnter: the NPC as the target (attaching to an NPC is not modelled: no campaign case)",
        e->o->name, actor_name(npc));
}
static void aot_msg(EaglScript *s, Ent *e, int self, const Msg *m) {
    if (m->kind != M_GROUP || (m->id != MSGID_ACTIVATE && m->id != MSGID_DEACTIVATE) || m->sender < 0) return;
    const List *sg = &s->e[m->sender].group;
    if (!ns_common(&e->group, sg, 0x10000) && !ns_common(&e->group, sg, 0x60000)) return;
    if (m->id == MSGID_DEACTIVATE)
        aot_detach(s, e);
    else if (field_int(s, e->o, "OnActivate", 0) & 0xFF)
        aot_ping(s, e, self);
}
static void trig_tele(EaglScript *s, Ent *e, int self, int t) {
    switch (e->tkind) {
        /* 0x160 (Action 0), 0x161 (1), 0x162 (2) */
        case TR_PSNPC:
            if (e->enabled && e->gaction == (t == T_ENTER ? 0 : t == T_EXIT ? 1 : t == T_ACTIVATE ? 2 : -1))
                psnpc_fire(s, e);
            return;
        case TR_WAYPOINT: {
            if (e->fired) return;
            const List *l = t == T_ENTER ? &e->on_enter : t == T_EXIT ? &e->on_exit : &e->on_act;
            if (send_user(s, l, self) && e->oneshot) e->fired = 1;
            return;
        }
        case TR_SAVE:
            /* +0x29 enabled, +0x28 not yet:, +0x28 = 1 */
            if (t == T_ENTER && e->enabled && !e->fired) {
                script_log(s, "%s: checkpoint %d", e->o->name, e->key);
                if (s->ck_hook) s->ck_hook(s->ck_ctx, e->key);
                e->fired = 1;
            }
            return;
        /* fade */
        case TR_SWITCH:
            if (t == T_ENTER && e->active) switch_begin(s, e, self);
            return;
        /* ActiveState's table only: 0x160 / 0x161 */
        case TR_DDT:
            /* (the root's table is empty, InactiveState's has none) */
            if (!e->active) return;
            if (t == T_ENTER)
                ddt_enter(s, e, self, NULL);
            else if (t == T_EXIT)
                send_group(s, &e->on_exit, self);
            return;
        case TR_EYE:
            /* 0x160: the entering player's +0x69c = the eye manager's (+0x680) +0x1c, the recharge
             * multiplier applies after the delay: RechargeModifier, at least 1.0;
             * 0x161: back to 1.0. No state, no enable: every enter and exit counts (the last write wins with
             * overlapping volumes, as in the original). */
            if (t == T_ENTER || t == T_EXIT) {
                float m = t == T_ENTER ? (1.0f > e->eye_mod ? 1.0f : e->eye_mod) : 1.0f;
                script_log(s, "%s: eye recharge x%.2f", e->o->name, m);
                if (s->eye_hook) s->eye_hook(s->eye_ctx, m);
            }
            return;
        case TR_VAPOR: /* (KillPlayer) */
            if (t == T_ENTER && e->vp_kill_player)
                e->vp_player = 1;
            else if (t == T_EXIT)
                e->vp_player = 0;
            return;
        case TR_DMS:
            if (t == T_ENTER) disable_multispawn(s, e);
            return;
        case TR_PATHF:
            if (t == T_ENTER && e->enabled) pathf_fire(s, e);
            return;
        case TR_AMB:
            if (t == T_ENTER && e->enabled) amb_fire(s, e);
            return;
        case TR_ABANK:
            if (t == T_ENTER) {
                script_log(s, "%s: sound bank L%d.abk", e->o->name, e->key);
                if (s->has_au && s->au.bank) s->au.bank(e->key);
            }
            return;
        case TR_SDEF: sdef_tele(s, e, t); return;
        case TR_BUSS:
            if (t == T_ENTER && e->enabled) buss_fire(s, e);
            return;
        /* ActiveState 0x160: only with +0x44 */
        case TR_WARP:
            if (t == T_ENTER && !e->act_crc) warp_begin(s, e, self);
            return;
        /* 0x160 */
        case TR_CVIS:
            if (t == T_ENTER) cvis_fire(s, e);
            return;
        /* 0x160 ->: the skybox's +0x151 = SkyboxIndex - 2 */
        case TR_SKY:
            if (t == T_ENTER) {
                script_log(s, "%s: skybox index %d", e->o->name, e->key);
                if (s->sky_hook) s->sky_hook(s->sky_ctx, e->key);
            }
            return;
        /* Idle: 0x160 */
        case TR_FOG:
            if (t == T_ENTER && e->fg_state == FG_IDLE) fog_begin(s, e, self);
            return;
        case TR_CSHAKE: cshake_tele(s, e, t); return;
        case TR_AOT: aot_tele(s, e, self, t); return;
        /* ClearDumpObjectsTrigger: starts in ActiveState; player enter
         * 0x160 ->: the original deletes every unprotected dump object of the registry
         * (no telegram to their owners), then InActiveState */
        case TR_CLEARDUMP:
            if (t == T_ENTER && !e->fired) {
                e->fired = 1;
                script_log(s, "%s: every unprotected dump object deleted -> InActiveState", e->o->name);
                if (s->has_pk && s->pk.clear) s->pk.clear(s->pk.ctx);
            }
            return;
        case TR_PRESENT:
            if (t == T_ENTER) script_log(s, "  (%s: not simulated)", e->o->cls);
            return;
    }
}
static void trig_msg(EaglScript *s, Ent *e, int self, const Msg *m) {
    if (e->tkind == TR_OBJSEQ) { /* root table */
        if (m->kind == M_GROUP && m->id == MSGID_OBJECTIVESEQUENCENEXT && m->sender >= 0 && group_match(s, m, e))
            obj_seq_next(s, e, self);
        return;
    }
    if (e->tkind == TR_DDT) {
        /* ActiveState (table; its last entry set at start-up): MSGID_Deactivate ->: the
         * message's group record goes through, a sender sharing a group or, with no sender (an
         * Action_Message), its own group in the trigger's Group list. Only a telegram with no group record,
         * the 0x8b DeactivateOnTimer timer (ddt_timer), skips the test. DeactivationMsg
         * . InactiveState: MSGID_Activate from a shared
         * group or ActivationMsg; it takes no MSGID_Deactivate (a pending
         * activation goes on). The root's table is empty. */
        if (e->active) {
            if (m->kind == M_GROUP && m->id == MSGID_DEACTIVATE) {
                if (group_match(s, m, e)) ddt_deactivate(s, e);
            } else if (m->kind == M_USER && e->deact_crc && m->id == e->deact_crc)
                ddt_deactivate(s, e);
        } else if ((m->kind == M_USER && e->act_crc && m->id == e->act_crc) ||
                   (m->kind == M_GROUP && m->id == MSGID_ACTIVATE && group_match(s, m, e)))
            ddt_activate(s, e);
        return;
    }
    if (e->tkind == TR_PATHF && m->kind == M_GROUP && m->id == MSGID_ACTIVATE && group_match(s, m, e)) {
        pathf_fire(s, e);
        return;
    }
    if (e->tkind == TR_CSHAKE) {
        cshake_msg(s, e, m);
        return;
    }
    if (e->tkind == TR_AOT) {
        aot_msg(s, e, self, m);
        return;
    }
    if (e->tkind == TR_VAPOR) {
        if (m->kind == M_USER && e->act_crc && m->id == e->act_crc) vapor_fire(s, e);
        return;
    }
    if (m->kind != M_USER) return;
    uint32_t id = m->id;
    switch (e->tkind) {
        case TR_PATHF:
            if (e->act_crc && id == e->act_crc) pathf_fire(s, e);
            return;
        case TR_AMB:
            if (e->act_crc && id == e->act_crc) amb_fire(s, e);
            return;
        case TR_BUSS:
            if (e->act_crc && id == e->act_crc) buss_fire(s, e);
            return;
        case TR_WARP:
            if (e->act_crc && id == e->act_crc) warp_begin(s, e, self);
            return;
        case TR_CVIS:
            if (e->act_crc && id == e->act_crc) cvis_fire(s, e);
            return;
        case TR_FOG:
            if (id == eagl_crc32("ChangeFog")) { /* the machine's: another sender -> Idle */
                if (m->sender < 0 || m->sender == self) return;
                if (e->fg_state != FG_IDLE)
                    script_log(s, "%s: Idle (ChangeFog from %s)", e->o->name, s->e[m->sender].o->name);
                e->fg_state = FG_IDLE;
            } else if (e->fg_state == FG_IDLE && e->act_crc && id == e->act_crc)
                fog_begin(s, e, self);
            return;
        case TR_SDEF:
            if (e->fired) return; /* DoneState: no handlers (sdef_tele) */
            sdef_ended(s, e);
            if (e->u_enable && id == e->u_enable) {
                e->enabled = 1;
                if (*e->insp && !e->snd_h) sdef_start(s, e);
                if (e->snd_oneshot) e->fired = 1;
            } else if (e->u_disable && id == e->u_disable) {
                e->enabled = 0;
                sdef_stop(s, e);
            } else if (e->u_start && id == e->u_start)
                sdef_start(s, e);
            else if (e->u_stop && id == e->u_stop)
                sdef_stop(s, e);
            return;
        case TR_OBJM: obj_master_msg(s, e, id); return;
        case TR_WAYPOINT:
            if (e->act_crc && id == e->act_crc) {
                script_log(s, "%s is the current waypoint", e->o->name);
                if (s->cur_wp >= 0 && s->cur_wp != self) wp_clear(s, &s->e[s->cur_wp]);
                s->cur_wp = self;
                if (e->wtype == 1 && !e->nph) wp_create(s, e);
            } else if (e->enable_crc && id == e->enable_crc) {
                s->wp_drawn = 1;
                script_log(s, "%s: waypoints drawn", e->o->name);
                if (e->wtype == 1 && !e->nph) wp_create(s, e);
            } else if (e->disable_crc && id == e->disable_crc) {
                s->wp_drawn = 0;
                script_log(s, "%s: waypoints hidden", e->o->name);
                if (e->wtype == 1) wp_clear(s, e);
            }
            return;
        case TR_SAVE:
            if (e->enable_crc && id == e->enable_crc)
                e->enabled = 1;
            else if (e->disable_crc && id == e->disable_crc)
                e->enabled = 0;
            return;
        case TR_SWITCH:
            if (e->act_crc && id == e->act_crc && e->active) switch_begin(s, e, self);
            return;
        case TR_DMS:
            if (e->disable_crc && id == e->disable_crc) disable_multispawn(s, e);
            return;
        case TR_PSNPC:
            if (e->deact_crc && id == e->deact_crc) {
                e->enabled = 0;
                script_log(s, "%s disabled (DeactivateMessage)", e->o->name);
            }
            else if (e->act_crc && id == e->act_crc) {
                e->enabled = 1;
                script_log(s, "%s enabled (ActivateMessage)", e->o->name);
            }
            return;
        case TR_IGM:
            if (e->act_crc && id == e->act_crc) {
                script_log(s, "%s shows text #%08x", e->o->name, (unsigned)e->text_key);
                eagl_hud_igm_activate(e->act_crc);
            } else if (e->deact_crc && id == e->deact_crc) {
                script_log(s, "%s hidden", e->o->name);
                eagl_hud_igm_deactivate(e->act_crc);
            }
            return;
    }
}

/* ---------------------------------------------------------------- dispatch: every listener in object order */
static void mechs_deliver(EaglScript *s, const Msg *g);
/* ================================================================ Target_RandomCycle + ProjectileGenerator_MachineGun
 * .
 * Campaign: 1_3 only (VSMech50..54: 16 targets, 5 generators, one creation group of namespace 6 each), driven by
 * Activate_VXmech50_Projectors / Activate_VXmech51_Projectors (OnPlayerEnter: MSGID_ActivateTargets to the five groups)
 * and DeActivate_VXmech50_Projectors02 (MSGID_CommitSuicide and MSGID_DeactivateGuns to 0x10001).
 *
 * Target_RandomCycle (pool, factory; root, Dormant, Active):
 *  - root Init: the DeActivatePermanentMessage listener (+0x98 = 1); Enter: +0x9c
 *    MaxNumberCycles (read as an int), +0xa0 / +0xa4 / +0xa8 / +0xac = min / maxCycleDuration and
 *    min / maxCycleInterval x 60 (x87, truncated; the mins at least 1, the maxes at least the mins),
 *    +0xb0 = 0, then Dormant. Its table: MSGID_DeactivateGunsPermanently (+0x98 = 1 for a message of its namespace-6
 * groups; no state change).
 *  - Dormant: Init (the ActivateMessage listener), Enter (+0x98 once MaxNumberCycles are
 *    done); MSGID_ActivateTargets: Active unless +0x98.
 *  - Active: Init (the DeActivateMessage listener -> Dormant), Enter (+0x40 = 0, then), no
 *    Exit (its timer runs on; a late TargetRandomCycleTimer reaches Dormant, which drops it); MSGID_DeactivateGuns
 *    Dormant; TargetRandomCycleTimer ->: the bus message
 *    {MSGID_TargetActive while +0x40 = 0, else MSGID_TargetInactive; its Group list; the target (+0x24)}, then (the
 *    inactive half, with MaxNumberCycles) +0xb0 counted (all done: +0x98, Dormant), the timer of the
 *    duration (+0x40 = 0) or the interval, and +0x40 flipped.
 *  - The three message fields are in no campaign instance: CRC("") = 0 registers nothing. The order of a
 *    state's and the root's listener for one CRC is the dispatch's (the state's map, its table, then the
 *    root's).
 *  - Its position for the generators: row 1 of its instance matrix (+0x10: the rotation's Y
 *    axis), not the translation (reads the record's +0x30). With the campaign's identity rotations every
 *    target is the point (0, 1, 0). Checked in the emulator.
 *
 * ProjectileGenerator_MachineGun (CProjectileGeneratorMachineGun; pool, factory; root
 * DormantState, ActiveState, IdleState):
 *  - Init: +0xb0 "PathID" (an int; the data's field is "PathId", another CRC, so it reads 0: the path shot
 *    is never used), Accuracy (the helper's +0), +0xb4 FireRate, +0xb8 NumCycles (an int), +0xbc / +0xc0
 *    min / maxCycleLength, +0xc4 / +0xc8 min / maxCycleDelay. The weapon helper +0xcc (AllowDecal 1,
 *    percentReal 100, layer 5).
 *  - Root table: 0x207 (the checkpoint: the original writes nothing), 0x4e (WeaponType's tuning
 *    percentReal, AllowDecal, MuzzleFlashParticles + UseMuzzleFlash: +0xf0 / +0xf4 / +0xf8
 *    / +0xfc = the lengths and delays x 60 (in single, truncated; min 1, max >= min), +0x100 = 60 / FireRate; DormantState).
 *  - DormantState: MSGID_ActivateGuns (from a sender sharing a namespace-6 group, with a
 *    path, NumCycles not done) -> ActiveState with no target; MSGID_TargetActive (one of the target's groups
 *    of namespace 6 is the generator's; NumCycles not done) -> +0x110 = the target, ActiveState.
 *  - ActiveState: Enter (the tuning again; +0x20 = (int)/ +0x100 (used by
 *    the path shot only), then), Exit (its timer +0x24 stopped); MSGID_DeactivateGuns (the
 *    sender's groups) -> no target, DormantState; MSGID_TargetInactive -> DormantState; 0x84 ->
 *    the shot (at the target; the path's), +0x10c + 1; at +0x108 -> IdleState, else the
 *    timer +0x100. **+0x108 and +0x104 are never written** (no writer in the executable; the class pool's blocks are
 *    zero-filled at allocation, and hold only this class): every ActiveState fires one shot, then IdleState.
 *  - IdleState: Enter (NumCycles done -> DormantState; then the timer (int)
 *    whatever), Exit (its timer +0x20 stopped); MSGID_ActivateGuns (with a path) -> ActiveState;
 *    MSGID_TargetActive -> its target replaced; MSGID_DeactivateGuns -> DormantState;
 *    MSGID_TargetInactive -> no target; 0x84: no target and no path -> DormantState,
 *    else ActiveState.
 *  - The shot: from the instance's translation to the target's, the direction not normalised;
 *    the lead (distance / MuzzleSpeed, x87) is multiplied by 0.0 and added. Then (the
 *    helper, eagl_projwpn.h) with the instance matrix for the flash and no owner.
 * Timers: every armed timer counts down (SSE), the due ones are taken out, then each fires in
 * the list's order (arming order; re-arming a running timer keeps its place) to its machine's current state
 * . GERA keeps that order among these two classes' timers (the other script timers have their own loops). */
enum { TRC_DORMANT, TRC_ACTIVE };
enum { PG_DORMANT, PG_ACTIVE, PG_IDLE };
static const char *const PG_NAME[] = { "DormantState", "ActiveState", "IdleState" };
enum {
    MSGID_ACTIVATEGUNS = 0xef,
    MSGID_DEACTIVATEGUNS = 0xf0,
    MSGID_DEACTIVATEGUNSPERMANENTLY = 0xf9,
    MSGID_ACTIVATETARGETS = 0xfa
}; /* / a8 / cc / d0 (index = (global -) / 4) */
typedef struct Trc {
    int st;
    uint8_t perm;               /* +0x98 */
    int32_t max_cycles, cycles; /* +0x9c, +0xb0 */
    int32_t dur[2], gap[2];     /* +0xa0 / +0xa4, +0xa8 / +0xac (v-blanks) */
    uint8_t on;                 /* Active +0x40: the TargetActive half sent */
    /* Active's timer +0x2c (TargetRandomCycleTimer) */
    float t;
    uint8_t t_on;
    uint32_t t_seq;
    uint32_t act_msg, deact_msg, perm_msg; /* ActivateMessage / DeActivateMessage / DeActivatePermanentMessage */
} Trc;
typedef struct PGen {
    int st;
    int32_t path, ncycles;          /* +0xb0, +0xb8 */
    float rate, len[2], delay[2];   /* +0xb4, +0xbc / +0xc0, +0xc4 / +0xc8 */
    float accuracy, percent_real;   /* the helper (+0xcc): +0, +8 */
    uint8_t allow_decal, use_flash; /* +4, +0xc */
    /* +0x10: MuzzleFlashParticles' system (one) */
    uint32_t flash;
    int nflash;
    uint32_t layer;                     /* +0x1c (5) */
    EaglWpnTuning w;                    /* +0x20: the tuning (w.ok 0: none) */
    int32_t lenv[2], delv[2], interval; /* +0xf0 / +0xf4, +0xf8 / +0xfc, +0x100 */
    int32_t cycles, burst, shots;       /* +0x104, +0x108 (never written), +0x10c */
    int target;                         /* +0x110: the target's entity, -1 none */
    int32_t act20;                      /* ActiveState +0x20 */
    /* ActiveState +0x24, IdleState +0x20 (0x84) */
    float ta, ti;
    uint8_t ta_on, ti_on;
    uint32_t ta_seq, ti_seq;
} PGen;
static void timer_arm(EaglScript *s, float *t, uint8_t *on, uint32_t *seq, float v) {
    *t = v;
    if (!*on) {
        *on = 1;
        *seq = ++s->tseq;
    }
}
static int32_t frames60_x87(float f) {
    return (int32_t)((double)f * 60.0);
} /* x 60 in double */
static int32_t frames60_sse(float f) {
    return (int32_t)(f * 60.0f);
} /* x 60 in single */
static Trc *trc_new(const EaglScript *s, const BpdObject *o) {
    Trc *r = calloc(1, sizeof(Trc));
    if (!r) return NULL;
    r->perm_msg = field_crc(s, o, "DeActivatePermanentMessage");
    r->act_msg = field_crc(s, o, "ActivateMessage");
    r->deact_msg = field_crc(s, o, "DeActivateMessage");
    r->max_cycles = field_int(s, o, "MaxNumberCycles", 0);
    r->dur[0] = frames60_x87(field_float(s, o, "minCycleDuration", 0));
    r->dur[1] = frames60_x87(field_float(s, o, "maxCycleDuration", 0));
    r->gap[0] = frames60_x87(field_float(s, o, "minCycleInterval", 0));
    r->gap[1] = frames60_x87(field_float(s, o, "maxCycleInterval", 0));
    if (r->dur[0] < 1) r->dur[0] = 1;
    if (r->gap[0] < 1) r->gap[0] = 1;
    if (r->dur[1] < r->dur[0]) r->dur[1] = r->dur[0];
    if (r->gap[1] < r->gap[0]) r->gap[1] = r->gap[0];
    /* (Dormant's Enter: MaxNumberCycles 0 or none done) */
    r->st = TRC_DORMANT;
    if (r->max_cycles != 0 && r->cycles >= r->max_cycles) r->perm = 1;
    return r;
}
static void pg_weapon(EaglScript *s, Ent *e) {
    PGen *g = e->pg;
    const char *crp = field_str(s, e->o, "WeaponType");
    EaglWpnTuning w;
    memset(&w, 0, sizeof(w));
    if (crp[0] && s->has_pgh && s->pgh.weapon && s->pgh.weapon(s->pgh.ctx, crp, &w))
        w.ok = 1;
    else
        memset(&w, 0, sizeof(w));
    g->w = w;
}
static PGen *pg_new(const EaglScript *s, const BpdObject *o) {
    PGen *g = calloc(1, sizeof(PGen));
    if (!g) return NULL;
    g->allow_decal = 1;
    g->percent_real = 100.0f;
    g->layer = 5;
    g->target = -1;
    /* (the data's PathId: another field) */
    g->path = field_int(s, o, "PathID", 0);
    g->accuracy = field_float(s, o, "Accuracy", 0);
    g->rate = field_float(s, o, "FireRate", 0);
    g->ncycles = field_int(s, o, "NumCycles", 0);
    g->len[0] = field_float(s, o, "minCycleLength", 0);
    g->len[1] = field_float(s, o, "maxCycleLength", 0);
    g->delay[0] = field_float(s, o, "minCycleDelay", 0);
    g->delay[1] = field_float(s, o, "maxCycleDelay", 0);
    /* (the root until 0x4e: no table of its own takes them) */
    g->st = PG_DORMANT;
    return g;
}
static uint32_t crp_base_key(const char *p) { /* the CRC of the base name */
    const char *b1 = strrchr(p, '\\'), *b2 = strrchr(p, '/');
    if (b2 && (!b1 || b2 > b1)) b1 = b2;
    char bn[96];
    snprintf(bn, sizeof(bn), "%s", b1 ? b1 + 1 : p);
    char *dot = strrchr(bn, '.');
    if (dot) *dot = 0;
    return eagl_crc32(bn);
}
static void pg_start(EaglScript *s, int i) { /* 0x4e */
    Ent *e = &s->e[i];
    PGen *g = e->pg;
    if (!g) return;
    pg_weapon(s, e);
    g->percent_real = field_float(s, e->o, "percentReal", 0);
    g->allow_decal = (uint8_t)(field_int(s, e->o, "AllowDecal", 0) & 0xFF);
    const char *mf = field_str(s, e->o, "MuzzleFlashParticles");
    uint32_t key = mf[0] ? crp_base_key(mf) : 0;
    uint8_t use = (uint8_t)(field_int(s, e->o, "UseMuzzleFlash", 0) & 0xFF);
    if (!key)
        g->use_flash = 0;
    else {
        g->use_flash = use;
        g->flash = key;
        g->nflash = 1;
    }
    g->lenv[0] = frames60_sse(g->len[0]);
    g->lenv[1] = frames60_sse(g->len[1]);
    if (g->lenv[0] < 1) g->lenv[0] = 1;
    if (g->lenv[1] < g->lenv[0]) g->lenv[1] = g->lenv[0];
    g->delv[0] = frames60_sse(g->delay[0]);
    g->delv[1] = frames60_sse(g->delay[1]);
    if (g->delv[0] < 1) g->delv[0] = 1;
    if (g->delv[1] < g->delv[0]) g->delv[1] = g->delv[0];
    g->interval = (int32_t)(60.0f / g->rate);
    g->st = PG_DORMANT;
    /* (the tuning is looked up again by every ActiveState Enter, before its shot: GERA's host is set after the init) */
    script_log(s, "%s: %s, delay %d..%d v-blanks, interval %d, Accuracy %g, percentReal %g, flash %08x%s", e->o->name,
               field_str(s, e->o, "WeaponType"), (int)g->delv[0], (int)g->delv[1], (int)g->interval,
               (double)g->accuracy, (double)g->percent_real, (unsigned)g->flash, g->use_flash ? "" : " (off)");
}
static void pg_weapon_fire(EaglScript *s, Ent *e, const float P[3], const float D[3], const float M[16]) {
    PGen *g = e->pg;
    if (g->use_flash && g->nflash && s->has_pgh && s->pgh.flash) s->pgh.flash(s->pgh.ctx, g->flash, M);
    uint32_t layer = g->layer;
    if (g->w.ok && !g->w.proj) layer = 0xb; /* not a ProjectileBullet */
    /* a fake round */
    if (100.0f > g->percent_real && !((float)pw_rand_pct(script_random(s)) < g->percent_real)) layer = 0xff;
    float d[3] = { D[0], D[1], D[2] };
    pw_spread(d, g->accuracy, eagl_script_rand, s);
    script_log(s, "%s fires at %s: layer %u, speed %g%s, dir (%.4f %.4f %.4f)", e->o->name,
               g->target >= 0 ? s->e[g->target].o->name : "-", (unsigned)layer, (double)(g->w.ok ? g->w.speed : 5.0f),
               g->w.ok ? "" : " (no tuning)", (double)d[0], (double)d[1], (double)d[2]);
    if (s->has_pgh && s->pgh.shot) s->pgh.shot(s->pgh.ctx, &g->w, P, d, layer, g->allow_decal);
}
static void pg_state(EaglScript *s, int i, int st);
static void pg_fire(EaglScript *s, int i) {
    Ent *e = &s->e[i];
    PGen *g = e->pg;
    const BpdObject *o = e->o;
    const float M[16] = { o->rot[0], o->rot[1], o->rot[2], 0, o->rot[3], o->rot[4], o->rot[5], 0,
                          o->rot[6], o->rot[7], o->rot[8], 0, o->pos[0], o->pos[1], o->pos[2], 1 };
    /* (no campaign data) */
    if (g->path) script_log(s, "%s: the path shot (PathID %d) is not ported", o->name, (int)g->path);
    /* (unreachable) */
    else if (g->target < 0)
        script_log(s, "%s: no target (the original reads a null target)", o->name);
    else {
        const BpdObject *t = s->e[g->target].o;
        float P[3] = { o->pos[0], o->pos[1], o->pos[2] }; /* the translation */
        /* the target's: its matrix's row 1 */
        float D[3] = { t->rot[3], t->rot[4], t->rot[5] };
        D[0] = D[0] - P[0];
        D[1] = D[1] - P[1];
        D[2] = D[2] - P[2];
        float sp = g->w.ok ? g->w.speed : 5.0f;
        double l2 = (double)D[2] * D[2] + (double)D[1] * D[1];
        l2 += (double)D[0] * D[0];
        float tt = (float)(sqrt(l2) / (double)sp);
        float z0 = tt * 0.0f; /* the lead x 0.0 */
        D[0] = z0 + D[0];
        D[1] = z0 + D[1];
        D[2] = z0 + D[2];
        pg_weapon_fire(s, e, P, D, M);
    }
    g->shots++;
    if (g->shots >= g->burst) {
        pg_state(s, i, PG_IDLE);
        return;
    }
    timer_arm(s, &g->ta, &g->ta_on, &g->ta_seq, (float)g->interval);
}
static void pg_state(EaglScript *s, int i, int st) { /* the Exit, then the Enter */
    Ent *e = &s->e[i];
    PGen *g = e->pg;
    if (g->st == PG_ACTIVE)
        g->ta_on = 0;
    else if (g->st == PG_IDLE)
        g->ti_on = 0;
    g->st = st;
    script_log(s, "%s -> %s", e->o->name, PG_NAME[st]);
    if (st == PG_ACTIVE) {
        pg_weapon(s, e);
        int32_t n = (int32_t)pw_rand_range(script_random(s), (float)g->lenv[0], (float)g->lenv[1]);
        g->act20 = g->interval ? n / g->interval : n; /* (an idiv: +0x100 0 faults in the original) */
        if (g->act20 < 1) g->act20 = 1;
        pg_fire(s, i);
    } else if (st == PG_IDLE) {
        if (g->ncycles > 0 && g->cycles >= g->ncycles) pg_state(s, i, PG_DORMANT); /* (the timer is armed after it) */
        int32_t n = (int32_t)pw_rand_range(script_random(s), (float)g->delv[0], (float)g->delv[1]);
        timer_arm(s, &g->ti, &g->ti_on, &g->ti_seq, (float)n);
    }
}
/* a target's bus message to one generator: = one of the target's groups of namespace 6
 * is one of the generator's */
static void pg_target(EaglScript *s, int k, int active, int t) {
    Ent *e = &s->e[k];
    PGen *g = e->pg;
    if (!g) return;
    int match = ns_common(&s->e[t].group, &e->group, 0x60000u);
    switch (g->st) {
        case PG_DORMANT:
            if (active && match && (g->ncycles == 0 || g->cycles < g->ncycles)) {
                g->target = t;
                pg_state(s, k, PG_ACTIVE);
            }
            return;
        case PG_ACTIVE:
            if (!active && match && g->target == t) {
                g->target = -1;
                pg_state(s, k, PG_DORMANT);
            }
            return;
        case PG_IDLE:
            if (active) {
                if (match) g->target = t;
            } else if (match && g->target == t)
                g->target = -1;
            return;
    }
}
static void pg_msg(EaglScript *s, int i, const Msg *m) { /* the states' group messages */
    Ent *e = &s->e[i];
    PGen *g = e->pg;
    if (!g || m->kind != M_GROUP) return;
    if (m->id != MSGID_ACTIVATEGUNS && m->id != MSGID_DEACTIVATEGUNS) return;
    int match = m->sender >= 0 && ns_common(&e->group, &s->e[m->sender].group, 0x60000u); /* (telegram +8) */
    if (m->id == MSGID_ACTIVATEGUNS && g->st != PG_ACTIVE) {
        if (match && g->path && (g->st == PG_IDLE || g->ncycles == 0 || g->cycles < g->ncycles)) {
            g->target = -1;
            pg_state(s, i, PG_ACTIVE);
        }
    } else if (m->id == MSGID_DEACTIVATEGUNS && g->st != PG_DORMANT) {
        if (match) {
            g->target = -1;
            pg_state(s, i, PG_DORMANT);
        }
    }
}
static void trc_cycle(EaglScript *s, int i);
static void trc_state(EaglScript *s, int i, int st) { /* (Active has no Exit) */
    Ent *e = &s->e[i];
    Trc *r = e->trc;
    r->st = st;
    script_log(s, "%s -> %s", e->o->name, st == TRC_ACTIVE ? "Active" : "Dormant");
    if (st == TRC_DORMANT) {
        if (r->max_cycles != 0 && r->cycles >= r->max_cycles) r->perm = 1;
    }
    else {
        r->on = 0;
        trc_cycle(s, i);
    }
}
static void trc_cycle(EaglScript *s, int i) {
    Ent *e = &s->e[i];
    Trc *r = e->trc;
    int active = !r->on;
    script_log(s, "%s sends %s", e->o->name, active ? "MSGID_TargetActive" : "MSGID_TargetInactive");
    /* the bus, in its listeners' order (.bpd order) */
    for (int k = 0; k < s->n; k++)
        if (s->e[k].type == E_PGEN) pg_target(s, k, active, i);
    if (r->on && r->max_cycles != 0) {
        r->cycles++;
        if (r->cycles >= r->max_cycles) {
            r->perm = 1;
            trc_state(s, i, TRC_DORMANT);
            return;
        }
    }
    int v = r->on ? pw_rand_int(script_random(s), r->gap[0], r->gap[1])
                  : pw_rand_int(script_random(s), r->dur[0], r->dur[1]);
    timer_arm(s, &r->t, &r->t_on, &r->t_seq, (float)v);
    r->on = !r->on;
}
static void trc_msg(EaglScript *s, int i, const Msg *m) {
    Ent *e = &s->e[i];
    Trc *r = e->trc;
    if (!r) return;
    if (m->kind == M_USER) { /* the listeners (none in the campaign) */
        if (r->st == TRC_DORMANT && r->act_msg && m->id == r->act_msg) {
            if (!r->perm) trc_state(s, i, TRC_ACTIVE);
            return;
        }
        if (r->st == TRC_ACTIVE && r->deact_msg && m->id == r->deact_msg) {
            trc_state(s, i, TRC_DORMANT);
            return;
        }
        if (r->perm_msg && m->id == r->perm_msg) r->perm = 1;
        return;
    }
    if (m->kind != M_GROUP) return;
    if (r->st == TRC_DORMANT && m->id == MSGID_ACTIVATETARGETS) {
        if (group_match_ns(s, m, e, 0x60000u) && !r->perm) trc_state(s, i, TRC_ACTIVE);
        return;
    }
    if (r->st == TRC_ACTIVE && m->id == MSGID_DEACTIVATEGUNS) {
        if (group_match_ns(s, m, e, 0x60000u)) trc_state(s, i, TRC_DORMANT);
        return;
    }
    if (m->id == MSGID_DEACTIVATEGUNSPERMANENTLY && group_match_ns(s, m, e, 0x60000u)) { /* the root's */
        r->perm = 1;
        script_log(s, "%s: deactivated permanently", e->o->name);
    }
}
/* for these classes' timers: all count down, then the due ones fire in arming order to the current state */
static void rc_timers(EaglScript *s, float vb) {
    struct Due {
        uint32_t seq;
        int ent, which;
    } due[96];
    int nd = 0;
    EL_EACH(s, EL_RC, i) {
        Ent *e = &s->e[i];
        if (e->type == E_TRC && e->trc && e->trc->t_on) {
            Trc *r = e->trc;
            r->t = r->t - vb;
            if (!(0.0f < r->t) && nd < 96) {
                r->t_on = 0;
                due[nd++] = (struct Due){ r->t_seq, i, 0 };
            }
        } else if (e->type == E_PGEN && e->pg) {
            PGen *g = e->pg;
            if (g->ta_on) {
                g->ta = g->ta - vb;
                if (!(0.0f < g->ta) && nd < 96) {
                    g->ta_on = 0;
                    due[nd++] = (struct Due){ g->ta_seq, i, 1 };
                }
            }
            if (g->ti_on) {
                g->ti = g->ti - vb;
                if (!(0.0f < g->ti) && nd < 96) {
                    g->ti_on = 0;
                    due[nd++] = (struct Due){ g->ti_seq, i, 2 };
                }
            }
        }
    }
    for (int a = 1; a < nd; a++) {
        struct Due d = due[a];
        int b = a;
        while (b > 0 && due[b - 1].seq > d.seq) {
            due[b] = due[b - 1];
            b--;
        }
        due[b] = d;
    }
    for (int k = 0; k < nd; k++) {
        Ent *e = &s->e[due[k].ent];
        if (due[k].which == 0) {
            if (e->trc->st == TRC_ACTIVE) trc_cycle(s, due[k].ent);
        } /* (Dormant drops it) */
        else { /* 0x84 */
            PGen *g = e->pg;
            if (g->st == PG_ACTIVE) pg_fire(s, due[k].ent);
            else if (g->st == PG_IDLE)
                pg_state(s, due[k].ent, g->target < 0 && !g->path ? PG_DORMANT : PG_ACTIVE);
        }
    }
}

static void deliver(EaglScript *s, const Msg *m) {
    VP_T0();
    /* the bus's other handlers */
    if (m->kind == M_USER && s->user_hook) s->user_hook(s->user_ctx, m->id);
    VP_T(E_NTYPES + 1);
    for (int i = 0; i < s->n; i++) {
        Ent *e = &s->e[i];
#ifdef GERA_PROF
        if (g_vp_on && i) VP_T(s->e[i - 1].type);
#endif
        switch (e->type) {
            case E_BASIC: bt_msg(s, e, i, m); break;
            case E_CSOT: csot_msg(s, e, i, m); break;
            case E_CSO: io_msg(s, e, m); break;
            case E_LADDER: ladder_msg(s, e, i, m); break;
            case E_SPAWN: spawn_msg(s, e, m); break;
            case E_ETRIG:
                if (m->kind == M_USER) etrig_msg(s, i, m->id);
                break;
            case E_ENC: enc_msg(s, i, m->id); break;
            case E_GAG: gag_msg(s, e, m); break;
            /* (its soldier's gag waits: after the level's objects, below) */
            case E_SBE:
                /* an encounter's composite: its components registered their user-message handlers on the composite
                 * itself (TurnInvulnerabilityOn / OffMessage, the vehicle components', the SuicideMessage), so
                 * they hear every broadcast while the object exists, wreck included */
                if (m->kind == M_USER && e->binding == B_SCO && e->obj >= 0 && eagl_objects_alive(s->w, e->obj)) {
                    if (e->suicide && m->id == e->suicide)
                        sbe_sco_suicide(s, e, i);
                    else
                        eagl_objects_message(s->w, e->obj, m->id);
                }
                break;
            /* the listener: the AI's MaxLifetimeSpawns (+0x3208) = -1 */
            case E_SQUAD:
                if (m->kind == M_USER && e->disable_crc && m->id == e->disable_crc && e->ai) {
                    e->ai_life = -1;
                    script_log(s, "squad %s: DeactivateMultispawnMsg (lifetime spawns -1)", e->ename);
                }
                break;
            case E_TRIG: trig_msg(s, e, i, m); break;
            case E_GDC: gdc_msg(s, i, m); break;
            case E_PTRIG: ptrig_msg(s, e, m); break;
            case E_PAREA: /* user-message handlers: the last registration wins */
                if (m->kind == M_USER && e->deact_crc && m->id == e->deact_crc) {
                    e->pa_on = 0;
                    script_log(s, "%s disabled", e->o->name);
                } else if (m->kind == M_USER && e->act_crc && m->id == e->act_crc) {
                    e->pa_on = 1;
                    script_log(s, "%s enabled", e->o->name);
                }
                break;
            case E_PCOMP: pc_msg(s, i, m); break;
            case E_ACAM: acam_msg(s, i, m); break;
            case E_AOC: aobj_msg(s, i, m); break;
            case E_POWERUP: pu_msg(s, e, i, m); break;
            case E_TRC: trc_msg(s, i, m); break;
            case E_PGEN: pg_msg(s, i, m); break;
            case E_ACT:
                if (m->kind == M_USER && e->acls == A_WAITUSER && e->no_reset && m->id == e->umsg) e->received = 1;
                break;
            case E_ARENA:
                if (m->kind == M_USER && e->load_crc && m->id == e->load_crc) {
                    script_log(s, "%s: LoadMessage", e->o->name);
                    arena_enter(s, e, i);
                    break;
                }
                if (m->kind == M_GROUP && m->id == MSGID_COMPARTMENTDELETE &&
                    (m->arg == e->chunk[0] || m->arg == e->chunk[1] || m->arg == e->chunk[2]))
                    send_user(s, &e->unloaded, i);
                break;
            case E_AIRLOCK:
                if (m->kind == M_USER && e->load_crc && m->id == e->load_crc) {
                    script_log(s, "%s: LoadMessage", e->o->name);
                    airlock_enter(s, e, i);
                    break;
                }
                if (m->kind == M_GROUP && m->id == MSGID_COMPARTMENTDELETE &&
                    (uint32_t)m->arg == ((uint32_t)e->chunk[0] | 0x80000000u))
                    send_user(s, &e->unloaded, i);
                break;
        }
    }
    /* a soldier's gag waiting for a user message. The bus calls its listeners in the
     * order they registered (appends; the walk reads each node's next after its call, so one added during a
     * broadcast is reached too). The level's objects register as they are made at load (e.g. GagTrigger's factory); a
     * soldier's state machine and behaviours when its character is made (the AI's
     * behaviours), after the load. So soldiers hear a message after the level's objects - and a gag step that starts
     * waiting during the broadcast (Bond's PlayBond01 #7 'BondLoopEnd', after Intro_Gag_09 answered the same message
     * with 'Callibration_trans') still gets it. GERA approximation: the soldiers in .bpd order among themselves, not
     * their creation order; the placed objects' mech scripts (made with their objects at load) before them */
#ifdef GERA_PROF
    if (g_vp_on && s->n) VP_T(s->e[s->n - 1].type);
#endif
    mechs_deliver(s, m); /* (their scripts register when their objects are made) */
    VP_T(E_NTYPES);
    for (int i = 0; i < s->n; i++) {
        Ent *e = &s->e[i];
        if (e->type == E_SBE && m->kind == M_USER && e->npc && e->gdir >= 0 && s->dir[e->gdir].has_gag &&
            s->dir[e->gdir].wait && m->id == (uint32_t)s->dir[e->gdir].wait)
            d_advance(s, e->gdir);
    }
    VP_T(E_NTYPES + 1);
}

/* ---------------------------------------------------------------- TweakableExplodingMech
 * The script of a destructible placed object (the mechanic makes the CStaticObj, then this script,
 * then telegram 0x4e). Root (table: MSGID_Ping, MSGID_CommitSuicide
 * 0x4f / MSGID_NonVisDestructDirect, 0x92, 0x9a, 0x93, 0x4e), its
 * ActiveState (+0x24; table: 0x2e, BSEVENT_DAMAGE_STATE_CHANGED, 0x92
 * MSGID_CommitForcedDeath(Group / HearingGroup), MSGID_BlowUpOther01) and InactiveState
 * (+0x18c; table: nothing that acts). Timers (v-blanks): root +0x1b8 -> 0x9a (the
 * next particle), +0x1cc -> 0x93 (Dump), +0x1e0 -> 0x92 (the destroyed state). Offsets below are the root's unless
 * marked (A: ActiveState's). */
enum { MS_ACTIVE, MS_INACTIVE };
enum {
    MSGID_NONVISDESTRUCT = 3,
    MSGID_PING = 5,
    MSGID_IDIED = 28,
    MSGID_COMMITSUICIDE = 43,
    MSGID_BLOWUPOTHER01 = 78,
    MSGID_CREATEBROKENBYID = 99,
    MSGID_COMMITFORCEDDEATH = 126,
    MSGID_COMMITFORCEDDEATHGROUP = 127,
    MSGID_COMMITFORCEDDEATHHEARING = 130,
    MSGID_DETONATE = 255
};
typedef struct Mech {
    int used, obj, ent; /* its object, the instance's spawner entity (the sender of its messages) */
    const BpdObject *o; /* the instance (the script's flexprop, +0x20 -> +4) */
    int state;          /* the current state (MS_*) */
    /* +0x1b0 the particle index, +0x1b4 SwapDestroyedStateAfterParticle's countdown */
    int pidx, swap;
    int ph[20]; /* +0x2f4: the kept (infinite) systems of Particle_1.. (eagl_part handles, -1) */
    /* the timers */
    float t9a, t93, t92;
    uint8_t on9a, on93, on92;
    uint8_t killed;
    uint32_t suicide;                 /* +0x344: the SuicideMessage handler, 0 none */
    uint32_t explode_crc, attach_crc; /* A +0x150 / +0x15c: ExplodeMessage / AttachMessage */
    float hp;                         /* A [9] (root +0x48) */
    uint8_t by_shoot, by_melee, exploded, destroyed; /* A +0x28 / +0x29 / +0x2a / +0x14c */
    /* A +0x144 the attacker's world object, +0x148 its weapon type */
    int attacker;
    uint32_t wtype;
    float holder; /* the script's: its hit points as the original reads them */
    int perstate; /* the object's +0xec: HitPoints / (models - 1), 0 one model */
} Mech;

static void mech_log(EaglScript *s, const Mech *m, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void mech_log(EaglScript *s, const Mech *m, const char *fmt, ...) {
    if (!s->log) return;
    char b[384];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    script_log(s, "%s: %s", eagl_objects_name(s->w, m->obj), b);
}
static Mech *mech_of(const EaglScript *s, int obj) {
    if (!s->obj_mech || obj < 0 || obj >= s->nobj_mech || s->obj_mech[obj] < 0) return NULL;
    Mech *m = &s->mech[s->obj_mech[obj]];
    return m->used ? m : NULL;
}
/* a group of the receiver's and the sender's in the namespace (both non-empty) */
static int ns_common(const List *r, const List *sg, uint32_t ns) {
    for (uint32_t i = 0; i < r->n; i++) {
        uint32_t g = list_item(r, i);
        if ((int32_t)g >> 16 != (int32_t)ns >> 16) continue;
        for (uint32_t k = 0; k < sg->n; k++)
            if (list_item(sg, k) == g) return 1;
    }
    return 0;
}
static const List *mech_groups(EaglScript *s, const Mech *m) {
    return &s->e[m->ent].group;
}

/* ---- AnimatedCameraMech. The
 * spawner's object is the camera rig (its ChildType .crp); the controller's states:
 *  - root: Init (+0xc8 bit 0 = StartEnabled), Enter (the .mvd on the object's mover,
 *    collision off; StateMove with StartMotionOnCreation, else StateWait). Its
 *    table: MSGID_Enable / MSGID_Disable (the object's group), 0x85 (the object destroyed), MSGID_CommitSuicide /
 * MSGID_DestroySelf (from a sender sharing a group
 *    of namespace 6 or 1; SendMessageOnDeath -> MSGID_IDied; then 0x85 to itself);
 *  - StateWait: MSGID_Activate for its group while enabled (+0xc4 = the sender) -> StateMove;
 *  - StateMove: Enter, Exit; MSGID_Deactivate and the mover's 0xc2
 *    StateStopped;
 *  - StateStopped: Enter: Behavior 2 -> StateWait, else StateDie.
 * MSGID_DestroySelf has no number in the bus's table, so no group message can carry it. */
enum { ACM_WAIT, ACM_MOVE, ACM_STOPPED, ACM_DIE };
static const char *const ACM_NAME[] = { "StateWait", "StateMove", "StateStopped", "StateDie" };
void eagl_script_set_cam_host(EaglScript *s, const EaglCamHost *h) {
    if (s) {
        s->has_ch = h != NULL;
        if (h) s->ch = *h;
    }
}
void eagl_script_set_animobj_host(EaglScript *s, const EaglAnimObjHost *h) {
    if (s) {
        s->has_aoh = h != NULL;
        if (h) s->aoh = *h;
    }
}
void eagl_script_set_pgen_host(EaglScript *s, const EaglPgenHost *h) {
    if (s) {
        s->has_pgh = h != NULL;
        if (h) s->pgh = *h;
    }
}

/* ---- eBinding_AnimatedMech: BasicAnimatedObject (1_40's commando ropes).
 * The instance is its own spawner (TriggerClass StartByIdObject); its creation makes a CAnimObject
 * (the host's, eagl_chars_animobj_new) and the instance class's script, whose Enter plays the
 * AnimGraph. The script's table (map, built at start-up): MSGID_CommitSuicide / MSGID_DestroySelf
 * -> (a sender sharing one of its creation groups, on the telegram's +8: a sender-less
 * group message is ignored), 0x4f -> (the soldier cap's removal: only the soldier list gets it, so
 * never here), BasicAnimatedMechTimer ->. MSGID_DestroySelf has no number in the bus's table: no group message
 * carries it. */
static void bao_create(EaglScript *s, Ent *e) { /* then */
    e->bao_dead = 0;
    e->bao_t_on = 0;
    const char *crp = field_str(s, e->o, "ChildType"), *ag = field_str(s, e->o, "AnimGraph");
    e->bao_h = s->has_aoh && s->aoh.create ? s->aoh.create(s->aoh.ctx, e->o->name, crp, e->o->pos, e->o->rot, ag) : -1;
    script_log(s, "%s created (%s): CAnimObject %s, AnimGraph %s%s", e->o->name, field_str(s, e->o, "TriggerClass"),
               crp, ag, e->bao_h < 0 ? " (no object made)" : "");
}
static void bao_kill(EaglScript *s, Ent *e, const char *why) {
    if (e->bao_h >= 0 && s->has_aoh && s->aoh.destroy) s->aoh.destroy(s->aoh.ctx, e->bao_h);
    if (e->bao_h >= 0) script_log(s, "%s: its CAnimObject destroyed (%s)", e->o->name, why);
    e->bao_h = -1;
    e->bao_t_on = 0;
    /* 0x1da to the spawner (the child unlinked): the 0x50 already did it */
}
static int bao_msg(EaglScript *s, Ent *e, const Msg *m) {
    if (e->bao_h < 0 || e->bao_dead || m->kind != M_GROUP || m->id != MSGID_COMMITSUICIDE) return 0;
    if (m->sender < 0 || !ns_common(&e->group, &s->e[m->sender].group, 0x10000)) return 0;
    /* once (+0x24); 0x50 to the instance's spawner (ChildCreatedState: the
     * re-arm, as a composite's SuicideMessage), MSGID_ISuicided from itself (its only static receiver is
     * BroadcastZone's table), then the BasicAnimatedMechTimer in 3.0 v-blanks */
    e->bao_dead = 1;
    script_log(s, "%s: MSGID_CommitSuicide from %s", e->o->name, s->e[m->sender].o->name);
    spawn_rearm(s, e, "0x50 from its BasicAnimatedObject");
    broadcast(s, M_GROUP, MSGID_ISUICIDED, (int)(e - s->e), 0);
    e->bao_t = 3.0f;
    e->bao_t_on = 1;
    return 1;
}
/* ---- BasicNeutralObject (the child's script:; pool). Its table (filled at start-up):
 *  - MSGID_Ping ->: from a shared group, telegram 0x225 to the sender;
 *  - MSGID_CommitSuicide ->: from a shared group (the sender's groups, or a sender-less message's own
 *    group), telegram 0x50 to the instance's spawner (ChildCreatedState: the child unlinked, count++,
 *    CreateGroupByIdState), then: the object destroyed (its 0x1da finds the child unlinked);
 *  - 0x4f -> (the same without the group test: the soldier cap's removal, sent to the soldier list only);
 *  - MSGID_CommitForcedDeath / ...Group / ...HearingGroup ->: from a shared group, MSGID_IDied from the
 *    object, then.
 * Campaign data (tools survey): only MSGID_CommitSuicide reaches one, from the BasicTriggers that hide the
 * blooms / glows / water of 1_3, 1_10, 1_21, 1_40, 1_41, 1_80, 1_81 and from 1_91's RR_RodLock_01..06 (their
 * OnActivate: the hacked lock's green NXA_GreenRadiationMarker goes). No Ping, 0x4f or CommitForcedDeath* sender shares
 * a group with one, so those rows are not ported. */
static int bno_msg(EaglScript *s, Ent *e, const Msg *m) {
    if (m->kind != M_GROUP || m->id != MSGID_COMMITSUICIDE || !group_match(s, m, e)) return 0;
    script_log(s, "%s: MSGID_CommitSuicide from %s", e->o->name,
               m->sender >= 0 ? s->e[m->sender].o->name : "(its group)");
    spawn_rearm(s, e, "0x50 from its BasicNeutralObject");
    return 1;
}
static void acm_move_enter(EaglScript *s, Ent *e) {
    if (e->acm_flash_b) script_log(s, "%s: ScreenFlashBegining: not ported", e->o->name);
    if (e->acm_lb)
        eagl_hud_letterbox(1);
    else {
        e->acm_saved = (uint8_t)eagl_hud_on();
        eagl_hud_set_on(0);
    } /* 0 */
    /* the motion played to its end (Behavior 3: looping), done message 0xc2 */
    eagl_objects_motion_play(s->w, e->obj, 0, e->acm_beh == 3 ? 0 : 0x7fffffff, 0xc2,
                             field_int(s, e->o, "CumulativeTransformation", 0) & 0xff,
                             field_int(s, e->o, "MotionIsPlayerRelative", 0) & 0xff);
    uint32_t fn = 0;
    const uint8_t *fvd = eagl_objects_fvd(s->w, e->obj, &fn);
    script_log(s, "%s: StateMove: the camera on %s (motion %s%s), %s%s, LetterBox %d", e->o->name,
               eagl_objects_name(s->w, e->obj), eagl_objects_has_motion(s->w, e->obj) ? "found" : "missing",
               e->acm_beh == 3 ? ", looping" : "", e->acm_movie ? "movie camera" : "the player's FOV",
               fvd ? " and its .fvd" : "", e->acm_lb);
    /* FOV / near kept, NoCameraSheer, the .fvd, UseMovieCamera */
    if (s->has_ch && s->ch.attach)
        s->ch.attach(s->ch.ctx, e->obj, e->acm_movie, e->acm_fov, e->acm_clip, e->acm_nosheer, fvd, fn);
    if (s->has_ch && s->ch.lock) s->ch.lock(s->ch.ctx, 1);
}
static void acm_move_exit(EaglScript *s, Ent *e) {
    if (e->acm_flash_e) script_log(s, "%s: ScreenFlashEnd: not ported", e->o->name);
    if (s->has_ch && s->ch.lock) s->ch.lock(s->ch.ctx, 0);
    if (s->has_ch && s->ch.detach) s->ch.detach(s->ch.ctx, e->acm_nosheer); /* FOV, near, shear back */
    if (e->acm_lb)
        eagl_hud_letterbox(0);
    else
        eagl_hud_set_on(e->acm_saved);
    script_log(s, "%s: StateMove ends: the camera back", e->o->name);
}
static void acm_goto(EaglScript *s, Ent *e, int st) {
    for (;;) {
        if (e->acm_st == ACM_MOVE) acm_move_exit(s, e);
        e->acm_st = st;
        script_log(s, "%s %s", e->o->name, ACM_NAME[st]);
        if (st == ACM_MOVE) {
            acm_move_enter(s, e);
            return;
        }
        if (st != ACM_STOPPED) return;
        st = e->acm_beh == 2 ? ACM_WAIT : ACM_DIE;
    }
}
static void acm_create(EaglScript *s, Ent *e) {
    e->acm_en = (field_int(s, e->o, "StartEnabled", 0) & 0xff) != 0;
    e->acm_st = -1;
    eagl_objects_motion_set(s->w, e->obj);
    eagl_objects_set_filter(s->w, e->obj, 0xff);
    if (!eagl_objects_has_motion(s->w, e->obj))
        script_log(s, "%s: its motion (%s as .mvd) is not in level.viv", e->o->name, field_str(s, e->o, "AnmFile"));
    acm_goto(s, e, e->acm_onc ? ACM_MOVE : ACM_WAIT);
}
static void acm_destroyed(EaglScript *s, Ent *e) {
    /* GERA: a rig destroyed while it holds the camera gives it back (the original's controller goes without its Exit)
     */
    if (e->acm_st == ACM_MOVE) {
        script_log(s, "%s destroyed in StateMove: the camera given back (GERA)", e->o->name);
        acm_move_exit(s, e);
    }
    e->acm_st = -1;
}
static void acm_msg(EaglScript *s, Ent *e, const Msg *m) {
    if (m->kind != M_GROUP || e->acm_st < 0) return;
    if (e->acm_st == ACM_WAIT && m->id == MSGID_ACTIVATE) {
        if (group_match(s, m, e) && e->acm_en) acm_goto(s, e, ACM_MOVE);
        return;
    }
    if (e->acm_st == ACM_MOVE && (m->id == MSGID_DEACTIVATE || m->id == 0xc2)) { /* (its group) */
        if (m->id == 0xc2 || group_match(s, m, e)) acm_goto(s, e, ACM_STOPPED);
        return;
    }
    if (m->id == MSGID_ENABLE && group_match(s, m, e))
        e->acm_en = 1;
    else if (m->id == MSGID_DISABLE && group_match(s, m, e))
        e->acm_en = 0;
    else if (m->id == MSGID_COMMITSUICIDE && m->sender >= 0 &&
             (ns_common(&e->group, &s->e[m->sender].group, 0x60000) ||
              ns_common(&e->group, &s->e[m->sender].group, 0x10000))) {
        if (e->acm_death_msg) broadcast(s, M_GROUP, MSGID_IDIED, (int)(e - s->e), 0);
        spawn_destroy(s, e, "MSGID_CommitSuicide (0x85)");
    }
}
static int sender_ns(EaglScript *s, const Mech *m, const Msg *g, uint32_t ns) {
    return g->sender >= 0 && ns_common(mech_groups(s, m), &s->e[g->sender].group, ns);
}
static void timer_set(float *t, uint8_t *on, float v) {
    *t = v;
    *on = 1;
} /* (a running timer is reset) */

/* (CommitSuicide, NonVisDestructDirect, the SuicideMessage): the kept systems stopped, then
 * the object destroyed and its spawner told (0x1da: ChildDied) */
static void mech_free(EaglScript *s, Mech *m) {
    if (s->obj_mech && m->obj < s->nobj_mech) s->obj_mech[m->obj] = -1;
    m->used = 0;
}
static void mech_kill(EaglScript *s, Mech *m, const char *why) {
    if (m->killed) return;
    m->killed = 1;
    for (int k = 0; k < 20; k++)
        if (m->ph[k] >= 0) {
            if (s->parts) eagl_parts_stop(s->parts, m->ph[k]);
            m->ph[k] = -1;
        }
    mech_log(s, m, "destroyed (%s)", why);
    int obj = m->obj, ent = s->obj_ent && obj < s->nobj_mech ? s->obj_ent[obj] : -1;
    mech_free(s, m);
    if (ent >= 0 && s->e[ent].type == E_SPAWN && s->e[ent].obj == obj && s->e[ent].sstate == SS_CREATED) {
        spawn_destroy(s, &s->e[ent], why);
        s->e[ent].sstate = SS_NOCHILD; /* 0x1da ->: unlinked only; the spawner stays in ChildCreatedState */
    } else
        eagl_objects_set_alive(s->w, obj, 0);
}

/* Particle_<pidx> at the object's matrix, OrientEmitter facing the camera
 * an infinite one is kept in +0x2f0 + 4 pidx */
static void mech_particle(EaglScript *s, Mech *m) {
    char f[24];
    snprintf(f, sizeof(f), "Particle_%u", (unsigned)m->pidx);
    int inf = 0, h = part_new(s, eagl_objects_name(s->w, m->obj), field_str(s, m->o, f), &inf, NULL);
    int slot = m->pidx - 1;
    if (h < 0) {
        if (slot >= 0 && slot < 20) m->ph[slot] = -1;
        return;
    }
    float M[16];
    eagl_objects_matrix(s->w, m->obj, M);
    eagl_parts_set_matrix(s->parts, h, M);
    if (s->has_cam)
        eagl_parts_orient(s->parts, h, s->cam);
    else if (s->has_player)
        eagl_parts_orient(s->parts, h, s->player);
    if (slot >= 0 && slot < 20) m->ph[slot] = inf ? h : -1;
}
/* "Delay<k>" seconds x 60 v-blanks, 1.0 when 0 */
static float mech_delay(EaglScript *s, const Mech *m, int k) {
    char f[24];
    snprintf(f, sizeof(f), "Delay%u", (unsigned)k);
    float d = field_float(s, m->o, f, 0.0f);
    return d == 0.0f ? 1.0f : d * 60.0f;
}
static int mech_use(EaglScript *s, const Mech *m, int k) {
    char f[24];
    snprintf(f, sizeof(f), "UseParticle_%u", (unsigned)k);
    return (field_int(s, m->o, f, 0) & 0xff) != 0;
}

/* the blast. Per local player (one here): the rumble by distance (ShakeIntensity 2 within 20 m / 10
 * m, 3 within 30 / 20 / 10 m: stubbed), then the record: centre = the instance's position, radius
 * Radius, inner 1.0 (the ctor's), damage Damage, type 0x15, owner the attacker (A +0x144), +0x3c 1, +0x3d
 * ExertForceOnExplode (read by nothing), +0x40 the weapon type, the object itself skipped (+0x48); with
 * UsePlayerExplosionSettings first every target but the player (+0x4c 1), then only the player (2) with
 * PlayerExplosionDamage / PlayerExplosionRadius. does nothing below damage 1e-7. */
static void mech_blast(EaglScript *s, Mech *m) {
    int shake = field_int(s, m->o, "ShakeIntensity", 0);
    if (shake >= 2 && s->has_player) {
        float d[3] = { s->player[0] - m->o->pos[0], s->player[1] - m->o->pos[1], s->player[2] - m->o->pos[2] };
        float dist = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (dist <= (shake == 2 ? 20.0f : 30.0f))
            LOG_MECH_ONCE(s, "mechanic: the explosion's rumble is stubbed");
    }
    EaglExplosion e;
    memset(&e, 0, sizeof(e));
    memcpy(e.center, m->o->pos, 12);
    e.radius = field_float(s, m->o, "Radius", 0.0f);
    e.inner = 1.0f;
    e.damage = field_float(s, m->o, "Damage", 0.0f);
    e.veh_mult = 1.0f;
    e.type = 0x15;
    e.owner = m->attacker;
    e.x3d = (uint8_t)(field_int(s, m->o, "ExertForceOnExplode", 0) & 0xff);
    e.wtype = m->wtype;
    e.no_light = 0;
    e.ignore_obj1 = m->obj + 1;
    e.only = 0;
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 0 && (field_int(s, m->o, "UsePlayerExplosionSettings", 0) & 0xff)) {
            e.only = 1;
            if (e.damage > 1.0000000116860974e-07f) {
                mech_log(s, m, "blast at (%.2f %.2f %.2f): radius %.2f, damage %.1f, not the player", e.center[0],
                         e.center[1], e.center[2], e.radius, e.damage);
                if (s->has_mh && s->mh.explode) s->mh.explode(s->mh.ctx, &e);
            }
            e.only = 2;
            e.damage = field_float(s, m->o, "PlayerExplosionDamage", 0.0f);
            e.radius = field_float(s, m->o, "PlayerExplosionRadius", 0.0f);
        } else if (pass == 1)
            break;
        if (e.damage > 1.0000000116860974e-07f) {
            mech_log(s, m, "blast at (%.2f %.2f %.2f): radius %.2f, damage %.1f%s", e.center[0], e.center[1],
                     e.center[2], e.radius, e.damage, e.only == 2 ? ", the player only" : "");
            if (s->has_mh && s->mh.explode) s->mh.explode(s->mh.ctx, &e);
        }
        break;
    }
}
/* (0x9a): the particle, the destroyed state once the countdown is 0 (0x92 one v-blank later), the next
 * index; its Delay (when used) starts the next 0x9a. The countdown drops by 2 per particle (as the code does) */
static void mech_next_particle(EaglScript *s, Mech *m) {
    mech_particle(s, m);
    if (m->swap == 0) timer_set(&m->t92, &m->on92, 1.0f);
    m->pidx++;
    m->swap--;
    if (mech_use(s, m, m->pidx)) {
        float d = mech_delay(s, m, m->pidx);
        m->swap--;
        timer_set(&m->t9a, &m->on9a, d);
    }
}
/* the explosion (once: A +0x2a) */
static void mech_explode(EaglScript *s, Mech *m, const char *why) {
    if (m->exploded || m->state != MS_ACTIVE) return;
    m->exploded = 1;
    mech_log(s, m, "explodes (%s)", why);
    float p[3];
    eagl_objects_pos(s->w, m->obj, p);
    au_play(s, (uint32_t)field_int(s, m->o, "ObjSound", 0), p);
    if (s->mdepth < 24) {
        s->mdepth++;
        mech_blast(s, m);
        s->mdepth--;
    } else
        mech_log(s, m, "blast skipped (chain deeper than 24)");
    if (!m->used) return;               /* (the blast's own chain destroyed it) */
    timer_set(&m->t93, &m->on93, 1.0f); /* 0x93: Dump */
    const char *ng = field_str(s, m->o, "TurnOffNodeGroup");
    if (ng[0]) {
        int n = eagl_nodes_group_off(eagl_crc32(ng));
        mech_log(s, m, "node group %s off (%d nodes)", ng, n);
    }
    int use1 = mech_use(s, m, 1);
    if (m->swap == 0 || !use1) {
        timer_set(&m->t92, &m->on92, 1.0f);
        if (!use1) return;
    }
    m->pidx = 1;
    float d = mech_delay(s, m, 1);
    m->swap--;
    timer_set(&m->t9a, &m->on9a, d);
}
static void mech_create(EaglScript *s, int obj, int ent, const Mech *from);
/* (0x92): the destroyed state */
static void mech_destroyed(EaglScript *s, Mech *m) {
    if (m->state != MS_ACTIVE) return;
    List l = flist(s, m->o, "OnDestroyedMessages"); /* group messages from the script */
    send_group(s, &l, m->ent);
    if (!m->used) return;
    l = flist(s, m->o, "OnDestroyUserMessages");
    send_user(s, &l, m->ent);
    if (!m->used) return;
    m->destroyed = 1;
    s->blow_attacker = m->attacker;
    s->blow_wtype = m->wtype;
    s->has_blow = 1;
    broadcast(s, M_GROUP, MSGID_BLOWUPOTHER01, m->ent, 0); /* (with {+0x144, +0x148}) */
    s->has_blow = 0;
    if (!m->used) return;
    broadcast(s, M_GROUP, MSGID_IDIED, m->ent, 0);
    { /* its spawner's ChildCreatedState: IDied from its child releases it (count 0: ChildDied) */
        int e = s->obj_ent && m->obj < s->nobj_mech ? s->obj_ent[m->obj] : -1;
        if (e >= 0 && s->e[e].type == E_SPAWN && s->e[e].obj == m->obj && s->e[e].sstate == SS_CREATED) {
            s->e[e].sstate = SS_DEAD;
            script_log(s, "%s: its spawner lets go of it (MSGID_IDied)", s->e[e].o->name);
        }
    }
    if (!m->used) return;
    broadcast(s, M_GROUP, MSGID_CREATEBROKENBYID, m->ent, 0); /* (no handler in the executable) */
    broadcast(s, M_GROUP, MSGID_DETONATE, m->ent, 0);         /* (no handler in the executable) */
    if (!m->used) return;
    eagl_objects_set_visible(s->w, m->obj, 0);
    eagl_objects_set_filter(s->w, m->obj, 0xff);
    if (!(field_int(s, m->o, "UseDestroyedState", 0) & 0xff)) {
        mech_log(s, m, "destroyed state: hidden");
        return;
    }
    int tw = eagl_objects_twin(s->w, m->obj);
    if (tw < 0) {
        mech_log(s, m, "destroyed state: hidden (no ChildTypeDestroyed object: %s)",
                 field_str(s, m->o, "ChildTypeDestroyed"));
        return;
    }
    /* with the record {2, +0x2f4 x 20, +0x1b0}: the ChildTypeDestroyed object and its script */
    Mech rec = *m;
    int obj = m->obj;
    mech_log(s, m, "destroyed state: replaced by %s", eagl_objects_name(s->w, tw));
    eagl_objects_set_alive(s->w, tw, 1);
    mech_create(s, tw, m->ent, &rec);
    m = mech_of(s, obj);
    if (m) {
        m->killed = 1;
        mech_free(s, m);
    } /* no ChildDied */
    eagl_objects_set_alive(s->w, obj, 0);
}
/* the damage telegram */
static void mech_damage(EaglScript *s, Mech *m, const EaglObjHit *h) {
    if (m->state != MS_ACTIVE) return;
    au_play(s, (uint32_t)field_int(s, m->o, "ImpactSound", 0), h->pos); /* at +0x30 */
    uint32_t ip = (uint32_t)field_int(s, m->o, "ImpactParticles", 0);
    if (ip && s->has_mh && s->mh.impact_fx) s->mh.impact_fx(s->mh.ctx, ip, h->pos, h->n);
    m->attacker = h->attacker;
    m->wtype = h->wtype;
    if (!m->by_shoot) {
        mech_log(s, m, "hit for %.1f (not DestroyByShooting)", h->damage);
        return;
    }
    m->holder = m->hp < 0.0f ? 0.0f : m->hp; /* (the hit points before this hit) */
    float k = (field_int(s, m->o, "UseVehicleDamageModifier", 0) & 0xff) ? h->veh : 1.0f;
    m->hp = m->hp - h->damage * k;
    mech_log(s, m, "hit for %.1f (type %d, zone %d): hit points %.1f", h->damage * k, h->type, h->zone, m->hp);
    if (m->hp <= 0.0f) mech_explode(s, m, "hit points 0");
    /* an attacker with a handler and a weapon type (+0x148): WeaponScoringEvent {1, the type} to it
     * (the player's: a hit) */
    if (h->attacker == EAGL_OWNER_PLAYER && h->wtype) eagl_stats_weapon_event(0, h->wtype, 1);
}
/* BSEVENT_DAMAGE_STATE_CHANGED: DamageSound at the object, ParticlesOnSwitchStates at its matrix
 * (OrientEmitter facing the camera; an infinite one is refused and deleted: "not supported on Particle Area Triggers")
 */
static void mech_state_changed(EaglScript *s, Mech *m) {
    if (m->state != MS_ACTIVE) return;
    float p[3];
    eagl_objects_pos(s->w, m->obj, p);
    mech_log(s, m, "damage state %d", eagl_objects_model(s->w, m->obj));
    au_play(s, (uint32_t)field_int(s, m->o, "DamageSound", 0), p);
    List l = fpaths(s, m->o, "ParticlesOnSwitchStates");
    float M[16];
    eagl_objects_matrix(s->w, m->obj, M);
    for (uint32_t k = 0; k < l.n; k++) {
        int inf = 0, h = part_new(s, eagl_objects_name(s->w, m->obj), pool_str(s, list_item(&l, k)), &inf, NULL);
        if (h < 0) continue;
        eagl_parts_set_matrix(s->parts, h, M);
        if (s->has_cam) eagl_parts_orient(s->parts, h, s->cam);
        if (inf) {
            script_log(s, "WARNING: Infinite lifetime particles are not supported on Particle Area Triggers!");
            eagl_parts_kill(s->parts, h);
        }
    }
}
/* Active Enter: ExplodeMessage ->, AttachMessage ->; +0x14c = 0 */
static void mech_enter_active(EaglScript *s, Mech *m) {
    m->state = MS_ACTIVE;
    m->destroyed = 0;
    m->explode_crc = field_crc(s, m->o, "ExplodeMessage");
    m->attach_crc = field_crc(s, m->o, "AttachMessage");
}
/* Inactive Enter: the particle sequence goes on from the next index */
static void mech_enter_inactive(EaglScript *s, Mech *m) {
    m->state = MS_INACTIVE;
    m->pidx++;
    if (mech_use(s, m, m->pidx)) timer_set(&m->t9a, &m->on9a, mech_delay(s, m, m->pidx));
}
/* the object is created with its script: root, root Enter, then 0x4e;
 * from: the destroyed object's record {2, its particles, its index} */
static void mech_create(EaglScript *s, int obj, int ent, const Mech *from) {
    if (!s->obj_mech || obj < 0 || obj >= s->nobj_mech) return;
    const BpdObject *o = &s->b->obj[eagl_objects_inst(s->w, obj)];
    int k = s->obj_mech[obj];
    if (k < 0) {
        for (k = 0; k < s->nmech; k++)
            if (!s->mech[k].used) break;
        if (k == s->nmech) {
            if (s->nmech == s->capmech) {
                int c = s->capmech ? s->capmech * 2 : 64;
                Mech *n = realloc(s->mech, c * sizeof(Mech));
                if (!n) return;
                s->mech = n;
                s->capmech = c;
            }
            s->nmech++;
        }
    }
    Mech *m = &s->mech[k];
    memset(m, 0, sizeof(*m));
    m->used = 1;
    m->obj = obj;
    m->ent = ent;
    m->o = o;
    m->attacker = -1;
    for (int i = 0; i < 20; i++) m->ph[i] = -1;
    s->obj_mech[obj] = k;
    /* the script's hit points (+0x14) = HitPoints; the object's +0xec = HitPoints / (models - 1) */
    m->holder = (float)field_int(s, o, "HitPoints", 0);
    int nm = eagl_objects_models(s->w, obj);
    m->perstate = nm > 1 ? (int)m->holder / (nm - 1) : 0;
    /* HasCollision, AISeeThrough (0x25 unless 0xff), AIObstacleAvoid (+0x1bd),
     * the countdown = SwapDestroyedStateAfterParticle, Dump (+0x1f4) */
    if (!(field_int(s, o, "HasCollision", 0) & 0xff))
        eagl_objects_set_filter(s->w, obj, 0xff);
    else {
        if ((field_int(s, o, "AISeeThrough", 0) & 0xff) && eagl_objects_filter(s->w, obj) != 0xff)
            eagl_objects_set_filter(s->w, obj, 0x25);
        /* the NPCs steer around it */
        if (field_int(s, o, "AIObstacleAvoid", 0) & 0xff) eagl_objects_set_avoid(s->w, obj);
    }
    m->swap = field_int(s, o, "SwapDestroyedStateAfterParticle", 0);
    m->suicide = field_crc(s, o, "SuicideMessage");
    if (from) {                                     /* record type 2 */
        if (!(field_int(s, o, "DestroyedStateHasCollision", 0) & 0xff)) eagl_objects_set_filter(s->w, obj, 0xff);
        memcpy(m->ph, from->ph, sizeof(m->ph));
        m->pidx = from->pidx;
        m->swap = -1;
        mech_log(s, m, "created destroyed (InactiveState)");
        mech_enter_inactive(s, m);
        return;
    }
    m->hp = (float)field_int(s, o, "HitPoints", 0);
    m->by_shoot = (field_int(s, o, "DestroyByShooting", 0) & 0xff) != 0;
    m->by_melee = (field_int(s, o, "DestroyByMelee", 0) & 0xff) != 0;
    mech_enter_active(s, m);
}
/* the bus */
static void mech_msg(EaglScript *s, Mech *m, const Msg *g) {
    if (g->kind == M_USER) {
        if (m->suicide && g->id == m->suicide) {
            mech_kill(s, m, "SuicideMessage");
            return;
        }
        if (m->state != MS_ACTIVE) return;
        if (m->explode_crc && g->id == m->explode_crc) {
            mech_explode(s, m, "ExplodeMessage");
            return;
        }
        if (m->attach_crc && g->id == m->attach_crc) { /* {AttachLinkMessage, its object} out */
            uint32_t link = field_crc(s, m->o, "AttachLinkMessage");
            mech_log(s, m, "AttachMessage: sends its AttachLinkMessage with itself");
            if (link) aobj_link(s, link, m->obj);
        }
        return;
    }
    switch (g->id) {
        case MSGID_PING: /* the reply 0x225 to the sender */
            if (sender_ns(s, m, g, 0x10000) || sender_ns(s, m, g, 0x60000))
                mech_log(s, m, "MSGID_Ping: the reply 0x225 (not ported)");
            return;
        case MSGID_COMMITSUICIDE: /* (the suicide handler unregistered) */
            if (sender_ns(s, m, g, 0x10000)) {
                m->suicide = 0;
                mech_kill(s, m, "MSGID_CommitSuicide");
            }
            return;
        case MSGID_NONVISDESTRUCT:
            if (sender_ns(s, m, g, 0x10000)) mech_kill(s, m, "MSGID_NonVisDestructDirect");
            return;
    }
    if (m->state != MS_ACTIVE) return;
    switch (g->id) {
        case MSGID_COMMITFORCEDDEATH:
        case MSGID_COMMITFORCEDDEATHGROUP:
        case MSGID_COMMITFORCEDDEATHHEARING:
            if (sender_ns(s, m, g, 0x10000))
                mech_explode(s, m,
                             g->id == MSGID_COMMITFORCEDDEATH ? "MSGID_CommitForcedDeath"
                                                              : "MSGID_CommitForcedDeath(Hearing)Group");
            return;
        case MSGID_BLOWUPOTHER01:
            if (!m->destroyed && sender_ns(s, m, g, 0x40000) && s->has_blow) {
                m->attacker = s->blow_attacker;
                m->wtype = s->blow_wtype;
                mech_explode(s, m, "MSGID_BlowUpOther01");
            }
            return;
    }
}
static void mechs_deliver(EaglScript *s, const Msg *g) {
    for (int k = 0; k < s->nmech; k++)
        if (s->mech[k].used) mech_msg(s, &s->mech[k], g);
}
/* the timers */
static void mechs_timers(EaglScript *s, float vb) {
    for (int k = 0; k < s->nmech; k++) {
        Mech *m = &s->mech[k];
        int obj = m->obj;
        /* root 0x9a */
        if (m->used && m->on9a && !((m->t9a -= vb) > 0.0f)) {
            m->on9a = 0;
            mech_next_particle(s, m);
        }
        m = mech_of(s, obj);
        if (m && m->on93 && !((m->t93 -= vb) > 0.0f)) { /* root 0x93:, Dump */
            m->on93 = 0;
            if (field_str(s, m->o, "Dump")[0])
                mech_log(s, m, "Dump %s (the dump object: not ported)", field_str(s, m->o, "Dump"));
        }
        m = mech_of(s, obj);
        /* 0x92 */
        if (m && m->on92 && !((m->t92 -= vb) > 0.0f)) {
            m->on92 = 0;
            mech_destroyed(s, m);
        }
    }
}

void eagl_script_set_mech_host(EaglScript *s, const EaglMechHost *h) {
    if (s) {
        if (h) s->mh = *h;
        s->has_mh = h != NULL;
    }
}
int eagl_script_obj_script(const EaglScript *s, int obj) {
    return s && mech_of(s, obj) != NULL;
}
int eagl_script_obj_melee(const EaglScript *s, int obj) {
    const Mech *m = s ? mech_of(s, obj) : NULL;
    return m && (field_int(s, m->o, "DestroyByMelee", 0) & 0xff) != 0; /* on the script's flexprop */
}
/* ---- AnimatedMovingMech (the factory, pool).
 * The spawner's object is the moving part (its ChildType .crp; the definition's lfc Motion is the object's mover's
 * motion, eagl_obj.c). The controller (vtables: root, StateWait, StateMove, StateStopped
 * StateDie; the tables are filled at start-up):
 *  -: SuicideMessage -> (a root handler); the original puts it in the eye-power map under
 *    its EyePowerGroup (or a fresh counter) when EyePowerSensitive: value [0] = itself;
 *  - root Init: +0xd4 bit 0 StartEnabled, bit 0x10 SendMessageWhenAnimationDone, +0xe0 Behavior, +0xe4
 *    (float)HitPoints, +0xe9 CanBeDestroyed;
 *  - root Enter: +0xd8 the object, its mover paused; HasCollision 0 ->, else
 *    AISeeThrough (0x25 unless 0xff) and AIObstacleAvoid (+0x1bd); UserPlayAnimationMessage and
 *    EndMovingSoundMessage (both ->: a new .mvd from the message's payload; empty on every campaign level);
 *    StateMove with StartMotionOnCreation, else StateWait;
 *  - root table: MSGID_Enable / MSGID_Disable, MSGID_Ping (0x225 to
 *    a sender sharing a group of namespace 1 or 6), 0x85, MSGID_CommitSuicide / MSGID_DestroySelf (from a sender
 * sharing a group of namespace 6 or 1: SendMessageOnDeath -> MSGID_IDied, then 0x85 in 3 v-blanks
 *    once), 0x2e, the sound timers' events (pause, resume, stop);
 *  - StateWait: MSGID_Activate in its group while enabled (+0xd0 = the message's +0x10,
 *    +0xdc = the sender, telegram 0xc4 to the sender) -> StateMove; its Enter registers ActivateMessage: while enabled,
 * +0xd0 = 0 -> StateMove;
 *  - StateMove: Enter registers UserResumeAnimationMessage and
 *    UserPauseAnimationMessage, then: the motion played (keys 0 .. end, Behavior 3 a loop,
 *    done message 0xc2) and the moving sound started; Exit; MSGID_Deactivate in its group
 *    -> StateMove again (Exit, then Enter: the motion from key 0); 0xc2 -> StateStopped, then
 *    UserAnimationDoneMessage to all with SendMessageWhenAnimationDone; 0xc3;
 *  - StateStopped Enter: Behavior 2 -> StateWait, 1 -> StateDie (nothing), else SendMessageOnDeath ->
 *    MSGID_IDied and 0x85 in 3 v-blanks once.
 * The moving sound (MovingSound, attached to the object:; "none" or 0 is none), unless
 * WaitForEndMovingSoundMessageInstead (0 everywhere): with EndMovingSoundTimerSeconds > 0 a timer (seconds x 59.94
 * v-blanks) ends it: the pause timer first when 0 < PauseSoundTimerSeconds < ResumeSoundTimerSeconds < the end;
 * otherwise StateMove's Exit ends it (and only then telegrams 0xc5 to the activating sender). Ending it:
 * the sound stopped, EndMovingSound played on the object. The destructor stops the sound and the timers. */
static const void *obj_key(int obj);
enum { AMM_WAIT, AMM_MOVE, AMM_STOPPED, AMM_DIE };
enum { AMMT_PAUSE, AMMT_RESUME, AMMT_STOP };
static const char *const AMM_NAME[] = { "StateWait", "StateMove", "StateStopped", "StateDie" };
static int amm_sound_ok(uint32_t a) {
    return a && a != eagl_crc32("none");
}
/* a sound on the object (it follows the object: eagl_script_sound_owners) */
static uint32_t amm_obj_sound(EaglScript *s, Ent *e, uint32_t alias) {
    float p[3];
    eagl_objects_pos(s->w, e->obj, p);
    const void *k = obj_key(e->obj);
    if (!k || !s->has_au || !s->au.play_owned) return au_play(s, alias, p);
    uint32_t h = s->au.play_owned(alias, p, k);
    script_log(s, "  sound #%08x%s", (unsigned)alias, h ? " (on the object)" : " (not played)");
    if (h) {
        if (s->nosnd == 64) {
            memmove(s->osnd, s->osnd + 1, 63 * sizeof s->osnd[0]);
            s->nosnd--;
        } /* (GERA's list) */
        s->osnd[s->nosnd].obj = e->obj;
        s->osnd[s->nosnd].h = h;
        s->nosnd++;
    }
    return h;
}
static void amm_timer(Ent *e, int k, float secs) {
    e->amm_tim[k] = (float)(59.939998626708984 * (double)secs);
    e->amm_tim_on[k] = 1;
}
static void amm_snd_stop(EaglScript *s, Ent *e) { /* +0xec */
    if (!e->amm_snd) return;
    if (s->has_au && s->au.stop) s->au.stop(e->amm_snd);
    e->amm_snd = 0;
}
static void amm_end_sound(EaglScript *s, Ent *e) {
    amm_snd_stop(s, e);
    uint32_t a = (uint32_t)field_int(s, e->o, "EndMovingSound", 0);
    if (amm_sound_ok(a) && eagl_objects_alive(s->w, e->obj)) {
        script_log(s, "%s: EndMovingSound", e->o->name);
        amm_obj_sound(s, e, a);
    }
}
/* the moving sound */
static void amm_start_sound(EaglScript *s, Ent *e) {
    uint32_t a = (uint32_t)field_int(s, e->o, "MovingSound", 0);
    if (amm_sound_ok(a) && eagl_objects_alive(s->w, e->obj) && !e->amm_snd) {
        script_log(s, "%s: MovingSound", e->o->name);
        e->amm_snd = amm_obj_sound(s, e, a);
    }
}
static void amm_sound_timers(EaglScript *s, Ent *e) { /* second part */
    if (field_int(s, e->o, "WaitForEndMovingSoundMessageInstead", 0) & 0xff) return;
    float end = field_float(s, e->o, "EndMovingSoundTimerSeconds", 0);
    if (!(0.0f < end)) return;
    float pause = field_float(s, e->o, "PauseSoundTimerSeconds", 0),
          resume = field_float(s, e->o, "ResumeSoundTimerSeconds", 0);
    if (pause <= 0.0f || resume <= pause || end <= resume)
        amm_timer(e, AMMT_STOP, end);
    else
        amm_timer(e, AMMT_PAUSE, pause);
}
static void amm_sound_event(EaglScript *s, Ent *e, int k) {
    float end = field_float(s, e->o, "EndMovingSoundTimerSeconds", 0),
          pause = field_float(s, e->o, "PauseSoundTimerSeconds", 0);
    float resume = field_float(s, e->o, "ResumeSoundTimerSeconds", 0);
    if (k == AMMT_PAUSE) { /* ended; resume (resume - pause) s later */
        amm_end_sound(s, e);
        e->amm_tim[AMMT_RESUME] = (float)(59.939998626708984 * ((double)resume - (double)pause));
        e->amm_tim_on[AMMT_RESUME] = 1;
    } else if (k == AMMT_RESUME) { /* again; the stop (end - resume) s later */
        amm_start_sound(s, e);
        e->amm_tim[AMMT_STOP] = (float)(59.939998626708984 * ((double)end - (double)resume));
        e->amm_tim_on[AMMT_STOP] = 1;
    } else
        amm_end_sound(s, e);
}
static int amm_wait_end_msg(EaglScript *s, Ent *e) {
    return field_int(s, e->o, "WaitForEndMovingSoundMessageInstead", 0) & 0xff;
}
/* an AnimatedMovingMech's telegrams 0xc4 (it starts moving) / 0xc5 (it stopped) to the sender that activated it: only
 * a ContextSensitiveObjectTrigger has handlers (none for OneTimeUse; 0xc4 +0x91 = 0, unavailable; 0xc5 +0x91
 * = 1 and the prompt offered again (0x1f5) to the players inside) */
static void amm_tele(EaglScript *s, int to, int t) {
    if (to < 0 || to >= s->n) return;
    Ent *c = &s->e[to];
    if (c->type != E_CSOT || c->onetime) return;
    if (t == 0xc4) {
        c->available = 0;
        script_log(s, "%s: 0xc4: unavailable while its mech moves", c->o->name);
    } else {
        c->available = 1;
        script_log(s, "%s: 0xc5: available again", c->o->name);
        if (*c->insp) offer(s, c, to);
    }
}
static void amm_move_enter(EaglScript *s, Ent *e) {
    int loop = e->amm_beh == 3;
    eagl_objects_motion_play(s->w, e->obj, 0, loop ? 0 : 0x7fffffff, 0xc2,
                             field_int(s, e->o, "CumulativeTransformation", 0) & 0xff,
                             field_int(s, e->o, "MotionIsPlayerRelative", 0) & 0xff);
    /* the play's fourth argument (both Behaviors) is +0xd0's +0x1c (0 without one); the original keeps it as the
     * object's, which KillsOnImpact makes the attacker's telegram target */
    eagl_objects_set_credit(s->w, e->obj, e->amm_credit);
    script_log(s, "%s: StateMove: its motion %s%s", e->o->name,
               eagl_objects_has_motion(s->w, e->obj) ? "plays" : "(none) does not play", loop ? ", looping" : "");
    amm_start_sound(s, e);
    amm_sound_timers(s, e);
}
static void amm_move_exit(EaglScript *s, Ent *e) {
    if (amm_wait_end_msg(s, e) || 0.0f < field_float(s, e->o, "EndMovingSoundTimerSeconds", 0)) return;
    amm_end_sound(s, e);
    if (e->amm_snd_sender >= 0) amm_tele(s, e->amm_snd_sender, 0xc5); /* +0xdc (0 when none) */
}
static void amm_die(EaglScript *s, Ent *e, const char *why);
static void amm_suicide_later(EaglScript *s, Ent *e) {
    if (!e->amm_t_on) {
        e->amm_t = 3.0f;
        e->amm_t_on = 1;
    }
}
static void amm_goto(EaglScript *s, Ent *e, int st) {
    if (e->amm_st == AMM_MOVE) amm_move_exit(s, e);
    e->amm_st = st;
    script_log(s, "%s %s", e->o->name, AMM_NAME[st]);
    if (st == AMM_MOVE)
        amm_move_enter(s, e);
    else if (st == AMM_STOPPED) {
        if (e->amm_beh == 2)
            amm_goto(s, e, AMM_WAIT);
        else if (e->amm_beh == 1)
            amm_goto(s, e, AMM_DIE);
        else {
            if (field_int(s, e->o, "SendMessageOnDeath", 0) & 0xff)
                broadcast(s, M_GROUP, MSGID_IDIED, (int)(e - s->e), 0);
            amm_suicide_later(s, e);
        }
    }
}
/* the eye-power map (find, operator[], erase) */
static struct EyeEnt *eye_find(EaglScript *s, uint32_t key) {
    for (int i = 0; i < s->neyem; i++)
        if (s->eyem[i].key == key) return &s->eyem[i];
    return NULL;
}
static struct EyeEnt *eye_add(EaglScript *s, uint32_t key) {
    struct EyeEnt *x = eye_find(s, key);
    if (x) return x;
    if (s->neyem == s->capeyem) {
        int cp = s->capeyem ? s->capeyem * 2 : 32;
        struct EyeEnt *n = realloc(s->eyem, (size_t)cp * sizeof(*n));
        if (!n) return NULL;
        s->eyem = n;
        s->capeyem = cp;
    }
    x = &s->eyem[s->neyem++];
    x->key = key;
    x->mech = -1;
    x->csot = -1;
    return x;
}
/* ++ */
static uint32_t eye_key_of(EaglScript *s, const char *g) {
    return g && g[0] ? eagl_crc32(g) : ++s->eye_ctr;
}
static void amm_create(EaglScript *s, Ent *e) {
    e->amm_eye_key = eye_key_of(s, field_str(s, e->o, "EyePowerGroup"));
    if (field_int(s, e->o, "EyePowerSensitive", 0) & 0xff) {
        struct EyeEnt *x = eye_add(s, e->amm_eye_key);
        if (x) x->mech = (int)(e - s->e);
    }
    /* (+0xd0 = 0) */
    e->amm_dead = 0;
    e->amm_t_on = 0;
    e->amm_snd = 0;
    e->amm_snd_sender = -1;
    e->amm_credit = 0;
    memset(e->amm_tim_on, 0, sizeof(e->amm_tim_on));
    /* Init */
    e->amm_flags = (field_int(s, e->o, "StartEnabled", 0) & 0xff ? 1u : 0u) |
                   (field_int(s, e->o, "SendMessageWhenAnimationDone", 0) & 0xff ? 0x10u : 0u);
    e->amm_beh = field_int(s, e->o, "Behavior", 0);
    e->amm_hp = (float)field_int(s, e->o, "HitPoints", 0);
    e->amm_destr = (uint8_t)(field_int(s, e->o, "CanBeDestroyed", 0) & 0xff);
    /* Enter */
    eagl_objects_motion_pause(s->w, e->obj);
    if (!(field_int(s, e->o, "HasCollision", 0) & 0xff))
        eagl_objects_set_filter(s->w, e->obj, 0xff);
    else {
        if ((field_int(s, e->o, "AISeeThrough", 0) & 0xff) && eagl_objects_filter(s->w, e->obj) != 0xff)
            eagl_objects_set_filter(s->w, e->obj, 0x25);
        if (field_int(s, e->o, "AIObstacleAvoid", 0) & 0xff) eagl_objects_set_avoid(s->w, e->obj);
    }
    if (field_str(s, e->o, "UserPlayAnimationMessage")[0] || field_str(s, e->o, "EndMovingSoundMessage")[0])
        script_log(s, "%s: UserPlayAnimationMessage / EndMovingSoundMessage: not ported", e->o->name);
    e->amm_st = -1;
    amm_goto(s, e, field_int(s, e->o, "StartMotionOnCreation", 0) & 0xff ? AMM_MOVE : AMM_WAIT);
}
/* the object is gone (destroys the script with it): the destructor (the timers; the moving
 * sound stopped), no Exit */
static void amm_destroyed(EaglScript *s, Ent *e) {
    amm_snd_stop(s, e);
    memset(e->amm_tim_on, 0, sizeof(e->amm_tim_on));
    e->amm_t_on = 0;
    e->amm_st = -1;
    /* (GERA: no dangling [0]) */
    for (int i = 0; i < s->neyem; i++)
        if (s->eyem[i].mech == (int)(e - s->e)) s->eyem[i].mech = -1;
}
static int amm_msg(EaglScript *s, Ent *e, const Msg *m) {
    if (e->amm_st < 0) return 0;
    int self = (int)(e - s->e);
    if (m->kind == M_USER) {
        /* the ctor's handler */
        if (e->suicide && m->id == e->suicide) {
            amm_die(s, e, "SuicideMessage");
            return 1;
        }
        if (e->amm_st == AMM_WAIT && (e->amm_flags & 1)) {
            uint32_t a = field_crc(s, e->o, "ActivateMessage");
            /* +0xd0 = 0 */
            if (a && m->id == a) {
                script_log(s, "%s: ActivateMessage", e->o->name);
                e->amm_credit = 0;
                amm_goto(s, e, AMM_MOVE);
                return 0;
            }
        }
        if (e->amm_st == AMM_MOVE) {
            uint32_t p = field_crc(s, e->o, "UserPauseAnimationMessage"),
                     r = field_crc(s, e->o, "UserResumeAnimationMessage");
            if (p && m->id == p) {
                eagl_objects_motion_pause(s->w, e->obj);
                if (!amm_wait_end_msg(s, e) && !(0.0f < field_float(s, e->o, "EndMovingSoundTimerSeconds", 0)))
                    amm_end_sound(s, e);
            } else if (r && m->id == r) {
                eagl_objects_motion_resume(s->w, e->obj);
                amm_start_sound(s, e);
                amm_sound_timers(s, e);
            }
        }
        return 0;
    }
    if (e->amm_st == AMM_WAIT && m->id == MSGID_ACTIVATE) {
        if (group_match(s, m, e) && (e->amm_flags & 1)) {
            /* +0xd0 = +0x10 */
            e->amm_credit = m->user;
            if (m->user)
                script_log(s, "%s: activated by player %d's use (the kill credit, +0xd0)", e->o->name, m->user - 1);
            e->amm_snd_sender = m->sender;
            if (m->sender >= 0) amm_tele(s, m->sender, 0xc4);
            amm_goto(s, e, AMM_MOVE);
        }
        return 0;
    }
    if (e->amm_st == AMM_MOVE) {
        if (m->id == MSGID_DEACTIVATE) {
            if (group_match(s, m, e)) amm_goto(s, e, AMM_MOVE);
            return 0;
        }
        if (m->id == 0xc2) {
            amm_goto(s, e, AMM_STOPPED);
            if (e->amm_flags & 0x10) {
                uint32_t u = field_crc(s, e->o, "UserAnimationDoneMessage");
                if (u) broadcast(s, M_USER, u, self, 0);
            }
            return 0;
        }
        if (m->id == 0xc3) {
            if (amm_wait_end_msg(s, e) || !(0.0f < field_float(s, e->o, "EndMovingSoundTimerSeconds", 0))) return 0;
            memset(e->amm_tim_on, 0, sizeof(e->amm_tim_on));
            if (e->amm_snd) amm_end_sound(s, e);
            amm_start_sound(s, e);
            amm_sound_timers(s, e);
            return 0;
        }
    }
    if (m->id == MSGID_ENABLE && group_match(s, m, e))
        e->amm_flags |= 1;
    else if (m->id == MSGID_DISABLE && group_match(s, m, e))
        e->amm_flags &= ~1u;
    else if (m->id == MSGID_PING && m->sender >= 0 &&
             (ns_common(&e->group, &s->e[m->sender].group, 0x10000) ||
              ns_common(&e->group, &s->e[m->sender].group, 0x60000)))
        script_log(s, "%s: MSGID_Ping: the reply 0x225 (to the AttachObjectTrigger's): not ported",
                   e->o->name);
    else if (m->id == MSGID_COMMITSUICIDE && m->sender >= 0 &&
             (ns_common(&e->group, &s->e[m->sender].group, 0x60000) ||
              ns_common(&e->group, &s->e[m->sender].group, 0x10000))) {
        if (field_int(s, e->o, "SendMessageOnDeath", 0) & 0xff) broadcast(s, M_GROUP, MSGID_IDIED, self, 0);
        amm_suicide_later(s, e);
    }
    return 0;
}
/* the controllers' timers: the 0x85 and the sound timers, in v-blanks */
static void amm_timers(EaglScript *s, float vb) {
    EL_EACH(s, EL_AMM, i) {
        Ent *e = &s->e[i];
        if (!e->amm || e->sstate != SS_CREATED) continue;
        for (int k = 0; k < 3; k++)
            if (e->amm_tim_on[k] && !((e->amm_tim[k] -= vb) > 0.0f)) {
                e->amm_tim_on[k] = 0;
                amm_sound_event(s, e, k);
            }
        if (e->amm_t_on && !((e->amm_t -= vb) > 0.0f)) {
            e->amm_t_on = 0;
            amm_die(s, e, "0x85");
        }
    }
}
/* the mover's messages to its owner (0xc2 done;: 0xc3 a loop wrapped) */
static void amm_motion_msg(EaglScript *s, Ent *e, uint32_t id) {
    if (!e->amm || e->sstate != SS_CREATED) return;
    Msg g = { M_GROUP, id, -1, 0, 0, 0 };
    amm_msg(s, e, &g);
}
/* AnimatedMovingMech's 0x2e (record +0x30 the hit, +0x40 its normal, [1] the damage): ImpactSound there
 * (not 0 or crc("none")), ImpactParticleEffects; then,
 * alive (+0xe8) and CanBeDestroyed (+0xe9): hit points -= the damage; at 0 or less: dead, hit points 0,
 * SendMessageOnDeath -> MSGID_IDied to its groups, and 0x85 to itself in 3 v-blanks unless one is
 * pending. (Campaign: ImpactSound on all 408, a real effect on 3, 89 CanBeDestroyed
 * with 20 / 10 / 1 hit points.) */
static void amm_bullet(EaglScript *s, Ent *e, const EaglObjHit *h) {
    au_play(s, (uint32_t)field_int(s, e->o, "ImpactSound", 0), h->pos);
    uint32_t fx = (uint32_t)field_int(s, e->o, "ImpactParticleEffects", 0);
    if (fx && s->has_mh && s->mh.impact_fx) s->mh.impact_fx(s->mh.ctx, fx, h->pos, h->n);
    if (e->amm_dead || !e->amm_destr) return;
    e->amm_hp = e->amm_hp - h->damage;
    script_log(s, "%s hit for %.1f: hit points %.1f", e->o->name, h->damage, e->amm_hp);
    if (!(e->amm_hp <= 0.0f)) return;
    e->amm_dead = 1;
    e->amm_hp = 0.0f;
    if (field_int(s, e->o, "SendMessageOnDeath", 0) & 0xff) broadcast(s, M_GROUP, MSGID_IDIED, (int)(e - s->e), 0);
    amm_suicide_later(s, e);
}
/* 0x85 / the SuicideMessage: its eye-power map entry erased (on +0x12c, whatever registered it: a
 * switch of its EyePowerGroup can no longer be hacked), the object's scene-tree children freed (its +0x1c first child,
 * +0x24 the siblings: vt[0](1) each; nothing in the campaign data can be attached to one: components bind to ...Def
 * objects, an AnimatedMovingMech's ChildType names its .crp, and AttachObjectTrigger attaches to the player only), then
 * the object destroyed and its spawner told (0x1da) */
static void amm_die(EaglScript *s, Ent *e, const char *why) {
    if (e->sstate != SS_CREATED) return;
    for (int i = 0; i < s->neyem; i++)
        if (s->eyem[i].key == e->amm_eye_key) {
            if (s->eyem[i].csot >= 0)
                script_log(s, "%s: the eye-power map entry of %s erased", e->o->name, s->e[s->eyem[i].csot].o->name);
            s->eyem[i] = s->eyem[--s->neyem];
            break;
        }
    char b[96];
    snprintf(b, sizeof(b), "AnimatedMovingMech: %s", why);
    spawn_destroy(s, e, b);
    e->sstate = SS_NOCHILD; /* 0x1da ->: unlinked only */
}
/* a bullet on a placed object (CStaticObj's, the script part): returns 1 when the object has a script
 * (+0x100: the original gives the instance's class when its TriggerClass field is a string, i.e. every object a
 * spawner makes), which then gets the 0x2e record and makes the AI noise (the host's). The scripts: a
 * TweakableExplodingMech (and the damage-state switch below), an AnimatedMovingMech; a
 * BasicNeutralObject's sends its OnHitByBullet messages to its SendMessageTo groups and its UserOnHitByBullet
 * user messages (empty on every campaign level), an AnimatedCameraMech has no 0x2e handler. (A bullet the object fired
 * itself passes through instead: no GERA bullet has a placed static object as its owner.) */
int eagl_script_obj_bullet(EaglScript *s, int obj, const EaglObjHit *h) {
    Mech *m = s ? mech_of(s, obj) : NULL;
    if (!m) {
        int ei = s && s->obj_ent && obj >= 0 && obj < s->nobj_mech ? s->obj_ent[obj] : -1;
        if (ei < 0 || s->e[ei].type != E_SPAWN || s->e[ei].sstate != SS_CREATED) return 0;
        Ent *e = &s->e[ei];
        if (e->amm)
            amm_bullet(s, e, h);
        else if (!strcmp(e->o->cls, "BasicNeutralObject") &&
                 (flist(s, e->o, "OnHitByBullet").n || flist(s, e->o, "UserOnHitByBullet").n))
            script_log(s, "%s: OnHitByBullet / UserOnHitByBullet: not ported", e->o->name);
        return 1;
    }
    mech_damage(s, m, h);
    /* (the AI stimulus follows here: the host's, main.c) */
    m = mech_of(s, obj);
    int n = eagl_objects_models(s->w, obj);
    if (!m || n < 2 || m->perstate == 0) return 1;
    int left = (int)m->holder - (int)h->damage; /* (both truncated) */
    if (left <= 0) return 1;
    int st = left / m->perstate;
    if (st < n - 1) {
        if (st < 0) st = 0;
    } else
        st = n - 2;
    st = n - 1 - st;
    if (st == eagl_objects_model(s->w, obj)) return 1;
    eagl_objects_set_model(s->w, obj, st); /* the new body */
    mech_state_changed(s, m);              /* BSEVENT_DAMAGE_STATE_CHANGED */
    return 1;
}
int eagl_script_explosion_objects(EaglScript *s, const EaglExplosion *e) {
    if (!s) return 0;
    int got = 0, nobj = s->nobj_mech;
    for (int i = 0; i < nobj; i++) {
        if (e->ignore_obj1 == i + 1) continue; /* +0x48 */
        Mech *m = mech_of(s, i);
        if (!m || !eagl_objects_alive(s->w, i)) continue;
        if (eagl_objects_filter(s->w, i) == 0xff) continue; /* (1 and 0x25 pair with the blast's layer 34) */
        if (!eagl_objects_sphere(s->w, i, e->center, e->radius)) continue; /* the phantom's penetrations */
        EaglExplTarget t;
        memset(&t, 0, sizeof(t));
        float M[16];
        eagl_objects_matrix(s->w, i, M);
        /* +0xa0 */
        t.id = -1;
        t.pos[0] = M[12];
        t.pos[1] = M[13];
        t.pos[2] = M[14];
        /* +0x80 */
        t.fwd[0] = M[4];
        t.fwd[1] = M[5];
        t.fwd[2] = M[6];
        t.closeable = 1;
        t.script = 1;
        t.body = 1;
        t.obj = i;
        t.destroy_by_melee = (uint8_t)eagl_script_obj_melee(s, i);
        { /* the centre's ray towards the body's origin, its entry into the shape; the centre when inside */
            float org[3], f;
            eagl_objects_body_origin(s->w, i, org);
            t.has_closest = 1;
            if (eagl_objects_ray(s->w, i, e->center, org, &f))
                for (int a = 0; a < 3; a++) t.closest[a] = e->center[a] + (org[a] - e->center[a]) * f;
            else
                memcpy(t.closest, e->center, 12);
        }
        EaglExplDamage d;
        if (eagl_explosion_hit(e, &t, &d) != 1 || !d.obj_record) continue;
        EaglObjHit h;
        memset(&h, 0, sizeof(h));
        h.attacker = d.attacker;
        h.damage = d.damage;
        h.sector = d.sector;
        h.type = d.type;
        h.zone = d.zone;
        h.mode = d.mode;
        h.wtype = d.wtype;
        h.veh = d.veh;
        mech_log(s, m, "in the blast at %.2f m (falloff %.2f)", d.dist, d.falloff);
        got++;
        mech_damage(s, m, &h);
    }
    return got;
}
int eagl_script_mechs(const EaglScript *s) {
    return s ? s->nmech : 0;
}
int eagl_script_spawn_now(EaglScript *s, int obj) {
    int e = s && s->obj_ent && obj >= 0 && obj < s->nobj_mech ? s->obj_ent[obj] : -1;
    if (e < 0 || s->e[e].type != E_SPAWN || s->e[e].sstate != SS_WAIT || s->e[e].count <= 0) return 0;
    spawn_create(s, &s->e[e]);
    return 1;
}
int eagl_script_mech_info(const EaglScript *s, int k, int *obj, float *hp, int *state) {
    if (!s || k < 0 || k >= s->nmech) return 0;
    const Mech *m = &s->mech[k];
    if (obj) *obj = m->obj;
    if (hp) *hp = m->hp;
    if (state) *state = !m->used ? -1 : m->state == MS_INACTIVE ? 3 : m->destroyed ? 2 : m->exploded ? 1 : 0;
    return 1;
}

/* ---------------------------------------------------------------- placed-object events (eagl_obj hooks) */
static void obj_hook(void *ctx, int obj, int ev) {
    EaglScript *s = ctx;
    if (ev == EAGL_EV_GAG_ANIM_DONE) { /* 0x17c to the component: the animation finished */
        int di = s->obj_gdir ? s->obj_gdir[obj] : -1;
        script_log(s, "%s gag animation done", eagl_objects_name(s->w, obj));
        if (di >= 0 && s->dir[di].used) d_advance(s, di);
        return;
    }
    int ei = s->obj_ent ? s->obj_ent[obj] : -1;
    if (ei < 0) return;
    Ent *e = &s->e[ei];
    if (ev == EAGL_EV_MOTION_DONE) { /* the mover's 0xc2 to its owner */
        Msg g = { M_GROUP, 0xc2, -1, 0, 0, 0 };
        if (e->acm && e->sstate == SS_CREATED) acm_msg(s, e, &g);
        amm_motion_msg(s, e, 0xc2);
        return;
    }
    if (ev == EAGL_EV_MOTION_LOOP) {
        amm_motion_msg(s, e, 0xc3);
        return;
    }
    const char *f = ev == EAGL_EV_DOOR_OPEN      ? "OnDoorOpen"
                    : ev == EAGL_EV_DOOR_CLOSE   ? "OnDoorClose"
                    : ev == EAGL_EV_PLAYER_ENTER ? "OnPlayerEnter"
                    : ev == EAGL_EV_PLAYER_EXIT  ? "OnPlayerExit"
                                                 : NULL;
    if (ev == EAGL_EV_DOOR_OPEN) script_log(s, "%s OpeningState", e->o->name);
    if (ev == EAGL_EV_DOOR_CLOSE) script_log(s, "%s ClosingState", e->o->name);
    if (ev == EAGL_EV_DOOR_OPENED) script_log(s, "%s OpenState", e->o->name);
    if (ev == EAGL_EV_DOOR_CLOSED) script_log(s, "%s ClosedState", e->o->name);
    if (ev == EAGL_EV_WORK_START) script_log(s, "%s work animation starts", e->o->name);
    if (ev == EAGL_EV_WORK_DONE) script_log(s, "%s work animation done", e->o->name);
    if (f) {
        List l = flist(s, e->o, f);
        send_user(s, &l, ei);
    }
    else if (ev == EAGL_EV_SUICIDE) { /* the composite's: telegram 0x50 */
        if (eagl_objects_is_composite(s->w, e->obj))
            spawn_rearm(s, e, "SuicideOnWorkAnimComplete");
        else
            spawn_destroy(s, e, "SuicideOnWorkAnimComplete");
    }
}

/* the owner key of placed object obj for the sound layer (a stable address per object index; NULL past the table) */
static char g_obj_key[8192];
static const void *obj_key(int obj) {
    return obj >= 0 && obj < (int)sizeof g_obj_key ? &g_obj_key[obj] : NULL;
}
void eagl_script_sound_owners(EaglScript *s) {
    if (!s || !s->has_au) return;
    int k = 0;
    for (int i = 0; i < s->nosnd; i++) {
        int obj = s->osnd[i].obj;
        uint32_t h = s->osnd[i].h;
        if (s->au.playing && !s->au.playing(h)) continue; /* ended: dropped */
        if (!eagl_objects_alive(s->w, obj)) {
            if (s->au.owner_gone) s->au.owner_gone(obj_key(obj));
            continue;
        }
        float p[3];
        eagl_objects_pos(s->w, obj, p);
        if (s->au.owner_pos) s->au.owner_pos(obj_key(obj), p);
        s->osnd[k++] = s->osnd[i];
    }
    s->nosnd = k;
}
/* an object's animation event: 0xcaf0 plays its sound on the object (unless the SFX are muted; the record's emitter is
 * the object, the instances' +0x40, so the tracker
 * moves them with its every frame; the objects' is 0, so not the NPC path), 0xcb25 sends a
 * user message from it. 0xcb26 (group message) does not occur in object animations. 0xcb2f / 0xcb30 (1_80 / 1_81's
 * lifts, pistons and chandelier) send the object the telegrams 0x79 / 0x7a, which its KillOnImpactComponent takes (map
 * filled at start-up): eagl_obj.c's telegram hook, eagl_koi.h. */
static void obj_event(void *ctx, int obj, int type, uint32_t value) {
    EaglScript *s = ctx;
    if (type == 0xcaf0) {
        float p[3];
        eagl_objects_pos(s->w, obj, p);
        script_log(s, "%s animation sound", eagl_objects_name(s->w, obj));
        const void *k = obj_key(obj);
        if (k && s->has_au && s->au.play_owned && value && value != eagl_crc32("none")) {
            uint32_t h = s->au.play_owned(value, p, k);
            script_log(s, "  sound #%08x%s", (unsigned)value, h ? " (attached)" : " (not played)");
            if (h) {
                /* (GERA's list) */
                if (s->nosnd == 64) {
                    memmove(s->osnd, s->osnd + 1, 63 * sizeof s->osnd[0]);
                    s->nosnd--;
                }
                s->osnd[s->nosnd].obj = obj;
                s->osnd[s->nosnd].h = h;
                s->nosnd++;
            }
        } else
            au_play(s, value, p);
    } else if (type == 0xcb25) {
        script_log(s, "%s animation message", eagl_objects_name(s->w, obj));
        broadcast(s, M_USER, value, s->obj_ent ? s->obj_ent[obj] : -1, 0);
    }
}

/* ---------------------------------------------------------------- volumes */
static int in_volume(const Ent *e, const float p[3]) {
    return eagl_volume_contains(&e->vol, e->o->pos, e->o->rot, 3, p);
}
static void read_volume(const EaglScript *s, Ent *e) {
    e->has_vol = field_ptr(s, e->o, "VolumeType") != NULL;
    eagl_volume_read(&e->vol, s->b, e->o, 0);
}

/* ---- (GERA) the passes' lists: the entities each per-frame pass can act on. Only fields the init writes
 * and nothing changes later (type, tkind, has_vol, bao, amm, the NPC lists, pa_npc); what can change (npc, the timers,
 * the states) is left to the passes' own tests */
static int elist_in(const Ent *e, int l) {
    int trig = e->type == E_TRIG ? e->tkind : -1;
    switch (l) {
        case EL_TIMER:
            return e->type == E_CSOT || e->type == E_CSO || e->type == E_PTRIG || e->type == E_POWERUP ||
                   trig == TR_DDT || trig == TR_FOG || trig == TR_AOT;
        case EL_BAO: return e->bao != 0;
        case EL_AMM: return e->amm != 0;
        case EL_RC: return e->type == E_TRC || e->type == E_PGEN;
        case EL_VOL: return e->has_vol != 0;
        case EL_NPCV:
            return e->has_vol && (e->type == E_CSO || e->type == E_CSOT || (e->type == E_BASIC && bt_has_npc(e)) ||
                                  trig == TR_DDT || trig == TR_VAPOR || trig == TR_AOT);
        case EL_OBJV:
            return e->has_vol && ((e->type == E_BASIC && bt_has_npc(e)) || (e->type == E_PAREA && e->pa_npc) ||
                                  (trig == TR_DDT && (e->n_enter.n || e->n_exit.n)));
        case EL_PAREA: return e->type == E_PAREA;
        case EL_SBE: return e->type == E_SBE; /* (the only ones with npc set: sbe_create) */
        case EL_SQUAD: return e->type == E_SQUAD;
        case EL_ENC: return e->type == E_ENC;
    }
    return 1;
}
/* a volume's bounding sphere, r2 = its radius squared with a margin far above in_volume's rounding (2 % + 1 cm + 1e-5 x
 * the largest coordinate); an infinite r2 (never skipped) for a box whose rows aren't orthonormal or anything not
 * finite */
static void volb_make(const Ent *e, struct VolB *v) {
    const float *R = e->o->rot;
    float h, m = 0.0f;
    int ok = 1;
    memcpy(v->c, e->o->pos, 12);
    if (e->vol.type == 0)
        h = fabsf(e->vol.radius);
    else if (e->vol.type == 1) {
        float z0 = fabsf(e->vol.cyl_bot), z1 = fabsf(e->vol.cyl_top), z = z0 > z1 ? z0 : z1;
        h = sqrtf(e->vol.radius * e->vol.radius + z * z);
    } else if (e->vol.type == 2) {
        h = sqrtf(e->vol.box[0] * e->vol.box[0] + e->vol.box[1] * e->vol.box[1] + e->vol.box[2] * e->vol.box[2]);
        for (int a = 0; a < 3; a++)
            for (int b = a; b < 3; b++) {
                float d = R[a * 3] * R[b * 3] + R[a * 3 + 1] * R[b * 3 + 1] + R[a * 3 + 2] * R[b * 3 + 2] -
                          (a == b ? 1.0f : 0.0f);
                if (!(fabsf(d) < 1e-3f)) ok = 0;
            }
    } else
        h = 0.0f; /* (in_volume: 0 everywhere) */
    for (int a = 0; a < 3; a++)
        if (m < fabsf(v->c[a])) m = fabsf(v->c[a]);
    h = h * 1.02f + 0.01f + 1e-5f * m;
    v->r2 = ok && h * h < 1e30f && m < 1e15f ? h * h : INFINITY;
}
static inline int volb_out(const struct VolB *v, const float p[3]) { /* 1: in_volume is 0 (a NaN gives 0) */
    float x = p[0] - v->c[0], y = p[1] - v->c[1], z = p[2] - v->c[2];
    return x * x + y * y + z * z > v->r2;
}
static void elists_make(EaglScript *s) {
    int tot = 0;
    for (int l = 0; l < EL_N; l++) {
        s->eln[l] = 0;
        for (int i = 0; i < s->n; i++) s->eln[l] += elist_in(&s->e[i], l);
        tot += s->eln[l];
    }
    int *m = malloc((tot + 1) * sizeof(int));
    if (!m) return; /* (every pass walks all entities) */
    s->volb = malloc((s->eln[EL_VOL] + 1) * sizeof(*s->volb));
    s->elm = m;
    for (int l = 0; l < EL_N; l++) {
        s->el[l] = m;
        for (int i = 0; i < s->n; i++)
            if (elist_in(&s->e[i], l)) {
                if (l == EL_VOL && s->volb) volb_make(&s->e[i], &s->volb[m - s->el[l]]);
                *m++ = i;
            }
    }
}
#if defined(GERA_PROF) || defined(GERA_HOST)
/* self-check: every list is still the entities its pass can act on, no volume skipped by its sphere holds p, no pending
 * creation or fade without its flag, the dense inside flags are the entities' */
uint32_t eagl_script_list_chk[2]; /* checks, mismatches */
static void elists_check(EaglScript *s, const float *p) {
    if (!s->elm) return;
    uint32_t bad = 0;
    for (int l = 0; l < EL_N; l++) {
        int k = 0;
        for (int i = 0; i < s->n; i++)
            if (elist_in(&s->e[i], l)) {
                if (k >= s->eln[l] || s->el[l][k] != i)
                    bad++;
                else if (l == EL_VOL && s->volb && p && volb_out(&s->volb[k], p) && in_volume(&s->e[i], p))
                    bad++;
                k++;
            }
        bad += k != s->eln[l];
    }
    for (int i = 0; i < s->n; i++) {
        const Ent *e = &s->e[i];
        bad += e->create_at >= 0 && !s->create_pend;
        bad += e->fade_wait > 0 && !s->fade_pend;
        bad += e->npc && e->type != E_SBE;
        bad += e->insp != (int *)(s->e + s->nobj) + i;
    }
    eagl_script_list_chk[0]++;
    eagl_script_list_chk[1] += bad != 0;
    if (bad) script_log(s, "entity lists: self-check FAILED (%u)", (unsigned)bad);
}
#endif

/* ---------------------------------------------------------------- init / step */
EaglScript *eagl_script_init(const Bpd *b, EaglObjWorld *w, const EaglScriptLevel *lv, EaglLogFn log) {
    EaglScript *s = calloc(1, sizeof(EaglScript));
    if (!s) return NULL;
    s->b = b;
    s->w = w;
    s->log = log;
    s->frame = 0;
    s->next_m = s->next_l = -1;
    if (lv) s->lv = *lv;
    eagl_script_stream_config(s, "Arena", 0); /* airlock mode until the host gives the level's info */
    s->parts = lv ? lv->parts : NULL;
    if (s->parts) eagl_parts_set_rand(s->parts, eagl_script_rand, s); /* shared */
    for (int i = 0; i < 16; i++) s->fr[i] = i;
    s->nfr = 16;
    s->cp_crc = malloc((b->nobj + 1) * sizeof(uint32_t));
    s->cp_pos = malloc((b->nobj + 1) * sizeof(*s->cp_pos));
    for (uint32_t i = 0; i < b->nobj && s->cp_crc && s->cp_pos; i++) {
        const BpdObject *o = &b->obj[i];
        if (strcmp(o->cls, "CommandPoint")) continue;
        const char *nm = field_str(s, o, "Name");
        s->cp_crc[s->ncp] = eagl_crc32(nm);
        memcpy(s->cp_pos[s->ncp], o->pos, 12);
        s->ncp++;
    }
    s->crcs = malloc(b->nstr * sizeof(uint32_t));
    s->crcstr = malloc(b->nstr * sizeof(char *));
    for (uint32_t i = 0; i < b->nstr && s->crcs; i++)
        if (b->strs[i][0]) {
            s->crcs[s->ncrc] = eagl_crc32(b->strs[i]);
            s->crcstr[s->ncrc++] = b->strs[i];
        }
    s->e = calloc(b->nobj, sizeof(Ent) + sizeof(int));
    s->nobj = (int)b->nobj;
    int nobj = eagl_objects_count(w);
    s->obj_ent = malloc((nobj ? nobj : 1) * sizeof(int));
    for (int i = 0; i < nobj; i++) s->obj_ent[i] = -1;
    s->obj_gdir = malloc((nobj ? nobj : 1) * sizeof(int));
    for (int i = 0; i < nobj; i++) s->obj_gdir[i] = -1;
    s->obj_mech = malloc((nobj ? nobj : 1) * sizeof(int));
    s->nobj_mech = s->obj_mech ? nobj : 0;
    for (int i = 0; i < s->nobj_mech; i++) s->obj_mech[i] = -1;
    int counts[E_NTYPES] = { 0 };
    s->offer = -1;
    s->prompt_from = -1;
    s->owp = -1;
    s->cur_wp = -1;
    s->wp_drawn = 1;
    eagl_hud_igm_reset();
    for (uint32_t i = 0; i < b->nobj; i++) {
        const BpdObject *o = &b->obj[i];
        Ent e;
        memset(&e, 0, sizeof(e));
        e.o = o;
        e.inst = i;
        e.obj = -1;
        e.create_at = -1;
        e.insp = (int *)(s->e + s->nobj) + s->n;
        e.group = flist(s, o, "Group");
        if (!strcmp(o->cls, "BasicTrigger")) {
            e.type = E_BASIC;
            read_volume(s, &e);
            e.activatable = field_int(s, o, "Activatable", 0) != 0;
            e.start_active = field_int(s, o, "StartActive", 0) != 0;
            e.oneshot = field_int(s, o, "OneShot", 0) != 0;
            e.chk_act = field_int(s, o, "CheckPlayerOnActivate", 0) != 0;
            e.chk_deact = field_int(s, o, "CheckPlayerOnDeactivate", 0) != 0;
            e.on_enter = flist(s, o, "OnPlayerEnter");
            e.on_exit = flist(s, o, "OnPlayerExit");
            e.on_act = flist(s, o, "OnActivate");
            e.u_enter = flist(s, o, "UserOnPlayerEnter");
            e.u_exit = flist(s, o, "UserOnPlayerExit");
            e.u_act = flist(s, o, "UserOnActivate");
            e.enable_crc = field_crc(s, o, "EnableMessage");
            e.disable_crc = field_crc(s, o, "DisableMessage");
            e.n_enter = flist(s, o, "OnNPCEnter");
            e.n_exit = flist(s, o, "OnNPCExit");
            e.nu_enter = flist(s, o, "UserOnNPCEnter");
            e.nu_exit = flist(s, o, "UserOnNPCExit");
            e.active = !e.activatable || e.start_active;
        } else if (!strcmp(o->cls, "ContextSensitiveObjectTrigger")) {
            e.type = E_CSOT;
            read_volume(s, &e);
            e.on_enter = flist(s, o, "OnPlayerEnter");
            e.on_exit = flist(s, o, "OnPlayerExit");
            e.on_act = flist(s, o, "OnActivate");
            e.u_enter = flist(s, o, "UserOnPlayerEnter");
            e.u_exit = flist(s, o, "UserOnPlayerExit");
            e.u_act = flist(s, o, "UserOnActivate");
            e.onetime = field_int(s, o, "OneTimeUse", 0) != 0;
            e.act_timer = field_float(s, o, "ActivationTimer", 0);
            e.use_anim = field_int(s, o, "eUseAnim", 0);
            e.text_key = (uint32_t)field_int(s, o, "ToyboxTextKey", 0);
            e.act_crc = field_crc(s, o, "ActivateMessage");
            e.deact_crc = field_crc(s, o, "DeactivateMsg");
            e.available = 1;
            e.active = field_int(s, o, "StartActive", 0) != 0; /* ReadyState or SleepingState */
            /* root */
            e.n_enter = flist(s, o, "OnNPCEnter");
            e.n_exit = flist(s, o, "OnNPCExit");
            e.nu_enter = flist(s, o, "UserOnNPCEnter");
            e.nu_exit = flist(s, o, "UserOnNPCExit");
            e.cs_zone = -1; /* +0x68: linked by the first AI step */
            e.eye_ok = field_int(s, o, "CanEyePowerActivate", 0) & 0xff ? 1 : 0;
            e.eye_los = field_int(s, o, "EyePowerLineOfSightCheck", 0) & 0xff ? 1 : 0;
            /* (the constructor, the only writer): the byte and the float, 0 when the
             * fields are missing; read back only by the switch search's LOS */
            e.eye_dlos = field_int(s, o, "UseDesignerLineOfSightDist", 0) & 0xff ? 1 : 0;
            e.eye_dlos_d = field_float(s, o, "DesignerLineOfSightDist", 0);
            /* (not a [script] line: tools/scripttest.sh compares those) */
            if (e.eye_dlos && e.eye_ok && s->log) {
                char l[160];
                snprintf(l, sizeof(l), "[eye] %s: the hack's LOS pull-back is the designer's %.2f", o->name,
                         e.eye_dlos_d);
                s->log(l);
            }
            e.eye_text = (uint32_t)field_int(s, o, "EyeHackToyboxTextKey", 0);
            {
                const char *g = field_str(s, o, "EyePowerGroup");
                e.eye_group = g && g[0] ? eagl_crc32(g) : 0;
            }
            e.eye_key = 0; /* the map: after the entities are made */
            /* +0x70, half a metre behind */
            for (int k = 0; k < 3; k++) e.cs_spot[k] = o->pos[k] - 0.5f * o->rot[3 + k];
        } else if (!strcmp(o->cls, "ContextSensitiveObject")) { /* the zone */
            e.type = E_CSO;
            read_volume(s, &e);
            /* empty: "Interactive Object ... does not have a CSOName" */
            e.name_crc = field_crc(s, o, "CSOName");
            e.io_rot = field_int(s, o, "ResetOnTimer", 0) & 0xFF;
            e.io_rtime = field_float(s, o, "ResetTime", 0);
            /* ReadyState (+0x79 = 1) or ActiveState */
            e.io_ready = field_int(s, o, "StartActive", 0) & 0xFF;
            e.io_active = !e.io_ready;
            e.io_t = -1.0f;
            if (field_int(s, o, "eInteractiveActionType", 0) != 0)
                script_log(s, "%s: eInteractiveActionType %d not ported", o->name,
                           field_int(s, o, "eInteractiveActionType", 0));
        } else if (!strcmp(o->cls, "LadderTrigger") || !strcmp(o->cls, "ZipLineTrigger")) {
            int zip = o->cls[0] == 'Z';
            e.type = zip ? E_ZIP : E_LADDER;
            read_volume(s, &e);
            e.text_key = (uint32_t)field_int(s, o, "ToyboxTextKey", 0);
            e.lz_path = field_int(s, o, "PathID", 0);
            e.lz_speed = field_float(s, o, "SpeedMultiplyer", 0.0f);
            e.use_anim = zip ? 3 : 4;
            if (zip) {
                e.lz_rail = field_int(s, o, "IsRailSlide", 0) & 0xff ? 1 : 0; /* bools: the word's low byte */
                e.lz_on_enter = field_int(s, o, "StartOnEnter", 0) & 0xff ? 1 : 0;
                e.active = 1;
            } else {
                int st = field_int(s, o, "StepSound", -1);
                e.lz_step = st < 0 ? 0x28 : st + 1;
                /* the record's rows */
                memcpy(e.lz_row1, &o->rot[3], 12);
                e.enable_crc = field_crc(s, o, "EnableMessage");
                e.active = field_int(s, o, "StartActive", 0) & 0xff ? 1 : 0;
            }
        } else if (!strcmp(o->cls, "ArenaTrigger")) {
            e.type = E_ARENA;
            read_volume(s, &e);
            e.chunk[0] = field_int(s, o, "Chunk1", 0);
            e.chunk[1] = field_int(s, o, "Chunk2", 0);
            e.chunk[2] = field_int(s, o, "Chunk3", 0);
            e.mode = e.chunk[0] == e.chunk[1] ? (e.chunk[0] == e.chunk[2] ? 1 : 2)
                     : (e.chunk[0] != e.chunk[2] && e.chunk[1] != e.chunk[2]) ? 3
                                                                              : 2;
            e.first = flist(s, o, "OnFirstChunkLoaded");
            e.all = flist(s, o, "OnAllChunksLoaded");
            e.unloaded = flist(s, o, "OnArenaUnloaded");
            e.load_crc = field_crc(s, o, "LoadMessage"); /* (1_52 ArenaTrigger09) */
        } else if (!strcmp(o->cls, "AirlockTrigger")) {
            e.type = E_AIRLOCK;
            read_volume(s, &e);
            e.chunk[0] = field_int(s, o, "Chunk", 0);
            e.loaded = flist(s, o, "OnAirlockLoaded");
            e.unloaded = flist(s, o, "OnAirlockUnloaded");
            /* (1_56 AirlockTrigger02_Intake) */
            e.load_crc = field_crc(s, o, "LoadMessage");
        } else if (!strcmp(o->cls, "Encounter")) { /* handlers */
            e.type = E_ENC;
            e.ename = field_str(s, o, "EncounterName");
            e.name_crc = e.ename[0] ? eagl_crc32(e.ename) : 0;
            e.gbpath = field_str(s, o, "GEARBox");
            e.aware = field_int(s, o, "StartAwareOfPlayer", 0) & 0xFF;
            e.team = field_int(s, o, "Team", 0);
            handler_set(&e, field_crc(s, o, "CreateOnUserMessage"), H_CREATE);
            handler_set(&e, field_crc(s, o, "DestroyOnUserMessage"), H_DESTROY);
        } else if (!strcmp(o->cls, "EncounterTrigger")) {
            e.type = E_ETRIG;
            read_volume(s, &e);
            e.enc_crc = field_crc(s, o, "EncounterName");
            e.squad_crc = field_crc(s, o, "Squad");
            e.squad_name = field_str(s, o, "Squad");
            e.cond = field_int(s, o, "Condition", 0);
            e.action = field_int(s, o, "Action", 0);
            e.oneshot = field_int(s, o, "OneShot", 0) & 0xFF;
            e.enabled = (field_int(s, o, "StartEnabled", 0) & 0xFF) != 0;
            handler_set(&e, field_crc(s, o, "ActivateMessage"), H_ACTIVATE);
            handler_set(&e, field_crc(s, o, "EnableMessage"), H_ENABLE);
            handler_set(&e, field_crc(s, o, "DisableMessage"), H_DISABLE);
        } else if (!strcmp(o->cls, "PlayerLocationTrigger")) {
            e.type = E_PLT;
            read_volume(s, &e);
            e.name_crc = eagl_crc32(o->name);
            /* (+0x48 read at each enter) */
            e.plt_alias = (uint32_t)field_int(s, o, "PlaySoundSample", 0);
            e.plt_on = 1;
            e.plt_oneshot = field_int(s, o, "OneShotAudio", 0) & 0xFF;
        } else if (!strcmp(o->cls, "SquadDef")) {
            e.type = E_SQUAD;
            e.ename = field_str(s, o, "SquadName");
            e.name_crc = e.ename[0] ? eagl_crc32(e.ename) : 0;
            e.senc = -1;
            e.multi = field_int(s, o, "IsMultiSpawn", 0) & 0xFF;
            e.max_life = e.multi ? field_int(s, o, "MaxLifetimeSpawns", 0) : -1;
            e.max_conc = e.multi ? field_int(s, o, "MaxConcurrentSpawns", 0) : -1;
            /* +0x68 = CRC(DeactivateMultispawnMsg), the squad's bus listener (+4)
             */
            e.disable_crc = field_crc(s, o, "DeactivateMultispawnMsg");
            e.sai = calloc(1, sizeof(EaglSquadAI));
            if (e.sai) {
                eagl_squad_init(e.sai, e.name_crc, e.ename);
                /* StartingNodeGroup, ...2 .. 10 */
                char f[10][24];
                const char *sg[10];
                for (int k = 0; k < 10; k++) {
                    if (k)
                        snprintf(f[k], sizeof(f[k]), "StartingNodeGroup%d", k + 1);
                    else
                        snprintf(f[k], sizeof(f[k]), "StartingNodeGroup");
                    sg[k] = field_str(s, o, f[k]);
                }
                eagl_squad_starting_groups(e.sai, sg);
            }
        } else if (!strcmp(o->cls, "GagTrigger")) {
            e.type = E_GAG;
            read_volume(s, &e);
            gag_init(s, &e, s->n);
        } else if (trig_kind(o->cls) >= 0) {
            e.type = E_TRIG;
            e.tkind = trig_kind(o->cls);
            read_volume(s, &e);
            trig_init(s, &e);
        } else if (!strcmp(o->cls, "SpriteParticleSystem") || !strcmp(o->cls, "MultipleSpriteParticleSystem") ||
                   !strcmp(o->cls, "DelayedMultipleSpriteParticleSystem") || !strcmp(o->cls, "MeshParticleSystem")) {
            e.type = E_PTRIG;
            e.pmode = !strcmp(o->cls, "SpriteParticleSystem") ? 0 : !strcmp(o->cls, "MeshParticleSystem") ? 2 : 1;
            e.pdelay = field_float(s, o, "DelayInSeconds", 0);
            e.palias = (uint32_t)field_int(s, o, "Sound", 0);
            if (e.palias == eagl_crc32("none")) e.palias = 0;
            e.act_crc = field_crc(s, o, "ActivateMsg");
            e.deact_crc = field_crc(s, o, "DeactivateMsg");
            e.react_crc = field_crc(s, o, "ReactivateMsg");
            e.start_active = field_int(s, o, "ActivateOnStart", 0) & 0xFF;
        } else if (!strcmp(o->cls, "ParticleArea")) { /* (init), table */
            e.type = E_PAREA;
            read_volume(s, &e);
            e.pa_on = field_int(s, o, "StartEnabled", 0) & 0xFF;
            e.pa_npc = field_int(s, o, "SpawnOnNPCEnter", 0) & 0xFF;
            e.pa_player = field_int(s, o, "SpawnOnPlayerEnter", 0) & 0xFF;
            e.pa_bullets = field_int(s, o, "RespondToBulletImpacts", 0) & 0xFF; /* the phantom (layer 51) */
            e.pa_bsnd = (uint32_t)field_int(s, o, "BulletImpactSound", 0);
            e.pa_bfx = (uint32_t)field_int(s, o, "BulletImpactParticles", 0);
            e.palias = (uint32_t)field_int(s, o, "Sound", 0);
            e.act_crc = field_crc(s, o, "EnableMessage");
            e.deact_crc = field_crc(s, o, "DisableMessage");
        } else if (!strcmp(o->cls, "AttachObjectComponent")) {
            e.type = E_AOC;
            e.act_crc = field_crc(s, o, "AttachLinkMessage");
            e.deact_crc = field_crc(s, o, "DetachMessage");
        } else if (!strcmp(o->cls, "AttachCameraComponent")) {
            e.type = E_ACAM;
            e.act_crc = field_crc(s, o, "AttachMessage");
            e.deact_crc = field_crc(s, o, "DetachMessage");
            e.acam_lb = field_int(s, o, "LetterBox", 0) & 0xFF;
            e.acam_look = field_int(s, o, "AllowLook", 0) & 0xFF;
        } else if (!strcmp(o->cls, "ParticleComponent")) {
            e.type = E_PCOMP;
            e.active = field_int(s, o, "StartOnInitialize", 0) & 0xFF;
            e.act_crc = field_crc(s, o, "StartMessage");
            e.deact_crc = field_crc(s, o, "StopMessage");
            /* factory; Init, Enter */
        } else if (!strcmp(o->cls, "Target_RandomCycle")) {
            e.type = E_TRC;
            e.trc = trc_new(s, o);
        } else if (!strcmp(o->cls, "ProjectileGenerator_MachineGun")) { /* factory; Init */
            e.type = E_PGEN;
            e.pg = pg_new(s, o);
        } else if (!strcmp(o->cls, "BasicPowerup")) {
            e.type = E_POWERUP;
            const char *ct = field_str(s, o, "ChildType"), *b1 = strrchr(ct, '\\'), *b2 = strrchr(ct, '/');
            if (b2 && (!b1 || b2 > b1)) b1 = b2;
            char bn[96];
            snprintf(bn, sizeof(bn), "%s", b1 ? b1 + 1 : ct);
            char *dot = strrchr(bn, '.');
            if (dot) *dot = 0;
            e.pu_def = eagl_crc32(bn);
            e.pu_level = field_int(s, o, "DropCountAmount", 0);
            e.pu_grav = field_int(s, o, "Gravity", 1) & 0xFF;
            e.pu_temp = field_int(s, o, "Temporary", 0) & 0xFF;
            e.pu_resp = field_int(s, o, "Respawnable", 0) & 0xFF;
            e.pu_resp_t = field_float(s, o, "TimeUntilRespawn", 0);
            e.pu_onuser = field_int(s, o, "SpawnOnUserMessageInstead", 0) & 0xFF;
            e.pu_spawn_msg = field_crc(s, o, "PowerupSpawnUserMessage");
            /* absent: waits */
            e.pu_comp = bpd_field(s->b, o, "CompartmentID") ? field_int(s, o, "CompartmentID", -1) : -1000;
            e.pu_h = -1;
            e.pu_state = 0;
        } else if (!strcmp(o->cls, "ObjectiveWaypointParticles")) {
            /* the markers' list (the last one) */
            s->owp = s->n;
            e.type = E_OWP;
        } else if (!strcmp(o->cls, "GagDirectorComponent")) {
            e.type = E_GDC;
            e.script = field_str(s, o, "GagDirectorScript");
            e.gon = field_int(s, o, "StartGagOn", 0);
            e.smsg = field_crc(s, o, "StartMessage");
        } else if (!strncmp(o->cls, "Action_", 7)) {
            e.type = E_ACT;
            act_init(s, &e);
        } else if (!strcmp(field_str(s, o, "TriggerClass"), "StartByEncounter")) {
            /* its CGagState director, made on demand */
            e.type = E_SBE;
            e.obj = eagl_objects_find_inst(w, i);
            e.gdir = -1;
            e.squad_crc = field_crc(s, o, "Squad");
            uint32_t bd = (uint32_t)field_int(s, o, "eRuntimeBinding", 0);
            e.binding = bd == eagl_crc32("eBinding_NPC")              ? B_NPC
                        : bd == eagl_crc32("SkeletalCompositeObject") ? B_SCO
                                                                      : B_OTHER;
            if (e.binding == B_SCO) e.suicide = field_crc(s, o, "SuicideMessage"); /* the composite's own */
            if (e.obj >= 0) s->obj_ent[e.obj] = s->n;
        } else {
            int oi = eagl_objects_find_inst(w, i);
            const char *tc = field_str(s, o, "TriggerClass");
            /* eBinding_AnimatedMech: the child is no placed object (eagl_obj.c) but a CAnimObject the host makes */
            int bao = (uint32_t)field_int(s, o, "eRuntimeBinding", 0) == eagl_crc32("eBinding_AnimatedMech") && tc[0];
            if (oi < 0 && !bao) continue;
            e.type = E_SPAWN;
            e.obj = oi;
            e.count = 1;
            e.active178 = 1;
            if (bao) {
                e.bao = 1;
                e.bao_h = -1;
                e.obj = -1;
            }
            e.smode = !strcmp(tc, "StartByIdObject")      ? SP_BYID
                      : !strcmp(tc, "StartOnUserMessage") ? SP_ONUSER
                                                          : SP_ONINIT;
            /* 0x4e: StartByIdObject -> CreateGroupByIdState */
            e.cgbi = e.smode == SP_BYID;
            if (!strcmp(tc, "StartByEncounter")) e.smode = -1; /* encounters (NPC system) not implemented */
            e.som = flist(s, o, "StartOnUserMessage");
            e.suicide = field_crc(s, o, "SuicideMessage");
            /* (its controller: amm_create) */
            if (!strcmp(o->cls, "AnimatedMovingMech")) {
                e.amm = 1;
                e.amm_st = -1;
            }
            if (!strcmp(o->cls, "BasicNeutralObject")) e.bno = 1; /* (its script: bno_msg) */
            if (!strcmp(o->cls, "AnimatedCameraMech")) {
                e.acm = 1;
                e.acm_st = -1;
                e.acm_beh = field_int(s, o, "Behavior", 0);
                e.acm_lb = field_int(s, o, "LetterBox", 0) & 0xff;
                e.acm_movie = field_int(s, o, "UseMovieCamera", 0) & 0xff;
                e.acm_nosheer = field_int(s, o, "NoCameraSheer", 0) & 0xff;
                e.acm_onc = field_int(s, o, "StartMotionOnCreation", 0) & 0xff;
                e.acm_flash_b = field_int(s, o, "ScreenFlashBegining", 0) & 0xff;
                e.acm_flash_e = field_int(s, o, "ScreenFlashEnd", 0) & 0xff;
                e.acm_death_msg = field_int(s, o, "SendMessageOnDeath", 0) & 0xff;
                e.acm_fov = field_float(s, o, "MovieFOV", 0);
                e.acm_clip = field_float(s, o, "MovieClipPlane", 0);
            }
            if (e.obj >= 0) s->obj_ent[oi] = s->n;
        }
        counts[e.type]++;
        s->e[s->n++] = e;
    }
    elists_make(s);
    eagl_objects_set_hook(w, obj_hook, s);
    eagl_objects_set_event_hook(w, obj_event, s);
    for (int i = 0; i < s->n; i++) { /* the switches in the eye-power map */
        Ent *e = &s->e[i];
        if (e->type != E_CSOT) continue;
        e->eye_key = eye_key_of(s, field_str(s, e->o, "EyePowerGroup"));
        if (!e->eye_ok) continue; /* CanEyePowerActivate */
        struct EyeEnt *x = eye_add(s, e->eye_key);
        if (x) x->csot = i; /* value [1] */
    }
    { /* the zones' map by the CRC of CSOName (ascending; operator[]: the last created of a name wins) */
        s->io_map = malloc((s->n + 1) * sizeof(int));
        s->nio_map = 0;
        s->activator = -1;
        s->pl_team = 1;
        for (int i = 0; i < s->n && s->io_map; i++) {
            if (s->e[i].type != E_CSO || !s->e[i].name_crc) continue;
            int k = 0;
            while (k < s->nio_map && s->e[s->io_map[k]].name_crc != s->e[i].name_crc) k++;
            if (k < s->nio_map) {
                s->io_map[k] = i;
                continue;
            }
            k = s->nio_map++;
            while (k > 0 && s->e[s->io_map[k - 1]].name_crc > s->e[i].name_crc) {
                s->io_map[k] = s->io_map[k - 1];
                k--;
            }
            s->io_map[k] = i;
        }
        /* the player's AI record's team: the Player object's Team */
        for (uint32_t i = 0; i < b->nobj; i++)
            if (!strcmp(b->obj[i].cls, "Player") && field_ptr(s, &b->obj[i], "Team")) {
                s->pl_team = field_int(s, &b->obj[i], "Team", 1);
                break;
            }
    }
    /* level start: 0x61 to every spawner (StartOnInitialize -> VariableSetUpState, created one tick later);
     * 0x4e puts StartByIdObject spawners into CreateGroupByIdState; the rest wait for their message */
    int created = 0, waiting = 0;
    for (int i = 0; i < s->n; i++) {
        Ent *e = &s->e[i];
        if (e->type == E_SBE && e->obj >= 0) eagl_objects_set_alive(w, e->obj, 0);
        if (e->type != E_SPAWN) continue;
        /* the object's own script as spawn_create makes it: an AnimatedMovingMech's
         * controller too, else its MSGID_Activate went nowhere (1_30's
         * 1D_AnimatedMovingMech01 lift, 1_40's blinds, 1_20 / 1_31 / 1_50 / 1_80: 26 StartOnInitialize AMMs) */
        if (e->smode == SP_ONINIT) {
            e->sstate = SS_WAIT;
            e->count--;
            e->sstate = SS_CREATED;
            created++;
            if (e->acm) acm_create(s, e);
            if (e->amm) amm_create(s, e);
        } else {
            eagl_objects_set_alive(w, e->obj, 0);
            waiting++;
        }
    }
    script_log(
        s,
        "level script: %d BasicTrigger, %d ContextSensitiveObjectTrigger, %d ArenaTrigger, %d AirlockTrigger, %d spawners (%d created at start, %d waiting)",
        counts[E_BASIC], counts[E_CSOT], counts[E_ARENA], counts[E_AIRLOCK], counts[E_SPAWN], created, waiting);
    /* the creation telegram 0x4e to every object in .bpd order: encounters list their squads,
     * the StartByEncounter spawners join theirs */
    for (int i = 0; i < s->n; i++) {
        Ent *e = &s->e[i];
        if (e->type == E_ENC) {
            for (int k = 1; k <= 10; k++) {
                char f[16];
                snprintf(f, sizeof(f), "Squad%d", k);
                const char *nm = field_str(s, e->o, f);
                if (!nm[0]) continue;
                int q = find_squad(s, eagl_crc32(nm));
                if (q < 0) {
                    script_log(s, "Can't find squad %s from encounter %s", nm, e->ename);
                    continue;
                }
                snprintf(f, sizeof(f), "Squad%dSpawn", k);
                e->sq[e->nsq] = q;
                e->sqmode[e->nsq++] = field_int(s, e->o, f, 0);
                s->e[q].senc = i;
            }
        } else if (e->type == E_PGEN) {
            pg_start(s, i);
        } else if (e->type == E_SBE) {
            int q = find_squad(s, e->squad_crc);
            if (q >= 0) push_int(&s->e[q].mem, &s->e[q].nmem, &s->e[q].capmem, i);
        }
    }
    script_log(
        s,
        "encounters: %d Encounter, %d EncounterTrigger, %d PlayerLocationTrigger, %d squads, %d StartByEncounter (soldier limit %d)",
        counts[E_ENC], counts[E_ETRIG], counts[E_PLT], counts[E_SQUAD], counts[E_SBE], s->lv.npc_max);
    gags_build(s);
    script_log(s, "gags: %d GagTrigger, %d GagDirectorComponent, %d actions in %d gags; %d other triggers",
               counts[E_GAG], counts[E_GDC], counts[E_ACT], s->ngags, counts[E_TRIG]);
    script_log(s, "particles: %d particle triggers, %d particle components, %d particle areas, %s", counts[E_PTRIG],
               counts[E_PCOMP], counts[E_PAREA], s->owp >= 0 ? "waypoint markers" : "no waypoint markers");
    for (int i = 0; i < s->n; i++) /* DirectDamageTrigger Init */
    {
        if (s->e[i].type == E_TRIG && s->e[i].tkind == TR_DDT && (field_int(s, s->e[i].o, "StartActive", 0) & 0xFF))
            ddt_state(s, &s->e[i], 1);
        if (s->e[i].type == E_TRIG && s->e[i].tkind == TR_OBJM) obj_master_init(s, &s->e[i]);
        /* Init: ActivateOnStart */
        if (s->e[i].type == E_PTRIG && s->e[i].start_active) ptrig_activate(s, &s->e[i], 0);
    }
    /* objects alive at the start: their components */
    for (int i = 0; i < nobj; i++)
        if (eagl_objects_alive(w, i)) gdc_attach(s, i);
    { /* the mechanics alive at the start (StartOnInitialize): their scripts, then the level's 0x4e */
        int nm = 0;
        for (int i = 0; i < s->n; i++)
            if (s->e[i].type == E_SPAWN && eagl_objects_is_mech(w, s->e[i].obj)) {
                nm++;
                if (s->e[i].sstate == SS_CREATED && eagl_objects_alive(w, s->e[i].obj))
                    mech_create(s, s->e[i].obj, i, NULL);
            }
        int live = 0;
        for (int k = 0; k < s->nmech; k++) live += s->mech[k].used;
        script_log(s, "mechanics: %d TweakableExplodingMech (%d at the start)", nm, live);
    }
    return s;
}

/* ---------------------------------------------------------------- the EM hack's switches (eagl_eye.c)
 * the trigger's box {+4 half extents, +0x10 axes, +0x40 centre}: with an EyePowerGroup whose mech is there,
 * the group's model bounds (axis-aligned); else its volume: a sphere Radius x 0.5, a cylinder
 * Radius x 0.5 across and (CylinderTop - CylinderBottom) x 0.5 high about pos.z + CylinderBottom + that, a box
 * |BoxX/Y/Z| x 0.5 (GERA: along the instance's rows, as in_volume) */
typedef struct {
    float h[3], ax[3][3], c[3];
} HackBox;
static int hack_box(const EaglScript *s, const Ent *e, HackBox *b) {
    memset(b, 0, sizeof(*b));
    for (int a = 0; a < 3; a++) b->ax[a][a] = 1.0f;
    for (int k = 0; k < s->neyem; k++) { /* the map entry's [0]: an AnimatedMovingMech */
        const struct EyeEnt *x = &s->eyem[k];
        if (x->key != e->eye_key) continue;
        if (x->mech >= 0) {
            float mn[3], mx[3];
            eagl_objects_world_box(s->w, s->e[x->mech].obj, mn, mx);
            for (int a = 0; a < 3; a++) {
                b->c[a] = (mn[a] + mx[a]) * 0.5f;
                b->h[a] = (mx[a] - mn[a]) * 0.5f;
            }
            return 1;
        }
    }
    const float *p = e->o->pos;
    memcpy(b->c, p, 12);
    if (e->vol.type == 0) {
        b->h[0] = b->h[1] = b->h[2] = e->vol.radius * 0.5f;
        return 1;
    }
    if (e->vol.type == 1) {
        float hz = (e->vol.cyl_top - e->vol.cyl_bot) * 0.5f;
        b->c[2] = p[2] + hz + e->vol.cyl_bot;
        b->h[0] = b->h[1] = e->vol.radius * 0.5f;
        b->h[2] = hz;
        return 1;
    }
    if (e->vol.type == 2) {
        for (int a = 0; a < 3; a++) {
            b->h[a] = fabsf(e->vol.box[a]) * 0.5f;
            memcpy(b->ax[a], &e->o->rot[a * 3], 12);
        }
        return 1;
    }
    return 0;
}
/* 1 when the box lies wholly outside one of the planes, else 2 */
static int hack_box_frustum(const EaFrustum *f, const HackBox *b) {
    for (int i = 0; i < 6; i++) {
        const float *n = f->n[i];
        float r = fabsf(b->ax[2][2] * n[2] + b->ax[2][1] * n[1] + b->ax[2][0] * n[0]) * b->h[2] +
                  fabsf(b->ax[1][2] * n[2] + b->ax[1][1] * n[1] + b->ax[1][0] * n[0]) * b->h[1] +
                  fabsf(b->ax[0][2] * n[2] + b->ax[0][1] * n[1] + b->ax[0][0] * n[0]) * b->h[0];
        if (r < (b->c[2] * n[2] + b->c[1] * n[1] + b->c[0] * n[0]) - f->d[i]) return 1;
    }
    return 2;
}
/* the frustum FrustumWidth x FrustumHeight (at 1 m), Near 2, Far Range along the camera L; every switch of the map (an
 * AnimatedMovingMech's death erases its group's entry) not
 * sleeping, available (+0x91), CanEyePowerActivate and not a used OneTimeUse (+0x80), within Range of the
 * camera, in front of it and whose box meets the frustum: the nearest. With EyePowerLineOfSightCheck, a ray on layer
 * 0x1f from the camera to the box centre pulled back by its largest half extent (at least 1) must be clear; with the
 * trigger's UseDesignerLineOfSightDist (+0x98) the pull-back is its DesignerLineOfSightDist (+0x9c) instead,
 * unclamped. */
int eagl_script_hack_find(EaglScript *s, const float L[16], float range, float fw, float fh,
                          int (*clear)(void *ctx, const float a[3], const float b[3]), void *ctx) {
    if (!s) return -1;
    EaFrustum f;
    ea_frustum(&f, fw, fh, 2.0f, range, L);
    const float cam[3] = { L[12], L[13], L[14] }, fwd[3] = { L[4], L[5], L[6] };
    int best = -1;
    float bd = 0.0f;
    for (int i = 0; i < s->n; i++) {
        Ent *e = &s->e[i];
        if (e->type != E_CSOT || !e->active || !e->available || !e->eye_ok) continue;
        /* (the search walks the map: an erased entry's switch is gone) */
        int reg = 0;
        for (int k = 0; k < s->neyem && !reg; k++) reg = s->eyem[k].csot == i;
        if (!reg) continue;
        if (e->onetime && e->eye_hacked) continue;
        float d0 = e->o->pos[0] - cam[0], d1 = e->o->pos[1] - cam[1], d2 = e->o->pos[2] - cam[2];
        float d = sqrtf(d2 * d2 + d0 * d0 + d1 * d1);
        if (!(d <= range) || !(0.0f <= fwd[0] * d0 + d1 * fwd[1] + d2 * fwd[2])) continue;
        HackBox b;
        if (!hack_box(s, e, &b) || hack_box_frustum(&f, &b) != 2) continue;
        if (best < 0 || d < bd) {
            bd = d;
            best = i;
        }
    }
    if (best >= 0 && s->e[best].eye_los) {
        HackBox b;
        hack_box(s, &s->e[best], &b);
        float m = b.h[1]; /* the largest half extent */
        if (m < b.h[2] || m < b.h[0]) {
            m = b.h[2];
            if (b.h[2] < b.h[0]) m = b.h[0];
        }
        if (m < 1.0f) m = 1.0f;
        if (s->e[best].eye_dlos) m = s->e[best].eye_dlos_d; /* +0x98 set -> +0x9c */
        float v[3] = { b.c[0] - cam[0], b.c[1] - cam[1], b.c[2] - cam[2] };
        float l = sqrtf(v[1] * v[1] + v[2] * v[2] + v[0] * v[0]);
        if (l != 0.0f) {
            float k = 1.0f / l;
            v[0] *= k;
            v[1] *= k;
            v[2] *= k;
        }
        float to[3] = { b.c[0] - v[0] * m, b.c[1] - v[1] * m, b.c[2] - v[2] * m };
        if (clear && !clear(ctx, cam, to)) best = -1;
    }
    return best;
}
int eagl_script_eye_mechs(const EaglScript *s, int *obj, uint32_t *key, int max) {
    if (!s) return 0;
    int n = 0;
    for (int k = 0; k < s->neyem && n < max; k++) {
        const struct EyeEnt *x = &s->eyem[k];
        if (x->mech < 0 || s->e[x->mech].obj < 0) continue;
        /* No bracket once the group's OneTimeUse switch has fired: the original hides it (observed in play of the Xbox
         * game). The static trace has not found that path yet: the original draws every map entry whose mech
         * lives and only the mech's death was found erasing one, while 1_91's Eye_bracket_01..06 have no
         * Group and no SuicideMessage. */
        if (x->csot >= 0 && s->e[x->csot].ot_used) continue;
        int j = n++; /* (insertion by key: std::map order) */
        while (j > 0 && key[j - 1] > x->key) {
            key[j] = key[j - 1];
            obj[j] = obj[j - 1];
            j--;
        }
        key[j] = x->key;
        obj[j] = s->e[x->mech].obj;
    }
    return n;
}
uint32_t eagl_script_eye_key(const EaglScript *s, int i) {
    return s && i >= 0 && i < s->n ? s->e[i].eye_key : 0;
}
int eagl_script_ent_pos(const EaglScript *s, int i, float p[3]) {
    if (!s || i < 0 || i >= s->n || !s->e[i].o) return 0;
    memcpy(p, s->e[i].o->pos, 12);
    return 1;
}
/* the hack's Activate on a switch: +0x80 = 1, then 0x162 to it with the player as the activator */
void eagl_script_hack_use(EaglScript *s, int i) {
    if (!s || i < 0 || i >= s->n || s->e[i].type != E_CSOT) return;
    Ent *e = &s->e[i];
    e->eye_hacked = 1;
    script_log(s, "%s: hacked (0x162)", e->o->name);
    s->activator = 0;
    csot_tele(s, e, i, T_ACTIVATE);
    s->activator = -1;
}
/* the hack's prompt: the trigger's record (ToyboxTextKey, eUseAnim; EyeHackToyboxTextKey in place
 * of the text when set), info byte +10 = 1.: an offer (0x1f5) is taken with no weapon pickup offered and no
 * prompt held, or over a hack prompt; the same text is not sent again. A withdrawal (0x1f6) clears only a hack prompt.
 */
void eagl_script_hack_prompt(EaglScript *s, int i, int offer_it, int pickup_here) {
    if (!s) return;
    if (!offer_it) {
        if (s->prompt_hack) {
            s->offer = -1;
            s->prompt.text = 0;
            s->prompt_hack = 0;
            script_log(s, "the hack prompt is withdrawn");
        }
        return;
    }
    if (i < 0 || i >= s->n) return;
    Ent *e = &s->e[i];
    uint32_t text = e->eye_text ? e->eye_text : e->text_key;
    if (s->offer >= 0 && s->prompt.text == text) return;
    if (!((!pickup_here && s->offer < 0) || s->prompt_hack)) return;
    s->offer = i;
    s->prompt_from = i;
    memset(&s->prompt, 0, sizeof(s->prompt));
    s->prompt.text = text;
    s->prompt.type = e->use_anim;
    s->prompt_hack = 1;
    script_log(s, "%s offers the hack prompt (text #%08x)", e->o->name, (unsigned)text);
}
/* the player's prompt for its CSA box: +0x4c8 held, +0x4ca the hack's, +0x4c0 its text (the key here) */
int eagl_script_prompt_state(const EaglScript *s, int *hack, uint32_t *text) {
    if (hack) *hack = s && s->offer >= 0 && s->prompt_hack;
    if (text) *text = s && s->offer >= 0 ? s->prompt.text : 0;
    return s && s->offer >= 0;
}
void eagl_script_prompt_drop(EaglScript *s) {
    if (s) {
        s->offer = -1;
        s->prompt_hack = 0;
    }
} /* +0x4c8 = 0 */
int eagl_script_use_offered(const EaglScript *s) {
    return s && s->offer >= 0;
}
int eagl_script_use_anim(const EaglScript *s) {
    return s && s->offer >= 0 ? s->prompt.type : -1;
} /* +4: eUseAnim */
const EaglPrompt *eagl_script_prompt(const EaglScript *s) {
    return s ? &s->prompt : NULL;
}
void eagl_script_prompt_rearm(EaglScript *s) {
    if (!s || s->prompt_from < 0) return;
    s->offer = s->prompt_from;
    script_log(s, "the player holds %s's use prompt again", s->e[s->offer].o->name);
}
#ifdef GERA_PROF
extern void (*eagl_prof_mark)(const char *label); /* (main.c's profiler: the stages of the script step) */
#define SPM(l) (eagl_prof_mark ? eagl_prof_mark(l) : (void)0)
#else
#define SPM(l) ((void)0)
#endif
void eagl_script_step(EaglScript *s, const float *player, int use, float dt, int frame) {
    if (!s) return;
    s->frame = frame;
#ifdef GERA_HOST
    elists_check(s, player);
#elif defined(GERA_PROF)
    if (frame % 256 == 0) elists_check(s, player);
#endif
    float vb = (float)(int)(dt * 59.94f + 0.5f); /* the engine's step in v-blanks */
    s->has_player = player != NULL;
    if (player) memcpy(s->player, player, 12);
    /* (GERA: only with one scheduled (spawn_schedule) and not made yet) */
    if (s->create_pend) {
        s->create_pend = 0;
        for (int i = 0; i < s->n; i++) { /* the delayed creation telegrams (0x85) */
            if (s->e[i].type == E_SPAWN && s->e[i].create_at >= 0 && s->e[i].create_at <= frame)
                spawn_create(s, &s->e[i]);
            if (s->e[i].create_at >= 0) s->create_pend = 1;
        }
    }
    eagl_stream_update(s->st); /* the world object's loader */
    SPM("script: timers");
    EL_EACH(s, EL_TIMER, i) { /* (profiling: "script: timers" is this loop alone now) */
        if (s->e[i].type == E_CSOT)
            csot_timer(s, &s->e[i], i, vb);
        else if (s->e[i].type == E_CSO)
            io_timer(s, &s->e[i], vb);
        else if (s->e[i].type == E_TRIG && s->e[i].tkind == TR_DDT)
            ddt_timer(s, &s->e[i], vb);
        else if (s->e[i].type == E_PTRIG)
            ptrig_timer(s, &s->e[i], vb);
        else if (s->e[i].type == E_POWERUP)
            pu_step(s, &s->e[i], i, vb);
        else if (s->e[i].type == E_TRIG && s->e[i].tkind == TR_FOG)
            fog_timer(s, &s->e[i], vb);
        else if (s->e[i].type == E_TRIG && s->e[i].tkind == TR_AOT)
            aot_timer(s, &s->e[i], vb);
    }
    SPM("script: timers: gags");
    gag_timers_update(s, vb);
    SPM("script: timers: mechs");
    mechs_timers(s, vb);
    SPM("script: timers: moving mechs");
    amm_timers(s, vb); /* AnimatedMovingMech's 0x85 and sound timers */
    SPM("script: timers: the rest");
    EL_EACH(s, EL_BAO, i) { /* BasicAnimatedObject's BasicAnimatedMechTimer */
        Ent *e = &s->e[i];
        if (e->bao && e->bao_t_on && !((e->bao_t -= vb) > 0.0f)) {
            e->bao_t_on = 0;
            bao_kill(s, e, "BasicAnimatedMechTimer");
        }
    }
    SPM("script: timers: TimerTriggers");
    timers_update(s, vb);
    SPM("script: timers: the rest");
    rc_timers(s, vb); /* Target_RandomCycle / ProjectileGenerator_MachineGun */
    fade_timers(s, vb);
    for (int i = 0; i < s->ndir; i++) /* PlaySound WaitForSoundEnd: message 199 at the end */
        if (s->dir[i].used && s->dir[i].snd && !(s->has_au && s->au.playing && s->au.playing(s->dir[i].snd))) {
            s->dir[i].snd = 0;
            script_log(s, "%s: sound ended", s->e[s->dir[i].owner].o->name);
            d_advance(s, i);
        }
    SPM("script: volumes");
#ifdef GERA_PROF
    uint64_t vp_t0 = vp_now();
    g_vp_on = 1;
    g_vp_nmsg = g_vp_nev = 0;
    g_vp_ndel = 0;
    memset(g_vp_type, 0, sizeof(g_vp_type));
    memset(g_vp_inner, 0, sizeof(g_vp_inner));
#endif
    /* the use button: the prompt starts the use
     * animation; 0x162 goes to every trigger the player is in */
    if (use && player) {
        if (s->offer >= 0) {
            script_log(s, "player uses %s (%s)", s->e[s->offer].o->name, use_anim_name(s->e[s->offer].use_anim));
            s->offer = -1;
        } else
            script_log(s, "player presses use");
        /* the player's index while the original runs */
        s->activator = 0;
        EL_EACH(s, EL_VOL, i) {
            Ent *e = &s->e[i];
            if (!e->has_vol || !*e->insp) continue;
            if (e->type == E_BASIC)
                bt_tele(s, e, i, T_ACTIVATE);
            else if (e->type == E_CSOT)
                csot_tele(s, e, i, T_ACTIVATE);
            else if (e->type == E_ETRIG)
                etrig_tele(s, i, T_ACTIVATE);
            else if (e->type == E_GAG)
                gag_tele(s, e, T_ACTIVATE);
            else if (e->type == E_TRIG)
                trig_tele(s, e, i, T_ACTIVATE);
            else if (e->type == E_LADDER)
                ladder_tele(s, e, i, T_ACTIVATE);
            else if (e->type == E_ZIP)
                zip_tele(s, e, i, T_ACTIVATE);
            /* the zone itself takes 0x162 */
            else if (e->type == E_CSO)
                io_tele(s, e, i, NULL, T_ACTIVATE);
        }
        s->activator = -1;
    }
    EL_EACH(s, EL_VOL, i) {
        Ent *e = &s->e[i];
        int in;
        if (s->volb) { /* (GERA: outside its bounding sphere and not inside before: */
            in = player && !volb_out(&s->volb[i_k], player) ? in_volume(e, player) : 0; /* the entity isn't read) */
            if (in == ((const int *)(s->e + s->nobj))[i]) continue;
        } else {
            if (!e->has_vol) continue;
            in = player ? in_volume(e, player) : 0;
            if (in == *e->insp) continue;
        }
#ifdef GERA_PROF
        uint64_t ve0 = vp_now();
        uint32_t vn0 = g_vp_ndel;
#endif
        if (e->type == E_BASIC) {
            script_log(s, "player %s %s", in ? "enters" : "leaves", e->o->name);
            bt_tele(s, e, i, in ? T_ENTER : T_EXIT);
        } else if (e->type == E_CSOT) {
            script_log(s, "player %s %s", in ? "enters" : "leaves", e->o->name);
            csot_tele(s, e, i, in ? T_ENTER : T_EXIT);
        } else if (e->type == E_ETRIG) {
            script_log(s, "player %s %s", in ? "enters" : "leaves", e->o->name);
            etrig_tele(s, i, in ? T_ENTER : T_EXIT);
        }
        else if (e->type == E_PLT) {
            script_log(s, "player %s %s", in ? "enters" : "leaves", e->o->name);
            *e->insp = in;
        }
        /* 0x160 */
        else if (e->type == E_PAREA) {
            *e->insp = in;
            if (in && e->pa_player) parea_spawn(s, e, player, "the player");
        } else if (e->type == E_GAG) {
            script_log(s, "player %s %s", in ? "enters" : "leaves", e->o->name);
            *e->insp = in;
            gag_tele(s, e, in ? T_ENTER : T_EXIT);
        } else if (e->type == E_TRIG) {
            script_log(s, "player %s %s", in ? "enters" : "leaves", e->o->name);
            *e->insp = in;
            trig_tele(s, e, i, in ? T_ENTER : T_EXIT);
        } else if (e->type == E_LADDER) {
            script_log(s, "player %s %s", in ? "enters" : "leaves", e->o->name);
            ladder_tele(s, e, i, in ? T_ENTER : T_EXIT);
        } else if (e->type == E_ZIP) {
            script_log(s, "player %s %s", in ? "enters" : "leaves", e->o->name);
            zip_tele(s, e, i, in ? T_ENTER : T_EXIT);
        }
        /* root 0x160 / 0x161 */
        else if (e->type == E_CSO) {
            *e->insp = in;
            io_tele(s, e, i, NULL, in ? T_ENTER : T_EXIT);
        } else {
            *e->insp = in;
            if (in) script_log(s, "player enters %s", e->o->name);
            if (in && e->type == E_ARENA) arena_enter(s, e, i);
            if (in && e->type == E_AIRLOCK) airlock_enter(s, e, i);
        }
#ifdef GERA_PROF
        {
            uint32_t us = (uint32_t)(vp_now() - ve0); /* the 8 longest volume events */
            int k = g_vp_nev < 8 ? g_vp_nev++ : 7;
            if (!(k == 7 && g_vp_nev == 8 && g_vp_ev[7].us >= us)) {
                while (k > 0 && g_vp_ev[k - 1].us < us) {
                    g_vp_ev[k] = g_vp_ev[k - 1];
                    k--;
                }
                g_vp_ev[k].name = e->o->name;
                g_vp_ev[k].type = e->type;
                g_vp_ev[k].ev = in;
                g_vp_ev[k].us = us;
                g_vp_ev[k].ndel = g_vp_ndel - vn0;
            }
        }
#endif
    }
#ifdef GERA_PROF
    g_vp_on = 0;
    {
        uint32_t tot = (uint32_t)(vp_now() - vp_t0);
        if (tot >= 20000 && eagl_prof_note) {
            static const char *const TN[E_NTYPES + 2] = { "BasicTrigger",
                                                          "ArenaTrigger",
                                                          "AirlockTrigger",
                                                          "spawner",
                                                          "CSOTrigger",
                                                          "encounter",
                                                          "EventTrigger",
                                                          "PlayerLocationTrigger",
                                                          "squad",
                                                          "soldier entity",
                                                          "GagTrigger",
                                                          "GagDirector",
                                                          "action",
                                                          "Trigger",
                                                          "ProximityTrigger",
                                                          "PlayerComponent",
                                                          "waypoint",
                                                          "powerup",
                                                          "PlayerArea",
                                                          "ladder",
                                                          "zip line",
                                                          "ContextSensitiveObject",
                                                          "AnimatedCamera",
                                                          "AnimatedObjectComponent",
                                                          "Target_RandomCycle",
                                                          "ProjectileGenerator",
                                                          "the mechs' scripts",
                                                          "user hook + the soldiers' gags" };
            char line[1600];
            int l = snprintf(line, sizeof line, "VOL f%d: %.1f ms, %u deliveries; events:", frame, tot / 1000.0,
                             (unsigned)g_vp_ndel);
            for (int k = 0; k < g_vp_nev && l < (int)sizeof line - 120; k++)
                l += snprintf(line + l, sizeof line - l, " %s (%s) %s %.1f ms, %u deliveries;", g_vp_ev[k].name,
                              TN[g_vp_ev[k].type], g_vp_ev[k].ev ? "enter" : "leave", g_vp_ev[k].us / 1000.0,
                              (unsigned)g_vp_ev[k].ndel);
            l += snprintf(line + l, sizeof line - l, " | receivers by type (own time):");
            for (int r = 0; r < 6 && l < (int)sizeof line - 80; r++) {
                int b = -1;
                for (int k = 0; k < E_NTYPES + 2; k++)
                    if (g_vp_type[k] && (b < 0 || g_vp_type[k] > g_vp_type[b])) b = k;
                if (b < 0 || g_vp_type[b] < 100) break;
                l += snprintf(line + l, sizeof line - l, " %s %.1f;", TN[b], g_vp_type[b] / 1000.0);
                g_vp_type[b] = 0;
            }
            l += snprintf(line + l, sizeof line - l, " | longest deliveries (inclusive):");
            for (int k = 0; k < g_vp_nmsg && l < (int)sizeof line - 100; k++) {
                char b[16], nb[48];
                const char *n = g_vp_msg[k].kind == M_USER ? crcname(s, g_vp_msg[k].id, b) : msgid_name(g_vp_msg[k].id);
                if (g_vp_msg[k].kind == M_USER)
                    snprintf(nb, sizeof nb, "'%s'", n ? n : "?");
                else if (n)
                    snprintf(nb, sizeof nb, "%s", n);
                else
                    snprintf(nb, sizeof nb, "MSGID #%u", (unsigned)g_vp_msg[k].id);
                l += snprintf(line + l, sizeof line - l, " %s from %s d%d %.1f;", nb,
                              g_vp_msg[k].sender >= 0 ? s->e[g_vp_msg[k].sender].o->name : "-", g_vp_msg[k].depth,
                              g_vp_msg[k].us / 1000.0);
            }
            eagl_prof_note(line);
        }
    }
#endif
    SPM("script: AI update");
    SPM("script: AI: sorting");
    SPC(5, (uint64_t)s->n);
    /* . (GERA, 60 fps: the encounters' GEAR rules and schedulers, the squads' node scans (a
     * budget per update) and the interactive objects run once per update of the original, through the 30 Hz
     * gate with the v-blanks summed, step60.h; every frame at 30 fps, as before) */
    {
        float av = step_gate(&s->ai_acc, vb);
        if (av >= 0.0f) ai_update(s, av);
    }
    SPM("script: AI: shared behaviour timers and squad spawns");
    eagl_npcsm_meat_step(vb); /* the meat-shield captors' cool-down */
    /* the behaviours' shared timers */
    eagl_npcsm_world_step(vb);
    squads_update(s);
    SPM("script: particle systems");
    eagl_parts_update(s->parts, vb); /* the systems (world update), then the clock */
}

void eagl_script_set_health_hook(EaglScript *s, EaglHealthHook fn, EaglLivingHook live, void *ctx) {
    if (s) {
        s->hp_hook = fn;
        s->live_hook = live;
        s->hp_ctx = ctx;
    }
}
void eagl_script_set_ck_child_hook(EaglScript *s, EaglCkChildHook fn, void *ctx) {
    if (!s) return;
    s->ck_child_hook = fn;
    s->ck_child_ctx = ctx;
}
void eagl_script_set_enc_hook(EaglScript *s, EaglEncHook fn, void *ctx) {
    if (!s) return;
    s->enc_hook = fn;
    s->enc_ctx = ctx;
    for (int i = 0; fn && i < s->n; i++) /* encounters that started already */
        if (s->e[i].type == E_ENC && (s->e[i].eflags & 8)) fn(ctx, i, s->e[i].team, s->e[i].aware);
}
/* CallOutPlayerLocation's trigger (over the list, creation order): inside (+0x4d), not spent (+0x4c),
 * its PlaySoundSample (+0x48) not "none" */
int eagl_script_plt_callout(void *ctx, uint32_t *alias) {
    EaglScript *s = ctx;
    if (!s) return -1;
    uint32_t none = eagl_crc32("none");
    for (int i = 0; i < s->n; i++) {
        const Ent *e = &s->e[i];
        if (e->type != E_PLT || !e->plt_on || !*e->insp || e->plt_alias == none) continue;
        if (alias) *alias = e->plt_alias;
        return i;
    }
    return -1;
}
void eagl_script_plt_spent(void *ctx, int i) { /* OneShotAudio -> +0x4c = 0 */
    EaglScript *s = ctx;
    if (!s || i < 0 || i >= s->n || s->e[i].type != E_PLT) return;
    if (s->e[i].plt_oneshot) {
        s->e[i].plt_on = 0;
        script_log(s, "PlayerLocationTrigger %s: callout spent", s->e[i].o->name);
    }
}
int eagl_script_npc_encounter(const EaglScript *s, const void *npc, int *team) {
    EL_EACH(s, EL_SBE, i) {
        const Ent *e = &s->e[i];
        if (!e->npc || (const void *)e->o != npc) continue;
        int q = find_squad(s, e->squad_crc);
        if (q < 0 || s->e[q].senc < 0) return -1;
        if (team) *team = s->e[s->e[q].senc].team;
        return s->e[q].senc;
    }
    return -1;
}
/* the encounter's Team (+0x5dc) changed (an ally encounter turning hostile, root) */
void eagl_script_set_encounter_team(EaglScript *s, int enc, int team) {
    if (!s || enc < 0 || enc >= s->n || s->e[enc].type != E_ENC) return;
    script_log(s, "%s: Team %d -> %d", s->e[enc].o->name, s->e[enc].team, team);
    s->e[enc].team = team;
}
/* by the squad's name CRC (a vehicle AI's instance Squad field) */
int eagl_script_squad_encounter(const EaglScript *s, uint32_t squad_crc, int *team) {
    int q = s ? find_squad(s, squad_crc) : -1;
    if (q < 0 || s->e[q].senc < 0) return -1;
    if (team) *team = s->e[s->e[q].senc].team;
    return s->e[q].senc;
}
EaglSquadAI *eagl_script_squad_ai(const EaglScript *s, uint32_t squad_crc) {
    int q = s ? find_squad(s, squad_crc) : -1;
    return q < 0 ? NULL : s->e[q].sai;
}
EaglSquadAI *eagl_script_npc_squad(const EaglScript *s, const void *npc) {
    EL_EACH(s, EL_SBE, i) {
        const Ent *e = &s->e[i];
        if (!e->npc || (const void *)e->o != npc) continue;
        int q = find_squad(s, e->squad_crc);
        return q < 0 ? NULL : s->e[q].sai;
    }
    return NULL;
}
void eagl_script_describe_squads(const EaglScript *s, EaglLogFn log) {
    for (int i = 0; s && log && i < s->n; i++)
        if (s->e[i].type == E_SQUAD && s->e[i].sai && s->e[i].sai->active) eagl_squad_describe(s->e[i].sai, log);
}
void eagl_script_set_audio(EaglScript *s, const EaglAudio *a) {
    if (!s) return;
    if (a) {
        s->au = *a;
        s->has_au = 1;
    } else
        s->has_au = 0;
}
/* (process-wide: drawn with or without a script) */
uint32_t eagl_script_rand(void *ctx) {
    return script_random((EaglScript *)ctx);
}
/* the HUD's objective list entry n (1..10; the text key, shown, completed): 0 when n is
 * past the list */
int eagl_script_objective(const EaglScript *s, int n, uint32_t *text, int *shown, int *done) {
    if (!s || n < 1 || n > 10) return 0;
    if (text) *text = s->obj[n - 1].text;
    if (shown) *shown = s->obj[n - 1].shown;
    if (done) *done = s->obj[n - 1].done;
    return 1;
}
int eagl_script_waypoint(const EaglScript *s, float pos[3], int *type) {
    if (!s || s->cur_wp < 0 || !s->wp_drawn) return 0;
    const Ent *e = &s->e[s->cur_wp];
    memcpy(pos, e->o->pos, 12);
    *type = e->wtype; /* its Type */
    return 1;
}
void eagl_script_post_user(EaglScript *s, uint32_t msg) {
    if (s) broadcast(s, M_USER, msg, -1, 0);
}
void eagl_script_set_user_hook(EaglScript *s, void (*fn)(void *ctx, uint32_t msg), void *ctx) {
    if (s) {
        s->user_hook = fn;
        s->user_ctx = ctx;
    }
}
void eagl_script_set_skybox_hook(EaglScript *s, void (*fn)(void *ctx, int index), void *ctx) {
    if (s) {
        s->sky_hook = fn;
        s->sky_ctx = ctx;
    }
}
void eagl_script_set_fog_host(EaglScript *s, const EaglFogHost *h) {
    if (s) {
        s->has_fh = h != NULL;
        if (h) s->fh = *h;
    }
}

void eagl_script_describe(const EaglScript *s, EaglLogFn log) {
    if (!s || !log) return;
    char line[256];
    for (int i = 0; i < s->n; i++) {
        const Ent *e = &s->e[i];
        if (e->type != E_SPAWN) continue;
        snprintf(line, sizeof(line), "  spawner %-36s %-18s %s", e->o->name, field_str(s, e->o, "TriggerClass"),
                 e->sstate == SS_CREATED                           ? "created"
                 : e->sstate == SS_DEAD || e->sstate == SS_NOCHILD ? "destroyed"
                 : e->create_at >= 0                               ? "creating"
                                                                   : "waiting");
        log(line);
    }
    for (int i = 0; i < s->n; i++) {
        const Ent *e = &s->e[i];
        if (e->type != E_ENC) continue;
        int alive = 0;
        for (int q = 0; q < e->nsq; q++) alive += squad_alive(&s->e[e->sq[q]]);
        snprintf(line, sizeof(line), "  encounter %-24s %s%s%s%s, %d soldiers alive", e->ename,
                 e->eflags & 4   ? "ended"
                 : e->eflags & 2 ? "active"
                 : e->eflags & 1 ? "frozen"
                                 : "waiting",
                 e->gb ? ", GEAR " : "", e->gb ? e->gb->file : "", "", alive);
        log(line);
    }
    snprintf(line, sizeof(line), "  soldiers: %d of %d", s->npc_count, s->lv.npc_max);
    log(line);
    int k = snprintf(line, sizeof(line), "  resident chunks:");
    int32_t rc[64];
    int rdel[64], nr = eagl_stream_list(s->st, rc, rdel, 64);
    for (int i = 0; i < nr && k < (int)sizeof(line) - 16; i++)
        k += snprintf(line + k, sizeof(line) - k, rc[i] < 0 ? " a%d%s" : " %d%s", (int)(rc[i] & 0x7FFFFFFF),
                      rdel[i] ? "(deleted)" : "");
    log(line);
}

int eagl_script_npcs(const EaglScript *s, const BpdObject **out, int max) {
    int k = 0;
    EL_EACH(s, EL_SBE, i) {
        if (k >= max) break;
        if (s->e[i].npc) out[k++] = s->e[i].o;
    }
    return k;
}
/* (the encounter's investigate point, CIdleState / CAlertState 0x65 / 0x66): ThreatPoints is a string of
 * letters; one at random (the game's generator, only when the string is not empty) names the
 * CommandPoint "<EncounterName>_CP_<letter>" (sprintf, CRC, map); its position */
int eagl_script_enc_threat_point(EaglScript *s, int enc, float out[3]) {
    if (!s || enc < 0 || enc >= s->n) return 0;
    const Ent *e = &s->e[enc];
    const char *tp = field_str(s, e->o, "ThreatPoints");
    int n = (int)strlen(tp);
    if (n <= 0) return 0;
    int64_t r = script_random(s) & 0x7FFFFFFF;
    int k = (int)((r * (int64_t)n) >> 31);
    char nm[96];
    snprintf(nm, sizeof(nm), "%s_CP_%c", field_str(s, e->o, "EncounterName"), tp[k]);
    uint32_t c = eagl_crc32(nm);
    for (int i = s->ncp - 1; i >= 0; i--)
        if (s->cp_crc[i] == c) {
            memcpy(out, s->cp_pos[i], 12);
            script_log(s, "%s: investigate point %s (%.2f %.2f %.2f)", e->ename, nm, out[0], out[1], out[2]);
            return 1;
        }
    script_log(s, "%s: no investigate point %s", e->ename, nm);
    return 0;
}

/* sprintf "%s_CP_%c" with the encounter's EncounterName, its CRC, the map
 * (the end: none) */
int eagl_script_enc_cmd_point(EaglScript *s, int enc, int letter, float out[3]) {
    if (!s || enc < 0 || enc >= s->n) return 0;
    const Ent *e = &s->e[enc];
    char nm[96];
    snprintf(nm, sizeof(nm), "%s_CP_%c", field_str(s, e->o, "EncounterName"), (char)letter);
    uint32_t c = eagl_crc32(nm);
    for (int i = s->ncp - 1; i >= 0; i--)
        if (s->cp_crc[i] == c) {
            memcpy(out, s->cp_pos[i], 12);
            return 1;
        }
    script_log(s, "%s: no patrol point %s", e->ename, nm);
    return 0;
}

/* ================================================================ the checkpoint
 * (mode 1) / (mode 2): the HUD's objectives come first, then (after the fog) telegram
 * 0x207 to every script object in the binding table's order (.bpd instance order), each class
 * writing or reading its own state through the serializers. GERA keeps the original's field
 * widths and order per class; the classes GERA does not run (BasicNeutralObject, the
 * multiplayer TicketsTrigger and TugOfWarTrigger, the characters') write nothing. */
void eagl_script_set_ckpt_hook(EaglScript *s, void (*fn)(void *ctx, int id), void *ctx) {
    if (s) {
        s->ck_hook = fn;
        s->ck_ctx = ctx;
    }
}
void eagl_script_set_eye_hook(EaglScript *s, void (*fn)(void *ctx, float mult), void *ctx) {
    if (s) {
        s->eye_hook = fn;
        s->eye_ctx = ctx;
    }
}
/* GERA (the debug menu's Jump to Checkpoint; eagl_ckjump.h): */
/* the level's SavePoints by SavePointID (an id twice: the first one's name); their count */
int eagl_script_savepoints(const EaglScript *s, int *ids, const char **names, int max) {
    int n = 0;
    for (int i = 0; s && i < s->n; i++) {
        const Ent *e = &s->e[i];
        if (e->type != E_TRIG || e->tkind != TR_SAVE) continue;
        int k = 0;
        while (k < n && ids[k] != e->key) k++;
        if (k < n || n == max) continue;
        int j = n++;
        while (j > 0 && ids[j - 1] > e->key) {
            ids[j] = ids[j - 1];
            names[j] = names[j - 1];
            j--;
        }
        ids[j] = e->key;
        names[j] = e->o->name;
    }
    return n;
}
/* ... and one taken as if the player had entered it: every SavePoint with that SavePointID marked taken
 * (+0x28), the host's once (whether it was enabled or not) */
void eagl_script_savepoint_take(EaglScript *s, int id) {
    int any = 0;
    for (int i = 0; s && i < s->n; i++) {
        Ent *e = &s->e[i];
        if (e->type != E_TRIG || e->tkind != TR_SAVE || e->key != id) continue;
        e->fired = 1;
        any = 1;
        script_log(s, "%s: checkpoint %d taken (debug menu: Jump to Checkpoint)", e->o->name, id);
    }
    if (any && s->ck_hook) s->ck_hook(s->ck_ctx, id);
}
/* the count 10 (6 bits, read back and dropped), then per record +4 / +6 (GERA: done / shown; the bonus
 * flag +5 and the text +0 are not kept: an Objective_Master sets them again) */
void eagl_script_ckpt_hud(EaglScript *s, EaglCkpt *c) {
    if (!s) return;
    int32_t n = 10;
    eagl_ckpt_int(c, &n, 6);
    for (int k = 0; k < 10; k++) {
        uint8_t d = (uint8_t)(s->obj[k].done != 0), sh = (uint8_t)(s->obj[k].shown != 0);
        eagl_ckpt_bool(c, &d);
        eagl_ckpt_bool(c, &sh);
        if (eagl_ckpt_reading(c)) {
            s->obj[k].done = d;
            s->obj[k].shown = sh;
        }
    }
}
/* a two-state trigger's states (BasicTrigger with Activatable or OneShot
 * CameraShakeTrigger with OneShot): ActiveState writes 0, InActiveState 1 (2 bits); read back, the other state's
 * index switches to it, the same one changes nothing */
static int ck_two(EaglCkpt *c, int active) {
    int32_t v = active ? 0 : 1;
    eagl_ckpt_int(c, &v, 2);
    if (!eagl_ckpt_reading(c)) return active;
    if (active && v == 1) return 0;
    if (!active && v == 0) return 1;
    return active;
}
/* GagTrigger indices: WaitForMessageState 0 (the root; the same with WaitForMessageInstead),
 * NotYetTriggeredState 1, AlreadyTriggeredState 2, DoneState 3; 3 bits */
static const int GT_CK[4] = { 1, 2, 3, 0 }; /* GT_NOTYET, GT_ALREADY, GT_DONE, GT_WAIT -> index */
static const int CK_GT[4] = { GT_WAIT, GT_NOTYET, GT_ALREADY, GT_DONE };
static void ck_spawner(EaglScript *s, Ent *e, EaglCkpt *c);
static void ck_ent(EaglScript *s, int i, EaglCkpt *c) {
    Ent *e = &s->e[i];
    int rd = eagl_ckpt_reading(c);
#ifdef CK_TRACE
    if (!rd)
        fprintf(stderr, "ckw %u %s %d %d %d\n", (unsigned)(c->wbyte * 8 + 8 - c->wbits), e->o->name, e->type, e->tkind,
                e->type == E_SPAWN ? e->smode : -9);
#endif
    switch (e->type) {
        case E_BASIC:
            if (e->activatable || e->oneshot) {
                int a = ck_two(c, e->active);
                if (a != e->active) trigger_set_active(s, e, a);
            }
            return;
        case E_GAG: {
            int32_t v = GT_CK[e->gstate & 3];
            eagl_ckpt_int(c, &v, 3);
            if (rd && v >= 0 && v < 4) gag_state(s, e, CK_GT[v]); /* (other values change nothing) */
            return;
        }
        /* ParticleTrigger: +0x24, set -> cleared and again */
        case E_PTRIG: {
            uint8_t b = (uint8_t)(e->pact != 0);
            eagl_ckpt_bool(c, &b);
            if (rd && b) {
                e->pact = 0;
                ptrig_activate(s, e, 0);
            }
            return;
        }
        /* BasicPowerup: WaitToCreate 0, WaitToDelete 1, Done 2, WaitToRespawn 3 */
        case E_POWERUP: {
            static const int W[4] = { 0, 1, 3, 2 }; /* GERA pu_state -> the state's index */
            int32_t v = W[e->pu_state & 3];
            eagl_ckpt_int(c, &v, 3);
            if (!rd) return;
            if (e->pu_comp < 0 && e->pu_comp != -1000) e->pu_init = 1; /* (Init ran before the restore) */
            if (v == 0)
                e->pu_state = 0; /* WaitToCreate */
            else if (v == 1 || v == 3)
                e->pu_state = e->pu_h >= 0 ? 1 : 0; /* the pickup made at init: WaitToDelete */
            else
                e->pu_state = 3; /* Done (the pickup the init made is not removed) */
            script_log(s, "%s: restored %s", e->o->name,
                       e->pu_state == 1   ? "WaitToDelete"
                       : e->pu_state == 3 ? "Done"
                                          : "WaitToCreate");
            return;
        }
        case E_SPAWN: ck_spawner(s, e, c); return;
        case E_TRIG: break;
        default: return;
    }
    switch (e->tkind) {
        case TR_CSHAKE:
            if (e->oneshot) {
                int a = ck_two(c, e->active);
                if (a != e->active) trigger_set_active(s, e, a);
            }
            return;
        /* AudioTriggers: NotYetTriggered 0 / Done 1; */
        case TR_PATHF:
        /* read back, each re-enters its own state: no change */
        case TR_BUSS: {
            int32_t v = e->fired ? 1 : 0;
            eagl_ckpt_int(c, &v, 2);
            return;
        }
        case TR_SAVE: { /* +0x28 taken, +0x29 enabled */
            uint8_t f = (uint8_t)(e->fired != 0), en = (uint8_t)(e->enabled != 0);
            eagl_ckpt_bool(c, &f);
            eagl_ckpt_bool(c, &en);
            if (rd) {
                e->fired = f;
                e->enabled = en;
            }
            return;
        }
        /* +0x48, "the current one" drawn */
        case TR_WAYPOINT: {
            uint8_t f = (uint8_t)(e->fired != 0), cur = (uint8_t)(s->cur_wp == i), dr = (uint8_t)(s->wp_drawn != 0);
            eagl_ckpt_bool(c, &f);
            eagl_ckpt_bool(c, &cur);
            eagl_ckpt_bool(c, &dr);
            if (!rd) return;
            e->fired = f;
            s->wp_drawn = dr;
            if (cur) s->cur_wp = i;
            if (dr && cur && e->wtype == 1 && !e->nph) wp_create(s, e); /* = 1 and no markers */
            return;
        }
        /* +0x90; set -> cleared, then AttachToPlayer: the target */
        case TR_AOT: {
            uint8_t b = (uint8_t)(e->ao_done != 0); /* cleared and the 1 v-blank timer 0x92, else MSGID_Ping */
            eagl_ckpt_bool(c, &b);
            if (rd && b) {
                e->ao_done = 0;
                if (field_int(s, e->o, "AttachToPlayer", 0) & 0xFF) {
                    e->ao_tgt = 0;
                    e->ao_t = 1.0f;
                } else
                    aot_ping(s, e, i);
            }
            return;
        }
        default: return;
    }
}
/* the spawner (root table: 0x207): +0x170 the count (8 bits), the child flag +0x1a5, "the
 * child's state follows" (writing: a child object), +0x178 / +0x179 / +0x17a / +0x17d / +0x17b / +0x17c (GERA keeps
 * active178, pending179, 0, 0, 0 and the CreateGroupByIdState wait in those slots); the child's when both are
 * set. Read back with the flag: no child yet -> count + 1, the pending creation telegram 0x85 cancelled,
 * created now (count - 1), its state read, ChildCreatedState. Without it nothing changes (a
 * StartOnInitialize object is made one tick later by its pending 0x85, as at the start: GERA made it at init). */
static void ck_spawner(EaglScript *s, Ent *e, EaglCkpt *c) {
    int rd = eagl_ckpt_reading(c);
    int have = e->sstate == SS_CREATED && (e->bao ? e->bao_h >= 0 : e->obj >= 0 && eagl_objects_alive(s->w, e->obj));
    int32_t cnt = e->count;
    eagl_ckpt_int(c, &cnt, 8);
    uint8_t a = (uint8_t)have, b = (uint8_t)(have && !rd);
    uint8_t f178 = (uint8_t)(e->active178 != 0), f179 = (uint8_t)(e->pending179 != 0), f17a = 0, f17d = 0, f17b = 0,
            f17c = (uint8_t)(e->cgbi != 0);
    eagl_ckpt_bool(c, &a);
    eagl_ckpt_bool(c, &b);
    eagl_ckpt_bool(c, &f178);
    eagl_ckpt_bool(c, &f179);
    eagl_ckpt_bool(c, &f17a);
    eagl_ckpt_bool(c, &f17d);
    eagl_ckpt_bool(c, &f17b);
    eagl_ckpt_bool(c, &f17c);
    /* (a CAnimObject's is, the debug print: it writes nothing) */
    if (!rd) {
        if (a && b && e->obj >= 0) eagl_objects_ckpt_child(s->w, e->obj, c);
        return;
    }
    e->count = cnt;
    e->active178 = f178;
    e->pending179 = f179;
    e->cgbi = f17c;
    if (!a) return;
    if (!have) {
        e->count++;
        e->create_at = -1;
        e->sstate = SS_WAIT;
        spawn_create(s, e);
        if (e->obj >= 0 && s->ck_child_hook) s->ck_child_hook(s->ck_child_ctx, e->obj); /* (GERA) */
    }
    if (b && e->obj >= 0) eagl_objects_ckpt_child(s->w, e->obj, c);
    e->sstate = SS_CREATED; /* ChildCreatedState */
    script_log(s, "%s: restored as created (count %d)", e->o->name, e->count);
}
void eagl_script_ckpt_objects(EaglScript *s, EaglCkpt *c) {
    if (!s) return;
    for (int i = 0; i < s->n; i++) ck_ent(s, i, c);
}
/* the restart's compartments: the kept ids (+0x258) and flags (+0x268); the non-airlock ones first, then
 * the airlock ones, each as one request with reset and force. An id that was only requested gets
 * its ready telegram (the n-th new id: Chunk1Ready / Chunk2Ready / Chunk3Ready, the airlock's 0x246) for the request's
 * sender, found by the kept name; slots without one take the first id's. */
void eagl_script_start_saved(EaglScript *s, const int32_t ids[4], const uint8_t done[4], const char *sender) {
    if (!s) return;
    int ent = -1;
    if (sender && sender[0])
        for (int i = 0; i < s->n && ent < 0; i++)
            if (!strcmp(s->e[i].o->name, sender)) ent = i;
    for (int pass = 0; pass < 2; pass++) {
        int32_t r[4];
        int rd[4], any = 0, first = -1, firstrd = -1, k = 0;
        for (int i = 0; i < 4; i++) {
            int air = ids[i] < 0;
            r[i] = -1;
            rd[i] = -1;
            if (air != pass) continue;
            r[i] = ids[i];
            any = 1;
            if (!done[i]) rd[i] = pass ? 4 : k == 0 ? 1 : k == 1 ? 2 : 3;
            /* (local_3c: the first id's, -1 when it was loaded) */
            if (first < 0) {
                first = ids[i];
                firstrd = rd[i];
            }
            k++;
        }
        if (!any) continue;
        for (int i = 0; i < 4; i++)
            if ((ids[i] < 0) != pass) {
                r[i] = first;
                rd[i] = firstrd;
            }
        script_log(s, "restart: compartments %d %d %d %d requested (%s; sender %s)", r[0], r[1], r[2], r[3],
                   pass ? "airlock" : "arena", ent >= 0 ? s->e[ent].o->name : "none");
        eagl_stream_request(s->st, r, rd, ent, 1, 1);
    }
    eagl_stream_finish(s->st);
}
/* the compartments to keep: the resident ones (flag 1), then the queued ones not cancelled
 * (flag 0, +0x26 clear), at most 4 ("More than 4 unique cpt ids" otherwise); the remaining slots 0. And the last
 * request's sender. */
int eagl_script_ckpt_cpts(const EaglScript *s, int32_t ids[4], uint8_t done[4], char name[64]) {
    for (int i = 0; i < 4; i++) {
        ids[i] = 0;
        done[i] = 0;
    }
    if (!s) return 0;
    int32_t ch[16];
    int n = eagl_stream_list(s->st, ch, NULL, 16), k = 0;
    /* (marked deleted or not: the list +0x104) */
    for (int i = 0; i < n && k < 4; i++) {
        ids[k] = ch[i];
        done[k] = 1;
        k++;
    }
    k += eagl_stream_queued(s->st, ids + k, 4 - k);
    snprintf(name, 64, "%s", s->req_name);
    return k;
}
/* the level restart: every object of the level script made again from the .bpd (the script objects destroyed and
 * created, their init telegrams 0x4e / 0x61), as at the level's load.
 * Kept: the hosts GERA's main.c set, the world object's streaming (its resident compartments; the original requests the
 * saved ones next) and the game's random generator (is never re-seeded). */
void eagl_script_restart(EaglScript *s) {
    if (!s) return;
    /* (GERA) */
    for (int i = 0; i < s->n; i++)
        if (s->e[i].acm && s->e[i].acm_st == ACM_MOVE) acm_move_exit(s, &s->e[i]);
    EaglScript *n = eagl_script_init(s->b, s->w, &s->lv, s->log);
    if (!n) return;
    n->sky_hook = s->sky_hook;
    n->sky_ctx = s->sky_ctx;
    n->user_hook = s->user_hook;
    n->user_ctx = s->user_ctx;
    n->au = s->au;
    n->has_au = s->has_au;
    n->enc_hook = s->enc_hook;
    n->enc_ctx = s->enc_ctx;
    n->ck_child_hook = s->ck_child_hook;
    n->ck_child_ctx = s->ck_child_ctx;
    n->hp_hook = s->hp_hook;
    n->hp_ctx = s->hp_ctx;
    n->live_hook = s->live_hook;
    n->pk = s->pk;
    n->has_pk = s->has_pk;
    n->ng = s->ng;
    n->has_ng = s->has_ng;
    n->pl = s->pl;
    n->has_pl = s->has_pl;
    n->mv = s->mv;
    n->has_mv = s->has_mv;
    n->mh = s->mh;
    n->has_mh = s->has_mh;
    n->fh = s->fh;
    n->has_fh = s->has_fh;
    n->ck_hook = s->ck_hook;
    n->ck_ctx = s->ck_ctx;
    n->frame = s->frame;
    n->eye_hook = s->eye_hook;
    n->eye_ctx = s->eye_ctx;
    n->th = s->th;
    n->has_th = s->has_th;
    n->ch = s->ch;
    n->has_ch = s->has_ch;
    n->aoh = s->aoh;
    n->has_aoh = s->has_aoh;
    n->pgh = s->pgh;
    n->has_pgh = s->has_pgh;
    snprintf(n->req_name, sizeof n->req_name, "%s", s->req_name);
    EaglStream *keep = s->st;
    s->st = n->st;
    n->st = keep;
    EaglScript *old = malloc(sizeof *old);
    if (!old) {
        *s = *n;
        free(n);
        return;
    }
    *old = *s;
    *s = *n;
    free(n);
    eagl_script_free(old); /* the old objects and the new script's unused stream */
    if (s->parts) eagl_parts_set_rand(s->parts, eagl_script_rand, s); /* (init gave them the temporary) */
    eagl_objects_set_hook(s->w, obj_hook, s);
    eagl_objects_set_event_hook(s->w, obj_event, s);
    script_log(s, "level restart: %d script objects made again", s->n);
}

void eagl_script_free(EaglScript *s) {
    if (!s) return;
    for (int i = 0; i < s->n; i++) {
        Ent *e = &s->e[i];
        free(e->oh);
        free(e->h);
        free(e->rbits);
        free(e->sai);
        free(e->lis);
        free(e->var);
        free(e->mem);
        free(e->alive);
        free(e->ph);
        free(e->ptm);
        free(e->io_trig);
        free(e->sa);
        free(e->sb);
        eagl_ptrset_free(&e->nin);
        eagl_keyset_free(&e->oin);
        eagl_ptrset_free(&e->pa_in);
        free(e->trc);
        free(e->pg);
    }
    for (int i = 0; i < s->npi; i++) {
        free(s->pi[i]->ph);
        free(s->pi[i]);
    }
    free(s->pi);
    free(s->ac);
    free(s->ao);
    for (int i = 0; i < s->ngbc; i++) eagl_gear_free(s->gbc[i].gb);
    free(s->ga);
    free(s->dir);
    free(s->gt);
    free(s->obj_gdir);
    free(s->mech);
    free(s->obj_mech);
    eagl_stream_free(s->st);
    free(s->cp_crc);
    free(s->cp_pos);
    free(s->io_map);
    free(s->eyem);
    free(s->elm);
    free(s->volb);
    free(s->e);
    free(s->obj_ent);
    free(s->crcs);
    free(s->crcstr);
    free(s);
}

/* ---------------------------------------------------------------- NPC gags */
void eagl_script_set_npc_gags(EaglScript *s, const EaglNpcGagHost *h) {
    if (s) {
        s->has_ng = h != NULL;
        if (h) s->ng = *h;
    }
}
void eagl_script_set_player(EaglScript *s, const EaglPlayerHost *h) {
    if (s) {
        s->has_pl = h != NULL;
        if (h) s->pl = *h;
    }
}
void eagl_script_set_movies(EaglScript *s, const EaglMovieHost *h) {
    if (s) {
        s->has_mv = h != NULL;
        if (h) s->mv = *h;
    }
}
int eagl_script_next_level(const EaglScript *s, int *mission, int *level, int *savepoint) {
    if (!s || s->next_m < 0) return 0;
    *mission = s->next_m;
    *level = s->next_l;
    *savepoint = s->next_sp;
    return 1;
}
int eagl_script_level_end(EaglScript *s, int take) {
    if (!s) return 0;
    int v = s->level_end;
    if (take) s->level_end = 0;
    return v;
}
static int sbe_of(const EaglScript *s, const void *npc) {
    EL_EACH(s, EL_SBE, i) if (s->e[i].type == E_SBE && (const void *)s->e[i].o == npc) return i;
    return -1;
}
int eagl_script_npc_gag(EaglScript *s, const void *npc, const char *gag) {
    if (!s || !gag || !gag[0]) return 0;
    int i = sbe_of(s, npc);
    if (i < 0 || !s->e[i].npc) return 0;
    if (s->e[i].gdir < 0) {
        int di = new_dir(s, 'N', i, -1);
        s->e[i].gdir = di;
    }
    int di = s->e[i].gdir;
    script_log(s, "%s enters CGagState: gag '%s'", s->e[i].o->name, gag);
    if (s->dir[di].has_gag) {
        Ent *a = act_at(s, s->dir[di].gag, s->dir[di].idx);
        if (a) act_exit(s, di, a);
        s->dir[di].has_gag = 0;
    }
    d_goto(s, di, gag);
    return 1;
}
void eagl_script_npc_event(EaglScript *s, const void *npc, int id) {
    if (!s) return;
    int i = sbe_of(s, npc);
    if (i < 0 || s->e[i].gdir < 0 || !s->dir[s->e[i].gdir].has_gag) return;
    script_log(s, "%s: %s", s->e[i].o->name,
               id == 0x17c  ? "gag animation done (0x17c)"
               : id == 0xef ? "move done (0xef)"
                            : "gag event");
    d_advance(s, s->e[i].gdir);
}
void eagl_script_npc_gag_stop(EaglScript *s, const void *npc) {
    if (!s) return;
    int i = sbe_of(s, npc);
    if (i < 0 || s->e[i].gdir < 0) return;
    Dir *d = &s->dir[s->e[i].gdir];
    if (d->has_gag) script_log(s, "%s leaves CGagState: gag stopped", s->e[i].o->name);
    d->has_gag = 0;
    d->gag = 0;
    d->idx = -1;
    d->wait = 0;
}
/* the soldier's destruction: MSGID_IDied broadcast; its spawner's AliveState takes the
 * one from its own NPC (the sender's id = the spawner's +0x2c, or its = +0x28) into Dead;
 * the object is destroyed, which takes it out of the spawner's squad as the Vanish action does */
/* a vehicle AI's composite: its AI joins the squad (the squad's members) when the
 * object comes alive, and MSGID_IDied takes it out and sends its StartByEncounter spawner Alive -> Dead; the
 * wreck itself stays (the DestructableComponent's ragdoll, fade and CommitSuicide remove it later) */
static int sco_ent(const EaglScript *s, int obj) {
    EL_EACH(s, EL_SBE, i) if (s->e[i].type == E_SBE && s->e[i].obj == obj) return i;
    return -1;
}
/* a composite's CommitSuicide (the DestructableComponent's): telegram 0x50 to its creator */
static void comp_suicide(EaglScript *s, int obj, const char *why) {
    int ei = s->obj_ent ? s->obj_ent[obj] : -1;
    Ent *e = ei >= 0 ? &s->e[ei] : NULL;
    if (e && e->type == E_SPAWN) {
        spawn_rearm(s, e, why);
        return;
    }
    if (eagl_objects_alive(s->w, obj)) { /* (no spawner: the object and its components are deleted) */
        eagl_objects_set_alive(s->w, obj, 0);
        gdc_detach(s, obj);
        script_log(s, "%s destroyed (%s)", eagl_objects_name(s->w, obj), why);
    }
}
void eagl_script_composite_suicide(EaglScript *s, int obj) {
    if (s) comp_suicide(s, obj, "CommitSuicide");
}
/* from a placed object (the DestructableComponent's BroadcastOnDeath) */
void eagl_script_user_message(EaglScript *s, int obj, uint32_t crc) {
    if (!s || !crc) return;
    int ei = s->obj_ent && obj >= 0 ? s->obj_ent[obj] : -1;
    script_log(s, "%s broadcasts user message #%08x", obj >= 0 ? eagl_objects_name(s->w, obj) : "?", (unsigned)crc);
    broadcast(s, M_USER, crc, ei, 0);
}
void eagl_script_sco_join(EaglScript *s, int obj) {
    int i = s ? sco_ent(s, obj) : -1;
    if (i < 0) return;
    int q = find_squad(s, s->e[i].squad_crc);
    if (q < 0) return;
    Ent *sq = &s->e[q];
    for (int k = 0; sq->ai && k < sq->nalive; k++)
        if (sq->alive[k] == i) return;
    squad_ai(sq);
    push_int(&sq->alive, &sq->nalive, &sq->capalive, i);
    sq->has_members = 1;
    script_log(s, "%s: its vehicle AI joins squad %s (%d members)", s->e[i].o->name, sq->o->name, sq->nalive);
}
void eagl_script_sco_died(EaglScript *s, int obj) {
    int i = s ? sco_ent(s, obj) : -1;
    if (i < 0) return;
    Ent *e = &s->e[i];
    int q = find_squad(s, e->squad_crc);
    if (q >= 0 && s->e[q].ai) {
        Ent *sq = &s->e[q];
        for (int k = 0; k < sq->nalive; k++)
            if (sq->alive[k] == i) {
                memmove(sq->alive + k, sq->alive + k + 1, (--sq->nalive - k) * sizeof(int));
                break;
            }
    }
    int k = 0;
    for (int j = 0; j < s->nsco; j++)
        if (s->sco[j] != i) {
            s->sco[k] = s->sco[j];
            s->sco_left[k++] = s->sco_left[j];
        }
    s->nsco = k;
    if (e->bstate == 1) e->bstate = 2;
    script_log(s, "%s: MSGID_IDied: its spawner Alive -> Dead (the wreck stays)", e->o->name);
}
void eagl_script_npc_destroyed(EaglScript *s, const void *npc) {
    if (!s) return;
    int i = sbe_of(s, npc);
    if (i < 0 || !s->e[i].npc) return;
    Ent *e = &s->e[i];
    script_log(s, "%s: MSGID_IDied: its spawner Alive -> Dead, the object destroyed", e->o->name);
    sched_npc_died(s, npc);          /* the schedulers' MSGID_IDied */
    for (int k = 0; k < s->n; k++) { /* its proximity entity and the slots' handles go with it */
        Ent *t = &s->e[k];
        int in = eagl_ptrset_find(&t->nin, npc);
        if (in >= 0) eagl_ptrset_remove_at(&t->nin, in);
        if (t->type == E_TRIG && t->tkind == TR_VAPOR)
            for (int j = 0; j < 15; j++)
                if (t->vp_slot[j] == npc) t->vp_slot[j] = NULL;
    }
    sbe_remove(s, e, i, "IDied");
    e->bstate = 2;
}
/* the soldiers' proximity for the trap classes: the zones (root 0x15e / 0x15f), the ContextSensitiveObjectTriggers,
 * DirectDamageTrigger,
 * VaporizeNPCTrigger, BasicTrigger and AttachObjectTrigger
 * . A soldier's entity keeps its inside set while knocked back (AI mode 5), but
 * no telegram goes out then */
static void npc_tele(EaglScript *s, int i, const void *npc, int in) {
    Ent *e = &s->e[i];
    switch (e->type) {
        case E_CSO: io_tele(s, e, i, npc, in ? T_ENTER : T_EXIT); return;
        case E_CSOT: csot_npc(s, e, i, in); return;
        case E_BASIC: bt_npc(s, e, i, actor_name(npc), in); return;
        case E_TRIG:
            if (e->tkind == TR_DDT) {
                if (!e->active) return;
                script_log(s, "%s %s %s", actor_name(npc), in ? "enters" : "leaves", e->o->name);
                if (in)
                    ddt_enter(s, e, i, npc);
                else
                    send_group(s, &e->n_exit, i);
            } else if (e->tkind == TR_VAPOR)
                vapor_npc(s, e, npc, in);
            else if (e->tkind == TR_AOT && in)
                aot_npc(s, e, npc);
            return;
    }
}
void eagl_script_npc_proximity(EaglScript *s, const void *const *npc, const float *pos, const uint8_t *knock, int n) {
    if (!s) return;
    EL_EACH(s, EL_NPCV, i) {
        Ent *e = &s->e[i];
        if (!e->has_vol) continue;
        /* (GERA: nothing it could send; 17 in the campaign have lists) */
        if (e->type == E_BASIC && !bt_has_npc(e)) continue;
        if (!(e->type == E_CSO || e->type == E_CSOT || e->type == E_BASIC ||
              (e->type == E_TRIG && (e->tkind == TR_DDT || e->tkind == TR_VAPOR || e->tkind == TR_AOT))))
            continue;
        for (int k = 0; k < e->nin.n;) { /* out (a destroyed one went with its entity) */
            int j = 0;
            while (j < n && npc[j] != e->nin.v[k]) j++;
            if (j == n) {
                eagl_ptrset_remove_at(&e->nin, k);
                continue;
            }
            if (in_volume(e, pos + 3 * j)) {
                k++;
                continue;
            }
            const void *o = e->nin.v[k];
            eagl_ptrset_remove_at(&e->nin, k);
            if (!knock[j]) npc_tele(s, i, o, 0);
        }
        for (int j = 0; j < n; j++) { /* in */
            if (eagl_ptrset_find(&e->nin, npc[j]) >= 0 || !in_volume(e, pos + 3 * j)) continue;
            if (!eagl_ptrset_add(&e->nin, npc[j])) continue;
            if (!knock[j]) npc_tele(s, i, npc[j], 1);
        }
    }
}
/* the placed objects' entities (eagl_objects_npc_entities: composite bones with CanMove, objects with a mover,
 * a ragdolled composite's type-2 bones; upd 0 = not updated this step, its inside set kept), the same diff as above.
 * Each joint is its own entity, so a vehicle sends one enter per bone. */
static void okey_name(const EaglScript *s, uint32_t key, char *b, size_t n) {
    if (key >> 29 == 7) {
        snprintf(b, n, "baked static %u", key & 0x1fffffffu);
        return;
    }
    if (key >> 30 == 3) {
        snprintf(b, n, "baked composite bone %u", key & 0x3fffffffu);
        return;
    }
    if (key >> 28 >= EAGL_ENT_SHELL >> 28 && key >> 28 <= EAGL_ENT_PGUN >> 28) {
        static const char *const kind[4] = { "shell", "dump object", "thrown object", "player gun" };
        snprintf(b, n, "%s %u", kind[(key >> 28) - (EAGL_ENT_SHELL >> 28)], key & EAGL_ENT_ID);
        return;
    }
    const char *nm = eagl_objects_name(s->w, (int)(key >> 10) - 1);
    if ((key & 1023) == 1023)
        snprintf(b, n, "%s", nm ? nm : "an object");
    else
        snprintf(b, n, "%s joint %u", nm ? nm : "a composite", key & 1023);
}
/* a bone proxy (the telegram's +8 is 0) or a static object (+8 = its script +0x100) */
static int okey_bone(uint32_t key) {
    return key >> 29 == 6 || (key >> 30 != 3 && (key & 1023) != 1023);
}
/* the object entity's 0x15e / 0x15f (type 0) or 0x247 / 0x248 (type 2) by class:
 *  - BasicTrigger: bt_npc (no sender test); no type-2 rows;
 *  - ParticleArea (a +8 listener: message, +0x14 the owner): SpawnOnNPCEnter -> at the
 *    owner's, no character test; its 0x247 row is the same handler (a wreck's falling bone splashes);
 *  - DirectDamageTrigger ActiveState: with TriggerType 1 returns on a null sender (a bone); otherwise neither
 *    the character test nor the player test holds for an object: no damage, then OnNPCEnter;
 *    OnNPCExit, no sender test; no type-2 rows. */
static void obj_tele(EaglScript *s, Ent *e, int i, uint32_t key, const float p[3], int in, int type2) {
    char b[48];
    if (type2 && e->type != E_PAREA) return;
    okey_name(s, key, b, sizeof(b));
    if (e->type == E_BASIC) {
        bt_npc(s, e, i, b, in);
        return;
    }
    if (e->type == E_PAREA) {
        if (in && e->pa_npc) parea_spawn(s, e, p, b);
        return;
    }
    if (e->type == E_TRIG && e->tkind == TR_DDT) {
        if (!e->active) return;
        if (in && e->dd_tt == 1 && okey_bone(key)) return;
        if (!(in ? e->n_enter.n : e->n_exit.n)) return;
        script_log(s, "%s %s %s (NPC %s, no damage)", b, in ? "enters" : "leaves", e->o->name, in ? "enter" : "exit");
        send_group(s, in ? &e->n_enter : &e->n_exit, i);
    }
}
void eagl_script_obj_proximity(EaglScript *s, const uint32_t *key, const float *pos, const uint8_t *upd, int n) {
    if (!s) return;
    EL_EACH(s, EL_OBJV, i) {
        Ent *e = &s->e[i];
        if (!e->has_vol) continue;
        if (!((e->type == E_BASIC && bt_has_npc(e)) || (e->type == E_PAREA && e->pa_npc) ||
              /* (nothing else it could do) */
              (e->type == E_TRIG && e->tkind == TR_DDT && (e->n_enter.n || e->n_exit.n))))
            continue;
        for (int k = 0; k < e->oin.n;) { /* out (a removed or re-made one: nothing sent) */
            int j = 0;
            while (j < n && key[j] != e->oin.v[k]) j++;
            if (j == n || (upd[j] & 2)) {
                eagl_keyset_remove_at(&e->oin, k);
                continue;
            }
            if (!(upd[j] & 1) || in_volume(e, pos + 3 * j)) {
                k++;
                continue;
            }
            eagl_keyset_remove_at(&e->oin, k);
            obj_tele(s, e, i, key[j], pos + 3 * j, 0, upd[j] & EAGL_ENT_TYPE2);
        }
        for (int j = 0; j < n; j++) { /* in */
            if (!(upd[j] & 1)) continue;
            if (eagl_keyset_find(&e->oin, key[j]) >= 0 || !in_volume(e, pos + 3 * j)) continue;
            if (!eagl_keyset_add(&e->oin, key[j])) continue;
            obj_tele(s, e, i, key[j], pos + 3 * j, 1, upd[j] & EAGL_ENT_TYPE2);
        }
    }
}
int eagl_script_npc_in_gag(const EaglScript *s, const void *npc) {
    if (!s) return 0;
    int i = sbe_of(s, npc);
    return i >= 0 && s->e[i].gdir >= 0 && s->dir[s->e[i].gdir].has_gag;
}

/* GERA: the NPCs' proximity for the ParticleAreas (0x15e ->: SpawnOnNPCEnter): an NPC entering the volume, dead
 * or alive until destroyed; while knocked back (AI mode 5) the inside set changes but nothing is sent */
void eagl_script_npc_positions(EaglScript *s, const void *const *npc, const float *pos, const uint8_t *knock, int n) {
    if (!s) return;
    EL_EACH(s, EL_PAREA, i) {
        Ent *e = &s->e[i];
        if (e->type != E_PAREA || !e->has_vol) continue;
        for (int k = 0; k < e->pa_in.n;) { /* gone, or out */
            int j = 0;
            while (j < n && npc[j] != e->pa_in.v[k]) j++;
            if (j == n || !in_volume(e, pos + 3 * j)) {
                eagl_ptrset_remove_at(&e->pa_in, k);
                continue;
            }
            k++;
        }
        for (int j = 0; j < n; j++) {
            if (eagl_ptrset_find(&e->pa_in, npc[j]) >= 0 || !in_volume(e, pos + 3 * j)) continue;
            if (!eagl_ptrset_add(&e->pa_in, npc[j])) continue;
            if (e->pa_npc && !knock[j]) parea_spawn(s, e, pos + 3 * j, ((const BpdObject *)npc[j])->name);
        }
    }
}
/* the ParticleAreas' bullet phantoms (RespondToBulletImpacts, layer 51; not gated by the enable flag): the
 * nearest entry of the segment a-b, as a fraction; the area's index or -1 */
int eagl_script_parea_ray(const EaglScript *s, const float a[3], const float b[3], float *frac) {
    int best = -1;
    float bf = 2.0f;
    if (!s) return -1;
    EL_EACH(s, EL_PAREA, i) {
        const Ent *e = &s->e[i];
        if (e->type != E_PAREA || !e->pa_bullets || !e->has_vol) continue;
        const float *R = e->o->rot, *c = e->o->pos;
        float pa[3], pd[3];
        if (e->vol.type == 2) { /* the box in its frame: slabs */
            /* only a segment that starts outside the box meets it (hkBoxShape's castRay: no hit unless the
             * start is at or past a face on some axis). GERA met it at fraction 0 from inside too: a bullet passed
             * 0.02 into deep water then hit the box again every step, crawling through it and starting the area's
             * BulletImpactSound each time (1_90: ~115 a second, the mixer saturated) */
            float t0 = 0.0f, t1 = 1.0f;
            int ok = 1, out = 0;
            for (int k = 0; k < 3 && ok; k++) {
                pa[k] = R[3 * k] * (a[0] - c[0]) + R[3 * k + 1] * (a[1] - c[1]) + R[3 * k + 2] * (a[2] - c[2]);
                float pb = R[3 * k] * (b[0] - c[0]) + R[3 * k + 1] * (b[1] - c[1]) + R[3 * k + 2] * (b[2] - c[2]);
                pd[k] = pb - pa[k];
                float h = fabsf(e->vol.box[k]);
                if (pa[k] >= h || pa[k] <= -h) out = 1;
                if (fabsf(pd[k]) < 1e-12f) {
                    if (pa[k] < -h || pa[k] > h) ok = 0;
                    continue;
                }
                float u = (-h - pa[k]) / pd[k], v = (h - pa[k]) / pd[k];
                if (u > v) {
                    float w = u;
                    u = v;
                    v = w;
                }
                if (u > t0) t0 = u;
                if (v < t1) t1 = v;
                if (t0 > t1) ok = 0;
            }
            if (ok && out && t0 < bf) {
                bf = t0;
                best = i;
            }
            /* a sphere / an upright cylinder (GERA: unused by the data) */
        } else if (e->vol.type == 0 || e->vol.type == 1) {
            float d[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] }, m[3] = { a[0] - c[0], a[1] - c[1], a[2] - c[2] };
            int nk = e->vol.type == 0 ? 3 : 2;
            float A = 0, B = 0, C = -e->vol.radius * e->vol.radius;
            for (int k = 0; k < nk; k++) {
                A += d[k] * d[k];
                B += 2 * m[k] * d[k];
                C += m[k] * m[k];
            }
            float t = C <= 0 ? 0.0f : -1.0f;
            if (t < 0 && A > 0) {
                float D = B * B - 4 * A * C;
                if (D >= 0) t = (-B - sqrtf(D)) / (2 * A);
            }
            if (t >= 0 && t <= 1) {
                float z = m[2] + t * d[2];
                if (e->vol.type == 0 || (z <= e->vol.cyl_top && e->vol.cyl_bot <= z))
                    if (t < bf) {
                        bf = t;
                        best = i;
                    }
            }
        }
    }
    if (best >= 0 && frac) *frac = bf;
    return best;
}
/* the area's BulletImpactSound and BulletImpactParticles (an ImpactParticleSystemTuning, created by
 * the host at pos with the normal (0, 0, 1)) */
void eagl_script_parea_bullet(EaglScript *s, int k, const float pos[3], uint32_t *sound, uint32_t *fx) {
    *sound = *fx = 0;
    if (!s || k < 0 || k >= s->n || s->e[k].type != E_PAREA) return;
    *sound = s->e[k].pa_bsnd;
    *fx = s->e[k].pa_bfx;
    script_log(s, "%s: bullet impact at (%.2f %.2f %.2f)", s->e[k].o->name, pos[0], pos[1], pos[2]);
}
void eagl_script_set_camera(EaglScript *s, const float pos[3]) {
    if (s && pos) {
        memcpy(s->cam, pos, 12);
        s->has_cam = 1;
    }
}

/* the level's teardown: the script module's sort context; every static of the level's as at the process start
 * (eagl_reset.h) */
#define EAGL_SCRIPT_LEVEL_FREE_INIT(X) X(g_sort_s)
#define EAGL_SCRIPT_LEVEL_FREE_ZERO(X)
LEVEL_STATE(EAGL_SCRIPT_LEVEL_FREE_INIT, EAGL_SCRIPT_LEVEL_FREE_ZERO)
void eagl_script_level_free(void) {
    level_state_reset();
}
