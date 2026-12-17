/* The composites' DestructableComponent (see eagl_destr.h). Original GERA code. */
#include "world/eagl_destr.h"
#include "core/eagl_reset.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>

typedef struct {
    int obj;
    const BpdObject *c, *o;
    float hp, thr;                /* +0x3c, +0x40 */
    float blast;                  /* +0x48: the step's largest blast */
    float energy, settle;         /* +0x4c (the ragdoll's), +0x50 (counts once it moves) */
    uint8_t faded, damaged, dead; /* +0x54, +0x80 */
    /* RagdollOnDeath, RagdollExplosionForce */
    uint8_t ragdoll;
    float force;
    uint32_t on_damage, on_die, broadcast;
    /* the 1 v-blank timer */
    float t_death;
    uint8_t death_on;
    /* 1800 v-blanks to StartFade */
    float t_fade;
    uint8_t fade_on;
    /* 300 v-blanks to CommitSuicide */
    float t_gone;
    uint8_t gone_on;
    /* the child-type swap's 1 v-blank timer (SCO +0x25c: DoSwapMesh), -1 none */
    float t_swap;
    int8_t swap;
    uint8_t was_alive;
    /* +0x55 invincible (0); the run-time handlers +0x60 / for the
     * instance's TurnInvulnerabilityOnMessage / OffMessage (0 for none) */
    uint8_t invuln;
    uint32_t inv_on, inv_off;
    /* +0x58 / +0x5c: the step's largest blast's weapon type and attacker (keeps them with +0x48
     * direct damage does not touch them; the update passes them to, then clears them) */
    uint32_t blast_wt;
    int blast_att;
    /* the host's (SCO +0x1e0: a VehicleAIComponent, its = its AI +0x30) or its
     * (SCO +0x1e4, a VehicleWeaponTurretComponent, its = its turret AI +0x6c): both set PostCreationInit from the
     * definition's components, and +0x30 / +0x6c are made by
     * the components' constructors and cleared only by the destructor */
    uint8_t scored;
} Destr;
static Destr *g_d;
static int g_n;
static EaglDestrHost H;
static const Bpd *g_b;
static void destr_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void destr_log(const char *fmt, ...) {
    if (!H.log) return;
    char b[320];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    H.log(b);
}

/* PostCreationInit */
static void d_start(Destr *d) {
    /* ctor: +0x3c = the component's Hitpoints, +0x40 = DamageStateHPPercentage_float x it (x87,
     * stored as a float); then, for a composite with a VehicleAIComponent, PostCreationInit
     * replaces both from that component's archetype: +0x3c = HitPoints as a float, +0x40 = the archetype's
     * DamageStateHPPercentage_float x the int HitPoints, stored as a float. (copies +0x3c into the vehicle AI's
     * health +0xe74 and raises +0xe78 to it: H.ai_health.) */
    float hp, thr;
    if (H.hitpoints && H.hitpoints(H.ctx, d->obj, &hp, &thr)) {
        d->hp = hp;
        d->thr = thr;
    } else {
        d->hp = bpd_get_float(g_b, d->c, "Hitpoints", 0.0f);
        d->thr = (float)((double)bpd_get_float(g_b, d->c, "DamageStateHPPercentage_float", 0.0f) * (double)d->hp);
    }
    /* (the ctor's meets no AI yet) */
    if (H.ai_health) H.ai_health(H.ctx, d->obj, d->hp);
    d->invuln = 0; /* +0x55 (the ctor) */
    d->blast = d->energy = d->settle = 0.0f;
    /* +0x58 / +0x5c */
    d->blast_wt = 0;
    d->blast_att = EAGL_DESTR_NO_ATTACKER;
    d->faded = d->damaged = d->dead = 0;
    d->death_on = d->fade_on = d->gone_on = 0;
    d->swap = -1;
}
/* a composite definition with a VehicleAIComponent or a VehicleWeaponTurretComponent bound to it (SCO +0x1e0 /
 * +0x1e4; the same test as eagl_obj.c's instance_vehc 2) */
