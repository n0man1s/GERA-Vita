/* Lua 5.0 chunks of the .aso graphs. Original GERA code; see eagl_lua.h.
 *
 * Format (lundump.c 5.0): header "\x1bLua", version 0x50, endianness, sizes of int / size_t / Instruction,
 * bit sizes of OP / A / B / C (6 8 9 9), sizeof(lua_Number) (8 = double), a test number (8 bytes); then the
 * main function: source, linedefined, nups, numparams, is_vararg, maxstacksize, lineinfo, locvars, upvalues,
 * constants (nil / number / string) followed by the nested functions, code.
 * Instructions: OP bits 0-5, C 6-14, B 15-23, A 24-31; Bx = bits 6-23, sBx = Bx - 131071; RK(x) = x >= 250
 * (MAXSTACK) ? K[x - 250] : R[x]. Comparisons skip the next instruction (a JMP) when the result differs from A. */
#include "anim/eagl_lua.h"
#include <math.h>
#include <string.h>

int eagl_crt_rand(void);

enum { T_NIL, T_NUM, T_STR, T_BOOL, T_FN, T_NATIVE, T_MATH };
typedef struct Proto Proto;
typedef struct {
    uint8_t t;
    double n;
    const char *s;
    const Proto *p;
} V;

#define MAXK 64
#define MAXP 8
struct Proto {
    int nups, npar, maxst;
    V k[MAXK];
    int nk;
    const Proto *p[MAXP];
    int np;
    const uint8_t *code;
    int ncode;
};

typedef struct {
    const uint8_t *b;
    uint32_t o, size;
    int err;
    Proto pool[16];
    int npool;
} Loader;

static uint32_t load_u32(Loader *l) {
    if (l->o + 4 > l->size) {
        l->err = 1;
        return 0;
    }
    uint32_t v;
    memcpy(&v, l->b + l->o, 4);
    l->o += 4;
    return v;
}
static uint8_t load_u8(Loader *l) {
    if (l->o + 1 > l->size) {
        l->err = 1;
        return 0;
    }
    return l->b[l->o++];
}
static const char *ldstr(Loader *l) {
    uint32_t n = load_u32(l);
    if (!n) return NULL;
    if (l->o + n > l->size || l->b[l->o + n - 1]) {
        l->err = 1;
        return NULL;
    }
    const char *s = (const char *)l->b + l->o;
    l->o += n;
    return s;
}
static const Proto *ldfunc(Loader *l, int depth) {
    if (depth > 4 || l->npool >= 16) {
        l->err = 1;
        return NULL;
    }
    Proto *f = &l->pool[l->npool++];
    /* only the counts and scalars are reset: k[] / p[] are read below nk / np only (RK, LOADK, KST,
     * CLOSURE), and every constant is cleared as it is read. Zeroing the whole Proto (1.6 KB) every call cost the
     * graph's expressions most of their time on the Vita */
    f->nups = f->npar = f->maxst = 0;
    f->nk = f->np = 0;
    f->code = NULL;
    f->ncode = 0;
    ldstr(l);
    load_u32(l);
    f->nups = load_u8(l);
    f->npar = load_u8(l);
    load_u8(l);
    f->maxst = load_u8(l);
    /* line info */
    uint32_t n = load_u32(l);
    l->o += 4 * n;
    n = load_u32(l); /* locals */
    for (uint32_t i = 0; i < n && !l->err; i++) {
        ldstr(l);
        load_u32(l);
        load_u32(l);
    }
    n = load_u32(l); /* upvalue names */
    for (uint32_t i = 0; i < n && !l->err; i++) ldstr(l);
    n = load_u32(l);
    if (n > MAXK) {
        l->err = 1;
        return NULL;
    }
    for (uint32_t i = 0; i < n && !l->err; i++) {
        uint8_t t = load_u8(l);
        V *k = &f->k[f->nk++];
        *k = (V){ T_NIL, 0, NULL, NULL }; /* (as the old whole-Proto memset left it) */
        if (t == 3) {
            k->t = T_NUM;
            if (l->o + 8 > l->size) {
                l->err = 1;
                break;
            }
            memcpy(&k->n, l->b + l->o, 8);
            l->o += 8;
        } else if (t == 4) {
            k->t = T_STR;
            k->s = ldstr(l);
        } else if (t == 0)
            k->t = T_NIL;
        else
            l->err = 1;
    }
    n = load_u32(l);
    if (n > MAXP) {
        l->err = 1;
        return NULL;
    }
    for (uint32_t i = 0; i < n && !l->err; i++) f->p[f->np++] = ldfunc(l, depth + 1);
    n = load_u32(l);
    if (l->o + 4 * n > l->size) {
        l->err = 1;
        return NULL;
    }
    f->code = l->b + l->o;
    f->ncode = (int)n;
    l->o += 4 * n;
    return l->err ? NULL : f;
}
static const Proto *load(Loader *l, const uint8_t *b, uint32_t size) {
    static const uint8_t hdr[] = { 0x1b, 'L', 'u', 'a', 0x50, 1, 4, 4, 4, 6, 8, 9, 9, 8 };
    /* not a memset of the whole Loader (25.6 KB with its pool): the pool is reached only through npool */
    l->b = NULL;
    l->o = 0;
    l->size = 0;
    l->err = 0;
    l->npool = 0;
    if (size < 22 || memcmp(b, hdr, sizeof(hdr))) return NULL;
    l->b = b;
    l->size = size;
    l->o = 22;
    return ldfunc(l, 0);
}

