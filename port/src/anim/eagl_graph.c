/* .aso animation graphs. Original GERA code; see eagl_graph.h.
 *
 * Instantiation (operator class instantiate, vtable slot +0xc): Sequence instantiates every operand
 * in order; Random draws its operand; Script runs the operator's Lua chunk (+4 offset, +8 size)
 * and instantiates the operand `SetStateChoice` chose (0 when out of range); LinearBlend and
 * MatrixBlend instantiate all their operands. Runtime nodes (Update(dt, pose); +8 IsPlaying):
 * Playback, LinearBlend / LinearBlendEx,
 * MatrixBlend, TransitionOperation (instantiate -> node, update). */
#include "anim/eagl_graph.h"
#include "core/eagl_reset.h"
#include "anim/eagl_mscale.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/bytes.h"
#include "core/vecmath.h"

enum {
    C_NONE,
    C_Anim,
    C_Compound,
    C_Sequence,
    C_Simple,
    C_Message,
    C_Random,
    C_Weighted,
    C_Selection,
    C_Script,
    C_ScriptEx,
    C_LBlend,
    C_LBlendEx,
    C_MBlend,
    C_MOperand,
    C_Turn,
    C_Transition,
    C_MScale,
    C_ATrans,
    NC
};
static const char *const CNAME[NC] = { "",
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
                                       "TurnOperand",
                                       "TransitionOperation",
                                       "MotionScaleOperator",
                                       "AuthoredTransitionOperator" };
static uint32_t g_tag[NC];
static int char_class(const uint8_t *b, uint32_t size, uint32_t a) {
    if (!g_tag[1])
        for (int i = 1; i < NC; i++) {
            char n[64];
            snprintf(n, sizeof(n), "EALA::Character::%s", CNAME[i]);
            g_tag[i] = eagl_oaat(n);
        }
    if (a + 4 > size) return C_NONE;
    uint32_t t = rd32(b + a);
    for (int i = 1; i < NC; i++)
        if (g_tag[i] == t) return i;
    return C_NONE;
}

enum { N_ANIM, N_MSG, N_SEQ, N_LB, N_MB, N_NONE, N_TRANS, N_MS, N_STATIC, N_XFADE };
#define MAXKID 32 /* (the engine keeps a vector; DemoDeaths has 13 operands) */
struct EaglGNode {
    int type;
    EaglGNode *kid[MAXKID];
    int nkid;
    /* N_ANIM */
    EaglPlayback pb;
    int ok;
    uint32_t anim;
    /* N_MSG (hold: the engine's node, see EaglGraphEnv.msg_hold; sent: its +0x38) */
    char msg[48];
    int hold, sent;
    /* N_SEQ */
    int cur;
    /* blends: the expressions (chunks in the .aso), selections, a scratch pose */
    const uint8_t *xe, *ye;
    uint32_t xn, yn;
    /* LinearBlend / LinearBlendEx parameter: start, target and duration expressions; the value
     * moves from start to target while the remaining time runs out (plain LinearBlend: target only) */
    const uint8_t *se, *de;
    uint32_t sn, dn;
    float r_start, r_target, r_rem, r_inv;
    float lo[MAXKID], hi[MAXKID]; /* LinearBlend operand ranges */
    float px[MAXKID], py[MAXKID]; /* MatrixBlend operand points */
    /* MatrixBlend triangles (3 x int32 each) */
    const uint8_t *tri;
    int ntri;
    int sel[3];
    float w[3], v, vx, vy;
    EaglJointPose *tmp;
    /* N_TRANS: the file, the entry index (+4) and the cross-fade (+8, in 1/30 s) of a TransitionOperation */
    const uint8_t *tb;
    uint32_t tsize, tidx, tfade;
    int started;
    /* N_MS: MotionScaleOperator (the parameter in the LinearBlendEx fields above; kid[0] the scaled operand) */
    EaglMScale *ms;
    /* every node (the runtime node base): the pose state +0x34 (99 none), the parent it reports to (+0x30
     * after), the listener it was made with (its +0x30 while the graph is being made), a reference count */
    int state, ref;
    EaglGNode *parent, *lis;
    /* N_STATIC: kid[0] until the pose is captured into tmp. N_XFADE: kid[0]
     * the old side (a StaticPose), kid[1] the authored kind's frozen first pose of the new side, kid[2] the new side;
     * +0x44 remaining, +0x48 the duration, +0x4c the side being updated (1 old, 2 first, 3 new) */
    int captured, authored, mode, done;
    int rlis; /* +0x10: the listener a Play gave this root (0 none) */
    float rem, dur;
    EaglJointPose *tmp2, *tmp3;
};

/* ------------------------------------------------------------------ instantiate */
typedef struct {
    const uint8_t *b;
    uint32_t size;
    const EaglGraphEnv *env;
    int approx;
    EaglGNode *lis;
} Inst;
static int g_choice; /* SetStateChoice */

static EaglGNode *node_new(int type) {
    EaglGNode *n = calloc(1, sizeof(EaglGNode));
    if (n) {
        n->type = type;
        n->sel[0] = n->sel[1] = n->sel[2] = -1;
        n->state = 99;
        n->ref = 1;
    }
    return n;
}
/* a pose state reported upwards: each node on the way takes it; a cross-fade passes only its new
 * side's (mode 3), a StaticPose none; past the root it is the track's. While a graph is being
 * made the nodes report to the listener they were made with. */
static void state_up(EaglGNode *n, int v, const EaglGraphEnv *env, int making) {
    n->state = v;
    for (EaglGNode *c = n, *p;; c = p) {
        p = making ? c->lis : c->parent;
        if (!p) {
            if (env && env->state) *env->state = v;
            return;
        }
        if (p->type == N_STATIC) return;
        if (p->type == N_XFADE && p->mode != 3) return;
        p->state = v;
    }
}
static void set_parent(EaglGNode *n) {
    for (int i = 0; i < n->nkid; i++)
        if (n->kid[i]) n->kid[i]->parent = n;
}
static EaglGNode *inst(Inst *I, uint32_t a, int depth);
static void lb_ramp_init(EaglGNode *n, const EaglGraphEnv *env);
static float lb_ramp(EaglGNode *n, const EaglGraphEnv *env, float dt);
static double expr(const EaglGraphEnv *env, const uint8_t *c, uint32_t n);

