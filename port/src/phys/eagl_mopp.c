/* Havok 2 MOPP queries (box machine, ray machine). Original GERA code; see eagl_mopp.h. */
#include "phys/eagl_mopp.h"
#include <math.h>
#include <string.h>
#include "core/bytes.h"

static uint32_t be16(const uint8_t *p) {
    return (uint32_t)p[0] << 8 | p[1];
}
static uint32_t be24(const uint8_t *p) {
    return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
}
static const float *info(const uint8_t *blk) {
    return (const float *)blk;
}

/* ---------------------------------------------------------------- the box machine */
typedef struct {
    int qmax[3], qmin[3];
    EaglMoppKeyFn fn;
    void *ctx;
} AVm; /* object: +0x10, +0x20 */
typedef struct {
    int hi[3], lo[3], off[3];
    uint32_t prim;
    int shift;
} AState; /* 0x38-byte node state */

static void run_box_machine(const AVm *vm, const AState *in, const uint8_t *pc) {
    AState s = *in; /* (the engine copies on its first write) */
    for (;;) {
        uint8_t op = *pc;
        if (op >= 0x6c) return;
        int a, hs, ls, A, B;
        switch (op) {
            case 0x00: return;
            case 0x01:
            case 0x02:
            case 0x03:
            case 0x04: { /* rescale: offset' = (offset + c) << op, shift += op */
                int sh = s.shift + op, b = 16 - sh;
                for (int i = 0; i < 3; i++) {
                    int off = (int)(((uint32_t)pc[1 + i] + (uint32_t)s.off[i]) << op);
                    s.lo[i] = (vm->qmin[i] >> b) - off;
                    s.hi[i] = ((vm->qmax[i] >> b) + 1) - off;
                    s.off[i] = off;
                }
                s.shift = sh;
                pc += 4;
                continue;
            }
            case 0x05: pc += pc[1] + 2; continue;
            case 0x06: pc += pc[1] * 0x100u + pc[2] + 3; continue;
            case 0x07: pc += be24(pc + 1) + 4; continue;
            case 0x09:
                s.prim += pc[1];
                pc += 2;
                continue;
            case 0x0a:
                s.prim += be16(pc + 1);
                pc += 3;
                continue;
            case 0x0b:
                s.prim = be32(pc + 1);
                pc += 5;
                continue;
            case 0x10:
            case 0x11:
            case 0x12: /* a split on one axis: left below A, right from B */
                a = op - 0x10;
                A = pc[1];
                B = pc[2];
                if (B < s.hi[a]) {
                    const uint8_t *right = pc + 4 + pc[3];
                    if (s.lo[a] < A) run_box_machine(vm, &s, pc + 4);
                    pc = right;
                } else {
                    if (A <= s.lo[a]) return;
                    pc += 4;
                }
                continue;
            case 0x13:
                hs = s.hi[1] + s.hi[2];
                ls = s.lo[1] + s.lo[2];
                A = pc[1] * 2;
                B = pc[2] * 2;
                goto diag;
            case 0x14:
                hs = s.hi[1] - s.lo[2];
                ls = s.lo[1] - s.hi[2];
                A = pc[1] * 2 - 0xff;
                B = pc[2] * 2 - 0xff;
                goto diag;
            case 0x15:
                hs = s.hi[0] + s.hi[2];
                ls = s.lo[0] + s.lo[2];
                A = pc[1] * 2;
                B = pc[2] * 2;
                goto diag;
            case 0x16:
                hs = s.hi[0] - s.lo[2];
                ls = s.lo[0] - s.hi[2];
                A = pc[1] * 2 - 0xff;
                B = pc[2] * 2 - 0xff;
                goto diag;
            case 0x17:
                hs = s.hi[0] + s.hi[1];
                ls = s.lo[0] + s.lo[1];
                A = pc[1] * 2;
                B = pc[2] * 2;
                goto diag;
            case 0x18:
                hs = s.hi[0] - s.lo[1];
                ls = s.lo[0] - s.hi[1];
                A = pc[1] * 2 - 0xff;
                B = pc[2] * 2 - 0xff;
                goto diag;
            case 0x19:
                hs = s.hi[0] + s.hi[1] + s.hi[2];
                ls = s.lo[0] + s.lo[1] + s.lo[2];
                A = pc[1] * 3;
                B = pc[2] * 3;
                goto diag;
            case 0x1a:
                hs = s.hi[1] - s.lo[2] + s.hi[0];
                ls = s.lo[1] - s.hi[2] + s.lo[0];
                A = (pc[1] - 0x55) * 3;
                B = (pc[2] - 0x55) * 3;
                goto diag;
            case 0x1b:
                hs = s.hi[2] - s.lo[1] + s.hi[0];
                ls = s.lo[2] - s.hi[1] + s.lo[0];
                A = (pc[1] - 0x55) * 3;
                B = (pc[2] - 0x55) * 3;
                goto diag;
            case 0x1c:
                hs = s.hi[0] - s.lo[2] - s.lo[1];
                ls = s.lo[0] - s.hi[2] - s.hi[1];
                A = (pc[1] - 0xaa) * 3;
                B = (pc[2] - 0xaa) * 3;
            diag:
                if (B < hs) {
                    const uint8_t *right = pc + 4 + pc[3];
                    if (ls < A) run_box_machine(vm, &s, pc + 4);
                    pc = right;
                } else {
                    if (A <= ls) return;
                    pc += 4;
                }
                continue;
            case 0x20:
            case 0x21:
            case 0x22: /* one plane, 8-bit jump */
                a = op - 0x20;
                A = pc[1];
                if (A < s.hi[a]) {
                    const uint8_t *right = pc + 3 + pc[2];
                    if (s.lo[a] <= A) run_box_machine(vm, &s, pc + 3);
                    pc = right;
                } else
                    pc += 3;
                continue;
            case 0x23:
            case 0x24:
            case 0x25: { /* a split with 16-bit jumps to both children */
                a = op - 0x23;
                A = pc[1];
                B = pc[2];
                const uint8_t *left = pc + 7 + be16(pc + 3), *right = pc + 7 + be16(pc + 5);
                if (B < s.hi[a]) {
                    if (s.lo[a] < A) run_box_machine(vm, &s, left);
                    pc = right;
                } else {
                    if (A <= s.lo[a]) return;
                    pc = left;
                }
                continue;
            }
            case 0x26:
            case 0x27:
            case 0x28: /* bounds on one axis (node coordinates) */
                a = op - 0x26;
                if (s.hi[a] < pc[1]) return;
                if (pc[2] <= s.lo[a]) return;
                pc += 3;
                continue;
            case 0x29:
            case 0x2a:
            case 0x2b: /* bounds on one axis (24-bit, against the query itself) */
                a = op - 0x29;
                if (vm->qmax[a] < (int)be24(pc + 1)) return;
                if ((int)be24(pc + 4) < vm->qmin[a]) return;
                pc += 7;
                continue;
            case 0x50: vm->fn(vm->ctx, pc[1] + s.prim); return;
            case 0x51: vm->fn(vm->ctx, be16(pc + 1) + s.prim); return;
            case 0x52: vm->fn(vm->ctx, be24(pc + 1) + s.prim); return;
            case 0x53: vm->fn(vm->ctx, be32(pc + 1) + s.prim); return;
            /* properties (not used by GERA) */
            case 0x60:
            case 0x61:
            case 0x62:
            case 0x63: pc += 2; continue;
            case 0x64:
            case 0x65:
            case 0x66:
            case 0x67: pc += 3; continue;
            case 0x68:
            case 0x69:
            case 0x6a:
            case 0x6b: pc += 5; continue;
            default:
                if (op >= 0x30 && op < 0x50) {
                    vm->fn(vm->ctx, (uint32_t)(op - 0x30) + s.prim);
                    return;
                }
                return; /* invalid opcode (the engine reports and stops) */
        }
    }
}

