/* Level scripting: the engine's message system and the trigger / spawner objects that drive a level, as the
 * Xbox executable runs them. Original GERA code.
 *
 * Messages (bus, synchronous broadcast to every listener):
 *  - user messages: CRC-32 of a designer string (.bpd t2 fields, or t6 lists of CRCs, sent);
 *  - group messages: an MSGID enum index (.bpd t6 lists, sent), received only by objects
 *    sharing a Group with the sender;
 *  - telegrams to one object: proximity enter / exit (0x160 / 0x161), streaming "chunk ready".
 * Objects: BasicTrigger, ArenaTrigger, AirlockTrigger, the streaming manager's resident set, and one
 * spawner per placed object with a TriggerClass (StartOnInitialize / StartByIdObject / StartOnUserMessage), which
 * decides when the object exists. Doors and animation components receive their user messages
 * through eagl_objects_message. Encounters: EncounterTrigger, Encounter, squads, the
 * StartByEncounter spawners (NPCs: logged until characters render) and the Encounter's GEARS rules (eagl_gear.h). */
#pragma once
#include <stdint.h>
#include "core/eagl_bpd.h"
#include "world/eagl_obj.h"
#include "char/eagl_thrown.h"
#include "char/eagl_prompt.h"
#include "char/eagl_projwpn.h"

typedef struct EaglScript EaglScript;
typedef void (*EaglLogFn)(const char *line);

/* level files the script reads: the GEARS rule scripts (.grs) of level.viv, and the LEVELSPECIFICDATA tuning */
typedef struct {
    const char *name;
    const uint8_t *data;
    uint32_t size;
} EaglScriptFile;
struct EaglParts;
typedef struct {
    int npc_max; /* levelfile.lfc maxSoldiersInExistanceAtOnce */
    /* kept by the caller for the level's lifetime */
    const EaglScriptFile *files;
    int nfiles;
    /* the particle systems the triggers create (eagl_part.h; NULL: logged only): the
     * script draws their seeds from its generator and steps them (eagl_parts_update)
     * at the end of each step */
    struct EaglParts *parts;
} EaglScriptLevel;

/* Compartment streaming (eagl_stream.h): the level's airarenaID.log text and compartment count (the default after
 * eagl_script_init: airlock mode); the stream, for the host's reads and builds (eagl_stream_set_host) */
struct EaglStream;
void eagl_script_stream_config(EaglScript *s, const char *info, int nchunks);
struct EaglStream *eagl_script_stream(EaglScript *s);
/* the level load's streaming: a new level's chunks (the LEVELSPECIFICDATA
 * Compartment list over 0, 0, 0, 0) requested and loaded before play; eagl_script_start = all four 0 (host tests) */
void eagl_script_start_cpts(EaglScript *s, const int32_t ids[4]);
void eagl_script_start(EaglScript *s);
/* (tests) fires the streaming trigger of a compartment as the player's entering it does: an ArenaTrigger with chunk
 * among its chunks, or (airlock) the chunk's AirlockTrigger; returns its name, NULL if none */
const char *eagl_script_stream_fire(EaglScript *s, int32_t chunk, int airlock);
/* GERA (the debug menu's Jump to Checkpoint; eagl_ckjump.h): the level's
 * ArenaTriggers / AirlockTriggers (their chunks: an AirlockTrigger's in all three; the volume's centre; whether it
 * holds p), in .bpd order; one fired as the player's entering it fires it (inside: p is in its volume); the level's
 * SavePoints by SavePointID; one taken as if entered (the checkpoint hook) */
typedef struct {
    int ent, airlock;
    int32_t chunk[3];
    float centre[3];
    int holds;
    const char *name;
} EaglStreamTrig;
int eagl_script_stream_trigs(const EaglScript *s, const float p[3], EaglStreamTrig *t, int max);
void eagl_script_stream_fire_ent(EaglScript *s, int ent, int inside);
int eagl_script_savepoints(const EaglScript *s, int *ids, const char **names, int max);
void eagl_script_savepoint_take(EaglScript *s, int id);
/* Builds the level's script objects and runs the level start (StartOnInitialize objects are created, the
 * others are removed from the world until their spawner creates them; encounters list their squads and the
 * StartByEncounter spawners join theirs). log may be NULL. */
