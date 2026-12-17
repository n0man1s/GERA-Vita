/* loco.dat (level.viv): the character move action's locomotion data (loader; table, looked up by the AnimationSet's
 * clip reference CRC).
 * Original GERA code. */
#pragma once
#include <stdint.h>

typedef struct {
    /* +0 / +4: direction tables (0x1e0 bytes: 17 vec4 velocities over -pi..pi, +0x110 17
       angles, +0x154 17 values, +0x198 17 speeds) */
    const float *t0, *t1;
    float hi_a, lo_a;     /* +8 / +0xc: angle range tested with flag25 */
    float hi_b, lo_b;     /* +0x10 / +0x14: angle range tested with flag24 */
    float dist, f1c, dur; /* +0x18, +0x1c, +0x20 */
    uint8_t f24, f25, f26, f27;
    const char *name; /* +0x28 (+0x2c size) the clip reference with its entry index */
} EaglLocoRec;

typedef struct {
    uint32_t crc;
    int n;
    EaglLocoRec *r;
    uint32_t w2;
    float f3, f4;
} EaglLocoSet;
typedef struct EaglLoco {
    uint8_t *d;
    uint32_t size;
    EaglLocoSet *s;
    int n;
} EaglLoco;

int eagl_loco_load(EaglLoco *L, uint8_t *file, uint32_t size); /* takes the buffer; 0 ok */
void eagl_loco_free(EaglLoco *L);
const EaglLocoSet *eagl_loco_find(const EaglLoco *L, uint32_t crc); /* bsearch by CRC */
/* the record index, -1 for an empty set */
int eagl_loco_choose(const EaglLocoSet *s, float a, float b, int use_b, float dist);
/* an angle's place in a 17-entry table as (index + fraction) / 16 */
float eagl_loco_angle_param(float angle, const float tab[17]);
