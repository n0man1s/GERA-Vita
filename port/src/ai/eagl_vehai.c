/* The mechanic AI, second layer: the vehicle AI (see eagl_vehai.h).
 * Original GERA code. */
#include "ai/eagl_vehai.h"
#include "core/eagl_reset.h"
#include "anim/eagl_anim.h"
#include "ai/eagl_percept.h"
#include "ai/eagl_squad.h"
#include "ai/eagl_npcsm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>
#include "core/vecmath.h"
uint32_t eagl_crc32(const char *s);

typedef double XR; /* the x87 at the CRT's 53-bit precision (control word 0x27f) */
static EaglVaiHost H;
static float g_clock; /* the AI clock (seconds): the vehicles' own copy */
#define eagl_vai_clock g_clock
static const Bpd *g_b;
static void vehai_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void vehai_log(const char *fmt, ...) {
    if (!H.log) return;
    char b[384];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    H.log(b);
}
static uint32_t random_u32(void) {
    return H.rand ? H.rand(H.ctx) : 0;
}
static float frand(float lo, float hi) {
    return (hi - lo) * (float)(int32_t)(random_u32() & 0x7fffffffu) * 4.656612873e-10f + lo;
}
static int irand(int lo, int hi) {
    int64_t r = random_u32() & 0x7fffffff;
    return (int)(lo + ((r * ((int64_t)hi - lo + 1)) >> 31));
}
/* the shared readers, also taking a missing object (an archetype or animation set that did not resolve) */
static const char *field_str(const BpdObject *o, const char *f) {
    return o ? bpd_get_str(g_b, o, f) : "";
}
static int field_int(const BpdObject *o, const char *f, int d) {
    return o ? bpd_get_int(g_b, o, f, d) : d;
}
static const BpdObject *named(const char *name) {
    if (!name || !name[0]) return NULL;
    return bpd_by_name(g_b, name);
}
/* on the archetype: a float field (0 missing); ints are read as their value */
static float field_number(const BpdObject *a, const char *f) {
    uint32_t t = 0;
    const void *p = a ? bpd_field_typed(g_b, a, f, &t) : NULL;
    if (!p) return 0.0f;
    if (t == 4) {
        float v;
        memcpy(&v, p, 4);
        return v;
    }
    int32_t i;
    memcpy(&i, p, 4);
    return (float)i;
}

/* x87 length ((x^2 + y^2) + z^2), rounded to a float; when not 0, x (1 / length) in SSE */
static float norm3(float v[3]) {
    XR l = (XR)v[0] * v[0] + (XR)v[1] * v[1];
    l += (XR)v[2] * v[2];
    float len = (float)sqrt(l);
    if (len == 0.0f) return 0.0f;
    float i = 1.0f / len;
    v[0] = v[0] * i;
    v[1] = i * v[1];
    v[2] = i * v[2];
    return len;
}
static float dist(const float a[3], const float b[3]) {
    XR x = (XR)a[0] - b[0], y = (XR)a[1] - b[1], z = (XR)a[2] - b[2];
    return (float)sqrt(z * z + (y * y + x * x));
}
/* the CRT acos (see eagl_vehicle.c) */
static long double crt_acos(float x) {
    double d = x;
    if (d > 1.0 || d < -1.0 || d != d) return -NAN;
    if (d == 1.0) return 0.0L;
    if (d == -1.0) return 3.14159265358979323846264338327950288L;
    return atan2l((long double)sqrt((1.0 + d) * (1.0 - d)), (long double)d);
}

/* ---------------------------------------------------------------- quaternions {w, x, y, z} (the engine's layout) */
static void q_mul(float o[4], const float A[4], const float B[4]) { /* A x B */
    float w = B[0] * A[0] - ((B[1] * A[1] + B[2] * A[2]) + B[3] * A[3]);
    float x = ((B[3] * A[2] - B[2] * A[3]) + B[0] * A[1]) + B[1] * A[0];
    float y = ((B[1] * A[3] - B[3] * A[1]) + B[0] * A[2]) + B[2] * A[0];
    float z = ((B[2] * A[1] - B[1] * A[2]) + B[0] * A[3]) + B[3] * A[0];
    o[0] = w;
    o[1] = x;
    o[2] = y;
    o[3] = z;
}
static void q_norm(float q[4]) { /* (x87) */
    long double l = sqrtl((long double)((((XR)q[0] * q[0] + (XR)q[1] * q[1]) + (XR)q[2] * q[2]) + (XR)q[3] * q[3]));
    long double r = 1.0L / l;
    q[1] = (float)(r * q[1]);
    q[2] = (float)(r * q[2]);
    q[3] = (float)(r * q[3]);
    q[0] = (float)(r * q[0]);
}
static void q_euler(float q[4], float a1, float a2, float a3) {
    long double h1 = (long double)a1 * 0.5L, h2 = (long double)a2 * 0.5L, h3 = (long double)a3 * 0.5L;
    float c2 = (float)cosl(h2), c3 = (float)cosl(h3), c1 = (float)cosl(h1);
    float s2 = (float)sinl(h2), s3 = (float)sinl(h3), s1 = (float)sinl(h1);
    float c1c2 = c1 * c2, s1c2 = s1 * c2, s1s2 = s1 * s2, s2c1 = s2 * c1;
    q[1] = s2c1 * c3 - s1c2 * s3;
    q[2] = c1c2 * s3 + s1s2 * c3;
    q[3] = s1c2 * c3 - s2c1 * s3;
    q[0] = s1s2 * s3 + c1c2 * c3;
}
/* the rows of the 3x3 (the engine's matrices: world = x R0 + y R1 + z R2) */
static void q_matrix(const float q[4], float M[16]) {
    float w = q[0], x = q[1], y = q[2], z = q[3];
    M[0] = 1.0f - (z * z * 2.0f + y * y * 2.0f);
    M[1] = y * x * 2.0f - z * w * 2.0f;
    M[2] = y * w * 2.0f + z * x * 2.0f;
    M[3] = 0;
    M[4] = z * w * 2.0f + y * x * 2.0f;
    M[5] = 1.0f - (z * z * 2.0f + x * x * 2.0f);
    M[6] = z * y * 2.0f - w * x * 2.0f;
    M[7] = 0;
    M[8] = z * x * 2.0f - y * w * 2.0f;
    M[9] = w * x * 2.0f + z * y * 2.0f;
    M[10] = 1.0f - (y * y * 2.0f + x * x * 2.0f);
    M[11] = 0;
    M[12] = M[13] = M[14] = 0;
    M[15] = 1;
}
/* the quaternion of a rotation matrix (the inverse of q_matrix) */
static void q_from_matrix(const float M[16], float q[4]) {
    float t = M[0] + M[5] + M[10];
    if (t > 0.0f) {
        float s = sqrtf(t + 1.0f) * 2.0f;
        q[0] = 0.25f * s;
        q[1] = (M[9] - M[6]) / s;
        q[2] = (M[2] - M[8]) / s;
        q[3] = (M[4] - M[1]) / s;
    } else if (M[0] > M[5] && M[0] > M[10]) {
        float s = sqrtf(1.0f + M[0] - M[5] - M[10]) * 2.0f;
        q[0] = (M[9] - M[6]) / s;
        q[1] = 0.25f * s;
        q[2] = (M[1] + M[4]) / s;
        q[3] = (M[2] + M[8]) / s;
    } else if (M[5] > M[10]) {
        float s = sqrtf(1.0f + M[5] - M[0] - M[10]) * 2.0f;
        q[0] = (M[2] - M[8]) / s;
        q[1] = (M[1] + M[4]) / s;
        q[2] = 0.25f * s;
        q[3] = (M[6] + M[9]) / s;
    } else {
        float s = sqrtf(1.0f + M[10] - M[0] - M[5]) * 2.0f;
        q[0] = (M[4] - M[1]) / s;
        q[1] = (M[2] + M[8]) / s;
        q[2] = (M[6] + M[9]) / s;
        q[3] = 0.25f * s;
    }
    q_norm(q);
}
static float q_yaw(const float q[4]) { /* the motion interface */
    long double x = q[1], y = q[2], z = q[3], w = q[0];
    long double a = (z * w + x * y) * 2.0L, b = ((x * x - y * y) - z * z) + w * w;
    return (float)atan2l(a, b);
}
static void rot_z(float v[3], float a) {
    float s = (float)sinl((long double)a), c = (float)cosl((long double)a);
    float x = v[0], y = v[1];
    v[0] = x * c - y * s;
    v[1] = y * c + x * s;
}

/* ---------------------------------------------------------------- the vehicle node graph (_P_AStar.bpd) */
typedef struct VRec { /* a Vehicle(Ground)Node record's graph part (+0x40 .. +0x48) */
    EaglNode *n;
    uint32_t group, id, mask; /* +0x48: {name CRC, +4 id bit, +8 neighbour mask} */
    uint8_t enabled, nlinks;  /* +0x44 / +0x45 */
    struct SNode *search;     /* +0x40 */
} VRec;
static VRec *g_rec;
static int g_nrec;
typedef struct {
    uint32_t key, ga, ida, gb, idb;
    float cost;
} VConn; /* +0x78: 0x18 bytes (key = ga + gb) */
static VConn *g_conn;
static int g_nconn;

static VRec *rec_of(const EaglNode *n) {
    for (int i = 0; i < g_nrec; i++)
        if (g_rec[i].n == n) return &g_rec[i];
    return NULL;
}
static VRec *rec_by_id(uint32_t group, uint32_t id) {
    int c = eagl_nodes_count(group, 2);
    for (int k = 0; k < c; k++) {
        VRec *r = rec_of(eagl_nodes_at(group, 2, k));
        if (r && r->id == id) return r;
    }
    return NULL;
}
static VRec *rec_nearest(const float p[3], uint32_t group) {
    int c = eagl_nodes_count(group, 2);
    VRec *best = NULL;
    float bd = 1e8f;
    for (int k = 0; k < c; k++) {
        EaglNode *n = eagl_nodes_at(group, 2, k);
        float v = dist2_x87_stored(n->pos, p);
        if (v < bd) {
            bd = v;
            best = rec_of(n);
        }
    }
    return best;
}
static int link_index(const VRec *r, int i, uint32_t *id) { /* the bit of the i-th neighbour */
    int k = 0;
    for (uint32_t b = 1; b; b <<= 1)
        if (r->mask & b) {
            if (k == i) {
                *id = b;
                return 1;
            }
            k++;
        }
    return 0;
}
static void graph_load(const uint8_t *a, uint32_t sz) {
    free(g_rec);
    g_rec = NULL;
    g_nrec = 0;
    free(g_conn);
    g_conn = NULL;
    g_nconn = 0;
    if (!a || sz < 0x80) return;
    uint32_t go, gn, co, cn;
    memcpy(&go, a + 0x70, 4);
    memcpy(&gn, a + 0x74, 4);
    memcpy(&co, a + 0x78, 4);
    memcpy(&cn, a + 0x7c, 4);
    for (uint32_t i = 0; i < gn && go + 12 * (i + 1) <= sz; i++) {
        uint32_t g, c, q;
        memcpy(&g, a + go + 12 * i, 4);
        memcpy(&c, a + go + 12 * i + 4, 4);
        memcpy(&q, a + go + 12 * i + 8, 4);
        for (uint32_t k = 0; k < c && q + 12 * (k + 1) <= sz; k++) {
            uint32_t nm, id, mask;
            memcpy(&nm, a + q + 12 * k, 4);
            memcpy(&id, a + q + 12 * k + 4, 4);
            memcpy(&mask, a + q + 12 * k + 8, 4);
            /* the record map by the object name */
            EaglNode *n = NULL;
            for (uint32_t o = 0; o < g_b->nobj && !n; o++)
                if (eagl_crc32(g_b->obj[o].name) == nm &&
                    (!strcmp(g_b->obj[o].cls, "VehicleNode") || !strcmp(g_b->obj[o].cls, "VehicleGroundNode")))
                    n = eagl_nodes_named(g_b->obj[o].name);
            if (!n) continue;
            VRec *r = realloc(g_rec, (size_t)(g_nrec + 1) * sizeof(VRec));
            if (!r) return;
            g_rec = r;
            r = &g_rec[g_nrec++];
            memset(r, 0, sizeof(*r));
            r->n = n;
            r->group = n->group;
            r->id = id;
            r->mask = mask;
            r->enabled = 1;
            for (uint32_t b = mask; b; b &= b - 1) r->nlinks++;
        }
    }
    for (uint32_t i = 0; i < cn && co + 24 * (i + 1) <= sz; i++) {
        VConn *c = realloc(g_conn, (size_t)(g_nconn + 1) * sizeof(VConn));
        if (!c) return;
        g_conn = c;
        c = &g_conn[g_nconn++];
        memcpy(c, a + co + 24 * i, 24);
    }
}

/* ---------------------------------------------------------------- the A*
 */
/* 0x1c bytes: +0 heap index / list next, +4 f, +8 g, +0xc h, +0x10 drop,
   +0x11 closed, +0x14 record, +0x18 parent */
typedef struct SNode {
    int heap;
    struct SNode *next;
    float f, g, h;
    uint8_t drop, closed;
    VRec *rec;
    struct SNode *parent;
    uint8_t used;
} SNode;
#define SPOOL 128
static SNode g_sn[SPOOL];
typedef struct {
    SNode *head, *tail;
    int n;
} SList; /* 0x340xx: a singly linked list */
static void sl_push_back(SList *l, SNode *s) {
    s->next = NULL;
    if (l->tail)
        l->tail->next = s;
    else
        l->head = s;
    l->tail = s;
    l->n++;
}
static void sl_push_front(SList *l, SNode *s) {
    s->next = l->head;
    l->head = s;
    if (!l->tail) l->tail = s;
    l->n++;
}
static void sl_remove(SList *l, SNode *s) {
    SNode *p = NULL;
    for (SNode *c = l->head; c; p = c, c = c->next) {
        if (c != s) continue;
        if (p)
            p->next = c->next;
        else
            l->head = c->next;
        if (l->tail == c) l->tail = p;
        c->next = NULL;
        l->n--;
        return;
    }
}
static SNode *sn_get(void) {
    for (int i = SPOOL - 1; i >= 0; i--)
        if (!g_sn[i].used) {
            memset(&g_sn[i], 0, sizeof(SNode));
            g_sn[i].used = 1;
            return &g_sn[i];
        }
    vehai_log("A* Pathfinding: Out of search nodes. (CVehicleSearchNode::GetFreeNode())");
    return NULL;
}
static void sn_free(SNode *s) {
    if (s->rec && s->rec->search == s) s->rec->search = NULL;
    s->closed = 0;
    s->rec = NULL;
    s->used = 0;
}
/* g = |parent - record| + parent g, h = |record - goal|
 * (each stored as a float), f = h + g; returns the record's previous search node (the record keeps the first) */