EaglScript *eagl_script_init(const Bpd *bpd, EaglObjWorld *objw, const EaglScriptLevel *lv, EaglLogFn log);
/* One game step, before eagl_objects_update: delayed creations, streaming completions, trigger and GEARS timers,
 * the use button (use = pressed this step: telegram 0x162 to every trigger the player is in), the proximity of
 * every trigger volume to the player's feet (NULL: no player), the encounters' rules, then
 * the squads' spawns. dt: seconds; frame: for the log. */
void eagl_script_step(EaglScript *s, const float *player, int use, float dt, int frame);
/* the sounds attached to placed objects follow them (SndLib's frame -> the tracker on the instance's
 * +0x40 object: its, the matrix translation): once per frame after the objects moved, before snd_update */
void eagl_script_sound_owners(EaglScript *s);
/* the active camera's position (ParticleArea's OrientEmitter systems face it) */
void eagl_script_set_camera(EaglScript *s, const float pos[3]);
/* ParticleArea. GERA feeds the NPCs' positions for its NPC proximity (0x15e -> SpawnOnNPCEnter):
 * npc[i] their .bpd instances, pos 3 floats each; the bullets' casts test the areas' phantoms (RespondToBulletImpacts,
 * layer 51: eagl_script_parea_ray gives the nearest entry fraction of a-b and the area, or -1) and an impact gets the
 * area's BulletImpactSound (an alias) and BulletImpactParticles (an ImpactParticleSystemTuning name CRC) for the host
 * to play */
void eagl_script_npc_positions(EaglScript *s, const void *const *npc, const float *pos, const uint8_t *knock, int n);
int eagl_script_parea_ray(const EaglScript *s, const float a[3], const float b[3], float *frac);
void eagl_script_parea_bullet(EaglScript *s, int area, const float pos[3], uint32_t *sound, uint32_t *fx);
/* 1 while a trigger offers the player a use (its prompt: the player's +0x4c8, which the original tests before a pickup)
 * */
int eagl_script_use_offered(const EaglScript *s);
/* the offered prompt's use animation (the offer record's +4, the CSO's eUseAnim), -1 with none */
int eagl_script_use_anim(const EaglScript *s);
/* the prompt record the player holds (kept by a withdrawal and the use, which only clear +0x4c8 / +0x4c0) */
const EaglPrompt *eagl_script_prompt(const EaglScript *s);
/* +0x4c8 = 1: the record held again (a ladder left at its start end, still in the trigger) */
void eagl_script_prompt_rearm(EaglScript *s);
/* The audio the level script drives (snd.h); NULL members (or no call) = logged only. */
typedef struct {
    uint32_t (*play)(uint32_t alias, const float *pos); /* 0 = nothing played */
    void (*stop)(uint32_t handle);
    int (*playing)(uint32_t handle);
    void (*bank)(int id);           /* AsyncBankLoadTrigger */
    void (*music_event)(int index); /* PathFinderTrigger */
    void (*music_intensity)(int v);
    void (*music_latency)(int ms);
    void (*music_fade)(float frac, int ms);
    void (*amb_track)(uint32_t alias); /* AmbienceTrigger */
    void (*amb_volume)(float v);
    void (*amb_pos)(const float *pos);
    void (*mix)(uint32_t mix, int slot); /* SoundBussTrigger: a mix state (CRC) in a slot */
    /* a script sound event (the gags' PlaySound, ActivationSound, ParticleTrigger's and SoundDefTrigger's
     * sounds): at pos, following owner (an NPC's .bpd instance, or NULL), its subtitle shown when it starts (
     * flag 1); NULL: play */
    uint32_t (*play_ev)(uint32_t alias, const float *pos, const void *owner);
    /* the objects' animation sounds (no callback: no subtitle): attached to owner, whose position
     * the tracker follows each frame; owner_gone: the object destroyed (016db2d0: stop) */
    uint32_t (*play_owned)(uint32_t alias, const float *pos, const void *owner);
    void (*owner_pos)(const void *owner, const float pos[3]);
    void (*owner_gone)(const void *owner);
} EaglAudio;
void eagl_script_set_audio(EaglScript *s, const EaglAudio *a);
/* the game's random generator (also drawn by the sound layer, as in the engine); ctx = the script */
uint32_t eagl_script_rand(void *ctx);
/* the current waypoint while waypoints are drawn: its position and Type; 0 none */
int eagl_script_waypoint(const EaglScript *s, float pos[3], int *type);
int eagl_script_objective(const EaglScript *s, int n, uint32_t *text, int *shown, int *done);
/* a user message from outside the level's objects (the HUD's dismissed message: its action's CRC) */
void eagl_script_post_user(EaglScript *s, uint32_t msg);
/* another listener for every user message on the bus (the DynamicLights' Activate / Deactivate) */
void eagl_script_set_user_hook(EaglScript *s, void (*fn)(void *ctx, uint32_t msg), void *ctx);
/* SkyboxTrigger: the player's enter (0x160) hands its SkyboxIndex to the skybox */
void eagl_script_set_skybox_hook(EaglScript *s, void (*fn)(void *ctx, int index), void *ctx);
/* Run-time fog. The engine keeps one CFog record per viewport (+ n x 0x60: colour bytes R G B A at +0x40,
 * start +0x48, end +0x50), filled from the level's LEVELSPECIFICDATA at load and at a restart and
 * re-applied by the render pass every frame (device fog colour / start / end, CFog::FogColor). FogParams
 * reads and writes viewport 0's record and may set camera 0's far clip (+0xc4, the
 * projection rebuilt through +0x194). The host owns the record; without one the script keeps its own (all zero). */
