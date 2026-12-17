/* Sprite particle systems: see eagl_part.h. Original GERA code.
 * Arithmetic follows the executable: float32 where it uses SSE, double where it uses the x87 (53-bit), rounded to
 * float at each store; tools/particle.py is the reference (tools/parttest.c compares the two). */
#pragma GCC optimize("fp-contract=off")
#include "particle/eagl_part.h"
#include "render/eagl_irr.h"
#include "particle/eagl_mpart.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "core/bytes.h"
#include "core/eagl_bpd.h"
#include "core/vecmath.h"
#include "particle/crcidx.h"

#define POOL 128
/* GERA: slots past the pool for the systems eagl_parts_create_aux makes (the MP avatar's muzzle copies): outside the
 * pool's count, so the campaign's own systems are admitted and placed as before; NSYS is also where the mesh systems'
 * render items start (POOL + i before). None without THIRDPERSON_EXPERIMENT (no avatar) */
#ifdef THIRDPERSON_EXPERIMENT
#define AUX 32
#else
#define AUX 0
#endif
#define NSYS (POOL + AUX)
static const float VB = 59.939998626708984f;
static const float SIXTY_INV = 0.01666666753590107f;
static const double R31 = 4.656612873077393e-10;

/* ---------------------------------------------------------------- definitions */
typedef struct {
    uint32_t type;
    char tex[64];
    void *texh;
    int prio, rt, a_start, a_startmax, a_end, emit_delay, emit_rate, uvtype, hcount, vcount;
    uint8_t c_start[3], c_startmax[3], c_end[3], c_endmax[3];
    int disable_fog, orient, must_visible;
    float part_life, sys_life, loc_max[3], loc_min[3], accel[3], vel_max[3], vel_min[3], end_scale, h_max, w_max, w_min,
        h_min, spin_min, spin_max, fade_in, fade_out, depth_bias, end_scale_y, uvrate, axis[3], force[3], irr,
        normal[3], cull, clipfade;
} Def;

struct Sys;
typedef struct Sys {
    int used, gen;
    const Def *d;
    int alive, emitting, autorel, fp_only, bucket;
    int spin, fades, infinite, indexed, has_axis, has_force, has_normal;
    float t_start, t_stop, a0, a1, a2; /* +0x278 / +0x27c / +0x280 / +0x284 / +0x288 */
    uint32_t seed;                     /* +0x28c */
    float local[16], world[16];
    EaglPartParent parent;
    void *pctx;
    int updated, rupdated, must_visible, vis_count;
    float accel[3], force[3], evel[3], eacc[3], axis[3], normal[3]; /* evel +0x200, eacc +0x210 (local) */
    float wvel[3], wacc[3]; /* +0x1d0 / +0x1e0: the world velocity / acceleration */
    int moving;             /* +0x2a6 bit 3: the emitter moves */
    float fa, fb, fc;
    uint8_t c_start[3], c_startmax[3], c_end[3], c_endmax[3];
    /* +0x2a6 bit 2; +0x180 / +0x190 / +0x1c0 */
    int bbox;
    float bmin[3], bmax[3], bcen[3];
    float bmin0[3], bmax0[3]; /* +0x1a0 / +0x1b0: the static box (bounds' cached part) */
    int vol;                  /* +0x2a4: the irradiance volume applied (-1: none) */
    uint32_t vin[2];          /* GERA: the IrradianceVolumeTriggers containing it (first 64) */
    int next;                 /* the used list, newest first */
    /* GERA (logging): eagl_parts_watch */
    int watch, wframes;
    uint32_t wtag;
    /* made by a projectile this frame (eagl_parts_projectiles): no render update yet */
    int late;
} Sys;

typedef struct {
    uint32_t key;
    int sys;
} HItem;
struct EaglParts {
    Def *def;
    int ndef;
    CrcIdx idx; /* GERA: the definitions by CRC (find_def) */
    EaglMParts *mp; /* the MESHPARTICLES definitions and systems (eagl_mpart.c) */
    void (*mdraw)(void *ctx, int model, const float (*M)[16], int n);
    void *mctx;
    float (*mmat)[16]; /* a mesh system's particle matrices (draw) */
    /* nused: the pool's (0 .. POOL - 1); naux: the aux slots' */
    Sys sys[NSYS];
    int head, nused, naux;
    float clock;
    uint32_t (*rand)(void *);
    void *rctx;
    EaglPartCam cam;
    int have_cam;
    /* (bucket 0xd also takes the mesh systems') */
    HItem heap[0x23][NSYS + 64];
    int nheap[0x23];
    const EaglIrr *irr; /* the level's irradiance volumes (Irradiance definitions) */
    int haze;           /* this frame drew a RenderType 3 system: the screen blur runs */
    EaglPartQuad *q;
    int capq;
    int qcap; /* GERA: at most this many quads a system (eagl_parts_set_qcap) */
    /* GERA: quads generated outside the draw (eagl_parts_set_pregen) */
    EaglPartPregen pregen;
    void *pgctx;
    void (*wlog)(const char *line); /* GERA (logging): the watched systems' render state */
    int late_on;                    /* inside the projectiles' passes (eagl_parts_projectiles) */
};

static uint32_t def_type(const void *t, int i) {
    return ((const Def *)t)[i].type;
}
/* the first definition of the CRC (GERA: through the sorted index, crcidx.h) */
static const Def *find_def(const EaglParts *P, uint32_t t) {
    int i = crcidx_lookup(&P->idx, P->def, P->ndef, def_type, t);
    return i >= 0 ? &P->def[i] : NULL;
}

static void load_def(Def *d, const uint8_t *lfc, uint32_t size, uint32_t off, uint32_t na) {
    memset(d, 0, sizeof(*d));
    struct {
        const char *n;
        int kind;
        void *p;
    } F[] = {
        { "ObjectType", 0, &d->type },
        { "Priority", 0, &d->prio },
        { "RenderType", 0, &d->rt },
        { "AlphaStart", 0, &d->a_start },
        { "AlphaStartMax", 0, &d->a_startmax },
        { "AlphaEnd", 0, &d->a_end },
        { "ColorEndR", 3, &d->c_end[0] },
        { "ColorEndG", 3, &d->c_end[1] },
        { "ColorEndB", 3, &d->c_end[2] },
        { "ColorEndMaxR", 3, &d->c_endmax[0] },
        { "ColorEndMaxG", 3, &d->c_endmax[1] },
        { "ColorEndMaxB", 3, &d->c_endmax[2] },
        { "ColorStartR", 3, &d->c_start[0] },
        { "ColorStartG", 3, &d->c_start[1] },
        { "ColorStartB", 3, &d->c_start[2] },
        { "ColorStartMaxR", 3, &d->c_startmax[0] },
        { "ColorStartMaxG", 3, &d->c_startmax[1] },
        { "ColorStartMaxB", 3, &d->c_startmax[2] },
        { "DisableFog", 2, &d->disable_fog },
        { "EmitDelay", 0, &d->emit_delay },
        { "EmitRate", 0, &d->emit_rate },
        { "PartLifetime", 1, &d->part_life },
        { "SysLifetime", 1, &d->sys_life },
        { "LocMaxX", 1, &d->loc_max[0] },
        { "LocMaxY", 1, &d->loc_max[1] },
        { "LocMaxZ", 1, &d->loc_max[2] },
        { "LocMinX", 1, &d->loc_min[0] },
        { "LocMinY", 1, &d->loc_min[1] },
        { "LocMinZ", 1, &d->loc_min[2] },
        { "PartAccelX", 1, &d->accel[0] },
        { "PartAccelY", 1, &d->accel[1] },
        { "PartAccelZ", 1, &d->accel[2] },
        { "VelMaxX", 1, &d->vel_max[0] },
        { "VelMaxY", 1, &d->vel_max[1] },
        { "VelMaxZ", 1, &d->vel_max[2] },
        { "VelMinX", 1, &d->vel_min[0] },
        { "VelMinY", 1, &d->vel_min[1] },
        { "VelMinZ", 1, &d->vel_min[2] },
        { "SizeEndScale", 1, &d->end_scale },
        { "SizeMaxHeight", 1, &d->h_max },
        { "SizeMaxWidth", 1, &d->w_max },
        { "SizeMinWidth", 1, &d->w_min },
        { "SizeMinHeight", 1, &d->h_min },
        { "SpinMinRPS", 1, &d->spin_min },
        { "SpinMaxRPS", 1, &d->spin_max },
        { "FadeInStop", 1, &d->fade_in },
        { "FadeOutStart", 1, &d->fade_out },
        { "DepthBias", 1, &d->depth_bias },
        { "SizeEndScaleY", 1, &d->end_scale_y },
        { "OrientEmitter", 2, &d->orient },
        { "IndexUVType", 0, &d->uvtype },
        { "HorizCount", 0, &d->hcount },
        { "VertCount", 0, &d->vcount },
        { "UVAnimRate", 1, &d->uvrate },
        { "AxisX", 1, &d->axis[0] },
        { "AxisY", 1, &d->axis[1] },
        { "AxisZ", 1, &d->axis[2] },
        { "WorldForceX", 1, &d->force[0] },
        { "WorldForceY", 1, &d->force[1] },
        { "WorldForceZ", 1, &d->force[2] },
        { "Irradiance", 1, &d->irr },
        { "NormalX", 1, &d->normal[0] },
        { "NormalY", 1, &d->normal[1] },
        { "NormalZ", 1, &d->normal[2] },
        { "CullDistance", 1, &d->cull },
        { "MustStartVisible", 2, &d->must_visible },
        { "ClipFadeDistance", 1, &d->clipfade },
    };
    const int NF = (int)(sizeof(F) / sizeof(F[0]));
    /* GERA (load time): the field names' CRCs once, not per attribute and field (bit-serial CRCs were ~half the level
     * load's main-thread work); the names are constant, the matching unchanged */
    static uint32_t FH[sizeof(F) / sizeof(F[0])];
    static int fh_ok;
    if (!fh_ok) {
        for (int i = 0; i < NF; i++) FH[i] = eagl_crc32(F[i].n);
        fh_ok = 1;
    }
    uint32_t th = eagl_crc32("TextureName");
    for (uint32_t k = 0; k < na; k++) {
        if (off + 4 * k + 4 > size) break;
        uint32_t ro = rd32(lfc + off + 4 * k);
        if (ro + 16 > size) continue;
        uint32_t ah = rd32(lfc + ro), v = rd32(lfc + ro + 12);
        if (ah == th) {
            if (v > 0 && v < size) {
                size_t n = strnlen((const char *)lfc + v, size - v);
                if (n >= sizeof(d->tex)) n = sizeof(d->tex) - 1;
                memcpy(d->tex, lfc + v, n);
                d->tex[n] = 0;
            }
            continue;
        }
        for (int i = 0; i < NF; i++) {
            if (FH[i] != ah) continue;
            switch (F[i].kind) {
                case 0: memcpy(F[i].p, &v, 4); break;
                case 1: memcpy(F[i].p, &v, 4); break;
                case 2: *(int *)F[i].p = v != 0; break;
                case 3: *(uint8_t *)F[i].p = (uint8_t)v; break;
            }
            break;
        }
    }
    d->h_max = d->h_max * 0.699999988079071f;
    d->w_max = d->w_max * 0.6363636255264282f;
    d->h_min = d->h_min * 0.699999988079071f;
    d->w_min = d->w_min * 0.6363636255264282f;
    if (d->end_scale_y == 0.0f) d->end_scale_y = d->end_scale;
    if (d->emit_delay < 1) d->emit_delay = 1;
    if (d->emit_rate < 1) d->emit_rate = 1;
    for (int i = 0; i < 3; i++) {
        if (d->loc_max[i] < d->loc_min[i]) d->loc_max[i] = d->loc_min[i];
        if (d->vel_max[i] < d->vel_min[i]) d->vel_max[i] = d->vel_min[i];
    }
}

