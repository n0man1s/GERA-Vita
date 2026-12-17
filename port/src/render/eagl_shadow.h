/* Character shadows: CShadow, the shadow manager's eight render-to-texture
 * slots (bucket 0x0a) and the CProjector that throws each
 * shadow onto the compartments (bucket 0x0b).
 * Original GERA code: the logic only, no GL (host-testable); main.c and eagl_char.c
 * draw.
 *
 * Per frame and viewport (the world render):
 *  1.: every character of the scene list clears its shadow texture, its slot and
 *     its projector's active flag; a visible one of type 1 / 2 stores |camera - position|^2
 *     and enters the eight nearest (an insertion, d^2 < 400); when it got
 *     in, its projector joins the viewport's list (+0x160) if the projector's sphere is in the view (with the projector
 * as it was left last frame). Then gives the eight their slots.
 *  2. The scene walk draws the characters; each drawn skinned node's shadow renders (with the
 *     character's fade as the base alpha): the original aims the projector from the shadow point along a fixed
 *     light offset, the fade by the bounding box's distance (ShadowFadeDistance 20, 9 m of fade), ShadowAlpha 0.6
 *     (0.5 off the slots), the projector's frustum (0.6 x 0.5 at 1 m, 8 m deep; 0.15 x 0.11 off the slots) and its
 *     sphere and the box against the view decide whether it stays active.
 *  3. marks the slots whose character's shadow is enabled and whose projector is in the view; with any,
 *     lets each visible compartment mark its visibility-tree leaves inside each active
 *     projector's frustum (an NPC's projector only for the compartment whose receiving box holds its shadow
 *     point) and queue bucket 0x0b; a projector queued anywhere (+0xc8) gets its slot's
 *     silhouette drawn in bucket 0x0a (the character from the light into a 128 x 128 target, blurred when the shadow's
 * alpha is over 0.58).
 *  4. Bucket 0x0b: per model of the compartment, the groups of the marked leaves' receiving records
 *     (flags bit 0) drawn with variant 5 (the projected texture x ProjectionInfo, a band 1 m below to 2 m above the
 *     caster, the clip plane) under the projector's blend (Type 3: SRC_ALPHA / INV_SRC_ALPHA), alpha test off. */
#pragma once
#include <stdint.h>

enum { EAGL_SHADOW_SLOTS = 8 };

/* the level's PROJECTOR object named npcshadow (levelfile.lfc) */
typedef struct {
    int ok;
    char texture[32];                 /* TextureName ("shadow.xsh" on every campaign level) */
    int type;                         /* Type (3 everywhere: SRC_ALPHA / INV_SRC_ALPHA) */
    float width, height, near_, far_; /* Width / Height / Near / Far (1, 1, 1, 5) */
    float fade0;                      /* FadeParam0 (0 reads as 1.0) */
} EaglProjectorDef;
int eagl_projector_def(const uint8_t *lfc, uint32_t size, const char *name, EaglProjectorDef *d);

typedef struct {      /* CProjector (0x2a0 bytes) */
    float M[16];      /* +0x70 world, row vectors: rows u, d (forward), r, the eye */
    float P[16];
    float w, h, n, f; /* +0x254 .. +0x260 */
    float alpha;      /* +0x264 */
    /* +0xe0's planes in the projector's frame: {n, d}, n.x - d <= 0 inside */
    float fl[6][4];
    float pl[6][4];    /* the same in the world */
    float lc[3], lr;   /* the frame's sphere: centre +0x110 (local), radius +0x1f0 */
    float c[3];        /* +0x120: the sphere's centre in the world */
    int slot;          /* +0x294 (-1 off the slots) */
    int tex;           /* +0x290: 1 + the slot whose target it projects, 0 = the definition's texture */
    uint8_t active;    /* +0x26c */
    uint8_t queued;    /* +0xc8 != 0: queued on a compartment this frame */
    uint8_t has_owner; /* +0xd0 != 0 */
    int type;          /* +0x268 */
    float k284;        /* +0x284 (1) */
    float fade0;       /* the definition's FadeParam0 */
} EaglProjector;

typedef struct {     /* CShadow (the skinned node's +0xb0) */
    uint8_t enabled; /* +4 (of the character; !DisableShadow) */
    float base;      /* +0x10 (the character's fade) */
    float alpha;     /* +0x14 */
    float d2;        /* +0x24 (node +0xd4): |camera - position|^2, FLT_MAX at first */
    int tex;         /* +0x20 */
    float fov;       /* node +0xc8: the silhouette camera's field of view (degrees), 0 = not yet */
    int made;        /* the projector exists (made when the owner is set) */
    EaglProjector pr;
} EaglShadow;