typedef struct {
    uint8_t rgba[4];
    float start, end;
} EaglFog;
typedef struct {
    void *ctx;
    void (*get)(void *ctx, EaglFog *f);       /* the record now */
    void (*set)(void *ctx, const EaglFog *f); /* the record changed (colour, then start, then end) */
    void (*far_clip)(void *ctx, float clip);  /* camera 0's far clip (ChangeClipDistance) */
} EaglFogHost;
void eagl_script_set_fog_host(EaglScript *s, const EaglFogHost *h);
/* the camera side of an AnimatedCameraMech in StateMove. attach: camera part
 * (the camera on object obj; its FOV and near plane kept; NoCameraSheer: the shear kept and 0; the .fvd
 * track started when there is one; UseMovieCamera: FOV = fov (MovieFOV), near = clip). lock: the
 * camera target's (0x80000000 then 0x800000). detach: (the FOV and near back, the shear
 * back, the camera on its previous target). */
typedef struct {
    void *ctx;
    void (*attach)(void *ctx, int obj, int movie, float fov, float clip, int nosheer, const uint8_t *fvd,
                   uint32_t fvd_n);
    void (*detach)(void *ctx, int nosheer);
    void (*lock)(void *ctx, int on);
} EaglCamHost;
void eagl_script_set_cam_host(EaglScript *s, const EaglCamHost *h);
/* eBinding_AnimatedMech's child: create makes it at the
 * instance's placement with its AnimGraph playing and returns a handle (-1: none); destroy removes it */
typedef struct {
    void *ctx;
    int (*create)(void *ctx, const char *name, const char *crp, const float pos[3], const float rot[9],
                  const char *graph);
    void (*destroy)(void *ctx, int h);
} EaglAnimObjHost;
void eagl_script_set_animobj_host(EaglScript *s, const EaglAnimObjHost *h);
/* ProjectileGenerator_MachineGun's weapon: weapon gives the tuning of a
 * weapon .crp (MuzzleSpeed, BulletType, ProjectileBullet, the crp's ObjectType; 0: none); flash makes the
 * muzzle flash system key at M (M (rows)); shot fires the projectile
 * ((BulletType, ProjectileBullet, pos, dir, MuzzleSpeed or 5.0, layer, 512.0, no owner, 0, -1), then). No host: the
 * generators log their shots only. */
typedef struct {
    void *ctx;
    int (*weapon)(void *ctx, const char *crp, EaglWpnTuning *out);
    void (*flash)(void *ctx, uint32_t key, const float M[16]);
    void (*shot)(void *ctx, const EaglWpnTuning *w, const float pos[3], const float dir[3], uint32_t layer,
                 int allow_decal);
} EaglPgenHost;
void eagl_script_set_pgen_host(EaglScript *s, const EaglPgenHost *h);
/* (host tests) a sender-less group message */
void eagl_script_group_message(EaglScript *s, uint32_t id, uint32_t group);
/* The living soldiers (StartByEncounter spawners whose NPC exists): their .bpd NPC instances, in spawner order.
 * Returns the count (at most max). Characters are drawn from these until NPC AI exists. */
