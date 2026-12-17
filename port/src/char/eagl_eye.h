/* The GoldenEye eye powers, the player's side: the eye manager embedded in the player at +0x680
 * (vtable-less), its four powers and their tuning, ported from the original game. Original GERA code;
 *
 *
 *  - The manager: slots [0..3] = the powers by their tuning's ButtonPress (every campaign level: EyeControlTune 0 (the
 *    EM hack), EyeShieldTune 1, EyeMRI 2, EyeMagneticField 3), +0x10 the player, +0x14 active, +0x16 "ran out" (no
 *    off sound), +0x17 disabled, +0x18 the drain mode (never set in single player), +0x1c the recharge multiplier (1),
 *    +0x8b0 the selected slot (-1 none), +0x8b4 the energy, +0x8b8 the recharge delay, +0x8bc.. activation counts,
 *    +0x8cc.. energy spent per power (the stats).
 *  - PlayerTuning: EyeEnergyMax, EyeRechargeDelay, EyeRechargePerSecond (from the PlayerTuning loader).
 *  - The start powers: the Player start's HasMagneticField (bit 0), HasMagneticShield (1), HasMagneticControl (2),
 *    HasMRI (3) into player; selecting a power needs its bit.
 *  - The Xbox controls (gameplay table, logical codes): actions 0x85..0x88 = D-pad up / down / left /
 *    right select slots 0..3; action 0xdf = White toggles the selected power. GERA: the D-pad selects, a new touch on
 * the rear panel toggles.
 *
 * Not here: the soldiers' and turrets' sides of the EM hack (the weapons'
 * accuracy telegram 0xdc, the turrets' 0xdd), the Magnetic Field's lift and throw (..,
 * CMagneticFieldState / CThrownState in eagl_npcsm.c), the screen overlays (EyeEffect*, buckets 0x1c / 0x1f:, the
 * hack's reticle) and the MRI's see-through pass (node +0xa8 bit 0x20 / +0x79: bucket 5,
 * variant 3, depth ALWAYS). */
#ifndef EAGL_EYE_H
#define EAGL_EYE_H
#include <stdint.h>
#include "core/eagl_bpd.h"

enum { EYE_CONTROL = 0, EYE_SHIELD = 1, EYE_MRI = 2, EYE_FIELD = 3 }; /* the power kinds */
int eagl_eye_favorite(int by_activation); /* the stats screen's favourite power: its kind, 1 for none */

