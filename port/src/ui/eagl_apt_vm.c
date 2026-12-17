/* EA Apt's ActionScript interpreter: the opcode handlers of its table, the
 * value conversions, objects, arrays, the built-in classes the campaign's UI movies use,
 * and a mark-sweep collector (the original reference-counts and sweeps cycles, "Apt-GC"). Original GERA
 * code.
 *
 * Instruction encoding (from the handlers): operands of 0x81 0x83 0x87 0x88 0x8b 0x94 0x96 0x99 0x9b 0x9d 0x9f 0xa1
 * 0xa4..0xa7 0xb8 start at the next 4-byte boundary; 0xa2 / 0xae / 0xaf / 0xb0..0xb3 / 0xb5 take a byte, 0xa3 / 0xb6
 * a 16-bit word, 0xb4 / 0xb7 32 bits, all unaligned. Every other opcode has no operand: the table's stub
 * (0x08 0x09 0x14 0x27..0x29 0x31 0x32 0x35..0x37 0x4d 0x65 0x8a 0x8c) leaves the instruction pointer as it is, so
 * those act as one-byte no-ops. EA's fused opcodes: 0x5b / 0x5d CallFunction / CallMethod then Pop, 0x5c / 0x5e
 * CallFunction / CallMethod then SetVariable, 0xb0..0xb3 the same after pushing constant-pool name, 0xaf pushes the
 * pool name then GetMember, 0xae GetVariable of the pool name, 0x72 pushes 0 then SetVariable, 0x70 GetVariable
 * "this", 0x71 the global object, 0x56 / 0x58 the strings "this" / "_global", 0x75 and 0x76 both undefined. */
#include "ui/eagl_apt_int.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "core/bytes.h"

AptVM *g_apt_vm;
#ifdef APT_DEBUG
int apt_debug_calls; /* (host checks: tools/apthost.c's "calls") */
#endif

/* ---------------------------------------------------------------- strings (names compare without case: Flash 6) */
static uint32_t name_hash(const char *s, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) {
        uint8_t c = (uint8_t)s[i];
        if (c >= 'A' && c <= 'Z') c ^= 0x20;
        h = (h ^ c) * 16777619u;
    }
    return h;
}
static int name_eq(const AptStr *a, const AptStr *b) {
    if (a == b) return 1;
    if (a->len != b->len || a->hash != b->hash) return 0;
    for (uint32_t i = 0; i < a->len; i++) {
        uint8_t x = (uint8_t)a->s[i], y = (uint8_t)b->s[i];
        if (x >= 'A' && x <= 'Z') x ^= 0x20;
        if (y >= 'A' && y <= 'Z') y ^= 0x20;
        if (x != y) return 0;
    }
    return 1;
}
static int name_is(const AptStr *a, const char *z) {
    size_t n = strlen(z);
    if (a->len != n) return 0;
    for (size_t i = 0; i < n; i++)
        if (tolower((uint8_t)a->s[i]) != tolower((uint8_t)z[i])) return 0;
    return 1;
}
static AptGc *g_perm; /* the permanent objects, newest first */
static void *gc_alloc(AptVM *vm, size_t sz, int kind) {
    AptGc *g = calloc(1, sz);
    if (!g) return NULL;
    g->kind = (uint8_t)kind;
    if (vm) {
        g->next = vm->heap;
        vm->heap = g;
        vm->bytes += sz;
    } else {
        g->perm = 1;
        g->next = g_perm;
        g_perm = g;
    }
    return g;
}
/* the permanent strings (the movies' constants, the nodes' names) made since a mark, freed with what holds them: the
 * movies and the VM (apt_stop) */
void *apt_perm_mark(void) {
    return g_perm;
}
void apt_perm_release(void *mark) {
    while (g_perm && g_perm != (AptGc *)mark) {
        AptGc *n = g_perm->next;
        free(g_perm);
        g_perm = n;
    }
}
AptStr *apt_str(AptVM *vm, const char *s, size_t n) {
    AptStr *r = gc_alloc(vm, sizeof(AptStr) + n + 1, GK_STR);
    if (!r) return vm ? vm->s_empty : NULL;
    memcpy(r->s, s, n);
    r->s[n] = 0;
    r->len = (uint32_t)n;
    r->hash = name_hash(s, n);
    return r;
}
AptStr *apt_strz(AptVM *vm, const char *s) {
    return apt_str(vm, s ? s : "", s ? strlen(s) : 0);
}
AptStr *apt_str_perm(const char *s) {
    return apt_str(NULL, s ? s : "", s ? strlen(s) : 0);
}

/* ---------------------------------------------------------------- conversions */
static int32_t atol_apt(const char *s) {
    return (int32_t)strtol(s, NULL, 10);
}
static float atof_apt(const char *s) {
    return (float)strtod(s, NULL);
}
int32_t apt_to_int(AptVal v) {
    switch (v.t) {
        case AV_STR: return atol_apt(v.s->s);
        case AV_BOOL: return v.i;
        case AV_FLOAT: return (int32_t)v.f; /* truncation */
        case AV_INT: return v.i;
        default: return 0;
    }
}
float apt_to_float(AptVal v) {
    switch (v.t) {
        case AV_STR: return atof_apt(v.s->s);
        case AV_BOOL: return (float)v.i;
        case AV_FLOAT: return v.f;
        case AV_INT: return (float)v.i;
        default: return 0.0f;
    }
}
int apt_truth(AptVal v) {
    return apt_to_int(v) != 0;
}
AptStr *apt_to_str(AptVM *vm, AptVal v) {
    char b[64];
    switch (v.t) {
        case AV_STR: return v.s;
        case AV_BOOL: return v.i ? vm->s_true : vm->s_false;
        case AV_INT: snprintf(b, sizeof b, "%d", (int)v.i); return apt_strz(vm, b);
        case AV_FLOAT: {
            double ip;
            if (modf((double)v.f, &ip) == 0.0)
                snprintf(b, sizeof b, "%d", (int)v.f);
            else
                snprintf(b, sizeof b, "%f", (double)v.f);
            return apt_strz(vm, b);
        }
        case AV_OBJ:
            if (v.o->cls == OC_CLIP || v.o->cls == OC_TEXT)
                return v.o->node ? apt_node_path(vm, v.o->node) : vm->s_empty;
            if (v.o->cls == OC_ARRAY) { /* Array.toString: the elements joined with "," */
                size_t cap = 64, n = 0;
                char *o = malloc(cap);
                for (int i = 0; o && i < v.o->alen; i++) {
                    AptStr *e = apt_to_str(vm, v.o->arr[i]);
                    while (n + e->len + 2 > cap) {
                        cap *= 2;
                        char *t = realloc(o, cap);
                        if (!t) {
                            free(o);
                            return vm->s_empty;
                        }
                        o = t;
                    }
                    if (i) o[n++] = ',';
                    memcpy(o + n, e->s, e->len);
                    n += e->len;
                }
                AptStr *r = o ? apt_str(vm, o, n) : vm->s_empty;
                free(o);
                return r;
            }
            if (v.o->cls == OC_FUNC || v.o->cls == OC_NATIVE) {
                snprintf(b, sizeof b, "[native function 0x%08x]", 0u);
                return apt_strz(vm, b);
            }
            return apt_strz(vm, "[object Object]");
        default: return vm->s_empty; /* undefined: the empty string */
    }
}

/* ---------------------------------------------------------------- objects */
AptObj *apt_obj_new(AptVM *vm, int cls, AptObj *proto) {
    AptObj *o = gc_alloc(vm, sizeof(AptObj), GK_OBJ);
    if (!o) return NULL;
    o->cls = (uint8_t)cls;
    o->proto = proto;
    return o;
}
AptProp *apt_own(AptObj *o, AptStr *k) {
    if (!o) return NULL;
    for (int i = 0; i < o->nprops; i++)
        if (name_eq(o->props[i].k, k)) return &o->props[i];
    return NULL;
}
void apt_own_set(AptVM *vm, AptObj *o, AptStr *k, AptVal v) {
    (void)vm;
    AptProp *p = apt_own(o, k);
    if (p) {
        p->v = v;
        return;
    }
    if (o->nprops == o->cprops) {
        int c = o->cprops ? o->cprops * 2 : 8;
        AptProp *n = realloc(o->props, (size_t)c * sizeof(AptProp));
        if (!n) return;
        o->props = n;
        o->cprops = c;
    }
    o->props[o->nprops].k = k;
    o->props[o->nprops].v = v;
    o->nprops++;
}
static void own_del(AptObj *o, AptStr *k) {
    for (int i = 0; i < o->nprops; i++)
        if (name_eq(o->props[i].k, k)) {
            memmove(&o->props[i], &o->props[i + 1], (size_t)(o->nprops - i - 1) * sizeof(AptProp));
            o->nprops--;
            return;
        }
}
AptObj *apt_native(AptVM *vm, AptNative fn) {
    AptObj *o = apt_obj_new(vm, OC_NATIVE, vm->func_proto);
    if (o) o->fn = fn;
    return o;
}
static void arr_need(AptObj *a, int n) {
    if (n <= a->acap) return;
    int c = a->acap ? a->acap : 8;
    while (c < n) c *= 2;
    AptVal *v = realloc(a->arr, (size_t)c * sizeof(AptVal));
    if (!v) return;
    for (int i = a->acap; i < c; i++) v[i] = av_undef();
    a->arr = v;
    a->acap = c;
}
void apt_arr_push(AptVM *vm, AptObj *a, AptVal v) {
    (void)vm;
    arr_need(a, a->alen + 1);
    if (a->alen < a->acap) a->arr[a->alen++] = v;
}
static int str_index(const AptStr *k, int *out) { /* an array index name: decimal digits */
    if (!k->len || k->len > 9) return 0;
    int v = 0;
    for (uint32_t i = 0; i < k->len; i++) {
        if (k->s[i] < '0' || k->s[i] > '9') return 0;
        v = v * 10 + (k->s[i] - '0');
    }
    *out = v;
    return 1;
}
static AptVal proto_get(AptVM *vm, AptObj *o, AptStr *k) {
    int guard = 0;
    for (AptObj *p = o; p && guard < 32; p = p->proto, guard++) {
        AptProp *pr = apt_own(p, k);
        if (pr) return pr->v;
    }
    (void)vm;
    return av_undef();
}
AptVal apt_get(AptVM *vm, AptVal ov, AptStr *k) {
    if (ov.t == AV_STR) {
        if (name_eq(k, vm->s_length)) return av_int((int32_t)ov.s->len);
        return proto_get(vm, vm->string_proto, k);
    }
    if (ov.t != AV_OBJ) return av_undef();
    AptObj *o = ov.o;
    if (o->cls == OC_EXTERN) { /* the game's variables: always strings */
        char b[256];
        const char *s = apt_extern_get(k->s, b, sizeof b);
        return av_strv(apt_strz(vm, s ? s : ""));
    }
    if (name_eq(k, vm->s_proto)) return av_obj(o->proto);
    if (o->cls == OC_ARRAY) {
        int i;
        if (name_eq(k, vm->s_length)) return av_int(o->alen);
        if (str_index(k, &i)) return i < o->alen ? o->arr[i] : av_undef();
    }
    if ((o->cls == OC_CLIP || o->cls == OC_TEXT) && o->node) {
        AptVal r;
        if (apt_clip_prop_get(vm, o->node, k, &r)) return r;
        AptProp *pr = apt_own(o, k);
        if (pr) return pr->v;
        if (o->cls == OC_CLIP) {
            AptNode *c = apt_child_by_name(o->node, k);
            if (c) return av_obj(apt_node_obj(vm, c));
        }
        return proto_get(vm, o->proto, k);
    }
    return proto_get(vm, o, k);
}
void apt_set(AptVM *vm, AptVal ov, AptStr *k, AptVal v) {
    if (ov.t != AV_OBJ) return;
    AptObj *o = ov.o;
    if (o->cls == OC_EXTERN) {
        static int once;
        if (!once) {
            once = 1;
            apt_trace("apt: extern member set (ignored)");
        }
        return;
    }
    if (o->cls == OC_ARRAY) {
        int i;
        if (name_eq(k, vm->s_length)) {
            int n = apt_to_int(v);
            if (n < 0) n = 0;
            arr_need(o, n);
            if (n <= o->acap) {
                for (int j = n; j < o->alen; j++) o->arr[j] = av_undef();
                o->alen = n;
            }
            return;
        }
        if (str_index(k, &i)) {
            if (i < 100000) {
                arr_need(o, i + 1);
                if (i < o->acap) {
                    o->arr[i] = v;
                    if (i >= o->alen) o->alen = i + 1;
                }
            }
            return;
        }
    }
    if ((o->cls == OC_CLIP || o->cls == OC_TEXT) && o->node && apt_clip_prop_set(vm, o->node, k, v)) return;
    apt_own_set(vm, o, k, v);
}