int eagl_script_npcs(const EaglScript *s, const BpdObject **out, int max);
/* Encounter start (the first time): enc = the encounter's index, its Team and StartAwareOfPlayer */
typedef void (*EaglEncHook)(void *ctx, int enc, int team, int aware);
void eagl_script_set_enc_hook(EaglScript *s, EaglEncHook fn, void *ctx);
/* (GERA) the checkpoint restore made a spawner's child again (alive at the save, not there after the restart) */
typedef void (*EaglCkChildHook)(void *ctx, int obj);
void eagl_script_set_ck_child_hook(EaglScript *s, EaglCkChildHook fn, void *ctx);
/* a squad member's AI health and maximum for CConditionTestSquadHealth: a soldier by its
 * NPC instance (AI +0xd60 / +0xd64), else a composite's vehicle AI by its object (AIVehicle +0xe74 / +0xe78, kept by
 * the DestructableComponent's). 0: no AI (the member adds nothing). */
typedef int (*EaglHealthHook)(void *ctx, const void *npc, int obj, float *hp, float *hp_max);
/* a squad member counted alive by CConditionTestNumInSquad: a soldier by its NPC instance (AI
 * health above 0, not held by the player as a meat shield), else the composite's vehicle AI (+0xe74 above 0). NULL:
 * the health hook's health above 0 */
typedef int (*EaglLivingHook)(void *ctx, const void *npc, int obj);
void eagl_script_set_health_hook(EaglScript *s, EaglHealthHook fn, EaglLivingHook live, void *ctx);
/* a living soldier's encounter (its spawner's Squad -> the squad's encounter): index and Team; -1 none */
int eagl_script_npc_encounter(const EaglScript *s, const void *npc, int *team);
void eagl_script_set_encounter_team(EaglScript *s, int enc, int team); /* the encounter's +0x5dc */
/* CallOutPlayerLocation: the first PlayerLocationTrigger the player is in with a line (its entry index, -1
 * none), and its OneShotAudio spend (ctx: the EaglScript) */
int eagl_script_plt_callout(void *ctx, uint32_t *alias);
void eagl_script_plt_spent(void *ctx, int plt);
/* an encounter's investigate point (a random letter of its ThreatPoints names the CommandPoint
 * <EncounterName>_CP_<letter>; draws the game's generator when ThreatPoints is not empty); 0 none */
int eagl_script_enc_threat_point(EaglScript *s, int enc, float out[3]);
/* (CIdlePatrolBehavior's leg): the CommandPoint "<EncounterName>_CP_<letter>" of an encounter; 0 none */
int eagl_script_enc_cmd_point(EaglScript *s, int enc, int letter, float out[3]);
/* a living soldier's squad AI (its spawner's Squad; eagl_squad.h), NULL none */
struct EaglSquadAI;
struct EaglSquadAI *eagl_script_npc_squad(const EaglScript *s, const void *npc);
int eagl_script_squad_encounter(const EaglScript *s, uint32_t squad_crc, int *team); /* -1 none */
void eagl_script_sco_join(EaglScript *s, int obj);          /* a vehicle AI's composite into its spawner's squad */
void eagl_script_sco_died(EaglScript *s, int obj);          /* its MSGID_IDied: out of the squad, the spawner Dead */
void eagl_script_composite_suicide(EaglScript *s, int obj); /* CommitSuicide: 0x50 to its creator */
/* a message on one composite's own component bus (its DestructableComponent's OnEnterDamageState / OnDie): that
 * object's ParticleComponents */
void eagl_script_obj_component_message(EaglScript *s, int obj, uint32_t crc);
void eagl_script_user_message(EaglScript *s, int obj, uint32_t crc); /* from the object */
struct EaglSquadAI *eagl_script_squad_ai(const EaglScript *s, uint32_t squad_crc);
void eagl_script_describe_squads(const EaglScript *s, EaglLogFn log);
/* one line per spawner and the resident chunks */
void eagl_script_describe(const EaglScript *s, EaglLogFn log);
/* the pickups (eagl_char.c): BasicPowerup objects spawn through spawn(ctx, definition CRC, matrix, count level,
 * gravity, protected, owner entity) -> handle; the pickup code reports 0xc1 / 0x50 / PowerupAmmoTaken back */
typedef struct {
    int (*spawn)(void *ctx, uint32_t def, const float M[16], int level, int gravity, int prot, int owner);
    void (*remove)(void *ctx, int h);
    void *ctx;
    void (*clear)(void *ctx); /* ClearDumpObjectsTrigger: every unprotected dump object deleted */
} EaglPickupHost;
void eagl_script_set_pickups(EaglScript *s, const EaglPickupHost *h);
void eagl_script_pickup_msg(EaglScript *s, int owner, uint32_t msg);