/* (p - off) x scale in extended precision, rounded to float, then to the nearest int */
static int quant(float p, float off, float scale) {
    float q = (float)(((double)p - (double)off) * (double)scale);
    return (int)lrint((double)q);
}

void eagl_mopp_query_aabb(const uint8_t *blk, const float mn[3], const float mx[3], EaglMoppKeyFn fn, void *ctx) {
    const float *in = info(blk);
    AVm vm;
    vm.fn = fn;
    vm.ctx = ctx;
    for (int i = 0; i < 3; i++) {
        vm.qmin[i] = quant(mn[i], in[i], in[3]) - 1;
        vm.qmax[i] = quant(mx[i], in[i], in[3]) - 1;
    }
    AState s;
    memset(&s, 0, sizeof(s));
    for (int i = 0; i < 3; i++) {
        s.hi[i] = (vm.qmax[i] >> 16) + 1;
        s.lo[i] = vm.qmin[i] >> 16;
    }
    run_box_machine(&vm, &s, blk + 0x30);
}

/* ---------------------------------------------------------------- the ray machine */
typedef struct {
    const float *in;
    float inv_scale, from[3], to[3];
    float *best;
    EaglMoppRayFn fn;
    void *ctx;
} RVm;
typedef struct {
    float off[3];
    int shift;
    float scale;
    uint32_t prim;
} RState; /* 0x20-byte node state */

