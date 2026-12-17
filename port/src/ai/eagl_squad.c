/* The squads' AI nodes: see eagl_squad.h. Original GERA code. */
#include "ai/eagl_squad.h"
#include "core/eagl_reset.h"
#include "ai/eagl_path.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/vecmath.h"
#ifdef GERA_PROF
extern void (*eagl_prof_mark)(const char *label); /* (profiling builds: the node update's parts) */
#define QPM(l) (eagl_prof_mark ? eagl_prof_mark(l) : (void)0)
#else
#define QPM(l) ((void)0)
#endif

static EaglSquadWorld W;
#ifdef GERA_LOG
void (*eagl_squad_ray_why)(const float a[3], const float b[3], char *out, int n);
#endif
static EaglNode *g_node;
static int g_nnode;
/* the map: group CRC -> three record lists (by type), in registration order */
typedef struct {
    uint32_t crc;
    int *l[3];
    int n[3], cap[3];
} Group;
static Group *g_grp;
static int g_ngrp, g_capgrp;

static void squad_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void squad_log(const char *fmt, ...) {
    if (!W.log) return;
    char b[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    W.log(b);
}
static float frand(float lo, float hi) {
    uint32_t r = W.rnd ? W.rnd(W.ctx) : 0;
    return (hi - lo) * (float)(int32_t)(r & 0x7fffffffu) * 4.656612873e-10f + lo;
}
static Group *squad_group(uint32_t crc, int make) { /* (creates the entry) */
    for (int i = 0; i < g_ngrp; i++)
        if (g_grp[i].crc == crc) return &g_grp[i];
    if (!make) return NULL;
    if (g_ngrp == g_capgrp) {
        g_capgrp = g_capgrp ? g_capgrp * 2 : 64;
        g_grp = realloc(g_grp, (size_t)g_capgrp * sizeof(Group));
    }
    Group *g = &g_grp[g_ngrp++];
    memset(g, 0, sizeof(*g));
    g->crc = crc;
    return g;
}
static int list_n(int32_t crc, int type) {
    const Group *g = squad_group((uint32_t)crc, 0);
    return g ? g->n[type] : 0;
}
static EaglNode *list_at(int32_t crc, int type, int k) {
    return &g_node[squad_group((uint32_t)crc, 0)->l[type][k]];
}
int eagl_nodes_count(uint32_t crc, int type) {
    return type >= 0 && type < 3 ? list_n((int32_t)crc, type) : 0;
}
EaglNode *eagl_nodes_at(uint32_t crc, int type, int k) {
    return k >= 0 && k < eagl_nodes_count(crc, type) ? list_at((int32_t)crc, type, k) : NULL;
}
EaglNode *eagl_nodes_named(const char *name) {
    for (int i = 0; name && i < g_nnode; i++)
        if (g_node[i].name && !strcmp(g_node[i].name, name)) return &g_node[i];
    return NULL;
}

void eagl_squads_level(const Bpd *b, const EaglSquadWorld *w) {
    W = *w;
    eagl_bonus_reset();
    for (int i = 0; i < g_ngrp; i++)
        for (int t = 0; t < 3; t++) free(g_grp[i].l[t]);
    free(g_grp);
    g_grp = NULL;
    g_ngrp = g_capgrp = 0;
    free(g_node);
    g_node = NULL;
    g_nnode = 0;
    int cap = 0, cnt[3] = { 0, 0, 0 };
    for (uint32_t i = 0; b && i < b->nobj; i++) {
        const BpdObject *o = &b->obj[i];
        int type = !strcmp(o->cls, "NavNode")                                                 ? 0
                   : !strcmp(o->cls, "PeekNode")                                              ? 1
                   : (!strcmp(o->cls, "VehicleNode") || !strcmp(o->cls, "VehicleGroundNode")) ? 2
                                                                                              : -1;
        if (type < 0) continue;
        if (g_nnode == cap) {
            cap = cap ? cap * 2 : 256;
            g_node = realloc(g_node, (size_t)cap * sizeof(EaglNode));
        }
        EaglNode *n = &g_node[g_nnode];
        memset(n, 0, sizeof(*n));
        uint32_t t;
        const void *v = bpd_field_typed(b, o, "Group", &t);
        uint32_t si = 0;
        if (v) memcpy(&si, v, 4);
        const char *gs = v && si && si < b->nstr ? b->strs[si] : "";
        n->group = eagl_crc32(gs);
        memcpy(n->pos, o->pos, 12);
        if (type == 1) memcpy(n->dir, o->rot + 3, 12); /* the object's direction */
        n->type = type;
        n->state = 1;
        n->name = o->name;
        Group *g = squad_group(n->group, 1);
        if (g->n[type] == g->cap[type]) {
            g->cap[type] = g->cap[type] ? g->cap[type] * 2 : 16;
            g->l[type] = realloc(g->l[type], (size_t)g->cap[type] * sizeof(int));
        }
        g->l[type][g->n[type]++] = g_nnode;
        g_nnode++;
        cnt[type]++;
    }
    squad_log("squad nodes: %d NavNode, %d PeekNode, %d vehicle nodes in %d groups", cnt[0], cnt[1], cnt[2], g_ngrp);
}
int eagl_squads_node_count(void) {
    return g_nnode;
}
/* (TweakableExplodingMech's TurnOffNodeGroup): every record of the group in its three lists (the
 * iterators create the map entry) gets +0x34 = 0, off for the node queries */
int eagl_nodes_group_off(uint32_t crc) {
    Group *g = squad_group(crc, 1);
    int n = 0;
    for (int t = 0; g && t < 3; t++)
        for (int k = 0; k < g->n[t]; k++) {
            g_node[g->l[t][k]].state = 0;
            n++;
        }
    return n;
}

/* ---------------------------------------------------------------- the containers */
static void set_init(EaglNodeSet *s, int type) { /* (A) / (B) */
    memset(s, 0, sizeof(*s));
    s->type = type;
    s->cap = type == 1 ? 0x20 : EAGL_NODESET_MAX;
    s->acc = frand(0.0f, 1.0f);
    for (int i = 0; i < EAGL_NODESET_MAX; i++) { /* the entries' cover (and peek) 3 */
        memset(s->e[i].cov, 3, sizeof(s->e[i].cov));
        s->e[i].w = 1.0f;
        s->e[i].on_net = 1;
        memset(s->e[i].pk, 3, sizeof(s->e[i].pk));
    }
}
/* the scan (begin, next, the next group with records): (g, k) over g < hw */
static int scan_seek(const EaglSquadAI *q, const EaglNodeSet *s, int g) {
    for (; g < q->hw; g++)
        if (list_n(q->groups[g], s->type) > 0) return g;
    return -1;
}
static void scan_begin(const EaglSquadAI *q, EaglNodeSet *s) {
    int g = scan_seek(q, s, 0);
    if (g < 0) {
        s->scan_g = q->hw - 1;
        s->scan_k = q->hw > 0 ? list_n(q->groups[q->hw - 1], s->type) : 0;
    } else {
        s->scan_g = g;
        s->scan_k = 0;
    }
}
static int scan_end(const EaglSquadAI *q, const EaglNodeSet *s) {
    return q->hw <= 0 || s->scan_g >= q->hw ||
           (s->scan_g == q->hw - 1 && s->scan_k >= list_n(q->groups[q->hw - 1], s->type));
}
static void scan_next(const EaglSquadAI *q, EaglNodeSet *s) {
    s->scan_k++;
    if (s->scan_k < list_n(q->groups[s->scan_g], s->type)) return;
    int g = scan_seek(q, s, s->scan_g + 1);
    if (g < 0) {
        s->scan_g = q->hw - 1;
        s->scan_k = list_n(q->groups[q->hw - 1], s->type);
    } else {
        s->scan_g = g;
        s->scan_k = 0;
    }
}
static int in_groups(const EaglSquadAI *q, const EaglNode *n) {
    for (int i = 0; i < q->hw; i++)
        if ((int32_t)n->group == q->groups[i]) return 1;
    return 0;
}
static void prune(EaglSquadAI *q, EaglNodeSet *s) {
    int i = 0;
    while (i < s->n) {
        if (in_groups(q, s->e[i].n)) {
            i++;
            continue;
        }
        /* the following entries move down one (record, cover, slot, d2, w, on_net and B's peek); the last slot keeps
         * its data */
        memmove(&s->e[i], &s->e[i + 1], (size_t)(s->n - i - 1) * sizeof(EaglNodeEnt));
        s->n--;
    }
}
static void snap(EaglNode *n) {
    if (n->snapped || n->type == 2) return;
    float z;
    /* a ray from 1 above to 2 below (layer 0xff); a hit more than 1 cm off moves the node onto it */
    if (W.ground && W.ground(n->pos[0], n->pos[1], n->pos[2] + 1.0f, n->pos[2] - 2.0f, &z)) {
        float d = n->pos[2] + 1.0f - z;
        if (d > 1.01f || d < 0.99f) n->pos[2] -= d - 1.0f;
        n->snapped = 1;
        return;
    }
    n->snapped = 0;
}
static int ray(const float a[3], const float b[3], float *dist) {
    if (!dist && W.blocked) return W.blocked(W.ctx, a, b) != 0; /* (no distance wanted: the first hit is enough) */
    if (W.ray) return W.ray(W.ctx, a, b, dist);
    if (dist) {
        float d[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] };
        *dist = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    }
    return 0;
}
/* clear (1) or blocked (0); from the node at height h, l along
 * normalize(v.y, -v.x, 0) to eye. The cover rays pass the eye itself as v, the peek rays the PeekNode's
 * direction (record: +0x40) */