typedef struct {   /* one character's inputs this frame */
    int ok;        /* type 1 / 2, model +0x29 clear; GERA: the soldiers */
    int visible;   /* the character is in the view (its box against the view) */
    float pos[3];  /* the world position */
    float spt[3];  /* the shadow point (the JO_ball_L / R midpoint, world) */
    float obb[15]; /* half extents [0..2], axes rows [3..11], centre [12..14] (world) */
} EaglShadowCaster;

typedef struct {
    float eye[3];   /* the camera's position (+0xa0) */
    float pl[6][4]; /* its outward planes, n.x - d <= 0 inside (the camera's +0x1a0 planes) */
} EaglShadowView;

typedef struct {
    int slot[EAGL_SHADOW_SLOTS];   /* caster indices (-1 empty) */
    float sd[EAGL_SHADOW_SLOTS];
    uint8_t on[EAGL_SHADOW_SLOTS];
    int non;
    /* the viewport's projector list (+0x160): caster indices, in scene order */
    int list[64];
    int nlist;
} EaglShadowFrame;

void eagl_shadow_init(EaglShadow *s, const EaglProjectorDef *d); /* + the owner */
/* over the scene's characters in order (S[i] / C[i]) */
void eagl_shadow_collect(EaglShadowFrame *F, EaglShadow *const *S, const EaglShadowCaster *C, int n,
                         const EaglShadowView *v);
/* tail +, for a drawn character: base = its fade */
void eagl_shadow_render(EaglShadow *s, const EaglShadowCaster *c, const EaglShadowView *v, float base);
/* the slots to draw; returns their count */
int eagl_shadow_slots(EaglShadowFrame *F, EaglShadow *const *S, const EaglShadowView *v);
/* a box {half extents, axes rows, centre} (EaglShadowCaster.obb) not wholly outside a view plane */
int eagl_shadow_obb_in_view(const float obb[15], const EaglShadowView *v);
/* the projector's sphere against the view */
int eagl_projector_visible(const EaglProjector *p, const EaglShadowView *v);
/* gMOHProjectorMatrix (row vectors: world -> (s, t, r, q)) and CProjector::ProjectionInfo */
void eagl_projector_constants(const EaglProjector *p, float PM[16], float info[4]);
/* the silhouette camera (eye, target, up (0, 1, 0)) and its field of view in degrees (cached in s->fov from
 * the model's bounding radius, +0x98) */
void eagl_shadow_camera(EaglShadow *s, const float spt[3], float radius, float eye[3], float at[3], float *fov);
float eagl_shadow_blur_min(void); /* a slot is blurred when its shadow's alpha is over this (0.58) */

/* ------------------------------------------------------------ the receivers (a compartment's visibility tree) */
typedef struct {
    const uint8_t *cpt;
    uint32_t size;
    /* tree nodes (file offsets), depth first (first child first) */
    uint32_t nnode;
    uint32_t *off;
    int32_t (*kid)[2]; /* child node indices (-1 none) */
    uint8_t *leaf;     /* type 1 */
    uint32_t *flags;   /* this frame: 0x800 visible, projector bits 13.. */
    /* the leaf list (+0x144): node indices in tree order */
    uint32_t nleaf;
    uint32_t *leaves;
    /* the receiving box (+0x148 / +0x154) and +0x13c */
    float rmin[3], rmax[3];
    int recv;
} EaglShadowCpt;
/* builds the node table; groupbox(ctx, model, group, mn, mx) returns 1 with a group's bounds */
typedef int (*EaglGroupBoxFn)(void *ctx, int model, int group, float mn[3], float mx[3]);
int eagl_shadow_cpt_init(EaglShadowCpt *t, const uint8_t *cpt, uint32_t size, EaglGroupBoxFn box, void *ctx);
void eagl_shadow_cpt_free(EaglShadowCpt *t);
/* the camera walk (flags: 0x800 on every node not wholly outside, cleared in a subtree that is); 0 when the
 * root is outside */
int eagl_shadow_cpt_view(EaglShadowCpt *t, const float pl[6][4]);
/* the point strictly inside the receiving box */
int eagl_shadow_cpt_holds(const EaglShadowCpt *t, const float p[3]);
/* the visible leaves inside the projector's planes get the bit; 1 when any did */
int eagl_shadow_cpt_mark(EaglShadowCpt *t, const float pl[6][4], uint32_t bit);
/* for model `model`: on[group] = 1 for the receiving records (flags bit 0) of the marked
 * visible leaves, 0 for the other visible leaves' records, in leaf order (the last write wins); groups no visible leaf
 * names stay 0. The bit is cleared from the marked leaves (so a later model finds none: only model 0 receives, as in
 * the original). Returns the enabled records' count. */
int eagl_shadow_cpt_groups(EaglShadowCpt *t, uint32_t bit, int model, uint8_t *on, int ngroup);