EaglParts *eagl_parts_init(const uint8_t *lfc, uint32_t size, uint32_t (*rand)(void *), void *rctx,
                           void *(*tex)(void *ctx, const char *name), void *tctx) {
    EaglParts *P = calloc(1, sizeof(EaglParts));
    if (!P) return NULL;
    P->rand = rand;
    P->rctx = rctx;
    P->head = -1;
    P->qcap = 0x7fffffff;
    if (lfc && size >= 16) {
        uint32_t n = rd32(lfc + 8), tab = rd32(lfc + 12), pc = eagl_crc32("PARTICLE");
        P->def = calloc(n ? n : 1, sizeof(Def));
        for (uint32_t i = 0; i < n && P->def && tab + 12 * i + 12 <= size; i++) {
            const uint8_t *e = lfc + tab + 12 * i;
            if (rd32(e) != pc) continue;
            load_def(&P->def[P->ndef], lfc, size, rd32(e + 8), rd32(e + 4));
            Def *d = &P->def[P->ndef++];
            if (tex && d->tex[0]) d->texh = tex(tctx, d->tex);
        }
    }
    crcidx_build(&P->idx, P->def, P->ndef, def_type); /* (no room: find_def scans) */
    /* the MESHPARTICLES after the PARTICLE definitions into the one map; a CRC a sprite definition already
     * has is dropped ("duplicate"), so a name is a sprite or a mesh system, never both */
    P->mp = eagl_mparts_init(lfc, size, rand, rctx);
    for (int i = 0; P->mp && i < eagl_mparts_ndefs(P->mp); i++) /* (-2: shadowed) */
        if (find_def(P, eagl_mparts_def_type(P->mp, i))) eagl_mparts_set_model(P->mp, i, 0.0f, -2);
    P->mmat = malloc(100 * sizeof(*P->mmat));
    return P;
}
void eagl_parts_set_rand(EaglParts *P, uint32_t (*rand)(void *), void *ctx) {
    if (P) {
        P->rand = rand;
        P->rctx = ctx;
        eagl_mparts_set_rand(P->mp, rand, ctx);
    }
}
void eagl_parts_free(EaglParts *P) {
    if (P) {
        free(P->def);
        crcidx_free(&P->idx);
        eagl_mparts_free(P->mp);
        free(P->mmat);
        free(P->q);
        free(P);
    }
}
/* a mesh-particle name: a MESHPARTICLES definition no PARTICLE shadows */
int eagl_parts_is_mesh(const EaglParts *P, uint32_t t) {
    return P && !find_def(P, t) && eagl_mparts_def(P->mp, t) >= 0;
}
EaglMParts *eagl_parts_mesh(EaglParts *P) {
    return P ? P->mp : NULL;
}
void eagl_parts_set_mesh_draw(EaglParts *P, void (*fn)(void *ctx, int model, const float (*M)[16], int n), void *ctx) {
    if (P) {
        P->mdraw = fn;
        P->mctx = ctx;
    }
}
int eagl_parts_ndefs(const EaglParts *P) {
    return P ? P->ndef : 0;
}
int eagl_parts_has_def(const EaglParts *P, uint32_t t) {
    return P && find_def(P, t) != NULL;
}
float eagl_parts_def_lifetime(const EaglParts *P, uint32_t t) {
    const Def *d = P ? find_def(P, t) : NULL;
    return d ? d->sys_life : -1.0f;
}
float eagl_parts_mesh_cull(const EaglParts *P, uint32_t t) {
    return P ? eagl_mparts_def_cull(P->mp, eagl_mparts_def(P->mp, t)) : 0.0f;
}
float eagl_parts_def_cull(const EaglParts *P, uint32_t t) {
    const Def *d = P ? find_def(P, t) : NULL;
    return d ? d->cull : -1.0f;
}
int eagl_parts_count(const EaglParts *P) {
    return P ? P->nused + P->naux : 0;
}
const char *eagl_parts_texture(const EaglParts *P, uint32_t t) {
    const Def *d = P ? find_def(P, t) : NULL;
    return d ? d->tex : "";
}
int eagl_parts_render_type(const EaglParts *P, uint32_t t) {
    const Def *d = P ? find_def(P, t) : NULL;
    return d ? d->rt : -1;
}

/* ---------------------------------------------------------------- small helpers (float32 as SSE) */
static const float IDENT[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
static void norm_x87(float v[3]) { /* length on the x87 (x^2 + z^2 + y^2), then SSE */
    float L = (float)sqrt((double)v[0] * v[0] + (double)v[2] * v[2] + (double)v[1] * v[1]);
    if (L == 0.0f) return;
    float r = 1.0f / L;
    v[0] = r * v[0];
    v[1] = r * v[1];
    v[2] = r * v[2];
}
static void rowmul(const float v[3], const float *M, float o[3]) { /* v (row) x 3x3 rows of M */
    for (int c = 0; c < 3; c++) {
        float t = v[2] * M[8 + c];
        t = t + v[1] * M[4 + c];
        o[c] = t + v[0] * M[c];
    }
}
static void xform(const float p[3], const float *M, float o[3]) {
    for (int c = 0; c < 3; c++) {
        float t = p[2] * M[8 + c];
        t = t + p[1] * M[4 + c];
        t = t + p[0] * M[c];
        o[c] = t + M[12 + c];
    }
}
static void mdot_rows(const float *M, const float v[3], float o[3]) {
    for (int r = 0; r < 3; r++) {
        float t = M[4 * r + 2] * v[2];
        t = t + M[4 * r + 1] * v[1];
        o[r] = t + v[0] * M[4 * r];
    }
}
static void matmul(const float *A, const float *B, float *O) {
    float T[16];
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) {
            double s = 0;
            for (int k = 0; k < 4; k++) s += (double)A[4 * r + k] * B[4 * k + c];
            T[4 * r + c] = (float)s;
        }
    memcpy(O, T, 64);
}
static void orthonormal(float *M) {
    float r0[3] = { M[0], M[1], M[2] };
    norm_x87(r0);
    float dd = M[4] * r0[0];
    dd = dd + r0[1] * M[5];
    dd = dd + r0[2] * M[6];
    float r1[3];
    for (int i = 0; i < 3; i++) r1[i] = M[4 + i] - r0[i] * dd;
    norm_x87(r1);
    float d0 = M[8] * r0[0];
    d0 = d0 + r0[1] * M[9];
    d0 = d0 + r0[2] * M[10];
    float d1 = r1[0] * M[8];
    d1 = d1 + r1[1] * M[9];
    d1 = d1 + r1[2] * M[10];
    float r2[3];
    for (int i = 0; i < 3; i++) {
        float t = M[8 + i] - r0[i] * d0;
        r2[i] = t - r1[i] * d1;
    }
    norm_x87(r2);
    memcpy(M, r0, 12);
    M[3] = 0;
    memcpy(M + 4, r1, 12);
    M[7] = 0;
    memcpy(M + 8, r2, 12);
    M[11] = 0;
    M[15] = 1.0f;
}
/* rounding as the x86 does it: NaN and out of range give 0x80000000 (ARM would saturate) */
static int rint_f(float x) {
    return x == x && x >= -2147483648.0f && x < 2147483648.0f ? (int)lrintf(x) : INT32_MIN;
}
static int trunc_f(float x) {
    return x == x && x > -2147483648.0f && x < 2147483648.0f ? (int)x : INT32_MIN;
}
static uint32_t lcg_next(uint32_t s) {
    return s * 0x41c64e6du + 0x3039u;
}
static uint32_t skip(uint32_t s, int n) {
    for (int i = 0; i < n * 11; i++) s = lcg_next(s);
    return s;
}
/* (GERA) nine LCG steps at once: s -> A^9 s + C (1 + A + ... + A^8), mod 2^32 (the same value as nine lcg_next() calls)
 */