static SNode *sn_set(SNode *s, SNode *parent, VRec *r, const float goal[3]) {
    s->rec = r;
    s->parent = parent;
    SNode *old = r->search;
    if (!old) r->search = s;
    if (parent) {
        float d = dist(parent->rec->n->pos, r->n->pos);
        s->g = (float)((XR)d + parent->g);
    } else
        s->g = 0.0f;
    s->h = dist(r->n->pos, goal);
    s->f = (float)((XR)s->h + s->g);
    return old;
}
typedef struct {
    SNode *a[4096];
    int n;
} Heap;                                    /* index 0 unused, count starts at 1 */
static void heap_push(Heap *h, SNode *s) {
    int i = h->n++;
    if (i < 2) {
        h->a[i] = s;
        s->heap = i;
        return;
    }
    int p;
    do {
        p = i >> 1;
        SNode *q = h->a[p];
        if (q->f < s->f || q->f == s->f) break;
        h->a[i] = q;
        q->heap = i;
        i = p;
    } while (1 < p);
    h->a[i] = s;
    s->heap = i;
}
static void heap_remove(Heap *h, int i) {
    int n = --h->n;
    SNode *last = h->a[n];
    if (n <= i * 2) {
        h->a[i] = last;
        last->heap = i;
        return;
    }
    int c;
    do {
        c = i * 2;
        if (c + 1 < h->n && h->a[c + 1]->f <= h->a[c]->f && h->a[c]->f != h->a[c + 1]->f) c++;
        SNode *q = h->a[c];
        if (last->f <= q->f && q->f != last->f) break;
        h->a[i] = q;
        q->heap = i;
        i = c;
    } while (c * 2 < h->n);
    h->a[i] = last;
    last->heap = i;
}
/* the neighbours of cur; the goal's node when it is reached (unregistered), else NULL */
static SNode *expand(SNode *cur, VRec *goal_rec, Heap *h, const float goal[3]) {
    VRec *r = cur->rec;
    for (int i = 0; i < r->nlinks; i++) {
        uint32_t id;
        if (!link_index(r, i, &id)) break;
        VRec *nb = rec_by_id(r->group, id);
        if (!nb || !nb->enabled) continue;
        if (cur->parent && cur->parent->rec == nb) continue;
        SNode *s = sn_get();
        if (!s) return NULL;
        SNode *old = sn_set(s, cur, nb, goal);
        if (!old) {
            if (goal_rec == nb) return s;
            heap_push(h, s);
        } else if (old->closed || old->f <= s->f) {
            sn_free(s);
        } else {            /* a cheaper way to an open node */
            nb->search = s;
            heap_remove(h, old->heap);
            heap_push(h, s);
            old->heap = 0;
            sn_free(old);
        }
    }
    return NULL;
}
static int near2(const SNode *s, const float p[3]) {
    return dist2_x87_stored(s->rec->n->pos, p) <= 4.0f;
}
static int linked(const SNode *a, const SNode *b) {
    return (b->rec->id & a->rec->mask) != 0;
}
static SNode *next_kept(SNode *s) {
    for (s = s->next; s && s->drop; s = s->next);
    return s;
}
static void drop_flagged(SList *l) {
    for (SNode *s = l->head, *n; s; s = n) {
        n = s->next;
        if (s->drop) {
            sl_remove(l, s);
            sn_free(s);
        }
    }
}
static void smooth(SNode *first, SList *l, const float goal[3]) {
    SNode *cur = next_kept(first);
    if (!cur) {
        drop_flagged(l);
        return;
    }
    SNode *nx = next_kept(cur), *prev = first;
    if (!nx) {
        drop_flagged(l);
        return;
    }
    while (cur && nx) {
        if (near2(prev, goal)) {
            while (cur->next) {
                cur->drop = 1;
                cur = next_kept(cur);
            }
            break;
        }
        if (linked(prev, nx))
            cur->drop = 1;
        else
            prev = cur;
        cur = nx;
        nx = next_kept(cur);
        if (!prev) break;
    }
    drop_flagged(l);
}
static void list_free(SList *l) {
    for (SNode *s = l->head, *n; s; s = n) {
        n = s->next;
        sn_free(s);
    }
    l->head = l->tail = NULL;
    l->n = 0;
}
/* 1 a full path (start .. goal) in out, else 0 (out may hold the partial
 * path toward the closest node, which the caller drops) */
static int astar(VRec *start, VRec *goal, const float gpos[3], SList *out) {
    static Heap h;
    list_free(out);
    h.n = 1;
    SNode *found = NULL, *s = sn_get();
    if (!s) return 0;
    if (start == goal) {
        sn_set(s, NULL, start, gpos);
        found = s;
    } else {
        sn_set(s, NULL, start, gpos);
        heap_push(&h, s);
        while (h.n > 1) {
            SNode *c = h.a[1];
            heap_remove(&h, 1);
            c->heap = 0;
            if (c->f > 500.0f && c->g > 125.0f) {
                sn_free(c);
                break;
            }
            c->closed = 1;
            sl_push_back(out, c);
            found = expand(c, goal, &h, gpos);
            if (found) break;
        }
        for (int i = 1; i < h.n; i++) {
            h.a[i]->heap = 0;
            sn_free(h.a[i]);
        }
        h.n = 1;
    }
    int ok = found != NULL;
    SNode *end = found;
    if (end) {
        if (!end->closed) end->closed = 1;
        sl_push_back(out, end);
    }
    /* the closed node nearest the goal */
    else {
        float best = 0.0f;
        for (SNode *c = out->head; c; c = c->next)
            if (!end || c->h < best) {
                end = c;
                best = c->h;
            }
    }
    if (end) { /* keep the chain end .. start */
        for (SNode *c = end; c; c = c->parent) {
            if (c->rec && c->rec->search == c) c->rec->search = NULL;
            c->closed = !c->closed;
        }
        for (SNode *c = out->head, *n; c; c = n) {
            n = c->next;
            sl_remove(out, c);
            if (c->closed) sn_free(c);
        }
        for (SNode *c = end; c;) {
            SNode *p = c->parent;
            sl_push_front(out, c);
            c = p;
        }
        smooth(out->head, out, gpos);
    }
    return ok;
}

/* ---------------------------------------------------------------- the vehicle */
enum { /* the messages (CRCs in the engine; GERA's own ids) */
       M_CHOOSE = 1,
       M_REEVAL,
       M_FORCE,
       M_DONE,
       M_TELE76,
       M_TELE80,
       M_RESEE,
       M_START_FIRING,
       M_FIRE,
       M_STOP_FIRING,
       M_DIED,
       M_RAGDOLL,
       M_TARGET_REMOVED,
       M_UPDATE,
       M_ARRIVED,
       M_IDLE_DONE,
       M_ATTACK_IDLE_DONE,
       M_BEH_TIMER,
       M_FIRING_CHECK,
       M_FAILED_TOO_MANY
};
struct Veh;
typedef struct Beh {
    const struct BehClass *c;
    struct Veh *v;
    /* +8, +0xc, +0x10, +0x14 */
    int elapsed;
    uint8_t enabled;
    float cool, cool_dur;
    float score;          /* +0x18 */
    EaglNodeEnt *node;    /* +0x1c */
    uint8_t hold, active; /* +0x20 (at the node), +0x21 */
    uint8_t firing;       /* Attack +0x44 / Strafe +0x58 */
    uint8_t toggle, done; /* LOSMove +0x58 / +0x59 */
    EaglTimer t;          /* +0x44 (Cover / LOS / Strafe) */
} Beh;
typedef struct BehClass {
    const char *name;
    uint32_t id;
    int (*check)(Beh *b);
    int (*start)(Beh *b);
    void (*stop)(Beh *b);
    int (*pre)(Beh *b);
    int (*arrive)(Beh *b);
    void (*msg)(Beh *b, int id);                            /* the behaviour's own state (+0x24) */
    void (*query)(Beh *b, EaglNodeQuery *q, void *scratch); /* (filters) and (scorers) */
} BehClass;

typedef struct { /* the VehicleAction request queue (as eagl_move.c) */
    struct {
        int id, tok, b, c;
        float f;
    } e[32];
    int head, n;
} VQ;
/* the bank controller (motion +0xc0):
   a joint controller on JO_character_root */
typedef struct {
    uint8_t off;  /* +0xc */
    int joint;    /* +0x10 */
    float dir[3]; /* +0x20 the travel direction (normalised) */
    float M[16];  /* +0x30 the composite's world matrix */
    /* +0x70 speed / MaxMoveSpeed x the flat part of dir, +0x74 TurningLeftAmount */
    float ratio, turn;
    float pitch, paxis[3]; /* +0x78 the pitch angle (rad), +0x80 its axis (joint space) */
    float curve[3], e[3];  /* +0x90 / +0xa0 the corner's carried velocity and new direction (cornering) */
    float bank, baxis[3];  /* +0xb0 the bank angle, +0xc0 its axis */
    /* +0xd0 MaxPitchYawAngle, +0xd4 MaxBankAngle, +0xd8 MaxPitchYawRate (rad, /s) */
    float maxpy, maxbank, rate;
    uint8_t braking; /* +0xdc */
    float sink;      /* +0xe0 the root's drop (m) */
} VBank;
typedef struct {                  /* the motion controller (action +0x150; 0x1b0 bytes) */
    float dest[3];                /* +0x10 FinalDestination's copy */
    float curve[3];               /* +0x20 the corner's carried velocity */
    float vel[3];                 /* +0x40 this step's displacement (velocity x dt) */
    uint8_t idle, turned, canfly; /* +0x50 (1: not moving), +0x51 (the turn-in-place is done), +0x52 CanFly */
    float vmin, vmax, accel, turn_max, turn_acc;         /* +0x54 .. +0x64 (per v-blank / v-blank^2) */
    float sp_carry, sp_new;                              /* +0x68 / +0x6c */
    float turn, speed;                                   /* +0x70 the yaw rate, +0x74 the speed */
    uint8_t face;                                        /* +0x78: face the target while moving */
    float corner[3];                                     /* +0x80 */
    float turn_amt;                                      /* +0x90 TurningLeftAmount (0.5 straight) */
    int phase;                                           /* +0x94: 0 turn to the target, 1 the path, 2 none, 3 brake */
    VRec *node, *prev;                                   /* +0x98 the waypoint, +0xa0 the previous one */
    int idx;                                             /* +0x9c the waypoint's index in the path */
    float turn_ang;                                      /* +0xa4 */
    uint8_t stopped, braking, turn_brake, ab, cornering; /* +0xa8 .. +0xac */
    float corner_t, brake;                               /* +0xb0 / +0xb4 */
} VMotion;

typedef struct Veh {
    int obj;
    const BpdObject *o, *def, *aic, *arch, *aset;
    char name[64];
    uint32_t squad_crc;
    struct EaglSquadAI *sq;
    EaglEncTable *enc;
    int team;
    uint8_t was_alive, ragdoll, dead; /* SCO +0x1ec (EnterRagdoll) */
    uint8_t ck_restored;              /* (GERA) made again by the checkpoint restore: eagl_vai_ckpt_restored */
    /* the AI */
    EaglAgent ag;
    EaglApState ap;                                            /* +0x1420 */
    float miss, miss_decay;                                    /* +0x14b8 / +0x14bc */
    float var_xy, var_up, var_turn, var_hit, var_cos, var_dmg; /* +0x1470 .. +0x14ac: the animation variables */
    VRec *cur_node;                                            /* +0x146c */
    EaglNodeEnt *claimed, *reserved;                           /* +0x1034: the claim object */
    /* +0xe7c .. +0xfd0, the set +0xd64 */
    Beh beh[5];
    Beh *set[4];
    float w[4];
    int nset;
    /* +0xb18 .. +0xb2c */
    Beh *last, *cur, *pending;
    uint32_t forced;
    uint8_t busy;
    int fails;
    /* the CVehicleStateMachine (+0x102c) */
    int state; /* 0 the root, 1 CAttackState, 2 CRagdollState */
    EaglTimer t_choose, t_fire, t_resee;
    float fire_period; /* +0x64 = 60 / ShotsPerSecond */
    uint8_t firing;    /* +0x68 */
    uint8_t knock_ok;  /* CAttackState +0x20 */
    /* the movement component (AI +0x1e0) */
    /* +0x820, +0x858 */
    float final_dest[3];
    int mc_mode;
    /* +0x10 (records), +0x810 */
    VRec *path[64];
    int npath;
    /* the VehicleAction (component +0x34) */
    VQ iq, xq;
    int ast, atarget, atrans;
    int tokens[0x28];
    uint8_t a74, a75, a158, a159, a15a, a15b;
    int anim_pending;
    int anim_listener;
    VMotion m;
    VBank bk;
    /* the composite */
    float q178[4], q188[4], qd[4], dpos[3], W[16];
    uint32_t shots;
} Veh;
static Veh *g_v;
static int g_nv;

/* ---------------------------------------------------------------- the action interface (AI +0xd60) */
static void act_post(Veh *v, int id, int tok, int b, int c);
static void act_accept(Veh *v, int id, int tok, int b, int c);
static void sm_send(Veh *v, int msg, const void *arg);         /* AI */

/* ---------------------------------------------------------------- the target and the claim object */
static int has_target(const Veh *v) {
    return eagl_percept_has_target(&v->ag);
}
static int target_pos(const Veh *v, float out[3]) {
    return eagl_percept_last_known(&v->ag, out);
}
static void claim(Veh *v, EaglNodeEnt *e) {
    if (v->claimed && v->claimed->n->state != 0) v->claimed->n->state = 1;
    v->claimed = e;
    if (e) e->n->state = 2;
}
static void reserve(Veh *v, EaglNodeEnt *e) {
    if (v->reserved && v->reserved->n->state != 0) v->reserved->n->state = 1;
    v->reserved = e;
    if (e) e->n->state = 3;
}
static int f_not_reserved(const void *ctx, const EaglNodeEnt *e) {
    const Veh *v = ctx;
    int st = e->n->state;
    if (st == 3 && v->reserved != e) return 0;
    return st != 0;
}
/* GERA departure: the node passes path_plan's goal test (the squad's first group's vehicle node nearest it lies
 * within 0.5 of it). The original's queries take the squad's whole node set, which can hold nodes of its other
 * starting groups (1_55's Enc_080_Squad_01: NG_A and NG_C, an island of two nodes), and the planner refuses
 * every such node. A behaviour holding one fails to start each time it is chosen while it stays the best node
 * (the Hoover Dam helicopter hovering for good near NG_B_04). */
