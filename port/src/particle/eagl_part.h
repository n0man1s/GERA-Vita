/* Sprite particle systems (EAGL PARTICLE definitions): the definition library, the pool of systems, their update
 * and their quads, as the Xbox executable runs them. Original GERA code.
 *
 *  - definitions: the PARTICLE objects of levelfile.lfc, read the way the loader leaves them;
 *  - systems: a pool of 128, admission by the definition's Priority, each one emitting
 *    EmitRate particles every EmitDelay v-blanks; a particle is not simulated but regenerated every frame from the
 *    system's random seed and its emission slot, so the update only moves the window of live slots
 *    and the global particle clock;
 *  - drawing: camera-facing (or axis-constrained) quads in the system's local space, in render buckets drawn in
 *    index order, each sorted far to near.
 * Time is in v-blanks (59.94 per second) as in the engine. */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "render/eagl_irr.h"

typedef struct EaglParts EaglParts;

/* the camera as the draw reads it: its world rows (engine camera right, +0x4c forward, +0x50 up), position,
 * and the level's linear fog (particles fade out in the last fifth of it) */
typedef struct {
    float right[3], fwd[3], up[3], pos[3];
    int fog_on;
    float fog_start, fog_end;
    float planes[6][4]; /* the view frustum: outward normals n, distance d (inside: n.x - d <= 0) */
    int have_planes;
} EaglPartCam;

/* one quad as the draw emits it (x 4): local positions (the system's world matrix applies), ARGB, uvs */
typedef struct {
    float p[4][3];
    uint32_t argb;
    float uv[4][2];
} EaglPartQuad;
/* a system's batch: its quads, world matrix, render state */
typedef struct {
    const EaglPartQuad *q;
    int n;
    const float *world;  /* 4x4, rows = axes, row 3 = position (GERA's object convention) */
    int render_type;     /* 0/4 additive, 1/5 subtractive, 2/6 alpha blend, 3/7/8 alpha test */
    int bucket;          /* 0x0d, 0x10, 0x1a, 0x16, 0x17; 0x20 first-person muzzle effects */
    uint32_t def;        /* ObjectType */
    const char *texture; /* TextureName */
    void *tex;           /* the caller's texture for it (from the loader callback), or NULL */
    /* (GERA) the system's pool slot (-1 for the caller's own batches); q is NULL when the
     * pregen callback said the caller already has this system's quads */
    int sys;
} EaglPartBatch;

/* a system's parent: fills its joint's world matrix (rows, position in row 3); returns 0 once the parent is gone */
typedef int (*EaglPartParent)(void *ctx, float M[16]);

/* lfc: levelfile.lfc (kept by the caller); rand: the game's generator (one draw per created system);
 * tex: loads a definition's TextureName (may be NULL: no textures, as in the host harness) */
EaglParts *eagl_parts_init(const uint8_t *lfc, uint32_t lfc_size, uint32_t (*rand)(void *), void *rand_ctx,
                           void *(*tex)(void *ctx, const char *name), void *tex_ctx);
void eagl_parts_free(EaglParts *P);
void eagl_parts_set_rand(EaglParts *P, uint32_t (*rand)(void *), void *ctx);
int eagl_parts_ndefs(const EaglParts *P);
int eagl_parts_has_def(const EaglParts *P, uint32_t type);
/* a MESHPARTICLES definition (no PARTICLE of that CRC) */
int eagl_parts_is_mesh(const EaglParts *P, uint32_t type);
/* the mesh particle systems (eagl_mpart.h): their definitions and pool, for the models' loading */
struct EaglMParts *eagl_parts_mesh(EaglParts *P);
/* the bucket-0xd draw of a mesh system's particles (per particle: the model's slots with
 * ComputationIndex 3, at each matrix: rows, position in row 3), called where the bucket's heap takes the system */
void eagl_parts_set_mesh_draw(EaglParts *P, void (*fn)(void *ctx, int model, const float (*M)[16], int n), void *ctx);
float eagl_parts_def_lifetime(const EaglParts *P, uint32_t type);  /* SysLifetime (seconds; 0 = infinite), -1 none */
const char *eagl_parts_texture(const EaglParts *P, uint32_t type); /* TextureName ("" none) */
/* a mesh definition's CullDistance, 0 none */
float eagl_parts_mesh_cull(const EaglParts *P, uint32_t type);
float eagl_parts_def_cull(const EaglParts *P, uint32_t type); /* CullDistance (def +0x124; 0 = none), -1 none */
int eagl_parts_render_type(const EaglParts *P, uint32_t type);

