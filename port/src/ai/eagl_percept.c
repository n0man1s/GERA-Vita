/* AI perception (see eagl_percept.h). Original GERA code. */
#include "ai/eagl_percept.h"
#include "core/step60.h"
#include "core/eagl_reset.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static EaglPerceptWorld W;
static EaglAgent *g_head;
static int g_nagents;
/* the mode-1 sensors (the turrets'), for the agents' removal */
static EaglSensor1 *g_s1[64];
static int g_ns1;
static EaglEncTable **g_enc;
static int g_nenc;

static void percept_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void percept_log(const char *fmt, ...) {
    if (!W.log) return;
    char b[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    W.log(b);
}
static const char *agent_name(const EaglAgent *a) {
    return a ? (a->name ? a->name : "?") : "-";
}

void eagl_percept_world(const EaglPerceptWorld *w) {
    W = *w;
}
void eagl_percept_reset(void) {
    for (int i = 0; i < g_nenc; i++) free(g_enc[i]);
    free(g_enc);
    g_enc = NULL;
    g_nenc = 0;
    g_head = NULL;
    g_nagents = 0;
    g_ns1 = 0;
}
EaglEncTable *eagl_percept_encounter(int id, int team) {
    for (int i = 0; i < g_nenc; i++)
        if (g_enc[i]->id == id) return g_enc[i];
    EaglEncTable **n = realloc(g_enc, (size_t)(g_nenc + 1) * sizeof(*n));
    if (!n) return NULL;
    g_enc = n;
    EaglEncTable *t = calloc(1, sizeof(*t));
    if (!t) return NULL;
    t->id = id;
    t->team = team;
    g_enc[g_nenc++] = t;
    return t;
}

/* ---------------------------------------------------------------- handles and candidates */
static int handle_equal(const EaglTHandle *a, const EaglTHandle *b) {
    return a->type == b->type && ((a->type != 0 && a->target == b->target) || a->agent == b->agent);
}
static void cand_eye(const EaglAgent *c, float o[3]) {
    o[0] = c->pos[0];
    o[1] = c->pos[1];
    o[2] = c->pos[2] + (c->crouch ? 0.8f : 1.5f);
}
static float hp_frac(const EaglAgent *c) {
    return c->hp_max != 0.0f ? c->hp / c->hp_max : 0.0f;
}

/* ---------------------------------------------------------------- the encounter table */
static int tab_find(const EaglEncTable *t, const EaglTHandle *h) {
    for (int i = 0; i < t->hw; i++) {
        const EaglTEntry *e = &t->e[i];
        if ((e->h.agent || e->h.target) && handle_equal(&e->h, h)) return i;
    }
    return -1;
}
static void entry_place(EaglTEntry *e) {
    if (e->h.type == 0 && e->h.agent) {
        memcpy(e->pos, e->h.agent->pos, 12);
        cand_eye(e->h.agent, e->eye);
    }
}
static int tab_add(EaglEncTable *t, const EaglTHandle *h) {
    int i = tab_find(t, h);
    if (i >= 0) {
        if (++t->e[i].refs != 1) return i;
        entry_place(&t->e[i]);
        if (W.enc_telegram) W.enc_telegram(W.ctx, t, 0x80);
        return i;
    }
    if (t->used == t->hw) {
        if (t->hw == EAGL_TTAB_MAX) {
            percept_log("percept: encounter %d target table full", t->id);
            return -1;
        }
        i = t->hw++;
    } else {
        i = -1;
        for (int k = 0; k < t->hw; k++)
            if (!t->e[k].h.agent && !t->e[k].h.target) {
                i = k;
                break;
            }
        if (i < 0) return -1;
    }
    EaglTEntry *e = &t->e[i];
    e->h = *h;
    entry_place(e);
    e->refs++;
    t->used++;
    percept_log("percept: encounter %d learns of %s (slot %d, %d known)", t->id, agent_name(h->agent), i, t->used);
    if (W.enc_telegram) W.enc_telegram(W.ctx, t, 0x80);
    return i;
}
static void tab_release(EaglEncTable *t, const EaglTHandle *h) {
    int i = tab_find(t, h);
    if (i >= 0 && t->e[i].refs) t->e[i].refs--;
}
/* from each encounter's AI update (after its GEAR rules and before its scheduler):
 * every entry someone references (+0x30 > 0) takes its target's position again and its eye (+ 0.8
 * crouched, 1.5 standing). The squads' cover rays aim at that eye; the squads update after the encounters
 * . Entries nobody references keep what eagl_percept_enc_note gave them. */
void eagl_percept_enc_refresh(int id) {
    for (int k = 0; k < g_nenc; k++) {
        EaglEncTable *t = g_enc[k];
        if (t->id != id) continue;
        for (int i = 0; i < t->hw; i++)
            if (t->e[i].refs > 0) entry_place(&t->e[i]);
        return;
    }
}
int eagl_percept_enc_threat_point(const EaglEncTable *t, float out[3]) {
    return t && W.threat_point ? W.threat_point(W.ctx, t->id, out) : 0;
}
/* a stimulus noted by the encounter (CIdleState / CAlertState 0x65 / 0x66 handlers).
 * An existing entry nobody sees takes the position (pos and eye = pos + 1.5); a new one is added with
 * no references. No telegram. */
void eagl_percept_enc_note(EaglEncTable *t, EaglAgent *src, const float pos[3]) {
    if (!t || !src) return;
    EaglTHandle h = { 0, src, NULL };
    int i = tab_find(t, &h);
    if (i >= 0) {
        EaglTEntry *e = &t->e[i];
        if (e->refs != 0) return;
        memcpy(e->pos, pos, 12);
        memcpy(e->eye, pos, 12);
        e->eye[2] += 1.5f;
        return;
    }
    if (t->used == t->hw) {
        if (t->hw == EAGL_TTAB_MAX) {
            percept_log("percept: encounter %d target table full", t->id);
            return;
        }
        i = t->hw++;
    } else {
        i = -1;
        for (int k = 0; k < t->hw; k++)
            if (!t->e[k].h.agent && !t->e[k].h.target) {
                i = k;
                break;
            }
        if (i < 0) return;
    }
    EaglTEntry *e = &t->e[i];
    e->h = h;
    memcpy(e->pos, pos, 12);
    memcpy(e->eye, pos, 12);
    e->eye[2] += 1.5f;
    t->used++;
    percept_log("percept: encounter %d notes %s at (%.2f %.2f %.2f) (slot %d, %d known)", t->id, agent_name(src),
                pos[0], pos[1], pos[2], i, t->used);
}
/* BumpedByPlayer: the bumping agent is added and released at once (known, seen by nobody) */
void eagl_percept_enc_learn(EaglEncTable *t, EaglAgent *a) {
    if (!t || !a) return;
    EaglTHandle h = { 0, a, NULL };
    tab_add(t, &h);
    tab_release(t, &h);
}
/* "squads start aware": every character agent of another team is added and released at once
 * (known, seen by nobody); each add sends the encounter's AIs telegram 0x80 */
void eagl_percept_enc_learn_hostiles(EaglEncTable *t) {
    if (!t) return;
    for (EaglAgent *a = g_head; a; a = a->next) {
        if (a->kind != 1 || a->team == t->team) continue;
        EaglTHandle h = { 0, a, NULL };
        tab_add(t, &h);
        tab_release(t, &h);
    }
}
void eagl_percept_encounter_start(EaglEncTable *t, int aware) { /* (the target-table part) */
    if (!t || t->started) return;
    t->started = 1;
    if (aware) eagl_percept_enc_learn_hostiles(t);
}

/* ---------------------------------------------------------------- the visible bits (target object +0x118) */
static int vis_get(const EaglTargetInfo *ti, int i) {
    return i >= 0 && i < 32 && (ti->vis >> i & 1);
}
static int vis_set(EaglTargetInfo *ti, int i, int on) { /* 1 when it changed */
    if (i < 0 || i >= 32 || vis_get(ti, i) == !!on) return 0;
    if (on)
        ti->vis |= 1u << i;
    else
        ti->vis &= ~(1u << i);
    return 1;
}

/* ---------------------------------------------------------------- agents */
void eagl_percept_agent_init(EaglAgent *a, int kind, int team, EaglEncTable *enc, float hp, void *u, const char *name) {
    memset(a, 0, sizeof(*a));
    a->kind = kind;
    a->team = team;
    a->enc = enc;
    a->hp = a->hp_max = hp;
    a->u = u;
    a->name = name;
    a->mode = 1;
    a->ti.idx = 0;
    a->ti.mul = 1.0f;
}
void eagl_percept_agent_link(EaglAgent *a) {
    a->next = g_head;
    g_head = a;
    g_nagents++;
}
void eagl_percept_release_seen(EaglAgent *a) { /* what it saw is released */
    if (a->enc)
        for (int i = 0; i < a->enc->hw; i++)
            if ((a->enc->e[i].h.agent || a->enc->e[i].h.target) && vis_get(&a->ti, i)) {
                if (a->enc->e[i].refs) a->enc->e[i].refs--;
                vis_set(&a->ti, i, 0);
            }
}
void eagl_percept_agent_unlink(EaglAgent *a) {
    eagl_percept_release_seen(a);
    if (a->ti.h.agent) a->ti.h.agent->attackers--;
    EaglAgent **p = &g_head;
    while (*p && *p != a) p = &(*p)->next;
    if (*p) {
        *p = a->next;
        g_nagents--;
    }
    for (int k = 0; k < g_ns1; k++) eagl_percept_s1_drop(g_s1[k], a);
    /* GERA: nothing may keep pointing at it (the engine's handles are guarded elsewhere; not traced) */
    for (EaglAgent *o = g_head; o; o = o->next) {
        if (o->sen.cursor == a) o->sen.cursor = a->next;
        if (o->ti.h.agent == a) {
            o->ti.h.agent = NULL;
            o->ti.ent = NULL;
            o->ti.h.type = 0;
        }
    }
    for (int k = 0; k < g_nenc; k++)
        for (int i = 0; i < g_enc[k]->hw; i++)
            if (g_enc[k]->e[i].h.agent == a) g_enc[k]->e[i].h.agent = NULL;
}
/* NPCDied at the encounters: with the handle {0, the dead}: the
 * first entry that matches is cleared, its refs 0, the table's count (+0x500) - 1 and its slots in
 * use (+0x504) the highest non-empty one + 1; EncounterTargetRemoved to the encounter's squads, whose AIs
 * drop the target when it is theirs; RemovedDeadTarget only with the game's flag bit 1. GERA also
 * clears every AI's seen bit for the slot (the engine leaves them; a reused slot would inherit them) */
static void enc_remove_all(EaglAgent *dead, const char *why) { /* at every encounter */
    if (!dead) return;
    for (int k = 0; k < g_nenc; k++) {
        EaglEncTable *t = g_enc[k];
        for (int i = 0; i < t->hw; i++) {
            if (t->e[i].h.type != 0 || t->e[i].h.agent != dead) continue;
            memset(&t->e[i].h, 0, sizeof(t->e[i].h));
            t->e[i].refs = 0;
            t->used--;
            int hw = 0;
            for (int j = 0; j < EAGL_TTAB_MAX; j++)
                if (t->e[j].h.agent || t->e[j].h.target) hw = j + 1;
            t->hw = hw;
            for (EaglAgent *o = g_head; o; o = o->next) {
                if (o->enc == t) vis_set(&o->ti, i, 0);
                if (o->ti.h.agent == dead) {
                    o->ti.h.agent->attackers--;
                    o->ti.h.agent = NULL;
                    o->ti.ent = NULL;
                    o->ti.h.type = 0;
                }
            }
            percept_log("percept: %s: %s out of encounter %d's target table (slot %d, %d left)", why, agent_name(dead),
                        t->id, i, t->used);
            break;
        }
    }
}
void eagl_percept_npc_died(EaglAgent *dead) {
    enc_remove_all(dead, "NPCDied");
} /* the encounters' */
void eagl_percept_changed_team(EaglAgent *a) {
    enc_remove_all(a, "NPCChangedTeam");
} /* the encounters' */
/* start: the encounter's Team (+0x5dc), then its target table emptied (every slot's handle reset
 * and its references 0, then +0x504 / +0x500 = 0). The AIs' target objects are not touched here. */
void eagl_percept_enc_set_team(EaglEncTable *t, int team) {
    if (!t) return;
    t->team = team;
    for (int i = 0; i < t->hw; i++) {
        memset(&t->e[i].h, 0, sizeof(t->e[i].h));
        t->e[i].refs = 0;
    }
    t->hw = 0;
    t->used = 0;
    percept_log("percept: encounter %d: Team %d, its target table emptied", t->id, team);
}
/* the NPC AI's, the perception parts: the target object cleared, the team
 * (+0xb4c), and the sensor's team filter (+0xb14 +0x1c: its mask +0x18 = 0, then) */
void eagl_percept_set_team(EaglAgent *a, int team) {
    if (!a) return;
    eagl_percept_clear(a);
    a->team = team;
    EaglFilter *f = &a->sen.f;
    f->team_mask = 0;
    f->flags |= 4;
    f->team_mask |= 1u << (team & 31);
    f->team_inv = 1;
    f->team_w = 1.0f;
}
void eagl_percept_kin(EaglAgent *a, const float pos[3], float facing, int crouch) {
    float s = sinf(facing), c = cosf(facing);
    a->fwd[0] = -s;
    a->fwd[1] = c;
    a->fwd[2] = 0;
    a->right[0] = c;
    a->right[1] = s;
    a->right[2] = 0;
    a->up[0] = 0;
    a->up[1] = 0;
    a->up[2] = 1;
    for (int i = 0; i < 3; i++) a->disp[i] = a->have_pos ? pos[i] - a->pos[i] : 0.0f;
    a->speed = sqrtf(a->disp[0] * a->disp[0] + a->disp[1] * a->disp[1] + a->disp[2] * a->disp[2]);
    memcpy(a->pos, pos, 12);
    a->have_pos = 1;
    a->crouch = crouch;
}

/* ---------------------------------------------------------------- the filter */
static int fov_inside(const EaglFilter *f, const EaglAgent *v, const EaglAgent *c) {
    float pts[2][3];
    memcpy(pts[0], c->pos, 12);
    cand_eye(c, pts[1]);
    float h[2], vv[2];
    for (int k = 0; k < 2; k++) {
        float d[3] = { pts[k][0] - v->pos[0], pts[k][1] - v->pos[1], pts[k][2] - v->pos[2] };
        float x = v->right[0] * d[0] + v->right[1] * d[1] + v->right[2] * d[2];
        float y = v->fwd[0] * d[0] + v->fwd[1] * d[1] + v->fwd[2] * d[2];
        float z = v->up[0] * d[0] + v->up[1] * d[1] + v->up[2] * d[2];
        float l = sqrtf(x * x + y * y);
        h[k] = l != 0.0f ? y / l : y;
        l = sqrtf(z * z + y * y);
        vv[k] = l != 0.0f ? y / l : y;
    }
    if ((f->cos_h <= h[0] || f->cos_h <= h[1]) && (f->cos_v <= vv[0] || f->cos_v <= vv[1])) return f->fov_mode == 0;
    return f->fov_mode == 1;
}
static int los_clear(const EaglAgent *v, const EaglAgent *c) { /* viewer */
    /* the turret AI's viewer (kind 2): the ray starts at its position (the pivot joint), no eye height */
    float a[3] = { v->pos[0], v->pos[1], v->pos[2] + (v->kind == 2 ? 0.0f : v->crouch ? 0.8f : 1.5f) }, b[3];
    cand_eye(c, b);
    if (v->self_obj1 && W.los_blocked_skip) return !W.los_blocked_skip(W.ctx, a, b, v->self_obj1 - 1);
    return !(W.los_blocked && W.los_blocked(W.ctx, a, b));
}
/* 0: filtered out before the line of sight, 1: the line of sight failed, 2: passed without one, 3: passed it */
static int filter(const EaglFilter *f, const EaglAgent *v, const EaglAgent *c) {
    /* (the candidate in a vehicle, and the self test 0x20: not used by NPC vision) */
    if (f->flags & 4) {
        uint32_t bit = 1u << (c->team & 31);
        int in = (f->team_mask & bit) != 0;
        if (!(f->team_inv ? !in : in)) return 0;
    }
    if (f->flags & 8) {
        float x = hp_frac(c);
        int ok;
        switch (f->hp_mode) {
            case 0: ok = x < f->hp_thr; break;
            case 2: ok = f->hp_thr <= x && x != f->hp_thr; break;
            case 1: ok = !(f->hp_thr < x); break;
            case 3: ok = !(x < f->hp_thr); break;
            default: ok = 0;
        }
        if (!ok) return 0;
    }
    if (f->flags & 0x10) {
        float d[3] = { c->pos[0] - v->pos[0], c->pos[1] - v->pos[1], c->pos[2] - v->pos[2] };
        float d2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
        int in = f->depth2 >= d2;
        if (!(f->depth_mode == 0 ? in : !in)) return 0;
    }
    if ((f->flags & 1) && !fov_inside(f, v, c)) return 0;
    if (!(f->flags & 2)) return 2;
    int r = los_clear(v, c);
    if (f->los_inv) r = !r;
    return r ? 3 : 1;
}

/* ---------------------------------------------------------------- configuration */
void eagl_percept_vision(EaglAgent *a, float depth, int fov, int fov_vert) {
    EaglSensor *s = &a->sen;
    EaglFilter *f = &s->f;
    int team = a->enc ? a->enc->team : 0; /* state -> encounter +0x5dc */
    s->mode = 2;
    s->configured = 1;                    /* +0x80 = the state */
    f->flags = 0;
    if (team != 0) {
        f->flags |= 4;
        f->team_mask |= 1;
        f->team_inv = 1;
        f->team_w = 1.0f;
    }
    f->flags |= 4;
    f->team_mask |= 1u << (team & 31);
    f->team_inv = 1;
    f->team_w = 1.0f;
    f->flags |= 0x10;
    f->depth2 = depth * depth;
    f->depth_inv2 = 1.0f / (depth * depth);
    f->depth_mode = 0;
    f->depth_w = 1.2f;
    float ah = (float)fov * 0.017453292f * 0.5f, ratio = (float)fov / (float)fov_vert;
    f->flags |= 1;
    f->cos_h = cosf(ah);
    f->cos_v = cosf(ah / ratio);
    f->fov_inv = 1.0f / (1.0f - f->cos_h);
    f->fov_mode = 0;
    f->fov_w = 0.8f;
    f->flags |= 8;
    f->hp_thr = 0.0f;
    f->hp_mode = 2;
    f->hp_w = 1.0f;
    f->flags |= 2;
    f->los_inv = 0;
    f->los_w = 1.0f;
}

/* ---------------------------------------------------------------- what the AI agent_saw */
static void agent_saw(EaglAgent *a, int code, const EaglTHandle *h) {
    EaglEncTable *t = a->enc;
    if (!t) return;
    int i = tab_find(t, h);
    if (i < 0) {
        if (code == 1) {
            i = tab_add(t, h);
            vis_set(&a->ti, i, 1);
            percept_log("percept: %s sees %s", agent_name(a), agent_name(h->agent));
        }
    } else if (code == 1) {
        if (vis_set(&a->ti, i, 1)) {
            percept_log("percept: %s sees %s", agent_name(a), agent_name(h->agent));
            tab_add(t, h);
        }
    } else if (code == 2) {
        if (vis_set(&a->ti, i, 0)) {
            percept_log("percept: %s loses %s", agent_name(a), agent_name(h->agent));
            tab_release(t, h);
            if (a->kind == 3) a->lost = 1;
        }
    }
}
void eagl_percept_vision_vehicle(EaglAgent *a, float depth, float fov_deg, int team) {
    EaglSensor *s = &a->sen;
    EaglFilter *f = &s->f;
    s->mode = 2;
    s->configured = 1;
    f->flags = 0;
    float ah = (float)((double)(fov_deg * 0.01745329238474369f) * 0.5);
    f->flags |= 1;
    f->cos_h = cosf(ah);
    f->cos_v = cosf(ah / 1.0f);
    f->fov_inv = 1.0f / (1.0f - f->cos_h);
    f->fov_mode = 0;
    f->fov_w = 0.8f;
    f->flags |= 2;
    f->los_inv = 0;
    f->los_w = 1.0f;
    f->flags |= 0x10;
    f->depth2 = depth * depth;
    f->depth_inv2 = 1.0f / (depth * depth);
    f->depth_mode = 0;
    f->depth_w = 1.2f;
    f->flags |= 4;
    f->team_mask |= 1u << (team & 31);
    f->team_inv = 1;
    f->team_w = 1.0f;
}
void eagl_percept_resee(EaglAgent *a) {
    EaglEncTable *t = a->enc;
    if (!t || !a->ti.h.agent) return;
    int i = tab_find(t, &a->ti.h);
    if (i >= 0 && vis_set(&a->ti, i, 1)) tab_add(t, &a->ti.h);
}
int eagl_percept_aim_pos(const EaglAgent *a, float out[3]) {
    if (!eagl_percept_has_target(a)) return 0;
    memcpy(out, a->ti.eye, 12);
    return 1;
}

/* ---------------------------------------------------------------- the sweep (mode 2) */
static void sweep_reset(EaglSensor *s) {
    s->count = g_nagents;                /* + the script targets */
    s->cursor = NULL;
}
static void advance(EaglSensor *s) {
    if (!s->cursor) {
        s->cursor = g_head;
        return;
    } /* (then the script targets: none) */
    s->cursor = s->cursor->next; /* NULL: the list's end */
}
void eagl_percept_sense(EaglAgent *a, float clock, float vb) {
    (void)clock;
    EaglSensor *s = &a->sen;
    if (!s->configured || s->mode != 2) return; /* (+0x7c unset: nothing is reported) */
    /* the held target is re-tested every 1.0 of budget; mode 2 holds none (+0x10 = 0). (GERA, 60 fps: the
     * 0.1 a call is one update's; a step shorter than 2 v-blanks adds that fraction of it, step60.h) */
    if (!step_is_short(vb))
        s->budget += 0.1f;
    else
        s->budget += 0.1f * step_fraction(vb);
    if (s->budget <= 1.0f) return;
    do {
        advance(s);
        s->count--;
        if (s->cursor) {
            EaglAgent *c = s->cursor;
            EaglTHandle h = { 0, c, NULL };
            int r = filter(&s->f, a, c);
            agent_saw(a, r >= 2 ? 1 : 2, &h);
            s->budget -= (r == 1 || r == 3) ? 1.0f : 0.02f; /* a ray costs 1.0, the rest 0.02 */
        }
        if (s->count < 1) sweep_reset(s); /* (mode 2: +0x10 = 0) */
    } while (s->budget > 1.0f);
}

/* ---------------------------------------------------------------- the aim model */
static float g_clock;       /* the AI clock last seen */
static float rand01(void) { /* (& 0x7fffffff) x 2^-31 */
    uint32_t r = W.rand ? W.rand(W.ctx) : 0;
    return (float)(r & 0x7fffffffu) * 4.656612873077393e-10f;
}
float eagl_percept_rand_signed(float lo, float hi) {
    if (lo == hi) return lo;
    float f = rand01();
    uint32_t r = W.rand ? W.rand(W.ctx) : 0;
    return (float)((int)(r & 2) - 1) * ((hi - lo) * f + lo);
}
static float eye_h(const EaglAgent *t) {
    return t->crouch ? 0.8f : 1.5f;
}
static void aim_roll(EaglAgent *a) { /* +0xc0 */
    float in = a->aimt.inacc;
    for (int k = 0; k < 3; k++) a->ti.rnd[k] = eagl_percept_rand_signed(in * 0.25f, in * 0.5f);
    for (int k = 0; k < 3; k++) a->ti.rnd[k] *= 0.05f;
}
static float dist3(const float p[3], const float q[3]) {
    float d[3] = { p[0] - q[0], p[1] - q[1], p[2] - q[2] };
    return sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
}
static void aim_point(EaglAgent *a, float dist) { /* the end of */
    EaglTargetInfo *ti = &a->ti;
    memcpy(ti->aim, ti->aim_pos, 12);
    if (ti->h.agent) ti->aim[2] += eye_h(ti->h.agent);
    for (int k = 0; k < 3; k++) ti->aim[k] += ti->off[k] * dist;
    ti->aim_t = g_clock;
}
/* a new target. The springs' parameters (2pi / T and ln 10 / (inaccuracy x T x 3)) are set but
 * their update is a copy. +0xd0 takes the target's displacement, +0x90 a fresh random offset (3 x(inacc,
 * 2 inacc) x 0.05, drawn before +0xc0's), +0x50 the target's position. */
static void aim_reset(EaglAgent *a) {
    EaglTargetInfo *ti = &a->ti;
    EaglAgent *t = ti->h.agent;
    if (t)
        memcpy(ti->rel, t->disp, 12);
    else
        memset(ti->rel, 0, 12);
    float in = a->aimt.inacc, o[3];
    for (int k = 0; k < 3; k++) o[k] = eagl_percept_rand_signed(in, in * 2.0f);
    for (int k = 0; k < 3; k++) o[k] *= 0.05f;
    aim_roll(a);
    memcpy(ti->off, o, 12);
    if (t) memcpy(ti->aim_pos, t->pos, 12);
    aim_point(a, dist3(a->pos, ti->aim_pos));
}
/* an agent target, each AI step */
static void aim_update(EaglAgent *a) {
    EaglTargetInfo *ti = &a->ti;
    EaglAgent *t = ti->h.agent;
    int vis = vis_get(ti, ti->idx);
    float P[3];
    if (!vis) {
        if (ti->ent) {
            memcpy(ti->last, ti->ent->pos, 12);
            memcpy(ti->eye, ti->ent->eye, 12);
        }
        memcpy(P, ti->last, 12);
    } else {
        memcpy(P, t->pos, 12);
        memcpy(ti->last, P, 12);
        memcpy(ti->eye, P, 12);
        ti->eye[2] += eye_h(t);
    }
    for (int k = 0; k < 3; k++) ti->rel[k] = t->disp[k] - a->disp[k]; /* +0xd0 */
    memcpy(ti->aim_pos, P, 12);                                       /* +0x50 */
    float dist = dist3(a->pos, ti->aim_pos);
    if (vis) {                                                             /* the lead, across the line of fire */
        float k = (ti->lead_inacc ? a->aimt.inacc : a->aimt.blind) * 0.1f;
        float v[3] = { ti->rel[0] * k, ti->rel[1] * k, ti->rel[2] * k };
        float d[3] = { P[0] - a->pos[0], P[1] - a->pos[1], P[2] - a->pos[2] };
        float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (l != 0.0f) {
            l = 1.0f / l;
            d[0] *= l;
            d[1] *= l;
            d[2] *= l;
        }
        float dv = d[0] * v[0] + d[1] * v[1] + d[2] * v[2];
        for (int i = 0; i < 3; i++) ti->off[i] = ti->rnd[i] + (v[i] - d[i] * dv); /* +0x90 */
    }
    if (ti->fired) {
        aim_roll(a);
        ti->fired = 0;
    }
    aim_point(a, dist);
}
void eagl_percept_aim_tuning(EaglAgent *a, float lo, float hi, float blind) {
    a->aimt.lo = lo;
    a->aimt.hi = hi;
    a->aimt.inacc = hi;
    a->aimt.blind = blind;
}
int eagl_percept_aim(const EaglAgent *a, float out[3]) {
    if (!a->ti.h.agent && !a->ti.h.target) return 0;
    memcpy(out, a->ti.aim, 12);
    return 1;
}
void eagl_percept_aim_fired(EaglAgent *a) {
    a->ti.fired = 1;
}
int eagl_percept_aim_chance(EaglAgent *a) {
    float x = a->ti.chance == 0 ? 10.0f : a->ti.chance == 1 ? 25.0f : a->ti.chance == 2 ? 50.0f : 0.0f;
    return x < eagl_percept_rand_signed(0.0f, 100.0f); /* (a signed draw: about (100 - x) / 200) */
}
void eagl_percept_face_update(EaglAgent *a) {
    if (!a->ti.h.agent && !a->ti.h.target) return;
    memcpy(a->face, a->ti.aim_pos, 12);
    a->have_face = 1;
}
int eagl_percept_face(const EaglAgent *a, float out[3]) {
    if (!a->have_face) return 0;
    memcpy(out, a->face, 12);
    return 1;
}

/* ---------------------------------------------------------------- the target object */
static void set_target(EaglAgent *a, EaglAgent *t, int idx, EaglTEntry *e) {
    EaglTargetInfo *ti = &a->ti;
    EaglAgent *old = ti->h.agent;
    ti->h.agent = t;
    if (!t) {
        ti->ent = NULL;
        ti->h.agent = NULL;
        ti->h.target = NULL;
        ti->h.type = 0;
        ti->known = 0;
    } else {
        ti->idx = idx;
        ti->ent = e;
        if (!vis_get(ti, idx)) {
            if (e) {
                memcpy(ti->last, e->pos, 12);
                ti->known = 1;
            }
        } else {
            memcpy(ti->last, t->pos, 12);
            ti->known = 1;
        }
        if (t == old) return;
        ti->h.target = NULL;
        ti->h.agent = t;
        ti->h.type = 0;
        aim_reset(a);
        t->attackers++;
        percept_log("percept: %s targets %s", agent_name(a), agent_name(t));
    }
    if (old) old->attackers--;
}
int eagl_percept_select(EaglAgent *a) {
    EaglEncTable *t = a->enc;
    EaglTargetInfo *ti = &a->ti;
    float best = -1.0f;
    int sel = -1;
    for (int i = 0; t && i < t->hw; i++) {
        EaglTEntry *e = &t->e[i];
        if (!e->h.agent && !e->h.target) continue; /* the n-th entry */
        if (!e->h.agent) continue;                 /* (script targets: none) */
        const float *p = e->h.agent->pos;          /* agent +0x10: where it is */
        float d[3] = { p[0] - a->pos[0], p[1] - a->pos[1], p[2] - a->pos[2] };
        float d2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
        if (d2 > 400.0f) d2 = 400.0f;
        float sc = (400.0f - d2) * 0.0025f * 100.0f;
        /* a player: +PlayerTargetBias, or +50 when its +0xd70 cone test (at most 1) exceeds 80 */
        if (e->h.agent->kind == 1) sc += W.player_target_bias;
        if (e->h.type == ti->h.type && ((e->h.type != 0 && e->h.target == ti->h.target) || e->h.agent == ti->h.agent))
            sc += 10.0f;
        if (sc > best) {
            best = sc;
            sel = i;
        }
    }
    if (sel >= 0) {
        set_target(a, t->e[sel].h.agent, sel, &t->e[sel]);
        return 1;
    }
    EaglAgent *old = ti->h.agent;
    ti->h.agent = NULL;
    ti->ent = NULL;
    ti->h.target = NULL;
    ti->h.type = 0;
    ti->known = 0;
    if (old) old->attackers--;
    return 0;
}
void eagl_percept_force_target(EaglAgent *a, int slot) {
    EaglEncTable *t = a->enc;
    if (!t || slot < 0 || slot >= EAGL_TTAB_MAX) return;
    EaglTEntry *e = &t->e[slot];
    set_target(a, e->h.agent, slot, e);
}
void eagl_percept_clear(EaglAgent *a) {
    EaglTargetInfo *ti = &a->ti;
    EaglAgent *old = ti->h.agent;
    ti->h.agent = NULL;
    ti->ent = NULL;
    ti->h.target = NULL;
    ti->h.type = 0;
    ti->known = 0;
    if (old) old->attackers--;
    ti->vis &= ~0xffffu; /* a 16-bit clear: the refs are not released */
}
void eagl_percept_think(EaglAgent *a, float dt, float clock) {
    EaglTargetInfo *ti = &a->ti;
    g_clock = clock;
    int has = ti->h.agent || ti->h.target;
    if (has) {
        if (vis_get(ti, ti->idx)) {
            ti->seen_t += dt;
            if (ti->seen_t >= a->time_best_aim) ti->seen_t = a->time_best_aim;
        } else
            ti->seen_t = 0;
        /* the inaccuracy falls from InaccuracyHighest to InaccuracyLowest over TimeUntilBestAim of sight */
        EaglAimTuning *u = &a->aimt;
        if (a->time_best_aim <= 0.0f)
            u->inacc = u->lo;
        else
            u->inacc = u->hi - (u->hi - u->lo) / a->time_best_aim * ti->seen_t;
        u->inacc = ti->mul * u->inacc;
    } else
        ti->seen_t = 0;
    if (!has) {
        if (clock < ti->known_t + 3.0f) ti->known = 0;
    } else if (ti->known)
        ti->known_t = clock;
    if (ti->h.agent) aim_update(a);
    /* (a script target:; none in the campaign) */
}

/* ---------------------------------------------------------------- queries */
int eagl_percept_has_target(const EaglAgent *a) {
    return a && (a->ti.h.agent || a->ti.h.target);
}
int eagl_percept_last_known(const EaglAgent *a, float out[3]) {
    if (!a->ti.known) return 0;
    memcpy(out, a->ti.last, 12);
    return 1;
}
int eagl_percept_led(const EaglAgent *a, float lead, float out[3]) {
    if (!a->ti.known || !a->ti.h.agent) return 0;
    for (int i = 0; i < 3; i++) out[i] = a->ti.last[i] + a->ti.h.agent->fwd[i] * lead;
    return 1;
}
/* from the AI's position (+4 -> +0x10) to its target, an AI agent (handle type 0: the agent's
 * a script target, type 1 with +0x18 set, would use the aim point +0x80: none in the campaign).
 * calls ((dx^2 + dy^2) + dz^2), calls (dx^2 + dy^2): x87, left unrounded */
double eagl_percept_d2(const EaglAgent *a) {
    const EaglAgent *t = a->ti.h.agent;
    if (!t) return 1e30;
    double x = (double)a->pos[0] - t->pos[0], y = (double)a->pos[1] - t->pos[1], z = (double)a->pos[2] - t->pos[2];
    return (x * x + y * y) + z * z;
}
double eagl_percept_d2_xy(const EaglAgent *a) {
    const EaglAgent *t = a->ti.h.agent;
    if (!t) return 1e30;
    double x = (double)a->pos[0] - t->pos[0], y = (double)a->pos[1] - t->pos[1];
    return x * x + y * y;
}
float eagl_percept_dist2(const EaglAgent *a) {
    return (float)eagl_percept_d2(a);
} /* rounded to float */
int eagl_percept_sees(const EaglAgent *a) {
    return vis_get(&a->ti, a->ti.idx);
}
void eagl_percept_describe(const EaglAgent *a, void (*log)(const char *line)) {
    char b[256];
    snprintf(b, sizeof(b),
             "percept %s: mode %d team %d target %s%s known %d (%.2f %.2f %.2f) seen %.2f s, vis %#x, "
             "sweep %d left, budget %.2f, attackers %d",
             agent_name(a), a->mode, a->team, agent_name(a->ti.h.agent), eagl_percept_sees(a) ? " (visible)" : "",
             a->ti.known, a->ti.last[0], a->ti.last[1], a->ti.last[2], a->ti.seen_t, (unsigned)a->ti.vis, a->sen.count,
             a->sen.budget, a->attackers);
    log(b);
    if (a->ti.h.agent) {
        snprintf(b, sizeof(b),
                 "  aim (%.2f %.2f %.2f) at (%.2f %.2f %.2f), offset (%.4f %.4f %.4f) per m, inaccuracy %.4f "
                 "(%.4f..%.4f)",
                 a->ti.aim[0], a->ti.aim[1], a->ti.aim[2], a->ti.aim_pos[0], a->ti.aim_pos[1], a->ti.aim_pos[2],
                 a->ti.off[0], a->ti.off[1], a->ti.off[2], a->aimt.inacc, a->aimt.lo, a->aimt.hi);
        log(b);
    }
    if (a->enc) {
        snprintf(b, sizeof(b), "  encounter %d (team %d): %d known", a->enc->id, a->enc->team, a->enc->used);
        log(b);
        for (int i = 0; i < a->enc->hw; i++) {
            const EaglTEntry *e = &a->enc->e[i];
            snprintf(b, sizeof(b), "    slot %d: %s refs %d at (%.2f %.2f %.2f)", i, agent_name(e->h.agent), e->refs,
                     e->pos[0], e->pos[1], e->pos[2]);
            log(b);
        }
    }
}

/* ---------------------------------------------------------------- the list, slots, the pressure volume */
EaglAgent *eagl_percept_agents(void) {
    return g_head;
}
int eagl_percept_enc_slot(const EaglEncTable *t, const EaglAgent *a) {
    if (!t || !a) return -1;
    EaglTHandle h = { 0, (EaglAgent *)a, NULL };
    return tab_find(t, &h);
}
int eagl_percept_sees_slot(const EaglAgent *a, int slot) {
    return a && vis_get(&a->ti, slot);
}
int eagl_percept_enc_used(const EaglEncTable *t, int slot) {
    return t && slot >= 0 && slot < EAGL_TTAB_MAX && (t->e[slot].h.agent || t->e[slot].h.target);
}
int eagl_percept_enc_nth(const EaglEncTable *t, int n) {
    for (int i = 0; t && i < t->hw; i++)
        if (eagl_percept_enc_used(t, i) && --n < 0) return i;
    return -1;
}
void eagl_percept_pvol_init(EaglAgent *a, float hfov, float vfov, float dmin, float dmax, float corridor, float falloff,
                            float circle, float aggr_r, float aggr_mod) {
    const float D = 0.017453292f;
    EaglPVol *v = &a->pv;
    memset(v, 0, sizeof(*v));
    v->cos_h = cosf(hfov * D * 0.5f);
    v->cos_v = cosf(vfov * D * 0.5f);
    v->dmin = dmin;
    v->dmax = dmax;
    v->corridor = corridor;
    v->scale = 1.0f;
    v->falloff = falloff * D;
    v->circle = circle;
    v->aggr_r2 = aggr_r * aggr_r;
    v->aggr_mod = aggr_mod;
    /* identity */
    v->m[0][0] = 1;
    v->m[1][1] = 1;
    v->m[2][2] = 1;
    v->on = 1;
}
void eagl_percept_pvol_place(EaglAgent *a, const float p[3], const float d[3]) {
    EaglPVol *v = &a->pv;
    float r[3] = { d[1], -d[0], 0.0f }; /* d x (0, 0, 1) */
    float u[3] = { d[2] * r[1] - d[1] * r[2], d[0] * r[2] - d[2] * r[0], d[1] * r[0] - d[0] * r[1] }; /* d x r */
    memcpy(v->m[0], r, 12);
    memcpy(v->m[1], d, 12);
    memcpy(v->m[2], u, 12);
    memcpy(v->m[3], p, 12);
}
/* re-check against the asm: each axis is (m2 dz + m1 dy) + m0 dx in SSE; the circle's length (z z in x87,
 * plus the SSE squares x x, y y), the horizontal length, acos's result in the falloff test and length are x87
 * values, never rounded where they are compared; the blend constant is 0x3f28f5c2, one ulp below 0.66f) */
float eagl_percept_pvol(EaglAgent *a, const float p[3]) {
    EaglPVol *v = &a->pv;
    v->last = 0.0f;
    float d[3] = { p[0] - v->m[3][0], p[1] - v->m[3][1], p[2] - v->m[3][2] };
    float x = (v->m[0][2] * d[2] + v->m[0][1] * d[1]) + v->m[0][0] * d[0];
    float y = (v->m[1][2] * d[2] + v->m[1][1] * d[1]) + v->m[1][0] * d[0];
    float z = (v->m[2][2] * d[2] + v->m[2][1] * d[1]) + v->m[2][0] * d[0];
    float xx = x * x, yy = y * y; /* (single) */
    if ((double)v->circle > sqrt(((double)z * (double)z + (double)xx) + (double)yy)) {
        v->last = 1.0f;
        return 1.0f;
    }
    if (0.0f > y) return 0.0f;
    double hd = sqrt((double)xx + (double)yy);
    float h = (float)hd, c = y; /* rounded to float */
    if (h != 0.0f) c = 1.0f / h * y;
    if (v->cos_h > c) return 0.0f;
    double ad = acos((double)c); /* (x87) */
    float an = (float)ad, g = 1.0f;
    if (!((double)v->falloff >= ad)) {
        float k = (an - v->falloff) * 4.7746f + 1.0f;
        g = 1.0f / (k * k);
    }
    float vy = y, vz = z; /* on {y, z} */
    double ld = sqrt((double)vy * (double)vy + (double)vz * (double)vz);
    float l = (float)ld;
    if (ld != 0.0) {
        float inv = 1.0f / l;
        vy = vy * inv;
    }
    if (v->cos_v > vy) return 0.0f;
    float k = (vy - v->cos_v) / (1.0f - v->cos_v) * g, f = 1.0f;
    if (!(v->dmin > y)) {
        float q = (y - v->dmin) / v->dmax;
        if (q > 1.0f) q = 1.0f;
        f = 1.0f - q;
    }
    float r = f * k;
    {
        union {
            uint32_t u;
            float f;
        } c66 = { 0x3f28f5c2u };
        v->last = r * c66.f + 0.34f;
    }
    return r;
}

/* ---------------------------------------------------------------- the melee target query (mode 1) */
EaglAgent *eagl_percept_melee_query(EaglAgent *self, float range, float fov_deg) {
    EaglFilter f;
    memset(&f, 0, sizeof(f));
    f.flags = 0x10 | 1 | 2; /* + 0x20 (self): the loop skips it */
    f.depth2 = range * range;
    f.depth_inv2 = 1.0f / (range * range);
    f.depth_mode = 0;
    f.depth_w = 1.0f;
    float ah = fov_deg * 0.017453292f * 0.5f;
    f.cos_h = cosf(ah);
    f.cos_v = cosf(ah);
    f.fov_inv = 1.0f / (1.0f - f.cos_h);
    f.fov_mode = 0;
    f.fov_w = 1.0f;
    f.los_inv = 0;
    f.los_w = 1.0f;
    EaglAgent *best = NULL;
    float bs = 0.0f;
    for (EaglAgent *c = g_head; c; c = c->next) {
        if (c == self || !c->have_pos) continue;  /* 0x20: self excluded (weight 0) */
        int r = filter(&f, self, c);
        if (r != 2 && r != 3) continue;
        /* the score: the self term (1), depth, field of view, line of sight (1), averaged
         */
        float d[3] = { c->pos[0] - self->pos[0], c->pos[1] - self->pos[1], c->pos[2] - self->pos[2] };
        float d2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
        float x = f.depth_inv2 * d2;
        if (x > 1.0f) x = 1.0f;
        float sdep = (1.0f - x) * f.depth_w;
        float l = sqrtf(d2), dot = 0.0f;
        if (l != 0.0f) dot = (self->fwd[0] * d[0] + self->fwd[1] * d[1] + self->fwd[2] * d[2]) / l;
        if (dot < 0.0f) dot = 0.0f;
        float sfov = dot < f.cos_h ? 0.0f : (dot - f.cos_h) * f.fov_inv * f.fov_w;
        float sc = (1.0f + sdep + sfov + f.los_w) / 4.0f;
        if (bs < sc) {
            bs = sc;
            best = c;
        }
    }
    if (!best) return NULL;
    if (self->pos[2] - best->pos[2] > 0.3f) return NULL;
    return best;
}

/* ---------------------------------------------------------------- the mode-1 sensor: the turret AI's
 * The sweep scores every candidate that passes the filter and, at the sweep's end, holds the best if it beats
 * the held one's score plus the hysteresis (+0x78, 0); the held target is re-tested every 10 x the amount of budget
 * (lost when it fails). */
static float s1_fov_score(const EaglFilter *f, const EaglAgent *v, const EaglAgent *c) {
    float d[3] = { c->pos[0] - v->pos[0], c->pos[1] - v->pos[1], c->pos[2] - v->pos[2] };
    float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (l != 0.0f) {
        float i = 1.0f / l;
        d[0] *= i;
        d[1] *= i;
        d[2] *= i;
    }
    float dot = v->fwd[0] * d[0] + v->fwd[1] * d[1] + v->fwd[2] * d[2];
    if (dot < 0.0f) dot = 0.0f;
    if (dot < f->cos_h) return 0.0f;
    float x = (dot - f->cos_h) * f->fov_inv;
    if (f->fov_mode == 1) x = 1.0f - x;
    return x * f->fov_w;
}
static float s1_score(const EaglFilter *f, const EaglAgent *v, const EaglAgent *c) {
    float s = 0.0f;
    int n = 0;
    /* an inverted mask scores its passers 0 */
    if (f->flags & 4) {
        uint32_t bit = 1u << (c->team & 31);
        int in = (f->team_mask & bit) != 0;
        float x = (f->team_inv ? !in : in) ? 1.0f : 0.0f;
        if (f->team_inv == 1) x = 1.0f - x;
        s = x * f->team_w + s;
        n++;
    }
    if (f->flags & 8) {
        float x = f->hp_mode == 0 ? 1.0f - f->hp_thr : hp_frac(c);
        s = f->hp_w * x + s;
        n++;
    }
    if (f->flags & 0x10) {
        float d[3] = { c->pos[0] - v->pos[0], c->pos[1] - v->pos[1], c->pos[2] - v->pos[2] };
        float x = f->depth_inv2 * (d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (x > 1.0f) x = 1.0f;
        s = (f->depth_mode == 0 ? 1.0f - x : x) * f->depth_w + s;
        n++;
    }
    if (f->flags & 1) {
        s = s1_fov_score(f, v, c) + s;
        n++;
    }
    if (f->flags & 2) { /* the sight ray again */
        int clear = los_clear(v, c);
        float x = f->los_inv == 0 ? (clear ? 1.0f : 0.0f) : (clear ? 0.0f : 1.0f);
        s = f->los_w * x + s;
        n++;
    }
    return n ? s / (float)n : 0.0f;
}
/* the turret AI's sensor. fov: FieldOfView (degrees: x pi/180, clamped to [0, 2 pi]),
 * the sight ray, VisionDepth, the team mask (teams 0 and team excluded
 * (1, 1, 1) when team != 0 outside multiplayer, then (1 << team, 1, 1)); stagger: the global */
void eagl_percept_turret_sensor(EaglSensor1 *s, float fov_deg, float depth, int team, float *stagger) {
    memset(s, 0, sizeof(*s));
    EaglFilter *f = &s->f;
    float fv = (float)((double)fov_deg * (double)0.017453292f); /* x87, rounded to float */
    if (6.2831855f < fv)
        fv = 6.2831855f;
    else if (fv < 0.0f)
        fv = 6.2831855f * 0.0f;
    f->flags |= 1;
    f->cos_h = (float)cosl((long double)fv * 0.5L);
    f->cos_v = (float)cosl((long double)fv * 0.5L / 1.0L);
    f->fov_inv = (float)(1.0 / (1.0 - (double)cosl((long double)fv * 0.5L)));
    f->fov_mode = 0;
    f->fov_w = 1.0f;
    f->flags |= 2;
    f->los_inv = 0;
    f->los_w = 1.0f;
    f->flags |= 0x10;
    f->depth2 = depth * depth;
    f->depth_inv2 = 1.0f / (depth * depth);
    f->depth_mode = 0;
    f->depth_w = 1.0f;
    if (team != 0) {
        f->flags |= 4;
        f->team_mask |= 1;
        f->team_inv = 1;
        f->team_w = 1.0f;
    }
    f->flags |= 4;
    f->team_mask |= 1u << (team & 31);
    f->team_inv = 1;
    f->team_w = 1.0f;
    s->reval = *stagger; /* +0xd8 */
    *stagger = *stagger + 0.1f;
    if (1.0f < *stagger) *stagger = 0.0f;
    if (g_ns1 < 64) g_s1[g_ns1++] = s;
}
int eagl_percept_s1_sense(EaglSensor1 *s, EaglAgent *v, float amount, float vb) { /* (mode 1) */
    /* (GERA, 60 fps) `amount` is one update's: a step shorter than 2 v-blanks adds that fraction of it to the budgets;
     * the held target's re-test stays at 10 updates' worth (step60.h) */
    const float per = amount;
    if (step_is_short(vb)) amount = amount * step_fraction(vb);
    if (s->held) {
        s->reval += amount;
        if (per * 10.0f <= s->reval) {
            s->reval = 0.0f;
            if (filter(&s->f, v, s->held) < 2) {
                s->held = NULL;
                return 2;
            }
            s->held_score = s1_score(&s->f, v, s->held);
            return 0;
        }
    } else
        s->held_score = 0.0f;
    s->budget += amount;
    if (s->budget <= 1.0f) return 0;
    int ev = 0;
    do {
        if (!g_head) break;                               /* (GERA: an empty list would loop forever) */
        s->cursor = s->cursor ? s->cursor->next : g_head;
        s->count--;
        if (s->cursor) {
            s->budget -= 1.0f;
            int r = filter(&s->f, v, s->cursor);
            if (r == 2 || r == 3) {
                float sc = s1_score(&s->f, v, s->cursor);
                if (s->best_score < sc) {
                    s->best_score = sc;
                    s->best = s->cursor;
                }
            }
        }
        if (s->count < 1) {                                /* the sweep's end */
            if (s->hyst + s->held_score < s->best_score) { /* event 0 */
                s->held = s->best;
                ev = 1;
                percept_log("percept: %s holds %s (score %.3f)", agent_name(v), agent_name(s->held), s->best_score);
            }
            s->count = g_nagents;
            s->cursor = NULL;
            s->best = NULL;
            s->best_score = 0.0f;
        }
    } while (s->budget > 1.0f);
    return ev;
}
void eagl_percept_s1_drop(EaglSensor1 *s, EaglAgent *a) {
    int hit = 0;
    if (s->held == a) {
        s->held = NULL;
        s->dropped = 1;
        hit = 1;
    }
    if (s->cursor == a || s->best == a) hit = 1;
    if (hit) {
        s->count = g_nagents;
        s->cursor = NULL;
        s->best = NULL;
        s->best_score = 0.0f;
    }
}
void eagl_percept_s1_unregister(EaglSensor1 *s) {
    for (int k = 0; k < g_ns1; k++)
        if (g_s1[k] == s) {
            g_s1[k] = g_s1[--g_ns1];
            break;
        }
}

/* the level's teardown: the perception's world: the encounters, the agents' list, the sensors, the
 * host; every static of the level's as at the process start (eagl_reset.h) */
#define EAGL_PERCEPT_LEVEL_FREE_INIT(X) X(g_clock) X(W) X(g_nenc) X(g_head) X(g_enc) X(g_nagents) X(g_ns1) X(g_s1)
#define EAGL_PERCEPT_LEVEL_FREE_ZERO(X)
LEVEL_STATE(EAGL_PERCEPT_LEVEL_FREE_INIT, EAGL_PERCEPT_LEVEL_FREE_ZERO)
void eagl_percept_level_free(void) {
    eagl_percept_reset();
    level_state_reset();
}
