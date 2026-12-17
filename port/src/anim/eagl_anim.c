#include "anim/eagl_anim.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/bytes.h"
#include "core/vecmath.h"
#ifdef GERA_PROF
#include <psp2/kernel/processmgr.h>
int eagl_gpf_on;
uint64_t eagl_gpf[20];
uint32_t eagl_anim_chk[2];
uint64_t eagl_gpf_now(void) {
    return sceKernelGetProcessTimeWide();
}
#endif

uint32_t eagl_oaat(const char *s) {
    int32_t h = 0;
    for (; *s; s++) {
        int32_t c = (signed char)*s;
        h = (int32_t)((uint32_t)(c + h) * 0x401u);
        h ^= h >> 6;
    }
    int32_t h9 = (int32_t)((uint32_t)h * 9u);
    return (uint32_t)((h9 >> 11) ^ h9) * 0x8001u;
}

enum {
    C_NONE,
    F1Channel,
    F1Constant,
    F1Cubic,
    F1Linear,
    F1Quant16,
    F1Quant8,
    F3Channel,
    F3Constant,
    F4Channel,
    F4Constant,
    F4SingleAxis,
    F4Smallest3,
    F4StoreXYW,
    F4StoreXYZ,
    F4StoreXZW,
    F4StoreYZW,
    AnimationData,
    A_AnimationOperation,
    A_CompoundOperation,
    A_SequenceOperator,
    A_SimpleOperand,
    A_MessageOperation,
    A_RandomOperator,
    A_WeightedOperand,
    A_SelectionOperator,
    A_ScriptOperator,
    A_ScriptExOperator,
    A_LinearBlendOperator,
    A_LinearBlendExOperator,
    A_MatrixBlendOperator,
    A_MatrixBlendOperand,
    A_TurnOperand,
    NCLS
};
static const char *const CLS[NCLS] = { "",
                                       "F1Channel",
                                       "F1Constant",
                                       "F1Cubic",
                                       "F1Linear",
                                       "F1Quant16",
                                       "F1Quant8",
                                       "F3Channel",
                                       "F3Constant",
                                       "F4Channel",
                                       "F4Constant",
                                       "F4SingleAxis",
                                       "F4Smallest3",
                                       "F4StoreXYW",
                                       "F4StoreXYZ",
                                       "F4StoreXZW",
                                       "F4StoreYZW",
                                       "AnimationData",
                                       "AnimationOperation",
                                       "CompoundOperation",
                                       "SequenceOperator",
                                       "SimpleOperand",
                                       "MessageOperation",
                                       "RandomOperator",
                                       "WeightedOperand",
                                       "SelectionOperator",
                                       "ScriptOperator",
                                       "ScriptExOperator",
                                       "LinearBlendOperator",
                                       "LinearBlendExOperator",
                                       "MatrixBlendOperator",
                                       "MatrixBlendOperand",
                                       "TurnOperand" };
static uint32_t g_tag[NCLS];
static int cls_of(const uint8_t *b, uint32_t size, uint32_t a) {
    if (!g_tag[1])
        for (int i = 1; i < NCLS; i++) {
            char n[64];
            snprintf(n, sizeof(n), "EALA::Character::%s", CLS[i]);
            g_tag[i] = eagl_oaat(n);
        }
    if (a + 4 > size) return C_NONE;
    uint32_t t = rd32(b + a);
    for (int i = 1; i < NCLS; i++)
        if (g_tag[i] == t) return i;
    return C_NONE;
}

#define TICK (1.0f / 30.0f)
#define Q15  (1.0f / 32767.0f)
#define Q16  (1.0f / 65535.0f)
#define R10  (2.0f / 1023.0f)
#define R11  (2.0f / 2047.0f)

typedef struct {
    float t, f;
    int a, b;
} Key;
/* KeyList: u16 count at +4, u16 tick times from +6 */
static Key keyinfo(const uint8_t *b, uint32_t size, uint32_t kl, float t) {
    Key k = { t, 0, 0, 0 };
    if (!kl || kl + 6 > size) return k;
    int n = rd16(b + kl + 4);
    if (n <= 1 || kl + 6 + 2 * n > size) return k;
    float last = rd16(b + kl + 6 + 2 * (n - 1)) * TICK;
    if (t == last) {
        k.a = n - 2;
        k.b = n - 1;
        k.f = 1;
        return k;
    }
    int i = 0;
    while (i + 1 < n - 1 && !(t <= rd16(b + kl + 6 + 2 * (i + 1)) * TICK)) i++;
    float t0 = rd16(b + kl + 6 + 2 * i) * TICK, t1 = rd16(b + kl + 6 + 2 * (i + 1)) * TICK;
    float f = t1 > t0 ? (t - t0) / (t1 - t0) : 0;
    k.f = f < 0 ? 0 : f > 1 ? 1 : f;
    k.a = i;
    k.b = i + 1;
    return k;
}

/* (GERA) the channel readers take the channel's class (cls_of: a scan of the class hashes) from the caller,
 * which finds it once per binding / skeleton (chan_classes) the way the old per-sample lookup did */
static float read_f1_channel(const uint8_t *b, uint32_t size, uint32_t a, int c, const Key *k) {
    float x, y;
    switch (c) {
        case F1Constant: return a + 8 <= size ? read_float(b + a + 4) : 0;
        case F1Linear: return a + 12 <= size ? read_float(b + a + 8) * k->t + read_float(b + a + 4) : 0;
        case F1Cubic:
            return a + 0x14 <= size
                       ? ((read_float(b + a + 4) * k->t + read_float(b + a + 8)) * k->t + read_float(b + a + 0xc)) *
                                 k->t +
                             read_float(b + a + 0x10)
                       : 0;
        case F1Channel:
            if (a + 8 + 4 * (k->b + 1) > size) return 0;
            x = read_float(b + a + 8 + 4 * k->a);
            y = read_float(b + a + 8 + 4 * k->b);
            return (y - x) * k->f + x;
        case F1Quant16: {
            if (a + 0xe + 2 * (k->b + 1) > size) return 0;
            float o = read_float(b + a + 4), s = read_float(b + a + 8);
            x = rd16(b + a + 0xe + 2 * k->a) * s + o;
            y = rd16(b + a + 0xe + 2 * k->b) * s + o;
            return (y - x) * k->f + x;
        }
        case F1Quant8: {
            if (a + 0xe + k->b + 1 > size) return 0;
            float o = read_float(b + a + 4), s = read_float(b + a + 8);
            x = b[a + 0xe + k->a] * s + o;
            y = b[a + 0xe + k->b] * s + o;
            return (y - x) * k->f + x;
        }
    }
    return 0;
}