static int script_host_call(void *u, const char *name, const double *args, int nargs, double *ret) {
    const EaglLuaHost *h = u;
    if (!strcmp(name, "SetStateChoice")) { /* the number truncated */
        if (nargs >= 1) g_choice = (int)args[0];
        return 0;
    }
    return h->call ? h->call(h->u, name, args, nargs, ret) : 0;
}
static int script_host_call_s(void *u, const char *name, const double *args, const char *const *sargs, int nargs,
                              double *ret) {
    const EaglLuaHost *h = u;
    if (!strcmp(name, "SetStateChoice") || !h->call_s) return script_host_call(u, name, args, nargs, ret);
    return h->call_s(h->u, name, args, sargs, nargs, ret);
}
static int script_host_has(void *u, const char *name) {
    const EaglLuaHost *h = u;
    return !strcmp(name, "SetStateChoice") || (h->has_fn && h->has_fn(h->u, name));
}
static int script_host_var(void *u, const char *name, double *v) {
    const EaglLuaHost *h = u;
    return h->var ? h->var(h->u, name, v) : 0;
}
/* the choice of a ScriptOperator's chunk (the operator's +4 offset, +8 size) */
static int run_choice(Inst *I, uint32_t op) {
    if (op + 12 > I->size) return 0;
    uint32_t c = rd32(I->b + op + 4), n = rd32(I->b + op + 8);
    if (c + n > I->size) return 0;
    EaglLuaHost h = { (void *)&I->env->lua, script_host_var, script_host_has, script_host_call, script_host_call_s };
    g_choice = 0;
    if (eagl_lua_run(I->b + c, n, &h) < 0) {
        I->approx = 1;
        return 0;
    }
    return g_choice;
}