/* ------------------------------------------------------------------ execution */
typedef struct {
    const char *name;
    V v;
} Global;
typedef struct {
    const EaglLuaHost *h;
    Global g[32];
    int ng;
    int err;
} State;

static Global *gfind(State *S, const char *name) {
    for (int i = 0; i < S->ng; i++)
        if (!strcmp(S->g[i].name, name)) return &S->g[i];
    return NULL;
}
static V getglobal(State *S, const char *name) {
    V v = { T_NIL, 0, NULL, NULL };
    Global *g = gfind(S, name);
    if (g) return g->v;
    if (!strcmp(name, "math")) {
        v.t = T_MATH;
        return v;
    }
    double d;
    if (S->h->has_fn && S->h->has_fn(S->h->u, name)) {
        v.t = T_NATIVE;
        v.s = name;
        return v;
    }
    if (S->h->var && S->h->var(S->h->u, name, &d)) {
        v.t = T_NUM;
        v.n = d;
    }
    return v;
}
static void setglobal(State *S, const char *name, V v) {
    Global *g = gfind(S, name);
    if (!g) {
        if (S->ng >= 32) {
            S->err = 1;
            return;
        }
        g = &S->g[S->ng++];
        g->name = name;
    }
    g->v = v;
}
static int eq(V a, V b) {
    if (a.t != b.t) return 0;
    switch (a.t) {
        case T_NIL: return 1;
        case T_NUM: return a.n == b.n;
        case T_STR:
        case T_NATIVE: return !strcmp(a.s, b.s);
        case T_BOOL: return a.n == b.n;
        case T_FN: return a.p == b.p;
        default: return 1;
    }
}
static int isfalse(V v) {
    return v.t == T_NIL || (v.t == T_BOOL && v.n == 0);
}

/* lmathlib.c 5.0 */
static int math_call(const char *f, const double *a, int n, double *r) {
    if (!strcmp(f, "floor") && n >= 1) {
        r[0] = floor(a[0]);
        return 1;
    }
    if (!strcmp(f, "ceil") && n >= 1) {
        r[0] = ceil(a[0]);
        return 1;
    }
    if (!strcmp(f, "abs") && n >= 1) {
        r[0] = fabs(a[0]);
        return 1;
    }
    if (!strcmp(f, "mod") && n >= 2) {
        r[0] = fmod(a[0], a[1]);
        return 1;
    }
    if (!strcmp(f, "min") && n >= 1) {
        r[0] = a[0];
        for (int i = 1; i < n; i++)
            if (a[i] < r[0]) r[0] = a[i];
        return 1;
    }
    if (!strcmp(f, "max") && n >= 1) {
        r[0] = a[0];
        for (int i = 1; i < n; i++)
            if (a[i] > r[0]) r[0] = a[i];
        return 1;
    }
    if (!strcmp(f, "random")) { /* rand() of the C runtime, RAND_MAX 0x7fff */
        double x = (double)(eagl_crt_rand() % 0x7fff) / (double)0x7fff;
        if (n == 0)
            r[0] = x;
        else if (n == 1)
            r[0] = floor(x * a[0]) + 1;
        else
            r[0] = floor(x * (a[1] - a[0] + 1)) + a[0];
        return 1;
    }
    return -1;
}

