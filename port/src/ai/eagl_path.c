/* AI path planning (see eagl_path.h). Original GERA code. */
#include "ai/eagl_path.h"
#include "core/eagl_reset.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ mesh helpers */
static const float *area_vertex(const EaglNav *n, int area, int k) {
    return n->v + 3 * n->a[area].vi[k];
}
static int neighbour_area(const EaglNav *n, int area, int k) {
    const uint8_t *r = n->a[area].nb + 4 * k;
    return (r[0] | r[1] << 8) & 0x3fff;
}
static int neighbour_edge_v0(const EaglNav *n, int area, int k) {
    return n->a[area].nb[4 * k + 2];
}
static int neighbour_edge_v1(const EaglNav *n, int area, int k) {
    return n->a[area].nb[4 * k + 3];
}
/* The distance helpers run on the x87 and return the unrounded value (the game's control word 0x27f: 53-bit, the
 * Vita's double); each caller rounds to float where the original does (checked against the original in
 * an emulator) */
static double dist_sq_xy(const float *a, const float *b) { /* dx^2 + dy^2 */
    double x = (double)a[0] - b[0], y = (double)a[1] - b[1];
    return x * x + y * y;
}
static double dist_xy(const float *a, const float *b) { /* sqrt(dy^2 + dx^2) */
    double x = (double)a[0] - b[0], y = (double)a[1] - b[1];
    return sqrt(y * y + x * x);
}
static double dist_xyz(const float *a, const float *b) { /* sqrt((dz^2 + dy^2) + dx^2) */
    double x = (double)a[0] - b[0], y = (double)a[1] - b[1], z = (double)a[2] - b[2];
    return sqrt((z * z + y * y) + x * x);
}

static int (*g_zones)(void *, int32_t *, int);
static void *g_zones_ctx;
void eagl_path_set_zones(int (*zones)(void *ctx, int32_t *ids, int max), void *ctx) {
    g_zones = zones;
    g_zones_ctx = ctx;
}
int eagl_path_area(const EaglNav *n, const float p[3]) {
    /* the branch: the zones the world has loaded (+0xc4: +0xf4 count, list +0x104 of
     * compartments whose +0xc4 is the zone id, in list order: the oldest first). A zone without a nav zone
     * gives no area. The first area that holds p with the smallest |z - its mean height| wins (strict <).
     * Without a provider: all the file's zones, in order. (The engine copies the ids into a 4-entry stack array.) */
    int best = -1;
    float bz = 1000000.0f;
    if (!n || !n->nareas) return -1;
    int32_t ids[32];
    int nz;
    if (g_zones)
        nz = g_zones(g_zones_ctx, ids, 32);
    else {
        nz = n->nzones < 32 ? n->nzones : 32;
        for (int z = 0; z < nz; z++) ids[z] = n->z[z].id;
    }
    for (int z = 0; z < nz; z++) {
        int a = eagl_nav_bsp(n, (unsigned)ids[z], p);
        if (a < 0 || a >= n->nareas) continue;
        float dz;
        if (eagl_nav_inside(n, a, p, &dz) && bz > dz) {
            best = a;
            bz = dz;
        }
    }
    return best;
}
int eagl_path_on_net(const EaglNav *n, const float p[3]) {
    int a = eagl_path_area(n, p);
    return a >= 0 && eagl_nav_inside(n, a, p, NULL);
}