/* tcomp / tcc: an F3Channel's component channels and their classes (chan_classes) */
static void read_f3_channel(const uint8_t *b, uint32_t size, uint32_t a, int c, const uint32_t *tcomp,
                            const uint8_t *tcc, const Key *k, float *o) {
    o[0] = o[1] = o[2] = 0;
    if (c == F3Constant && a + 0x10 <= size)
        for (int i = 0; i < 3; i++) o[i] = read_float(b + a + 4 + 4 * i);
    else if (c == F3Channel && a + 0x10 <= size)
        for (int i = 0; i < 3; i++) o[i] = read_f1_channel(b, size, tcomp[i], tcc[i], k);
}

/* kc (GERA; NULL: read here): the channel's constants as this function makes them from the bytes before
 * each key (f4key_consts): an F4SingleAxis's axis components as floats, an F4Smallest3's / F4Store*'s ranges x Q16 */
static inline void f4key_with_consts(const uint8_t *b, uint32_t size, uint32_t a, int c, int i, float *q,
                                     const float *kc) {
    q[0] = q[1] = q[2] = 0;
    q[3] = 1;
    if (c == F4Channel) {
        if (a + 6 + 8 * (i + 1) > size) return;
        for (int k = 0; k < 4; k++) q[k] = rd16s(b + a + 6 + 8 * i + 2 * k) * Q15;
    } else if (c == F4SingleAxis) {
        if (a + 0xc + 2 * (i + 1) > size) return;
        float s = rd16s(b + a + 0xc + 2 * i) * Q15, r = 1 - s * s;
        for (int k = 0; k < 3; k++) q[k] = s * (kc ? kc[k] : (float)rd16s(b + a + 4 + 2 * k)) * Q15;
        q[3] = sqrtf(r > 0 ? r : 0);
    } else if (c == F4Smallest3) {
        if (a + 0x10 + 4 * (i + 1) > size) return;
        float rng[4];
        for (int k = 0; k < 4; k++) rng[k] = kc ? kc[k] : rd16(b + a + 4 + 2 * k) * Q16;
        uint32_t w = rd32(b + a + 0x10 + 4 * i);
        float v[3] = { ((w >> 20) & 0x3ff) * R10, ((w >> 10) & 0x3ff) * R10, (w & 0x3ff) * R10 }, s = 0;
        int big = (int)(w >> 30), j = 0;
        for (int k = 0; k < 4; k++)
            if (k != big) {
                q[k] = v[j++] * rng[k] - rng[k];
                s += q[k] * q[k];
            }
        q[big] = sqrtf(1 - s > 0 ? 1 - s : 0);
        if (q[3] < 0)
            for (int k = 0; k < 4; k++) q[k] = -q[k];
    } else { /* F4Store*: three stored components (10:11:11 bits), the fourth rebuilt */
        static const int ST[4][3] = { { 0, 1, 3 }, { 0, 1, 2 }, { 0, 2, 3 }, { 1, 2, 3 } };
        const int *st = ST[c - F4StoreXYW];
        if (a + 0xc + 4 * (i + 1) > size) return;
        float rng[3];
        for (int k = 0; k < 3; k++) rng[k] = kc ? kc[k] : rd16(b + a + 4 + 2 * k) * Q16;
        uint32_t w = rd32(b + a + 0xc + 4 * i);
        float v[3] = { (w >> 22) * R10 * rng[0] - rng[0], ((w >> 11) & 0x7ff) * R11 * rng[1] - rng[1],
                       (w & 0x7ff) * R11 * rng[2] - rng[2] };
        int miss = 6 - st[0] - st[1] - st[2];
        q[0] = q[1] = q[2] = q[3] = 0;
        for (int k = 0; k < 3; k++) q[st[k]] = v[k];
        float s = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
        q[miss] = sqrtf(1 - s > 0 ? 1 - s : 0);
        if (c != F4StoreXYZ && q[3] < 0)
            for (int k = 0; k < 4; k++) q[k] = -q[k];
    }
}
static void f4key(const uint8_t *b, uint32_t size, uint32_t a, int c, int i, float *q) {
    f4key_with_consts(b, size, a, c, i, q, NULL);
}
/* (GERA) a keyed channel's constants for f4key_with_consts, read from the bytes the same way (0: none: a class without
 * them, or bytes too short, where f4key reads them only after its bound check) */
static int f4key_consts(const uint8_t *b, uint32_t size, uint32_t a, int c, float kc[4]) {
    if (c == F4SingleAxis) {
        if (a + 0xc > size) return 0;
        for (int k = 0; k < 3; k++) kc[k] = (float)rd16s(b + a + 4 + 2 * k);
        return 1;
    }
    if (c == F4Smallest3) {
        if (a + 0x10 > size) return 0;
        for (int k = 0; k < 4; k++) kc[k] = rd16(b + a + 4 + 2 * k) * Q16;
        return 1;
    }
    if (c >= F4StoreXYW && c <= F4StoreYZW) {
        if (a + 0xc > size) return 0;
        for (int k = 0; k < 3; k++) kc[k] = rd16(b + a + 4 + 2 * k) * Q16;
        return 1;
    }
    return 0;
}