/* ---------------------------------------------------------------- the collector */
static void mark_obj(AptObj *o);
static void mark_val(AptVal v) {
    if (v.t == AV_STR)
        v.s->gc.mark = 1;
    else if (v.t == AV_OBJ)
        mark_obj(v.o);
}
static AptObj **g_mstack;
static int g_msp, g_mcap;
static void mark_obj(AptObj *o) {
    if (!o || o->gc.mark) return;
    o->gc.mark = 1;
    if (g_msp == g_mcap) {
        int c = g_mcap ? g_mcap * 2 : 1024;
        AptObj **n = realloc(g_mstack, (size_t)c * sizeof(*n));
        if (!n) return;
        g_mstack = n;
        g_mcap = c;
    }
    g_mstack[g_msp++] = o;
}
static void mark_drain(void) {
    while (g_msp) {
        AptObj *o = g_mstack[--g_msp];
        for (int i = 0; i < o->nprops; i++) {
            o->props[i].k->gc.mark = 1;
            mark_val(o->props[i].v);
        }
        for (int i = 0; i < o->alen; i++) mark_val(o->arr[i]);
        if (o->proto) mark_obj(o->proto);
        if (o->scope) mark_obj(o->scope);
        for (int i = 0; i < o->nparams; i++)
            if (o->params[i]) o->params[i]->gc.mark = 1;
    }
}
void apt_gc_mark_val(AptVal v) {
    mark_val(v);
}
void apt_gc_mark_obj(AptObj *o) {
    mark_obj(o);
}
void apt_gc_mark_str(AptStr *s) {
    if (s) s->gc.mark = 1;
}
static void free_gc(AptGc *g) {
    if (g->kind == GK_OBJ) {
        AptObj *o = (AptObj *)g;
        free(o->props);
        free(o->arr);
        free(o->params);
    }
    free(g);
}
void apt_gc(AptVM *vm, int force) {
    if (!force && vm->bytes - vm->last_gc < 2u * 1024 * 1024) return;
    /* only between runs: every live value is reachable from a root */
    if (vm->depth || vm->sp) return;
    for (AptGc *g = vm->heap; g; g = g->next) g->mark = 0;
    AptObj *roots[] = { vm->global,     vm->object_proto, vm->array_proto, vm->func_proto, vm->clip_proto,
                        vm->text_proto, vm->string_proto, vm->ext,         vm->key_obj,    vm->math_obj };
    for (size_t i = 0; i < sizeof roots / sizeof roots[0]; i++) mark_obj(roots[i]);
    AptStr *rs[] = { vm->s_empty, vm->s_true, vm->s_false, vm->s_length,      vm->s_prototype,
                     vm->s_proto, vm->s_this, vm->s_text,  vm->s_onEnterFrame };
    for (size_t i = 0; i < sizeof rs / sizeof rs[0]; i++)
        if (rs[i]) rs[i]->gc.mark = 1;
    apt_mark_display(vm);
    mark_drain();
    size_t freed = 0;
    for (AptGc **pp = &vm->heap; *pp;) {
        AptGc *g = *pp;
        if (!g->mark) {
            *pp = g->next;
            freed++;
            free_gc(g);
        } else
            pp = &g->next;
    }
    size_t live = 0;
    for (AptGc *g = vm->heap; g; g = g->next) live++;
    /* (a size estimate: only the growth since the last sweep matters) */
    vm->bytes = live * 64;
    vm->last_gc = vm->bytes;
    (void)freed;
}

/* ---------------------------------------------------------------- execution context */
typedef struct Ctx {
    AptMovie *mv;
    const AptVal *pool;
    int npool;
    AptNode *target; /* the timeline for Play / Stop / GotoFrame (SetTarget changes it) */
    AptNode *base;   /* the target before SetTarget */
    AptVal thisv;
    AptObj *act; /* a function's locals */
    /* a function's defining timeline (its clip's object), or the target's at the top */
    AptObj *scope;
    AptObj *with[8];
    const uint8_t *with_end[8];
    int nwith;
    AptVal reg[16];
    AptVal ret;
} Ctx;

static inline void push(AptVM *vm, AptVal v) {
    if (vm->sp < APT_STACK) vm->stack[vm->sp++] = v;
}
static inline AptVal pop(AptVM *vm) {
    return vm->sp > 0 ? vm->stack[--vm->sp] : av_undef();
}

/* the constant pools ConstantPool sets up (keeps {count, the item pointers}); a function keeps the pool in
 * force where it was defined (+0x10 / +0x14), so the arrays live as long as the movie */
typedef struct {
    const AptMovie *mv;
    const uint8_t *at;
    AptVal *v;
    int n;
} PoolCache;
static PoolCache *g_pools;
static int g_npools, g_cpools;
static const AptVal *pool_for(AptMovie *mv, const uint8_t *at, uint32_t n, const uint8_t *idx, int *out_n) {
    for (int i = 0; i < g_npools; i++)
        if (g_pools[i].at == at && g_pools[i].mv == mv) {
            *out_n = g_pools[i].n;
            return g_pools[i].v;
        }
    AptVal *v = calloc(n ? n : 1, sizeof(AptVal));
    if (!v) {
        *out_n = 0;
        return NULL;
    }
    for (uint32_t i = 0; i < n; i++) {
        uint32_t k;
        memcpy(&k, idx + 4 * i, 4);
        v[i] = (int)k < mv->nconsts ? mv->consts[k] : av_undef();
    }
    if (g_npools == g_cpools) {
        int c = g_cpools ? g_cpools * 2 : 64;
        PoolCache *p = realloc(g_pools, (size_t)c * sizeof *p);
        if (!p) {
            free(v);
            *out_n = 0;
            return NULL;
        }
        g_pools = p;
        g_cpools = c;
    }
    g_pools[g_npools++] = (PoolCache){ mv, at, v, (int)n };
    *out_n = (int)n;
    return v;
}
void apt_pools_forget(const AptMovie *mv) {
    for (int i = 0; i < g_npools;)
        if (g_pools[i].mv == mv) {
            free(g_pools[i].v);
            g_pools[i] = g_pools[--g_npools];
        } else
            i++;
}
/* a const item resolved: lookups (type 8) through the pool, registers (type 4) from the context */
#define AVX_REG    0x84
#define AVX_LOOKUP 0x88
static AptVal resolve_value(Ctx *c, AptVal v) {
    if (v.t == AVX_LOOKUP) return v.i >= 0 && v.i < c->npool ? resolve_value(c, c->pool[v.i]) : av_undef();
    if (v.t == AVX_REG) return v.i >= 0 && v.i < 16 ? c->reg[v.i] : av_undef();
    return v;
}
static AptVal pool_at(Ctx *c, int i) {
    return i >= 0 && i < c->npool ? resolve_value(c, c->pool[i]) : av_undef();
}

/* ---------------------------------------------------------------- variables */
static AptObj *clip_obj_of(AptVM *vm, AptNode *n) {
    return n ? apt_node_obj(vm, n) : NULL;
}
static int has_path_chars(const AptStr *s) {
    for (uint32_t i = 0; i < s->len; i++)
        if (s->s[i] == '.' || s->s[i] == '/' || s->s[i] == ':') return 1;
    return 0;
}
static AptVal special_var(AptVM *vm, Ctx *c, AptStr *k, int *found) {
    *found = 1;
    if (name_is(k, "this")) return c->thisv.t == AV_OBJ ? c->thisv : av_obj(clip_obj_of(vm, c->target));
    if (name_is(k, "_root") || name_is(k, "_level0")) return av_obj(clip_obj_of(vm, vm->level0));
    if (name_is(k, "_global")) return av_obj(vm->global);
    if (name_is(k, "_parent"))
        return c->target && c->target->parent ? av_obj(clip_obj_of(vm, c->target->parent)) : av_undef();
    *found = 0;
    return av_undef();
}
static AptVal path_get(AptVM *vm, Ctx *c, const char *path);
static AptVal var_get(AptVM *vm, Ctx *c, AptStr *k) {
    if (k->len && k->s[0] == '$') return av_strv(k); /* a name starting with '$' is itself (a text key) */
    if (has_path_chars(k)) return path_get(vm, c, k->s);
    int f;
    AptVal sv = special_var(vm, c, k, &f);
    if (f) return sv;
    AptProp *p;
    if (c->act && (p = apt_own(c->act, k))) return p->v;
    for (int i = c->nwith - 1; i >= 0; i--) {
        AptVal r = apt_get(vm, av_obj(c->with[i]), k);
        if (r.t != AV_UNDEF) return r;
    }
    AptObj *sc = c->scope ? c->scope : clip_obj_of(vm, c->target);
    if (sc) {
        AptVal r = apt_get(vm, av_obj(sc), k);
        if (r.t != AV_UNDEF) return r;
    }
    return proto_get(vm, vm->global, k);
}
/* "a.b.c", "_parent.player", "/mc/sub:var" (the Flash 4 form: '/' separates clips, ':' the variable) */
static AptVal path_get(AptVM *vm, Ctx *c, const char *path) {
    char buf[256];
    snprintf(buf, sizeof buf, "%s", path);
    size_t pl = strlen(buf);
    if (pl && (buf[pl - 1] == '.' || buf[pl - 1] == ':')) return av_undef(); /* "_parent." + undefined: nothing */
    AptVal cur;
    int first = 1;
    char *p = buf;
    if (*p == '/') {
        cur = av_obj(clip_obj_of(vm, vm->level0));
        first = 0;
        p++;
    }
    while (*p) {
        char *e = p;
        while (*e && *e != '.' && *e != '/' && *e != ':') e++;
        char sep = *e;
        *e = 0;
        if (*p) {
            AptStr *k = apt_strz(vm, p);
            /* "_level0" / "_root" / "_global" anywhere in a path start again from there (a clip's string form is
             * its full target path, so "_parent." + clip names it absolutely) */
            if (name_is(k, "_level0") || name_is(k, "_root")) {
                cur = av_obj(clip_obj_of(vm, vm->level0));
                first = 0;
            } else if (name_is(k, "_global")) {
                cur = av_obj(vm->global);
                first = 0;
            } else if (first) {
                cur = var_get(vm, c, k);
                first = 0;
            } else if (!strcmp(p, ".."))
                cur = (cur.t == AV_OBJ && cur.o->node && cur.o->node->parent)
                          ? av_obj(clip_obj_of(vm, cur.o->node->parent))
                          : av_undef();
            else
                cur = apt_get(vm, cur, k);
        }
        if (!sep) break;
        p = e + 1;
    }
    return first ? av_undef() : cur;
}
static void var_set(AptVM *vm, Ctx *c, AptStr *k, AptVal v) {
    if (has_path_chars(k)) {
        char buf[256];
        snprintf(buf, sizeof buf, "%s", k->s);
        char *last = NULL;
        for (char *q = buf; *q; q++)
            if (*q == '.' || *q == ':' || (*q == '/' && q != buf)) last = q;
        if (!last) return;
        *last = 0;
        AptVal o = buf[0] ? path_get(vm, c, buf) : av_obj(clip_obj_of(vm, vm->level0));
        apt_set(vm, o, apt_strz(vm, last + 1), v);
        return;
    }
    if (c->act && apt_own(c->act, k)) {
        apt_own_set(vm, c->act, k, v);
        return;
    }
    for (int i = c->nwith - 1; i >= 0; i--)
        if (apt_own(c->with[i], k)) {
            apt_own_set(vm, c->with[i], k, v);
            return;
        }
    AptObj *sc = c->scope ? c->scope : clip_obj_of(vm, c->target);
    if (sc) apt_set(vm, av_obj(sc), k, v);
}
AptVal apt_getvar_path(AptVM *vm, AptNode *target, const char *path) {
    Ctx c;
    memset(&c, 0, sizeof c);
    c.target = c.base = target;
    return path_get(vm, &c, path);
}
AptNode *apt_resolve_target(AptVM *vm, AptNode *from, const char *path) {
    if (!path || !*path) return from;
    AptVal v = apt_getvar_path(vm, from, path);
    return v.t == AV_OBJ && v.o->cls == OC_CLIP ? v.o->node : NULL;
}

