/* The GoldenEye eye powers, the player's side (eagl_eye.h). Original GERA code, ported from the original game:
 * the manager (in the player at +0x680), the EM hack, the shield
 * the MRI, the Magnetic Field. Single player only (the
 * game-type-4 / network branches are left out).  */
#include "char/eagl_eye.h"
#include "core/eagl_reset.h"
#include "game/eagl_stats.h"
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <math.h>

static EaglEyeHost H;
#define LOG(...)                                                                                                       \
    do {                                                                                                               \
        if (H.log) H.log(__VA_ARGS__);                                                                                 \
    } while (0)
static uint32_t play(uint32_t a) {
    return H.play ? H.play(H.ctx, a) : 0;
}
static void stop(uint32_t *h) {
    if (*h) {
        if (H.stop) H.stop(H.ctx, *h);
        *h = 0;
    }
}
void eagl_eye_set_host(const EaglEyeHost *h) {
    if (h)
        H = *h;
    else
        memset(&H, 0, sizeof(H));
}

/* ---- tuning (the class loaders run per object; in single player those with MP set are skipped: the last wins) */
static struct {
    float energy_max, recharge_delay, recharge_rate; /* (PlayerTuning) */
    /* ButtonPress, InitialCost, CostPerSecond */
    struct {
        int button;
        float initial, per_s;
    } p[4];
    float c_range, c_turret_range, c_acc_mod, c_acc_timer, c_fw, c_fh; /* EyeControlTune */
    float s_damage_mod;                                                /* EyeShieldTune DamageModifier */
    /* DischargeModifier (the shields' melee discharge) */
    float s_discharge;
    float s_radius;               /* EyeEffectShield SphereRadius */
    float m_range;                /* EyeMRI Range */
    float f_range, f_switch_cost; /* EyeMagneticField (SwitchCost: stored, never read) */
    /* FrustrumWidth; the height is 0.4 */
    float f_fw;
    /* EyeEffectMagneticField ThrowParticles, EffectDistance */
    uint32_t f_pfx[4];
    int f_npfx;
    float f_fx_dist;
    /* the other EyeEffect particle lists (CRC of the base name, as ThrowParticles): EyeEffectShield
     * Particle, ParticleLocal, ParticleNotLocal; EyeEffectControl Particle, ParticleForNPCs.
     * The loaders do not bound the count (four slots each); the campaign's lists hold at most 4 */
    uint32_t pfx[EYE_PFX_N][4];
    int npfx[EYE_PFX_N];
    uint32_t f_throw, f_see; /* Eye_Field_Throw, Eye_Field_See */
    /* the field overlay's On: eye_magfield_body / _fire */
    uint32_t f_body, f_fire;
    uint32_t snd_select, snd_recharge, snd_low, snd_invalid;
    uint32_t snd_out[4], snd_off[4], snd_sel[4];
    uint32_t c_working, c_see, s_on, s_loop, s_mix, m_on, m_loop, m_see, m_mix;
    /* the powers': their tuning's Name, as CRCs it */
    uint32_t name_crc[4];
    /* the overlays' EyeEffect* records (copied to the
     * overlay's +0x140 ..): MaxFlashTicks, Red / Green / Blue, Max / MinFlashAlpha, ActiveAlpha, MaxFlickerTicks,
     * FlickerAlpha, FlickerFrequency, FlickerAmplitude, DepleteThreshold, TextureTile, RotSpeed (the alphas and colours
     * are ints) */
    struct {
        float flash_t;
        int r, g, b, max_a, min_a, act_a;
        float flick_t;
        int flick_a;
        float freq, amp, deplete, tile, rot;
    } fx[4];
} T;
/* a list of .crp paths, each the CRC of its base name without the extension */
static int pfx_list(const Bpd *b, const BpdObject *o, const char *field, uint32_t *out, int max) {
    uint32_t ty = 0;
    const void *v = bpd_field_typed(b, o, field, &ty);
    uint32_t off = 0;
    if (v) memcpy(&off, v, 4);
    int n = 0;
    if (v && (ty == 13 || ty == 6) && off != 0xFFFFFFFFu && off + 4 <= b->size) {
        uint32_t c;
        memcpy(&c, b->file + off, 4);
        for (uint32_t i = 0; i < c && n < max && off + 8 + 4 * i <= b->size; i++) {
            uint32_t si;
            memcpy(&si, b->file + off + 4 + 4 * i, 4);
            if (si >= b->nstr) continue;
            const char *path = b->strs[si], *base = path;
            for (const char *q = path; *q; q++)
                if (*q == '\\' || *q == '/') base = q + 1;
            char nm[96];
            const char *dot = strrchr(base, '.');
            size_t l = dot ? (size_t)(dot - base) : strlen(base);
            if (l >= sizeof(nm)) l = sizeof(nm) - 1;
            memcpy(nm, base, l);
            nm[l] = 0;
            out[n++] = eagl_crc32(nm);
        }
    }
    return n;
}
static const BpdObject *sp_obj(const Bpd *b, const char *cls) {
    const BpdObject *r = NULL;
    for (uint32_t i = 0; i < b->nobj; i++)
        if (!strcmp(b->obj[i].cls, cls) && bpd_get_int(b, &b->obj[i], "MP", 0) == 0) r = &b->obj[i];
    return r;
}
static void eye_reset(void);
void eagl_eye_load(const Bpd *b) {
    eye_reset();
    memset(&T, 0, sizeof(T));
    static const char *const CLS[4] = { "EyeControlTune", "EyeShieldTune", "EyeMRI", "EyeMagneticField" };
    for (int k = 0; k < 4; k++) T.p[k].button = k;
    if (b) {
        const BpdObject *o = sp_obj(b, "PlayerTuning");
        if (o) {
            T.energy_max = bpd_get_float(b, o, "EyeEnergyMax", 0.0f);
            T.recharge_delay = bpd_get_float(b, o, "EyeRechargeDelay", 0.0f);
            T.recharge_rate = bpd_get_float(b, o, "EyeRechargePerSecond", 0.0f);
        }
        for (int k = 0; k < 4; k++) {
            if (!(o = sp_obj(b, CLS[k]))) continue;
            T.p[k].initial = bpd_get_float(b, o, "InitialCost", 0.0f);
            T.p[k].per_s = bpd_get_float(b, o, "CostPerSecond", 0.0f);
            T.p[k].button = bpd_get_int(b, o, "ButtonPress", 0);
            {
                const uint32_t *ni = bpd_field(b, o, "Name"); /* a string: its index in the table */
                T.name_crc[k] = ni && *ni && *ni < b->nstr ? eagl_crc32(b->strs[*ni]) : 0;
            }
            if (k == EYE_CONTROL) {
                /* reads FrustumHeight / FrustumWidth; the data spells them Frustrum*: 0 -> 0.1 */
                T.c_fh = bpd_get_float(b, o, "FrustumHeight", 0.0f);
                T.c_fw = bpd_get_float(b, o, "FrustumWidth", 0.0f);
                T.c_range = bpd_get_float(b, o, "Range", 0.0f);
                T.c_turret_range = bpd_get_float(b, o, "TurretRange", 0.0f);
                T.c_acc_mod = bpd_get_float(b, o, "AccuracyModifier", 0.0f);
                T.c_acc_timer = bpd_get_float(b, o, "AccuracyTimer", 0.0f);
            } else if (k == EYE_SHIELD) {
                T.s_damage_mod = bpd_get_float(b, o, "DamageModifier", 0.0f);
                T.s_discharge = bpd_get_float(b, o, "DischargeModifier", 0.0f);
            } else if (k == EYE_MRI)
                T.m_range = bpd_get_float(b, o, "Range", 0.0f);
            /* (HoldHeight, ThrowForce, ThrowSpeed, ThrowDamage, SwitchCost and
             * the MP fields: read only by the modes 0 / 1 or not at all) */
            else {
                T.f_range = bpd_get_float(b, o, "Range", 0.0f);
                T.f_switch_cost = bpd_get_float(b, o, "SwitchCost", 0.0f);
                T.f_fw = bpd_get_float(b, o, "FrustrumWidth", 0.0f);
            }
        }
    }
    static const char *const FX[4] = { "EyeEffectControl", "EyeEffectShield", "EyeEffectMRI",
                                       "EyeEffectMagneticField" };
    for (int k = 0; b && k < 4; k++) {
        const BpdObject *o = sp_obj(b, FX[k]);
        if (!o) continue;
        T.fx[k].flash_t = bpd_get_float(b, o, "MaxFlashTicks", 0.0f);
        T.fx[k].r = bpd_get_int(b, o, "Red", 0);
        T.fx[k].g = bpd_get_int(b, o, "Green", 0);
        T.fx[k].b = bpd_get_int(b, o, "Blue", 0);
        T.fx[k].max_a = bpd_get_int(b, o, "MaxFlashAlpha", 0);
        T.fx[k].min_a = bpd_get_int(b, o, "MinFlashAlpha", 0);
        T.fx[k].act_a = bpd_get_int(b, o, "ActiveAlpha", 0);
        T.fx[k].flick_t = bpd_get_float(b, o, "MaxFlickerTicks", 0.0f);
        T.fx[k].flick_a = bpd_get_int(b, o, "FlickerAlpha", 0);
        T.fx[k].freq = bpd_get_float(b, o, "FlickerFrequency", 0.0f);
        T.fx[k].amp = bpd_get_float(b, o, "FlickerAmplitude", 0.0f);
        T.fx[k].deplete = bpd_get_float(b, o, "DepleteThreshold", 0.0f);
        T.fx[k].tile = bpd_get_float(b, o, "TextureTile", 0.0f);
        T.fx[k].rot = bpd_get_float(b, o, "RotSpeed", 0.0f);
        if (k == EYE_SHIELD) {
            T.s_radius = bpd_get_float(b, o, "SphereRadius", 0.0f);
            T.npfx[EYE_PFX_SHIELD] = pfx_list(b, o, "Particle", T.pfx[EYE_PFX_SHIELD], 4);
            T.npfx[EYE_PFX_SHIELD_LOCAL] = pfx_list(b, o, "ParticleLocal", T.pfx[EYE_PFX_SHIELD_LOCAL], 4);
            T.npfx[EYE_PFX_SHIELD_NOTLOCAL] = pfx_list(b, o, "ParticleNotLocal", T.pfx[EYE_PFX_SHIELD_NOTLOCAL], 4);
        }
        if (k == EYE_CONTROL) {
            T.npfx[EYE_PFX_HACK] = pfx_list(b, o, "Particle", T.pfx[EYE_PFX_HACK], 4);
            T.npfx[EYE_PFX_HACK_NPC] = pfx_list(b, o, "ParticleForNPCs", T.pfx[EYE_PFX_HACK_NPC], 4);
        }
        if (k == EYE_FIELD) {
            /* ThrowParticles: a list of .crp paths, each the CRC of its base name without the extension
             * at most 4 */
            uint32_t ty = 0;
            const void *v = bpd_field_typed(b, o, "ThrowParticles", &ty);
            uint32_t off = 0;
            if (v) memcpy(&off, v, 4);
            if (v && (ty == 13 || ty == 6) && off != 0xFFFFFFFFu && off + 4 <= b->size) {
                uint32_t n;
                memcpy(&n, b->file + off, 4);
                for (uint32_t i = 0; i < n && T.f_npfx < 4 && off + 8 + 4 * i <= b->size; i++) {
                    uint32_t si;
                    memcpy(&si, b->file + off + 4 + 4 * i, 4);
                    if (si >= b->nstr) continue;
                    const char *path = b->strs[si], *base = path;
                    for (const char *q = path; *q; q++)
                        if (*q == '\\' || *q == '/') base = q + 1;
                    char nm[96];
                    const char *dot = strrchr(base, '.');
                    size_t l = dot ? (size_t)(dot - base) : strlen(base);
                    if (l >= sizeof(nm)) l = sizeof(nm) - 1;
                    memcpy(nm, base, l);
                    nm[l] = 0;
                    T.f_pfx[T.f_npfx++] = eagl_crc32(nm);
                }
            }
            T.f_fx_dist = bpd_get_float(b, o, "EffectDistance", 0.0f);
        }
    }
    /* the static initialisers */
    T.snd_select = eagl_crc32("HUD_Eye_Select");
    T.snd_recharge = eagl_crc32("HUD_Eye_recharge");
    T.snd_low = eagl_crc32("HUD_EyePower_Low");
    T.snd_invalid = eagl_crc32("HUD_Invalid");
    T.snd_out[EYE_SHIELD] = eagl_crc32("Eye_Shield_power_out");
    T.snd_out[EYE_CONTROL] = eagl_crc32("Eye_MagContol_power_off");
    T.snd_out[EYE_FIELD] = eagl_crc32("Eye_Field_Power_off");
    T.snd_out[EYE_MRI] = eagl_crc32("Eye_MRI_Power_out");
    T.snd_off[EYE_FIELD] = eagl_crc32("Eye_Field_Off");
    T.snd_off[EYE_CONTROL] = eagl_crc32("Eye_MagControl_Off");
    T.snd_off[EYE_MRI] = eagl_crc32("Eye_MRI_off");
    T.snd_off[EYE_SHIELD] = eagl_crc32("Eye_Shield_Off");
    T.snd_sel[EYE_FIELD] = eagl_crc32("Eye_Field_Selected");
    T.snd_sel[EYE_CONTROL] = eagl_crc32("Eye_MagControl_Selected");
    T.snd_sel[EYE_MRI] = eagl_crc32("Eye_MRI_Selected");
    T.snd_sel[EYE_SHIELD] = eagl_crc32("Eye_Shield_Selected");
    T.c_working = eagl_crc32("Eye_MagControl_working");
    T.c_see = eagl_crc32("Eye_MagControl_See");
    T.s_on = eagl_crc32("Eye_Shield_On");
    T.s_loop = eagl_crc32("Eye_Energy_loop");
    T.s_mix = eagl_crc32("Eye_Shield_Mix");
    T.m_on = eagl_crc32("Eye_MRI_on");
    T.m_loop = eagl_crc32("Eye_MRI_loop");
    T.m_see = eagl_crc32("Eye_MRI_see");
    T.m_mix = eagl_crc32("Eye_MRI_Mix");
    T.f_throw = eagl_crc32("Eye_Field_Throw");
    T.f_see = eagl_crc32("Eye_Field_See");
    /* of each */
    T.f_body = eagl_crc32("eye_magfield_body");
    T.f_fire = eagl_crc32("eye_magfield_fire");
    LOG("eye: energy %.1f, recharge %.2f/s after %.1f s; costs hack %.1f+%.2f/s shield %.1f+%.2f/s MRI %.1f+%.2f/s field %.1f+%.2f/s; "
        "slots %d %d %d %d; hack range %.1f (frustum %.2f x %.2f), shield x%.2f, MRI range %.1f",
        T.energy_max, T.recharge_rate, T.recharge_delay, T.p[0].initial, T.p[0].per_s, T.p[1].initial, T.p[1].per_s,
        T.p[2].initial, T.p[2].per_s, T.p[3].initial, T.p[3].per_s, T.p[0].button, T.p[1].button, T.p[2].button,
        T.p[3].button, T.c_range, T.c_fw, T.c_fh, T.s_damage_mod, T.m_range);
}