typedef struct {
    void *ctx;
    /* a sound message on the player's node */
    uint32_t (*play)(void *ctx, uint32_t alias);
    void (*stop)(void *ctx, uint32_t handle);
    void (*mix_set)(void *ctx, uint32_t mix, int slot);
    void (*mix_clear)(void *ctx, uint32_t mix, int slot);
    /* PlayerWeaponUpdateEvent (0x1f select, 0x20 shield) */
    void (*hud_event)(void *ctx, int ev);
    void (*tell_self)(void *ctx, int id); /* a telegram to the player's own script (0x5d) */
    /* the EM hack's switches: the nearest ContextSensitiveObjectTrigger in the hack frustum, -1 none; its
     * activation (0x162 with the eye's flag); the prompt (0x1f5 offer / 0x1f6 withdraw, info byte +10 = 1) */
    int (*hack_find)(void *ctx, const float L[16], float range, float fw, float fh);
    void (*hack_use)(void *ctx, int trig);
    void (*hack_prompt)(void *ctx, int trig, int offer);
    /* the MRI's characters (the scene's character list, in its order): their count, position and
     * the see-through mark (on / off: the render node's +0xa8 bit 0x20 and +0x79 viewer) */
    int (*chars)(void *ctx);
    int (*char_pos)(void *ctx, int k, float pos[3]); /* 0: not a candidate this step */
    void (*char_mark)(void *ctx, int k, int on);
    /* the aim component's character (+0x10e0 +0x18): Eye_MRI_see */
    int (*aim_char)(void *ctx);
    void (*log)(const char *fmt, ...);
    /* (the NPC side): the EM hack's other targets.: the nearest hackable
     * soldier in the hack frustum (Range) with a clear line, -1 none;: the nearest EyeSensitive turret within
     * TurretRange, -1 none. Their activation: the soldier's telegram 0xdc {AccuracyTimer x 59.94 v-blanks,
     * AccuracyModifier}; the turret's AI SetTeam(1, the player) and its weapon's layer 4 */
    int (*hack_soldier)(void *ctx, const float L[16], float range, float fw, float fh);
    int (*hack_turret)(void *ctx, const float L[16], float range, float fw, float fh);
    void (*hack_soldier_use)(void *ctx, int s, float timer_vb, float mod);
    void (*hack_turret_use)(void *ctx, int t);
    /* the hack's reticle list (at the start of the idle update; emptied) and the
     * hack overlay's On override (its particles; s / trig / t the targets, -1 none) */
    void (*hack_list)(void *ctx, int s, int trig, int t);
    void (*hack_list_clear)(void *ctx);
    void (*hack_on_fx)(void *ctx, int s, int trig, int t);
    /* the MRI: the character's AI has its eye shield up */
    int (*char_shielded)(void *ctx, int k);
    /* the player's shield bubble (the overlay's +0x1b0): placed at the player */
    void (*bubble)(void *ctx, int on);
    /* the Magnetic Field. A character is named by a stable key (its AI agent) */
    /* (single player): the nearest character with an AI, alive (> 0), not of team 1, whose JO_thoracic
     * as a 0.1 sphere meets the frustum (w, h, near 1, far Range) of the camera L; NULL none. No line-of-sight test */
    const void *(*field_find)(void *ctx, const float L[16], float range, float fw, float fh);
    /* tests on the target: -1 dropped (the player's hostage, not MagFieldSensitive, its eye shield up, AI
     * health below 0), 0 refused but kept (AI mode 8), 1 taken */
    int (*field_check)(void *ctx, const void *k);
    /* turned about z to face cam */
    void (*field_face)(void *ctx, const void *k, const float cam[3]);
    void (*field_grab)(void *ctx, const void *k); /* telegram 0x59 to its root */
    /* the EyeEffectMagneticField's ThrowParticles at its JO_thoracic's world matrix, moved to the camera +
     * EffectDistance x the unit direction from the camera to that joint */
    void (*field_fx)(void *ctx, const void *k, const float L[16], const uint32_t *pfx, int n, float dist);
    int (*field_pos)(void *ctx, const void *k, float p[3]);  /* (the world matrix's translation) */
    void (*field_gravity)(void *ctx, const void *k, int on); /* the character's +0x281 */
    void (*field_hurtle)(void *ctx, const void *k, int on);  /* (+0x22b, +0x229) */
    void (*field_throw)(void *ctx, const void *k, const float dir[3], float power); /* telegram 0x3e: CThrownState */
    void (*field_release)(void *ctx, const void *k);                                /* telegram 0x5e */
    void (*field_tell)(void *ctx, int id, const void *k); /* 0x5a with the character to the player's script */
    /* the player: its world matrix (rows right, forward, up, position), the move sticks +0x2a4 / +0x2a8 (as
     * stored them) and its position */
    void (*player_frame)(void *ctx, float M[16], float stick[2], float pos[3]);
    /* the field overlay's particles on the held character.
     * field_joint: its character with a model: 0 none; with p / W, JO_thoracic's model-space
     * translation (+0x138, the joint's row 3) and the character's world matrix, 0 without the
     * joint. field_pfx::, then(it, 0,
     * J, 0) with +0xb8 = 1 and +0xb4 = 3 (mode 3: world = local (identity) x J x its world matrix, J being the
     * caller's model-space matrix, read again every update); returns the system when it loops (the holder
     * keeps it), else -1 (a finite one runs out on its own). pfx_kill: the holder's */
    int (*field_joint)(void *ctx, const void *k, float p[3], float W[16]);
    int (*field_pfx)(void *ctx, const void *k, uint32_t crc, const float *J);
    void (*pfx_kill)(void *ctx, int h);
} EaglEyeHost;

void eagl_eye_set_host(const EaglEyeHost *h);
/* the tuning (PlayerTuning, Eye*Tune, EyeMRI, EyeMagneticField) */
void eagl_eye_load(const Bpd *b);
/* eye parts at a (re)spawn: the start powers, the reset (energy full, slots), then the
 * single player's (the MRI) */