static EaglGNode *inst(Inst *I, uint32_t a, int depth) {
    const uint8_t *b = I->b;
    uint32_t size = I->size;
    if (depth > 16) return NULL;
    int c = char_class(b, size, a);
    if (c == C_Simple || c == C_Weighted || c == C_MOperand || c == C_Turn)
        return a + 8 <= size ? inst(I, rd32(b + a + 4), depth + 1) : NULL;
    if (c == C_Anim) {
        if (a + 0x14 > size) return NULL;
        EaglGNode *n = node_new(N_ANIM);
        int32_t lmin, lmax;
        memcpy(&lmin, b + a + 4, 4);
        memcpy(&lmax, b + a + 8, 4);
        float start = read_float(b + a + 0xc);
        n->anim = rd32(b + a + 0x10);
        /* loop count drawn by the Playback constructor */
        int loops = lmin + (lmax > lmin ? eagl_crt_rand() % (lmax - lmin + 1) : 0);
        uint32_t ad = eagl_bank_find(I->env->bank, n->anim);
        n->ok = ad && !eagl_play_start(&n->pb, I->env->bank, ad, I->env->skel, start, loops);
        n->lis = I->lis;
        if (n->ok && a + 0x2e <= size) {
            int ne = b[a + 0x2c] | b[a + 0x2d] << 8;
            if (ne > 0 && a + 0x2e + 12u * (uint32_t)ne <= size) {
                eagl_play_set_events(&n->pb, b + a + 0x2e, ne);
                /* the events at frame 0 of type c811 report their pose state now */
                for (int k = 0; k < ne; k++) {
                    const uint8_t *e = b + a + 0x2e + 12 * k;
                    if ((e[0] | e[1] << 8) == 0 && (e[2] | e[3] << 8) == 0xc811)
                        state_up(n, e[4] | e[5] << 8, I->env, 1);
                }
            }
        }
        return n;
    }
    if (c == C_Transition) {
        /* {+0x38 entry index, +0x3c fade}: the entry is instantiated at the node's first update
         * . With fade 0 it replaces the node in its parent and runs at once; with a fade the
         * animation component plays the entry as a new root cross-faded over fade x (GERA: replaced in place, no
         * cross-fade) */
        if (a + 12 > size) return NULL;
        EaglGNode *n = node_new(N_TRANS);
        n->tb = b;
        n->tsize = size;
        n->tidx = rd32(b + a + 4);
        n->tfade = rd32(b + a + 8);
        n->lis = I->lis;
        return n;
    }
    if (c == C_Message) {
        EaglGNode *n = node_new(N_MSG);
        n->lis = I->lis;
        n->hold = I->env && I->env->msg_hold;
        snprintf(n->msg, sizeof(n->msg), "%.*s", (int)strnlen((const char *)b + a + 4, size - a - 4),
                 (const char *)b + a + 4);
        return n;
    }
    if (c != C_Compound || a + 0xc > size) return NULL;
    uint32_t nk = rd32(b + a + 4), op = rd32(b + a + 8);
    int oc = char_class(b, size, op);
    if (nk > MAXKID) {
        I->approx = 1;
        return NULL;
    }
    if (nk == 0 || a + 0xc + 4 * nk > size) return NULL;
#define OPERAND(i) rd32(b + a + 0xc + 4 * (i))
    if (oc == C_Random) {
        /* the WeightedOperands' weights (+8) summed; a total > 0 picks by rand % total over the
         * running sums, else rand % count */
        uint32_t total = 0, pick = 0;
        for (uint32_t i = 0; i < nk; i++)
            if (char_class(b, size, OPERAND(i)) == C_Weighted && OPERAND(i) + 12 <= size)
                total += rd32(b + OPERAND(i) + 8);
        if (total) {
            uint32_t r = (uint32_t)eagl_crt_rand() % total;
            for (pick = 0; pick < nk; pick++) {
                uint32_t o = OPERAND(pick), w = o + 12 <= size ? rd32(b + o + 8) : 0;
                if (r < w) break;
                r -= w;
            }
            if (pick >= nk) pick = nk - 1;
        } else
            pick = (uint32_t)eagl_crt_rand() % nk;
        return inst(I, OPERAND(pick), depth + 1);
    }
    if (oc == C_Script) {
        uint32_t ch = (uint32_t)run_choice(I, op);
        if (ch >= nk) ch = 0;
        return inst(I, OPERAND(ch), depth + 1);
    }
    if (oc == C_Selection && op + 0x18 <= size) {
        /* the operator's expression (+4 name, +0x10 / +0x14 chunk; e.g. Motion2's StandingTurn
         * "ChooseTurn" over SteerAngle) truncated to an index; out of range -> 0. An empty expression
         * warns and takes operand 0. */
        uint32_t c = rd32(b + op + 0x10), cn = rd32(b + op + 0x14), pick = 0;
        if (c && c + cn <= size) {
            double v = expr(I->env, b + c, cn);
            pick = (uint32_t)(int64_t)v;
            if (pick >= nk) pick = 0;
        }
        return inst(I, OPERAND(pick), depth + 1);
    }
    if (oc == C_Sequence) {
        /* the node is made first and its operands report to it */
        EaglGNode *n = node_new(N_SEQ), *was = I->lis;
        n->lis = was;
        I->lis = n;
        for (uint32_t i = 0; i < nk; i++) {
            n->kid[n->nkid] = inst(I, OPERAND(i), depth + 1);
            if (n->kid[n->nkid]) n->nkid++;
        }
        I->lis = was;
        set_parent(n);
        return n;
    }
    int lbex = oc == C_LBlendEx && op + 0x50 + 8 * nk <= size && rd32(b + op + 0x4c) == nk;
    if (lbex || (oc == C_LBlend && op + 0x20 + 8 * nk <= size && rd32(b + op + 0x1c) == nk)) {
        /* LinearBlend: +4 name, +8 length, +0x10 / +0x14 the expression chunk, +0x1c count, +0x20 {lo, hi} each.
         * LinearBlendEx: three expressions at +4 / +0x1c / +0x34 (start,
         * target, duration; chunks +0x10 / +0x28 / +0x40), +0x4c count, +0x50 {lo, hi} each. */
        EaglGNode *n = node_new(N_LB);
        uint32_t ro = lbex ? 0x50 : 0x20;
        if (lbex) {
            n->se = b + rd32(b + op + 0x10);
            n->sn = rd32(b + op + 0x14);
            n->xe = b + rd32(b + op + 0x28);
            n->xn = rd32(b + op + 0x2c);
            n->de = b + rd32(b + op + 0x40);
            n->dn = rd32(b + op + 0x44);
        } else {
            n->xe = b + rd32(b + op + 0x10);
            n->xn = rd32(b + op + 0x14);
        }
        lb_ramp_init(n, I->env);
        for (uint32_t i = 0; i < nk; i++) {
            n->lo[i] = read_float(b + op + ro + 8 * i);
            n->hi[i] = read_float(b + op + ro + 4 + 8 * i);
            n->kid[i] = inst(I, OPERAND(i), depth + 1);
            if (!n->kid[i]) n->kid[i] = node_new(N_NONE);
        }
        n->nkid = (int)nk;
        n->tmp = calloc(I->env->skel->n, sizeof(EaglJointPose));
        n->lis = I->lis;
        set_parent(n);
        return n;
    }
    if (oc == C_MBlend && op + 0x38 <= size) {
        /* operator: x expression (+4 name, +0x10 / +0x14 chunk), y expression (+0x1c name, +0x28 / +0x2c chunk),
         * +0x34 triangle count, +0x38 triangles; operands MatrixBlendOperand {+4 node, +8 x, +0xc y} */
        EaglGNode *n = node_new(N_MB);
        n->xe = b + rd32(b + op + 0x10);
        n->xn = rd32(b + op + 0x14);
        n->ye = b + rd32(b + op + 0x28);
        n->yn = rd32(b + op + 0x2c);
        n->ntri = (int)rd32(b + op + 0x34);
        n->tri = b + op + 0x38;
        if (op + 0x38 + 12u * (uint32_t)n->ntri > size) n->ntri = 0;
        for (uint32_t i = 0; i < nk; i++) {
            uint32_t o = OPERAND(i);
            if (o + 0x10 <= size) {
                n->px[i] = read_float(b + o + 8);
                n->py[i] = read_float(b + o + 0xc);
            }
            n->kid[i] = inst(I, o, depth + 1);
            if (!n->kid[i]) n->kid[i] = node_new(N_NONE);
        }
        n->nkid = (int)nk;
        n->tmp = calloc(I->env->skel->n, sizeof(EaglJointPose));
        n->lis = I->lis;
        set_parent(n);
        return n;
    }
    if (oc == C_MScale && nk == 2 && op + 0x48 <= size) {
        /* MotionScaleOperator: operand 0 then operand 1 instantiated; the node keeps
         * operand 1 (+0xac) and uses operand 0 only here: the reference pose (evaluates it with dt 0) for the
         * legs' lengths and the reference feet, then drops it. The parameter is LinearBlendEx's (start,
         * target, duration at +4 / +0x1c / +0x34, chunks +0x10 / +0x28 / +0x40). JO_hip_R / JO_hip_L
         * switch the foot planting on (+0xb0; GERA's soldiers have no partial-joint mask, = 0). */
        EaglGNode *ref = inst(I, OPERAND(0), depth + 1);
        EaglGNode *n = node_new(N_MS);
        n->kid[0] = inst(I, OPERAND(1), depth + 1);
        if (!n->kid[0]) n->kid[0] = node_new(N_NONE);
        n->nkid = 1;
        n->se = b + rd32(b + op + 0x10);
        n->sn = rd32(b + op + 0x14);
        n->xe = b + rd32(b + op + 0x28);
        n->xn = rd32(b + op + 0x2c);
        n->de = b + rd32(b + op + 0x40);
        n->dn = rd32(b + op + 0x44);
        lb_ramp_init(n, I->env);
        const EaglSkel *sk = I->env->skel;
        int nj = (int)sk->n;
        n->ms = calloc(1, sizeof(EaglMScale));
        n->tmp = calloc(nj, sizeof(EaglJointPose));
        int32_t *par = calloc(nj ? nj : 1, sizeof(int32_t));
        for (int j = 0; j < nj; j++) par[j] = sk->j[j].parent;
        if (eagl_ms_setup(n->ms, par, nj, eagl_skel_find(sk, "JO_hip_R"), eagl_skel_find(sk, "JO_hip_L"))) {
            EaglJointPose *rp = calloc(nj, sizeof(EaglJointPose));
            eagl_skel_rest(sk, rp);
            eagl_graph_update(ref, I->env, 0.0f, rp);
            eagl_skel_rest(sk, n->tmp);
            eagl_graph_update(n->kid[0], I->env, 0.0f, n->tmp);
            float v = lb_ramp(n, I->env, 0.0f);
            eagl_ms_init(n->ms, rp, n->tmp, v);
            free(rp);
        }
        free(par);
        eagl_graph_free(ref);
        n->lis = I->lis;
        set_parent(n);
        return n;
    }
    /* ScriptExOperator: not in the campaign's data; AuthoredTransitionOperator: run by the component's Play (not
     * instantiated as a graph); operand 0 */
    I->approx = 1;
    return inst(I, OPERAND(0), depth + 1);
#undef OPERAND
}