static void read_f4_channel(const uint8_t *b, uint32_t size, uint32_t a, int c, const Key *k, float *o) {
    if (c == F4Constant) {
        if (a + 12 > size) {
            o[0] = o[1] = o[2] = 0;
            o[3] = 1;
            return;
        }
        for (int i = 0; i < 4; i++) o[i] = rd16s(b + a + 4 + 2 * i) * Q15;
        return;
    }
    if (c < F4Channel || c > F4StoreYZW) {
        o[0] = o[1] = o[2] = 0;
        o[3] = 1;
        return;
    }
    float qa[4], qb[4];
    f4key(b, size, a, c, k->a, qa);
    f4key(b, size, a, c, k->b, qb);
    quat_nlerp(k->f, qa, qb, o);
}
/* a channel pair's classes, as f4 / f3 / f1 would look them up (cls_of of the rotation, of the translation, and for an
 * F3Channel of its three component channels, read as f3 reads them) */
static void chan_classes(const uint8_t *b, uint32_t size, uint32_t rot, uint32_t trans, uint8_t *rc, uint8_t *tc,
                         uint32_t tcomp[3], uint8_t tcc[3]) {
    *rc = (uint8_t)cls_of(b, size, rot);
    *tc = (uint8_t)cls_of(b, size, trans);
    for (int i = 0; i < 3; i++) {
        tcomp[i] = 0;
        tcc[i] = C_NONE;
    }
    if (*tc == F3Channel && trans + 0x10 <= size)
        for (int i = 0; i < 3; i++) {
            tcomp[i] = rd32(b + trans + 4 + 4 * i);
            tcc[i] = (uint8_t)cls_of(b, size, tcomp[i]);
        }
}

int eagl_bank_open(EaglAnimBank *k, const uint8_t *b, uint32_t size) {
    if (size < 0x0c) return -1;
    k->b = b;
    k->size = size;
    k->n = rd16(b + 8);
    if (0x0c + 8 * k->n > size) return -2;
    return 0;
}
uint32_t eagl_bank_find(const EaglAnimBank *k, uint32_t hash) {
    for (uint32_t i = 0; i < k->n; i++)
        if (rd32(k->b + 0x0c + 8 * i) == hash) {
            uint32_t o = rd32(k->b + 0x10 + 8 * i);
            return cls_of(k->b, k->size, o) == AnimationData ? o : 0;
        }
    return 0;
}

static void eagl_skel_rest_(const EaglSkel *s, EaglJointPose *pose);
int eagl_skel_load(EaglSkel *s, const uint8_t *b, uint32_t size) {
    memset(s, 0, sizeof(*s));
    if (size < 0x14) return -1;
    uint32_t n = rd16(b + 0x10);
    if (!n || 0x14 + 4 * n > size) return -2;
    s->j = calloc(n, sizeof(EaglJoint));
    if (!s->j) return -3;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t o = rd32(b + 0x14 + 4 * i);
        if (o + 0x58 > size) {
            free(s->j);
            s->j = NULL;
            return -4;
        }
        EaglJoint *j = &s->j[i];
        memcpy(j->invbind, b + o, 64);
        uint32_t no = rd32(b + o + 0x40), nl = rd32(b + o + 0x44);
        j->hash = rd32(b + o + 0x48);
        memcpy(&j->parent, b + o + 0x4c, 4);
        j->rot = rd32(b + o + 0x50);
        j->trans = rd32(b + o + 0x54);
        if (no + nl <= size)
            snprintf(j->name, sizeof(j->name), "%.*s", (int)strnlen((const char *)b + no, nl), (const char *)b + no);
        if (j->parent >= (int32_t)i) j->parent = -1; /* parents precede children */
        chan_classes(b, size, j->rot, j->trans, &j->rc, &j->tc, j->tcomp, j->tcc);
    }
    s->b = b;
    s->size = size;
    s->n = n;
    /* (GERA) the rest pose: a pure function of the skeleton's default channels (read-only bytes, classes
     * found above), so eagl_skel_rest copies it (NULL on failure: made each time, as before) */
    s->rest = malloc(n * sizeof(EaglJointPose));
    if (s->rest) eagl_skel_rest_(s, s->rest);
    return 0;
}
void eagl_skel_free(EaglSkel *s) {
    free(s->j);
    free(s->rest);
    memset(s, 0, sizeof(*s));
}
int eagl_skel_find(const EaglSkel *s, const char *name) {
    for (uint32_t i = 0; i < s->n; i++)
        if (!strcmp(s->j[i].name, name)) return (int)i;
    return -1;
}
void eagl_skel_rest(const EaglSkel *s, EaglJointPose *pose) {
    GPF_T(t0);
    if (s->rest)
        memcpy(pose, s->rest, s->n * sizeof(EaglJointPose));
    else
        eagl_skel_rest_(s, pose);
    GPF_ADD(14, t0);
    GPF_N(15, 1);
}
static void eagl_skel_rest_(const EaglSkel *s, EaglJointPose *pose) {
    Key k = { 0, 0, 0, 0 };
    for (uint32_t i = 0; i < s->n; i++) {
        const EaglJoint *j = &s->j[i];
        read_f4_channel(s->b, s->size, j->rot, j->rc, &k, pose[i].q);
        read_f3_channel(s->b, s->size, j->trans, j->tc, j->tcomp, j->tcc, &k, pose[i].p);
    }
}