/* segment s (x0 y0 x1 y1) against e; both parameters within [eps, 1 - eps]; the point on s */
static int seg_cross(const float s[4], const float e[4], float eps, float out[2]) {
    float sx = s[2] - s[0], sy = s[3] - s[1];
    float f4 = sy * (e[2] - e[0]), f5 = (e[3] - e[1]) * sx;
    float t = ((e[0] - s[0]) * (e[3] - e[1]) + (s[1] - e[1]) * (e[2] - e[0])) / (f5 - f4);
    if (eps > t || t > 1.0f - eps) return 0; /* (a NaN passes) */
    float u = ((s[0] - e[0]) * sy + (e[1] - s[1]) * sx) / (f4 - f5);
    if (eps > u || u > 1.0f - eps) return 0;
    if (out) {
        out[0] = s[0] + sx * t;
        out[1] = sy * t + s[1];
    }
    return 1;
}
/* the neighbour whose shared edge the segment crosses (not `exclude`), -1 for none */
static int crossing(const EaglNav *n, int area, const float s[4], float out[2], int exclude) {
    for (int k = 0; k < n->a[area].nn; k++) {
        const float *a = area_vertex(n, area, neighbour_edge_v0(n, area, k)),
                    *b = area_vertex(n, area, neighbour_edge_v1(n, area, k));
        float e[4] = { a[0], a[1], b[0], b[1] };
        if (seg_cross(s, e, 1e-6f, out)) { /* 0x358637bd */
            int r = neighbour_area(n, area, k);
            if (exclude < 0 || r != exclude) return r;
        }
    }
    return -1;
}
/* does the segment's end lie on an end of the edge shared with `other` (within 1e-3 m) */
static int ends_on_edge(const EaglNav *n, int area, const float s[4], int other) {
    for (int k = 0; k < n->a[area].nn; k++) {
        if (neighbour_area(n, area, k) != other) continue;
        const float *a = area_vertex(n, area, neighbour_edge_v0(n, area, k)),
                    *b = area_vertex(n, area, neighbour_edge_v1(n, area, k));
        float ay = a[1] - s[3], ax = a[0] - s[2], by = b[1] - s[3], bx = b[0] - s[2];
        if (1e-6f <= ay * ay + ax * ax && 1e-6f <= by * by + bx * bx) return 0;
        return 1;
    }
    return 0;
}
/* the segment walks from area a to area b over shared edges (at most 10,000 steps) */
static int direct(const EaglNav *n, int a, const float s[4], int b) {
    if (a == b) return 1;
    int cur = a, prev = -1, i = 0;
    for (; i < 10000; i++) {
        int nx = crossing(n, cur, s, NULL, prev);
        if (nx < 0) return ends_on_edge(n, cur, s, b);
        prev = cur;
        cur = nx;
        if (cur == b) return 1;
    }
    return 0; /* "ASTAR DIRECT PATH OK FAILED!!!!!  CHECK FOR BAD ASTAR NEAR ..." */
}
/* the distance from the end to the area's nearest vertex (2D): the squares stored as floats (the strict
 * minimum), the root left on the x87 (returned unrounded) */
static double heuristic(const EaglNav *n, int area, const float end[3]) {
    int cnt = n->a[area].nv + n->a[area].nn;
    float best = 0.0f;
    int have = 0;
    for (int k = 0; k < cnt; k++) {
        float d = (float)dist_sq_xy(area_vertex(n, area, k), end);
        if (!have || best > d) {
            best = d;
            have = 1;
        }
    }
    return sqrt((double)best);
}
/* the edge area `a` shares with `b` */
static int portal(const EaglNav *n, int a, int b, float p[3], float q[3]) {
    for (int k = 0; k < n->a[a].nn; k++)
        if (neighbour_area(n, a, k) == b) {
            memcpy(p, area_vertex(n, a, neighbour_edge_v0(n, a, k)), 12);
            memcpy(q, area_vertex(n, a, neighbour_edge_v1(n, a, k)), 12);
            return 1;
        }
    return 0;
}
/* the closest point of segment s to p (2D), its squared distance */
static double closest_seg(const float s[4], const float p[2], float out[2]) {
    float dy = s[3] - s[1], dx = s[2] - s[0];
    float t = (p[1] - s[1]) * dy + (p[0] - s[0]) * dx, l = dy * dy + dx * dx;
    float x, y;
    if (!(t >= l)) {
        x = s[0];
        y = s[1];
        if (!(0.0f > t)) {
            t /= l;
            x += dx * t;
            y += dy * t;
        }
    } /* (a NaN t goes on) */
    else {
        x = s[2];
        y = s[3];
    }
    if (out) {
        out[0] = x;
        out[1] = y;
    }
    double ex = (double)x - p[0], ey = (double)y - p[1]; /* x87: dy^2 + dx^2, unrounded */
    return ey * ey + ex * ex;
}
/* the point clamped into the area (its nearest edge point when outside); 1 when it was outside */
static int clamp_into(const EaglNav *n, int area, const float p[3], float out[3]) {
    if (eagl_nav_inside(n, area, p, NULL)) {
        memcpy(out, p, 12);
        return 0;
    }
    int cnt = n->a[area].nv + n->a[area].nn, have = 0;
    float best = 10000000.0f, bp[2] = { 0, 0 };
    for (int k = 0; k < cnt; k++) {
        const float *a = area_vertex(n, area, k), *b = area_vertex(n, area, (k + 1) % cnt);
        float s[4] = { a[0], a[1], b[0], b[1] }, c[2];
        double d = closest_seg(s, p, c);
        if (d < (double)best || !have) {
            have = 1;
            bp[0] = c[0];
            bp[1] = c[1];
            best = (float)d;
        } /* x87 vs float */
    }
    out[0] = bp[0];
    out[1] = bp[1];
    out[2] = p[2];
    return 1;
}

