#include "world/eagl_obj.h"
#include "core/eagl_reset.h"
#include "anim/eagl_anim.h"
#include "phys/player.h"
#include "phys/eagl_hk.h"
#include "game/eagl_ckpt.h"
#include "world/eagl_mvd.h"
#include "world/eagl_volume.h"
#include "world/eagl_idset.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "core/bytes.h"
#include "core/vecmath.h"
#ifdef GERA_PROF
#include <psp2/kernel/processmgr.h>
/* (profiling, read and reset by main.c's prof_report) the animated objects' update in us: 0 the poses (requests, root
 * motion, joint controllers, movers, ragdolls), 1 repose (the drawn vertices and the moving triangles), 2 the
 * attachments, 3 dyn_rebuild, 4 keyframe; 5 objects alive, 6 objects reposed (moved); 7 material animations run */
/* 8 material animations reused whole, 9 reused but for the translation; 10 keyframe
 * parts, 11 their motions reused, 12 Havok drives, 13 drives reused */
uint64_t eagl_obj_pf[24];
#define OPF_T(v)       uint64_t v = sceKernelGetProcessTimeWide()
#define OPF_ADD(i, t0) (eagl_obj_pf[i] += sceKernelGetProcessTimeWide() - (t0))
#define OPF_N(i, k)    (eagl_obj_pf[i] += (k))
#else
#define OPF_T(v)       ((void)0)
#define OPF_ADD(i, t0) ((void)0)
#define OPF_N(i, k)    ((void)0)
#endif
/* GERA: the asleep objects (eagl_objects_update). Profile builds can turn the skipping off (eagl_obj_sleep_off: every
 * object visited, as before; the A/B) and check the asleep objects (eagl_obj_sleep_chk: 0 objects checked, 1 found not
 * quiet; the last one's name) */
#ifdef GERA_PROF
int eagl_obj_sleep_off;
uint32_t eagl_obj_sleep_chk[2];
char eagl_obj_sleep_bad[64];
#define OBJ_SLEEP_OFF eagl_obj_sleep_off
/* the unchanged objects (EaglObjWorld.dirt): the checks made and failed (0 / 1 keyframe, 2 / 3 entities) */
uint32_t eagl_obj_dirt_chk[4];
#else
#define OBJ_SLEEP_OFF 0
#endif

/* ---- levelfile.lfc object library: objects {class CRC, attribute count, offset -> record offsets},
 *      records {name CRC, type, count, value}; strings are file offsets, arrays of strings follow each other
 *      with each one starting on a 4-byte boundary. Objects are keyed by ObjectType = CRC-32(crp base name). */
/* ix: lfc_index's pairs (or NULL) */
typedef struct {
    const uint8_t *d;
    uint32_t size;
    const uint32_t *ix;
    uint32_t nix;
} Lfc;

static int lfc_find_type(const Lfc *l, uint32_t type, uint32_t *cls) {
    uint32_t n = rd32(l->d + 8), tab = rd32(l->d + 12), hot = eagl_crc32("ObjectType");
    /* GERA (load time): lfc_index's sorted (ObjectType, first object) pairs; the same answer as the scan */
    if (l->ix) {
        uint32_t lo = 0, hi = l->nix;
        while (lo < hi) {
            uint32_t m = lo + (hi - lo) / 2;
            if (l->ix[2 * m] < type)
                lo = m + 1;
            else
                hi = m;
        }
        if (lo < l->nix && l->ix[2 * lo] == type) {
            uint32_t i = l->ix[2 * lo + 1];
            *cls = rd32(l->d + tab + 12 * i);
            return (int)i;
        }
        return -1;
    }
    for (uint32_t i = 0; i < n && tab + 12 * i + 12 <= l->size; i++) {
        const uint8_t *o = l->d + tab + 12 * i;
        uint32_t na = rd32(o + 4), off = rd32(o + 8);
        for (uint32_t k = 0; k < na && off + 4 * k + 4 <= l->size; k++) {
            uint32_t ro = rd32(l->d + off + 4 * k);
            if (ro + 16 > l->size) break;
            if (rd32(l->d + ro) == hot && rd32(l->d + ro + 12) == type) {
                *cls = rd32(o);
                return (int)i;
            }
        }
    }
    return -1;
}

static int ix_cmp(const void *a, const void *b) {
    const uint32_t *x = a, *y = b;
    return x[0] != y[0] ? (x[0] < y[0] ? -1 : 1) : (x[1] != y[1] ? (x[1] < y[1] ? -1 : 1) : 0);
}
/* GERA (load time): lfc_find_type's scan done once. Every ObjectType attribute the scan would read (the same loops,
 * bounds and early breaks), as (value, object) pairs sorted by value then object, each value kept with its lowest
 * object: the object the scan reaches first. NULL (the scan is used) when it cannot be allocated. Each lookup
 * otherwise re-read the whole table: 311 lookups were ~6 % of the 1_3 load. */
static uint32_t *lfc_index(const Lfc *l, uint32_t *nout) {
    *nout = 0;
    if (l->size < 16) return NULL;
    uint32_t n = rd32(l->d + 8), tab = rd32(l->d + 12), hot = eagl_crc32("ObjectType"), cap = 256, m = 0;
    uint32_t *ix = malloc(2 * cap * sizeof(uint32_t));
    if (!ix) return NULL;
    for (uint32_t i = 0; i < n && tab + 12 * i + 12 <= l->size; i++) {
        const uint8_t *o = l->d + tab + 12 * i;
        uint32_t na = rd32(o + 4), off = rd32(o + 8);
        for (uint32_t k = 0; k < na && off + 4 * k + 4 <= l->size; k++) {
            uint32_t ro = rd32(l->d + off + 4 * k);
            if (ro + 16 > l->size) break;
            if (rd32(l->d + ro) != hot) continue;
            if (m == cap) {
                uint32_t *g = realloc(ix, 4 * cap * sizeof(uint32_t));
                if (!g) {
                    free(ix);
                    return NULL;
                }
                ix = g;
                cap *= 2;
            }
            ix[2 * m] = rd32(l->d + ro + 12);
            ix[2 * m + 1] = i;
            m++;
        }
    }
    qsort(ix, m, 2 * sizeof(uint32_t), ix_cmp);
    uint32_t u = 0;
    for (uint32_t j = 0; j < m; j++)
        if (!u || ix[2 * (u - 1)] != ix[2 * j]) {
            ix[2 * u] = ix[2 * j];
            ix[2 * u + 1] = ix[2 * j + 1];
            u++;
        }
    *nout = u;
    return ix;
}

/* k-th string of an attribute of object i (string arrays: count > 1), or NULL */
static const char *lfc_attr_str(const Lfc *l, int i, const char *name, uint32_t k, uint32_t *count) {
    uint32_t tab = rd32(l->d + 12), h = eagl_crc32(name);
    const uint8_t *o = l->d + tab + 12 * i;
    uint32_t na = rd32(o + 4), off = rd32(o + 8);
    for (uint32_t a = 0; a < na; a++) {
        uint32_t ro = rd32(l->d + off + 4 * a);
        if (rd32(l->d + ro) != h) continue;
        uint32_t t = rd32(l->d + ro + 4), cnt = rd32(l->d + ro + 8), v = rd32(l->d + ro + 12);
        if ((t != 0 && t != 4) || v >= l->size) return NULL;
        if (count) *count = cnt;
        if (k >= cnt) return NULL;
        const char *s = (const char *)l->d + v;
        while (k--) {
            size_t len = strnlen(s, l->size - (s - (const char *)l->d));
            s = (const char *)l->d + ((s - (const char *)l->d + len + 4) & ~3u);
        }
        return s;
    }
    return NULL;
}

/* ---- .msh: symbols.rtc {hash, offset, length} per object holds the rest of the ELF. Returns a malloc'd complete
 * object. Header {+0 0x12, +0x10 header size (0x100 for most; larger when +0x30 locators follow the 0x50-byte
 * header, e.g. 0x280 for the NPC guns' five), +0x14 ELF data length, +0x34 symbols.rtc hash}: the ELF data part
 * starts at the header size */
/* The .msh holds two model slots: {offset, length} at +0x10 + 8k and the .rtc hash at
 * +0x34 + 4k; slot 0 becomes the mesh definition's +0x20 model (the opaque buckets), slot 1 its +0x24 model (the
 * distance-sorted translucent bucket). Either may be empty. */
static uint8_t *msh_stitch_slot(const uint8_t *msh, uint32_t ms, int k, const uint8_t *rtc, uint32_t rs,
                                uint32_t *size) {
    if (ms < 0x100 || rd32(msh) != 0x12 || rs < 0x18 || memcmp(rtc, "RTC", 4) || k < 0 || k > 1) return NULL;
    uint32_t h = rd32(msh + 0x34 + 4 * k), el = rd32(msh + 0x14 + 8 * k), n = rd32(rtc + 0x10),
             hs = rd32(msh + 0x10 + 8 * k);
    if (!h || hs < 0x50 || hs > ms || hs + el > ms) return NULL;
    for (uint32_t i = 0; i < n && 0x18 + 12 * i + 12 <= rs; i++) {
        if (rd32(rtc + 0x18 + 12 * i) != h) continue;
        uint32_t off = rd32(rtc + 0x1c + 12 * i), ln = rd32(rtc + 0x20 + 12 * i);
        if (off + ln > rs) return NULL;
        uint8_t *o = malloc(el + ln);
        if (!o) return NULL;
        memcpy(o, msh + hs, el);
        memcpy(o + el, rtc + off, ln);
        *size = el + ln;
        return o;
    }
    return NULL;
}

/* .mcd collision: a list of oriented boxes {centre xyz, rotation quaternion xyzw, size, offset of the next box
 * (0 = last)} starting at 0x10. The sizes are full lengths stored in (x, up, y) order (Havok's y-up axes): with
 * that reading the boxes of the doors and the door frame match their meshes' bounds to 0.03. Each box is added
 * as 12 outward-facing triangles, transformed by M (row vectors). */
/* csum / vol: volume-weighted box centre */
typedef struct {
    float *tri;
    uint32_t ntri, boxes;
    float csum[3], vol;
} TriList;
static void add_boxes(TriList *st, const uint8_t *b, uint32_t size, const float M[16]) {
    static const uint8_t face[6][4] = { { 0, 2, 3, 1 }, { 4, 5, 7, 6 }, { 0, 1, 5, 4 },
                                        { 2, 6, 7, 3 }, { 0, 4, 6, 2 }, { 1, 3, 7, 5 } };
    for (uint32_t p = 0x10, guard = 0; p && p + 44 <= size && guard < 64; guard++) {
        float v[10];
        memcpy(v, b + p, 40);
        uint32_t next = rd32(b + p + 40);
        float x = v[3], y = v[4], z = v[5], w = v[6];
        float R[9] = { 1 - 2 * (y * y + z * z), 2 * (x * y - z * w),     2 * (x * z + y * w),
                       2 * (x * y + z * w),     1 - 2 * (x * x + z * z), 2 * (y * z - x * w),
                       2 * (x * z - y * w),     2 * (y * z + x * w),     1 - 2 * (x * x + y * y) };
        float hs[3] = { v[7] * 0.5f, v[9] * 0.5f, v[8] * 0.5f }, cw[8][3];
        for (int k = 0; k < 8; k++) {
            float l[3] = { (k & 1 ? 1 : -1) * hs[0], (k & 2 ? 1 : -1) * hs[1], (k & 4 ? 1 : -1) * hs[2] }, o[3];
            for (int a = 0; a < 3; a++) o[a] = R[a * 3] * l[0] + R[a * 3 + 1] * l[1] + R[a * 3 + 2] * l[2] + v[a];
            for (int a = 0; a < 3; a++) cw[k][a] = o[0] * M[a] + o[1] * M[4 + a] + o[2] * M[8 + a] + M[12 + a];
        }
        float *grown = realloc(st->tri, (st->ntri + 12) * 9 * sizeof(float));
        if (!grown) return;
        st->tri = grown;
        for (int f = 0; f < 6; f++) {
            const uint8_t *q = face[f];
            int t[2][3] = { { q[0], q[1], q[2] }, { q[0], q[2], q[3] } };
            for (int k = 0; k < 2; k++, st->ntri++)
                for (int vv = 0; vv < 3; vv++) memcpy(st->tri + st->ntri * 9 + vv * 3, cw[t[k][vv]], 12);
        }
        st->boxes++;
        { /* the box's centre (in M's space) weighted by its volume: setShapeVolumeMassProperties */
            float cc[3], vol = 8.0f * hs[0] * hs[1] * hs[2];
            for (int a = 0; a < 3; a++) cc[a] = v[0] * M[a] + v[1] * M[4 + a] + v[2] * M[8 + a] + M[12 + a];
            if (vol <= 0.0f) vol = 1e-6f;
            for (int a = 0; a < 3; a++) st->csum[a] += cc[a] * vol;
            st->vol += vol;
        }
        p = next;
    }
}

/* the .mcd's bytes for the part's Havok body (its box, capsule and sphere lists) */
static uint8_t *mcd_bytes(const Viv *lv, const char *mcd, uint32_t *size) {
    const VivEntry *e = viv_find(lv, mcd);
    uint8_t *b = e && e->size >= 0x10 ? viv_read(lv, e) : NULL;
    *size = b ? e->size : 0;
    return b;
}
/* a part that never moves: its keyframed body for the object's lifetime (the level's); layer: the owner's filter
 * (a CStaticObj's: 1, -- every placed static is its spawner's; a composite's bone
 * proxy +0x120: 1) */
static void hk_static_part(const Viv *lv, const char *mcd, const float M[16], uint32_t layer) {
    uint32_t sz = 0;
    uint8_t *b = mcd_bytes(lv, mcd, &sz);
    if (b) hk_keyed_body_create(M, b, sz, layer);
    free(b);
}
static void add_collision(TriList *st, const Viv *lv, const char *mcd, const float M[16]) {
    const VivEntry *e = viv_find(lv, mcd);
    uint8_t *b = e ? viv_read(lv, e) : NULL;
    if (b && e->size >= 0x10 && rd32(b) == 0x10) add_boxes(st, b, e->size, M);
    free(b);
}

static void mat_mul(const float A[16], const float B[16], float R[16]) { /* R = A x B (row vectors) */
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += A[r * 4 + k] * B[k * 4 + c];
            R[r * 4 + c] = s;
        }
}

/* the .crp a placed instance builds: its ChildType, either a .crp path or the name of a *Def instance whose
 * ChildType is one */
static const char *instance_crp(const Bpd *b, const BpdObject *o, int depth) {
    const void *f = bpd_field(b, o, "ChildType");
    if (!f || depth > 3) return NULL;
    uint32_t si;
    memcpy(&si, f, 4);
    if (!si || si >= b->nstr) return NULL;
    const char *s = b->strs[si];
    size_t l = strlen(s);
    if (l > 4 && !strcasecmp(s + l - 4, ".crp")) return s;
    const BpdObject *d = bpd_by_name(b, s); /* (the first instance of that name) */
    return d ? instance_crp(b, d, depth + 1) : NULL;
}

/* ------------------------------------------------------------------ runtime objects */
typedef struct {
    /* bone-local copies; lu: its light unit */
    uint32_t first, count;
    int joint;
    float **base, **benv;
    int lu;
    float M0[16]; /* the matrix the load posed its meshes with (add_part_b: eagl_cpt_transform) */
    uint8_t gone; /* its bone proxy's mesh destroyed by a child-type swap */
    /* destroyed by the damage (0) / death (1) state's child type: its bone is a joint of
       the type's skeleton (DoSwapMesh walks the new skeleton's joints) */
    uint8_t swap[2];
    /* 0: the composite's own mesh; 1 / 2: the damage / death type's mesh on that bone,
       hidden (pend = from) until its swap */
    uint8_t from, pend;
} ObjPart;
/* a collision part: in the game a keyframed rigid body per part (the .mcd's list shape,
 * motion type 6), driven each update to its bone by hkKeyFrameUtility::applyHardKeyFrame: v = (target centre of mass -
 * current) / dt, w from the rotation's change / dt */
typedef struct {
    /* body: CollMotion index (~0: none) */
    int joint;
    TriList t;
    float com[3];
    float Mprev[16];
    int have_prev;
    uint32_t body;
    /* the part's keyframed Havok body (eagl_hk.c) and its .mcd */
    int hk;
    uint8_t *mcd;
    uint32_t mcdsz;
    uint8_t off; /* not in the world (an inactive damage-state collision set) */
    uint8_t dyn; /* hk is a dynamic body (the composite's ragdoll) */
    /* its bone proxy's own filter +0x120 is 0xff (SpinComponent's Enter: the spinning joint's proxy): its body
     * keeps filter 0xff (pairs with nothing) and its triangles are out; the original lets only a 3 (EnterRagdoll)
     * replace it
     */
    uint8_t nocoll;
    /* joint -1 with its triangles in the object's space (a mover moves the whole object) */
    uint8_t local;
    /* GERA's triangles of a CharacterProxy box (in its phantom's space, the object's PW) */
    uint8_t phx;
} ObjColl;

enum { CTL_NONE, CTL_DOOR, CTL_SAC };
enum { DOOR_CLOSED, DOOR_OPENING, DOOR_OPEN, DOOR_CLOSING };
static const char *const DOOR_STATE[4] = { "Closed", "Opening", "Open", "Closing" };
enum { D_STAYOPEN, D_STAYCLOSED, D_OPEN, D_CLOSE };

typedef struct { /* an animation request: a flattened .aso entry and where it is */
    EaglAsoEntry e;
    int step, active, done, told;
    EaglPlayback pb;
    char name[64];
} Request;
typedef struct { /* one SkeletalAnimationComponent instance */
    EaglAsoEntry idle, work;
    int has_idle, has_work, work_on;
    char iname[48], wname[48];
    int interruptible, suicide_done, working;
    uint32_t start_crc;
    /* +0x50 / +0x54: the work animation is the last one it asked for (leaves them
     * at its end), the state the checkpoint keeps */
    int played;
} ObjSac;

typedef struct {
    char name[64];
    float W[16];
    uint8_t *skelbuf;
    EaglSkel skel;
    ObjPart *part;
    int npart;
    ObjColl *coll;
    int ncoll;
    EaglJointPose *pose;
    float (*Wj)[16], (*last)[16];
    int ctl;
    /* BasicDoor (states...) */
    int state, locked, start_locked, start_opened, on_player, inside, players, first;
    /* NPC occupancy: OpenOnNPCProximity (+0x105), the count (+0xd8), the NPCs inside the volume (the proximity
     * manager's membership) */
    int on_npc, npcs;
    EaglPtrSet nin;
    /* the object entities inside (eagl_objects_npc_entities' keys): never counted */
    EaglKeySet oin;
    EaglVolume vol;
    EaglAsoEntry anim[4];
    int has[4];
    char aname[4][48];
    /* SkeletalAnimationComponents: every one bound to the definition, each its own instance with its own
     * start message, working flag and save event, all playing on the object's one animation component */
    ObjSac *sac;
    int nsac;
    /* an AttachObjectComponent's attachment: the parent object and its joint (-1: the object
     * itself), -1 none */
    int att_par, att_joint;
    int gag, gagwait; /* a GagDirectorComponent binds to its definition; its animation is awaited (0x17c) */
    Request req;
    /* lifetime (the level script's spawner) and messages */
    uint32_t inst;
    int alive;
    uint32_t lock_crc, unlock_crc;
    /* (GERA: times made alive: a new composite and its components) */
    uint32_t lives;
    /* a TweakableExplodingMech's static object (the mechanic: CStaticObj) or its
     * destroyed-state object: the levelfile.lfc Mesh list's models are its damage states (the render node's +0x184,
     * part k = model k), the Collision list's sets their bodies (coll k = set k, the last entry the model box
     * for a state without a set); filt = the object's collision filter (+0x130: 1 at creation, 0xff
     * none); vis = (+0x138 bit 0); twin = the ChildTypeDestroyed object made in its place,
     * twin_of the reverse; mbox = model 0's local box */
    int mech, nmodel, model, ncset, cset, vis, twin, twin_of;
    uint32_t filt;
    float mbox[2][3];
    /* AIObstacleAvoid (the static object's +0x1bd) and the object's radius (+0x1b0) */
    int avoid;
    float avoid_r;
    /* the vehicle components (turrets, hard points: eagl_vehicle.c): the parts move with the joint controller, which
     * modifies the evaluated pose (base: the animation's or the rest pose, kept so the rotation is applied once) */
    int vehc;
    EaglJointPose *base;
    int32_t *par;
    uint8_t vaiwait; /* the vehicle AI's animation: its listener told when it ends (eagl_objects_vai_play) */
    /* a composite: its bone proxies' filter at creation (+0x120: 1, 0x31 with a VehicleAIComponent or a
     * turret), its child types' swaps, the ragdoll (SCO +0x1ec: EnterRagdoll):
     * the joints the bodies move (over: every proxy but JO_character_root's is detached), the bodies' energy */
    uint32_t filt0;
    uint8_t has_swap[2], ragdoll;
    uint8_t *over;
    float rag_energy;
    /* the child types' skeletons (DoSwapMesh's: the composite's skeleton becomes the type's); kept for the
     * object's life (a playback may still point into the one it replaced), skel_own the composite's own; skel_cur -1:
     * the own one in skel, 0 / 1: the damage / death type's */
    EaglSkel skel_own, skel_alt[2];
    uint8_t *skelbuf_alt[2];
    uint8_t has_skel_alt[2];
    int8_t skel_cur;
    /* an AnimatedCameraMech's object: its .mvd on the mover (+0x150), the .fvd, and W changed by the mover (the
     * parts re-posed from their model-space copies at the next update); amm: an AnimatedMovingMech's object with its
     * definition's Motion (the lfc STATICOBJECT's, -> the record's +0x28, on the mover at creation);
     * mvr: either (the mover drives the whole object: model-space parts, collision with local) */
    /* W0: as placed */
    int acm, amm, mvr, has_mvd, wmoved;
    EaglMvd mvd;
    EaglMover mv;
    uint8_t *fvd;
    uint32_t fvd_n;
    float W0[16];
    /* a CharacterProxy object (with the instance's CharacterProxy): no rigid body, a box phantom with a
     * character proxy (+0xe4) instead: half extents phalf (the model box's half axes' lengths, 0.1 for none), at the
     * translation + the box centre pcen (not rotated), the placed rows (PW: the phantom's frame); the mover moves only
     * the translation; kills: KillsOnImpact; px: the proxy (fresh: made again at the next query) */
    int cproxy, px_fresh;
    uint8_t ckills;
    float pcen[3], phalf[3], PW[16];
    HkpProxy *px;
    /* +0x168: the last play's kill credit (1 + a player's index, 0 none) */
    int credit;
    /* a composite's CanMove (every bone proxy's +0x125 = the instance's CanMove, 0 when the field
     * is missing): its proxies' proximity entities (type 0) are updated */
    uint8_t can_move;
    /* a composite's joints carrying a mesh part (forces their update) */
    uint8_t meshj_n;
    uint16_t *meshj;
    uint32_t prox_lives; /* the lives its proximity entities were last made for (the creation update) */
    uint8_t spawned;     /* a spawner-built static */
    uint8_t camrig;      /* an AnimatedCameraMech's object: never drawn */
} Obj;

typedef struct {
    char name[96];
    uint8_t *b;
    uint32_t size;
} AsoFile;
typedef struct {
    const char *ref;
    EaglAsoEntry e;
    int have;
    char name[64];
} GagAnim; /* Action_PlayAnimation refs */
struct EaglObjWorld {
    Obj *o;
    int n, cap;
    /* GERA: per mesh of the slot, the matrix its vertices were last posed with (repose; identity until then),
     * and the meshes drawn on the GPU from their bone-local vertices with that matrix (eagl_objects_set_gpu): repose
     * keeps their matrix and leaves their vertices (and their dirty flag) alone */
    float (*mm)[16];
    uint8_t *gpu;
    uint32_t nmm;
    uint8_t *bankbuf;
    EaglAnimBank bank;
    int have_bank;
    AsoFile *aso;
    int naso;
    float *dyn;
    uint32_t ndyn;
    int *dynobj, *dynjoint; /* per moving triangle: its object and bone (-1: none) */
    int *dyncoll;           /* per moving triangle: its object's collision part (coll index) */
    uint32_t *dynbody;      /* per moving triangle: its body id (0x40000000 | index into mot) */
    uint32_t *dynfilt;      /* per moving triangle: its object's collision filter */
    /* the collision parts' keyframed motion, one per ObjColl */
    CollMotion *mot;
    uint32_t nmot;
    /* the objects with no Obj that hold proximity entities, fixed (eagl_objects_npc_entities):
     * the baked composites' bones and the spawner-built statics GERA bakes; sbone 4 floats
     * each: the position and 1.0 when updated every pass (a CanMove bone), 0 a bone made
     * once (the creation update), 2 a static made once */
    float *sbone;
    int nsbone;
    int sbone_done; /* the creation update of the fixed ones was fed */
    uint32_t dynver;
    int rebuild;
    /* GERA: dyn_rebuild's last layout, one entry per collision part with triangles in the list, in list
     * order: what decided its place and its fields, and the matrix its triangles were transformed with (lay_ok 0:
     * none; the next rebuild is a full one) */
    struct DynLay {
        int obj, coll, joint;
        const float *tri;
        uint32_t ntri, filt, body, first;
        float M[16];
        /* stamp: dynver when its triangles were last written */
        uint32_t stamp;
    } *lay;
    int nlay, caplay, lay_ok;
    uint32_t lay_gen; /* dynver of the full rebuild that made the layout */
    int rebuild_mat;  /* a rebuild for moved matrices only (a proxy mover's PW): dyn_update may serve it */
    uint8_t *hidden;
    uint32_t nmesh;
    EaglObjHook hook;
    void *hctx;
    EaglObjEvHook evhook;
    void *evctx;
    /* this step's NPCs for the doors' proximity (eagl_objects_set_npcs): id, position, alive (the AI's health > 0),
     * knocked back (AI mode 5: send nothing) */
    const void **nid;
    float *npos;
    uint8_t *nalive, *nknock;
    int nn, capn;
    /* the last eagl_objects_npc_entities, for the doors */
    uint32_t *okey;
    float *opos;
    uint8_t *oupd;
    int on, capo;
    GagAnim *ganim;
    int nganim;
    void (*vahook)(void *ctx, int obj);
    void *vactx;
    /* the light units (placed-object lighting) */
    EaglObjLight *lu;
    int nlu, caplu;
    int32_t *meshlu;
    const Viv *lv; /* only while loading */
    int (*posehook)(void *ctx, int obj, EaglJointPose *pose, float dt);
    void *phctx;
    int (*msghook)(void *ctx, int obj, uint32_t crc);
    void *mhctx;
    /* the animation events' telegrams */
    void (*telhook)(void *ctx, int obj, int id);
    void *thctx;
    /* the AIObstacleAvoid objects, by index (the world list +0xfc keeps creation order) */
    int *avoid;
    int navoid, capavoid;
    /* GERA: per object, 1 when eagl_objects_update's pose loop must visit it; 0 (asleep) when that visit is
     * a no-op (obj_quiet). Set after each visit; every change from outside the loop to what obj_quiet reads (or to the
     * pose, the skeleton, Wj or last) wakes the object (wake). nawake != n: not made yet (every object visited) */
    uint8_t *awake;
    int nawake;
    /* GERA: per object, what still has to look at it: DIRT_KF keyframe, DIRT_ENT eagl_objects_npc_entities. Both
     * set by touch(): every visit of the pose loop, every wake, an attachment's move, a part's new body. Each pass
     * clears its own once the object's next visit would change nothing. NULL: everything visited. entn / ento: the
     * object's entities in okey / opos / oupd (its first, their number); ent_ok: those hold them all */
    uint8_t *dirt;
    int ndirt, ent_ok;
    uint16_t *entn;
    int *ento;
    int att_any; /* an object may have an attachment (att_par >= 0): the attachments' pass runs */
};
/* GERA: an object's visit in eagl_objects_update's pose loop does nothing when, right after its last
 * visit (repose: Wj = FK(skeleton, pose), last = Wj), nothing has changed: no door (door_update reads the player and
 * the NPCs every frame), no SkeletalAnimationComponent start pending (first), no request being played (req_update
 * works only on active && !told), no joint controller (the hook runs every frame), no moving mover, no ragdoll, no
 * matrix moved (wmoved). Then req_update returns 0, nothing else runs, and repose's FK gives the same Wj, equal to
 * last, so no part is re-posed (a part off a bone only with force, from wmoved). A dead object's visit is a no-op. */