#define LCG9_A 0x0ffa0f0du
#define LCG9_C 0xaf5aad71u

static float SIN_TAB[512][2];
static int g_tab;
static void tab_init(void) {
    if (g_tab) return;
    for (int i = 0; i < 512; i++) {
        double a = (double)i * 0.703125 * (double)0.01745329238474369f;
        SIN_TAB[i][0] = (float)sin(a);
        SIN_TAB[i][1] = (float)cos(a);
    }
    g_tab = 1;
}
static void rot_axis(const float ax[3], float ang, float *M) {
    if (ang == 0.0f) {
        memcpy(M, IDENT, 64);
        return;
    }
    int i = (int)lrint((double)81.32817077636719f * (double)ang) & 0x1ff;
    float s = SIN_TAB[i][0], c = SIN_TAB[i][1], x = ax[0], y = ax[1], z = ax[2], t = 1.0f - c;
    M[0] = x * x * t + c;
    M[1] = z * s + x * t * y;
    M[2] = x * z * t - s * y;
    M[3] = 0;
    M[4] = x * t * y - z * s;
    M[5] = y * y * t + c;
    M[6] = x * s + z * t * y;
    M[7] = 0;
    M[8] = s * y + x * z * t;
    M[9] = z * t * y - x * s;
    M[10] = z * z * t + c;
    M[11] = 0;
    M[12] = M[13] = M[14] = 0;
    M[15] = 1.0f;
}
static int bucket_of(int rt) {
    return rt == 3 ? 0x10 : rt == 7 ? 0x16 : rt == 8 ? 0x17 : rt >= 0 && rt < 3 ? 0x0d : rt > 3 && rt < 7 ? 0x1a : -1;
}

/* ---------------------------------------------------------------- systems */
static Sys *get(const EaglParts *P, int h) {
    if (!P || h < 0) return NULL;
    int i = h & 0xff;
    if (i >= NSYS) return NULL;
    Sys *s = (Sys *)&P->sys[i];
    return s->used && s->gen == (h >> 8) ? s : NULL;
}
static void reset_dynamics(Sys *s) { /* (+) */
    const Def *d = s->d;
    /* +0x200 = +0x1d0 and +0x210 = +0x1e0 as they are (world values, not turned into the frame: only
     * does that, for +0x200); both 0 unless a velocity was given (eagl_parts_set_velocity) */
    memcpy(s->evel, s->wvel, 12);
    memcpy(s->eacc, s->wacc, 12);
    memcpy(s->accel, d->accel, 12);
    if (s->has_axis) {
        memcpy(s->axis, d->axis, 12);
        if (s->has_normal) memcpy(s->normal, d->normal, 12);
    }
    if (s->has_force) { /* the world force in local space: f x inverse(world) */
        const float *W = s->world;
        for (int c = 0; c < 3; c++) {
            float t = d->force[2] * W[4 * c + 2];
            t = t + d->force[1] * W[4 * c + 1];
            s->force[c] = t + W[4 * c] * d->force[0];
        }
    } else
        s->force[0] = s->force[1] = s->force[2] = 0;
}
static void release(EaglParts *P, Sys *s) {
    int i = (int)(s - P->sys);
    for (int *p = &P->head; *p >= 0; p = &P->sys[*p].next)
        if (*p == i) {
            *p = s->next;
            break;
        }
    /* (handles stay below bit 30: the mesh systems') */
    s->used = 0;
    s->gen = (s->gen + 1) & 0x3fffff;
    if (i >= POOL)
        P->naux--;
    else
        P->nused--;
}
static void sys_kill(EaglParts *P, Sys *s) {
    if (!s->autorel) s->alive = 0;
    release(P, s);
}

#define MH       0x40000000 /* a mesh system's handle: MH | eagl_mpart's */
#define IS_MH(h) ((h) >= 0 && ((h) & MH))
static int sys_new(EaglParts *P, const Def *d, int i, uint32_t seed, int first_person);
int eagl_parts_create(EaglParts *P, uint32_t type, int first_person) {
    if (!P) return -1;
    const Def *d = find_def(P, type);
    if (!d) { /* the map's entry is a mesh definition */
        int m = first_person ? -1 : eagl_mparts_create(P->mp, type);
        return m < 0 ? -1 : MH | m;
    }
    int free_ = POOL - P->nused;
    if (!((d->prio > 0 && free_ > 0) || (d->prio >= 0 && free_ > 9))) return -1;
    int i = 0;
    while (i < POOL && P->sys[i].used) i++;
    if (i == POOL) return -1;
    return sys_new(P, d, i, (P->rand ? P->rand(P->rctx) : 0) & 0x7fffffffu, first_person);
}
static int sys_new(EaglParts *P, const Def *d, int i, uint32_t seed, int first_person) {
    tab_init();
    Sys *s = &P->sys[i];
    int gen = s->gen;
    memset(s, 0, sizeof(*s));
    s->gen = gen;
    s->used = 1;
    s->d = d;
    s->t_start = s->a0 = s->a1 = s->a2 = P->clock;
    s->t_stop = 0;
    s->alive = s->emitting = s->autorel = 1;
    s->seed = seed;
    memcpy(s->local, IDENT, 64);
    memcpy(s->world, IDENT, 64);
    s->must_visible = d->must_visible;
    s->bucket = bucket_of(d->rt);
    s->spin = d->spin_min != 0.0f; /* tests SpinMinRPS twice */
    s->fades = d->fade_in != 0.0f && d->fade_out != 0.0f;
    s->infinite = d->sys_life == 0.0f;
    s->indexed = d->uvtype >= 1 && d->uvtype <= 3;
    s->has_axis = d->axis[0] != 0.0f || d->axis[1] != 0.0f || d->axis[2] != 0.0f;
    s->has_force = d->force[0] != 0.0f || d->force[1] != 0.0f || d->force[2] != 0.0f;
    s->has_normal = s->has_axis && (d->normal[0] != 0.0f || d->normal[1] != 0.0f || d->normal[2] != 0.0f);
    reset_dynamics(s);
    if (s->fades) {
        s->fa = 1.0f / d->fade_in;
        s->fb = 1.0f / (d->fade_out - 1.0f);
        s->fc = 1.0f - s->fb * d->fade_out;
    } else {
        s->fa = 1.0f;
        s->fb = 1.0f;
        s->fc = 0.0f;
    }
    memcpy(s->c_start, d->c_start, 3);
    memcpy(s->c_startmax, d->c_startmax, 3);
    memcpy(s->c_end, d->c_end, 3);
    memcpy(s->c_endmax, d->c_endmax, 3);
    if (first_person) {
        s->fp_only = 1;
        s->bucket = 0x20;
    }
    s->vol = -1; /* with: +0x2a4 = none */
    s->late = P->late_on;
    s->next = P->head;
    P->head = i;
    if (i >= POOL)
        P->naux++;
    else
        P->nused++;
    return i | s->gen << 8;
}
#ifdef THIRDPERSON_EXPERIMENT
int eagl_parts_create_aux(EaglParts *P, uint32_t type, uint32_t seed) {
    if (!P) return -1;
    const Def *d = find_def(P, type);
    if (!d) return -1;                     /* (a mesh definition: no muzzle effect is one) */
    int free_ = POOL - P->nused - P->naux; /* as the shared pool would see it */
    if (!((d->prio > 0 && free_ > 0) || (d->prio >= 0 && free_ > 9))) return -1;
    int i = POOL;
    while (i < NSYS && P->sys[i].used) i++;
    if (i == NSYS) return -1;
    return sys_new(P, d, i, seed & 0x7fffffffu, 0);
}
#endif
void eagl_parts_set_matrix(EaglParts *P, int h, const float M[16]) {
    if (IS_MH(h)) {
        eagl_mparts_set_matrix(P ? P->mp : NULL, h & ~MH, M);
        return;
    }
    Sys *s = get(P, h);
    if (!s) return;
    memcpy(s->local, M, 64);
    if (!s->parent) memcpy(s->world, M, 64);
    reset_dynamics(s);
}
void eagl_parts_orient(EaglParts *P, int h, const float target[3]) {
    Sys *s = get(P, h);
    if (!s || !s->d->orient) return;
    const float *p = s->local + 12;
    float dv[3] = { target[0] - p[0], target[1] - p[1], target[2] - p[2] };
    norm_x87(dv);
    float r0[3], r2[3];
    cross3(r0, dv, s->local + 8);
    cross3(r2, r0, dv);
    float M[16] = { r0[0], r0[1], r0[2], 0, dv[0], dv[1], dv[2], 0, r2[0], r2[1], r2[2], 0, p[0], p[1], p[2], 1.0f };
    orthonormal(M);
    memcpy(s->local, M, 64);
    if (!s->parent) memcpy(s->world, M, 64);
    reset_dynamics(s);
}
/* (on system; the thrown objects' smoke trail): +0x1d0 = v (world, m/s); +0x200 = v in
 * the frame of +0x70 (the world matrix: transpose, each row's dot in the order (z, x) + y); the cached box
 * dropped (bit 2); bit 3 (moving) = |local v|^2 or |local +0x1e0|^2 (x87, ((x x + y y) + z z)) at least 1e-6
 * . (+0x210 stays; the original copies +0x1e0 into it at the next set_matrix.) */