static uint32_t group0(const Veh *v);
static int f_plannable(const void *ctx, const EaglNodeEnt *e) {
    const VRec *g = rec_nearest(e->n->pos, group0((const Veh *)ctx));
    return g && dist2_x87_stored(g->n->pos, e->n->pos) <= 0.5f;
}
static double s_claimed(const void *ctx, const EaglNodeEnt *e) {
    const Veh *v = ctx;
    return v->claimed == e ? 1.0 : 0.0;
}
/* the target's last known position seen from the node within 45 degrees of
 * the horizontal (the static initialisers' cos(pi / 4)) */
static int f_elevation(const void *ctx, const EaglNodeEnt *e) {
    const Veh *v = ctx;
    float t[3];
    if (!has_target(v) || !target_pos(v, t)) return 0;
    float d[3] = { t[0] - e->n->pos[0], t[1] - e->n->pos[1], t[2] - e->n->pos[2] }, h[3] = { d[0], d[1], 0.0f };
    norm3(d);
    norm3(h);
    return h[0] * d[0] + h[1] * d[1] + h[2] * d[2] > (float)cos(0.7853981852531433);
}
static EaglNodeSet *nodeset(const Veh *v) {
    return v->sq ? &v->sq->nav : NULL;
} /* AI */

/* ---------------------------------------------------------------- the behaviour base */
static void beh_finish(Beh *b) {
    b->c->check(b);
    sm_send(b->v, M_DONE, NULL);
} /* then 0x245 */
static float node_score(const Beh *b, const EaglNodeEnt *e) {
    float x = dist2_x87_stored(e->n->pos, b->v->ag.pos);
    if (!(1000000.0f > x)) x = 1000000.0f;
    return (float)(((XR)1000000.0f - x) * (XR)9.999999974752427e-07f * 99.0 + 1.0);
}
typedef struct {
    EaglNqClaim cl;
    EaglNqCoverAny cov;
    EaglNqToward tw;
    EaglNqPrefRange pr;
    EaglNqNotClaimed nc;
} Scratch;
/* GERA departure: when base_check restarts a held behaviour in place,
 * its idle loop's pending request 7 (the completion token and any request 7 still queued) is dropped. In the original
 * the idle's completion re-posts request 7 after the restart's move (atk_idle), which ends the move (state 3 ->
 * 0 -> 4) before it arrives, so the behaviour never fires again (the 1_40 helicopter hovering for good). */
static void q_put(VQ *q, int id, int tok, int b, int c, float f);
static int q_take(VQ *q, int *id, int *tok, int *b, int *c, float *f);
static void drop_idle(Veh *v) {
    if (v->tokens[7] != -1) {
        vehai_log("vehicle %s: [veh] the restart drops the idle's pending completion", v->name);
        v->tokens[7] = -1;
    }
    VQ keep = { .head = 0, .n = 0 };
    int id, tok, bb, c;
    float f;
    while (q_take(&v->xq, &id, &tok, &bb, &c, &f)) {
        if (id == 7) {
            vehai_log("vehicle %s: [veh] the restart drops a queued idle request", v->name);
            continue;
        }
        q_put(&keep, id, tok, bb, c, f);
    }
    v->xq = keep;
}
static int base_check(Beh *b) {
    Veh *v = b->v;
    float s = 0.0f;
    if (!b->c->pre(b)) goto cmp;
    {
        EaglNodeQuery q;
        Scratch sc;
        memset(&sc, 0, sizeof(sc));
        sc.cl.claimed = (EaglNodeEnt *const *)&v->claimed;
        eagl_nodeq_reset(&q);
        eagl_nodeq_filter(&q, eagl_nq_claim, &sc.cl);      /* x 2 */
        eagl_nodeq_filter(&q, f_not_reserved, v);
        eagl_nodeq_filter(&q, f_plannable, v); /* GERA departure (above) */
        b->c->query(b, &q, &sc);
        if (b->hold && b->node) {
            if (eagl_nodeq_passes(&q, b->node)) return 0; /* still good where it is */
        } else if (v->cur == b)
            return 0;
        EaglNodeSet *ns = nodeset(v);
        EaglNodeEnt *e = ns ? eagl_nodeq_pick(&q, ns) : NULL;
        if (!e) {
            s = 0.0f;
            b->node = NULL;
            goto cmp;
        }
        s = node_score(b, e);
        if (b->hold) {   /* the node no longer fits: move on */
            if (H.log) { /* (logging builds) which of the query's tests the held node fails */
                char why[160];
                int nw = 0;
                why[0] = 0;
                for (int f = 0; f < q.nf && nw < (int)sizeof(why) - 24; f++)
                    if (!q.f[f].fn(q.f[f].ctx, b->node)) nw += snprintf(why + nw, sizeof(why) - nw, " test %d", f);
                int sl = v->ag.ti.idx;
                vehai_log(
                    "vehicle %s: [veh] %s's node %s no longer fits (fails%s) -> restarts at %s; the node at (%.2f %.2f %.2f), the vehicle at (%.2f %.2f %.2f), "
                    "its cover toward slot %d: %d / %d",
                    v->name, b->c->name, b->node->n->name, nw ? why : " none?", e->n->name, b->node->n->pos[0],
                    b->node->n->pos[1], b->node->n->pos[2], v->ag.pos[0], v->ag.pos[1], v->ag.pos[2], sl,
                    sl >= 0 && sl < 15 ? b->node->cov[sl][0] : -1, sl >= 0 && sl < 15 ? b->node->cov[sl][1] : -1);
            }
            b->c->stop(b);
            drop_idle(v); /* GERA departure (below) */
            b->node = e;
            if (!b->c->start(b)) {
                b->score = 0.0f;
                return 1;
            }
            b->score = node_score(b, b->node);
            return 0;
        }
        b->node = e;
    }
cmp:
    if (s != b->score) {
        b->score = s;
        return 1;
    }
    return 0;
}
static int base_start(Beh *b);
static void base_stop(Beh *b);
static void base_arrived(Beh *b); /* 0xef */
/* plan the vehicle path; 1 found, -1 none */
static int path_plan(Veh *v);
static int base_start(Beh *b) {
    Veh *v = b->v;
    if (!b->node) return 0;
    memcpy(v->final_dest, b->node->n->pos, 12);
    int r = path_plan(v);                       /* AI */
    if (r == -1) return 0;
    if (r == 1) {
        reserve(v, b->node);
        act_post(v, 3, M_ARRIVED, 2, 0); /* (3 for all four) */
        b->hold = 0;
        b->active = 1;
        return 1;
    }
    if (b->c->arrive(b)) {
        b->active = 1;
        return 1;
    }
    return 0;
}
static void base_stop(Beh *b) {
    Veh *v = b->v;
    v->mc_mode = 0; /* the pather: +0x858 = 0 */
    act_post(v, 1, -1, 2, 0);
    b->score = 0.0f;
    b->hold = 0;
    b->active = 0;
    reserve(v, NULL);
}
static void base_arrived(Beh *b) {
    Veh *v = b->v;
    v->mc_mode = 0;
    claim(v, b->node);
    b->hold = 0;
    b->c->arrive(b);
}

/* VehicleAttackBehavior (+0xe7c, id 0xc86d8f45) */
static int atk_pre(Beh *b) {
    if (!has_target(b->v)) return 0;
    return b->active ? b->v->ap.aggr > 0.1f : b->v->ap.aggr > 0.7f;
}
static int atk_check(Beh *b) {
    float old = b->score;
    base_check(b);
    if (b->active)
        b->score = 100.0f;
    else if (b->node && b->c->pre(b))
        b->score = 50.0f;
    else
        b->score = 0.0f;
    return old != b->score;
}
static void atk_idle(Beh *b) { /* (VehicleAttackIdleAnimDone) */
    if (b->c->pre(b))
        act_post(b->v, 7, M_ATTACK_IDLE_DONE, 2, 0);
    else
        beh_finish(b);
}
static int atk_arrive(Beh *b) {
    Veh *v = b->v;
    vehai_log("vehicle %s: [veh] VehicleAttackBehavior arrives at %s", v->name, b->node ? b->node->n->name : "-");
    v->miss = field_number(v->arch, "StartFireMissOffset");
    sm_send(v, M_START_FIRING, NULL);
    b->firing = 1;
    b->hold = 1;
    atk_idle(b);
    return 1;
}
static void atk_stop(Beh *b) {
    sm_send(b->v, M_STOP_FIRING, NULL);
    b->firing = 0;
    base_stop(b);
}
static void atk_msg(Beh *b, int id) { /* table */
    if (id == M_ARRIVED)
        base_arrived(b);
    else if (id == M_ATTACK_IDLE_DONE)
        atk_idle(b);
}
static void atk_query(Beh *b, EaglNodeQuery *q, void *scr) {
    Scratch *s = scr;
    /* {target +0x11c, 1} */
    s->cov.slot = b->v->ag.ti.idx;
    s->cov.both = 1;
    eagl_nodeq_filter(q, eagl_nq_cover_any, &s->cov);
    eagl_nodeq_filter(q, f_elevation, b->v);
    target_pos(b->v, s->pr.target);
    s->pr.r = 10.0f;
    if (!has_target(b->v)) memset(s->pr.target, 0, 12);
    eagl_nodeq_score(q, eagl_nq_pref_range, &s->pr, 1.0f);
}
/* VehicleCoverMoveBehavior (+0xec4, id 0xdaced03e) */
static int cov_pre(Beh *b) {
    (void)b;
    return 1;
}
static int cov_check(Beh *b) {
    float old = b->score;
    base_check(b);
    if (b->c->pre(b)) {
        if (b->active)
            b->score = 100.0f;
        else if (b->node)
            b->score = 25.0f;
    } else
        b->score = 0.0f;
    return old != b->score;
}
static int cov_arrive(Beh *b) {
    eagl_timer_start(&b->t, 30.0f, M_BEH_TIMER);
    return 1;
}
static void cov_stop(Beh *b) {
    base_stop(b);
    eagl_timer_stop(&b->t);
}
static void cov_msg(Beh *b, int id) { /* table */
    if (id == M_BEH_TIMER) {
        eagl_timer_stop(&b->t);
        beh_finish(b);
    }
    else if (id == M_ARRIVED)
        base_arrived(b);
}
static void cov_query(Beh *b, EaglNodeQuery *q, void *s) {
    (void)b;
    (void)q;
    (void)s;
}
/* VehicleLOSMoveBehavior (+0xf1c, id 0x89bd428e) */
static int los_pre(Beh *b) {
    if (!has_target(b->v)) return 0;
    return b->active ? 0.7f > b->v->ap.aggr : 0.1f > b->v->ap.aggr;
}
static int los_arrive(Beh *b) {
    b->done = 0;
    act_post(b->v, 7, M_IDLE_DONE, 2, 0);
    eagl_timer_start(&b->t, (frand(0.0f, 0.5f) + 0.5f) * 120.0f, M_BEH_TIMER);
    return 1;
}
static void los_stop(Beh *b) {
    eagl_timer_stop(&b->t);
    base_stop(b);
    b->toggle = !b->toggle;
}
static void los_msg(Beh *b, int id) { /* table */
    if (id == M_BEH_TIMER) {
        eagl_timer_stop(&b->t);
        b->done = 1;
    }
    else if (id == M_IDLE_DONE) {
        if (b->done)
            beh_finish(b);
        else
            act_post(b->v, 7, M_IDLE_DONE, 2, 0);
    } else if (id == M_ARRIVED)
        base_arrived(b);
}
static void los_query(Beh *b, EaglNodeQuery *q, void *scr) {
    Scratch *s = scr;
    s->cov.slot = b->v->ag.ti.idx;
    s->cov.both = 1;
    eagl_nodeq_filter(q, eagl_nq_cover_any, &s->cov);
    eagl_nodeq_filter(q, f_elevation, b->v);
    if (b->toggle && !(30.0f > frand(0.0f, 100.0f))) return;
    if (!b->active) eagl_nodeq_score(q, s_claimed, b->v, 1.0f);
}
/* VehicleStrafeAttackBehavior (+0xfd0, id 0x8f5d0aaa) */
static int str_pre(Beh *b) {
    if (!has_target(b->v)) return 0;
    return b->active || b->v->ap.aggr > 0.6f;
}
static int str_check(Beh *b) {
    float old = b->score;
    base_check(b);
    if (b->c->pre(b)) {
        if (b->active)
            b->score = 100.0f;
        else if (b->node)
            b->score = 50.0f;
    } else
        b->score = 0.0f;
    return old != b->score;
}
static void str_fire_on(Beh *b) {
    if (!b->firing) {
        sm_send(b->v, M_START_FIRING, NULL);
        b->firing = 1;
    }
}
static void str_fire_off(Beh *b) {
    if (b->firing) {
        sm_send(b->v, M_STOP_FIRING, NULL);
        b->firing = 0;
    }
}
static void str_firing_check(Beh *b) { /* DoFiringCheck */
    Veh *v = b->v;
    float t[3];
    if (eagl_percept_sees(&v->ag) && target_pos(v, t)) {
        float d[3] = { t[0] - v->ag.pos[0], t[1] - v->ag.pos[1], t[2] - v->ag.pos[2] };
        float h[3] = { d[0], d[1], 0.0f };
        norm3(d);
        norm3(h);
        if (h[0] * d[0] + h[1] * d[1] + h[2] * d[2] > (float)cos(0.7853981852531433))
            str_fire_on(b);
        else
            str_fire_off(b);
    } else
        str_fire_off(b);
    eagl_timer_start(&b->t, 15.0f, M_FIRING_CHECK);
}
static int str_start(Beh *b) {
    Veh *v = b->v;
    if (!b->node) return 0;
    memcpy(v->final_dest, b->node->n->pos, 12);
    if (path_plan(v) != 1) return 0;
    reserve(v, b->node);
    act_post(v, 3, M_ARRIVED, 2, 0);
    v->miss = field_number(v->arch, "StartFireMissOffset");
    str_firing_check(b);
    b->hold = 0;
    b->active = 1;
    return 1;
}
static int str_arrive(Beh *b) {
    if (b->active) {
        beh_finish(b);
        return 1;
    }
    return 0;
}
static void str_stop(Beh *b) {
    eagl_timer_stop(&b->t);
    str_fire_off(b);
    base_stop(b);
    b->hold = 0;
    b->firing = 0;
}
static void str_msg(Beh *b, int id) { /* table */
    if (id == M_ARRIVED)
        base_arrived(b);
    else if (id == M_FIRING_CHECK)
        str_firing_check(b);
}
static void str_query(Beh *b, EaglNodeQuery *q, void *scr) {
    Scratch *s = scr;
    Veh *v = b->v;
    s->cov.slot = v->ag.ti.idx;
    s->cov.both = 1;
    eagl_nodeq_filter(q, eagl_nq_cover_any, &s->cov);
    memcpy(s->tw.me, v->ag.pos, 12);
    if (!target_pos(v, s->tw.target)) memset(s->tw.target, 0, 12);
    eagl_nodeq_filter(q, eagl_nq_not_toward, &s->tw);
    s->nc.claimed = (EaglNodeEnt *const *)&v->claimed;
    eagl_nodeq_filter(q, eagl_nq_not_claimed, &s->nc);
    target_pos(v, s->pr.target);
    s->pr.r = 10.0f;
    if (!has_target(v)) memset(s->pr.target, 0, 12);
    eagl_nodeq_score(q, eagl_nq_pref_range, &s->pr, 1.0f);
}
static const BehClass C_ATTACK = {
    "VehicleAttackBehavior", 0xc86d8f45u, atk_check, base_start, atk_stop, atk_pre, atk_arrive, atk_msg, atk_query
};
static const BehClass C_COVER = {
    "VehicleCoverMoveBehavior", 0xdaced03eu, cov_check, base_start, cov_stop, cov_pre, cov_arrive, cov_msg, cov_query
};
static const BehClass C_LOS = {
    "VehicleLOSMoveBehavior", 0x89bd428eu, atk_check, base_start, los_stop, los_pre, los_arrive, los_msg, los_query
};
/* +0xf78: not in the set */
static const BehClass C_FLYOVER = { "CVehicleFlyOverAttackBehavior", 0, NULL, NULL, NULL, NULL, NULL, NULL, NULL };
static const BehClass C_STRAFE = {
    "VehicleStrafeAttackBehavior", 0x8f5d0aaau, str_check, str_start, str_stop, str_pre, str_arrive, str_msg, str_query
};