/* ------------------------------------------------------------------ search nodes (CAreaSearchNode, 0x30 bytes) */
#define NPOOL 512 /* 0x200 */
typedef struct {
    int next; /* +0: list link (the heap index while queued: `heap`) */
    int heap;
    int parent;              /* +4 */
    int area;                /* +8 */
    float pos[3];            /* +0x10 */
    float g, h, f;           /* +0x20 / +0x24 / +0x28 */
    uint8_t closed, removed; /* +0x2c / +0x2d */
    uint8_t used;
} SNode;
static SNode g_n[NPOOL];
static int g_free = -1, g_init;
/* each area's +0: its search node */
static int *g_anode;
static int g_nanode;
typedef struct {
    int head, tail, count;
} SList;

static void pool_init(void) {
    g_free = -1;
    for (int i = 0; i < NPOOL; i++) {
        g_n[i].next = g_free;
        g_n[i].area = -1;
        g_n[i].closed = 0;
        g_n[i].used = 0;
        g_free = i;
    }
    g_init = 1;
}
static int node_get(void) {
    if (g_free < 0) return -1; /* "A* Pathfinding: Out of search nodes." */
    int i = g_free;
    g_free = g_n[i].next;
    SNode *s = &g_n[i];
    s->next = -1;
    s->heap = 0;
    s->area = -1;
    s->removed = 0;
    s->closed = 0;
    s->used = 1;
    return i;
}
static void node_put(int i) {
    SNode *s = &g_n[i];
    if (s->area >= 0 && g_anode[s->area] == i) g_anode[s->area] = -1;
    s->closed = 0;
    s->next = -1;
    s->heap = 0;
    s->area = -1;
    s->used = 0;
    s->next = g_free;
    g_free = i;
}
static void list_add_tail(SList *l, int i) {
    g_n[i].next = -1;
    if (l->tail >= 0) {
        g_n[l->tail].next = i;
        l->tail = i;
    } else {
        l->head = l->tail = i;
    }
    l->count++;
}
static void list_add_head(SList *l, int i) {
    if (l->head >= 0) {
        g_n[i].next = l->head;
        l->head = i;
    } else {
        g_n[i].next = -1;
        l->head = l->tail = i;
    }
    l->count++;
}
static void list_remove(SList *l, int i) {
    if (l->head == i) {
        if (g_n[i].next < 0) {
            l->head = l->tail = -1;
        } else {
            l->head = g_n[i].next;
            g_n[i].next = -1;
        }
        l->count--;
        return;
    }
    for (int p = l->head; p >= 0; p = g_n[p].next) {
        if (g_n[p].next != i) continue;
        if (g_n[i].next >= 0) {
            g_n[p].next = g_n[i].next;
            g_n[i].next = -1;
        } else {
            g_n[p].next = -1;
            l->tail = p;
        }
        l->count--;
        return;
    }
}
static void list_free(SList *l) {
    while (l->head >= 0) {
        int i = l->head;
        list_remove(l, i);
        node_put(i);
    }
}

/* the open heap (1-based, count in [0]; push, remove) */
#define HMAX 4096
static int g_heap[HMAX];
static void heap_push(int i) {
    int k = g_heap[0]++;
    if (k < 2) {
        g_heap[k] = i;
        g_n[i].heap = k;
        return;
    }
    do {
        int p = k >> 1, pn = g_heap[p];
        if (g_n[pn].f < g_n[i].f || g_n[pn].f == g_n[i].f) break;
        g_heap[k] = pn;
        g_n[pn].heap = k;
        k = p;
    } while (1 < k);
    g_heap[k] = i;
    g_n[i].heap = k;
}
static void heap_remove(int k) {
    int last = g_heap[--g_heap[0]];
    if (g_heap[0] <= k * 2) {
        g_heap[k] = last;
        g_n[last].heap = k;
        return;
    }
    int c;
    do {
        c = k * 2;
        if (c + 1 < g_heap[0] && g_n[g_heap[c + 1]].f <= g_n[g_heap[c]].f && g_n[g_heap[c]].f != g_n[g_heap[c + 1]].f)
            c++;
        int cn = g_heap[c];
        if (g_n[last].f <= g_n[cn].f && g_n[cn].f != g_n[last].f) break;
        g_heap[k] = cn;
        g_n[cn].heap = k;
        k = c;
    } while (c * 2 < g_heap[0]);
    g_heap[k] = last;
    g_n[last].heap = k;
}