static int cover_ray(const EaglNode *n, const float v[3], const float eye[3], float h, float l, float *dist) {
    float x = v[1] - v[2] * 0.0f, y = v[2] * 0.0f - v[0], z = v[0] * 0.0f - v[1] * 0.0f;
    float len = sqrtf(x * x + y * y + z * z);
    if (len != 0.0f) {
        float k = 1.0f / len;
        x *= k;
        y *= k;
        z *= k;
    }
    float a[3] = { n->pos[0] + x * l, n->pos[1] + y * l, n->pos[2] + z * l + h };
    return 1 - (ray(a, eye, dist) != 0);
}
/* entry: A cover, B peek */
static void ent_reset(const EaglNodeSet *s, EaglNodeEnt *e) {
    if (s->type == 1)
        memset(e->pk, 3, sizeof(e->pk));
    else
        memset(e->cov, 3, sizeof(e->cov));
}
static int next_used(const EaglEncTable *t, EaglNodeEnt *e, int peek) { /* the slot walk of */
    int k = 0;
    e->slot = e->slot + 1 > 14 ? 0 : e->slot + 1;
    while (!eagl_percept_enc_used(t, e->slot)) { /* squad */
        if (peek)
            memset(e->pk[e->slot], 3, sizeof(e->pk[e->slot]));
        else
            e->cov[e->slot][0] = e->cov[e->slot][1] = 3;
        e->slot = e->slot + 1 > 14 ? 0 : e->slot + 1;
        if (++k > 15) return 0; /* (the engine would loop forever) */
    }
    return 1;
}
static void cover(EaglSquadAI *q, const EaglNodeSet *s, EaglNodeEnt *e) {
    const EaglEncTable *t = q->enc;
    if (!t || t->used == 0) {
        ent_reset(s, e);
        return;
    } /* squad; else entry */
    if (!next_used(t, e, 0)) return;
    const float *eye = t->e[e->slot].eye; /* squad: entry +0x20 */
    e->cov[e->slot][0] = e->cov[e->slot][1] = 3;
    float d = 0.0f;
    int c3 = cover_ray(e->n, eye, eye, 1.7f, 0.5f, NULL), c4 = cover_ray(e->n, eye, eye, 1.7f, -0.5f, NULL);
    int c5 = cover_ray(e->n, eye, eye, 1.0f, 0.5f, &d), c6 = cover_ray(e->n, eye, eye, 1.0f, -0.5f, &d);
    int st = c3 == c4 ? (c3 != 0) + 1 : 3, cr;
    if (c5 == c6)
        cr = c5 == 0 ? (d >= 2.6f ? 1 : 0) : 2;
    else
        cr = 3;
    e->cov[e->slot][0] = (uint8_t)st;
    e->cov[e->slot][1] = (uint8_t)cr;
#ifdef GERA_LOG
    if (eagl_squad_ray_why && q->name && strstr(q->name, "GB_Enc") && (c3 == 0 || c4 == 0 || c5 == 0 || c6 == 0)) {
        static unsigned nlog;
        if (nlog < 4000 && (++nlog <= 300 || nlog % 4 == 0)) {
            squad_log(
                "cover rays %s node %s (%.2f %.2f %.2f) slot %d eye (%.2f %.2f %.2f): st %d cr %d (1.7 +-0.5: %s %s, 1.0 +-0.5: %s %s, d %.2f)",
                q->name, e->n->name ? e->n->name : "?", e->n->pos[0], e->n->pos[1], e->n->pos[2], e->slot, eye[0],
                eye[1], eye[2], st, cr, c3 ? "clear" : "BLOCKED", c4 ? "clear" : "BLOCKED", c5 ? "clear" : "BLOCKED",
                c6 ? "clear" : "BLOCKED", d);
            const float hl[4][2] = { { 1.7f, 0.5f }, { 1.7f, -0.5f }, { 1.0f, 0.5f }, { 1.0f, -0.5f } };
            const int cs[4] = { c3, c4, c5, c6 };
            for (int i = 0; i < 4; i++)
                if (!cs[i]) {
                    float x = eye[1], y = -eye[0], len = sqrtf(x * x + y * y);
                    if (len != 0.0f) {
                        x /= len;
                        y /= len;
                    }
                    float a[3] = { e->n->pos[0] + x * hl[i][1], e->n->pos[1] + y * hl[i][1], e->n->pos[2] + hl[i][0] };
                    char why[400];
                    why[0] = 0;
                    eagl_squad_ray_why(a, eye, why, sizeof why);
                    squad_log("  ray %.1f %+.1f from (%.2f %.2f %.2f): %s", hl[i][0], hl[i][1], a[0], a[1], a[2], why);
                }
        }
    }
#endif
}
/* (B's) after the cover: the next used slot again (the walk continues from the cover's slot), then four
 * rays from the lean-out points 1 m to either side of the PeekNode's direction, at 1.7 and 1.0: {standing, crouched}
 * x {left (-1), right (+1)} = 2 clear / 1 blocked */