/* NPC gags (the NPC's CGagState, which is itself the gag director, at
 * state +0x20). The characters' side (eagl_char.c) starts a gag on a living soldier (its EntranceGagScript /
 * IdleGagScript / AlertGagScript, or MSGID_StartScriptedGag from a GagTrigger of its Group) and reports what the
 * actions wait for; the script calls back for what the actions do to the character. npc = its .bpd NPC instance. */
enum {                       /* flag(): the director's character-side actions */
       EAGL_GAG_GRAVITY,     /* Action_SetGravity: the proxy's +0x281 = Gravity */
       EAGL_GAG_COLLISION,   /* Action_ChangeCollision: 0 restore, 1 layer 0x1d, 2 layer 0xff */
       EAGL_GAG_FORCE_AIM,   /* Action_SetCanForceAim: character */
       EAGL_GAG_HEAD_TRACK,  /* Action_SetHeadTrackPlayer: character +0xd1c */
       EAGL_GAG_HIDE_WEAPON, /* Action_HideWeapon: character */
       /* Action_SetInterruptibleFlag: 0 CGagAllInterruptionState,
        * 1 CGagHitReactionsOnlyState, else CGagNoInterruptionState */
       EAGL_GAG_INTERRUPT,
};
typedef struct {
    void *ctx;
    /* Action_PlayAnimation -> character: the character action cleared, then request
     * 0x1e (state 0x18) with the reference; wait: its token is 0x17c (eagl_script_npc_event at the end). 0: nothing
     * played (the gag moves on) */
    int (*anim)(void *ctx, const void *npc, const char *ref, int wait);
    /* ScriptedGagRunToPoint(Direct): FinalDestination = p, the path request; 1 a move (request 2,
     * token 0xef later), 0 none or already there (the gag moves on) */
    int (*run_to)(void *ctx, const void *npc, const float p[3], int direct);
    void (*vanish)(void *ctx, const void *npc); /* 0x19d ->: the object destroyed */
    void (*flag)(void *ctx, const void *npc, int what, int value);
    void (*gag_end)(void *ctx, const void *npc); /* the director's end: CIdleState */
    /* MSGID_StartScriptedGag to a soldier: its CGagState, which calls eagl_script_npc_gag */
    void (*start)(void *ctx, const void *npc, const char *gag);
    /* the soldier's position: an NPC director's PlaySound is attached to it */
    int (*pos)(void *ctx, const void *npc, float out[3]);
    /* MSGID_PlaySoundOnNPC to a soldier of the message's group: a scripted line */
    void (*line)(void *ctx, const void *npc, uint32_t alias);
    /* CPlaySoundFromSquadAction: the alias attached to the squad's first member */
    void (*sound)(void *ctx, const void *npc, uint32_t alias);
} EaglNpcGagHost;
/* the player's side of the gag actions and the level's player triggers */
typedef struct {
    void *ctx;
    /* SetPlayerAvatarVisible: ScriptedGag{Show,Hide}PlayerWeapon */
    void (*weapon_visible)(void *ctx, int visible);
    void (*tutorial)(void *ctx, int on);          /* SetTutorialFlag */
    void (*control_type)(void *ctx, int classic); /* SetPlayerControlType: profile +0x10 = 0 / 2 */
    void (*invert)(void *ctx, int inverted);      /* SetPlayerInvertFlag: profile options +0x3d */
    void (*camera_shake)(void *ctx, int type);    /* Action_CameraShake: ShakeType */
    /* WarpMovieArenaTrigger: the player to the NavPoint's transform (rows R[9], position p) */
    void (*warp)(void *ctx, const float R[9], const float p[3]);
    /* LadderTrigger / ZipLineTrigger telegram 0x1f7 to the player: its FirstPersonViewScript's root
     * starts the ladder / zip line from the prompt the player holds, not the telegram's record */
    void (*ladder)(void *ctx, const EaglPrompt *held);
    /* the world matrix of the player's character_root (rows, position in row 3; AttachObjectTrigger's AttachPoint);
     * 0 when there is no player. NULL: the feet with no rotation */
    int (*root)(void *ctx, float M[16]);
    /* Action_SetPlayerInvincibility: every player's +0x240 bit 6 (0x40) set or cleared
     * also the debug flag, read only by the debug toggle */
    void (*invincible)(void *ctx, int on);
    /* Action_ScreenFlash: the colour
     * (argb: Color_Red / Green / Blue as bytes, alpha 0x80) up over in_vb, then back over out_vb */
    void (*screen_flash)(void *ctx, uint32_t argb, float in_vb, float out_vb);
} EaglPlayerHost;
/* the movies and screen fades the level's triggers use: WarpMovieArenaTrigger and
 * SwitchLevelTrigger (PlayInGameMovieTrigger exists in the executable but no campaign level places one) */