static void lerp3(float *o, const float *f, const float *t, float u) {
    for (int k = 0; k < 3; k++) o[k] = (1.0f - u) * f[k] + u * t[k];
}
/* the segment's far end moved to the current nearest hit, in this node's coordinates */
static void to_hit(const RVm *vm, const RState *s, float *t) {
    float b = *vm->best;
    for (int k = 0; k < 3; k++) t[k] = (((1.0f - b) * vm->from[k] + b * vm->to[k]) - vm->in[k]) * s->scale - s->off[k];
}

static void run_ray_machine(const RVm *vm, const RState *in, const uint8_t *pc, float seg[2][3]) {
    RState s = *in;
    for (;;) {
        uint8_t op = *pc;
        if (op >= 0x6c) return;
        int axis = 999;
        float A, B, fv, tv;
        const uint8_t *left, *right;
        switch (op) {
            case 0x00: return;
            case 0x01:
            case 0x02:
            case 0x03:
            case 0x04: {
                float m = (float)(1 << op);
                for (int k = 0; k < 3; k++) {
                    float c = (float)pc[1 + k];
                    seg[0][k] = m * (seg[0][k] - c);
                    seg[1][k] = m * (seg[1][k] - c);
                    s.off[k] = m * (s.off[k] + c);
                }
                s.shift += op;
                s.scale *= m;
                pc += 4;
                continue;
            }
            case 0x05: pc += pc[1] + 2; continue;
            case 0x06: pc += pc[1] * 0x100u + pc[2] + 3; continue;
            case 0x07: pc += be24(pc + 1) + 4; continue;
            case 0x09:
                s.prim += pc[1];
                pc += 2;
                continue;
            case 0x0a:
                s.prim += be16(pc + 1);
                pc += 3;
                continue;
            case 0x0b:
                s.prim = be32(pc + 1);
                pc += 5;
                continue;
            case 0x10:
            case 0x11:
            case 0x12:
                axis = op - 0x10;
                A = pc[1];
                B = pc[2];
                fv = seg[0][axis];
                tv = seg[1][axis];
                left = pc + 4;
                right = pc + 4 + pc[3];
                break;
#define DIAG(EXPR, AA, BB)                                                                                             \
    do {                                                                                                               \
        const float *p_ = seg[0];                                                                                      \
        fv = (EXPR);                                                                                                   \
        p_ = seg[1];                                                                                                   \
        tv = (EXPR);                                                                                                   \
        A = (float)(AA);                                                                                               \
        B = (float)(BB);                                                                                               \
        left = pc + 4;                                                                                                 \
        right = pc + 4 + pc[3];                                                                                        \
    } while (0)
            case 0x13: DIAG(p_[2] + p_[1], pc[1] * 2, pc[2] * 2); break;
            case 0x14: DIAG(p_[1] - p_[2], pc[1] * 2 - 0xff, pc[2] * 2 - 0xff); break;
            case 0x15: DIAG(p_[2] + p_[0], pc[1] * 2, pc[2] * 2); break;
            case 0x16: DIAG(p_[0] - p_[2], pc[1] * 2 - 0xff, pc[2] * 2 - 0xff); break;
            case 0x17: DIAG(p_[1] + p_[0], pc[1] * 2, pc[2] * 2); break;
            case 0x18: DIAG(p_[0] - p_[1], pc[1] * 2 - 0xff, pc[2] * 2 - 0xff); break;
            case 0x19: DIAG(p_[2] + p_[1] + p_[0], pc[1] * 3, pc[2] * 3); break;
            case 0x1a: DIAG((p_[1] + p_[0]) - p_[2], (pc[1] - 0x55) * 3, (pc[2] - 0x55) * 3); break;
            case 0x1b: DIAG((p_[0] - p_[1]) + p_[2], (pc[1] - 0x55) * 3, (pc[2] - 0x55) * 3); break;
            case 0x1c: DIAG((p_[0] - p_[1]) - p_[2], (pc[1] - 0xaa) * 3, (pc[2] - 0xaa) * 3); break;
#undef DIAG
            case 0x20:
            case 0x21:
            case 0x22:
                axis = op - 0x20;
                B = pc[1];
                A = pc[1] + 1.0f;
                fv = seg[0][axis];
                tv = seg[1][axis];
                left = pc + 3;
                right = pc + 3 + pc[2];
                break;
            case 0x23:
            case 0x24:
            case 0x25:
                axis = op - 0x23;
                A = pc[1];
                B = pc[2];
                fv = seg[0][axis];
                tv = seg[1][axis];
                left = pc + 7 + be16(pc + 3);
                right = pc + 7 + be16(pc + 5);
                break;
            case 0x26:
            case 0x27:
            case 0x28:
            case 0x29:
            case 0x2a:
            case 0x2b: { /* bounds: the segment clipped to [lo, hi] on the axis */
                int a;
                float lo, hi;
                if (op <= 0x28) {
                    a = op - 0x26;
                    lo = pc[1];
                    hi = pc[2];
                    pc += 3;
                } else {
                    a = op - 0x29;
                    lo = (float)be24(pc + 1) * vm->inv_scale * s.scale - s.off[a];
                    hi = (float)be24(pc + 4) * vm->inv_scale * s.scale - s.off[a];
                    pc += 7;
                }
                float fr = seg[0][a], to = seg[1][a];
                int dir;
                if (to <= fr) {
                    if (fr < lo) return;
                    if (hi < to) return;
                    dir = 1;
                } else {
                    if (to < lo) return;
                    if (hi < fr) return;
                    dir = 0;
                }
                float F[3], T[3];
                memcpy(F, seg[0], 12);
                memcpy(T, seg[1], 12);
                float d = fr - hi;
                if (d * (to - hi) < 0.0f) {
                    float u = d / (d - (to - hi));
                    lerp3(seg[dir ? 0 : 1], F, T, u);
                }
                d = fr - lo;
                if (d * (to - lo) < 0.0f) {
                    float u = d / (d - (to - lo));
                    lerp3(seg[dir ? 1 : 0], F, T, u);
                }
                continue;
            }
            case 0x50: vm->fn(vm->ctx, pc[1] + s.prim, vm->best); return;
            case 0x51: vm->fn(vm->ctx, be16(pc + 1) + s.prim, vm->best); return;
            case 0x52: vm->fn(vm->ctx, be24(pc + 1) + s.prim, vm->best); return;
            case 0x53: vm->fn(vm->ctx, be32(pc + 1) + s.prim, vm->best); return;
            case 0x60:
            case 0x61:
            case 0x62:
            case 0x63: pc += 2; continue;
            case 0x64:
            case 0x65:
            case 0x66:
            case 0x67: pc += 3; continue;
            case 0x68:
            case 0x69:
            case 0x6a:
            case 0x6b: pc += 5; continue;
            default:
                if (op >= 0x30 && op < 0x50) {
                    vm->fn(vm->ctx, (uint32_t)(op - 0x30) + s.prim, vm->best);
                    return;
                }
                return;
        }
        /* a split: the regions the segment reaches, nearer first */
        if (!(B <= tv || B <= fv)) {
            pc = left;
            continue;
        }
        pc = right;
        if (!(fv <= A || tv <= A)) continue;
        float dfA = fv - A, dtA = tv - A, dfB = fv - B, dtB = tv - B;
        float sub[2][3];
        memcpy(sub, seg, sizeof(sub));
        if (dtA <= dfA) { /* towards lower values: the right region first */
            if (dtB * dfB < 0.0f) {
                float u = dfB / (dfB - dtB);
                lerp3(sub[1], sub[0], sub[1], u);
            }
            run_ray_machine(vm, &s, right, sub);
            if (dtA * dfA < 0.0f) {
                float u = dfA / (dfA - dtA);
                lerp3(seg[0], seg[0], seg[1], u);
            }
            if (*vm->best < 1.0f) {
                to_hit(vm, &s, seg[1]);
                if (axis < 3 && A < seg[1][axis]) return;
            }
            pc = left;
        } else { /* towards higher values: the left region first */
            if (dtA * dfA < 0.0f) {
                float u = dfA / (dfA - dtA);
                lerp3(sub[1], sub[0], sub[1], u);
            }
            run_ray_machine(vm, &s, left, sub);
            if (dtB * dfB < 0.0f) {
                float u = dfB / (dfB - dtB);
                lerp3(seg[0], seg[0], seg[1], u);
            }
            if (*vm->best < 1.0f) {
                to_hit(vm, &s, seg[1]);
                if (axis < 3 && seg[1][axis] < B) return;
            }
        }
    }
}

void eagl_mopp_cast_ray(const uint8_t *blk, const float from[3], const float to[3], float *best, EaglMoppRayFn fn,
                        void *ctx) {
    const float *in = info(blk);
    RVm vm;
    vm.in = in;
    vm.inv_scale = 1.0f / in[3];
    vm.best = best;
    vm.fn = fn;
    vm.ctx = ctx;
    memcpy(vm.from, from, 12);
    memcpy(vm.to, to, 12);
    RState s;
    memset(&s, 0, sizeof(s));
    s.scale = in[3] * 1.52587890625e-05f; /* 2^-16 */
    float seg[2][3];
    for (int k = 0; k < 3; k++) {
        seg[0][k] = s.scale * (from[k] - in[k]);
        seg[1][k] = s.scale * (to[k] - in[k]);
    }
    run_ray_machine(&vm, &s, blk + 0x30, seg);
}