static int def_vai_or_turret(const char *def) {
    for (uint32_t i = 0; i < g_b->nobj; i++) {
        const BpdObject *c = &g_b->obj[i];
        if ((!strcmp(c->cls, "VehicleAIComponent") || !strcmp(c->cls, "VehicleWeaponTurretComponent")) &&
            !strcmp(bpd_get_str(g_b, c, "ObjectDefBinding"), def))
            return 1;
    }
    return 0;
}
int eagl_destr_load(const Bpd *b, const EaglDestrHost *host) {
    eagl_destr_reset();
    H = *host;
    g_b = b;
    for (uint32_t i = 0; i < b->nobj; i++) {
        const BpdObject *c = &b->obj[i];
        if (strcmp(c->cls, "DestructableComponent")) continue;
        const char *def = bpd_get_str(g_b, c, "ObjectDefBinding");
        for (uint32_t k = 0; k < b->nobj; k++) {
            const BpdObject *o = &b->obj[k];
            if (strcmp(o->cls, "SkeletalCompositeObject") || strcmp(bpd_get_str(g_b, o, "ChildType"), def)) continue;
            int obj = H.obj_of_inst ? H.obj_of_inst(H.ctx, k) : -1;
            if (obj < 0) continue;
            Destr *n = realloc(g_d, (size_t)(g_n + 1) * sizeof(Destr));
            if (!n) continue;
            g_d = n;
            Destr *d = &g_d[g_n++];
            memset(d, 0, sizeof(*d));
            d->obj = obj;
            d->c = c;
            d->o = o;
            d->scored = (uint8_t)def_vai_or_turret(def);
            d->ragdoll = (uint8_t)(bpd_get_int(g_b, c, "RagdollOnDeath", 0) != 0);
            d->force = bpd_get_float(g_b, c, "RagdollExplosionForce", 0.0f);
            d->on_damage = bpd_get_crc(g_b, c, "OnEnterDamageState");
            d->on_die = bpd_get_crc(g_b, c, "OnDie");
            d->broadcast = (uint32_t)bpd_get_int(g_b, c, "BroadcastOnDeath", 0);
            /* the instance's fields (reads them from the object's own attributes:, then the string's
             * CRC, which is 0 for "" or a missing field: no SetupSkeletalInvincibility message then) */
            d->inv_on = bpd_get_crc(g_b, o, "TurnInvulnerabilityOnMessage");
            d->inv_off = bpd_get_crc(g_b, o, "TurnInvulnerabilityOffMessage");
            d_start(d);
            if (d->inv_on || d->inv_off)
                destr_log("destructible %s: invulnerability on #%08x \"%s\", off #%08x \"%s\"", o->name,
                          (unsigned)d->inv_on, bpd_get_str(g_b, o, "TurnInvulnerabilityOnMessage"),
                          (unsigned)d->inv_off, bpd_get_str(g_b, o, "TurnInvulnerabilityOffMessage"));
            destr_log("destructible %s (%s): %.0f hit points, damage state at %.0f, %s%s%s%s", o->name, def, d->hp,
                      d->thr, d->ragdoll ? "ragdoll on death" : "death state",
                      bpd_get_str(g_b, c, "DamageStateChildType")[0] ? ", damage child type " : "",
                      bpd_get_str(g_b, c, "DamageStateChildType"), d->scored ? ", kill credit" : "");
        }
    }
    return g_n;
}
void eagl_destr_reset(void) {
    free(g_d);
    g_d = NULL;
    g_n = 0;
}
static Destr *destr_of(int obj) {
    for (int i = 0; i < g_n; i++)
        if (g_d[i].obj == obj) return &g_d[i];
    return NULL;
}
int eagl_destr_has(int obj) {
    return destr_of(obj) != NULL;
}
/* the component is made with its composite (the ctor, PostCreationInit and the invincibility set-up inside): GERA makes
 * its state when the composite is first seen alive, here before any message or damage of that
 * step, so a message sent in the step the composite was created still finds its handlers */