static void pose_matrix(const EaglJointPose *jp, float *M) {
    float x = jp->q[0], y = jp->q[1], z = jp->q[2], w = jp->q[3];
    float R[16] = { 1 - 2 * (y * y + z * z),
                    2 * (x * y + z * w),
                    2 * (x * z - y * w),
                    0,
                    2 * (x * y - z * w),
                    1 - 2 * (x * x + z * z),
                    2 * (y * z + x * w),
                    0,
                    2 * (x * z + y * w),
                    2 * (y * z - x * w),
                    1 - 2 * (x * x + y * y),
                    0,
                    jp->p[0],
                    jp->p[1],
                    jp->p[2],
                    1 };
    memcpy(M, R, 64);
}
/* R = A x B. Each element is ((((0 + A[r0] B[0c]) + A[r1] B[1c]) + A[r2] B[2c]) + A[r3] B[3c]), as the old per-element
 * loop summed it (the 0 + first term included: it turns a -0 product into +0). The 16 sums now advance
 * together, one term at a time, so the VFP's multiply-adds are 16 independent chains instead of 16 serial chains of 4
 * (the A9 waited on each one: ~2 us a joint in npc_pose). Same operations in the same order for every element, and
 * VFPv3 has no fused multiply-add (vmla rounds the product, then the sum), so the results are bit-identical
 * (tools/tests/fkmat_test.c). Not NEON: it flushes denormals. */
static void mat_mul(const float *A, const float *B, float *R) {
    float T[16];
#pragma GCC unroll 16
    for (int i = 0; i < 16; i++) T[i] = 0.0f + A[i & ~3] * B[i & 3];
#pragma GCC unroll 3
    for (int k = 1; k < 4; k++) {
#pragma GCC unroll 16
        for (int i = 0; i < 16; i++) T[i] = T[i] + A[(i & ~3) + k] * B[k * 4 + (i & 3)];
    }
    memcpy(R, T, 64);
}
void eagl_skel_fk(const EaglSkel *s, const EaglJointPose *pose, float (*W)[16]) {
    for (uint32_t i = 0; i < s->n; i++) {
        float L[16];
        pose_matrix(&pose[i], L);
        if (s->j[i].parent >= 0)
            mat_mul(L, W[s->j[i].parent], W[i]);
        else
            memcpy(W[i], L, 64);
    }
}

/* the same with the joints flagged in over keeping the W already there (a ragdoll's bodies); their children follow */
void eagl_skel_fk_over(const EaglSkel *s, const EaglJointPose *pose, float (*W)[16], const uint8_t *over) {
    for (uint32_t i = 0; i < s->n; i++) {
        if (over[i]) continue;
        float L[16];
        pose_matrix(&pose[i], L);
        if (s->j[i].parent >= 0)
            mat_mul(L, W[s->j[i].parent], W[i]);
        else
            memcpy(W[i], L, 64);
    }
}

static void chan_cache_init(EaglBinding *bd);
int eagl_bind(EaglBinding *bd, const EaglAnimBank *k, uint32_t a, const EaglSkel *s) {
    memset(bd, 0, sizeof(*bd));
    if (!a || a + 0x18 > k->size) return -1;
    const uint8_t *b = k->b;
    uint32_t jl = rd32(b + a + 0x10), n = rd32(b + a + 0x14), nj = jl + 8 <= k->size ? rd32(b + jl + 4) : 0;
    if (a + 0x18 + 8 * n > k->size || jl + 8 + 4 * nj > k->size) return -2;
    bd->ch = calloc(s->n, sizeof(EaglChan));
    if (!bd->ch) return -3;
    bd->k = k;
    bd->s = s;
    bd->anim = a;
    bd->duration = read_float(b + a + 8);
    bd->keylist = rd32(b + a + 0xc);
    for (uint32_t i = 0; i < s->n; i++) {
        EaglChan *c = &bd->ch[i];
        c->b = s->b;
        c->size = s->size;
        c->rot = s->j[i].rot;
        c->trans = s->j[i].trans;
        for (uint32_t m = 0; m < nj && m < n; m++)
            if (rd32(b + jl + 8 + 4 * m) == s->j[i].hash) {
                c->b = b;
                c->size = k->size;
                c->rot = rd32(b + a + 0x18 + 8 * m);
                c->trans = rd32(b + a + 0x1c + 8 * m);
                break;
            }
        chan_classes(c->b, c->size, c->rot, c->trans, &c->rc, &c->tc, c->tcomp, c->tcc);
    }
    chan_cache_init(bd); /* (GERA: NULL on failure: sampled as before) */
    return 0;
}
/* (GERA) a binding's sample is a pure function of the binding (fixed at bind) and its clamped time: when
 * a sample comes at the same time (the same bits) as the binding's last one - a cross-fade's old side and an authored
 * first pose updated with dt 0, a finished clip held at its end, a held message's operand - the second one keeps its
 * pose, and the next ones at that time copy it */
struct EaglSampleMemo {
    uint32_t tb;         /* the last sample's clamped time (bits) */
    uint8_t has, ok;     /* tb set; pose holds the sample at tb */
    EaglJointPose *pose; /* (made at the first repeat) */
};
void eagl_bind_free(EaglBinding *b) {
    free(b->ch);
    free(b->cc);
    if (b->memo) free(b->memo->pose);
    free(b->memo);
    memset(b, 0, sizeof(*b));
}
static void chan_sample(const EaglChan *c, const Key *k, EaglJointPose *jp) {
    read_f4_channel(c->b, c->size, c->rot, c->rc, k, jp->q);
    read_f3_channel(c->b, c->size, c->trans, c->tc, c->tcomp, c->tcc, k, jp->p);
}
/* (GERA) the samples' repeated work kept per joint of the binding. Every channel reader is a pure function
 * of the bank's bytes (never written after loading), the channel (fixed at bind) and the Key, so:
 *  - a joint on the skeleton's default channels is always sampled with the zero key (k0): its whole output is the same
 *    at every sample; so is an F4Constant rotation (or a class read_f4_channel answers with the identity), an
 * F3Constant translation, and an F3Channel whose three components are F1Constant (read_f1_channel ignores the key for
 * them). Those outputs are made once, by the same readers, when the binding is made (cc->rc / cc->tc set);
 *  - the other rotations read two keys (f4key of key a and key b, a pure function of the key index) and nlerp them:
 *    the two last decoded keys are kept by index and reused when a sample needs the same index again (the keys come
 *    ~22 times a second, the samples 30: most samples need the same pair as the last one). nlerp itself always runs.
 * The output is the same bytes as chan_sample's. */