static void peek_rays(EaglSquadAI *q, const EaglNodeSet *s, EaglNodeEnt *e) {
    const EaglEncTable *t = q->enc;
    if (!t || t->used == 0) {
        ent_reset(s, e);
        return;
    } /* entry */
    if (!next_used(t, e, 1)) return;
    const float *eye = t->e[e->slot].eye;
    const float *v = e->n->dir; /* entry -> record: +0x40 */
    e->pk[e->slot][0][0] = (uint8_t)((cover_ray(e->n, v, eye, 1.7f, -1.0f, NULL) != 0) + 1);
    e->pk[e->slot][0][1] = (uint8_t)((cover_ray(e->n, v, eye, 1.7f, 1.0f, NULL) != 0) + 1);
    e->pk[e->slot][1][0] = (uint8_t)((cover_ray(e->n, v, eye, 1.0f, -1.0f, NULL) != 0) + 1);
    e->pk[e->slot][1][1] = (uint8_t)((cover_ray(e->n, v, eye, 1.0f, 1.0f, NULL) != 0) + 1);
}
static void evaluate(EaglSquadAI *q, EaglNodeSet *s, EaglNodeEnt *e) { /* A, B */
    QPM("script: AI: squad nodes: snap and nav net");
    snap(e->n);
    if (e->n->type == 2)
        e->on_net = 1;
    else
        e->on_net = e->n->snapped && W.nav && eagl_path_on_net(W.nav, e->n->pos);
    QPM("script: AI: squad nodes: cover rays");
    cover(q, s, e);
    QPM("script: AI: squad nodes: peek rays");
    if (s->type == 1) peek_rays(q, s, e);
    QPM("script: AI: squad nodes: the rest");
}
EaglNodeEnt *eagl_nodeset_find(EaglNodeSet *s, const EaglNode *n) {
    for (int i = 0; i < s->n; i++)
        if (s->e[i].n == n) return &s->e[i];
    return NULL;
}
static void take(EaglSquadAI *q, EaglNodeSet *s, EaglNode *n) {
    float d[3] = { q->center[0] - n->pos[0], q->center[1] - n->pos[1], q->center[2] - n->pos[2] };
    float d2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2]; /* squad */
    EaglNodeEnt *e = eagl_nodeset_find(s, n);
    if (!e) {
        if (s->n < s->cap)
            e = &s->e[s->n++]; /* 0x40 / 0x20 */
        else {                 /* the farthest beyond d2 */
            float far = d2;
            for (int i = 0; i < s->n; i++)
                if (far < s->e[i].d2) {
                    e = &s->e[i];
                    far = s->e[i].d2;
                }
            if (!e) return;
        }
    }
    e->n = n;
    e->d2 = d2;
    evaluate(q, s, e);
}
static float rate(const EaglNodeSet *s) { /* A (16), B (12) */
    int top = s->type == 1 ? 12 : 16;
    int c = s->n < 9 ? 8 : s->n < top ? s->n : top;
    return (float)c * 0.02f;
}
static void set_update(EaglSquadAI *q, EaglNodeSet *s) {
    if (!s->active) return;
    QPM("script: AI: squad nodes: prune");
    prune(q, s);
    QPM("script: AI: squad nodes: the rest");
    s->acc += rate(s);
    if (!(s->acc > 1.0f)) return;
    for (;;) {
        if (scan_end(q, s)) { /* wrap */
            scan_begin(q, s);
            if (scan_end(q, s)) {
                s->acc = 0.0f;
                return;
            }
        }
        take(q, s, list_at(q->groups[s->scan_g], s->type, s->scan_k));
        scan_next(q, s);
        s->acc -= 1.0f;
        if (s->acc <= 1.0f) return;
    }
}
static void set_restart(EaglSquadAI *q, EaglNodeSet *s) {
    if (q->active) scan_begin(q, s);
}