/* a node for `area` reached from `parent`: at the start position, or at the end of the shared edge with
 * the smaller distance (end + parent's point, 2D); g adds the 3D step; h =. Returns the area's earlier node. */
static int node_setup(const EaglNav *n, int i, int parent, int area, const float start[3], const float end[3]) {
    SNode *s = &g_n[i];
    int prev = g_anode[area];
    s->parent = parent;
    s->area = area;
    if (prev < 0) g_anode[area] = i;
    if (parent >= 0) {
        float A[3], B[3];
        portal(n, g_n[parent].area, area, A, B);
        const float *pp = g_n[parent].pos;
        float da1 = (float)dist_xy(A, end), db1 = (float)dist_xy(B, end); /* rounded to float */
        float da = (float)(dist_xy(A, pp) + (double)da1);                 /* the sum rounded to float */
        double db = dist_xy(B, pp) + (double)db1;                         /* the sum unrounded */
        memcpy(s->pos, !(db > (double)da) ? B : A, 12);                   /* B unless db > da */
        s->g = (float)(dist_xyz(pp, s->pos) + (double)g_n[parent].g);
    } else {
        memcpy(s->pos, start, 12);
        s->g = 0.0f;
    }
    double h = heuristic(n, area, end);
    s->h = (float)h; /* (h stays unrounded) */
    s->removed = 0;
    s->f = (float)(h + (double)s->g); /* the sum rounded to float */
    return prev;
}
/* every neighbour (flag +6 set, not the parent's area): a new node; the end area returns it at once;
 * an area already holding a closed or no-worse node keeps it; a worse open node is replaced */
static int expand(const EaglNav *n, int i, int endarea, const float start[3], const float end[3]) {
    int area = g_n[i].area;
    for (int k = 0; k < n->a[area].nn; k++) {
        int na = neighbour_area(n, area, k);
        if (!n->a[na].b6) continue;
        if (g_n[i].parent >= 0 && g_n[g_n[i].parent].area == na) continue;
        int m = node_get();
        if (m < 0) return -1;
        int prev = node_setup(n, m, i, na, start, end);
        if (prev < 0) {
            if (endarea == na) return m;
            heap_push(m);
        } else if (g_n[prev].closed || g_n[prev].f <= g_n[m].f)
            node_put(m);
        else {
            g_anode[na] = m;
            heap_remove(g_n[prev].heap);
            heap_push(m);
            g_n[prev].heap = 0;
            node_put(prev);
        }
    }
    return -1;
}

/* the next node of the list not marked removed */
static int next_kept(int i) {
    for (i = g_n[i].next; i >= 0; i = g_n[i].next)
        if (!g_n[i].removed) return i;
    return -1;
}
/* a straight walk from node a's area reaches node b's */
static int sees(const EaglNav *n, int a, int b) {
    float s[4] = { g_n[a].pos[0], g_n[a].pos[1], g_n[b].pos[0], g_n[b].pos[1] };
    if (s[2] - s[0] == 0.0f && s[3] - s[1] == 0.0f) return 1;
    return direct(n, g_n[a].area, s, g_n[b].area);
}
/* from node a, the end point P is reachable: a straight walk to the last node t's area that enters it from
 * the node before t */