/* ---- the manager (player +0x680) and the powers' own state */
#define MAXC 64
static struct {
    int slot[4];                      /* +0 .. +0xc: the kind in each slot (-1 empty) */
    int active, out, disabled, drain; /* +0x14, +0x16, +0x17, +0x18 */
    float mult;                       /* +0x1c */
    int sel;                          /* +0x8b0 */
    float energy, delay;              /* +0x8b4, +0x8b8 */
    /* +0x8bc, +0x8cc */
    int count[4];
    float spent[4];
    uint32_t has; /* player +0x10dc */
    /* the hack (+0x1f0 the switch, +0x1fc the soldier, +0x1f4 the turret, +0x200 its distance, +0x204 "seen", +0x20
     * fired). Only the switch is cleared by the deactivation and the Init; the soldier is looked
     * up again every idle step, the turret only when neither a soldier nor a switch is found (it stays from an earlier
     * step otherwise, and the activation tries it before the switch) */
    int c_trig, c_fired, c_seen, c_sol, c_tur;
    /* the shield's sounds (+0x1d0, +0x1d4) */
    uint32_t s_h[2];
    /* the MRI: the in-range list (+8..+0xc) and the out-of-range one (+0x14..+0x18), +0x20 the loop, +0x24 "seen" */
    int m_in[MAXC], m_nin, m_out[MAXC], m_nout;
    uint32_t m_loop;
    int m_seen;
    /* the four overlays by kind: +0x170 the owner (-1), +0x180 the state, +0x184 the next one, +0x188
     * the time (v-blanks), +0x18c / +0x190 the fade's alphas, +0x194 the flicker alpha, +0x198 / +0x19c / +0x1a0 the
     * rotation, its rate and acceleration */
    EaglEyeFx fx[4];
    int bubble; /* the shield overlay's sphere body is in the world (+0x1b0 +8) */
    /* the Magnetic Field (+0x600): +0x2a0 the target (the idle query's), +0x288 the held character (+0x274's
     * weak link), +0x270 ready (its EyePowerTargetReady, 0x5b), +0x2a4 the distance then, +0x2a8 its z when taken,
     * +0x2ac Eye_Field_See played; the overlay's weak link +0x1b8 (+0x1cc) the held character too (its
     * particles: fo_* below) */
    const void *f_target, *f_held, *f_fx_target;
    int f_ready, f_seen;
    float f_dist, f_z;
    /* the field overlay: +0x1b4 / +0x1b0 the body / fire holders (a weak link to a looping system; GERA: its handle +
     * 1, 0 none), +0x1d0 / +0x210 their model-space matrices (the
     * identity, row 3 set by the update), +0x250 / +0x254 the fire's position along the line and its step, +0x258 the
     * step's increase (0.005) */
    int fo_body, fo_fire;
    float fo_mb[16], fo_mf[16];
    float fo_s, fo_v;
} E = { .slot = { -1, -1, -1, -1 }, .sel = -1, .mult = 1.0f, .c_sol = -1, .c_tur = -1 };
/* the manager's +0x1c (player +0x69c): EyeEffectTrigger's RechargeModifier on enter (at least 1), 1 on exit */
void eagl_eye_set_recharge_mult(float m) {
    E.mult = m;
}
/* the constructor's state (+0x1c = 1, +0x8b0 = -1; GERA: every level load and restart) */
static void eye_reset(void) {
    memset(&E, 0, sizeof(E));
    for (int i = 0; i < 4; i++) E.slot[i] = -1;
    E.sel = -1;
    E.mult = 1.0f;
    E.c_trig = -1;
    E.c_sol = -1;
    E.c_tur = -1;
    for (int k = 0; k < 4; k++) E.fx[k].owner = -1;
    static const float I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    /* +0x1d0 / +0x210 identity, +0x250 = 1, +0x254 = 0 */
    memcpy(E.fo_mb, I, 64);
    memcpy(E.fo_mf, I, 64);
    E.fo_s = 1.0f;
    E.fo_v = 0.0f;
}
/* the overlays' events (select, unselect, on, off)
 */
