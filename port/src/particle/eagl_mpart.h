/* Mesh particle systems (EAGL MESHPARTICLES definitions; the engine's, gfx
 * and the definition): each particle is a rigid copy of one .msh model with its own position,
 * velocity, Euler angles and scale, simulated per step (unlike the sprite systems of eagl_part.c, which regenerate
 * their particles from a seed). Original GERA code.
 *
 * The campaign has one definition (1_81's Flo_OCT_arc_MESH_01: lightning.msh, the arcs over Octopussy's floor
 * graffiti, spawned by the SpriteParticleSystem triggers graff_1..4 through mesh fallback).
 * Time is in v-blanks at the interface (as eagl_part.c); the system converts to seconds (x 1/60). */
#pragma once
#include <stdint.h>

typedef struct EaglMParts EaglMParts;

/* lfc: levelfile.lfc (kept by the caller): its MESHPARTICLES objects (second loop, read with
 * its clamps), the pool size from LEVELSPECIFICDATA NumMeshParticleSystems (at least 10);
 * rand: the game's generator (draws: one per created system, 16 per emitted particle) */
EaglMParts *eagl_mparts_init(const uint8_t *lfc, uint32_t lfc_size, uint32_t (*rand)(void *), void *rand_ctx);
void eagl_mparts_free(EaglMParts *M);
void eagl_mparts_set_rand(EaglMParts *M, uint32_t (*rand)(void *), void *ctx);
int eagl_mparts_ndefs(const EaglMParts *M);
int eagl_mparts_def(const EaglMParts *M, uint32_t type); /* the definition's index, -1 none */
uint32_t eagl_mparts_def_type(const EaglMParts *M, int def);
float eagl_mparts_def_cull(const EaglMParts *M, int def);       /* CullDistance, 0 when absent */
const char *eagl_mparts_def_mesh(const EaglMParts *M, int def); /* its Mesh (.msh name), "" none */
/* the definition's model (def +0xc): its bounding radius (the first model slot's __Model +0x98: the
 * opaque one, else the translucent one; 0 = no model) and the caller's id for drawing it (-1 = none) */
void eagl_mparts_set_model(EaglMParts *M, int def, float radius, int model);
int eagl_mparts_def_model(const EaglMParts *M, int def);
int eagl_mparts_pool(const EaglMParts *M); /* the system pool's size */

/* a new system of the definition (its pool slot by Priority: one draw), or
 * -1. During the world update (eagl_mparts_world_begin .. eagl_mparts_update) the system is a pending add
 * and its first update is the next step's; made before it (the triggers' tick) it updates in the same step. */
int eagl_mparts_create(EaglMParts *M, uint32_t type);
void eagl_mparts_set_matrix(EaglMParts *M, int h, const float W[16]); /* (no parent: world too) */
/* no more emission; dies after the longest life */
void eagl_mparts_stop(EaglMParts *M, int h);
void eagl_mparts_kill(EaglMParts *M, int h);              /* removed at once */
void eagl_mparts_pause(EaglMParts *M, int h, int paused); /* (emission off / on) */
int eagl_mparts_alive(const EaglMParts *M, int h);
int eagl_mparts_infinite(const EaglMParts *M, int h); /* SystemLife 0 */
void eagl_mparts_clear(EaglMParts *M);                /* every system released (level restart / unload) */
int eagl_mparts_count(const EaglMParts *M);           /* live systems */
int eagl_mparts_nparticles(const EaglMParts *M);      /* live particles (at most 100) */

/* the world update: begin marks the step's start (systems created from here on are pending adds until the update);
 * update runs every system's in creation order with the step in v-blanks */
void eagl_mparts_world_begin(EaglMParts *M);
void eagl_mparts_update(EaglMParts *M, float vblanks);

/* the render: for system index i (0 .. pool - 1, as eagl_mparts_slot lists them), its render node's submission
 * (after the scene's sphere test of bounds; planes: outward normals and distances as
 * EaglPartCam's, NULL: no test): 1 with the bucket-0xd key int(|position - eye|^2) when it draws */
int eagl_mparts_slot_used(const EaglMParts *M, int i);
int eagl_mparts_slot_count(const EaglMParts *M, int i); /* its particles */
int eagl_mparts_submit(EaglMParts *M, int i, const float eye[3], const float (*planes)[4], uint32_t *key);
/* system i's particles in list order (oldest first): each one's world matrix (rows, position in row 3:
 * rows x scale, the position); returns the count (at most max) and its model */
int eagl_mparts_matrices(const EaglMParts *M, int i, float (*out)[16], int max, int *model);
/* (checks) system h's state: flags +0x16c, emit timer +0x160, accumulator +0x164, life +0x168, bounds +0x140 / +0x15c
 */
int eagl_mparts_state(const EaglMParts *M, int h, uint8_t *flags, float st[3], float bc[4]);
/* (checks) particle k (list order) of system h: the 0x70 bytes of its node from +0x10, in the engine's layout */
int eagl_mparts_particle(const EaglMParts *M, int h, int k, float out[28]);