/* the behaviour step and the set */
static int beh_tick(Beh *b, int dt, int force) {
    float c = b->cool;
    b->elapsed += dt;
    b->cool = c - (float)dt;
    if (c - (float)dt <= 0.0f) b->cool = -1.0f;
    if (b->enabled && b->cool <= 0.0f) {
        if (!force && b->elapsed <= 0x3c) return 0; /* 60 for all four */
        b->elapsed = 0;
        return b->c->check(b);
    }
    return 0;
}
static int beh_avail(const Beh *b) {
    return b->enabled && b->cool <= 0.0f;
}
static int set_update(Veh *v, int dt, int force) {
    int any = 0;
    for (int i = 0; i < v->nset; i++)
        if (any || beh_tick(v->set[i], dt, force)) any = 1;
    return any;
}
static Beh *set_find(Veh *v, uint32_t id) {
    for (int i = 0; i < v->nset; i++)
        if (v->set[i]->c->id == id) return v->set[i];
    return NULL;
}
static float cube_half(float x) {
    if (0.0f < x) {
        x *= 0.5f;
        x = x * x * x;
    }
    return x;
}
static Beh *set_choose(Veh *v) {
    float best = 0.0f;
    for (int i = 0; i < v->nset; i++) {
        Beh *b = v->set[i];
        if (!beh_avail(b)) continue;
        b->c->check(b);
        float s = b->score;
        if (s > best) best = s;
    }
    Beh *cur = v->cur; /* AI */
    if (cur) {
        float lo = best - 20.0f;
        if (!(lo > 10.0f)) lo = 10.0f;
        if (cur->score >= lo) return cur;
    }
    int vv[4], tot = 0;
    for (int i = 0; i < v->nset; i++) {
        float x = beh_avail(v->set[i]) ? v->set[i]->score : 0.0f;
        float y = cube_half(x) * v->w[i];
        if (0.0f < y) y += 1.0f;
        vv[i] = (int)y;
        tot += vv[i];
    }
    if (tot <= 0) return NULL;
    int r = irand(0, tot - 1);
    for (int i = 0; i < v->nset; i++) {
        if (r < vv[i]) return v->set[i];
        r -= vv[i];
    }
    return NULL;
}
/* (2 new, 1 same, 0 none) */
static int ai_choose(Veh *v, int re) {
    if (v->nset) {
        Beh *b = NULL;
        if (v->forced != 0x10) {
            b = set_find(v, v->forced);
            v->forced = 0x10;
        }
        if (!b) b = set_choose(v);
        if (b) {
            if (!re) {
                v->pending = b;
                return 1;
            }
            if (b != v->cur) {
                v->pending = b;
                return 2;
            }
            return 1;
        }
    }
    v->last = NULL;
    v->pending = NULL;
    return 0;
}
static int ai_start(Veh *v) {
    if (v->busy || !v->pending) return 0;
    v->busy = 1;
    Beh *b = v->pending;
    int ok = b->c->start(b);
    if (!ok) {
        vehai_log("vehicle %s: %s: start failed (%d in a row)", v->name, b->c->name, v->fails + 1);
        if (++v->fails > 15) sm_send(v, M_FAILED_TOO_MANY, NULL);
    } else {
        v->cur = b;
        v->fails = 0;
        vehai_log("vehicle %s: %s started", v->name, b->c->name);
    }
    v->pending = NULL;
    v->busy = 0;
    return ok;
}
static void ai_end(Veh *v) {
    if (v->busy) return;
    v->busy = 1;
    if (v->cur) {
        v->cur->c->stop(v->cur);
        v->cur->cool = v->cur->cool_dur;
        vehai_log("vehicle %s: %s ended", v->name, v->cur->c->name);
        v->last = v->cur;
    }
    v->cur = NULL;
    v->busy = 0;
}

/* ---------------------------------------------------------------- the path (AI +0x1e0's path) */
static uint32_t group0(const Veh *v) { /* AI: squad +0x40 >= 1 ? +0x18 : 0 */
    return v->sq && v->sq->ngroups >= 1 ? (uint32_t)v->sq->groups[0] : 0;
}
static void path_set(Veh *v, const SList *l) { /* (keeps 64) */
    v->npath = 0;
    for (SNode *s = l->head; s; s = s->next)
        if (v->npath < 64) v->path[v->npath++] = s->rec;
}
static int path_plan(Veh *v) {
    uint32_t g = group0(v);
    VRec *start = v->cur_node ? v->cur_node : rec_nearest(v->ag.pos, g);
    VRec *goal = rec_nearest(v->final_dest, g);
    if (!start || !goal) {
        vehai_log("vehicle %s: no vehicle node in group %#x", v->name, (unsigned)g);
        return -1;
    }
    if (!(dist2_x87_stored(goal->n->pos, v->final_dest) <= 0.5f)) return -1;
    SList a = { 0 }, b = { 0 };
    if (start->group == g) {
        if (astar(start, goal, goal->n->pos, &a)) {
            path_set(v, &a);
            list_free(&a);
            return 1;
        }
        list_free(&a);
        return -1;
    }
    const VConn *c = NULL;
    for (int i = 0; i < g_nconn; i++)
        if (g_conn[i].key == start->group + g) {
            c = &g_conn[i];
            break;
        }
    if (!c) {
        vehai_log("Failed to find connection between: %#x %#x", (unsigned)start->group, (unsigned)g);
        return -1;
    }
    VRec *ex, *en;
    if (c->ga == start->group) {
        ex = rec_by_id(c->ga, c->ida);
        en = rec_by_id(c->gb, c->idb);
    } else {
        ex = rec_by_id(c->gb, c->idb);
        en = rec_by_id(c->ga, c->ida);
    }
    if (ex && en && astar(start, ex, ex->n->pos, &a)) {
        if (astar(en, goal, goal->n->pos, &b)) {
            for (SNode *s = b.head, *n; s; s = n) {
                n = s->next;
                s->next = NULL;
                sl_push_back(&a, s);
            }
            b.head = b.tail = NULL;
            b.n = 0;
            path_set(v, &a);
            list_free(&a);
            return 1;
        }
        list_free(&b);
    }
    list_free(&a);
    return -1;
}

/* ---------------------------------------------------------------- the CVehicleStateMachine */
/* AI -> owner */
static void fire_all(Veh *v) {
    eagl_ap_fired(&v->ap, 1.0f);
    float t[3];
    if (has_target(v) && target_pos(v, t)) {
        float h[3] = { v->ag.pos[0] - t[0], v->ag.pos[1] - t[1], 0.0f }; /* from the target to the vehicle, flat */
        XR l = (XR)h[1] * h[1] + (XR)h[0] * h[0];
        float len = (float)sqrt(l);
        if (len != 0.0f) {
            float i = 1.0f / len;
            h[0] *= i;
            h[1] *= i;
            h[2] = i * 0.0f;
        }
        float m = v->miss;
        XR dx = (XR)v->ag.pos[0] - t[0], dy = (XR)v->ag.pos[1] - t[1]; /* (flat distance squared) */
        if ((float)((XR)m * m) > dx * dx + dy * dy) {                  /* the miss can't pass the vehicle */
            m = (float)sqrt(dy * dy + dx * dx);
            v->miss = m;
        }
        float aim[3] = { h[0] * m + t[0], h[1] * m + t[1], h[2] * m + t[2] };
        /* GERA departure: the original aims at the last known
         * position (the player's feet, 5 cm below its bullet capsule, so rounds from above pass
         * beside it); GERA lifts the bullets' aim by the host's offset (the player: its capsule's centre),
         * eagl_veh_fire_all */
        float lift = H.aim_lift ? H.aim_lift(H.ctx, v->ag.ti.h.agent) : 0.0f;
        if (H.log) {
            const EaglAgent *ta = v->ag.ti.h.agent;
            vehai_log(
                "vehicle %s: [veh] volley %u at (%.1f %.1f %.1f): last known (%.1f %.1f %.1f), miss %.2f, target %s%s, %.1f m away",
                v->name, (unsigned)v->shots + 1, aim[0], aim[1], aim[2], t[0], t[1], t[2], m,
                ta && ta->name ? ta->name : "?", eagl_percept_sees(&v->ag) ? " (in sight)" : " (NOT in sight)",
                sqrtf((float)(dx * dx + dy * dy)));
        }
        if (H.fire_all) H.fire_all(H.ctx, v->obj, aim, lift); /* AIFireAllWeaponsWithTarget */
    } else {
        vehai_log("vehicle %s: [veh] volley %u with no target position: fired forward", v->name,
                  (unsigned)v->shots + 1);
        if (H.fire_all) H.fire_all(H.ctx, v->obj, NULL, 0.0f); /* AIFireAllWeapons */
    }
    v->shots++;
}
static void choose_behavior(Veh *v) { /* ChooseBehavior */
    eagl_percept_select(&v->ag);
    if (ai_choose(v, 0) && ai_start(v)) return;
    eagl_timer_start(&v->t_choose, 10.0f, M_CHOOSE);
}
static void root_msg(Veh *v, int id, const void *arg) { /* table */
    switch (id) {
        case M_CHOOSE: choose_behavior(v); break;
        case M_REEVAL: { /* 0x167 */
            int r = ai_choose(v, 1);
            if (r == 2) {
                ai_end(v);
                eagl_percept_select(&v->ag);
                if (ai_choose(v, 0) && ai_start(v)) {
                    eagl_timer_stop(&v->t_choose);
                    break;
                }
            } else if (r != 0)
                break;
            else
                ai_end(v);
            eagl_timer_start(&v->t_choose, 10.0f, M_CHOOSE);
            break;
        }
        case M_FORCE: {                                      /* ForceBehavior */
            v->forced = arg ? *(const uint32_t *)arg : 0x10; /* AI */
            if (ai_choose(v, 0)) {
                ai_end(v);
                ai_start(v);
            }
            break;
        }
        /* 0x245 */
        case M_DONE:
            ai_end(v);
            choose_behavior(v);
            break;
        case M_TELE76:
        case M_TELE80: eagl_percept_select(&v->ag); break;
        /* 0x8a: (5 s after the target was lost) */
        case M_RESEE: {
            eagl_timer_stop(&v->t_resee);
            if (has_target(v)) eagl_percept_resee(&v->ag);
            break;
        }
        case M_START_FIRING: /* VehicleStartFiring */
            vehai_log("vehicle %s: [veh] start firing (%s), every %.1f v-blanks", v->name,
                      v->cur ? v->cur->c->name : "-", v->fire_period);
            if (H.notify_start_firing) H.notify_start_firing(H.ctx, v->obj);
            v->firing = 1;
            fire_all(v);
            eagl_timer_start(&v->t_fire, v->fire_period, M_FIRE);
            break;
        case M_FIRE: /* VehicleFire */
            if (v->firing) {
                fire_all(v);
                eagl_timer_start(&v->t_fire, v->fire_period, M_FIRE);
            } else
                eagl_timer_stop(&v->t_fire);
            break;
        case M_STOP_FIRING:
            if (v->firing) vehai_log("vehicle %s: [veh] stop firing (%s)", v->name, v->cur ? v->cur->c->name : "-");
            v->firing = 0;
            eagl_timer_stop(&v->t_fire);
            break;
        case M_DIED: /* 0x50 */
            ai_end(v);
            if (H.died) H.died(H.ctx, v->obj, &v->ag); /* MSGID_IDied, then */
            break;
        case M_RAGDOLL: /* EnterRagdoll */
            if (v->state != 2) {
                vehai_log("vehicle %s: CAttackState -> CRagdollState", v->name);
                v->knock_ok = 1; /* CAttackState's Exit */
                v->state = 2;
                /* CRagdollState's Enter */
                ai_end(v);
                v->firing = 0;
                eagl_timer_stop(&v->t_fire);
            }
            break;
        case M_TARGET_REMOVED: break;  /* (eagl_vai_agent_gone) */
        case M_FAILED_TOO_MANY: break; /* (no vehicle handler) */
    }
}
static void sm_send(Veh *v, int id, const void *arg) { /* the dispatch */
    /* CRagdollState swallows these */
    if (v->state == 2) {
        if (id == M_CHOOSE || id == M_REEVAL || id == M_FORCE || id == M_DONE || id == M_TELE76 || id == M_TELE80 ||
            id == M_RESEE || id == M_RAGDOLL || id == M_UPDATE)
            return;
    }
    if (v->state == 1 && id == M_UPDATE) {
        v->knock_ok = 1;
        return;
    } /* CAttackState */
    if (id == M_UPDATE) return;
    /* the current behaviour's messages (AI: its own state first) */
    if (id == M_ARRIVED || id == M_IDLE_DONE || id == M_ATTACK_IDLE_DONE || id == M_BEH_TIMER || id == M_FIRING_CHECK) {
        if (v->cur && v->cur->c->msg) v->cur->c->msg(v->cur, id);
        return;
    }
    root_msg(v, id, arg);
}