/* ---------------------------------------------------------------- the squad */
void eagl_squad_init(EaglSquadAI *q, uint32_t crc, const char *name) {
    memset(q, 0, sizeof(*q));
    q->crc = crc;
    q->name = name;
    for (int i = 0; i < 10; i++) q->groups[i] = -1;
}
void eagl_squad_starting_groups(EaglSquadAI *q, const char *const names[10]) {
    uint32_t empty = eagl_crc32("");
    q->ngroups = 0;
    q->hw = 0;
    for (int k = 0; k < 10; k++) {
        uint32_t c = eagl_crc32(names[k] ? names[k] : "");
        if (c == empty) {
            q->groups[k] = -1;
            continue;
        }
        q->groups[k] = (int32_t)c;
        q->ngroups++;
        q->hw = k + 1;
    }
    if (q->ngroups)
        squad_log("squad %s: %d starting node groups (%s ...)", q->name, q->ngroups, names[0] ? names[0] : "");
}
void eagl_squad_set_groups(EaglSquadAI *q, const uint32_t *g, int n) {
    if (n > 10) n = 10;
    for (int i = 0; i < n; i++) q->groups[i] = (int32_t)g[i];
    q->ngroups = q->hw = n;
    /* both containers' */
    set_restart(q, &q->nav);
    set_restart(q, &q->peek);
    squad_log("squad %s: %d node groups", q->name, n);
}
static int same_groups(const EaglSquadAI *q, const uint32_t *g, int n) {
    if (q->ngroups != n) return 0;
    for (int i = 0; i < n; i++)
        if (q->groups[i] != (int32_t)g[i]) return 0;
    return 1;
}
void eagl_squad_attack_and_take(EaglSquadAI *q, const uint32_t *g, int n, int adv) {
    if (n > 10) n = 10;
    if (same_groups(q, g, n)) return;
    eagl_squad_set_groups(q, g, n);
    if (q->active) {
        prune(q, &q->nav);
        prune(q, &q->peek);
    } /* on both containers */
    q->mode = adv == 1 ? 0x27 : 0x28 + (adv != 0);
    /* with the squad active: ForceBehavior with 0x993d3dc5 (Attack_GroupFireAndAdvance) to each member (the node set's
     * member list, in joining order) */
    if (q->active) {
        squad_log("squad %s: advancing %d: ForceBehavior Attack_GroupFireAndAdvance to %d members", q->name, adv,
                  q->nmem);
        for (int i = 0; i < q->nmem; i++)
            if (W.force) W.force(W.ctx, q->mem[i], 0x993d3dc5u);
    }
}
void eagl_squad_add(EaglSquadAI *q, EaglAgent *a) {
    if (!q->active) {
        /* then (each draws its random start); a vehicle AI joining first (itself;
         * NPC AIs 0) makes container A hold the VehicleNodes (+0x321c = 1, +0x10 +8 = 2) */
        set_init(&q->nav, 0);
        if (a && a->kind == 3) q->nav.type = 2;
        set_init(&q->peek, 1);
        /* both */
        q->nav.active = 1;
        q->peek.active = 1;
        scan_begin(q, &q->nav);
        scan_begin(q, &q->peek);
        q->active = 1;
    }
    if (!q->enc && a) q->enc = a->enc;
    if (q->nmem < 32) q->mem[q->nmem++] = a;
}
void eagl_squad_remove(EaglSquadAI *q, EaglAgent *a) {
    for (int i = 0; i < q->nmem; i++)
        if (q->mem[i] == a) {
            memmove(q->mem + i, q->mem + i + 1, (size_t)(--q->nmem - i) * sizeof(q->mem[0]));
            return;
        }
}
void eagl_squad_update(EaglSquadAI *q) { /* (the node part) */
    if (!q->active || q->nmem == 0) return;
    float c[3] = { 0, 0, 0 };
    for (int i = 0; i < q->nmem; i++)
        for (int k = 0; k < 3; k++) c[k] += q->mem[i]->pos[k];
    float r = 1.0f / (float)q->nmem;
    for (int k = 0; k < 3; k++) q->center[k] = r * c[k];
    set_update(q, &q->nav);  /* container A */
    set_update(q, &q->peek); /* container B */
}