typedef struct {
    void *ctx;
    /* the screen fade: out_vb > 0 fades to the colour over out_vb v-blanks and holds it; in_vb >
     * 0 starts at the colour and fades it away over in_vb v-blanks */
    void (*fade)(void *ctx, uint32_t argb, float out_vb, float in_vb);
    /* plays a movie to its end (blocking, the game's sound held). busy(bctx) is called once per movie loop:
     * 1 = work is still being done for the caller (no skip is taken), 0 = the skip buttons may stop the movie.
     * Returns 1 if the movie was found and played. */
    int (*play)(void *ctx, const char *name, int (*busy)(void *bctx), void *bctx);
    float outro_fade_secs; /* the level's outro_movie_fade_tomovie_time (game.cfg; 0.7 if absent) */
} EaglMovieHost;
void eagl_script_set_movies(EaglScript *s, const EaglMovieHost *h);
/* the level's end, 0 while it runs: 1 failure, 2 victory (Action_EndTheLevel), 3 SwitchLevelTrigger (after its fade);
 * take: cleared once read */
int eagl_script_level_end(EaglScript *s, int take);
/* the next level a SwitchLevelTrigger set (SwitchToMission / SwitchToLevel / SavePointID); 0 when none was set
 * (EndTheLevel leaves the game's next level as the level itself) */
int eagl_script_next_level(const EaglScript *s, int *mission, int *level, int *savepoint);
void eagl_script_set_npc_gags(EaglScript *s, const EaglNpcGagHost *h);
void eagl_script_set_player(EaglScript *s, const EaglPlayerHost *h);
/* the soldier enters CGagState and its director runs the gag from index 0. 0: no such gag / soldier */
int eagl_script_npc_gag(EaglScript *s, const void *npc, const char *gag);
/* the CGagState messages that move its gag on: 0x17c the animation done,
 * 0xef the move done, 0xc7, 0x19f, 0x1a8 */
void eagl_script_npc_event(EaglScript *s, const void *npc, int id);
/* the soldier left CGagState (an interruption, its death): the gag stops where it is */
void eagl_script_npc_gag_stop(EaglScript *s, const void *npc);
int eagl_script_npc_in_gag(const EaglScript *s, const void *npc);
/* the soldier destroyed: MSGID_IDied -> its spawner Dead, out of its squad */
void eagl_script_npc_destroyed(EaglScript *s, const void *npc);

/* ---- TweakableExplodingMech (gamescripts; root, ActiveState, InactiveState
 * handler tables): the destructible placed objects. Each lives with its
 * static object (eagl_obj.h "mechanics"): hit points from its HitPoints, damage by the telegram 0x2e from the
 * bullets that hit the object (its, which also switches the object's damage-state model) and from
 * explosions, the explosion (ObjSound, the blast, TurnOffNodeGroup, the
 * particle sequence Particle_k / Delay k), the destroyed state (messages, the object hidden, the
 * ChildTypeDestroyed object in its place), CommitForcedDeath / ExplodeMessage / CommitSuicide / SuicideMessage. */
typedef struct {                  /* the damage telegram 0x2e's record as an object's script reads it */
    int attacker;                 /* [0] the attacker (the host's owner id of its world object; -1 none) */
    float damage;                 /* [1] */
    int sector, type, zone, mode; /* [2] .. [5] */
    uint32_t wtype;               /* [9] the attacker's weapon type */
    float pos[3], n[3];           /* +0x30 / +0x40 the hit and its normal (explosions never write them: 0) */
    float veh;                    /* [0x14] the vehicle multiplier (UseVehicleDamageModifier) */
} EaglObjHit;
typedef struct {
    void *ctx;
    /* for the explosion record (the host collects the characters, the player and calls
     * eagl_script_explosion_objects for the placed objects); NULL: logged only */
    void (*explode)(void *ctx, const EaglExplosion *e);
    /* an ImpactParticleSystemTuning (CRC of its name) at pos facing n */
    void (*impact_fx)(void *ctx, uint32_t tuning, const float pos[3], const float n[3]);
} EaglMechHost;
void eagl_script_set_mech_host(EaglScript *s, const EaglMechHost *h);
/* the object's script (its, +0x100): a living mechanic; its definition's DestroyByMelee */
int eagl_script_obj_script(const EaglScript *s, int obj);
int eagl_script_obj_melee(const EaglScript *s, int obj);
/* a bullet's hit on the object (the script part: the record, 0x2e, the damage-state switch and its
 * BSEVENT_DAMAGE_STATE_CHANGED); returns 1 when the object has a script */
