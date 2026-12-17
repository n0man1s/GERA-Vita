/* Decals: bullet holes, dents and scorch marks. Original GERA code.
 *
 * The engine's decal manager is a render-node singleton (0x210 bytes;, its
 * renderer interface at +0xc0) made at level load:
 *  - reads every DECAL object of levelfile.lfc in file order into a type entry {list, TAR, the object,
 *    count}: the texture ("decal", an .xsh of level.viv: its first image, TAR address modes 3 = clamp, otherwise the
 *    constructor's bilinear / MMM_LINEAR) and maxRotation turned to radians in place (x 0.017453292);
 *  - a bullet impact (the world node and the streaming host, both when the projectile's
 *    = its +0xd4 AllowDecal, default 1; the host's only for bullets) calls: the hit triangle's material
 *    gives the DECAL ObjectType (material record +8), allocates the decal and the original places it;
 *  -: the type whose ObjectType matches (none: no decal); at 256 decals in all, the oldest decal of the type
 *    that last held the most (+0x154 / +0x158, which only grow on an add and drop with that type's evictions) is
 *    freed first; the new decal goes to the end of its type's list;
 *  -: width / height / minVariance / maxVariance / maxRotation / horizCount / vertCount (missing = 0; a size
 *    <= 0 -> 1, a count < 1 -> 1); a random cell of the horizCount x vertCount sheet; the frame rows (b, t, n, hit)
 *    from the normal (flipped when the projectile's velocity . n > 1e-4), t = n x (0, 0, -1) when |n.x| > |n.z|, else
 *    n x (-1, 0, 0), b = t x n, NOT normalised; a random rotation about the normal in +-maxRotation (quantised to 2^24
 * steps a turn); a random size s in [minVariance, maxVariance]; corners
 *    (+-s width, +-s height, 0.005) in that frame;
 *  - drawn in bucket 8 by the immediate renderer (at +0x15c): per type in order, its
 *    texture, a triangle list of two triangles a decal, colour 0x80808080; state: blend SRC_ALPHA /
 *    INV_SRC_ALPHA, alpha test > 0, depth LEQUAL, no depth writes, no culling, polygon offset Z -500; the program
 *    is position x MVP, colour x texture, no fog;
 *  - all decals are freed when the level restarts.
 * The paintball cheat (multiplayer game mode 4) is not ported. */
#pragma once
#include <stdint.h>

typedef uint32_t (*EaglDecalRand)(void *ctx); /* the game's generator */

/* the DECAL definitions; the lfc is read during the call only */
void eagl_decals_init(const uint8_t *lfc, uint32_t size, EaglDecalRand rnd, void *rnd_ctx);
void eagl_decals_set_rand(EaglDecalRand rnd, void *rnd_ctx);
int eagl_decals_ntypes(void);
const char *eagl_decals_texture(int type); /* the "decal" texture file of a type */
/* after the material: the decal of ObjectType `type` at the hit (n: the hit normal, v: the projectile's
 * velocity, for the flip). Returns 1 when a decal was made. */
int eagl_decals_add(uint32_t type, const float n[3], const float v[3], const float hit[3]);
void eagl_decals_clear(void);
/* the draw: nothing to draw when 0 (+0x158) */
int eagl_decals_drawable(void);
/* a type's decals in draw order: 6 vertices each, positions xyz and uv; returns the count of decals written
 * (at most max) */
int eagl_decals_type_verts(int type, float *pos, float *uv, int max);
uint32_t eagl_decals_version(void); /* changes whenever a decal is added or freed */
int eagl_decals_count(void);        /* +0x144 */
void eagl_decals_free(void);        /* the level's teardown: its state as at the start-up */