/* ---------------------------------------------------------------- the AI update */
static void ai_update(Veh *v, float dt) {
    /* the behaviour set's update with int(dt), true -> 0x167; then the facing */
    if (set_update(v, (int)dt, 0)) sm_send(v, M_REEVAL, NULL);
    eagl_percept_face_update(&v->ag);
    eagl_percept_think(&v->ag, dt, eagl_vai_clock);
    /* the hearing component (nothing of the vehicle state machine listens: not run) */
    if (v->ag.sen.configured) { /* the sweep */
        int was = v->ag.ti.h.agent != NULL;
        eagl_percept_sense(&v->ag, eagl_vai_clock, dt);
        if (v->ag.lost) {
            v->ag.lost = 0;
            eagl_timer_start(&v->t_resee, 300.0f, M_RESEE); /* event 2 */
            vehai_log("vehicle %s: [veh] lost sight of its target (re-see in 300 v-blanks)", v->name);
        }
        if (was != (v->ag.ti.h.agent != NULL))
            vehai_log("vehicle %s: [veh] target %s", v->name,
                      v->ag.ti.h.agent && v->ag.ti.h.agent->name ? v->ag.ti.h.agent->name : "none");
    }
    eagl_ap_step(&v->ap, &v->ag, dt, eagl_bonus_aggr(v->sq)); /* (the squad AI +0x1030) */
    /* XYPlanarAngle: the flat velocity against the flat facing (0 at rest), as a fraction of a turn */
    float vx = v->ag.disp[0], vy = v->ag.disp[1], fx = v->ag.fwd[0], fy = v->ag.fwd[1];
    float sp = sqrtf(vy * vy + vx * vx);
    if (sp != 0.0f) {
        vx = (1.0f / sp) * vx;
        vy = vy * (1.0f / sp);
    }
    if (sp <= 9.999999747378752e-05f)
        v->var_xy = 0.0f;
    else {
        float fl = sqrtf(fy * fy + fx * fx);
        if (fl != 0.0f) {
            float i = 1.0f / fl;
            fx = i * fx;
            fy = i * fy;
        }
        float c = fx * vx + fy * vy;
        if (!(c < 1.0f))
            c = 1.0f;
        else if (c <= -1.0f)
            c = -1.0f;
        float a = (float)crt_acos(c);
        if (0.02f < a && 0.0f < fy * vx - vy * fx) a = 6.2831854820251465f - a;
        v->var_xy = a * 0.15915493667125702f;
    }
    v->var_up = 0.5f;
    sm_send(v, M_UPDATE, NULL); /* "UpdateStateMachine" */
    if (0.0f < v->miss) {
        float m = v->miss - v->miss_decay * dt;
        v->miss = m <= 0.0f ? 0.0f : m;
    }
}

/* ---------------------------------------------------------------- the composite's motion interface (SCO +0xd0) */
static void mo_set(Veh *v, const float local[3], const float qd[4]) {
    /* the delta in the world: local x the inverse (the transpose, no translation) of */
    float R[16];
    q_matrix(v->q178, R);
    v->dpos[0] = (local[2] * R[2] + local[1] * R[1]) + R[0] * local[0];
    v->dpos[1] = (local[2] * R[6] + local[1] * R[5]) + R[4] * local[0];
    v->dpos[2] = (local[2] * R[10] + local[1] * R[9]) + R[8] * local[0];
    memcpy(v->qd, qd, 16); /* +0x1c0 (kept until the next call) */
}
static float mo_yaw(const Veh *v) {
    return q_yaw(v->q178);
}
static void mo_set_yaw(Veh *v, float yaw) {
    /* GERA: the yaw changed by a turn about the world Z (the engine rebuilds the Euler angles; the campaign's vehicles
     * keep no pitch or roll, where the two agree) */
    while (yaw > 3.1415927410125732f) yaw -= 6.2831854820251465f;
    while (-3.1415927410125732f > yaw) yaw += 6.2831854820251465f;
    float qz[4];
    q_euler(qz, yaw - mo_yaw(v), 0.0f, 0.0f);
    float r[4];
    q_mul(r, qz, v->q178);
    memcpy(v->q178, r, 16);
    q_norm(v->q178);
}
static void composite_update(Veh *v) { /* (the orientation and position) */
    float c[4] = { v->q188[0], -v->q188[1], -v->q188[2], -v->q188[3] }, t[4], u[4];
    q_mul(t, c, v->q178);
    q_norm(t);
    q_mul(u, v->qd, t);
    q_norm(u);
    q_mul(v->q178, v->q188, u);
    q_norm(v->q178);
    /* the world matrix: (the inverse: the transpose) of, at +0x60 + the delta +0x1b0 */
    float R[16], M[16];
    q_matrix(v->q178, R);
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 3; k++) M[r * 4 + k] = R[k * 4 + r];
    M[3] = M[7] = M[11] = 0.0f;
    M[15] = 1.0f;
    M[12] = v->W[12] + v->dpos[0];
    M[13] = v->W[13] + v->dpos[1];
    M[14] = v->W[14] + v->dpos[2];
    memset(v->dpos, 0, sizeof(v->dpos));
    memcpy(v->W, M, 64);
    if (H.set_matrix) H.set_matrix(H.ctx, v->obj, v->W);
}
/* the AI's copy of the composite (owner interface: position, rows 0, 1, 2) */
static void sync_kinematics(Veh *v) {
    EaglAgent *a = &v->ag;
    const float *p = v->W + 12;
    for (int i = 0; i < 3; i++) a->disp[i] = a->have_pos ? p[i] - a->pos[i] : 0.0f;
    a->speed = sqrtf(a->disp[0] * a->disp[0] + a->disp[1] * a->disp[1] + a->disp[2] * a->disp[2]);
    memcpy(a->pos, p, 12);
    memcpy(a->right, v->W, 12);
    memcpy(a->fwd, v->W + 4, 12);
    memcpy(a->up, v->W + 8, 12);
    a->have_pos = 1;
}

/* a flat length as the x87 forms it (the products and the sum at 53 bits, the root stored as a float) */
static float flen2(float x, float y) {
    return (float)sqrt((XR)x * x + (XR)y * y);
}
/* GERA: the turn's dot clamped to 1. The CRT's acos gives a NaN for a dot that rounds past 1, which the original then
 * carries into the yaw (the composite lost); with its x87 lengths that is rare, but a vehicle that already faces its
 * target exactly would hit it, so the port clamps (the angle is 0 either way) */
static float dot_clamp(float c) {
    return c > 1.0f ? 1.0f : c < -1.0f ? -1.0f : c;
}