/* ---------------------------------------------------------------- queries */
void eagl_nodeq_reset(EaglNodeQuery *q) {
    q->nf = 0;
    q->ns = 0;
}
void eagl_nodeq_filter(EaglNodeQuery *q, EaglNodeFilterFn fn, const void *ctx) {
    if (q->nf < 10) {
        q->f[q->nf].fn = fn;
        q->f[q->nf].ctx = ctx;
        q->nf++;
    }
}
void eagl_nodeq_score(EaglNodeQuery *q, EaglNodeScoreFn fn, const void *ctx, float w) {
    if (q->ns < 10) {
        q->s[q->ns].fn = fn;
        q->s[q->ns].ctx = ctx;
        q->w[q->ns] = w;
        q->ns++;
    }
}
int eagl_node_valid(const EaglNodeEnt *e) {
    return e->n->type == 2 ? 1 : e->on_net;
}
int eagl_nodeq_passes(const EaglNodeQuery *q, const EaglNodeEnt *e) {
    if (!eagl_node_valid(e)) return 0;
    for (int i = 0; i < q->nf; i++)
        if (!q->f[i].fn(q->f[i].ctx, e)) return 0;
    return 1;
}
EaglNodeEnt *eagl_nodeq_pick(const EaglNodeQuery *q, EaglNodeSet *s) {
    EaglNodeEnt *best = NULL;
    float bs = 0.0f;
    for (int i = 0; i < s->n; i++) {
        EaglNodeEnt *e = &s->e[i];
        if (!eagl_nodeq_passes(q, e)) continue;
        if (q->ns < 1) return e;
        /* the scorer's result unrounded (x87), x w, + sum, rounded to float: one rounding per scorer;
         * the weights' sum in SSE */
        float sum = 0.0f, wsum = 0.0f;
        for (int k = 0; k < q->ns; k++) {
            double v = q->s[k].fn(q->s[k].ctx, e);
            sum = (float)(v * (double)q->w[k] + (double)sum);
            wsum += q->w[k];
        }
        if (!best || bs < sum / wsum) {
            best = e;
            bs = sum / wsum;
        }
    }
    return best;
}
int eagl_node_cover(const EaglNodeEnt *e, int side, int slot, int stance) {
    if (slot < 0 || slot > 14) return 3; /* (the engine reads outside the table) */
    int v = e->cov[slot][side];
    if (!stance && v == 0) return 1;
    return v;
}
void eagl_node_claim(EaglNodeEnt **slot, EaglNodeEnt *e) {
    if (*slot && (*slot)->n && (*slot)->n->state != 0) (*slot)->n->state = 1;
    *slot = e;
    if (e) e->n->state = 2;
}
int eagl_nq_claim(const void *ctx, const EaglNodeEnt *e) {
    const EaglNqClaim *c = ctx;
    int st = e->n->state;
    return (st != 2 || *c->claimed == e) && st != 0;
}
static double dxyz87(const float a[3], const float p[3]) { /* sqrt((dz^2 + dy^2) + dx^2), x87 */
    double x = (double)a[0] - p[0], y = (double)a[1] - p[1], z = (double)a[2] - p[2];
    return sqrt((z * z + y * y) + x * x);
}
/* another agent within the spacing (its float +8 against the unrounded d2) -> 0.1; else as */
double eagl_nq_spacing(const void *ctx, const EaglNodeEnt *e) {
    const EaglNqSpacing *c = ctx;
    for (const EaglAgent *a = eagl_percept_agents(); a; a = a->next)
        if (a != c->me && (double)c->spacing2 > dist2_x87(a->pos, e->n->pos)) return 0.1f;
    double d = dist2_x87(c->me->pos, e->n->pos);
    float m = 0.1f;
    if (!(0.0 >= d)) m = (float)d; /* (a NaN takes it; d stays unrounded) */
    float v = 2500.0f - m;
    if (!(v > 0.0f)) v = 0.0f;
    return (double)v * (double)0.0004f; /* (x87; the pick rounds) */
}
/* (made; CAlertStandBehavior's scorer): d2 to the AI's position (x87) stored as a float, 0.1 unless > 0; (2500 - d2) in
 * SSE floats, clamped at 0; x 0.0004 on the x87 */