EaglGNode *eagl_graph_start(const uint8_t *b, uint32_t size, const char *name, const EaglGraphEnv *env, int *approx) {
    if (approx) *approx = 0;
    if (!b || size < 0x28) return NULL;
    uint32_t n = rd32(b + 0x24);
    if (!name || !*name) n = n ? 1 : 0; /* no entry: index 0 */
    for (uint32_t i = 0; i < n && 0x28 + 4 * i + 4 <= size; i++) {
        uint32_t en = rd32(b + 0x28 + 4 * i);
        if (en + 12 > size) continue;
        uint32_t no = rd32(b + en + 8);
        if (name && *name && (no >= size || strncmp((const char *)b + no, name, size - no))) continue;
        Inst I = { b, size, env, 0, NULL };
        EaglGNode *g = inst(&I, rd32(b + en + 4), 0);
        if (approx) *approx = I.approx;
        return g;
    }
    return NULL;
}

int eagl_graph_entry_index(const uint8_t *b, uint32_t size, const char *name) {
    if (!b || size < 0x28) return -1;
    uint32_t n = rd32(b + 0x24);
    if (!name || !*name) return n ? 0 : -1;
    for (uint32_t i = 0; i < n && 0x28 + 4 * i + 4 <= size; i++) {
        uint32_t en = rd32(b + 0x28 + 4 * i);
        if (en + 12 > size) continue;
        uint32_t no = rd32(b + en + 8);
        if (no < size && !strncmp((const char *)b + no, name, size - no)) return (int)i;
    }
    return -1;
}
EaglGNode *eagl_graph_start_index(const uint8_t *b, uint32_t size, int idx, const EaglGraphEnv *env, int *approx) {
    if (approx) *approx = 0;
    if (!b || size < 0x28 || idx < 0 || (uint32_t)idx >= rd32(b + 0x24) || 0x28 + 4 * (uint32_t)idx + 4 > size)
        return NULL;
    uint32_t en = rd32(b + 0x28 + 4 * (uint32_t)idx);
    if (en + 12 > size) return NULL;
    Inst I = { b, size, env, 0, NULL };
    EaglGNode *g = inst(&I, rd32(b + en + 4), 0);
    if (approx) *approx = I.approx;
    return g;
}
int eagl_graph_entry_now(const EaglGNode *n) {
    if (!n) return -1;
    if (n->type == N_STATIC) return -1;
    if (n->type == N_XFADE) return eagl_graph_entry_now(n->kid[2]);
    if (n->type == N_TRANS) {
        if (!n->started) return -1;
        int d = eagl_graph_entry_now(n->nkid ? n->kid[0] : NULL);
        return d >= 0 ? d : (int)n->tidx;
    }
    int r = -1;
    for (int i = 0; i < n->nkid; i++) {
        if (n->type == N_SEQ && i > n->cur) break; /* (the queue's head and what it dropped) */
        int d = eagl_graph_entry_now(n->kid[i]);
        if (d >= 0) r = d;
    }
    return r;
}

/* ------------------------------------------------------------------ run */
static double expr(const EaglGraphEnv *env, const uint8_t *c, uint32_t n) {
    double v = 0;
    GPF_T(t0);
    EaglLuaHost h = { (void *)&env->lua, script_host_var, script_host_has, script_host_call, script_host_call_s };
    if (eagl_lua_expr(c, n, &h, &v)) v = 0;
    GPF_ADD(5, t0);
    GPF_N(6, 1);
    return v;
}

int eagl_graph_playing(const EaglGNode *n) {
    if (!n) return 0;
    switch (n->type) {
        /* a TransitionOperation is always playing (with a fade it stays its Sequence's head until the track's
         * cross-fade drops it; with none the entry replaces it in its parent: here the entry's own state) */
        case N_TRANS: return n->tfade ? 1 : !n->started || eagl_graph_playing(n->nkid ? n->kid[0] : NULL);
        case N_ANIM: return n->ok && !eagl_play_done(&n->pb);
        case N_MSG: return n->hold;                           /* (hold) */
        case N_SEQ: return n->cur < n->nkid;
        case N_LB: { /* any operand */
            if (n->sel[0] < 0) return 1;
            int p = 0;
            for (int i = 0; i < n->nkid; i++) p |= eagl_graph_playing(n->kid[i]);
            return p;
        }
        case N_MB: return n->sel[0] < 0 ? 1 : eagl_graph_playing(n->kid[0]); /* operand 0 */
        case N_MS: return eagl_graph_playing(n->kid[0]);                     /* the operand's */
        case N_STATIC: return 1;
        case N_XFADE: return n->rem > 0.0f || eagl_graph_playing(n->kid[2]);
        default: return 0;
    }
}

