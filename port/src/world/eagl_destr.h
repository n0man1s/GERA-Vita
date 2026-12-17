/* The DestructableComponent of the SkeletalCompositeObjects: the drones' and helicopters' hit points, their
 * damage state and death, and the same for the composite turrets that carry one. PostCreationInit (Hitpoints,
 * DamageStateHPPercentage; a vehicle's from its archetype), the damage telegram 0x2e (blast hits keep the
 * step's largest, applied by the update), the hit points, the damage state (OnEnterDamageState
 * to the composite's components, the AI's IsDamaged), the death (RagdollOnDeath: EnterRagdoll with
 * RagdollExplosionForce and the 1800 v-blank fade timer; else SCO_EnterDeathState; then OnDie and BroadcastOnDeath) and
 * the fade (StartFade, 300 v-blanks, CommitSuicide); the invulnerability messages (+0x55). Original GERA code.
 */
#pragma once
#include <stdint.h>
#include "core/eagl_bpd.h"

typedef struct {
    void *ctx;
    void (*log)(const char *line);
    int (*obj_of_inst)(void *ctx, uint32_t inst);
    int (*alive)(void *ctx, int obj);
    void (*matrix)(void *ctx, int obj, float M[16]);
    void (*set_matrix)(void *ctx, int obj, const float M[16]);
    /* a user message (CRC) to the composite's own components (ParticleComponent, SpinComponent, ...) */
    void (*message)(void *ctx, int obj, uint32_t crc);
    /* a user message to the world (BroadcastOnDeath) */
    void (*broadcast)(void *ctx, int obj, uint32_t crc);
    /* SCO EnterRagdoll with RagdollExplosionForce; the ragdoll bodies' energy this update (-1: none) */
    void (*ragdoll)(void *ctx, int obj, float force);
    float (*energy)(void *ctx, int obj);
    /* SCO: the child-type swap, DoSwapMesh a v-blank later (death: DeathStateChildType) */
    void (*swap)(void *ctx, int obj, int death);
    /* SCO_EnterDeathState / IsDamaged / CommitSuicide (the object goes) */
    void (*death_state)(void *ctx, int obj);
    void (*damaged)(void *ctx, int obj);
    void (*died)(void *ctx, int obj);
    void (*suicide)(void *ctx, int obj);
    /* PostCreationInit for a composite with a VehicleAIComponent: the archetype's HitPoints and damage-state
     * hit points (returns 0 without one: the component's own Hitpoints stay) */
    int (*hitpoints)(void *ctx, int obj, float *hp, float *damage_hp);
    /* kill telegram: WeaponScoringEvent {kind 2, the weapon type} to the attacker (an owner id:
     * EAGL_OWNER_PLAYER, a soldier's index, ...), sent only for a composite with a vehicle AI or a turret, a non-zero
     * weapon type and an attacker. The receivers: the player's (AddWeaponStats kill); a turret's (its
     * hacker's EMHack). */
    void (*kill_credit)(void *ctx, int obj, int attacker, uint32_t wtype);
    /* the hit points (+0x3c) copied into the host's vehicle AI health +0xe74, its
     * maximum +0xe78 raised to them; after PostCreationInit, every hit-point change and every update. A composite
     * without a vehicle AI: nothing */
    void (*ai_health)(void *ctx, int obj, float hp);
} EaglDestrHost;

int eagl_destr_load(const Bpd *bpd, const EaglDestrHost *host); /* returns the destructible composites */
void eagl_destr_reset(void);
int eagl_destr_has(int obj);
/* the damage telegram 0x2e (the record class: +0x30 damage, +0x38 the vehicle multiplier, +0x44
 * the type): type 0x19 ignored, type 5 (a blast: one per bone proxy in it) kept as the step's largest, else at once.
 * A bullet's: its damage, VehicleDamageMultiplier, its type. A blast's
 * the falloff damage, the explosion's vehicle multiplier, type 5 (0x19 kept). attacker: the record's +8
 * (the attacker's handler; GERA: its owner id, EAGL_DESTR_NO_ATTACKER none), wtype: +0x50 (the weapon type; a bullet's
 * is its gun's +0x1e4, 0 for a gun-less one). */
#define EAGL_DESTR_NO_ATTACKER (-1)
int eagl_destr_damage(int obj, int type, float damage, float veh_mult, int attacker, uint32_t wtype);
/* 0xd9 (a DirectDamageTrigger's damage, the step's largest) */
int eagl_destr_direct(int obj, float damage);
void eagl_destr_step(float vblanks);
/* a user message to the composite's components: TurnInvulnerabilityOn/OffMessage's handlers (+0x55);
 * 1 when it was one of them */
int eagl_destr_message(int obj, uint32_t crc);
int eagl_destr_state(int obj, float *hp); /* 0 intact, 1 damaged, 2 dead, -1 none */
void eagl_destr_level_free(void);         /* the level's teardown: its state as at the start-up */