/* ---------------------------------------------------------------- comparisons (Equals2, Less2) */
static int is_num(AptVal v) {
    return v.t == AV_INT || v.t == AV_FLOAT;
}
static int is_primitive(AptVal v) {
    return v.t == AV_INT || v.t == AV_FLOAT || v.t == AV_BOOL || v.t == AV_STR;
}
static int equals2(AptVal a, AptVal b) {
    if (is_primitive(a) && is_primitive(b)) {
        if (a.t == b.t) {
            if (a.t == AV_INT || a.t == AV_BOOL) return a.i == b.i;
            if (a.t == AV_FLOAT) return a.f == b.f;
            return a.s->len == b.s->len && !memcmp(a.s->s, b.s->s, a.s->len);
        }
        /* mixed primitives: numbers against a number-looking string or float compare as floats within 1e-6
         * integers against integers; booleans through */
        if (a.t == AV_BOOL || b.t == AV_BOOL) return (float)apt_to_int(a) == (float)apt_to_int(b);
        if (a.t == AV_STR && b.t == AV_STR) return 0;
        int fa = a.t == AV_FLOAT || (a.t == AV_STR && strchr(a.s->s, '.')),
            fb = b.t == AV_FLOAT || (b.t == AV_STR && strchr(b.s->s, '.'));
        if (!fa && !fb) return apt_to_int(a) == apt_to_int(b);
        return fabsf(apt_to_float(a) - apt_to_float(b)) < 1e-6f;
    }
    if (a.t == AV_UNDEF && b.t == AV_UNDEF) return 1;
    if (a.t != b.t) return 0;
    return a.o == b.o;
}
static int less2(AptVal a, AptVal b) { /* a < b */
    if (a.t == AV_STR && b.t == AV_STR) return a.s != b.s && strcasecmp(a.s->s, b.s->s) < 0;
    if (a.t == AV_FLOAT || b.t == AV_FLOAT) return apt_to_float(a) < apt_to_float(b);
    return apt_to_int(a) < apt_to_int(b);
}
static AptVal apt_add(AptVM *vm, AptVal a, AptVal b) {
    if (a.t == AV_STR || b.t == AV_STR) {
        AptStr *x = apt_to_str(vm, a), *y = apt_to_str(vm, b);
        size_t n = x->len + y->len;
        char *t = malloc(n + 1);
        if (!t) return av_strv(vm->s_empty);
        memcpy(t, x->s, x->len);
        memcpy(t + x->len, y->s, y->len);
        AptStr *r = apt_str(vm, t, n);
        free(t);
        return av_strv(r);
    }
    if ((a.t == AV_INT || b.t == AV_INT) && a.t != AV_FLOAT && b.t != AV_FLOAT)
        return av_int(apt_to_int(a) + apt_to_int(b));
    return av_float(apt_to_float(a) + apt_to_float(b));
}

/* ---------------------------------------------------------------- calls */
static void exec(AptVM *vm, Ctx *c, const uint8_t *pc, const uint8_t *end);
AptVal apt_call(AptVM *vm, AptVal fn, AptVal thisv, int argc, const AptVal *argv) {
    if (fn.t != AV_OBJ) return av_undef();
    AptObj *f = fn.o;
    if (f->cls == OC_NATIVE) return f->fn ? f->fn(vm, f, thisv, argc, argv) : av_undef();
    if (f->cls != OC_FUNC) return av_undef();
    if (vm->depth > 64) {
        apt_trace("apt: call depth limit");
        return av_undef();
    }
    Ctx c;
    memset(&c, 0, sizeof c);
    c.mv = f->mv;
    c.pool = f->pool;
    c.npool = f->npool;
    c.scope = f->scope;
    c.target = c.base = f->scope && f->scope->node ? f->scope->node : vm->level0;
    c.thisv = thisv.t == AV_OBJ ? thisv : av_obj(f->scope);
    c.act = apt_obj_new(vm, OC_OBJECT, NULL);
    if (!c.act) return av_undef();
    for (int i = 0; i < f->nparams; i++) apt_own_set(vm, c.act, f->params[i], i < argc ? argv[i] : av_undef());
    AptObj *args = apt_obj_new(vm, OC_ARRAY, vm->array_proto);
    if (args) {
        for (int i = 0; i < argc; i++) apt_arr_push(vm, args, argv[i]);
        apt_own_set(vm, c.act, apt_strz(vm, "arguments"), av_obj(args));
    }
    apt_own_set(vm, c.act, vm->s_this, c.thisv);
    int sp0 = vm->sp;
    vm->depth++;
    exec(vm, &c, f->code, f->code + f->codelen);
    vm->depth--;
    vm->sp = sp0;
    return c.ret;
}
static AptObj *construct(AptVM *vm, AptVal ctor, int argc, const AptVal *argv) {
    if (ctor.t != AV_OBJ) return NULL;
    AptVal pr = apt_get(vm, ctor, vm->s_prototype);
    if (ctor.o->cls == OC_NATIVE) { /* Array / Object / String: the native builds the instance */
        AptVal r = ctor.o->fn(vm, ctor.o, av_undef(), -1 - argc, argv);
        return r.t == AV_OBJ ? r.o : NULL;
    }
    AptObj *o = apt_obj_new(vm, OC_OBJECT, pr.t == AV_OBJ ? pr.o : vm->object_proto);
    if (o) apt_call(vm, ctor, av_obj(o), argc, argv);
    return o;
}

/* ---------------------------------------------------------------- the interpreter loop */
static const uint8_t *align4(const uint8_t *p) {
    return (const uint8_t *)(((uintptr_t)p + 3) & ~(uintptr_t)3);
}
static const char *ptr_str(AptMovie *mv, uint32_t off) {
    return off && off < mv->apt_size ? (const char *)mv->apt + off : "";
}

static void call_function_op(AptVM *vm, Ctx *c, AptVal name) { /* CallFunction 0x3d */
    int n = apt_to_int(pop(vm));
    if (n < 0) n = 0;
    if (n > 64) n = 64;
    AptVal a[64];
    for (int i = 0; i < n; i++) a[i] = pop(vm);
    AptStr *k = apt_to_str(vm, name);
    AptVal fn = var_get(vm, c, k);
    if (fn.t != AV_OBJ) {
        char b[160];
        snprintf(b, sizeof b, "apt: call of undefined function '%s'", k->s);
        apt_trace(b);
        push(vm, av_undef());
        return;
    }
#ifdef APT_DEBUG
    if (apt_debug_calls) {
        char b[300];
        snprintf(b, sizeof b, "  call %s(%d args%s%s)", k->s, n, n ? ": " : "", n ? apt_to_str(vm, a[0])->s : "");
        apt_trace(b);
    }
#endif
    push(vm, apt_call(vm, fn, av_undef(), n, a));
}
static void call_method_op(AptVM *vm, Ctx *c, AptVal name) { /* CallMethod 0x52 */
    (void)c;
    AptVal obj = pop(vm);
    int n = apt_to_int(pop(vm));
    if (n < 0) n = 0;
    if (n > 64) n = 64;
    AptVal a[64];
    for (int i = 0; i < n; i++) a[i] = pop(vm);
    AptVal fn;
    if (name.t == AV_UNDEF || (name.t == AV_STR && name.s->len == 0))
        fn = obj;
    else
        fn = apt_get(vm, obj, apt_to_str(vm, name));
    if (fn.t != AV_OBJ) {
        AptStr *k = apt_to_str(vm, name);
        char b[300];
        snprintf(b, sizeof b, "apt: call of undefined method '%s' on %s (%s)", k->s,
                 obj.t == AV_OBJ     ? (obj.o->node             ? apt_node_path(vm, obj.o->node)->s
                                        : obj.o->cls == OC_CLIP ? "a removed clip"
                                                                : "an object")
                 : obj.t == AV_UNDEF ? "undefined"
                                     : apt_to_str(vm, obj)->s,
                 c->target ? apt_node_path(vm, c->target)->s : "-");
        apt_trace(b);
        push(vm, av_undef());
        return;
    }
#ifdef APT_DEBUG
    if (apt_debug_calls) {
        char b[300];
        AptStr *k = apt_to_str(vm, name);
        snprintf(b, sizeof b, "  call %s.%s(%d args%s%s)",
                 obj.t == AV_OBJ && obj.o->node ? apt_node_path(vm, obj.o->node)->s : "obj", k->s, n, n ? ": " : "",
                 n ? apt_to_str(vm, a[0])->s : "");
        apt_trace(b);
    }
#endif
    push(vm, apt_call(vm, fn, obj, n, a));
}
static void set_variable_op(AptVM *vm, Ctx *c) { /* SetVariable 0x1d: pop value, then the name */
    AptVal v = pop(vm), k = pop(vm);
    var_set(vm, c, apt_to_str(vm, k), v);
}
static int get_property_index(AptVM *vm, AptNode *n, int idx, AptVal *out) {
    static const char *P[] = { "_x",           "_y",           "_xscale",       "_yscale",       "_currentframe",
                               "_totalframes", "_alpha",       "_visible",      "_width",        "_height",
                               "_rotation",    "_target",      "_framesloaded", "_name",         "_droptarget",
                               "_url",         "_highquality", "_focusrect",    "_soundbuftime", "_quality",
                               "_xmouse",      "_ymouse" };
    if (idx < 0 || idx >= (int)(sizeof P / sizeof P[0]) || !n) return 0;
    AptStr *k = apt_strz(vm, P[idx]);
    if (out) return apt_clip_prop_get(vm, n, k, out);
    return 1;
}
static AptNode *target_of(AptVM *vm, Ctx *c, AptVal t) {
    if (t.t == AV_OBJ && (t.o->cls == OC_CLIP || t.o->cls == OC_TEXT)) return t.o->node;
    AptStr *s = apt_to_str(vm, t);
    if (!s->len) return c->target;
    return apt_resolve_target(vm, c->target, s->s);
}
static void goto_value(AptVM *vm, AptNode *n, AptVal f, int play) {
    if (!n || n->kind != NK_CLIP) return;
    int fr;
    if (f.t == AV_STR) {
        char *e;
        long v = strtol(f.s->s, &e, 10);
        if (*f.s->s && !*e)
            fr = (int)v - 1;
        else {
            fr = apt_clip_label(n, f.s->s);
            if (fr < 0) return;
        }
    } else
        fr = apt_to_int(f) - 1;
    apt_clip_goto(vm, n, fr, play);
}
static void geturl(AptVM *vm, Ctx *c, const char *url, AptVal target) {
    static const char FS[] = "FSCommand:";
    if (!strncmp(url, FS, sizeof FS - 1)) { /* the rest goes to the game */
        AptStr *a = apt_to_str(vm, target);
        apt_fscommand(vm, url + sizeof FS - 1, a->s);
        return;
    }
    AptNode *n = target_of(vm, c, target); /* loadMovie(url, target) */
    if (!n) {
        char b[200];
        snprintf(b, sizeof b, "apt: loadMovie target not found for %s", url);
        apt_trace(b);
        return;
    }
    apt_load_movie(vm, n, url);
}