/* the expressions are evaluated when the node is made; a duration above 1e-4 ramps */
static void lb_ramp_init(EaglGNode *n, const EaglGraphEnv *env) {
    n->r_start = n->se ? (float)expr(env, n->se, n->sn) : 0.0f;
    n->r_target = (float)expr(env, n->xe, n->xn);
    float d = n->de ? (float)expr(env, n->de, n->dn) : 0.0f;
    if ((double)d > 0.0001) {
        n->r_rem = d;
        n->r_inv = 1.0f / d;
    } else {
        n->r_rem = 0.0f;
        n->r_inv = 1.0f;
    }
}
/* during an update (the component's +0x1a is set, so the expressions are evaluated again) */
static float lb_ramp(EaglGNode *n, const EaglGraphEnv *env, float dt) {
    if (n->r_rem <= 0.0f) {
        if (!env->noeval) n->r_target = (float)expr(env, n->xe, n->xn);
        return n->r_target;
    }
    n->r_rem -= dt;
    float t = n->r_inv * n->r_rem;
    if (n->se && !env->noeval) n->r_start = (float)expr(env, n->se, n->sn);
    if (!env->noeval) n->r_target = (float)expr(env, n->xe, n->xn);
    return (n->r_start - n->r_target) * t + n->r_target;
}
static void lb_update(EaglGNode *n, const EaglGraphEnv *env, float dt, EaglJointPose *pose) {
    float v = lb_ramp(n, env, dt);
    int nj = (int)env->skel->n;
    n->v = v;
    n->sel[0] = n->sel[1] = -1;
    n->w[0] = 1;
    n->w[1] = 0;
    for (int i = 0; i < n->nkid; i++) {
        if (v < n->hi[i] || v == n->hi[i]) {
            if (n->lo[i] <= v || i == 0) {
                n->sel[0] = n->sel[1] = i;
                eagl_graph_update(n->kid[i], env, dt, pose);
            } else {
                n->sel[1] = i;
                n->sel[0] = i - 1;
                float t = (v - n->hi[i - 1]) / (n->lo[i] - n->hi[i - 1]);
                n->w[0] = 1 - t;
                n->w[1] = t;
                /* the lower operand into the pose, the upper into scratch, then per joint
                 * rotation nlerp(t) and translation lerp(t) */
                if (!pose) {
                    eagl_graph_update(n->kid[n->sel[0]], env, dt, NULL);
                    eagl_graph_update(n->kid[n->sel[1]], env, dt, NULL);
                } else {
                    eagl_graph_update(n->kid[n->sel[0]], env, dt, pose);
                    memcpy(n->tmp, pose, nj * sizeof(EaglJointPose));
                    eagl_graph_update(n->kid[n->sel[1]], env, dt, n->tmp);
                    GPF_T(t0);
                    /* (the rotations four joints at a time, then the translations; the same values) */
                    eagl_pose_nlerp(t, pose, n->tmp, pose, nj);
                    for (int j = 0; j < nj; j++)
                        for (int k = 0; k < 3; k++) pose[j].p[k] = (n->tmp[j].p[k] - pose[j].p[k]) * t + pose[j].p[k];
                    GPF_ADD(7, t0);
                    GPF_N(8, nj);
                }
            }
            break;
        }
    }
    if (n->sel[0] == -1 && n->nkid) {
        int last = n->nkid - 1;
        if (n->lo[0] <= v) {
            if (n->hi[last] < v) n->sel[0] = last;
        } else
            n->sel[0] = 0;
        if (n->sel[0] >= 0) eagl_graph_update(n->kid[n->sel[0]], env, dt, pose);
    }
    for (int i = 0; i < n->nkid; i++)
        if (i != n->sel[0] && i != n->sel[1]) eagl_graph_update(n->kid[i], env, dt, NULL);
}

static void mb_update(EaglGNode *n, const EaglGraphEnv *env, float dt, EaglJointPose *pose) {
    if (!pose) return; /* does nothing without a pose */
    float x = (float)expr(env, n->xe, n->xn), y = (float)expr(env, n->ye, n->yn);
    int nj = (int)env->skel->n;
    n->vx = x;
    n->vy = y;
    for (int t = 0; t < n->ntri; t++) {
        int a = (int)rd32(n->tri + 12 * t), b = (int)rd32(n->tri + 12 * t + 4), c = (int)rd32(n->tri + 12 * t + 8);
        if (a < 0 || b < 0 || c < 0 || a >= n->nkid || b >= n->nkid || c >= n->nkid) continue;
        float ax = n->px[a], ay = n->py[a], bx = n->px[b], by = n->py[b], cx = n->px[c], cy = n->py[c];
        float d23 = cx - bx, e22 = x - cx, d24 = cy - by, e19 = y - cy, d14 = ax - cx, d17 = ay - cy;
        float s20 = (by - ay) * (x - ax) - (bx - ax) * (y - ay);
        float s18 = d24 * (x - bx) - d23 * (y - by);
        float s15 = d17 * e22 - d14 * e19;
        if (!((0.0f <= s20 && 0.0f <= s18 && 0.0f <= s15) || (s20 < 0.0f && s18 < 0.0f && s15 < 0.0f))) continue;
        float inv = 1.0f / (d24 * (bx - ax) - d23 * (by - ay));
        float wa = inv * (e19 * d23 - e22 * d24);
        if (wa < 0.0f) wa = 0.0f - wa;
        float wb = inv * (d14 * (y - ay) - d17 * (x - ax));
        if (wb < 0.0f) wb = 0.0f - wb;
        float wc = (1.0f - wa) - wb;
        n->sel[0] = a;
        n->sel[1] = b;
        n->sel[2] = c;
        n->w[0] = wa;
        n->w[1] = wb;
        n->w[2] = wc;
        /* the others advance; a into the pose, b into scratch, rotations nlerp(wb / (wa + wb));
         * c into scratch, rotations nlerp(wc). Translations stay a's. */
        for (int i = 0; i < n->nkid; i++)
            if (i != a && i != b && i != c) eagl_graph_update(n->kid[i], env, dt, NULL);
        eagl_graph_update(n->kid[a], env, dt, pose);
        memcpy(n->tmp, pose, nj * sizeof(EaglJointPose));
        eagl_graph_update(n->kid[b], env, dt, n->tmp);
        float tb = wb / (wa + wb);
        {
            GPF_T(t0);
            eagl_pose_nlerp(tb, pose, n->tmp, pose, nj);
            GPF_ADD(7, t0);
            GPF_N(8, nj);
        }
        memcpy(n->tmp, pose, nj * sizeof(EaglJointPose));
        eagl_graph_update(n->kid[c], env, dt, n->tmp);
        {
            GPF_T(t0);
            eagl_pose_nlerp(wc, pose, n->tmp, pose, nj);
            GPF_ADD(7, t0);
            GPF_N(8, nj);
        }
        return;
    }
    /* outside every triangle: the engine logs "Locking still pose!" and leaves the pose */
}

/* the entry by index (the header's table at +0x28) */
static EaglGNode *entry_root(Inst *I, uint32_t idx) {
    const uint8_t *b = I->b;
    uint32_t size = I->size;
    if (size < 0x28 || idx >= rd32(b + 0x24) || 0x28 + 4 * idx + 4 > size) return NULL;
    uint32_t en = rd32(b + 0x28 + 4 * idx);
    if (en + 12 > size) return NULL;
    return inst(I, rd32(b + en + 4), 0);
}
/* the events of a playback: c811 reports a pose state (value & 0xffff); all go on to the owner
 * (up the parents; a cross-fade swallows its authored first pose's, mode 2) */
typedef struct {
    EaglGNode *n;
    const EaglGraphEnv *env;
} EvWrap;
static void ev_wrap(void *u, int type, uint32_t value) {
    EvWrap *w = u;
    if (type == 0xc811) state_up(w->n, (int)(value & 0xffff), w->env, 0);
    if (w->env->ev) w->env->ev(w->env->evctx, type, value);
}
/* the cross-fade. remaining -= dt (below 0.001: 0); at 0 the old side and the frozen first pose are
 * dropped and the new side runs with dt into the pose (the node then stands for it: in its parent); else
 * the weight is the remaining fraction averaged over the step and the class's blend runs:
 * (plain): the old side (dt 0, parameters not re-evaluated: +0x1a clear) into the pose, the new one with dt
 *   into scratch; per joint rotation nlerp(w, new, old), translation (old - new) w + new.
 * (authored): the same blend between the old side and the new side's frozen first pose; then the new side
 *   with dt, and its progress since that first pose added per joint: rotation (current x first^-1) x blended,
 *   translation + (current - first). */