static void sys_set_velocity(Sys *s, const float v[3]) {
    const float *M = s->world;
    memcpy(s->wvel, v, 12);
    s->bbox = 0;
    float lv[3] = { (v[2] * M[2] + v[0] * M[0]) + v[1] * M[1], (v[2] * M[6] + v[0] * M[4]) + v[1] * M[5],
                    (v[2] * M[10] + v[0] * M[8]) + v[1] * M[9] };
    const float *e = s->wacc;
    float la[3] = { (e[0] * M[0] + e[2] * M[2]) + e[1] * M[1], (e[2] * M[6] + e[1] * M[5]) + e[0] * M[4],
                    (e[2] * M[10] + e[1] * M[9]) + e[0] * M[8] };
    memcpy(s->evel, lv, 12);
    double sv = (double)lv[0] * lv[0] + (double)lv[1] * lv[1];
    sv += (double)lv[2] * lv[2];
    double sa = (double)la[0] * la[0] + (double)la[1] * la[1];
    sa += (double)la[2] * la[2];
    const double eps = (double)9.999999974752427e-07f;
    s->moving = !(eps > fabs(sv)) || !(eps > fabs(sa));
}
void eagl_parts_set_velocity(EaglParts *P, int h, const float v[3]) {
    if (IS_MH(h)) return; /* (a mesh system's answers no system: none in the data) */
    Sys *s = get(P, h);
    if (s) sys_set_velocity(s, v);
}
/* (mesh systems: is a ret 4 and the original answers 0, so nothing orients them; their parent link is not used by any
 * campaign mesh system and not ported) */
void eagl_parts_attach(EaglParts *P, int h, EaglPartParent fn, void *ctx) {
    Sys *s = get(P, h);
    if (s) {
        s->parent = fn;
        s->pctx = ctx;
    }
}
/* with no local matrix: the local matrix (+0x30) reset to the identity, then the world = the
 * parent's frame at once, as GERA's set_matrix does to the world (the dynamics reset) */
void eagl_parts_attach_reset(EaglParts *P, int h, EaglPartParent fn, void *ctx) {
    if (IS_MH(h)) return;
    Sys *s = get(P, h);
    if (!s) return;
    float J[16];
    s->parent = fn;
    s->pctx = ctx;
    if (fn && fn(ctx, J)) memcpy(s->world, J, 64);
    memcpy(s->local, IDENT, 64);
    reset_dynamics(s);
}
void eagl_parts_stop(EaglParts *P, int h) {
    if (IS_MH(h)) {
        eagl_mparts_stop(P ? P->mp : NULL, h & ~MH);
        return;
    }
    Sys *s = get(P, h);
    if (s) {
        s->emitting = 0;
        s->t_stop = P->clock;
    }
}
void eagl_parts_kill(EaglParts *P, int h) {
    if (IS_MH(h)) {
        eagl_mparts_kill(P ? P->mp : NULL, h & ~MH);
        return;
    }
    Sys *s = get(P, h);
    if (s && s->autorel) release(P, s);
}
void eagl_parts_destroy(EaglParts *P, int h) {
    if (IS_MH(h)) {
        eagl_mparts_kill(P ? P->mp : NULL, h & ~MH);
        return;
    }
    Sys *s = get(P, h);
    if (s) sys_kill(P, s);
}
int eagl_parts_alive(const EaglParts *P, int h) {
    return IS_MH(h) ? eagl_mparts_alive(P ? P->mp : NULL, h & ~MH) : get(P, h) != NULL;
}
/* the level restart (the particle manager's systems destroyed): every system released
 */
void eagl_parts_clear(EaglParts *P) {
    if (!P) return;
    for (int i = 0; i < NSYS; i++)
        if (P->sys[i].used) {
            P->sys[i].alive = 0;
            release(P, &P->sys[i]);
        }
    eagl_mparts_clear(P->mp);
}
int eagl_parts_infinite(const EaglParts *P, int h) {
    if (IS_MH(h)) return eagl_mparts_infinite(P ? P->mp : NULL, h & ~MH);
    Sys *s = get(P, h);
    return s && s->infinite;
}
/* a mesh system's answers no definition: the callers take -1 (no timer) */
float eagl_parts_lifetime(const EaglParts *P, int h) {
    if (IS_MH(h)) return -1.0f;
    Sys *s = get(P, h);
    return s ? s->d->sys_life : 0.0f;
}
void eagl_parts_world_begin(EaglParts *P) {
    if (P) eagl_mparts_world_begin(P->mp);
}
void eagl_parts_mesh_update(EaglParts *P, float step) {
    if (P) eagl_mparts_update(P->mp, step);
}

static void sys_update(EaglParts *P, Sys *s, float step) {
    s->updated = 1;
    s->rupdated = 0;
    const Def *d = s->d;
    s->a2 = step + s->a2;
    if (!s->alive) return;
    float life = d->part_life * VB, a0 = s->a0;
    s->a1 = s->a1 + step;
    if (s->a1 - a0 > life) {
        int n = (trunc_f(step) / d->emit_delay + 1) * d->emit_delay;
        s->a0 = (float)n + a0;
        int k = trunc_f(s->a0 - a0) / d->emit_delay;
        s->seed = skip(s->seed, d->emit_rate * k);
    }
    if (s->emitting) {
        if (d->sys_life != 0.0f) {
            float lim = (float)((double)VB * d->sys_life + s->t_start);
            if (!(P->clock < lim)) {
                s->emitting = 0;
                s->t_stop = P->clock;
            }
        }
        return;
    }
    if (s->a0 > s->t_stop) s->a0 = a0;
    if ((double)P->clock > (double)life + (double)s->a0) sys_kill(P, s);
}
/* (IrradianceVolumeTrigger enter 0x247): a volume of at least the current one's
 * priority becomes the system's, and its four colours (+0x170 start, +0x174 start max, +0x178 end, +0x17c end max;
 * the definition's alphas go in unchanged) are scaled in place by Irradiance x the volume's L0 colour at the system
 * clamped to [0, 255] and truncated. A second volume scales the scaled colours again,
 * as the engine does. The exit (0x248) does nothing. */
static void irr_scale(uint8_t c[3], const float k[3]) {
    for (int i = 0; i < 3; i++) {
        float v = (float)c[i] * k[i];
        if (v > 255.0f)
            v = 255.0f;
        else if (0.0f > v)
            v = 0.0f;
        c[i] = v == v ? (uint8_t)(int)v : 0; /* NaN: the x86's 0x80000000, low byte 0 */
    }
}
static void irr_enter(EaglParts *P, Sys *s, int vid) {
    if (s->vol >= 0 && eagl_irr_priority(P->irr, s->vol) > eagl_irr_priority(P->irr, vid)) return;
    s->vol = vid;
    float L[3], k[3];
    eagl_irr_l0(P->irr, vid, s->world + 12, L); /* at +0x60 */
    for (int i = 0; i < 3; i++) k[i] = L[i] * s->d->irr;
    irr_scale(s->c_start, k);
    irr_scale(s->c_startmax, k);
    irr_scale(s->c_end, k);
    irr_scale(s->c_endmax, k);
}
/* GERA: the proximity test that sends 0x247 / 0x248 to systems registered with (Irradiance != 0), run after the
 * systems' update; the proximity manager's own order and rate are not traced */