#ifdef APT_DISASM
/* host-only (apthost): a static listing of every action block the VM enters, once each (tracing the movies' code) */
int apt_disasm_on;
static const uint8_t *g_dis_done[4096];
static int g_ndis;
static void dis_val(Ctx *c, AptVal v, char *b, size_t n) {
    if (v.t == AVX_LOOKUP) {
        if (v.i >= 0 && v.i < c->npool) {
            dis_val(c, c->pool[v.i], b, n);
            return;
        }
        snprintf(b, n, "pool[%d]?", v.i);
        return;
    }
    if (v.t == AVX_REG) {
        snprintf(b, n, "r%d", v.i);
        return;
    }
    switch (v.t) {
        case AV_STR: snprintf(b, n, "\"%s\"", v.s ? v.s->s : ""); break;
        case AV_INT: snprintf(b, n, "%d", v.i); break;
        case AV_FLOAT: snprintf(b, n, "%gf", v.f); break;
        case AV_BOOL: snprintf(b, n, v.i ? "true" : "false"); break;
        case AV_UNDEF: snprintf(b, n, "undefined"); break;
        default: snprintf(b, n, "<t%d>", v.t);
    }
}
static void disasm(Ctx *c0, const uint8_t *pc, const uint8_t *end) {
    for (int i = 0; i < g_ndis; i++)
        if (g_dis_done[i] == pc) return;
    if (g_ndis < 4096) g_dis_done[g_ndis++] = pc;
    Ctx cc = *c0, *c = &cc;
    AptMovie *mv = c->mv;
    const uint8_t *fend[32];
    int nf = 0;
    fprintf(stderr, "DIS block %p (+0x%x)\n", (const void *)pc, (unsigned)(pc - mv->apt));
    char b[512], t[256];
    while (pc && (!end || pc < end)) {
        while (nf && pc >= fend[nf - 1]) {
            nf--;
            fprintf(stderr, "%*s} // end function\n", 2 * nf + 2, "");
        }
        unsigned off = (unsigned)(pc - mv->apt);
        uint8_t op = *pc++;
        b[0] = 0;
        switch (op) {
            case 0x00:
                fprintf(stderr, "  %06x End\n", off);
                if (!nf) return;
                continue;
            case 0x81:
                pc = align4(pc);
                snprintf(b, sizeof b, "GotoFrame %d", (int32_t)rd32(pc));
                pc += 4;
                break;
            case 0x83:
                pc = align4(pc);
                snprintf(b, sizeof b, "GetURL \"%s\" \"%s\"", ptr_str(mv, rd32(pc)), ptr_str(mv, rd32(pc + 4)));
                pc += 8;
                break;
            case 0x87:
                pc = align4(pc);
                snprintf(b, sizeof b, "StoreRegister r%d", (int32_t)rd32(pc));
                pc += 4;
                break;
            case 0x88:
                pc = align4(pc);
                {
                    uint32_t n = rd32(pc), p = rd32(pc + 4);
                    pc += 8;
                    c->pool = p < mv->apt_size ? pool_for(mv, pc - 8, n, mv->apt + p, &c->npool) : NULL;
                    if (!c->pool) c->npool = 0;
                    snprintf(b, sizeof b, "ConstantPool (%u)", n);
                }
                break;
            case 0x8B:
                pc = align4(pc);
                snprintf(b, sizeof b, "SetTarget \"%s\"", ptr_str(mv, rd32(pc)));
                pc += 4;
                break;
            case 0x94:
                pc = align4(pc);
                snprintf(b, sizeof b, "With size %u", rd32(pc));
                pc += 4;
                break;
            case 0x96:
                pc = align4(pc);
                {
                    uint32_t n = rd32(pc), p = rd32(pc + 4);
                    pc += 8;
                    int l = snprintf(b, sizeof b, "PushData");
                    for (uint32_t i = 0; i < n && p + 4 * i + 4 <= mv->apt_size && l < 400; i++) {
                        uint32_t k = rd32(mv->apt + p + 4 * i);
                        if ((int)k < mv->nconsts)
                            dis_val(c, mv->consts[k], t, sizeof t);
                        else
                            snprintf(t, sizeof t, "?");
                        l += snprintf(b + l, sizeof b - l, " %s", t);
                    }
                }
                break;
            case 0x99:
                pc = align4(pc);
                {
                    int32_t o = (int32_t)rd32(pc);
                    pc += 4;
                    snprintf(b, sizeof b, "BranchAlways -> %06x", (unsigned)(pc + o - mv->apt));
                }
                break;
            case 0x9B:
                pc = align4(pc);
                {
                    const char *name = ptr_str(mv, rd32(pc));
                    uint32_t np = rd32(pc + 4), pp = rd32(pc + 8), size = rd32(pc + 12);
                    pc += 24;
                    int l = snprintf(b, sizeof b, "DefineFunction %s(", *name ? name : "<anon>");
                    for (uint32_t i = 0; i < np && i < 16; i++)
                        l += snprintf(b + l, sizeof b - l, "%s%s", i ? ", " : "",
                                      ptr_str(mv, rd32(mv->apt + pp + 4 * i)));
                    snprintf(b + l, sizeof b - l, ") size %u {", size);
                    fprintf(stderr, "%*s%06x %s\n", 2 * nf + 2, "", off, b);
                    if (nf < 32) fend[nf++] = pc + size;
                    continue;
                }
            case 0x9D:
                pc = align4(pc);
                {
                    int32_t o = (int32_t)rd32(pc);
                    pc += 4;
                    snprintf(b, sizeof b, "BranchIfTrue -> %06x", (unsigned)(pc + o - mv->apt));
                }
                break;
            case 0x9F:
                pc = align4(pc);
                snprintf(b, sizeof b, "GotoExpression flags %u", rd32(pc));
                pc += 4;
                break;
            case 0xA1:
                pc = align4(pc);
                snprintf(b, sizeof b, "PushString \"%s\"", ptr_str(mv, rd32(pc)));
                pc += 4;
                break;
            case 0xA2:
                dis_val(c, *pc < c->npool ? c->pool[*pc] : av_undef(), t, sizeof t);
                snprintf(b, sizeof b, "PushPool %s", t);
                pc++;
                break;
            case 0xA3: {
                uint16_t w;
                memcpy(&w, pc, 2);
                pc += 2;
                dis_val(c, w < c->npool ? c->pool[w] : av_undef(), t, sizeof t);
                snprintf(b, sizeof b, "PushPoolW %s", t);
            } break;
            case 0xA4:
                pc = align4(pc);
                snprintf(b, sizeof b, "GetVariable \"%s\"", ptr_str(mv, rd32(pc)));
                pc += 4;
                break;
            case 0xA5:
                pc = align4(pc);
                snprintf(b, sizeof b, "GetMember .%s", ptr_str(mv, rd32(pc)));
                pc += 4;
                break;
            case 0xA6:
                pc = align4(pc);
                snprintf(b, sizeof b, "SetVariable \"%s\"", ptr_str(mv, rd32(pc)));
                pc += 4;
                break;
            case 0xA7:
                pc = align4(pc);
                snprintf(b, sizeof b, "SetMember .%s", ptr_str(mv, rd32(pc)));
                pc += 4;
                break;
            case 0xAE:
            case 0xAF:
            case 0xB0:
            case 0xB1:
            case 0xB2:
            case 0xB3: {
                static const char *N[] = { "GetVariable",     "GetMember",     "CallFunctionPop",
                                           "CallFunctionSet", "CallMethodPop", "CallMethodSet" };
                dis_val(c, *pc < c->npool ? c->pool[*pc] : av_undef(), t, sizeof t);
                snprintf(b, sizeof b, "%s(pool) %s", N[op - 0xAE], t);
                pc++;
            } break;
            case 0xB4: {
                float f;
                memcpy(&f, pc, 4);
                pc += 4;
                snprintf(b, sizeof b, "PushFloat %g", f);
            } break;
            case 0xB5:
                snprintf(b, sizeof b, "PushByte %d", (int8_t)*pc);
                pc++;
                break;
            case 0xB6: {
                int16_t w;
                memcpy(&w, pc, 2);
                pc += 2;
                snprintf(b, sizeof b, "PushShort %d", w);
            } break;
            case 0xB7: {
                int32_t w;
                memcpy(&w, pc, 4);
                pc += 4;
                snprintf(b, sizeof b, "PushLong %d", w);
            } break;
            case 0xB8:
                pc = align4(pc);
                {
                    int32_t o = (int32_t)rd32(pc);
                    pc += 4;
                    snprintf(b, sizeof b, "BranchIfFalse -> %06x", (unsigned)(pc + o - mv->apt));
                }
                break;
            default: {
                static const struct {
                    uint8_t op;
                    const char *n;
                } S[] = { { 4, "NextFrame" },
                          { 5, "PrevFrame" },
                          { 6, "Play" },
                          { 7, "Stop" },
                          { 0xa, "Add" },
                          { 0xb, "Subtract" },
                          { 0xc, "Multiply" },
                          { 0xd, "Divide" },
                          { 0xe, "Equals" },
                          { 0xf, "Less" },
                          { 0x10, "And" },
                          { 0x11, "Or" },
                          { 0x12, "Not" },
                          { 0x13, "StringEquals" },
                          { 0x15, "SubString" },
                          { 0x17, "Pop" },
                          { 0x18, "ToInteger" },
                          { 0x1c, "GetVariable" },
                          { 0x1d, "SetVariable" },
                          { 0x20, "SetTarget2" },
                          { 0x21, "StringAdd" },
                          { 0x22, "GetProperty" },
                          { 0x23, "SetProperty" },
                          { 0x24, "CloneSprite" },
                          { 0x25, "RemoveSprite" },
                          { 0x26, "Trace" },
                          { 0x30, "RandomNumber" },
                          { 0x33, "AsciiToChar" },
                          { 0x34, "GetTime" },
                          { 0x3a, "Delete" },
                          { 0x3b, "Delete2" },
                          { 0x3c, "DefineLocal" },
                          { 0x3d, "CallFunction" },
                          { 0x3e, "Return" },
                          { 0x3f, "Modulo" },
                          { 0x40, "NewObject" },
                          { 0x41, "DefineLocal2" },
                          { 0x42, "InitArray" },
                          { 0x43, "InitObject" },
                          { 0x44, "TypeOf" },
                          { 0x45, "TargetPath" },
                          { 0x46, "Enumerate" },
                          { 0x47, "Add2" },
                          { 0x48, "Less2" },
                          { 0x49, "Equals2" },
                          { 0x4a, "ToNumber" },
                          { 0x4b, "ToString" },
                          { 0x4c, "PushDuplicate" },
                          { 0x4e, "GetMember" },
                          { 0x4f, "SetMember" },
                          { 0x50, "Increment" },
                          { 0x51, "Decrement" },
                          { 0x52, "CallMethod" },
                          { 0x53, "NewMethod" },
                          { 0x54, "InstanceOf" },
                          { 0x55, "Enumerate2" },
                          { 0x56, "PushThisStr" },
                          { 0x58, "PushGlobalStr" },
                          { 0x59, "PushZero" },
                          { 0x5a, "PushOne" },
                          { 0x5b, "CallFunctionPop" },
                          { 0x5c, "CallFunctionSet" },
                          { 0x5d, "CallMethodPop" },
                          { 0x5e, "CallMethodSet" },
                          { 0x60, "BitAnd" },
                          { 0x61, "BitOr" },
                          { 0x62, "BitXor" },
                          { 0x63, "BitLShift" },
                          { 0x64, "BitRShift" },
                          { 0x66, "StrictEquals" },
                          { 0x67, "Greater" },
                          { 0x69, "Extends" },
                          { 0x70, "PushThis" },
                          { 0x71, "PushGlobal" },
                          { 0x72, "ZeroVar" },
                          { 0x73, "PushTrue" },
                          { 0x74, "PushFalse" },
                          { 0x75, "PushNull" },
                          { 0x76, "PushUndefined" },
                          { 0x9a, "GetURL2" },
                          { 0x9e, "CallFrame" } };
                const char *nm = NULL;
                for (size_t i = 0; i < sizeof S / sizeof S[0]; i++)
                    if (S[i].op == op) nm = S[i].n;
                if (nm)
                    snprintf(b, sizeof b, "%s", nm);
                else
                    snprintf(b, sizeof b, "op 0x%02x (stub)", op);
            }
        }
        fprintf(stderr, "%*s%06x %s\n", 2 * nf + 2, "", off, b);
    }
}
#endif