static void xf_update(EaglGNode *n, const EaglGraphEnv *env, float dt, EaglJointPose *pose) {
    if (n->done) {
        n->mode = 3;
        eagl_graph_update(n->kid[2], env, dt, pose);
        n->mode = 0;
        return;
    }
    float r0 = n->rem;
    n->rem = r0 - dt;
    if (0.001f > n->rem) n->rem = 0.0f;
    if (n->rem == 0.0f) {
        eagl_graph_free(n->kid[0]);
        n->kid[0] = NULL;
        eagl_graph_free(n->kid[1]);
        n->kid[1] = NULL;
        n->done = 1;
        n->mode = 3;
        eagl_graph_update(n->kid[2], env, dt, pose);
        n->mode = 0;
        return;
    }
    float id = 1.0f / n->dur;
    float w = (id * r0 + id * n->rem) * 0.5f;
    int nj = (int)env->skel->n;
    if (!pose) {
        n->mode = 3;
        eagl_graph_update(n->kid[2], env, dt, NULL);
        n->mode = 0;
        return;
    }
    if (!n->tmp) n->tmp = calloc(nj, sizeof(EaglJointPose));
    EaglGraphEnv e0 = *env;
    e0.noeval = 1;
    n->mode = 1;
    eagl_graph_update(n->kid[0], &e0, 0.0f, pose);
    n->mode = 0;
    if (!n->authored) {
        n->mode = 3;
        eagl_skel_rest(env->skel, n->tmp);
        eagl_graph_update(n->kid[2], env, dt, n->tmp);
        n->mode = 0;
        {
            GPF_T(t0);
            eagl_xf_blend(w, n->tmp, pose, nj);
            GPF_ADD(7, t0);
            GPF_N(8, nj);
        }
        return;
    }
    if (!n->tmp2) n->tmp2 = calloc(nj, sizeof(EaglJointPose));
    if (!n->tmp3) n->tmp3 = calloc(nj, sizeof(EaglJointPose));
    EaglGraphEnv e2 = e0;
    e2.ev = NULL;
    n->mode = 2;
    eagl_skel_rest(env->skel, n->tmp2);
    eagl_graph_update(n->kid[1], &e2, 0.0f, n->tmp2);
    n->mode = 0;
    {
        GPF_T(t0);
        eagl_xf_blend(w, n->tmp2, pose, nj);
        GPF_ADD(7, t0);
        GPF_N(8, nj);
    }
    n->mode = 3;
    eagl_skel_rest(env->skel, n->tmp3);
    eagl_graph_update(n->kid[2], env, dt, n->tmp3);
    n->mode = 0;
    {
        GPF_T(t0);
        eagl_xf_add(n->tmp2, n->tmp3, pose, nj);
        GPF_ADD(7, t0);
        GPF_N(8, nj);
    }
}
/* a Sequence's message operand reached: sent (once); returns 1 when it is held (it stays the head) */
/* up the parents from n: the first listener (+0x10) */
static int listener_up(const EaglGNode *n) {
    for (; n; n = n->parent)
        if (n->rlis) return n->rlis;
    return 0;
}
static void send_msg(EaglGNode *k, const EaglGraphEnv *env) {
    k->sent = 1;
    if (env->msg_l) {
        int l = listener_up(k);
        if (l) env->msg_l(env->lua.u, k->msg, l);
    } else if (env->msg)
        env->msg(env->lua.u, k->msg);
}
void eagl_graph_set_listener(EaglGNode *n, int listener) {
    if (n) n->rlis = listener;
}
/* the root's own listener as the engine's root has it (on the track's root: its +0x10, then its
 * parents, the track having none): a finished cross-fade has been replaced by its new side (the track's) */