static void fxp_select(EaglEyeFx *F, int k, int owner) {
    F->owner = owner;
    F->state = 4;
    F->next = 1;
    F->t = 0.0f;
    F->flick = T.fx[k].flick_a;
    F->rot = 0.0f;
    F->rotv = T.fx[k].rot;
    F->rota = 0.0f;
}
static void fxp_unselect(EaglEyeFx *F, int k) {
    F->state = 0;
    F->next = 0;
    F->t = 0.0f;
    F->rot = 0.0f;
    F->rotv = T.fx[k].rot;
    F->rota = 0.0f;
}
static void fxp_on(EaglEyeFx *F, int k) {
    F->t = 0.0f;
    F->rot = 0.0f;
    F->from = T.fx[k].max_a;
    F->state = 5;
    F->next = 2;
    F->to = T.fx[k].act_a;
    F->rotv = T.fx[k].rot;
    F->rota = T.fx[k].rot / T.fx[k].flash_t * -0.5f;
}
static void fxp_off(EaglEyeFx *F, int k) {
    F->from = T.fx[k].max_a;
    F->to = T.fx[k].min_a;
    if (F->state == 4) F->from = F->flick;
    F->state = 5;
    F->next = 3;
    F->t = 0.0f;
    F->rot = 0.0f;
    F->rotv = T.fx[k].rot;
    F->rota = 0.0f;
}
static void fxp_update(EaglEyeFx *F, int k, float dt, float energy, float mx) {
    float tp = 0x1.921fb6p+2f;
    switch (F->state) {
        case 1:
        case 3: F->t = F->t + dt; return;
        case 2: {
            F->t = F->t + dt;
            float r = F->rotv * dt + F->rot;
            F->rot = r;
            if (tp < r) F->rot = r - tp;
            float v = F->rota * dt + F->rotv, lo = T.fx[k].rot * 0.125f;
            F->rotv = v;
            if (v < lo) F->rotv = lo;
            if (T.fx[k].rot <= F->rotv && F->rotv != T.fx[k].rot) F->rotv = T.fx[k].rot;
            if (T.fx[k].deplete * mx <= energy) return;
            /* depleting */
            F->t = 0.0f;
            F->state = 4;
            F->next = 4;
            F->flick = T.fx[k].act_a;
            F->rota = T.fx[k].rot / T.fx[k].flash_t;
            return;
        }
        case 4: {
            float r = F->rotv * dt + F->rot;
            F->rot = r;
            if (tp < r) F->rot = r - tp;
            if (F->state == F->next) {
                float v = F->rota * dt + F->rotv;
                F->rotv = v;
                if (v < 0.0f) F->rotv = 0.0f;
                if (T.fx[k].rot <= F->rotv && F->rotv != T.fx[k].rot) F->rotv = T.fx[k].rot;
                F->t = F->t + dt;
                return;
            }
            if (F->t <= T.fx[k].flick_t && T.fx[k].flick_t != F->t) {
                F->t = F->t + dt;
                return;
            }
            break;
        }
        case 5: {
            float r = F->rotv * dt + F->rot;
            F->rot = r;
            if (tp < r) F->rot = r - tp;
            if (F->t <= T.fx[k].flash_t && T.fx[k].flash_t != F->t) {
                F->t = F->t + dt;
                return;
            }
            break;
        }
        default: return;
    }
    F->state = F->next;
    F->t = 0.0f;
}
/* ---- the field overlay's particles on the held character. Its Select
 * is the base's; Unselect and Off are the base's,
 * then the holders deleted; On is the base's, then the holders made; the update
 * the base's, then the two matrices. The target is the overlay's weak link +0x1b8 (+0x1cc; from the
 * field's Activate, cleared by its Deactivate): E.f_fx_target. */
/* the holders' deletion (on +0x1b0, then +0x1b4): the looping system's, then the link and the holder
 */
static void fo_kill(void) {
    if (E.fo_fire > 0 && H.pfx_kill) H.pfx_kill(H.ctx, E.fo_fire - 1);
    E.fo_fire = 0;
    if (E.fo_body > 0 && H.pfx_kill) H.pfx_kill(H.ctx, E.fo_body - 1);
    E.fo_body = 0;
}
/* after: +0x250 = 1, +0x254 = 0; with the target's character and its model
 * the body holder (+0x1b4), then the fire's (+0x1b0:
 * +0x210, eye_magfield_fire). (No character: the game-type-4 path, multiplayer.) The holders are written over without
 * a deletion: a second On without an Off (the 0x800000 lock lifted while the field kept a character not yet ready on)
 * leaves the first pair running, as the original's leaked holders do. */