int eagl_script_obj_bullet(EaglScript *s, int obj, const EaglObjHit *h);
/* placed objects: every living mechanic whose collidable meets the blast's sphere goes through
 * eagl_explosion_hit and gets its record as 0x2e. Returns how many took damage. */
int eagl_script_explosion_objects(EaglScript *s, const EaglExplosion *e);
/* (tests, log) the mechanics: count, and one's object, hit points and state (0 active, 1 exploded, 2 destroyed, 3
 * inactive (a destroyed-state object), -1 not alive) */
int eagl_script_mechs(const EaglScript *s);
int eagl_script_spawn_now(EaglScript *s, int obj); /* (tests) the object's spawner creates it now (0x85); 1 done */
int eagl_script_mech_info(const EaglScript *s, int k, int *obj, float *hp, int *state);
/* the checkpoint (eagl_ckpt.h): SavePoint's entry to the host; the HUD's
 * objectives and every script object's 0x207 through the serializers in the state's
 * current mode; the compartments kept and requested again; the level restart (every
 * script object made again, the hosts, the streaming and the random generator kept) */
struct EaglCkpt_;
void eagl_script_set_ckpt_hook(EaglScript *s, void (*fn)(void *ctx, int id), void *ctx);
/* EyeEffectTrigger: the eye manager's recharge multiplier (+0x1c, read) */
void eagl_script_set_eye_hook(EaglScript *s, void (*fn)(void *ctx, float mult), void *ctx);
void eagl_script_ckpt_hud(EaglScript *s, struct EaglCkpt_ *c);
void eagl_script_ckpt_objects(EaglScript *s, struct EaglCkpt_ *c);
int eagl_script_ckpt_cpts(const EaglScript *s, int32_t ids[4], uint8_t done[4], char name[64]);
void eagl_script_start_saved(EaglScript *s, const int32_t ids[4], const uint8_t done[4], const char *sender);
void eagl_script_restart(EaglScript *s);
/* ---- the death traps. ContextSensitiveObject zones (InteractiveObject with its CDeathTrapAction), the encounters'
 * CInteractiveObjectScheduler
 * (encounter +0x578), the ContextSensitiveObjectTriggers' NPC side, DirectDamageTrigger's damage (telegram 0xd9) and
 * VaporizeNPCTrigger. The host's side: */