/* (kind 0): a new system of the definition, or -1 (no such definition, or the pool refuses it); a name whose
 * definition is a MESHPARTICLES one gets a mesh system (never first-person), whose handle the functions
 * below take too (orient and attach do nothing for it; its lifetime reads -1).
 * first_person: a first-person muzzle effect (bucket 0x20, seen only from its owner's camera). The handle
 * stays valid until the system dies. */
int eagl_parts_create(EaglParts *P, uint32_t type, int first_person);
#ifdef THIRDPERSON_EXPERIMENT
/* GERA: a sprite system in the slots past the pool (the MP avatar's muzzle copies), seeded with seed instead
 * of a draw from the game's generator, and outside the pool's count: the campaign's own systems are created, admitted
 * and seeded exactly as without them. Admitted Priority rule against the pool and these slots together
 * (as the original's shared pool would see it); -1: no such sprite definition, refused, or the slots full */
int eagl_parts_create_aux(EaglParts *P, uint32_t type, uint32_t seed);
/* at once, after attaching */
void eagl_parts_post_now(EaglParts *P, int h);
#endif
void eagl_parts_set_matrix(EaglParts *P, int h, const float M[16]); /* (local = world while unattached) */
void eagl_parts_orient(EaglParts *P, int h, const float target[3]); /* OrientEmitter definitions face it */
/* mode 3: world = local x parent's joint world, every render update */
void eagl_parts_attach(EaglParts *P, int h, EaglPartParent fn, void *ctx);
/* given no local matrix: local = identity, world = the parent's frame now, then attached as above */
void eagl_parts_attach_reset(EaglParts *P, int h, EaglPartParent fn, void *ctx);
/* The world update's passes: every non-projectile node's (a system's update: +0x290),
 * then their (a system's render update: +0x291, the attachment, MustStartVisible's count +0x294,
 * the bounds), then the projectiles' (!= 0: bullets, thrown objects), each pass's adds
 * pending until its end. A system a projectile makes (an impact effect, an explosion, a stuck
 * charge's light) so gets no render update and no draw (needs +0x290) in its first frame, and MustStartVisible
 * counts from the next. GERA's eagl_parts_frame runs at the draw: on (1) / off (0) around the projectiles'
 * passes, the systems made meanwhile skip this frame's eagl_parts_frame (until the next eagl_parts_update). */
void eagl_parts_projectiles(EaglParts *P, int on);
/* GERA (logging): report a system's render state (position, visibility, quads) for its next 24 frames */
void eagl_parts_set_watch_log(EaglParts *P, void (*log)(const char *line));
void eagl_parts_watch(EaglParts *P, int h, uint32_t tag);
/* the system's world velocity (m/s), turned into its frame: its emitter then moves along it (the particles'
 * emission points, the box); the thrown objects' smoke trails */
void eagl_parts_set_velocity(EaglParts *P, int h, const float v[3]);
void eagl_parts_stop(EaglParts *P, int h); /* stops emitting; the live particles run out */
void eagl_parts_kill(EaglParts *P, int h); /* removed at once */
/* +0x2a6 bit 0 cleared unless pooled (+0x2a6 bit 0x20), then a pooled system
 * goes back to the pool at once; the eye effects' holders. Every system eagl_parts_create makes
 * is pooled. (A mesh system's is not traced: no caller hands one over; it is killed as.) */
void eagl_parts_destroy(EaglParts *P, int h);
int eagl_parts_alive(const EaglParts *P, int h);
void eagl_parts_clear(EaglParts *P);                  /* every system released (the level restart) */
int eagl_parts_infinite(const EaglParts *P, int h);   /* SysLifetime 0 */
float eagl_parts_lifetime(const EaglParts *P, int h); /* SysLifetime in seconds */
int eagl_parts_count(const EaglParts *P);

/* the level's irradiance volumes (eagl_irr.h): systems whose definition has Irradiance take their colours from the
 * IrradianceVolumeTrigger they are in (0x247); NULL: never lit */
void eagl_parts_set_irr(EaglParts *P, const EaglIrr *irr);
/* a system's colours (start, start max, end, end max: rgb each) and its irradiance volume (-1 none), for checks */
int eagl_parts_colors(const EaglParts *P, int h, uint8_t out[12], int *vol);
/* one game step of `step` v-blanks: every system's update, then the clock */
void eagl_parts_update(EaglParts *P, float step);
/* the mesh systems in the world update: begin at its start (systems created from then on are pending adds;
 * before it, as from the game step's trigger tick, the adds are immediate), then their with
 * the step in v-blanks. The world update visits the scene tree in pre-order, a parentless node being the root's last
 * child; GERA runs the mesh systems after the characters' updates (the script makes them
 * during play, after the level's start objects). */