static void irr_track(EaglParts *P, Sys *s) {
    int n = eagl_irr_ntrig(P->irr);
    for (int k = 0; k < n && k < 64; k++) {
        int in = eagl_irr_trig_contains(P->irr, k, s->world + 12), was = (s->vin[k >> 5] >> (k & 31)) & 1;
        if (in == was) continue;
        s->vin[k >> 5] ^= 1u << (k & 31);
        if (in) irr_enter(P, s, eagl_irr_trig_vid(P->irr, k));
    }
}
void eagl_parts_set_irr(EaglParts *P, const EaglIrr *irr) {
    if (P) P->irr = irr;
}
int eagl_parts_haze(const EaglParts *P) {
    return P && P->haze;
}
int eagl_parts_colors(const EaglParts *P, int h, uint8_t out[12], int *vol) {
    Sys *s = get(P, h);
    if (!s) return -1;
    memcpy(out, s->c_start, 3);
    memcpy(out + 3, s->c_startmax, 3);
    memcpy(out + 6, s->c_end, 3);
    memcpy(out + 9, s->c_endmax, 3);
    if (vol) *vol = s->vol;
    return 0;
}

void eagl_parts_update(EaglParts *P, float step) {
    if (!P) return;
    int order[NSYS], n = 0;
    for (int i = P->head; i >= 0; i = P->sys[i].next) order[n++] = i;
    for (int k = 0; k < n; k++) {
        Sys *s = &P->sys[order[k]];
        s->late = 0;
        if (s->used) sys_update(P, s, step);
    }
    if (P->irr)
        for (int k = 0; k < n; k++) {
            Sys *s = &P->sys[order[k]];
            if (s->used && s->d->irr != 0.0f) irr_track(P, s);
        }
    P->clock = P->clock + step;
    if (P->clock > 2097152.0f) {
        P->clock = 0;
        for (int i = P->head; i >= 0; i = P->sys[i].next) {
            Sys *s = &P->sys[i];
            s->t_stop = s->t_start = s->a2 = s->a1 = s->a0 = 0;
        }
    }
}

static void bounds_moving(const EaglParts *P, Sys *s);
static void bounds(const EaglParts *P, Sys *s) {
    if (s->bbox) {
        bounds_moving(P, s);
        return;
    }
    const Def *d = s->d;
    float L = d->part_life, L2 = L * L, A[3], mn[3], mx[3];
    for (int i = 0; i < 3; i++) A[i] = s->force[i] + s->accel[i];
    for (int i = 0; i < 3; i++) {
        mn[i] = d->vel_min[i] * L + A[i] * L2;
        mx[i] = d->vel_max[i] * L + A[i] * L2;
        float cmin = 0, cmax = 0;
        if (fabsf(A[i]) > 9.999999747378752e-06f) {
            float inv = 1.0f / A[i];
            const float v2[2] = { d->vel_min[i], d->vel_max[i] };
            for (int k = 0; k < 2; k++) {
                float t = inv * v2[k] * -0.5f;
                if (0.0f < t && t < L) {
                    float p = t * t * A[i] + t * v2[k];
                    if (p < cmin) cmin = p;
                    if (p > cmax) cmax = p;
                }
            }
        }
        if (cmin < mn[i]) mn[i] = cmin;
        if (cmax > mx[i]) mx[i] = cmax;
        mn[i] = mn[i] + d->loc_min[i];
        mx[i] = mx[i] + d->loc_max[i];
    }
    float sz = d->h_max > d->w_max ? d->h_max : d->w_max;
    sz = sz * 0.5f;
    if (d->end_scale > 1.0f) sz = sz * d->end_scale;
    for (int i = 0; i < 3; i++) {
        s->bmin[i] = mn[i] - sz;
        s->bmax[i] = mx[i] + sz;
        s->bcen[i] = s->bmin[i] + (s->bmax[i] - s->bmin[i]) * 0.5f;
    }
    /* +0x1a0 / +0x1b0 */
    memcpy(s->bmin0, s->bmin, 12);
    memcpy(s->bmax0, s->bmax, 12);
    s->bbox = 1;
    bounds_moving(P, s);
}
/* a moving emitter widens the static box by the emitter's path from the oldest live
 * emission (tA = (+0x280 - +0x278) / 59.94) to now (tB = (clock - +0x280) / 59.94, x87): the end points p(tA) and
 * p(tA) + p'(tA) tB + a tB^2, and per axis the parabola's turning point t = p'(tA) / a x -0.5 inside (0, tB) - its
 * value (t t) a + t p' (x; (a t) t + t p' for y and z) taken without p(tA), and only the minimum or, when not below it,
 * the maximum (the original's arithmetic, kept) */
static void bounds_moving(const EaglParts *P, Sys *s) {
    if (!s->moving) return;
    const float *v = s->evel, *a = s->eacc;
    float tA = (s->a0 - s->t_start) / 59.939998626708984f;                                /* (single) */
    float tB = (float)(((double)P->clock - (double)s->a0) / (double)59.939998626708984f); /* (double) */
    float tA2 = tA * tA, t2 = tA * 2.0f;
    float p0[3] = { v[0] * tA + tA2 * a[0], v[1] * tA + a[1] * tA2, v[2] * tA + a[2] * tA2 };
    float dp[3] = { t2 * a[0] + v[0], a[1] * t2 + v[1], a[2] * t2 + v[2] };
    float tB2 = tB * tB;
    float p1[3] = { (dp[0] * tB + p0[0]) + a[0] * tB2, (dp[1] * tB + p0[1]) + a[1] * tB2,
                    (dp[2] * tB + p0[2]) + a[2] * tB2 };
    float mn[3], mx[3], nmn[3], nmx[3];
    for (int i = 0; i < 3; i++) {
        mn[i] = p1[i] > p0[i] ? p0[i] : p1[i];
        mx[i] = p0[i] > p1[i] ? p0[i] : p1[i];
        nmn[i] = mn[i];
        nmx[i] = mx[i];
    }
    for (int i = 0; i < 3; i++) {
        if (!((double)fabsf(a[i]) > (double)9.999999747378752e-06f)) continue;
        float t = dp[i] / a[i] * -0.5f;
        if (!(t > 0.0f) || !(tB > t)) continue;
        float e = i == 0 ? (t * t) * a[i] + t * dp[i] : (a[i] * t) * t + dp[i] * t;
        if (mn[i] > e)
            nmn[i] = e;
        else if (e > mx[i])
            nmx[i] = e;
    }
    for (int i = 0; i < 3; i++) {
        float lo = nmn[i] > mn[i] ? mn[i] : nmn[i], hi = mx[i] > nmx[i] ? mx[i] : nmx[i];
        s->bmin[i] = lo + s->bmin0[i];
        s->bmax[i] = s->bmax0[i] + hi;
    }
    for (int i = 0; i < 3; i++) s->bcen[i] = (s->bmax[i] - s->bmin[i]) * 0.5f + s->bmin[i];
}
static int visible(const EaglParts *P, const Sys *s) { /* the box (world) against the frustum */
    if (!s->alive) return 0;
    const EaglPartCam *c = &P->cam;
    if (!c->have_planes) return 1;
    float cen[3], e[3];
    xform(s->bcen, s->world, cen);
    for (int i = 0; i < 3; i++) e[i] = (s->bmax[i] - s->bmin[i]) * 0.5f;
    for (int k = 0; k < 6; k++) {
        const float *n = c->planes[k];
        float r = 0;
        for (int a = 0; a < 3; a++)
            r += fabsf((s->world[4 * a] * n[0] + s->world[4 * a + 1] * n[1] + s->world[4 * a + 2] * n[2]) * e[a]);
        if (r < cen[0] * n[0] + cen[1] * n[1] + cen[2] * n[2] - n[3]) return 0;
    }
    return 1;
}
static void heap_push(HItem *a, int *n, HItem it) { /* std::push_heap on the key (key1 is always 0) */
    int h = (*n)++;
    while (h > 0) {
        int p = (h - 1) / 2;
        if (!(a[p].key < it.key)) break;
        a[h] = a[p];
        h = p;
    }
    a[h] = it;
}
static HItem heap_pop(HItem *a, int *n) { /* std::pop_heap */
    HItem top = a[0], val = a[*n - 1];
    int len = *n - 1, h = 0, c = 2;
    while (c < len) {
        if (a[c].key < a[c - 1].key) c--;
        a[h] = a[c];
        h = c;
        c = 2 * c + 2;
    }
    if (c == len) {
        a[h] = a[len - 1];
        h = len - 1;
    }
    while (h > 0) {
        int p = (h - 1) / 2;
        if (!(a[p].key < val.key)) break;
        a[h] = a[p];
        h = p;
    }
    if (len) a[h] = val;
    *n = len;
    return top;
}