int eagl_graph_root_listener(const EaglGNode *n) {
    while (n && n->type == N_XFADE && n->done) n = n->kid[2];
    return n ? n->rlis : 0;
}
static int seq_msg(EaglGNode *n, const EaglGraphEnv *env) {
    EaglGNode *k = n->kid[n->cur];
    if (!k->sent) send_msg(k, env);
    return k->hold;
}
void eagl_graph_update(EaglGNode *n, const EaglGraphEnv *env, float dt, EaglJointPose *pose) {
    if (!n) return;
    switch (n->type) {
        case N_TRANS:
            if (!n->started) {
                n->started = 1;
                if (n->tfade) {
                    /* fade x (1/30) seconds; the track plays the entry with that blend, and this node writes nothing */
                    float fs = (float)n->tfade;
                    if ((int32_t)n->tfade < 0) fs = fs + 4294967296.0f;
                    fs = fs * 0.03333333507180214f;
                    if (env->play_lis) *env->play_lis = listener_up(n);
                    if (env->play) env->play(env->playctx, n->tb, n->tsize, (int)n->tidx, fs);
                    return;
                }
                /* fade 0: instantiated with this node's parent as the listener, replacing this node in it */
                Inst I = { n->tb, n->tsize, env, 0, n->parent };
                GPF_T(t0);
                n->kid[0] = n->tidx < rd32(n->tb + 0x24) ? entry_root(&I, n->tidx) : NULL;
                GPF_ADD(13, t0);
                n->nkid = n->kid[0] ? 1 : 0;
                if (n->kid[0]) n->kid[0]->parent = n;
            }
            if (n->nkid) eagl_graph_update(n->kid[0], env, dt, pose);
            return;
        case N_ANIM:
            if (!n->ok) return;
            eagl_play_advance(&n->pb, dt);
            {
                GPF_T(t0);
                EvWrap w = { n, env };
                eagl_play_events(&n->pb, ev_wrap, &w);
                GPF_ADD(4, t0);
            }
            if (pose) eagl_play_evaluate(&n->pb, pose);
            return;
        case N_STATIC:
            /* the first update evaluates the wrapped graph once with dt 0 (no partial-joint mask) into the
             * storage and drops it; every update copies the stored pose. The storage is not cleared first (
             * takes it from the "StaticPose Storage" pool as it is), so a graph that writes nothing there - a Sequence
             * standing on a TransitionOperation with a fade, the heli calibration entries - leaves whatever
             * the block held. GERA starts the storage from the pose buffer's contents (the last pose shown) instead,
             * rest without one (a rest start would begin the cross-fade at the rest pose and snap at its end). */
            if (n->nkid && n->kid[0]) {
                if (!n->tmp) n->tmp = calloc(env->skel->n, sizeof(EaglJointPose));
                if (pose)
                    memcpy(n->tmp, pose, env->skel->n * sizeof(EaglJointPose));
                else
                    eagl_skel_rest(env->skel, n->tmp);
                eagl_graph_update(n->kid[0], env, 0.0f, n->tmp);
                eagl_graph_free(n->kid[0]);
                n->kid[0] = NULL;
                n->nkid = 0;
                n->captured = 1;
            }
            if (pose && n->tmp) memcpy(pose, n->tmp, env->skel->n * sizeof(EaglJointPose));
            return;
        case N_XFADE: xf_update(n, env, dt, pose); return;
        case N_MSG:
            /* (hold): the message once (+0x38); then the held operand (+0x40, from its Sequence) with dt 0. An
             * entry that is a message alone holds nothing: fallback is not traced; the pose is
             * left. */
            if (n->hold && !n->sent) send_msg(n, env);
            if (n->hold && pose && n->parent && n->parent->type == N_SEQ) {
                EaglGNode *q = n->parent;
                int i = 0;
                while (i < q->nkid && q->kid[i] != n) i++;
                if (i > 0 && i < q->nkid) eagl_graph_update(q->kid[i - 1], env, 0.0f, pose);
            }
            return;
        case N_SEQ:
            /* the queue's head runs; a finished head is dropped and the next one runs from the next step;
             * messages are sent as they are reached. A held message (EaglGraphEnv.msg_hold) is sent as it is reached
             * and then stays the head for good (always playing): what follows it never runs. */
            if (n->cur < n->nkid && n->kid[n->cur]->type == N_MSG && n->kid[n->cur]->hold) {
                eagl_graph_update(n->kid[n->cur], env, dt, pose);
                return;
            }
            while (n->cur < n->nkid && n->kid[n->cur]->type == N_MSG && !seq_msg(n, env)) n->cur++;
            if (n->cur >= n->nkid || n->kid[n->cur]->type == N_MSG) {
                if (n->cur < n->nkid) eagl_graph_update(n->kid[n->cur], env, dt, pose);
                return;
            }
            eagl_graph_update(n->kid[n->cur], env, dt, pose);
            if (!eagl_graph_playing(n->kid[n->cur])) {
                n->cur++;
                while (n->cur < n->nkid && n->kid[n->cur]->type == N_MSG && !seq_msg(n, env)) n->cur++;
            }
            return;
        case N_LB: lb_update(n, env, dt, pose); return;
        case N_MB: mb_update(n, env, dt, pose); return;
        case N_MS:
            /* with a pose (or dt <= 0) the operand updates; with a pose then scales the root's motion
             * by the parameter and plants the feet. Without a pose and dt > 0 the feet are still tracked (the operand
             * into scratch, without the solve) when the planting is on, else nothing runs at all. */
            if (pose || !(dt > 0.0f)) {
                eagl_graph_update(n->kid[0], env, dt, pose);
                if (pose) {
                    n->v = lb_ramp(n, env, dt);
                    GPF_T(t0);
                    eagl_ms_apply(n->ms, dt, n->v, pose, 1);
                    GPF_ADD(9, t0);
                    GPF_N(10, 1);
                }
            } else if (n->ms->on) {
                eagl_skel_rest(env->skel, n->tmp);
                eagl_graph_update(n->kid[0], env, dt, n->tmp);
                n->v = lb_ramp(n, env, dt);
                GPF_T(t0);
                eagl_ms_apply(n->ms, dt, n->v, n->tmp, 0);
                GPF_ADD(9, t0);
                GPF_N(10, 1);
            }
            return;
        default: return;
    }
}

void eagl_graph_ref(EaglGNode *n) {
    if (n) n->ref++;
}
void eagl_graph_free(EaglGNode *n) {
    if (!n || --n->ref > 0) return;
    for (int i = 0; i < n->nkid; i++) eagl_graph_free(n->kid[i]);
    if (n->type == N_ANIM && n->ok) eagl_play_stop(&n->pb);
    free(n->tmp);
    free(n->tmp2);
    free(n->tmp3);
    free(n->ms);
    free(n);
}
int eagl_graph_state(const EaglGNode *n) {
    return n ? n->state : 99;
}

static void describe_node(const EaglGNode *n, char *o, int size, int *len) {
#define PUT(...)                                                                                                       \
    do {                                                                                                               \
        if (*len < size) *len += snprintf(o + *len, size - *len, __VA_ARGS__);                                         \
    } while (0)
    if (!n) {
        PUT("-");
        return;
    }
    switch (n->type) {
        case N_ANIM: PUT("%08x%s", (unsigned)n->anim, n->ok ? "" : "?"); break;
        case N_MSG: PUT("msg %s", n->msg); break;
        case N_SEQ:
            PUT("seq%d/%d[", n->cur, n->nkid);
            if (n->cur < n->nkid) describe_node(n->kid[n->cur], o, size, len);
            PUT("]");
            break;
        case N_TRANS:
            PUT("tr%u%s[", (unsigned)n->tidx, n->started ? "" : "?");
            if (n->nkid) describe_node(n->kid[0], o, size, len);
            PUT("]");
            break;
        case N_MS:
            PUT("MS(%.3f%s ", n->v, n->ms && n->ms->on ? " feet" : "");
            describe_node(n->kid[0], o, size, len);
            PUT(")");
            break;
        case N_STATIC: PUT("static%s", n->captured ? "" : "?"); break;
        case N_XFADE:
            PUT("xf%s(%.2f/%.2f)[", n->authored ? "A" : "", n->rem, n->dur);
            describe_node(n->kid[2], o, size, len);
            PUT("]");
            break;
        case N_LB:
            PUT("LB(%.3f", n->v);
            if (n->sel[0] >= 0) {
                PUT(": ");
                describe_node(n->kid[n->sel[0]], o, size, len);
            }
            if (n->sel[1] >= 0 && n->sel[1] != n->sel[0]) {
                PUT(" %.2f ", n->w[1]);
                describe_node(n->kid[n->sel[1]], o, size, len);
            }
            PUT(")");
            break;
        case N_MB:
            PUT("MB(%.3f,%.3f", n->vx, n->vy);
            for (int k = 0; k < 3; k++)
                if (n->sel[k] >= 0 && n->w[k] > 0.0005f) {
                    PUT(" %d:%.2f ", n->sel[k], n->w[k]);
                    describe_node(n->kid[n->sel[k]], o, size, len);
                }
            PUT(")");
            break;
        default: PUT("none");
    }
#undef PUT
}
void eagl_graph_describe(const EaglGNode *n, char *out, int size) {
    int len = 0;
    out[0] = 0;
    describe_node(n, out, size, &len);
}