static int started(Destr *d) {
    if (!(H.alive ? H.alive(H.ctx, d->obj) : 1)) return 0;
    if (!d->was_alive) {
        d->was_alive = 1;
        d_start(d);
    }
    return 1;
}

static void child_type(Destr *d, int death) { /* host (a type given) */
    const char *f = death ? "DeathStateChildType" : "DamageStateChildType";
    if (!bpd_get_str(g_b, d->c, f)[0]) return; /* (CRC of "" is 0: no swap) */
    d->swap = (int8_t)death;
    d->t_swap = 1.0f;
}
static void damage_state(Destr *d) {
    child_type(d, 0);                                                      /* DamageStateChildType */
    if (d->on_damage && H.message) H.message(H.ctx, d->obj, d->on_damage); /* OnEnterDamageState */
    d->damaged = 1;                                                        /* +0x80 */
    if (H.damaged) H.damaged(H.ctx, d->obj);                               /* the AI's IsDamaged = 1 */
    destr_log("destructible %s: damage state (%.0f hit points)", d->o->name, d->hp);
}
/* (single player) */
static void hit_points(Destr *d, float dmg, uint32_t wtype, int attacker) {
    if (!(d->hp > 0.0f)) return;
    d->hp -= dmg;
    if (!(0.0f < d->hp)) {
        d->hp = 0.0f;
        /* (a network game (the game object's +0 2 / 3) asks first: never offline)
         */
        /* after 1 v-blank */
        d->t_death = 1.0f;
        d->death_on = 1;
        /* not in game mode 4 (the level info's +0x23c: a multiplayer mode, never in the campaign),
         * with a weapon type and an attacker, and the host a vehicle AI's or a turret's
         * the message {WeaponScoringEvent, -> {0x16, 2, the weapon type, 0}}
         * to the attacker's handler at once, before the death timer runs */
        if (wtype && attacker != EAGL_DESTR_NO_ATTACKER && d->scored) {
            destr_log("destructible %s: kill credit to %d (weapon type %08x)", d->o->name, attacker, (unsigned)wtype);
            if (H.kill_credit) H.kill_credit(H.ctx, d->obj, attacker, wtype);
        }
        if (H.ai_health) H.ai_health(H.ctx, d->obj, d->hp);
        return;
    }
    if (d->damaged != 1 && d->thr >= d->hp) damage_state(d);
    if (H.ai_health) H.ai_health(H.ctx, d->obj, d->hp);
}
int eagl_destr_damage(int obj, int type, float damage, float veh, int attacker, uint32_t wtype) {
    Destr *d = destr_of(obj);
    if (!d || !started(d)) return 0;
    if (d->invuln) return 1; /* +0x55 (before anything else) */
    if (type == 0x19) return 1;
    float k = damage * veh; /* +0x38 x +0x30 */
    if (type != 5) {
        hit_points(d, k, wtype, attacker);
        return 1;
    }
    /* +0x48, +0x58 = +0x50, +0x5c = +8 */
    if (k > d->blast) {
        d->blast = k;
        d->blast_wt = wtype;
        d->blast_att = attacker;
    }
    return 1;
}
int eagl_destr_direct(int obj, float damage) { /* 0xd9 */
    Destr *d = destr_of(obj);
    if (!d || !started(d)) return 0;
    if (d->invuln) return 1; /* +0x55 (before the record) */
    /* +0x48 only: +0x58 / +0x5c stay as they are */
    if (damage > d->blast) d->blast = damage;
    return 1;
}
/* the composite's messages to its components: the run-time handlers that SetupSkeletalInvincibilityOn /
 * OffMessage registered with (map: map[crc] = record, so
 * the Off set-up, sent second, wins if both name the same message). On: (+0x55 = 1); off: (+0x55 = 0).
 * They stay registered for the component's life and answer in any state, dead or not. */