static void fo_on(void) {
    E.fo_s = 1.0f;
    E.fo_v = 0.0f;
    const void *t = E.f_fx_target;
    if (!t || !H.field_joint || !H.field_joint(H.ctx, t, NULL, NULL)) return;
    if (E.fo_body || E.fo_fire)
        LOG("eye: the field overlay's On again without an Off: the old particles are left running (as the original)");
    int b = H.field_pfx ? H.field_pfx(H.ctx, t, T.f_body, E.fo_mb) : -1;
    E.fo_body = b >= 0 ? b + 1 : 0;
    int f = H.field_pfx ? H.field_pfx(H.ctx, t, T.f_fire, E.fo_mf) : -1;
    E.fo_fire = f >= 0 ? f + 1 : 0;
    LOG("eye: the field's particles on its character: body %d, fire %d", b, f);
}
/* after, with the target's character and model: p = its JO_thoracic in model
 * space (+0x138, row 3), W its world matrix, P = p x W; Q the player's position (power +4 the
 * player: its node's) + 1.74 in z; D = Q - P into the character's frame by the
 * rotation of (the orthonormal inverse: the transpose), its x87 length L, then (x87 length, 1 / len in
 * SSE, nothing when 0). The body's row 3 = p + 0.5 D; +0x254 += 0.005 (+0x258), +0x250
 * -= +0x254, below 0 back to 1 / 0; the fire's row 3 = p + (+0x250 x L) D: from the player's eye height down to the
 * joint, faster and faster, again and again. (No joint: GERA leaves the matrices; every campaign character has one.) */
static void fo_update(void) {
    const void *t = E.f_fx_target;
    float p[3], W[16], M[16], st[2], q[3];
    if (!t || !H.field_joint || !H.player_frame) return;
    if (!H.field_joint(H.ctx, t, p, W)) return;
    H.player_frame(H.ctx, M, st, q);
    float Px = ((p[2] * W[8] + p[1] * W[4]) + p[0] * W[0]) + W[12];
    float Py = ((p[2] * W[9] + p[1] * W[5]) + p[0] * W[1]) + W[13];
    float Pz = ((p[2] * W[10] + p[1] * W[6]) + p[0] * W[2]) + W[14];
    float qz = q[2] + 1.74000001f;
    float dx = q[0] - Px, dy = q[1] - Py, dz = qz - Pz;
    float lx = (dz * W[2] + dy * W[1]) + dx * W[0]; /* D x the transpose's rows */
    float ly = (dz * W[6] + dy * W[5]) + dx * W[4];
    float lz = (dz * W[10] + dy * W[9]) + dx * W[8];
    float L = (float)sqrt(((double)lz * lz + (double)ly * ly) + (double)lx * lx);
    double n2 = sqrt(((double)lx * lx + (double)ly * ly) + (double)lz * lz);
    if (n2 != 0.0) {
        float len = (float)n2, inv = 1.0f / len;
        lx = lx * inv;
        ly = inv * ly;
        lz = inv * lz;
    }
    E.fo_mb[12] = lx * 0.5f + p[0];
    E.fo_mb[13] = ly * 0.5f + p[1];
    E.fo_mb[14] = lz * 0.5f + p[2];
    float v = 0.00499999989f + E.fo_v, s = E.fo_s - v;
    E.fo_v = v;
    E.fo_s = s;
    if (0.0f > s) {
        E.fo_s = 1.0f;
        E.fo_v = 0.0f;
    }
    float f = E.fo_s * L;
    E.fo_mf[12] = lx * f + p[0];
    E.fo_mf[13] = ly * f + p[1];
    E.fo_mf[14] = lz * f + p[2];
}
static void fx_select(int k, int owner) {
    if (k >= 0) fxp_select(&E.fx[k], k, owner);
}
static void fx_unselect(int k) {
    if (k < 0) return;
    fxp_unselect(&E.fx[k], k);
    if (k == EYE_FIELD) fo_kill();
}
static void fx_on(int k) {
    if (k < 0) return;
    /* the hack overlay's is: its particles first (from the reticle list), then */
    if (k == EYE_CONTROL && H.hack_on_fx) H.hack_on_fx(H.ctx, E.c_sol, E.c_trig, E.c_tur);
    fxp_on(&E.fx[k], k);
    if (k == EYE_FIELD) fo_on();
}
static void fx_off(int k) {
    if (k < 0) return;
    fxp_off(&E.fx[k], k);
    if (k == EYE_FIELD) fo_kill();
}
static void fx_update(int k, float dt, float energy, float mx) {
    fxp_update(&E.fx[k], k, dt, energy, mx);
    if (k == EYE_FIELD) fo_update();
}
/* ---- the same machine for the NPCs' shield overlays (derives from the shield's) */
void eagl_eye_fx_reset(EaglEyeFx *f) {
    memset(f, 0, sizeof(*f));
    f->owner = -1;
}
void eagl_eye_fx_on(EaglEyeFx *f, int kind) {
    if (kind >= 0 && kind < 4) fxp_on(f, kind);
}
void eagl_eye_fx_off(EaglEyeFx *f, int kind) {
    if (kind >= 0 && kind < 4) fxp_off(f, kind);
}
void eagl_eye_fx_update(EaglEyeFx *f, int kind, float vb, float energy, float mx) {
    if (kind >= 0 && kind < 4) fxp_update(f, kind, vb, energy, mx);
}
int eagl_eye_fx_bubble(const EaglEyeFx *f) {
    return f->state == 2 || f->next == 2 || (f->state == 4 && f->next == 4);
}
float eagl_eye_shield_damage_mod(void) {
    return T.s_damage_mod;
}
float eagl_eye_shield_discharge(void) {
    return T.s_discharge;
}
float eagl_eye_shield_radius(void) {
    return T.s_radius;
}
float eagl_eye_mri_range(void) {
    return T.m_range;
}
void eagl_eye_hack_ranges(float *r, float *tr) {
    if (r) *r = T.c_range;
    if (tr) *tr = T.c_turret_range;
}
int eagl_eye_reticle_on(void) {
    return E.fx[EYE_CONTROL].state != 0 && E.fx[EYE_CONTROL].owner == 0;
}
int eagl_eye_pfx(int which, const uint32_t **list) {
    if (which < 0 || which >= EYE_PFX_N) {
        if (list) *list = NULL;
        return 0;
    }
    if (list) *list = T.pfx[which];
    return T.npfx[which];
} /* (= Range; single player) */
int eagl_eye_bubble_on(void) {
    return E.bubble;
}
/* (bucket 0x1f, per viewport): the colour +0x174 by the state; the original draws it (eagl_eye.h) */
int eagl_eye_overlay(int k, int viewer, uint32_t *argb, float *tile) {
    if (k < 0 || k > 3 || E.fx[k].owner != viewer) return 0;
    int a;
    if (E.fx[k].state == 2) {
        long double x = ((long double)__builtin_sinl((long double)E.fx[k].t * (long double)0x1.41b088p-3f) + 1.0L) *
                        /* (sin(t x k) + 1) x ActiveAlpha (+0x150) x -0.25, on the x87 */
                        (long double)T.fx[k].act_a * -0.25L;
        a = T.fx[k].act_a - (int)x;
    } else if (E.fx[k].state == 4) {
        long double x = __builtin_sinl((long double)E.fx[k].t / (long double)T.fx[k].flash_t *
                                       (long double)T.fx[k].freq * (long double)0x1.921cacp+1f) *
                        (long double)T.fx[k].amp * (long double)E.fx[k].flick;
        a = (int)x + E.fx[k].flick;
    } else if (E.fx[k].state == 5) {
        float d = (float)(E.fx[k].from - E.fx[k].to) / T.fx[k].flash_t * E.fx[k].t;
        a = (int)((float)E.fx[k].from - d);
        if (a < E.fx[k].to) a = E.fx[k].to;
        if (E.fx[k].from < a) a = E.fx[k].from;
    } else
        return 0;
    *argb = (uint32_t)a << 24 | (uint32_t)(T.fx[k].r & 0xff) << 16 | (uint32_t)(T.fx[k].g & 0xff) << 8 |
            (uint32_t)(T.fx[k].b & 0xff);
    *tile = T.fx[k].tile;
    return 1;
}
static const char *const NAME[4] = { "EM hack", "shield", "MRI", "magnetic field" };
static int selected_power(void) {
    return E.sel >= 0 ? E.slot[E.sel] : -1;
} /* (the kind here) */
float eagl_eye_energy(void) {
    return E.energy;
}
float eagl_eye_energy_max(void) {
    return T.energy_max;
}
int eagl_eye_selected(void) {
    return E.sel;
}
int eagl_eye_active(void) {
    return E.active;
}
uint32_t eagl_eye_name_crc(void) {
    int k = selected_power();
    return k >= 0 && k < 4 ? T.name_crc[k] : 0;
}
int eagl_eye_draining(void) {
    return E.drain;
}
uint32_t eagl_eye_has(void) {
    return E.has;
}
int eagl_eye_kind(void) {
    return selected_power();
}
/* the favourite power: the slot with the most activations (StatsTuning's
 * FavoriteEyeDeterminedByActivation) or the most energy spent, the later slot on a tie; its power's kind (the
 * casts: 0 .. 3), 1 for an empty slot (the "not found" error) */
