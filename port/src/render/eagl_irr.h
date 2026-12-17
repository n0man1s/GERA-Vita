/* Irradiance volumes (CLightVolumeManager): the .bpd's
 * volume table, the per-object sampler (enter, exit, transition, sample)
 * and the IrradianceVolumeTriggers that feed it. Original GERA code. */
#pragma once
#include <stdint.h>
#include "core/eagl_bpd.h"
#include "world/eagl_volume.h"

typedef struct {
    /* the .bpd file (not owned) */
    const uint8_t *d;
    uint32_t size;
    /* volume records {u32 nodes, u16 count, u16 root, u32 priority, f32 transition} */
    uint32_t tab;
    int n;
    struct EaglIrrTrig {
        const BpdObject *o;
        int vid;
        EaglVolume vol;
    } *trig;
    int ntrig;
} EaglIrr;

/* one object's light-volume state (+0xe0 of its render node): sorted list, transition source, last sample */
typedef struct {
    int list[4];    /* volume indices by priority, -1 empty */
    int old;        /* transition source: volume index, IRR_DEFAULT, or -1 none */
    float rem, dur; /* transition seconds left / length */
    uint32_t in[2]; /* GERA: which triggers (bit = trigger index, first 64) contain the object */
    float c[27];    /* the sample: L0 rgb, a rgb, b rgb, 6 more rgb */
    float cpos[3];  /* +0x80: where the cached sample was taken (GERA: starts at 0) */
    uint8_t valid;  /* +0xb0: the cached sample is valid (set by a sample without a transition) */
} EaglIrrSampler;
#define IRR_DEFAULT (-2)

int eagl_irr_init(EaglIrr *x, const Bpd *b);
void eagl_irr_free(EaglIrr *x);
void eagl_irr_reset(EaglIrrSampler *s);
void eagl_irr_enter(const EaglIrr *x, EaglIrrSampler *s, int vid);
void eagl_irr_exit(const EaglIrr *x, EaglIrrSampler *s, int vid);
void eagl_irr_update(EaglIrrSampler *s, float vblanks);
/* GERA: the trigger enter / exit telegrams for an object at p (IrradianceVolumeTrigger 0x160 / 0x161 for the
 * player, 0x15e / 0x15f for NPCs), as the engine's proximity test would send them; returns the number sent */
int eagl_irr_track(const EaglIrr *x, EaglIrrSampler *s, const float p[3]);
const float *eagl_irr_sample(const EaglIrr *x, EaglIrrSampler *s, const float p[3]);
/* with its cache argument (placed objects pass their render node's +0x180: 1 for CStaticObj nodes, 0 for
 * composite bone proxies): with cache on and a valid sample, the cached one is returned while p stays within
 * sqrt(0.5) of where it was taken; moving further stores p and samples again. A sample without a transition
 * makes the cache valid, one during a transition invalid. Enter / exit do not touch the cache. */
const float *eagl_irr_sample_cached(const EaglIrr *x, EaglIrrSampler *s, const float p[3], int cache);
void eagl_irr_expand(const float c[27], float out[10][4]); /* the vertex program's c0..c9 */
/* the pieces other proximity users need (the particle systems' 0x247 / 0x248 path): the triggers' containment test
 * a trigger's VolumeID, a volume's priority (record +8) and its L0 colour at p (the first three
 * coefficients of the volume's value; the default volume for an unknown id) */
int eagl_irr_ntrig(const EaglIrr *x);
int eagl_irr_trig_contains(const EaglIrr *x, int k, const float p[3]);
int eagl_irr_trig_vid(const EaglIrr *x, int k);
uint32_t eagl_irr_priority(const EaglIrr *x, int vid);
void eagl_irr_l0(const EaglIrr *x, int vid, const float p[3], float out[3]);