int eagl_destr_message(int obj, uint32_t crc) {
    Destr *d = destr_of(obj);
    if (!d || !crc || !started(d)) return 0;
    if (crc == d->inv_off) {
        d->invuln = 0;
        destr_log("destructible %s: invulnerability off", d->o->name);
        return 1;
    }
    if (crc == d->inv_on) {
        d->invuln = 1;
        destr_log("destructible %s: invulnerability on", d->o->name);
        return 1;
    }
    return 0;
}
static void die(Destr *d) {
    d->dead = 1;
    if (d->ragdoll) {
        if (H.ragdoll) H.ragdoll(H.ctx, d->obj, d->force);
        d->t_fade = 1800.0f;
        d->fade_on = 1;
    } else {
        if (H.death_state) H.death_state(H.ctx, d->obj); /* SCO_EnterDeathState */
        child_type(d, 1);                                /* DeathStateChildType */
    }
    if (d->on_die && H.message) H.message(H.ctx, d->obj, d->on_die); /* OnDie */
    if (H.died) H.died(H.ctx, d->obj);
    if (d->broadcast && H.broadcast) H.broadcast(H.ctx, d->obj, d->broadcast); /* BroadcastOnDeath */
    destr_log("destructible %s: destroyed%s", d->o->name, d->ragdoll ? " (ragdoll)" : "");
}
static void fade(Destr *d) {
    d->faded = 1;            /* (StartFade(5, 1): GERA hides at the end) */
    d->t_gone = 300.0f;
    d->gone_on = 1;
}
void eagl_destr_step(float vb) {
    for (int i = 0; i < g_n; i++) {
        Destr *d = &g_d[i];
        int alive = !H.alive || H.alive(H.ctx, d->obj);
        if (!alive) {
            d->was_alive = 0;
            continue;
        }
        started(d);
        /* SkeletalRagdollSendEnergy: this update's bodies' energy into +0x4c */
        if (d->dead && H.energy) {
            float e = H.energy(H.ctx, d->obj);
            if (e > 0.0f) d->energy += e;
        }
        /* the update */
        if (d->energy > 0.0f || d->settle > 0.0f) d->settle += vb;
        if (H.ai_health) H.ai_health(H.ctx, d->obj, d->hp);
        if (!d->faded && d->settle > 60.0f && 100.0f > d->energy) fade(d);
        d->energy = 0.0f;
        if (d->blast > 0.0f) hit_points(d, d->blast, d->blast_wt, d->blast_att);
        d->blast = 0.0f;
        d->blast_wt = 0;
        d->blast_att = EAGL_DESTR_NO_ATTACKER;
        /* the component's timers */
        if (d->death_on && (d->t_death -= vb) <= 0.0f) {
            d->death_on = 0;
            die(d);
        }
        if (d->swap >= 0 && (d->t_swap -= vb) <= 0.0f) { /* DoSwapMesh */
            int k = d->swap;
            d->swap = -1;
            if (H.swap) H.swap(H.ctx, d->obj, k);
            destr_log("destructible %s: %s child type (DoSwapMesh)", d->o->name, k ? "death" : "damage");
        }
        if (d->fade_on && (d->t_fade -= vb) <= 0.0f) {
            d->fade_on = 0;
            if (!d->faded) fade(d);
        }
        if (d->gone_on && (d->t_gone -= vb) <= 0.0f) {
            d->gone_on = 0;
            destr_log("destructible %s: CommitSuicide", d->o->name);
            if (H.suicide) H.suicide(H.ctx, d->obj);
        }
    }
}
int eagl_destr_state(int obj, float *hp) {
    Destr *d = destr_of(obj);
    if (!d) return -1;
    if (hp) *hp = d->hp;
    return d->dead ? 2 : d->damaged ? 1 : 0;
}

/* the level's teardown: DestructableComponent (eagl_destr_reset), the host; every static of the level's as at the
 * process start (eagl_reset.h) */
#define EAGL_DESTR_LEVEL_FREE_INIT(X) X(g_n) X(g_d) X(g_b) X(H)
#define EAGL_DESTR_LEVEL_FREE_ZERO(X)
LEVEL_STATE(EAGL_DESTR_LEVEL_FREE_INIT, EAGL_DESTR_LEVEL_FREE_ZERO)
void eagl_destr_level_free(void) {
    eagl_destr_reset();
    level_state_reset();
}