typedef struct {          /* the 0xd9 record {+0xd0, +0xd4, +0xd8, +0xec, +0xe0} */
    float damage;         /* [0] Damage (TriggerType 0: per tick, x 0.25) */
    uint8_t instagib;     /* [1] the ticks' PlayerInstaGib (the enter's: +0xd4, 0) */
    int type;             /* [2] DamageType: 0 health, 1 armour, 2 armour then health */
    int attacker;         /* [3] the player index whose use activated the trigger, -1 none */
    uint32_t death_sound; /* [4] PlayerDeathSound (0 with "none") */
    float src[3];         /* the trigger's position (the player's message [8..10]) */
    const char *trig;     /* (the log) */
} EaglDirectDamage;
typedef struct {
    void *ctx;
    /* a soldier's AI as the interactive objects see it: 1 with an AI, its team (AI, +0xb4c), its position
     * whether its Action_UseInteractiveObject is in its sets and available and whether that is its current behaviour */
    int (*npc)(void *ctx, const void *npc, int *team, float pos[3], int *uio_ok, int *uio_running);
    void (*npc_cancel)(void *ctx, const void *npc); /* AI */
    int (*on_net)(void *ctx, const float p[3]);     /* on the AI network */
    /* the collidable DirectDamageTrigger's ticks test: a segment a..b of radius r (an NPC's proxy sphere,
     * AI +0xed4; the player's phantom capsule); 0: none */
    int (*npc_shape)(void *ctx, const void *npc, float a[3], float b[3], float *r);
    int (*player_shape)(void *ctx, float a[3], float b[3], float *r);
    /* the telegram 0xd9 (an NPC's root; the FirstPersonViewScript's root) */
    void (*npc_direct)(void *ctx, const void *npc, const EaglDirectDamage *d);
    void (*player_direct)(void *ctx, const EaglDirectDamage *d);
    /* VaporizeNPCTrigger: ParticleFX at 17 joints, the body and gun hidden, then (IsDeathTrap)
     * the 0x2e telegram {10000, application 2, the Deathtrap weapon type, flags 1}, crediting the player when one used
     * the switch; KillPlayer's player gets the same telegram */
    void (*npc_vaporize)(void *ctx, const void *npc, uint32_t pfx, int deathtrap, int by_player);
    void (*player_vaporize)(void *ctx);
    /* the player's trap death presentation. mounted: (the player is a network replica,
     * always 0 offline: the ticks and TriggerType 1's enter leave the player alone); avatar: the player's +0x108, the
     * third-person avatar controller, made only in game modes 4 / 5 (multiplayer, co-op); death_camera:
     * */
    int (*player_mounted)(void *ctx);
    int (*player_avatar)(void *ctx);
    void (*player_death_camera)(void *ctx, int index);
    /* the AABB tick's third path: every other object overlapping the trigger's AABB phantom whose
     * are set gets the record, with no containment test. Only a composite's bone proxies answer
     * (itself only when its filter +0x120 is 0x31 (layer 49: vehicle-AI and turret
     * composites); = +0x13c, forwarding to the composite), and of its components only
     * DestructableComponent takes 0xd9 (unless invincible +0x55, +0x48 = max(+0x48, damage), applied by its
     * update with no attacker). objects_in_box fills up to max such composites (a layer-49 proxy's
     * body bounds overlapping mn..mx), in any order */
    int (*objects_in_box)(void *ctx, const float mn[3], const float mx[3], const void **out, int max);
    void (*object_direct)(void *ctx, const void *obj, const EaglDirectDamage *d);
} EaglTrapHost;
void eagl_script_set_trap_host(EaglScript *s, const EaglTrapHost *h);
/* every soldier until destroyed (0x15e / 0x15f to the zones, ContextSensitiveObjectTriggers,
 * DirectDamageTriggers and VaporizeNPCTriggers; none sent while knock[i], CKnockBackState) */
void eagl_script_npc_proximity(EaglScript *s, const void *const *npc, const float *pos, const uint8_t *knock, int n);
/* the placed objects' proximity entities (eagl_objects_npc_entities): 0x15e / 0x15f of type 0, 0x247 of type 2 */
void eagl_script_obj_proximity(EaglScript *s, const uint32_t *key, const float *pos, const uint8_t *upd, int n);
/* the soldier's Action_UseInteractiveObject: its encounter's
 * scheduler's weight for it (0 none), the claim (the trigger and its use spot +0x70; -1 none),
 * the use (0x162 from the soldier to the trigger), the trigger's use / exit animation fields ("PushButton",
 * "SurpriseFromBack", "") and its zone's line (CDeathTrapAction:
 * GF_DTRAPKILL; 0 without a zone) */
float eagl_script_uio_weight(const EaglScript *s, const void *npc);
int eagl_script_uio_claim(EaglScript *s, const void *npc, float spot[3]);
void eagl_script_uio_use(EaglScript *s, const void *npc, int trig);
const char *eagl_script_uio_anim(const EaglScript *s, int trig, int exit);
uint32_t eagl_script_uio_alias(const EaglScript *s, int trig);
void eagl_script_free(EaglScript *s);

/* the EM hack's switches (eagl_eye.c; prompt) */
int eagl_script_hack_find(EaglScript *s, const float L[16], float range, float fw, float fh,
                          int (*clear)(void *ctx, const float a[3], const float b[3]), void *ctx);
void eagl_script_hack_use(EaglScript *s, int trig);
/* the hack's reticle: the eye map's mechs (value [0]) in the map's order (its keys ascending):
 * their world objects and keys; a switch's map key; an entity's position */
int eagl_script_eye_mechs(const EaglScript *s, int *obj, uint32_t *key, int max);
uint32_t eagl_script_eye_key(const EaglScript *s, int trig);
int eagl_script_ent_pos(const EaglScript *s, int i, float p[3]);
void eagl_script_hack_prompt(EaglScript *s, int trig, int offer, int pickup_here);

int eagl_script_prompt_state(const EaglScript *s, int *hack, uint32_t *text);
void eagl_script_prompt_drop(EaglScript *s);
void eagl_script_level_free(void); /* the level's teardown: its state as at the start-up */