static void exec(AptVM *vm, Ctx *c, const uint8_t *pc, const uint8_t *end) {
#ifdef APT_DISASM
    if (apt_disasm_on) disasm(c, pc, end);
#endif
    AptMovie *mv = c->mv;
    int steps = 0;
    while (pc && (!end || pc < end)) {
        if (++steps > 2000000) {
            apt_trace("apt: runaway action");
            return;
        }
        while (c->nwith && pc >= c->with_end[c->nwith - 1]) c->nwith--;
        uint8_t op = *pc++;
        AptVal a, b;
        switch (op) {
            case 0x00: return;
            /* NextFrame */
            case 0x04:
                if (c->target) apt_clip_goto(vm, c->target, c->target->cur + 1, 0);
                break;
            /* PrevFrame */
            case 0x05:
                if (c->target) apt_clip_goto(vm, c->target, c->target->cur - 1, 0);
                break;
            /* Play */
            case 0x06:
                if (c->target) c->target->playing = 1;
                break;
            /* Stop */
            case 0x07:
                if (c->target) c->target->playing = 0;
                break;
            case 0x0A:
                b = pop(vm);
                a = pop(vm);
                push(vm, av_float(apt_to_float(a) + apt_to_float(b)));
                break;
            case 0x0B:
                b = pop(vm);
                a = pop(vm);
                push(vm, av_float(apt_to_float(a) - apt_to_float(b)));
                break;
            case 0x0C:
                b = pop(vm);
                a = pop(vm);
                push(vm, av_float(apt_to_float(a) * apt_to_float(b)));
                break;
            case 0x0D:
                b = pop(vm);
                a = pop(vm);
                {
                    float d = apt_to_float(b);
                    push(vm, d == 0.0f ? av_undef() : av_float(apt_to_float(a) / d));
                }
                break;
            case 0x0E:
                b = pop(vm);
                a = pop(vm);
                push(vm, av_bool(apt_to_float(a) == apt_to_float(b)));
                break;
            case 0x0F:
                b = pop(vm);
                a = pop(vm);
                push(vm, av_bool(apt_to_float(a) < apt_to_float(b)));
                break;
            case 0x10:
                b = pop(vm);
                a = pop(vm);
                push(vm, av_bool(apt_to_float(a) != 0.0f && apt_to_float(b) != 0.0f));
                break;
            case 0x11:
                b = pop(vm);
                a = pop(vm);
                push(vm, av_bool(apt_to_float(a) != 0.0f || apt_to_float(b) != 0.0f));
                break;
            /* Not */
            case 0x12:
                a = pop(vm);
                push(vm, av_bool(apt_to_float(a) == 0.0f));
                break;
            case 0x13:
                b = pop(vm);
                a = pop(vm);
                {
                    AptStr *x = apt_to_str(vm, a), *y = apt_to_str(vm, b);
                    push(vm, av_bool(x->len == y->len && !memcmp(x->s, y->s, x->len)));
                }
                break;
            case 0x15: { /* SubString */
                int cnt = apt_to_int(pop(vm)), idx = apt_to_int(pop(vm)) - 1;
                AptStr *s = apt_to_str(vm, pop(vm));
                if (idx < 0) idx = 0;
                if (idx > (int)s->len) idx = (int)s->len;
                if (cnt < 0 || idx + cnt > (int)s->len) cnt = (int)s->len - idx;
                push(vm, av_strv(apt_str(vm, s->s + idx, (size_t)cnt)));
            } break;
            case 0x17: pop(vm); break;
            case 0x18:
                a = pop(vm);
                push(vm, av_int(apt_to_int(a)));
                break;
            /* GetVariable */
            case 0x1C:
                a = pop(vm);
                push(vm, var_get(vm, c, apt_to_str(vm, a)));
                break;
            case 0x1D: set_variable_op(vm, c); break;
            /* SetTarget2 */
            case 0x20:
                a = pop(vm);
                {
                    AptNode *n = target_of(vm, c, a);
                    c->target = n ? n : c->base;
                }
                break;
            case 0x21:
                b = pop(vm);
                a = pop(vm);
                {
                    AptVal sa = av_strv(apt_to_str(vm, a));
                    push(vm, apt_add(vm, sa, av_strv(apt_to_str(vm, b))));
                }
                break;
            case 0x22: { /* GetProperty */
                int idx = apt_to_int(pop(vm));
                AptNode *n = target_of(vm, c, pop(vm));
                AptVal r = av_undef();
                get_property_index(vm, n, idx, &r);
                push(vm, r);
            } break;
            case 0x23: { /* SetProperty */
                AptVal v = pop(vm);
                int idx = apt_to_int(pop(vm));
                AptNode *n = target_of(vm, c, pop(vm));
                static const char *P[] = { "_x",       "_y",     "_xscale", "_yscale",   "", "", "_alpha",
                                           "_visible", "_width", "_height", "_rotation", "", "", "_name" };
                if (n && idx >= 0 && idx < (int)(sizeof P / sizeof P[0]) && P[idx][0])
                    apt_clip_prop_set(vm, n, apt_strz(vm, P[idx]), v);
            } break;
            case 0x24:
                pop(vm);
                pop(vm);
                pop(vm);
                apt_trace("apt: CloneSprite not supported");
                break;
            case 0x25:
                pop(vm);
                apt_trace("apt: RemoveSprite not supported");
                break;
            /* Trace */
            case 0x26:
                a = pop(vm);
                apt_trace(apt_to_str(vm, a)->s);
                break;
            case 0x30: {
                int m = apt_to_int(pop(vm));
                push(vm, av_int(m > 0 ? rand() % m : 0));
            } break;
            case 0x33: {
                int ch = apt_to_int(pop(vm));
                char s[2] = { (char)ch, 0 };
                push(vm, av_strv(apt_strz(vm, s)));
            } break;
            case 0x34: {
                extern uint32_t apt_time_ms(void);
                push(vm, av_int((int32_t)apt_time_ms()));
            } break;
            case 0x3A:
                b = pop(vm);
                a = pop(vm);
                if (a.t == AV_OBJ) own_del(a.o, apt_to_str(vm, b));
                push(vm, av_bool(1));
                break;
            case 0x3B:
                a = pop(vm);
                {
                    AptStr *k = apt_to_str(vm, a);
                    if (c->act && apt_own(c->act, k))
                        own_del(c->act, k);
                    else {
                        AptObj *sc = c->scope ? c->scope : clip_obj_of(vm, c->target);
                        if (sc) own_del(sc, k);
                    }
                    push(vm, av_bool(1));
                }
                break;
            /* DefineLocal */
            case 0x3C:
                b = pop(vm);
                a = pop(vm);
                {
                    AptStr *k = apt_to_str(vm, a);
                    if (c->act)
                        apt_own_set(vm, c->act, k, b);
                    else
                        var_set(vm, c, k, b);
                }
                break;
            case 0x3D:
                a = pop(vm);
                call_function_op(vm, c, a);
                break;
            /* Return */
            case 0x3E: c->ret = pop(vm); return;
            /* Modulo */
            case 0x3F:
                b = pop(vm);
                a = pop(vm);
                if (a.t != AV_FLOAT && b.t != AV_FLOAT) {
                    int y = apt_to_int(b);
                    push(vm, y ? av_int(apt_to_int(a) % y) : av_undef());
                } else
                    push(vm, av_float(fmodf(apt_to_float(a), apt_to_float(b))));
                break;
            case 0x40: { /* NewObject */
                AptStr *k = apt_to_str(vm, pop(vm));
                int n = apt_to_int(pop(vm));
                if (n < 0) n = 0;
                if (n > 64) n = 64;
                AptVal av[64];
                for (int i = 0; i < n; i++) av[i] = pop(vm);
                AptObj *o = construct(vm, var_get(vm, c, k), n, av);
                if (!o) {
                    char m[160];
                    snprintf(m, sizeof m, "apt: new of unknown class '%s'", k->s);
                    apt_trace(m);
                }
                push(vm, av_obj(o));
            } break;
            case 0x41:
                a = pop(vm);
                if (c->act) apt_own_set(vm, c->act, apt_to_str(vm, a), av_undef());
                break;
            case 0x42: { /* InitArray */
                int n = apt_to_int(pop(vm));
                AptObj *o = apt_obj_new(vm, OC_ARRAY, vm->array_proto);
                for (int i = 0; i < n; i++) {
                    AptVal v = pop(vm);
                    if (o) apt_arr_push(vm, o, v);
                }
                push(vm, av_obj(o));
            } break;
            case 0x43: { /* InitObject */
                int n = apt_to_int(pop(vm));
                AptObj *o = apt_obj_new(vm, OC_OBJECT, vm->object_proto);
                for (int i = 0; i < n; i++) {
                    AptVal v = pop(vm);
                    AptStr *k = apt_to_str(vm, pop(vm));
                    if (o) apt_own_set(vm, o, k, v);
                }
                push(vm, av_obj(o));
            } break;
            case 0x44:
                a = pop(vm);
                { /* TypeOf */
                    const char *t = "undefined";
                    if (a.t == AV_STR)
                        t = "string";
                    else if (is_num(a))
                        t = "number";
                    else if (a.t == AV_BOOL)
                        t = "boolean";
                    else if (a.t == AV_OBJ)
                        t = a.o->cls == OC_CLIP                              ? "movieclip"
                            : (a.o->cls == OC_FUNC || a.o->cls == OC_NATIVE) ? "function"
                                                                             : "object";
                    push(vm, av_strv(apt_strz(vm, t)));
                }
                break;
            case 0x45:
                a = pop(vm);
                push(vm, a.t == AV_OBJ && a.o->node ? av_strv(apt_node_path(vm, a.o->node)) : av_undef());
                break;
            /* Enumerate / Enumerate2 */
            case 0x46:
            case 0x55: {
                AptVal o = op == 0x46 ? var_get(vm, c, apt_to_str(vm, pop(vm))) : pop(vm);
                push(vm, av_undef());
                if (o.t == AV_OBJ) {
                    for (int i = o.o->nprops - 1; i >= 0; i--) push(vm, av_strv(o.o->props[i].k));
                    if (o.o->cls == OC_ARRAY)
                        for (int i = o.o->alen - 1; i >= 0; i--) {
                            char s[16];
                            snprintf(s, sizeof s, "%d", i);
                            push(vm, av_strv(apt_strz(vm, s)));
                        }
                }
            } break;
            case 0x47:
                b = pop(vm);
                a = pop(vm);
                push(vm, apt_add(vm, a, b));
                break;
            case 0x48:
                b = pop(vm);
                a = pop(vm);
                push(vm, av_bool(less2(a, b)));
                break;
            case 0x49:
                b = pop(vm);
                a = pop(vm);
                push(vm, av_bool(equals2(a, b)));
                break;
            case 0x4A:
                a = pop(vm);
                push(vm,
                     a.t == AV_INT || a.t == AV_FLOAT
                         ? a
                         : (a.t == AV_STR && !strchr(a.s->s, '.') && !strchr(a.s->s, 'e') ? av_int(apt_to_int(a))
                                                                                          : av_float(apt_to_float(a))));
                break;
            case 0x4B:
                a = pop(vm);
                push(vm, av_strv(apt_to_str(vm, a)));
                break;
            case 0x4C:
                a = pop(vm);
                push(vm, a);
                push(vm, a);
                break;
            /* GetMember */
            case 0x4E:
                b = pop(vm);
                a = pop(vm);
                push(vm, apt_get(vm, a, apt_to_str(vm, b)));
                break;
            case 0x4F: {
                AptVal v = pop(vm);
                b = pop(vm);
                a = pop(vm);
                apt_set(vm, a, apt_to_str(vm, b), v);
            } break;
            case 0x50:
                a = pop(vm);
                push(vm, a.t == AV_INT ? av_int(a.i + 1) : av_float(apt_to_float(a) + 1.0f));
                break;
            case 0x51:
                a = pop(vm);
                push(vm, a.t == AV_INT ? av_int(a.i - 1) : av_float(apt_to_float(a) - 1.0f));
                break;
            case 0x52:
                a = pop(vm);
                call_method_op(vm, c, a);
                break;
            case 0x53: { /* NewMethod */
                AptVal nm = pop(vm), obj = pop(vm);
                int n = apt_to_int(pop(vm));
                if (n < 0) n = 0;
                if (n > 64) n = 64;
                AptVal av[64];
                for (int i = 0; i < n; i++) av[i] = pop(vm);
                AptVal ctor =
                    (nm.t == AV_UNDEF || (nm.t == AV_STR && !nm.s->len)) ? obj : apt_get(vm, obj, apt_to_str(vm, nm));
                push(vm, av_obj(construct(vm, ctor, n, av)));
            } break;
            /* InstanceOf */
            case 0x54:
                b = pop(vm);
                a = pop(vm);
                {
                    AptVal pr = apt_get(vm, b, vm->s_prototype);
                    int r = 0;
                    if (a.t == AV_OBJ && pr.t == AV_OBJ)
                        for (AptObj *p = a.o->proto; p; p = p->proto)
                            if (p == pr.o) {
                                r = 1;
                                break;
                            }
                    push(vm, av_bool(r));
                }
                break;
            case 0x56: push(vm, av_strv(vm->s_this)); break;
            case 0x58: push(vm, av_strv(apt_strz(vm, "_global"))); break;
            case 0x59: push(vm, av_int(0)); break;
            case 0x5A: push(vm, av_int(1)); break;
            case 0x5B:
                a = pop(vm);
                call_function_op(vm, c, a);
                pop(vm);
                break;
            case 0x5C:
                a = pop(vm);
                call_function_op(vm, c, a);
                set_variable_op(vm, c);
                break;
            case 0x5D:
                a = pop(vm);
                call_method_op(vm, c, a);
                pop(vm);
                break;
            case 0x5E:
                a = pop(vm);
                call_method_op(vm, c, a);
                set_variable_op(vm, c);
                break;
            case 0x60:
                b = pop(vm);
                a = pop(vm);
                push(vm, av_int(apt_to_int(a) & apt_to_int(b)));
                break;
            case 0x61:
                b = pop(vm);
                a = pop(vm);
                push(vm, av_int(apt_to_int(a) | apt_to_int(b)));
                break;
            case 0x62:
                b = pop(vm);
                a = pop(vm);
                push(vm, av_int(apt_to_int(a) ^ apt_to_int(b)));
                break;
            case 0x63:
                b = pop(vm);
                a = pop(vm);
                push(vm, av_int((int32_t)((uint32_t)apt_to_int(a) << (apt_to_int(b) & 31))));
                break;
            case 0x64:
                b = pop(vm);
                a = pop(vm);
                push(vm, av_int(apt_to_int(a) >> (apt_to_int(b) & 31)));
                break;
            case 0x66:
                b = pop(vm);
                a = pop(vm);
                push(vm, av_bool(a.t == b.t && equals2(a, b)));
                break;
            /* Greater */
            case 0x67:
                b = pop(vm);
                a = pop(vm);
                push(vm, av_bool(less2(b, a)));
                break;
            /* Extends */
            case 0x69:
                b = pop(vm);
                a = pop(vm);
                {
                    AptVal pb = apt_get(vm, b, vm->s_prototype);
                    AptObj *np = apt_obj_new(vm, OC_OBJECT, pb.t == AV_OBJ ? pb.o : vm->object_proto);
                    if (np && a.t == AV_OBJ) apt_own_set(vm, a.o, vm->s_prototype, av_obj(np));
                }
                break;
            case 0x70: push(vm, var_get(vm, c, vm->s_this)); break;
            case 0x71: push(vm, av_obj(vm->global)); break;
            case 0x72:
                push(vm, av_int(0));
                set_variable_op(vm, c);
                break;
            case 0x73: push(vm, av_bool(1)); break;
            case 0x74: push(vm, av_bool(0)); break;
            case 0x75:
            case 0x76: push(vm, av_undef()); break;
            /* ---- operands */
            /* GotoFrame: stop */
            case 0x81:
                pc = align4(pc);
                {
                    int f = (int32_t)rd32(pc);
                    pc += 4;
                    if (c->target) apt_clip_goto(vm, c->target, f, 0);
                }
                break;
            case 0x83:
                pc = align4(pc);
                {
                    const char *u = ptr_str(mv, rd32(pc)), *t = ptr_str(mv, rd32(pc + 4));
                    pc += 8;
                    geturl(vm, c, u, av_strv(apt_strz(vm, t)));
                }
                break;
            case 0x87:
                pc = align4(pc);
                {
                    int r = (int32_t)rd32(pc);
                    pc += 4;
                    if (r >= 0 && r < 16 && vm->sp) c->reg[r] = vm->stack[vm->sp - 1];
                }
                break;
            case 0x88:
                pc = align4(pc);
                {
                    uint32_t n = rd32(pc), p = rd32(pc + 4);
                    pc += 8;
                    c->pool = p < mv->apt_size ? pool_for(mv, pc - 8, n, mv->apt + p, &c->npool) : NULL;
                    if (!c->pool) c->npool = 0;
                }
                break;
            case 0x8B:
                pc = align4(pc);
                {
                    const char *t = ptr_str(mv, rd32(pc));
                    pc += 4; /* SetTarget */
                    if (!*t)
                        c->target = c->base;
                    else {
                        AptNode *n = apt_resolve_target(vm, c->base, t);
                        c->target = n ? n : c->base;
                    }
                }
                break;
            case 0x94:
                pc = align4(pc);
                {
                    uint32_t sz = rd32(pc);
                    pc += 4;
                    a = pop(vm); /* With */
                    if (a.t == AV_OBJ && c->nwith < 8) {
                        c->with[c->nwith] = a.o;
                        c->with_end[c->nwith] = pc + sz;
                        c->nwith++;
                    }
                }
                break;
            /* PushData */
            case 0x96:
                pc = align4(pc);
                {
                    uint32_t n = rd32(pc), p = rd32(pc + 4);
                    pc += 8;
                    for (uint32_t i = 0; i < n && p + 4 * i + 4 <= mv->apt_size; i++) {
                        uint32_t k = rd32(mv->apt + p + 4 * i);
                        push(vm, (int)k < mv->nconsts ? resolve_value(c, mv->consts[k]) : av_undef());
                    }
                }
                break;
            /* BranchAlways */
            case 0x99:
                pc = align4(pc);
                {
                    int32_t o = (int32_t)rd32(pc);
                    pc += 4;
                    pc += o;
                }
                break;
            /* GetURL2 */
            case 0x9A:
                b = pop(vm);
                a = pop(vm);
                geturl(vm, c, apt_to_str(vm, a)->s, b);
                break;
            /* DefineFunction */
            case 0x9B:
                pc = align4(pc);
                {
                    const char *name = ptr_str(mv, rd32(pc));
                    uint32_t np = rd32(pc + 4), pp = rd32(pc + 8), size = rd32(pc + 12);
                    pc += 24;
                    AptObj *f = apt_obj_new(vm, OC_FUNC, vm->func_proto);
                    if (f) {
                        f->code = pc;
                        f->codelen = size;
                        f->mv = mv;
                        f->pool = c->pool;
                        f->npool = c->npool;
                        f->scope = c->scope ? c->scope : clip_obj_of(vm, c->target);
                        if (np && np < 64) {
                            f->params = calloc(np, sizeof(AptStr *));
                            if (f->params) {
                                f->nparams = (int)np;
                                for (uint32_t i = 0; i < np; i++)
                                    f->params[i] = apt_strz(vm, ptr_str(mv, rd32(mv->apt + pp + 4 * i)));
                            }
                        }
                        AptObj *pr = apt_obj_new(vm, OC_OBJECT, vm->object_proto);
                        if (pr) {
                            apt_own_set(vm, pr, apt_strz(vm, "constructor"), av_obj(f));
                            apt_own_set(vm, f, vm->s_prototype, av_obj(pr));
                        }
                    }
                    pc += size;
                    if (*name)
                        var_set(vm, c, apt_strz(vm, name), av_obj(f));
                    else
                        push(vm, av_obj(f));
                }
                break;
            case 0x9D:
                pc = align4(pc);
                {
                    int32_t o = (int32_t)rd32(pc);
                    pc += 4;
                    a = pop(vm);
                    if (apt_truth(a)) pc += o;
                }
                break;
            case 0x9E:
                a = pop(vm);
                apt_trace("apt: CallFrame not supported");
                break;
            case 0x9F:
                pc = align4(pc);
                {
                    uint32_t fl = rd32(pc);
                    pc += 4;
                    a = pop(vm);
                    goto_value(vm, c->target, a, (int)(fl & 1));
                }
                break;
            case 0xA1:
                pc = align4(pc);
                push(vm, av_strv(apt_strz(vm, ptr_str(mv, rd32(pc)))));
                pc += 4;
                break;
            case 0xA2:
                push(vm, pool_at(c, *pc));
                pc++;
                break;
            case 0xA3: {
                uint16_t w;
                memcpy(&w, pc, 2);
                pc += 2;
                push(vm, pool_at(c, w));
            } break;
            case 0xA4:
                pc = align4(pc);
                push(vm, var_get(vm, c, apt_strz(vm, ptr_str(mv, rd32(pc)))));
                pc += 4;
                break;
            case 0xA5:
                pc = align4(pc);
                a = pop(vm);
                push(vm, apt_get(vm, a, apt_strz(vm, ptr_str(mv, rd32(pc)))));
                pc += 4;
                break;
            case 0xA6:
                pc = align4(pc);
                {
                    AptStr *k = apt_strz(vm, ptr_str(mv, rd32(pc)));
                    pc += 4;
                    a = pop(vm);
                    var_set(vm, c, k, a);
                }
                break;
            case 0xA7:
                pc = align4(pc);
                {
                    AptStr *k = apt_strz(vm, ptr_str(mv, rd32(pc)));
                    pc += 4;
                    AptVal v = pop(vm);
                    a = pop(vm);
                    apt_set(vm, a, k, v);
                }
                break;
            case 0xAE:
                push(vm, var_get(vm, c, apt_to_str(vm, pool_at(c, *pc))));
                pc++;
                break;
            case 0xAF: {
                AptVal k = pool_at(c, *pc);
                pc++;
                a = pop(vm);
                push(vm, apt_get(vm, a, apt_to_str(vm, k)));
            } break;
            case 0xB0: {
                AptVal k = pool_at(c, *pc);
                pc++;
                call_function_op(vm, c, k);
                pop(vm);
            } break;
            case 0xB1: {
                AptVal k = pool_at(c, *pc);
                pc++;
                call_function_op(vm, c, k);
                set_variable_op(vm, c);
            } break;
            case 0xB2: {
                AptVal k = pool_at(c, *pc);
                pc++;
                call_method_op(vm, c, k);
                pop(vm);
            } break;
            case 0xB3: {
                AptVal k = pool_at(c, *pc);
                pc++;
                call_method_op(vm, c, k);
                set_variable_op(vm, c);
            } break;
            case 0xB4: {
                float f;
                memcpy(&f, pc, 4);
                pc += 4;
                push(vm, av_float(f));
            } break;
            case 0xB5:
                push(vm, av_int((int8_t)*pc));
                pc++;
                break;
            case 0xB6: {
                int16_t w;
                memcpy(&w, pc, 2);
                pc += 2;
                push(vm, av_int(w));
            } break;
            case 0xB7: {
                int32_t w;
                memcpy(&w, pc, 4);
                pc += 4;
                push(vm, av_int(w));
            } break;
            case 0xB8:
                pc = align4(pc);
                {
                    int32_t o = (int32_t)rd32(pc);
                    pc += 4;
                    a = pop(vm);
                    if (!apt_truth(a)) pc += o;
                }
                break;
            case 0x08:
            case 0x09:
            case 0x14:
            case 0x27:
            case 0x28:
            case 0x29:
            case 0x31:
            case 0x32:
            case 0x35:
            case 0x36:
            case 0x37:
            case 0x4D:
            case 0x65:
            case 0x8A:
            case 0x8C: break; /* the table's stub: no operand, nothing done */
            default: {
                char m[64];
                snprintf(m, sizeof m, "apt: opcode 0x%02x has no handler (stopped)", op);
                apt_trace(m);
                return; /* a null table entry: the original would crash */
            }
        }
    }
}

