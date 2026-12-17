/* The ImpactComponent (instance; handler table: only the damage telegram 0x2e) on the BasicDoors' and
 * SkeletalCompositeObjects' definitions: doors, lifts, elevators, pistons, the drones,
 * helicopters, tanks, APCs and the composite turrets. Every 0x2e the composite takes (a bullet on a bone proxy,
 * a blast's per-proxy record) spawns ImpactParticles (an ImpactParticleSystemTuning CRC) at the record's +0x60 with its
 * normal +0x70, then plays Sound (an alias CRC) there: not when 0 or
 * crc("none"), and not when a chosen record of the alias loops (the warning, nothing played). A blast's record keeps
 * the ctor's defaults (+0x60 (0, 0, 0), +0x70 (1, 0, 0)).
 * Original GERA code. */
#pragma once
#include <stdint.h>
#include "core/eagl_bpd.h"

typedef struct {
    void *ctx;
    void (*log)(const char *line);
    int (*obj_of_inst)(void *ctx, uint32_t inst);
    void (*particles)(void *ctx, uint32_t tuning, const float pos[3], const float n[3]);
    int (*loops)(void *ctx, uint32_t alias);                                             /* over the choice */
    void (*sound)(void *ctx, uint32_t alias, const float pos[3]);
} EaglImpcHost;

int eagl_impc_load(const Bpd *b, const EaglImpcHost *host); /* the composites with one; returns their count */
void eagl_impc_reset(void);
int eagl_impc_has(int obj);
/* the 0x2e record's hit position and normal (NULL: a blast's, the defaults) */
void eagl_impc_damage(int obj, const float pos[3], const float n[3]);
void eagl_impc_level_free(void); /* the level's teardown: its state as at the start-up */