int eagl_eye_favorite(int by_activation) {
    int i;
    if (by_activation) {
        i = E.count[0] <= E.count[1];
        if (E.count[i] <= E.count[2]) i = 2;
        if (E.count[i] <= E.count[3]) i = 3;
    } else {
        i = E.spent[0] <= E.spent[1];
        if (E.spent[i] <= E.spent[2]) i = 2;
        if (E.spent[i] <= E.spent[3]) i = 3;
    }
    return E.slot[i] < 0 ? 1 : E.slot[i];
}
int eagl_eye_shield_on(void) {
    return E.active && selected_power() == EYE_SHIELD;
}

/* ---- the Magnetic Field (+0x600). Its active
 * update always runs mode 2 (2, never written; game type 4 takes): the target is thrown
 * as soon as it is ready. Modes 0 / 1 (held at HoldHeight, thrown at ThrowSpeed) are
 * unreachable, and with them HoldHeight, ThrowSpeed, ThrowForce, ThrowDamage and SwitchCost (stored, read
 * by nothing else). */
/* the camera of the last post-physics step */
static float g_cam[16];
static int g_cam_ok;
static int32_t trunc_x86(float x) { /* the x86's truncation (out of range: 0x80000000) */
    if (!(x > -2147483648.0f && x < 2147483648.0f)) return INT32_MIN;
    return (int32_t)x;
}
/* the rotation about a unit axis, the angle in 2^24ths of a turn (a x 2670176.75 truncated),
 * sin / cos from the x87 (the step x 3.7450703e-7) */
static void rot_axis(float R[16], const float a[3], float ang) {
    static const union {
        uint32_t u;
        float f;
    } K = { 0x34c90fdbu };
    int32_t q = trunc_x86(ang * 2670176.75f);
    double qa = (double)q * (double)K.f;
    float sn = (float)sin(qa), c = (float)cos(qa), k = 1.0f - c;
    float x = a[0], y = a[1], z = a[2];
    memset(R, 0, 64);
    R[0] = x * x * k + c;
    R[1] = z * sn + y * x * k;
    R[2] = z * x * k - y * sn;
    R[4] = y * x * k - z * sn;
    R[5] = y * y * k + c;
    R[6] = x * sn + z * y * k;
    R[8] = y * sn + z * x * k;
    R[9] = z * y * k - x * sn;
    R[10] = z * z * k + c;
    R[15] = 1.0f;
}
/* the throw. Mode 2 skips the 0.95 stick threshold. The direction is the stick's in
 * the player's frame, raised by 5 degrees (x pi / 180: about the stick direction x up), through the player's
 * world matrix and normalised; telegram 0x3e {+0x10 the direction, +0x1c 1.0, +0x20 power} to the held character after
 * its +0x281 = 1; then 0x5d to the player's own script (the field deactivated: the original sends it 0x5e), the
 * player's ObjectScoringEvent {10 EyeField, 3} and the link cleared */
static void field_throw(float x, float y, float power) {
    if (!(0.0f < power)) power = 1.0f;
    float M[16], st[2] = { 0, 0 }, pp[3];
    if (H.player_frame)
        H.player_frame(H.ctx, M, st, pp);
    else
        return;
    float len = (float)sqrt((double)x * x + (double)y * y); /* x87 */
    float vx = x, vy = y, vz = 0.0f;
    if (len != 0.0f) {
        float k = 1.0f / len;
        vx = k * x;
        vy = k * y;
        vz = k * 0.0f;
    }
    float ax[3] = { vy - vz * 0.0f, vz * 0.0f - vx, vx * 0.0f - vy * 0.0f };
    float R[16];
    rot_axis(R, ax, 5.0f * 0.0174532924f);
    float px = (R[8] * vz + R[4] * vy) + R[0] * vx;
    float py = (R[9] * vz + R[5] * vy) + R[1] * vx;
    float pz = (R[10] * vz + R[6] * vy) + R[2] * vx;
    float d[3] = { (M[8] * pz + M[4] * py) + M[0] * px, (M[9] * pz + M[5] * py) + M[1] * px,
                   (M[10] * pz + M[6] * py) + M[2] * px };
    float l = (float)sqrt(((double)d[2] * d[2] + (double)d[1] * d[1]) + (double)d[0] * d[0]);
    if (l != 0.0f) {
        float k = 1.0f / l;
        d[0] = k * d[0];
        d[1] = k * d[1];
        d[2] = k * d[2];
    }
    const void *h = E.f_held;
    LOG("eye: the magnetic field throws (stick %.2f %.2f): direction (%.3f %.3f %.3f), power %.2f (0x3e)", x, y, d[0],
        d[1], d[2], power);
    if (H.field_gravity) H.field_gravity(H.ctx, h, 1); /* +0x281 = 1 */
    if (H.field_throw) H.field_throw(H.ctx, h, d, power);
    if (H.tell_self) H.tell_self(H.ctx, 0x5d);
    /* ObjectScoringEvent {10, 3} to the player's handler */
    eagl_stats_object_event(0, ST_EYEFIELD);
    E.f_held = NULL;
}
/* (single player). The held link (+0x274) takes the idle query's target (+0x2a0); (the target's
 * is a player only in multiplayer: its line-of-sight rays and the player's +0x240 bit 29 are skipped). The
 * tests (the host's): -1 drops the link and fails, 0 (AI mode 8) fails keeping it. Then the overlay's target
 * the character turned to the camera, 0x5a {it} to the player's own script (active, held, not
 * ready), 0x59 {the multiplayer tuning, the player} to it, +0x2a8 = its z, the ThrowParticles and
 * Eye_Field_Throw on the player */