void eagl_parts_world_begin(EaglParts *P);
void eagl_parts_mesh_update(EaglParts *P, float step);
/* one rendered frame: every system's render update (attachment, MustStartVisible, bounds) and the visible
 * ones into their buckets; then eagl_parts_emit draws the buckets lo..hi in index order, each
 * far to near: `emit` gets each system's batch (valid during the call). The level's buckets come before
 * the viewmodel (0x1d), the first-person muzzle effects (0x20) after it. */
void eagl_parts_frame(EaglParts *P, const EaglPartCam *cam);
/* the frame's render update put a RenderType 3 system in bucket 0x10: the heat-haze passes run
 * around it this frame (0x0e capture and blur, 0x13 reset;: 0x0f, 0x11 the
 * composite) */
int eagl_parts_haze(const EaglParts *P);
void eagl_parts_emit(EaglParts *P, int lo, int hi, void (*emit)(void *ctx, const EaglPartBatch *b), void *ctx);
/* The same with other items sharing bucket xb (0xd: the translucent models): x sorted far to near by
 * (key, key2) descending; xemit(ctx, id) is called for each where the bucket's heap would take it (P may be NULL:
 * the items alone). */
typedef struct {
    uint32_t key, key2;
    int id;
} EaglPartExt;
void eagl_parts_emit_ext(EaglParts *P, int lo, int hi, void (*emit)(void *ctx, const EaglPartBatch *b), void *ctx,
                         int xb, const EaglPartExt *x, int nx, void (*xemit)(void *ctx, int id));
/* one line per live system */
void eagl_parts_describe(const EaglParts *P, void (*log)(const char *line));

/* (GERA) the quads generated outside the draw (worker threads). After eagl_parts_frame, eagl_parts_order lists the
 * sprite systems eagl_parts_emit will draw from buckets lo..hi, in its order; eagl_parts_job_snap copies one system and
 * the frame's camera into a job (returns the most quads it can make, -1 none); eagl_parts_job_gen makes them, reading
 * only the job and the definitions (any thread; the definitions stay until eagl_parts_free); the quads are the same as
 * the draw's. The pregen callback, given a system's slot, returns 1 when the caller has that system's quads (*n of
 * them): the batch then has q = NULL and the caller draws its own; 0: the draw generates them as before. */
typedef struct EaglPartJob EaglPartJob;
/* GERA: a job whose cap is all its particles (no quad limit met) can be made in pieces:
 * eagl_parts_job_gen_range makes the quads of its particles p0 .. p1 - 1 (0 <= p0 < p1 <= cap, at most p1 - p0
 * quads); consecutive ranges concatenated = eagl_parts_job_gen's quads, byte for byte (eagl_part.c gen_quads_r) */
int eagl_parts_job_whole(const EaglPartJob *j);
int eagl_parts_job_gen_range(const EaglPartJob *j, int p0, int p1, EaglPartQuad *out);
typedef int (*EaglPartPregen)(void *ctx, int sys, int *n);
void eagl_parts_set_pregen(EaglParts *P, EaglPartPregen fn, void *ctx);
/* at most cap quads a system (the rest is not generated); 0: no limit */
void eagl_parts_set_qcap(EaglParts *P, int cap);
int eagl_parts_order(const EaglParts *P, int lo, int hi, int *sys, int max);
size_t eagl_parts_job_size(void);
int eagl_parts_job_snap(const EaglParts *P, int sys, EaglPartJob *j, int cap);
int eagl_parts_job_gen(const EaglPartJob *j, EaglPartQuad *out);
const float *eagl_parts_job_world(const EaglPartJob *j);
int eagl_parts_job_rt(const EaglPartJob *j);    /* its RenderType (the batch's render_type) */
void *eagl_parts_job_tex(const EaglPartJob *j); /* its definition's texture (the batch's tex) */
/* (GERA: the trim's uv cells, main.c pt_cells_make) definition i's texture and the uv grid its quads take their cell
 * from (1 x 1: the whole texture); eagl_parts_uv_cell gives cell q of an h x v grid with the generator's own arithmetic
 */
int eagl_parts_def_grid(const EaglParts *P, int i, void **tex, int *h, int *v);
void eagl_parts_uv_cell(int h, int v, int q, float uv[4]); /* u0 v0 u1 v1 */