void apt_run(AptVM *vm, AptNode *target, AptMovie *mv, const uint8_t *code) {
    if (!code || !target) return;
    Ctx c;
    memset(&c, 0, sizeof c);
    c.mv = mv;
    c.target = c.base = target;
    c.thisv = av_obj(clip_obj_of(vm, target));
    int sp0 = vm->sp;
    if (!vm->depth) vm->serial++;
    vm->depth++;
    exec(vm, &c, code, NULL);
    vm->depth--;
    vm->sp = sp0;
}

/* ---------------------------------------------------------------- built-ins */
static AptVal thisobj(AptVM *vm, AptVal t) {
    (void)vm;
    return t;
}
#define ARG(i) ((i) < argc ? argv[i] : av_undef())
static AptVal n_array_ctor(AptVM *vm, AptObj *self, AptVal t, int argc, const AptVal *argv) {
    (void)self;
    (void)t;
    if (argc < 0) argc = -1 - argc; /* (constructed) */
    AptObj *o = apt_obj_new(vm, OC_ARRAY, vm->array_proto);
    if (!o) return av_undef();
    if (argc == 1 && is_num(argv[0])) {
        int n = apt_to_int(argv[0]);
        if (n > 0 && n < 100000) {
            arr_need(o, n);
            if (n <= o->acap) o->alen = n;
        }
    } else
        for (int i = 0; i < argc; i++) apt_arr_push(vm, o, argv[i]);
    return av_obj(o);
}
static AptVal n_object_ctor(AptVM *vm, AptObj *self, AptVal t, int argc, const AptVal *argv) {
    (void)self;
    (void)t;
    (void)argc;
    (void)argv;
    return av_obj(apt_obj_new(vm, OC_OBJECT, vm->object_proto));
}
/* LoadVars (the root movie's level list): load(url) asks the game ("levelList", the stats, the game's
 * variables) at once and sets "name=value&..." on the object */
