/* The NPC state machine and the AI's behaviour framework: see eagl_npcsm.h. Original GERA code. */
#include "ai/eagl_npcsm.h"
#include "core/eagl_reset.h"
#include "core/step60.h"
#include "ai/eagl_hear.h"
#include "game/eagl_stats.h"
#include "core/vecmath.h"
volatile const char *eagl_wd_ai;
volatile unsigned eagl_wd_ai_n;
#ifdef GERA_WD
#define WDA(s) (eagl_wd_ai = (s), eagl_wd_ai_n++)
#else
#define WDA(s) ((void)0)
#endif
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>

static void npcsm_log(EaglNpcSM *sm, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void npcsm_log(EaglNpcSM *sm, const char *fmt, ...) {
    if (!sm->h.log) return;
    char b[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    sm->h.log(sm->h.u, b);
}
static const char *SN[] = { "none",        "CIdleState",         "CAlertState",        "CAttackState",
                            "CGagState",   "CTakeMeleeHitState", "CMeleeStunnedState", "CMeleeFatalState",
                            "CFatalState", "CMeatshieldedState", "CKnockBackState",    "CMagneticFieldState",
                            "CThrownState" };
static const char *msg_name(int id) {
    static char b[16];
    switch (id) {
        case NPCSM_CREATE: return "0x4e";
        case NPCSM_HEARD_65: return "0x65";
        case NPCSM_HEARD_66: return "0x66";
        case NPCSM_TARGET_NEWS: return "0x80";
        case NPCSM_REEVALUATE: return "0x167";
        case NPCSM_BEHAVIOR_DONE: return "0x245";
        case NPCSM_MOVE_DONE: return "0xef";
        case NPCSM_BEH_TIMER: return "0x8a";
        case NPCSM_CHOOSE: return "ChooseBehavior";
        case NPCSM_SURPRISE_DONE: return "SurpriseAnimationDone";
        case NPCSM_SPOOFED: return "HaveSpoofedTarget";
        case NPCSM_ALERT_REST: return "AlertRestOfSquad";
        case NPCSM_FAILED_TOO_MANY: return "FailedTooManyBehaviors";
        case NPCSM_BUMPED: return "BumpedByPlayer";
        case NPCSM_FAILED_PROGRESS: return "FailedToMakeProgressDuringMove";
        case NPCSM_STRIKE_DONE: return "MeleeStrikeDone";
        case NPCSM_MADE_CONTACT: return "NPCMadeMeleeContact";
        case NPCSM_STUN_TIMER: return "StunnedState";
        case NPCSM_WEAPON_FIRE: return "0xce";
        case NPCSM_FIRE_DONE: return "0x241";
        case NPCSM_MS_GRAB_DONE: return "MeatShieldGrabDone";
        case NPCSM_MS_KILL_DONE: return "KillMeatShieldDone";
        case NPCSM_MS_GRAB_MSG: return "GrabMeatShield";
        case NPCSM_FORCE_BEHAVIOR: return "ForceBehavior";
        case NPCSM_FORCE_TARGET: return "NPCForceTarget";
        case NPCSM_EYE_SHOCK: return "0x57";
        case NPCSM_EYE_HACK: return "0xdc";
        case NPCSM_EYE_HACK_END: return "0x8c";
        case NPCSM_SHIELD_DOWN: return "OnSendDeactivateEyeShield";
        case NPCSM_PLAYER_WEAPON: return "PlayerWeaponUpdateEvent";
        case NPCSM_FIELD_BUMP: return "0x58";
        case NPCSM_FIELD_GRAB: return "0x59";
        case NPCSM_FIELD_THROW: return "0x3e";
        case NPCSM_FIELD_RELEASE: return "0x5e";
        case NPCSM_FIELD_READY: return "EyePowerTargetReady";
        case NPCSM_MINIBOSS_DIED: return "MiniBossDied";
        case NPCSM_KNOCK_DONE: return "KnockbackAnimDone";
        case NPCSM_GRENADE_HAND: return "0xfe";
        case NPCSM_DIVE_DONE: return "0xc2";
        case NPCSM_ORDER_TO_FIRE: return "OrderToFire";
        case NPCSM_FAILED_START_GFAA: return "FailedToStartGroupFireAndAdvance";
        case NPCSM_DUCK_TIMER_DONE: return "DuckTimerDone";
        default: snprintf(b, sizeof(b), "%#x", id); return b;
    }
}
const char *eagl_npcsm_state_name(const EaglNpcSM *sm) {
    return SN[sm->state];
}
_Static_assert(sizeof(SN) / sizeof(SN[0]) == NPCSM_THROWN + 1, "a name for every state");

/* ---------------------------------------------------------------- behaviour base */
static void beh_init(EaglBeh *b, const EaglBehClass *c, EaglNpcSM *sm) {
    memset(b, 0, sizeof(*b));
    b->c = c;
    b->sm = sm;
    b->enabled = 1;
    b->cool = -1.0f;
    /* the cooldown <Name>_CoolDown x 60 by the class id. The ids of the idle and alert classes
     * (0, 1, 2, 4) name no field, so their cooldown is 0. */
    b->cool_dur = 0.0f;
}
static int beh_available(const EaglBeh *b) {
    return b->enabled && b->cool <= 0.0f;
}
static int beh_tick(EaglBeh *b, int dt, int force) {
    float c = b->cool;
    b->elapsed += dt;
    b->cool = c - (float)dt;
    if (c - (float)dt <= 0.0f) b->cool = -1.0f;
    if (b->enabled && b->cool <= 0.0f) {
        if (!force && b->elapsed <= b->c->period(b)) return 0;
        b->elapsed = 0;
        WDA(b->c->name);
        return b->c->check(b);
    }
    return 0;
}
static void beh_finish(EaglBeh *b);

/* ---------------------------------------------------------------- behaviour sets */
static uint32_t random_u32(EaglNpcSM *sm) {
    return sm->h.rnd ? sm->h.rnd(sm->h.u) : 0;
}
static float frand(EaglNpcSM *sm, float lo, float hi) {
    return (hi - lo) * (float)(int32_t)(random_u32(sm) & 0x7fffffffu) * 4.656612873e-10f + lo;
}
static int irand(EaglNpcSM *sm, int lo, int hi) {
    int64_t r = random_u32(sm) & 0x7fffffff;
    return (int)(lo + ((r * ((int64_t)hi - lo + 1)) >> 31));
}
static void set_add(EaglBehSet *s, EaglBeh *b, float w) {
    if (s->n < EAGL_BSET_MAX) {
        s->b[s->n] = b;
        s->w[s->n] = w;
        s->n++;
    }
}
static EaglBeh *set_choose(EaglBehSet *s) {
    EaglBeh *best = NULL;
    float bs = 0.0f;
    for (int i = 0; i < s->n; i++) {
        if (!beh_available(s->b[i])) continue;
        float v = s->b[i]->c->score(s->b[i]);
        if (bs < v) {
            bs = v;
            best = s->b[i];
        }
    }
    return bs > 0.01f ? best : NULL;
}
static int set_update(EaglBehSet *s, int dt, int force) {
    int any = 0;
    for (int i = 0; i < s->n; i++)
        if (any || beh_tick(s->b[i], dt, force)) any = 1; /* (later ones skipped) */
    return any;
}
static EaglBeh *set_find(EaglBehSet *s, int id) {
    for (int i = 0; i < s->n; i++)
        if (s->b[i]->c->id == id) return s->b[i];
    return NULL;
}
/* the AP sub-sets' weighted choice */
static EaglBeh *set_choose_weighted(EaglNpcSM *sm, EaglBehSet *s) {
    int v[EAGL_BSET_MAX], tot = 0;
    for (int i = 0; i < s->n; i++)
        if (beh_available(s->b[i])) {
            s->b[i]->c->check(s->b[i]);
            (void)s->b[i]->c->score(s->b[i]);
        }
    for (int i = 0; i < s->n; i++) {
        float x = beh_available(s->b[i]) ? s->b[i]->c->score(s->b[i]) : 0.0f;
        if (0.0f < x) {
            x *= 0.5f;
            x = x * x * x;
        }
        float y = s->w[i] * x;
        if (0.0f < y) y += 1.0f;
        v[i] = (int)y;
        tot += v[i];
    }
    if (tot <= 0) return NULL;
    int r = irand(sm, 0, tot - 1);
    for (int i = 0; i < s->n; i++) {
        if (r < v[i]) return s->b[i];
        r -= v[i];
    }
    return NULL;
}

/* ---------------------------------------------------------------- the attack set (AI +0x2588) */
static int ap_band(float aggr, float press) {
    return (aggr <= 0.5f ? 0 : 3) + (press <= 0.67f ? (press <= 0.33f ? 0 : 1) : 2);
}
static EaglBeh *hp_choose(EaglNpcSM *sm, int sticky) {
    EaglAttackSet *a = &sm->atk;
    EaglBeh *cur = sm->cur;
    if (cur && cur->c->score(cur) <= 0.1f) cur = NULL;
    if (sticky == 1 && cur && set_find(&a->hp, cur->c->id)) {
        cur->c->check(cur);
        float v = cur->c->score(cur), thr = a->hp_last - 20.0f;
        if (thr <= 10.0f) thr = 10.0f;
        if (thr <= v) return cur;
    }
    EaglBeh *b = set_choose(&a->hp);
    if (!b) {
        a->hp_last = 0.0f;
        return NULL;
    }
    a->hp_last = b->c->score(b);
    return b;
}
static EaglBeh *grid_choose(EaglNpcSM *sm, int sticky) {
    EaglAttackSet *a = &sm->atk;
    if (a->rechoose) {
        sticky = 0;
        a->rechoose = 0;
    }
    EaglBeh *cur = sm->cur;
    if (sticky == 1 && cur && set_find(&a->ap[a->band], cur->c->id)) {
        cur->c->check(cur);
        if (cur->c->score(cur) > 0.0f) return cur;
    }
    a->band = ap_band(a->aggr, a->press);
    EaglBeh *b = set_choose_weighted(sm, &a->ap[a->band]);
    if (!b) {
        a->chosen = 0.0f;
        return NULL;
    }
    a->chosen = b->c->score(b);
    return b;
}
static void grid_seen(EaglNpcSM *sm, int force) {
    EaglAttackSet *a = &sm->atk;
    float na = sm->ap.aggr, np = sm->ap.press;
    int oh = a->aggr <= 0.5f ? 0 : 3, nh = na <= 0.5f ? 0 : 3;
    int ob = a->press <= 0.67f ? (a->press <= 0.33f ? 0 : 1) : 2, nb = np <= 0.67f ? (np <= 0.33f ? 0 : 1) : 2;
    EaglBeh *cur = sm->cur;
    int r = force;
    if (!force && cur) {
        if (na != a->aggr) {
            if (na == 1.0f)
                r = cur->c->ap(cur, 2) != 0;
            else if (na == 0.0f)
                r = cur->c->ap(cur, 3) != 0;
            if (oh < nh) {
                if (!r && !cur->c->ap(cur, 0))
                    r = 0;
                else
                    r = 1;
            } else if (nh < oh) {
                if (!r && !cur->c->ap(cur, 1))
                    r = 0;
                else
                    r = 1;
            }
        }
        if (np != a->press) {
            if (np == 1.0f) {
                if (!r && !cur->c->ap(cur, 6))
                    r = 0;
                else
                    r = 1;
            } else if (np == 0.0f) {
                if (!r && !cur->c->ap(cur, 7))
                    r = 0;
                else
                    r = 1;
            }
            if (ob < nb) {
                if (!r && !cur->c->ap(cur, 4))
                    r = 0;
                else
                    r = 1;
            } else if (nb < ob) {
                if (!r && !cur->c->ap(cur, 5))
                    r = 0;
                else
                    r = 1;
            }
        }
    }
    a->aggr = na;
    a->press = np;
    a->rechoose = a->rechoose || r;
}
static int grid_update(EaglNpcSM *sm, int dt, int force) {
    EaglAttackSet *a = &sm->atk;
    grid_seen(sm, force);
    if (!sm->cur) a->band = ap_band(a->aggr, a->press);
    int r = set_update(&a->ap[a->band], dt, force);
    return r || a->rechoose;
}
static EaglBeh *grid_find(EaglAttackSet *a, int id) {
    EaglBeh *b = set_find(&a->ap[a->band], id);
    for (int i = 0; !b && i < 6; i++) b = set_find(&a->ap[i], id);
    return b;
}
static EaglBeh *atk_choose(EaglNpcSM *sm, int sticky) {
    EaglBeh *b = hp_choose(sm, sticky);
    return b ? b : grid_choose(sm, sticky);
}
static int atk_update(EaglNpcSM *sm, int dt, int force) {
    int x = set_update(&sm->atk.hp, dt, force), y = grid_update(sm, dt, force);
    return x || y;
}
static EaglBeh *atk_find(EaglAttackSet *a, int id) {
    EaglBeh *b = grid_find(a, id);
    return b ? b : set_find(&a->hp, id);
}

/* the set of the AI's mode: mode 4 is the attack set unless switched to the attached one */
typedef struct {
    EaglBehSet *s;
    EaglAttackSet *a;
} ModeSet;
static ModeSet mode_set(EaglNpcSM *sm) {
    ModeSet m = { NULL, NULL };
    switch (sm->ag->mode) {
        case 1: m.s = &sm->set_idle; break;
        case 3: m.s = &sm->set_alert; break;
        /* +0xb38 (+0x2e14) */
        case 4:
            if (sm->attached)
                m.s = &sm->set_attached;
            else
                m.a = &sm->atk;
            break;
        /* +0x2480 */
        case 6: m.s = &sm->set_melee; break;
        /* +0x2d04 */
        case 7: m.s = &sm->set_meat; break;
        default: break;
    }
    return m;
}
static int ms_any(ModeSet m) {
    return m.s || m.a;
}
static EaglBeh *ms_choose(EaglNpcSM *sm, ModeSet m, int sticky) {
    return m.a ? atk_choose(sm, sticky) : set_choose(m.s);
}
static int ms_update(EaglNpcSM *sm, ModeSet m, int dt, int force) {
    return m.a ? atk_update(sm, dt, force) : set_update(m.s, dt, force);
}
static EaglBeh *ms_find(ModeSet m, int id) {
    return m.a ? atk_find(m.a, id) : set_find(m.s, id);
}

/* ---------------------------------------------------------------- the AI's behaviour slots */
static int ai_choose(EaglNpcSM *sm) {
    ModeSet s = mode_set(sm);
    if (ms_any(s)) {
        EaglBeh *b = NULL;
        if (sm->forced != 0x10) {
            b = ms_find(s, sm->forced);
            sm->forced = 0x10;
        }
        if (!b) b = ms_choose(sm, s, 0);
        if (b) {
            sm->pending = b;
            return 1;
        }
    }
    sm->last = NULL;
    sm->pending = NULL;
    return 0;
}
/* 2 new, 1 same, 0 none */
static int ai_rechoose(EaglNpcSM *sm) {
    ModeSet s = mode_set(sm);
    if (ms_any(s)) {
        EaglBeh *b = NULL;
        if (sm->forced != 0x10) {
            b = ms_find(s, sm->forced);
            sm->forced = 0x10;
        }
        if (!b) b = ms_choose(sm, s, 1);
        if (b) {
            if (b != sm->cur) {
                sm->pending = b;
                return 2;
            }
            return 1;
        }
    }
    sm->last = NULL;
    sm->pending = NULL;
    return 0;
}
static int ai_start(EaglNpcSM *sm) {
    if (sm->busy) return 0;
    sm->busy = 1;
    EaglBeh *b = sm->pending;
    WDA(b->c->name);
    int ok = b->c->start(b);
    WDA("behaviour start returned");
    if (!ok) {
        npcsm_log(sm, "behaviour %s: start failed (%d in a row)", b->c->name, sm->fails + 1);
        if (++sm->fails > 15) eagl_npcsm_post(sm, NPCSM_FAILED_TOO_MANY);
    } else {
        sm->cur = b;
        sm->fails = 0;
        npcsm_log(sm, "behaviour %s started", b->c->name);
    }
    sm->pending = NULL;
    sm->busy = 0;
    return ok;
}
static void ai_end(EaglNpcSM *sm) {
    if (sm->busy) return;
    sm->busy = 1;
    if (sm->cur) {
        sm->cur->c->stop(sm->cur);
        if (sm->cur->c->cool_start)
            sm->cur->c->cool_start(sm->cur);
        else
            sm->cur->cool = sm->cur->cool_dur;
        /* (a debug print) */
        npcsm_log(sm, "behaviour %s ended", sm->cur->c->name);
        sm->last = sm->cur;
    }
    sm->cur = NULL;
    sm->busy = 0;
}
static void ai_mode(EaglNpcSM *sm, int mode) {
    if (sm->ag->mode != mode) {
        /* 0x20a / 0x20b / 0x20f / 0x211 / 0x212 / 0x213 to the state machine for 1->3, 1->4, 3->4, 4->3,
         * 4->7, 7->4 (no NPC state handles them); then +0x28 = mode and (entering 3, the
         * hearing memory reports its top entry) */
        npcsm_log(sm, "AI mode %d -> %d", sm->ag->mode, mode);
        int old = sm->ag->mode;
        sm->ag->mode = mode;
        eagl_hear_mode(sm->ag->hear, old, mode);
    }
    ModeSet s = mode_set(sm);
    if (ms_any(s)) {
        ms_update(sm, s, 0, 1);
        eagl_npcsm_post(sm, NPCSM_REEVALUATE);
    }
}

/* ---------------------------------------------------------------- the meat shield's AI parts */
static void ms_detach(EaglNpcSM *sm) { /* AI */
    sm->ms_partner = NULL;
    if (sm->h.ms_detach) sm->h.ms_detach(sm->h.u);
}
static void ms_attach(EaglNpcSM *sm, EaglAgent *p, int mode, int flip, const float t[3]) { /* AI */
    sm->ms_partner = p;
    if (sm->h.ms_attach) sm->h.ms_attach(sm->h.u, p, mode, flip, t);
}
static int ms_is_player(EaglNpcSM *sm, const EaglAgent *a) {
    return a && sm->h.is_player && sm->h.is_player(sm->h.u, a);
}
static void ms_send(EaglNpcSM *sm, EaglAgent *to, int id) {
    if (to && sm->h.send) sm->h.send(sm->h.u, to, id);
}
static EaglNpcSM *ms_sm_of(EaglNpcSM *sm, const EaglAgent *a) {
    return a && sm->h.npc_sm ? sm->h.npc_sm(sm->h.u, a) : NULL;
}
/* the link (+0x33e8) to the other side; with release, the old one is let go first: its AI
 * and telegram 0x3a to it */
static void ms_link(EaglNpcSM *sm, EaglNpcSM *other, int release) {
    if (sm->ms_link && release) {
        EaglNpcSM *o = sm->ms_link;
        ms_detach(o);
        EaglNpcMsg m = { NPCSM_MS_FREE2, sm->ag, 0, NULL };
        eagl_npcsm_send(o, &m);
    }
    sm->ms_link = other;
}

/* ---------------------------------------------------------------- the behaviours of the idle and alert sets */
static int k_period60(EaglBeh *b) {
    (void)b;
    return 0x3c;
}
static int k_false(EaglBeh *b) {
    (void)b;
    return 0;
}
static void k_nop(EaglBeh *b) {
    (void)b;
}
static void k_nomsg(EaglBeh *b, int id) {
    (void)b;
    (void)id;
}
static int k_ap_yes(EaglBeh *b, int code) {
    (void)b;
    (void)code;
    return 1;
}
static int k_ap_no(EaglBeh *b, int code) {
    (void)b;
    (void)code;
    return 0;
}
#define HOST (&b->sm->h)

/* AI +0x1328, (id 0): stand idle. Score 50. */
static float stand_score(EaglBeh *b) {
    (void)b;
    return 50.0f;
}
static int stand_start(EaglBeh *b) {
    if (HOST->act_clear) HOST->act_clear(HOST->u);
    if (HOST->act_post) HOST->act_post(HOST->u, 1, -1, 2, 0);
    return 1;
}
static const EaglBehClass C_STAND = { "IdleStand", 0,     stand_score, k_period60, k_false,
                                      stand_start, k_nop, k_nomsg,     k_ap_yes,   0 };

/* AI +0x1340, CIdlePatrolBehavior (id 1; listener, message map filled
 * 0xef ->, 0x84). Score +0x38 (75; 0 once a start fails), period 60, check
 * always 0. +0x3c reversed, +0x3d PauseDuringPatrol, +0x40 index (-1 at creation), +0x44 the
 * CommandPointList string (letters naming <EncounterName>_CP_<letter>), +0x50 the leg's point, timer +0x60. */
#define PATROL_PAUSE_DONE 0x84 /* {, 0x84} */
static float patrol_score(EaglBeh *b) {
    return b->score_v;
}
static void patrol_point(EaglBeh *b) {
    char c = b->pt_list[b->pt_idx];
    if (!(HOST->cmd_point && HOST->cmd_point(HOST->u, c, b->pt_pos))) b->pt_pos[0] = b->pt_pos[1] = b->pt_pos[2] = 0.0f;
}
static int patrol_leg(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    patrol_point(b);
    if (HOST->stance) HOST->stance(HOST->u, 4); /* AI */
    int r = HOST->move_to ? HOST->move_to(HOST->u, b->pt_pos) : -1;
    npcsm_log(sm, "CIdlePatrolBehavior: leg %d '%c' of '%s' to (%.2f %.2f %.2f): %s", b->pt_idx, b->pt_list[b->pt_idx],
              b->pt_list, b->pt_pos[0], b->pt_pos[1], b->pt_pos[2],
              r == -1  ? "no path"
              : r == 1 ? "moving"
                       : "already there");
    if (r == -1) return 0;
    if (r == 1) {
        if (HOST->act_post) {
            HOST->act_post(HOST->u, 2, NPCSM_MOVE_DONE, 2, 0);
            HOST->act_post(HOST->u, 0, -1, 2, 0);
        }
        return 1;
    }
    eagl_timer_start(&b->t, 1.0f, NPCSM_MOVE_DONE);
    return 1;
}
static void patrol_next(EaglBeh *b) {
    int last = (int)strlen(b->pt_list) - 1;
    if (b->pt_rev ? b->pt_idx == 0 : b->pt_idx == last) {                   /* an end of the list */
        int type = HOST->npc_b ? HOST->npc_b(HOST->u, "PatrolType", 0) : 0;
        if (type == 1) {                                                    /* loop: back to the first */
            b->pt_idx = 0;
            if (!patrol_leg(b)) beh_finish(b);
            return;
        }
        /* 0 (and others): done */
        if (type != 2) {
            beh_finish(b);
            return;
        }
        b->pt_rev = !b->pt_rev; /* 2: back the other way */
    }
    b->pt_idx += b->pt_rev ? -1 : 1;
    /* (a one-letter list with PatrolType 2 reads before the string in the original; no campaign NPC has one) */
    if (b->pt_idx < 0 || b->pt_idx > last) {
        beh_finish(b);
        return;
    }
    if (!patrol_leg(b)) beh_finish(b);
}
static int patrol_start(EaglBeh *b) {
    b->pt_pause = (uint8_t)(HOST->npc_b ? HOST->npc_b(HOST->u, "PauseDuringPatrol", 0) != 0 : 0);
    const char *cpl = HOST->npc_s ? HOST->npc_s(HOST->u, "CommandPointList") : NULL;
    b->pt_list = cpl ? cpl : "";
    if (b->pt_list[0]) {
        b->pt_idx = 0;
        if (patrol_leg(b)) return 1;
    }
    b->score_v = 0.0f;
    return 0;
}
static void patrol_stop(EaglBeh *b) {
    b->score_v = 0.0f;
    if (HOST->path_reset) HOST->path_reset(HOST->u); /* AI */
    if (HOST->stance) HOST->stance(HOST->u, 0);      /* AI */
    if (HOST->act_clear) HOST->act_clear(HOST->u);
    eagl_timer_stop(&b->t);
}
static void patrol_msg(EaglBeh *b, int id) {
    EaglNpcSM *sm = b->sm;
    if (id == NPCSM_MOVE_DONE) {                         /* at the point */
        if (HOST->path_reset) HOST->path_reset(HOST->u); /* AI */
        /* < 33 */
        if (b->pt_pause && irand(sm, 0, 100) < 0x21) {
            if (HOST->speech) HOST->speech(HOST->u, 0); /* AI */
            if (HOST->stance) HOST->stance(HOST->u, 0);
            /* stand */
            if (HOST->act_post) HOST->act_post(HOST->u, 1, -1, 2, 0);
            float t = frand(sm, 150.0f, 270.0f);
            eagl_timer_start(&b->t, t, PATROL_PAUSE_DONE);
            npcsm_log(sm, "CIdlePatrolBehavior: pauses at '%c' for %.0f v-blanks", b->pt_list[b->pt_idx], t);
            return;
        }
        patrol_next(b);
    } else if (id == PATROL_PAUSE_DONE)
        patrol_next(b);
}
static const EaglBehClass C_PATROL = { "CIdlePatrolBehavior", 1,           patrol_score, k_period60, k_false,
                                       patrol_start,          patrol_stop, patrol_msg,   k_ap_yes,   0 };

/* AI +0x13c0, CAlertStandBehavior (id 2; msg table). Score 10, period 60, check
 * always 0: chosen while nothing scores higher, and only through the set. */
static float astand_score(EaglBeh *b) {
    (void)b;
    return 10.0f;
}
static int astand_start(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    EaglSquadAI *q = sm->h.squad ? sm->h.squad(sm->h.u) : NULL;
    EaglNqNear near = { sm->ag };
    EaglNqClaim claim = { &sm->claim };
    EaglNodeQuery Q;
    eagl_nodeq_reset(&Q);
    eagl_nodeq_filter(&Q, eagl_nq_claim, &claim);
    eagl_nodeq_score(&Q, eagl_nq_near, &near, 1.0f);
    eagl_timer_start(&b->t, 60.0f, NPCSM_BEH_TIMER);
    if (sm->h.stance) sm->h.stance(sm->h.u, 0);                            /* AI */
    if (sm->h.act_post) sm->h.act_post(sm->h.u, 1, -1, 2, 0);
    EaglNodeEnt *e = q && q->active ? eagl_nodeq_pick(&Q, &q->nav) : NULL; /* AI */
    if (e) {
        int r = sm->h.move_to ? sm->h.move_to(sm->h.u, e->n->pos) : -1;
        /* (the timer and the request stay) */
        if (r == -1) return 0;
        eagl_node_claim(&sm->claim, e); /* AI */
        if (r == 1) {
            if (sm->h.act_post) {
                sm->h.act_post(sm->h.u, 2, NPCSM_MOVE_DONE, 2, 0);
                sm->h.act_post(sm->h.u, 0, -1, 2, 0);
            }
            eagl_timer_stop(&b->t);
        }
        npcsm_log(sm, "%s: to node %s (%.2f %.2f %.2f), %s", b->c->name, e->n->name, e->n->pos[0], e->n->pos[1],
                  e->n->pos[2], r == 1 ? "moving" : "already there");
    }
    return 1;
}
static void astand_stop(EaglBeh *b) {
    if (HOST->path_reset) HOST->path_reset(HOST->u); /* AI */
    if (HOST->act_clear) HOST->act_clear(HOST->u);
    eagl_timer_stop(&b->t);
}
static void astand_msg(EaglBeh *b, int id) { /* table */
    if (id == NPCSM_MOVE_DONE) {
        if (HOST->path_reset) HOST->path_reset(HOST->u);
        beh_finish(b);
    } else if (id == NPCSM_BEH_TIMER)
        beh_finish(b);
    else if (id == NPCSM_FAILED_PROGRESS || id == NPCSM_BUMPED)
        beh_finish(b);
}
static const EaglBehClass C_ASTAND = { "CAlertStandBehavior", 2,           astand_score, k_period60, k_false,
                                       astand_start,          astand_stop, astand_msg,   k_ap_yes,   0 };

/* AI +0x140c, AlertTakeCoverBehavior (id 4; msg table). +0x38 the node, +0x3c moving
 * (b->flag), +0x54 the score; period: moving 5, else 0x14. */
static float acover_score(EaglBeh *b) {
    return b->score_v;
}
static int acover_period(EaglBeh *b) {
    return b->flag ? 5 : 0x14;
}
/* (x87; the caller rounds to float) */
static float acover_node_score(EaglBeh *b, const EaglNodeEnt *e) {
    const float *a = b->sm->ag->pos, *p = e->n->pos; /* AI */
    double x = (double)a[0] - p[0], y = (double)a[1] - p[1], z = (double)a[2] - p[2];
    double d = (x * x + y * y) + z * z;
    float f = 225.0f;
    /* (the float stored, the compare unrounded) */
    if (225.0 > d) f = (float)d;
    return (float)((((double)225.0f - f) * (double)0.0044444446f) * 80.0 + 20.0);
}
static int acover_start(EaglBeh *b);
static void acover_stop(EaglBeh *b);
static int acover_check(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (!eagl_percept_has_target(sm->ag)) {
        b->score_v = 0.0f;
        return 0;
    }
    EaglSquadAI *q = sm->h.squad ? sm->h.squad(sm->h.u) : NULL;
    float sa = sm->h.arch_f ? sm->h.arch_f(sm->h.u, "SpacingArea", 0.0f) : 0.0f;
    EaglNqSpacing sp = { sm->ag, sa * sa };
    EaglNqClaim claim = { &sm->claim };
    /* {slot = target +0x11c} */
    EaglNqCover cov = { sm->ag->ti.idx };
    EaglNodeQuery Q;
    eagl_nodeq_reset(&Q);
    eagl_nodeq_filter(&Q, eagl_nq_claim, &claim);
    eagl_nodeq_filter(&Q, eagl_nq_cover, &cov);
    eagl_nodeq_score(&Q, eagl_nq_spacing, &sp, 1.0f);
    if (b->flag) {
        if (b->node && eagl_nodeq_passes(&Q, b->node)) return 0;
    }
    else if (sm->cur == b)
        return 0;                                                          /* AI */
    EaglNodeEnt *e = q && q->active ? eagl_nodeq_pick(&Q, &q->nav) : NULL; /* AI */
    float v = 0.0f;
    if (e) {
        v = acover_node_score(b, e);
        if (b->flag) {
            acover_stop(b);
            b->node = e;
            if (acover_start(b)) {
                b->score_v = acover_node_score(b, b->node);
                return 0;
            }
            b->score_v = 0.0f;
            return 1;
        }
        b->node = e;
    }
    /* (a NaN counts as a change) */
    if (v == b->score_v) return 0;
    b->score_v = v;
    return 1;
}
static int acover_start(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    /* (the engine reads +0x38 as set) */
    if (!b->node) return 0;
    int r = sm->h.move_to ? sm->h.move_to(sm->h.u, b->node->n->pos) : -1;
    if (r == -1) return 0;
    eagl_node_claim(&sm->claim, b->node); /* AI */
    if (r == 1) {
        if (sm->h.stance) sm->h.stance(sm->h.u, 0); /* stand while moving */
        if (sm->h.act_post) {
            sm->h.act_post(sm->h.u, 2, NPCSM_MOVE_DONE, 2, 0);
            sm->h.act_post(sm->h.u, 0, -1, 2, 0);
        }
        b->flag = 1;
        if (sm->h.speech) sm->h.speech(sm->h.u, 0x13); /* AI */
    } else {
        if (sm->h.stance) sm->h.stance(sm->h.u, 1); /* already there: crouch */
        if (sm->h.act_post) sm->h.act_post(sm->h.u, 1, -1, 2, 0);
        eagl_timer_start(&b->t, 60.0f, NPCSM_BEH_TIMER);
    }
    npcsm_log(sm, "%s: to cover node %s (%.2f %.2f %.2f), %s", b->c->name, b->node->n->name, b->node->n->pos[0],
              b->node->n->pos[1], b->node->n->pos[2], r == 1 ? "moving" : "already there");
    return 1;
}
static void acover_stop(EaglBeh *b) {
    if (HOST->path_reset) HOST->path_reset(HOST->u);
    if (HOST->act_clear) HOST->act_clear(HOST->u);
    eagl_timer_stop(&b->t);
    b->flag = 0;
}
static void acover_msg(EaglBeh *b, int id) { /* table */
    if (id == NPCSM_MOVE_DONE) {
        if (HOST->path_reset) HOST->path_reset(HOST->u);
        b->flag = 0;
        beh_finish(b);
    } else if (id == NPCSM_BEH_TIMER)
        beh_finish(b);
    else if (id == NPCSM_FAILED_PROGRESS || id == NPCSM_BUMPED)
        beh_finish(b);
}
static const EaglBehClass C_ACOVER = { "AlertTakeCoverBehavior",
                                       4,
                                       acover_score,
                                       acover_period,
                                       acover_check,
                                       acover_start,
                                       acover_stop,
                                       acover_msg,
                                       k_ap_yes,
                                       0 };

/* ---------------------------------------------------------------- MoveBehavior */
/* AI +0x15f0 Move_Cover (id 0xcf96b5b8) and +0x1648 Move_ShiftPosition (0x0dc21c33).
 * +0x38 the node (a container entry), +0x3c moving, +0x54 the score. */
static float mv_score(EaglBeh *b) {
    return b->score_v;
}
static int mv_period(EaglBeh *b) {
    return b->moving ? 5 : 0x14;
}
/* (x87; the caller rounds to float) */
static float mv_node_score(EaglBeh *b, const EaglNodeEnt *e) {
    const float *a = b->sm->ag->pos, *p = e->n->pos; /* AI */
    double x = (double)a[0] - p[0], y = (double)a[1] - p[1], z = (double)a[2] - p[2];
    double d = (x * x + y * y) + z * z;
    float f = 225.0f;
    /* (the float stored, the compare unrounded) */
    if (225.0 > d) f = (float)d;
    return (float)((((double)225.0f - f) * (double)0.0044444446f) * 99.0 + 1.0);
}
typedef struct { /* the query's parts */
    EaglNodeQuery q;
    EaglNqClaim claim;
    EaglNqSpacing sp;
    EaglNqCover cov;
    EaglNqToward tw;
    EaglNqAway away;
} MvQuery;
static int is_cover(const EaglBeh *b) {
    return b->c->id == (int)0xcf96b5b8u;
}
static void mv_build(EaglBeh *b, MvQuery *m) {
    EaglNpcSM *sm = b->sm;
    float sa = sm->h.arch_f ? sm->h.arch_f(sm->h.u, "SpacingArea", 0.0f) : 0.0f;
    m->sp.me = sm->ag;
    m->sp.spacing2 = sa * sa;
    m->claim.claimed = &sm->claim;
    eagl_nodeq_reset(&m->q);
    eagl_nodeq_filter(&m->q, eagl_nq_claim, &m->claim);
    if (is_cover(b)) {
        m->cov.slot = sm->ag->ti.idx; /* AI -> +0x11c */
        eagl_nodeq_filter(&m->q, eagl_nq_cover, &m->cov);
        memcpy(m->tw.me, sm->ag->pos, 12);
        if (!eagl_percept_last_known(sm->ag, m->tw.target)) memset(m->tw.target, 0, 12);
        eagl_nodeq_filter(&m->q, eagl_nq_not_toward, &m->tw);
        /* (Move_ShiftPosition: none) */
    }
    eagl_nodeq_score(&m->q, eagl_nq_spacing, &m->sp, 1.0f);
    /* (Move_Cover) */
    if (!is_cover(b) && !b->moving) {
        memcpy(m->away.c, sm->ag->pos, 12);
        m->away.r2 = 2.0f * 2.0f;
        eagl_nodeq_score(&m->q, eagl_nq_away, &m->away, 1.0f);
    }
}
static int mv_start(EaglBeh *b);
static void mv_stop(EaglBeh *b);
static int mv_check(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    EaglSquadAI *q = sm->h.squad ? sm->h.squad(sm->h.u) : NULL;
    MvQuery m;
    mv_build(b, &m);
    if (!b->moving) {
        if (sm->cur == b) return 0;
    } else if (b->node && eagl_nodeq_passes(&m.q, b->node))
        return 0;
    /* AI: node set +0x10 */
    EaglNodeEnt *e = q && q->active ? eagl_nodeq_pick(&m.q, &q->nav) : NULL;
    float v;
    if (!e)
        v = 0.0f;
    else {
        v = mv_node_score(b, e);
        if (b->moving) {
            mv_stop(b);
            b->node = e;
            if (mv_start(b)) {
                b->score_v = mv_node_score(b, b->node);
                return 0;
            }
            b->score_v = 0.0f;
            return 1;
        }
        b->node = e;
    }
    if (v == b->score_v) return 0;
    b->score_v = v;
    return 1;
}
static void mv_stance(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    int crouch = 0;
    if (is_cover(b) && b->node) crouch = eagl_node_cover(b->node, 0, sm->ag->ti.idx, 0) == 2;
    if (sm->h.stance) sm->h.stance(sm->h.u, crouch);                                          /* stand */
}
static int mv_start(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (!b->node || !sm->h.move_to) return 0;
    int r = sm->h.move_to(sm->h.u, b->node->n->pos);
    if (r == -1) return 0;
    eagl_node_claim(&sm->claim, b->node); /* AI */
    mv_stance(b);
    if (r == 1) {
        if (sm->h.act_post) {
            sm->h.act_post(sm->h.u, 2, NPCSM_MOVE_DONE, 2, 0);
            sm->h.act_post(sm->h.u, 0, -1, 2, 0);
        }
        b->moving = 1;
    } else {
        if (sm->h.act_post) sm->h.act_post(sm->h.u, 1, -1, 2, 0);
        eagl_timer_start(&b->t, 30.0f, NPCSM_BEH_TIMER);          /* 0x41f00000 */
    }
    /* AI: a voice line */
    if (sm->h.speech) sm->h.speech(sm->h.u, 0x13);
    npcsm_log(sm, "%s: to node %s (%.2f %.2f %.2f), %s", b->c->name, b->node->n->name, b->node->n->pos[0],
              b->node->n->pos[1], b->node->n->pos[2], r == 1 ? "moving" : "already there");
    return 1;
}
static void mv_stop(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (sm->h.path_reset) sm->h.path_reset(sm->h.u); /* AI */
    if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
    eagl_timer_stop(&b->t);
    b->moving = 0;
}
static void mv_msg(EaglBeh *b, int id) {
    EaglNpcSM *sm = b->sm;
    if (id == NPCSM_MOVE_DONE) {
        if (sm->h.path_reset) sm->h.path_reset(sm->h.u);
        b->moving = 0;
        beh_finish(b);
    } else if (id == NPCSM_BEH_TIMER || id == NPCSM_FAILED_PROGRESS)
        beh_finish(b);
}
static const EaglBehClass C_MOVE_COVER = {
    "Move_Cover", (int)0xcf96b5b8u, mv_score, mv_period, mv_check, mv_start, mv_stop, mv_msg, k_ap_no, 1
};
static const EaglBehClass C_MOVE_SHIFT = {
    "Move_ShiftPosition", 0x0dc21c33, mv_score, mv_period, mv_check, mv_start, mv_stop, mv_msg, k_ap_no, 1
};

/* ---------------------------------------------------------------- CMeleeStrikeBehavior (Attack_MeleeStrike) */
/* AI +0x1af0, (its state, msg table), id 0xe8ea2c33. +0x38 the score, +0x3c the
 * strike made contact (NPCMadeMeleeContact). In every campaign AP list but Commando / OddJob, weight 200 (RPG 100). */
static float strike_score(EaglBeh *b) {
    b->c->check(b);
    return b->score_v;
}
static int strike_period(EaglBeh *b) {
    (void)b;
    return 0x14;
}
static int strike_check(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    EaglAgent *a = sm->ag;
    if (b->flag) {
        b->score_v = 100.0f;
        return 0;
    }
    float v = 0.0f;
    if (eagl_percept_has_target(a) && eagl_percept_sees(a) && a->ti.h.agent) {
        float r = HOST->arch_f ? HOST->arch_f(HOST->u, "MeleePistolWhipRange", 0.0f) : 0.0f;
        const float *t = a->ti.h.agent->pos;                                   /* where it is */
        float d[3] = { t[0] - a->pos[0], t[1] - a->pos[1], t[2] - a->pos[2] }; /* AI: +0x10 */
        float d2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
        if (d2 <= r * r) {
            float l = sqrtf(d2);
            if (l != 0.0f) {
                d[0] /= l;
                d[1] /= l;
            }
            if (a->fwd[0] * d[0] + a->fwd[1] * d[1] > 0.4f) v = 100.0f; /* +0x40 / +0x44 */
        }
    }
    if (b->score_v == v) return 0;
    b->score_v = v;
    return 1;
}
static int strike_start(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (HOST->act_post) {
        HOST->act_post(HOST->u, 1, -1, 2, 0);
        HOST->act_post(HOST->u, 0xd, NPCSM_STRIKE_DONE, 2, 0); /* state 9: MeleeStrike */
    }
    /* aggression += deltaAggressionScalerOnIMeleeAttacked x 0.5, both kept in [0, 1] */
    EaglApState *ap = &sm->ap;
    ap->aggr += ap->melee_aggr * 0.5f;
    if (ap->aggr > 1.0f)
        ap->aggr = 1.0f;
    else if (ap->aggr < 0.0f)
        ap->aggr = 0.0f;
    if (ap->press > 1.0f)
        ap->press = 1.0f;
    else if (ap->press <= 0.0f)
        ap->press = 0.0f;
    return 1;
}
static void strike_stop(EaglBeh *b) {
    if (HOST->act_clear) HOST->act_clear(HOST->u);
    b->flag = 0;
}
static void strike_msg(EaglBeh *b, int id) { /* table */
    if (id == NPCSM_STRIKE_DONE)
        beh_finish(b);
    else if (id == NPCSM_MADE_CONTACT)
        b->flag = 1;
}
static const EaglBehClass C_MELEE_STRIKE = {
    "Attack_MeleeStrike", (int)0xe8ea2c33u, strike_score, strike_period, strike_check,
    strike_start,         strike_stop,      strike_msg,   k_ap_no,       0
};
/* (0;: 0, so the weapon telegram 0xce is not its) */

/* ---------------------------------------------------------------- CMoveThenFireBehavior
 */
/* Move to a node the target can be seen from, then fire a burst. +0x4c the
 * node, +0x50 the score, +0x54 moving, +0x56 the first shot seen; its timer +0x38 (0x8a). Subclasses:
 * Attack_MoveTo_ShortBurst (0), Attack_MoveTo_MediumBurst (1),
 * Attack_MoveTo_LongBurst (2); all three are in the campaign's lists. */
static void sm_post(EaglNpcSM *sm, int id, int tok) {
    if (sm->h.act_post) sm->h.act_post(sm->h.u, id, tok, 2, 0);
}
/* AI */
static void speech(EaglNpcSM *sm, int type) {
    if (sm->h.speech) sm->h.speech(sm->h.u, type);
}
static float mtf_time(EaglBeh *b) { /* v-blanks */
    EaglNpcSM *sm = b->sm;
    static const char *const F[3] = { "ShortBurstTime", "MediumBurstTime", "LongBurstTime" }; /* / e0 / e8 */
    if (b->c->sub < 0 || b->c->sub > 2) return 0.0f;
    float v = sm->h.arch_f ? sm->h.arch_f(sm->h.u, F[b->c->sub], 0.0f) : 0.0f; /* (missing: 0.0) */
    return (float)((double)v * (double)59.94f);
}
static float mtf_time2(EaglBeh *b) { /* (doubled on the x87) */
    EaglNpcSM *sm = b->sm;
    static const char *const F[3] = { "ShortBurstTime", "MediumBurstTime", "LongBurstTime" };
    if (b->c->sub < 0 || b->c->sub > 2) return 0.0f;
    float v = sm->h.arch_f ? sm->h.arch_f(sm->h.u, F[b->c->sub], 0.0f) : 0.0f;
    double t = (double)v * (double)59.94f;
    return (float)(t + t);
}
static float mtf_score(EaglBeh *b) {
    return b->score_v;
}
static int mtf_period(EaglBeh *b) {
    return b->moving ? 10 : 0x3c;
}
static void mtf_fire(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    for (int i = 0; i < 7; i++) {
        sm_post(sm, 4, -1);
        sm_post(sm, 0, -1);
    }
    sm_post(sm, 4, NPCSM_FIRE_DONE);
    sm_post(sm, 0, -1);
}
typedef struct {
    EaglNodeQuery q;
    EaglNqClaim claim;
    EaglNqSpacing sp;
    EaglNqToward tw;
    EaglNqCoverAny cov;
} MtfQuery;
static void mtf_build(EaglBeh *b, MtfQuery *m) { /* query */
    EaglNpcSM *sm = b->sm;
    float sa = sm->h.arch_f ? sm->h.arch_f(sm->h.u, "SpacingArea", 0.0f) : 0.0f;
    m->sp.me = sm->ag;
    m->sp.spacing2 = sa * sa;
    /* AI -> +0x11c */
    m->cov.slot = sm->ag->ti.idx;
    m->cov.both = 1;
    m->claim.claimed = &sm->claim;
    memcpy(m->tw.me, sm->ag->pos, 12);
    if (!eagl_percept_last_known(sm->ag, m->tw.target)) memset(m->tw.target, 0, 12);
    eagl_nodeq_reset(&m->q);
    eagl_nodeq_filter(&m->q, eagl_nq_not_toward, &m->tw);
    eagl_nodeq_filter(&m->q, eagl_nq_claim, &m->claim);
    eagl_nodeq_filter(&m->q, eagl_nq_cover_any, &m->cov);
    eagl_nodeq_score(&m->q, eagl_nq_spacing, &m->sp, 1.0f);
}
static int mtf_start(EaglBeh *b);
static void mtf_stop(EaglBeh *b);
static int mtf_check(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    EaglSquadAI *q = sm->h.squad ? sm->h.squad(sm->h.u) : NULL;
    MtfQuery m;
    mtf_build(b, &m);
    if (!b->moving) {
        if (sm->cur == b) return 0;
    } /* AI */
    else if (b->node && eagl_nodeq_passes(&m.q, b->node))
        return 0;
    EaglNodeEnt *e = q && q->active ? eagl_nodeq_pick(&m.q, &q->nav) : NULL; /* AI */
#ifdef GERA_LOG
    /* (logging builds: the 1_40 lobby squad's "no shot" bug) why no node: the set's size, how many pass each
     * filter, and this target slot's cover values over the set (st / cr: 1 blocked, 2 clear, 3 unknown / mixed) */
    if (!e && sm->ag && (b->dbg_nonode++ % 40) == 0) {
        int n = q ? q->nav.n : -1, nt = 0, nc = 0, nv = 0, all = 0, cv[4][4] = { { 0 } };
        for (int i = 0; q && i < q->nav.n; i++) {
            const EaglNodeEnt *x = &q->nav.e[i];
            int t = eagl_nq_not_toward(&m.tw, x), c = eagl_nq_claim(&m.claim, x), v2 = eagl_nq_cover_any(&m.cov, x);
            nt += t;
            nc += c;
            nv += v2;
            all += t && c && v2;
            int sl = m.cov.slot;
            if (sl >= 0 && sl <= 14) {
                int a0 = x->cov[sl][0] & 3, a1 = x->cov[sl][1] & 3;
                cv[a0][a1]++;
            }
        }
        npcsm_log(
            sm,
            "%s: no node (squad %s): %d nodes, not-toward %d, claim %d, cover %d, all %d; slot %d cover (st,cr) 1,1 %d 1,2 %d "
            "2,1 %d 2,2 %d 3,3 %d other %d; target (%.2f %.2f %.2f)",
            b->c->name, q ? (q->active ? "active" : "inactive") : "none", n, nt, nc, nv, all, m.cov.slot, cv[1][1],
            cv[1][2], cv[2][1], cv[2][2], cv[3][3],
            (q ? q->nav.n : 0) - cv[1][1] - cv[1][2] - cv[2][1] - cv[2][2] - cv[3][3], m.tw.target[0], m.tw.target[1],
            m.tw.target[2]);
    }
#endif
    float v;
    if (!e)
        v = 0.0f;
    else {
        v = mv_node_score(b, e);
        /* "Restarting MoveThenFire
         * Behavior based on better position" */
        if (b->moving) {
            mtf_stop(b);
            b->node = e;
            if (mtf_start(b)) {
                b->score_v = mv_node_score(b, b->node);
                return 0;
            }
            b->score_v = 0.0f;
            return 1;
        }
        b->node = e;
    }
    if (v == b->score_v) return 0;
    b->score_v = v;
    return 1;
}
static int mtf_start(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (!b->node || !sm->h.move_to) return 0;
    int r = sm->h.move_to(sm->h.u, b->node->n->pos);
    if (r == -1) return 0;
    eagl_node_claim(&sm->claim, b->node); /* AI */
    speech(sm, 0x10);
    /* on the node (twice) */
    int slot = sm->ag->ti.idx;
    int c0 = eagl_node_cover(b->node, 0, slot, 0) == 2, c1 = eagl_node_cover(b->node, 1, slot, 0) == 2;
    if (sm->h.stance) sm->h.stance(sm->h.u, c0 ? 0 : 1); /* AI */
    if (r == 1) {
        b->moving = 1;
        sm_post(sm, 2, NPCSM_MOVE_DONE);
        sm_post(sm, 0, -1);
    } else {
        if (c0 && c1 && sm->h.stance) sm->h.stance(sm->h.u, 5);
        sm_post(sm, 1, -1);
        eagl_timer_start(&b->t, mtf_time2(b), NPCSM_BEH_TIMER);
        mtf_fire(b);
    }
    npcsm_log(sm, "%s: to node %s (%.2f %.2f %.2f), %s, cover %d %d", b->c->name, b->node->n->name, b->node->n->pos[0],
              b->node->n->pos[1], b->node->n->pos[2], r == 1 ? "moving" : "already there: firing", c0, c1);
    return 1;
}
static void mtf_stop(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (sm->h.path_reset) sm->h.path_reset(sm->h.u); /* AI */
    b->node = NULL;
    b->moving = 0;
    if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
    if (sm->h.stance) sm->h.stance(sm->h.u, 0);
    b->first_shot = 0; /* +0x55 / +0x56 */
    eagl_timer_stop(&b->t);
}
static void mtf_msg(EaglBeh *b, int id) { /* table */
    EaglNpcSM *sm = b->sm;
    switch (id) {
        case NPCSM_MOVE_DONE:
            if (sm->h.path_reset) sm->h.path_reset(sm->h.u);
            b->moving = 0;
            eagl_timer_start(&b->t, mtf_time2(b), NPCSM_BEH_TIMER);
            mtf_fire(b);
            npcsm_log(sm, "%s: at the node: firing", b->c->name);
            return;
        /* 0x241 */
        case NPCSM_FIRE_DONE: mtf_fire(b); return;
        case NPCSM_BEH_TIMER:
        case NPCSM_FAILED_PROGRESS:
        case NPCSM_BUMPED: beh_finish(b); return;
        case NPCSM_WEAPON_FIRE:
            /* the burst from here */
            if (!b->first_shot) {
                b->first_shot = 1;
                eagl_timer_start(&b->t, mtf_time(b), NPCSM_BEH_TIMER);
            }
            if (sm->h.fire_event) sm->h.fire_event(sm->h.u, sm->fire_value);
            return;
    }
}
/* pressure's band went up */
static int mtf_ap(EaglBeh *b, int code) {
    (void)b;
    return code == 4;
}
static const EaglBehClass C_MTF_SHORT = { "Attack_MoveTo_ShortBurst",
                                          (int)0xeb38ce41u,
                                          mtf_score,
                                          mtf_period,
                                          mtf_check,
                                          mtf_start,
                                          mtf_stop,
                                          mtf_msg,
                                          mtf_ap,
                                          0,
                                          1,
                                          0 };
static const EaglBehClass C_MTF_MEDIUM = { "Attack_MoveTo_MediumBurst",
                                           (int)0xbe78d835u,
                                           mtf_score,
                                           mtf_period,
                                           mtf_check,
                                           mtf_start,
                                           mtf_stop,
                                           mtf_msg,
                                           mtf_ap,
                                           0,
                                           1,
                                           1 }; /* (1) */
static const EaglBehClass C_MTF_LONG = { "Attack_MoveTo_LongBurst",
                                         0x74ef2deb,
                                         mtf_score,
                                         mtf_period,
                                         mtf_check,
                                         mtf_start,
                                         mtf_stop,
                                         mtf_msg,
                                         mtf_ap,
                                         0,
                                         1,
                                         2 };

/* ---------------------------------------------------------------- MoveWhileShootingBehavior
 */
/* Move to a node, firing on the way while the target is seen (request 4 / 10 every 30 v-blanks). +0x4c node, +0x50
 * score, +0x54 moving, timer +0x38. The subclasses (adds the filters, the scorers): Attack_Retreat_
 * WhileBurst (sub 3), Attack_MoveToCover_WhileBurst (1), Attack_MoveParallel_WhileBurst
 * (2), Attack_MoveParallelToCover_WhileBurst (4) are in the campaign's lists; Attack_MoveTo_
 * WhileBurst is in none (not ported). Their filters are globals shared by every soldier: MoveParallel's
 * cover filter reads the slot that only MoveTo_WhileBurst writes, so in the campaign it
 * is always 0; MoveParallelToCover's reads the slot MoveToCover wrote last, whichever soldier ran
 * it. Both kept. */
static int g_mws_cover_any_slot; /* (0 in the data) */
static int g_mws_cover_slot;
static float mws_score(EaglBeh *b) {
    return b->score_v;
}
static int mws_period(EaglBeh *b) {
    return b->moving ? 5 : 0x3c;
}
/* d2 on the x87, stored as a float and compared unrounded with (7.5^2); the rest in SSE
 * single precision */
static float mws_node_score(EaglBeh *b, const EaglNodeEnt *e) {
    const float *a = b->sm->ag->pos, *p = e->n->pos; /* AI */
    double x = (double)a[0] - p[0], y = (double)a[1] - p[1], z = (double)a[2] - p[2];
    double dd = (x * x + y * y) + z * z;
    float f = (float)dd, r; /* (the float stored; dd stays unrounded) */
    /* (a NaN goes far) */
    if ((double)56.25f >= dd) {
        r = f / 56.25f;
        r = r * 99.0f;
        r = r + 1.0f;
        return r;
    }
    float c = 225.0f;
    float m = 225.0f > f ? f : c;
    float num = c - m, den = c - 56.25f;
    r = num / den;
    r = r * 99.0f;
    r = r + 1.0f;
    return r;
}
typedef struct {
    EaglNodeQuery q;
    EaglNqClaim claim;
    EaglNqSpacingRange sp;
    EaglNqCover cov;
    EaglNqCoverAny any;
    EaglNqParallel par;
    EaglNqRetreat ret;
    EaglNqPrefRange pref;
    EaglNqNotClaimed nc;
} MwsQuery;
static void mws_build(EaglBeh *b, MwsQuery *m) { /* query */
    EaglNpcSM *sm = b->sm;
    m->claim.claimed = &sm->claim;
    float sa = sm->h.arch_f ? sm->h.arch_f(sm->h.u, "SpacingArea", 0.0f) : 0.0f;
    m->sp.me = sm->ag;
    m->sp.r = 7.0f;
    m->sp.spacing2 = sa * sa;
    eagl_nodeq_reset(&m->q);
    eagl_nodeq_filter(&m->q, eagl_nq_claim, &m->claim);
    switch (b->c->sub) {
        case 1:
            g_mws_cover_slot = sm->ag->ti.idx; /* AI -> +0x11c */
            /* global */
            m->cov.slot = g_mws_cover_slot;
            eagl_nodeq_filter(&m->q, eagl_nq_cover, &m->cov);
            break;
        case 2:
            m->par.me = sm->ag;
            eagl_nodeq_filter(&m->q, eagl_nq_parallel, &m->par);
            /* +8 is 0 */
            m->any.slot = g_mws_cover_any_slot;
            m->any.both = 0;
            eagl_nodeq_filter(&m->q, eagl_nq_cover_any, &m->any);
            break;
        case 3:
            m->ret.me = sm->ag;
            eagl_nodeq_filter(&m->q, eagl_nq_retreat, &m->ret);
            break;
        case 4:
            m->par.me = sm->ag;
            eagl_nodeq_filter(&m->q, eagl_nq_parallel, &m->par);
            m->cov.slot = g_mws_cover_slot; /* (not written here) */
            eagl_nodeq_filter(&m->q, eagl_nq_cover, &m->cov);
            break;
    }
    eagl_nodeq_score(&m->q, eagl_nq_spacing_range, &m->sp, 1.0f);
    if (b->c->sub == 1) {
        if (!eagl_percept_last_known(sm->ag, m->pref.target)) memset(m->pref.target, 0, 12);
        m->pref.r = sm->h.arch_f ? sm->h.arch_f(sm->h.u, "PreferredRange", 0.0f) : 0.0f; /* global */
        eagl_nodeq_score(&m->q, eagl_nq_pref_range, &m->pref, 1.0f);
    }
}
static int mws_start(EaglBeh *b);
static void mws_stop(EaglBeh *b);
static int mws_check(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    EaglSquadAI *q = sm->h.squad ? sm->h.squad(sm->h.u) : NULL;
    MwsQuery m;
    mws_build(b, &m);
    if (!b->moving) {
        if (sm->cur == b) return 0;
    } else if (b->node && eagl_nodeq_passes(&m.q, b->node))
        return 0;
    m.nc.claimed = &sm->claim;
    eagl_nodeq_filter(&m.q, eagl_nq_not_claimed, &m.nc);
    EaglNodeEnt *e = q && q->active ? eagl_nodeq_pick(&m.q, &q->nav) : NULL;
    float v;
    if (!e)
        v = 0.0f;
    else {
        v = mws_node_score(b, e);
        if (b->moving) {
            mws_stop(b);
            b->node = e;
            if (mws_start(b)) {
                b->score_v = mws_node_score(b, b->node);
                return 0;
            }
            b->score_v = 0.0f;
            return 1;
        }
        b->node = e;
    }
    if (v == b->score_v) return 0;
    b->score_v = v;
    return 1;
}
static int mws_start(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (sm->h.stance) sm->h.stance(sm->h.u, 0);
    if (!b->node || !sm->h.move_to) return 0;
    int r = sm->h.move_to(sm->h.u, b->node->n->pos);
    if (r == -1) return 0;
    eagl_node_claim(&sm->claim, b->node); /* (also when already there) */
    if (r != 1) {
        npcsm_log(sm, "%s: node %s: already there (start fails)", b->c->name, b->node->n->name);
        return 0;
    }
    sm_post(sm, 2, NPCSM_MOVE_DONE);
    eagl_timer_start(&b->t, 30.0f, NPCSM_BEH_TIMER); /* 0x41f00000 */
    speech(sm, 0x27);
    b->moving = 1;
    npcsm_log(sm, "%s: to node %s (%.2f %.2f %.2f), firing on the way", b->c->name, b->node->n->name,
              b->node->n->pos[0], b->node->n->pos[1], b->node->n->pos[2]);
    return 1;
}
static void mws_stop(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    b->moving = 0;
    b->score_v = 0.0f;
    if (sm->h.path_reset) sm->h.path_reset(sm->h.u);
    if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
    eagl_timer_stop(&b->t);
}
static void mws_msg(EaglBeh *b, int id) { /* table */
    EaglNpcSM *sm = b->sm;
    switch (id) {
        case NPCSM_MOVE_DONE:
            if (sm->h.path_reset) sm->h.path_reset(sm->h.u);
            beh_finish(b);
            return;
        case NPCSM_FIRE_DONE: eagl_timer_start(&b->t, 30.0f, NPCSM_BEH_TIMER); return;
        case NPCSM_BEH_TIMER:
            sm_post(sm, eagl_percept_sees(sm->ag) ? 4 : 10, -1); /* AI */
            eagl_timer_start(&b->t, 30.0f, NPCSM_BEH_TIMER);
            return;
        case NPCSM_FAILED_PROGRESS:
        case NPCSM_BUMPED: beh_finish(b); return;
    }
}
static const EaglBehClass C_MWS_COVER = { "Attack_MoveToCover_WhileBurst", (int)0xc655e4a3u, mws_score, mws_period,
                                          /* / +0x24: 0 */
                                          mws_check, mws_start, mws_stop, mws_msg, k_ap_no, 0, 0, 1 };
static const EaglBehClass C_MWS_RETREAT = { "Attack_Retreat_WhileBurst",
                                            (int)0xcb6a1bc5u,
                                            mws_score,
                                            mws_period,
                                            mws_check,
                                            mws_start,
                                            mws_stop,
                                            mws_msg,
                                            k_ap_no,
                                            0,
                                            0,
                                            3 };
static const EaglBehClass C_MWS_PTC = { "Attack_MoveParallelToCover_WhileBurst",
                                        0x67d7702c,
                                        mws_score,
                                        mws_period,
                                        mws_check,
                                        mws_start,
                                        mws_stop,
                                        mws_msg,
                                        k_ap_no,
                                        0,
                                        0,
                                        4 };
static const EaglBehClass C_MWS_PARALLEL = { "Attack_MoveParallel_WhileBurst",
                                             (int)0xb0dcdf20u,
                                             mws_score,
                                             mws_period,
                                             mws_check,
                                             mws_start,
                                             mws_stop,
                                             mws_msg,
                                             k_ap_no,
                                             0,
                                             0,
                                             2 };

/* ---------------------------------------------------------------- the AI's blackboard (AI +0xab0; set
 * get) */
/* Float variables by name hash, registered by the AI's constructors: the movement's Stance (GERA keeps it in
 * the character), PeekDirection (+0xb70), Pressure (+0x2fac: the AP state's pressure each AI step, 1 for team
 * 1), AllowDiveRolls (+0x2fb8, starts 1) and AllowNudging (+0x2fc4). A name not registered is ignored (set)
 * or reads 0. The graphs read them through the character's variables (the character's own
 * map, then its AI's) */
static void ai_var(EaglNpcSM *sm, const char *n, float v) {
    if (!strcmp(n, "PeekDirection"))
        sm->bb.peek_dir = v;
    else if (!strcmp(n, "Pressure"))
        sm->bb.pressure = v;
    else if (!strcmp(n, "AllowDiveRolls"))
        sm->bb.dive = v;
    else if (!strcmp(n, "AllowNudging"))
        sm->bb.nudge = v;
    else
        return;
    if (sm->h.var) sm->h.var(sm->h.u, n, v);
}
int eagl_npcsm_var(const EaglNpcSM *sm, const char *n, float *v) { /* AI */
    if (!strcmp(n, "PeekDirection"))
        *v = sm->bb.peek_dir;
    else if (!strcmp(n, "Pressure"))
        *v = sm->bb.pressure;
    else if (!strcmp(n, "AllowDiveRolls"))
        *v = sm->bb.dive;
    else if (!strcmp(n, "AllowNudging"))
        *v = sm->bb.nudge;
    else
        return 0;
    return 1;
}
void eagl_npcsm_bb_step(EaglNpcSM *sm) {
    /* AI +0x2f60; (+0xb4c) == 1 */
    sm->bb.pressure = sm->ag && sm->ag->team == 1 ? 1.0f : sm->ap.press;
}
/* character +0xa94 */
static void force_aim(EaglNpcSM *sm, int on) {
    if (sm->h.force_aim) sm->h.force_aim(sm->h.u, on);
}

/* ---------------------------------------------------------------- PeekBehavior */
/* Take a node where the target can be shot around or over cover, wait half a second, then lean out / pop up and fire
 * (the action's requests 7 / 8 / 9: LeanOutShoot, BlindShot, PopUpShoot, whose c804 events are CAttackState's default
 * shot: is 0). +0x4c node, +0x54 moving (also while firing), +0x58 score; timer +0x18 (0x8a). Subclasses:
 * Attack_LeanOut_Shoot (+0x1744) and Attack_BlindShot (+0x17a0) choose PeekNodes
 * (container B, AI, check); Attack_PopUp_Shoot (+0x17fc) NavNodes (container A, check). the shot: (sub 1 / 2 / 3). */
static float pk_score(EaglBeh *b) {
    return b->score_v;
}
static int pk_period(EaglBeh *b) {
    return b->moving ? 5 : 0x14;
}
/* the node's score: d2 on the x87 stored as a float; min(d2, 100) (a NaN gives
 * 100); then in SSE single precision (100 - m) x 0.01 x 99 + 1 */
static float pk_node_score(EaglBeh *b, const EaglNodeEnt *e) {
    const float *a = b->sm->ag->pos, *p = e->n->pos;
    double x = (double)a[0] - p[0], y = (double)a[1] - p[1], z = (double)a[2] - p[2];
    float f = (float)((x * x + y * y) + z * z);
    float m = 100.0f > f ? f : 100.0f;
    float r = 100.0f - m;
    r = r * 0.01f;
    r = r * 99.0f;
    r = r + 1.0f;
    return r;
}
static int pk_check(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    float t[3];
    if (!eagl_percept_last_known(sm->ag, t)) memset(t, 0, sizeof(t)); /* AI */
    int slot = sm->ag->ti.idx;                                        /* AI -> +0x11c */
    if (b->moving) {                                                  /* still a good spot? */
        EaglNqFar far = { { t[0], t[1], t[2] }, 5.0f * 5.0f };
        int ok;
        if (b->c->sub == 3) {
            EaglNqPopUp pu = { slot };
            ok = b->node && eagl_nq_popup(&pu, b->node);
        } else
            ok = b->node && eagl_node_peek_faces(b->node, sm->ag);
        if (ok && eagl_nq_far(&far, b->node)) {
            b->score_v = 100.0f;
            return 0;
        }
        b->score_v = 0.0f;
        return 1;
    }
    EaglSquadAI *q = sm->h.squad ? sm->h.squad(sm->h.u) : NULL;
    EaglNodeQuery Q;
    eagl_nodeq_reset(&Q);
    EaglNqClaim claim = { &sm->claim };
    EaglNqRange range = { { t[0], t[1], t[2] }, 5.0f * 5.0f, 17.0f * 17.0f };
    EaglNqPeekFacing fac = { sm->ag };
    EaglNqPeekSlot ps = { slot };
    EaglNqPopUp pu = { slot };
    EaglNqToward tw;
    memcpy(tw.me, sm->ag->pos, 12);
    memcpy(tw.target, t, 12);
    EaglNqNear nr = { sm->ag };
    EaglNqSpacing sp;
    EaglNodeSet *set;
    if (b->c->sub == 3) {
        float sa = sm->h.arch_f ? sm->h.arch_f(sm->h.u, "SpacingArea", 0.0f) : 0.0f;
        sp.me = sm->ag;
        sp.spacing2 = sa * sa;
        eagl_nodeq_filter(&Q, eagl_nq_claim, &claim);
        eagl_nodeq_filter(&Q, eagl_nq_popup, &pu);
        eagl_nodeq_filter(&Q, eagl_nq_range, &range);
        eagl_nodeq_score(&Q, eagl_nq_spacing, &sp, 1.0f);
        set = q && q->active ? &q->nav : NULL; /* AI */
    } else {
        b->node = NULL;                        /* +0x4c = 0 first */
        eagl_nodeq_filter(&Q, eagl_nq_claim, &claim);
        eagl_nodeq_filter(&Q, eagl_nq_peek_facing, &fac);
        eagl_nodeq_filter(&Q, eagl_nq_peek_slot, &ps);
        eagl_nodeq_filter(&Q, eagl_nq_not_toward, &tw);
        eagl_nodeq_filter(&Q, eagl_nq_range, &range);
        eagl_nodeq_score(&Q, eagl_nq_near, &nr, 1.0f);
        set = q && q->active ? &q->peek : NULL; /* AI */
    }
    EaglNodeEnt *e = set ? eagl_nodeq_pick(&Q, set) : NULL;
    float v = 0.0f;
    if (e) {
        v = pk_node_score(b, e);
        b->node = e;
    }
    /* (a NaN counts as a change) */
    if (v == b->score_v) return 0;
    b->score_v = v;
    return 1;
}
static void pk_stance(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    int c = eagl_node_cover(b->node, 0, sm->ag->ti.idx, 0) == 2; /* node */
    if (sm->h.stance) sm->h.stance(sm->h.u, c ? 1 : 0);          /* AI */
}
static void pk_shoot(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (b->c->sub == 3) {
        sm_post(sm, 9, NPCSM_FIRE_DONE);
        return;
    } /* PopUpShoot */
    int slot = sm->ag->ti.idx, st = 0, dir = 0;
    /* BLIND */
    if (b->c->sub == 2) speech(sm, 0xf);
    if (b->node && eagl_node_peek_faces(b->node, sm->ag) && eagl_node_peek(b->node, slot, &st, &dir)) {
        if (sm->h.stance) sm->h.stance(sm->h.u, st == 1 ? 1 : 0);
        ai_var(sm, "PeekDirection", (float)dir); /* (as a float) */
        /* +0xa94 = 0 */
        force_aim(sm, 0);
        sm_post(sm, b->c->sub == 2 ? 8 : 7, NPCSM_FIRE_DONE); /* BlindShot / LeanOutShoot */
        npcsm_log(sm, "%s: at %s: %s, %s side, firing", b->c->name, b->node->n->name, st ? "crouched" : "standing",
                  dir ? "right" : "left");
        return;
    }
    npcsm_log(sm, "%s: no lean-out from %s any more", b->c->name, b->node ? b->node->n->name : "-");
    beh_finish(b);
}
static int pk_start(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (!b->node || !sm->h.move_to) return 0;
    pk_stance(b);
    /* node */
    int r = sm->h.move_to(sm->h.u, b->node->n->pos);
    if (r == -1) return 0;
    eagl_node_claim(&sm->claim, b->node); /* AI */
    if (r == 1) {
        ai_var(sm, "AllowNudging", 1.0f);
        sm_post(sm, 2, NPCSM_MOVE_DONE);
        sm_post(sm, 0, -1);
        b->moving = 1;
        npcsm_log(sm, "%s: to node %s (%.2f %.2f %.2f)", b->c->name, b->node->n->name, b->node->n->pos[0],
                  b->node->n->pos[1], b->node->n->pos[2]);
        return 1;
    }
    sm_post(sm, 1, -1);
    npcsm_log(sm, "%s: already at %s", b->c->name, b->node->n->name);
    pk_shoot(b);
    b->moving = 1;
    return 1;
}
static void pk_stop(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    force_aim(sm, 1); /* +0xa94 = 1 */
    /* target object +0x100 */
    sm->ag->ti.lead_inacc = 1;
    b->moving = 0;
    b->score_v = 0.0f;
    if (sm->h.path_reset) sm->h.path_reset(sm->h.u); /* AI */
    if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
    ai_var(sm, "AllowNudging", 0.0f);
    eagl_timer_stop(&b->t);
}
static void pk_msg(EaglBeh *b, int id) { /* table */
    EaglNpcSM *sm = b->sm;
    switch (id) {
        case NPCSM_MOVE_DONE:
            if (sm->h.path_reset) sm->h.path_reset(sm->h.u);
            eagl_timer_start(&b->t, 30.0f, NPCSM_BEH_TIMER); /* 0x41f00000 */
            return;
        case NPCSM_BEH_TIMER: pk_shoot(b); return;
        case NPCSM_FIRE_DONE:
        case NPCSM_FAILED_PROGRESS:
        case NPCSM_BUMPED: beh_finish(b); return;
    }
}
static int pk_ap(EaglBeh *b, int code) {
    (void)b;
    return code == 4;
}
static const EaglBehClass C_PK_LEAN = {
    "Attack_LeanOut_Shoot", (int)0xbbc2a1e5u, pk_score, pk_period, pk_check, pk_start, pk_stop, pk_msg, pk_ap, 0, 0, 1
}; /* 0 */
static const EaglBehClass C_PK_BLIND = {
    "Attack_BlindShot", (int)0xb93e0e48u, pk_score, pk_period, pk_check, pk_start, pk_stop, pk_msg, pk_ap, 0, 0, 2
};
static const EaglBehClass C_PK_POPUP = {
    "Attack_PopUp_Shoot", 0x51a37997, pk_score, pk_period, pk_check, pk_start, pk_stop, pk_msg, pk_ap, 0, 0, 3
};

/* ---------------------------------------------------------------- shared AI timers (the script's AI step, in
 * v-blanks) */
static float g_cfh_t;     /* since the last CallForHelp */
static float g_callout_t; /* since the last CalloutPlayerLocation */
static float g_gfaa_t;    /* since the last GroupFireAndAdvance order line */
static float g_gren_t;    /* since the last GRENADE warning */
void eagl_npcsm_world_step(float vb) {
    g_cfh_t += vb;
    g_callout_t += vb;
    g_gren_t += vb;
    g_gfaa_t += vb;
}
void eagl_npcsm_level_start(void) {
    g_gren_t = 0.0f;
}

/* the AI's other behaviour by class id (AI: its mode sets, then the idle / alert / attack / melee /
 * attached sets) */
static EaglBeh *beh_any(EaglNpcSM *sm, uint32_t id) {
    EaglBeh *b = atk_find(&sm->atk, (int)id);
    if (!b) b = set_find(&sm->set_idle, (int)id);
    if (!b) b = set_find(&sm->set_alert, (int)id);
    if (!b) b = set_find(&sm->set_melee, (int)id);
    if (!b) b = set_find(&sm->set_attached, (int)id);
    return b;
}
static void beh_cool_start(EaglBeh *b) {
    if (b) b->cool = b->cool_dur;
}

/* ---------------------------------------------------------------- GroupFireBehavior */
/* Attack_GroupFire (+0x2044): only run when forced (ForceBehavior from a CoordinateFire leader; its
 * check never asks: score 100 while running). Move to a node that sees the target standing, then fire
 * GroupFire_Fire (request 0x26) on the order: the 120-v-blank OrderToFire timer, then 60 v-blanks of fire. Until the
 * order its state machine takes the 0xce telegrams and drops them: no shots. +0x38 running,
 * +0x3c score, +0x40 ordered. Attack_CoordinateFire (+0x209c) is its subclass: the leader,
 * which orders the squad-mates of its encounter within 15 m. */
static float gf_score(EaglBeh *b) {
    return b->score_v;
}
static int gf_check(EaglBeh *b) {
    b->score_v = b->flag ? 100.0f : 0.0f;
    return 0;
}
/* 8 x (0x26, 0), the last 0x241 */
static void gf_fire(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    for (int i = 0; i < 7; i++) {
        sm_post(sm, 0x26, -1);
        sm_post(sm, 0, -1);
    }
    sm_post(sm, 0x26, NPCSM_FIRE_DONE);
    sm_post(sm, 0, -1);
}
static int gf_start(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    /* Attack_CoordinateFire's */
    beh_cool_start(beh_any(sm, 0x9bad89dfu));
    EaglSquadAI *q = sm->h.squad ? sm->h.squad(sm->h.u) : NULL;
    float t[3];
    if (!eagl_percept_last_known(sm->ag, t)) memset(t, 0, sizeof(t));
    EaglNqNear nr = { sm->ag };
    EaglNqCoverAny cov = { sm->ag->ti.idx, 0 }; /* {slot, 0} */
    EaglNqClaim claim = { &sm->claim };
    EaglNqToward tw;
    memcpy(tw.me, sm->ag->pos, 12);
    memcpy(tw.target, t, 12);
    EaglNodeQuery Q;
    eagl_nodeq_reset(&Q);
    eagl_nodeq_filter(&Q, eagl_nq_not_toward, &tw);
    eagl_nodeq_filter(&Q, eagl_nq_claim, &claim);
    eagl_nodeq_filter(&Q, eagl_nq_cover_any, &cov);
    eagl_nodeq_score(&Q, eagl_nq_near, &nr, 1.0f);
    EaglNodeEnt *e = q && q->active ? eagl_nodeq_pick(&Q, &q->nav) : NULL; /* AI */
    if (!e || !sm->h.move_to) return 0;
    int r = sm->h.move_to(sm->h.u, e->n->pos);
    if (r == -1) return 0;
    eagl_node_claim(&sm->claim, e);
    if (sm->h.stance) sm->h.stance(sm->h.u, 0);
    if (r == 1) {
        sm_post(sm, 2, NPCSM_MOVE_DONE);
        sm_post(sm, 0, -1);
    }
    else {
        sm_post(sm, 1, -1);
        gf_fire(b);
    }
    eagl_timer_start(&b->t, 120.0f, NPCSM_ORDER_TO_FIRE); /* 0x42f00000 */
    b->flag = 1;
    b->score_v = 100.0f;
    npcsm_log(sm, "%s: to node %s%s; waiting for the order", b->c->name, e->n->name, r == 1 ? "" : " (already there)");
    return 1;
}
static void gf_stop(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (sm->h.path_reset) sm->h.path_reset(sm->h.u);
    /* +0x38 / +0x3c / +0x40 */
    b->flag = 0;
    b->score_v = 0.0f;
    b->first_shot = 0;
    eagl_timer_stop(&b->t);
    if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
    beh_cool_start(beh_any(sm, 0x9bad89dfu));
}
static void gf_msg(EaglBeh *b, int id) { /* table */
    EaglNpcSM *sm = b->sm;
    switch (id) {
        case NPCSM_MOVE_DONE:
            if (sm->h.path_reset) sm->h.path_reset(sm->h.u);
            sm_post(sm, 1, -1);
            gf_fire(b);
            return;
        case NPCSM_ORDER_TO_FIRE:
            b->first_shot = 1;                      /* +0x40: ordered */
            eagl_timer_start(&b->t, 60.0f, NPCSM_BEH_TIMER); /* 0x42700000 */
            if (sm->h.path_reset) sm->h.path_reset(sm->h.u);
            sm_post(sm, 1, -1);
            gf_fire(b);
            npcsm_log(sm, "%s: order to fire", b->c->name);
            return;
        case NPCSM_FIRE_DONE: gf_fire(b); return;
        case NPCSM_BEH_TIMER:
        case NPCSM_FAILED_PROGRESS:
        case NPCSM_BUMPED: beh_finish(b); return;
    }
}
static int gf_takes(EaglBeh *b, int kind) {
    return kind == 1 && !b->first_shot;
}
static const EaglBehClass C_GROUPFIRE = { "Attack_GroupFire",
                                          (int)0xf6e01f4au,
                                          gf_score,
                                          k_period60,
                                          gf_check,
                                          gf_start,
                                          gf_stop,
                                          gf_msg,
                                          k_ap_no,
                                          0,
                                          0,
                                          0,
                                          gf_takes }; /* 0 */
/* CoordinateFireBehavior's check: not running, the list (+0x58) of the other AIs of its encounter (the
 * squads' +0x50) within 15 m (x87 d2 <= 225), 20 each up to 100; running: 100 */
static int cf_check(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (b->flag) {
        b->score_v = 100.0f;
        return 0;
    }
    sm->cf_n = 0;
    float v = 0.0f;
    EaglAgent *list = eagl_percept_agents();
    if (list) {
        EaglSquadAI *mq = sm->h.squad ? sm->h.squad(sm->h.u) : NULL;
        for (EaglAgent *a = list; a; a = a->next) {
            if (a == sm->ag) continue;
            EaglNpcSM *o = sm->h.npc_sm ? sm->h.npc_sm(sm->h.u, a) : NULL;
            if (!o) continue;
            EaglSquadAI *oq = o->h.squad ? o->h.squad(o->h.u) : NULL;
            if (!oq || !mq || oq->enc != mq->enc) continue;           /* squad +0x50 */
            double x = (double)a->pos[0] - sm->ag->pos[0], y = (double)a->pos[1] - sm->ag->pos[1],
                   z = (double)a->pos[2] - sm->ag->pos[2];
            if (!((x * x + y * y) + z * z <= 225.0)) continue; /* vs */
            if (sm->cf_n < (int)(sizeof(sm->cf_list) / sizeof(sm->cf_list[0]))) sm->cf_list[sm->cf_n++] = o;
            v = v + 20.0f;
        }
        if (100.0f <= v) v = 100.0f;
    }
    if (b->score_v == v) return 0;
    b->score_v = v;
    return 1;
}
static int cf_start(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    int slot = sm->ag->ti.idx; /* AI -> +0x11c */
    /* NPCForceTarget, ForceBehavior(GroupFire) */
    for (int i = 0; i < sm->cf_n; i++) {
        EaglNpcMsg t = { NPCSM_FORCE_TARGET, sm->ag, (uint32_t)slot, NULL };
        EaglNpcMsg f = { NPCSM_FORCE_BEHAVIOR, sm->ag, 0xf6e01f4au, NULL };
        eagl_npcsm_send(sm->cf_list[i], &t);
        eagl_npcsm_send(sm->cf_list[i], &f);
    }
    npcsm_log(sm, "%s: orders %d squad-mates to group fire", b->c->name, sm->cf_n);
    sm->cf_n = 0;
    speech(sm, 0x2a);
    return gf_start(b);
}
static const EaglBehClass C_COORDFIRE = { "Attack_CoordinateFire",
                                          (int)0x9bad89dfu,
                                          gf_score,
                                          k_period60,
                                          cf_check,
                                          cf_start,
                                          gf_stop,
                                          gf_msg,
                                          k_ap_no,
                                          0,
                                          0,
                                          0,
                                          gf_takes };

/* ---------------------------------------------------------------- GroupFireAndAdvanceBehavior */
/* Attack_GroupFireAndAdvance (+0x20f8): forced on the squad's members when a CAttackAndTakeNodeGroups-
 * Action changes their node groups (ForceBehavior 0x993d3dc5 to each). Advance to the nearest node of
 * the new groups, firing every 15 v-blanks on the way (request 4, then 0x241 -> 15 v-blanks). +0x38 node, +0x3c active,
 * +0x40 score; timer +0x44. */
static int gfa_period(EaglBeh *b) {
    return b->flag ? 10 : 0x3c;
}
static int gfa_check(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (!b->flag) {
        b->score_v = 0.0f;
        return 0;
    }
    b->score_v = 100.0f;
    if (b->node) return 0;
    EaglSquadAI *q = sm->h.squad ? sm->h.squad(sm->h.u) : NULL;
    EaglNqNear nr = { sm->ag };
    EaglNqClaim claim = { &sm->claim };
    EaglNodeQuery Q;
    eagl_nodeq_reset(&Q);
    eagl_nodeq_filter(&Q, eagl_nq_claim, &claim);
    eagl_nodeq_score(&Q, eagl_nq_near, &nr, 1.0f);
    EaglNodeEnt *e = q && q->active ? eagl_nodeq_pick(&Q, &q->nav) : NULL;
    if (!e || !sm->h.move_to) return 0;
    int r = sm->h.move_to(sm->h.u, e->n->pos);
    if (r != 1) return 0;
    if (sm->h.stance) sm->h.stance(sm->h.u, 0);
    sm_post(sm, 2, NPCSM_MOVE_DONE);
    eagl_timer_start(&b->t, 15.0f, NPCSM_BEH_TIMER); /* 0x41700000 */
    if (120.0f < g_gfaa_t) {
        /* the squad's +0x64: 0x27 / 0x28 / 0x29 */
        if (q) speech(sm, q->mode);
        g_gfaa_t = 0.0f;
    }
    b->node = e;
    eagl_node_claim(&sm->claim, e);
    npcsm_log(sm, "%s: advancing to %s", b->c->name, e->n->name);
    return 0;
}
static int gfa_start(EaglBeh *b) {
    eagl_timer_start(&b->t, 60.0f, NPCSM_FAILED_START_GFAA); /* 0x42700000 */
    b->flag = 1;
    b->score_v = 100.0f;
    return 1;
}
static void gfa_stop(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    b->node = NULL;
    if (sm->h.path_reset) sm->h.path_reset(sm->h.u);
    b->flag = 0;
    b->score_v = 0.0f;
    eagl_timer_stop(&b->t);
    if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
    if (sm->h.stance) sm->h.stance(sm->h.u, 0);
}
static void gfa_msg(EaglBeh *b, int id) { /* table */
    EaglNpcSM *sm = b->sm;
    switch (id) {
        case NPCSM_MOVE_DONE:
            if (sm->h.path_reset) sm->h.path_reset(sm->h.u);
            sm_post(sm, 1, -1);
            beh_finish(b);
            return;
        case NPCSM_FIRE_DONE: eagl_timer_start(&b->t, 15.0f, NPCSM_BEH_TIMER); return;
        case NPCSM_BEH_TIMER: sm_post(sm, 4, NPCSM_FIRE_DONE); return;
        case NPCSM_FAILED_START_GFAA:
        case NPCSM_FAILED_PROGRESS:
        case NPCSM_BUMPED: beh_finish(b); return;
    }
}
static const EaglBehClass C_GFAA = { "Attack_GroupFireAndAdvance", (int)0x993d3dc5u, gf_score, gfa_period, gfa_check,
                                     gfa_start,
                                     /* / +0x24 0 */
                                     gfa_stop, gfa_msg, k_ap_no, 0, 0, 0 };

/* ---------------------------------------------------------------- the attached set (AI +0x2e14)
 * adds both with weight 1 after reading their cooldowns. The set replaces the attack set
 * in mode 4 when the archetype says UseAttachedAI, or for good once FailedTooManyBehaviors arrives.
 * Both keep +0x38 running (flag) and +0x3c the score (score_v); their maps hold only the entries below. */
static float att_score(EaglBeh *b) {
    b->c->check(b);
    return b->score_v;
}
static int att_set_score(EaglBeh *b, float v) {
    if (v == b->score_v) return 0;
    b->score_v = v;
    return 1;
}
/* CAttachedFireBehavior "Attack_AttachedFire" (+0x21c8, map) */
static int afire_check(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    float v = 0.0f;
    if (b->flag) v = 100.0f;
    /* AI */
    else if (eagl_percept_sees(sm->ag) && sm->ap.aggr > 0.2f)
        v = 50.0f;
    return att_set_score(b, v);
}
static float afire_burst(EaglBeh *b) { /* v-blanks */
    EaglNpcSM *sm = b->sm;
    const char *f = sm->ap.press < 0.33f   ? "LongBurstTime"
                    : sm->ap.press < 0.66f ? "MediumBurstTime"
                                           : "ShortBurstTime";
    /* AI +0xc (missing: 0) */
    float v = sm->h.arch_f ? sm->h.arch_f(sm->h.u, f, 0.0f) : 0.0f;
    return v * 59.94f;
}
static void afire_fire(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    sm_post(sm, 4, -1);
    sm_post(sm, 0, -1);
    sm_post(sm, 4, NPCSM_FIRE_DONE);
    sm_post(sm, 0, -1);
}
static int afire_start(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (b->flag) return 0;
    if (sm->h.stance) sm->h.stance(sm->h.u, 0); /* AI */
    sm_post(sm, 1, -1);
    eagl_timer_start(&b->t, afire_burst(b), NPCSM_BEH_TIMER);
    afire_fire(b);
    b->flag = 1;
    return 1;
}
static void afire_stop(EaglBeh *b) {
    if (HOST->act_clear) HOST->act_clear(HOST->u);
    b->flag = 0;
    eagl_timer_stop(&b->t);
}
static void afire_msg(EaglBeh *b, int id) {
    if (id == NPCSM_FIRE_DONE)
        afire_fire(b); /* 0x241 */
    else if (id == NPCSM_BEH_TIMER)
        beh_finish(b); /* 0x8a */
}
static const EaglBehClass C_ATT_FIRE = { "Attack_AttachedFire", (int)0xe6729359u, att_score, k_period60, afire_check,
                                         /* 0 */
                                         afire_start, afire_stop, afire_msg, k_ap_yes, 0, 0, 0 };
/* CAttachedDuckAndCoverBehavior "Action_AttachedDuckAndCover" (+0x221c, map) */
static int aduck_check(EaglBeh *b) {
    float v = 0.0f;
    if (b->flag) v = 100.0f;
    /* (as the original: 50, not 0.5) */
    else if (b->sm->ap.aggr <= 50.0f)
        v = 50.0f;
    return att_set_score(b, v);
}
static int aduck_start(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (b->flag) return 0;
    if (sm->h.stance) sm->h.stance(sm->h.u, 1); /* AI */
    sm_post(sm, 1, -1);
    float t = sm->ap.press * 240.0f;
    if (t <= 0.0f) t = 1.0f;
    eagl_timer_start(&b->t, t, NPCSM_DUCK_TIMER_DONE);
    b->flag = 1;
    return 1;
}
static void aduck_stop(EaglBeh *b) {
    eagl_timer_stop(&b->t);
    if (HOST->act_clear) HOST->act_clear(HOST->u);
    b->flag = 0;
}
static void aduck_msg(EaglBeh *b, int id) {
    if (id == NPCSM_DUCK_TIMER_DONE) {
        eagl_timer_stop(&b->t);
        beh_finish(b);
    }
}
static const EaglBehClass C_ATT_DUCK = { "Action_AttachedDuckAndCover",
                                         (int)0x94acd389u,
                                         att_score,
                                         k_period60,
                                         aduck_check,
                                         aduck_start,
                                         aduck_stop,
                                         aduck_msg,
                                         k_ap_yes,
                                         0,
                                         0,
                                         0 };

/* ---------------------------------------------------------------- CCallForHelpBehavior */
/* Action_CallForHelp (+0x1280; APLowHigh lists): with a target, a squad and more than 600 v-blanks
 * since any soldier's call, score 90: the CLHELP line (10) and a 1-v-blank timer to the end. +0x38 score. */
static float cfh_score(EaglBeh *b) {
    return b->score_v;
}
static int cfh_check(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    float v = 0.0f;
    /* target object +0x14 / +0x18 */
    if ((sm->ag->ti.h.agent || sm->ag->ti.h.target) && 600.0f < g_cfh_t &&
        sm->h.squad && sm->h.squad(sm->h.u))
        v = 90.0f;
    if (v == b->score_v) return 0;
    b->score_v = v;
    return 1;
}
static int cfh_start(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    npcsm_log(sm, "Call For Help Behavior triggered. Doing voice call");
    speech(sm, 10);
    g_cfh_t = 0.0f;
    eagl_timer_start(&b->t, 1.0f, NPCSM_BEH_TIMER);
    return 1;
}
static void cfh_stop(EaglBeh *b) {
    b->score_v = 0.0f;
    eagl_timer_stop(&b->t);
}
static void cfh_msg(EaglBeh *b, int id) {
    if (id == NPCSM_BEH_TIMER) {
        eagl_timer_stop(&b->t);
        beh_finish(b);
    }
}
static const EaglBehClass C_CFH = { "Action_CallForHelp",
                                    (int)0xd5153511u,
                                    cfh_score,
                                    k_period60,
                                    cfh_check,
                                    cfh_start,
                                    cfh_stop,
                                    cfh_msg,
                                    k_ap_yes,
                                    0,
                                    0,
                                    0 }; /* 1 */

/* ---------------------------------------------------------------- CCallOutPlayerLocationBehavior */
/* Action_CalloutPlayerLocation (+0x12d0; HighPriority lists): more than 600 v-blanks since any
 * callout, not speaking, player 0 within 30 m: the first PlayerLocationTrigger the player is in whose
 * PlaySoundSample is not "none", score 90; the line is that alias (character(1,
 * alias)); a OneShotAudio trigger is then spent (+0x4c = 0). +0x38 the trigger, +0x3c score, +0x40 running; timer
 * (0x8e). */
static int co_check(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    float v = 0.0f;
    if (b->flag)
        v = 100.0f;
    else if (600.0f < g_callout_t && !(sm->h.speaking && sm->h.speaking(sm->h.u))) {
        float p[3];
        if (sm->h.player_pos && sm->h.player_pos(sm->h.u, p)) {
            const float *a = sm->ag->pos;
            double x = (double)p[0] - a[0], y = (double)p[1] - a[1], z = (double)p[2] - a[2];
            if ((x * x + y * y) + z * z <= 900.0) {
                sm->co_plt = sm->h.callout_plt ? sm->h.callout_plt(sm->h.u, &sm->co_alias) : -1;
                if (sm->co_plt >= 0) v = 90.0f;
            }
        }
    }
    if (v == b->score_v) return 0;
    b->score_v = v;
    return 1;
}
static int co_start(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    b->flag = 1;
    b->score_v = 100.0f;
    eagl_timer_start(&b->t, 1.0f, NPCSM_TIMER_8E);
    npcsm_log(sm, "Call Out Player Location Behavior triggered. Doing voice call");
    if (sm->co_plt >= 0) {
        if (sm->h.say_alias) sm->h.say_alias(sm->h.u, sm->co_alias);
        g_callout_t = 0.0f;
        /* OneShotAudio -> +0x4c = 0 */
        if (sm->h.callout_spent) sm->h.callout_spent(sm->h.u, sm->co_plt);
        sm->co_plt = -1;
    }
    return 1;
}
static void co_stop(EaglBeh *b) {
    b->flag = 0;
    b->score_v = 0.0f;
    b->sm->co_plt = -1;
    eagl_timer_stop(&b->t);
}
static void co_msg(EaglBeh *b, int id) {
    if (id == NPCSM_TIMER_8E) beh_finish(b);
}
static const EaglBehClass C_CALLOUT = { "Action_CalloutPlayerLocation",
                                        (int)0xe156f5bdu,
                                        cfh_score,
                                        k_period60,
                                        co_check,
                                        co_start,
                                        co_stop,
                                        co_msg,
                                        k_ap_yes,
                                        0,
                                        0,
                                        0 }; /* +0x3c */

/* ---------------------------------------------------------------- CHideAndCampBehavior */
/* Attack_HideAndCamp (+0x1d34; APLowHigh lists): a target within 15 m: take a covered node (not
 * toward the target, cover from its slot, the spacing scorer) and camp there; score (1 - d2 / 225) x 50 + (1 - health /
 * HitPoints) x 50. While camping a target beyond 5 m forces Attack_Berserk (in no list: the choice falls through).
 * +0x38 node, +0x3c moving, +0x54 score, +0x58 running, +0x5c phase (0 moving, 1 camping, 2 stopped); timer 30 (0x8a).
 */
static float hc_score(EaglBeh *b) {
    return b->score_v;
}
static EaglNodeEnt *hc_query(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    EaglSquadAI *q = sm->h.squad ? sm->h.squad(sm->h.u) : NULL;
    float t[3];
    if (!eagl_percept_last_known(sm->ag, t)) memset(t, 0, sizeof(t));
    float sa = sm->h.arch_f ? sm->h.arch_f(sm->h.u, "SpacingArea", 0.0f) : 0.0f;
    EaglNqSpacing sp = { sm->ag, sa * sa };
    EaglNqClaim claim = { &sm->claim };
    EaglNqToward tw;
    memcpy(tw.me, sm->ag->pos, 12);
    memcpy(tw.target, t, 12);
    EaglNqCover cov = { sm->ag->ti.idx };
    EaglNodeQuery Q;
    eagl_nodeq_reset(&Q);
    eagl_nodeq_filter(&Q, eagl_nq_not_toward, &tw);
    eagl_nodeq_filter(&Q, eagl_nq_claim, &claim);
    eagl_nodeq_filter(&Q, eagl_nq_cover, &cov);
    eagl_nodeq_score(&Q, eagl_nq_spacing, &sp, 1.0f);
    if (!b->moving) {
        if (sm->cur == b) return NULL;
    } /* AI */
    else if (b->node && eagl_nodeq_passes(&Q, b->node))
        return NULL;
    return q && q->active ? eagl_nodeq_pick(&Q, &q->nav) : NULL;
}
static int hc_start(EaglBeh *b);
static void hc_stop(EaglBeh *b);
static int hc_check(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (!b->flag) {
        if (eagl_percept_has_target(sm->ag)) {
            double d = eagl_percept_d2_xy(sm->ag); /* (the float stored; d stays unrounded) */
            float df = (float)d;
            if (d <= 225.0) { /* (a NaN skips) */
                b->node = hc_query(b);
                if (b->node) {
                    float s = (1.0f - df * 0.0044444446f) * 50.0f;
                    b->score_v = s;
                    float hp = sm->h.health ? sm->h.health(sm->h.u) : 0.0f;           /* AI (rounded to float) */
                    int H = sm->h.arch_i ? sm->h.arch_i(sm->h.u, "HitPoints", 0) : 0;
                    b->score_v = (float)((1.0 - (double)hp / (double)H) * (double)50.0f + (double)s); /* x87 */
                    return 1;
                }
            }
        }
        b->score_v = 0.0f;
        return 0;
    }
    if (b->phase == 1 && 225.0 < eagl_percept_d2_xy(sm->ag)) {
        b->score_v = 0.0f;
        return 1;
    }
    EaglNodeEnt *e = hc_query(b);
    if (!e) {
        b->score_v = 100.0f;
        return 0;
    }
    if (b->phase == 1) {
        /* Attack_Berserk */
        if (25.0 < eagl_percept_d2_xy(sm->ag)) sm->forced = (int)0x51f6274au;
        b->score_v = 0.0f;
        return 1;
    }
    if (b->phase == 0 || b->phase == 2) {
        if (b->moving) {
            hc_stop(b);
            b->node = e;
            if (!hc_start(b)) {
                b->score_v = 0.0f;
                return 1;
            }
        } else
            b->node = e;
    }
    b->score_v = 100.0f;
    return 0;
}
static void hc_arrive(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (sm->h.path_reset) sm->h.path_reset(sm->h.u);
    b->moving = 0;
    int c = b->node && eagl_node_cover(b->node, 0, sm->ag->ti.idx, 0) == 2;
    if (sm->h.stance) sm->h.stance(sm->h.u, c ? 1 : 0);
    sm_post(sm, 1, -1);
    eagl_timer_start(&b->t, 30.0f, NPCSM_BEH_TIMER);
    b->phase = 1;
    npcsm_log(sm, "%s: camping at %s", b->c->name, b->node ? b->node->n->name : "-");
}
static int hc_start(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (b->flag || !b->node || !sm->h.move_to) return 0;
    int r = sm->h.move_to(sm->h.u, b->node->n->pos);
    if (r == -1) return 0;
    eagl_node_claim(&sm->claim, b->node);
    if (r == 1) {
        if (sm->h.stance) sm->h.stance(sm->h.u, 0);
        sm_post(sm, 2, NPCSM_MOVE_DONE);
        sm_post(sm, 0, -1);
        b->moving = 1;
        b->phase = 0;
        b->flag = 1;
        npcsm_log(sm, "%s: to node %s", b->c->name, b->node->n->name);
        return 1;
    }
    hc_arrive(b);
    b->flag = 1;
    return 1;
}
static void hc_stop(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (sm->h.path_reset) sm->h.path_reset(sm->h.u);
    if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
    eagl_timer_stop(&b->t);
    b->flag = 0;
    b->phase = 2;
    b->moving = 0;
}
static void hc_msg(EaglBeh *b, int id) { /* table */
    if (id == NPCSM_MOVE_DONE)
        hc_arrive(b);
    else if (id == NPCSM_BEH_TIMER) {
        b->moving = 1;
        eagl_timer_stop(&b->t);
    }
}
static const EaglBehClass C_HIDECAMP = {
    "Attack_HideAndCamp", (int)0xa6acd188u, hc_score, k_period60, hc_check, hc_start, hc_stop, hc_msg, k_ap_yes, 0, 0, 0
};

/* ---------------------------------------------------------------- the grenade and RPG behaviours.
 * Shared timer (g_gren_t below: v-blanks since the last grenade warning line,
 * from the script's AI step; zeroed with the live-grenade list at the AI's level start) */
static void ap_add(EaglApState *a, float d, float k) { /* on +0x14 */
    a->aggr = d * k + a->aggr;
    if (a->aggr > 1.0f)
        a->aggr = 1.0f;
    else if (a->aggr < 0.0f)
        a->aggr = 0.0f;
    if (a->press > 1.0f)
        a->press = 1.0f;
    else if (!(a->press > 0.0f) && a->press != 0.0f)
        a->press = 0.0f;
}
/* (k - min(d2, k)) x inv x 99 + 1, d2 from the AI's position to the node (the x87 value is
 * compared, the float kept) */
static float node_near_score(EaglBeh *b, const EaglNodeEnt *e, float k, float inv) {
    double d2 = dist2_x87(b->sm->ag->pos, e->n->pos);
    float m = (double)k > d2 ? (float)d2 : k;
    return (float)((((double)k - (double)m) * (double)inv) * 99.0 + 1.0);
}
/* the throw's arc from 1 m above `from`: under a 10-degree climb (tan 0.17628) over 0.7 of the
 * flat distance, its apex clear of the world both ways (the thrower's collidable off); the throw's power
 * (the climb x 5.7604) or -1 */
static double gr_arc(EaglNpcSM *sm, const float t[3], const float s[3]) {
    float dz = t[2] - s[2], dy = t[1] - s[1], dx = t[0] - s[0];
    float l = (float)sqrt(((double)dz * dz + (double)dy * dy) + (double)dx * dx);
    if (l != 0.0f) {
        float k = 1.0f / l;
        dx = k * dx;
        dy = dy * k;
    }
    double fx = (double)s[0] - t[0], fy = (double)s[1] - t[1];
    float h = (float)(sqrt(fx * fx + fy * fy) * (double)0.699999988079071f);
    float zs = s[2] + 1.0f;
    float rise = t[2] - zs, up = h * 0.1762794554233551f;
    /* (a NaN goes on) */
    if (rise >= up) return -1.0;
    float tt = (float)sqrt((double)h * h / ((double)up - rise) * (double)0.0013638375094160438f);
    float vz = tt * 0.1762794554233551f;
    float k = vz * 366.6125793457031f;
    k = k * tt;
    float a0[3] = { s[0], s[1], zs };
    float ap[3] = { dx * k + s[0], dy * k + s[1], vz * vz * 183.30628967285156f + zs };
    float f;
    if (sm->h.ray21 && sm->h.ray21(sm->h.u, a0, ap, &f)) return -1.0;
    if (sm->h.ray21 && sm->h.ray21(sm->h.u, ap, t, &f)) return -1.0;
    return (double)vz * (double)5.760368347167969f;
}
static float slot_r(EaglNpcSM *sm, const char *slot) {
    return sm->h.slot_radius ? sm->h.slot_radius(sm->h.u, slot) : 0.0f;
}
static void head_flags(EaglNpcSM *sm, int on) { /* +0xa94 / +0xd1c alone */
    force_aim(sm, on);
    if (sm->h.head_track) sm->h.head_track(sm->h.u, on);
}

/* GrenadeBehavior: Attack_Grenade (+0x1700). Take a covered node from which
 * the arc reaches the target's last known position, between the grenade's BlastRadius and MaxGrenadeThrowDistance from
 * it, with no friend within the radius of it; there throw (request 6 -> action state 5, GrenadeThrow). The animation's
 * c80a (0xfe) puts the grenade in the hand, its c804 (0xce) throws it at the arc's power, the entry's end (token 0x241)
 * finishes. +0x38 score, +0x3c node, +0x40 moving, +0x41 thrown (the cooldown is due). */
/* (+0x10 target, +0x20 AI) */
typedef struct {
    EaglNpcSM *sm;
    float t[3];
} NqThrow;
static int nq_throw(const void *ctx, const EaglNodeEnt *e) {
    const NqThrow *c = ctx;
    return gr_arc(c->sm, c->t, e->n->pos) != -1.0; /* (a NaN passes) */
}
static float gr_score(EaglBeh *b) {
    return b->score_v;
}
static int gr_throw(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    /* AI */
    float t[3];
    if (!eagl_percept_last_known(sm->ag, t)) memset(t, 0, sizeof(t));
    if (!b->node || gr_arc(sm, t, b->node->n->pos) == -1.0) return 0;
    sm_post(sm, 6, NPCSM_FIRE_DONE); /* GrenadeThrow, token 0x241 */
    speech(sm, 0xb);                 /* GRNADE */
    npcsm_log(sm, "Attack_Grenade: throwing from %s", b->node->n->name);
    return 1;
}
static int gr_start(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (sm->h.stance) sm->h.stance(sm->h.u, 0);
    if (!b->node || !sm->h.move_to_ex) return 0;
    int r = sm->h.move_to_ex(sm->h.u, b->node->n->pos, 0, -1.0f, 0);
    if (r == -1) return 0;
    eagl_node_claim(&sm->claim, b->node); /* AI */
    if (r == 1) {
        sm_post(sm, 2, NPCSM_MOVE_DONE);
        sm_post(sm, 0, -1);
        b->moving = 1;
        npcsm_log(sm, "Attack_Grenade: to node %s", b->node->n->name);
        return 1;
    }
    sm_post(sm, 1, -1);
    return gr_throw(b);
}
static void gr_stop(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (sm->h.grenade_hand) sm->h.grenade_hand(sm->h.u, 0, 0);
    if (sm->h.path_reset) sm->h.path_reset(sm->h.u);
    if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
    b->moving = 0;
}
static int gr_check(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    float r = slot_r(sm, "GrenadeSlot");
    float t[3];
    if (!eagl_percept_last_known(sm->ag, t)) memset(t, 0, sizeof(t));
    float v = 0.0f;
    if (sm->h.friend_near && sm->h.friend_near(sm->h.u, t, r)) goto done; /* a friend within the blast */
    {
        float mx = sm->h.max_throw ? sm->h.max_throw(sm->h.u) : 15.0f;
        EaglSquadAI *q = sm->h.squad ? sm->h.squad(sm->h.u) : NULL;
        EaglNodeQuery Q;
        eagl_nodeq_reset(&Q);
        EaglNqRange range = { { t[0], t[1], t[2] }, r * r, mx * mx };
        EaglNqCoverAny cov = { sm->ag->ti.idx, 0 };                   /* {slot, 0} */
        NqThrow th = { sm, { t[0], t[1], t[2] } };
        EaglNqClaim claim = { &sm->claim };
        EaglNqToward tw;
        memcpy(tw.me, sm->ag->pos, 12);
        memcpy(tw.target, t, 12);
        float sa = sm->h.arch_f ? sm->h.arch_f(sm->h.u, "SpacingArea", 0.0f) : 0.0f;
        EaglNqSpacing sp = { sm->ag, sa * sa };
        eagl_nodeq_filter(&Q, eagl_nq_not_toward, &tw);
        eagl_nodeq_filter(&Q, eagl_nq_claim, &claim);
        eagl_nodeq_filter(&Q, eagl_nq_cover_any, &cov);
        eagl_nodeq_filter(&Q, eagl_nq_range, &range);
        eagl_nodeq_filter(&Q, nq_throw, &th);
        eagl_nodeq_score(&Q, eagl_nq_spacing, &sp, 1.0f);
        if (!b->moving) {
            if (sm->cur == b) return 0;
        } /* AI */
        else if (b->node && eagl_nodeq_passes(&Q, b->node))
            return 0;
        EaglNodeEnt *e = q && q->active ? eagl_nodeq_pick(&Q, &q->nav) : NULL; /* AI */
        if (e) {
            v = node_near_score(b, e, 900.0f, 0.0011111111380159855f);
            if (b->moving) {
                gr_stop(b);
                b->node = e;
                if (gr_start(b)) {
                    b->score_v = node_near_score(b, b->node, 900.0f, 0.0011111111380159855f);
                    return 0;
                }
                b->score_v = 0.0f;
                return 1;
            }
            b->node = e;
        }
    }
done:
    /* (a NaN counts as a change) */
    if (v == b->score_v) return 0;
    b->score_v = v;
    return 1;
}
static void gr_msg(EaglBeh *b, int id) { /* table */
    EaglNpcSM *sm = b->sm;
    switch (id) {
        case NPCSM_MOVE_DONE:
            b->moving = 0;
            if (sm->h.path_reset) sm->h.path_reset(sm->h.u);
            if (!gr_throw(b)) beh_finish(b);
            return;
        /* 0xfe */
        case NPCSM_GRENADE_HAND:
            if (sm->h.grenade_hand) sm->h.grenade_hand(sm->h.u, 1, sm->fire_value);
            return;
        case NPCSM_WEAPON_FIRE: { /* 0xce */
            float t[3];
            if (!eagl_percept_last_known(sm->ag, t)) memset(t, 0, sizeof(t));
            /* + the NPCMutator's offset */
            {
                float o[3];
                if (sm->h.mut_offset && sm->h.mut_offset(sm->h.u, o)) {
                    t[0] = o[0] + t[0];
                    t[1] = o[1] + t[1];
                    t[2] = o[2] + t[2];
                }
            }
            double pw = b->node ? gr_arc(sm, t, b->node->n->pos) : -1.0;
            /* AI */
            ap_add(&sm->ap, sm->ap.grenade_aggr, 1.0f);
            if (sm->h.fire_power) sm->h.fire_power(sm->h.u, (float)pw);
            b->fired = 1;
            npcsm_log(sm, "Attack_Grenade: released at power %.4f", (float)pw);
            return;
        }
        case NPCSM_FIRE_DONE: /* 0x241 */
            if (sm->h.grenade_hand) sm->h.grenade_hand(sm->h.u, 0, 0);
            beh_finish(b);
            return;
        case NPCSM_FAILED_PROGRESS:
        case NPCSM_BUMPED: beh_finish(b); return;
    }
}
static int gr_takes(EaglBeh *b, int kind) {
    (void)b;
    return kind == 1 || kind == 6;
}
static int gr_ap(EaglBeh *b, int code) {
    (void)b;
    return code == 4;
}
static void gr_cool(EaglBeh *b) {
    if (b->fired) {
        b->cool = b->cool_dur;
        b->fired = 0;
    }
}
static const EaglBehClass C_GRENADE = { "Attack_Grenade", (int)0x9187ce12u, gr_score, k_period60, gr_check, gr_start,
                                        gr_stop,          gr_msg,           gr_ap,    0,          0,        0,
                                        gr_takes,         gr_cool };

/* CGrenadeResponseBehavior: Action_GrenadeResponse (+0x1fd4), sub 1, and
 * CGrenadeDiveBehavior (the same table): Action_GrenadeDive (+0x2150), sub 2. A live grenade
 * not thrown by its own team lands within its BlastRadius: the response waits for it to settle, the dive picks the
 * direction 3 m away that ends farthest from it. Start: the GRENADE warning (line 0xc, at most every 300 v-blanks),
 * then the dive (request 0x25 with the direction, token 0xc2) or a timer of 1..30 v-blanks (0x8a): the head turns to
 * the grenade (standing poses) or the character dives in place. Running, it scores 100 while the grenade is within its
 * radius. +0x3c score, +0x54 the grenade, +0x58 running, +0x59 diving, +0x70 / +0x74 the dive's direction / found. */
static float grr_score(EaglBeh *b) {
    return b->score_v;
}
static int grr_period(EaglBeh *b) {
    (void)b;
    return 10;
}
/* +0x54 (the observer drops it) */
static int grr_gren(EaglBeh *b, float g[3], float v[3], float *r) {
    EaglNpcSM *sm = b->sm;
    int team;
    if (!b->gren || !sm->h.grenade_get || !sm->h.grenade_get(sm->h.u, b->gren, g, v, r, &team)) {
        b->gren = 0;
        return 0;
    }
    return 1;
}
/* x87: (x^2 + y^2) + z^2 */
static double length_x87(const float v[3]) {
    double x = v[0], y = v[1], z = v[2];
    return sqrt((x * x + y * y) + z * z);
}
static int grr_takes_it(EaglBeh *b, const float g[3], const float v[3]) {
    EaglNpcSM *sm = b->sm;
    if (b->c->sub == 1) return 0.02500000037252903 > length_x87(v); /* settled */
    /* still moving fast is no reason; else the four 3 m points on the network and the farthest from
     * the grenade, if farther than where it stands; else in place when settled */
    if (!(0.10000000149011612 > length_x87(v))) return 0;
    static const int DIR[4] = { 0, 4, 2, 6 };
    const EaglAgent *a = sm->ag;
    float d[4];
    for (int k = 0; k < 4; k++) {
        const float *ax = (DIR[k] == 0 || DIR[k] == 4) ? a->fwd : a->right; /* AI +0x70 / +0x60 */
        float m = (DIR[k] == 0 || DIR[k] == 2) ? 3.0f : -3.0f;
        float p[3] = { ax[0] * m + a->pos[0], ax[1] * m + a->pos[1], ax[2] * m + a->pos[2] };
        d[k] = sm->h.nav_point_ok && sm->h.nav_point_ok(sm->h.u, p) ? (float)dist2_x87(g, p) : 0.0f;
    }
    float best = (float)dist2_x87(g, a->pos);
    b->dive_ok = 0;
    if (d[0] > best) {
        best = d[0];
        b->dive_ok = 1;
        b->dive_dir = 0;
    }
    if (d[1] > best) {
        best = d[1];
        b->dive_ok = 1;
        b->dive_dir = 4;
    }
    if (d[2] > best) {
        best = d[2];
        b->dive_ok = 1;
        b->dive_dir = 2;
    }
    if (d[3] > best) {
        b->dive_ok = 1;
        b->dive_dir = 6;
    }
    if (b->dive_ok) return 1;
    return 0.02500000037252903 > length_x87(v);
}
static int grr_check(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    float g[3], v[3], r;
    if (!b->flag) {
        int n = sm->h.grenade_count ? sm->h.grenade_count(sm->h.u) : 0;
        for (int i = 0; i < n; i++) {
            int id = sm->h.grenade_at(sm->h.u, i), team;
            if (!id || !sm->h.grenade_get(sm->h.u, id, g, v, &r, &team)) continue;
            if (team >= 0 && team == sm->ag->team) continue;
            /* AI +0x10 (rounded to float) */
            float d2 = (float)dist2_x87(sm->ag->pos, g);
            if ((double)r * (double)r > (double)d2 && grr_takes_it(b, g, v)) { /* twice, x87 */
                b->gren = id;
                b->score_v = 100.0f;
                return 1;
            }
        }
        return 0;
    }
    if (b->diving) {
        b->score_v = 100.0f;
        return 0;
    }
    if (grr_gren(b, g, v, &r)) {
        float d2 = (float)dist2_x87(sm->ag->pos, g);
        if ((double)r * (double)r > (double)d2) {
            b->score_v = 100.0f;
            if (sm->h.head_point) sm->h.head_point(sm->h.u, g); /* character +0xaa0 */
            return 0;
        }
    }
    b->score_v = 0.0f;
    return 1;
}
static void grr_timer(EaglBeh *b) {
    eagl_timer_start(&b->t, frand(b->sm, 1.0f, 30.0f), NPCSM_BEH_TIMER);
}
static void grr_go(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (b->c->sub == 2 && b->gren && b->dive_ok) {
        force_aim(sm, 0);                          /* +0xa94 = 0 */
        if (sm->h.act_post) sm->h.act_post(sm->h.u, 0x25, NPCSM_DIVE_DONE, 1, b->dive_dir);
        b->diving = 1;
        npcsm_log(sm, "Action_GrenadeDive: diving %s",
                  b->dive_dir == 0   ? "Forward"
                  : b->dive_dir == 4 ? "Backward"
                  : b->dive_dir == 2 ? "Right"
                                     : "Left");
        return;
    }
    grr_timer(b);
}
static int grr_start(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (g_gren_t > 300.0f) {
        speech(sm, 0xc);
        g_gren_t = 0.0f;
    } /* GRENADE */
    grr_go(b);
    b->flag = 1;
    return 1;
}
static void grr_stop(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (b->c->sub == 2) b->dive_ok = 0;
    b->flag = 0;
    b->diving = 0;
    b->gren = 0;
    b->score_v = 0.0f;
    eagl_timer_stop(&b->t);
    if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
    if (sm->h.head_hold) sm->h.head_hold(sm->h.u, 0, 0); /* +0xab0 = 0 */
    head_flags(sm, 1);                                   /* +0xa94 = 1, +0xd1c = 1 */
}
static void grr_msg(EaglBeh *b, int id) { /* table */
    EaglNpcSM *sm = b->sm;
    if (id == NPCSM_DIVE_DONE) {
        b->diving = 0;
        beh_finish(b);
        return;
    }
    if (id != NPCSM_BEH_TIMER) return;
    float g[3], v[3], r;
    if (!grr_gren(b, g, v, &r)) return;
    int st = sm->h.anim_state ? sm->h.anim_state(sm->h.u) : 0; /* character +0x320 */
    if (2 < st && (st < 5 || st == 8)) {
        if (sm->h.head_point) sm->h.head_point(sm->h.u, g);
        if (sm->h.head_hold) sm->h.head_hold(sm->h.u, 1, 1); /* +0xab0 = 1 */
        if (sm->h.stance) sm->h.stance(sm->h.u, 5);
        sm_post(sm, 1, -1);
        npcsm_log(sm, "%s: watching the grenade", b->c->name);
        return;
    }
    head_flags(sm, 0); /* +0xa94 = 0, +0xd1c = 0 */
    if (sm->h.stance) sm->h.stance(sm->h.u, 0);
    if (sm->h.act_post) sm->h.act_post(sm->h.u, 0x25, -1, 1, 8); /* GrenadeDive InPlace */
    npcsm_log(sm, "%s: diving in place", b->c->name);
}
static const EaglBehClass C_GREN_RESP = { "Action_GrenadeResponse",
                                          0x49978d5a,
                                          grr_score,
                                          grr_period,
                                          grr_check,
                                          grr_start,
                                          grr_stop,
                                          grr_msg,
                                          k_ap_no,
                                          0,
                                          0,
                                          1 }; /* 0 */
static const EaglBehClass C_GREN_DIVE = {
    "Action_GrenadeDive", 0x6bf229f1, grr_score, grr_period, grr_check, grr_start, grr_stop, grr_msg, k_ap_no, 0, 0, 2
};

/* CRPGChargeBehavior: Attack_RPG_ChargePlayer (+0x15b0). With a target seen
 * beyond MeleePistolWhipRange and within 1.15 x the rocket's BlastRadius: run at it (FinalDestination its position led
 * by its forward axis x 1, refreshed by its velocity x 1: mode 2), until the move ends. The shots are CAttackState's
 * (0). Its score runs the check first. +0x38 score, +0x3c moving. */
static int rc_check(EaglBeh *b);
static float rc_score(EaglBeh *b) {
    rc_check(b);
    return b->score_v;
}
static int rc_check(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    float v = 0.0f;
    if (eagl_percept_has_target(sm->ag)) {
        float w = sm->h.arch_f ? sm->h.arch_f(sm->h.u, "MeleePistolWhipRange", 0.0f) : 0.0f;
        float d2 = eagl_percept_dist2(sm->ag);                                                    /* (rounded to float) */
        float R = (float)((double)slot_r(sm, "WeaponSlot1") * (double)1.149999976158142f);
        if (!((double)d2 < (double)w * w) && R * R > d2 && eagl_percept_sees(sm->ag)) v = 100.0f; /* x87; SSE */
    }
    if (v == b->score_v) return 0;
    b->score_v = v;
    return 1;
}
static int rc_start(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (b->moving || !sm->h.move_to_ex) return 0;
    /* AI */
    float p[3];
    if (!eagl_percept_led(sm->ag, 1.0f, p)) memset(p, 0, sizeof(p));
    /* +0x894 = 1 */
    int r = sm->h.move_to_ex(sm->h.u, p, 2, 1.0f, 1);
    if (r != 1) return 0;
    if (sm->h.stance) sm->h.stance(sm->h.u, 0);
    sm_post(sm, 2, NPCSM_MOVE_DONE);
    sm_post(sm, 0, -1);
    b->moving = 1;
    npcsm_log(sm, "Attack_RPG_ChargePlayer: charging (%.2f %.2f %.2f)", p[0], p[1], p[2]);
    return 1;
}
static void rc_stop(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (sm->h.path_reset) sm->h.path_reset(sm->h.u);
    if (sm->h.stance) sm->h.stance(sm->h.u, 0);
    if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
    b->moving = 0;
}
static void rc_msg(EaglBeh *b, int id) { /* table */
    if (id == NPCSM_MOVE_DONE || id == NPCSM_FAILED_PROGRESS || id == NPCSM_BUMPED) beh_finish(b);
}
static const EaglBehClass C_RPG_CHARGE = { "Attack_RPG_ChargePlayer",
                                           (int)0xde395607u,
                                           rc_score,
                                           k_period60,
                                           rc_check,
                                           rc_start,
                                           rc_stop,
                                           rc_msg,
                                           k_ap_no,
                                           0,
                                           0,
                                           0 }; /* 0 */

/* CRPGMoveThenFireOnceBehavior: Attack_RPG_MoveTo_FireOnce (+0x156c). Take a
 * node farther than 1.15 x the rocket's BlastRadius from the target (not toward it, cover from either stance, scored by
 * distance against 2 x the radius), then fire once (request 4, token 0x241) when the target is beyond the radius and
 * nothing within the radius is in the way from 1.5 m above the character; the 0xce shots are CAttackState's.
 * +0x38 node, +0x3c score, +0x40 moving, +0x41 fired (the cooldown is due). */
static float rm_score(EaglBeh *b) {
    return b->score_v;
}
static int rm_period(EaglBeh *b) {
    return b->moving ? 10 : 0x3c;
}
static int rm_fire_ok(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    float p[3] = { 0, 0, 0 };
    if (sm->h.char_pos) sm->h.char_pos(sm->h.u, p);
    p[2] = p[2] + 1.5f;
    /* AI */
    float t[3];
    if (!eagl_percept_aim_pos(sm->ag, t)) memset(t, 0, sizeof(t));
    float r = slot_r(sm, "WeaponSlot1");
    if (!(dist2_x87(t, p) > (double)r * r)) return 0; /* x87 */
    float f;
    if (sm->h.ray21 && sm->h.ray21(sm->h.u, p, t, &f)) {
        float q[3] = { ((1.0f - f) * p[0] + f * t[0]) - p[0], ((1.0f - f) * p[1] + f * t[1]) - p[1],
                       ((1.0f - f) * p[2] + f * t[2]) - p[2] };
        float l = (float)sqrt(((double)q[2] * q[2] + (double)q[1] * q[1]) + (double)q[0] * q[0]);
        /* something in the way within r */
        if (l < r) return 0;
    }
    return 1;
}
static int rm_fire(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (!rm_fire_ok(b)) return 0;
    sm_post(sm, 4, NPCSM_FIRE_DONE);
    sm_post(sm, 0, -1);
    b->fired = 1;
    npcsm_log(sm, "Attack_RPG_MoveTo_FireOnce: firing");
    return 1;
}
static int rm_start(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (!b->node || !sm->h.move_to_ex) return 0;
    int r = sm->h.move_to_ex(sm->h.u, b->node->n->pos, 0, -1.0f, 1);
    if (r == -1) return 0;
    eagl_node_claim(&sm->claim, b->node);
    speech(sm, 0x10);
    /* with {slot, both 1} */
    int slot = sm->ag->ti.idx;
    int c0 = eagl_node_cover(b->node, 0, slot, 0) == 2, c1 = eagl_node_cover(b->node, 1, slot, 0) == 2;
    if (sm->h.stance) sm->h.stance(sm->h.u, c0 ? 0 : 1);
    if (r == 1) {
        b->moving = 1;
        sm_post(sm, 2, NPCSM_MOVE_DONE);
        sm_post(sm, 0, -1);
        npcsm_log(sm, "Attack_RPG_MoveTo_FireOnce: to node %s", b->node->n->name);
        return 1;
    }
    if (c0 && c1 && sm->h.stance) sm->h.stance(sm->h.u, 5);
    sm_post(sm, 1, -1);
    return rm_fire(b);
}
static void rm_stop(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (sm->h.path_reset) sm->h.path_reset(sm->h.u);
    b->node = NULL;
    b->moving = 0;
    if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
    if (sm->h.stance) sm->h.stance(sm->h.u, 0);
}
static int rm_check(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    float r = slot_r(sm, "WeaponSlot1");
    float t[3];
    if (!eagl_percept_last_known(sm->ag, t)) memset(t, 0, sizeof(t));
    float fr = (float)((double)r * (double)1.149999976158142f);
    EaglNqFar far = { { t[0], t[1], t[2] }, fr * fr };
    EaglNqToward tw;
    memcpy(tw.me, sm->ag->pos, 12);
    memcpy(tw.target, t, 12);
    EaglNqClaim claim = { &sm->claim };
    EaglNqCoverAny cov = { sm->ag->ti.idx, 1 }; /* {slot, 1} */
    EaglNqPrefRange pr = { { t[0], t[1], t[2] }, (float)((double)r + (double)r) };
    EaglNodeQuery Q;
    eagl_nodeq_reset(&Q);
    eagl_nodeq_filter(&Q, eagl_nq_far, &far);
    eagl_nodeq_filter(&Q, eagl_nq_not_toward, &tw);
    eagl_nodeq_filter(&Q, eagl_nq_claim, &claim);
    eagl_nodeq_filter(&Q, eagl_nq_cover_any, &cov);
    eagl_nodeq_score(&Q, eagl_nq_pref_range, &pr, 1.0f);
    if (!b->moving) {
        if (sm->cur == b) return 0;
    } else if (b->node && eagl_nodeq_passes(&Q, b->node))
        return 0;
    EaglSquadAI *q = sm->h.squad ? sm->h.squad(sm->h.u) : NULL;
    EaglNodeEnt *e = q && q->active ? eagl_nodeq_pick(&Q, &q->nav) : NULL;
    float v = 0.0f;
    if (e) {
        v = node_near_score(b, e, 225.0f, 0.004444444552063942f);
        if (b->moving) {
            npcsm_log(sm, "Restarting MoveThenFire Behavior based on better position");
            rm_stop(b);
            b->node = e;
            if (rm_start(b)) {
                b->score_v = node_near_score(b, b->node, 225.0f, 0.004444444552063942f);
                return 0;
            }
            b->score_v = 0.0f;
            return 1;
        }
        b->node = e;
    }
    if (v == b->score_v) return 0;
    b->score_v = v;
    return 1;
}
static void rm_msg(EaglBeh *b, int id) { /* table */
    EaglNpcSM *sm = b->sm;
    switch (id) {
        case NPCSM_MOVE_DONE:
            if (sm->h.path_reset) sm->h.path_reset(sm->h.u);
            b->moving = 0;
            if (!rm_fire(b)) beh_finish(b);
            return;
        case NPCSM_FIRE_DONE:
        case NPCSM_FAILED_PROGRESS:
        case NPCSM_BUMPED: beh_finish(b); return;
    }
}
static int rm_ap(EaglBeh *b, int code) {
    (void)b;
    return code == 4;
}
static void rm_cool(EaglBeh *b) {
    if (b->fired) {
        b->cool = b->cool_dur;
        b->fired = 0;
    }
}
static const EaglBehClass C_RPG_MTF = { "Attack_RPG_MoveTo_FireOnce",
                                        0x0b2d720d,
                                        rm_score,
                                        rm_period,
                                        rm_check,
                                        rm_start,
                                        rm_stop,
                                        rm_msg,
                                        rm_ap,
                                        0,
                                        0,
                                        0,
                                        NULL,
                                        rm_cool }; /* 0 */

/* ---------------------------------------------------------------- the meat-shield captors. Shared by every AI: the
 * one-at-a-time lock and the cool-down (v-blanks; the original counts it down) */
static uint8_t g_ms_lock;
static float g_ms_cool;
void eagl_npcsm_meat_step(float vb) {
    g_ms_cool -= vb;
    if (g_ms_cool < 0.0f) g_ms_cool = 0.0f;
}
static void ms_link(EaglNpcSM *sm, EaglNpcSM *other, int release);
static void ms_detach(EaglNpcSM *sm);
/* +0xd1c / +0xa94 */
static void own_flags(EaglNpcSM *sm, int on) {
    if (sm->h.ms_flags) sm->h.ms_flags(sm->h.u, on);
}
static int ms_linked(const EaglNpcSM *sm) {
    return sm->ms_link != NULL;
} /* +0x33e8 not 0 / 0x14 */
/* the hostage's grab spot: its position plus its forward x -0.75 (behind it) */
static void ms_spot(const EaglNpcSM *h, float out[3]) {
    for (int k = 0; k < 3; k++) out[k] = h->ag->pos[k] + h->ag->fwd[k] * -0.75f;
}

/* CUseMeatShieldBehavior (CSA_UseMeatShield, +0x1bf0, table; in the Veteran / Elite
 * BehaviorFiles' APHighMed / APHighHigh lists). +0x3c (flag) the approach / grab running, +0x54 (ms_cand) the hostage
 */
static float msu_score(EaglBeh *b) {
    if (b->flag && !b->sm->ms_cand) b->score_v = 0.0f;
    return b->score_v;
}
static int msu_period(EaglBeh *b) {
    (void)b;
    return 0x14;
}
static int msu_check(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (b->flag) {
        if (sm->ms_cand) {
            b->score_v = 100.0f;
            return 0;
        }
        b->score_v = 0.0f;
        return 1;
    }
    if (g_ms_lock || 0.0f < g_ms_cool) {
        b->score_v = 0.0f;
        return 0;
    }
    float best = 100000.0f;
    sm->ms_cand = NULL;
    if (eagl_percept_has_target(sm->ag) && eagl_percept_d2(sm->ag) <= 400.0) { /* (x87) */
        const EaglAgent *t = sm->ag->ti.h.agent;
        /* a target that is not a player (0): only with two or more entries in the encounter's table (+0x560) */
        if ((t && ms_is_player(sm, t)) || (sm->ag->enc && 2 <= sm->ag->enc->used)) {
            for (EaglAgent *p = eagl_percept_agents(); p; p = p->next) {
                if (p == sm->ag) continue;
                /* (NPC AIs) */
                EaglNpcSM *o = ms_sm_of(sm, p);
                if (!o || o->ms_link || o->ms_partner) continue;                           /* +0xd00 */
                if (!o->h.arch_i || !o->h.arch_i(o->h.u, "IsMeatshieldable", 0)) continue;
                if (!(0.0f < (o->h.health ? o->h.health(o->h.u) : 0.0f)) || p->mode != 4) continue;
                float d2 = dist2_x87_stored(sm->ag->pos, p->pos);
                if (d2 <= best) {
                    sm->ms_cand = o;
                    best = d2;
                }
            }
        }
    }
    float v = 0.0f;
    if (sm->ms_cand) {
        if (64.0f <= best) best = 64.0f;
        v = (64.0f - best) * 0.015625f * 100.0f;
    }
    b->score_v = v;
    return 0.0f < v;
}
static void msu_grab(EaglBeh *b);
static int msu_reach(EaglBeh *b) {
    EaglNpcSM *sm = b->sm, *h = sm->ms_cand;
    if (!h || h->ms_link || h->ms_partner) return 0;
    float spot[3];
    ms_spot(h, spot);
    if (dist2_x87_stored(sm->ag->pos, spot) <= 0.25f) {
        msu_grab(b);
        return 1;
    }
    return 0;
}
static int msu_approach(EaglBeh *b) {
    EaglNpcSM *sm = b->sm, *h = sm->ms_cand;
    if (!h) return 0;
    float spot[3];
    ms_spot(h, spot);
    if (sm->h.collide_pair) sm->h.collide_pair(sm->h.u, h->ag, 0); /* no collision */
    int r = sm->h.move_to ? sm->h.move_to(sm->h.u, spot) : -1;
    if (r == -1) return 0;
    if (r == 1) {
        ai_var(sm, "AllowDiveRolls", 0.0f);
        ai_var(sm, "AllowNudging", 1.0f);
        sm_post(sm, 2, NPCSM_MOVE_DONE); /* request 2, token 0xef */
        sm_post(sm, 0, -1);
        own_flags(sm, 0);
        if (h->h.stance) h->h.stance(h->h.u, 0); /* the hostage stands */
        if (h->h.act_clear) h->h.act_clear(h->h.u);
        if (h->h.act_accept) h->h.act_accept(h->h.u, 1, -1, 2, 0);
        ai_mode(h, 5);
        ai_end(h);
        npcsm_log(sm, "CSA_UseMeatShield: walking to %s's back (%.2f %.2f %.2f)", h->h.name ? h->h.name : "?", spot[0],
                  spot[1], spot[2]);
    } else if (!msu_reach(b))
        return 0; /* -2: already there */
    b->flag = 1;
    return 1;
}
static int msu_start(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (!sm->ms_cand) return 0;
    if (sm->h.stance) sm->h.stance(sm->h.u, 0);
    sm_post(sm, 1, -1); /* stand */
    if (!msu_approach(b)) return 0;
    g_ms_lock = 1;
    return 1;
}
static void msu_grab(EaglBeh *b) {
    EaglNpcSM *sm = b->sm, *h = sm->ms_cand;
    if (h && !h->ms_link && !h->ms_partner) {
        ms_link(sm, h, 1);
        if (h->h.ms_place) h->h.ms_place(h->h.u, sm->ag);
        /* 0x3f {0, 0}: an NPC's grab */
        EaglNpcMsGrab g = { 0, 0 };
        EaglNpcMsg m = { NPCSM_MS_GRAB, sm->ag, 0, &g };
        eagl_npcsm_send(h, &m);
        if (sm->h.aim_joints) sm->h.aim_joints(sm->h.u, 1);
        if (sm->h.act_accept_field) sm->h.act_accept_field(sm->h.u, 0x1f, NPCSM_MS_GRAB_DONE, 3, "MeatShieldGrab");
        sm_post(sm, 0, -1);
        eagl_stats_add(0, ST_INTIMIDATE); /* each player's */
        npcsm_log(sm, "CSA_UseMeatShield: grabbed %s", h->h.name ? h->h.name : "?");
        return;
    }
    beh_finish(b);
}
static void msu_grab_done(EaglBeh *b) {
    EaglNpcSM *sm = b->sm, *h = sm->ms_cand;
    if (h && !h->ms_link) {
        own_flags(sm, 1);
        if (sm->h.stance) sm->h.stance(sm->h.u, 3);
        /* the meat-shield set (+0x2d04) */
        ai_mode(sm, 7);
        return;
    }
    if (sm->h.aim_joints) sm->h.aim_joints(sm->h.u, 0);
    beh_finish(b);
}
static void msu_stop(EaglBeh *b) {
    EaglNpcSM *sm = b->sm, *h = sm->ms_cand;
    if (sm->h.path_reset) sm->h.path_reset(sm->h.u);
    own_flags(sm, 1);
    ai_var(sm, "AllowDiveRolls", 1.0f);
    ai_var(sm, "AllowNudging", 0.0f);
    int held = h && h->ms_partner == sm->ag; /* hostage +0xd00 = this AI */
    if (!((ms_linked(sm) && held && sm->ag->mode == 7) || !h)) {
        if (held || ms_linked(sm)) {
            if (!ms_linked(sm))
                ms_detach(h); /* hostage */
            else
                ms_link(sm, NULL, 1);
        }
        /* the hostage's */
        ai_mode(h, 4);
    }
    g_ms_lock = 0;
    g_ms_cool = 120.0f;
    if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
    sm->ms_cand = NULL;
    b->flag = 0;
    b->score_v = 0.0f;
}
static void msu_msg(EaglBeh *b, int id) { /* table */
    EaglNpcSM *sm = b->sm;
    switch (id) {
        case NPCSM_MOVE_DONE:
            if (sm->h.path_reset) sm->h.path_reset(sm->h.u);
            if (!msu_reach(b)) beh_finish(b);
            return;
        case NPCSM_MS_GRAB_MSG: msu_grab(b); return;
        case NPCSM_MS_GRAB_DONE: msu_grab_done(b); return;
        case NPCSM_FAILED_PROGRESS:
        case NPCSM_BUMPED: beh_finish(b); return;
    }
}
static const EaglBehClass C_MS_USE = { "CSA_UseMeatShield",
                                       (int)0x93e4eb22u,
                                       msu_score,
                                       msu_period,
                                       msu_check,
                                       msu_start,
                                       msu_stop,
                                       msu_msg,
                                       k_ap_no,
                                       0,
                                       0,
                                       0 };

/* the meat-shield set (+0x2d04, AI mode 7: all weights 1). CMeatShieldMoveBehavior (Attack_MeatShieldMove, +0x1c48,
 * table): +0x3c (moving) walking, +0x40 (ms_node) the node, +0x44 the timer */
static float msm_score(EaglBeh *b) {
    if (!ms_linked(b->sm)) b->score_v = 0.0f;
    return b->score_v;
}
static int msm_period(EaglBeh *b) {
    (void)b;
    return 0x14;
}
/* the node's score by its squared distance from the AI: best (100) around 7.5 m */
static double msm_node_score(const void *ctx, const EaglNodeEnt *e) {
    const EaglNpcSM *sm = ctx;
    double dd = dist2_x87(sm->ag->pos, e->n->pos); /* (the float stored; the test unrounded) */
    float d2 = (float)dd;
    if (0.0 >= dd) return 0.1f * 1.7777778f; /* (NaN: on) */
    if (55.25f < d2 && d2 < 57.25f) return 100.0f;
    if (d2 < 56.25f) return d2 * 1.7777778f;
    return 100.0f - (d2 - 56.25f) * 0.5925926f;
}
static int msm_find(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (!eagl_percept_has_target(sm->ag)) {
        sm->ms_node = NULL;
        return 0;
    }
    float d2 = eagl_percept_dist2(sm->ag);
    if (eagl_percept_sees(sm->ag) && 56.25f <= d2 && d2 <= 225.0f) {
        sm->ms_node = NULL;
        return 0;
    }
    EaglSquadAI *q = sm->h.squad ? sm->h.squad(sm->h.u) : NULL;
    if (!q || !q->active) {
        sm->ms_node = NULL;
        return 0;
    }
    EaglNodeQuery nq;
    eagl_nodeq_reset(&nq);
    EaglNqClaim cl = { &sm->claim };
    EaglNqNotClaimed nc = { &sm->claim };
    eagl_nodeq_filter(&nq, eagl_nq_claim, &cl);
    eagl_nodeq_filter(&nq, eagl_nq_not_claimed, &nc);
    /* weight 1 */
    eagl_nodeq_score(&nq, msm_node_score, sm, 1.0f);
    sm->ms_node = eagl_nodeq_pick(&nq, &q->nav);
    return sm->ms_node != NULL;
}
static int msm_check(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    float v = 0.0f;
    if (ms_linked(sm)) {
        if (b->moving)
            v = 60.0f;
        else if (msm_find(b))
            v = eagl_percept_d2_xy(sm->ag) < 4.0 ? 100.0f : 50.0f; /* (x87) */
    }
    if (v == b->score_v) return 0;
    b->score_v = v;
    return 1;
}
static int msm_start(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (!sm->ms_node || !sm->h.move_to) return 0;
    int r = sm->h.move_to(sm->h.u, sm->ms_node->n->pos);
    if (r == -1) return 0;
    eagl_node_claim(&sm->claim, sm->ms_node);
    if (r != 1) {
        sm->ms_node = NULL;
        return 0;
    }
    b->moving = 1;
    if (sm->h.stance) sm->h.stance(sm->h.u, 3);
    sm_post(sm, 2, NPCSM_MOVE_DONE);
    eagl_timer_start(&b->t, 30.0f, NPCSM_BEH_TIMER);
    g_ms_lock = 1;
    npcsm_log(sm, "Attack_MeatShieldMove: to node %s", sm->ms_node->n->name);
    return 1;
}
static void msm_stop(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    eagl_timer_stop(&b->t);
    b->moving = 0;
    sm->ms_node = NULL;
    if (sm->h.path_reset) sm->h.path_reset(sm->h.u);
    g_ms_lock = 0;
    g_ms_cool = 120.0f;
}
static void msm_msg(EaglBeh *b, int id) { /* table */
    EaglNpcSM *sm = b->sm;
    switch (id) {
        case NPCSM_BEH_TIMER:
            sm_post(sm, eagl_percept_sees(sm->ag) ? 4 : 10, -1);
            eagl_timer_start(&b->t, 30.0f, NPCSM_BEH_TIMER);
            return;
        case NPCSM_FIRE_DONE: eagl_timer_start(&b->t, 30.0f, NPCSM_BEH_TIMER); return;
        case NPCSM_MOVE_DONE: beh_finish(b); return;
        case NPCSM_FAILED_PROGRESS: beh_finish(b); return;
    }
}
static const EaglBehClass C_MS_MOVE = { "Attack_MeatShieldMove",
                                        0x6d3694dd,
                                        msm_score,
                                        msm_period,
                                        msm_check,
                                        msm_start,
                                        msm_stop,
                                        msm_msg,
                                        k_ap_no,
                                        0,
                                        0,
                                        0 };

/* CMeatShieldAttackBehavior (Attack_MeatShieldAttack, +0x1ca0, table) */
static float msa_score(EaglBeh *b) {
    if (!ms_linked(b->sm)) b->score_v = 0.0f;
    return b->score_v;
}
static int msa_period(EaglBeh *b) {
    (void)b;
    return 0x14;
}
static int msa_check(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    float v = 0.0f, t[3];
    if (ms_linked(sm) && eagl_percept_sees(sm->ag) && eagl_percept_last_known(sm->ag, t)) {
        float d[3] = { t[0] - sm->ag->pos[0], t[1] - sm->ag->pos[1], t[2] - sm->ag->pos[2] };
        float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (l > 0.0f) {
            d[0] /= l;
            d[1] /= l;
            d[2] /= l;
        }
        if (0.985f < d[0] * sm->ag->fwd[0] + d[1] * sm->ag->fwd[1] + d[2] * sm->ag->fwd[2]) v = 50.0f;
    }
    if (v == b->score_v) return 0;
    b->score_v = v;
    return 1;
}
static int msa_start(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (b->flag) return 0;
    /* eight shots: request 4, then 0 */
    for (int i = 0; i < 8; i++) {
        sm_post(sm, 4, i == 7 ? NPCSM_FIRE_DONE : -1);
        sm_post(sm, 0, -1);
    }
    g_ms_lock = 1;
    return 1;
}
static void msa_stop(EaglBeh *b) {
    g_ms_lock = 0;
    g_ms_cool = 120.0f;
    b->flag = 0;
}
static void msa_msg(EaglBeh *b, int id) {
    if (id == NPCSM_FIRE_DONE) beh_finish(b);
} /* table */
static const EaglBehClass C_MS_ATTACK = { "Attack_MeatShieldAttack",
                                          (int)0xdb6f15cdu,
                                          msa_score,
                                          msa_period,
                                          msa_check,
                                          msa_start,
                                          msa_stop,
                                          msa_msg,
                                          k_ap_no,
                                          0,
                                          0,
                                          0 };

/* CMeatShieldDropBehavior (Action_DropMeatShield, +0x1ce0, table): +0x3c (flag) dropping */
static float msd_score(EaglBeh *b) {
    if (!ms_linked(b->sm)) b->score_v = 100.0f;
    return b->score_v;
}
static int msd_period(EaglBeh *b) {
    (void)b;
    return 0x14;
}
static int msd_check(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    float v = 100.0f;
    if (ms_linked(sm) && !b->flag && eagl_percept_has_target(sm->ag)) {
        const EaglAgent *t = sm->ag->ti.h.agent;
        EaglNpcSM *ts = ms_sm_of(sm, t);
        /* an NPC target held by someone (its +0xd00's character answers): keep 100 */
        if (!(ts && ts->ms_partner)) {
            b->score_v = 0.0f;
            float d2 = (float)eagl_percept_d2_xy(sm->ag); /* (rounded to float) */
            if (d2 <= 400.0f) return 0.0f < b->score_v;
            v = (d2 - 400.0f) * 0.1f + b->score_v;
        }
    }
    b->score_v = v;
    return 0.0f < b->score_v;
}
static int msd_start(EaglBeh *b) {
    EaglNpcSM *sm = b->sm, *h = sm->ms_link;
    g_ms_lock = 1;
    /* the hostage alive */
    if (h && 0.0f < (h->h.health ? h->h.health(h->h.u) : 0.0f)) {
        /* state 0x1c: MeatShieldKill */
        if (sm->h.act_accept) sm->h.act_accept(sm->h.u, 0x21, NPCSM_MS_KILL_DONE, 2, 0);
        sm_post(sm, 0, -1);
        eagl_timer_stop(&b->t);
        b->flag = 1;
        npcsm_log(sm, "Action_DropMeatShield: killing the hostage");
        return 1;
    }
    ms_link(sm, NULL, 1);
    eagl_timer_start(&b->t, 1.0f, NPCSM_BEH_TIMER);
    b->flag = 1;
    return 1;
}
static void msd_stop(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    b->flag = 0;
    eagl_timer_stop(&b->t);
    b->score_v = 0.0f;
    g_ms_lock = 0;
    g_ms_cool = 120.0f;
    if (sm->h.path_reset) sm->h.path_reset(sm->h.u);
    /* (movement +0x858 = 0) */
    if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
    if (sm->h.stance) sm->h.stance(sm->h.u, 0);
    if (sm->h.act_accept) sm->h.act_accept(sm->h.u, 1, -1, 2, 0);
    if (sm->h.aim_joints) sm->h.aim_joints(sm->h.u, 0);
    ms_link(sm, NULL, 1);
    own_flags(sm, 1);
    ms_link(sm, NULL, 1);
}
static void msd_msg(EaglBeh *b, int id) { /* table */
    if (id == NPCSM_MS_KILL_DONE || id == NPCSM_BEH_TIMER) ai_mode(b->sm, 4);
}
static const EaglBehClass C_MS_DROP = { "Action_DropMeatShield",
                                        (int)0xa53b8836u,
                                        msd_score,
                                        msd_period,
                                        msd_check,
                                        msd_start,
                                        msd_stop,
                                        msd_msg,
                                        k_ap_no,
                                        0,
                                        0,
                                        0 };
#undef HOST

/* ---------------------------------------------------------------- CUseInteractiveObjectBehavior
 * Action_UseInteractiveObject (AI +0x1b90, table; in every soldier BehaviorFile's
 * HighPriorityBehaviors, some MeleeBehaviors). Its score is the weight its encounter's CInteractiveObjectScheduler
 * gave it for a death-trap zone (eagl_script.c), 100 while running; the start claims the zone's trigger, walks to the
 * use spot half a metre behind it and plays the trigger's use animation (PushButton), whose end presses it (0x162 from
 * the soldier). The zone's 0x195 then ends the behaviour (0xc0). +0x38 score_v, +0x3c flag (running), +0x3d moving */
static float uio_score(EaglBeh *b) {
    return b->score_v;
}
static int uio_period(EaglBeh *b) {
    (void)b;
    return 0x1e;
}
static int uio_check(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (b->flag)
        b->score_v = 100.0f;
    else
        b->score_v = sm->h.uio_weight ? sm->h.uio_weight(sm->h.u) : 0.0f;
    return 0.0f < b->score_v;
}
static void uio_press(EaglBeh *b) { /* 0xef */
    EaglNpcSM *sm = b->sm;
    if (sm->uio_trig < 0) return;
    if (sm->h.path_reset) sm->h.path_reset(sm->h.u);
    b->moving = 0;
    sm->uio_field = sm->h.uio_anim ? sm->h.uio_anim(sm->h.u, sm->uio_trig, 0) : "PushButton";
    if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
    if (sm->h.act_post_field) sm->h.act_post_field(sm->h.u, 0x1f, NPCSM_ACTION_22, 3, sm->uio_field);
    sm_post(sm, 0, -1);
    npcsm_log(sm, "Action_UseInteractiveObject: %s at its trigger", sm->uio_field);
}
static int uio_start(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (b->flag) return 0;
    float spot[3] = { 0, 0, 0 };
    sm->uio_trig = sm->h.uio_claim ? sm->h.uio_claim(sm->h.u, spot) : -1;
    if (sm->uio_trig < 0) return 0;
    /* AI */
    int r = sm->h.move_to ? sm->h.move_to(sm->h.u, spot) : -1;
    /* disabled */
    if (r == -1) {
        b->enabled = 0;
        npcsm_log(sm, "Action_UseInteractiveObject: no path to its trigger (%.2f %.2f %.2f): disabled", spot[0],
                  spot[1], spot[2]);
        return 0;
    }
    if (r == 1) {
        ai_var(sm, "AllowDiveRolls", 0.0f);
        /* AI */
        if (sm->h.stance) sm->h.stance(sm->h.u, 0);
        sm_post(sm, 2, NPCSM_MOVE_DONE); /* request 2, token 0xef */
        sm_post(sm, 0, -1);
        b->moving = 1;
        npcsm_log(sm, "Action_UseInteractiveObject: walking to its trigger (%.2f %.2f %.2f)", spot[0], spot[1],
                  spot[2]);
        /* -2: already there */
    } else {
        uio_press(b);
        b->moving = 0;
    }
    /* AI */
    uint32_t a = sm->h.uio_alias ? sm->h.uio_alias(sm->h.u, sm->uio_trig) : 0;
    if (a && sm->h.say_owned) sm->h.say_owned(sm->h.u, a); /* (GF_DTRAPKILL) */
    b->flag = 1;
    return 1;
}
static void uio_stop(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    if (sm->h.path_reset) sm->h.path_reset(sm->h.u);
    if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
    if (sm->h.stance) sm->h.stance(sm->h.u, 0);
    if (sm->h.act_accept) sm->h.act_accept(sm->h.u, 1, -1, 2, 0);
    ai_var(sm, "AllowDiveRolls", 1.0f);
    b->flag = 0;
    b->score_v = 0.0f;
    sm->uio_trig = -1;
    b->moving = 0;
}
static void uio_msg(EaglBeh *b, int id) { /* table */
    EaglNpcSM *sm = b->sm;
    switch (id) {
        case NPCSM_MOVE_DONE: uio_press(b); return;
        case NPCSM_ACTION_22: /* the press */
            npcsm_log(sm, "Action_UseInteractiveObject: presses its trigger (0x162)");
            if (sm->h.uio_use && sm->uio_trig >= 0) sm->h.uio_use(sm->h.u, sm->uio_trig);
            return;
        case NPCSM_CSA_COMPLETE: {
            const char *x = sm->h.uio_anim ? sm->h.uio_anim(sm->h.u, sm->uio_trig, 1) : "";
            sm->uio_field = x;
            if (x && x[0]) {
                if (sm->h.act_post_field) sm->h.act_post_field(sm->h.u, 0x1f, NPCSM_UIO_EXIT_DONE, 3, x);
                sm_post(sm, 0, -1);
                return;
            }
            beh_finish(b);
            return;
        }
        case NPCSM_UIO_EXIT_DONE:
        case NPCSM_UIO_CANCEL: beh_finish(b); return;
        case NPCSM_FAILED_PROGRESS:
        case NPCSM_BUMPED: beh_finish(b); return;
    }
}
static const EaglBehClass C_UIO = { "Action_UseInteractiveObject",
                                    (int)0xc2d380d6u,
                                    uio_score,
                                    uio_period,
                                    uio_check,
                                    uio_start,
                                    uio_stop,
                                    uio_msg,
                                    k_ap_no,
                                    0,
                                    0,
                                    0 };

static void beh_finish(EaglBeh *b) {
    b->c->check(b);                              /* (result unused) */
    eagl_npcsm_post(b->sm, NPCSM_BEHAVIOR_DONE); /* 0x245 */
}

/* ---------------------------------------------------------------- the BehaviorFile */
static EaglBeh *beh_by_crc(EaglNpcSM *sm, uint32_t c) { /* switch */
    if (c == 0xcf96b5b8u) return &sm->move_cover;       /* +0x15f0 */
    if (c == 0x0dc21c33u) return &sm->move_shift;       /* +0x1648 */
    if (c == 0xe8ea2c33u) return &sm->melee_strike;     /* +0x1af0 */
    if (c == 0xeb38ce41u) return &sm->mtf_short;        /* +0x1464 */
    if (c == 0xbe78d835u) return &sm->mtf_medium;       /* +0x14bc */
    if (c == 0xcb6a1bc5u) return &sm->mws_retreat;      /* +0x1858 */
    if (c == 0x67d7702cu) return &sm->mws_ptc;          /* +0x19b8 */
    if (c == 0x74ef2debu) return &sm->mtf_long;         /* +0x1514 */
    if (c == 0xc655e4a3u) return &sm->mws_cover;        /* +0x1908 */
    if (c == 0xb0dcdf20u) return &sm->mws_parallel;     /* +0x1960 */
    if (c == 0x93e4eb22u) return &sm->ms_use;           /* +0x1bf0 */
    if (c == 0xbbc2a1e5u) return &sm->pk_lean;          /* +0x1744 */
    if (c == 0xb93e0e48u) return &sm->pk_blind;         /* +0x17a0 */
    if (c == 0x51a37997u) return &sm->pk_popup;         /* +0x17fc */
    if (c == 0xf6e01f4au) return &sm->groupfire;        /* +0x2044 */
    if (c == 0x9bad89dfu) return &sm->coordfire;        /* +0x209c */
    if (c == 0x993d3dc5u) return &sm->gfaa;             /* +0x20f8 */
    if (c == 0xd5153511u) return &sm->cfh;              /* +0x1280 */
    if (c == 0xe156f5bdu) return &sm->callout;          /* +0x12d0 */
    if (c == 0xa6acd188u) return &sm->hidecamp;         /* +0x1d34 */
    if (c == 0xc2d380d6u) return &sm->uio;              /* +0x1b90 */
    if (c == 0x9187ce12u) return &sm->grenade;          /* +0x1700 */
    if (c == 0x49978d5au) return &sm->gren_resp;        /* +0x1fd4 */
    if (c == 0x6bf229f1u) return &sm->gren_dive;        /* +0x2150 */
    if (c == 0x0b2d720du) return &sm->rpg_mtf;          /* +0x156c */
    if (c == 0xde395607u) return &sm->rpg_charge;       /* +0x15b0 */
    return NULL;
}
static const char *beh_crc_name(uint32_t c) { /* (for the log) */
    static const struct {
        uint32_t c;
        const char *n;
    } T[] = {
        { 0x51f6274a, "Attack_Berserk" },
        { 0xd5153511, "Action_CallForHelp" },
        { 0xe156f5bd, "Action_CalloutPlayerLocation" },
        { 0xeb38ce41, "Attack_MoveTo_ShortBurst" },
        { 0xbe78d835, "Attack_MoveTo_MediumBurst" },
        { 0x74ef2deb, "Attack_MoveTo_LongBurst" },
        { 0x0b2d720d, "Attack_RPG_MoveTo_FireOnce" },
        { 0xde395607, "Attack_RPG_ChargePlayer" },
        { 0x110f63b3, "Move_Forward" },
        { 0x9187ce12, "Attack_Grenade" },
        { 0xbbc2a1e5, "Attack_LeanOut_Shoot" },
        { 0xb93e0e48, "Attack_BlindShot" },
        { 0x51a37997, "Attack_PopUp_Shoot" },
        { 0xcb6a1bc5, "Attack_Retreat_WhileBurst" },
        { 0xdbd75111, "Attack_MoveTo_WhileBurst" },
        { 0xc655e4a3, "Attack_MoveToCover_WhileBurst" },
        { 0xb0dcdf20, "Attack_MoveParallel_WhileBurst" },
        { 0x67d7702c, "Attack_MoveParallelToCover_WhileBurst" },
        { 0xdecaa83f, "Attack_MeleeGrapple" },
        { 0xd4548e95, "Attack_MeleePunch" },
        { 0x386e93a5, "Attack_MeleeMove" },
        { 0xe8ea2c33, "Attack_MeleeStrike" },
        { 0xb2648228, "Action_MeleeExit" },
        { 0xc2d380d6, "Action_UseInteractiveObject" },
        { 0x93e4eb22, "CSA_UseMeatShield" },
        { 0x6d3694dd, "Attack_MeatShieldMove" },
        { 0xdb6f15cd, "Attack_MeatShieldAttack" },
        { 0xa53b8836, "Action_DropMeatShield" },
        { 0xa6acd188, "Attack_HideAndCamp" },
        { 0x113fc156, "CSA_DestroyCover" },
        { 0x20a94b30, "Action_MeleeHoldPosition" },
        { 0xaa536207, "Action_MeleeShiftPosition" },
        { 0x31ed7011, "Attack_MeleeGrabAndThrow" },
        { 0x3fa6f08b, "Action_VisualTaunt" },
        { 0xbdfa2c99, "Attack_MeleeBlockSide" },
        { 0x49978d5a, "Action_GrenadeResponse" },
        { 0xf6e01f4a, "Attack_GroupFire" },
        { 0x9bad89df, "Attack_CoordinateFire" },
        { 0x993d3dc5, "Attack_GroupFireAndAdvance" },
        { 0x6bf229f1, "Action_GrenadeDive" },
        { 0xe6729359, "Attack_AttachedFire" },
        { 0x94acd389, "Action_AttachedDuckAndCover" },
        { 0xbee55034, "(+0x1d94)" },
        { 0x9f7a56a0, "(+0x1dd8)" },
    };
    for (unsigned i = 0; i < sizeof(T) / sizeof(T[0]); i++)
        if (T[i].c == c) return T[i].n;
    return NULL;
}
static void load_list(EaglNpcSM *sm, const char *list, EaglBehSet *dst) {
    uint32_t crc[64];
    int n = sm->h.beh_list ? sm->h.beh_list(sm->h.u, list, crc, 64) : -1;
    if (n < 0) return; /* no BehaviorFile (+0x2f6c) */
    char miss[200];
    int mk = 0;
    miss[0] = 0;
    for (int i = 0; i < n; i++) {
        EaglBeh *b = beh_by_crc(sm, crc[i]);
        const char *nm = beh_crc_name(crc[i]);
        /* not ported, or no such behaviour */
        if (!b) {
            if (nm && mk < (int)sizeof(miss) - 40) mk += snprintf(miss + mk, sizeof(miss) - mk, " %s", nm);
            continue;
        }
        char f[64];
        float w = 1.0f;
        snprintf(f, sizeof(f), "%s_Weight", b->c->name); /* (missing: 1.0) */
        if (sm->h.beh_f) sm->h.beh_f(sm->h.u, f, &w);
        set_add(dst, b, w);
    }
    if (mk) npcsm_log(sm, "%s: not ported:%s", list, miss);
}
static void beh_cooldown(EaglBeh *b) {
    EaglNpcSM *sm = b->sm;
    char f[64];
    float v = 0.0f;
    snprintf(f, sizeof(f), "%s_CoolDown", b->c->name);
    if (sm->h.beh_f && sm->h.beh_f(sm->h.u, f, &v))
        b->cool_dur = v * 60.0f;
    else
        b->cool_dur = 0.0f;
}

/* ---------------------------------------------------------------- aggression and pressure (AI +0x2f30) */
static void ap_init(EaglNpcSM *sm) {
    EaglApState *a = &sm->ap;
    float (*f)(void *, const char *, float) = sm->h.arch_f;
    void *u = sm->h.u;
#define AF(n) (f ? f(u, n, 0.0f) : 0.0f)
    a->fired_aggr = AF("deltaAggressionScalerOnIFiredWeapon");
    a->dmg_press = AF("deltaPressureScalerOnDamage");
    a->max_targeted = AF("maxDeltaPressureForTargeted");
    a->tick_aggr = AF("perTickDeltaAggression") * (sm->h.difficulty != 0.0f ? sm->h.difficulty : 1.0f);
    a->tick_press = AF("perTickDeltaPressure");
    a->tick_press_blind = AF("perTickDeltaPressureCantSeeTarget");
    a->firing_press = AF("pressureScalerForFiring");
    a->expl_press = AF("deltaPressureScalerOnHeardExplosion");
    a->grenade_aggr = AF("deltaAggressionScalerOnIThrewGrenade");
    a->melee_aggr = AF("deltaAggressionScalerOnIMeleeAttacked");
#undef AF
    a->aggr = frand(sm, 0.25f, 0.75f);
    a->press = 0.0f;
    a->hold = 0.0f;
}
void eagl_npcsm_fired(EaglNpcSM *sm) {
    eagl_ap_fired(&sm->ap, 1.0f);
}
void eagl_ap_fired(EaglApState *a, float k) {
    a->aggr = a->fired_aggr * k + a->aggr;
    if (a->aggr > 1.0f)
        a->aggr = 1.0f;
    else if (a->aggr < 0.0f)
        a->aggr = 0.0f;
    if (a->press > 1.0f)
        a->press = 1.0f;
    else if (a->press < 0.0f)
        a->press = 0.0f;
}
void eagl_npcsm_ap_step(EaglNpcSM *sm, float dt) {
    eagl_ap_step(&sm->ap, sm->ag, dt, sm->h.aggr_bonus ? sm->h.aggr_bonus(sm->h.u) : 1.0);
}
/* the AP state's step (soldiers +0x2f30, vehicles +0x1420: the same code; the AI +0x28 is the owner) */
void eagl_ap_step(EaglApState *a, EaglAgent *me, float dt, double bonus) {
    if (a->hold > 0.0f) {
        a->press = 1.0f;
        a->aggr = 0.0f;
        a->hold -= dt;
        if (a->hold < 0.0f) a->hold = 0.0f;
        return;
    }
    float m = a->tick_aggr, k = 1.0f;
    for (EaglAgent *p = eagl_percept_agents(); p; p = p->next) {
        if (p->kind != 1 || !p->pv.on) continue; /* players */
        /* (me - it), the squares summed in x87 (x, y, z), never rounded; against the float
         * AggressionCircleRadius^2; k = modifier + k (in single) */
        double dx = (double)me->pos[0] - (double)p->pos[0], dy = (double)me->pos[1] - (double)p->pos[1],
               dz = (double)me->pos[2] - (double)p->pos[2];
        if (dx * dx + dy * dy + dz * dz < (double)p->pv.aggr_r2) k = p->pv.aggr_mod + k;
    }
    m *= k;
    /* (the owner's squad): encounter +0x5c0 + squad +0x60, the miniboss bonus effects (0 + 1 without
     * any) */
    a->aggr = (float)((double)m * (double)dt * bonus + (double)a->aggr); /* x87, rounded once */
    a->press = (eagl_percept_sees(me) ? a->tick_press : a->tick_press_blind) * dt + a->press;
    float sum = 0.0f, cap = 0.0f;
    for (EaglAgent *p = eagl_percept_agents(); p; p = p->next) {
        if (p->kind != 1 || !p->pv.on) continue;
        int slot = eagl_percept_enc_slot(me->enc, p);
        if (slot < 0 || !eagl_percept_sees_slot(me, slot)) continue;
        float v = eagl_percept_pvol(p, me->pos);
        /* x87: (x scale) x maxDeltaPressureForTargeted + sum, rounded once */
        /* AI: 1 */
        sum = (float)((((double)1.0f * (double)v) * (double)p->pv.scale) * (double)a->max_targeted + (double)sum);
        if (!(cap > p->pv.last)) cap = p->pv.last;
    }
    float np = a->press + sum * dt;
    if (cap <= np) np = cap;
    if (np < a->press) np = a->press;
    a->press = np;
    if (a->aggr > 1.0f)
        a->aggr = 1.0f;
    else if (a->aggr < 0.0f)
        a->aggr = 0.0f;
    if (a->press > 1.0f)
        a->press = 1.0f;
    else if (a->press < 0.0f)
        a->press = 0.0f;
}

/* ---------------------------------------------------------------- states */
static void enter(EaglNpcSM *sm, int st);
static void ms_link(EaglNpcSM *sm, EaglNpcSM *other, int release);
static void go(EaglNpcSM *sm, int st) {
    int old = sm->state;
    npcsm_log(sm, "state %s -> %s", SN[old], SN[st]);
    switch (old) { /* Exit */
        case NPCSM_IDLE: eagl_timer_stop(&sm->t_choose[NPCSM_IDLE]); break;
        case NPCSM_ALERT:
            eagl_timer_stop(&sm->t_choose[NPCSM_ALERT]);
            eagl_timer_stop(&sm->t_alert_rest);
            break;
        case NPCSM_ATTACK:
            /* a captor leaving the attack state lets its hostage go (detach, 0x3a) */
            if (sm->ms_link) {
                npcsm_log(sm, "meat shield: leaving CAttackState: the hostage is let go");
                ms_link(sm, NULL, 1);
                if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
                if (sm->h.stance) sm->h.stance(sm->h.u, 0);
                if (sm->h.act_accept) sm->h.act_accept(sm->h.u, 1, -1, 2, 0);
                if (sm->h.aim_joints) sm->h.aim_joints(sm->h.u, 0);
            }
            eagl_timer_stop(&sm->t_choose[NPCSM_ATTACK]);
            break;
        /* the director goes with it */
        case NPCSM_GAG:
            if (st != NPCSM_GAG && sm->h.gag_stop) sm->h.gag_stop(sm->h.u);
            break;
        case NPCSM_TAKE_MELEE_HIT:
            sm->tmh.stun = 0;
            sm->mstate = sm->tmh.saved;
            break;
        case NPCSM_MELEE_STUNNED:
            if (sm->h.stunned) sm->h.stunned(sm->h.u, 1);
            if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
            sm->mstate = 0;
            eagl_timer_stop(&sm->t_stun);
            sm->stunned_flag = 0;
            break;
        case NPCSM_MAGFIELD: eagl_timer_stop(&sm->t_field); break;
        case NPCSM_THROWN:
            if (sm->h.thrown_exit) sm->h.thrown_exit(sm->h.u);
            break;
        case NPCSM_MEATSHIELDED: {
            if (sm->h.act_end_entry) sm->h.act_end_entry(sm->h.u); /* event 0x28 */
            if (sm->ag->mode != 8) ai_mode(sm, 3);
            /* +0xa94 / +0xd1c */
            if (sm->h.ms_flags) sm->h.ms_flags(sm->h.u, 1);
            /* on the state's own +0x28 (the state base's timer; CMeatshieldedState never
             * starts it): nothing to stop. Not the root's +0x60, the shield display timer */
            ms_detach(sm); /* AI */
            if (0.1f < (sm->h.health ? sm->h.health(sm->h.u) : 0.0f) && sm->h.ms_hide) sm->h.ms_hide(sm->h.u, 0);
            break;
        }
    }
    sm->state = st;
    enter(sm, st);
}
static void post_choose(EaglNpcSM *sm, int st) {
    eagl_timer_start(&sm->t_choose[st], 10.0f, NPCSM_CHOOSE);
}
static int choose_and_start(EaglNpcSM *sm) {
    return ai_choose(sm) && ai_start(sm);
}
static int engaged(const EaglNpcSM *sm) {
    return sm->ag->enc && sm->ag->enc->used >= 1;
} /* encounter +0x560 */
/* the target choice; with no encounter the target is cleared */
static int pick_target(EaglNpcSM *sm) {
    if (!sm->ag->enc) {
        eagl_percept_clear(sm->ag);
        return 0;
    }
    return eagl_percept_select(sm->ag);
}
static void vision(EaglNpcSM *sm, const char *which) {
    char d[40], f[40], v[40];
    snprintf(d, sizeof(d), "VisionDepth%s", which);
    snprintf(f, sizeof(f), "FieldOfView%s", which);
    snprintf(v, sizeof(v), "FieldOfViewVert%s", which);
    float depth = sm->h.arch_f ? sm->h.arch_f(sm->h.u, d, 30.0f) : 30.0f;
    int fov = sm->h.arch_i ? sm->h.arch_i(sm->h.u, f, 110) : 110;
    int fovv = sm->h.arch_i ? sm->h.arch_i(sm->h.u, v, 45) : 45;
    eagl_percept_vision(sm->ag, depth, fov, fovv);
}
/* the field's gag */
static int field_gag(EaglNpcSM *sm, const char *field) {
    const char *g = sm->h.npc_s ? sm->h.npc_s(sm->h.u, field) : NULL;
    if (!g || !g[0]) return 0;
    npcsm_log(sm, "%s '%s'", field, g);
    eagl_npcsm_gag(sm, g);
    return 1;
}
void eagl_npcsm_gag(EaglNpcSM *sm, const char *g) {
    go(sm, NPCSM_GAG);
    if (!sm->h.gag_start || !sm->h.gag_start(sm->h.u, g)) {
        npcsm_log(sm, "gag '%s' not started (no level script): CIdleState", g);
        if (sm->state == NPCSM_GAG) go(sm, NPCSM_IDLE);
    }
}
void eagl_npcsm_gag_end(EaglNpcSM *sm) {
    if (sm->state == NPCSM_GAG) go(sm, NPCSM_IDLE);
}
void eagl_npcsm_knockback(EaglNpcSM *sm, int entry) {
    sm->knock_entry = entry;
    go(sm, NPCSM_KNOCKBACK);
}
void eagl_npcsm_stun(EaglNpcSM *sm, int have, float stun_vb) { /* stun */
    if (!sm) return;
    /* root +0x1ac = bullet +0x7c */
    if (have) sm->stun_time = stun_vb;
    npcsm_log(sm, "hit: stunned (%s)", have ? "the weapon's StunTimeInSeconds" : "StunTime");
    go(sm, NPCSM_MELEE_STUNNED);
}
void eagl_npcsm_gag_interrupt(EaglNpcSM *sm, int flag) {
    sm->gag_int = flag == 0 ? 0 : flag == 1 ? 1 : 2;
    npcsm_log(sm, "gag sub-state %s",
              flag == 0   ? "CGagAllInterruptionState"
              : flag == 1 ? "CGagHitReactionsOnlyState"
                          : "CGagNoInterruptionState");
}
static void melee_enter(EaglNpcSM *sm, int st);
static void meat_enter(EaglNpcSM *sm);
static void enter(EaglNpcSM *sm, int st) {
    switch (st) {
        case NPCSM_MEATSHIELDED: meat_enter(sm); return;
        case NPCSM_MAGFIELD:
            /* +0x40 = 0; +0x38 = the message's sender, +0x3c its +0xc +0x10 (the player's node: not used here); the
             * behaviour ended; EyePowerTargetReady in 59.94 v-blanks; the action cleared
             * and its request 0x19 (state 0x13: MagneticFieldEnter) with the token 0x22, b / c (2, 0) */
            sm->mf_ready = 0;
            ai_end(sm);
            eagl_timer_start(&sm->t_field, 59.93999862670898f, NPCSM_FIELD_READY);
            if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
            if (sm->h.act_accept) sm->h.act_accept(sm->h.u, 0x19, NPCSM_ACTION_22, 2, 0);
            npcsm_log(sm, "magnetic field: lifted (MagneticFieldEnter)");
            return;
        case NPCSM_THROWN:
            /* AI mode 8, then the character's part: the host ends in its CFatalState */
            ai_mode(sm, 8);
            npcsm_log(sm, "magnetic field: thrown (direction %.3f %.3f %.3f, power %.2f)", sm->th_dir[0], sm->th_dir[1],
                      sm->th_dir[2], sm->th_power);
            if (sm->h.thrown) sm->h.thrown(sm->h.u, sm->th_dir, sm->th_power);
            return;
        case NPCSM_KNOCKBACK:
            ai_mode(sm, 5);
            ai_end(sm);
            if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
            /* request 0x27 (action state 0x23: the AnimationSet's Knockback, the entry the direction gave), token
             * KnockbackAnimDone, b 3 */
            if (sm->h.act_accept) sm->h.act_accept(sm->h.u, 0x27, NPCSM_KNOCK_DONE, 3, sm->knock_entry);
            {
                static const char *const KN[5] = { "KnockFront", "KnockBack", "KnockRight", "KnockLeft",
                                                   "KnockInPlace" };
                npcsm_log(sm, "knock-back: %s", KN[sm->knock_entry >= 0 && sm->knock_entry < 5 ? sm->knock_entry : 4]);
            }
            return;
        case NPCSM_TAKE_MELEE_HIT:
        case NPCSM_MELEE_STUNNED:
        case NPCSM_MELEE_FATAL: melee_enter(sm, st); return;
        case NPCSM_IDLE:
            vision(sm, "Idle");
            ai_mode(sm, 1);
            ai_end(sm);
            if (engaged(sm)) {
                go(sm, NPCSM_ATTACK);
                return;
            }
            if (field_gag(sm, "IdleGagScript")) return;
            if (!sm->cur) {
                if (choose_and_start(sm)) return;
                post_choose(sm, NPCSM_IDLE);
            }
            return;
        case NPCSM_ALERT:
            vision(sm, "Alert");
            ai_mode(sm, 3);
            ai_end(sm);
            if (field_gag(sm, "AlertGagScript")) return;
            pick_target(sm);
            if (!sm->cur && !choose_and_start(sm)) post_choose(sm, NPCSM_ALERT);
            eagl_timer_start(&sm->t_alert_rest, 40.0f, NPCSM_ALERT_REST);
            return;
        case NPCSM_GAG:
            /* the director's current field_gag (+4) forgotten without its action's exit (the exit has already run it
             * when the soldier left CGagState, a gag started on one in it included);
             * vision Idle, AI mode 1, the behaviour ended, then the sub-state
             * CGagNoInterruptionState */
            vision(sm, "Idle");
            ai_mode(sm, 1);
            ai_end(sm);
            sm->gag_int = 2;
            return;
        case NPCSM_ATTACK:
            eagl_percept_vision(sm->ag, 1000.0f, 359, 359);
            if (sm->ag->enc && eagl_percept_select(sm->ag)) {
                ai_mode(sm, 4);
                return;
            }
            if (!sm->ag->enc) eagl_percept_clear(sm->ag);
            go(sm, NPCSM_ALERT);
            return;
    }
}

/* (CIdleState 0x65 / 0x66) and (CAlertState): a stimulus (eagl_hear.c) from an agent. The
 * position is the encounter's investigate point (a random CommandPoint of its ThreatPoints, drawing the
 * game's generator), else the source's (feet; alert:, the eye: +1.5, crouched +0.8); the
 * encounter's table notes it; idle then goes to CAlertState. A stimulus without a source is ignored. */
static void heard(EaglNpcSM *sm, const EaglNpcMsg *m, int alert) {
    if (!m->src) return;
    float p[3];
    if (!eagl_percept_enc_threat_point(sm->ag->enc, p)) { /* state */
        p[0] = m->src->pos[0];
        p[1] = m->src->pos[1];
        p[2] = m->src->pos[2];
        if (alert) p[2] += m->src->crouch ? 0.8f : 1.5f;
    }
    if (sm->ag->enc) eagl_percept_enc_note(sm->ag->enc, m->src, p);
    if (!alert) go(sm, NPCSM_ALERT);
}
static void bumped(EaglNpcSM *sm, const EaglNpcMsg *m) {
    if (m->src && m->src->team != sm->ag->team && sm->ag->enc) eagl_percept_enc_learn(sm->ag->enc, m->src);
}
static int can_alert(const EaglNpcSM *sm) {
    (void)sm;
    return 1;
} /* AI +0x33e8 is 0 or 0x14 (melee states: none) */

/* ---------------------------------------------------------------- melee */
static float npc_health(EaglNpcSM *sm) {
    return sm->h.health ? sm->h.health(sm->h.u) : 1.0f;
}
static float now(EaglNpcSM *sm) {
    return sm->h.now ? sm->h.now(sm->h.u) : 0.0f;
}
static void set_reaction(EaglNpcSM *sm, const char *r) { /* AI */
    snprintf(sm->hit_reaction, sizeof(sm->hit_reaction), "%s", r ? r : "");
}
static void melee_store(EaglNpcSM *sm, const EaglNpcMelee *m) { /* root +0x144 = the message */
    sm->melee_msg = *m;
    snprintf(sm->melee_reaction, sizeof(sm->melee_reaction), "%s", m->reaction ? m->reaction : "");
    sm->melee_msg.reaction = sm->melee_reaction;
}
/* with my team not 1, the attacker player's (msg +8, not 0xff) WeaponScoringEvent
 * {n, the message's weapon type +0x10} / ObjectScoringEvent {n} (the player's) */
static void melee_score(EaglNpcSM *sm, int kind, int n, const EaglNpcMelee *m) {
    if ((sm->ag && sm->ag->team == 1) || !m || m->player < 0) return;
    if (kind)
        eagl_stats_object_event(m->player, n);
    else
        eagl_stats_weapon_event(m->player, m->wtype, n);
}
static void melee_damage(EaglNpcSM *sm, float d, int mode) {
    if (sm->h.damage) sm->h.damage(sm->h.u, d, mode);
}
static void dmg_message(EaglNpcSM *sm) { /* root */
    if (sm->dmg_msg_sent) return;
    sm->dmg_msg_sent = 1;
    if (sm->h.dmg_msg) sm->h.dmg_msg(sm->h.u); /* ("NPCDamageMessage") */
}
void eagl_npcsm_damage_message(EaglNpcSM *sm) {
    if (sm) dmg_message(sm);
}
int eagl_npcsm_gag_hit(EaglNpcSM *sm) {
    if (!sm || sm->state != NPCSM_GAG || sm->gag_int != 2) return 0;
    dmg_message(sm);
    return 1;
}
/* CTakeMeleeHitState: the stun / knock-back / pain counts and percentages (the knock-back count reads
 * MinKnockHitCount twice) */
static void tmh_reset(EaglNpcSM *sm) {
    float (*f)(void *, const char *, float) = sm->h.arch_f;
    int (*I)(void *, const char *, int) = sm->h.arch_i;
    void *u = sm->h.u;
    sm->tmh.pct[0] = f ? f(u, "StunReactionPercentage", 0.0f) : 0.0f;
    sm->tmh.pct[1] = f ? f(u, "KnockBackReactionPercentage", 0.0f) : 0.0f;
    sm->tmh.pct[2] = f ? f(u, "PainReactionPercentage", 0.0f) : 0.0f;
    static const char *const LO[3] = { "MinStunHitCount", "MinKnockHitCount", "MinPainHitCount" };
    static const char *const HI[3] = { "MaxStunHitCount", "MinKnockHitCount", "MaxPainHitCount" };
    for (int k = 0; k < 3; k++) { /* then truncated */
        int lo = I ? I(u, LO[k], 0) : 0, hi = I ? I(u, HI[k], 0) : 0;
        sm->tmh.thr[k] = (int)frand(sm, (float)lo, (float)hi);
        sm->tmh.cnt[k] = 0;
    }
}
static void tmh_enter(EaglNpcSM *sm) {
    const EaglNpcMelee *m = &sm->melee_msg;
    float t = now(sm) - sm->tmh.last_t;
    float combo = sm->h.arch_f ? sm->h.arch_f(sm->h.u, "MaxTimeBetweenComboHits", 0.0f) : 0.0f; /* health +0xc */
    if (combo < t) tmh_reset(sm);
    sm->tmh.stun = 0;
    sm->tmh.saved = sm->mstate;
    ai_end(sm);
    if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
    /* the AI's melee context +0x58 moved by the punch's side (only the NPC melee mode reads it);
     * with damage, (DeltaComposureTookMeleeDamage on AI +0x2f70): not ported */
    int allow = sm->h.arch_i ? sm->h.arch_i(sm->h.u, "AllowHitReaction", 0) : 0;
    if (allow && 0.0f < m->damage) {
        int cand[3], n = 0;
        for (int k = 0; k < 3; k++) {
            if (sm->tmh.thr[k] == 0) continue;
            if (++sm->tmh.cnt[k] < sm->tmh.thr[k]) continue;
            if (frand(sm, 0.0f, 100.0f) <= sm->tmh.pct[k]) cand[n++] = k; /* 0x42c80000 */
        }
        const char *r = m->reaction;
        if (n) {
            int c = cand[random_u32(sm) % (uint32_t)n]; /* % n */
            float h = npc_health(sm);
            if (c == 0) {
                /* (HitPoints x StunMaxHPPercentage x NPCHealth<difficulty> + 1) x 0.01;
                 * the attached list AI +0x33d4 is empty for soldiers */
                float hpts = sm->h.arch_i ? (float)sm->h.arch_i(sm->h.u, "HitPoints", 0) : 0.0f;
                float pct = sm->h.arch_f ? sm->h.arch_f(sm->h.u, "StunMaxHPPercentage", 0.0f) : 0.0f;
                float thr = (hpts * pct * sm->h.health_mult + 1.0f) * 0.01f;
                npcsm_log(sm, "melee: stun candidate: health %.2f, threshold %.2f", h, thr);
                if (!(thr < h)) {
                    go(sm, NPCSM_MELEE_STUNNED);
                    return;
                }
                /* the original plays the uninitialised stack buffer's string here; GERA the message's */
            } else
                r = c == 1 ? "NPCKnockback" : "NPCPain";
            tmh_reset(sm);
        }
        set_reaction(sm, r);
        if (sm->h.act_post) sm->h.act_post(sm->h.u, 0xf, NPCSM_ACTION_22, 2, 0);
        sm->tmh.last_t = now(sm);
        return;
    }
    if (m->damage == 0.0f) {
        set_reaction(sm, m->reaction);
        if (sm->h.act_post) sm->h.act_post(sm->h.u, 0xf, NPCSM_ACTION_22, 2, 0);
    }
}
static void melee_enter(EaglNpcSM *sm, int st) {
    switch (st) {
        case NPCSM_TAKE_MELEE_HIT: tmh_enter(sm); return;
        case NPCSM_MELEE_STUNNED:
            ai_end(sm);
            if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
            /* +0xa94 / +0xd1c /, speech 8 */
            if (sm->h.stunned) sm->h.stunned(sm->h.u, 0);
            ai_end(sm);
            ai_mode(sm, 9);
            sm->mstate = 6;
            /* (root: Melee_NPC_Punch_lg on the character: the host's stunned hook plays it)
             */
            if (sm->h.act_post) sm->h.act_post(sm->h.u, 0x17, -1, 2, 0); /* state 0x11: MeleeStun */
            {
                float t = sm->stun_time;
                if (t < 0.0f)
                    t = (sm->h.arch_f ? sm->h.arch_f(sm->h.u, "StunTime", 0.0f) : 0.0f) * 59.94f;
                eagl_timer_start(&sm->t_stun, t, NPCSM_STUN_TIMER);
            }
            sm->stun_time = -1.0f;
            sm->stunned_flag = 1;
            return;
        case NPCSM_MELEE_FATAL:
            ai_end(sm);
            if (sm->h.melee_fatal) sm->h.melee_fatal(sm->h.u); /* health 0, dead */
            if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
            npcsm_log(
                sm,
                "melee: CMeleeFatalState: the target component is not ported");
            if (sm->h.act_post) sm->h.act_post(sm->h.u, 0x1a, NPCSM_ACTION_22, 2, 0); /* state 0x14: MeleeDeath */
            if (sm->h.mut_death) sm->h.mut_death(sm->h.u);                            /* the NPCMutator's */
            return;
    }
}
/* the root's 0x37 */
static void melee_root(EaglNpcSM *sm, const EaglNpcMelee *m) {
    /* the AI's shield delay restarts on every melee hit (+0x33c4 = +0x33bc); with the eye shield up (the bosses') the
     * shield discharges instead: the melee message {player 0xff, +0xc this AI, damage = the energy
     * x DischargeModifier}, all the energy taken and 0x57 to the attacker (an NPC: the
     * message's +0xc; a player: its node's AI), this root's as the sender */
    eagl_npcsm_shield_restart(sm);
    if (eagl_npcsm_shield_up(sm)) {
        EaglNpcMelee sh = { sm->sh.e * eagl_eye_shield_discharge(), NULL, 0, -1, sm->ag, 0 };
        EaglAgent *to = m->player >= 0 ? NULL : m->attacker; /* (NULL: the player) */
        npcsm_log(sm, "eye shield: meleed with %.1f energy: discharge %.1f at %s", sm->sh.e, sh.damage,
                  to ? "an NPC" : "the player");
        eagl_npcsm_shield_add(sm, 0.0f - sm->sh.e);
        if (sm->h.shock) sm->h.shock(sm->h.u, to, &sh);
        return;
    }
    melee_store(sm, m);
    dmg_message(sm);
    melee_damage(sm, m->damage, 2);
    melee_score(sm, 0, 1, m);
    if (npc_health(sm) <= 0.0f) {
        set_reaction(sm, sm->melee_msg.reaction);
        go(sm, NPCSM_MELEE_FATAL);
        melee_score(sm, 0, 2, m);
        melee_score(sm, 1, 5, m);
        return;
    }
    if (m->type == 8 || m->type == 9) eagl_npcsm_to_behavior(sm, NPCSM_MELEE_HIT);
    switch (sm->mstate) {
        case 0:
        case 1:
        case 4:
        case 5:
        case 6: go(sm, NPCSM_TAKE_MELEE_HIT);
        default: break;
    }
}
/* a second hit while reacting or stunned: 10000 to the health alone */
static void melee_again_x(EaglNpcSM *sm, const EaglNpcMelee *m, int stunned) {
    float d = 10000.0f;
    melee_damage(sm, d, 0);
    if (m) {
        melee_store(sm, m);
        set_reaction(sm, sm->melee_msg.reaction);
        melee_score(sm, 0, 1, m);
    }
    if (npc_health(sm) <= 0.0f) {
        melee_score(sm, 0, 2, m);
        melee_score(sm, 1, 5, m);
        /* (CMeleeStunnedState) only: a player attacker (msg +8 != -1) whose AI exists: PlayerShotFriendly */
        if (stunned && m && m->player >= 0 && sm->h.shot_friendly) sm->h.shot_friendly(sm->h.u);
        go(sm, NPCSM_MELEE_FATAL);
    }
}
static void melee_again(EaglNpcSM *sm, const EaglNpcMelee *m) {
    melee_again_x(sm, m, 0);
}
static int melee_handle(EaglNpcSM *sm, const EaglNpcMsg *m) {
    const EaglNpcMelee *mm = m->data;
    switch (sm->state) {
        case NPCSM_TAKE_MELEE_HIT: /* table */
            if (m->id == NPCSM_MELEE_HIT) {
                melee_again(sm, mm);
                return 1;
            }
            if (m->id == NPCSM_ACTION_22) {
                if (sm->tmh.stun) {
                    go(sm, NPCSM_MELEE_STUNNED);
                    sm->tmh.stun = 0;
                    return 1;
                }
                go(sm, pick_target(sm) ? NPCSM_ATTACK : NPCSM_ALERT);
                return 1;
            }
            return 0;
        case NPCSM_MELEE_STUNNED: /* table */
            if (m->id == NPCSM_STUN_TIMER) {
                go(sm, pick_target(sm) ? NPCSM_ATTACK : NPCSM_ALERT);
                return 1;
            }
            if (m->id == NPCSM_MELEE_HIT) {
                melee_again_x(sm, mm, 1);
                return 1;
            }
            if (m->id == NPCSM_FIELD_BUMP && m->data) {
                /* the action cleared and request 1 (stand, token -1);: the message's vector as the knock-back's
                 * direction; CKnockBackState */
                if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
                if (sm->h.act_accept) sm->h.act_accept(sm->h.u, 1, -1, 2, 0);
                const float *v = m->data;
                float d[3] = { v[0], v[1], v[2] };
                int entry = sm->h.knock_entry ? sm->h.knock_entry(sm->h.u, d) : 4;
                npcsm_log(sm, "bumped by a ragdoll while stunned: CKnockBackState entry %d", entry);
                eagl_npcsm_knockback(sm, entry);
                return 1;
            }
            if (m->id == NPCSM_EYE_SHOCK) { /* (the table's later 0x57 row wins) */
                melee_score(sm, 1, 9, mm);
                set_reaction(sm, "Shocked");
                npcsm_log(sm, "eye shield: shocked while stunned: CMeleeFatalState (Shocked)");
                go(sm, NPCSM_MELEE_FATAL);
                return 1;
            }
            return 0;
        case NPCSM_MELEE_FATAL:                                           /* table */
            if (m->id == NPCSM_MINIBOSS_DIED || m->id == 0x239) return 1;
            if (m->id == NPCSM_ACTION_22) {
                if (!sm->fatal_done) {
                    sm->fatal_done = 1;
                    /* MarkForDestroy in 179.82 v-blanks and the fade (3, 0.5): the character's side
                     * (eagl_char.c npc_death_done, from the same 0x22 telegram) */
                }
                return 1;
            }
            return m->id == NPCSM_MELEE_HIT || m->id == NPCSM_BULLET_HIT || m->id == NPCSM_EYE_SHOCK ||
                   m->id == NPCSM_FIELD_BUMP;
    }
    return 0;
}
int eagl_npcsm_melee_bullet(EaglNpcSM *sm) {
    if (sm->state == NPCSM_MELEE_FATAL) return 1;
    if (sm->state != NPCSM_TAKE_MELEE_HIT) return 0;
    /* 10000 to the health alone; the attacker's telegram 0x16 (not ported); dead: and
     * CMeleeFatalState */
    melee_damage(sm, 10000.0f, 0);
    npcsm_log(sm, "melee: shot while reacting to a melee hit: 10000 health damage");
    if (npc_health(sm) <= 0.0f) go(sm, NPCSM_MELEE_FATAL);
    return 1;
}

/* ---------------------------------------------------------------- CMeatshieldedState. Entered from the root's 0x3f /
 * 0x39 (the telegram kept at root +0x388) from any state that does
 * not take it first (CTakeMeleeHitState and CKnockBackState swallow 0x39 / 0x3f) */
static EaglNpcMsGrab g_ms_grab_msg;
static void meat_enter(EaglNpcSM *sm) {
    const EaglNpcMsGrab *g = &g_ms_grab_msg;
    sm->ms_pending = 1; /* +0x3c */
    ai_mode(sm, 5);
    ai_end(sm);
    /* +0xa94 / +0xd1c = 0 */
    if (sm->h.ms_flags) sm->h.ms_flags(sm->h.u, 0);
    /* AI */
    if (sm->h.target_clear) sm->h.target_clear(sm->h.u);
    if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
    /* request 0x12 (state 0xd: MeleeMeatshieldBackPVN / Front) for a player's grab, 0x11 (state 0xc: MeleeMeatshield /
     * Front) for an NPC's; token 0x22, b 2, c = forward */
    if (sm->h.act_accept) sm->h.act_accept(sm->h.u, g->player ? 0x12 : 0x11, NPCSM_ACTION_22, 2, g->forward);
    if (sm->h.ms_hide) sm->h.ms_hide(sm->h.u, 1);
    EaglAgent *gr = sm->ms_grabber;
    if (gr && ms_is_player(sm, gr)) {
        /* the offset: a half turn (rows (-1, 0, 0), (0, -1, 0)) when forward; mode 4 (turned with the player, not
         * moved) */
        float t[3] = { 0, 0, 0 };
        ms_attach(sm, gr, 4, g->forward, t);
        /* +0xd00 is the player now: the proxy's layer 0x1f, the hit body none (0xff) */
        if (sm->h.ms_layer) sm->h.ms_layer(sm->h.u, -1);
    }
    speech(sm, 0x11);                                               /* AI */
    if (sm->h.user_msg) sm->h.user_msg(sm->h.u, "NPCMeatshielded");
    npcsm_log(sm, "meat shield: grabbed by %s (%s%s)", gr && gr->name ? gr->name : "?",
              g->player ? "a player, request 0x12" : "an NPC, request 0x11", g->forward ? ", from the front" : "");
}
static void meat_hold(EaglNpcSM *sm) {
    if (sm->ms_partner && ms_is_player(sm, sm->ms_partner)) {
        /* state 0xf: MeleePVNStruggleMeatshield */
        if (sm->h.act_accept) sm->h.act_accept(sm->h.u, 0x14, NPCSM_ACTION_22, 2, 0);
        /* state 0xe: MeleeStruggleMeatshield */
    } else if (sm->h.act_post)
        sm->h.act_post(sm->h.u, 0x13, -1, 2, 0);
}
/* a captor (+0xd00 an NPC) lets go: its link cleared, then this AI's */
static void meat_unlink_captor(EaglNpcSM *sm) {
    EaglNpcSM *c = ms_sm_of(sm, sm->ms_partner);
    if (!c) return;
    ms_link(c, NULL, 1);
    ms_detach(sm);
}
static void meat_fatal_reaction(EaglNpcSM *sm, const char *r) {
    set_reaction(sm, r); /* AI */
    go(sm, NPCSM_MELEE_FATAL);
}
static int meat_handle(EaglNpcSM *sm, const EaglNpcMsg *m) { /* table */
    switch (m->id) {
        /* the grab's request ended */
        case NPCSM_ACTION_22: {
            sm->ms_pending = 0;
            /* a player: +0xd04 = the grabber */
            if (sm->ms_partner && ms_is_player(sm, sm->ms_partner)) {
                sm->ms_saved = sm->ms_grabber;
                return 1;
            }
            meat_hold(sm);
            /* an NPC captor: attached in mode 1 at (-0.09032, 0.36012, 0) in its frame, no flip
             */
            ms_detach(sm);
            float t[3] = { -0.09031999856233597f, 0.3601199984550476f, 0.0f };
            ms_attach(sm, sm->ms_grabber, 1, 0, t);
            sm->ms_saved = NULL;
            return 1;
        }
        /* 0x40 / the hit's token 0x40 */
        case NPCSM_MS_HOLD: meat_hold(sm); return 1;
        case NPCSM_MS_FREE:
        case NPCSM_MS_FREE2:
            ms_detach(sm);
            if (sm->h.ms_layer) sm->h.ms_layer(sm->h.u, 3);
            go(sm, NPCSM_MELEE_STUNNED);
            return 1;
        case NPCSM_MS_DEATH:
            if (sm->h.set_health) sm->h.set_health(sm->h.u, 0.0f);
            if (sm->h.ms_layer) sm->h.ms_layer(sm->h.u, 3);
            meat_fatal_reaction(sm, "Meatshield");
            return 1;
        case NPCSM_MS_NECKSNAP:
            if (sm->h.set_health) sm->h.set_health(sm->h.u, 0.0f);
            ai_mode(sm, 8);
            set_reaction(sm, "NeckSnap");
            speech(sm, 9);
            go(sm, NPCSM_MELEE_FATAL);
            return 1;
        case NPCSM_MS_SUFFOCATE:
            if (sm->h.set_health) sm->h.set_health(sm->h.u, 0.0f);
            if (sm->ms_partner) ms_send(sm, sm->ms_partner, NPCSM_MS_SUFFOCATED);
            meat_fatal_reaction(sm, "Suffocate");
            return 1;
        /* state 0x10 MeatShieldHit */
        case NPCSM_MS_HIT:
            if (sm->h.act_accept_field) sm->h.act_accept_field(sm->h.u, 0x15, NPCSM_MS_TOKEN_40, 3, "MeatShieldHit");
            return 1;
        case NPCSM_MELEE_HIT:
            if (m->data) {
                const EaglNpcMelee *mm = m->data;
                melee_damage(sm, mm->damage, 2); /* root */
                if (npc_health(sm) <= 0.0f) {
                    melee_score(sm, 1, 5, mm);
                    meat_unlink_captor(sm);
                    melee_store(sm, mm);
                    meat_fatal_reaction(sm, sm->melee_msg.reaction);
                }
            }
            return 1;
        case 0x239:
        case 0x23a: {
            /* 0x239: the spawner's Kill / Freeze removes the held hostage; 0x23a: it fell below
             * z -250. The proxy's layer 10; held by an NPC captor that still links it (+0xd00's AI, its
             * +0x33e8): this AI's behaviour ended, 0x50 to its owner and the death notice; else the
             * holder (a player) gets 0x3b (its melee request: the neck snap) */
            if (sm->h.ms_layer) sm->h.ms_layer(sm->h.u, 10);
            EaglNpcSM *c = sm->ms_partner ? ms_sm_of(sm, sm->ms_partner) : NULL;
            if (c && c->ms_link) {
                ai_end(sm);
                /* the NPCMutator's */
                if (sm->h.mut_death) sm->h.mut_death(sm->h.u);
                sm->notice = 1;
                npcsm_log(
                    sm,
                    "meat shield: %#x: removed while held by an NPC: 0x50 to the owner and (GERA: the spawner's removal)",
                    (unsigned)m->id);
                return 1;
            }
            if (sm->ms_partner) ms_send(sm, sm->ms_partner, 0x3b);
            npcsm_log(sm, "meat shield: %#x: removed while held%s", (unsigned)m->id,
                      sm->ms_partner ? ": 0x3b to the holder" : "");
            return 1;
        }
    }
    return 0;
}
int eagl_npcsm_is_meatshielded(const EaglNpcSM *sm) {
    return sm && sm->state == NPCSM_MEATSHIELDED;
}
int eagl_npcsm_ms_npc_held(EaglNpcSM *sm) { /* NPC-captor test */
    EaglNpcSM *c = sm && sm->ms_partner ? ms_sm_of(sm, sm->ms_partner) : NULL;
    return c && c->ms_link;
}
int eagl_npcsm_ms_player_held(EaglNpcSM *sm) { /* +0xd00 is the player's AI */
    return sm && ms_is_player(sm, sm->ms_partner);
}
/* GERA: the engine keeps these as weak handles (the AI's +0x14 anchor), null once the other character is destroyed;
 * GERA frees a removed soldier's AI, so the others drop it here first */
void eagl_npcsm_forget(EaglNpcSM *sm, const EaglNpcSM *gone, const EaglAgent *ga) {
    if (!sm) return;
    /* CUseMeatShieldBehavior +0x54 */
    if (gone && sm->ms_cand == gone) sm->ms_cand = NULL;
    if (gone && sm->ms_link == gone) sm->ms_link = NULL; /* +0x33e8 */
    /* +0xd00 (and the placement) */
    if (ga && sm->ms_partner == ga) ms_detach(sm);
    if (ga && sm->ms_grabber == ga) sm->ms_grabber = NULL;
    if (ga && sm->ms_saved == ga) sm->ms_saved = NULL;
}
/* the current behaviour's; kind 1: fire_msg; kind 2 (the damage): the
 * meat-shield behaviours, the others 0 */
int eagl_npcsm_cur_takes(const EaglNpcSM *sm, int kind) {
    if (!sm || !sm->cur) return 0;
    const EaglBehClass *c = sm->cur->c;
    if (c->takes) return c->takes(sm->cur, kind);
    if (kind == 1) return c->fire_msg != 0;
    if (kind == 2) return c == &C_MS_USE || c == &C_MS_MOVE || c == &C_MS_ATTACK || c == &C_MS_DROP;
    return 0;
}
void eagl_npcsm_meat_anim(EaglNpcSM *sm, int type, uint32_t value) {
    if (type == 0xcb0e) {
        /* the struggle's attach to the grabber kept (+0xd04): mode 2 (the player's camera matrix), no turn; the offset
         * (-0.05, 0.42, -1.72) with a value, else (0.44, 0, -1.64) (..) */
        float a[3] = { -0.05f, 0.42f, -1.72f }, b[3] = { 0.44f, 0.0f, -1.64f };
        if (sm->ms_saved) ms_attach(sm, sm->ms_saved, 2, 0, value ? a : b);
        return;
    }
    /* the captor's MeatShieldKill */
    if ((type == 0xcb1c || type == 0xcb1d) && sm->ms_link) {
        EaglNpcMsg m = { type == 0xcb1c ? NPCSM_MS_NECKSNAP : NPCSM_MS_SUFFOCATE, sm->ag, 0, NULL };
        eagl_npcsm_send(sm->ms_link, &m);
    }
}
/* (after the damage) */
int eagl_npcsm_meat_bullet(EaglNpcSM *sm) {
    if (sm->state != NPCSM_MEATSHIELDED) return 0;
    if (0.0f < npc_health(sm)) {
        if (sm->ms_partner) ms_send(sm, sm->ms_partner, NPCSM_MS_HOSTAGE_HIT);
        return 1;
    }
    if (sm->h.set_health) sm->h.set_health(sm->h.u, 0.0f);
    if (sm->ms_partner) {
        ms_send(sm, sm->ms_partner, NPCSM_MS_DEATH);
        meat_unlink_captor(sm);
    }
    if (sm->h.stance) sm->h.stance(sm->h.u, 3); /* AI */
    npcsm_log(sm, "meat shield: the hostage was shot dead: CFatalState");
    return 2;
}

static void field_ready(EaglNpcSM *sm) {
    /* +0x40 = 1; the action cleared and request 0x19 (token 0x22) again (state 0x13 swallows a new 0x19: the entry
     * plays on); 0x5b to the sender (the player's script: the field ready to throw) */
    sm->mf_ready = 1;
    if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
    if (sm->h.act_accept) sm->h.act_accept(sm->h.u, 0x19, NPCSM_ACTION_22, 2, 0);
    npcsm_log(sm, "magnetic field: ready (0x5b to the player)");
    if (sm->mf_src) ms_send(sm, sm->mf_src, 0x5b);
}
static int handle(EaglNpcSM *sm, const EaglNpcMsg *m) { /* the active state's map */
    switch (sm->state) {
        case NPCSM_MAGFIELD: /* table */
            switch (m->id) {
                case NPCSM_ACTION_22:
                case NPCSM_FIELD_READY: field_ready(sm); return 1;
                case NPCSM_TOKEN_24:
                    /* request 0x18 (state 0x12: MagneticFieldFloat) with the token 0x23 */
                    if (sm->h.act_accept) sm->h.act_accept(sm->h.u, 0x18, 0x23, 2, 0);
                    return 1;
                case 0x23: return 1;
                case NPCSM_FIELD_RELEASE:
                    if (sm->ag && sm->ag->mode != 8 && sm->mf_src) ms_send(sm, sm->mf_src, 0x5c);
                    return 1;
                case 0x239:
                case 0x23a:
                    /* 0x5c to the player; then (as NPC branch) the behaviour ended, 0x50 to the owner, the
                     * death notice, the timer stopped: GERA removes the soldier right after the spawner's 0x239,
                     * and after 0x23a (eagl_char.c npc_fell) */
                    if (sm->mf_src) ms_send(sm, sm->mf_src, 0x5c);
                    ai_end(sm);
                    /* the NPCMutator's */
                    if (sm->h.mut_death) sm->h.mut_death(sm->h.u);
                    sm->notice = 1;
                    eagl_timer_stop(&sm->t_field);
                    return 1;
                case NPCSM_MELEE_HIT:
                case 0x31:
                case 0x33:
                case 0x34:
                case NPCSM_FIELD_GRAB:
                case NPCSM_FORCE_BEHAVIOR:
                case NPCSM_FORCE_TARGET:
                case NPCSM_FIELD_BUMP:
                case NPCSM_EYE_SHOCK:
                case NPCSM_MS_GRAB2:
                case NPCSM_MS_GRAB: return 1;
            }
            /* (MSGID_CommitForcedDeath / MSGID_CommitSuicide / 0x238: 0x5c to the player first; GERA's scripts do not
             * send them to soldiers) */
            return 0;
        case NPCSM_THROWN: /* table */
            /* (its Enter has already left it for CFatalState: EndHurtlingHitWall / Ground, HitWallAnimDone, 0xe2 and
             * 0x17c are never seen) */
            return m->id == NPCSM_BULLET_HIT || m->id == 0x4a;
        case NPCSM_KNOCKBACK: /* table */
            if (m->id == NPCSM_KNOCK_DONE) {
                go(sm, pick_target(sm) ? NPCSM_ATTACK : NPCSM_ALERT);
                return 1;
            }
            /* 0x31 / 0x33 / 0x34 / 0x57 / 0x58 / 0x39 (the meat shield's grab): ignored */
            return m->id == 0x31 || m->id == 0x33 || m->id == 0x34 || m->id == 0x57 || m->id == 0x58 ||
                   m->id == NPCSM_MS_GRAB2;
        case NPCSM_MEATSHIELDED: return meat_handle(sm, m);
        case NPCSM_TAKE_MELEE_HIT:
        case NPCSM_MELEE_STUNNED:
        case NPCSM_MELEE_FATAL: return melee_handle(sm, m);
        /* CFatalState: no behaviours */
        case NPCSM_FATAL:
            /* table (nothing): 0x2e (eagl_char.c npc_damage), 0x37 (the melee hit), 0x31, 0x33, 0x34;
             * and, written at start-up: MSGID_CommitForcedDeath, MSGID_CommitSuicide, 0x239, ForceBehavior,
             * NPCForceTarget, 0x58, 0xce, MiniBossDied, 0xd9 (eagl_chars_npc_direct). Its other rows: 0x22 ->,
             * MarkForDestroy ->, StartFadeoutTimerEvent ->. The behaviours' messages (choose, done,
             * re-evaluate, the perception's news, BumpedByPlayer, the move's end) reach no behaviour here */
            return m->id == NPCSM_MINIBOSS_DIED || m->id == 0x239 || m->id == NPCSM_CHOOSE ||
                   m->id == NPCSM_BEHAVIOR_DONE || m->id == NPCSM_REEVALUATE || m->id == NPCSM_WEAPON_FIRE ||
                   m->id == NPCSM_TARGET_NEWS || m->id == NPCSM_HEARD_65 || m->id == NPCSM_HEARD_66 ||
                   m->id == NPCSM_BUMPED || m->id == NPCSM_MOVE_DONE || m->id == NPCSM_FIELD_BUMP ||
                   m->id == NPCSM_MELEE_HIT || m->id == NPCSM_FORCE_BEHAVIOR || m->id == NPCSM_FORCE_TARGET ||
                   m->id == 0x31 || m->id == 0x33 || m->id == 0x34;
        case NPCSM_GAG:
            if (m->id == NPCSM_MINIBOSS_DIED) return 1; /* CGagState */
            /* the sub-states first: CGagNoInterruptionState and CGagHitReactionsOnlyState
             * take 0x80 / 0x65 / 0x66 and do nothing; CGagAllInterruptionState has none, so CGagState's own
             * do */
            if (sm->gag_int != 0 && (m->id == NPCSM_TARGET_NEWS || m->id == NPCSM_HEARD_65 || m->id == NPCSM_HEARD_66))
                return 1;
            /* CGagNoInterruptionState: the meat shield's grabs (0x39 / 0x3f) as the hits, alone */
            if (sm->gag_int == 2 && (m->id == NPCSM_MS_GRAB || m->id == NPCSM_MS_GRAB2)) {
                dmg_message(sm);
                return 1;
            }
            /* its 0x3e (the field's throw) as the hits too, 0x58 (a ragdoll's bump) dropped */
            if (sm->gag_int == 2 && m->id == NPCSM_FIELD_THROW) {
                dmg_message(sm);
                return 1;
            }
            if (sm->gag_int == 2 && m->id == NPCSM_FIELD_BUMP) return 1;
            if (m->id == NPCSM_MELEE_HIT && m->data) {
                if (sm->gag_int == 2) {
                    dmg_message(sm);
                    return 1;
                } /* no damage */
                const EaglNpcMelee *mm = m->data; /* CGagState */
                melee_damage(sm, mm->damage, 2);
                if (npc_health(sm) <= 0.0f) {
                    melee_score(sm, 1, 5, mm);
                    melee_store(sm, mm);
                    set_reaction(sm, sm->melee_msg.reaction);
                    /* (the gag's end first) */
                    go(sm, NPCSM_MELEE_FATAL);
                }
                return 1;
            }
            switch (m->id) { /* CGagState, table */
                case NPCSM_TARGET_NEWS: go(sm, NPCSM_ATTACK); return 1;
                case NPCSM_HEARD_65:
                case NPCSM_HEARD_66: heard(sm, m, 0); return 1;
                case NPCSM_GAG_ANIM_DONE:
                case NPCSM_MOVE_DONE: /* director */
                    if (sm->h.gag_event) sm->h.gag_event(sm->h.u, m->id);
                    return 1;
                case NPCSM_SPOOFED: return 1; /* (as CIdleState's) */
                case NPCSM_CHOOSE:
                case NPCSM_BEHAVIOR_DONE:
                case NPCSM_REEVALUATE:
                    return 1; /* no behaviour runs */
                /* swallowed (not the
                 * root's re-choose) */
                case NPCSM_FORCE_BEHAVIOR: return 1;
                case NPCSM_WEAPON_FIRE: /* (0xce) */
                    if (sm->h.fire_setup) sm->h.fire_setup(sm->h.u);
                    return 1;
            }
            return 0;
        case NPCSM_IDLE: /* table */
            switch (m->id) {
                case NPCSM_HEARD_65:
                case NPCSM_HEARD_66: heard(sm, m, 0); return 1;
                case NPCSM_TARGET_NEWS: go(sm, NPCSM_ATTACK); return 1;
                case NPCSM_CHOOSE:
                    if (!sm->cur) {
                        if (choose_and_start(sm)) return 1;
                        post_choose(sm, NPCSM_IDLE);
                    }
                    return 1;
                case NPCSM_SURPRISE_DONE:
                case NPCSM_SPOOFED: go(sm, NPCSM_ALERT); return 1;
                case NPCSM_BEHAVIOR_DONE:
                    ai_end(sm);
                    if (!sm->cur) {
                        if (choose_and_start(sm)) return 1;
                        post_choose(sm, NPCSM_IDLE);
                    }
                    return 1;
                case NPCSM_BUMPED: bumped(sm, m); return 1;
            }
            return 0;
        case NPCSM_ALERT: /* table */
            switch (m->id) {
                case NPCSM_HEARD_65:
                case NPCSM_HEARD_66: heard(sm, m, 1); return 1;
                case NPCSM_TARGET_NEWS: go(sm, NPCSM_ATTACK); return 1;
                case NPCSM_CHOOSE:
                    if (!sm->cur) {
                        if (choose_and_start(sm)) return 1;
                        post_choose(sm, NPCSM_ALERT);
                    }
                    return 1;
                case NPCSM_SPOOFED:
                    if (!eagl_percept_has_target(sm->ag)) pick_target(sm);
                    return 1;
                case NPCSM_REEVALUATE: {
                    int r = ai_rechoose(sm);
                    if (r == 2) {
                        ai_end(sm);
                        if (ai_start(sm)) {
                            eagl_timer_stop(&sm->t_choose[NPCSM_ALERT]);
                            return 1;
                        }
                    } else if (r == 1)
                        return 1;
                    else
                        ai_end(sm);
                    post_choose(sm, NPCSM_ALERT);
                    return 1;
                }
                case NPCSM_BEHAVIOR_DONE:
                    ai_end(sm);
                    if (!sm->cur) {
                        if (choose_and_start(sm)) return 1;
                        post_choose(sm, NPCSM_ALERT);
                    }
                    return 1;
                case NPCSM_ALERT_REST: {
                    EaglNpcMsg s = { NPCSM_SPOOFED, NULL };
                    if (sm->h.broadcast) sm->h.broadcast(sm->h.u, &s);
                    return 1;
                }
                case NPCSM_BUMPED: bumped(sm, m); return 1;
            }
            return 0;
        case NPCSM_ATTACK: /* table */
            switch (m->id) {
                case NPCSM_REEVALUATE: {
                    int r = ai_rechoose(sm);
                    if (r == 2) {
                        ai_end(sm);
                        if (!pick_target(sm) && can_alert(sm)) {
                            go(sm, NPCSM_ALERT);
                            return 1;
                        }
                        if (ai_choose(sm) && ai_start(sm)) {
                            eagl_timer_stop(&sm->t_choose[NPCSM_ATTACK]);
                            return 1;
                        }
                    } else if (r == 0)
                        ai_end(sm);
                    else
                        return 1;
                    post_choose(sm, NPCSM_ATTACK);
                    return 1;
                }
                case NPCSM_BEHAVIOR_DONE:
                    ai_end(sm);
                    /* fall through */
                case NPCSM_CHOOSE:
                    if (!sm->cur) {
                        if (!pick_target(sm) && can_alert(sm)) {
                            go(sm, NPCSM_ALERT);
                            return 1;
                        }
                        if (ai_choose(sm)) {
                            ai_end(sm);
                            if (ai_start(sm)) return 1;
                        }
                        post_choose(sm, NPCSM_ATTACK);
                    }
                    return 1;
                case NPCSM_FAILED_TOO_MANY: sm->attached = 1; return 1;
                case NPCSM_PLAYER_WEAPON:
                    /* team 2 only, a sender with an agent: its handle in the encounter's table
                     * with someone seeing it (+0x30 > 0): the voice line of the message's value
                     * */
                    if (sm->ag && sm->ag->team == 2 && m->src && sm->ag->enc) {
                        const EaglEncTable *t = sm->ag->enc;
                        for (int i = 0; i < t->hw; i++) {
                            const EaglTEntry *e = &t->e[i];
                            if (!(e->h.agent || e->h.target) || e->h.agent != m->src) continue;
                            if (0 < e->refs) {
                                npcsm_log(sm, "PlayerWeaponUpdateEvent %#x: voice line", (unsigned)m->value);
                                if (sm->h.speech) sm->h.speech(sm->h.u, (int)m->value);
                            }
                            break;
                        }
                    }
                    return 1;
                case NPCSM_FORCE_TARGET:                              /* NPCForceTarget */
                    eagl_percept_force_target(sm->ag, (int)m->value);
                    npcsm_log(sm, "NPCForceTarget: slot %d", (int)m->value);
                    return 1;
                case NPCSM_BUMPED:
                    /* not CIdleState / CAlertState's (no target is learnt here): a bumper of another team, with
                     * a behaviour running (AI -> +0xb1c, its), gets BumpedByPlayer forwarded to that
                     * behaviour through AI; the behaviours' ends it */
                    if (m->src && m->src->team != sm->ag->team && sm->cur) {
                        npcsm_log(sm, "BumpedByPlayer in CAttackState: to the behaviour %s", sm->cur->c->name);
                        if (sm->cur->c->msg != k_nomsg) sm->cur->c->msg(sm->cur, NPCSM_BUMPED);
                    }
                    return 1;
                case NPCSM_GRENADE_HAND:
                    if (eagl_npcsm_cur_takes(sm, 6)) {
                        sm->fire_value = m->value;
                        sm->cur->c->msg(sm->cur, m->id);
                    }
                    return 1;
                case NPCSM_WEAPON_FIRE:
                    if (eagl_npcsm_cur_takes(sm, 1)) {
                        sm->fire_value = m->value;     /* (the message's +0xc) */
                        sm->cur->c->msg(sm->cur, m->id);
                        return 1;
                    }
                    if (sm->h.fire_event) sm->h.fire_event(sm->h.u, m->value);
                    return 1;
            }
            return 0;
    }
    return 0;
}
/* in v-blanks; not above 0:
 * 119.88 */
static float shield_disp_delay(EaglNpcSM *sm) {
    float d = frand(sm, sm->sh.disp_min, sm->sh.disp_max);
    if (!(0.0f < d)) d = 119.87999725341797f;
    return d;
}
/* the root's 0x8e, delivered by its +0x60 timer straight to the root (not the state, not
 * the behaviour: CallOutPlayerLocation's own 0x8e timer is a different one). With AI +0x33b0: the timer again (a new
 * draw), then with the character and the shield up the host's display particles */
static void root_shield_display(EaglNpcSM *sm) {
    if (!sm->sh.on) return;
    eagl_timer_start(&sm->t_root, shield_disp_delay(sm), NPCSM_TIMER_8E);
    if (!eagl_npcsm_shield_up(sm)) return;
    if (sm->h.shield_display) sm->h.shield_display(sm->h.u);
}
static int handle_root(EaglNpcSM *sm, const EaglNpcMsg *m) { /* table */
    /* (entries / 98) */
    if (m->id == 0x239 || m->id == 0x23a) {
        /* the spawner's Kill / Freeze, or 0x23a (below z -250), in any state without its own entry
         * (CFatalState and CMeleeFatalState have 0x239 only): the behaviour ended, 0x50 to the owner, then
         * (the death notice): the NPCMutator's, MSGID_IDied, SquadMateDied and the object destroyed (GERA: the
         * spawner's removal takes the soldier out right after 0x239; eagl_char.c npc_fell after 0x23a) */
        ai_end(sm);
        if (sm->h.mut_death) sm->h.mut_death(sm->h.u);
        sm->notice = 1;
        npcsm_log(sm, m->id == 0x239 ? "%#x: removed by its spawner" : "%#x: fell below z -250: removed",
                  (unsigned)m->id);
        return 1;
    }
    if (m->id == NPCSM_MINIBOSS_DIED && m->data) {
        /* no bonus effect left on my squad and its encounter: AI +0x2f64 (the AP hold: pressure 1, aggression
         * 0 while it runs) = the panic time x 60 */
        int n = sm->h.be_count ? sm->h.be_count(sm->h.u) : 0;
        if (n == 0) {
            sm->ap.hold = *(const float *)m->data * 60.0f;
            npcsm_log(sm, "MiniBossDied: panic for %.1f v-blanks", sm->ap.hold);
        } else
            npcsm_log(sm, "MiniBossDied: %d bonus effects left: no panic", n);
        return 1;
    }
    if (m->id == NPCSM_CREATE) {
        /* the display delay is drawn for every NPC (before the +0x33b0 test: one draw on the shared generator),
         * the root's 0x8e timer (+0x60, message to the root) started only with the shield */
        float d = shield_disp_delay(sm);
        if (sm->sh.on) {
            eagl_timer_start(&sm->t_root, d, NPCSM_TIMER_8E);
            npcsm_log(sm, "eye shield: display in %.1f v-blanks", d);
        }
        if (field_gag(sm, "EntranceGagScript")) return 1;
        if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
        if (sm->h.act_post) sm->h.act_post(sm->h.u, 1, -1, 2, 0);
        go(sm, NPCSM_IDLE);
        return 1;
    }
    if (m->id == NPCSM_MELEE_HIT && m->data) {
        melee_root(sm, m->data);
        return 1;
    }
    if (m->id == NPCSM_FORCE_BEHAVIOR) { /* ForceBehavior */
        sm->forced = (int)m->value;      /* +0xb24 */
        int r = ai_rechoose(sm);
        npcsm_log(sm, "ForceBehavior %08x: %s", (unsigned)m->value, r == 2 ? "switching" : "kept");
        if (r == 2) {
            ai_end(sm);
            ai_start(sm);
        }
        return 1;
    }
    if (m->id == NPCSM_MS_GRAB || m->id == NPCSM_MS_GRAB2) {
        if (sm->state == NPCSM_FATAL || sm->state == NPCSM_MELEE_FATAL) return 1; /* (those states swallow it) */
        g_ms_grab_msg = m->data ? *(const EaglNpcMsGrab *)m->data : (EaglNpcMsGrab){ 0, 0 };
        sm->ms_grabber = m->src; /* state +0x24 = msg +8 */
        go(sm, NPCSM_MEATSHIELDED);
        return 1;
    }
    if (m->id == NPCSM_MS_DEATH || m->id == NPCSM_MS_HOSTAGE_HIT) { /* (a captor) */
        if (m->id == NPCSM_MS_DEATH) ms_link(sm, NULL, 1);
        return 1;
    }
    if (m->id == NPCSM_EYE_HACK && m->data) {
        /* the AI's target object (AI: AI +0xb0) +0x120 = the AccuracyModifier (the inaccuracy's
         * factor), then the timer */
        const float *d = m->data;
        if (sm->ag) sm->ag->ti.mul = d[1];
        eagl_timer_start(&sm->t_hack, d[0], NPCSM_EYE_HACK_END);
        npcsm_log(sm, "eye hack: inaccuracy x%.2f for %.0f v-blanks", d[1], d[0]);
        return 1;
    }
    if (m->id == NPCSM_EYE_HACK_END) {
        if (sm->ag) sm->ag->ti.mul = 1.0f;
        if (sm->h.hack_end) sm->h.hack_end(sm->h.u); /* on the four guns */
        npcsm_log(sm, "eye hack: worn off");
        return 1;
    }
    if (m->id == NPCSM_EYE_SHOCK && m->data) {
        const EaglNpcMelee *mm = m->data;
        /* its own shield takes the shock: all the energy */
        if (eagl_npcsm_shield_up(sm)) {
            npcsm_log(sm, "eye shield: a shock of %.1f: the shield goes (%.1f)", mm->damage, sm->sh.e);
            eagl_npcsm_shield_add(sm, 0.0f - sm->sh.e);
            return 1;
        }
        float aihp = sm->ag ? sm->ag->hp : npc_health(sm); /* AI: its +0xd60 copy */
        if (aihp <= mm->damage) {                          /* (<= the message's +0x18) */
            melee_score(sm, 1, 9, mm);
            set_reaction(sm, "Shocked");                   /* NPCHitReaction */
            npcsm_log(sm, "eye shield: shocked to death (%.1f): CMeleeFatalState (Shocked)", mm->damage);
            go(sm, NPCSM_MELEE_FATAL);
            return 1;
        }
        melee_damage(sm, mm->damage, 2); /* root */
        /* root copies the message's first 12 bytes as the knock-back's direction: the class pointer
         * (a positive denormal), +4 = 0 and +8 (the player byte 0xff and stack bytes); CKnockBackState's Enter
         * drops z and normalises it (x87 length, 1 / it): world +x */
        static const float D[3] = { 1.0f, 0.0f, 0.0f };
        float dd[3] = { D[0], D[1], D[2] };
        int entry = sm->h.knock_entry ? sm->h.knock_entry(sm->h.u, dd) : 4;
        npcsm_log(sm, "eye shield: shocked (%.1f, health %.1f): CKnockBackState entry %d", mm->damage, npc_health(sm),
                  entry);
        eagl_npcsm_knockback(sm, entry);
        return 1;
    }
    if (m->id == NPCSM_PLAYER_WEAPON) return 1; /* (a user message: only CAttackState takes it) */
    if (m->id == NPCSM_FIELD_GRAB) {
        /* the NPCMutator +0x2fd4's first (OddJob 0; Dr. No only while stunned, AI mode 9), the eye shield up
         * keeps it out; else root +0x200 = the message and CMagneticFieldState */
        if (sm->h.mut_field && !sm->h.mut_field(sm->h.u)) {
            npcsm_log(sm, "magnetic field: the NPCMutator says no: not lifted");
            return 1;
        }
        if (eagl_npcsm_shield_up(sm)) {
            npcsm_log(sm, "magnetic field: the eye shield is up: not lifted");
            return 1;
        }
        sm->mf_src = m->src;
        go(sm, NPCSM_MAGFIELD);
        return 1;
    }
    if (m->id == NPCSM_FIELD_BUMP && m->data) {
        /* the hostage link (+0x33e8) read first;: the message's vector -> root +0x1d0, the
         * knock-back's direction (CKnockBackState Enter drops z and normalises it); CKnockBackState; then the
         * same message to the linked one's AI */
        EaglNpcSM *link = sm->ms_link;
        const float *v = m->data;
        float d[3] = { v[0], v[1], v[2] };
        int entry = sm->h.knock_entry ? sm->h.knock_entry(sm->h.u, d) : 4;
        npcsm_log(sm, "bumped by a ragdoll (0x58, %.2f m/s): CKnockBackState entry %d",
                  sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]), entry);
        eagl_npcsm_knockback(sm, entry);
        if (link) eagl_npcsm_send(link, m);
        return 1;
    }
    if (m->id == NPCSM_FIELD_THROW && m->data) {
        const float *d = m->data;                /* root +0x3c8 = the message (CThrownState's +0x20) */
        sm->th_dir[0] = d[0];
        sm->th_dir[1] = d[1];
        sm->th_dir[2] = d[2];
        sm->th_power = d[4];
        go(sm, NPCSM_THROWN);
        return 1;
    }
    if (m->id == NPCSM_SHIELD_DOWN) {
        npcsm_log(sm, "eye shield: down: OnShieldDeactivate");
        if (sm->h.msg_list) sm->h.msg_list(sm->h.u, "OnShieldDeactivate");
        return 1;
    }
    /* damage (eagl_char.c), death, meat shield, gags ...: not here */
    return 0;
}