static int obj_quiet(const EaglObjWorld *w, const Obj *o) {
    if (!o->alive) return 1;
    return o->ctl != CTL_DOOR && !(o->ctl == CTL_SAC && o->first) && !(o->req.active && !o->req.told) &&
           !(o->vehc && w->posehook && o->skel.n) && !(o->mvr && o->mv.moving) && !o->ragdoll && !o->wmoved;
}
enum { DIRT_KF = 1, DIRT_ENT = 2 };
static void touch(EaglObjWorld *w, const Obj *o) {
    int i = (int)(o - w->o);
    if (w->dirt && i >= 0 && i < w->ndirt) w->dirt[i] = DIRT_KF | DIRT_ENT;
}
/* the flags made (everything to visit) once the list is complete; 0: none */
static int dirt_ready(EaglObjWorld *w) {
    if (w->dirt && w->ndirt == w->n) return 1;
    free(w->dirt);
    free(w->entn);
    free(w->ento);
    size_t n = w->n > 0 ? (size_t)w->n : 1;
    w->dirt = malloc(n);
    w->entn = calloc(n, sizeof(*w->entn));
    w->ento = calloc(n, sizeof(*w->ento));
    w->ndirt = w->n;
    w->ent_ok = 0;
    if (!w->dirt || !w->entn || !w->ento) {
        free(w->dirt);
        free(w->entn);
        free(w->ento);
        w->dirt = NULL;
        w->entn = NULL;
        w->ento = NULL;
        return 0;
    }
    memset(w->dirt, DIRT_KF | DIRT_ENT, n);
    return 1;
}
static void wake(EaglObjWorld *w, const Obj *o) {
    int i = (int)(o - w->o);
    touch(w, o);
    if (w->awake && i >= 0 && i < w->nawake) w->awake[i] = 1;
}
static void wake_all(EaglObjWorld *w) {
    if (w->awake && w->nawake > 0) memset(w->awake, 1, (size_t)w->nawake);
    if (w->dirt && w->ndirt > 0) memset(w->dirt, DIRT_KF | DIRT_ENT, (size_t)w->ndirt);
}
#ifdef GERA_PROF
/* the asleep objects as their visit would find them: quiet, and FK(skeleton, pose) == Wj == last (0: as expected) */
static int sleep_differs(EaglObjWorld *w, const Obj *o) {
    if (!o->alive) return 0;
    if (!obj_quiet(w, o)) return 1;
    if (!o->skel.n) return 0;
    static float (*S)[16];
    static uint32_t ns;
    if (ns < o->skel.n) {
        float (*t)[16] = realloc(S, o->skel.n * 64);
        if (!t) return 0;
        S = t;
        ns = o->skel.n;
    }
    eagl_skel_fk(&o->skel, o->pose, S);
    return memcmp(S, o->Wj, o->skel.n * 64) || memcmp(o->Wj, o->last, o->skel.n * 64);
}
#endif
static int add_light(EaglObjWorld *w, const float M[16], uint32_t first, uint32_t count, int lit, int cache, int obj,
                     int dynamic, uint32_t inst) {
    if (w->nlu == w->caplu) {
        int nc = w->caplu ? w->caplu * 2 : 64;
        EaglObjLight *n = realloc(w->lu, nc * sizeof(EaglObjLight));
        if (!n) return -1;
        w->lu = n;
        w->caplu = nc;
    }
    EaglObjLight *u = &w->lu[w->nlu];
    memset(u, 0, sizeof(*u));
    memcpy(u->M, M, 64);
    u->first = first;
    u->count = count;
    u->lit = lit;
    u->cache = cache;
    u->obj = obj;
    u->dynamic = dynamic;
    u->inst = inst;
    return w->nlu++;
}
/* the record value of an int attribute of object i, or d */
static int lfc_attr_int(const Lfc *l, int i, const char *name, int d) {
    uint32_t tab = rd32(l->d + 12), h = eagl_crc32(name);
    const uint8_t *o = l->d + tab + 12 * i;
    uint32_t na = rd32(o + 4), off = rd32(o + 8);
    for (uint32_t a = 0; a < na; a++) {
        uint32_t ro = rd32(l->d + off + 4 * a);
        if (ro + 16 > l->size || rd32(l->d + ro) != h) continue;
        return (int)rd32(l->d + ro + 12);
    }
    return d;
}
static void emit(EaglObjWorld *w, Obj *o, int ev) {
    if (w->hook) w->hook(w->hctx, (int)(o - w->o), ev);
}

static const VivEntry *viv_find_ci(const Viv *v, const char *name) {
    for (uint32_t i = 0; i < v->count; i++)
        if (!strcasecmp(v->entries[i].name, name)) return &v->entries[i];
    return NULL;
}
/* an AnimatedCameraMech's AnmFile with its extension replaced by ".mvd" (the object's motion) and
 * ".fvd" (the camera's FOV track); the files sit in level.viv under their base names */
static void load_motion(Obj *ob, const Viv *lv, const Bpd *bpd, const BpdObject *o) {
    memcpy(ob->W0, ob->W, 64);
    const char *a = bpd_get_str(bpd, o, "AnmFile"), *bn = a;
    for (const char *p = a; *p; p++)
        if (*p == '\\' || *p == '/') bn = p + 1;
    char base[96];
    snprintf(base, sizeof(base), "%s", bn);
    char *dot = strrchr(base, '.');
    if (dot) *dot = 0;
    char f[112];
    snprintf(f, sizeof(f), "%s.mvd", base);
    const VivEntry *e = base[0] ? viv_find_ci(lv, f) : NULL;
    uint8_t *b = e ? viv_read(lv, e) : NULL;
    ob->has_mvd = b && !eagl_mvd_load(&ob->mvd, b, e->size);
    free(b);
    snprintf(f, sizeof(f), "%s.fvd", base);
    e = base[0] ? viv_find_ci(lv, f) : NULL;
    if (e && (ob->fvd = viv_read(lv, e)) != NULL) ob->fvd_n = e->size;
    eagl_mover_set(&ob->mv, ob->has_mvd ? &ob->mvd : NULL);
    eagl_mover_place(&ob->mv, ob->W);
}

/* an AnimatedMovingMech's motion: its definition's lfc STATICOBJECT Motion (the .mvd by name, kept in the record's
 * +0x28; every object made from it gets a mover with it), the mover's base its placement */
static void load_def_motion(Obj *ob, const Viv *lv, const char *motion) {
    memcpy(ob->W0, ob->W, 64);
    const char *bn = motion;
    for (const char *p = motion; *p; p++)
        if (*p == '\\' || *p == '/') bn = p + 1;
    const VivEntry *e = bn[0] ? viv_find_ci(lv, bn) : NULL;
    uint8_t *b = e ? viv_read(lv, e) : NULL;
    ob->has_mvd = b && !eagl_mvd_load(&ob->mvd, b, e->size);
    free(b);
    eagl_mover_set(&ob->mv, ob->has_mvd ? &ob->mvd : NULL);
    eagl_mover_place(&ob->mv, ob->W);
}