struct EaglChanCache {
    uint8_t rc, tc; /* the rotation / translation output is fixed: q / p */
    uint8_t has_kc; /* kc holds the keyed rotation's constants (f4key_consts) */
    int32_t ia, ib; /* the key indices of qa / qb (-1: none) */
    float q[4], p[3];
    float qa[4], qb[4];
    float kc[4];
};
static void chan_cache_init(EaglBinding *bd) {
    bd->cc = calloc(bd->s->n ? bd->s->n : 1, sizeof(EaglChanCache));
    if (!bd->cc) return;
    bd->memo = calloc(1, sizeof(EaglSampleMemo)); /* (NULL: no memo) */
    Key k0 = { 0, 0, 0, 0 };
    for (uint32_t i = 0; i < bd->s->n; i++) {
        const EaglChan *c = &bd->ch[i];
        EaglChanCache *x = &bd->cc[i];
        x->ia = x->ib = -1;
        int def = c->b != bd->k->b; /* (sampled with k0 only) */
        x->rc = def || c->rc == F4Constant || c->rc < F4Channel || c->rc > F4StoreYZW;
        x->tc = def || c->tc != F3Channel ||
                (c->tcc[0] == F1Constant && c->tcc[1] == F1Constant && c->tcc[2] == F1Constant);
        if (x->rc) read_f4_channel(c->b, c->size, c->rot, c->rc, &k0, x->q); /* (the key is not read: k0 or any) */
        if (x->tc) read_f3_channel(c->b, c->size, c->trans, c->tc, c->tcomp, c->tcc, &k0, x->p);
        if (!x->rc) x->has_kc = (uint8_t)f4key_consts(c->b, c->size, c->rot, c->rc, x->kc);
    }
}
/* joint_sample's key step for a keyed rotation, with the channel's constants read at bind: x->qa / x->qb
 * become keys k->a / k->b (kept, swapped or decoded) */
static void joint_keys(const EaglChan *c, EaglChanCache *x, const Key *k) {
    if (x->ia == k->a && x->ib == k->b) return; /* (both kept: the copies below would write the same bytes) */
    const float *kc = x->has_kc ? x->kc : NULL;
    float qa[4], qb[4];
    if (x->ia == k->a)
        memcpy(qa, x->qa, 16);
    else if (x->ib == k->a)
        memcpy(qa, x->qb, 16);
    else
        f4key_with_consts(c->b, c->size, c->rot, c->rc, k->a, qa, kc);
    if (x->ib == k->b)
        memcpy(qb, x->qb, 16);
    else if (x->ia == k->b)
        memcpy(qb, x->qa, 16);
    else
        f4key_with_consts(c->b, c->size, c->rot, c->rc, k->b, qb, kc);
    x->ia = k->a;
    memcpy(x->qa, qa, 16);
    x->ib = k->b;
    memcpy(x->qb, qb, 16);
}
/* every joint as joint_sample makes it (bd->cc set), the keyed rotations' nlerps four at a time. A keyed
 * rotation or translation is always the clip's own channel (a joint on the skeleton's defaults is fixed: x->rc and
 * x->tc), so key ka; each nlerp reads its joint's x->qa / x->qb, which no other joint's step writes */