static int sees_end(const EaglNav *n, int a, const float P[3], int t) {
    float s[4] = { g_n[a].pos[0], g_n[a].pos[1], P[0], P[1] };
    if (s[2] - s[0] == 0.0f && s[3] - s[1] == 0.0f) return 1;
    if (!direct(n, g_n[a].area, s, g_n[t].area)) return 0;
    int b = a;
    while (g_n[b].next != t && g_n[b].next >= 0) b = g_n[b].next;
    int x = crossing(n, g_n[t].area, s, NULL, -1);
    return x >= 0 && x == g_n[b].area;
}
/* node m moves to where the line from node a to P leaves its area (or onto a when they coincide) */
static void snap(const EaglNav *n, int m, int a, const float P[3]) {
    float s[4] = { g_n[a].pos[0], g_n[a].pos[1], P[0], P[1] };
    if (s[2] - s[0] == 0.0f && s[3] - s[1] == 0.0f) {
        g_n[m].pos[0] = g_n[a].pos[0];
        g_n[m].pos[1] = g_n[a].pos[1];
        return;
    }
    float o[2] = { P[0], P[1] }; /* on P when nothing is crossed */
    crossing(n, g_n[m].area, s, o, -1);
    g_n[m].pos[0] = o[0];
    g_n[m].pos[1] = o[1];
}
static void drop_removed(SList *l) {
    int i = l->head;
    while (i >= 0) {
        int nx = g_n[i].next;
        if (g_n[i].removed) {
            list_remove(l, i);
            node_put(i);
        }
        i = nx;
    }
}
/* string pulling over the path list */
static void smooth(const EaglNav *n, SList *l, const float P[3]) {
    int b = l->head;
    if (b < 0) return;
    int c = next_kept(b);
    if (c < 0) {
        drop_removed(l);
        return;
    }
    int d = next_kept(c);
    if (d < 0) {
        if (sees_end(n, b, P, l->tail)) snap(n, c, b, P);
        drop_removed(l);
        return;
    }
    while (b >= 0 && c >= 0 && d >= 0) {
        if (sees_end(n, b, P, l->tail)) {
            while (g_n[c].next >= 0) {
                int x = next_kept(c);
                if (x < 0) break;
                g_n[c].removed = 1;
                c = x;
            }
            snap(n, c, b, P);
            break;
        }
        if (sees(n, b, d))
            g_n[c].removed = 1;
        else
            b = c;
        c = d;
        d = next_kept(d);
    }
    drop_removed(l);
}

/* A* from the start area to the end area; the path's nodes (start first) in `out`, smoothed */
static int astar(const EaglNav *n, int sa, int ea, const float start[3], const float end[3], SList *out) {
    list_free(out);
    g_heap[0] = 1;
    int found = -1, s = node_get();
    if (s < 0) return 0;
    if (sa == ea) {
        node_setup(n, s, -1, sa, start, end);
        found = s;
    } else {
        node_setup(n, s, -1, sa, start, end);
        heap_push(s);
        while (g_heap[0] > 1) {
            int i = g_heap[1];
            heap_remove(1);
            g_n[i].heap = 0;
            if (g_n[i].f > 500.0f && g_n[i].g > 125.0f) {
                node_put(i);
                break;
            }
            g_n[i].closed = 1;
            list_add_tail(out, i);
            found = expand(n, i, ea, start, end);
            if (found >= 0) break;
        }
        for (int k = 1; k < g_heap[0]; k++) {
            g_n[g_heap[k]].heap = 0;
            node_put(g_heap[k]);
        }
        g_heap[0] = 1;
    }
    int ok = found >= 0;
    if (ok) {
        if (!g_n[found].closed) g_n[found].closed = 1;
        list_add_tail(out, found);
    } else { /* the closed node nearest the end */
        float bh = 0.0f;
        for (int i = out->head; i >= 0; i = g_n[i].next)
            if (found < 0 || g_n[i].h < bh) {
                found = i;
                bh = g_n[i].h;
            }
    }
    if (found >= 0) { /* keep the chain, free the rest */
        for (int i = found; i >= 0; i = g_n[i].parent) {
            g_anode[g_n[i].area] = -1;
            g_n[i].closed = !g_n[i].closed;
        }
        int i = out->head;
        while (i >= 0) {
            int nx = g_n[i].next;
            list_remove(out, i);
            if (g_n[i].closed) {
                g_n[i].closed = 0;
                node_put(i);
            }
            i = nx;
        }
        for (int i2 = found; i2 >= 0; i2 = g_n[i2].parent) list_add_head(out, i2);
        smooth(n, out, end);
    }
    return ok;
}

static void path_add(float (*path)[3], int *np, int maxp, const float p[3]) {
    if (*np < maxp) memcpy(path[(*np)++], p, 12);
}
/* start; each node pushed 0.45 m on along its incoming direction (kept when that leaves the network;
 * a node on its predecessor is skipped); the end */