/* ---------------------------------------------------------------- the VehicleAction (component +0x34) */
static void q_put(VQ *q, int id, int tok, int b, int c, float f) {
    if (q->n >= 32) return;
    int k = (q->head + q->n++) % 32;
    q->e[k].id = id;
    q->e[k].tok = tok;
    q->e[k].b = b;
    q->e[k].c = c;
    q->e[k].f = f;
}
static int q_take(VQ *q, int *id, int *tok, int *b, int *c, float *f) {
    if (!q->n) return 0;
    int k = q->head;
    q->head = (q->head + 1) % 32;
    q->n--;
    *id = q->e[k].id;
    *tok = q->e[k].tok;
    *b = q->e[k].b;
    *c = q->e[k].c;
    *f = q->e[k].f;
    return 1;
}
static void act_post(Veh *v, int id, int tok, int b, int c) {
    q_put(&v->xq, id, tok, b, c, 0.0f);
}
static void act_accept(Veh *v, int id, int tok, int b, int c) {
    if (id >= 0 && id < 0x28) v->tokens[id] = tok;
    q_put(&v->iq, id, -1, b, c, 0.0f);
}
/* (to the AI) */
static void complete(Veh *v, int id) {
    if (id >= 0 && id < 0x28 && v->tokens[id] != -1) {
        int t = v->tokens[id];
        v->tokens[id] = -1;
        sm_send(v, t, NULL);
    }
    if (v->tokens[0] != -1) {
        int t = v->tokens[0];
        v->tokens[0] = -1;
        sm_send(v, t, NULL);
    }
    v->a74 = 0;
    v->a75 = 0;
}
static const char *aset_ref(const Veh *v, const char *field) {
    return field_str(v->aset, field);
}
static void play(Veh *v, const char *field) { /* (blend 0.15) */
    const char *ref = field ? aset_ref(v, field) : "";
    v->anim_pending = 1;
    /* none -> 0.15 v-blanks */
    if (!ref[0] || !H.play || H.play(H.ctx, v->obj, ref) != 0) v->anim_pending = 2;
}
static void m_reset(Veh *v) {
    VMotion *m = &v->m;
    float z[3] = { 0, 0, 0 }, qi[4] = { 1, 0, 0, 0 };
    mo_set(v, z, qi);
    m->face = 0;
    m->braking = 0;
    m->turn_brake = 0;
    m->cornering = 0;
    m->turn = 0.0f;
    m->phase = 2;
    m->idle = 1;
    m->turned = 1;
    m->turn_ang = 0.0f;
    m->ab = 1;
}
static void m_start(Veh *v, int face) {
    VMotion *m = &v->m;
    memcpy(m->dest, v->final_dest, 12);
    m->face = (uint8_t)face;
    VRec *old = m->node;
    m->idx = 0;
    m->node = v->npath > 0 ? v->path[0] : NULL;
    if (v->npath > 1 && v->path[1] == old && m->prev == v->path[0]) {
        m->prev = v->path[0];
        m->node = v->path[1];
        m->idx = 1;
    }
    if (!m->stopped) m->ab = 0;
    if (old && old != m->node) {
        m->prev = old;
        m->speed = m->speed * -1.0f;
    }
    m->idle = 0;
    v->mc_mode = 2;
    m->phase = 1;
    m->stopped = 0;
    if (!m->canfly && m->node && dist2_x87_stored(m->node->n->pos, v->ag.pos) > 1.0f) {
        m->turned = 0;
        return;
    }
}
/* (phase 0: the target, 1: the waypoint) */
static void turn_to(Veh *v, float dt) {
    VMotion *m = &v->m;
    float t[3];
    if (m->phase == 0) {
        if (!has_target(v)) {
            m->turned = 1;
            return;
        }
        if (!eagl_percept_aim_pos(&v->ag, t)) memset(t, 0, 12);
    } else if (m->node)
        memcpy(t, m->node->n->pos, 12);
    else
        memset(t, 0, 12);
    float dx = t[0] - v->ag.pos[0], dy = t[1] - v->ag.pos[1];
    float l = flen2(dx, dy);
    if (l != 0.0f) {
        dx = (1.0f / l) * dx;
        dy = dy * (1.0f / l);
    }
    float fx = v->ag.fwd[0], fy = v->ag.fwd[1];
    l = flen2(fx, fy);
    if (l != 0.0f) {
        fx = (1.0f / l) * fx;
        fy = fy * (1.0f / l);
    }
    float a = (float)crt_acos(dot_clamp(fx * dx + fy * dy));
    m->turn_ang = a;
    float step = dt * m->turn_max;
    if (a < 0.001f || a <= step) {
        m->turned = 1;
        if (m->phase == 1) play(v, "StartMove");
        return;
    }
    if (!m->turn_brake) {
        if (m->turn < m->turn_max) {
            float x = m->turn_acc * dt + m->turn;
            m->turn = m->turn_max <= x ? m->turn_max : x;
        }
    } else {
        float x = m->turn - m->turn_acc * dt;
        m->turn = x <= 0.0f ? 0.0f : x;
    }
    m->turn_brake = !((m->turn / m->turn_acc) * m->turn * 0.5f < a);
    float s = m->turn * dt;
    if (s <= a) a = s;
    if (0.0f < fy * dx - dy * fx) a = a * -1.0f;
    m->turn_amt = (step + a) / (step * 2.0f);
    v->var_turn = m->turn_amt; /* TurningLeftAmount */
    mo_set_yaw(v, mo_yaw(v) + a);
}
static float corner_turn(Veh *v, const float pos[3], const float fwd[3], const float dir[3], float dt) {
    VMotion *m = &v->m;
    float c, side;
    if (!m->face) {
        float fx = fwd[0], fy = fwd[1], l = flen2(fx, fy);
        if (l != 0.0f) {
            l = 1.0f / l;
            fy *= l;
            fx = l * fx;
        }
        float dx = dir[0], dy = dir[1];
        l = flen2(dx, dy);
        if (l != 0.0f) {
            l = 1.0f / l;
            dx = l * dx;
            dy = dy * l;
        }
        c = dx * fx + dy * fy;
        side = fy * dx - dy * fx;
    } else {
        float t[3];
        if (!eagl_percept_aim_pos(&v->ag, t)) memset(t, 0, 12);
        float dx = t[0] - pos[0], dy = t[1] - pos[1], l = flen2(dx, dy);
        if (l != 0.0f) {
            l = 1.0f / l;
            dx = l * dx;
            dy = dy * l;
        }
        float fx = fwd[0], fy = fwd[1];
        l = flen2(fx, fy);
        if (l != 0.0f) {
            l = 1.0f / l;
            fy = fy * l;
            fx = l * fx;
        }
        c = fx * dx + fy * dy;
        side = fy * dx - dy * fx;
    }
    if (0.99 <= (double)c) {
        m->turn = 0.0f;
        m->turn_brake = 0;
        return 0.0f;
    }
    float a = (float)crt_acos(dot_clamp(c));
    if (!m->turn_brake) {
        if (m->turn < m->turn_max) {
            float x = m->turn_acc * dt + m->turn;
            m->turn = m->turn_max <= x ? m->turn_max : x;
        }
    } else {
        float x = m->turn - m->turn_acc * dt;
        m->turn = x <= 0.0f ? 0.0f : x;
    }
    m->turn_brake = !((m->turn / m->turn_acc) * m->turn * 0.5f < a);
    float s = m->turn * dt;
    if (s <= a) a = s;
    return 0.0f < side ? a * -1.0f : a;
}
static int at_waypoint(const Veh *v) {
    return v->m.node && !(dist2_x87_stored(v->W + 12, v->m.node->n->pos) > 1.0f);
}
static int stop_check(Veh *v, const float est[3]) {
    VMotion *m = &v->m;
    if (!(v->npath <= m->idx + 1 || !m->canfly) || !m->node) return 0;
    const float *p = m->node->n->pos;
    float sd = (m->speed / m->accel) * m->speed * 0.5f;
    XR d, lim;
    if (!m->cornering) {
        d = dist2_x87_stored(est, p);
        lim = (XR)sd * sd;
    } else {
        d = (XR)dist(est, p) + (XR)((m->speed / (m->accel + m->accel) - m->corner_t) * m->speed);
        lim = sd;
    }
    return d <= lim + (XR)0.001f;
}
static void follow(Veh *v, float dt) {
    VMotion *m = &v->m;
    if (at_waypoint(v)) {
        float lv[3] = { 0, 0, 0 };
        m->braking = 0;
        m->cornering = 0;
        if (m->canfly && !(9.999999974752427e-07 >
                           fabs((XR)m->vel[0] * m->vel[0] + (XR)m->vel[1] * m->vel[1] + (XR)m->vel[2] * m->vel[2]))) {
            lv[0] = m->vel[0] * -1.0f;
            lv[1] = m->vel[1] * -1.0f;
            lv[2] = m->vel[2] * -1.0f;
            norm3(lv);
        }
        claim(v, NULL); /* AI */
        if (m->prev && m->prev->n->state != 0) m->prev->n->state = 1;
        m->prev = m->node;
        m->node->n->state = 2;
        v->cur_node = m->prev; /* AI +0x146c */
        if (m->idx + 1 < v->npath) m->node = v->path[m->idx + 1];
        m->idx++;
        if (!m->canfly)
            m->turned = 0;
        else if (!(9.999999974752427e-07 > fabs((XR)lv[0] * lv[0] + (XR)lv[1] * lv[1] + (XR)lv[2] * lv[2]))) {
            float e[3] = { m->node->n->pos[0] - m->prev->n->pos[0], m->node->n->pos[1] - m->prev->n->pos[1],
                           m->node->n->pos[2] - m->prev->n->pos[2] };
            norm3(e);
            if (e[0] * lv[0] + e[1] * lv[1] + e[2] * lv[2] > -0.9599999785423279f) {
                m->cornering = 1;
                m->braking = 0;
                m->corner_t = 0.0f;
                memcpy(m->corner, e, 12);
                /* +0x20 */
                memcpy(m->curve, m->vel, 12);
                norm3(m->curve);
                float k = m->accel * 2.0f, T = m->speed / k;
                float cx = (e[0] - m->curve[0]) * T * T * k * 0.5f + m->curve[0] * m->speed * T;
                float cy = (e[1] - m->curve[1]) * T * T * k * 0.5f + m->curve[1] * m->speed * T;
                float cz = (e[2] - m->curve[2]) * T * T * k * 0.5f + m->speed * T * m->curve[2];
                /* +0x80: the corner point (only the bank
                   controller reads it) */
                (void)cx;
                (void)cy;
                (void)cz;
            }
        }
        m->ab = 0;
    }
    if (!m->node) return;
    float fwd[3] = { v->ag.fwd[0], v->ag.fwd[1], v->ag.fwd[2] }, pos[3] = { v->ag.pos[0], v->ag.pos[1], v->ag.pos[2] };
    float d[3] = { m->node->n->pos[0] - pos[0], m->node->n->pos[1] - pos[1], m->node->n->pos[2] - pos[2] };
    norm3(d);
    float yd = 0.0f;
    if (m->canfly) yd = corner_turn(v, pos, fwd, d, dt);
    if (m->braking) {
        if (m->speed < 0.0f)
            m->braking = 0;
        else {
            float x = m->speed - m->accel * dt;
            m->speed = x > 0.0f ? x : 0.0f;
        }
    } else if (m->vmax > m->speed) {
        float x = m->accel * dt + m->speed;
        m->speed = m->vmax > x ? x : m->vmax;
    }
    float vel[3];
    if (m->cornering) {
        float x = m->speed - m->accel * m->corner_t * 2.0f;
        if (!(x > 0.0f)) x = 0.0f;
        m->sp_new = m->speed - x;
        m->sp_carry = x;
        m->corner_t += dt;
        if (!(0.0f < x)) m->cornering = 0;
        norm3(m->curve);
        float k = dt * m->sp_carry;
        m->curve[0] *= k;
        m->curve[1] = k * m->curve[1];
        m->curve[2] = k * m->curve[2];
        float s = dt * m->sp_new;
        vel[0] = s * d[0] + m->curve[0];
        vel[1] = m->curve[1] + d[1] * s;
        vel[2] = m->curve[2] + d[2] * s;
    } else {
        float s = m->speed * dt;
        vel[0] = s * d[0];
        vel[1] = d[1] * s;
        vel[2] = d[2] * s;
        m->sp_carry = m->speed;
    }
    memcpy(m->vel, vel, 12);
    float local[3] = { vel[0], vel[1], vel[2] };
    rot_z(local, -mo_yaw(v));
    float qd[4];
    q_euler(qd, yd, 0.0f, 0.0f);
    mo_set(v, local, qd);
    float est[3] = { pos[0] + local[0], pos[1] + local[1], pos[2] + local[2] }; /* (as the engine adds them) */
    if (stop_check(v, est)) {
        if (!m->braking) {
            m->braking = 1;
            play(v, "EndMove");
        }
    } else
        m->braking = 0;
}
static void brake(Veh *v, float dt) {
    VMotion *m = &v->m;
    float x = m->brake * dt + m->speed;
    m->speed = 0.0f < x ? x : 0.0f;
    float d[3] = { m->vel[0], m->vel[1], m->vel[2] };
    XR l = (XR)d[0] * d[0] + (XR)d[1] * d[1] + (XR)d[2] * d[2];
    float len = (float)sqrt(l);
    if (len != 0.0f) {
        float i = 1.0f / len;
        d[0] = i * d[0];
        d[1] = d[1] * i;
        d[2] = d[2] * i;
    }
    float s = m->speed * dt;
    float local[3] = { s * d[0], d[1] * s, d[2] * s };
    rot_z(local, -mo_yaw(v));
    float qd[4];
    q_euler(qd, 0.0f, 0.0f, 0.0f);
    mo_set(v, local, qd);
    if (m->speed <= 0.0f) {
        memset(m->vel, 0, 12);
        m->speed = 0.0f;
        m->stopped = 1;
    }
}
static int end_check(Veh *v) { /* 0 not at the end yet */
    VMotion *m = &v->m;
    if (m->idle || v->mc_mode == 0) return 1;
    if (dist2_x87_stored(v->W + 12, m->dest) > 1.0f) return 0;
    if (m->prev && m->prev->n->state != 0) m->prev->n->state = 1;
    if (m->node) m->node->n->state = 2;
    v->cur_node = m->node;
    m->prev = NULL;
    if (m->canfly && 0.0f < m->speed) {
        m->phase = 3;
        m->brake = (m->speed / m->accel) * m->speed * 0.5f <= 1.5f ? m->accel * -2.0f : m->accel * -4.0f;
        return 1;
    }
    memset(m->vel, 0, 12);
    m->speed = 0.0f;
    m->stopped = 1;
    return 1;
}
static void arrive(Veh *v) {
    m_reset(v);
    q_put(&v->iq, 0x2b, -1, 2, 0, 0.0f);
    v->m.turn_amt = 0.5f;
    v->var_turn = 0.5f;
}
static int vzero(const float a[3]) {
    return fabsf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]) < 9.999999974752427e-07f;
}
static void bank_update(Veh *v) { /* the inputs, each motion step */
    VMotion *m = &v->m;
    VBank *b = &v->bk;
    if (m->cornering && !vzero(m->curve) && !vzero(m->corner)) {
        memcpy(b->curve, m->curve, 12);
        memcpy(b->e, m->corner, 12);
    } else {
        memset(b->curve, 0, 12);
        memset(b->e, 0, 12);
    }
    memcpy(b->M, v->W, 64);
    b->ratio = m->speed / m->vmax;
    b->turn = m->turn_amt;
    b->braking = m->braking;
    if (!vzero(m->vel)) {
        memcpy(b->dir, m->vel, 12);
        float l = (float)sqrt((XR)b->dir[0] * b->dir[0] + (XR)b->dir[1] * b->dir[1] + (XR)b->dir[2] * b->dir[2]);
        if (l != 0.0f) {
            float i = 1.0f / l;
            b->dir[0] *= i;
            b->dir[1] *= i;
            b->dir[2] *= i;
        }
        b->ratio = (float)((XR)b->ratio * sqrt((XR)b->dir[0] * b->dir[0] + (XR)b->dir[1] * b->dir[1]));
    }
}
static void m_step(Veh *v, float dt) {
    VMotion *m = &v->m;
    if (m->phase == 0) {
        if (!m->turned)
            turn_to(v, dt);
        else
            arrive(v);
    } else if (m->phase == 1) {
        if (!m->canfly && !m->turned)
            turn_to(v, dt);
        else if (!end_check(v))
            follow(v, dt);
        else if (m->phase == 3)
            brake(v, dt);
        else
            arrive(v);
    } else if (m->phase == 3) {
        if (0.0f < m->speed)
            brake(v, dt);
        else
            arrive(v);
    }
    bank_update(v);
}

/* the action's state machine: 0 root, 1 stopped, 2 move, 3 move facing the target (under 2), 4 the idle
 * (request 7: turn to the target, the Idle entry), 5 (request 8, the Idle entry) */
static void go(Veh *v, int s) {
    v->atarget = s;
    v->atrans = 1;
}
static int a_handle(Veh *v, int s, int e, float f) {
    VMotion *m = &v->m;
    for (;;) {
        switch (s) {
            case 0:
                if (e == 0) {
                    v->a74 = 1;
                    return 1;
                }
                if (e == 2) {
                    go(v, 2);
                    return 1;
                }
                if (e == 3) {
                    go(v, 3);
                    return 1;
                }
                if (e == 5) {
                    play(v, "HitReaction");
                    return 1;
                }
                if (e == 7) {
                    if (v->ast == 2 || v->ast == 3)
                        vehai_log("vehicle %s: [veh] an idle request (7) ends the move (action %d)", v->name, v->ast);
                    go(v, 4);
                    return 1;
                }
                if (e == 8) {
                    go(v, 5);
                    return 1;
                }
                return 0;
            case 1:
                if (e == -1) {
                    m_reset(v);
                    return 1;
                }
                if (e == -2 || e == 1) return 1;
                s = 0;
                continue;
            case 5:
                if (e == -1) {
                    v->a75 = 1;
                    play(v, "Idle");
                    return 1;
                }
                if (e == -2) {
                    v->a75 = 0;
                    complete(v, 8);
                    return 1;
                }
                if (e == 0x28) {
                    go(v, 1);
                    return 1;
                }
                if (e == 1 || e == 4 || e == 2 || e == 3) return 1;
                s = 0;
                continue;
            case 3:
                if (e == -1) {
                    if (m->idle) m_start(v, 1);
                    return 1;
                }
                if (e == -2) {
                    if (m->idle) {
                        v->a158 = v->a15a = v->a15b = 0;
                        m_reset(v);
                        complete(v, 3);
                    }
                    return 1;
                }
                if (e == 0x2b) {
                    go(v, 1);
                    return 1;
                }
                if (e == 4) {
                    if (!v->a15b) {
                        v->a15b = 1;
                        v->anim_pending = 2;
                    }
                    return 1;
                }
                /* (telegram 0xce to the AI: unhandled) */
                if (e == 0x28) {
                    v->a15b = 0;
                    complete(v, 4);
                    return 1;
                }
                if (e == 2 || e == 3) return 1;
                s = 2;
                continue;
            case 4:
                if (e == -1) {
                    v->a75 = 1;
                    play(v, "Idle");
                    m->phase = 0;
                    m->turned = 0;
                    return 1;
                }
                if (e == -3) {
                    if (!m->turned) {
                        m_step(v, f);
                        if (!v->a158) {
                            if (!v->a159 && 0.05f < m->turn_ang) v->a159 = 1;
                            v->a158 = 1;
                        }
                    }
                    return 1;
                }
                if (e == -2) {
                    v->a75 = 0;
                    v->a158 = v->a159 = 0;
                    m_reset(v);
                    complete(v, 7);
                    return 1;
                }
                if (e == 0x28) {
                    go(v, 1);
                    return 1;
                }
                if (e == 0x2b || e == 1 || e == 7) return 1;
                s = 0;
                continue;
            case 2:
                if (e == -1) {
                    if (m->idle) m_start(v, 0);
                    return 1;
                }
                if (e == -3) {
                    if (!m->idle) {
                        m_step(v, f);
                        return 1;
                    }
                    if (m->idle) {
                        v->a158 = v->a15a = 0;
                        m_reset(v);
                        complete(v, 2);
                    }
                    go(v, 1);
                    return 1;
                }
                if (e == -2) {
                    if (m->idle) {
                        v->a158 = v->a15a = 0;
                        m_reset(v);
                        complete(v, 2);
                    }
                    return 1;
                }
                if (e == 0x2b) {
                    go(v, 1);
                    return 1;
                }
                if (e == 0x28) {
                    play(v, "Move");
                    return 1;
                }
                if (e == 1) {
                    m_reset(v);
                    if (m->idle) {
                        v->a158 = v->a15a = 0;
                        m_reset(v);
                        complete(v, 2);
                    }
                    go(v, 1);
                    return 1;
                }
                if (e == 2 || e == 3 || e == 4) return 1;
                s = 0;
                continue;
            default: return 0;
        }
    }
}
static void a_process(Veh *v) {
    int id, tok, b, c;
    float f;
    while (q_take(&v->iq, &id, &tok, &b, &c, &f)) {
        a_handle(v, v->ast, id, f);
        while (v->atrans) {
            VQ keep = { .head = 0, .n = 0 }; /* queued 0x28 events are dropped */
            int i2, t2, b2, c2;
            float f2;
            while (q_take(&v->iq, &i2, &t2, &b2, &c2, &f2))
                if (i2 != 0x28) q_put(&keep, i2, t2, b2, c2, f2);
            v->iq = keep;
            v->atrans = 0;
            a_handle(v, v->ast, -2, 0.0f);
            v->ast = v->atarget;
            a_handle(v, v->ast, -1, 0.0f);
        }
    }
}
static void act_update(Veh *v, float dt) {
    a_process(v);
    int id, tok, b, c;
    float f;
    while (v->xq.n) {
        int k = v->xq.head;
        if ((v->a75 || v->a74) && v->xq.e[k].id != 0) break;
        q_take(&v->xq, &id, &tok, &b, &c, &f);
        act_accept(v, id, tok, b, c);
        a_process(v);
    }
    q_put(&v->iq, -3, -1, 2, 0, dt);
    a_process(v);
    if (v->anim_pending == 2) {
        v->anim_pending = 0;
        q_put(&v->iq, 0x28, -1, 2, 0, 0.0f);
    } /* 0.15 timer */
}