static void bind_sample_x4(const EaglBinding *bd, const Key *ka, EaglJointPose *pose) {
    const float *A[4], *B[4];
    float *O[4];
    int m = 0;
    for (uint32_t i = 0; i < bd->s->n; i++) {
        const EaglChan *c = &bd->ch[i];
        EaglChanCache *x = &bd->cc[i];
        if (x->rc)
            memcpy(pose[i].q, x->q, 16);
        else {
            joint_keys(c, x, ka);
            A[m] = x->qa;
            B[m] = x->qb;
            O[m] = pose[i].q;
            if (++m == 4) {
                quat_nlerp4(ka->f, A, B, O);
                m = 0;
            }
        }
        if (x->tc)
            memcpy(pose[i].p, x->p, 12);
        else
            read_f3_channel(c->b, c->size, c->trans, c->tc, c->tcomp, c->tcc, ka, pose[i].p);
    }
    for (int l = 0; l < m; l++) quat_nlerp(ka->f, A[l], B[l], O[l]);
}
void eagl_pose_nlerp(float t, const EaglJointPose *a, const EaglJointPose *b, EaglJointPose *o, int nj) {
    int j = 0;
    for (; j + 4 <= nj; j += 4) {
        const float *const A[4] = { a[j].q, a[j + 1].q, a[j + 2].q, a[j + 3].q };
        const float *const B[4] = { b[j].q, b[j + 1].q, b[j + 2].q, b[j + 3].q };
        float *const O[4] = { o[j].q, o[j + 1].q, o[j + 2].q, o[j + 3].q };
        quat_nlerp4(t, A, B, O);
    }
    for (; j < nj; j++) quat_nlerp(t, a[j].q, b[j].q, o[j].q);
}
static void joint_sample(const EaglBinding *bd, uint32_t i, const Key *ka, EaglJointPose *jp) {
    const EaglChan *c = &bd->ch[i];
    const Key *k = c->b == bd->k->b ? ka : &(const Key){ 0, 0, 0, 0 };
    EaglChanCache *x = bd->cc ? &bd->cc[i] : NULL;
    if (!x) {
        chan_sample(c, k, jp);
        return;
    }
    if (x->rc)
        memcpy(jp->q, x->q, 16);
    else { /* read_f4_channel's keyed path: f4key(a), f4key(b), nlerp */
        float qa[4], qb[4];
        if (x->ia == k->a)
            memcpy(qa, x->qa, 16);
        else if (x->ib == k->a)
            memcpy(qa, x->qb, 16);
        else
            f4key(c->b, c->size, c->rot, c->rc, k->a, qa);
        if (x->ib == k->b)
            memcpy(qb, x->qb, 16);
        else if (x->ia == k->b)
            memcpy(qb, x->qa, 16);
        else
            f4key(c->b, c->size, c->rot, c->rc, k->b, qb);
        x->ia = k->a;
        memcpy(x->qa, qa, 16);
        x->ib = k->b;
        memcpy(x->qb, qb, 16);
        quat_nlerp(k->f, qa, qb, jp->q);
    }
    if (x->tc)
        memcpy(jp->p, x->p, 12);
    else
        read_f3_channel(c->b, c->size, c->trans, c->tc, c->tcomp, c->tcc, k, jp->p);
}
void eagl_bind_sample(const EaglBinding *bd, float t, EaglJointPose *pose) {
    GPF_T(t0);
    if (!(t <= bd->duration)) t = bd->duration; /* clamps to the duration */
#ifdef GERA_PROF
    uint32_t own = 0;
    for (uint32_t i = 0; i < bd->s->n; i++) own += bd->ch[i].b == bd->k->b;
#endif
    if (bd->cc) { /* the memo, the nlerps four at a time */
        EaglSampleMemo *m = bd->memo;
        uint32_t tb;
        memcpy(&tb, &t, 4);
        if (m && m->has && m->tb == tb && m->ok)
            memcpy(pose, m->pose, bd->s->n * sizeof *pose);
        else {
            Key ka = keyinfo(bd->k->b, bd->k->size, bd->keylist, t);
            bind_sample_x4(bd, &ka, pose);
            if (m && m->has && m->tb == tb) { /* (a repeat: kept for the next ones) */
                if (!m->pose) m->pose = malloc(bd->s->n * sizeof *pose);
                if (m->pose) {
                    memcpy(m->pose, pose, bd->s->n * sizeof *pose);
                    m->ok = 1;
                }
            } else if (m) {
                m->tb = tb;
                m->has = 1;
                m->ok = 0;
            }
        }
    } else { /* (no cache: every joint by chan_sample) */
        Key ka = keyinfo(bd->k->b, bd->k->size, bd->keylist, t);
        for (uint32_t i = 0; i < bd->s->n; i++) joint_sample(bd, i, &ka, &pose[i]);
    }
    GPF_ADD(0, t0);
    GPF_N(1, 1);
    GPF_N(2, own);
    GPF_N(3, bd->s->n - own);
#ifdef GERA_PROF
    /* (profile builds) one sample in 64 made again by chan_sample, as before the cache, the memo and the nlerps four at
     * a time, and compared byte for byte */
    {
        static uint32_t ck;
        static EaglJointPose *S;
        static uint32_t ns;
        if (bd->cc && ++ck % 64 == 0) {
            if (ns < bd->s->n) {
                EaglJointPose *t2 = realloc(S, bd->s->n * sizeof *S);
                if (t2) {
                    S = t2;
                    ns = bd->s->n;
                }
            }
            if (ns >= bd->s->n) {
                Key ka = keyinfo(bd->k->b, bd->k->size, bd->keylist, t), k0 = { 0, 0, 0, 0 };
                for (uint32_t i = 0; i < bd->s->n; i++)
                    chan_sample(&bd->ch[i], bd->ch[i].b == bd->k->b ? &ka : &k0, &S[i]);
                eagl_anim_chk[0]++;
                eagl_anim_chk[1] += memcmp(S, pose, bd->s->n * sizeof *S) != 0;
            }
        }
    }
#endif
}
/* (GERA) joint 0 alone, as eagl_bind_sample makes it (each joint is sampled on its own): for the root
 * motion's start / wrap samples (no whole-skeleton sample into a scratch pose) */
static void bind_sample_root(const EaglBinding *bd, float t, EaglJointPose *root) {
    if (!(t <= bd->duration)) t = bd->duration;
    Key ka = keyinfo(bd->k->b, bd->k->size, bd->keylist, t);
    if (bd->s->n) joint_sample(bd, 0, &ka, root);
}

int eagl_play_start(EaglPlayback *p, const EaglAnimBank *k, uint32_t anim, const EaglSkel *s, float start, int loops) {
    memset(p, 0, sizeof(*p));
    GPF_T(t0);
    int br = eagl_bind(&p->bind, k, anim, s);
    GPF_ADD(11, t0);
    GPF_N(12, 1);
    if (br) return -1;
    p->elapsed = p->time = p->prev = p->ref_t = start;
    p->forever = loops < 1;
    p->end = p->bind.duration * (float)loops;
    EaglJointPose r0 = { { 0, 0, 0, 1 }, { 0, 0, 0 } };
    /* (the root alone: the same values as a whole sample's) */
    bind_sample_root(&p->bind, start, &r0);
    memcpy(p->root_q, r0.q, 16);
    memcpy(p->root_p, r0.p, 12);
    return 0;
}
void eagl_play_set_events(EaglPlayback *p, const uint8_t *ev, int nev) {
    /* +0xb0 = the start time */
    p->ev = ev;
    p->nev = ev ? nev : 0;
    p->ev_last = p->elapsed;
    p->ev_fired = 0;
}
/* the events of frames (from, to]; all up to `to` on the first call; across a wrap the rest of the
 * clip, then the start of the next loop if one follows (p4 < end and the clip is shorter than the end) */