/* "path/file:Entry" (bpd animation reference) -> the entry of file.aso in level.viv */
static int aso_lookup(EaglObjWorld *w, const char *ref, EaglAsoEntry *e) {
    const char *colon = strrchr(ref, ':');
    if (!colon) return -1;
    const char *base = ref;
    for (const char *p = ref; p < colon; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    char fn[96];
    snprintf(fn, sizeof(fn), "%.*s.aso", (int)(colon - base), base);
    AsoFile *f = NULL;
    for (int i = 0; i < w->naso; i++)
        if (!strcasecmp(w->aso[i].name, fn)) f = &w->aso[i];
    if (!f) {
        const VivEntry *ve = viv_find_ci(w->lv, fn);
        if (!ve) return -2;
        AsoFile *g = realloc(w->aso, (w->naso + 1) * sizeof(AsoFile));
        if (!g) return -3;
        w->aso = g;
        f = &w->aso[w->naso++];
        snprintf(f->name, sizeof(f->name), "%s", fn);
        f->b = viv_read(w->lv, ve);
        f->size = f->b ? ve->size : 0;
    }
    return f->b ? eagl_aso_entry(f->b, f->size, colon + 1, e) : -4;
}

/* start the step at r->step (anim: a Playback with loops picked in [min, max] as; message: passes) */
static void req_step(EaglObjWorld *w, Obj *o, Request *r) {
    while (r->step < r->e.n) {
        EaglAsoStep *s = &r->e.step[r->step];
        if (s->message) {
            r->step++;
            continue;
        } /* MessageOperation: nobody listens yet */
        uint32_t a = w->have_bank ? eagl_bank_find(&w->bank, s->anim) : 0;
        int loops = s->lmin + (s->lmax > s->lmin ? rand() % (s->lmax - s->lmin + 1) : 0);
        eagl_play_stop(&r->pb);
        if (a && !eagl_play_start(&r->pb, &w->bank, a, &o->skel, s->start, loops)) {
            eagl_play_set_events(&r->pb, s->ev, s->nev);
            return;
        }
        r->step++; /* animation missing: skip it */
    }
    r->done = 1;
}
static void request(EaglObjWorld *w, Obj *o, const EaglAsoEntry *e, int have, const char *name) {
    Request *r = &o->req;
    /* (GERA: a new request; the asleep objects, eagl_objects_update) */
    wake(w, o);
    eagl_play_stop(&r->pb);
    memset(r, 0, sizeof(*r));
    snprintf(r->name, sizeof(r->name), "%s", name);
    if (!have) {
        r->done = 1;
        return;
    }
    r->e = *e;
    r->active = 1;
    req_step(w, o, r);
}
/* resolve a .bpd animation reference ("path/file:Entry") while level.viv is open */
static uint32_t g_missing_anims;
static int resolve(EaglObjWorld *w, const char *ref, EaglAsoEntry *e, char *name, size_t nsize) {
    const char *colon = strrchr(ref, ':');
    snprintf(name, nsize, "%s", colon ? colon + 1 : ref);
    if (!ref[0] || aso_lookup(w, ref, e)) return 0;
    for (int i = 0; i < e->n; i++)
        if (!e->step[i].message && !(w->have_bank && eagl_bank_find(&w->bank, e->step[i].anim))) g_missing_anims++;
    return 1;
}
/* the animation's timed events go to the object's owner */
typedef struct {
    EaglObjWorld *w;
    int obj;
} EvCtx;
static void req_event(void *ctx, int type, uint32_t value) {
    EvCtx *c = ctx;
    /* 0xcb2f / 0xcb30 send the owner the telegram 0x79 / 0x7a {sender: the owner's, no payload}
     * delivered: its target (a composite's: the bus listener +0xec, to every
     * component), then the same on each child (+0x1c, siblings +0x24; no campaign object is attached to one of the
     * composites whose animations have these events). Only KillOnImpactComponent's map takes them. */
    if ((type == 0xcb2f || type == 0xcb30) && c->w->telhook)
        c->w->telhook(c->w->thctx, c->obj, type == 0xcb2f ? 0x79 : 0x7a);
    if (c->w->evhook) c->w->evhook(c->w->evctx, c->obj, type, value);
}
/* advance the request; returns 1 when it completed during this step */
static int req_update(EaglObjWorld *w, Obj *o, float dt) {
    Request *r = &o->req;
    if (!r->active || r->told) return 0;
    if (!r->done) {
        eagl_play_advance(&r->pb, dt);
        EvCtx c = { w, (int)(o - w->o) };
        eagl_play_events(&r->pb, req_event, &c); /* at the end of Advance */
        eagl_play_evaluate(&r->pb, o->pose);
        if (eagl_play_done(&r->pb)) {
            r->step++;
            req_step(w, o, r);
        }
    }
    if (r->done) {
        r->told = 1;
        return 1;
    }
    return 0;
}

/* ---- BasicDoor */
static int door_volume(const Obj *o, const float p[3]) { /* in the door's frame */
    return eagl_volume_contains(&o->vol, o->W + 12, o->W, 4, p);
}
static void door_enter(EaglObjWorld *w, Obj *o, int s) {
    o->state = s;
    if (s == DOOR_OPENING) emit(w, o, EAGL_EV_DOOR_OPEN);  /* OnDoorOpen, then OpenAnimation */
    if (s == DOOR_CLOSING) emit(w, o, EAGL_EV_DOOR_CLOSE); /* OnDoorClose, then CloseAnimation */
    if (s == DOOR_OPEN) emit(w, o, EAGL_EV_DOOR_OPENED);
    if (s == DOOR_CLOSED) emit(w, o, EAGL_EV_DOOR_CLOSED);
    int a = s == DOOR_CLOSED ? D_STAYCLOSED : s == DOOR_OPEN ? D_STAYOPEN : s == DOOR_OPENING ? D_OPEN : D_CLOSE;
    request(w, o, &o->anim[a], o->has[a], o->aname[a]);
}
/* the NPCs' proximity telegrams (the manager: enter 0x15e / exit 0x15f, none while the AI is
 * in mode 5, CKnockBackState). Root 0x15e / 0x15f: with OpenOnNPCProximity and the NPC alive (its
 * AI's > 0: health) the count +0xd8 goes up / down (not below 0); the Closed state's 0x15e then opens
 * when unlocked and +0xd8 != 0, the Open state's 0x15f closes when +0xd8 and +0xd4 are both 0. */
static void door_npcs(EaglObjWorld *w, Obj *o) {
    /* gone from the world (destroyed): out silently (IDied counted it) */
    for (int k = 0; k < o->nin.n;) {
        int j = 0;
        while (j < w->nn && w->nid[j] != o->nin.v[k]) j++;
        if (j == w->nn) {
            eagl_ptrset_remove_at(&o->nin, k);
            continue;
        }
        k++;
    }
    for (int j = 0; j < w->nn; j++) {
        int in = door_volume(o, w->npos + 3 * j), k = eagl_ptrset_find(&o->nin, w->nid[j]);
        if (in == (k >= 0)) continue;
        if (in)
            eagl_ptrset_add(&o->nin, w->nid[j]); /* (counted even when the list could not grow) */
        else
            eagl_ptrset_remove_at(&o->nin, k);
        if (w->nknock[j]) continue; /* AI mode 5 sends nothing */
        if (in) {
            if (o->on_npc && w->nalive[j]) o->npcs++;
            if (o->state == DOOR_CLOSED && !o->locked && o->npcs) door_enter(w, o, DOOR_OPENING);
        } else {
            if (o->on_npc && w->nalive[j] && --o->npcs < 0) o->npcs = 0;
            if (o->state == DOOR_OPEN && !o->npcs && !o->players) door_enter(w, o, DOOR_CLOSING);
        }
    }
}
/* the object entities' 0x15e / 0x15f (a composite's bones, a mech; eagl_objects_npc_entities): the root's count
 * needs a sender whose chain ends in an AI and never takes an object
 * (a bone's telegram +8 is 0; a static's are 0), but the states' own rows run after it whoever
 * sent it: Closed opens when unlocked (+0xdc) and +0xd8 != 0, Open closes when +0xd8 == 0 and
 * +0xd4 == 0 -- the same state tests as door_npcs' */
static void door_objs(EaglObjWorld *w, Obj *o) {
    for (int k = 0; k < o->oin.n;) { /* gone or re-made: out silently */
        int j = 0;
        while (j < w->on && w->okey[j] != o->oin.v[k]) j++;
        if (j == w->on || (w->oupd[j] & 2)) {
            eagl_keyset_remove_at(&o->oin, k);
            continue;
        }
        k++;
    }
    for (int j = 0; j < w->on; j++) {
        if (!(w->oupd[j] & 1)) continue;
        int in = door_volume(o, w->opos + 3 * j), k = eagl_keyset_find(&o->oin, w->okey[j]);
        if (in == (k >= 0)) continue;
        int t2 = (w->oupd[j] & EAGL_ENT_TYPE2) != 0; /* 0x247 / 0x248: no door row */
        if (in) {
            if (!eagl_keyset_add(&o->oin, w->okey[j])) continue;
            if (!t2 && o->state == DOOR_CLOSED && !o->locked && o->npcs) door_enter(w, o, DOOR_OPENING);
        } else {
            eagl_keyset_remove_at(&o->oin, k);
            if (!t2 && o->state == DOOR_OPEN && !o->npcs && !o->players) door_enter(w, o, DOOR_CLOSING);
        }
    }
}
static void door_update(EaglObjWorld *w, Obj *o, const float player[3]) {
    int in = player ? door_volume(o, player) : 0;
    if (o->first) { /* counts who is inside; the original picks the first state */
        /* the constructor counts the players in the volume (+0xd4, whatever OpenOnPlayerProximity) and the
         * characters (+0xd8: with, any character, alive or not); the start opens when
         * (OpenOnPlayerProximity and +0xd4) or (OpenOnNPCProximity and +0xd8), unless locked */
        o->first = 0;
        o->inside = in;
        o->players = in;
        o->npcs = 0;
        o->nin.n = 0;
        for (int j = 0; j < w->nn; j++)
            if (door_volume(o, w->npos + 3 * j)) {
                o->npcs++;
                eagl_ptrset_add(&o->nin, w->nid[j]);
            }
        int occ = (o->on_player && o->players) || (o->on_npc && o->npcs);
        door_enter(w, o, o->start_opened ? DOOR_OPEN : (occ && !o->locked) ? DOOR_OPENING : DOOR_CLOSED);
        return;
    }
    if (in && !o->inside) { /* player enter (OnPlayerEnter), then the Closed state's */
        o->inside = 1;
        emit(w, o, EAGL_EV_PLAYER_ENTER);
        if (o->on_player) o->players++;
        if (o->state == DOOR_CLOSED && !o->locked && o->players) door_enter(w, o, DOOR_OPENING);
    } else if (!in && o->inside) { /* player exit (OnPlayerExit), then the Open state's */
        o->inside = 0;
        emit(w, o, EAGL_EV_PLAYER_EXIT);
        if (--o->players < 0) o->players = 0;
        if (o->state == DOOR_OPEN && !o->npcs && !o->players) door_enter(w, o, DOOR_CLOSING);
    }
    door_npcs(w, o);
    door_objs(w, o);
}
static void door_anim_done(EaglObjWorld *w, Obj *o) {
    int occ = o->players || o->npcs;
    if (o->state == DOOR_OPENING)
        door_enter(w, o, !o->locked && occ ? DOOR_OPEN : DOOR_CLOSING);
    else if (o->state == DOOR_CLOSING)
        door_enter(w, o, !o->locked && occ ? DOOR_OPENING : DOOR_CLOSED);
}

/* the SkeletalAnimationComponents of a placed instance: every one whose ObjectDefBinding is the instance's definition
 * (ChildType), in .bpd order (the components of a definition are created one by one); without any, the
 * component just before the *Def (GERA's older lookup: components precede the *Def they belong to) */
static const BpdObject *instance_sac(const Bpd *b, const BpdObject *o);
static int instance_sacs(const Bpd *b, const BpdObject *o, const BpdObject **out, int max) {
    const void *f = bpd_field(b, o, "ChildType");
    uint32_t si;
    if (!f) return 0;
    memcpy(&si, f, 4);
    if (!si || si >= b->nstr) return 0;
    int n = 0;
    for (uint32_t i = 0; i < b->nobj && n < max; i++)
        if (!strcmp(b->obj[i].cls, "SkeletalAnimationComponent") &&
            !strcmp(bpd_get_str(b, &b->obj[i], "ObjectDefBinding"), b->strs[si]))
            out[n++] = &b->obj[i];
    if (!n) {
        const BpdObject *s1 = instance_sac(b, o);
        if (s1) out[n++] = s1;
    }
    return n;
}
static const BpdObject *instance_sac(const Bpd *b, const BpdObject *o) {
    const void *f = bpd_field(b, o, "ChildType");
    uint32_t si;
    if (!f) return NULL;
    memcpy(&si, f, 4);
    if (!si || si >= b->nstr) return NULL;
    for (uint32_t i = 0; i < b->nobj; i++) {
        if (strcmp(b->obj[i].name, b->strs[si])) continue;
        size_t l = strlen(b->obj[i].cls);
        if (l < 3 || strcmp(b->obj[i].cls + l - 3, "Def")) return NULL;
        for (uint32_t k = i; k-- > 0;) {
            size_t lk = strlen(b->obj[k].cls);
            if (lk > 3 && !strcmp(b->obj[k].cls + lk - 3, "Def")) break;
            if (!strcmp(b->obj[k].cls, "SkeletalAnimationComponent")) return &b->obj[k];
        }
        return NULL;
    }
    return NULL;
}

/* a GagDirectorComponent whose ObjectDefBinding is the instance's definition (ChildType): the component is
 * created with every object of that definition */
static int instance_gag(const Bpd *b, const BpdObject *o) {
    const char *ct = bpd_get_str(b, o, "ChildType");
    if (!ct[0]) return 0;
    for (uint32_t i = 0; i < b->nobj; i++)
        if (!strcmp(b->obj[i].cls, "GagDirectorComponent") &&
            !strcmp(bpd_get_str(b, &b->obj[i], "ObjectDefBinding"), ct))
            return 1;
    return 0;
}
/* the same for a ParticleComponent (created with the object's components): its systems hang off one of
 * the object's joints, so the object is kept with its pose */
static int instance_pcomp(const Bpd *b, const BpdObject *o) {
    const char *ct = bpd_get_str(b, o, "ChildType");
    if (!ct[0]) return 0;
    for (uint32_t i = 0; i < b->nobj; i++)
        if (!strcmp(b->obj[i].cls, "ParticleComponent") && !strcmp(bpd_get_str(b, &b->obj[i], "ObjectDefBinding"), ct))
            return 1;
    return 0;
}

/* the same for the vehicle components on its definition (VehicleWeaponTurretComponent, VehicleWeapon-
 * HardPointComponent, VehicleAIComponent): the turret's joint controller turns its parts, the vehicle
 * AI moves the whole composite (eagl_vehai.c); a VehicleAudioComponent takes the composite's messages too
 * (its DestructionMessage, eagl_vaudio.c) */
static int instance_vehc(const Bpd *b, const BpdObject *o) { /* 2: a turret or a vehicle AI (filter 0x31) */
    const char *ct = bpd_get_str(b, o, "ChildType");
    if (!ct[0]) return 0;
    int r = 0;
    for (uint32_t i = 0; i < b->nobj; i++) {
        const char *c = b->obj[i].cls;
        int t = !strcmp(c, "VehicleWeaponTurretComponent") || !strcmp(c, "VehicleAIComponent")         ? 2
                : !strcmp(c, "VehicleWeaponHardPointComponent") || !strcmp(c, "VehicleAudioComponent") ? 1
                                                                                                       : 0;
        if (t > r && !strcmp(bpd_get_str(b, &b->obj[i], "ObjectDefBinding"), ct)) r = t;
    }
    return r;
}
/* the same for a KillOnImpactComponent: its contacts come from the composite's part bodies (0x7b / 0x7c), so the
 * composite keeps its bodies as its own */
static int instance_koi(const Bpd *b, const BpdObject *o) {
    const char *ct = bpd_get_str(b, o, "ChildType");
    if (!ct[0]) return 0;
    for (uint32_t i = 0; i < b->nobj; i++)
        if (!strcmp(b->obj[i].cls, "KillOnImpactComponent") &&
            !strcmp(bpd_get_str(b, &b->obj[i], "ObjectDefBinding"), ct))
            return 1;
    return 0;
}
/* the composite's DestructableComponent, NULL none */
static const BpdObject *instance_destr(const Bpd *b, const BpdObject *o) {
    const char *ct = bpd_get_str(b, o, "ChildType");
    if (!ct[0]) return NULL;
    for (uint32_t i = 0; i < b->nobj; i++)
        if (!strcmp(b->obj[i].cls, "DestructableComponent") &&
            !strcmp(bpd_get_str(b, &b->obj[i], "ObjectDefBinding"), ct))
            return &b->obj[i];
    return NULL;
}

/* re-pose: forward kinematics, then every part / box whose bone matrix changed */
static uint32_t repose(EaglObjWorld *w, Obj *o, EaglCpt *out, uint8_t *dirty, int force) {
    if (o->skel.n) {
        if (o->ragdoll && o->over)
            eagl_skel_fk_over(&o->skel, o->pose, o->Wj, o->over); /* (ragdoll_pose set them) */
        else
            eagl_skel_fk(&o->skel, o->pose, o->Wj);
    }
    if (o->wmoved) {
        force = 1;
        o->wmoved = 0;
    } /* the mover moved the whole object */
    uint32_t n = 0;
    for (int i = 0; i < o->npart; i++) {
        ObjPart *pt = &o->part[i];
        if (!pt->base || (pt->joint < 0 && !force)) continue; /* static / unposed parts stay as loaded */
        if (pt->joint >= 0 && !force && !memcmp(o->Wj[pt->joint], o->last[pt->joint], 64)) continue;
        float M[16];
        if (pt->joint >= 0)
            mat_mul(o->Wj[pt->joint], o->W, M);
        else
            memcpy(M, o->W, 64);
        if (pt->lu >= 0 && pt->lu < w->nlu) {
            memcpy(w->lu[pt->lu].M, M, 64);
            w->lu[pt->lu].moved++;
        }
        for (uint32_t k = 0; k < pt->count; k++) {
            EaglCptMesh *m = &out->meshes[pt->first + k];
            uint32_t mi = pt->first + k;
            if (mi < w->nmm) {
                memcpy(w->mm[mi], M, 64);
                if (w->gpu && w->gpu[mi]) {
                    n++;
                    continue;
                } /* (drawn with the matrix: no vertices, no upload) */
            }
            for (int pass = 0; pass < 2; pass++) {
                float *src = pass ? pt->benv[k] : pt->base[k], *dst = pass ? m->envpos : m->pos;
                if (!src || !dst) continue;
                for (uint32_t v = 0; v < m->count; v++) {
                    const float *s = src + v * 3;
                    for (int a = 0; a < 3; a++)
                        dst[v * 3 + a] = s[0] * M[a] + s[1] * M[4 + a] + s[2] * M[8 + a] + M[12 + a];
                }
            }
            if (dirty) dirty[pt->first + k] = 1;
            n++;
        }
    }
    if (o->skel.n) memcpy(o->last, o->Wj, o->skel.n * 64);
    return n;
}

/* a collision part in the world: its object's filter is not 0xff (takes it out) and it is not an
 * inactive damage-state set */
static int coll_on(const Obj *o, int c) {
    return o->filt != 0xffu && !o->coll[c].off;
}
/* the part's body filter: the object's, or 0xff for a proxy taken out (nocoll) */
static uint32_t part_filt(const Obj *o, int c) {
    return o->coll[c].nocoll ? 0xffu : o->filt;
}
/* the part's triangles in the moving-triangle list (a 0xff proxy pairs with nothing: no ray meets it) */
static int coll_tris(const Obj *o, int c) {
    return coll_on(o, c) && !o->coll[c].nocoll;
}
/* a part's triangles to the world: its bone's matrix, the object's (local), or none (world-space triangles) */
static void coll_mat(const Obj *o, const ObjColl *k, float M[16]) {
    static const float I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    if (k->joint >= 0)
        mat_mul(o->Wj[k->joint], o->W, M);
    else
        memcpy(M, k->phx ? o->PW : k->local ? o->W : I, 64);
}
static void obj_vis(EaglObjWorld *w, const Obj *o);
/* GERA: the list as dyn_rebuild's full pass would make it, by redoing only the parts whose matrix changed:
 * when every part in the list is the same as at the last rebuild (same object and part in the same order, the same
 * triangles, filter, joint and body) each entry's fields and place are the same, and its 9 x ntri floats are a
 * function of its triangles and its matrix alone; a part whose matrix is bit for bit the same keeps its floats. Any
 * difference in the layout: 0, the full pass runs. (The callers' contract is kept: dynver changes, rebuild is 0.) */
static int dyn_update(EaglObjWorld *w) {
    if (!w->lay_ok || w->rebuild) return 0;
    int j = 0;
    for (int i = 0; i < w->n; i++) {
        const Obj *o = &w->o[i];
        if (!o->alive) continue;
        for (int c = 0; c < o->ncoll; c++) {
            if (!coll_tris(o, c)) continue;
            const ObjColl *k = &o->coll[c];
            if (j >= w->nlay) return 0;
            const struct DynLay *L = &w->lay[j++];
            if (L->obj != i || L->coll != c || L->tri != k->t.tri || L->ntri != k->t.ntri || L->filt != o->filt ||
                L->joint != k->joint || L->body != (0x40000000u | k->body))
                return 0;
        }
    }
    if (j != w->nlay) return 0;
    float *d = w->dyn;
    uint32_t v = w->dynver + 1; /* (the version this pass makes: the changed parts' stamp) */
    for (j = 0; j < w->nlay; j++) {
        struct DynLay *L = &w->lay[j];
        const Obj *o = &w->o[L->obj];
        float M[16];
        coll_mat(o, &o->coll[L->coll], M);
        if (!memcmp(M, L->M, 64)) continue;
        memcpy(L->M, M, 64);
        L->stamp = v;
        for (uint32_t t = 0; t < L->ntri; t++) {
            uint32_t e = L->first + t;
            for (int v = 0; v < 3; v++) {
                const float *s = L->tri + t * 9 + v * 3;
                for (int a = 0; a < 3; a++)
                    d[e * 9 + v * 3 + a] = s[0] * M[a] + s[1] * M[4 + a] + s[2] * M[8 + a] + M[12 + a];
            }
        }
    }
    w->dynver++;
    w->rebuild = 0;
    w->rebuild_mat = 0;
    return 1;
}
static void dyn_rebuild(EaglObjWorld *w) {
    if (dyn_update(w)) return;
    uint32_t n = 0;
    for (int i = 0; i < w->n; i++)
        if (w->o[i].alive)
            for (int c = 0; c < w->o[i].ncoll; c++)
                if (coll_tris(&w->o[i], c)) n += w->o[i].coll[c].t.ntri;
    float *d = realloc(w->dyn, (n ? n : 1) * 36);
    int *db = realloc(w->dynobj, (n ? n : 1) * sizeof(int)), *dj = realloc(w->dynjoint, (n ? n : 1) * sizeof(int));
    uint32_t *dbd = realloc(w->dynbody, (n ? n : 1) * sizeof(uint32_t)),
             *dft = realloc(w->dynfilt, (n ? n : 1) * sizeof(uint32_t));
    int *dc = realloc(w->dyncoll, (n ? n : 1) * sizeof(int));
    if (dc) w->dyncoll = dc;
    if (d) w->dyn = d;
    if (db) w->dynobj = db;
    if (dj) w->dynjoint = dj;
    if (dbd) w->dynbody = dbd;
    if (dft) w->dynfilt = dft;
    w->lay_ok = 0;
    if (!d || !db || !dj || !dbd || !dft || !dc) return;
    w->ndyn = 0;
    w->dynver++;
    w->rebuild = 0;
    w->rebuild_mat = 0;
    w->lay_gen = w->dynver;
    int nl = 0, lay_room = 1;
    for (int i = 0; i < w->n; i++) {
        Obj *o = &w->o[i];
        if (!o->alive) continue;
        for (int c = 0; c < o->ncoll; c++) {
            if (!coll_tris(o, c)) continue;
            float M[16];
            coll_mat(o, &o->coll[c], M);       /* -1: world space, unless local */
            if (lay_room && nl == w->caplay) { /* (the layout for dyn_update; without room: none) */
                int cap = w->caplay ? w->caplay * 2 : 64;
                struct DynLay *L = realloc(w->lay, (size_t)cap * sizeof(*L));
                if (L) {
                    w->lay = L;
                    w->caplay = cap;
                } else
                    lay_room = 0;
            }
            if (lay_room) {
                struct DynLay *L = &w->lay[nl++];
                L->obj = i;
                L->coll = c;
                L->joint = o->coll[c].joint;
                L->tri = o->coll[c].t.tri;
                L->ntri = o->coll[c].t.ntri;
                L->filt = o->filt;
                L->body = 0x40000000u | o->coll[c].body;
                L->first = w->ndyn;
                memcpy(L->M, M, 64);
                L->stamp = w->dynver;
            }
            for (uint32_t t = 0; t < o->coll[c].t.ntri; t++, w->ndyn++) {
                w->dynobj[w->ndyn] = i;
                w->dynjoint[w->ndyn] = o->coll[c].joint;
                w->dyncoll[w->ndyn] = c;
                w->dynbody[w->ndyn] = 0x40000000u | o->coll[c].body;
                w->dynfilt[w->ndyn] = o->filt;
                for (int v = 0; v < 3; v++) {
                    const float *s = o->coll[c].t.tri + t * 9 + v * 3;
                    for (int a = 0; a < 3; a++)
                        d[w->ndyn * 9 + v * 3 + a] = s[0] * M[a] + s[1] * M[4 + a] + s[2] * M[8 + a] + M[12 + a];
                }
            }
        }
    }
    if (lay_room) {
        w->nlay = nl;
        w->lay_ok = 1;
    }
}

/* ------------------------------------------------------------------ material UV animation (MatAnim)
 * The .msh header's +0x40 points at a list {count, entry offsets}. binds each entry to its model: slot
 * (+0x18: 0 the definition's +0x20 model, 1 its +0x24), group (+0x1c, the __Model's group name list +0xa0) and index
 * (+0x20), through the named entry "MOHMatrix::<group>::MatAnim<index>" (16 bytes {name, type 0x10040, count, data}):
 * the entry's target list (+0x14) gets that matrix's data. The model's update (the node's with dt
 * in v-blanks) steps every entry once a frame (+0x10 the frame stamp) with:
 *  - d = speed (+0) x dt x 0.5; mode (+4) 1 loops: t (+0xc) += d, back to 0 past keys - 1; mode 2 ping-pongs on the
 *    direction (+8): forward to keys - 1 (then +8 = 1, t = keys - 1), backward to 0 (then +8 = 0, t = 0); other modes
 *    hold key 0;
 *  - keys (+0x24 count, from +0x28, 7 floats: tu, tv, su, sv, rx, ry, rz) interpolated linearly between floor(t) and
 *    the next;
 *  - R = Rz(rz), x Raxis((0, 1, 0), -ry), x Raxis((1, 0, 0), -rx) (about its origin);
 *    X = T(tu, tv, 0) x T(-0.5) x S(su, sv, 1) x R x T(0.5) (row vectors), written to every target.
 * Ported for the placed objects and the skybox models; the names are matched by "MOHMatrix::g<group>~" ...
 * "::MatAnim<n>" (the group list's names begin "g<k>~"). */
typedef struct {
    float (*keys)[7];
    float **tgt;
    int ntgt;
    /* GERA: the last result by its inputs (zeroed at creation: cvalid 0). X is a function of the 7
     * interpolated values alone, Y = C1 S R C2 of values 2..6 alone; when they are bit for bit the same the same
     * products are reused, so the targets get the same bytes, written in the same order */
    int cvalid;
    float ck[7], cy[16], cx[16];
} MatAnim;
/* GERA: what a step reads of every entry, 32 bytes each, apart from the rest: +0 speed, +4 mode, +8 dir, +0xc t,
 * +0x24 the key count, the tag; and the run of bit for bit equal, finite keys [r0, r1] its targets' matrix came from
 * (r0 > r1: none). While both of the step's keys stay in the run the interpolated values are the same: (k - k) x fr + k
 * is k, but for a -0, which comes out +0 between two keys with fr > 0 and stays on one key or with fr < 0 (form;
 * MA_NEG0: the run has one). So the targets already hold what would be written: nothing but the clock is touched */
typedef struct {
    float speed, t;
    int32_t nkeys, tag, r0, r1;
    uint8_t mode, dir, form, fl;
    uint32_t pad;
} MaHot;
/* MA_SHARED: a target another entry writes too (the later one wins: always written) */
enum { MA_NEG0 = 1, MA_SHARED = 2 };
/* g_ma_shok: MA_SHARED made for these entries */
static MatAnim *g_ma;
static MaHot *g_mh;
static int g_nma, g_cma, g_ma_shok;
#ifdef GERA_PROF
uint32_t eagl_matanim_chk[2]; /* skipped entries checked, found wrong */
#endif
static int g_ma_tag = -2; /* eagl_objects_add_mesh_slot's MatAnim tag (-2: none bound) */
void eagl_matanim_set_tag(int tag) {
    g_ma_tag = tag;
}
void eagl_matanim_reset(void) {
    for (int i = 0; i < g_nma; i++) {
        free(g_ma[i].keys);
        free(g_ma[i].tgt);
    }
    free(g_ma);
    g_ma = NULL;
    free(g_mh);
    g_mh = NULL;
    g_nma = g_cma = 0;
    g_ma_shok = 0;
}
void eagl_matanim_drop(int lo, int hi) {
    int k = 0;
    for (int i = 0; i < g_nma; i++) {
        if (g_mh[i].tag >= lo && g_mh[i].tag <= hi) {
            free(g_ma[i].keys);
            free(g_ma[i].tgt);
            continue;
        }
        g_mh[k] = g_mh[i];
        g_ma[k++] = g_ma[i];
    }
    g_nma = k;
    g_ma_shok = 0;
}
int eagl_matanim_count(void) {
    return g_nma;
}
const float *eagl_matanim_target(int i) {
    return i >= 0 && i < g_nma && g_ma[i].ntgt ? g_ma[i].tgt[0] : NULL;
}
static float *named_matrix(const EaglCpt *c, uint32_t obj, int grp, int idx) {
    if (!c->objsize || obj >= c->nobj) return NULL;
    const uint8_t *d = c->objdata[obj];
    uint32_t n = c->objsize[obj];
    char pre[32], suf[32];
    snprintf(pre, sizeof pre, "MOHMatrix::g%d~", grp);
    snprintf(suf, sizeof suf, "::MatAnim%d", idx);
    size_t lp = strlen(pre), ls = strlen(suf);
    for (uint32_t off = 0; off + 16 <= n; off += 4) {
        const char *nm = (const char *)(uintptr_t)rd32(d + off);
        if ((const uint8_t *)nm < d || (const uint8_t *)nm >= d + n || rd32(d + off + 4) != 0x10040) continue;
        size_t l = strnlen(nm, (size_t)(d + n - (const uint8_t *)nm));
        if (l < lp + ls || strncmp(nm, pre, lp) || strcmp(nm + l - ls, suf)) continue;
        uint8_t *t = (uint8_t *)(uintptr_t)rd32(d + off + 12);
        if (t < d || t + 64 > d + n) return NULL;
        return (float *)t;
    }
    return NULL;
}
/* one entry (the record at r: speed, mode, direction, t, ..., nk keys of 7 floats from +0x28) driving nt matrices */
static int matanim_add(const uint8_t *r, int32_t nk, float **tg, int nt, int tag) {
    if (g_nma == g_cma) {
        int cap = g_cma ? g_cma * 2 : 32;
        MatAnim *g = realloc(g_ma, cap * sizeof(MatAnim));
        if (!g) return 0;
        g_ma = g;
        MaHot *m = realloc(g_mh, cap * sizeof(MaHot));
        if (!m) return 0;
        g_mh = m;
        g_cma = cap;
    }
    MatAnim *a = &g_ma[g_nma];
    MaHot *h = &g_mh[g_nma];
    int32_t mode, dir;
    memset(a, 0, sizeof(*a));
    memset(h, 0, sizeof(*h));
    memcpy(&h->speed, r, 4);
    memcpy(&mode, r + 4, 4);
    memcpy(&dir, r + 8, 4);
    memcpy(&h->t, r + 0xc, 4);
    /* (other modes hold; the direction: 0 or not) */
    h->mode = mode == 1 || mode == 2 ? (uint8_t)mode : 0;
    h->dir = dir != 0;
    h->nkeys = nk;
    h->tag = tag;
    h->r0 = 0;
    h->r1 = -1;
    a->keys = malloc((size_t)nk * 28);
    a->tgt = malloc((size_t)nt * sizeof(float *));
    if (!a->keys || !a->tgt) {
        free(a->keys);
        free(a->tgt);
        return 0;
    }
    memcpy(a->keys, r + 0x28, (size_t)nk * 28);
    memcpy(a->tgt, tg, (size_t)nt * sizeof(float *));
    a->ntgt = nt;
    g_nma++;
    g_ma_shok = 0;
    return 1;
}
/* the .msh's entries for one slot, bound to the object just added to `c` (its index obj) */
static void matanim_load(const uint8_t *msh, uint32_t ms, int slot, const EaglCpt *c, uint32_t obj, int tag) {
    if (ms < 0x48) return;
    uint32_t L = rd32(msh + 0x40);
    if (!L || L + 4 > ms) return;
    uint32_t n = rd32(msh + L);
    for (uint32_t i = 0; i < n && L + 8 + 4 * i <= ms; i++) {
        uint32_t e = rd32(msh + L + 4 + 4 * i);
        if (e + 0x28 > ms || (int)rd32(msh + e + 0x18) != slot) continue;
        int32_t nk = (int32_t)rd32(msh + e + 0x24);
        if (nk < 1 || e + 0x28 + 0x1c * (uint32_t)nk > ms) continue;
        float *tg = named_matrix(c, obj, (int)rd32(msh + e + 0x1c), (int)rd32(msh + e + 0x20));
        if (!tg) continue;
        matanim_add(msh + e, nk, &tg, 1, tag);
    }
}

/* A compartment's entries (the .cpt header +0x3c list, bound by the loader and stepped by the compartment
 * node's update, every frame for every loaded compartment). An entry drives the matrices of a run
 * of groups of one object: slot +0x18 = the object; the range table header +0x44[slot] ({+4 n, +8 the object's group
 * count, +0x10 n x {first group, ?}}) gives the run [+0x1c, the next run's first group, or +8 after the last run); for
 * each group g of the run the target is "MOHMatrix::<group g's name>::MatAnim<+0x20>" (the names are "g<g>~<method>").
 */
int eagl_matanim_load_cpt(const EaglCpt *c, int tag) {
    const uint8_t *h = c->cpt;
    uint32_t hs = c->cpt_size;
    if (!h || hs < 0x80) return 0;
    uint32_t L = rd32(h + 0x3c);
    if (!L || L + 4 > hs) return 0;
    uint32_t n = rd32(h + L), got = 0;
    for (uint32_t i = 0; i < n && L + 8 + 4 * i <= hs; i++) {
        uint32_t e = rd32(h + L + 4 + 4 * i);
        if (e + 0x28 > hs) continue;
        uint32_t slot = rd32(h + e + 0x18);
        int32_t g0 = (int32_t)rd32(h + e + 0x1c), idx = (int32_t)rd32(h + e + 0x20), nk = (int32_t)rd32(h + e + 0x24);
        if (nk < 1 || e + 0x28 + 0x1c * (uint32_t)nk > hs || slot >= 8 || 0x44 + 4 * slot + 4 > hs) continue;
        uint32_t T = rd32(h + 0x44 + 4 * slot);
        if (!T || T + 0x10 > hs) continue;
        int32_t tn = (int32_t)rd32(h + T + 4), j = -1;
        if (tn < 0 || T + 0x10 + 8 * (uint32_t)tn > hs) continue;
        for (int32_t k = 0; k < tn; k++)
            if ((int32_t)rd32(h + T + 0x10 + 8 * k) == g0) {
                j = k;
                break;
            }
        /* the last run ends at +8; otherwise the next entry's first group (j = -1: the first entry's) */
        int32_t g1 = j == tn - 1 ? (int32_t)rd32(h + T + 8) : (int32_t)rd32(h + T + 0x18 + 8 * j);
        float *tg[64];
        int nt = 0;
        for (int32_t g = g0; g < g1 && nt < 64; g++) {
            float *t = named_matrix(c, slot, g, idx);
            if (t) tg[nt++] = t;
        }
        if (!nt) continue;
        if (matanim_add(h + e, nk, tg, nt, tag)) got++;
    }
    return (int)got;
}
/* the axis-angle rotation (the angle quantised to 2^24 steps a turn), row vectors */
static void rot_axis_m(float R[16], const float a[3], float t) {
    int q = (int)(t * 2670176.75f);
    double qa = (double)q * (double)3.7450702e-07f;
    float s = (float)sin(qa), c = (float)cos(qa), k = 1.0f - c;
    float M[16] = { a[0] * a[0] * k + c,
                    a[1] * a[0] * k + a[2] * s,
                    a[2] * a[0] * k - a[1] * s,
                    0,
                    a[1] * a[0] * k - a[2] * s,
                    a[1] * a[1] * k + c,
                    a[0] * s + a[2] * a[1] * k,
                    0,
                    a[1] * s + a[2] * a[0] * k,
                    a[2] * a[1] * k - a[0] * s,
                    a[2] * a[2] * k + c,
                    0,
                    0,
                    0,
                    0,
                    1 };
    memcpy(R, M, 64);
}
/* the clock; the two keys and the fraction between them */
static inline void ma_clock(MaHot *a, float dt, int *pi0, int *pi1, float *pfr) {
    float d = a->speed * dt * 0.5f, fr = 0.0f;
    int i0 = 0, i1 = 0;
    if (a->mode == 1) {
        a->t = a->t + d;
        if (a->t > (float)(a->nkeys - 1)) a->t = 0.0f;
        i0 = i1 = (int)a->t;
        if ((float)i0 != a->t) {
            fr = a->t - (float)i0;
            i1 = i0 + 1;
        }
    } else if (a->mode == 2) {
        if (a->dir == 0) {
            a->t = a->t + d;
            float last = (float)(a->nkeys - 1);
            if (a->t > last) {
                a->dir = 1;
                a->t = last;
                i0 = i1 = (int)last;
            } else {
                i0 = i1 = (int)a->t;
                if ((float)i0 != a->t) {
                    fr = a->t - (float)i0;
                    i1 = i0 + 1;
                }
            }
        } else {
            a->t = a->t - d;
            if (0.0f > a->t) {
                a->dir = 0;
                a->t = 0.0f;
                i0 = i1 = 0;
            } else {
                i1 = i0 = (int)a->t;
                if ((float)i1 != a->t) {
                    i0 = i1 + 1;
                    fr = (float)(i1 + 1) - a->t;
                }
            }
        }
    }
    if (i0 < 0) i0 = 0;
    if (i1 < 0) i1 = 0;
    if (i0 >= a->nkeys) i0 = a->nkeys - 1;
    if (i1 >= a->nkeys) i1 = a->nkeys - 1;
    *pi0 = i0;
    *pi1 = i1;
    *pfr = fr;
}
static inline void ma_keys(const MatAnim *a, int i0, int i1, float fr, float k[7]) {
    for (int j = 0; j < 7; j++)
        k[j] = i0 != i1 ? (a->keys[i1][j] - a->keys[i0][j]) * fr + a->keys[i0][j] : a->keys[i0][j];
}
/* the run of equal finite keys around i0 that holds i1 too (none: empty) */
static void matanim_equal_run(const MatAnim *a, MaHot *h, int i0, int i1) {
    const float *k = a->keys[i0];
    h->r0 = 0;
    h->r1 = -1;
    h->fl &= (uint8_t)~MA_NEG0;
    for (int j = 0; j < 7; j++) {
        uint32_t b;
        memcpy(&b, &k[j], 4);
        if ((b & 0x7f800000u) == 0x7f800000u) return;
        if (b == 0x80000000u) h->fl |= MA_NEG0;
    }
    if (i1 != i0 && memcmp(a->keys[i1], k, 28)) return;
    int lo = i0, hi = i0;
    while (lo > 0 && !memcmp(a->keys[lo - 1], k, 28)) lo--;
    while (hi < h->nkeys - 1 && !memcmp(a->keys[hi + 1], k, 28)) hi++;
    h->r0 = lo;
    h->r1 = hi;
}
static void matanim_write(MatAnim *a, int i0, int i1, float fr) { /* the matrix, to every target */
    float k[7];
    ma_keys(a, i0, i1, fr, k);
    if (a->cvalid && !memcmp(k, a->ck, sizeof k)) { /* the same inputs: the same matrix */
        OPF_N(8, 1);
        for (int j = 0; j < a->ntgt; j++) memcpy(a->tgt[j], a->cx, 64);
        return;
    }
    float X[16];
    float T[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, k[0], k[1], 0, 1 };
    if (a->cvalid && !memcmp(k + 2, a->ck + 2, 5 * sizeof(float))) {        /* only the translation moved (a scroll) */
        OPF_N(9, 1);
        mat4_mul(T, a->cy, X);
        memcpy(a->ck, k, sizeof k);
        memcpy(a->cx, X, 64);
        for (int j = 0; j < a->ntgt; j++) memcpy(a->tgt[j], X, 64);
        return;
    }
    float R[16], A[16];
    { /* Rz(rz) */
        int q = (int)(k[6] * 2670176.75f);
        double qa = (double)q * (double)3.7450702e-07f;
        float s = (float)sin(qa), c = (float)cos(qa);
        float Z[16] = { c, s, 0, 0, -s, c, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
        memcpy(R, Z, 64);
    }
    static const float AY[3] = { 0, 1, 0 }, AX[3] = { 1, 0, 0 };
    /* this = this x Raxis (about its origin) */
    rot_axis_m(A, AY, 0.0f - k[5]);
    mat4_mul(R, A, R);
    rot_axis_m(A, AX, 0.0f - k[4]);
    mat4_mul(R, A, R);
    float S[16] = { k[2], 0, 0, 0, 0, k[3], 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    float C1[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -0.5f, -0.5f, -0.5f, 1 };
    float C2[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0.5f, 0.5f, 0.5f, 1 };
    mat4_mul(C1, S, X);
    mat4_mul(X, R, X);
    mat4_mul(X, C2, X);
    memcpy(a->cy, X, 64);
    mat4_mul(T, X, X);
    memcpy(a->ck, k, sizeof k);
    memcpy(a->cx, X, 64);
    a->cvalid = 1;
    for (int j = 0; j < a->ntgt; j++) memcpy(a->tgt[j], X, 64);
}
typedef struct {
    const float *t;
    int i;
} MaTgt;
static int cmp_matgt(const void *a, const void *b) {
    uintptr_t x = (uintptr_t)((const MaTgt *)a)->t, y = (uintptr_t)((const MaTgt *)b)->t;
    return x < y ? -1 : x > y;
}
/* MA_SHARED: the entries with a target that overlaps another's (no memory to tell: all of them) */
static void matanim_shared(void) {
    int n = 0, k = 0;
    for (int i = 0; i < g_nma; i++) n += g_ma[i].ntgt;
    MaTgt *v = malloc((size_t)(n + 1) * sizeof(*v));
    for (int i = 0; i < g_nma; i++) {
        /* (the other one, dropped now, may have written last) */
        if (g_mh[i].fl & MA_SHARED) {
            g_mh[i].r0 = 0;
            g_mh[i].r1 = -1;
        }
        if (v)
            g_mh[i].fl &= (uint8_t)~MA_SHARED;
        else
            g_mh[i].fl |= MA_SHARED;
        for (int j = 0; v && j < g_ma[i].ntgt; j++) v[k++] = (MaTgt){ g_ma[i].tgt[j], i };
    }
    if (!v) return;
    qsort(v, (size_t)n, sizeof(*v), cmp_matgt);
    for (int j = 1; j < n; j++)
        if (v[j].i != v[j - 1].i && (uintptr_t)v[j].t - (uintptr_t)v[j - 1].t < 64) {
            g_mh[v[j].i].fl |= MA_SHARED;
            g_mh[v[j - 1].i].fl |= MA_SHARED;
        }
    free(v);
}
void eagl_matanim_step(float vblanks, int (*want)(void *ctx, int tag), void *ctx) {
    if (!g_ma_shok) { /* the entries changed: which share a target */
        matanim_shared();
        g_ma_shok = 1;
    }
#ifdef GERA_PROF
    static uint32_t ck;
    const int chk = ++ck % 64 == 0;
#endif
    for (int i = 0; i < g_nma; i++) {
        MaHot *h = &g_mh[i];
        if (want && !want(ctx, h->tag)) continue;
        int i0, i1;
        float fr;
        OPF_N(7, 1);
        ma_clock(h, vblanks, &i0, &i1, &fr);
        uint8_t form = i0 != i1 && !(fr < 0.0f);
        if (i0 >= h->r0 && i0 <= h->r1 && i1 >= h->r0 && i1 <= h->r1 && fr - fr == 0.0f &&
            (form == h->form || !(h->fl & MA_NEG0)) && !(h->fl & MA_SHARED)) {
            OPF_N(16, 1);
#ifdef GERA_PROF
            if (chk) {
                const MatAnim *a = &g_ma[i];
                float k[7];
                int bad = 0;
                ma_keys(a, i0, i1, fr, k);
                bad = !a->cvalid || memcmp(k, a->ck, sizeof k);
                for (int j = 0; j < a->ntgt; j++) bad |= memcmp(a->tgt[j], a->cx, 64) != 0;
                eagl_matanim_chk[0]++;
                eagl_matanim_chk[1] += bad != 0;
            }
#endif
            continue;
        }
        matanim_write(&g_ma[i], i0, i1, fr);
        h->form = form;
        if (!(i0 >= h->r0 && i0 <= h->r1 && i1 >= h->r0 && i1 <= h->r1)) matanim_equal_run(&g_ma[i], h, i0, i1);
    }
}

/* a stitched model slot's __Model box: +0x6c min, +0x7c max */
static int elf_model_box(const uint8_t *elf, uint32_t size, float mn[3], float mx[3]) {
    EaglElf e;
    int got = 0;
    if (eagl_elf_open(&e, (uint8_t *)elf, size, NULL, NULL)) return 0;
    for (uint32_t i = 0; i < e.nsym; i++)
        if (!strncmp(eagl_sym_name(&e, i), "__Model:::", 10) && e.syms[i].value + 0x88 <= e.size) {
            memcpy(mn, e.data + e.syms[i].value + 0x6c, 12);
            memcpy(mx, e.data + e.syms[i].value + 0x7c, 12);
            got = 1;
            break;
        }
    eagl_elf_close(&e);
    return got;
}
/* both of the .msh's models (slot 0 then slot 1), each mesh marked with its slot */
static int add_part_b(EaglCpt *out, const Viv *lv, const char *mesh, const float M[16], const uint8_t *rtc, uint32_t rs,
                      ObjPart *keep, float box[2][3]);
/* the same; box: the model's box as every consumer of it reads it (bounds, centre, half
 * axes): the definition's +0x20 / +0x24 model slots' __Model boxes (+0x6c min, +0x7c max; a missing slot FLT_MAX /
 * -FLT_MAX), unioned. Without any __Model: the local bounds of the slot-0 model's meshes, or of every mesh when slot
 * 0 is empty (GERA fallback) */
static int add_part_b(EaglCpt *out, const Viv *lv, const char *mesh, const float M[16], const uint8_t *rtc, uint32_t rs,
                      ObjPart *keep, float box[2][3]) {
    const VivEntry *me = viv_find(lv, mesh);
    if (!me) return -1;
    uint8_t *f = viv_read(lv, me);
    if (!f) return -2;
    uint8_t fl = me->size >= 0x48 ? (uint8_t)rd32(f + 0x44) : 0; /* the .msh render flags (eagl_cpt.h) */
    uint32_t first = out->nmesh;
    int got = 0, have_mb = 0;
    float mb[2][6];
    for (int sl = 0; sl < 2; sl++)
        for (int a = 0; a < 3; a++) {
            mb[sl][a] = 3.4028234663852886e+38f;
            mb[sl][3 + a] = -3.4028234663852886e+38f;
        }
    for (int sl = 0; sl < 2; sl++) {
        if (me->size < 0x100 || !rd32(f + 0x10 + 8 * sl)) continue; /* an empty slot */
        uint32_t size = 0, f0 = out->nmesh;
        uint8_t *elf = msh_stitch_slot(f, me->size, sl, rtc, rs, &size);
        if (!elf) continue;
        if (box && elf_model_box(elf, size, &mb[sl][0], &mb[sl][3])) have_mb = 1;
        int rc = eagl_cpt_add_object(out, elf, size);
        free(elf);
        if (rc) continue;
        got++;
        for (uint32_t k = f0; k < out->nmesh; k++) out->meshes[k].slot = (uint8_t)sl;
        matanim_load(f, me->size, sl, out, out->nobj - 1, -1);
    }
    free(f);
    if (!got) return -3;
    for (uint32_t k = first; k < out->nmesh; k++) out->meshes[k].mshflags = fl;
    if (keep) { /* animated: keep the bone-local positions */
        keep->first = first;
        keep->count = out->nmesh - first;
        memcpy(keep->M0, M, 64);
        keep->base = calloc(keep->count, sizeof(float *));
        keep->benv = calloc(keep->count, sizeof(float *));
        for (uint32_t k = 0; k < keep->count && keep->base && keep->benv; k++) {
            const EaglCptMesh *m = &out->meshes[first + k];
            keep->base[k] = malloc(m->count * 12);
            if (keep->base[k]) memcpy(keep->base[k], m->pos, m->count * 12);
            if (m->envpos) {
                keep->benv[k] = malloc(m->count * 12);
                if (keep->benv[k]) memcpy(keep->benv[k], m->envpos, m->count * 12);
            }
        }
    }
    if (box) {
        for (int a = 0; a < 3; a++) {
            box[0][a] = INFINITY;
            box[1][a] = -INFINITY;
        }
        for (int pass = 0; pass < 2 && !(box[0][0] <= box[1][0]); pass++)
            for (uint32_t k = first; k < out->nmesh; k++) {
                const EaglCptMesh *m = &out->meshes[k];
                if (pass == 0 && m->slot != 0) continue;
                for (uint32_t v = 0; v < m->count; v++)
                    for (int a = 0; a < 3; a++) {
                        float x = m->pos[v * 3 + a];
                        if (x < box[0][a]) box[0][a] = x;
                        if (x > box[1][a]) box[1][a] = x;
                    }
            }
        if (!(box[0][0] <= box[1][0]))
            for (int a = 0; a < 3; a++) box[0][a] = box[1][a] = 0.0f;
        /* union (slot 1's min unless not below slot 0's; slot 0's max
         * unless below slot 1's) */
        if (have_mb)
            for (int a = 0; a < 3; a++) {
                box[0][a] = mb[1][a] < mb[0][a] ? mb[1][a] : mb[0][a];
                box[1][a] = mb[0][3 + a] < mb[1][3 + a] ? mb[1][3 + a] : mb[0][3 + a];
            }
    }
    eagl_cpt_transform(out, first, M);
    return 0;
}

int eagl_objects_add_mesh(EaglCpt *out, const Viv *lv, const char *mesh, const uint8_t *rtc, uint32_t rtc_size,
                          uint32_t *first, uint32_t *count) {
    return eagl_objects_add_mesh_slot(out, lv, mesh, 0, rtc, rtc_size, first, count);
}
int eagl_objects_add_mesh_slot(EaglCpt *out, const Viv *lv, const char *mesh, int slot, const uint8_t *rtc,
                               uint32_t rtc_size, uint32_t *first, uint32_t *count) {
    uint32_t f = out->nmesh;
    if (first) *first = f;
    if (count) *count = 0;
    const VivEntry *me = lv && mesh ? viv_find(lv, mesh) : NULL;
    if (!me) return -1;
    uint8_t *b = viv_read(lv, me);
    uint32_t size = 0;
    if (b && me->size >= 0x100 && !rd32(b + 0x10 + 8 * slot)) {
        free(b);
        return 1;
    } /* an empty slot */
    uint8_t *elf = b ? msh_stitch_slot(b, me->size, slot, rtc, rtc_size, &size) : NULL;
    uint8_t fl = b && me->size >= 0x48 ? (uint8_t)rd32(b + 0x44) : 0; /* the .msh render flags (eagl_cpt.h) */
    if (!elf) {
        free(b);
        return -2;
    }
    int rc = eagl_cpt_add_object(out, elf, size);
    free(elf);
    if (rc) {
        free(b);
        return -3;
    }
    for (uint32_t k = f; k < out->nmesh; k++) {
        out->meshes[k].mshflags = fl;
        out->meshes[k].slot = (uint8_t)slot;
    }
    if (g_ma_tag != -2) matanim_load(b, me->size, slot, out, out->nobj - 1, g_ma_tag);
    free(b);
    if (first) *first = f;
    if (count) *count = out->nmesh - f;
    return 0;
}

/* the bounding radius of a .msh's model as the engine's static mesh keeps it: the first model slot that has one
 * (the definition's +0x20, else +0x24), its __Model +0x98 (reads it for the mesh particles' bounds);
 * 0 when the mesh or both slots are missing */
float eagl_objects_msh_radius(const Viv *lv, const char *mesh, const uint8_t *rtc, uint32_t rtc_size) {
    const VivEntry *me = lv && mesh ? viv_find(lv, mesh) : NULL;
    if (!me) return 0.0f;
    uint8_t *b = viv_read(lv, me);
    float r = 0.0f;
    for (int sl = 0; b && sl < 2; sl++) {
        if (me->size < 0x100 || !rd32(b + 0x10 + 8 * sl)) continue; /* an empty slot */
        uint32_t size = 0;
        uint8_t *elf = msh_stitch_slot(b, me->size, sl, rtc, rtc_size, &size);
        if (!elf) continue;
        EaglElf e;
        int got = 0;
        if (!eagl_elf_open(&e, elf, size, NULL, NULL)) {
            for (uint32_t i = 0; i < e.nsym; i++)
                if (!strncmp(eagl_sym_name(&e, i), "__Model:::", 10) && e.syms[i].value + 0x9c <= e.size) {
                    memcpy(&r, e.data + e.syms[i].value + 0x98, 4);
                    got = 1;
                    break;
                }
            eagl_elf_close(&e);
        }
        free(elf);
        if (got) break;
    }
    free(b);
    return r;
}

/* a .msh's model box as the original builds it: each model slot's __Model box (+0x6c min, +0x7c max; a missing slot
 * FLT_MAX / -FLT_MAX), the two unioned (slot 1's min unless it is not below slot 0's,
 * slot 0's max unless it is below slot 1's). 0 when neither slot has a __Model */
int eagl_objects_msh_box(const Viv *lv, const char *mesh, const uint8_t *rtc, uint32_t rtc_size, float mn[3],
                         float mx[3]) {
    const VivEntry *me = lv && mesh ? viv_find(lv, mesh) : NULL;
    if (!me) return 0;
    uint8_t *b = viv_read(lv, me);
    float B[2][6];
    int got = 0;
    for (int sl = 0; sl < 2; sl++) {
        for (int a = 0; a < 3; a++) {
            B[sl][a] = 3.4028234663852886e+38f;
            B[sl][3 + a] = -3.4028234663852886e+38f;
        }
        if (!b || me->size < 0x100 || !rd32(b + 0x10 + 8 * sl)) continue; /* an empty slot */
        uint32_t size = 0;
        uint8_t *elf = msh_stitch_slot(b, me->size, sl, rtc, rtc_size, &size);
        if (!elf) continue;
        if (elf_model_box(elf, size, &B[sl][0], &B[sl][3])) got = 1;
        free(elf);
    }
    free(b);
    for (int a = 0; a < 3; a++) {
        mn[a] = B[1][a] < B[0][a] ? B[1][a] : B[0][a];
        mx[a] = B[0][3 + a] < B[1][3 + a] ? B[1][3 + a] : B[0][3 + a];
    }
    return got;
}

/* a CStaticObj's body offset (every static object but a CharacterProxy one): the body holder (+0xdc) is built
 * from the model box (centre c, half axes) and its body placed at the object's translation + c,
 * NOT rotated (for the box, for a Collision set: its children at the record centre - c), with
 * the object's rotation. Every update the object reads its body back: rotation =
 * the body's, translation = the body origin - R c. Without a mover nothing drives the body (drives it only
 * from +0x150: target t' + R' c), so from the first update the object sits at
 * W' = [R | t + c - R c] (rendered, collided and placed there). A mover writes the object's matrix after the
 * read-back, so for movers only the body's starting pose is W' (the first drive takes it to the mover's).
 * GERA: W' replaces W for a static object without a mover; a mover's bodies start at W'. No __Model: c = 0. */
static void body_shift(const Viv *lv, const char *mesh, const uint8_t *rtc, uint32_t rs, const float W[16],
                       float Wp[16]) {
    float mn[3], mx[3], c[3];
    if (Wp != W) memcpy(Wp, W, 64);
    if (!mesh || !eagl_objects_msh_box(lv, mesh, rtc, rs, mn, mx)) return;
    for (int a = 0; a < 3; a++) c[a] = (mx[a] + mn[a]) * 0.5f;
    float o[3] = { W[12] + c[0], W[13] + c[1], W[14] + c[2] };
    for (int a = 0; a < 3; a++)
        Wp[12 + a] = o[a] - ((W[8 + a] * c[2] + W[4 + a] * c[1]) + W[a] * c[0]);
}

static Obj *new_obj(EaglObjWorld *w) {
    if (w->n == w->cap) {
        w->cap = w->cap ? w->cap * 2 : 16;
        w->o = realloc(w->o, w->cap * sizeof(Obj));
        /* a mover's motion is its object's own .mvd (&o->mvd): moved with the array, or a mover set at load
         * and never reset by a creation (StartOnInitialize objects) read freed memory once it played */
        for (int k = 0; k < w->n; k++)
            if (w->o[k].mv.m) w->o[k].mv.m = &w->o[k].mvd;
    }
    Obj *ob = &w->o[w->n++];
    memset(ob, 0, sizeof(*ob));
    ob->twin = ob->twin_of = -1;
    ob->vis = 1;
    ob->att_par = -1;
    ob->att_joint = -1;
    return ob;
}
/* an .mcd of one box (the model box shape: hkBoxShape of the model's LOD box, in the object's frame): the box
 * list at +0x10 {centre, quaternion (0, 0, 0, 1), full sizes in (x, up, y) order, next 0} */
static uint8_t *box_mcd(const float box[2][3], uint32_t *size) {
    uint8_t *b = calloc(1, 0x10 + 44);
    if (!b) {
        *size = 0;
        return NULL;
    }
    uint32_t o = 0x10;
    memcpy(b, &o, 4);
    float v[10];
    for (int a = 0; a < 3; a++) v[a] = (box[0][a] + box[1][a]) * 0.5f;
    v[3] = v[4] = v[5] = 0.0f;
    v[6] = 1.0f;
    float sx = box[1][0] - box[0][0], sy = box[1][1] - box[0][1], sz = box[1][2] - box[0][2];
    /* (<= 0: 0.1 half) */
    v[7] = sx > 0.0f ? sx : 0.2f;
    v[8] = sz > 0.0f ? sz : 0.2f;
    v[9] = sy > 0.0f ? sy : 0.2f;
    memcpy(b + 0x10, v, 40);
    *size = 0x10 + 44;
    return b;
}
/* a TweakableExplodingMech's static object or its destroyed-state object (twin_of >= 0: made later by the
 * script, not alive until then). Returns its index. */
static void coll_local(EaglObjWorld *w, ObjColl *c);
/* movable: the mechanic can be attached to a joint (an AttachMessage, -> an AttachObjectComponent): its meshes
 * keep model-space copies and its triangles stay in its own space, so the attachment can move it */
static int load_mech(EaglObjWorld *w, EaglCpt *out, const Viv *lv, const Lfc *l, int lo, uint32_t inst,
                     const char *name, const float Wpl[16], const uint8_t *rtc, uint32_t rs, EaglObjStats *st,
                     int twin_of, int movable) {
    static const float I0[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    /* (no mover: W') */
    float W[16];
    body_shift(lv, lfc_attr_str(l, lo, "Mesh", 0, NULL), rtc, rs, Wpl, W);
    Obj *ob = new_obj(w);
    int idx = (int)(ob - w->o);
    snprintf(ob->name, sizeof(ob->name), "%s", name);
    memcpy(ob->W, W, 64);
    memcpy(ob->W0, W, 64);
    ob->inst = inst;
    ob->alive = twin_of < 0;
    ob->mech = 1;
    ob->twin_of = twin_of;
    ob->filt = 1;
    uint32_t nm = 0, nc = 0;
    lfc_attr_str(l, lo, "Mesh", 0, &nm);
    lfc_attr_str(l, lo, "Collision", 0, &nc);
    int lit = lfc_attr_int(l, lo, "DisableLighting", 0) == 0;
    ObjPart *parts = calloc(nm ? nm : 1, sizeof(ObjPart));
    float mbox[2][3] = { { 0, 0, 0 }, { 0, 0, 0 } };
    for (uint32_t k = 0; k < nm; k++) {
        const char *mesh = lfc_attr_str(l, lo, "Mesh", k, NULL);
        uint32_t first = out->nmesh;
        if (!mesh || add_part_b(out, lv, mesh, W, rtc, rs, movable ? &parts[k] : NULL, k == 0 ? mbox : NULL)) {
            st->missing++;
            parts[k].lu = -1;
            parts[k].joint = -1;
            continue;
        }
        st->parts++;
        parts[k].first = first;
        parts[k].count = out->nmesh - first;
        parts[k].joint = -1;
        parts[k].lu = out->nmesh > first ? add_light(w, W, first, out->nmesh - first, lit, 1, idx, 0, inst) : -1;
    }
    ObjColl *coll = calloc(nc + 1, sizeof(ObjColl));
    for (uint32_t k = 0; k <= nc; k++) {
        ObjColl *c = &coll[k];
        c->joint = -1;
        c->body = ~0u;
        c->hk = -1;
        c->off = k != 0 && k != nc ? 1 : (k == nc && nc != 0);
        if (k < nc) {
            const char *col = lfc_attr_str(l, lo, "Collision", k, NULL);
            if (col) {
                add_collision(&c->t, lv, col, movable ? I0 : W);
                c->mcd = mcd_bytes(lv, col, &c->mcdsz);
            }
        } else {
            c->mcd = box_mcd(mbox, &c->mcdsz);
            if (c->mcd) add_boxes(&c->t, c->mcd, c->mcdsz, movable ? I0 : W);
        }
        if (movable) coll_local(w, c);
        if (!c->off) st->boxes += c->t.boxes;
    }
    ob = &w->o[idx]; /* (add_light does not move w->o; kept explicit) */
    ob->part = parts;
    ob->npart = (int)nm;
    ob->nmodel = (int)nm;
    ob->coll = coll;
    ob->ncoll = (int)nc + 1;
    ob->ncset = (int)nc;
    memcpy(ob->mbox, mbox, sizeof(mbox));
    for (int k = 0; k < ob->ncoll; k++)
        if (ob->alive && coll_on(ob, k) && coll[k].mcd)
            coll[k].hk = hk_keyed_body_create(W, coll[k].mcd, coll[k].mcdsz, ob->filt);
    return idx;
}

/* a mover's part: its triangles in the object's space and a motion entry for the proxies (as a bone's part) */
static void coll_local(EaglObjWorld *w, ObjColl *c) {
    c->local = 1;
    for (int a = 0; a < 3; a++) c->com[a] = c->t.vol > 0.0f ? c->t.csum[a] / c->t.vol : 0.0f;
    c->body = c->t.ntri ? w->nmot++ : ~0u;
}
int eagl_objects_load(EaglCpt *out, const Viv *lv, const uint8_t *lfc, uint32_t lfc_size, const Bpd *bpd,
                      const uint8_t *rtc, uint32_t rtc_size, uint8_t *bank, uint32_t bank_size, EaglObjStats *st,
                      EaglObjWorld **world) {
    Lfc l = { lfc, lfc_size, NULL, 0 };
    uint32_t c_static = eagl_crc32("STATICOBJECT"), c_skel = eagl_crc32("SKELETALCOMPOSITEOBJECT");
    memset(st, 0, sizeof(*st));
    g_missing_anims = 0;
    EaglObjWorld *w = calloc(1, sizeof(EaglObjWorld));
    if (!w) return -1;
    /* (freed before the return) */
    uint32_t *lix = lfc_index(&l, &l.nix);
    l.ix = lix;
    w->lv = lv;
    w->bankbuf = bank;
    if (bank && !eagl_bank_open(&w->bank, bank, bank_size)) w->have_bank = 1;
    TriList stat = { 0 };
    for (uint32_t i = 0; i < bpd->nobj; i++) {
        const BpdObject *o = &bpd->obj[i];
        size_t cl = strlen(o->cls);
        if (cl > 3 && !strcmp(o->cls + cl - 3, "Def")) continue; /* definitions, not placed */
        /* a BasicPowerup's ChildType is its pickup's definition: the original makes no static of its own for it (no
         * TriggerClass string, so no only spawns the dump object, eagl_script.c pu_spawn). Built here it was a second
         * model with collision, which the pickup's
         * layer-15 body then landed on (the stacked armour) */
        if (!strcmp(o->cls, "BasicPowerup")) continue;
        const char *crp = instance_crp(bpd, o, 0);
        if (!crp) continue;
        const char *base = crp;
        for (const char *p = crp; *p; p++)
            if (*p == '\\' || *p == '/') base = p + 1;
        char name[96];
        snprintf(name, sizeof(name), "%.*s", (int)(strlen(base) - 4), base);
        uint32_t cls = 0;
        int lo = lfc_find_type(&l, eagl_crc32(name), &cls);
        if (lo < 0 || (cls != c_static && cls != c_skel)) continue;
        /* instance matrix: rows = the record's 3x3 (local axes in world space), then its position */
        float W[16] = { o->rot[0], o->rot[1], o->rot[2], 0, o->rot[3], o->rot[4], o->rot[5], 0,
                        o->rot[6], o->rot[7], o->rot[8], 0, o->pos[0], o->pos[1], o->pos[2], 1 };
        st->instances++;
        /* an object with a lifetime: created by its spawner later, or destroyed by a message */
        const char *tc = bpd_get_str(bpd, o, "TriggerClass");
        int managed = (tc[0] && strcmp(tc, "StartOnInitialize")) || bpd_get_str(bpd, o, "SuicideMessage")[0];
        /* a static object a spawner makes has a script (its TriggerClass field is a string), which
         * a bullet's talks to (0x2e, the AI noise): one with collision keeps its own (GERA: the hit needs the
         * object; 5 AnimatedMovingMechs and 3 BasicNeutralObjects would otherwise go into the merged boxes) */
        /* an AnimatedMovingMech's / BasicNeutralObject's body without a Collision set: model box (
         * with no set ->, keyframed), on layer 1; HasCollision 0 turns it off. 106 such AnimatedMovingMechs (1_3's gold
         * crates, 1_20's moving platform), 11
         * BasicNeutralObjects (1_10's sanded glass); 30 more with CharacterProxy get the proxy box instead (also layer
         * 1: GERA gives them the same box as a body) */
        int mbox_coll = cls == c_static && tc[0] &&
                        (!strcmp(o->cls, "AnimatedMovingMech") || !strcmp(o->cls, "BasicNeutralObject")) &&
                        !lfc_attr_str(&l, lo, "Collision", 0, NULL) && bpd_get_int(bpd, o, "HasCollision", 1) != 0;
        {
            const char *cc = cls == c_static && tc[0] ? lfc_attr_str(&l, lo, "Collision", 0, NULL) : NULL;
            if ((cc && cc[0]) || mbox_coll) managed = 1;
        }
        int acm = !strcmp(o->cls, "AnimatedCameraMech"); /* its mover moves the object */
        /* an AnimatedMovingMech whose definition has a Motion (253 of the 408): its mover moves the object */
        const char *motion =
            cls == c_static && !strcmp(o->cls, "AnimatedMovingMech") ? lfc_attr_str(&l, lo, "Motion", 0, NULL) : NULL;
        int amm = motion && motion[0], mvr = acm || amm;
        /* CharacterProxy (on the instance): the box phantom instead of a body (32 AMMs) */
        int cprox = cls == c_static && tc[0] && (bpd_get_int(bpd, o, "CharacterProxy", 0) & 0xff) != 0;
        if (cprox) mbox_coll = 0;
        managed |= mvr | cprox;
        /* always an object: it can be destroyed */
        if (cls == c_static && !strcmp(o->cls, "TweakableExplodingMech")) {
            int movable = bpd_get_str(bpd, o, "AttachMessage")[0] != 0; /* can attach it to a joint */
            int mi = load_mech(w, out, lv, &l, lo, i, o->name, W, rtc, rtc_size, st, -1, movable);
            if (mi >= 0) w->o[mi].spawned = tc[0] != 0; /* (when its spawner makes it) */
            /* its destroyed state (UseDestroyedState and a ChildTypeDestroyed that names a placed type) */
            const char *cd = bpd_get_str(bpd, o, "ChildTypeDestroyed");
            if ((bpd_get_int(bpd, o, "UseDestroyedState", 0) & 0xff) && cd[0]) {
                const char *db = cd;
                for (const char *p = cd; *p; p++)
                    if (*p == '\\' || *p == '/') db = p + 1;
                char dn[96];
                size_t dl = strlen(db);
                snprintf(dn, sizeof(dn), "%.*s", (int)(dl > 4 ? dl - 4 : dl), db);
                uint32_t dcls = 0;
                int dlo = lfc_find_type(&l, eagl_crc32(dn), &dcls);
                if (dlo >= 0 && dcls == c_static) {
                    char tn[64];
                    snprintf(tn, sizeof(tn), "%.50s~destroyed", o->name);
                    int ti = load_mech(w, out, lv, &l, dlo, i, tn, W, rtc, rtc_size, st, mi, movable);
                    w->o[mi].twin = ti;
                    if (ti >= 0) w->o[ti].spawned = 1;
                }
            }
            continue;
        }
        if (cls == c_static) {
            const char *mesh = lfc_attr_str(&l, lo, "Mesh", 0, NULL), *col = lfc_attr_str(&l, lo, "Collision", 0, NULL);
            Obj *ob = NULL;
            float Wb[16]; /* the body's starting pose (body_shift) */
            if (!cprox)
                body_shift(lv, mesh, rtc, rtc_size, W, Wb);
            else
                memcpy(Wb, W, 64);
            if (!mvr) memcpy(W, Wb, 64); /* no mover: the object stays where its body puts it */
            if (managed) {
                ob = new_obj(w);
                snprintf(ob->name, sizeof(ob->name), "%s", o->name);
                memcpy(ob->W, W, 64);
                memcpy(ob->W0, W, 64);
                ob->inst = i;
                ob->alive = 1;
                ob->part = calloc(1, sizeof(ObjPart));
                ob->coll = calloc(1, sizeof(ObjColl));
                ob->filt = 1; /* every spawner-made static */
                ob->spawned = tc[0] != 0;
                /* GERA: a camera rig's mesh is not drawn. The user confirmed in the original that the 1_30 /
                 * 1_31 zip-line rigs' attachpoint.msh (a 0.1 m white Msh_Color cube) never shows; the original's rule
                 * is not traced yet (ClassType 1 makes them pool objects). Applied to every
                 * AnimatedCameraMech: 1_3's Camera2 / Camera3 meshes are empty, 1_91's is the same cube */
                ob->camrig = (uint8_t)acm;
                /* a spawner-made static GERA bakes: its creation update only */
            } else if (tc[0]) {
                float *a = realloc(w->sbone, (size_t)(w->nsbone + 1) * 16);
                if (a) {
                    w->sbone = a;
                    float *q = w->sbone + 4 * w->nsbone++;
                    memcpy(q, W + 12, 12);
                    q[3] = 2.0f;
                }
            }
            uint32_t first = out->nmesh;
            static const float I0[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
            float mbox[2][3] = { { 0, 0, 0 }, { 0, 0, 0 } };
            if (mesh) { /* a mover's object keeps model-space copies (the mover places them); the others are baked */
                if (add_part_b(out, lv, mesh, mvr ? I0 : W, rtc, rtc_size, mvr ? &ob->part[0] : NULL,
                               ob || mbox_coll ? mbox : NULL))
                    st->missing++;
                else
                    st->parts++;
            }
            if (ob && out->nmesh > first) {
                ob->part[0].first = first;
                ob->part[0].count = out->nmesh - first;
                ob->part[0].joint = -1;
                ob->part[0].lu = -1;
                ob->npart = 1;
            }
            if (ob) memcpy(ob->mbox, mbox, sizeof(mbox)); /* the model's local box */
            if (ob && acm) {
                ob->acm = 1;
                ob->mvr = 1;
                ob->wmoved = 1;
                load_motion(ob, lv, bpd, o);
            }
            if (ob && amm) {
                ob->amm = 1;
                ob->mvr = 1;
                ob->wmoved = 1;
                load_def_motion(ob, lv, motion);
            }
            if (out->nmesh > first) { /* the CStaticObj's RigidRenderNode */
                int lu = add_light(w, W, first, out->nmesh - first, lfc_attr_int(&l, lo, "DisableLighting", 0) == 0, 1,
                                   ob ? (int)(ob - w->o) : -1, mvr, i);
                if (ob && mvr) ob->part[0].lu = lu; /* (moves with the object) */
            }
            /* the phantom's box (no body); GERA's triangles for the rays */
            if (ob && cprox) {
                ob->cproxy = 1;
                ob->px_fresh = 1;
                ob->ckills = (bpd_get_int(bpd, o, "KillsOnImpact", 0) & 0xff) != 0;
                float h[3], bx[2][3];
                for (int a = 0; a < 3; a++) {
                    h[a] = (mbox[1][a] - mbox[0][a]) * 0.5f;
                    ob->pcen[a] = (mbox[0][a] + mbox[1][a]) * 0.5f;
                    if (!(h[a] > 0.0f)) h[a] = 0.1f;
                    ob->phalf[a] = h[a];
                    bx[0][a] = -h[a];
                    bx[1][a] = h[a];
                }
                memcpy(ob->PW, W, 64);
                for (int a = 0; a < 3; a++) ob->PW[12 + a] = W[12 + a] + ob->pcen[a];
                ObjColl *c = &ob->coll[0];
                c->joint = -1;
                c->body = ~0u;
                c->hk = -1;
                c->phx = 1;
                uint32_t bs = 0;
                uint8_t *bm = box_mcd(bx, &bs);
                if (bm) {
                    add_boxes(&c->t, bm, bs, I0);
                    free(bm);
                }
                st->boxes += c->t.boxes;
                ob->ncoll = c->t.ntri > 0;
            } else if (col) {
                if (ob) {
                    ObjColl *c = &ob->coll[0];
                    c->joint = -1;
                    c->body = ~0u;
                    add_collision(&c->t, lv, col, mvr ? I0 : W);
                    st->boxes += c->t.boxes;
                    if (mvr) coll_local(w, c);
                    c->mcd = mcd_bytes(lv, col, &c->mcdsz);
                    ob->filt = 1;
                    c->hk = c->mcd ? hk_keyed_body_create(Wb, c->mcd, c->mcdsz, ob->filt) : -1;
                    ob->ncoll = c->t.ntri > 0 || c->hk >= 0;
                    /* (layer 1) */
                } else {
                    add_collision(&stat, lv, col, W);
                    hk_static_part(lv, col, W, 1);
                }
            } else if (mbox_coll && ob) {
                ObjColl *c = &ob->coll[0];
                c->joint = -1;
                c->body = ~0u;
                c->mcd = box_mcd(mbox, &c->mcdsz);
                if (c->mcd) add_boxes(&c->t, c->mcd, c->mcdsz, mvr ? I0 : W);
                if (mvr) coll_local(w, c);
                st->boxes += c->t.boxes;
                ob->filt = 1;
                c->hk = c->mcd ? hk_keyed_body_create(Wb, c->mcd, c->mcdsz, ob->filt) : -1;
                ob->ncoll = c->t.ntri > 0 || c->hk >= 0;
            }
            continue;
        }
        const char *sk = lfc_attr_str(&l, lo, "Skeleton", 0, NULL);
        const VivEntry *se = sk ? viv_find(lv, sk) : NULL;
        uint8_t *skel = se ? viv_read(lv, se) : NULL;
        EaglSkel S;
        if (!skel || eagl_skel_load(&S, skel, se->size)) {
            free(skel);
            st->missing++;
            continue;
        }
        /* behaviour: a BasicDoor, or a SkeletalAnimationComponent on its definition */
        const BpdObject *sacs[8];
        int nsac = instance_sacs(bpd, o, sacs, 8);
        int ctl = !strcmp(o->cls, "BasicDoor") ? CTL_DOOR : nsac ? CTL_SAC : CTL_NONE;
        int gag = instance_gag(bpd, o), pcomp = instance_pcomp(bpd, o), vehc = instance_vehc(bpd, o),
            koi = instance_koi(bpd, o);
        Obj tmp, *ob = &tmp;
        memset(&tmp, 0, sizeof(tmp));
        tmp.twin = tmp.twin_of = -1;
        tmp.vis = 1;
        int keepobj = ctl != CTL_NONE || managed || gag || pcomp || vehc || koi;
        if (keepobj) ob = new_obj(w);
        snprintf(ob->name, sizeof(ob->name), "%s", o->name);
        memcpy(ob->W, W, 64);
        memcpy(ob->W0, W, 64);
        ob->skelbuf = skel;
        ob->skel = S;
        ob->skel_own = S;
        ob->skel_cur = -1;
        ob->ctl = ctl;
        ob->inst = i;
        ob->alive = 1;
        ob->gag = gag;
        ob->vehc = vehc;
        /* the bone proxies' +0x120 (1); a VehicleAIComponent's composite and a turret's
         * (the host's to every proxy) take 0x31 (layer 49) */
        ob->filt = vehc == 2 ? 0x31u : 1u;
        ob->filt0 = ob->filt;
        ob->pose = calloc(S.n, sizeof(EaglJointPose));
        ob->Wj = calloc(S.n, 64);
        ob->last = calloc(S.n, 64);
        eagl_skel_rest(&S, ob->pose);
        eagl_skel_fk(&S, ob->pose, ob->Wj); /* rest pose: the skeleton's default channels */
        uint32_t np = 0;
        lfc_attr_str(&l, lo, "MeshParts", 0, &np);
        /* each part model's local box (the mesh-part body, below) */
        float (*pbox)[2][3] = calloc(np ? np : 1, sizeof(*pbox));
        int *pjoint = calloc(np ? np : 1, sizeof(int));
        int *meshj_tmp = NULL, meshj_cnt = 0;
        int lit = bpd_get_int(bpd, o, "DisableLighting", 0) == 0; /* +0x1d5 = !flexprop DisableLighting */
        if (keepobj) ob->part = calloc(np ? np : 1, sizeof(ObjPart));
        for (uint32_t k = 0; k < np; k++) {
            const char *mesh = lfc_attr_str(&l, lo, "MeshParts", k, NULL),
                       *bone = lfc_attr_str(&l, lo, "MeshPartsBones", k, NULL);
            int j = bone ? eagl_skel_find(&S, bone) : -1;
            if (pjoint) pjoint[k] = -1;
            if (!mesh || j < 0) {
                st->missing++;
                continue;
            }
            /* one bone proxy per joint, whose model is the joint's FIRST MeshParts entry (the search stops at
             * the first match); a later entry on the same bone is never made (no model, no body). Campaign:
             * NXA_Specter_SmallDoor's C_RightSmallDoor / C_LeftSmallDoor, untextured Moh3_Msh_Color boxes */
            {
                int dupj = 0;
                for (uint32_t q = 0; q < k && !dupj; q++) {
                    const char *bq = lfc_attr_str(&l, lo, "MeshPartsBones", q, NULL);
                    dupj = bq && eagl_skel_find(&S, bq) == j && lfc_attr_str(&l, lo, "MeshParts", q, NULL);
                }
                if (dupj) continue;
            }
            float M[16];
            mat_mul(ob->Wj[j], W, M);
            /* bone-local copies only when it can move */
            ObjPart *keep = ctl || gag || vehc || acm ? &ob->part[ob->npart] : NULL;
            uint32_t first = out->nmesh;
            if (add_part_b(out, lv, mesh, M, rtc, rtc_size, keep, pbox ? pbox[k] : NULL)) {
                st->missing++;
                continue;
            }
            if (pjoint) pjoint[k] = j;
            st->parts++;
            /* the part's bone proxy node (+0x180 = 0, resampled every draw) */
            int lu = out->nmesh > first ? add_light(w, M, first, out->nmesh - first, lit, 0,
                                                    keepobj ? (int)(ob - w->o) : -1, keep != NULL, i)
                                        : -1;
            if (keep) {
                keep->joint = j;
                keep->lu = lu;
                ob->npart++;
            } else if (keepobj) {
                ObjPart *pt = &ob->part[ob->npart++];
                pt->first = first;
                pt->count = out->nmesh - first;
                pt->joint = j;
                pt->lu = lu;
            }
        }
        /* the DestructableComponent's damage / death child types (the type's CRC
         * from the path's base name, a timer of 1 v-blank). DoSwapMesh: the composite's
         * skeleton becomes the type's (at +0x140: its rest pose), then for every joint of the type's skeleton
         * the bone proxy (map +0x19c, by the joint's name hash +0x48) loses its mesh, and a joint
         * the type's MeshPartsBones lists gets that part's model instead (the part's). So the type's own meshes replace
         * the composite's (1_52's APCs: DamagedFullAPC's ...DEST meshes on
         * all 24 bones). GERA: the type's meshes are loaded here as parts of the composite on the same-named bones,
         * hidden until the swap; the swap hides every part whose bone is in the type's skeleton and shows the type's.
         * (The skeleton's own swap is not modelled: the campaign's types share their composites' joints; 1_52's
         * Tank_Basic_Destroyed differs in one rest translation, JO_L_Tread by 8 cm.) */
        const BpdObject *dc = keepobj && ob->npart ? instance_destr(bpd, o) : NULL;
        int movable_parts = (ctl || gag || vehc || acm) != 0;
        for (int st2 = 0; dc && st2 < 2; st2++) {
            const char *path = bpd_get_str(bpd, dc, st2 ? "DeathStateChildType" : "DamageStateChildType");
            if (!path[0]) continue;
            const char *bn = path;
            for (const char *q = path; *q; q++)
                if (*q == '\\' || *q == '/') bn = q + 1;
            char base[96];
            snprintf(base, sizeof(base), "%s", bn);
            char *dot = strrchr(base, '.');
            if (dot) *dot = 0;
            uint32_t tcls;
            int tlo = lfc_find_type(&l, eagl_crc32(base), &tcls);
            if (tlo < 0) continue;
            /* the type's skeleton: which of the composite's joints DoSwapMesh visits (by name) */
            const char *tsk = lfc_attr_str(&l, tlo, "Skeleton", 0, NULL);
            const VivEntry *tse = tsk ? viv_find(lv, tsk) : NULL;
            uint8_t *tsb = tse ? viv_read(lv, tse) : NULL;
            EaglSkel TS;
            int have_ts = tsb && !eagl_skel_load(&TS, tsb, tse->size);
            for (int pi = 0; pi < ob->npart; pi++) {
                int pj = ob->part[pi].joint;
                ob->part[pi].swap[st2] = pj >= 0 && (have_ts ? eagl_skel_find(&TS, S.j[pj].name) >= 0 : 1);
            }
            /* the type's meshes on the composite's bones of the same names */
            uint32_t nb = 0;
            lfc_attr_str(&l, tlo, "MeshParts", 0, &nb);
            if (nb) {
                ObjPart *np2 = realloc(ob->part, (size_t)(ob->npart + nb) * sizeof(ObjPart));
                if (np2) {
                    ob->part = np2;
                    for (uint32_t k = 0; k < nb; k++) {
                        const char *mesh = lfc_attr_str(&l, tlo, "MeshParts", k, NULL),
                                   *bone = lfc_attr_str(&l, tlo, "MeshPartsBones", k, NULL);
                        int jj = bone ? eagl_skel_find(&S, bone) : -1;
                        if (!mesh || jj < 0) {
                            st->missing++;
                            continue;
                        }
                        /* DoSwapMesh: the joint's first entry only */
                        {
                            int dupj = 0;
                            for (uint32_t q = 0; q < k && !dupj; q++) {
                                const char *bq = lfc_attr_str(&l, tlo, "MeshPartsBones", q, NULL);
                                dupj =
                                    bq && eagl_skel_find(&S, bq) == jj && lfc_attr_str(&l, tlo, "MeshParts", q, NULL);
                            }
                            if (dupj) continue;
                        }
                        float M[16];
                        mat_mul(ob->Wj[jj], W, M);
                        ObjPart *pt = &ob->part[ob->npart];
                        memset(pt, 0, sizeof(*pt));
                        uint32_t first = out->nmesh;
                        if (add_part_b(out, lv, mesh, M, rtc, rtc_size, movable_parts ? pt : NULL, NULL)) {
                            st->missing++;
                            continue;
                        }
                        int lu = out->nmesh > first ? add_light(w, M, first, out->nmesh - first, lit, 0,
                                                                (int)(ob - w->o), movable_parts, i)
                                                    : -1;
                        pt->first = first;
                        pt->count = out->nmesh - first;
                        pt->joint = jj;
                        pt->lu = lu;
                        pt->from = pt->pend = (uint8_t)(st2 + 1);
                        ob->npart++;
                        st->parts++;
                    }
                }
            }
            /* the type's skeleton kept for the swap when it is the composite's joint for joint (names, parents, order;
             * every campaign type is), else the composite keeps its own (logged) */
            int same = have_ts && TS.n == S.n;
            for (uint32_t q = 0; same && q < S.n; q++)
                same = TS.j[q].parent == S.j[q].parent && !strcmp(TS.j[q].name, S.j[q].name);
            if (same) {
                ob->skel_alt[st2] = TS;
                ob->skelbuf_alt[st2] = tsb;
                ob->has_skel_alt[st2] = 1;
            } else {
                if (have_ts) {
#ifdef GERA_HOST
                    printf("objects: %s: %s's skeleton differs from the composite's: not swapped\n", o->name, base);
#endif
                    eagl_skel_free(&TS);
                }
                free(tsb);
            }
            ob->has_swap[st2] = 1;
        }
        /* the death swap also takes the damage type's meshes on its skeleton's joints (they are the bones' meshes then)
         */
        for (int pi = 0; pi < ob->npart; pi++)
            if (ob->part[pi].from == 1) {
                int pj = ob->part[pi].joint;
                for (int q = 0; q < ob->npart; q++)
                    if (ob->part[q].from == 0 && ob->part[q].joint == pj) {
                        ob->part[pi].swap[1] = ob->part[q].swap[1];
                        break;
                    }
            }
        uint32_t nc = 0;
        lfc_attr_str(&l, lo, "CollisionParts", 0, &nc);
        if (keepobj) ob->coll = calloc(nc + np ? nc + np : 1, sizeof(ObjColl));
        int *cjoint = calloc(nc ? nc : 1, sizeof(int)), ncj = 0; /* the bones whose proxy got a CollisionParts body */
        for (uint32_t k = 0; k < nc; k++) {
            const char *mcd = lfc_attr_str(&l, lo, "CollisionParts", k, NULL),
                       *bone = lfc_attr_str(&l, lo, "CollisionPartsBones", k, NULL);
            int j = bone ? eagl_skel_find(&S, bone) : -1;
            if (!mcd || j < 0) continue;
            if (cjoint) cjoint[ncj++] = j;
            if (keepobj) { /* bone-local boxes, transformed every update */
                static const float I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
                ObjColl *c = &ob->coll[ob->ncoll];
                add_collision(&c->t, lv, mcd, I);
                float M[16];
                mat_mul(ob->Wj[j], W, M);
                c->mcd = mcd_bytes(lv, mcd, &c->mcdsz);
                c->hk = c->mcd ? hk_keyed_body_create(M, c->mcd, c->mcdsz, ob->filt) : -1;
                if (c->t.ntri || c->hk >= 0) {
                    c->joint = j;
                    st->boxes += c->t.boxes;
                    ob->ncoll++;
                    for (int a = 0; a < 3; a++) c->com[a] = c->t.vol > 0.0f ? c->t.csum[a] / c->t.vol : 0.0f;
                    c->body = c->t.ntri ? w->nmot++ : ~0u;
                } else {
                    free(c->mcd);
                    free(c->t.tri);
                    memset(c, 0, sizeof(*c));
                }
            } else {
                float M[16];
                mat_mul(ob->Wj[j], W, M);
                add_collision(&stat, lv, mcd, M);
                hk_static_part(lv, mcd, M, ob->filt);
            }
        }
        /* the mesh parts' bodies: per bone, after its CollisionParts body, the bone's
         * first MeshParts model -- unless the instance's DisableCollision (+0x1d4 = !flexprop) or the bone
         * already has a body (+0xe4) -- gets a box from the model's local bounds (centre, half
         * axes) through with no shape set and no sphere flag -> (an hkBoxShape, the mechs' model
         * box), keyframed, filter; driven to the bone like any part. So a
         * BasicDoor's leaves block sight and bullets with no .mcd of their own. */
        if (bpd_get_int(bpd, o, "DisableCollision", 0) == 0 && pbox && pjoint && cjoint)
            for (uint32_t k = 0; k < np; k++) {
                int j = pjoint[k], dup = 0;
                if (j < 0) continue;
                for (uint32_t q = 0; q < k && !dup; q++) dup = pjoint[q] == j; /* the bone's first entry */
                for (int q = 0; q < ncj && !dup; q++) dup = cjoint[q] == j;
                if (dup) continue;
                float M[16];
                mat_mul(ob->Wj[j], W, M);
                uint32_t bsz = 0;
                uint8_t *bm = box_mcd(pbox[k], &bsz);
                if (!bm) continue;
                if (keepobj) {
                    static const float I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
                    ObjColl *c = &ob->coll[ob->ncoll];
                    add_boxes(&c->t, bm, bsz, I);
                    c->mcd = bm;
                    c->mcdsz = bsz;
                    c->hk = hk_keyed_body_create(M, bm, bsz, ob->filt);
                    c->joint = j;
                    st->boxes += c->t.boxes;
                    st->mboxes++;
                    ob->ncoll++;
                    for (int a = 0; a < 3; a++) c->com[a] = c->t.vol > 0.0f ? c->t.csum[a] / c->t.vol : 0.0f;
                    c->body = c->t.ntri ? w->nmot++ : ~0u;
                } else {
                    add_boxes(&stat, bm, bsz, M);
                    hk_keyed_body_create(M, bm, bsz, ob->filt);
                    st->mboxes++;
                    free(bm);
                }
            }
        for (uint32_t k = 0; pjoint && k < np; k++) { /* the mesh parts' joints, each once */
            int j = pjoint[k], dup = 0;
            if (j < 0) continue;
            for (int p2 = 0; p2 < meshj_cnt; p2++)
                if (meshj_tmp[p2] == j) dup = 1;
            if (!dup) {
                int *a = realloc(meshj_tmp, (size_t)(meshj_cnt + 1) * sizeof(int));
                if (a) {
                    meshj_tmp = a;
                    meshj_tmp[meshj_cnt++] = j;
                }
            }
        }
        free(pbox);
        free(pjoint);
        free(cjoint);
        memcpy(ob->last, ob->Wj, S.n * 64);
        if (acm && keepobj) {
            ob->acm = 1;
            load_motion(ob, lv, bpd, o);
        }
        if (ctl == CTL_DOOR) {
            static const char *const F[4] = { "StayOpenAnimation", "StayClosedAnimation", "OpenAnimation",
                                              "CloseAnimation" };
            for (int a = 0; a < 4; a++)
                ob->has[a] = resolve(w, bpd_get_str(bpd, o, F[a]), &ob->anim[a], ob->aname[a], sizeof(ob->aname[a]));
            ob->locked = ob->start_locked = bpd_get_int(bpd, o, "StartLocked", 0) != 0;
            {
                const char *lm = bpd_get_str(bpd, o, "LockMessage"), *um = bpd_get_str(bpd, o, "UnlockMessage");
                ob->lock_crc = lm[0] ? eagl_crc32(lm) : 0;
                ob->unlock_crc = um[0] ? eagl_crc32(um) : 0;
            }
            ob->start_opened = bpd_get_int(bpd, o, "StartOpened", 0) != 0;
            ob->on_player = bpd_get_int(bpd, o, "OpenOnPlayerProximity", 0) != 0;
            ob->on_npc = bpd_get_int(bpd, o, "OpenOnNPCProximity", 0) != 0;
            eagl_volume_read(&ob->vol, bpd, o, 0);
            ob->first = 1;
            st->doors++;
        } else if (ctl == CTL_SAC) {
            ob->sac = calloc((size_t)nsac, sizeof(ObjSac));
            ob->nsac = ob->sac ? nsac : 0;
            for (int k = 0; k < ob->nsac; k++) {
                ObjSac *c = &ob->sac[k];
                const BpdObject *sac = sacs[k];
                c->has_idle = resolve(w, bpd_get_str(bpd, sac, "IdleAnimation"), &c->idle, c->iname, sizeof(c->iname));
                c->has_work = resolve(w, bpd_get_str(bpd, sac, "WorkAnimation"), &c->work, c->wname, sizeof(c->wname));
                c->work_on = bpd_get_int(bpd, sac, "StartWorkAnimationOn", 0);
                c->interruptible = bpd_get_int(bpd, sac, "Interruptible", 0) != 0;
                c->suicide_done = bpd_get_int(bpd, sac, "SuicideOnWorkAnimComplete", 0) != 0;
                {
                    const char *sm = bpd_get_str(bpd, sac, "StartWorkAnimation");
                    c->start_crc = sm[0] ? eagl_crc32(sm) : 0;
                }
            }
            if (!ob->nsac) ob->ctl = CTL_NONE;
            ob->first = 1;
        }
        if (ctl) st->animated++;
        ob->can_move = bpd_get_int(bpd, o, "CanMove", 0) != 0; /* (the instance's flexprop) */
        if (!keepobj && ob->Wj) {                              /* baked: the proxies stay at the rest pose */
            float *a = realloc(w->sbone, (size_t)(w->nsbone + (int)ob->skel.n) * 16);
            if (a) {
                w->sbone = a;
                for (uint32_t j = 0; j < ob->skel.n; j++) {
                    int mj = 0;
                    for (int p2 = 0; p2 < meshj_cnt; p2++)
                        if (meshj_tmp[p2] == (int)j) mj = 1;
                    if (!ob->can_move && !mj) continue; /* (never updated) */
                    float M[16];
                    mat_mul(ob->Wj[j], W, M);
                    float *q = w->sbone + 4 * w->nsbone++;
                    memcpy(q, M + 12, 12);
                    q[3] = ob->can_move ? 1.0f : 0.0f;
                }
            }
        } else if (keepobj && meshj_cnt) {
            ob->meshj = malloc((size_t)meshj_cnt * sizeof(uint16_t));
            for (int p2 = 0; ob->meshj && p2 < meshj_cnt && p2 < 255; p2++)
                ob->meshj[ob->meshj_n++] = (uint16_t)meshj_tmp[p2];
        }
        free(meshj_tmp);
        if (!keepobj) {
            free(ob->pose);
            free(ob->Wj);
            free(ob->last);
            eagl_skel_free(&ob->skel);
            free(skel);
        }
    }
    st->coll = stat.tri;
    st->ncoll = stat.ntri;
    st->boxes += stat.boxes;
    st->anims_missing = g_missing_anims;
    int ngag = 0;
    for (int i = 0; i < w->n; i++) ngag += w->o[i].gag;
    /* the gags' animations and the vehicle AI's animation sets, resolved while
     * the .aso files are here */
    static const char *const VAS[] = { "StartMove", "EndMove", "HitReaction", "Move", "Idle", "Turn" };
    for (uint32_t i = 0, f = 0; i < bpd->nobj; f = (f + 1) % 6, i += !f) {
        const char *ref;
        if (!strcmp(bpd->obj[i].cls, "VehicleAnimationSet"))
            ref = bpd_get_str(bpd, &bpd->obj[i], VAS[f]);
        else if (!f && ngag && !strcmp(bpd->obj[i].cls, "Action_PlayAnimation"))
            ref = bpd_get_str(bpd, &bpd->obj[i], "anim");
        else
            continue;
        if (!ref[0] || !strchr(ref, ':')) continue;
        int dup = 0;
        for (int k = 0; k < w->nganim; k++)
            if (!strcmp(w->ganim[k].ref, ref)) dup = 1;
        if (dup) continue;
        GagAnim *g = realloc(w->ganim, (w->nganim + 1) * sizeof(GagAnim));
        if (!g) break;
        w->ganim = g;
        g = &w->ganim[w->nganim++];
        memset(g, 0, sizeof(*g));
        g->ref = ref;
        const char *colon = strrchr(ref, ':');
        snprintf(g->name, sizeof(g->name), "%s", colon ? colon + 1 : ref);
        g->have = ref[0] && !aso_lookup(w, ref, &g->e);
    }
    w->lv = NULL; /* the .aso files stay: the steps' timed events point into them */
    w->mot = calloc(w->nmot ? w->nmot : 1, sizeof(CollMotion));
    dyn_rebuild(w);
    w->nmesh = out->nmesh;
    w->hidden = calloc(out->nmesh ? out->nmesh : 1, 1);
    w->nmm = out->nmesh;
    w->mm = malloc((out->nmesh ? out->nmesh : 1) * sizeof(*w->mm));
    if (!w->mm) w->nmm = 0;
    for (uint32_t m = 0; m < w->nmm; m++) {
        static const float I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
        memcpy(w->mm[m], I, 64);
    }
    for (int i = 0; w->mm && i < w->n; i++) /* the posed parts: posed by the load with their M0 */
        for (int p = 0; p < w->o[i].npart; p++) {
            const ObjPart *pt = &w->o[i].part[p];
            if (!pt->base) continue;
            for (uint32_t k = 0; k < pt->count; k++)
                if (pt->first + k < w->nmm) memcpy(w->mm[pt->first + k], pt->M0, 64);
        }
    for (int i = 0; i < w->n; i++) obj_vis(w, &w->o[i]);
    w->meshlu = malloc((out->nmesh ? out->nmesh : 1) * sizeof(int32_t));
    for (uint32_t m = 0; w->meshlu && m < out->nmesh; m++) w->meshlu[m] = -1;
    for (int u = 0; w->meshlu && u < w->nlu; u++)
        for (uint32_t k = 0; k < w->lu[u].count; k++)
            if (w->lu[u].first + k < out->nmesh) w->meshlu[w->lu[u].first + k] = u;
    /* bounds of the world-space meshes */
    for (int a = 0; a < 3; a++) {
        out->bmin[a] = INFINITY;
        out->bmax[a] = -INFINITY;
    }
    for (uint32_t m = 0; m < out->nmesh; m++)
        for (uint32_t v = 0; v < out->meshes[m].count; v++)
            for (int a = 0; a < 3; a++) {
                float x = out->meshes[m].pos[v * 3 + a];
                if (x < out->bmin[a]) out->bmin[a] = x;
                if (x > out->bmax[a]) out->bmax[a] = x;
            }
    free(lix);
    *world = w;
    return 0;
}

static void bone_world(const Obj *o, int j, float M[16]) {
    mat_mul(o->Wj[j], o->W, M);
}
/* the hidden flags of the object's meshes: drawn while alive and visible, a mech only its current model */
static void obj_vis(EaglObjWorld *w, const Obj *o) {
    if (!w->hidden) return;
    for (int p = 0; p < o->npart; p++) {
        int show =
            o->alive && o->vis && !o->camrig && (!o->mech || p == o->model) && !o->part[p].gone && !o->part[p].pend;
        for (uint32_t k = 0; k < o->part[p].count; k++)
            if (o->part[p].first + k < w->nmesh) w->hidden[o->part[p].first + k] = !show;
    }
}

/* hkKeyFrameUtility::applyHardKeyFrame for every collision part, from its pose at the previous update
 * to this one: v = (com' - com) / dt (the centre of mass com = the volume-weighted box centre in the part's
 * space), w = the axis of the rotation's change x its angle / dt (0 below 0.001 rad). The world step then
 * integrates the keyframed bodies onto the new poses; GERA's triangles are re-posed directly, and the proxy reads
 * the velocities (a body's point velocity v + w x (p - com)) at its next step. */
/* a part's motion from its pose at the previous update (P; NULL: none, at rest) to M */
static void part_motion(const ObjColl *k, const float M[16], const float *P, float inv, CollMotion *m) {
    float cn[3];
    for (int a = 0; a < 3; a++) cn[a] = k->com[0] * M[a] + k->com[1] * M[4 + a] + k->com[2] * M[8 + a] + M[12 + a];
    memset(m, 0, sizeof(*m));
    if (P) {
        for (int a = 0; a < 3; a++) {
            float cp = k->com[0] * P[a] + k->com[1] * P[4 + a] + k->com[2] * P[8 + a] + P[12 + a];
            m->v[a] = (cn[a] - cp) * inv;
        }
        /* the change D = R'^T R in column form (rows here are the axes, p' = p R) */
        float D[3][3];
        for (int r = 0; r < 3; r++)
            for (int s = 0; s < 3; s++)
                D[r][s] = M[0 * 4 + r] * P[0 * 4 + s] + M[1 * 4 + r] * P[1 * 4 + s] + M[2 * 4 + r] * P[2 * 4 + s];
        float tr = D[0][0] + D[1][1] + D[2][2], q[4];
        if (tr > 0.0f) {
            float s = sqrtf(tr + 1.0f) * 2.0f;
            q[3] = 0.25f * s;
            q[0] = (D[2][1] - D[1][2]) / s;
            q[1] = (D[0][2] - D[2][0]) / s;
            q[2] = (D[1][0] - D[0][1]) / s;
        } else if (D[0][0] > D[1][1] && D[0][0] > D[2][2]) {
            float s = sqrtf(1.0f + D[0][0] - D[1][1] - D[2][2]) * 2.0f;
            q[3] = (D[2][1] - D[1][2]) / s;
            q[0] = 0.25f * s;
            q[1] = (D[0][1] + D[1][0]) / s;
            q[2] = (D[0][2] + D[2][0]) / s;
        } else if (D[1][1] > D[2][2]) {
            float s = sqrtf(1.0f + D[1][1] - D[0][0] - D[2][2]) * 2.0f;
            q[3] = (D[0][2] - D[2][0]) / s;
            q[0] = (D[0][1] + D[1][0]) / s;
            q[1] = 0.25f * s;
            q[2] = (D[1][2] + D[2][1]) / s;
        } else {
            float s = sqrtf(1.0f + D[2][2] - D[0][0] - D[1][1]) * 2.0f;
            q[3] = (D[1][0] - D[0][1]) / s;
            q[0] = (D[0][2] + D[2][0]) / s;
            q[1] = (D[1][2] + D[2][1]) / s;
            q[2] = 0.25f * s;
        }
        if (q[3] < 0.0f)
            for (int a = 0; a < 4; a++) q[a] = -q[a];
        float sn = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
        float ang = 2.0f * atan2f(sn, q[3]);
        if (ang >= 0.001f && sn > 0.0f)
            for (int a = 0; a < 3; a++) m->w[a] = q[a] / sn * ang * inv;
    }
    memcpy(m->com, cn, 12);
}
#ifdef GERA_PROF
/* an object keyframe would skip, as its visit would find it: every part's drive and motion already what it would write
 */
static int kf_differs(const EaglObjWorld *w, const Obj *o, float dt) {
    float inv = dt > 0.0f ? 1.0f / dt : 0.0f;
    for (int c = 0; c < o->ncoll; c++) {
        const ObjColl *k = &o->coll[c];
        float M[16];
        CollMotion m;
        coll_mat(o, k, M);
        if (k->hk >= 0 && !k->dyn && o->alive && dt > 0.0f && !hk_keyed_rests(k->hk, k->joint >= 0 ? M : o->W, inv))
            return 1;
        if (k->body >= w->nmot) continue;
        part_motion(k, M, o->alive && k->have_prev ? k->Mprev : NULL, inv, &m);
        if (memcmp(&m, &w->mot[k->body], sizeof m) || memcmp(M, k->Mprev, 64) || k->have_prev != o->alive) return 1;
    }
    return 0;
}
#endif
static void keyframe(EaglObjWorld *w, float dt) {
    float inv = dt > 0.0f ? 1.0f / dt : 0.0f;
    /* GERA: an object not touched since a visit that left it settled is skipped. Settled: every driven part
     * at rest after its drive (hk_keyed_drive: the same drive again changes nothing), and every motion made from a
     * matrix equal to the last one, with zero velocities (the same matrix again gives the same motion, whatever dt), or
     * of a dead object (its motion is its place alone) */
    int skip = dirt_ready(w);
#ifdef GERA_PROF
    {
        const int every = 16;
        static uint32_t ck;
        if (skip && ++ck % every == 0)
            for (int i = 0; i < w->n; i++)
                if (!(w->dirt[i] & DIRT_KF)) {
                    eagl_obj_dirt_chk[0]++;
                    eagl_obj_dirt_chk[1] += kf_differs(w, &w->o[i], dt) != 0;
                }
    }
#endif
    for (int i = 0; i < w->n; i++) {
        if (skip && !(w->dirt[i] & DIRT_KF)) {
            OPF_N(20, 1);
            continue;
        }
        Obj *o = &w->o[i];
        int settled = 1;
        for (int c = 0; c < o->ncoll; c++) {
            ObjColl *k = &o->coll[c];
            OPF_N(10, 1);
            /* GERA: M is read only by the drive and the motion below (coll_mat is pure: it reads the object's
             * matrices and writes only M); a part with neither (no Havok body to drive, no CollMotion) skips it */
            int drive = k->hk >= 0 && !k->dyn && o->alive && dt > 0.0f;
            int mot = k->body < w->nmot;
            if (k->hk >= 0 && !k->dyn && o->alive && !drive) settled = 0; /* (no time passed: driven at the next) */
            if (!drive && !mot) {
                OPF_N(22, 1);
                continue;
            }
            float M[16];
            if (mot || k->joint >= 0) coll_mat(o, k, M); /* (a part off a bone is driven to o->W, not M) */
            /* the part's Havok body: hard keyframed to the pose */
            if (drive) {
                if (hk_keyed_drive(k->hk, k->joint >= 0 ? M : o->W, inv)) settled = 0;
                OPF_N(12, 1);
            }
            if (!mot) continue;
            CollMotion *m = &w->mot[k->body];
            part_motion(k, M, o->alive && k->have_prev ? k->Mprev : NULL, inv, m);
            if (o->alive && !(k->have_prev && !memcmp(M, k->Mprev, 64) && m->v[0] == 0.0f && m->v[1] == 0.0f &&
                              m->v[2] == 0.0f && m->w[0] == 0.0f && m->w[1] == 0.0f && m->w[2] == 0.0f))
                settled = 0;
            memcpy(k->Mprev, M, 64);
            k->have_prev = o->alive;
        }
        if (skip && settled) w->dirt[i] &= (uint8_t)~DIRT_KF;
    }
}

/* a ragdolled composite's dynamic proxies (with +0x124): the bone's world matrix from its body (motion +0x80),
 * GERA: as the joint matrix relative to the object (whose matrix no longer changes); and each body's kinetic energy
 * 0.5 m v^2, sent while at most 32000 (SkeletalRagdollSendEnergy to the DestructableComponent) */
static void ragdoll_pose(Obj *o) {
    float Wi[16];
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) Wi[r * 4 + c] = o->W[c * 4 + r];
    for (int c = 0; c < 3; c++) Wi[12 + c] = -(o->W[12] * Wi[c] + o->W[13] * Wi[4 + c] + o->W[14] * Wi[8 + c]);
    Wi[3] = Wi[7] = Wi[11] = 0.0f;
    Wi[15] = 1.0f;
    o->rag_energy = 0.0f;
    for (int c = 0; c < o->ncoll; c++) {
        ObjColl *k = &o->coll[c];
        if (!k->dyn || k->hk < 0 || k->joint < 0) continue;
        float B[16];
        hk_body_matrix(k->hk, B);
        B[3] = B[7] = B[11] = 0.0f;
        B[15] = 1.0f;
        mat_mul(B, Wi, o->Wj[k->joint]);
        float v[3], m = hk_body_mass(k->hk);
        if (hk_body_state(k->hk, NULL, v, NULL, NULL)) {
            float e = (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) * m * 0.5f;
            if (!(32000.0f < e)) o->rag_energy += e;
        }
    }
}

/* the mover's pose as the object's matrix (target: the rotation, rows, the position in row 3) */
static void mover_place(Obj *o) {
    eagl_mvd_quat_matrix(o->mv.rot, o->W);
    o->W[12] = o->mv.pos[0];
    o->W[13] = o->mv.pos[1];
    o->W[14] = o->mv.pos[2];
    if (o->cproxy)
        for (int a = 0; a < 3; a++) o->PW[12 + a] = o->W[12 + a] + o->pcen[a];
    o->wmoved = 1;
}
/* a CharacterProxy object's step (with no body): only the translation = the mover's target; the
 * phantom's target that + the box centre */
static void mover_place_cproxy(Obj *o) {
    o->W[12] = o->mv.pos[0];
    o->W[13] = o->mv.pos[1];
    o->W[14] = o->mv.pos[2];
    for (int a = 0; a < 3; a++) o->PW[12 + a] = o->W[12 + a] + o->pcen[a];
    o->wmoved = 1;
}
/* a mover's object made again: where placed, a new mover with the definition's motion, stopped,
 * its base the placement */
static void mover_reset(Obj *o) {
    memcpy(o->W, o->W0, 64);
    o->wmoved = 1;
    /* (+0x15c is not reset) */
    float t = o->mv.t;
    memset(&o->mv, 0, sizeof(o->mv));
    o->mv.t = t;
    /* (a new object: +0x168 = 0) */
    o->mv.msg = -1;
    o->credit = 0;
    eagl_mover_set(&o->mv, o->has_mvd ? &o->mvd : NULL);
    eagl_mover_place(&o->mv, o->W);
    for (int c = 0; c < o->ncoll; c++) o->coll[c].have_prev = 0;
    if (o->cproxy) {
        memcpy(o->PW, o->W0, 64);
        for (int a = 0; a < 3; a++) o->PW[12 + a] = o->W0[12 + a] + o->pcen[a];
    }
}
/* a composite's root motion (every animation component has extraction on: the original sets +0x19 = 1). After the
 * evaluate (left the root joint 0 as its motion since the last evaluate), hands that motion to the
 * provider's and resets the joint to identity; the SkeletalCompositeObject's provider (+0xd0) rotates the translation
 * by the object's orientation (+0x178) into +0x1b0 and keeps the rotation in
 * +0x1c0, which the composite's update composes into its world matrix (+0x30): the object moves.
 * Constant roots (the 1_10 doors' authored scene offsets) give no motion; the Hoover Dam pocket doors
 * (NHD_HD_PocketDoor: JO_MoveDoor is joint 0) slide the whole object 1.59 m this way. */
static void root_motion(Obj *o) {
    EaglJointPose *r = &o->pose[0];
    const float *q = r->q, *p = r->p;
    /* (GERA: a constant root's delta, inverse(previous) x current, is identity to a few ulps; below 1e-6 it is taken as
     * none, so the doors and lifts with constant roots are not re-posed every frame) */
    const float e = 1e-6f;
    int moves =
        fabsf(p[0]) > e || fabsf(p[1]) > e || fabsf(p[2]) > e || fabsf(q[0]) > e || fabsf(q[1]) > e || fabsf(q[2]) > e;
    if (moves) {
        float x = q[0], y = q[1], z = q[2], qw = q[3];
        float R[9] = { 1 - 2 * (y * y + z * z), 2 * (x * y + z * qw),    2 * (x * z - y * qw),
                       2 * (x * y - z * qw),    1 - 2 * (x * x + z * z), 2 * (y * z + x * qw),
                       2 * (x * z + y * qw),    2 * (y * z - x * qw),    1 - 2 * (x * x + y * y) };
        float W[16];
        memcpy(W, o->W, 64);
        for (int a = 0; a < 3; a++) { /* +0x1b0: the translation in the object's orientation */
            o->W[12 + a] = W[12 + a] + p[0] * W[a] + p[1] * W[4 + a] + p[2] * W[8 + a];
            for (int c = 0; c < 3; c++) /* +0x1c0 composed with the orientation */
                o->W[a * 4 + c] = R[a * 3] * W[c] + R[a * 3 + 1] * W[4 + c] + R[a * 3 + 2] * W[8 + c];
        }
        o->wmoved = 1;
    }
    /* the root joint reset */
    r->q[0] = r->q[1] = r->q[2] = 0.0f;
    r->q[3] = 1.0f;
    r->p[0] = r->p[1] = r->p[2] = 0.0f;
}
static Obj *obj_at(const EaglObjWorld *w, int i);
static int sac_working(const Obj *o) {
    for (int k = 0; k < o->nsac; k++)
        if (o->sac[k].working) return 1;
    return 0;
}
uint32_t eagl_objects_update(EaglObjWorld *w, EaglCpt *out, float dt, float *player, int carry, uint8_t *dirty) {
    if (!w) return 0;
    uint32_t n = 0;
    int moved = 0;
    (void)carry;
    if (w->nawake != w->n) { /* (made, or the list changed: everyone visited once) */
        uint8_t *a = realloc(w->awake, w->n > 0 ? (size_t)w->n : 1);
        if (a) {
            w->awake = a;
            w->nawake = w->n;
            memset(a, 1, w->n > 0 ? (size_t)w->n : 1);
        }
    }
    int skip = w->awake && w->nawake == w->n && !OBJ_SLEEP_OFF;
#ifdef GERA_PROF
    { /* the asleep objects checked (profile builds: one update in 16) */
        const int every = 16;
        static uint32_t ck;
        if (skip && ++ck % every == 0)
            for (int i = 0; i < w->n; i++) {
                if (w->awake[i] || !w->o[i].alive) continue;
                eagl_obj_sleep_chk[0]++;
                if (sleep_differs(w, &w->o[i])) {
                    eagl_obj_sleep_chk[1]++;
                    snprintf(eagl_obj_sleep_bad, sizeof eagl_obj_sleep_bad, "%s", w->o[i].name);
                }
            }
    }
#endif
    OPF_T(pt0);
    for (int i = 0; i < w->n; i++) {
        if (skip && !w->awake[i]) {
            OPF_N(15, 1);
            continue;
        } /* asleep: its visit would do nothing (obj_quiet) */
        Obj *o = &w->o[i];
        touch(w, o); /* (whatever this visit changes) */
        if (!o->alive) {
            if (w->nawake == w->n) w->awake[i] = 0;
            continue;
        }
        OPF_N(5, 1);
        if (o->ctl == CTL_DOOR) door_update(w, o, player);
        /* per component, in creation order (the last request plays):
         * work now, or idle until its StartWorkAnimation */
        else if (o->ctl == CTL_SAC && o->first) {
            o->first = 0;
            for (int k = 0; k < o->nsac; k++) {
                ObjSac *c = &o->sac[k];
                if (c->work_on == 0) {
                    c->played = 1;
                    request(w, o, &c->work, c->has_work, c->wname);
                } else
                    request(w, o, &c->idle, c->has_idle, c->iname);
            }
        }
        if (!o->alive) continue;                                       /* a hook destroyed it */
        int evaluated = o->req.active && !o->req.told && !o->req.done; /* req_update evaluates the pose */
        int done = req_update(w, o, dt);
        /* (GERA: a mover's matrix is its mover's, mover_place; its composite would overwrite this) */
        if (evaluated && o->skel.n && !o->mvr && !o->ragdoll) root_motion(o);
        if (o->vehc && w->posehook && o->skel.n) { /* the joint controllers on the evaluated pose */
            size_t sz = o->skel.n * sizeof(EaglJointPose);
            if (!o->base && (o->base = malloc(sz))) memcpy(o->base, o->pose, sz);
            if (o->base) {
                if (evaluated)
                    memcpy(o->base, o->pose, sz);
                else
                    memcpy(o->pose, o->base, sz);
            }
            w->posehook(w->phctx, i, o->pose, dt);
        }
        if (done && o->gagwait) {
            o->gagwait = 0;
            emit(w, o, EAGL_EV_GAG_ANIM_DONE);
            if (!o->alive) continue;
        }
        if (done && o->vaiwait) {
            o->vaiwait = 0;
            if (w->vahook) w->vahook(w->vactx, i);
            if (!o->alive) continue;
        }
        if (done && o->ctl == CTL_DOOR) door_anim_done(w, o);
        if (done && o->ctl == CTL_SAC && sac_working(o)) { /* on every component: the animation is complete */
            int sui = 0;
            for (int k = 0; k < o->nsac; k++) {
                o->sac[k].working = 0;
                sui |= o->sac[k].suicide_done;
            }
            emit(w, o, EAGL_EV_WORK_DONE);
            if (sui && o->alive) emit(w, o, EAGL_EV_SUICIDE);
        }
        if (o->mvr && o->mv.moving) { /* the mover, in v-blanks */
            int fin = 0, looped = 0;
            if (eagl_mover_step(&o->mv, dt * 59.94f, player, &fin, &looped)) {
                /* (its triangles follow PW; GERA: was
                 * w->rebuild, the same rebuild, now by the matrix-only path) */
                if (o->cproxy) {
                    mover_place_cproxy(o);
                    w->rebuild_mat = 1;
                } else
                    mover_place(o);
            }
            if (looped) {
                emit(w, o, EAGL_EV_MOTION_LOOP);
                if (!o->alive) continue;
            } /* 0xc3 to the owner */
            if (fin) {
                emit(w, o, EAGL_EV_MOTION_DONE);
                if (!o->alive) continue;
            }
        }
        if (o->ragdoll) ragdoll_pose(o);
        uint32_t k = repose(w, o, out, dirty, 0);
        if (k) {
            n += k;
            moved = 1;
            OPF_N(6, 1);
        }
        if (w->nawake == w->n) w->awake[i] = !obj_quiet(w, o); /* (right after repose: Wj = FK(pose) = last) */
    }
    OPF_ADD(0, pt0);
    OPF_T(pt2);
    /* the attachments (the AttachObjectComponent's update after its owner's pose): the object's
     * with the joint's world matrix J: the object and its body (the
     * body's transform = J, origin J.t), then the object's read-back: rotation J's,
     * translation J.t - R c (c its model box centre, body_shift) */
    /* GERA: only while an object may be attached (att_any: set by eagl_objects_attach, kept while the pass
     * finds one); with none the pass did nothing */
    int att_any = 0;
    for (int i = 0; (w->att_any || OBJ_SLEEP_OFF) && i < w->n; i++) {
        Obj *o = &w->o[i];
        if (o->att_par < 0) continue;
        const Obj *p = obj_at(w, o->att_par);
        if (!o->alive || !p || !p->alive) {
            o->att_par = -1;
            continue;
        } /* (the entry gone, +0x24 = 0) */
        att_any = 1;
        float J[16];
        if (o->att_joint >= 0 && o->att_joint < (int)p->skel.n)
            bone_world(p, o->att_joint, J);
        else
            memcpy(J, p->W, 64);
        if (!o->cproxy) {
            float c[3];
            for (int a = 0; a < 3; a++) c[a] = (o->mbox[1][a] + o->mbox[0][a]) * 0.5f;
            for (int a = 0; a < 3; a++) J[12 + a] = J[12 + a] - ((J[8 + a] * c[2] + J[4 + a] * c[1]) + J[a] * c[0]);
        }
        if (!memcmp(J, o->W, 64)) continue;
        memcpy(o->W, J, 64);
        o->wmoved = 1;
        touch(w, o);
        uint32_t k = repose(w, o, out, dirty, 0);
        n += k;
        moved = 1;
    }
    w->att_any = att_any;
    OPF_ADD(2, pt2);
    OPF_T(pt3);
    if (moved || w->rebuild || w->rebuild_mat) dyn_rebuild(w);
    OPF_ADD(3, pt3);
    OPF_T(pt4);
    keyframe(w, dt);
    OPF_ADD(4, pt4);
    return n;
}
/* an AttachObjectComponent's link: child follows parent's joint from the next update; parent < 0 detaches
 * . Returns 0 when the joint is not in the parent's skeleton (the object itself is used) */
int eagl_objects_attach(EaglObjWorld *w, int child, int parent, const char *joint) {
    Obj *o = (Obj *)obj_at(w, child);
    if (!o) return 0;
    if (parent < 0) {
        o->att_par = -1;
        return 1;
    }
    const Obj *p = obj_at(w, parent);
    if (!p) return 0;
    o->att_par = parent;
    w->att_any = 1;
    o->att_joint = joint && joint[0] && p->skel.n ? eagl_skel_find(&p->skel, joint) : -1;
    return o->att_joint >= 0 || !(joint && joint[0]);
}
int eagl_objects_attached(const EaglObjWorld *w, int child) {
    const Obj *o = obj_at(w, child);
    return o ? o->att_par : -1;
}

uint32_t eagl_objects_dyncoll_version(const EaglObjWorld *w) {
    return w ? w->dynver : 0;
}
/* GERA: the list's triangle ranges [rng[2i], rng[2i + 1]) written since version
 * `since` (eagl_objects_dyncoll_version then). Only dyn_update and dyn_rebuild write the list (dyn, dynbody, dynfilt,
 * dynobj): dyn_update rewrites a part's triangles alone, in place, the layout (count, order, body, filter, object)
 * unchanged, and stamps it; dyn_rebuild makes all of it (lay_gen). -1: unknown (no layout, a full rebuild since, or
 * more than max ranges): the caller takes the whole list. */
int eagl_objects_dyn_changed(const EaglObjWorld *w, uint32_t since, uint32_t *rng, int max) {
    if (!w || !w->lay_ok || (int32_t)(w->lay_gen - since) > 0) return -1;
    int n = 0;
    for (int j = 0; j < w->nlay; j++) {
        const struct DynLay *L = &w->lay[j];
        if ((int32_t)(L->stamp - since) <= 0 || !L->ntri) continue;
        if (n == max) return -1;
        rng[2 * n] = L->first;
        rng[2 * n + 1] = L->first + L->ntri;
        n++;
    }
    return n;
}
/* the meshes repose can rewrite (and mark dirty): the parts kept with their bone-local copies (add_part_b's keep),
 * of every object, alive or not; fixed once the objects are loaded. flag[m] = 1; returns how many */
uint32_t eagl_objects_posable_meshes(const EaglObjWorld *w, uint8_t *flag, uint32_t nmesh) {
    uint32_t n = 0;
    if (!w || !flag) return 0;
    for (int i = 0; i < w->n; i++)
        for (int p = 0; p < w->o[i].npart; p++) {
            const ObjPart *pt = &w->o[i].part[p];
            if (!pt->base) continue;
            for (uint32_t k = 0; k < pt->count; k++) {
                uint32_t m = pt->first + k;
                if (m < nmesh && !flag[m]) {
                    flag[m] = 1;
                    n++;
                }
            }
        }
    return n;
}
/* the mesh's single posing part's bone-local vertices, or 0 if no part or more than one part poses it */
static int mesh_owner(const EaglObjWorld *w, uint32_t mesh, const ObjPart **own, uint32_t *kk) {
    int n = 0;
    for (int i = 0; i < w->n; i++)
        for (int p = 0; p < w->o[i].npart; p++) {
            const ObjPart *pt = &w->o[i].part[p];
            if (!pt->base || mesh < pt->first || mesh >= pt->first + pt->count) continue;
            if (n++) return 0;
            *own = pt;
            *kk = mesh - pt->first;
        }
    return n == 1;
}
uint32_t eagl_objects_set_gpu(EaglObjWorld *w, const uint8_t *want, uint32_t nmesh) {
    if (!w || !w->mm) return 0;
    free(w->gpu);
    w->gpu = NULL;
    if (!want) return 0;
    w->gpu = calloc(w->nmm ? w->nmm : 1, 1);
    if (!w->gpu) return 0;
    uint32_t n = 0;
    for (uint32_t m = 0; m < nmesh && m < w->nmm; m++) {
        const ObjPart *pt;
        uint32_t k;
        if (want[m] && mesh_owner(w, m, &pt, &k) && pt->base[k]) {
            w->gpu[m] = 1;
            n++;
        }
    }
    return n;
}
int eagl_objects_mesh_local(const EaglObjWorld *w, uint32_t mesh, const float **base, const float **benv) {
    const ObjPart *pt;
    uint32_t k;
    if (!w || !mesh_owner(w, mesh, &pt, &k) || !pt->base[k]) return 0;
    *base = pt->base[k];
    *benv = pt->benv ? pt->benv[k] : NULL;
    return 1;
}
int eagl_objects_mesh_gpu(const EaglObjWorld *w, uint32_t mesh) {
    return w && w->gpu && mesh < w->nmm && w->gpu[mesh];
}
const float *eagl_objects_mesh_matrix(const EaglObjWorld *w, uint32_t mesh) {
    return w && mesh < w->nmm ? w->mm[mesh] : NULL;
}
void eagl_objects_set_hook(EaglObjWorld *w, EaglObjHook fn, void *ctx) {
    if (w) {
        w->hook = fn;
        w->hctx = ctx;
    }
}
void eagl_objects_set_event_hook(EaglObjWorld *w, EaglObjEvHook fn, void *ctx) {
    if (w) {
        w->evhook = fn;
        w->evctx = ctx;
    }
}
void eagl_objects_pos(const EaglObjWorld *w, int i, float out[3]) {
    if (w && i >= 0 && i < w->n) {
        out[0] = w->o[i].W[12];
        out[1] = w->o[i].W[13];
        out[2] = w->o[i].W[14];
    } else
        out[0] = out[1] = out[2] = 0;
}
int eagl_objects_count(const EaglObjWorld *w) {
    return w ? w->n : 0;
}
int eagl_objects_find_inst(const EaglObjWorld *w, uint32_t inst) {
    if (w)
        for (int i = 0; i < w->n; i++)
            if (w->o[i].inst == inst) return i;
    return -1;
}
const char *eagl_objects_name(const EaglObjWorld *w, int i) {
    return w && i >= 0 && i < w->n ? w->o[i].name : "";
}
int eagl_objects_alive(const EaglObjWorld *w, int i) {
    return w && i >= 0 && i < w->n && w->o[i].alive;
}
uint32_t eagl_objects_lives(const EaglObjWorld *w, int i) {
    return w && i >= 0 && i < w->n ? w->o[i].lives : 0;
}
const uint8_t *eagl_objects_hidden(const EaglObjWorld *w) {
    return w ? w->hidden : NULL;
}
const EaglObjLight *eagl_objects_lights(const EaglObjWorld *w, int *n) {
    *n = w ? w->nlu : 0;
    return w ? w->lu : NULL;
}
const int32_t *eagl_objects_mesh_light(const EaglObjWorld *w) {
    return w ? w->meshlu : NULL;
}

void eagl_objects_set_alive(EaglObjWorld *w, int i, int alive) {
    if (!w || i < 0 || i >= w->n) return;
    Obj *o = &w->o[i];
    alive = alive != 0;
    if (o->alive == alive) return;
    wake(w, o); /* (GERA: made or destroyed: visited at the next update) */
    o->alive = alive;
    w->rebuild = 1;
    if (alive) o->lives++;
    for (int c = 0; c < o->ncoll; c++) { /* the parts' Havok bodies leave the world with the object */
        ObjColl *k = &o->coll[c];
        if (!alive && k->hk >= 0) {
            hk_body_remove(k->hk);
            k->hk = -1;
        }
        if (!alive) k->dyn = 0;
        if (alive && o->skel.n && !o->mech) k->nocoll = 0; /* (a new composite's proxies: +0x120 from the creation) */
    }
    if (alive && o->skel.n && !o->mech) { /* a new composite: whole, keyframed, its creation filter */
        if (!o->mvr) {
            memcpy(o->W, o->W0, 64);
            o->wmoved = 1;
        } /* made where placed (its root motion undone) */
        o->ragdoll = 0;
        o->rag_energy = 0.0f;
        o->filt = o->filt0 ? o->filt0 : 1u;
        for (int p = 0; p < o->npart; p++) {
            o->part[p].gone = 0;
            o->part[p].pend = o->part[p].from;
        }
        if (o->skel_cur >= 0) {
            o->skel = o->skel_own;
            o->skel_cur = -1;
        } /* (a new composite: its own skeleton) */
    }
    if (alive && !o->skel.n && !o->mech) o->filt = 1; /* a new static */
    /* a new mechanic: model 0, its first set, filter 1 */
    if (alive && o->mech) {
        o->vis = 1;
        o->model = 0;
        o->filt = 1;
        for (int c = 0; c < o->ncoll; c++) o->coll[c].off = o->ncset ? c != 0 : c != o->ncoll - 1;
        o->cset = 0;
    }
    obj_vis(w, o);
    if (!alive) {
        eagl_play_stop(&o->req.pb);
        memset(&o->req, 0, sizeof(o->req));
        o->gagwait = 0;
        o->vaiwait = 0;
        o->att_par = -1;
        return;
    }
    /* a newly created object: rest pose, the controller's start state */
    if (o->mvr) mover_reset(o); /* made from its definition where placed */
    /* (an object an attachment had moved) */
    else if (memcmp(o->W, o->W0, 64)) {
        memcpy(o->W, o->W0, 64);
        o->wmoved = 1;
    }
    if (o->cproxy) o->px_fresh = 1; /* a new phantom and proxy */
    if (o->skel.n) {
        eagl_skel_rest(&o->skel, o->pose);
        eagl_skel_fk(&o->skel, o->pose, o->Wj);
    }
    /* the joint controllers' base pose with it: it kept the old object's last pose, which the next update put
     * back (1_10's HUB elevator, made again by the restart, at the bottom of its last ride) */
    if (o->skel.n && o->base) memcpy(o->base, o->pose, o->skel.n * sizeof(EaglJointPose));
    o->first = o->ctl != CTL_NONE;
    o->inside = 0;
    o->players = 0;
    o->npcs = 0;
    o->nin.n = 0;
    for (int k = 0; k < o->nsac; k++) o->sac[k].working = o->sac[k].played = 0;
    o->state = DOOR_CLOSED;
    if (o->ctl == CTL_DOOR) o->locked = o->start_locked; /* a new BasicDoor reads StartLocked again (+0xdc) */
    for (int c = 0; c < o->ncoll; c++) {                 /* and come back at its pose */
        ObjColl *k = &o->coll[c];
        if (k->hk >= 0 || !k->mcd || !coll_on(o, c)) continue;
        float M[16];
        if (k->joint >= 0)
            mat_mul(o->Wj[k->joint], o->W, M);
        else
            memcpy(M, o->W, 64);
        k->hk = hk_keyed_body_create(M, k->mcd, k->mcdsz, part_filt(o, c));
        k->have_prev = 0;
    }
}

int eagl_objects_joint_world(const EaglObjWorld *w, int i, const char *joint, float M[16]) {
    if (!w || i < 0 || i >= w->n || !w->o[i].alive) return 0;
    const Obj *o = &w->o[i];
    int j = o->skel.n && joint && joint[0] ? eagl_skel_find(&o->skel, joint) : -1;
    if (j < 0) return 0;
    bone_world(o, j, M);
    return 1;
}
/* the joint's bone proxy node's world (a ParticleComponent's systems are its children): while
 * attached, the bone (mode 3: the composite x the joint +0xb0 x its local, the identity). A ragdoll
 * re-attaches every proxy but JO_character_root to the composite's scene parent with no joint; those with a body then
 * follow it, the others take the parent's
 * frame: the scene root's, the identity (the level origin) */
static void proxy_world(const Obj *o, int j, int root, float M[16]) {
    if (o->ragdoll && j != root) {
        int body = 0;
        for (int c = 0; c < o->ncoll && !body; c++)
            body = o->coll[c].dyn && o->coll[c].hk >= 0 && o->coll[c].joint == j;
        if (!body) {
            static const float I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
            memcpy(M, I, 64);
            return;
        }
    }
    bone_world(o, j, M);
}
int eagl_objects_proxy_world(const EaglObjWorld *w, int i, const char *joint, float M[16]) {
    if (!w || i < 0 || i >= w->n || !w->o[i].alive) return 0;
    const Obj *o = &w->o[i];
    int j = o->skel.n && joint && joint[0] ? eagl_skel_find(&o->skel, joint) : -1;
    if (j < 0) return 0;
    proxy_world(o, j, o->ragdoll ? eagl_skel_find(&o->skel, "JO_character_root") : -1, M);
    return 1;
}
int eagl_objects_has_joint(const EaglObjWorld *w, int i, const char *joint) {
    if (!w || i < 0 || i >= w->n) return 0;
    const Obj *o = &w->o[i];
    return o->skel.n && joint && joint[0] && eagl_skel_find(&o->skel, joint) >= 0;
}
uint32_t eagl_objects_inst(const EaglObjWorld *w, int i) {
    return w && i >= 0 && i < w->n ? w->o[i].inst : 0xFFFFFFFFu;
}
int eagl_objects_play(EaglObjWorld *w, int i, const char *ref, int wait, char *name, size_t nsize) {
    if (!w || i < 0 || i >= w->n || !w->o[i].alive) return -1;
    Obj *o = &w->o[i];
    const GagAnim *g = NULL;
    for (int k = 0; k < w->nganim; k++)
        if (!strcmp(w->ganim[k].ref, ref)) g = &w->ganim[k];
    request(w, o, g ? &g->e : NULL, g && g->have, g ? g->name : "");
    if (name) snprintf(name, nsize, "%s", g ? g->name : ref);
    o->gagwait = wait != 0;
    return g && g->have ? 0 : 1;
}

int eagl_objects_vai_play(EaglObjWorld *w, int i, const char *ref) {
    if (!w || i < 0 || i >= w->n || !w->o[i].alive) return -1;
    Obj *o = &w->o[i];
    const GagAnim *g = NULL;
    for (int k = 0; k < w->nganim; k++)
        if (!strcmp(w->ganim[k].ref, ref)) g = &w->ganim[k];
    if (!g || !g->have) return 1; /* (the request in place is kept: the caller times out) */
    request(w, o, &g->e, 1, g->name);
    o->gagwait = 0;
    o->vaiwait = 1;
    return 0;
}
void eagl_objects_set_vai_hook(EaglObjWorld *w, void (*fn)(void *ctx, int obj), void *ctx) {
    if (w) {
        w->vahook = fn;
        w->vactx = ctx;
    }
}
void eagl_objects_set_matrix(EaglObjWorld *w, int i, const float M[16]) {
    if (!w || i < 0 || i >= w->n) return;
    memcpy(w->o[i].W, M, 64);
    w->o[i].wmoved = 1;
    wake(w, &w->o[i]);
}
int eagl_objects_swap_mesh(EaglObjWorld *w, int i, int death) { /* DoSwapMesh */
    if (!w || i < 0 || i >= w->n) return 0;
    Obj *o = &w->o[i];
    int s = death ? 1 : 0, n = 0;
    if (!o->alive || !o->has_swap[s]) return 0;
    for (int p = 0; p < o->npart; p++)
        if (o->part[p].swap[s] && !o->part[p].gone && !o->part[p].pend) {
            o->part[p].gone = 1;
            n++;
        }
    /* the type's meshes */
    for (int p = 0; p < o->npart; p++)
        if (o->part[p].from == s + 1 && o->part[p].pend) {
            o->part[p].pend = 0;
            n++;
        }
    /* the type's skeleton, its rest pose and model matrices */
    if (o->has_skel_alt[s] && o->skel_cur != s) {
        wake(w, o);
        o->skel = o->skel_alt[s];
        o->skel_cur = (int8_t)s;
        eagl_skel_rest(&o->skel, o->pose);
        eagl_skel_fk(&o->skel, o->pose, o->Wj);
    }
    obj_vis(w, o);
    return n;
}
/* the game's random (lo + (hi - lo) x a 31-bit draw) */
static float rag_rand(uint32_t (*rnd)(void *), void *ctx, float lo, float hi) {
    uint32_t r = rnd ? rnd(ctx) : 0;
    return (hi - lo) * (float)(int32_t)(r & 0x7fffffffu) * 4.656612873e-10f + lo;
}
int eagl_objects_composite_ragdoll(EaglObjWorld *w, int i, float force, uint32_t (*rnd)(void *ctx), void *ctx) {
    if (!w || i < 0 || i >= w->n) return 0;
    Obj *o = &w->o[i];
    if (!o->alive || !o->skel.n || o->ragdoll) return 0;
    o->ragdoll = 1; /* +0x1ec */
    wake(w, o);
    if (!o->over) o->over = calloc(o->skel.n, 1);
    int root = eagl_skel_find(&o->skel, "JO_character_root"), n = 0;
    for (uint32_t j = 0; o->over && j < o->skel.n; j++) o->over[j] = (int)j != root;
    for (int c = 0; c < o->ncoll; c++) { /* on each proxy with a body (+0xe4) */
        ObjColl *k = &o->coll[c];
        if (k->hk < 0 || k->joint < 0 || k->joint == root) continue;
        int id = hk_part_make_dynamic(k->hk, 50.0f, part_filt(o, c)); /* setMass 50 */
        if (id < 0) continue;
        k->hk = id;
        k->dyn = 1;
        n++;
        float J[16];
        mat_mul(o->Wj[k->joint], o->W, J);
        float d[3] = { J[12] - o->W[12], J[13] - o->W[13], J[14] - o->W[14] }; /* the owner's */
        float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (!(l > 9.999999747378752e-05f)) continue;
        float s = force * (1.0f / l), I[3] = { d[0] * s, d[1] * s, d[2] * s };
        hk_body_linear_impulse(id, I);
        float r1 = rag_rand(rnd, ctx, -2.0f, 2.0f), r2 = rag_rand(rnd, ctx, -2.0f, 2.0f),
              r3 = rag_rand(rnd, ctx, -2.0f, 2.0f);
        float k0 = rag_rand(rnd, ctx, 0.0f, 0.3f);
        float a[3] = { I[0] * k0, I[1] * k0, I[2] * k0 }, b[3] = { r3, r2, r1 };
        float t[3] = { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
        hk_body_add_torque(id, t);
    }
    o->filt = 3;                         /* on every proxy's body */
    for (int c = 0; c < o->ncoll; c++) { /* (3 replaces a proxy's 0xff too) */
        o->coll[c].nocoll = 0;
        if (o->coll[c].hk >= 0) hk_body_set_layer(o->coll[c].hk, 3);
    }
    w->rebuild = 1;
    return n;
}
int eagl_objects_blast_parts(const EaglObjWorld *w, int i, const float c[3], float r, float (*pos)[3], int max) {
    if (!w || i < 0 || i >= w->n || !w->o[i].alive) return 0;
    const Obj *o = &w->o[i];
    int n = 0;
    for (int k = 0; k < o->ncoll && n < max; k++) { /* the proxies' bodies the blast's phantom (layer 34) meets */
        const ObjColl *q = &o->coll[k];
        if (q->hk < 0 || q->joint < 0 || q->nocoll) continue; /* (a 0xff proxy does not pair with layer 34) */
        float mn[3], mx[3];
        int kinds[3], mv;
        if (!hk_keyed_info(q->hk, mn, mx, kinds, &mv)) continue;
        float d2 = 0.0f;
        for (int a = 0; a < 3; a++) {
            float e = c[a] < mn[a] ? mn[a] - c[a] : c[a] > mx[a] ? c[a] - mx[a] : 0.0f;
            d2 += e * e;
        }
        if (d2 > r * r) continue;
        float M[16];
        mat_mul(o->Wj[q->joint], o->W, M);
        /* the proxy's */
        pos[n][0] = M[12];
        pos[n][1] = M[13];
        pos[n][2] = M[14];
        n++;
    }
    return n;
}
int eagl_objects_box_parts(const EaglObjWorld *w, int i, const float mn[3], const float mx[3]) {
    if (!w || i < 0 || i >= w->n || !w->o[i].alive) return 0;
    const Obj *o = &w->o[i];
    int n = 0;
    for (int k = 0; k < o->ncoll; k++) {
        const ObjColl *q = &o->coll[k];
        if (q->hk < 0 || q->joint < 0 || !coll_on(o, k)) continue; /* a proxy with a body in the world */
        if (part_filt(o, k) != 0x31u) continue;                    /* (0xff, a ragdoll's 3: 0) */
        float a[3], b[3];
        int kinds[3], mv;
        if (!hk_keyed_info(q->hk, a, b, kinds, &mv)) continue;
        if (a[0] > mx[0] || b[0] < mn[0] || a[1] > mx[1] || b[1] < mn[1] || a[2] > mx[2] || b[2] < mn[2]) continue;
        n++;
    }
    return n;
}
float eagl_objects_ragdoll_energy(const EaglObjWorld *w, int i) {
    return w && i >= 0 && i < w->n && w->o[i].ragdoll ? w->o[i].rag_energy : -1.0f;
}

void eagl_objects_set_npcs(EaglObjWorld *w, const void *const *id, const float *pos, const uint8_t *alive,
                           const uint8_t *knock, int n) {
    if (!w) return;
    if (n > w->capn) {
        const void **a = realloc(w->nid, n * sizeof(void *));
        float *p = realloc(w->npos, n * 12);
        uint8_t *al = realloc(w->nalive, n), *kn = realloc(w->nknock, n);
        if (a) w->nid = a;
        if (p) w->npos = p;
        if (al) w->nalive = al;
        if (kn) w->nknock = kn;
        if (!a || !p || !al || !kn) {
            w->nn = 0;
            return;
        }
        w->capn = n;
    }
    for (int j = 0; j < n; j++) {
        w->nid[j] = id[j];
        memcpy(w->npos + 3 * j, pos + 3 * j, 12);
        w->nalive[j] = alive[j];
        w->nknock[j] = knock[j];
    }
    w->nn = n;
}
/* MSGID_IDied from a destroyed NPC: every BasicDoor takes it -- the root
 * (Closed / Closing), Opening (the same), Open (then closes when +0xd8 and +0xd4 are 0): with
 * OpenOnNPCProximity and the NPC (its node's) at a position inside the volume, +0xd8 - 1 (not below 0) */
void eagl_objects_npc_died(EaglObjWorld *w, const void *id, const float pos[3]) {
    if (!w) return;
    for (int i = 0; i < w->n; i++) {
        Obj *o = &w->o[i];
        if (!o->alive || o->ctl != CTL_DOOR) continue;
        int k = eagl_ptrset_find(&o->nin, id);
        if (k >= 0) eagl_ptrset_remove_at(&o->nin, k); /* its proximity entity goes with the object */
        if (o->first || !o->on_npc || !pos || !door_volume(o, pos)) continue;
        if (--o->npcs < 0) o->npcs = 0;
        if (o->state == DOOR_OPEN && !o->npcs && !o->players) door_enter(w, o, DOOR_CLOSING);
    }
}

int eagl_objects_message(EaglObjWorld *w, int i, uint32_t crc) {
    if (!w || i < 0 || i >= w->n || !crc) return 0;
    Obj *o = &w->o[i];
    if (!o->alive) return 0;
    /* (GERA: anything a message changes is seen at the next visit) */
    wake(w, o);
    if (o->ctl == CTL_DOOR && !o->first) {
        if (o->state == DOOR_OPEN && crc == o->lock_crc) {
            o->locked = 1;
            door_enter(w, o, DOOR_CLOSING);
            return 1;
        }
        if (o->state == DOOR_CLOSED && crc == o->unlock_crc) {
            o->locked = 0;
            if (o->players || o->npcs) door_enter(w, o, DOOR_OPENING);
            return 1;
        }
    }
    if (o->vehc && w->msghook && w->msghook(w->mhctx, i, crc)) return 1; /* the vehicle components' user messages */
    int hit = 0;
    for (int k = 0; o->ctl == CTL_SAC && k < o->nsac; k++) {
        ObjSac *c = &o->sac[k];
        if (!c->start_crc || crc != c->start_crc) continue;
        hit = 1;
        if (c->working && !c->interruptible) continue;
        o->first = 0;
        c->working = c->played = 1;
        request(w, o, &c->work, c->has_work, c->wname);
        emit(w, o, EAGL_EV_WORK_START);
    }
    return hit;
}

int eagl_objects_start(EaglObjWorld *w, int i) {
    return w && i >= 0 && i < w->n && w->o[i].nsac ? eagl_objects_message(w, i, w->o[i].sac[0].start_crc) : 0;
}

/* ---- the mechanics' object side */
static Obj *obj_at(const EaglObjWorld *w, int i) {
    return w && i >= 0 && i < w->n ? &w->o[i] : NULL;
}
int eagl_objects_is_mech(const EaglObjWorld *w, int i) {
    const Obj *o = obj_at(w, i);
    return o && o->mech;
}
int eagl_objects_is_composite(const EaglObjWorld *w, int i) {
    const Obj *o = obj_at(w, i);
    return o && !o->mech && o->skel.n > 0;
}
int eagl_objects_twin(const EaglObjWorld *w, int i) {
    const Obj *o = obj_at(w, i);
    return o ? o->twin : -1;
}
int eagl_objects_twin_of(const EaglObjWorld *w, int i) {
    const Obj *o = obj_at(w, i);
    return o ? o->twin_of : -1;
}
/* AIObstacleAvoid (only with HasCollision): the static object's +0x1bd. Every static object is on the world's
 * list +0xfc (its, returns itself; the characters' return 0); the NPCs' steering
 * skips those without the flag. Its radius (+0x1b0): the half extents h of the model box as three
 * axis vectors, each length on the x87, then sqrt((hy^2 + hz^2) + hx^2) (53-bit), stored as a float. */
void eagl_objects_set_avoid(EaglObjWorld *w, int i) {
    Obj *o = obj_at(w, i);
    if (!o || o->avoid) return;
    float h[3];
    for (int a = 0; a < 3; a++) h[a] = (o->mbox[1][a] - o->mbox[0][a]) * 0.5f;
    o->avoid = 1;
    o->avoid_r = (float)sqrt(((double)h[1] * h[1] + (double)h[2] * h[2]) + (double)h[0] * h[0]);
    if (w->navoid == w->capavoid) {
        int c = w->capavoid ? w->capavoid * 2 : 16;
        int *n = realloc(w->avoid, sizeof(int) * (size_t)c);
        if (!n) {
            o->avoid = 0;
            return;
        }
        w->avoid = n;
        w->capavoid = c;
    }
    int k = w->navoid++;
    while (k > 0 && w->avoid[k - 1] > i) {
        w->avoid[k] = w->avoid[k - 1];
        k--;
    }
    w->avoid[k] = i;
}
/* the next AIObstacleAvoid object in the world (alive: a destroyed object replaced by its twin has left it; a hidden
 * one stays): its position (+0xa0) and radius; 0 at the end. *it starts at 0. */
int eagl_objects_obstacle(const EaglObjWorld *w, int *it, float pos[3], float *r) {
    while (w && *it < w->navoid) {
        const Obj *o = &w->o[w->avoid[(*it)++]];
        if (!o->alive) continue;
        pos[0] = o->W[12];
        pos[1] = o->W[13];
        pos[2] = o->W[14];
        *r = o->avoid_r;
        return 1;
    }
    return 0;
}
int eagl_objects_visible(const EaglObjWorld *w, int i) {
    const Obj *o = obj_at(w, i);
    return o && o->alive && o->vis;
}
void eagl_objects_set_visible(EaglObjWorld *w, int i, int vis) {
    Obj *o = obj_at(w, i);
    if (!o || o->vis == (vis != 0)) return;
    o->vis = vis != 0;
    obj_vis(w, o);
}
uint32_t eagl_objects_filter(const EaglObjWorld *w, int i) {
    const Obj *o = obj_at(w, i);
    return o ? o->filt : 0xffu;
}
/* the parts' bodies to the new filter; 0xff takes them out of the world */
static void coll_refresh(EaglObjWorld *w, Obj *o) {
    touch(w, o); /* (GERA: new bodies, to be driven) */
    for (int c = 0; c < o->ncoll; c++) {
        ObjColl *k = &o->coll[c];
        if (k->hk >= 0) {
            hk_body_remove(k->hk);
            k->hk = -1;
        }
        if (!o->alive || !coll_on(o, c) || !k->mcd) continue;
        float M[16];
        if (k->joint >= 0)
            mat_mul(o->Wj[k->joint], o->W, M);
        else
            memcpy(M, o->W, 64);
        k->hk = hk_keyed_body_create(M, k->mcd, k->mcdsz, part_filt(o, c));
        k->have_prev = 0;
    }
    w->rebuild = 1;
}
void eagl_objects_set_filter(EaglObjWorld *w, int i, uint32_t f) {
    Obj *o = obj_at(w, i);
    if (!o || o->filt == f) return;
    o->filt = f;
    /* (only a 3 replaces a 0xff proxy) */
    if (f == 3)
        for (int c = 0; c < o->ncoll; c++) o->coll[c].nocoll = 0;
    coll_refresh(w, o);
}
/* a bone proxy's (with a body +0xe4; 0xff is set unless the proxy already has it): the parts of
 * that joint keep their bodies at filter 0xff and leave the moving-triangle list. Returns the parts taken out. */
int eagl_objects_part_nocoll(EaglObjWorld *w, int i, int joint) {
    Obj *o = obj_at(w, i);
    if (!o || joint < 0) return 0;
    int n = 0;
    for (int c = 0; c < o->ncoll; c++) {
        ObjColl *k = &o->coll[c];
        if (k->joint != joint || k->nocoll) continue;
        k->nocoll = 1;
        n++;
        if (k->hk >= 0) hk_body_set_layer(k->hk, 0xffu);
    }
    if (n) w->rebuild = 1;
    return n;
}
int eagl_objects_models(const EaglObjWorld *w, int i) {
    const Obj *o = obj_at(w, i);
    return o && o->mech ? o->nmodel : 1;
}
int eagl_objects_model(const EaglObjWorld *w, int i) {
    const Obj *o = obj_at(w, i);
    return o && o->mech ? o->model : 0;
}
/* damage-state switch: the model (node +0x184), the old body deleted, a new one from the state's
 * collision set (or the model box when it has none: with no set), keyframed, and
 * */
void eagl_objects_set_model(EaglObjWorld *w, int i, int m) {
    Obj *o = obj_at(w, i);
    if (!o || !o->mech || m < 0 || m >= o->nmodel) return;
    o->model = m;
    int cs = m < o->ncset ? m : o->ncoll - 1;
    for (int c = 0; c < o->ncoll; c++) o->coll[c].off = c != cs;
    o->cset = cs;
    o->filt = 1;
    coll_refresh(w, o);
    obj_vis(w, o);
}
void eagl_objects_matrix(const EaglObjWorld *w, int i, float M[16]) {
    const Obj *o = obj_at(w, i);
    static const float I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    memcpy(M, o ? o->W : I, 64);
}
/* the body's reference point: the model box's centre in the world */
void eagl_objects_body_origin(const EaglObjWorld *w, int i, float p[3]) {
    const Obj *o = obj_at(w, i);
    if (!o) {
        p[0] = p[1] = p[2] = 0;
        return;
    }
    float c[3];
    for (int a = 0; a < 3; a++) c[a] = (o->mbox[0][a] + o->mbox[1][a]) * 0.5f;
    for (int a = 0; a < 3; a++) p[a] = c[0] * o->W[a] + c[1] * o->W[4 + a] + c[2] * o->W[8 + a] + o->W[12 + a];
}
/* the model box's eight corners through the world matrix: their world AABB (the render node's bounds) */
void eagl_objects_model_box(const EaglObjWorld *w, int i, float mn[3], float mx[3]) {
    const Obj *o = obj_at(w, i);
    if (!o) {
        for (int a = 0; a < 3; a++) mn[a] = mx[a] = 0;
        return;
    }
    memcpy(mn, o->mbox[0], 12);
    memcpy(mx, o->mbox[1], 12);
}
/* a placed static's local bounds object (+0xf8, class, built from the model box: centre
 * c = (mn + mx) / 2, half extents h = (mx - mn) / 2, identity axes) as its gives
 * it: c - h and c + h (the |h a| terms off the axis are 0) */
void eagl_objects_obb_box(const EaglObjWorld *w, int i, float mn[3], float mx[3]) {
    float a[3], b[3];
    eagl_objects_model_box(w, i, a, b);
    for (int k = 0; k < 3; k++) {
        float c = (a[k] + b[k]) * 0.5f, h = (b[k] - a[k]) * 0.5f, lo = c - h, hi = c + h;
        /* (with a NaN, both take hi) */
        mn[k] = hi > lo ? lo : hi;
        mx[k] = lo > hi ? lo : hi;
    }
}
void eagl_objects_world_box(const EaglObjWorld *w, int i, float mn[3], float mx[3]) {
    const Obj *o = obj_at(w, i);
    for (int a = 0; a < 3; a++) {
        mn[a] = INFINITY;
        mx[a] = -INFINITY;
    }
    if (!o) {
        for (int a = 0; a < 3; a++) mn[a] = mx[a] = 0;
        return;
    }
    for (int c = 0; c < 8; c++) {
        float l[3] = { o->mbox[c & 1][0], o->mbox[c >> 1 & 1][1], o->mbox[c >> 2 & 1][2] };
        for (int a = 0; a < 3; a++) {
            float x = l[0] * o->W[a] + l[1] * o->W[4 + a] + l[2] * o->W[8 + a] + o->W[12 + a];
            if (x < mn[a]) mn[a] = x;
            if (x > mx[a]) mx[a] = x;
        }
    }
}
/* the object's collidable in the world: alive, a filter other than 0xff and triangles in its active parts */
static int obj_tris(const EaglObjWorld *w, const Obj *o, int (*fn)(void *ctx, const float *t), void *ctx) {
    if (!o->alive) return 0;
    int any = 0;
    for (int c = 0; c < o->ncoll; c++) {
        if (!coll_on(o, c)) continue;
        const ObjColl *k = &o->coll[c];
        float M[16];
        coll_mat(o, k, M);
        for (uint32_t t = 0; t < k->t.ntri; t++) {
            float v[9];
            for (int q = 0; q < 3; q++) {
                const float *s = k->t.tri + t * 9 + q * 3;
                for (int a = 0; a < 3; a++) v[q * 3 + a] = s[0] * M[a] + s[1] * M[4 + a] + s[2] * M[8 + a] + M[12 + a];
            }
            any = 1;
            if (fn && fn(ctx, v)) return 1;
        }
    }
    (void)w;
    return fn ? 0 : any;
}
static float pt_tri_d2(const float p[3], const float *t) { /* squared distance from p to the triangle t (9 floats) */
    float a[3] = { t[0], t[1], t[2] }, b[3] = { t[3], t[4], t[5] }, c[3] = { t[6], t[7], t[8] };
    float ab[3], ac[3], ap[3], q[3];
    for (int k = 0; k < 3; k++) {
        ab[k] = b[k] - a[k];
        ac[k] = c[k] - a[k];
        ap[k] = p[k] - a[k];
    }
    float d1 = ab[0] * ap[0] + ab[1] * ap[1] + ab[2] * ap[2], d2 = ac[0] * ap[0] + ac[1] * ap[1] + ac[2] * ap[2];
    if (d1 <= 0 && d2 <= 0) {
        memcpy(q, a, 12);
        goto done;
    }
    float bp[3];
    for (int k = 0; k < 3; k++) bp[k] = p[k] - b[k];
    float d3 = ab[0] * bp[0] + ab[1] * bp[1] + ab[2] * bp[2], d4 = ac[0] * bp[0] + ac[1] * bp[1] + ac[2] * bp[2];
    if (d3 >= 0 && d4 <= d3) {
        memcpy(q, b, 12);
        goto done;
    }
    float vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0) {
        float v = d1 / (d1 - d3);
        for (int k = 0; k < 3; k++) q[k] = a[k] + v * ab[k];
        goto done;
    }
    float cp[3];
    for (int k = 0; k < 3; k++) cp[k] = p[k] - c[k];
    float d5 = ab[0] * cp[0] + ab[1] * cp[1] + ab[2] * cp[2], d6 = ac[0] * cp[0] + ac[1] * cp[1] + ac[2] * cp[2];
    if (d6 >= 0 && d5 <= d6) {
        memcpy(q, c, 12);
        goto done;
    }
    float vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0) {
        float v = d2 / (d2 - d6);
        for (int k = 0; k < 3; k++) q[k] = a[k] + v * ac[k];
        goto done;
    }
    float va = d3 * d6 - d5 * d4;
    if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) {
        float v = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        for (int k = 0; k < 3; k++) q[k] = b[k] + v * (c[k] - b[k]);
        goto done;
    }
    {
        float dn = 1.0f / (va + vb + vc), v = vb * dn, u = vc * dn;
        for (int k = 0; k < 3; k++) q[k] = a[k] + ab[k] * v + ac[k] * u;
    }
done:
    {
        float d[3] = { p[0] - q[0], p[1] - q[1], p[2] - q[2] };
        return d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
    }
}
typedef struct {
    const float *c;
    float r2;
} SphCtx;
static int sph_tri(void *ctx, const float *t) {
    const SphCtx *s = ctx;
    return pt_tri_d2(s->c, t) < s->r2;
}
int eagl_objects_sphere(const EaglObjWorld *w, int i, const float c[3], float r) {
    const Obj *o = obj_at(w, i);
    if (!o) return 0;
    SphCtx s = { c, r * r };
    if (obj_tris(w, o, sph_tri, &s)) return 1;
    /* (a point inside a closed box touches no face: inside the active parts' boxes counts) */
    return 0;
}
typedef struct {
    const float *a;
    float d[3];
    float best;
} RayCtx2;
static int ray_tri2(void *ctx, const float *t) {
    RayCtx2 *r = ctx;
    float e1[3], e2[3], p[3], s[3], q[3];
    for (int k = 0; k < 3; k++) {
        e1[k] = t[3 + k] - t[k];
        e2[k] = t[6 + k] - t[k];
        s[k] = r->a[k] - t[k];
    }
    p[0] = r->d[1] * e2[2] - r->d[2] * e2[1];
    p[1] = r->d[2] * e2[0] - r->d[0] * e2[2];
    p[2] = r->d[0] * e2[1] - r->d[1] * e2[0];
    float det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
    if (fabsf(det) < 1e-12f) return 0;
    float inv = 1.0f / det, u = (s[0] * p[0] + s[1] * p[1] + s[2] * p[2]) * inv;
    if (u < 0.0f || u > 1.0f) return 0;
    q[0] = s[1] * e1[2] - s[2] * e1[1];
    q[1] = s[2] * e1[0] - s[0] * e1[2];
    q[2] = s[0] * e1[1] - s[1] * e1[0];
    float v = (r->d[0] * q[0] + r->d[1] * q[1] + r->d[2] * q[2]) * inv;
    if (v < 0.0f || u + v > 1.0f) return 0;
    float h = (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]) * inv;
    if (h >= 0.0f && h < r->best) r->best = h;
    return 0;
}
int eagl_objects_ray(const EaglObjWorld *w, int i, const float a[3], const float b[3], float *frac) {
    const Obj *o = obj_at(w, i);
    if (!o) return 0;
    RayCtx2 r = { a, { b[0] - a[0], b[1] - a[1], b[2] - a[2] }, 1.0f };
    obj_tris(w, o, ray_tri2, &r);
    if (r.best >= 1.0f) return 0;
    if (frac) *frac = r.best;
    return 1;
}
const int *eagl_objects_dynobj(const EaglObjWorld *w) {
    return w ? w->dynobj : NULL;
}
const uint32_t *eagl_objects_dynfilt(const EaglObjWorld *w) {
    return w ? w->dynfilt : NULL;
}

const float *eagl_objects_dyncoll(const EaglObjWorld *w, uint32_t *ntri) {
    *ntri = w ? w->ndyn : 0;
    return w ? w->dyn : NULL;
}
const uint32_t *eagl_objects_dynbody(const EaglObjWorld *w) {
    return w ? w->dynbody : NULL;
}
CollMotion *eagl_objects_motion(EaglObjWorld *w, uint32_t *n) {
    *n = w ? w->nmot : 0;
    return w ? w->mot : NULL;
}

void eagl_objects_describe(const EaglObjWorld *w, void (*log)(const char *line)) {
    if (!w) return;
    for (int i = 0; i < w->n; i++) {
        const Obj *o = &w->o[i];
        char line[384];
        const Request *r = &o->req;
        if (o->ctl == CTL_NONE) {
            snprintf(line, sizeof(line), "  %-24s object %s", o->name, o->alive ? "alive" : "not alive");
            log(line);
            continue;
        }
        int j = o->npart > 1 ? o->part[1].joint : o->npart ? o->part[0].joint : 0; /* a moving part's bone */
        snprintf(line, sizeof(line),
                 "  %-24s %s%s%s%s players %d npcs %d  anim %s step %d/%d t %.4f%s  %s local (%.4f %.4f %.4f)", o->name,
                 o->ctl == CTL_DOOR ? "door " : "component",
                 o->ctl == CTL_DOOR ? DOOR_STATE[o->state]
                 : sac_working(o)   ? " working"
                                    : "",
                 o->locked ? " (locked)" : "", o->alive ? "" : " (not alive)", o->players, o->npcs,
                 r->name[0] ? r->name : "(none)", r->step, r->e.n, r->pb.time, r->done ? " done" : "",
                 o->skel.j[j].name, o->Wj[j][12], o->Wj[j][13], o->Wj[j][14]);
        log(line);
    }
}

void eagl_objects_free(EaglObjWorld *w) {
    if (w) {
        free(w->ganim);
        free(w->avoid);
        free(w->sbone);
        free(w->okey);
        free(w->opos);
        free(w->oupd);
        free(w->dirt);
        free(w->entn);
        free(w->ento);
        free(w->mm);
        free(w->gpu);
    }
    if (!w) return;
    for (int i = 0; i < w->n; i++) {
        Obj *o = &w->o[i];
        free(o->meshj);
        eagl_keyset_free(&o->oin);
        eagl_play_stop(&o->req.pb);
        for (int p = 0; p < o->npart; p++) {
            for (uint32_t k = 0; k < o->part[p].count; k++) { /* (a part without its own re-posed copies has none) */
                if (o->part[p].base) free(o->part[p].base[k]);
                if (o->part[p].benv) free(o->part[p].benv[k]);
            }
            free(o->part[p].base);
            free(o->part[p].benv);
        }
        for (int c = 0; c < o->ncoll; c++) {
            free(o->coll[c].t.tri);
            free(o->coll[c].mcd);
        }
        eagl_ptrset_free(&o->nin);
        free(o->sac);
        free(o->part);
        free(o->coll);
        free(o->pose);
        free(o->Wj);
        free(o->last);
        free(o->base);
        free(o->par);
        eagl_mvd_free(&o->mvd);
        free(o->fvd);
        free(o->px);
        if (o->skel_cur >= 0) o->skel = o->skel_own; /* (the alternates are freed below, once) */
        eagl_skel_free(&o->skel);
        free(o->skelbuf);
        for (int a = 0; a < 2; a++)
            if (o->has_skel_alt[a]) {
                eagl_skel_free(&o->skel_alt[a]);
                free(o->skelbuf_alt[a]);
            }
    }
    for (int i = 0; i < w->naso; i++) free(w->aso[i].b);
    free(w->aso);
    free(w->o);
    free(w->dyn);
    free(w->dynobj);
    free(w->dynjoint);
    free(w->dyncoll);
    free(w->dynbody);
    free(w->dynfilt);
    free(w->lay);
    free(w->mot);
    free(w->hidden);
    free(w->lu);
    free(w->meshlu);
    free(w->bankbuf);
    free(w->nid);
    free(w->npos);
    free(w->nalive);
    free(w->nknock);
    free(w->awake);
    free(w);
}

/* ---- the mover (eagl_obj.h) */
int eagl_objects_has_motion(const EaglObjWorld *w, int i) {
    const Obj *o = obj_at(w, i);
    return o && o->has_mvd;
}
void eagl_objects_motion_set(EaglObjWorld *w, int i) {
    Obj *o = (Obj *)obj_at(w, i);
    if (o && o->mvr) {
        eagl_mover_set(&o->mv, o->has_mvd ? &o->mvd : NULL);
        wake(w, o);
    }
}
void eagl_objects_motion_play(EaglObjWorld *w, int i, int start, int end, int msg, int cumtrans, int prel) {
    Obj *o = (Obj *)obj_at(w, i);
    if (!o || !o->mvr) return;
    wake(w, o);
    int placed = 0;
    eagl_mover_play(&o->mv, start, end, msg, cumtrans, prel, o->W, 1, &placed); /* (+0xa0: the object's script) */
    if (placed) mover_place(o);
}
/* a play (only with a mover, +0x150) sets +0x168 */
void eagl_objects_set_credit(EaglObjWorld *w, int i, int credit) {
    Obj *o = (Obj *)obj_at(w, i);
    if (o && o->mvr) o->credit = credit;
}
int eagl_objects_credit(const EaglObjWorld *w, int i) {
    const Obj *o = obj_at(w, i);
    return o ? o->credit : 0;
}
/* ---- CharacterProxy objects (eagl_obj.h) */
int eagl_objects_is_cproxy(const EaglObjWorld *w, int i) {
    const Obj *o = obj_at(w, i);
    return o && o->cproxy;
}
HkpProxy *eagl_objects_cproxy(EaglObjWorld *w, int i, float target[3], int *alive) {
    Obj *o = (Obj *)obj_at(w, i);
    if (!o || !o->cproxy) return NULL;
    if (!o->px && !(o->px = calloc(1, sizeof(HkpProxy)))) return NULL;
    if (o->px_fresh) { /* the phantom at the placement, the proxy's cinfo */
        o->px_fresh = 0;
        float R[9];
        for (int k = 0; k < 3; k++)
            for (int a = 0; a < 3; a++) R[3 * k + a] = o->PW[4 * k + a];
        hkp_init_box(o->px, o->PW + 12, o->phalf, R, o->filt);
        o->px->owner = i;
        o->px->kills = o->ckills;
    }
    o->px->layer = o->filt; /* (sets the phantom's filter too) */
    memcpy(target, o->PW + 12, 12);
    *alive = o->alive;
    return o->px;
}
void eagl_objects_motion_pause(EaglObjWorld *w, int i) {
    Obj *o = (Obj *)obj_at(w, i);
    if (o && o->mvr && o->mv.m) {
        eagl_mover_pause(&o->mv);
        wake(w, o);
    }
}
void eagl_objects_motion_resume(EaglObjWorld *w, int i) {
    Obj *o = (Obj *)obj_at(w, i);
    if (o && o->mvr && o->mv.m) {
        eagl_mover_resume(&o->mv);
        wake(w, o);
    }
}
/* The placed objects' proximity entities (the NPC enter / exit 0x15e / 0x15f of type 0: sent
 * whatever the owner, with no telegram only while the owner's AI is in mode 5, which
 * no vehicle AI reaches; 0x247 / 0x248 of type 2):
 *  - a composite's bone proxies (one per joint, position = its node's world translation +0xa0: bone x instance),
 *    updated every step while CanMove (+0x125); EnterRagdoll re-makes every proxy but JO_character_root's as
 *    type 2 (with a body or not; its inside sets kept): a proxy with a body follows it, one without takes the
 *    composite's parent frame (the level origin). Only ParticleArea (SpawnOnNPCEnter) and IrradianceVolumeTrigger
 *    take 0x247, so a CanMove wreck falling into a water ParticleArea splashes;
 *  - a placed static object (CStaticObj:; the mechanic spawner keeps it for
 *    eBinding_Mechanic (keep 1): AnimatedMovingMech, AnimatedCameraMech, TweakableExplodingMech, ...),
 *    updated only while (a mover +0x150 with +0x110 bit 1, playing) holds
 *    (+0xa0: its translation); while it does not, its inside set stays as it was (no exit);
 *  - removal (the owner destroyed) sends nothing.
 * Not here: guns (re-makes the gun's as type 2, and drops it when its owner's is set),
 * dump objects (type 2), powerups. key: (object + 1) << 10 | joint (1023 a static
 * object), 0xc0000000 | k a fixed bone, 0xe0000000 | k a fixed static (sbone); upd bit 0: updated this pass (else its
 * inside sets are kept), bit 1: made (again) since the last pass, a new entity: the inside sets start empty (nothing
 * sent for the old ones), EAGL_ENT_TYPE2: a type-2 entity. The creation update: the original forces one for every
 * bone proxy given a mesh part for every static it makes (before its keep
 * test), so a composite or a mech made inside a volume sends one 0x15e then; GERA makes it on the object's first feed
 * after each making alive. */
/* object i's entities from n on (born: the first feed since it was made alive); the new n */
static int ent_rows(const Obj *o, int i, int born, uint32_t *key, float *pos, uint8_t *upd, int n, int max) {
    /* a static object: its creation update for a
     * spawner-made one, then while its mover plays */
    if (!o->skel.n || o->mech || o->mvr) {
        if (!o->spawned && !o->mvr) return n;
        key[n] = (uint32_t)(i + 1) << 10 | 1023u;
        memcpy(pos + 3 * n, o->W + 12, 12);
        upd[n] = (uint8_t)(((born && o->spawned) || (o->mvr && o->mv.moving)) | (born ? 2 : 0));
        n++;
        return n;
    }
    if (!o->Wj) return n;
    int root = o->ragdoll ? eagl_skel_find(&o->skel, "JO_character_root") : -1;
    for (uint32_t j = 0; j < o->skel.n && j < 1023 && n < max; j++) {
        if (o->ragdoll && o->can_move && (int)j != root) { /* type 2 now, still updated every pass */
            float M[16];
            proxy_world(o, (int)j, root, M);
            key[n] = (uint32_t)(i + 1) << 10 | j;
            memcpy(pos + 3 * n, M + 12, 12);
            upd[n] = (uint8_t)(1 | EAGL_ENT_TYPE2 | (born ? 2 : 0));
            n++;
            continue;
        }
        int mj = 0;
        for (int k = 0; k < o->meshj_n; k++)
            if (o->meshj[k] == j) mj = 1;
        int live = o->can_move && (!o->ragdoll || (int)j == root); /* type 0 and updated every pass */
        if (!live && !(born && mj) && !mj) continue; /* (a non-CanMove joint with no mesh: never updated) */
        if (o->ragdoll && (int)j != root && !(born && mj)) continue; /* type 2, never updated (not CanMove) */
        float M[16];
        bone_world(o, (int)j, M);
        key[n] = (uint32_t)(i + 1) << 10 | j;
        memcpy(pos + 3 * n, M + 12, 12);
        upd[n] = (uint8_t)((live || (born && mj)) | (born ? 2 : 0));
        n++;
    }
    return n;
}
#ifdef GERA_PROF
/* an object whose entities were copied, against its own rows made again */
static int ent_differs(const EaglObjWorld *w, int i, const uint32_t *key, const float *pos, const uint8_t *upd) {
    static uint32_t k[1024];
    static float p[1024 * 3];
    static uint8_t u[1024];
    const Obj *o = &w->o[i];
    int n = o->alive ? ent_rows(o, i, o->prox_lives != o->lives + 1, k, p, u, 0, 1024) : 0, a = w->ento[i];
    return n != w->entn[i] ||
           (n && (memcmp(k, key + a, n * sizeof *k) || memcmp(p, pos + 3 * a, n * 12) || memcmp(u, upd + a, n)));
}
#endif
int eagl_objects_npc_entities(EaglObjWorld *w, uint32_t *key, float *pos, uint8_t *upd, int max) {
    int n = 0;
    if (!w) return 0;
    /* GERA: an object not touched since its last feed (which wasn't its first) has the same entities: copied
     * from the last call's */
    int dirt = dirt_ready(w), copy = dirt && w->ent_ok, whole = 1;
#ifdef GERA_PROF
    static uint32_t ck;
    const int chk = copy && ++ck % 16 == 0;
#endif
    for (int i = 0; i < w->n && n < max; i++) {
        if (copy && !(w->dirt[i] & DIRT_ENT)) {
            int c = w->entn[i], a = w->ento[i];
            OPF_N(21, 1);
            if (c > max - n) {
                c = max - n;
                whole = 0;
            }
            if (c) {
                memcpy(key + n, w->okey + a, c * sizeof(*key));
                memcpy(pos + 3 * n, w->opos + 3 * a, c * 12);
                memcpy(upd + n, w->oupd + a, c);
            }
            w->ento[i] = n;
            n += c;
#ifdef GERA_PROF
            if (chk && whole) {
                eagl_obj_dirt_chk[2]++;
                eagl_obj_dirt_chk[3] += ent_differs(w, i, key, pos, upd) != 0;
            }
#endif
            continue;
        }
        Obj *o = &w->o[i];
        int n0 = n, born = 0;
        if (o->alive) {
            born = o->prox_lives != o->lives + 1; /* (lives counts the re-makings; +1: made at the load) */
            o->prox_lives = o->lives + 1;
            n = ent_rows(o, i, born, key, pos, upd, n, max);
        }
        if (dirt) {
            /* (at most 1023 joints) */
            w->ento[i] = n0;
            w->entn[i] = (uint16_t)(n - n0);
            if (!born)
                w->dirt[i] &= (uint8_t)~DIRT_ENT;
            else
                w->dirt[i] |= DIRT_ENT;
        }
    }
    if (n >= max) whole = 0; /* (cut short: nothing to copy from next time) */
    for (int k = 0; k < w->nsbone && n < max; k++) {
        const float *q = w->sbone + 4 * k;
        key[n] = (q[3] == 2.0f ? 0xe0000000u : 0xc0000000u) | (uint32_t)k;
        memcpy(pos + 3 * n, q, 12);
        /* (the others made once, at the load) */
        upd[n] = (uint8_t)(q[3] == 1.0f || !w->sbone_done);
        n++;
    }
    w->sbone_done = 1;
    if (n > w->capo) { /* (kept for the doors' pass in eagl_objects_update) */
        uint32_t *a = realloc(w->okey, n * sizeof(uint32_t));
        float *b = realloc(w->opos, n * 12);
        uint8_t *c = realloc(w->oupd, n);
        if (a) w->okey = a;
        if (b) w->opos = b;
        if (c) w->oupd = c;
        if (a && b && c) w->capo = n;
    }
    w->on = n <= w->capo ? n : 0;
    w->ent_ok = dirt && whole && n <= w->capo;
    if (w->on) {
        memcpy(w->okey, key, n * sizeof(uint32_t));
        memcpy(w->opos, pos, n * 12);
        memcpy(w->oupd, upd, n);
    }
    return n;
}
/* a composite's bone proxies follow it in the proximity (+0x125 = CanMove), for 0x15e / 0x15f and,
 * after a ragdoll (type 2), 0x247 / 0x248: the IrradianceVolumeTriggers' take both */
int eagl_objects_can_move(const EaglObjWorld *w, int i) {
    const Obj *o = obj_at(w, i);
    return o && o->can_move;
}
int eagl_objects_motion_moving(const EaglObjWorld *w, int i) {
    const Obj *o = obj_at(w, i);
    return o && o->mv.moving;
}
const uint8_t *eagl_objects_fvd(const EaglObjWorld *w, int i, uint32_t *size) {
    const Obj *o = obj_at(w, i);
    *size = o ? o->fvd_n : 0;
    return o ? o->fvd : NULL;
}

/* ---- the checkpoint (eagl_ckpt.h) */
/* the level restart: every placed object as the level's load made it: destroyed
 * (its Havok bodies out) and made again (rest pose, the controller's first state, a mechanic's model 0), the
 * destroyed-state twins not alive; the AIObstacleAvoid list emptied (the mechanics' scripts set it again). The level
 * script then destroys the ones its spawners make later, as at the start. */
void eagl_objects_restart(EaglObjWorld *w) {
    if (!w) return;
    for (int i = 0; i < w->n; i++) {
        Obj *o = &w->o[i];
        eagl_objects_set_alive(w, i, 0);
        o->avoid = 0;
        o->avoid_r = 0.0f;
        o->gagwait = 0;
        if (!o->mech) o->vis = 1;
        if (o->mvr) mover_reset(o); /* made again where placed */
        eagl_objects_set_alive(w, i, o->twin_of < 0);
    }
    w->navoid = 0;
    w->nn = 0;
    w->rebuild = 1;
    wake_all(w);
}
/* a spawner's child state (the spawner's -> the object's): the object's matrix against its .bpd one
 * (the Havok body moved to it when read; GERA's placed objects never move: one bit), then the
 * BasicDoor's lock (+0xdc, one bit; the door's open / closed state is not kept: it comes back
 * closed) and a SkeletalAnimationComponent's SkeletalSaveEvent (+0x50 the animation, +0x54 its mode, 32 bits
 * each; read back plays it from its start: GERA 1 the idle, 2 the work animation). The work animation counts
 * from its start message on, also when it is over (only while it ran, so a lift that had arrived came back at
 * its start); an empty idle name plays nothing and stops nothing (no such file) */
void eagl_objects_ckpt_child(EaglObjWorld *w, int i, struct EaglCkpt_ *c) {
    Obj *o = obj_at(w, i);
    if (!o) return;
    wake(w, o); /* (GERA: a checkpoint read may move it or start a request) */
    /* a composite's matrix is not kept (its only sends the SkeletalSaveEvent): it is made where
     * placed, and its work animation, played again, takes it where it went (a tank, the pocket doors' root motion).
     * GERA: the one bit "as placed" stays in the stream (the format; an older file may hold a matrix there: read and
     * dropped) */
    int rm = o->skel.n && !o->mvr && !o->mech;
    float M[16];
    memcpy(M, rm ? o->W0 : o->W, 64);
    eagl_ckpt_matrix(c, rm ? o->W0 : o->W, M);
    if (o->ctl == CTL_DOOR) {
        uint8_t l = (uint8_t)(o->locked != 0);
        eagl_ckpt_bool(c, &l);
        if (eagl_ckpt_reading(c)) o->locked = l;
    } else if (o->ctl == CTL_SAC) {
        int first = o->first; /* each component's own save event, in creation order */
        for (int k = 0; k < o->nsac; k++) {
            ObjSac *s = &o->sac[k];
            int32_t anim = (int32_t)eagl_crc32(s->played ? s->wname : s->iname), mode = s->played ? 2 : first ? 0 : 1;
            eagl_ckpt_int(c, &anim, 32);
            eagl_ckpt_int(c, &mode, 32);
            if (!eagl_ckpt_reading(c)) continue;
            if (mode == 2) {
                o->first = 0;
                s->played = 1;
                s->working = s->work_on != 0;
                request(w, o, &s->work, s->has_work, s->wname);
            } else if (mode == 1) {
                o->first = 0;
                s->played = s->working = 0;
                if (s->has_idle) request(w, o, &s->idle, 1, s->iname);
            }
        }
    }
}
/* ---- the vehicle components (eagl_vehicle.c) */
void eagl_objects_set_pose_hook(EaglObjWorld *w, int (*fn)(void *ctx, int obj, EaglJointPose *pose, float dt),
                                void *ctx) {
    if (w) {
        w->posehook = fn;
        w->phctx = ctx;
        wake_all(w);
    }
}
int eagl_objects_joint_index(const EaglObjWorld *w, int i, const char *joint) {
    const Obj *o = obj_at(w, i);
    return o && o->skel.n && joint && joint[0] ? eagl_skel_find(&o->skel, joint) : -1;
}
/* (host checks) a moving triangle's bone */
const char *eagl_objects_dyn_joint_name(const EaglObjWorld *w, uint32_t k) {
    if (!w || k >= w->ndyn || !w->dynjoint) return NULL;
    const Obj *o = obj_at(w, w->dynobj[k]);
    int j = w->dynjoint[k];
    return o && j >= 0 && (uint32_t)j < o->skel.n ? o->skel.j[j].name : NULL;
}
const int32_t *eagl_objects_joint_parents(EaglObjWorld *w, int i, int *n) {
    Obj *o = obj_at(w, i);
    *n = 0;
    if (!o || !o->skel.n) return NULL;
    if (!o->par && (o->par = malloc(o->skel.n * sizeof(int32_t))))
        for (uint32_t k = 0; k < o->skel.n; k++) o->par[k] = o->skel.j[k].parent;
    *n = o ? (int)o->skel.n : 0;
    return o->par;
}
/* a moving triangle's collision part (coll_tri_obj gives its object); -1 none */
int eagl_objects_dyn_part(const EaglObjWorld *w, uint32_t dyn) {
    return w && w->dyncoll && dyn < w->ndyn ? w->dyncoll[dyn] : -1;
}
/* the world frame of object i's collision part k now (coll_mat: the bone's world x the object, a physics prop's body,
 * the object's matrix for a local part, else the world): the property-1 owner's for the parts' bodies (a
 * composite's bone proxy, a CStaticObj); 0 when the object is gone (not alive) or k is not a part */
int eagl_objects_part_frame(const EaglObjWorld *w, int i, int k, float M[16]) {
    const Obj *o = obj_at(w, i);
    if (!o || !o->alive || k < 0 || k >= o->ncoll) return 0;
    coll_mat(o, &o->coll[k], M);
    return 1;
}
int eagl_objects_joint_world_at(const EaglObjWorld *w, int i, int j, float M[16]) {
    const Obj *o = obj_at(w, i);
    if (!o || !o->alive || j < 0 || (uint32_t)j >= o->skel.n) return 0;
    bone_world(o, j, M);
    return 1;
}
void eagl_objects_set_msg_hook(EaglObjWorld *w, int (*fn)(void *ctx, int obj, uint32_t crc), void *ctx) {
    if (w) {
        w->msghook = fn;
        w->mhctx = ctx;
    }
}
void eagl_objects_set_telegram_hook(EaglObjWorld *w, void (*fn)(void *ctx, int obj, int id), void *ctx) {
    if (w) {
        w->telhook = fn;
        w->thctx = ctx;
    }
}
/* the object's collision part k: its Havok body (-1 none), *joint its bone (-1 none); -2 past the last part */
int eagl_objects_part_hk(const EaglObjWorld *w, int i, int k, int *joint) {
    const Obj *o = obj_at(w, i);
    if (!o || k < 0 || k >= o->ncoll) return -2;
    if (joint) *joint = o->coll[k].joint;
    return o->coll[k].hk;
}
/* the object's collision part whose Havok body is hk (a composite's bone proxy: its +0xdc, the bone's CRC, ->
 * the skeleton's joint record +0x48) */
int eagl_objects_hk_part(const EaglObjWorld *w, int i, int hk, uint32_t *bone_crc) {
    const Obj *o = obj_at(w, i);
    if (!o || !o->alive || hk < 0) return 0;
    for (int c = 0; c < o->ncoll; c++) {
        const ObjColl *k = &o->coll[c];
        if (k->hk != hk) continue;
        if (bone_crc) *bone_crc = k->joint >= 0 && (uint32_t)k->joint < o->skel.n ? o->skel.j[k->joint].hash : 0u;
        return 1;
    }
    return 0;
}

/* the level's teardown: the placed objects' module side: the material UV animations, the missing-animation
 * count; every static of the level's as at the process start (eagl_reset.h) */
#define EAGL_OBJECTS_LEVEL_FREE_INIT(X) X(g_nma) X(g_cma) X(g_ma) X(g_missing_anims) X(g_ma_tag)
#define EAGL_OBJECTS_LEVEL_FREE_ZERO(X)
LEVEL_STATE(EAGL_OBJECTS_LEVEL_FREE_INIT, EAGL_OBJECTS_LEVEL_FREE_ZERO)
void eagl_objects_level_free(void) {
    eagl_matanim_reset();
    level_state_reset();
}