/* ---------------------------------------------------------------- the NPC eye shield */
void eagl_npcsm_shield_init(EaglNpcSM *sm, int points, float delay_s, float rate_s, float disp_min, float disp_max) {
    const float vb = 59.93999862670898f;
    sm->sh.e = sm->sh.max = (float)points; /* (as a float) */
    sm->sh.delay = delay_s * vb;           /* (the product of two floats: exact at 53 bits, one rounding) */
    sm->sh.rate = (float)((double)rate_s / (double)vb);
    sm->sh.disp_min = disp_min * vb;
    sm->sh.disp_max = disp_max * vb;
    sm->sh.left = 0.0f;
    sm->sh.hits_acc = 0.0f;
    eagl_eye_fx_reset(&sm->sh.fx);
    sm->sh.bubble = 0;
    if (0.0f < sm->sh.e) {
        sm->sh.on = 1;
        if (sm->h.shield_snd) sm->h.shield_snd(sm->h.u, 1);
        eagl_eye_fx_on(&sm->sh.fx, EYE_SHIELD);             /* the overlay's */
        npcsm_log(sm, "eye shield: %d points, recharge %.3f per v-blank after %.0f v-blanks", points, sm->sh.rate,
                  sm->sh.delay);
    } else
        sm->sh.on = 0;
}
/* AI +0xd60 */
static int sh_alive(const EaglNpcSM *sm) {
    return sm->ag ? 0.0f < sm->ag->hp : sm->h.health ? 0.0f < sm->h.health(sm->h.u) : 1;
}
int eagl_npcsm_shield_up(const EaglNpcSM *sm) {
    return sm && sm->sh.on && sh_alive(sm) && !sm->stunned_flag && !sm->ms_partner && 0.0f < sm->sh.e;
}
void eagl_npcsm_shield_restart(EaglNpcSM *sm) {
    if (sm) sm->sh.left = sm->sh.delay;
}
void eagl_npcsm_shield_add(EaglNpcSM *sm, float d) {
    if (!sm || !sm->sh.on) return;
    float old = sm->sh.e, v = d + sm->sh.e;
    sm->sh.e = v;
    if (v < sm->sh.max || v == sm->sh.max) {
        if (v < 0.0f) v = 0.0f;
    } else
        v = sm->sh.max;
    sm->sh.e = v;
    if (d < 0.0f) sm->sh.left = sm->sh.delay;
    if (0.0f < old && v <= 0.0f) {
        if (sm->h.shield_snd) sm->h.shield_snd(sm->h.u, 0);
        eagl_eye_fx_off(&sm->sh.fx, EYE_SHIELD);            /* the overlay's */
        npcsm_log(sm, "eye shield: drained");
        eagl_npcsm_post(sm, NPCSM_SHIELD_DOWN); /* (AI: the message to its own map) */
    }
}
void eagl_npcsm_shield_step(EaglNpcSM *sm, float vb) {
    if (!sm || !sm->sh.on || !sh_alive(sm) || sm->stunned_flag || sm->ms_partner) return;
    if (vb < sm->sh.left || vb == sm->sh.left)
        sm->sh.left = sm->sh.left - vb;
    else {
        sm->sh.left = 0.0f;
        if (sm->sh.e <= 0.0f) {
            if (sm->h.shield_snd) sm->h.shield_snd(sm->h.u, 1);
            eagl_eye_fx_on(&sm->sh.fx, EYE_SHIELD);
            npcsm_log(sm, "eye shield: back up");
        }
        float v = sm->sh.rate * vb + sm->sh.e;
        sm->sh.e = v;
        if (v < sm->sh.max || v == sm->sh.max) {
            if (v < 0.0f) v = 0.0f;
            sm->sh.e = v;
        } else
            sm->sh.e = sm->sh.max;
    }
    /* the shield's deactivates only when dead, attached or stunned: not here; the overlay's
     * (its per-step hit count +0x1c4 = 0, then) */
    /* +0x1c4 = 0, so at most one hit's particles per update. (GERA, 60 fps: once per update of the original,
     * through the 30 Hz gate, step60.h; every step at 30 fps, as before) */
    if (step_gate(&sm->sh.hits_acc, vb) >= 0.0f) sm->sh.hits = 0;
    int on = eagl_eye_fx_bubble(&sm->sh.fx);
    if (on != sm->sh.bubble) {
        sm->sh.bubble = (uint8_t)on;
        npcsm_log(sm, "eye shield: the sphere %s", on ? "is up" : "goes");
    }
    eagl_eye_fx_update(&sm->sh.fx, EYE_SHIELD, vb, sm->sh.e, sm->sh.max);
}
int eagl_npcsm_shield_bubble(const EaglNpcSM *sm) {
    return sm && sm->sh.bubble;
}
int eagl_npcsm_shield_hit_fx(EaglNpcSM *sm) {
    if (!sm || sm->sh.hits > 0) return 0;
    sm->sh.hits++;
    return 1;
}