static int field_activate(void) {
    E.f_held = E.f_target;
    if (!E.f_held) {
        LOG("eye: the magnetic field has no target (none in the idle search): not activated");
        return 0;
    }
    int r = H.field_check ? H.field_check(H.ctx, E.f_held) : -1;
    if (r < 0) {
        LOG("eye: the magnetic field's target refused: let go");
        E.f_held = NULL;
        return 0;
    }
    if (r == 0) {
        LOG("eye: the magnetic field's target is in AI mode 8: nothing happens");
        return 0;
    }
    const void *h = E.f_held;
    E.f_fx_target = h;
    if (g_cam_ok && H.field_face) H.field_face(H.ctx, h, &g_cam[12]);
    if (H.field_tell) H.field_tell(H.ctx, 0x5a, h);
    if (H.field_grab) H.field_grab(H.ctx, h);
    float p[3];
    if (H.field_pos && H.field_pos(H.ctx, h, p)) E.f_z = p[2];
    if (g_cam_ok && H.field_fx) H.field_fx(H.ctx, h, g_cam, T.f_pfx, T.f_npfx, T.f_fx_dist);
    play(T.f_throw);
    return 1;
}
/* selected and not active: the target (with the camera, FrustrumWidth x 0.4, near 1, far
 * Range; the original makes the camera's rows orthonormal first: GERA's camera already is), Eye_Field_See once a target
 * turns up (+0x2ac) */
static void field_idle(const float L[16]) {
    const void *t = L && H.field_find ? H.field_find(H.ctx, L, T.f_range, T.f_fw, 0.4f) : NULL;
    if (t != E.f_target) LOG("eye: magnetic field target %s", t ? "found" : "lost");
    E.f_target = t;
    if (!E.f_seen) {
        if (t) {
            play(T.f_see);
            E.f_seen = 1;
            return;
        }
    } else if (t)
        return;
    E.f_seen = 0;
}
/* the player dead (<= 0): 0x5e to the held character and the link cleared; then mode 2,
 * ready -> the throw along the move sticks (+0x2a4 / +0x2a8; both under 0.1: straight ahead (0, 1)), power
 * 0.4; held, not ready -> its +0x281 = 0 every step; nothing held -> with the field active, 0x5c to the
 * player's own script */
static void field_active(float health) {
    if (E.f_held && !(0.0f < health)) {
        LOG("eye: the player is dead: the magnetic field lets go (0x5e)");
        if (H.field_release) H.field_release(H.ctx, E.f_held);
        E.f_held = NULL;
    }
    if (E.f_held) {
        if (E.f_ready) {
            float M[16], st[2] = { 0, 0 }, pp[3];
            if (H.player_frame) H.player_frame(H.ctx, M, st, pp);
            if (fabsf(st[0]) < 0.1f && fabsf(st[1]) < 0.1f)
                field_throw(0.0f, 1.0f, 0.4f);
            else
                field_throw(st[0], st[1], 0.4f);
            return;
        }
        if (H.field_gravity) H.field_gravity(H.ctx, E.f_held, 0);
        return;
    }
    if (E.active && selected_power() == EYE_FIELD && H.tell_self) H.tell_self(H.ctx, 0x5c);
}
const void *eagl_eye_field_held(void) {
    return E.f_held;
}
void eagl_eye_forget(const void *k) {
    if (!k) return;
    if (E.f_target == k) E.f_target = NULL;
    if (E.f_fx_target == k) E.f_fx_target = NULL;
    if (E.f_held == k) {
        E.f_held = NULL;
        LOG("eye: the magnetic field's character was removed");
    }
}

/* the powers' (deactivate) */
static void p_deactivate(int k) {
    /* (+0x1f0, +0x20, the two lists emptied) */
    if (k == EYE_CONTROL) {
        E.c_trig = -1;
        E.c_fired = 0;
    }
    if (k == EYE_CONTROL && H.hack_list_clear)
        H.hack_list_clear(H.ctx);
    else if (k == EYE_SHIELD) {
        stop(&E.s_h[0]);
        stop(&E.s_h[1]);
        if (H.mix_clear) H.mix_clear(H.ctx, T.s_mix, 3);
        /* both lists marked off, then emptied */
    } else if (k == EYE_MRI) {
        for (int i = 0; i < E.m_nin; i++)
            if (H.char_mark) H.char_mark(H.ctx, E.m_in[i], 0);
        for (int i = 0; i < E.m_nout; i++)
            if (H.char_mark) H.char_mark(H.ctx, E.m_out[i], 0);
        E.m_nin = E.m_nout = 0;
        stop(&E.m_loop);
        if (H.mix_clear) H.mix_clear(H.ctx, T.m_mix, 3);
    } else if (k == EYE_FIELD) {
        const void *h = E.f_held;
        if (h) {
            E.f_held = NULL;
            /* 0x5e to the held character (the player's telegram list the sender), then (it has a character)
             * not hurtling (+0x22b = 0), +0x281 = 1 (the physics' z again) */
            LOG("eye: the magnetic field lets go (0x5e)");
            if (H.field_release) H.field_release(H.ctx, h);
            if (H.field_hurtle) H.field_hurtle(H.ctx, h, 0);
            if (H.field_gravity) H.field_gravity(H.ctx, h, 1);
        }
        /* +0x274 / +0x1c4 (0x1d0 .. 0x1dc) unlinked */
        E.f_held = NULL;
        E.f_fx_target = NULL;
        E.f_ready = 0; /* +0x270 */
    }
}
/* the powers' (activate): 1 when it took */
static int p_activate(int k) {
    if (k == EYE_CONTROL) {
        /* (the player's +0x240 bit 29 case: the electrocution's +0xf9c, multiplayer) */
        if (E.c_sol >= 0) {
            /* the soldier (+0x1fc): its character's telegram list (is 0 for NPCs) gets 0xdc with
             * {AccuracyTimer x 59.94, AccuracyModifier}, the player's telegram list as the sender */
            float tv = T.c_acc_timer * 59.93999481f;
            LOG("eye: the hack jams soldier #%d (0xdc: x%.1f inaccuracy for %.0f v-blanks)", E.c_sol, T.c_acc_mod, tv);
            if (H.hack_soldier_use) H.hack_soldier_use(H.ctx, E.c_sol, tv, T.c_acc_mod);
            E.c_fired = 1;
            play(T.c_working);
            return 1;
        }
        if (E.c_tur >= 0) {
            /* the turret (+0x1f4): its AI (+0x6c): team 1, the
             * target dropped, the sensor made again; its weapon (+0x48): the player's projectile
             * layer */
            LOG("eye: the hack takes over turret #%d (team 1, layer 4)", E.c_tur);
            if (H.hack_turret_use) H.hack_turret_use(H.ctx, E.c_tur);
            E.c_fired = 1;
            play(T.c_working);
            return 1;
        }
        if (E.c_trig < 0) return 0;
        E.c_fired = 1;
        play(T.c_working);
        LOG("eye: the hack fires the switch #%d (0x162, the eye's flag)", E.c_trig);
        if (H.hack_use) H.hack_use(H.ctx, E.c_trig); /* +0x80 = 1 there, = the player */
        return 1;
    }
    if (k == EYE_SHIELD) {
        E.s_h[0] = play(T.s_on);
        E.s_h[1] = play(T.s_loop);
        if (H.mix_set) H.mix_set(H.ctx, T.s_mix, 3);
        if (H.hud_event) H.hud_event(H.ctx, 0x20);
        return 1; /* (player +0x108's: multiplayer) */
    }
    if (k == EYE_MRI) {
        play(T.m_on);
        E.m_loop = play(T.m_loop);
        if (H.mix_set) H.mix_set(H.ctx, T.m_mix, 3);
        return 1;
    }
    return field_activate();
}
static void invalid(void) {
    if (E.has) play(T.snd_invalid);
}

/* energy += a; out of it: the power's out sound, then without its off sound */
static void energy_add(float a) {
    E.energy = a + E.energy;
    if (!(E.energy <= 0.0f)) return;
    E.energy = 0.0f;
    if (E.active) {
        int k = selected_power();
        play(k == EYE_SHIELD    ? T.snd_out[EYE_SHIELD]
             : k == EYE_CONTROL ? T.snd_out[EYE_CONTROL]
             : k == EYE_FIELD   ? T.snd_out[EYE_FIELD]
                                : T.snd_out[EYE_MRI]);
        LOG("eye: %s out of energy", k >= 0 ? NAME[k] : "?");
    }
    E.out = 1;
    eagl_eye_deactivate();
}
/* GERA: the debug menu's Infinite Eye Powers. Not in the original. Kept outside the level's
 * state (the menu's switches carry over a level switch; main.c sets it again at every level start). While on, no
 * energy is spent (activation, the per-second cost, shield hits, the drain) and the energy is held at the maximum, so a
 * power never runs out; which powers the player has (+0x10dc) is unchanged. */
