/* The EALA character action and its move sub-object (see eagl_move.h). Original GERA code; the functions
 * follow the original game. */
#include "char/eagl_move.h"
#include "core/eagl_reset.h"
#include "anim/eagl_track.h"
#include "core/eagl_bpd.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "core/vecmath.h"

#define PI_F   3.14159274f
#define TWO_PI 6.28318548f
enum { MF_PLAN, MF_APPROACH, MF_STOP, MF_SHORT };

static void action_log(EaglAction *a, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
#include <stdarg.h>
static void action_log(EaglAction *a, const char *fmt, ...) {
    if (!a->h.log) return;
    char b[256];
    va_list v;
    va_start(v, fmt);
    vsnprintf(b, sizeof(b), fmt, v);
    va_end(v);
    a->h.log(a->h.u, b);
}
static void once(EaglAction *a, int k, const char *what) {
    if (k < 0 || k >= 8 || a->logged[k]) return;
    a->logged[k] = 1;
    action_log(a, "move: %s (not ported)", what);
}

/* ------------------------------------------------------------------ queues */
static void q_push(EaglActQueue *q, int id, float f, int b, int c) {
    if (q->n >= EAGL_ACTQ) return; /* the engine grows its deque */
    EaglActEvent *e = &q->e[(q->head + q->n++) % EAGL_ACTQ];
    e->id = id;
    e->f = f;
    e->b = b;
    e->c = c;
    e->tok = -1;
}
static int q_pop(EaglActQueue *q, EaglActEvent *e) {
    if (!q->n) return 0;
    *e = q->e[q->head];
    q->head = (q->head + 1) % EAGL_ACTQ;
    q->n--;
    return 1;
}
static void post_internal(EaglAction *a, int id) {
    q_push(&a->iq, id, 0.0f, 2, 0);
} /* {id, 0, 2, 0} */
static void choose_turn(EaglAction *a, const char *field, const char *alt);
static void complete(EaglAction *a, int id);

/* ------------------------------------------------------------------ small helpers */
static float dist2d(const float a[3], const float b[3]) {
    float x = a[0] - b[0], y = a[1] - b[1];
    return sqrtf(x * x + y * y);
}
static void rotate_z(float v[3], float ang) {
    float c = cosf(ang), s = sinf(ang), x = v[0];
    v[0] = x * c - v[1] * s;
    v[1] = v[1] * c + x * s;
}
static float wrap_neg(float h) { /* the loops of, negated */
    while (h > PI_F) h -= TWO_PI;
    while (h < -PI_F) h += TWO_PI;
    return -h;
}
/* heading to the facing target, relative to the facing (negated: > 0 = to the right) */
static float head_face(const EaglMove *m, const float p[3], float facing) {
    return wrap_neg((float)atan2(-(double)(m->face[0] - p[0]), (double)(m->face[1] - p[1])) - facing);
}
static float head_dir(const float v[3], float facing) {
    return wrap_neg((float)atan2(-(double)v[0], (double)v[1]) - facing);
}
static const float *t_ang(const EaglLocoRec *r) {
    return r->t0 + 0x110 / 4;
} /* table 0: 17 angles */
static const float *t_spd(const float *t) {
    return t + 0x198 / 4;
} /* 17 speeds */
static const float *t_val(const EaglLocoRec *r) {
    return r->t1 + 0x154 / 4;
} /* table 1: 17 values */
static float interp16(const float *t, float x) { /* the lookups of */
    int i = (int)(x * 16.0f), j = i + 1 > 16 ? 16 : i + 1;
    if (i < 0) i = 0;
    if (i > 16) i = 16;
    return (x * 16.0f - (float)i) * (t[j] - t[i]) + t[i];
}
static const EaglLocoRec *choose(const EaglLocoSet *s, float a, float b, int use_b, float d) {
    int i = eagl_loco_choose(s, a, b, use_b, d);
    return i < 0 ? NULL : &s->r[i];
}
static int loco_use_b(const EaglMove *m) {
    return (m->flags >> 1) & 1;
}
/* the record for a phase: phase 1 without Start records and phase 3 without the stop clip use Cycle */
static const EaglLocoRec *record_for(const EaglMove *m, int phase, float hd, float hf) {
    const EaglLocoSet *const *b = m->blk[m->gait];
    if ((phase == 1 && !(m->flags & 0x20)) || (phase == 3 && !(m->flags & 0x40)))
        return choose(b[2], hd, hf, loco_use_b(m), 1000.0f);
    return phase >= 0 && phase < 5 ? choose(b[phase], hd, hf, loco_use_b(m), 1000.0f) : NULL;
}
static void write_vars(EaglAction *a) { /* character +0xab4 / +0xab8 / +0xabc */
    a->vars[EAGL_VAR_STEER] = a->m.steer_p;
    a->vars[EAGL_VAR_MOVEANGLE] = a->m.move_p;
    a->vars[EAGL_VAR_MOVESPEED] = a->m.speed_mul * a->m.speed;
}
static void angle_params(EaglMove *m) {
    if (!m->rec) return;
    m->move_p = eagl_loco_angle_param(m->move_h, t_ang(m->rec));
    m->steer_p = eagl_loco_angle_param(m->steer, t_val(m->rec));
}
static int act_play(EaglAction *a, const char *entry, float blend, int lis) { /* with the listener */
    return a->h.play_l ? a->h.play_l(a->h.u, entry, blend, lis) : a->h.play(a->h.u, entry, blend);
}
static void play_rec(EaglAction *a) { /* the record's entry, blend -0.15 */
    if (!a->m.rec) return;
    /* the move object is the listener; a failed play keeps the old entry and its listener */
    if (act_play(a, a->m.rec->name, -0.15f, EAGL_LIS_MOVE))
        a->listen_move = 1;
    else
        action_log(a, "move: Failed to find ASG entrypoint %s", a->m.rec->name);
}
static float speed_scale(EaglAction *a) {
    if (a->m.gait != 0) return 1.0f;
    float p = a->h.fvar(a->h.u, "Pressure"), f = a->m.start_dist * 0.125f;
    if (f >= 1.0f) f = 1.0f;
    return (f * 0.5f + p * 0.5f + 1.0f) * 0.5f;
}

/* ------------------------------------------------------------------ path (AI +0x1e0) */
/* the current waypoint, advanced once within 0.4 m of it (or passed it, within 3 m); the distance is the x87
 * (dy^2 + dx^2, 53-bit) stored as a float, the dot product SSE */
static void path_waypoint(EaglMovePath *pa, const float pos[3], float out[3]) {
    if (pa->n <= 0) {
        memcpy(out, pos, 12);
        return;
    }
    if (pa->cur < pa->n - 1) {
        const float *pv = pa->cur > 0 ? pa->p[pa->cur - 1] : pa->p[0], *w = pa->p[pa->cur];
        float seg[3] = { w[0] - pv[0], w[1] - pv[1], w[2] - pv[2] },
              to[3] = { pos[0] - w[0], pos[1] - w[1], pos[2] - w[2] };
        double dx = (double)w[0] - pos[0], dy = (double)w[1] - pos[1];
        float d2 = (float)(dy * dy + dx * dx); /* rounded to float */
        if (d2 <= 0.16f || (d2 < 9.0f && 0.0f < to[0] * seg[0] + to[1] * seg[1] + to[2] * seg[2])) pa->cur++;
    }
    memcpy(out, pa->p[pa->cur], 12);
}

/* the world's static objects for the steering visitor (eagl_objects_obstacle) */
static int (*g_obst)(void *ctx, int *it, float pos[3], float *r);
static void *g_obst_ctx;
void eagl_move_set_obstacles(int (*next)(void *ctx, int *it, float pos[3], float *r), void *ctx) {
    g_obst = next;
    g_obst_ctx = ctx;
}

/* with the visitor: over the world's list +0xfc (the static objects; the characters
 * are not on it), each AIObstacleAvoid object (+0x1bd) of radius r at P that the segment
 * pos -> steer passes within r of, nearest first along it (t below the best so far, from 10), moves the steering point
 * to r + 0.5 m from P, sideways off the segment: towards its closest point, or square to it when that is on P's axis.
 * Skipped: P more than 4r away or within r of pos, the steering point within r of P (when it would win), t outside
 * [0, 1]. The segment is the current steering point's, so a later object sees an earlier one's detour. */
static void steer_obstacles(const float pos[3], float steer[3]) {
    float best = 10.0f;
    float P[3], r;
    int it = 0;
    while (g_obst && g_obst(g_obst_ctx, &it, P, &r)) {
        float r2 = (float)((double)r * r); /* r x r, rounded to float */
        double d2 = dist2_x87(P, pos);
        if (d2 > (double)r2 * 16.0) continue;
        if ((double)r2 > d2) continue;
        /* P projected onto the segment (SSE) */
        float dir[3] = { steer[0] - pos[0], steer[1] - pos[1], steer[2] - pos[2] }, C[3], t;
        float l2 = (dir[1] * dir[1] + dir[0] * dir[0]) + dir[2] * dir[2];
        if (1e-12f <= l2) {
            t = ((dir[1] * (P[1] - pos[1]) + (P[0] - pos[0]) * dir[0]) + dir[2] * (P[2] - pos[2])) / l2;
            C[0] = dir[0] * t + pos[0];
            C[1] = dir[1] * t + pos[1];
            C[2] = pos[2] + dir[2] * t;
        } else {
            memcpy(C, pos, 12);
            t = 0.5f;
        }
        if (best > t && (double)r2 > dist2_x87(P, steer)) continue;
        if (t > 1.0f || 0.0f > t) continue;
        float D[3] = { C[0] - P[0], C[1] - P[1], 0.0f }, dz = C[2] - P[2];
        float h2 = D[0] * D[0] + D[1] * D[1];
        if (dz * dz + h2 > r2) continue;
        if (1e-4f > h2) { /* dir x (0, 0, 1) */
            D[0] = 1.0f * dir[1] - dir[2] * 0.0f;
            D[1] = dir[2] * 0.0f - dir[0] * 1.0f;
            D[2] = dir[0] * 0.0f - 0.0f * dir[1];
        }
        { /* the x87 length ((x^2 + y^2) + z^2), a float; when not 0, x (1 / length) (SSE) */
            float len = (float)sqrt(((double)D[0] * D[0] + (double)D[1] * D[1]) + (double)D[2] * D[2]);
            if (len != 0.0f) {
                float i = 1.0f / len;
                D[0] = D[0] * i;
                D[1] = i * D[1];
                D[2] = i * D[2];
            }
        }
        float k = r + 0.5f;
        float N[3] = { k * D[0] + P[0], D[1] * k + P[1], D[2] * k + P[2] };
        if (best > t) {
            best = t;
            memcpy(steer, N, 12);
        }
    }
}
/* the destination (the path's last point) and the steering point (the current waypoint, moved around
 * the AIObstacleAvoid objects in its way) */
static void project(EaglAction *a, const float pos[3], float proj[3], float gnd[3]) {
    EaglMovePath *pa = &a->mc->path;
    if (pa->n > 0)
        memcpy(proj, pa->p[pa->n - 1], 12);
    else
        memcpy(proj, pos, 12);
    path_waypoint(pa, pos, gnd);
    float w[3];
    memcpy(w, gnd, 12);
    steer_obstacles(pos, gnd);
    if (memcmp(w, gnd, 12) && !a->logged[7]) { /* (logged once per character) */
        a->logged[7] = 1;
        action_log(
            a,
            "move: steering around an AIObstacleAvoid object: waypoint (%.2f %.2f %.2f) -> (%.2f %.2f %.2f) from (%.2f %.2f)",
            w[0], w[1], w[2], gnd[0], gnd[1], gnd[2], pos[0], pos[1]);
    }
}

/* ------------------------------------------------------------------ phase functions */
static void plan_cycle(EaglAction *a, float dt, const float p[3], float facing, const float min[3]) {
    EaglMove *m = &a->m;
    float hf = head_face(m, p, facing);
    m->h_face = hf;
    float d0[3] = { m->dest[0] - p[0], m->dest[1] - p[1], m->dest[2] - p[2] };
    m->h_dest = head_dir(d0, facing);
    const EaglLocoRec *r = record_for(m, m->phase, m->h_dest, hf);
    if (!r) {
        once(a, 0, "a phase without locomotion records");
        return;
    }
    float vp[3] = { min[0], min[1], 0.0f }; /* last step's velocity (2D) */
    if (dt > 0.0f) {
        float k = 1.0f / dt;
        vp[0] *= k;
        vp[1] *= k;
    }
    float d[3] = { m->dest[0] - p[0], m->dest[1] - p[1], 0.0f };
    float vplen = sqrtf(vp[0] * vp[0] + vp[1] * vp[1]);
    m->adjust[0] = m->adjust[1] = m->adjust[2] = 0.0f;
    m->h_dest = head_dir(d, facing);
    float dist = sqrtf(d[0] * d[0] + d[1] * d[1]);
    float invdur = 1.0f / r->dur, rdist = r->dist;
    float v = m->speed_scale * invdur * rdist; /* the cycle's speed */
    float stop = 0.4f * v * 0.75f;
    float tv[3];
    int within = (m->flags & 4) || (stop > dist && dist2_3d(m->final_dest, m->ground) < 0.01f);
    if (!within) {
        float l = sqrtf(d[0] * d[0] + d[1] * d[1]);
        if (l != 0.0f) {
            d[0] /= l;
            d[1] /= l;
        }
        tv[0] = d[0] * v;
        tv[1] = d[1] * v;
        tv[2] = 0.0f;
    } else {
        float s = dist / stop * v;
        if (s > v) s = v;
        if (s * dt > dist) {
            action_log(a, "move: Is this really expected?");
            s = dist / dt;
        }
        if (!(m->flags & 4)) {
            m->flags |= 4;
            m->timer = 0.4f * 2.0f;
        } else if (0.15f > dist) {
            if (a->h.fvar(a->h.u, "AllowNudging") > 0.5f && dt > 0.001f) {
                for (int k = 0; k < 3; k++) m->adjust[k] = d[k] / dt;
                if (sqrtf(m->adjust[0] * m->adjust[0] + m->adjust[1] * m->adjust[1] + m->adjust[2] * m->adjust[2]) >
                    10.0f)
                    action_log(a, "move: large adjustment");
            }
            post_internal(a, 0x2b);
        }
        m->timer -= dt;
        if (m->timer <= 0.0f) post_internal(a, 0x2b);
        float k = dist != 0.0f ? s / dist : 0.0f;
        tv[0] = d[0] * k;
        tv[1] = d[1] * k;
        tv[2] = 0.0f;
    }
    /* the velocity changes by at most (1 / 0.4) x the record's speed per second */
    float maxd = invdur / 0.4f * rdist * dt;
    float dv[3] = { tv[0] - vp[0], tv[1] - vp[1], tv[2] - vp[2] };
    float L = sqrtf(dv[0] * dv[0] + dv[1] * dv[1] + dv[2] * dv[2]);
    if (maxd > L) maxd = L;
    float k = L > 0.0f ? maxd / L : 0.0f; /* GERA: no 0/0 when nothing changes */
    float nv[3] = { vp[0] + dv[0] * k, vp[1] + dv[1] * k, vp[2] + dv[2] * k };
    float nl = sqrtf(nv[0] * nv[0] + nv[1] * nv[1] + nv[2] * nv[2]);
    if (dt > 0.0f) {
        m->move_h = head_dir(nv, facing);
        float st = 2.0f * PI_F * dt, t = m->h_face;
        if (r->f25) {
            if (r->lo_a > t)
                t = r->lo_a;
            else if (t > r->hi_a)
                t = r->hi_a;
        }
        if (t > m->steer) {
            m->steer += st;
            if (m->steer > t) m->steer = t;
        } else {
            m->steer -= st;
            if (t > m->steer) m->steer = t;
        }
        if (r->f25) {
            if (r->lo_a > m->steer)
                m->steer = r->lo_a;
            else if (m->steer > r->hi_a)
                m->steer = r->hi_a;
        }
    } else {
        m->move_h = m->h_dest;
        m->steer = m->h_face;
    }
    float ap = eagl_loco_angle_param(m->move_h, t_ang(r));
    float sp = interp16(t_spd(r->t0), ap) * invdur;
    float f = nl / sp;
    if (0.0f > f)
        f = 0.0f;
    else if (f > m->speed_scale)
        f = m->speed_scale;
    m->speed = f;
    m->inside = v < vplen ? 0.0f : 1.0f;
}
static void plan_approach(EaglAction *a, float dt, const float p[3], float facing) {
    EaglMove *m = &a->m;
    if (dt == 0.0f) {
        m->h_face = head_face(m, p, facing);
        float d[3] = { m->dest[0] - p[0], m->dest[1] - p[1], m->dest[2] - p[2] };
        m->h_dest = head_dir(d, facing);
    }
    m->steer = m->h_face;
    m->move_h = m->h_dest;
    m->speed = m->speed_scale;
}
static void plan_stop(EaglAction *a, float dt) {
    EaglMove *m = &a->m;
    m->speed_scale = 0.0f;
    if (dt > 0.0f) {
        if (m->speed >= 0.0f) {
            m->speed -= dt * 2.0f;
            if (!(m->speed > 0.0f)) m->speed = 0.0f;
        } else {
            m->speed += dt * 2.0f;
            if (!(m->speed < 0.0f)) m->speed = 0.0f;
        }
    }
    if (m->speed < 0.05f) post_internal(a, 0x2b);
}
static void turn_move(EaglMove *m, float dt) {
    float t = (m->flags & 2) ? m->h_dest : 0.0f;
    if (fabsf(t - m->move_h) >= PI_F) {
        if (t > m->move_h)
            t -= TWO_PI;
        else if (t < m->move_h)
            t += TWO_PI;
    }
    float h = m->move_h;
    if (t <= h) {
        h -= dt * TWO_PI;
        if (!(t < h)) h = t;
    } else {
        h += dt * TWO_PI;
        if (!(h < t)) h = t;
    }
    while (h > PI_F) h -= TWO_PI;
    while (h < -PI_F) h += TWO_PI;
    m->move_h = h;
}
static void short_step(EaglMove *m, float dt) {
    const EaglLocoRec *r = m->rec;
    if (!r) return;
    float t = m->h_face;
    if (r->f25) {
        if (t < r->lo_a)
            t = r->lo_a;
        else if (r->hi_a < t)
            t = r->hi_a;
    }
    float s = m->steer;
    if (t <= s) {
        s -= dt * TWO_PI;
        if (!(t < s)) s = t;
    } else {
        s += dt * TWO_PI;
        if (!(s < t)) s = t;
    }
    m->steer = s;
    if (r->f25) {
        if (m->steer < r->lo_a)
            m->steer = r->lo_a;
        else if (r->hi_a < m->steer)
            m->steer = r->hi_a;
    }
    turn_move(m, dt);
    if (m->speed_scale <= m->speed) {
        m->speed -= dt * 2.0f;
        if (m->speed < m->speed_scale) m->speed = m->speed_scale;
    } else {
        m->speed += dt * 2.0f;
        if (m->speed > m->speed_scale) m->speed = m->speed_scale;
    }
}
static void plan_short(EaglAction *a, float dt, const float p[3], float facing) {
    EaglMove *m = &a->m;
    m->speed_scale = 1.0f;
    m->speed = 1.0f;
    m->h_face = head_face(m, p, facing);
    float d[3] = { m->dest[0] - p[0], m->dest[1] - p[1], m->dest[2] - p[2] };
    m->h_dest = head_dir(d, facing);
    if (dt > 0.0f) short_step(m, dt);
}
static void phase_fn(EaglAction *a, float dt, const float p[3], float facing, const float motion[3]) {
    switch (a->m.fn) {
        case MF_PLAN: plan_cycle(a, dt, p, facing, motion); break;
        case MF_APPROACH: plan_approach(a, dt, p, facing); break;
        case MF_STOP: plan_stop(a, dt); break;
        case MF_SHORT: plan_short(a, dt, p, facing); break;
    }
}

/* ------------------------------------------------------------------ the stop prediction and re-solve */
/* the record's velocity table (t1 with b when use_t1, else t0 with a) at x: 17 vec4
 * entries, i = (int)(x x 16), j = min(i + 1, 16), linear between them (SSE) */
static void tab_vec(const EaglLocoRec *r, int use_t1, float a, float b, float out[3]) {
    const float *t = use_t1 ? r->t1 : r->t0;
    float x = use_t1 ? b : a;
    int i = (int)(x * 16.0f), j = i + 1;
    if (j > 16) j = 16;
    /* (GERA guard: x is in [0, 1]) */
    if (i < 0)
        i = 0;
    else if (i > 16)
        i = 16;
    float f = x * 16.0f - (float)i;
    const float *p = t + i * 4, *q = t + j * 4;
    out[0] = (q[0] - p[0]) * f + p[0];
    out[1] = (q[1] - p[1]) * f + p[1];
    out[2] = (q[2] - p[2]) * f + p[2];
}
/* where the character ends up if it plays its gait's Stop clip now: the character's position
 * plus the Stop record's displacement (at the record's angle parameters), turned by the facing and
 * scaled by +0x88; with the heading to the facing target (loco_use_b clear, or a record without +0x25) of at least
 * 0.001 the displacement is first turned by -hf / 2 and scaled by the chord 2 sin(|hf| / 2) / |hf| (x87). Returns the
 * record's +0x20 (its duration), 0 when not in phase 2, with an empty Stop set or no record (the position as the
 * point). */
static float predict_stop(EaglAction *a, float out[3]) {
    EaglMove *m = &a->m;
    float P[3];
    a->h.position(a->h.u, P);
    memcpy(out, P, 12);
    const EaglLocoSet *st = m->blk[m->gait][3];
    if (m->phase != 2 || !st || st->n == 0) return 0.0f;
    float facing = a->h.facing(a->h.u); /* provider */
    int ub = loco_use_b(m);
    /* (with loco_use_b clear (0, 1, 0) is turned by the facing into the same slot, then overwritten below: no effect)
     */
    float d = dist2d(P, m->final_dest);
    float hf = head_face(m, P, facing);
    float W[3] = { m->dest[0] - P[0], m->dest[1] - P[1], m->dest[2] - P[2] };
    float hd = head_dir(W, facing);
    const EaglLocoRec *r = choose(st, hd, hf, ub, d);
    if (!r) return 0.0f;
    float o1 = eagl_loco_angle_param(hd, t_ang(r)), o2 = eagl_loco_angle_param(hf, t_val(r));
    float V[3];
    tab_vec(r, !ub, o1, o2, V);
    if (ub || !r->f25) {
        long double ah = fabsl((long double)hf);
        if (!(ah < (long double)0.001f)) {
            long double L = sqrtl(((long double)V[2] * V[2] + (long double)V[1] * V[1]) + (long double)V[0] * V[0]);
            long double s = sinl(ah * (long double)0.5f);
            long double f = ((L / ah) / L) * s;
            float k = (float)(f + f);
            rotate_z(V, hf * -0.5f);
            V[0] = V[0] * k;
            V[1] = V[1] * k;
            V[2] = V[2] * k;
        }
    }
    float t = r->dur; /* +0x20 */
    rotate_z(V, facing);
    out[0] = V[0] * m->speed_scale + P[0];
    out[1] = V[1] * m->speed_scale + P[1];
    out[2] = V[2] * m->speed_scale + P[2];
    return t;
}
/* the re-solve (the move's flag 0x80): with the blackboard's AllowDiveRolls above 0.5, not stopping or using
 * the stop clip (+0x6c & 0x48), in the cycle (phase 2) and the destination on the steering point (< 0.01), the
 * stop is predicted. A = destination - position estimate, B = prediction - position estimate (flat). A
 * duration above 0.1 and |B| above 0.01: r = |A| / |B| (x87) within (0.8, 1.2) and |B r - A| below 1: MoveSpeed's +0xe0
 * = r and the adjustment (+0xd0) = (B r - A) x (-1 / duration): 1. Otherwise 0; a short duration or |B| resets +0xe0 =
 * 1 and the adjustment. */
static int resolve(EaglAction *a) {
    EaglMove *m = &a->m;
    if (!(a->h.fvar(a->h.u, "AllowDiveRolls") > 0.5f)) return 0;
    if ((m->flags & 0x48) || m->phase != 2) return 0;
    if (!((double)0.01f > dist2_x87(m->final_dest, m->ground))) return 0;
    float Pp[3];
    float t = predict_stop(a, Pp);
    float A[3] = { m->final_dest[0] - m->pos[0], m->final_dest[1] - m->pos[1], 0.0f };
    float B[3] = { Pp[0] - m->pos[0], Pp[1] - m->pos[1], 0.0f };
    float lb = (float)sqrtl(((long double)B[2] * B[2] + (long double)B[1] * B[1]) + (long double)B[0] * B[0]);
    if (!(t > 0.1f) || !(lb > 0.01f)) {
        m->speed_mul = 1.0f;
        m->adjust[0] = m->adjust[1] = m->adjust[2] = 0.0f;
        return 0;
    }
    long double la = sqrtl(((long double)A[2] * A[2] + (long double)A[1] * A[1]) + (long double)A[0] * A[0]);
    float r = (float)(la / (long double)lb);
    if (!(r > 0.8f) || !(1.2f > r)) return 0;
    float C[3] = { B[0] * r - A[0], B[1] * r - A[1], r * 0.0f };
    long double lc = sqrtl(((long double)C[2] * C[2] + (long double)C[1] * C[1]) + (long double)C[0] * C[0]);
    if (!((long double)1.0f > lc)) return 0;
    float k = -1.0f / t;
    m->adjust[0] = C[0] * k;
    m->adjust[1] = C[1] * k;
    m->adjust[2] = C[2] * k;
    m->speed_mul = r;
    action_log(a, "move: re-solve: stop clip in %.2f s, speed %.3f, adjustment (%.3f %.3f)", t, r, m->adjust[0],
               m->adjust[1]);
    return 1;
}
/* in phase 0 the adjustment and +0xe0 are reset; otherwise flag 0x80 (the re-solve at the next
 * step), +0x88 = +0x8c and, unless stopping (flag 4 before) */
static void resolve_request(EaglAction *a) {
    EaglMove *m = &a->m;
    if (m->phase == 0) {
        m->adjust[0] = m->adjust[1] = m->adjust[2] = 0.0f;
        m->speed_mul = 1.0f;
        return;
    }
    uint32_t old = m->flags;
    m->flags = old | 0x80u;
    m->speed_scale = m->speed;
    if (!(old & 4)) m->speed_scale = speed_scale(a);
}
/* the internal request {0x2a, 0, 2, 0} (no state handles it), then on the move */
static void request_2a(EaglAction *a) {
    post_internal(a, 0x2a);
    resolve_request(a);
}
/* the provider's: a soldier's (telegram 0x21 to its AI (+0x14c), which no table
 * of the AI handles; then) and again. Called by the track node (its: with no
 * parent, (the animation component being updated) -> (its owner, character +0xc0)) each
 * time the track's root has stopped playing, before it is made again */
void eagl_action_root_stopped(EaglAction *a) {
    request_2a(a);
    request_2a(a);
}

/* ------------------------------------------------------------------ per step */
static void move_step(EaglAction *a, float dt) {
    EaglMove *m = &a->m;
    EaglMoveHost *h = &a->h;
    float last[3];
    memcpy(last, m->prev, 12);
    h->position(h->u, m->pos);
    memcpy(m->prev, m->pos, 12);
    m->facing = h->facing(h->u);
    float moved2 = dist2_3d(last, m->prev);
    float motion[3];
    h->motion(h->u, motion);
    float yaw = h->motion_yaw(h->u);
    if (m->phase == 2 && dt * 0.04f > moved2) { /* stuck for a second */
        m->stuck += dt;
        if (m->stuck > 1.0f) {
            post_internal(a, 0x2c);
            m->stuck -= 1.0f;
        }
    } else
        m->stuck = 0.0f;
    for (int k = 0; k < 3; k++) m->pos[k] += motion[k];
    float proj[3], gnd[3];
    int jumped = 0;
    project(a, m->pos, proj, gnd);
    if (dist2_3d(proj, m->final_dest) > 0.1f) {
        m->adjust[0] = m->adjust[1] = m->adjust[2] = 0.0f;
        m->speed_mul = 1.0f;
        if (dist2_3d(proj, m->final_dest) > 1.0f) {
            m->flags &= ~4u;
            jumped = 1;
        }
    }
    memcpy(m->final_dest, proj, 12);
    if (jumped && m->phase == 3) m->phase = 2;
    memcpy(m->ground, gnd, 12);
    if (dt <= 0.0f) return;
    memcpy(m->dest, m->ground, 12);
    if ((m->flags & 1) && h->has_target(h->u))
        h->target(h->u, m->face);
    else
        memcpy(m->face, m->dest, 12);
    phase_fn(a, dt, m->pos, m->facing, motion);
    if (!jumped && (m->flags & 0x80)) { /* the re-solve */
        m->flags &= ~0x80u;
        int ok = resolve(a);
        if (!ok && !(m->flags & 4)) m->speed_scale = speed_scale(a);
        m->flags = (m->flags & ~0x44u) | (ok ? 0x44u : 0u);
        if ((m->flags & 0xc) && m->phase == 2) post_internal(a, 0x29);
    }
    if ((m->flags & 0xc) && m->phase == 2) post_internal(a, 0x29);
    if (m->rec) {
        m->move_p = eagl_loco_angle_param(m->move_h, t_ang(m->rec));
        m->steer_p = eagl_loco_angle_param(m->steer, t_val(m->rec));
    }
    write_vars(a);
    /* the motion handed back: the animation's displacement and the adjustment in the facing's frame */
    float adj[3] = { m->adjust[0], m->adjust[1], m->adjust[2] };
    rotate_z(adj, 0.0f - m->facing);
    for (int k = 0; k < 3; k++) adj[k] *= dt;
    rotate_z(motion, 0.0f - m->facing);
    for (int k = 0; k < 3; k++) motion[k] += adj[k];
    if ((m->flags & 2) || !m->rec || !m->rec->f25) {
        float lim = dt * TWO_PI, s = 0.0f - m->steer;
        yaw = s < -lim ? -lim : s > lim ? lim : s;
    }
    h->set_motion(h->u, motion, yaw);
}

/* ------------------------------------------------------------------ state entries */
static void stand_enter(EaglMove *m) {
    m->phase = 0;
    m->flags &= ~0x10u;
}

static void cycle_enter(EaglAction *a) {
    EaglMove *m = &a->m;
    if (m->phase == 4) {
        post_internal(a, 0x29);
        return;
    }
    m->flags = (m->flags & ~2u) | ((m->flags & 1u) << 1);
    if (m->phase == 2) return;
    m->phase = 2;
    m->fn = MF_PLAN;
    float motion[3];
    a->h.motion(a->h.u, motion);
    phase_fn(a, 0.0f, m->pos, m->facing, motion);
    const EaglLocoRec *old = m->rec;
    m->rec = choose(m->blk[m->gait][2], m->h_dest, m->h_face, loco_use_b(m), 1000.0f);
    if (!m->rec) m->rec = old;
    if (old != m->rec) m->steer = 0.0f;
    angle_params(m);
    write_vars(a);
    if (old != m->rec) play_rec(a);
}

static int crouch_state(EaglAction *a) {
    float s = a->h.fvar(a->h.u, "Stance");
    if (s > 0.5f) {
        if (s <= 1.5f) return 1;
        if (s > 2.5f) {
            if (s <= 3.5f) return 3;
            /* character +0x320 (event c811's value: was read as the AI mode) */
            if (s > 4.5f && s <= 5.5f) return (a->h.anim_state ? a->h.anim_state(a->h.u) : 0) == 3;
        }
    }
    return 0;
}

static void move_start(EaglAction *a, int crouch_start) { /* (state 0x16 / 0x17 entry) */
    EaglMove *m = &a->m;
    EaglMoveHost *h = &a->h;
    (void)crouch_start; /* the parameter is not read (0x17 = 0x16) */
    m->timer = 5.0f;
    m->stuck = 0.0f;
    m->flags &= 0xffffff63u;
    if (sqrtf(m->adjust[0] * m->adjust[0] + m->adjust[1] * m->adjust[1] + m->adjust[2] * m->adjust[2]) > 0.0f)
        action_log(a, "move: Starting a move with a non-zero adjustment.");
    m->adjust[0] = m->adjust[1] = m->adjust[2] = 0.0f;
    h->position(h->u, m->pos);
    float motion[3];
    h->motion(h->u, motion);
    m->facing = h->facing(h->u);
    project(a, m->pos, m->final_dest, m->ground);
    memcpy(m->dest, m->ground, 12);
    if (m->phase == 2) {
        cycle_enter(a);
        return;
    }
    float d = dist2d(m->final_dest, m->pos), s = h->fvar(h->u, "Stance");
    int mode = h->ai_mode(h->u);
    if (s <= 0.5f) {
        if (d >= 5.0f)
            m->gait = 0;
        else if (h->has_target(h->u) && h->target_dist(h->u) <= 100.0)
            m->gait = 0;
        else
            m->gait = 4;
    } else if (s <= 1.5f && mode == 3 && d < 5.0f)
        m->gait = 1;
    else if (s <= 2.5f)
        m->gait = 0;
    else if (s <= 3.5f)
        m->gait = 2;
    else if (s <= 4.5f)
        m->gait = 3;
    else if (s <= 5.5f)
        m->gait = mode == 3;
    int has_start = m->blk[m->gait][1] && m->blk[m->gait][1]->n >= 1; /* is 1 */
    m->flags = (m->flags & ~0x60u) | (has_start ? 0x20u : 0u);
    m->phase = 1;
    m->fn = MF_PLAN;
    m->start_dist = d;
    if (m->gait != 3 && h->has_target(h->u)) {
        m->flags |= 1;
        h->target(h->u, m->face);
        if (d < 2.0f && m->gait == 0) {
            if (m->blk[0][4] && m->blk[0][4]->n > 0 && fabsf(head_face(m, m->pos, m->facing)) < 0.5235988f) {
                m->phase = 4;
                m->fn = MF_SHORT;
                m->flags &= ~0x60u;
            } else
                m->gait = 4;
        }
    } else {
        m->flags &= ~1u;
        memcpy(m->face, m->dest, 12);
    }
    m->speed_scale = speed_scale(a);
    phase_fn(a, 0.0f, m->pos, m->facing, motion);
    m->flags |= 2;
    m->speed = m->speed_scale;
    if (m->flags & 0x20)
        m->rec = choose(m->blk[m->gait][1], m->h_dest, m->h_face, 1, d);
    else if (m->phase == 4) {
        m->rec = choose(m->blk[m->gait][4], m->h_dest, m->h_face, 1, d);
        if (m->rec) {
            float mp = eagl_loco_angle_param(m->h_dest, t_ang(m->rec));
            float sp = interp16(t_spd(m->rec->t0), mp);
            float x = dist2d(m->final_dest, m->pos) / sp;
            m->speed_mul = 0.0f > x ? 0.0f : x > 1.0f ? 1.0f : x;
        }
        m->speed = 1.0f;
    } else { /* no Start records: straight to the cycle */
        m->rec = choose(m->blk[m->gait][2], m->h_dest, m->h_face, 1, d);
        m->speed_mul = 1.0f;
        m->speed = 0.0f;
        post_internal(a, 0x2b);
    }
    m->move_h = m->h_dest;
    m->steer = (m->flags & 2) ? 0.0f : m->h_face;
    angle_params(m);
    a->vars[EAGL_VAR_ACCEL] = 0.5f;
    write_vars(a);
    play_rec(a);
}

static void approach_enter(EaglAction *a) { /* (state 0x1b entry) */
    EaglMove *m = &a->m;
    EaglMoveHost *h = &a->h;
    if (m->phase == 4 || m->gait == 3 || !h->has_target(h->u)) {
        post_internal(a, 0x2b);
        return;
    }
    uint32_t old = m->flags;
    int none = (old & 0x48) == 0;
    m->flags |= (uint32_t)none;
    int f2 = !(old & 0x40) || (old & 1) || none;
    m->flags = (m->flags & ~2u) | (f2 ? 2u : 0u);
    if ((m->flags & 0x40) && !(m->flags & 1)) {
        h->position(h->u, m->pos);
        float dir[3] = { m->final_dest[0] - m->pos[0], m->final_dest[1] - m->pos[1], m->final_dest[2] - m->pos[2] };
        float l = sqrtf(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
        if (l != 0.0f)
            for (int k = 0; k < 3; k++) dir[k] /= l;
        float f = h->facing(h->u), fw[3] = { -sinf(f), cosf(f), 0.0f };
        if (fw[0] * dir[0] + fw[1] * dir[1] + fw[2] * dir[2] < 0.7f) m->flags |= 3;
    }
    h->position(h->u, m->pos);
    m->facing = h->facing(h->u);
    memcpy(m->ground, a->mc->final_dest, 12); /* "FinalDestination" */
    memcpy(m->final_dest, m->ground, 12);
    h->target(h->u, m->face);
    const EaglLocoRec *old_rec = m->rec;
    m->speed_scale = m->speed;
    m->phase = 3;
    if (!(m->flags & 0x40)) {
        m->fn = (m->flags & 8) ? MF_STOP : MF_PLAN;
        m->rec = choose(m->blk[m->gait][2], m->h_dest, m->h_face, loco_use_b(m), 1000.0f);
        if (!m->rec) m->rec = old_rec;
    } else {
        m->fn = MF_APPROACH;
        m->rec = choose(m->blk[m->gait][3], m->h_dest, m->h_face, loco_use_b(m), dist2d(m->final_dest, m->pos));
        if (!m->rec) m->rec = old_rec;
    }
    if (old_rec != m->rec) {
        float motion[3];
        h->motion(h->u, motion);
        phase_fn(a, 0.0f, m->pos, m->facing, motion);
        if (!(m->flags & 2)) {
            m->steer = m->h_face;
            m->move_h = 0.0f;
        } else {
            m->steer = 0.0f;
            m->move_h = m->h_dest;
        }
    }
    angle_params(m);
    a->vars[EAGL_VAR_ACCEL] = 0.0f;
    write_vars(a);
    if (old_rec != m->rec) play_rec(a);
}

/* ------------------------------------------------------------------ idle (state 1) */
static void play_field(EaglAction *a, const char *field, float blend) {
    const char *e = a->h.anim_field(a->h.u, field);
    if (e && act_play(a, e, blend, EAGL_LIS_ACTION))
        a->listen_move = 0; /* the action's listener (+4) */
    else
        action_log(a, "move: Failed to find ASG entrypoint %s (%s)", e ? e : "-", field);
}
/* with a name: "<the field's value>:<name>" through */
static void play_field_entry(EaglAction *a, const char *field, const char *name, float blend) {
    const char *f = a->h.anim_field(a->h.u, field);
    char ref[160];
    if (!name) {
        play_field(a, field, blend);
        return;
    }
    snprintf(ref, sizeof(ref), "%s:%s", f ? f : "", name);
    if (f && act_play(a, ref, blend, EAGL_LIS_ACTION))
        a->listen_move = 0;
    else
        action_log(a, "move: Failed to find ASG entrypoint %s (%s)", ref, field);
}
static const char *hit_reaction(EaglAction *a) {
    return a->h.hit_reaction ? a->h.hit_reaction(a->h.u) : NULL;
}
static void melee_op(EaglAction *a, int op, int p) {
    if (a->h.melee) a->h.melee(a->h.u, op, p);
}
static void idle_pick(EaglAction *a) {
    a->ai_mode = a->h.ai_mode(a->h.u);
    a->crouch = crouch_state(a);
    switch (a->ai_mode) {
        case 1: play_field(a, a->crouch == 1 ? "CrouchIdle" : "IdleAnimation", 0.15f); break;
        case 3: play_field(a, a->crouch == 1 ? "CrouchAlert" : "AlertAnimation", 0.15f); break;
        case 4:
        case 6: /* turn to the target first */
            if (a->crouch == 1)
                choose_turn(a, "StandingTurn", "CrouchAlert");
            else if ((a->h.anim_state ? a->h.anim_state(a->h.u) : 0) != 2)
                choose_turn(a, "StandingTurn", "AttackIdleStand");
            else
                choose_turn(a, "StandingTurn", "AttackIdleStandAlternate");
            break;
        case 7: choose_turn(a, "MeatShieldingIdle", "MeatShieldingIdle"); break;
        default: break;
    }
    stand_enter(&a->m);
}

/* ------------------------------------------------------------------ firing (states 3 and 4) */
static void fire(EaglAction *a, int op, float p) {
    if (a->h.fire) a->h.fire(a->h.u, op, p);
}
/* the angle from the character's forward axis (row 1) to its target, positive towards
 * its x axis (row 0), in x87 precision (eagl_track.c). Hosts without the axes: from the facing. */
static double target_angle(EaglAction *a) {
    float t[3], p[3];
    a->h.target(a->h.u, t);
    a->h.position(a->h.u, p);
    float X[3], Y[3];
    if (a->h.axes)
        a->h.axes(a->h.u, X, Y);
    else {
        float f = a->h.facing(a->h.u);
        X[0] = cosf(f);
        X[1] = sinf(f);
        X[2] = 0;
        Y[0] = -sinf(f);
        Y[1] = cosf(f);
        Y[2] = 0;
    }
    return eagl_jtrack_target_angle(t, p, X, Y);
}
/* within 30 degrees no turn: without alt the entry-done event 0x28 is posted at
 * once ({0x28, 0, 2, 0}), else alt plays; otherwise SteerAngle (+0xab4) = (angle + pi) / 2pi,
 * +0x15e = 1 and the field plays (blend 0.15) */
static void choose_turn(EaglAction *a, const char *field, const char *alt) {
    float ang = (float)target_angle(a);
    if (fabsf(ang) <= 0.5235988f) {
        if (!alt) {
            post_internal(a, 0x28);
            return;
        }
        field = alt;
    } else {
        a->vars[EAGL_VAR_STEER] = (ang + PI_F) * 0.15915494f;
        a->f15e = 1;
    }
    play_field(a, field, 0.15f);
}
static void fire_enter(EaglAction *a) { /* (state 4 entry) */
    stand_enter(&a->m);
    fire(a, EAGL_FIRE_BEGIN, 0);
    int st = crouch_state(a);
    const char *f = a->f15c                                                ? "GroupFire_Fire"
                    : st == 1                                              ? "CrouchFireAnimation"
                    : st == 3                                              ? "MeatShieldFire"
                    : (a->h.anim_state ? a->h.anim_state(a->h.u) : 0) == 2 ? "AlternateFireAnimation"
                                                                           : "FireAnimation";
    play_field(a, f, 0.15f);
}
static void fire_exit(EaglAction *a) { /* also the move's end */
    fire(a, EAGL_FIRE_END, 0);
    if (a->f15c) {
        complete(a, 0x26);
        a->f15c = 0;
    } else
        complete(a, 4);
}
static void fire_moving(EaglAction *a) { /* request 4 while moving */
    fire(a, EAGL_FIRE_BEGIN, 0);
    if (crouch_state(a) != 3)
        fire(a, EAGL_FIRE_BOTH, 10.0f);
    else
        fire(a, EAGL_FIRE_RIGHT, 0);
}

/* ------------------------------------------------------------------ the action (0x86xxx) */
static void complete(EaglAction *a, int id) {
    if (id >= 0 && id < 0x28) {
        if (a->tokens[id] != -1) a->h.notify(a->h.u, a->tokens[id]);
        a->tokens[id] = -1;
    }
    if (a->tokens[0] != -1) a->h.notify(a->h.u, a->tokens[0]);
    a->tokens[0] = -1;
    a->busy74 = 0;
    a->busy75 = 0;
}
static void accept(EaglAction *a, int id, int token, int b, int c) {
    if (id >= 0 && id < 0x28) a->tokens[id] = token;
    q_push(&a->iq, id, 0.0f, b, c);
}
static void go(EaglAction *a, int state) {
    a->target = state;
    a->trans = 1;
}

static const int REQ_STATE[0x28] = {
    /* state 0's request -> state table */
    [1] = 1,       [2] = 0x16,    [3] = 0x17,    [4] = 3,       [6] = 5,       [7] = 6,       [8] = 8,
    [9] = 7,       [0xd] = 9,     [0xe] = 10,    [0xf] = 0xb,   [0x11] = 0xc,  [0x12] = 0xd,  [0x13] = 0xe,
    [0x14] = 0xf,  [0x15] = 0x10, [0x17] = 0x11, [0x18] = 0x12, [0x19] = 0x13, [0x1a] = 0x14, [0x1b] = 0x15,
    [0x1c] = 0x1a, [0x1e] = 0x18, [0x1f] = 0x19, [0x21] = 0x1c, [0x22] = 0x1d, [0x23] = 0x1e, [0x24] = 0x1f,
    [0x25] = 0x20, [0x26] = 3,    [0x27] = 0x23
};

static void state0(EaglAction *a, const EaglActEvent *e) {
    int id = e->id;
    if (id < 0) return;
    if (id == 0) {
        a->busy74 = 1;
        return;
    }
    if (id == 0x1d) {
        complete(a, 0x1d);
        return;
    }
    if (id == 0xb || id == 0xc) {
        once(a, 4, "requests 0xb / 0xc");
        return;
    }
    if (id == 5) {
        once(a, 5, "request 5");
        return;
    }
    if (id >= 0x28 || !REQ_STATE[id]) return;
    int st = REQ_STATE[id];
    if (st != 1 && st != 0x16 && st != 0x17 && st != 3 && st != 0x15 && st != 0x18 && st != 9 && st != 0xb &&
        st != 0x11 && st != 6 && st != 7 && st != 8 && st != 0x14 && !(st >= 0xc && st <= 0x10) && st != 0x19 &&
        st != 0x1c && st != 0x1d && st != 0x23 && st != 0x13 && st != 0x12 && st != 0xa && st != 5 && st != 0x20) {
        char w[64];
        snprintf(w, sizeof(w), "request %#x -> state %#x", id, st);
        once(a, 6, w);
        return;
    }
    if (id == 4) a->f15c = 0;
    if (id == 0x26) a->f15c = 1;
    go(a, st);
}
static void handle(EaglAction *a, int st, const EaglActEvent *e) {
    EaglMove *m = &a->m;
    int id = e->id;
    switch (st) {
        case 1: /* stand */
            if (id == -1) {
                stand_enter(m);
                a->f15f = 0;
                return;
            }
            if (id == -3) {
                if (!a->f15f) {
                    idle_pick(a);
                    a->f15f = 1;
                }
                return;
            }
            if (id == -2) {
                complete(a, 1);
                return;
            }
            if (id == 0x28) {
                a->f15e = 0;
                complete(a, 1);
                idle_pick(a);
                return;
            }
            if (id == 1) {
                if (a->ai_mode != a->h.ai_mode(a->h.u) || a->crouch != crouch_state(a)) a->f15f = 0;
                return;
            }
            break;
        case 0x17:
            if (id == -1) {
                a->busy75 = 1;
                move_start(a, 1);
                return;
            }
            /* fall through: the rest as state 0x16 */
        case 0x16: /* start */
            if (id == -1) {
                a->busy75 = 1;
                move_start(a, 0);
                return;
            }
            if (id == -3) {
                move_step(a, e->f);
                return;
            }
            if (id == -2) {
                a->busy75 = 0;
                return;
            }
            if (id == 0x2b) {
                go(a, 2);
                return;
            }
            if (id == 1) {
                m->flags |= 0xc;
                return;
            }
            if (id == 2 || id == 3 || id == 4) return;
            break;
        case 2: /* moving */
            if (id == -1) {
                cycle_enter(a);
                return;
            }
            if (id == -3) {
                move_step(a, e->f);
                return;
            }
            if (id == -2 || id == 10) { /* then */
                fire(a, EAGL_FIRE_END, 0);
                fire_exit(a);
                return;
            }
            if (id == 0x29) {
                go(a, 0x1b);
                return;
            }
            if (id == 1) {
                m->flags |= 0xc;
                return;
            }
            if (id == 2 || id == 3) {
                if (m->gait != 0) m->flags |= 0x18;
                return;
            }
            if (id == 4) {
                fire_moving(a);
                return;
            }
            if (id == 0x28) return;
            if (id == 0x2c) {
                a->h.notify(a->h.u, -2);
                a->busy74 = a->busy75 = 0;
                action_log(a, "move: stuck (0x2c)");
                return;
            }
            break;
        case 0x1b: /* approach / stop */
            if (id == -1) {
                a->busy75 = 1;
                approach_enter(a);
                return;
            }
            if (id == -3) {
                move_step(a, e->f);
                return;
            }
            if (id == -2) {
                a->busy75 = 0;
                if (m->flags & 0x10) { /* re-plan, the move goes again */
                    int tok = a->tokens[2];
                    a->tokens[2] = -1;
                    accept(a, 2, tok, 2, 0);
                } else {
                    complete(a, 2);
                    complete(a, 3);
                }
                return;
            }
            if (id == 0x2b) {
                go(a, 1);
                return;
            }
            if (id == 1) {
                m->flags |= 0xc;
                return;
            }
            if (id == 2 || id == 3 || id == 4) return;
            break;
        case 3: /* turn to fire */
            if (id == -1) {
                stand_enter(m);
                if (a->h.ai_mode(a->h.u) == 7)
                    choose_turn(a, "MeatShieldingIdle", "MeatShieldingIdle");
                else
                    choose_turn(a, "StandingTurn", NULL);
                return;
            }
            if (id == -2) return;
            if (id == 0x28) {
                a->f15e = 0;
                go(a, 4);
                return;
            }
            if (id == 4) return;
            break;
        case 0x15:          /* death (request 0x1b, CFatalState) */
            if (id == -1) {
                a->busy75 = 1;
                /* the state stack cleared, character +0xa94 = 0 and, action +0x14c = 1 */
                melee_op(a, EAGL_MELEE_DEATH_ENTER, 0);
                a->f14c = 1;
                stand_enter(m);
                play_field(a, "DeathAnimation", 0.15f);
                /* character +0x320 == 4: the ragdoll impulse: a pending ragdoll starts
                 */
                if (a->h.death_enter) a->h.death_enter(a->h.u);
                return;
            }
            if (id == -2) {
                complete(a, 0x1b);
                a->busy74 = 0;
                return;
            } /* (+ the queues flushed) */
            if (id == 0x28) {
                go(a, 0);
                return;
            } /* the death's end -> its token (0x22) */
            /* swallowed: 1-6, 0xd, 0xf, 0x1a, 0x1b; any other request goes to state 0 as usual (checked in the
             * emulator) */
            if ((id >= 1 && id <= 6) || id == 0xd || id == 0xf || id == 0x1a || id == 0x1b) return;
            break;
        case 0x18: /* a gag animation (request 0x1e) */
            /* stand's enter, then the reference
             * through with the 0.15 blend */
            if (id == -1 || id == 0x1e) {
                stand_enter(m);
                if (act_play(a, a->gag_ref, 0.15f, EAGL_LIS_ACTION))
                    a->listen_move = 0;
                else
                    q_push(&a->iq, 0x28, 0.0f, 2, 0); /* GERA: missing -> done */
                return;
            }
            if (id == -2) {
                complete(a, 0x1e);
                return;
            } /* the requester's token (0x17c) */
            if (id == 0x28) {
                go(a, 0);
                return;
            }
            break;
        /* the melee strike (request 0xd, CMeleeStrikeBehavior) */
        case 9:
            if (id == -1) {
                stand_enter(m);
                a->f15d = 1;
                play_field(a, "MeleeStrike", 0.15f); /* with */
                melee_op(a, EAGL_MELEE_SPEECH, 6);
                return;
            }
            if (id == -2) {
                a->f15d = 0;
                complete(a, 0xd);
                return;
            } /* the requester's token (MeleeStrikeDone) */
            if (id == 0x28) {
                go(a, 0);
                return;
            }
            if (id == 0xd) return;
            break;
        /* a melee hit reaction (request 0xf, CTakeMeleeHitState) */
        case 0xb:
            if (id == -1 || id == 0xf) { /* (a new 0xf restarts it) */
                if (id == -1) a->busy75 = 1;
                stand_enter(m);
                play_field_entry(a, "MeleeHitReaction", hit_reaction(a), 0.15f);
                return;
            }
            if (id == -2) {
                complete(a, 0xf);
                return;
            }
            if (id == 0x28) {
                a->busy75 = 0;
                go(a, 0);
                return;
            }
            break;
        /* the grenade throw (request 6, GrenadeBehavior) */
        case 5:
            if (id == -1) { /* GrenadeThrow */
                stand_enter(m);
                play_field(a, "GrenadeThrow", 0.15f);
                return;
            }
            if (id == -2) {
                complete(a, 6);
                return;
            } /* the token (0x241) */
            if (id == 0x28) {
                go(a, 0);
                return;
            }
            if (id == 6) return; /* (a new throw is swallowed) */
            break;
        /* the grenade dive (request 0x25, the grenade responses) */
        case 0x20:
            /* GrenadeDive:<c> */
            if (id == -1) {
                const char *n = e->c == 0   ? "Forward"
                                : e->c == 4 ? "Backward"
                                : e->c == 6 ? "Left"
                                : e->c == 2 ? "Right"
                                : e->c == 8 ? "InPlace"
                                            : "";
                stand_enter(m);
                play_field_entry(a, "GrenadeDive", n, 0.15f);
                return;
            }
            if (id == -2) {
                complete(a, 0x25);
                return;
            } /* the token (0xc2 or none) */
            if (id == 0x28) {
                go(a, 0);
                return;
            }
            if (id == 0x25) return;
            break;
        case 0x23:          /* a knock-back (request 0x27, CKnockBackState) */
            if (id == -1) { /* +0x75 = 1 */
                static const char *const KN[5] = { "KnockFront", "KnockBack", "KnockRight", "KnockLeft",
                                                   "KnockInPlace" };
                a->busy75 = 1;
                stand_enter(m);
                play_field_entry(a, "Knockback", KN[e->c >= 0 && e->c < 5 ? e->c : 4], 0.15f); /* blend */
                return;
            }
            if (id == -2) {
                complete(a, 0x27);
                return;
            } /* the token (KnockbackAnimDone) */
            if (id == 0x28) {
                a->busy75 = 0;
                go(a, 0);
                return;
            }
            /* a new knock-back request is swallowed (the entry plays on) */
            if (id == 0x27) return;
            break;
        case 0x11:          /* stunned (request 0x17, CMeleeStunnedState) */
            if (id == -1) { /* blend 0.15 x 3 */
                stand_enter(m);
                play_field(a, "MeleeStun", 0.15f * 3.0f);
                return;
            }
            if (id == -2) {
                complete(a, 0x17);
                return;
            }
            if (id == 0x28) {
                go(a, 0);
                return;
            }
            if (id == 0x17) return;
            break;
        /* the melee death (request 0x1a, CMeleeFatalState) */
        case 0x14:
            if (id == -1) {
                a->busy75 = 1;
                /* the state stack cleared; character +0xa94 = 0; action +0x14c = 1 */
                melee_op(a, EAGL_MELEE_DEATH_ENTER, 0);
                a->f14c = 1;
                stand_enter(m);
                play_field_entry(a, "MeleeDeath", hit_reaction(a), 0.15f);
                return;
            }
            if (id == -2) {
                complete(a, 0x1a);
                a->busy74 = 0;
                return;
            } /* (+ the queues flushed) */
            /* (shared by 0x13 / 0x14 / 0x15): the
             * entry's end leaves; its exit sends the token */
            if (id == 0x28) {
                go(a, 0);
                return;
            }
            if ((id >= 1 && id <= 6) || id == 0xd || id == 0xf || id == 0x1a || id == 0x1b) return; /* (as 0x15) */
            break;
        /* the meat shield: the hostage's states (CMeatshieldedState) and the captor's grab and kill. 0xc / 0xd
         * clear the state stack (always empty here) and play with blend 0; c (the event's +0xc) = the grab
         * came from the front */
        case 0xc: /* request 0x11: an NPC's hostage */
        case 0xd: /* request 0x12: a player's hostage */
            if (id == -1) {
                stand_enter(m);
                if (st == 0xd) a->busy75 = 1;
                play_field(a,
                           e->c        ? "MeleeMeatshieldFront"
                           : st == 0xc ? "MeleeMeatshield"
                                       : "MeleeMeatshieldBackPVN",
                           0.0f);
                return;
            }
            if (id == -2) {
                complete(a, st == 0xc ? 0x11 : 0x12);
                return;
            }
            if (id == 0x28) {
                if (st == 0xd) a->busy75 = 0;
                go(a, 0);
                return;
            }
            /* swallowed: 0x11, 1, 3, 2, 4, 6, 0xd, 5, 0xf; 0xd also 0x17 (re-checked against in the
             * emulator: 5 and 0xf were missing) */
            if (id == 0x11 || id == 1 || id == 2 || id == 3 || id == 4 || id == 5 || id == 6 || id == 0xd ||
                id == 0xf || (st == 0xd && id == 0x17))
                return;
            break;
        /* request 0x13: struggling, an NPC's hostage */
        case 0xe:
        /* request 0x14: struggling, a player's */
        case 0xf:
            if (id == -1) {
                stand_enter(m);
                play_field(a, st == 0xe ? "MeleeStruggleMeatshield" : "MeleePVNStruggleMeatshield",
                           st == 0xe ? 0.15f : 0.0f);
                return;
            }
            if (id == -2) {
                complete(a, st == 0xe ? 0x13 : 0x14);
                return;
            }
            if (id == 0x28) {
                go(a, 0);
                return;
            }
            if (id == (st == 0xe ? 0x13 : 0x14)) return;
            break;
        case 0x10: /* request 0x15: the hostage hit */
            if (id == -1) {
                a->busy75 = 1;
                stand_enter(m);
                play_field(a, "MeatShieldHit", 0.0f);
                return;
            }
            if (id == -2) {
                complete(a, 0x15);
                return;
            }
            if (id == 0x28) {
                a->busy75 = 0;
                go(a, 0);
                return;
            }
            if (id == 0x15 || id == 0x11 || id == 0x17 || id == 1 || id == 2 || id == 3 || id == 4 || id == 5 ||
                id == 6 || id == 0xd || id == 0xf)
                return;
            break;
        /* the Magnetic Field: CMagneticFieldState's requests. Each enters with the
         * stand's and the AnimationSet's entry through with the 0.15 blend; its end (0x28)
         * leaves and the exit sends the request's token */
        case 0x13: /* request 0x19: MagneticFieldEnter */
        case 0x12: /* request 0x18: MagneticFieldFloat */
            if (id == -1) {
                stand_enter(m);
                play_field(a, st == 0x13 ? "MagneticFieldEnter" : "MagneticFieldFloat", 0.15f);
                return;
            }
            if (id == -2) {
                complete(a, st == 0x13 ? 0x19 : 0x18);
                return;
            }
            if (id == 0x28) {
                go(a, 0);
                return;
            }
            if (id == 5 || id == 0xf || id == (st == 0x13 ? 0x19 : 0x18)) return; /* swallowed (the emulator's table) */
            break;
        case 0xa: /* request 0xe: MagneticFieldTakeHit */
            /* (a new 0xe restarts it; the entry also sets +0x75) */
            if (id == -1 || id == 0xe) {
                if (id == -1) a->busy75 = 1;
                stand_enter(m);
                play_field(a, "MagneticFieldTakeHit", 0.15f);
                return;
            }
            if (id == -2) {
                complete(a, 0xe);
                return;
            }
            if (id == 0x28) {
                a->busy75 = 0;
                go(a, 0);
                return;
            }
            break;
        /* request 0x1f: a field */
        case 0x19:
            if (id == -1) {
                stand_enter(m);
                play_field(a, a->field, 0.15f);
                return;
            }
            if (id == -2) {
                complete(a, 0x1f);
                return;
            }
            if (id == 0x28) {
                go(a, 0);
                return;
            }
            break;
        case 0x1c: /* request 0x21: the captor's kill */
        case 0x1d: /* request 0x22 */
            if (id == -1) {
                a->busy75 = 1;
                stand_enter(m);
                play_field(a, "MeatShieldKill", 0.15f);
                return;
            }
            if (id == -2) {
                complete(a, st == 0x1c ? 0x21 : 0x22);
                return;
            }
            if (id == 0x28) {
                go(a, 0);
                return;
            }
            break;
        /* the Peek behaviours' shots: state 6 (request 7) LeanOutShoot / CrouchLeanOutShoot, 8 (request 8)
         * BlindShot / CrouchBlindShot, 7 (request 9) PopUpShoot; exits
         * (9). A new request 6 is swallowed; 0x28 (the entry's end) leaves */
        case 6:
        case 8:
            if (id == -1) {
                fire(a, EAGL_FIRE_BEGIN, 0);
                stand_enter(m);
                melee_op(a, EAGL_MELEE_TORSO, st == 6);
                melee_op(a, EAGL_MELEE_A95, 1);
                play_field(a,
                           crouch_state(a) == 1 ? (st == 6 ? "CrouchLeanOutShoot" : "CrouchBlindShot")
                                                : (st == 6 ? "LeanOutShoot" : "BlindShot"),
                           0.15f);
                return;
            }
            if (id == -2) {
                fire(a, EAGL_FIRE_END, 0);
                melee_op(a, EAGL_MELEE_A95, 0);
                melee_op(a, EAGL_MELEE_TORSO, 0);
                complete(a, st == 6 ? 7 : 8);
                return;
            }
            if (id == 0x28) {
                go(a, 0);
                return;
            }
            if (id == 6) return;
            break;
        case 7:
            if (id == -1) {
                fire(a, EAGL_FIRE_BEGIN, 0);
                float r = a->h.frand ? a->h.frand(a->h.u, 0.0f, 1.0f) : 0.0f;
                if (0.5f <= r) {
                    melee_op(a, EAGL_MELEE_TORSO, 0);
                    melee_op(a, EAGL_MELEE_A95, 1);
                }
                stand_enter(m);
                play_field(a, "PopUpShoot", 0.15f);
                return;
            }
            if (id == -2) {
                fire(a, EAGL_FIRE_END, 0);
                melee_op(a, EAGL_MELEE_A95, 0);
                melee_op(a, EAGL_MELEE_TORSO, 0);
                complete(a, 9);
                return;
            }
            if (id == 0x28) {
                go(a, 0);
                return;
            }
            if (id == 6) return;
            break;
        case 4: /* fire */
            if (id == -1) {
                fire_enter(a);
                return;
            }
            if (id == -2) {
                fire_exit(a);
                return;
            }
            if (id == 0x28) {
                go(a, 0);
                return;
            } /* the (always empty) state stack */
            if (id == 4) return;
            break;
        default: break;
    }
    state0(a, e);
}
static void process(EaglAction *a) {
    EaglActEvent e;
    while (q_pop(&a->iq, &e)) {
        handle(a, a->cur, &e);
        while (a->trans) {
            /* queued 0x28 events are dropped */
            EaglActQueue keep = { .head = 0, .n = 0 };
            EaglActEvent x;
            while (q_pop(&a->iq, &x))
                if (x.id != 0x28) keep.e[keep.n++] = x;
            a->iq = keep;
            a->trans = 0;
            /* the exit {-2, 0, 2, 0}; the entry {-1, 0} with the request's b and c */
            EaglActEvent ex = { -2, 0, 2, 0, -1 }, en = { -1, 0, e.b, e.c, -1 };
            handle(a, a->cur, &ex);
            action_log(a, "move: state %s -> %s", eagl_action_state_name(a->cur), eagl_action_state_name(a->target));
            a->cur = a->target;
            handle(a, a->cur, &en);
        }
    }
}

void eagl_action_init(EaglAction *a, const EaglMoveHost *h, const EaglLoco *loco, EaglMoveComp *mc) {
    memset(a, 0, sizeof(*a));
    a->h = *h;
    a->loco = loco;
    a->mc = mc;
    for (int i = 0; i < 0x28; i++) a->tokens[i] = -1;
    a->ai_mode = -1;
    a->crouch = -1;
    /* the AnimationSet's references, looked up in loco.dat by their CRC */
    static const char *const F[5][4] = { { "MoveStart", "MoveCycle", "MoveStop", "ShortMove" },
                                         { "CrouchMoveStart", "CrouchMoveCycle", "CrouchMoveStop", "ShortMove" },
                                         { "MeatShieldingMoveStart", "MeatShieldingMoveCycle", "MeatShieldingMoveStop",
                                           "ShortMove" },
                                         { "IdleWalkStart", "IdleWalkCycle", "IdleWalkStop", "ShortMove" },
                                         { "SlowMoveStart", "SlowMoveCycle", "SlowMoveStop", "ShortMove" } };
    for (int g = 0; g < 5; g++)
        for (int k = 0; k < 4; k++) {
            const char *s = h->anim_field(h->u, F[g][k]);
            a->m.blk[g][k + 1] = s && loco ? eagl_loco_find(loco, eagl_crc32(s)) : NULL;
        }
}
/* only queues (grows the deque); the action's update takes it. Processing here re-entered the
 * state machine from a request's completion token (the meat shield's 0x15 -> 0x40 -> 0x14 chain) */
void eagl_action_accept(EaglAction *a, int id, int token, int b, int c) {
    accept(a, id, token, b, c);
}
void eagl_action_accept_field(EaglAction *a, int id, int token, int b, const char *field) {
    snprintf(a->field, sizeof(a->field), "%s", field ? field : "");
    accept(a, id, token, b, 0);
}
void eagl_action_post_field(EaglAction *a, int id, int token, int b, const char *field) {
    snprintf(a->field, sizeof(a->field), "%s", field ? field : "");
    eagl_action_post(a, id, token, b, 0);
}
void eagl_action_post(EaglAction *a, int id, int token, int b, int c) {
    q_push(&a->xq, id, 0.0f, b, c);
    if (a->xq.n) a->xq.e[(a->xq.head + a->xq.n - 1) % EAGL_ACTQ].tok = token;
}

/* (the AI's action interface +4): drop the queued requests, forget the token slots
 * and the interrupt flag +0x74 */
/* the external queue flushed, every request's token forgotten (+0xac .. +0x148 =
 * -1), +0x74 = 0. A request then replaced (a hostage's struggle by the neck snap's MeleeDeath) completes with no
 * telegram */
void eagl_action_clear(EaglAction *a) {
    a->xq.n = 0;
    a->xq.head = 0;
    a->busy74 = 0;
    for (int i = 0; i < 0x28; i++) a->tokens[i] = -1;
}
void eagl_action_gag_anim(EaglAction *a, const char *ref, int token) {
    snprintf(a->gag_ref, sizeof(a->gag_ref), "%s", ref ? ref : "");
    eagl_action_clear(a);
    eagl_action_post(a, 0x1e, token, 3, 0);
}

void eagl_action_update(EaglAction *a, float dt) {
    process(a);
    EaglActEvent e;
    while (a->xq.n) {
        e = a->xq.e[a->xq.head];
        if ((a->busy75 || a->busy74) && e.id != 0) break;
        q_pop(&a->xq, &e);
        accept(a, e.id, e.tok, e.b, e.c);
        process(a);
    }
    q_push(&a->iq, -3, dt, 2, 0);
    process(a);
    /* the rest of: the trackers' switches. The aim within 60 degrees of the target (the
     * stored float; in multiplayer, the game's +0x23c 4, always), the head within 100 (the x87
     * value); neither in the animation state 4 (+0x320) or after a death (+0x14c), the head not in a melee strike
     * (+0x15d) nor while +0xab0 is set; both only with a target. (The character's is the character itself
     * for soldiers: the branch without it, alone, is not taken.) */
    if (!a->h.track) return;
    double ang = fabs(target_angle(a));
    int head = 1.7453292608261108 > ang;
    int torso = 1.0471975803375244f > (float)ang;
    if (a->h.anim_state && a->h.anim_state(a->h.u) == 4) head = torso = 0;
    int tgt = a->h.has_target ? a->h.has_target(a->h.u) : 0;
    a->h.track(a->h.u, 0, torso && !a->f14c && tgt);
    if (a->h.head_held && a->h.head_held(a->h.u)) return;
    a->h.track(a->h.u, 1, head && !a->f14c && !a->f15d && tgt);
}

void eagl_action_entry_done(EaglAction *a) {
    q_push(&a->iq, 0x28, 0.0f, 2, 0);
}
void eagl_action_listener_msg(EaglAction *a, int l) {
    if (l == EAGL_LIS_MOVE)
        post_internal(a, 0x2b);
    else if (l == EAGL_LIS_ACTION)
        eagl_action_entry_done(a);
}
void eagl_action_entry_end(EaglAction *a) {
    if (a->listen_move)
        post_internal(a, 0x2b); /* {0x2b, 0, 2, 0} */
    else
        eagl_action_entry_done(a);
}

const char *eagl_action_state_name(int s) {
    switch (s) {
        case 0: return "none";
        case 1: return "stand";
        case 0x16: return "start";
        case 0x17: return "start(crouch)";
        case 2: return "moving";
        case 0x1b: return "approach";
        case 3: return "turn-to-fire";
        case 4: return "fire";
        case 0x15: return "death";
        case 0x18: return "gag-anim";
        case 9: return "melee-strike";
        case 6: return "lean-out";
        case 7: return "pop-up";
        case 8: return "blind-shot";
        case 0xb: return "melee-hit";
        case 0x11: return "melee-stun";
        case 0x14: return "melee-death";
        case 0xc: return "meatshielded";
        case 0xd: return "meatshielded(player)";
        case 0xe: return "meat-struggle";
        case 0xf: return "meat-struggle(player)";
        case 0x10: return "meat-hit";
        case 0x19: return "field-anim";
        case 0x13: return "magfield-enter";
        case 0x12: return "magfield-float";
        case 0xa: return "magfield-hit";
        case 0x1c:
        case 0x1d: return "meat-kill";
        case 5: return "grenade-throw";
        case 0x20: return "grenade-dive";
        default: {
            static char b[8];
            snprintf(b, sizeof(b), "%#x", s);
            return b;
        }
    }
}

/* the level's teardown: the move action's obstacle query (the level's AIObstacleAvoid objects); every static of the
 * level's as at the process start (eagl_reset.h) */
#define EAGL_MOVE_LEVEL_FREE_INIT(X) X(g_obst) X(g_obst_ctx)
#define EAGL_MOVE_LEVEL_FREE_ZERO(X)
LEVEL_STATE(EAGL_MOVE_LEVEL_FREE_INIT, EAGL_MOVE_LEVEL_FREE_ZERO)
void eagl_move_level_free(void) {
    level_state_reset();
}