static int gen_quads(const EaglPartCam *cam, const Sys *s, EaglPartQuad *out, int cap, EaglParts *grow);
/* GERA (logging): one watched system's render state this frame (before its visibility test) */
static void watch_report(EaglParts *P, const Sys *s, int slot) {
    static EaglPartQuad q[256];
    int vis = visible(P, s), nq = s->alive ? gen_quads(&P->cam, s, q, 256, NULL) : 0;
    float mn[3] = { 1e30f, 1e30f, 1e30f }, mx[3] = { -1e30f, -1e30f, -1e30f };
    for (int i = 0; i < nq; i++)
        for (int v = 0; v < 4; v++)
            for (int c = 0; c < 3; c++) {
                if (q[i].p[v][c] < mn[c]) mn[c] = q[i].p[v][c];
                if (q[i].p[v][c] > mx[c]) mx[c] = q[i].p[v][c];
            }
    char b[400];
    snprintf(
        b, sizeof b,
        "particles watch %08x: slot %d def %08x rt %d bucket %#x at (%.2f %.2f %.2f) alive %d emitting %d visible %d "
        "updated %d/%d window %.1f..%.1f quads %d%s box (%.2f %.2f %.2f)..(%.2f %.2f %.2f) alpha0 %u, camera (%.2f %.2f %.2f)",
        (unsigned)s->wtag, slot, (unsigned)s->d->type, s->d->rt, s->bucket, s->world[12], s->world[13], s->world[14],
        s->alive, s->emitting, vis, s->updated, s->rupdated, s->a0, s->a1, nq, nq ? "" : " (none)", nq ? mn[0] : 0,
        nq ? mn[1] : 0, nq ? mn[2] : 0, nq ? mx[0] : 0, nq ? mx[1] : 0, nq ? mx[2] : 0,
        nq ? (unsigned)(q[0].argb >> 24) : 0u, P->cam.pos[0], P->cam.pos[1], P->cam.pos[2]);
    P->wlog(b);
}
void eagl_parts_set_watch_log(EaglParts *P, void (*log)(const char *line)) {
    if (P) P->wlog = log;
}
void eagl_parts_projectiles(EaglParts *P, int on) {
    if (P) P->late_on = on;
}
void eagl_parts_watch(EaglParts *P, int h, uint32_t tag) {
    if (IS_MH(h)) return;
    Sys *s = get(P, h);
    if (s) {
        s->watch = 1;
        s->wframes = 0;
        s->wtag = tag;
    }
}
void eagl_parts_frame(EaglParts *P, const EaglPartCam *cam) {
    if (!P) return;
    P->cam = *cam;
    P->have_cam = 1;
    memset(P->nheap, 0, sizeof(P->nheap));
    P->haze = 0;
    int order[NSYS], n = 0;
    for (int i = P->head; i >= 0; i = P->sys[i].next) order[n++] = i;
    for (int k = 0; k < n; k++) {
        Sys *s = &P->sys[order[k]];
        if (!s->used) continue;
        /* made in the projectiles' passes: not yet post-updated */
        if (s->late) {
            if (s->watch && P->wlog && s->wframes < 24) {
                watch_report(P, s, order[k]);
                s->wframes++;
            }
            continue;
        }
        s->rupdated = 1;
        if (s->parent) { /* mode 3 */
            float J[16];
            if (s->parent(s->pctx, J)) matmul(s->local, J, s->world);
        }
        if (s->must_visible) {
            if (s->vis_count != 0) {
                sys_kill(P, s);
                continue;
            }
            s->vis_count++;
        }
        if (s->alive) bounds(P, s);
        if (s->watch && P->wlog && s->wframes < 24) {
            watch_report(P, s, order[k]);
            s->wframes++;
        }
        if (!visible(P, s)) continue;
        if (!(s->updated && s->rupdated)) continue;
        if (s->vis_count) s->vis_count--;
        if (!(s->a0 <= s->a1) || s->bucket < 0 || s->bucket >= 0x23) continue;
        if (s->d->rt == 3) P->haze = 1; /* (+0x2a7 bit 2) */
        float dv[3] = { s->world[12] - cam->pos[0], s->world[13] - cam->pos[1], s->world[14] - cam->pos[2] };
        float key = dv[0] * dv[0];
        key = key + dv[1] * dv[1];
        key = key + dv[2] * dv[2];
        key = key + s->d->depth_bias;
        /* the item's key is int(dist^2 + DepthBias), compared unsigned: the heap it shares
         * in bucket 0xd with the translucent models (their int(dist^2)) */
        heap_push(P->heap[s->bucket], &P->nheap[s->bucket], (HItem){ (uint32_t)(int32_t)key, order[k] });
    }
    /* the mesh systems' render nodes (bucket 0xd, key int(|position - camera|^2), their model's draw
     * as the item's callback), after the scene's sphere test of their bounds */
    for (int i = 0, nm = eagl_mparts_pool(P->mp); i < nm; i++) {
        uint32_t key;
        if (!eagl_mparts_slot_used(P->mp, i)) continue;
        if (eagl_mparts_submit(P->mp, i, cam->pos, cam->have_planes ? (const float (*)[4])cam->planes : NULL, &key))
            heap_push(P->heap[0x0d], &P->nheap[0x0d], (HItem){ key, NSYS + i });
    }
}

#ifdef THIRDPERSON_EXPERIMENT
/* run at once on a new system, as does for the MP avatar's muzzle copy: +0x291 set, the
 * attachment, MustStartVisible's count (a second count before a draw kills it: copy is made in
 * the weapon's pass, so with MustStartVisible it dies in the next step undrawn; no campaign muzzle effect has
 * it), the bounds. The frame's render update still runs on it (eagl_parts_frame); it is not drawn before
 * eagl_parts_update has run on it (+0x290) */
void eagl_parts_post_now(EaglParts *P, int h) {
    if (IS_MH(h)) return;
    Sys *s = get(P, h);
    if (!s || s->late) return;
    s->rupdated = 1;
    if (s->parent) {
        float J[16];
        if (s->parent(s->pctx, J)) matmul(s->local, J, s->world);
    }
    if (s->must_visible) {
        if (s->vis_count != 0) {
            sys_kill(P, s);
            return;
        }
        s->vis_count++;
    }
    if (s->alive) bounds(P, s);
}
#endif

static int reserve_quads(EaglParts *P, int n) {
    if (n < P->capq) return 1;
    int c = P->capq ? P->capq * 2 : 256;
    EaglPartQuad *q = realloc(P->q, c * sizeof(EaglPartQuad));
    if (!q) return 0;
    P->q = q;
    P->capq = c;
    return 1;
}

/* the system's quads. Into grow->q (grown as needed) when grow is given, else into out (cap quads); either
 * way at most cap quads: the quads after them are not generated (GERA: the caller draws at most that many a system).
 * Reads only cam and s (and the definition): the worker threads run it on snapshots (eagl_parts_job_*). */
/* the LCG n steps on: the map x -> a x + c (mod 2^32) composed with itself by squaring (exact, as n calls of lcg) */
static uint32_t lcg_jump(uint32_t x, uint64_t n) {
    uint32_t a = 0x41c64e6du, c = 0x3039u, A = 1u, C = 0u; /* (A, C): the steps taken so far */
    while (n) {
        if (n & 1u) {
            A = A * a;
            C = C * a + c;
        }
        /* (a, c) twice: x -> a (a x + c) + c */
        c = c * a + c;
        a = a * a;
        n >>= 1;
    }
    return A * x + C;
}
/* GERA: the particles p0 .. p1 - 1 of the system (in the order of the loops below: slot by slot, emit_rate
 * each) - the whole system with 0 and INT64_MAX. Every particle takes exactly 11 draws (r1, r2, then the 9 its quad's
 * values take, or LCG9's jump of 9 when the alpha drops it), and a slot carries only age / nage / te (each advanced by
 * one addition) and the seed, so a later start repeats the slots' additions and jumps the seed 11 per particle: its
 * quads are the ones the whole run makes for those particles, in the same order (the concatenation of consecutive
 * ranges = the whole run's quads, up to the cap). */
void eagl_parts_uv_cell(int H, int V, int q, float uv[4]) {
    int row = q / H, cl = q % H;
    float du = 1.0f / (float)H, dvv = 1.0f / (float)V;
    uv[0] = (float)cl * du;
    uv[1] = (float)row * dvv;
    uv[2] = du + uv[0];
    uv[3] = dvv + uv[1];
}
static int gen_quads_r(const EaglPartCam *cam, const Sys *s, EaglPartQuad *out, int cap, EaglParts *grow, long long p0,
                       long long p1);