double eagl_nq_near(const void *ctx, const EaglNodeEnt *e) {
    const EaglNqNear *c = ctx;
    double d = dist2_x87(c->me->pos, e->n->pos);
    float m = 0.1f;
    if (!(0.0 >= d)) m = (float)d; /* (a NaN takes it) */
    float v = 2500.0f - m;
    if (!(v > 0.0f)) v = 0.0f;
    return (double)v * (double)0.0004f; /* (unrounded: the pick multiplies it on the x87) */
}
int eagl_nq_not_toward(const void *ctx, const EaglNodeEnt *e) {
    const EaglNqToward *c = ctx;
    const float *p = e->n->pos;
    float t[3] = { c->target[0] - p[0], c->target[1] - p[1], c->target[2] - p[2] };
    float m[3] = { c->me[0] - p[0], c->me[1] - p[1], c->me[2] - p[2] };
    if (0.0f < m[0] * t[0] + m[1] * t[1] + m[2] * t[2] &&
        t[0] * t[0] + t[1] * t[1] + t[2] * t[2] <= m[0] * m[0] + m[1] * m[1] + m[2] * m[2])
        return 0;
    return 1;
}
int eagl_nq_cover(const void *ctx, const EaglNodeEnt *e) {
    const EaglNqCover *c = ctx;
    if (eagl_node_cover(e, 0, c->slot, 0) == 1 && eagl_node_cover(e, 1, c->slot, 0) == 1) return 1;
    return eagl_node_cover(e, 1, c->slot, 1) == 0;
}
/* ---------------------------------------------------------------- the firing behaviours' parts */
int eagl_nq_cover_any(const void *ctx, const EaglNodeEnt *e) { /* (sets the object's +9 / +0xa) */
    const EaglNqCoverAny *c = ctx;
    int c0 = eagl_node_cover(e, 0, c->slot, 0) == 2;
    int c1 = c->both && eagl_node_cover(e, 1, c->slot, 0) == 2;
    return c0 || c1;
}
int eagl_nq_not_claimed(const void *ctx, const EaglNodeEnt *e) {
    const EaglNqNotClaimed *c = ctx;
    return *c->claimed != e;
}
int eagl_nq_parallel(const void *ctx, const EaglNodeEnt *e) {
    const EaglNqParallel *c = ctx;
    const float *f = c->me->fwd, *m = c->me->pos, *p = e->n->pos; /* AI: +0x40 forward, +0x10 position */
    float x = p[0] - m[0], y = p[1] - m[1], z = p[2] - m[2];
    float l = (float)sqrt(((double)z * z + (double)y * y) + (double)x * x); /* x87: (z^2 + y^2) + x^2, the root rounded to float */
    if (l != 0.0f) {
        float k = 1.0f / l;
        x *= k;
        y *= k;
        z *= k;
    }
    float d = x * f[0] + y * f[1] + z * f[2];
    return d < 0.7071f && -0.7071f < d;
}
int eagl_nq_retreat(const void *ctx, const EaglNodeEnt *e) {
    const EaglNqRetreat *c = ctx;
    const float *f = c->me->fwd, *m = c->me->pos, *p = e->n->pos;
    float v[3] = { p[0] - m[0], p[1] - m[1], p[2] - m[2] };
    /* normalised in place; x87 (x^2 + y^2) + z^2, the root, the zero test unrounded, 1 / (float)l in SSE */
    double ll = sqrt(((double)v[0] * v[0] + (double)v[1] * v[1]) + (double)v[2] * v[2]);
    if (ll != 0.0) {
        float k = 1.0f / (float)ll;
        v[0] *= k;
        v[1] *= k;
        v[2] *= k;
    }
    return v[0] * f[0] + v[1] * f[1] + v[2] * f[2] < -0.7071f;
}
double eagl_nq_spacing_range(const void *ctx, const EaglNodeEnt *e) {
    const EaglNqSpacingRange *c = ctx;
    for (const EaglAgent *a = eagl_percept_agents(); a; a = a->next) /* the AI list */
        /* unrounded */
        if (a != c->me && (double)c->spacing2 > dist2_x87(a->pos, e->n->pos)) return 0.1f;
    double dd = dxyz87(c->me->pos, e->n->pos); /* (the float stored; dd stays unrounded) */
    float d = (float)dd;
    if ((double)c->r < dd) {                                      /* (against the unrounded value) */
        float w = c->r * 2.0f, v = ((c->r + w) - d) * (1.0f / w);
        return 0.1f < v ? v : 0.1f;
    }
    d = d / c->r;
    return d > 0.1f ? d : 0.1f; /* (a NaN gives 0.1) */
}
double eagl_nq_pref_range(const void *ctx, const EaglNodeEnt *e) {
    const EaglNqPrefRange *c = ctx;
    /* the target's last known position */
    const float *t = c->target, *p = e->n->pos;
    float dx = t[0] - p[0], dy = t[1] - p[1]; /* (x87, stored as floats) */
    double dz = (double)t[2] - p[2];          /* (kept on the stack) */
    double dd = sqrt((dz * dz + (double)dy * dy) + (double)dx * dx);
    float v = 0.1f;
    if (!(0.0 >= dd)) v = (float)dd; /* (a NaN takes it) */
    if (v <= c->r) return v / c->r;
    float w = c->r * 2.0f, u = ((c->r + w) - v) * (1.0f / w);
    return 0.1f < u ? u : 0.1f;
}
double eagl_nq_away(const void *ctx, const EaglNodeEnt *e) {
    const EaglNqAway *c = ctx;
    float d = dist2_3d(e->n->pos, c->c);                    /* SSE: (dx^2 + dy^2) + dz^2 */
    if (c->r2 <= d) return 1.0f;                            /* (a NaN goes on) */
    return (double)d / c->r2 * (double)0.9f + (double)0.1f; /* x87:, unrounded */
}

