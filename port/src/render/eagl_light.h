/* Dynamic lights (CLight,-era code).
 * Original GERA code.
 *
 * - LightFlashTuning (.bpd, factory): a light template per instance name (CRC = the key the weapons' and the
 *   explosions' MuzzleLight / "ExplosionLight" name), fields read: Radius[], Multiplier[], Cycle_Type,
 *   ColorRGB[] (bytes r g b a), duration = ColorRGB count x 2 v-blanks.
 * - The light manager hands out pooled lights (10) in three slot sets: the player's muzzle (2), the NPCs' muzzle (3),
 * explosions (2).
 *   copies the template (colour = Multiplier[0] x ColorRGB[0], radius Radius[0], time 0); a set with
 *   every slot used gives no light.
 * - DynamicLight (.bpd, CPropertyDynamicLightStateMachine): the same fields on the instance itself,
 *   added to the world when StartActive; its Activate / Deactivate user messages.
 * - The update (node, dt in v-blanks; the keys): Cycle_Type 0 once (then removed and its slot
 *   freed), 1 loop, 2 ping-pong; key = (int)(time x 0.5); colour = Multiplier[min(key, n-1)] x ColorRGB[key] (no bound
 * on ColorRGB: keys stay below its count), radius Radius[min(key, n-1)].
 * - Each frame the world render lists the lights whose sphere meets the view frustum (n.c - d <= r for the six outward
 * planes), in the world's light-list order (insertion), at most 20: the
 *   viewport's light list (+0x100). Its users: the characters' and placed objects' irradiance block and the
 * compartments' variant 4. */
#pragma once
#include <stdint.h>
#include "core/eagl_bpd.h"

typedef struct EaglLights EaglLights;
enum { EAGL_LIGHT_PLAYER_MUZZLE, EAGL_LIGHT_NPC_MUZZLE, EAGL_LIGHT_EXPLOSION }; /* the manager's slot sets */

/* the templates and the DynamicLights (StartActive ones in the world) */
EaglLights *eagl_lights_init(const Bpd *b);
void eagl_lights_free(EaglLights *L);
/* a pooled light from the template whose name CRC is tuning, at pos (the attachment's position);
 * a handle, or -1 (no template, no free slot in the set, or the pool is empty) */
int eagl_lights_spawn(EaglLights *L, int set, uint32_t tuning, const float pos[3]);
/* the attachment's world position for a light that follows its parent (the player's muzzle, mode 3); a finished
 * light's handle is ignored */
void eagl_lights_set_pos(EaglLights *L, int h, const float pos[3]);
void eagl_lights_user(EaglLights *L, uint32_t msg); /* DynamicLight Activate / Deactivate (user message CRCs) */
void eagl_lights_step(EaglLights *L, float vblanks);
/* the frame's visible list from the camera's outward frustum planes (n.x - d <= 0 inside); returns the count */
int eagl_lights_frame(EaglLights *L, const float planes[6][4]);
int eagl_lights_nvisible(const EaglLights *L);
/* visible light i: world position, colour (+0xc8 .. +0xd4: rgb x multiplier, 0..255 scale; alpha byte) and radius */
void eagl_lights_get(const EaglLights *L, int i, float pos[3], float col[4], float *radius);
int eagl_lights_active(const EaglLights *L); /* lights in the world (log) */

/* light loop: every visible light whose radius reaches p (|L - p|^2 < r^2) is added to the irradiance block
 * (10 vec4, the vertex programs' c0..c9 as the original lays them out) as an SH9 directional light along normalize(L -
 * p)
 * with colour x (1 - d^2 / r^2) / 255 x 5, alpha = alpha, and once more from the opposite direction x -0.05
 */
void eagl_lights_sh(const EaglLights *L, const float p[3], float alpha, float blk[10][4]);
/* one directional SH9 light (colour c[4] x intensity along unit d) added into blk */
void eagl_light_sh_add(float blk[10][4], const float c[4], float intensity, const float d[3]);

/* Compartment variant 4: the visibility tree of a .cpt (header +0x4c;
 * nodes {+4 type (1 leaf), +8 flags, +0xc OBB half extents, +0x18 three axes, +0x3c centre, +0x48 / +0x4c children};
 * a leaf's +0x48 -> {model count, per model -> {n, n x {group, -, flags, -, -}}}).
 *  - the visible lights that reach the root's box (the box's distance to the light's centre within its radius)
 *    get the bits of a mask in list order, and the first 16 their data {r, g, b / 255, 1 / r^2}, {x, y, z, 1};
 *  - the tree is walked with the camera's planes (a node wholly outside one plane is skipped, its subtree
 *    too) and the mask narrowed at every node; at a leaf every record's group gets variant 3, or 4 with
 *    the first four lights of the mask when the record's flags have bit 2 and the mask is not empty (later leaves
 *    overwrite earlier ones).
 * out(ctx, model, group, variant, idx[4]) per record in walk order; idx: data indices (-1 none). data: 16 x 8 floats.
 * Returns the number of lights in data. */
typedef void (*EaglCptLightFn)(void *ctx, int model, int group, int variant, const int idx[4]);
int eagl_lights_cpt(const EaglLights *L, const uint8_t *cpt, uint32_t size, const float planes[6][4], float data[16][8],
                    EaglCptLightFn out, void *ctx);
/* the same in parts, for the drawing walk (eagl_cptvis.h): the lights that reach the root's box (list[] in
 * mask bit order, their data; returns the data count), and narrowing of a mask at a node */
int eagl_lights_cpt_list(const EaglLights *L, const uint8_t *root, float data[16][8], int list[32], int *nlist,
                         uint32_t *mask);
uint32_t eagl_lights_cpt_narrow(const EaglLights *L, const int *list, int nlist, const uint8_t *node, uint32_t mask);