/* ------------------------------------------------------------------ the track's nodes */
/* a StaticPose around n, unless n is one */
static EaglGNode *static_of(EaglGNode *n) {
    if (!n || n->type == N_STATIC) return n;
    EaglGNode *s = node_new(N_STATIC);
    s->kid[0] = n;
    s->nkid = 1;
    n->parent = s;
    return s;
}
EaglGNode *eagl_graph_xfade(EaglGNode *old, EaglGNode *nw, float blend) {
    EaglGNode *x = node_new(N_XFADE);
    x->authored = blend < 0.0f;
    x->dur = x->rem = fabsf(blend);
    x->kid[0] = static_of(old);
    if (x->authored && nw) {
        eagl_graph_ref(nw);
        x->kid[1] = static_of(nw);
    } /* the new side's first pose */
    x->kid[2] = nw;
    x->nkid = 3;
    for (int i = 0; i < 3; i++)
        if (x->kid[i]) x->kid[i]->parent = x;
    if (x->kid[1] && x->kid[1]->kid[0]) x->kid[1]->kid[0]->parent = x; /* (the shared new side reports to the fade) */
    return x;
}
EaglGNode *eagl_graph_xfade_unstarted_old(EaglGNode *root) {
    if (!root || root->type != N_XFADE || root->done || !(root->dur <= root->rem)) return NULL;
    return root->kid[0];
}
EaglGNode *eagl_graph_seq_new(void) {
    return node_new(N_SEQ);
}
void eagl_graph_seq_add(EaglGNode *seq, EaglGNode *n) {
    if (!seq || !n || seq->nkid >= MAXKID) {
        eagl_graph_free(n);
        return;
    }
    seq->kid[seq->nkid++] = n;
    n->parent = seq;
}
EaglGNode *eagl_graph_seq2(EaglGNode *a, EaglGNode *b) {
    EaglGNode *s = node_new(N_SEQ);
    eagl_graph_seq_add(s, a);
    eagl_graph_seq_add(s, b);
    return s;
}
/* AuthoredTransitionOperator's instantiate. The operand whose weight (+8) is the target state; one that is a
 * TransitionOperation is resolved to its entry (+0x38, as). With none, once:
 * the first operand j from whose state (its weight) another transition reaches the target: Sequence[operand j, that
 * transition] (the Sequence made first and the listener of both; the transition is made before operand j). */
static int g_authored_guard;
static EaglGNode *authored_root(Inst *I, uint32_t root, int from, int to);
static EaglGNode *authored_find(Inst *I, int from, int to) {
    const uint8_t *b = I->b;
    uint32_t size = I->size, ne = rd32(b + 0x24);
    for (uint32_t i = 0; i < ne && 0x28 + 4 * i + 4 <= size; i++) {
        uint32_t en = rd32(b + 0x28 + 4 * i);
        if (en + 12 > size) continue;
        uint32_t r = rd32(b + en + 4);
        if (char_class(b, size, r) != C_Compound || r + 0xc > size) continue;
        uint32_t op = rd32(b + r + 8);
        if (char_class(b, size, op) != C_ATrans || op + 8 > size) continue;
        if ((int32_t)rd32(b + op + 4) != from) continue; /* +4 == from (to -> +8) */
        return authored_root(I, r, from, to);
    }
    return NULL;
}
static EaglGNode *authored_root(Inst *I, uint32_t r, int from, int to) {
    const uint8_t *b = I->b;
    uint32_t size = I->size;
    uint32_t nk = rd32(b + r + 4);
    (void)from;
    if (nk > MAXKID || r + 0xc + 4 * nk > size) return NULL;
    for (uint32_t k = 0; k < nk; k++) {
        uint32_t o = rd32(b + r + 0xc + 4 * k);
        if (o + 12 > size || (int32_t)rd32(b + o + 8) != to) continue;
        EaglGNode *n = inst(I, rd32(b + o + 4), 1);
        if (n && n->type == N_TRANS) { /* a TransitionOperation: its entry */
            EaglGNode *t = entry_root(I, n->tidx);
            eagl_graph_free(n);
            n = t;
        }
        return n;
    }
    if (g_authored_guard) return NULL;
    g_authored_guard = 1;
    EaglGNode *res = NULL;
    for (uint32_t k = 0; k < nk; k++) {
        uint32_t o = rd32(b + r + 0xc + 4 * k);
        if (o + 12 > size) continue;
        EaglGNode *seq = node_new(N_SEQ), *was = I->lis;
        seq->lis = was;
        I->lis = seq;
        EaglGNode *t2 = authored_find(I, (int32_t)rd32(b + o + 8), to);
        if (t2) {
            EaglGNode *first = inst(I, rd32(b + o + 4), 1);
            I->lis = was;
            eagl_graph_seq_add(seq, first);
            eagl_graph_seq_add(seq, t2);
            res = seq;
            break;
        }
        I->lis = was;
        eagl_graph_free(seq);
    }
    g_authored_guard = 0;
    return res;
}
EaglGNode *eagl_graph_authored(const uint8_t *b, uint32_t size, int from, int to, EaglGNode *listener,
                               const EaglGraphEnv *env, int *approx) {
    if (approx) *approx = 0;
    if (!b || size < 0x28) return NULL;
    Inst I = { b, size, env, 0, listener };
    EaglGNode *g = authored_find(&I, from, to);
    if (approx) *approx = I.approx;
    return g;
}

/* the level's teardown: the animation graphs' hooks (SetStateChoice: the level's Lua side); every static of the level's
 * as at the process start (eagl_reset.h) */
#define EAGL_GRAPH_LEVEL_FREE_INIT(X) X(g_choice) X(g_authored_guard)
#define EAGL_GRAPH_LEVEL_FREE_ZERO(X)
LEVEL_STATE(EAGL_GRAPH_LEVEL_FREE_INIT, EAGL_GRAPH_LEVEL_FREE_ZERO)
void eagl_graph_level_free(void) {
    level_state_reset();
}