static int gen_quads(const EaglPartCam *cam, const Sys *s, EaglPartQuad *out, int cap, EaglParts *grow) {
    return gen_quads_r(cam, s, out, cap, grow, 0, INT64_MAX);
}
static int gen_quads_r(const EaglPartCam *cam, const Sys *s, EaglPartQuad *out, int cap, EaglParts *grow, long long p0,
                       long long p1) {
    const Def *d = s->d;
    const float *W = s->world;
    int nq = 0;
    float cw[3], dv[3];
    xform(s->bcen, W, cw);
    for (int i = 0; i < 3; i++) dv[i] = cw[i] - cam->pos[i];
    float dist2 = dv[0] * dv[0];
    dist2 = dist2 + dv[1] * dv[1];
    dist2 = dist2 + dv[2] * dv[2];
    float R[3], U[3], A[3], Rl[3], Ul[3], Al[3];
    memcpy(R, cam->right, 12);
    memcpy(U, cam->up, 12);
    memcpy(A, cam->fwd, 12);
    if (s->has_axis) {
        if (s->has_normal) {
            cross3(R, s->axis, s->normal);
            memcpy(U, s->axis, 12);
            cross3(A, R, s->axis);
        } else {
            float c[3];
            cross3(c, s->axis, dv);
            double L = sqrt((double)(c[0] * c[0]) + (double)(c[1] * c[1]) + (double)(c[2] * c[2]));
            if (9.999999974752427e-07 > L) {
                memcpy(R, cam->right, 12);
                memcpy(U, cam->fwd, 12);
                cross3(A, R, U);
            } else {
                memcpy(R, c, 12);
                memcpy(U, s->axis, 12);
                cross3(A, c, s->axis);
            }
        }
        norm_x87(R);
        norm_x87(U);
        norm_x87(A);
        memcpy(Rl, R, 12);
        memcpy(Ul, U, 12);
        memcpy(Al, A, 12);
    } else {
        mdot_rows(W, R, Rl);
        mdot_rows(W, U, Ul);
        mdot_rows(W, A, Al);
    }
    float fogk = 1.0f;
    if (!d->disable_fog && cam->fog_on) {
        float dd = (float)sqrt((double)dist2);
        float fr = (dd - cam->fog_start) / (cam->fog_end - cam->fog_start);
        if (fr > 0.0f) {
            if (fr > 1.0f) fr = 1.0f;
            fogk = (1.0f - fr) * 5.0f;
            if (fogk > 1.0f) fogk = 1.0f;
        }
    }
    int thr = 5;
    float a_s = (float)d->a_start * fogk * 1.9921875f, a_smax = (float)d->a_startmax * fogk * 1.9921875f,
          a_e = (float)d->a_end * fogk * 1.9921875f;
    if (rint_f(a_smax) < 7) thr = 3;
    float wmin = d->w_min, hmin = d->h_min, wmax = d->w_max, hmax = d->h_max;
    if (s->has_normal) {
        wmin *= 0.75f;
        hmin *= 0.75f;
        wmax *= 0.75f;
        hmax *= 0.75f;
    }
    float sx = d->end_scale - 1.0f, sy = d->end_scale_y - 1.0f;
    float wmin3 = wmin * 3.75f, wrng = wmax * 3.75f - wmin3;
    float hmin3 = hmin * 3.75f * 0.699999988079071f, hrng = hmax * 3.75f * 0.699999988079071f - hmin3;
    float spin0 = d->spin_min * d->part_life * 3.1415927410125732f,
          spinr = d->spin_max * d->part_life * 3.1415927410125732f - spin0;
    float cs[4] = { s->c_start[0], s->c_start[1], s->c_start[2], a_s };
    float csr[4] = { (float)s->c_startmax[0] - (float)s->c_start[0], (float)s->c_startmax[1] - (float)s->c_start[1],
                     (float)s->c_startmax[2] - (float)s->c_start[2], a_smax - a_s };
    float ce[4] = { s->c_end[0], s->c_end[1], s->c_end[2], a_e };
    float cer[4] = { (float)s->c_endmax[0] - (float)s->c_end[0], (float)s->c_endmax[1] - (float)s->c_end[1],
                     (float)s->c_endmax[2] - (float)s->c_end[2], 0.0f };
    float locr[3], velr[3], acc[3];
    for (int i = 0; i < 3; i++) {
        locr[i] = d->loc_max[i] - d->loc_min[i];
        velr[i] = d->vel_max[i] - d->vel_min[i];
        acc[i] = s->accel[i] + s->force[i];
    }
    float life_vb = d->part_life * VB;
    float age = (s->a2 - s->a0) * SIXTY_INV, dage = (float)d->emit_delay * -0.01666666753590107f;
    float inv = 1.0f / life_vb, nage = inv * (s->a2 - s->a0), dnage = 0.0f - inv * (float)d->emit_delay;
    float te = (s->a0 - s->t_start) * SIXTY_INV, dte = (float)d->emit_delay * SIXTY_INV;
    float uvt = 0;
    int H = 1, V = 1, N = 1, uvtype = 1;
    if (s->indexed || s->has_axis) {
        uvtype = d->uvtype;
        float rate = d->uvrate;
        H = d->hcount;
        V = d->vcount;
        if (s->has_axis) {
            if (uvtype < 1 || uvtype > 3) uvtype = 1;
            if (H < 1) H = 1;
            if (V < 1) V = 1;
            if (rate == 0.0f) rate = 3000.0f;
        }
        N = H * V;
        uvt = (s->a2 - s->a0) / (rate * 10.0f);
    }
    float end = s->a1;
    if (!s->emitting && end > s->t_stop) end = s->t_stop;
    uint32_t seed = s->seed;
#define RND() (seed = lcg_next(seed), seed & 0x7fffffffu)
    int slot = rint_f(s->a0) + 1;
    long long pc = 0; /* the particle the inner loop is at */
    int e_first = 0;  /* (the first slot of a range: its first particle) */
    /* the range's start: the slots before it, their additions only */
    if (p0 > 0 && d->emit_rate > 0) {
        long long ks = p0 / d->emit_rate;
        for (long long k = 0; k < ks && (float)slot <= end; k++) {
            age = dage + age;
            nage = dnage + nage;
            te = dte + te;
            slot += d->emit_delay;
            pc += d->emit_rate;
        }
        if (pc < p0) e_first = (int)(p0 - pc); /* (else the slots ran out first: nothing left) */
        seed = lcg_jump(seed, (uint64_t)(pc + e_first) * 11u);
        pc += e_first;
    }
    for (; (float)slot <= end; slot += d->emit_delay) {
        float age2 = age * age, accterm[3], emit[3], te2 = te * te;
        for (int i = 0; i < 3; i++) {
            accterm[i] = age2 * acc[i];
            float t = s->evel[i] * te;
            emit[i] = t + te2 * s->eacc[i];
        }
        float sclx = (nage * sx + 1.0f) * 0.5f, scly = (nage * sy + 1.0f) * 0.5f, fade = 1.0f;
        if (s->fades) {
            if (d->fade_in > nage)
                fade = s->fa * nage;
            else if (nage > d->fade_out)
                fade = s->fb * nage + s->fc;
        }
        for (int e = e_first; e < d->emit_rate; e++, pc++) {
            if (pc >= p1) goto full;                                              /* (the range's end) */
            float r1 = (float)RND() * (float)R31, r2 = (float)RND() * (float)R31;
            float c0[4], c1[4], col[4];
            for (int i = 0; i < 4; i++) {
                c0[i] = cs[i] + csr[i] * r1;
                c1[i] = ce[i] + cer[i] * r2;
                col[i] = (c1[i] - c0[i]) * nage + c0[i];
            }
            col[3] = col[3] * fade;
            /* (GERA) a particle the alpha threshold drops below: its other nine draws (location, velocity, size, spin,
             * uv) only feed this quad, so the seed jumps over them (the same seed as drawing them, LCG9_A / _C) */
            if (rint_f(col[3]) <= thr) {
                seed = seed * LCG9_A + LCG9_C;
                continue;
            }
            float loc[3], vel[3];
            for (int i = 0; i < 3; i++) loc[i] = (float)((double)RND() * R31 * (double)locr[i]);
            for (int i = 0; i < 3; i++) loc[i] = loc[i] + d->loc_min[i];
            for (int i = 0; i < 3; i++) vel[i] = (float)((double)RND() * R31 * (double)velr[i]);
            for (int i = 0; i < 3; i++) vel[i] = vel[i] + d->vel_min[i];
            float rs = (float)((double)RND() * R31 * 0.5);
            float w = rs * wrng + wmin3, h = rs * hrng + hmin3;
            float ang = (float)((((double)RND() * R31) * (double)spinr + (double)spin0) * (double)nage);
            float r3 = (float)((double)RND() * R31);
            float uvoff = 0;
            if (s->indexed && (uvtype == 2 || uvtype == 3))
                uvoff = (float)floor(((double)(float)V * (double)(float)H - 1.0) * (double)r3);
            float pos[3];
            for (int i = 0; i < 3; i++) {
                float t = accterm[i] + vel[i] * age;
                t = t + loc[i];
                pos[i] = emit[i] + t;
            }
            float Rv[3], Uv[3], k1 = w * sclx, k2 = h * scly;
            if (!s->spin)
                for (int i = 0; i < 3; i++) {
                    Rv[i] = Rl[i] * k1;
                    Uv[i] = Ul[i] * k2;
                }
            else {
                float M[16], t1[3], t2[3];
                rot_axis(Al, ang, M);
                rowmul(Rl, M, t1);
                rowmul(Ul, M, t2);
                for (int i = 0; i < 3; i++) {
                    Rv[i] = t1[i] * k1;
                    Uv[i] = t2[i] * k2;
                }
            }
            float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
            if (s->indexed) {
                int idx = uvtype == 1                   ? trunc_f((float)N * uvt)
                          : (uvtype > 1 && uvtype <= 3) ? trunc_f((float)N * uvt + uvoff)
                                                        : 0;
                float uv[4];
                eagl_parts_uv_cell(H, V, idx % N, uv);
                u0 = uv[0];
                v0 = uv[1];
                u1 = uv[2];
                v1 = uv[3];
            }
            if (nq >= cap) goto full;
            EaglPartQuad *Q;
            if (grow) {
                if (!reserve_quads(grow, nq)) break;
                Q = &grow->q[nq++];
            } else
                Q = &out[nq++];
            for (int i = 0; i < 3; i++) {
                Q->p[0][i] = Uv[i] + (pos[i] - Rv[i]);
                Q->p[1][i] = Uv[i] + (Rv[i] + pos[i]);
                Q->p[2][i] = (Rv[i] + pos[i]) - Uv[i];
                Q->p[3][i] = (pos[i] - Rv[i]) - Uv[i];
            }
            float rgb[3];
            for (int i = 0; i < 3; i++) {
                rgb[i] = col[i] * 2.0f;
                if (rgb[i] > 255.0f) rgb[i] = 255.0f;
            }
            Q->argb = (uint32_t)(rint_f(col[3]) & 0xff) << 24 | (uint32_t)(rint_f(rgb[0]) & 0xff) << 16 |
                      (uint32_t)(rint_f(rgb[1]) & 0xff) << 8 | (uint32_t)(rint_f(rgb[2]) & 0xff);
            Q->uv[0][0] = u0;
            Q->uv[0][1] = v0;
            Q->uv[1][0] = u1;
            Q->uv[1][1] = v0;
            Q->uv[2][0] = u1;
            Q->uv[2][1] = v1;
            Q->uv[3][0] = u0;
            Q->uv[3][1] = v1;
        }
        e_first = 0;
        age = dage + age;
        nage = dnage + nage;
        te = dte + te;
    }
full:
#undef RND
    return nq;
}
static int draw_sys(EaglParts *P, Sys *s) { /* the system's quads into P->q */
    return gen_quads(&P->cam, s, NULL, P->qcap, P);
}