static void path_build(const EaglNav *n, const SList *l, const float start[3], const float end[3], float (*path)[3],
                       int *np, int maxp, float push) {
    *np = 0;
    path_add(path, np, maxp, start);
    float prev[3];
    memcpy(prev, start, 12);
    for (int i = l->head; i >= 0; i = g_n[i].next) {
        float p[3];
        memcpy(p, g_n[i].pos, 12);
        if (0.0f < push) {
            /* x87: each difference stored as a float, the last also kept unrounded: its square multiplies the unrounded
             * difference by the stored one */
            double dz = (double)p[2] - prev[2];
            float d[3] = { p[0] - prev[0], p[1] - prev[1], (float)dz };
            float len = (float)sqrt((dz * d[2] + (double)d[1] * d[1]) + (double)d[0] * d[0]); /* rounded to float */
            if (1e-6f < len) {
                float k = push / len;
                float q[3] = { p[0] + d[0] * k, d[1] * k + p[1], d[2] * k + p[2] };
                if (!eagl_path_on_net(n, q)) memcpy(q, g_n[i].pos, 12);
                path_add(path, np, maxp, q);
            }
        }
        memcpy(prev, g_n[i].pos, 12);
    }
    path_add(path, np, maxp, end);
}

/* (with set: no zone hop): the end area and point; 1 inside, 2 clamped into the area, -2 no
 * area ("FindDestinationOnNetwork: Could not find closest path node to end pos"), -3 within 0.5 m of the owner */
static int end_point(const EaglNav *n, const float dest[3], const float owner[3], float endp[3], int *endarea) {
    *endarea = eagl_path_area(n, dest);
    if (*endarea < 0) return -2;
    int r = clamp_into(n, *endarea, dest, endp);
    endp[2] = dest[2];
    if (0.25 > dist_sq_xy(endp, owner)) return -3; /* against the x87 value */
    return r ? 2 : 1;
}

int eagl_path_find(EaglPather *pf, const EaglNav *n, const float start[3], const float dest[3], int partial_ok,
                   float (*path)[3], int *npath, int maxpath) {
    if (!n || !n->nareas) return -1;
    if (!g_init) pool_init();
    if (g_nanode != n->nareas) {
        free(g_anode);
        g_anode = malloc(sizeof(int) * (size_t)n->nareas);
        g_nanode = n->nareas;
        for (int i = 0; i < n->nareas; i++) g_anode[i] = -1;
    }
    float s[3];
    memcpy(s, start, 12);
    pf->partial_ok = partial_ok;
    int area = eagl_path_area(n, s);
    for (;;) {
        if (area >= 0 && eagl_nav_inside(n, area, s, NULL)) {
            pf->last_area = area;
            pf->keep_valid = 1;
            memcpy(pf->last_start, s, 12);
            pf->have_start = 1;
            pf->keep = 1;
            break;
        }
        if (!pf->keep) break; /* off the network: the last start found */
        memcpy(s, pf->last_start, 12);
        area = pf->last_area;
        pf->keep = 0;
        pf->have_start = 0;
    }
    if (area < 0 || !eagl_nav_inside(n, area, s, NULL)) return -1;
    float endp[3];
    int ea;
    int r = end_point(n, dest, start, endp, &ea);
    if (r < 0) return r != -3 ? -1 : -2;
    if (pf->partial_ok || r != 2) {
        SList l = { -1, -1, 0 };
        int ok = astar(n, area, ea, s, endp, &l);
        if (ok) path_build(n, &l, s, endp, path, npath, maxpath, 0.45f); /* 0x3ee66666 */
        list_free(&l);
        if (ok) return 1;
    }
    return -1;
}

void eagl_path_reset(EaglPather *pf) {
    pf->keep = 0;
}
void eagl_path_track(EaglPather *pf, const EaglNav *n, const float pos[3]) {
    if (!n || !n->nareas) {
        pf->have_start = 0;
        return;
    }
    int a = pf->keep_valid ? pf->last_area : -1;
    if (!(a >= 0 && eagl_nav_inside(n, a, pos, NULL))) a = eagl_path_area(n, pos);
    if (a >= 0 && eagl_nav_inside(n, a, pos, NULL)) {
        pf->keep = 1;
        pf->have_start = 1;
        pf->last_area = a;
        pf->keep_valid = 1;
        memcpy(pf->last_start, pos, 12);
        return;
    }
    pf->have_start = 0;
}

/* the level's teardown: the path finder's node pool (made again at the next first use) and its zones query; every
 * static of the level's as at the process start (eagl_reset.h) */
#define EAGL_PATH_LEVEL_FREE_INIT(X) X(g_free) X(g_anode) X(g_zones) X(g_zones_ctx) X(g_init) X(g_nanode)
#define EAGL_PATH_LEVEL_FREE_ZERO(X) X(g_n) X(g_heap)
LEVEL_STATE(EAGL_PATH_LEVEL_FREE_INIT, EAGL_PATH_LEVEL_FREE_ZERO)
void eagl_path_level_free(void) {
    free(g_anode);
    level_state_reset();
}