void eagl_eye_spawn(uint32_t has_bits);
void eagl_eye_spawn_end(void);                                   /* the end of: an active power deactivated */
void eagl_eye_select(int slot, float health);                    /* (D-pad) */
void eagl_eye_toggle(float health, int dead_flag);               /* (White / the rear touch) */
void eagl_eye_deactivate(void);
void eagl_eye_activate(void);                                    /* (the 0x800000 lock lifted) */
void eagl_eye_step(const float player_pos[3]);                   /* the active power's */
void eagl_eye_update(float vb, float health, const float L[16]); /* (v-blanks) */
void eagl_eye_add(float a, int flag);                            /* energy gained (> 0) / spent (< 0) */
void eagl_eye_debug_infinite(int on);                            /* GERA: the debug menu's Infinite Eye Powers */
/* shield part, for application 1 / 2 with damage left: the selected, active shield takes it into the
 * energy (DamageModifier x damage) and leaves none. Returns the damage left. */
float eagl_eye_shield_hit(float damage);
int eagl_eye_shield_on(void);
int eagl_eye_kind(void); /* the selected power's kind, -1 none */ /* active and the shield
                                                                                            selected */
float eagl_eye_energy(void);                                                             /* +0xf34 */
float eagl_eye_mri_range(void); /* the see-through pass's fade distance */
/* the EyeEffect particle lists (CRCs of the .crp base names) */
enum { EYE_PFX_SHIELD, EYE_PFX_SHIELD_LOCAL, EYE_PFX_SHIELD_NOTLOCAL, EYE_PFX_HACK, EYE_PFX_HACK_NPC, EYE_PFX_N };
int eagl_eye_pfx(int which, const uint32_t **list);
/* the hack's reticle: drawn while the hack overlay's state (+0x180) is not 0, for its owner (player 0) */
int eagl_eye_reticle_on(void);
/* EyeControlTune Range, TurretRange */
void eagl_eye_hack_ranges(float *range, float *turret_range);
float eagl_eye_energy_max(void);
int eagl_eye_selected(void);     /* +0xf30 (-1 none) */
int eagl_eye_active(void);       /* +0x694 */
/* CRC of the selected power's Name (its tuning's Name) */
uint32_t eagl_eye_name_crc(void);
int eagl_eye_draining(void); /* +0x698 */
uint32_t eagl_eye_has(void); /* +0x10dc */
/* the overlay of the kind (bucket 0x1f) for the viewer: 1 with its colour (A R G B; blend
 * ONE / ONE reverse-subtract leaves the alpha unused) and its TextureTile; drawn over the viewport with the
 * COMMONDATA's EyeFlickerSprite (eye_overlay.xsh, wrapped), uv 0 .. tile */
int eagl_eye_overlay(int kind, int viewer, uint32_t *argb, float *tile);

/* ---- the EyeEffect state machine for other owners (the NPCs' shields: overlay class, the
 * EyeEffectShield record), and the shield tuning the NPCs share (EyeShieldTune) */
typedef struct {
    int owner, state, next;
    float t;
    int from, to, flick;
    float rot, rotv, rota;
} EaglEyeFx;
void eagl_eye_fx_reset(EaglEyeFx *f);         /* the base (state 0, owner -1) */
void eagl_eye_fx_on(EaglEyeFx *f, int kind);
void eagl_eye_fx_off(EaglEyeFx *f, int kind);
void eagl_eye_fx_update(EaglEyeFx *f, int kind, float vb, float energy, float mx);
/* the shield overlay's collision sphere is in the world in states 2 / next 2 / (4, 4) */
int eagl_eye_fx_bubble(const EaglEyeFx *f);
float eagl_eye_shield_damage_mod(void); /* EyeShieldTune DamageModifier */
float eagl_eye_shield_discharge(void);  /* DischargeModifier */
float eagl_eye_shield_radius(void);     /* EyeEffectShield SphereRadius */
/* the player's shield bubble hit by a bullet (from the bubble's): damage x
 * ShieldDamageMultiplier x DamageModifier from the energy */
void eagl_eye_bubble_hit(float damage_x_mult);
int eagl_eye_bubble_on(void); /* the player's bubble is in the world now */
/* the Magnetic Field's telegrams to the player's script (FirstPersonViewScript root; DeadState swallows
 * them): 0x5a (the eye active, the field holding k, not ready) and 0x5b (with the field active: ready, the distance to
 * the held character) */
void eagl_eye_field_msg(int id, const void *k);
void eagl_eye_forget(const void *k);      /* GERA: a character removed (its key is no longer valid) */
const void *eagl_eye_field_held(void);    /* +0x288 (the log, the debug menu) */
void eagl_eye_set_recharge_mult(float m); /* EyeEffectTrigger -> the manager's */
void eagl_eye_level_free(void);           /* the level's teardown: its state as at the start-up */
#endif