int eagl_npcsm_state(const EaglNpcSM *sm) {
    return sm ? sm->state : NPCSM_NONE;
}
int eagl_npcsm_field_bullet(const EaglNpcSM *sm) {
    if (!sm || sm->state != NPCSM_MAGFIELD) return 0;
    return sm->mf_ready ? 2 : 1; /* +0x40 */
}
/* the rest of (ready) after the hit's damage: dead -> health 0, stance 3, CFatalState
 * (the caller's death path), (the attacker's 0x16 and the score: not
 * ported) and 0x5c to the player; alive -> the behaviour ended, the action cleared, request 0xe (state 10:
 * MagneticFieldTakeHit) with the token 0x24 */
void eagl_npcsm_field_hit(EaglNpcSM *sm, int dead) {
    if (!sm || sm->state != NPCSM_MAGFIELD) return;
    /* (then the caller's CFatalState and 0x5c to eagl_npcsm_field_src) */
    if (dead) {
        if (sm->h.set_health) sm->h.set_health(sm->h.u, 0.0f);
        if (sm->h.stance) sm->h.stance(sm->h.u, 3);
        npcsm_log(sm, "magnetic field: shot dead while held: CFatalState, 0x5c to the player");
        return;
    }
    ai_end(sm);
    if (sm->h.act_clear) sm->h.act_clear(sm->h.u);
    if (sm->h.act_accept) sm->h.act_accept(sm->h.u, 0xe, NPCSM_TOKEN_24, 2, 0);
    npcsm_log(sm, "magnetic field: hit while held (MagneticFieldTakeHit)");
}
EaglAgent *eagl_npcsm_field_src(const EaglNpcSM *sm) {
    return sm ? sm->mf_src : NULL;
}
void eagl_npcsm_send(EaglNpcSM *sm, const EaglNpcMsg *m) {
    WDA("message");
    sm->depth++;
    if (sm->depth > 8) {
        npcsm_log(sm, "message %s: dispatch too deep", msg_name(m->id));
        sm->depth--;
        return;
    }
    if (!handle(sm, m) && !handle_root(sm, m) && m->id != NPCSM_REEVALUATE)
        npcsm_log(sm, "%s: %s not handled", SN[sm->state], msg_name(m->id));
    sm->depth--;
}
void eagl_npcsm_fatal(EaglNpcSM *sm) {
    if (sm->state == NPCSM_FATAL) return;
    ai_end(sm);
    go(sm, NPCSM_FATAL);
}
void eagl_npcsm_post(EaglNpcSM *sm, int id) {
    EaglNpcMsg m = { id, NULL };
    eagl_npcsm_send(sm, &m);
}
void eagl_npcsm_to_behavior(EaglNpcSM *sm, int id) {
    if (sm->cur && sm->cur->c->msg != k_nomsg) {
        sm->cur->c->msg(sm->cur, id);
        return;
    }
    eagl_npcsm_post(sm, id);
}