static void ev_window(EaglPlayback *p, uint32_t from, uint32_t to, float p4, EaglEventFn fn, void *ctx) {
    if (to == from && p->ev_fired) return;
    float end = p->forever ? 3.4e38f : p->end, D = p->bind.duration;
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1 && !(from >= to && p4 < end && D < end)) break;
        for (int i = 0; i < p->nev; i++) {
            const uint8_t *r = p->ev + 12 * i;
            uint32_t f = r[0] | r[1] << 8;
            int ok = pass == 1   ? f <= to
                     : from < to ? (from < f || !p->ev_fired) && f <= to
                                 : (from < f || !p->ev_fired);
            if (ok)
                fn(ctx, r[2] | r[3] << 8,
                   (uint32_t)r[4] | (uint32_t)r[5] << 8 | (uint32_t)r[6] << 16 | (uint32_t)r[7] << 24);
        }
    }
}
/* x87: fmod, x 30, floor */
static uint32_t ev_frame(double t, double D) {
    return (uint32_t)floor(fmod(t, D) * 30.0);
}
int eagl_anim_short_steps;
/* (GERA, 60 fps) A playback's first dispatch that has not crossed a 30 Hz frame yet (from == to): the original fires
 * every
 * event of the clip there (its from >= to branch with +0xb4 clear), then each again on its own frame: the doubled
 * melee / reload sounds and telegrams at 60 fps. A 2-v-blank step (1.001 frames) always crosses a frame, so at 30 fps
 * this case never comes up at a normal animation rate. With a shorter step, fire what a 2-v-blank first dispatch
 * would by now: the events up to `to`, in their order; the rest come on their frames as usual. */
static void ev_first_short(const EaglPlayback *p, uint32_t to, EaglEventFn fn, void *ctx) {
    for (int i = 0; i < p->nev; i++) {
        const uint8_t *r = p->ev + 12 * i;
        if ((uint32_t)(r[0] | r[1] << 8) <= to)
            fn(ctx, r[2] | r[3] << 8,
               (uint32_t)r[4] | (uint32_t)r[5] << 8 | (uint32_t)r[6] << 16 | (uint32_t)r[7] << 24);
    }
}
void eagl_play_events(EaglPlayback *p, EaglEventFn fn, void *ctx) {
    if (!p->nev || (p->ev_last == p->elapsed && p->ev_fired)) return;
    const double eps = (double)0.001f;
    float cur = p->elapsed, last = p->ev_last, D = p->bind.duration;
    if (D > 0) {
        if (!(cur - last <= D)) { /* more than one clip length: tail, whole loops, head */
            float p4 = (float)((double)last + eps);
            uint32_t to = (uint32_t)floor((double)D * 30.0);
            ev_window(p, ev_frame((double)last + eps, D), to, p4, fn, ctx);
            int k = (int)((cur - last) / D);
            for (int i = 1; i < k; i++) ev_window(p, 0, to, p4, fn, ctx);
            ev_window(p, 0, ev_frame((double)cur + eps, D), p4, fn, ctx);
        } else {
            uint32_t from = ev_frame((double)last + eps, D), to = ev_frame((double)cur + eps, D);
            if (from == to && !p->ev_fired && eagl_anim_short_steps)
                ev_first_short(p, to, fn, ctx);
            else
                ev_window(p, from, to, D, fn, ctx);
        }
    }
    p->ev_last = cur;
    p->ev_fired = 1;
}
void eagl_play_stop(EaglPlayback *p) {
    eagl_bind_free(&p->bind);
    memset(p, 0, sizeof(*p));
}
int eagl_play_done(const EaglPlayback *p) {
    return !p->forever && p->end <= p->elapsed + 1e-6f;
}
void eagl_play_advance(EaglPlayback *p, float dt) {
    /* (the original stores the new time at +0x58 after the evaluate: the evaluate sees the previous update's) */
    p->prev = p->time;
    float D = p->bind.duration, t = p->time + dt;
    p->elapsed += dt;
    if (!p->forever && p->end <= p->elapsed) {
        p->elapsed = p->end;
        t = D;
    }
    if (D > 0)
        while (D < t) t -= D;
    else
        t = 0;
    p->time = t;
}

static void qmul(const float *a, const float *b, float *o) {
    float r[4] = { a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
                   a[3] * b[1] + a[1] * b[3] + a[2] * b[0] - a[0] * b[2],
                   a[3] * b[2] + a[2] * b[3] + a[0] * b[1] - a[1] * b[0],
                   a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2] };
    memcpy(o, r, 16);
}
/* the root motion since the previous update. Its reference is the root at the last evaluate (+0x60); when
 * updates ran without a pose since then (an operand a blend did not select: advanced only), the reference is sampled
 * again at the previous update's time (+0x58), so the motion never spans the skipped updates */
void eagl_play_evaluate(EaglPlayback *p, EaglJointPose *pose) {
    eagl_bind_sample(&p->bind, p->time, pose);
    float q[4], pp[3], dp[3];
    memcpy(q, pose[0].q, 16);
    memcpy(pp, pose[0].p, 12);
    if (p->ref_t != p->prev) {
        EaglJointPose r = { { 0, 0, 0, 1 }, { 0, 0, 0 } };
        bind_sample_root(&p->bind, p->prev, &r);
        memcpy(p->root_q, r.q, 16);
        memcpy(p->root_p, r.p, 12);
    }
    if (p->time >= p->prev)
        for (int a = 0; a < 3; a++) dp[a] = pp[a] - p->root_p[a];
    /* wrapped: (end of the clip - last) + (now - start); (GERA) the root alone at the two ends (the
     * same values as whole-skeleton samples into a scratch pose would give) */
    else {
        EaglJointPose r1, r0;
        bind_sample_root(&p->bind, p->bind.duration, &r1);
        bind_sample_root(&p->bind, 0, &r0);
        for (int a = 0; a < 3; a++) dp[a] = (r1.p[a] - p->root_p[a]) + (pp[a] - r0.p[a]);
    }
    float n = p->root_q[0] * p->root_q[0] + p->root_q[1] * p->root_q[1] + p->root_q[2] * p->root_q[2] +
              p->root_q[3] * p->root_q[3];
    float inv[4] = { -p->root_q[0] / n, -p->root_q[1] / n, -p->root_q[2] / n, p->root_q[3] / n };
    qmul(inv, q, pose[0].q);
    EaglJointPose r = { { inv[0], inv[1], inv[2], inv[3] }, { 0, 0, 0 } };
    float M[16];
    pose_matrix(&r, M);
    for (int a = 0; a < 3; a++) pose[0].p[a] = dp[0] * M[a] + dp[1] * M[4 + a] + dp[2] * M[8 + a];
    memcpy(p->root_q, q, 16);
    memcpy(p->root_p, pp, 12);
    p->ref_t = p->time;
}

