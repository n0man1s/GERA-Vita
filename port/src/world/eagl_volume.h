/* The proximity volume shared by the triggers, the doors and the light-volume triggers: the .bpd fields VolumeType,
 * Radius, CylinderBottom, CylinderTop and BoxX / BoxY / BoxZ, and the engine's containment test. Original GERA code. */
#pragma once
#include <math.h>
#include "core/eagl_bpd.h"

enum { EAGL_VOL_SPHERE = 0, EAGL_VOL_CYLINDER = 1, EAGL_VOL_BOX = 2 };

typedef struct {
    int type;               /* VolumeType: 0 sphere, 1 vertical cylinder, 2 box; anything else contains nothing */
    float radius;           /* sphere / cylinder */
    float cyl_bot, cyl_top; /* the cylinder's z range, from the origin */
    float box[3];           /* the box's half extents along its frame's rows (their magnitude) */
} EaglVolume;

/* the fields, read in the engine's order; dflt_type when the object has no VolumeType */
static inline void eagl_volume_read(EaglVolume *v, const Bpd *b, const BpdObject *o, int dflt_type) {
    v->type = bpd_get_int(b, o, "VolumeType", dflt_type);
    v->radius = bpd_get_float(b, o, "Radius", 0.0f);
    v->cyl_bot = bpd_get_float(b, o, "CylinderBottom", 0.0f);
    v->cyl_top = bpd_get_float(b, o, "CylinderTop", 0.0f);
    v->box[0] = bpd_get_float(b, o, "BoxX", 0.0f);
    v->box[1] = bpd_get_float(b, o, "BoxY", 0.0f);
    v->box[2] = bpd_get_float(b, o, "BoxZ", 0.0f);
}

/* (type 2): is p inside the volume placed at origin, whose box frame's rows are R[0..2],
 * R[stride..stride + 2] and R[2 stride..2 stride + 2] (3: a 3x3 rotation, 4: a 4x4 matrix's rows) */
static inline int eagl_volume_contains(const EaglVolume *v, const float origin[3], const float *R, int stride,
                                       const float p[3]) {
    float d[3] = { p[0] - origin[0], p[1] - origin[1], p[2] - origin[2] };
    if (v->type == EAGL_VOL_SPHERE) return d[0] * d[0] + d[1] * d[1] + d[2] * d[2] <= v->radius * v->radius;
    if (v->type == EAGL_VOL_CYLINDER)
        return d[0] * d[0] + d[1] * d[1] <= v->radius * v->radius && d[2] <= v->cyl_top && v->cyl_bot <= d[2];
    if (v->type == EAGL_VOL_BOX) {
        for (int a = 0; a < 3; a++) {
            const float *r = R + a * stride;
            float l = r[0] * d[0] + r[1] * d[1] + r[2] * d[2], h = fabsf(v->box[a]);
            if (l > h || l < -h) return 0;
        }
        return 1;
    }
    return 0;
}