/* the interactive objects' view of the AI: its Action_UseInteractiveObject is in one of its sets and
 * available, and whether it is the current behaviour */
int eagl_npcsm_uio_state(EaglNpcSM *sm, int *running) {
    if (running) *running = sm->cur == &sm->uio;
    return beh_any(sm, 0xc2d380d6u) != NULL && beh_available(&sm->uio);
}
void eagl_npcsm_init(EaglNpcSM *sm, const EaglNpcHost *h, EaglAgent *ag) {
    memset(sm, 0, sizeof(*sm));
    sm->h = *h;
    sm->ag = ag;
    sm->forced = 0x10;
    beh_init(&sm->idle_stand, &C_STAND, sm);
    beh_init(&sm->patrol, &C_PATROL, sm);
    sm->patrol.score_v = 75.0f;
    sm->patrol.pt_idx = -1;
    beh_init(&sm->alert_stand, &C_ASTAND, sm);
    beh_init(&sm->alert_cover, &C_ACOVER, sm);
    set_add(&sm->set_idle, &sm->idle_stand, 1.0f);
    set_add(&sm->set_idle, &sm->patrol, 1.0f);
    set_add(&sm->set_alert, &sm->alert_stand, 1.0f);
    set_add(&sm->set_alert, &sm->alert_cover, 1.0f);
    /* the AP state (then: a second draw) */
    sm->ap.aggr = frand(sm, 0.25f, 0.75f);
    ap_init(sm);
    beh_init(&sm->move_cover, &C_MOVE_COVER, sm);
    beh_cooldown(&sm->move_cover);
    beh_init(&sm->move_shift, &C_MOVE_SHIFT, sm);
    beh_cooldown(&sm->move_shift);
    beh_init(&sm->melee_strike, &C_MELEE_STRIKE, sm);
    beh_cooldown(&sm->melee_strike);
    beh_init(&sm->mtf_short, &C_MTF_SHORT, sm);
    beh_cooldown(&sm->mtf_short);
    beh_init(&sm->mtf_medium, &C_MTF_MEDIUM, sm);
    beh_cooldown(&sm->mtf_medium);
    beh_init(&sm->mtf_long, &C_MTF_LONG, sm);
    beh_cooldown(&sm->mtf_long);
    beh_init(&sm->mws_cover, &C_MWS_COVER, sm);
    beh_cooldown(&sm->mws_cover);
    beh_init(&sm->mws_parallel, &C_MWS_PARALLEL, sm);
    beh_cooldown(&sm->mws_parallel);
    beh_init(&sm->mws_retreat, &C_MWS_RETREAT, sm);
    beh_cooldown(&sm->mws_retreat);
    beh_init(&sm->mws_ptc, &C_MWS_PTC, sm);
    beh_cooldown(&sm->mws_ptc);
    beh_init(&sm->pk_lean, &C_PK_LEAN, sm);
    beh_cooldown(&sm->pk_lean);
    beh_init(&sm->pk_blind, &C_PK_BLIND, sm);
    beh_cooldown(&sm->pk_blind);
    beh_init(&sm->pk_popup, &C_PK_POPUP, sm);
    beh_cooldown(&sm->pk_popup);
    beh_init(&sm->cfh, &C_CFH, sm);
    beh_cooldown(&sm->cfh);
    beh_init(&sm->callout, &C_CALLOUT, sm);
    beh_cooldown(&sm->callout);
    beh_init(&sm->hidecamp, &C_HIDECAMP, sm);
    beh_cooldown(&sm->hidecamp);
    beh_init(&sm->groupfire, &C_GROUPFIRE, sm);
    beh_cooldown(&sm->groupfire);
    beh_init(&sm->coordfire, &C_COORDFIRE, sm);
    beh_cooldown(&sm->coordfire);
    beh_init(&sm->gfaa, &C_GFAA, sm);
    beh_cooldown(&sm->gfaa);
    sm->co_plt = -1;
    /* AllowDiveRolls starts 1 */
    sm->bb.dive = 1.0f;
    sm->stun_time = -1.0f;
    beh_init(&sm->ms_use, &C_MS_USE, sm);
    beh_cooldown(&sm->ms_use);
    beh_init(&sm->uio, &C_UIO, sm);
    beh_cooldown(&sm->uio);
    sm->uio_trig = -1;
    beh_init(&sm->grenade, &C_GRENADE, sm);
    beh_cooldown(&sm->grenade);
    beh_init(&sm->gren_resp, &C_GREN_RESP, sm);
    beh_cooldown(&sm->gren_resp);
    beh_init(&sm->gren_dive, &C_GREN_DIVE, sm);
    beh_cooldown(&sm->gren_dive);
    beh_init(&sm->rpg_mtf, &C_RPG_MTF, sm);
    beh_cooldown(&sm->rpg_mtf);
    beh_init(&sm->rpg_charge, &C_RPG_CHARGE, sm);
    beh_cooldown(&sm->rpg_charge);
    beh_init(&sm->ms_move, &C_MS_MOVE, sm);
    beh_cooldown(&sm->ms_move);
    beh_init(&sm->ms_attack, &C_MS_ATTACK, sm);
    beh_cooldown(&sm->ms_attack);
    beh_init(&sm->ms_drop, &C_MS_DROP, sm);
    beh_cooldown(&sm->ms_drop);
    /* +0x2d04 */
    set_add(&sm->set_meat, &sm->ms_move, 1.0f);
    set_add(&sm->set_meat, &sm->ms_attack, 1.0f);
    set_add(&sm->set_meat, &sm->ms_drop, 1.0f);
    beh_init(&sm->att_fire, &C_ATT_FIRE, sm);
    beh_cooldown(&sm->att_fire);
    beh_init(&sm->att_duck, &C_ATT_DUCK, sm);
    beh_cooldown(&sm->att_duck);
    /* +0x2e14 */
    set_add(&sm->set_attached, &sm->att_fire, 1.0f);
    set_add(&sm->set_attached, &sm->att_duck, 1.0f);
    /* UseAttachedAI switches mode 4 to the attached set; else
     * the BehaviorFile's lists fill the attack set and the melee set */
    if (h->npc_b && h->npc_b(h->u, "UseAttachedAI", 0)) {
        sm->attached = 1;
        return;
    }
    static const char *const L[8] = { "APLowLowBehaviors",     "APLowMedBehaviors",  "APLowHighBehaviors",
                                      "APHighLowBehaviors",    "APHighMedBehaviors", "APHighHighBehaviors",
                                      "HighPriorityBehaviors", "MeleeBehaviors" };
    for (int k = 0; k < 8; k++) load_list(sm, L[k], k == 7 ? &sm->set_melee : k == 6 ? &sm->atk.hp : &sm->atk.ap[k]);
}