int eagl_crt_rand(void);
/* .aso: u32 entry count at +0x24, entry offsets from +0x28; entry {?, node, name, ?} */
static int aso_node(const uint8_t *b, uint32_t size, uint32_t a, EaglAsoEntry *e, int depth) {
    int c = cls_of(b, size, a);
    if (depth > 12) return -1;
    if (c == A_SimpleOperand || c == A_WeightedOperand || c == A_MatrixBlendOperand || c == A_TurnOperand)
        /* operands: +4 node (WeightedOperand: +8 weight; MatrixBlendOperand: +8 its blend-space point) */
        return a + 8 <= size ? aso_node(b, size, rd32(b + a + 4), e, depth + 1) : -1;
    if (e->n >= 8) return -2;
    if (c == A_AnimationOperation) {
        if (a + 0x14 > size) return -1;
        EaglAsoStep *s = &e->step[e->n++];
        memset(s, 0, sizeof(*s));
        memcpy(&s->lmin, b + a + 4, 4);
        memcpy(&s->lmax, b + a + 8, 4);
        s->start = read_float(b + a + 0xc);
        s->anim = rd32(b + a + 0x10);
        if (a + 0x2e <= size) { /* timed events: u16 count at +0x2c, 12-byte records from +0x2e */
            int n = b[a + 0x2c] | b[a + 0x2d] << 8;
            if (n > 0 && a + 0x2e + 12u * (uint32_t)n <= size) {
                s->ev = b + a + 0x2e;
                s->nev = n;
            }
        }
        return 0;
    }
    if (c == A_MessageOperation) {
        EaglAsoStep *s = &e->step[e->n++];
        memset(s, 0, sizeof(*s));
        s->message = 1;
        snprintf(s->msg, sizeof(s->msg), "%.*s", (int)strnlen((const char *)b + a + 4, size - a - 4),
                 (const char *)b + a + 4);
        return 0;
    }
    if (c == A_CompoundOperation) {
        if (a + 0xc > size) return -1;
        uint32_t n = rd32(b + a + 4), op = rd32(b + a + 8);
        int oc = cls_of(b, size, op);
        if (a + 0xc + 4 * n > size || n == 0) return -3;
        if (oc == A_RandomOperator) {
            /* RandomOperator: the operands' weights (WeightedOperand +8) summed; a total > 0
             * picks by rand % total over the running sums, else rand % count; that operand is instantiated */
            uint32_t total = 0, pick = 0;
            for (uint32_t i = 0; i < n; i++) {
                uint32_t o = rd32(b + a + 0xc + 4 * i);
                if (cls_of(b, size, o) == A_WeightedOperand && o + 12 <= size) total += rd32(b + o + 8);
            }
            if (total) {
                uint32_t r = (uint32_t)eagl_crt_rand() % total;
                for (pick = 0; pick < n; pick++) {
                    uint32_t o = rd32(b + a + 0xc + 4 * pick), w = o + 12 <= size ? rd32(b + o + 8) : 0;
                    if (r < w) break;
                    r -= w;
                }
                if (pick >= n) pick = n - 1;
            } else
                pick = (uint32_t)eagl_crt_rand() % n;
            return aso_node(b, size, rd32(b + a + 0xc + 4 * pick), e, depth + 1) ? -4 : 0;
        }
        if (oc == A_SelectionOperator || oc == A_ScriptOperator || oc == A_ScriptExOperator ||
            oc == A_LinearBlendOperator || oc == A_LinearBlendExOperator || oc == A_MatrixBlendOperator) {
            /* GERA interim (the Lua 5.0 script choices and the per-frame blends are not run yet): the rest-state
             * operand 0 - a script's first choice, a selection's index 0, a blend at parameter 0 (LinearBlend's
             * first operand, MatrixBlend's centre operand (0, 0)) */
            e->approx = 1;
            return aso_node(b, size, rd32(b + a + 0xc), e, depth + 1) ? -4 : 0;
        }
        if (oc != A_SequenceOperator) return -3;
        for (uint32_t i = 0; i < n; i++)
            if (aso_node(b, size, rd32(b + a + 0xc + 4 * i), e, depth + 1)) return -4;
        return 0;
    }
    return -5;
}
/* the C runtime's rand as the Xbox CRT has it (_rand, MSVC LCG; the main thread's state, _getptd +0x14):
 * one state for the whole game (the animation library's RandomOperator and Playback loop counts, the
 * thrown objects, the Lua chunks' math.random). Seeded once at the process start (srand(rdtsc));
 * never re-seeded per level (the only other srand is Lua's math.randomseed) */
static uint32_t g_crt_seed = 1;
int eagl_crt_rand(void) {
    g_crt_seed = g_crt_seed * 214013u + 2531011u;
    return (int)(g_crt_seed >> 16 & 0x7fff);
}
void eagl_crt_srand(uint32_t seed) {
    g_crt_seed = seed;
}
int eagl_aso_entry(const uint8_t *b, uint32_t size, const char *name, EaglAsoEntry *e) {
    memset(e, 0, sizeof(*e));
    if (size < 0x28) return -1;
    uint32_t n = rd32(b + 0x24);
    for (uint32_t i = 0; i < n && 0x28 + 4 * i + 4 <= size; i++) {
        uint32_t en = rd32(b + 0x28 + 4 * i);
        if (en + 12 > size) continue;
        uint32_t no = rd32(b + en + 8);
        if (no >= size || strncmp((const char *)b + no, name, size - no)) continue;
        return aso_node(b, size, rd32(b + en + 4), e, 0);
    }
    return -6;
}