/* ---------------------------------------------------------------- the Peek behaviours' parts */
int eagl_nq_range(const void *ctx, const EaglNodeEnt *e) { /* (SSE floats) */
    const EaglNqRange *c = ctx;
    const float *p = e->n->pos;
    float y = p[1] - c->t[1], x = p[0] - c->t[0], z = p[2] - c->t[2];
    float d2 = x * x + y * y + z * z;
    return c->r2min < d2 && d2 < c->r2max;
}
int eagl_nq_far(const void *ctx, const EaglNodeEnt *e) {
    const EaglNqFar *c = ctx;
    const float *p = e->n->pos;
    float x = p[0] - c->t[0], y = p[1] - c->t[1], z = p[2] - c->t[2];
    float d2 = x * x + y * y + z * z;
    return c->r2 < d2; /* (r2 <= d2 && d2 != r2) */
}
int eagl_node_peek_faces(const EaglNodeEnt *e, const EaglAgent *me) {
    float t[3];
    if (!eagl_percept_last_known(me, t)) memset(t, 0, sizeof(t)); /* AI */
    const float *p = e->n->pos, *v = e->n->dir;                   /* entry */
    t[0] = t[0] - p[0];
    t[1] = t[1] - p[1];
    t[2] = t[2] - p[2];
    float x = v[0], y = v[1], z = v[2];
    float l = (float)sqrt(((double)t[2] * t[2] + (double)t[1] * t[1]) + (double)t[0] * t[0]); /* x87, rounded to float */
    if (l != 0.0f) {
        l = 1.0f / l;
        t[0] = l * t[0];
        t[1] = t[1] * l;
        t[2] = t[2] * l;
    }
    float m = (float)sqrt(((double)z * z + (double)y * y) + (double)x * x);
    if (m != 0.0f) {
        m = 1.0f / m;
        x = m * x;
        y = y * m;
        z = z * m;
    }
    return !(x * t[0] + y * t[1] + z * t[2] < 0.9397f);
}
int eagl_node_peek(const EaglNodeEnt *e, int slot, int *stance, int *dir) {
    int st;
    if (eagl_node_cover(e, 0, slot, 0) == 2) {
        if (eagl_node_cover(e, 1, slot, 0) == 2) return 0;
        st = 1;
    } else
        st = 0;
    if (slot < 0 || slot > 14) return 0; /* (the engine reads outside the table) */
    for (int d = 0; d < 2; d++)
        if (e->pk[slot][st][d] == 2) {
            if (stance) *stance = st;
            if (dir) *dir = d;
            return 1;
        }
    return 0;
}
int eagl_nq_peek_facing(const void *ctx, const EaglNodeEnt *e) {
    return eagl_node_peek_faces(e, ((const EaglNqPeekFacing *)ctx)->me);
}
int eagl_nq_peek_slot(const void *ctx, const EaglNodeEnt *e) {
    return eagl_node_peek(e, ((const EaglNqPeekSlot *)ctx)->slot, NULL, NULL);
}
int eagl_nq_popup(const void *ctx, const EaglNodeEnt *e) {
    int slot = ((const EaglNqPopUp *)ctx)->slot;
    return eagl_node_cover(e, 1, slot, 1) == 0 && eagl_node_cover(e, 0, slot, 0) == 2;
}