static AptVal n_loadvars_load(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    if (t.t != AV_OBJ || argc < 1) return av_bool(0);
    static char buf[4096];
    const char *r = apt_loadvars_get(apt_to_str(vm, argv[0])->s, buf, sizeof buf);
    if (!r) return av_bool(0);
    for (const char *p = r; *p;) {
        size_t l = strcspn(p, "&");
        const char *eq = memchr(p, '=', l);
        if (eq)
            apt_own_set(vm, t.o, apt_str(vm, p, (size_t)(eq - p)),
                        av_strv(apt_str(vm, eq + 1, l - (size_t)(eq - p) - 1)));
        p += l;
        if (*p) p++;
    }
    return av_bool(1);
}
static AptVal n_loadvars_ctor(AptVM *vm, AptObj *self, AptVal t, int argc, const AptVal *argv) {
    (void)self;
    (void)t;
    (void)argc;
    (void)argv;
    AptObj *o = apt_obj_new(vm, OC_OBJECT, vm->object_proto);
    if (o) apt_own_set(vm, o, apt_str_perm("load"), av_obj(apt_native(vm, n_loadvars_load)));
    return av_obj(o);
}
static AptObj *arr_this(AptVal t) {
    return t.t == AV_OBJ && t.o->cls == OC_ARRAY ? t.o : NULL;
}
static AptVal n_push(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    AptObj *a = arr_this(t);
    if (!a) return av_undef();
    for (int i = 0; i < argc; i++) apt_arr_push(vm, a, argv[i]);
    return av_int(a->alen);
}
static AptVal n_pop(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)vm;
    (void)s;
    (void)argc;
    (void)argv;
    AptObj *a = arr_this(t);
    if (!a || !a->alen) return av_undef();
    return a->arr[--a->alen];
}
static AptVal n_shift(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)vm;
    (void)s;
    (void)argc;
    (void)argv;
    AptObj *a = arr_this(t);
    if (!a || !a->alen) return av_undef();
    AptVal r = a->arr[0];
    memmove(a->arr, a->arr + 1, (size_t)(a->alen - 1) * sizeof(AptVal));
    a->alen--;
    return r;
}
static AptVal n_unshift(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)vm;
    (void)s;
    AptObj *a = arr_this(t);
    if (!a) return av_undef();
    arr_need(a, a->alen + argc);
    if (a->alen + argc > a->acap) return av_int(a->alen);
    memmove(a->arr + argc, a->arr, (size_t)a->alen * sizeof(AptVal));
    for (int i = 0; i < argc; i++) a->arr[i] = argv[i];
    a->alen += argc;
    return av_int(a->alen);
}
static AptVal n_splice(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    AptObj *a = arr_this(t);
    if (!a) return av_undef();
    int st = apt_to_int(ARG(0));
    if (st < 0) st += a->alen;
    if (st < 0) st = 0;
    if (st > a->alen) st = a->alen;
    int dc = argc > 1 ? apt_to_int(argv[1]) : a->alen - st;
    if (dc < 0) dc = 0;
    if (st + dc > a->alen) dc = a->alen - st;
    AptObj *r = apt_obj_new(vm, OC_ARRAY, vm->array_proto);
    for (int i = 0; r && i < dc; i++) apt_arr_push(vm, r, a->arr[st + i]);
    int ins = argc > 2 ? argc - 2 : 0;
    int nl = a->alen - dc + ins;
    arr_need(a, nl);
    if (nl > a->acap) return av_obj(r);
    memmove(a->arr + st + ins, a->arr + st + dc, (size_t)(a->alen - st - dc) * sizeof(AptVal));
    for (int i = 0; i < ins; i++) a->arr[st + i] = argv[2 + i];
    a->alen = nl;
    return av_obj(r);
}
static AptVal n_join(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    AptObj *a = arr_this(t);
    if (!a) return av_strv(vm->s_empty);
    AptStr *sep = argc > 0 && argv[0].t != AV_UNDEF ? apt_to_str(vm, argv[0]) : apt_strz(vm, ",");
    AptVal r = av_strv(vm->s_empty);
    for (int i = 0; i < a->alen; i++) {
        if (i) r = apt_add(vm, r, av_strv(sep));
        r = apt_add(vm, r, av_strv(apt_to_str(vm, a->arr[i])));
    }
    return r;
}
static AptVal n_concat(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    AptObj *a = arr_this(t);
    AptObj *r = apt_obj_new(vm, OC_ARRAY, vm->array_proto);
    if (!r) return av_undef();
    for (int i = 0; a && i < a->alen; i++) apt_arr_push(vm, r, a->arr[i]);
    for (int k = 0; k < argc; k++) {
        AptObj *b = arr_this(argv[k]);
        if (b)
            for (int i = 0; i < b->alen; i++) apt_arr_push(vm, r, b->arr[i]);
        else
            apt_arr_push(vm, r, argv[k]);
    }
    return av_obj(r);
}
static AptVal n_slice(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    AptObj *a = arr_this(t);
    AptObj *r = apt_obj_new(vm, OC_ARRAY, vm->array_proto);
    if (!a || !r) return av_obj(r);
    int st = apt_to_int(ARG(0)), en = argc > 1 ? apt_to_int(argv[1]) : a->alen;
    if (st < 0) st += a->alen;
    if (en < 0) en += a->alen;
    if (st < 0) st = 0;
    if (en > a->alen) en = a->alen;
    for (int i = st; i < en; i++) apt_arr_push(vm, r, a->arr[i]);
    return av_obj(r);
}
static AptVal n_reverse(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)vm;
    (void)s;
    (void)argc;
    (void)argv;
    AptObj *a = arr_this(t);
    for (int i = 0; a && i < a->alen / 2; i++) {
        AptVal x = a->arr[i];
        a->arr[i] = a->arr[a->alen - 1 - i];
        a->arr[a->alen - 1 - i] = x;
    }
    return t;
}
static AptStr *str_this(AptVM *vm, AptVal t) {
    return apt_to_str(vm, t);
}
static AptVal n_split(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    AptStr *str = str_this(vm, t);
    AptObj *r = apt_obj_new(vm, OC_ARRAY, vm->array_proto);
    if (!r) return av_undef();
    if (argc < 1 || argv[0].t == AV_UNDEF) {
        apt_arr_push(vm, r, av_strv(str));
        return av_obj(r);
    }
    AptStr *sep = apt_to_str(vm, argv[0]);
    if (!sep->len) {
        for (uint32_t i = 0; i < str->len; i++) apt_arr_push(vm, r, av_strv(apt_str(vm, str->s + i, 1)));
        return av_obj(r);
    }
    const char *p = str->s, *e = str->s + str->len;
    for (;;) {
        const char *q = strstr(p, sep->s);
        if (!q || q >= e) {
            apt_arr_push(vm, r, av_strv(apt_str(vm, p, (size_t)(e - p))));
            break;
        }
        apt_arr_push(vm, r, av_strv(apt_str(vm, p, (size_t)(q - p))));
        p = q + sep->len;
    }
    return av_obj(r);
}
static AptVal n_charAt(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    AptStr *str = str_this(vm, t);
    int i = apt_to_int(ARG(0));
    return av_strv(i >= 0 && i < (int)str->len ? apt_str(vm, str->s + i, 1) : vm->s_empty);
}
static AptVal n_charCodeAt(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    AptStr *str = str_this(vm, t);
    int i = apt_to_int(ARG(0));
    return i >= 0 && i < (int)str->len ? av_int((uint8_t)str->s[i]) : av_undef();
}
static AptVal n_substr(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    AptStr *str = str_this(vm, t);
    int st = apt_to_int(ARG(0)), n = argc > 1 ? apt_to_int(argv[1]) : (int)str->len;
    if (st < 0) st += (int)str->len;
    if (st < 0) st = 0;
    if (st > (int)str->len) st = (int)str->len;
    if (n < 0) n = 0;
    if (st + n > (int)str->len) n = (int)str->len - st;
    return av_strv(apt_str(vm, str->s + st, (size_t)n));
}
static AptVal n_substring(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    AptStr *str = str_this(vm, t);
    int a = apt_to_int(ARG(0)), b = argc > 1 ? apt_to_int(argv[1]) : (int)str->len;
    if (a < 0) a = 0;
    if (b < 0) b = 0;
    if (a > (int)str->len) a = (int)str->len;
    if (b > (int)str->len) b = (int)str->len;
    if (a > b) {
        int x = a;
        a = b;
        b = x;
    }
    return av_strv(apt_str(vm, str->s + a, (size_t)(b - a)));
}
static AptVal n_indexOf(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    AptStr *str = str_this(vm, t), *k = apt_to_str(vm, ARG(0));
    int st = argc > 1 ? apt_to_int(argv[1]) : 0;
    if (st < 0) st = 0;
    if (st > (int)str->len) return av_int(-1);
    const char *q = strstr(str->s + st, k->s);
    return av_int(q ? (int)(q - str->s) : -1);
}
static AptVal n_lower(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    (void)argc;
    (void)argv;
    AptStr *str = str_this(vm, t);
    AptStr *r = apt_str(vm, str->s, str->len);
    for (uint32_t i = 0; i < r->len; i++) r->s[i] = (char)tolower((uint8_t)r->s[i]);
    r->hash = name_hash(r->s, r->len);
    return av_strv(r);
}
static AptVal n_upper(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    (void)argc;
    (void)argv;
    AptStr *str = str_this(vm, t);
    AptStr *r = apt_str(vm, str->s, str->len);
    for (uint32_t i = 0; i < r->len; i++) r->s[i] = (char)toupper((uint8_t)r->s[i]);
    r->hash = name_hash(r->s, r->len);
    return av_strv(r);
}
static AptVal n_tostring(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    (void)argc;
    (void)argv;
    return av_strv(apt_to_str(vm, t));
}
static AptVal n_string_fn(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    (void)t;
    if (argc < 0) argc = -1 - argc;
    return av_strv(apt_to_str(vm, ARG(0)));
}
static AptVal n_number_fn(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)vm;
    (void)s;
    (void)t;
    if (argc < 0) argc = -1 - argc;
    AptVal v = ARG(0);
    if (is_num(v)) return v;
    if (v.t == AV_STR && !strchr(v.s->s, '.')) return av_int(apt_to_int(v));
    return av_float(apt_to_float(v));
}
static AptVal n_parseInt(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    (void)t;
    AptStr *x = apt_to_str(vm, ARG(0));
    int base = argc > 1 ? apt_to_int(argv[1]) : 10;
    return av_int((int32_t)strtol(x->s, NULL, base));
}
static AptVal n_parseFloat(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    (void)t;
    return av_float(atof_apt(apt_to_str(vm, ARG(0))->s));
}
static AptVal n_isNaN(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)vm;
    (void)s;
    (void)t;
    float f = apt_to_float(ARG(0));
    return av_bool(f != f);
}
static AptVal n_min(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)vm;
    (void)s;
    (void)t;
    AptVal a = ARG(0), b = ARG(1);
    return less2(b, a) ? b : a;
}
static AptVal n_max(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)vm;
    (void)s;
    (void)t;
    AptVal a = ARG(0), b = ARG(1);
    return less2(a, b) ? b : a;
}
static AptVal n_floor(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)vm;
    (void)s;
    (void)t;
    return av_int((int32_t)floorf(apt_to_float(ARG(0))));
}
static AptVal n_ceil(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)vm;
    (void)s;
    (void)t;
    return av_int((int32_t)ceilf(apt_to_float(ARG(0))));
}
static AptVal n_round(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)vm;
    (void)s;
    (void)t;
    return av_int((int32_t)floorf(apt_to_float(ARG(0)) + 0.5f));
}
static AptVal n_abs(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)vm;
    (void)s;
    (void)t;
    AptVal v = ARG(0);
    return v.t == AV_INT ? av_int(v.i < 0 ? -v.i : v.i) : av_float(fabsf(apt_to_float(v)));
}
static AptVal n_sqrt(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)vm;
    (void)s;
    (void)t;
    return av_float(sqrtf(apt_to_float(ARG(0))));
}
static AptVal n_sin(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)vm;
    (void)s;
    (void)t;
    return av_float(sinf(apt_to_float(ARG(0))));
}
static AptVal n_cos(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)vm;
    (void)s;
    (void)t;
    return av_float(cosf(apt_to_float(ARG(0))));
}
static AptVal n_random(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)vm;
    (void)s;
    (void)t;
    (void)argc;
    (void)argv;
    return av_float((float)rand() / ((float)RAND_MAX + 1.0f));
}
static AptVal n_getCode(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    (void)t;
    (void)argc;
    (void)argv;
    return av_int(vm->key_code);
}
static AptVal n_getController(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    (void)t;
    (void)argc;
    (void)argv;
    return av_int(vm->key_ctrl);
}
static AptVal n_isDown(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)vm;
    (void)s;
    (void)t;
    (void)argc;
    (void)argv;
    return av_bool(0);
}
static AptVal n_hasOwn(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    return av_bool(t.t == AV_OBJ && apt_own(t.o, apt_to_str(vm, ARG(0))) != NULL);
}