static int g_eye_inf;
void eagl_eye_debug_infinite(int on) {
    g_eye_inf = on != 0;
    if (g_eye_inf && T.energy_max > 0.0f) {
        E.energy = T.energy_max;
        E.out = 0;
    }
}
/* (for a loss: the stats, the recharge delay restarted) */
void eagl_eye_add(float a, int flag) {
    (void)flag;
    float e = E.energy;
    if (a < 0.0f && g_eye_inf) return; /* GERA: Infinite Eye Powers: nothing spent */
    if (a < 0.0f) {
        a = 0.0f - a;
        if (e < a) a = e;
        if (E.sel >= 0) E.spent[E.sel] = E.spent[E.sel] + a;
        energy_add(0.0f - a);
        E.delay = T.recharge_delay;
    } else if (e != T.energy_max) {
        float d = a;
        if (T.energy_max < e + a) d = T.energy_max - e;
        energy_add(d);
    }
}

void eagl_eye_deactivate(void) {
    int k = selected_power();
    if (k < 0) return;
    LOG("eye: +++ Disabling EyePower %d", E.sel);
    /* the field holding a character (soldiers are characters) that is not ready yet stays on, even when
     * out of energy (comes here too) */
    if (k == EYE_FIELD && E.f_held && !E.f_ready) {
        LOG("eye: the magnetic field holds a character not ready: kept on");
        return;
    }
    if (E.active) {
        if (!E.out)
            play(k == EYE_SHIELD  ? T.snd_off[EYE_SHIELD]
                 : k == EYE_FIELD ? T.snd_off[EYE_FIELD]
                 : k == EYE_MRI   ? T.snd_off[EYE_MRI]
                                  : T.snd_off[EYE_CONTROL]);
        E.active = 0;
        p_deactivate(k);
        fx_off(k); /* the overlay's */
    }
}
static void activate(int free_);
void eagl_eye_activate(void) {
    activate(0);
}
static void activate(int free_) {
    int k = selected_power();
    if (k < 0 || E.disabled) return;
    if (free_) {
        E.count[E.sel]++;
        p_activate(k);
        E.active = 1;
        E.out = 0;
        fx_on(k);
        return;
    }
    if (E.energy <= T.p[k].initial) {
        play(T.snd_low);
        LOG("eye: %s: energy %.2f <= %.1f (HUD_EyePower_Low)", NAME[k], E.energy, T.p[k].initial);
        return;
    }
    LOG("eye: +++ Activating EyePower %d (%s)", E.sel, NAME[k]);
    if (!p_activate(k)) {
        LOG("eye: %s: the power's activate said no", NAME[k]);
        return;
    }
    E.count[E.sel]++;
    E.active = 1;
    eagl_eye_add(0.0f - T.p[k].initial, 1);
    E.out = 0;
    fx_on(k); /* the overlay's */
}
void eagl_eye_toggle(float health, int dead_flag) {
    LOG("eye: toggle (health %.1f, dead flag %d): slot %d, kind %d, active %d, energy %.1f / %.1f, has %x, disabled %d",
        health, dead_flag, E.sel, selected_power(), E.active, E.energy, T.energy_max, (unsigned)E.has, E.disabled);
    if (!(0.0f < health) || dead_flag) return;
    if (!E.active)
        activate(0);
    else
        eagl_eye_deactivate();
}
static void select_slot(int slot) {
    if (slot < 0 || slot > 3 || E.slot[slot] < 0) return;
    int k = E.slot[slot];
    /* the +0x10dc bit by kind: the hack bit 2, shield 1, MRI 3, field 0 */
    static const uint32_t NEED[4] = { 4, 2, 8, 1 };
    if ((E.active && selected_power() == EYE_FIELD) || !(E.has & NEED[k])) {
        LOG("eye: slot %d (kind %d) refused: %s", slot, k,
            !(E.has & NEED[k]) ? "power not given (+0x10dc)" : "the field is active");
        invalid();
        return;
    } /* (the unlock cheat) */
    if (slot != E.sel) {
        if (selected_power() >= 0) {
            fx_unselect(selected_power());  /* the overlay's */
            p_deactivate(selected_power()); /* (no off sound, no active flag check) */
        }
        E.sel = slot;
        E.active = 0;
        fx_select(k, 0); /* the overlay's (player 0) */
        play(k == EYE_CONTROL  ? T.snd_sel[EYE_CONTROL]
             : k == EYE_FIELD  ? T.snd_sel[EYE_FIELD]
             : k == EYE_SHIELD ? T.snd_sel[EYE_SHIELD]
             : k == EYE_MRI    ? T.snd_sel[EYE_MRI]
                               : T.snd_select);
        /* (activation on select is never set) */
    }
    if (H.hud_event) H.hud_event(H.ctx, 0x1f);
    LOG("eye: +++ Setting EyePower %d (%s)", E.sel, NAME[k]);
}
void eagl_eye_select(int slot, float health) {
    if (0.0f < health) select_slot(slot);
}
void eagl_eye_field_msg(int id, const void *k) {
    /* +0x14 = 1, then (the selected power is the field) */
    if (id == 0x5a) {
        E.active = 1;
        if (selected_power() == EYE_FIELD) {
            E.f_held = k;
            E.f_ready = 0;
        }
        return;
    }
    if (id == 0x5b) { /* active and the field selected */
        if (!E.active || selected_power() != EYE_FIELD) return;
        E.f_ready = 1;
        if (E.f_held) {
            float a[3] = { 0, 0, 0 }, b[3] = { 0, 0, 0 }, M[16], st[2];
            if (H.field_pos) H.field_pos(H.ctx, E.f_held, a);
            if (H.player_frame) H.player_frame(H.ctx, M, st, b);
            float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
            E.f_dist = sqrtf(dx * dx + dy * dy + dz * dz);
        }
        LOG("eye: the magnetic field's target is ready (0x5b): %.2f m", E.f_dist);
    }
}

void eagl_eye_spawn(uint32_t has_bits) {
    E.has = has_bits;
    E.energy = T.energy_max;
    for (int i = 0; i < 4; i++) E.slot[i] = -1;
    for (int k = 0; k < 4; k++)
        if (T.p[k].button >= 0 && T.p[k].button < 4) E.slot[T.p[k].button] = k;
    for (int i = 0; i < 4; i++) {
        E.count[i] = 0;
        E.spent[i] = 0.0f;
    }
    E.c_trig = -1; /* the hack's Init: +0x1f0 = 0 */
    /* the kept selection's overlay */
    if (selected_power() >= 0) fx_select(selected_power(), 0);
    LOG("eye: reset: energy %.1f, powers %s%s%s%s, selected %d", E.energy, E.has & 1 ? "field " : "",
        E.has & 2 ? "shield " : "", E.has & 4 ? "hack " : "", E.has & 8 ? "MRI" : "", E.sel);
    select_slot(2); /* single player 2 */
}
void eagl_eye_spawn_end(void) {
    if (E.active) eagl_eye_deactivate();
}