/* ---------------------------------------------------------------- creation */

static void veh_start(Veh *v) {
    /* GERA keeps the bpd-time parts; the run-time state is made when the object comes alive */
    memset(&v->ag, 0, sizeof(v->ag));
    memset(&v->ap, 0, sizeof(v->ap));
    v->ragdoll = 0;
    v->dead = 0;
    v->state = 0;
    v->firing = 0;
    v->knock_ok = 1;
    v->last = v->cur = v->pending = NULL;
    v->forced = 0x10;
    v->busy = 0;
    v->fails = 0;
    v->claimed = v->reserved = NULL;
    v->cur_node = NULL;
    v->npath = 0;
    v->mc_mode = 0;
    eagl_timer_stop(&v->t_choose);
    eagl_timer_stop(&v->t_fire);
    eagl_timer_stop(&v->t_resee);
    memset(&v->iq, 0, sizeof(v->iq));
    memset(&v->xq, 0, sizeof(v->xq));
    for (int i = 0; i < 0x28; i++) v->tokens[i] = -1;
    v->ast = 0;
    v->atrans = 0;
    v->a74 = v->a75 = v->a158 = v->a159 = v->a15a = v->a15b = 0;
    v->anim_pending = 0;
    v->var_xy = 0.0f;
    v->var_up = 0.5f;
    v->var_turn = 0.0f;
    v->var_hit = 0.0f;
    v->var_cos = 0.0f;
    v->var_dmg = 0.0f;
    v->shots = 0;
    /* the composite's orientation: +0x188 from the placement, +0x178 a copy, no deltas */
    if (H.matrix) H.matrix(H.ctx, v->obj, v->W);
    { /* (the placement's quaternion: the one whose transposed is the object's matrix) */
        float T[16];
        for (int r = 0; r < 4; r++)
            for (int k = 0; k < 4; k++) T[r * 4 + k] = v->W[k * 4 + r];
        q_from_matrix(T, v->q188);
        q_norm(v->q188);
        memcpy(v->q178, v->q188, 16);
    }
    v->qd[0] = 1.0f;
    v->qd[1] = v->qd[2] = v->qd[3] = 0.0f;
    memset(v->dpos, 0, sizeof(v->dpos));
    /* the encounter (the squad's) and its team; the perception agent (in the AI list) */
    v->enc = H.encounter ? (EaglEncTable *)H.encounter(H.ctx, v->squad_crc, &v->team) : NULL;
    eagl_percept_agent_init(&v->ag, 3, v->team, v->enc, 1.0f, v, v->name);
    /* the viewer's sight ray ignores the vehicle's own composite: the vehicle AI keeps the NPC base viewer
     * (at AI +0xb0c, doesn't replace it), whose ray runs from the AI's copy of
     * its position (+0x40: the composite's, through) + 1.5
     * to the candidate's eye and passes the AI +0x20 interface's: the VehicleAIComponent's +0x24 iface
     * component +0x2c (the owner's: the composite's +0xd4 part) = the composite itself, whose puts every bone proxy's
     * body in the ray's ignore list */
    v->ag.self_obj1 = v->obj + 1;
    v->sq = H.squad ? H.squad(H.ctx, v->squad_crc) : NULL;
    /* the behaviours (the base for all five; CanFly adds LOSMove and StrafeAttack) */
    const BehClass *cls[5] = { &C_ATTACK, &C_COVER, &C_LOS, &C_FLYOVER, &C_STRAFE };
    for (int i = 0; i < 5; i++) {
        memset(&v->beh[i], 0, sizeof(Beh));
        v->beh[i].c = cls[i];
        v->beh[i].v = v;
        v->beh[i].enabled = 1;
        v->beh[i].cool = -1.0f;
    }
    v->nset = 0;
    v->set[v->nset] = &v->beh[0];
    v->w[v->nset++] = 2.0f;
    v->set[v->nset] = &v->beh[1];
    v->w[v->nset++] = 0.1f;
    int canfly = field_int(v->arch, "CanFly", 0) != 0;
    if (canfly) {
        v->set[v->nset] = &v->beh[2];
        v->w[v->nset++] = 1.0f;
        v->set[v->nset] = &v->beh[4];
        v->w[v->nset++] = 2.0f;
    }
    /* the miss offset's decay (StartFireMissOffset / TimeTillPerfectAim / 60, or the offset itself) */
    float tt = field_number(v->arch, "TimeTillPerfectAim"), so = field_number(v->arch, "StartFireMissOffset");
    v->miss_decay = 9.999999747378752e-06f < tt ? (float)(((XR)so / tt) * (XR)0.01666666753590107f) : so;
    v->miss = 0.0f;
    /* the motion controller */
    memset(&v->m, 0, sizeof(v->m));
    VMotion *m = &v->m;
    m->idle = 1;
    m->turned = 1;
    m->phase = 2;
    m->ab = 1;
    m->canfly = (uint8_t)canfly;
    m->vmin = field_number(v->arch, "MinMoveSpeed") * 0.01666666753590107f;
    m->vmax = field_number(v->arch, "MaxMoveSpeed") * 0.01666666753590107f;
    m->accel = field_number(v->arch, "Acceleration") * 0.00027777778450399637f;
    m->turn_max = field_number(v->arch, "MaxTurnRate") * 0.00029088821611367166f;
    m->turn_acc = field_number(v->arch, "TurnRateAcceleration") * 4.848136995860841e-06f;
    /* the bank controller: on JO_character_root, the archetype's angles and rate in radians */
    memset(&v->bk, 0, sizeof(v->bk));
    v->bk.joint = H.joint ? H.joint(H.ctx, v->obj, "JO_character_root") : -1;
    v->bk.maxpy = field_number(v->arch, "MaxPitchYawAngle") * 0.01745329238474369f;
    v->bk.maxbank = field_number(v->arch, "MaxBankAngle") * 0.01745329238474369f;
    v->bk.rate = field_number(v->arch, "MaxPitchYawRate") * 0.01745329238474369f;
    /* the AI's copy, the AI list, the AP state (a second random aggression) */
    sync_kinematics(v);
    eagl_percept_agent_link(&v->ag);
    v->ap.aggr = frand(0.25f, 0.75f); /* (the AI's constructor) */
    v->ap.tick_aggr = field_number(v->arch, "perTickDeltaAggression");
    v->ap.fired_aggr = field_number(v->arch, "deltaAggressionScalerOnIFiredWeapon");
    v->ap.aggr = frand(0.25f, 0.75f);
    v->ap.press = 0.0f;
    v->ap.hold = 0.0f;
    if (v->sq) eagl_squad_add(v->sq, &v->ag); /* (AI +0x1030) */
    if (H.joined) H.joined(H.ctx, v->obj);
    /* the state machine's Enter: the alert vision, the fire period, the target */
    float fov = field_number(v->arch, "FieldOfViewAlert");
    eagl_percept_vision_vehicle(&v->ag, field_number(v->arch, "VisionDepthAlert"), fov, v->team);
    float sps = field_number(v->arch, "ShotsPerSecond");
    v->fire_period = (float)((XR)60.0f / sps);
    if (v->fire_period <= 0.0f) v->fire_period = 30.0f;
    /* GERA departure: a vehicle the checkpoint restore made again (alive at the save, so in its fight) finds its
     * encounter idle: the Encounter, its trigger and its target table have no checkpoint state (no 0x207) and the
     * restart makes them anew. Its only target source is that table (CAttackState's select, the 0x80 / 0x76
     * telegrams; vision adds to it within FieldOfViewAlert), so in the original it hovers at its nearest cover
     * node until the player happens into its view (1_55's helicopter after save point 3: it parks facing away).
     * Here its encounter learns of the player at once, as "squads start aware" does at the start. */
    if (v->ck_restored) {
        v->ck_restored = 0;
        if (v->enc && !v->enc->started) {
            vehai_log("vehicle %s: [veh] made again by the checkpoint: its encounter learns of the player (GERA)",
                      v->name);
            eagl_percept_enc_learn_hostiles(v->enc);
        }
    }
    eagl_percept_select(&v->ag);
    /* the creation telegram 0x4e (the component -> the state machine): CAttackState */
    v->state = 1;
    vehai_log(
        "vehicle %s: created (%s, squad %#x, team %d, %d behaviours, speed %.1f m/s, turn %.0f deg/s, fire every %.1f v-blanks)",
        v->name, v->arch ? v->arch->name : "no archetype", (unsigned)v->squad_crc, v->team, v->nset,
        field_number(v->arch, "MaxMoveSpeed"), field_number(v->arch, "MaxTurnRate"), v->fire_period);
}

int eagl_vai_load(const Bpd *b, const uint8_t *astar, uint32_t asz, const EaglVaiHost *host) {
    eagl_vai_reset();
    H = *host;
    g_b = b;
    g_clock = 0.0f;
    graph_load(astar, asz);
    for (uint32_t i = 0; i < b->nobj; i++) {
        const BpdObject *c = &b->obj[i];
        if (strcmp(c->cls, "VehicleAIComponent")) continue;
        const char *def = field_str(c, "ObjectDefBinding");
        for (uint32_t k = 0; k < b->nobj; k++) {
            const BpdObject *o = &b->obj[k];
            if (strcmp(o->cls, "SkeletalCompositeObject") || strcmp(field_str(o, "ChildType"), def)) continue;
            int obj = H.obj_of_inst ? H.obj_of_inst(H.ctx, k) : -1;
            if (obj < 0) {
                vehai_log("vehicle: %s has no placed object", o->name);
                continue;
            }
            Veh *n = realloc(g_v, (size_t)(g_nv + 1) * sizeof(Veh));
            if (!n) continue;
            g_v = n;
            Veh *v = &g_v[g_nv++];
            memset(v, 0, sizeof(*v));
            v->obj = obj;
            v->o = o;
            v->aic = c;
            snprintf(v->name, sizeof(v->name), "%s", o->name);
            v->arch = named(field_str(c, "ArchetypeFile"));
            v->aset = v->arch ? named(field_str(v->arch, "AnimationFile")) : NULL;
            const char *sq = field_str(o, "Squad");
            v->squad_crc = sq[0] ? eagl_crc32(sq) : 0;
            vehai_log("vehicle %s (%s): archetype %s, animation set %s, squad %s", o->name, def,
                      v->arch ? v->arch->name : "-", v->aset ? v->aset->name : "-", sq);
        }
    }
    int nl = 0;
    for (int i = 0; i < g_nrec; i++) nl += g_rec[i].nlinks;
    vehai_log("vehicle graph: %d nodes, %d links, %d group connections; %d vehicles", g_nrec, nl, g_nconn, g_nv);
    return g_nv;
}
void eagl_vai_reset(void) {
    for (int i = 0; i < g_nv; i++)
        if (g_v[i].was_alive) eagl_percept_agent_unlink(&g_v[i].ag);
    free(g_v);
    g_v = NULL;
    g_nv = 0;
    free(g_rec);
    g_rec = NULL;
    g_nrec = 0;
    free(g_conn);
    g_conn = NULL;
    g_nconn = 0;
    memset(g_sn, 0, sizeof(g_sn));
}
int eagl_vai_count(void) {
    return g_nv;
}
int eagl_vai_index(int obj) {
    for (int i = 0; i < g_nv; i++)
        if (g_v[i].obj == obj) return i;
    return -1;
}
/* from the vehicle's DestructableComponent: AIVehicle +0xe74 = its hit points, +0xe78 raised to them (only
 * when above) */
void eagl_vai_set_health(int obj, float hp) {
    int i = eagl_vai_index(obj);
    if (i < 0) return;
    g_v[i].ag.hp = hp;
    if (hp > g_v[i].ag.hp_max) g_v[i].ag.hp_max = hp;
}
/* AIVehicle (+0xe74 / +0xe78) */
int eagl_vai_health(int obj, float *hp, float *hp_max) {
    int i = eagl_vai_index(obj);
    if (i < 0) return 0;
    *hp = g_v[i].ag.hp;
    *hp_max = g_v[i].ag.hp_max;
    return 1;
}
int eagl_vai_has_object(int obj) {
    return eagl_vai_index(obj) >= 0;
}
struct EaglAgent *eagl_vai_agent(int i) {
    return i >= 0 && i < g_nv && g_v[i].was_alive ? &g_v[i].ag : NULL;
}