#define NREG 64
static int exec(State *S, const Proto *f, V *args, int nargs, V *ret, int maxret, int depth) {
    V R[NREG];
    if (depth > 8 || f->maxst > NREG) return -1;
    for (int i = 0; i < NREG; i++) R[i].t = T_NIL;
    for (int i = 0; i < f->npar && i < nargs; i++) R[i] = args[i];
    int top = f->npar;
    for (int pc = 0; pc < f->ncode; pc++) {
        uint32_t ins;
        memcpy(&ins, f->code + 4 * pc, 4);
        int op = ins & 63, A = ins >> 24, B = (ins >> 15) & 511, C = (ins >> 6) & 511, Bx = (ins >> 6) & 0x3ffff;
        int sBx = Bx - 131071;
#define RK(x)  ((x) >= 250 ? ((x) - 250 < f->nk ? f->k[(x) - 250] : (V){ T_NIL, 0, NULL, NULL }) : R[x])
#define KST(x) ((x) < f->nk && f->k[x].t == T_STR ? f->k[x].s : NULL)
        switch (op) {
            /* MOVE */
            case 0: R[A] = R[B]; break;
            /* LOADK */
            case 1:
                if (Bx >= f->nk) return -2;
                R[A] = f->k[Bx];
                break;
            /* LOADBOOL */
            case 2:
                R[A].t = T_BOOL;
                R[A].n = B != 0;
                if (C) pc++;
                break;
            /* LOADNIL */
            case 3:
                for (int r = A; r <= B && r < NREG; r++) R[r].t = T_NIL;
                break;
            case 5: {
                const char *n = KST(Bx);
                if (!n) return -2;
                R[A] = getglobal(S, n);
                break;
            } /* GETGLOBAL */
            case 7: {
                const char *n = KST(Bx);
                if (!n) return -2;
                setglobal(S, n, R[A]);
                break;
            } /* SETGLOBAL */
            case 6: { /* GETTABLE: math.<fn> */
                V t = R[B], k = RK(C);
                if (t.t != T_MATH || k.t != T_STR) return -3;
                /* p = 1: a math function */
                R[A].t = T_NATIVE;
                R[A].s = k.s;
                R[A].p = (const Proto *)(uintptr_t)1;
                break;
            }
            /* JMP */
            case 20: pc += sBx; break;
            /* EQ */
            case 21:
                if (eq(RK(B), RK(C)) != A) pc++;
                break;
            case 22:
            case 23: { /* LT, LE (numbers) */
                V b = RK(B), c = RK(C);
                if (b.t != T_NUM || c.t != T_NUM) return -4;
                int r = op == 22 ? b.n < c.n : b.n <= c.n;
                if (r != A) pc++;
                break;
            }
            /* TEST */
            case 24:
                if (isfalse(R[B]) == C)
                    pc++;
                else
                    R[A] = R[B];
                break;
            case 25:
            case 26: { /* CALL, TAILCALL */
                int na = B ? B - 1 : top - A - 1;
                V fn = R[A], res[4];
                int nr;
                if (fn.t == T_FN)
                    nr = exec(S, fn.p, &R[A + 1], na, res, 4, depth + 1);
                else if (fn.t == T_NATIVE) {
                    double a[8], r[4];
                    const char *sa[8];
                    int n = na < 8 ? na : 8;
                    for (int i = 0; i < n; i++) {
                        a[i] = R[A + 1 + i].t == T_NUM ? R[A + 1 + i].n : 0;
                        sa[i] = R[A + 1 + i].t == T_STR ? R[A + 1 + i].s : NULL;
                    }
                    nr = fn.p           ? math_call(fn.s, a, n, r)
                         : S->h->call_s ? S->h->call_s(S->h->u, fn.s, a, sa, n, r)
                         : S->h->call   ? S->h->call(S->h->u, fn.s, a, n, r)
                                        : 0;
                    if (nr < 0) return -5;
                    if (nr > 4) nr = 4;
                    for (int i = 0; i < nr; i++) {
                        res[i].t = T_NUM;
                        res[i].n = r[i];
                    }
                } else
                    return -6;
                if (nr < 0) return nr;
                if (op == 26) { /* return the call's results */
                    int n = nr < maxret ? nr : maxret;
                    for (int i = 0; i < n; i++) ret[i] = res[i];
                    return nr;
                }
                int want = C ? C - 1 : nr;
                for (int i = 0; i < want && A + i < NREG; i++) R[A + i] = i < nr ? res[i] : (V){ T_NIL, 0, NULL, NULL };
                top = A + want;
                break;
            }
            case 27: { /* RETURN */
                int n = B ? B - 1 : top - A;
                int m = n < maxret ? n : maxret;
                for (int i = 0; i < m; i++) ret[i] = R[A + i];
                return n;
            }
            case 34: /* CLOSURE (no upvalues) */
                if (Bx >= f->np || f->p[Bx]->nups) return -7;
                R[A].t = T_FN;
                R[A].p = f->p[Bx];
                break;
            default: return -8; /* not used by the game */
        }
        if (S->err) return -9;
#undef RK
#undef KST
    }
    return 0;
}

int eagl_lua_run(const uint8_t *chunk, uint32_t size, const EaglLuaHost *h) {
    static Loader l;
    const Proto *f = load(&l, chunk, size);
    if (!f) return -1;
    /* (g[] is read below ng only) */
    State S;
    S.h = h;
    S.ng = 0;
    S.err = 0;
    V r[1];
    int n = exec(&S, f, NULL, 0, r, 1, 0);
    return n < 0 ? n : 0;
}

int eagl_lua_expr(const uint8_t *chunk, uint32_t size, const EaglLuaHost *h, double *v) {
    static Loader l;
    const Proto *f = load(&l, chunk, size);
    if (!f) return -1;
    /* (g[] is read below ng only) */
    State S;
    S.h = h;
    S.ng = 0;
    S.err = 0;
    V r[1];
    int n = exec(&S, f, NULL, 0, r, 1, 0);
    if (n < 0) return n;
    Global *g = gfind(&S, "luaBeastExpr");
    if (!g || g->v.t != T_FN) return -10;
    n = exec(&S, g->v.p, NULL, 0, r, 1, 1);
    if (n < 0) return n;
    if (n < 1 || r[0].t != T_NUM) return -11;
    *v = r[0].n;
    return 0;
}