void eagl_npcsm_step(EaglNpcSM *sm, float vb) {
    ModeSet s = mode_set(sm);
    if (ms_any(s) && ms_update(sm, s, (int)vb, 0)) eagl_npcsm_post(sm, NPCSM_REEVALUATE);
    /* the timers: each counts down by the frame step and delivers its telegram once */
    EaglTimer *T[] = { &sm->t_root,       &sm->t_choose[1],    &sm->t_choose[2],   &sm->t_choose[3],
                       &sm->t_alert_rest, &sm->t_stun,         &sm->t_hack,        &sm->t_field,
                       &sm->idle_stand.t, &sm->patrol.t,       &sm->alert_stand.t, &sm->alert_cover.t,
                       &sm->move_cover.t, &sm->move_shift.t,   &sm->mtf_medium.t,  &sm->mtf_long.t,
                       &sm->mws_cover.t,  &sm->mws_parallel.t, &sm->mtf_short.t,   &sm->mws_retreat.t,
                       &sm->mws_ptc.t,    &sm->ms_move.t,      &sm->ms_drop.t,     &sm->pk_lean.t,
                       &sm->pk_blind.t,   &sm->pk_popup.t,     &sm->cfh.t,         &sm->callout.t,
                       &sm->hidecamp.t,   &sm->groupfire.t,    &sm->coordfire.t,   &sm->gfaa.t,
                       &sm->gren_resp.t,  &sm->gren_dive.t,    &sm->att_fire.t,    &sm->att_duck.t };
    EaglBeh *TB[] = { NULL,
                      NULL,
                      NULL,
                      NULL,
                      NULL,
                      NULL,
                      NULL,
                      NULL,
                      &sm->idle_stand,
                      &sm->patrol,
                      &sm->alert_stand,
                      &sm->alert_cover,
                      &sm->move_cover,
                      &sm->move_shift,
                      &sm->mtf_medium,
                      &sm->mtf_long,
                      &sm->mws_cover,
                      &sm->mws_parallel,
                      &sm->mtf_short,
                      &sm->mws_retreat,
                      &sm->mws_ptc,
                      &sm->ms_move,
                      &sm->ms_drop,
                      &sm->pk_lean,
                      &sm->pk_blind,
                      &sm->pk_popup,
                      &sm->cfh,
                      &sm->callout,
                      &sm->hidecamp,
                      &sm->groupfire,
                      &sm->coordfire,
                      &sm->gfaa,
                      &sm->gren_resp,
                      &sm->gren_dive,
                      &sm->att_fire,
                      &sm->att_duck };
    _Static_assert(sizeof(T) / sizeof(T[0]) == sizeof(TB) / sizeof(TB[0]), "a behaviour (or NULL) for every timer");
    for (unsigned i = 0; i < sizeof(T) / sizeof(T[0]); i++) {
        EaglTimer *t = T[i];
        if (!t->on) continue;
        t->left -= vb;
        if (t->left > 0.0f) continue;
        t->on = 0;
        if (t == &sm->t_root) {
            root_shield_display(sm);
            continue;
        } /* (the root's own entry) */
        if (TB[i]) { /* a behaviour's own timer */
            EaglBeh *b = TB[i];
            if (b == sm->cur) b->c->msg(b, t->msg);
        } else
            eagl_npcsm_post(sm, t->msg);
    }
}