static void timers(Veh *v, float vb) {
    EaglTimer *T[3] = { &v->t_choose, &v->t_fire, &v->t_resee };
    for (int k = 0; k < 3; k++)
        if (T[k]->on && (T[k]->left -= vb) <= 0.0f) {
            T[k]->on = 0;
            sm_send(v, T[k]->msg, NULL);
        }
    if (v->cur && v->cur->t.on && (v->cur->t.left -= vb) <= 0.0f) {
        v->cur->t.on = 0;
        if (v->cur->c->msg) v->cur->c->msg(v->cur, v->cur->t.msg);
    }
}
void eagl_vai_step(float vb) {
    g_clock += vb * 0.01666666753590107f;
    for (int i = 0; i < g_nv; i++) {
        Veh *v = &g_v[i];
        int alive = !H.alive || H.alive(H.ctx, v->obj);
        if (!alive) {
            if (v->was_alive) {
                eagl_percept_agent_unlink(&v->ag);
                v->was_alive = 0;
            }
            continue;
        }
        if (!v->was_alive) {
            v->was_alive = 1;
            veh_start(v);
        }
        /* +0x1ec: the bodies move it (eagl_destr.c) */
        if (v->ragdoll) {
            if (H.matrix) H.matrix(H.ctx, v->obj, v->W);
            timers(v, vb);
            continue;
        }
        composite_update(v);
        if (!v->ragdoll && !v->dead) ai_update(v, vb);
        /* the component: AI, */
        sync_kinematics(v);
        if (!v->dead) act_update(v, vb); /* then the VehicleAction */
        timers(v, vb);
    }
}
void eagl_vai_enc_telegram(void *enc, int msg) {
    for (int i = 0; i < g_nv; i++) {
        Veh *v = &g_v[i];
        if (!v->was_alive || (void *)v->enc != enc) continue;
        sm_send(v, msg == 0x76 ? M_TELE76 : M_TELE80, NULL);
    }
}
void eagl_vai_anim_done(int obj) { /* the listener (action +4): 0x28 */
    int i = eagl_vai_index(obj);
    if (i < 0 || !g_v[i].was_alive) return;
    g_v[i].anim_pending = 0;
    q_put(&g_v[i].iq, 0x28, -1, 2, 0, 0.0f);
}
void eagl_vai_damage_msg(int obj, int type, const float src[3]) { /* CAttackState 0x2e */
    int i = eagl_vai_index(obj);
    if (i < 0) return;
    Veh *v = &g_v[i];
    if (!v->was_alive || v->state != 1 || type != 5 || !v->knock_ok || !src) return;
    float d[3] = { v->ag.pos[0] - src[0], v->ag.pos[1] - src[1], v->ag.pos[2] - src[2] };
    norm3(d);
    /* the hit location 0 .. 7 */
    float r = d[0] * v->ag.right[0] + d[1] * v->ag.right[1] + d[2] * v->ag.right[2];
    float f = d[0] * v->ag.fwd[0] + d[1] * v->ag.fwd[1] + d[2] * v->ag.fwd[2];
    int loc;
    if (0.0f > f)
        loc = -0.924f > r ? 3 : -0.383f > r ? 4 : r > 0.924f ? 2 : r > 0.383f ? 5 : 0;
    else
        loc = -0.924f > r ? 3 : -0.383f > r ? 6 : r > 0.924f ? 2 : r > 0.383f ? 7 : 1;
    v->knock_ok = 0;
    v->var_hit = (float)loc;    /* HitLocation */
    act_accept(v, 5, -1, 2, 0); /* action */
    vehai_log("vehicle %s: explosion hit, location %d", v->name, loc);
}
void eagl_vai_enter_ragdoll(int obj) {
    int i = eagl_vai_index(obj);
    if (i < 0 || !g_v[i].was_alive) return;
    g_v[i].ragdoll = 1; /* SCO +0x1ec: the AI's updates stop */
    sm_send(&g_v[i], M_RAGDOLL, NULL);
}
void eagl_vai_died(int obj) {
    int i = eagl_vai_index(obj);
    if (i < 0 || !g_v[i].was_alive || g_v[i].dead) return;
    sm_send(&g_v[i], M_DIED, NULL);
    g_v[i].dead = 1;
}
void eagl_vai_agent_gone(struct EaglAgent *a) {
    (void)a;
} /* (the percept layer drops it) */
void eagl_vai_set_damaged(int obj) {
    int i = eagl_vai_index(obj);
    if (i >= 0) g_v[i].var_dmg = 1.0f;
}
void eagl_vai_ckpt_restored(int obj) {
    int i = eagl_vai_index(obj);
    if (i >= 0 && !g_v[i].was_alive) g_v[i].ck_restored = 1;
}
/* ---------------------------------------------------------------- the bank controller's evaluate */
/* a world axis into the joint's space: x the composite's inverse (the rows' dots), then x the
 * joint pose rotation's inverse (rows from (x y z w)) */
static void to_joint(const float M[16], const float q[4], const float in[3], float out[3]) {
    float o[3];
    for (int i = 0; i < 3; i++) o[i] = M[i * 4 + 2] * in[2] + M[i * 4 + 1] * in[1] + in[0] * M[i * 4];
    float x = q[0], y = q[1], z = q[2], w = q[3], z2 = z * 2.0f, y2 = y * 2.0f, xx2 = x * 2.0f * x, xw2 = x * 2.0f * w;
    float B[9] = { 1.0f - (z2 * z + y2 * y), y2 * x + z2 * w,       z2 * x - y2 * w,
                   y2 * x - z2 * w,          1.0f - (z2 * z + xx2), z2 * y + xw2,
                   z2 * x + y2 * w,          z2 * y - xw2,          1.0f - (y2 * y + xx2) };
    for (int i = 0; i < 3; i++) out[i] = B[i * 3 + 2] * o[2] + B[i * 3 + 1] * o[1] + o[0] * B[i * 3];
}
static void qnorm4(float q[4]) {
    float i = 1.0f / sqrtf(q[3] * q[3] + q[2] * q[2] + q[1] * q[1] + q[0] * q[0]);
    q[0] *= i;
    q[1] *= i;
    q[2] *= i;
    q[3] *= i;
}
static void axis_q(float ang, const float ax[3], float q[4]) { /* (sin, cos of the half angle, each <= 1) */
    long double h = (long double)ang * 0.5L;
    float c = (float)cosl(h), s = (float)sinl(h);
    if (!(c <= 1.0f)) c = 1.0f;
    if (!(s <= 1.0f)) s = 1.0f;
    q[0] = s * ax[0];
    q[1] = s * ax[1];
    q[2] = s * ax[2];
    q[3] = c;
    qnorm4(q);
}
static void q_post(float p[4], const float q[4]) { /* the pose x q (the inline product) */
    float a0 = p[0], a1 = p[1], a2 = p[2], a3 = p[3];
    p[0] = (a3 * q[0] - a2 * q[1]) + a0 * q[3] + a1 * q[2];
    p[1] = ((a3 * q[1] + a2 * q[0]) - a0 * q[2]) + a1 * q[3];
    p[2] = (a2 * q[3] - a1 * q[0]) + a3 * q[2] + a0 * q[1];
    p[3] = a3 * q[3] - (a2 * q[2] + a1 * q[1] + a0 * q[0]);
    qnorm4(p);
}
static float rate_to(float cur, float target, float step) { /* toward the target by at most step */
    float n;
    int past;
    if (target <= cur) {
        n = cur - step;
        past = n < target;
    } else {
        n = step + cur;
        past = target < n;
    }
    return past || target == n ? target : n;
}
static void bank_eval(VBank *b, float dt, EaglJointPose *P) { /* (dt in seconds) */
    if (b->off || b->joint < 0) return;
    if (vzero(b->dir) && vzero(b->paxis)) return;
    const float *src = vzero(b->dir) ? b->paxis : b->dir;
    float ax[3] = { src[2] * 0.0f - src[1], src[0] - src[2] * 0.0f, src[1] * 0.0f - src[0] * 0.0f }; /* up x src */
    float *q = P[b->joint].q;
    to_joint(b->M, q, ax, ax);
    float il = 1.0f / sqrtf(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
    ax[0] *= il;
    ax[1] *= il;
    ax[2] *= il;
    /* the pitch: MaxPitchYawAngle x the speed ratio, about the side axis */
    float target = fabsf(b->ratio) * b->maxpy;
    if (b->ratio < 0.0f) target *= -1.0f;
    if (!vzero(b->paxis) && b->paxis[0] * ax[0] + b->paxis[1] * ax[1] + b->paxis[2] * ax[2] < 0.0f) b->pitch *= -1.0f;
    memcpy(b->paxis, ax, 12);
    b->pitch = rate_to(b->pitch, target, b->rate * dt);
    float qp[4];
    axis_q(b->pitch, ax, qp);
    q_post(q, qp);
    if (!vzero(b->curve) && !vzero(b->e)) {
        float fc[3] = { b->curve[0], b->curve[1], 0.0f }, fe[3] = { b->e[0], b->e[1], 0.0f };
        if (!vzero(fc) && !vzero(fe)) { /* the bank: about the travel direction */
            float d[3] = { b->dir[0], b->dir[1], b->dir[2] };
            if (fc[1] * fe[0] - fe[1] * fc[0] < 0.0f) {
                d[0] *= -1.0f;
                d[1] *= -1.0f;
                d[2] *= -1.0f;
            }
            float l = (float)sqrt((XR)d[0] * d[0] + (XR)d[1] * d[1] + (XR)d[2] * d[2]);
            if (l != 0.0f) {
                float i = 1.0f / l;
                d[0] *= i;
                d[1] *= i;
                d[2] *= i;
            }
            to_joint(b->M, q, d, d);
            float i2 = 1.0f / sqrtf(d[2] * d[2] + d[1] * d[1] + d[0] * d[0]);
            b->baxis[0] = i2 * d[0];
            b->baxis[1] = i2 * d[1];
            b->baxis[2] = i2 * d[2];
            /* (the carried velocity is not unit: the dot is the original's) */
            float t2 = (1.0f - (fe[0] * fc[0] + fe[1] * fc[1] + 1.0f) * 0.5f) * b->maxbank;
            b->bank = rate_to(b->bank, t2, b->rate * dt);
            float qb[4];
            axis_q(b->bank, b->baxis, qb);
            float a0 = q[0], a1 = q[1], a2 = q[2], a3 = q[3];
            q[0] = (qb[0] * a3 - a2 * qb[1]) + a1 * qb[2] + qb[3] * a0;
            q[1] = ((qb[1] * a3 + a2 * qb[0]) - qb[2] * a0) + a1 * qb[3];
            q[2] = ((a2 * qb[3] + qb[2] * a3) - a1 * qb[0]) + qb[1] * a0;
            q[3] = qb[3] * a3 - (qb[0] * a0 + a1 * qb[1] + a2 * qb[2]);
            qnorm4(q);
        }
    } else if (0.0f < fabsf(b->bank)) { /* no corner: the bank back to 0 */
        float n;
        int past;
        if (b->bank <= 0.0f) {
            n = b->rate * dt + b->bank;
            past = 0.0f < n;
        } else {
            n = b->bank - b->rate * dt;
            past = n < 0.0f;
        }
        b->bank = past || n == 0.0f ? 0.0f : n;
        float qb[4];
        axis_q(b->bank, b->baxis, qb);
        q_post(q, qb);
    }
    /* the root sinks up to 3 m as the speed drops (1.5 m/s), back up at 0.5 m/s when faster or braking */
    float st = (1.0f - fabsf(b->ratio)) * 3.0f;
    if (st < b->sink || b->braking || b->ratio <= 0.0f) {
        float n = b->sink - dt * 0.5f;
        b->sink = n <= 0.0f ? 0.0f : n;
    } else {
        float n = dt * 1.5f + b->sink;
        b->sink = st <= n ? st : n;
    }
    P[b->joint].p[2] -= b->sink;
}
int eagl_vai_pose(int obj, EaglJointPose *pose, float dt) {
    int i = eagl_vai_index(obj);
    if (i < 0 || !g_v[i].was_alive) return 0;
    bank_eval(&g_v[i].bk, dt, pose);
    return g_v[i].bk.joint >= 0;
}
int eagl_vai_hitpoints(int obj, float *hp, float *dhp) { /* PostCreationInit */
    int i = eagl_vai_index(obj);
    if (i < 0) return 0; /* (a composite without a VehicleAIComponent: no message) */
    /* HitPoints through (the int as stored; 0 without an archetype): as a float;
     * DamageStateHPPercentage_float x the int, rounded to float (x87, 53 bits) */
    int32_t n = field_int(g_v[i].arch, "HitPoints", 0);
    *hp = (float)n;
    *dhp = (float)((double)field_number(g_v[i].arch, "DamageStateHPPercentage_float") * (double)n);
    return 1;
}
/* PostCreationInit payload +8..+0x10 */
int eagl_vai_post_init(int obj, float *inacc, float *miss, float *ttpa) {
    int i = eagl_vai_index(obj);
    if (i < 0) return 0;
    /* (0 without an archetype) */
    *inacc = field_number(g_v[i].arch, "Inaccuracy");
    *miss = field_number(g_v[i].arch, "StartFireMissOffset");
    *ttpa = field_number(g_v[i].arch, "TimeTillPerfectAim");
    return 1;
}
void eagl_vai_describe(void (*log)(const char *line)) {
    char b[384];
    for (int i = 0; i < g_nv; i++) {
        const Veh *v = &g_v[i];
        if (!v->was_alive) continue;
        const EaglAgent *t = v->ag.ti.h.agent;
        snprintf(b, sizeof(b),
                 "vehicle %s: %s, %s, target %s, aggr %.2f, pos (%.1f %.1f %.1f) yaw %.1f, speed %.2f m/s, "
                 "phase %d node %s (%d/%d), action %d, %s, %u shots, miss %.2f, tilt pitch %.1f bank %.1f sink %.2f",
                 v->name,
                 v->state == 2   ? "ragdoll"
                 : v->state == 1 ? "attack"
                                 : "root",
                 v->cur ? v->cur->c->name : "-", t && t->name ? t->name : "-", v->ap.aggr, v->W[12], v->W[13], v->W[14],
                 mo_yaw(v) * 57.29578f, v->m.speed * 60.0f, v->m.phase, v->m.node ? v->m.node->n->name : "-", v->m.idx,
                 v->npath, v->ast, v->firing ? "firing" : "not firing", (unsigned)v->shots, v->miss,
                 v->bk.pitch * 57.29578f, v->bk.bank * 57.29578f, v->bk.sink);
        log(b);
    }
}

/* the level's teardown: the vehicles' AI: eagl_vai_reset, the host and clock; every static of the
 * level's as at the process start (eagl_reset.h) */
// clang-format off
#define EAGL_VAI_LEVEL_FREE_INIT(X)                                                                                    \
    X(H) X(g_nrec) X(g_rec) X(g_b) X(g_sn) X(g_nconn) X(g_conn) X(g_nv) X(g_v) X(g_clock)
// clang-format on
#define EAGL_VAI_LEVEL_FREE_ZERO(X)
LEVEL_STATE(EAGL_VAI_LEVEL_FREE_INIT, EAGL_VAI_LEVEL_FREE_ZERO)
void eagl_vai_level_free(void) {
    eagl_vai_reset();
    level_state_reset();
}