void apt_define_native(AptVM *vm, AptObj *o, const char *name, AptNative fn) {
    apt_own_set(vm, o, apt_str_perm(name), av_obj(apt_native(vm, fn)));
}
extern void apt_clip_natives(AptVM *vm, AptObj *clip_proto, AptObj *text_proto);
void apt_vm_init(AptVM *vm) {
    memset(vm, 0, sizeof *vm);
    vm->s_empty = apt_str_perm("");
    vm->s_true = apt_str_perm("true");
    vm->s_false = apt_str_perm("false");
    vm->s_length = apt_str_perm("length");
    vm->s_prototype = apt_str_perm("prototype");
    vm->s_proto = apt_str_perm("__proto__");
    vm->s_this = apt_str_perm("this");
    vm->s_text = apt_str_perm("text");
    vm->s_onEnterFrame = apt_str_perm("onEnterFrame");
    vm->qcur = -1;
    vm->object_proto = apt_obj_new(vm, OC_OBJECT, NULL);
    vm->func_proto = apt_obj_new(vm, OC_OBJECT, vm->object_proto);
    vm->array_proto = apt_obj_new(vm, OC_OBJECT, vm->object_proto);
    vm->string_proto = apt_obj_new(vm, OC_OBJECT, vm->object_proto);
    vm->clip_proto = apt_obj_new(vm, OC_OBJECT, vm->object_proto);
    vm->text_proto = apt_obj_new(vm, OC_OBJECT, vm->object_proto);
    vm->global = apt_obj_new(vm, OC_OBJECT, vm->object_proto);
    vm->ext = apt_obj_new(vm, OC_EXTERN, NULL);
    vm->key_obj = apt_obj_new(vm, OC_OBJECT, vm->object_proto);
    vm->math_obj = apt_obj_new(vm, OC_OBJECT, vm->object_proto);
    AptObj *g = vm->global;
    AptObj *arr = apt_native(vm, n_array_ctor), *obj = apt_native(vm, n_object_ctor);
    apt_own_set(vm, arr, vm->s_prototype, av_obj(vm->array_proto));
    apt_own_set(vm, obj, vm->s_prototype, av_obj(vm->object_proto));
    apt_own_set(vm, g, apt_str_perm("Array"), av_obj(arr));
    apt_own_set(vm, g, apt_str_perm("Object"), av_obj(obj));
    apt_define_native(vm, g, "LoadVars", n_loadvars_ctor);
    AptObj *str = apt_native(vm, n_string_fn);
    apt_own_set(vm, str, vm->s_prototype, av_obj(vm->string_proto));
    apt_own_set(vm, g, apt_str_perm("String"), av_obj(str));
    apt_define_native(vm, g, "Number", n_number_fn);
    apt_define_native(vm, g, "parseInt", n_parseInt);
    apt_define_native(vm, g, "parseFloat", n_parseFloat);
    apt_define_native(vm, g, "isNaN", n_isNaN);
    apt_own_set(vm, g, apt_str_perm("extern"), av_obj(vm->ext));
    apt_own_set(vm, g, apt_str_perm("Key"), av_obj(vm->key_obj));
    apt_own_set(vm, g, apt_str_perm("Math"), av_obj(vm->math_obj));
    apt_define_native(vm, vm->key_obj, "getCode", n_getCode);
    apt_define_native(vm, vm->key_obj, "getController", n_getController);
    apt_define_native(vm, vm->key_obj, "isDown", n_isDown);
    apt_define_native(vm, vm->math_obj, "min", n_min);
    apt_define_native(vm, vm->math_obj, "max", n_max);
    apt_define_native(vm, vm->math_obj, "floor", n_floor);
    apt_define_native(vm, vm->math_obj, "ceil", n_ceil);
    apt_define_native(vm, vm->math_obj, "round", n_round);
    apt_define_native(vm, vm->math_obj, "abs", n_abs);
    apt_define_native(vm, vm->math_obj, "sqrt", n_sqrt);
    apt_define_native(vm, vm->math_obj, "sin", n_sin);
    apt_define_native(vm, vm->math_obj, "cos", n_cos);
    apt_define_native(vm, vm->math_obj, "random", n_random);
    apt_own_set(vm, vm->math_obj, apt_str_perm("PI"), av_float(3.14159265f));
    AptObj *ap = vm->array_proto;
    apt_define_native(vm, ap, "push", n_push);
    apt_define_native(vm, ap, "pop", n_pop);
    apt_define_native(vm, ap, "shift", n_shift);
    apt_define_native(vm, ap, "unshift", n_unshift);
    apt_define_native(vm, ap, "splice", n_splice);
    apt_define_native(vm, ap, "join", n_join);
    apt_define_native(vm, ap, "concat", n_concat);
    apt_define_native(vm, ap, "slice", n_slice);
    apt_define_native(vm, ap, "reverse", n_reverse);
    apt_define_native(vm, ap, "toString", n_join);
    AptObj *sp = vm->string_proto;
    apt_define_native(vm, sp, "split", n_split);
    apt_define_native(vm, sp, "charAt", n_charAt);
    apt_define_native(vm, sp, "charCodeAt", n_charCodeAt);
    apt_define_native(vm, sp, "substr", n_substr);
    apt_define_native(vm, sp, "substring", n_substring);
    apt_define_native(vm, sp, "indexOf", n_indexOf);
    apt_define_native(vm, sp, "toLowerCase", n_lower);
    apt_define_native(vm, sp, "toUpperCase", n_upper);
    apt_define_native(vm, sp, "toString", n_tostring);
    apt_define_native(vm, vm->object_proto, "toString", n_tostring);
    apt_define_native(vm, vm->object_proto, "hasOwnProperty", n_hasOwn);
    apt_clip_natives(vm, vm->clip_proto, vm->text_proto);
    (void)thisobj;
}
void apt_vm_free(AptVM *vm) {
    for (AptGc *g = vm->heap; g;) {
        AptGc *n = g->next;
        free_gc(g);
        g = n;
    }
    vm->heap = NULL;
    free(vm->q);
    vm->q = NULL;
    vm->nq = vm->cq = 0;
    for (int i = 0; i < g_npools; i++) free(g_pools[i].v);
    free(g_pools);
    g_pools = NULL;
    g_npools = g_cpools = 0;
    free(g_mstack);
    g_mstack = NULL;
    g_msp = g_mcap = 0;
}