/* ---- the per-step parts */
/* the MRI's: every character (the scene's list) sorted */
static void mri_lists(const float pp[3]) {
    E.m_nin = E.m_nout = 0;
    int n = H.chars ? H.chars(H.ctx) : 0;
    for (int k = 0; k < n; k++) {
        float p[3];
        if (!H.char_pos || !H.char_pos(H.ctx, k, p)) continue;
        /* x87 |p - player|, truncated and read back unsigned */
        long double dx = (long double)(pp[0] - p[0]), dy = (long double)(pp[1] - p[1]);
        float dzf = pp[2] - p[2];
        long double dz = dzf;
        long double l = __builtin_sqrtl(dz * dz + dy * dy + dx * dx);
        long long t = (long long)l;
        double d = (double)(int32_t)t;
        if ((int32_t)t < 0) d += 4294967296.0;
        /* a character whose AI has its eye shield up goes in the out-of-range list */
        int sh = H.char_shielded && H.char_shielded(H.ctx, k);
        if (d <= (double)T.m_range && !sh) {
            if (E.m_nin < MAXC) E.m_in[E.m_nin++] = k;
        } else if (E.m_nout < MAXC)
            E.m_out[E.m_nout++] = k;
    }
}
void eagl_eye_step(const float player_pos[3]) {
    if (selected_power() < 0 || !E.active) return;
    /* (the hack's and the shield's do nothing) */
    if (selected_power() == EYE_MRI) mri_lists(player_pos);
    else if (selected_power() == EYE_FIELD && E.f_held && E.f_ready && H.field_hurtle)
        H.field_hurtle(H.ctx, E.f_held, 1);
}
/* the hack's, selected and not active: Eye_MagControl_See when a target turns up, the targets (
 * the soldiers; with none, the switches; with neither, the turrets), the prompt (switches only) */
static void hack_idle(const float L[16]) {
    int prev = E.c_trig;
    /* first: the reticle's target list, from the last step's targets (+0x1fc the soldier, +0x1f8 the switch's
     * mech, +0x1f4 the turret) */
    if (H.hack_list) H.hack_list(H.ctx, E.c_sol, E.c_trig, E.c_tur);
    if (!E.c_seen) {
        if (E.c_sol >= 0 || E.c_tur >= 0 || prev >= 0) {
            E.c_seen = 1;
            play(T.c_see);
        } else if (E.c_tur < 0 && prev < 0)
            E.c_seen = 0;
    } else if (E.c_sol < 0 && E.c_tur < 0 && prev < 0)
        E.c_seen = 0;
    int sol = H.hack_soldier && L ? H.hack_soldier(H.ctx, L, T.c_range, T.c_fw, T.c_fh) : -1;
    int t = -1;
    if (sol < 0) t = H.hack_find && L ? H.hack_find(H.ctx, L, T.c_range, T.c_fw, T.c_fh) : -1;
    if (sol < 0 && t < 0) {
        int tu = H.hack_turret && L ? H.hack_turret(H.ctx, L, T.c_turret_range, T.c_fw, T.c_fh) : -1;
        if (tu != E.c_tur) LOG("eye: hack turret %d", tu);
        E.c_tur = tu;
    }
    if (sol != E.c_sol) LOG("eye: hack soldier %d", sol);
    E.c_sol = sol;
    /* (the reticle) are not ported */
    if (t < 0) {
        if (H.hack_prompt) H.hack_prompt(H.ctx, prev, 0);
    } /* 0x1f6 */
    else if (E.energy < T.p[EYE_CONTROL].initial) {
        if (H.hack_prompt) H.hack_prompt(H.ctx, prev, 0);
    } else if (H.hack_prompt)
        H.hack_prompt(H.ctx, t, 1); /* 0x1f5 (unless the same text) */
    if (t != prev) LOG("eye: hack target %d", t);
    E.c_trig = t;
}
/* the MRI's */
static void mri_active(void) {
    for (int i = 0; i < E.m_nin; i++)
        if (H.char_mark) H.char_mark(H.ctx, E.m_in[i], 1);
    for (int i = 0; i < E.m_nout; i++)
        if (H.char_mark) H.char_mark(H.ctx, E.m_out[i], 0);
    int a = H.aim_char ? H.aim_char(H.ctx) : 0;
    if (!E.m_seen) {
        if (a) {
            play(T.m_see);
            E.m_seen = 1;
        } else
            E.m_seen = 0;
    } else if (!a)
        E.m_seen = 0;
    /* (a game flag bit 0 would stop the loop and the mix here) */
}
static void recharge(float vb) {
    float dt = vb * 0x1.11570cp-6f;
    if (E.drain) {
        eagl_eye_add(0.0f - T.recharge_rate * dt, 1);
        return;
    }
    if (!(E.energy < T.energy_max) || E.active) return;
    if (E.delay <= 0.0f) {
        eagl_eye_add(E.mult * T.recharge_rate * dt, 1); /* (the overcharge's boost: game type 4 only) */
        E.out = 0;
        return;
    }
    E.delay = E.delay - dt;
    if (E.delay <= 0.0f && E.energy < T.energy_max * 0.2f) {
        play(T.snd_recharge);
        LOG("eye: recharging from %.2f", E.energy);
    }
}
void eagl_eye_update(float vb, float health, const float L[16]) {
    if (L) {
        memcpy(g_cam, L, 64);
        g_cam_ok = 1;
    }
    if (g_eye_inf && E.energy < T.energy_max) {
        E.energy = T.energy_max;
        E.out = 0;
    } /* GERA: Infinite Eye Powers */
    for (int i = 0; i < 4; i++) {
        if (E.slot[i] < 0) continue;
        int k = E.slot[i];
        /* the shield overlay's: its sphere body first */
        if (k == EYE_SHIELD) {
            int on = eagl_eye_fx_bubble(&E.fx[k]);
            if (on != E.bubble) {
                E.bubble = on;
                LOG("eye: the shield's sphere (radius %.2f, layer 0x1c) %s the world", T.s_radius,
                    on ? "enters" : "leaves");
                if (H.bubble) H.bubble(H.ctx, on);
            }
        }
        fx_update(k, vb, E.energy, T.energy_max);
    }
    if (!(0.0f < health)) return;
    int k = selected_power();
    if (k >= 0) {
        if (!E.active) {
            if (k == EYE_CONTROL)
                hack_idle(L);
            else if (k == EYE_FIELD)
                field_idle(L);
        } else {
            if (k == EYE_CONTROL) {
                if (E.c_fired && H.tell_self) H.tell_self(H.ctx, 0x5d);
            }
            else if (k == EYE_MRI)
                mri_active();
            else if (k == EYE_FIELD)
                field_active(health);
            /* (the shield's: the game flag) */
            if (E.active) {
                long double c = (long double)vb * (long double)0x1.11570cp-6f * (long double)T.p[k].per_s;
                eagl_eye_add((float)-c, 1);
                recharge(vb);
                return;
            }
        }
    }
    recharge(vb);
}
float eagl_eye_shield_hit(float damage) {
    if (!(0.0f < damage) || !eagl_eye_shield_on()) return damage;
    long double e = (long double)T.s_damage_mod * (long double)damage; /* the product, unrounded (x87) */
    eagl_eye_add((float)-e, 1);
    LOG("eye: the shield takes %.2f damage for %.2f energy (left %.2f)", damage, (float)e, E.energy);
    return 0.0f;
}

/* the player's bubble hit by a bullet: DamageModifier x (the tuning's Damage x ShieldDamageMultiplier) from
 * the energy (the message fills for it is not used further) */
void eagl_eye_bubble_hit(float d) {
    float x = T.s_damage_mod * d;
    eagl_eye_add(0.0f - x, 1);
    LOG("eye: a bullet on the shield's sphere: %.2f energy (left %.2f)", x, E.energy);
}

/* the level's teardown: the eye powers' manager (its tuning, state and host: the player's); every static of
 * the level's as at the process start (eagl_reset.h) */
#define EAGL_EYE_LEVEL_FREE_INIT(X) X(H) X(T) X(E) X(g_cam_ok) X(g_cam)
#define EAGL_EYE_LEVEL_FREE_ZERO(X)
LEVEL_STATE(EAGL_EYE_LEVEL_FREE_INIT, EAGL_EYE_LEVEL_FREE_ZERO)
void eagl_eye_level_free(void) {
    level_state_reset();
}