void eagl_parts_emit(EaglParts *P, int lo, int hi, void (*emit)(void *ctx, const EaglPartBatch *b), void *ctx) {
    eagl_parts_emit_ext(P, lo, hi, emit, ctx, -1, NULL, 0, NULL);
}
void eagl_parts_emit_ext(EaglParts *P, int lo, int hi, void (*emit)(void *ctx, const EaglPartBatch *b), void *ctx,
                         int xb, const EaglPartExt *x, int nx, void (*xemit)(void *ctx, int id)) {
    int have = P && P->have_cam, xi = 0;
    for (int b = lo < 0 ? 0 : lo; b <= hi && b < 0x23; b++) {
        while (have && P->nheap[b]) {
            HItem top = P->heap[b][0];
            /* the other items of the bucket that the max-heap takes first: a greater key, or the same key with a
             * greater second word (the particles' is 0) */
            while (b == xb && xi < nx && (x[xi].key > top.key || (x[xi].key == top.key && x[xi].key2 > 0))) {
                if (xemit) xemit(ctx, x[xi].id);
                xi++;
            }
            HItem it = heap_pop(P->heap[b], &P->nheap[b]);
            if (it.sys >= NSYS) { /* a mesh system: its particles' models */
                int model, n = P->mmat ? eagl_mparts_matrices(P->mp, it.sys - NSYS, P->mmat, 100, &model) : 0;
                if (n > 0 && model >= 0 && P->mdraw) P->mdraw(P->mctx, model, (const float (*)[16])P->mmat, n);
                continue;
            }
            Sys *s = &P->sys[it.sys];
            if (!s->used) continue;
            int n = 0;
            const EaglPartQuad *q = P->q;
            if (P->pregen && P->pregen(P->pgctx, it.sys, &n))
                q = NULL; /* (GERA) the caller has its quads */
            else {
                n = draw_sys(P, s);
                q = P->q;
            }
            EaglPartBatch B = { q, n, s->world, s->d->rt, b, s->d->type, s->d->tex, s->d->texh, it.sys };
            if (emit) emit(ctx, &B);
        }
        if (b == xb)
            while (xi < nx) {
                if (xemit) xemit(ctx, x[xi].id);
                xi++;
            }
    }
}

void eagl_parts_describe(const EaglParts *P, void (*log)(const char *line)) {
    if (!P || !log) return;
    char b[200];
    for (int i = P->head; i >= 0; i = P->sys[i].next) {
        const Sys *s = &P->sys[i];
        snprintf(b, sizeof(b), "  particles %08x %s at (%.2f %.2f %.2f)%s%s, window %.0f..%.0f", (unsigned)s->d->type,
                 s->d->tex, s->world[12], s->world[13], s->world[14], s->emitting ? "" : " stopped",
                 s->parent ? " attached" : "", s->a0, s->a1);
        log(b);
    }
    for (int i = 0, nm = eagl_mparts_pool(P->mp); i < nm; i++) {
        if (!eagl_mparts_slot_used(P->mp, i)) continue;
        int model;
        eagl_mparts_matrices(P->mp, i, NULL, 0, &model);
        snprintf(b, sizeof(b), "  mesh particles slot %d: model %d, %d particles (%d in all)", i, model,
                 eagl_mparts_slot_count(P->mp, i), eagl_mparts_nparticles(P->mp));
        log(b);
    }
}

/* ---------------------------------------------------------------- (GERA) generation outside the draw */
void eagl_parts_set_qcap(EaglParts *P, int cap) {
    if (P) P->qcap = cap > 0 ? cap : 0x7fffffff;
}
void eagl_parts_set_pregen(EaglParts *P, EaglPartPregen fn, void *ctx) {
    if (P) {
        P->pregen = fn;
        P->pgctx = ctx;
    }
}
/* the sprite systems eagl_parts_emit will draw from buckets lo..hi, in its order: the heaps popped on a copy */
int eagl_parts_order(const EaglParts *P, int lo, int hi, int *sys, int max) {
    if (!P || !P->have_cam) return 0;
    int n = 0;
    static HItem tmp[NSYS + 512];
    for (int b = lo < 0 ? 0 : lo; b <= hi && b < 0x23; b++) {
        int nh = P->nheap[b];
        if (nh > (int)(sizeof(tmp) / sizeof(tmp[0]))) nh = (int)(sizeof(tmp) / sizeof(tmp[0]));
        memcpy(tmp, P->heap[b], nh * sizeof(HItem));
        while (nh) {
            HItem it = heap_pop(tmp, &nh);
            if (it.sys >= NSYS || !P->sys[it.sys].used) continue;
            if (n < max) sys[n] = it.sys;
            n++;
        }
    }
    return n < max ? n : max;
}
struct EaglPartJob {
    EaglPartCam cam;
    Sys s;
    int cap, whole;
}; /* whole: cap is every particle (no limit met) */
size_t eagl_parts_job_size(void) {
    return sizeof(EaglPartJob);
}
/* the most quads gen_quads can write for s: its emission slots x EmitRate (the slot loop as gen_quads runs it), at most
 * cap */
static int quad_bound(const Sys *s, int cap) {
    const Def *d = s->d;
    if (d->emit_delay <= 0 || d->emit_rate <= 0) return d->emit_rate <= 0 ? 0 : cap;
    float end = s->a1;
    if (!s->emitting && end > s->t_stop) end = s->t_stop;
    long long n = 0;
    for (int slot = rint_f(s->a0) + 1; (float)slot <= end; slot += d->emit_delay) {
        n += d->emit_rate;
        if (n >= cap) return cap;
    }
    return (int)n;
}
int eagl_parts_job_snap(const EaglParts *P, int sys, EaglPartJob *j, int cap) {
    if (!P || sys < 0 || sys >= NSYS || !P->sys[sys].used || !P->have_cam) return -1;
    if (cap <= 0 || cap > P->qcap) cap = P->qcap;
    j->cam = P->cam;
    j->s = P->sys[sys];
    j->s.parent = NULL;
    j->s.pctx = NULL;
    j->cap = quad_bound(&j->s, cap);
    j->whole = j->cap < cap; /* (quad_bound gives the count itself only below the limit) */
    return j->cap;
}
int eagl_parts_job_gen(const EaglPartJob *j, EaglPartQuad *out) {
    return j->cap > 0 ? gen_quads(&j->cam, &j->s, out, j->cap, NULL) : 0;
}
int eagl_parts_job_whole(const EaglPartJob *j) {
    return j->whole;
}
int eagl_parts_job_gen_range(const EaglPartJob *j, int p0, int p1, EaglPartQuad *out) {
    if (!j->whole || p0 < 0 || p1 > j->cap || p1 <= p0) return 0;
    return gen_quads_r(&j->cam, &j->s, out, p1 - p0, NULL, p0, p1);
}
const float *eagl_parts_job_world(const EaglPartJob *j) {
    return j->s.world;
}
int eagl_parts_job_rt(const EaglPartJob *j) {
    return j->s.d->rt;
}
void *eagl_parts_job_tex(const EaglPartJob *j) {
    return j->s.d->texh;
}
int eagl_parts_def_grid(const EaglParts *P, int i, void **tex, int *h, int *v) {
    if (!P || i < 0 || i >= P->ndef) return 0;
    const Def *d = &P->def[i];
    int ix = d->uvtype >= 1 && d->uvtype <= 3; /* (sys init's `indexed`) */
    *tex = d->texh;
    *h = ix ? d->hcount : 1;
    *v = ix ? d->vcount : 1;
    return 1;
}