void eagl_npcsm_describe(const EaglNpcSM *sm, char *out, int n) {
    snprintf(out, n, "%s mode %d behaviour %s (score %.1f) fails %d%s; aggression %.3f pressure %.3f band %d; node %s",
             SN[sm->state], sm->ag ? sm->ag->mode : 0, sm->cur ? sm->cur->c->name : "-",
             sm->cur ? sm->cur->score_v : 0.0f, sm->fails, sm->attached ? " (attached set)" : "", sm->ap.aggr,
             sm->ap.press, sm->atk.band, sm->claim && sm->claim->n ? sm->claim->n->name : "-");
}

/* the level's teardown: the behaviours' shared timers and the meat-shield lock (the level's AI manager);
 * every static of the level's as at the process start (eagl_reset.h) */
// clang-format off
#define EAGL_NPCSM_LEVEL_FREE_INIT(X)                                                                                  \
    X(g_cfh_t) X(g_callout_t) X(g_ms_lock) X(g_ms_cool) X(g_gfaa_t) X(g_mws_cover_slot) X(g_gren_t) X(g_ms_grab_msg)
// clang-format on
#define EAGL_NPCSM_LEVEL_FREE_ZERO(X)
LEVEL_STATE(EAGL_NPCSM_LEVEL_FREE_INIT, EAGL_NPCSM_LEVEL_FREE_ZERO)
void eagl_npcsm_level_free(void) {
    level_state_reset();
}