static void set_describe(const EaglNodeSet *s, const char *what, void (*log)(const char *line)) {
    char b[256];
    snprintf(b, sizeof(b), "   %s: %d nodes (scan %d/%d, acc %.2f)", what, s->n, s->scan_g, s->scan_k, s->acc);
    log(b);
    for (int i = 0; i < s->n; i++) {
        const EaglNodeEnt *e = &s->e[i];
        char cv[96];
        int k = 0;
        for (int t = 0; t < 4 && k < 80; t++) {
            k += snprintf(cv + k, sizeof(cv) - k, "%d%d", e->cov[t][0], e->cov[t][1]);
            if (s->type == 1)
                k += snprintf(cv + k, sizeof(cv) - k, "/%d%d%d%d", e->pk[t][0][0], e->pk[t][0][1], e->pk[t][1][0],
                              e->pk[t][1][1]);
            k += snprintf(cv + k, sizeof(cv) - k, " ");
        }
        snprintf(b, sizeof(b), "    %s state %d net %d d %.1f cover %s", e->n->name, e->n->state, e->on_net,
                 sqrtf(e->d2), cv);
        log(b);
    }
}
void eagl_squad_describe(const EaglSquadAI *q, void (*log)(const char *line)) {
    char b[256];
    snprintf(b, sizeof(b), "  squad %s: %d groups, %s, %d members, centre (%.2f %.2f %.2f)", q->name, q->ngroups,
             q->active ? "active" : "inactive", q->nmem, q->center[0], q->center[1], q->center[2]);
    log(b);
    set_describe(&q->nav, "NavNodes", log);
    set_describe(&q->peek, "PeekNodes", log);
}

/* ---------------------------------------------------------------- the GEARS bonus effects
 * A miniboss's NPCMutator (type 2) puts itself on its squad's list (BonusEffect 1: squad +0x54)
 * or on its squad's encounter's (BonusEffect 2: squad +0x50 -> +0x5b4). The sums are rebuilt from the lists
 * every frame (squad: 1 + each, encounter: 0 + each, x87 adds stored as floats, in list order) and
 * again right after a removal. GERA sums the lists when they are read: the same values, except
 * during the frame a miniboss is created (the original's sums take it from the next rebuild; nothing damages or steps
 * an NPC between). */
typedef struct {
    int kind;
    const void *key;
    const void *owner;
    float armor, aggr, dmg;
} BonusEnt;
static BonusEnt g_be[64];
static int g_nbe;
void eagl_bonus_reset(void) {
    g_nbe = 0;
}
static const void *bonus_owner_key(const EaglSquadAI *q, int kind) {
    return kind == 1 ? (const void *)q : (const void *)q->enc;
}
void eagl_bonus_add(EaglSquadAI *q, int kind, const void *owner, float armor, float aggr, float dmg) {
    if (!q || (kind != 1 && kind != 2) || g_nbe >= 64) return;
    if (kind == 2 && !q->enc) return;
    g_be[g_nbe++] =
        (BonusEnt){ kind, bonus_owner_key(q, kind), owner, armor, aggr, dmg }; /* appended at the list's end */
}
int eagl_bonus_remove(EaglSquadAI *q, int kind, const void *owner) {
    if (!q || (kind != 1 && kind != 2)) return 0;
    const void *k = bonus_owner_key(q, kind);
    for (int i = 0; i < g_nbe; i++) {
        if (g_be[i].kind != kind || g_be[i].key != k || g_be[i].owner != owner) continue;
        memmove(g_be + i, g_be + i + 1, (size_t)(--g_nbe - i) * sizeof(g_be[0]));
        return 1;
    }
    return 0;
}
/* the consumers (encounter + squad) return the x87 sum unrounded: a double here */
static double bonus_sum(const EaglSquadAI *q, int which) {
    float e = 0.0f, s = 1.0f; /* encounter / squad */
    for (int i = 0; i < g_nbe; i++) {
        const BonusEnt *b = &g_be[i];
        float v = which == 0 ? b->armor : which == 1 ? b->dmg : b->aggr;
        if (b->kind == 2 && q && q->enc && b->key == q->enc)
            e = e + v;
        else if (b->kind == 1 && b->key == q)
            s = s + v;
    }
    return (double)e + (double)s;
}
double eagl_bonus_armor(const EaglSquadAI *q) {
    return bonus_sum(q, 0);
} /* encounter +0x5b8 + squad +0x58 */
double eagl_bonus_damage(const EaglSquadAI *q) {
    return bonus_sum(q, 1);
} /* +0x5bc + +0x5c */
double eagl_bonus_aggr(const EaglSquadAI *q) {
    return bonus_sum(q, 2);
} /* +0x5c0 + +0x60 */
/* the squad's list + its encounter's */
int eagl_bonus_count(const EaglSquadAI *q) {
    int n = 0;
    for (int i = 0; i < g_nbe; i++)
        if ((g_be[i].kind == 1 && g_be[i].key == q) || (g_be[i].kind == 2 && q && q->enc && g_be[i].key == q->enc)) n++;
    return n;
}

/* the level's teardown: the squads and the nodes, the bonus entities; every static of the level's
 * as at the process start (eagl_reset.h) */
#define EAGL_SQUADS_LEVEL_FREE_INIT(X) X(g_nbe) X(g_be) X(W) X(g_ngrp) X(g_grp) X(g_capgrp) X(g_node) X(g_nnode)
#define EAGL_SQUADS_LEVEL_FREE_ZERO(X)
LEVEL_STATE(EAGL_SQUADS_LEVEL_FREE_INIT, EAGL_SQUADS_LEVEL_FREE_ZERO)
void eagl_squads_level_free(void) {
    for (int i = 0; i < g_ngrp; i++)
        for (int t = 0; t < 3; t++) free(g_grp[i].l[t]);
    free(g_grp);
    free(g_node);
    level_state_reset();
}
