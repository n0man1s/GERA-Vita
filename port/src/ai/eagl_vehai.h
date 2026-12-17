/* The mechanic AI, second layer: the vehicle AI of the helicopters and drones. The VehicleAIComponent on a
 * SkeletalCompositeObject, its AI (the NPC AI's base layer, a vehicle behaviour set, the AP
 * state), the CVehicleStateMachine (root / CAttackState / CRagdollState) and the four behaviours it uses
 * (Attack, CoverMove, LOSMove, StrafeAttack on the base), the A* over the
 * VehicleNode graphs of <level>_P_AStar.bpd, the VehicleAction (its
 * state machine) with its motion controller (the flight model) and the composite's orientation
 * integration. Original GERA code. */
#pragma once
#include <stdint.h>
#include "core/eagl_bpd.h"
#include "anim/eagl_anim.h"

struct EaglAgent;
struct EaglSquadAI;
struct EaglEncTable_;

typedef struct {
    void *ctx;
    void (*log)(const char *line);
    uint32_t (*rand)(void *ctx);                  /* the game's generator */
    int (*obj_of_inst)(void *ctx, uint32_t inst); /* the .bpd instance's placed object, -1 */
    int (*alive)(void *ctx, int obj);
    /* the composite's world matrix (rows: right, forward, up, translation) */
    void (*matrix)(void *ctx, int obj, float M[16]);
    void (*set_matrix)(void *ctx, int obj, const float M[16]);
    /* an animation entry ("path/file:Entry") on the composite (the animation component); 0 playing
     * (eagl_vai_anim_done when it ends), else missing (the engine then times out 0.15 v-blanks) */
    int (*play)(void *ctx, int obj, const char *ref);
    /* the squad (the instance's Squad CRC) and its encounter's table / team */
    struct EaglSquadAI *(*squad)(void *ctx, uint32_t crc);
    void *(*encounter)(void *ctx, uint32_t squad_crc, int *team); /* an EaglEncTable * */
    /* to the composite's components: AIFireAllWeaponsWithTarget (target) / AIFireAllWeapons (NULL), and
     * NotifyStartFiring */
    void (*fire_all)(void *ctx, int obj, const float *target, float lift); /* lift: aim_lift's metres (GERA) */
    void (*notify_start_firing)(void *ctx, int obj);
    /* MSGID_IDied / NPCDied broadcast of the vehicle AI's death */
    void (*died)(void *ctx, int obj, struct EaglAgent *a);
    /* the AI into its squad's members when the composite comes alive */
    void (*joined)(void *ctx, int obj);
    int (*joint)(void *ctx, int obj, const char *name); /* the composite's joint index, -1 */
    /* (GERA departure; optional) metres added to the fire-all aim point's height for this target,
     * for the ProjectileBullet hard points only (eagl_veh_fire_all; the original aims at the last known position: the
     * player's feet, below its bullet capsule; the rockets keep the feet, where they burst at the target's feet) */
    float (*aim_lift)(void *ctx, const struct EaglAgent *target);
} EaglVaiHost;

/* a new level: the vehicle node graphs (<level>_P_AStar.bpd header +0x70 / +0x78), and one vehicle per
 * SkeletalCompositeObject instance whose definition has a VehicleAIComponent (made when its object comes alive).
 * Call after eagl_squads_level. Returns the vehicles. */
int eagl_vai_load(const Bpd *bpd, const uint8_t *astar, uint32_t astar_size, const EaglVaiHost *host);
void eagl_vai_reset(void);
int eagl_vai_count(void);
/* the world update for the composites: (the orientation and position integrated from the motion's
 * deltas) and (the AI update, the component's update: the VehicleAction), dt in
 * v-blanks */
void eagl_vai_step(float vblanks);
int eagl_vai_has_object(int obj);
int eagl_vai_index(int obj);                            /* the vehicle of an object, -1 */
void eagl_vai_set_health(int obj, float hp);            /* the DestructableComponent's hit points */
int eagl_vai_health(int obj, float *hp, float *hp_max); /* AIVehicle; 0 without a vehicle AI */
struct EaglAgent *eagl_vai_agent(int v);
/* telegrams: 0x80 / 0x76 to the encounter's members (enc: an EaglEncTable *), EnterRagdoll / 0x50 (death), the
 * explosion knock (0x2e type 5) and the animation listener (0x28) */
void eagl_vai_enc_telegram(void *enc, int msg);
void eagl_vai_anim_done(int obj);
/* the damage message on the composite (0x2e record: type, damage source position, attacker): CAttackState's
 * (type 5: the hit reaction) */
void eagl_vai_damage_msg(int obj, int type, const float src[3]);
/* SCO EnterRagdoll (+0x1ec set, the AI's updates stop) -> CRagdollState; the death telegram 0x50 */
void eagl_vai_enter_ragdoll(int obj);
void eagl_vai_died(int obj);
void eagl_vai_agent_gone(struct EaglAgent *a); /* EncounterTargetRemoved / NPCDied of a target */
void eagl_vai_set_damaged(int obj);            /* the AI's IsDamaged variable (+0x14ac) = 1 */
/* (GERA departure) the checkpoint restore made the composite again (its spawner's child was alive at the save
 * and was not there after the restart): when it comes alive, its encounter learns of the player (eagl_vehai.c) */
void eagl_vai_ckpt_restored(int obj);
/* the archetype's HitPoints / DamageStateHPPercentage for the composite's PostCreationInit */
int eagl_vai_hitpoints(int obj, float *hp, float *damage_hp);
void eagl_vai_describe(void (*log)(const char *line));
/* the bank controller's evaluate on the composite's evaluated pose (JO_character_root: the pitch with the
 * speed, the bank in corners, the sink), dt in seconds; 1 when it posed */
int eagl_vai_pose(int obj, EaglJointPose *pose, float dt);
void eagl_vai_level_free(void); /* the level's teardown: its state as at the start-up */
/* the archetype's Inaccuracy, StartFireMissOffset, TimeTillPerfectAim */
int eagl_vai_post_init(int obj, float *inacc, float *miss, float *ttpa);
