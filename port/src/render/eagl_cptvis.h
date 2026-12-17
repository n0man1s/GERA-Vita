/* The compartments' visibility for drawing. Original GERA code.
 *
 * Per viewport the world render walks the scene's render-node list (+0x11c, next +0x10): a compartment's
 * node renders when it is on (+0x70 bit 0, set through
 * CompartmentVisibility) and its tree's root box is not wholly outside the camera's ten planes
 * . Its render runs: the lights that reach it, then
 * over the .cpt header +0x4c tree:
 *  - a node wholly outside one of the planes still to test: if it was visible (flags +8 bit 0x800), clears
 *    0x800 down its subtree and disables (enable word 0) every group its leaves name, for every model; the walk goes
 *    no deeper;
 *  - otherwise the planes it straddles go to its children, the light mask narrows, and a leaf (type 1)
 *    enables every group its records name (model i < the compartment's model count: the leaf's +0x48 list) and writes
 *    the group's variant (3, or 4 and its ActiveLights: rec flags bit 1 and a light mask); then 0x800 is set.
 * Nothing else enables or disables a group outside the shadow projection's own pass (restored
 * after its draw). The tree flags start at 0 (every campaign file), and the compartment's load writes 0 into every
 * model's every group enable word (the files hold 1): a group draws only once its leaf
 * has been seen. As every group is named by exactly one leaf record (all 20,180 campaign groups), after a walk a group
 * is enabled exactly when its leaf is in view. (Every group's geometry lies inside its leaf's box, within 5 mm:
 * tools/cptleafbox.c.) A compartment that does not render keeps its flags and enables, and draws nothing.
 *
 * The planes (in camera space, to the world: camera +0x1a0, ten 0x20-byte {n, -, d} records,
 * outside when n.x - d > 0): near, far, the four sides, and the four sides at twice the tangents. */
#pragma once
#include <stdint.h>
#include <math.h>
#include "core/bytes.h"
#include "render/eagl_shadow.h"

/* the ten world planes {n.x, n.y, n.z, d} from the GL modelview M (column-major, world -> eye, eye looking along -z)
 * and the view's frustum at distance 1: right = -left = X, top = Ytop, bottom = -Ybot; near n, far f */
void eagl_cptvis_planes(const float M[16], float n, float f, float X, float Ytop, float Ybot, float pl[10][4]);
/* the node's box (+0xc half extents, +0x18 three axes, +0x3c centre) wholly outside one of the planes in
 * `in` (1; the walk goes no deeper); the planes it straddles into *st */
int eagl_cptvis_outside(const uint8_t *node, const float pl[10][4], uint32_t in, uint32_t *st);
/* the same test over six planes in single precision, as the lights' and the shadows' walks run it
 */
static __attribute__((unused)) int cpt_box_outside(const uint8_t *n, const float (*pl)[4], uint32_t in, uint32_t *st) {
    const uint8_t *o = n + 0xc;
    for (int p = 0; p < 6; p++) {
        if (!(in & (1u << p))) continue;
        float r = 0.0f;
        for (int k = 0; k < 3; k++) {
            const uint8_t *ax = o + 12 + 12 * k;
            r += fabsf(read_float(ax + 8) * pl[p][2] + read_float(ax + 4) * pl[p][1] + read_float(ax) * pl[p][0]) *
                 read_float(o + 4 * k);
        }
        float s =
            (read_float(o + 0x30) * pl[p][0] + pl[p][1] * read_float(o + 0x34) + read_float(o + 0x38) * pl[p][2]) -
            pl[p][3];
        if (r < s) return 1;
        if (0.0f - r <= s) *st |= 1u << p;
    }
    return 0;
}

/* the walk's light side: narrow(ctx, node, mask) drops the lights that don't reach
 * the node; leaf(ctx, model, group, variant, idx) per record of a visible leaf, idx the first four of the mask (-1
 * none) */
typedef struct {
    uint32_t (*narrow)(void *ctx, const uint8_t *node, uint32_t mask);
    void (*leaf)(void *ctx, int model, int group, int variant, const int idx[4]);
    void *ctx;
    int nlist; /* the lights in the mask's bit order */
} EaglVisLights;

/* then for a compartment that renders. t: its tree (eagl_shadow_cpt_init; t->flags are the
 * persistent node flags); en: its group enables, en[model * ng + group], 0 at the load; nmodel: the compartment's model
 * count. Returns 1 when the compartment renders this frame (its root not wholly outside). */
int eagl_cptvis_walk(EaglShadowCpt *t, uint8_t *en, int nmodel, int ng, const float pl[10][4], uint32_t lmask,
                     const EaglVisLights *L);
