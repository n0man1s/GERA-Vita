/* The player profile (SPlayerProfile) and its save data: see eagl_profile.h. Original GERA code. */
#include "game/eagl_profile.h"
#include "game/eagl_stats.h"
#include "core/step60.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static uint16_t get_u16(const EaglProfile *p, int o) {
    uint16_t v;
    memcpy(&v, p->b + o, 2);
    return v;
}
static uint32_t get_u32(const EaglProfile *p, int o) {
    uint32_t v;
    memcpy(&v, p->b + o, 4);
    return v;
}
static void put_u16(EaglProfile *p, int o, uint16_t v) {
    memcpy(p->b + o, &v, 2);
}
static void put_u32(EaglProfile *p, int o, uint32_t v) {
    memcpy(p->b + o, &v, 4);
}
static void put_f32(EaglProfile *p, int o, float v) {
    memcpy(p->b + o, &v, 4);
}

float eagl_profile_f(const EaglProfile *p, int off) {
    float v;
    memcpy(&v, p->b + off, 4);
    return v;
}
void eagl_profile_set_f(EaglProfile *p, int off, float v) {
    put_f32(p, off, v);
}
uint32_t eagl_profile_u32(const EaglProfile *p, int off) {
    return get_u32(p, off);
}

uint32_t eagl_profile_crc(const uint8_t *p, uint32_t n) { /* (table: the standard one) */
    static uint32_t T[256];
    static int ready;
    if (!ready) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? (c >> 1) ^ 0xedb88320u : c >> 1;
            T[i] = c;
        }
        ready = 1;
    }
    if (!p) return 0;
    uint32_t c = 0xffffffffu, i = 1;
    uint8_t b = p[0];
    do {
        c = c >> 8 ^ T[(c ^ b) & 0xff];
        b = p[i];
        i++;
    } while (i < n); /* p[n - 1] is loaded, never added */
    return ~c;
}

/* ---- the constructors */
static void stats_ctor(EaglProfile *p, int o) {
    for (int i = 0; i < 16; i++) {
        int e = o + 0x24 + 0x10 * i;
        put_u32(p, e, 0);
        put_u32(p, e + 4, 0);
        put_u16(p, e + 8, 0);
        put_f32(p, e + 0xc, 0.0f);
    }
    eagl_stats_block_clear(p->b + o);
}
static void state_reset(EaglProfile *p, int o) { /* (the game-state block) */
    uint32_t d = get_u32(p, o);
    put_u32(p, o + 8, 0xfffffff4u);
    put_f32(p, o + 0x14, 1.0f);
    put_u32(p, o, d & 0xfa00ffffu);
    put_u32(p, o + 0xc, 0xffffffffu);
    put_u32(p, o + 0x10, 0xffffffffu);
    p->b[o + 4] = 0;
    for (int k = 0x220; k <= 0x24c; k += 4) put_u32(p, o + k, 0);
    for (int k = 0x18; k <= 0x44; k += 4) put_u32(p, o + k, 0);
    eagl_stats_block_clear(p->b + o + 0x48);
}
static void state_ctor(EaglProfile *p, int o) {
    p->b[o] = 0;
    p->b[o + 1] = 0;
    uint32_t d = get_u32(p, o);
    p->b[o + 4] = 0;
    put_u32(p, o + 8, 0xfffffff4u);
    put_f32(p, o + 0x14, 1.0f);
    put_u32(p, o + 0xc, 0xffffffffu);
    put_u32(p, o + 0x10, 0xffffffffu);
    put_u32(p, o, d & 0xfa00ffffu);
    for (int k = 0x18; k <= 0x44; k += 4) put_u32(p, o + k, 0);
    stats_ctor(p, o + 0x48);
    for (int k = 0x220; k <= 0x24c; k += 4) put_u32(p, o + k, 0);
    put_u32(p, o + 0x254, 0);
    put_u32(p, o + 0xcb0, get_u32(p, o + 0xcb0) & 0xf8000000u);
    put_u16(p, o + 0xcac, 0);
    for (uint32_t i = 0; i < 4; i++) {
        put_u32(p, o + 0x258 + 4 * (int)i, i);
        p->b[o + 0x268 + i] = 0;
    }
    p->b[o] = 0;
    p->b[o + 0x26c] = 0;
    p->b[o + 1] = 0;
    state_reset(p, o);
}
static void options_defaults(EaglProfile *p) { /* (the cheat globals.. aside) */
    put_u32(p, PRF_DEVICE, EAGL_PROFILE_NODEV);
    put_f32(p, PRF_SFXVOL, 0.8f);
    put_f32(p, PRF_MUSICVOL, 0.75f); /* GERA departure (the original 0.8): the music under the Vita's small speakers drowned out the front end's effects */
    put_f32(p, PRF_CINEVOL, 0.8f);
    p->b[PRF_SPEAKERS] = 0; /* XGetAudioFlags: the Vita is stereo (0) */
    put_f32(p, PRF_CURVE, 0.3f);
    put_f32(p, PRF_GAIN, 0.5f);
    p->b[PRF_INVERT] = 0;
    p->b[PRF_VIBRATE] = 1;
    put_f32(p, PRF_YSENS, 1.0f);
    put_f32(p, PRF_XSENS, 1.0f);
    p->b[PRF_AIMBITS] &= 0xfc;
    put_u32(p, PRF_OPT10, 0);
    /* bit 0: == 1 (the multi-language SKU) and language 3 or 6..7; set again (subtitles below) */
    put_u32(p, PRF_FLAGS, (get_u32(p, PRF_FLAGS) & 0xff000350u) | 0x240);
    p->b[PRF_MISSION] = 1;
    p->b[PRF_LEVEL] = 1;
    p->b[PRF_BUTTONS] = 0;
    p->b[PRF_STATE] = 0;
    p->b[PRF_STATE + 1] = 0;
    state_reset(p, PRF_STATE);
    eagl_stats_block_clear(p->b + PRF_STATS); /* (25 times on the same object) */
    put_u32(p, 0x1010, 0);
    put_u32(p, PRF_UNLOCKED, 0);
    put_u32(p, PRF_ENABLED, 0);
    put_u32(p, 0x1020, 0);
    p->b[0x1035] = 0;
    p->b[0x1024] = 0;
    p->b[0x101d] = 1;
    p->b[0x101c] = 2;
    p->b[0x1036] = 0xf;
}

/* the level table ({mission, level, name} x 0x39; the original walks the first 0x38): the single-player part */
static const uint8_t SP_LEVELS[] = {
    99, 3, 20, 21, 30, 31, 32, 33, 40, 41, 50, 51, 52, 55, 56, 80, 81, 90, 91, 10, 11, 4
}; /* (1_4: the table's entry 0x37, after the multiplayer arenas) */

void eagl_profile_defaults(EaglProfile *p, int subtitles, int (*level_exists)(void *ctx, const char *section),
                           void *ctx) {
    memset(p, 0, sizeof *p);
    state_ctor(p, PRF_STATE);
    stats_ctor(p, PRF_STATS);
    for (int i = 0; i < EAGL_PROFILE_NREC; i++) {
        put_u16(p, PRF_RECORDS + 4 * i, get_u16(p, PRF_RECORDS + 4 * i) & 0xe000);
        put_u16(p, PRF_RECORDS + 4 * i + 2, 0);
    }
    options_defaults(p);
    memset(p->b + PRF_ARRAYS, 0, 5 * 32);
    /* (after for the four profiles) */
    for (int c = 0; c < 2; c++) {
        static const uint16_t CFG[15] = { 0x13, 0x11, 0x10, 0x12, 0, 2, 0, 0x80, 8, 0x20, 0x10, 4, 1, 0x1000, 0x40 };
        /* [4] / [6] untouched */
        for (int k = 0; k < 15; k++)
            if (k != 4 && k != 6) put_u16(p, PRF_CUSTOM + 0x1e * c + 2 * k, CFG[k]);
    }
    /* strncpy(.., "DEFAULT", 8) */
    memset(p->b + PRF_NAME, 0, 8);
    memcpy(p->b + PRF_NAME, "DEFAULT", 7);
    put_u32(p, PRF_RECORDS, 0);
    int r = PRF_RECORDS;
    for (unsigned i = 0; i < sizeof SP_LEVELS; i++) {
        char sec[8];
        snprintf(sec, sizeof sec, "1_%d", SP_LEVELS[i]);
        if (level_exists && level_exists(ctx, sec)) {
            put_u16(p, r + 2, 0);
            put_u16(p, r, (uint16_t)(((SP_LEVELS[i] & 0x7f) << 3) | (get_u16(p, r) & 0xe001) | 1));
            r += 4;
        }
    }
    /* player 0's subtitles */
    put_u32(p, PRF_FLAGS, (get_u32(p, PRF_FLAGS) & ~1u) | (subtitles ? 1u : 0u));
}

/* ---- the file */
int eagl_profile_write(const EaglProfile *p, const char *path) {
    uint8_t buf[EAGL_PROFILE_SIZE + 8];
    memcpy(buf, p->b, EAGL_PROFILE_SIZE);
    uint32_t c = eagl_profile_crc(buf, EAGL_PROFILE_SIZE), v = EAGL_PROFILE_VERSION;
    memcpy(buf + EAGL_PROFILE_SIZE, &c, 4);
    memcpy(buf + EAGL_PROFILE_SIZE + 4, &v, 4);
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    size_t n = fwrite(buf, 1, sizeof buf, f);
    int e = fclose(f);
    return n == sizeof buf && e == 0 ? 0 : -1;
}
int eagl_profile_read(EaglProfile *p, const char *path) {
    uint8_t buf[EAGL_PROFILE_SIZE + 8];
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    if (n != sizeof buf) return -2;
    uint32_t c, v;
    memcpy(&c, buf + EAGL_PROFILE_SIZE, 4);
    memcpy(&v, buf + EAGL_PROFILE_SIZE + 4, 4);
    if (c != eagl_profile_crc(buf, EAGL_PROFILE_SIZE) || v != EAGL_PROFILE_VERSION) return -3;
    memcpy(p->b, buf, EAGL_PROFILE_SIZE);
    return 0;
}

/* ---- fields */
int eagl_profile_difficulty(const EaglProfile *p) {
    return (int)(get_u32(p, PRF_FLAGS) >> 9 & 7);
}
int eagl_profile_highest(const EaglProfile *p) {
    return (int)(get_u32(p, PRF_FLAGS) >> 12 & 0x3f);
}
int eagl_profile_current(const EaglProfile *p) {
    return (int)(get_u32(p, PRF_FLAGS) >> 18 & 0x3f);
}
int eagl_profile_subtitles(const EaglProfile *p) {
    return (int)(get_u32(p, PRF_FLAGS) & 1);
}

int eagl_profile_record(const EaglProfile *p, int mission, int level) {
    for (int i = 0; i < EAGL_PROFILE_NREC; i++) {
        uint16_t f = get_u16(p, PRF_RECORDS + 4 * i);
        if ((f & 7) == (unsigned)mission && (f >> 3 & 0x7f) == (unsigned)level) return i;
    }
    return -1;
}

void eagl_profile_set_control_type(EaglProfile *p, int classic, int keep) {
    p->b[PRF_BUTTONS] = classic ? 2 : 0;
    uint8_t b = p->b[PRF_AIMBITS], m = (uint8_t)(3 & ~keep);
    p->b[PRF_AIMBITS] = classic ? (uint8_t)(b | m) : (uint8_t)(b & ~m);
}
void eagl_profile_set_invert(EaglProfile *p, int inverted) {
    p->b[PRF_INVERT] = (uint8_t)inverted;
}

/* the level index, at most the record of 1_11 */
static void set_level_bits(EaglProfile *p, int idx, int shift) {
    int cap = eagl_profile_record(p, 1, 0xb), v = (signed char)idx;
    if (cap < v) v = cap;
    uint32_t f = get_u32(p, PRF_FLAGS), m = 0x3fu << shift;
    put_u32(p, PRF_FLAGS, f ^ ((((uint32_t)v << shift) ^ f) & m));
}
static void rec_completed(EaglProfile *p, int idx) {
    p->b[PRF_RECORDS + 1 + 4 * idx] |= 0x10;
}
static void rec_score(EaglProfile *p, int idx, int score) {
    int o = PRF_RECORDS + 2 + 4 * idx;
    if ((int)get_u16(p, o) < score) put_u16(p, o, (uint16_t)score);
}
static void rec_difficulty(EaglProfile *p, int idx, int d) {
    int o = PRF_RECORDS + 4 * idx;
    uint16_t f = get_u16(p, o);
    if ((int)(f >> 10 & 3) < d) put_u16(p, o, (uint16_t)(((((uint16_t)(d << 10)) ^ f) & 0xc00) ^ f));
}
static void copy_stats(EaglProfile *p, const uint8_t *stats) {
    if (stats)
        memcpy(p->b + PRF_LVSTATS, stats, 0x1d8);
    else
        eagl_stats_block_clear(p->b + PRF_LVSTATS);
}

int eagl_profile_level_end(EaglProfile *p, int mission, int level, int show_stats, int score, const uint8_t *stats,
                           int autosave, int *progressed) {
    int idx = eagl_profile_record(p, mission, level), ef0 = 0;
    if (show_stats) { /* (the stats screen) */
        if (eagl_profile_highest(p) < idx) {
            set_level_bits(p, idx, 12);
            ef0 = 1;
        }
        set_level_bits(p, idx, 18);
        rec_completed(p, idx);
        rec_score(p, idx, score);
        rec_difficulty(p, idx, eagl_profile_difficulty(p));
        if (ef0) copy_stats(p, stats);
    }
    rec_completed(p, idx);
    rec_score(p, idx, score);
    rec_difficulty(p, idx, eagl_profile_difficulty(p));
    int hi = eagl_profile_highest(p), up = hi < idx;
    if (up) {
        copy_stats(p, stats);
        set_level_bits(p, idx, 12);
        ef0 = 1;
    }
    if (progressed) *progressed = ef0;
    return (show_stats || up) && autosave && get_u32(p, PRF_DEVICE) != EAGL_PROFILE_NODEV;
}

/* ---- the difficulty */
void eagl_profile_set_difficulty(EaglProfile *p, int d) { /* (its profile part) */
    d &= 0xff;
    uint32_t f = get_u32(p, PRF_FLAGS);
    if ((f >> 9 & 7) != 3 && d == 3) {         /* (char)!= 3 && (char)d == 3 */
        int r = eagl_profile_record(p, 1, 99);
        f ^= (((uint32_t)r << 18) ^ f) & 0xfc0000;
    }
    f ^= (((uint32_t)d << 9) ^ f) & 0xe00;
    put_u32(p, PRF_FLAGS, f);
}
int eagl_profile_one_life(const EaglProfile *p, int cheat, int rule) {
    if (cheat) return 1;
    int on = 1;
    for (int i = 0; i < EAGL_PROFILE_NREC; i++) { /* (5 x 5 records) */
        uint16_t f = get_u16(p, PRF_RECORDS + 4 * i);
        int lv = f >> 3 & 0x7f;
        if ((f & 7) != 1 || lv == 4 || lv == 99) continue;
        if (rule == EAGL_OLM_GERA ? !(f & 0x1000) : (f & 0xc00) < 0x800) on = 0;
    }
    return on;
}
void eagl_profile_one_life_death(EaglProfile *p) {
    put_u32(p, PRF_FLAGS, get_u32(p, PRF_FLAGS) & 0xff03ffffu);
}

/* ---- the sticks */
int eagl_profile_axis(const EaglProfile *p, int raw, int dz, int curve) {
    int x = raw;
    if (x > 0) {
        x = (x - dz) * 0x7f / (0x7f - dz);
        if (x < 0) x = 0;
    } /* 1: the dead zone rescaled */
    else {
        x = (dz + x) * 0x7f / (0x7f - dz);
        if (x > 0) x = 0;
    }
    if (x < -0x7f)
        x = -0x7f;
    else if (x > 0x7f)
        x = 0x7f;
    if (curve) { /* flag 8, signed, = 0 */
        int neg = x < 0, m = neg ? -x : x;
        float a = eagl_profile_f(p, PRF_CURVE), c = eagl_profile_f(p, PRF_GAIN), s;
        if (c < 0.5f)
            s = (c * 2.0f + 1.0f) * 0.5f; /* (SSE, single) */
        else
            s = (c - 0.5f) * 2.0f * 1.5f + 1.0f;
        if (a < 0.01f) a = 0.01f;
        /* x87 (53-bit): pow(|x| x 1 / 127, 3 - 2a) x (a a 0.5 + 0.8725) x s x 127, then truncated */
        double v = (double)m * (double)0.007874015718698502f;
        double r = pow(v, 3.0 - ((double)a + (double)a));
        r = r * ((double)a * (double)a * 0.5 + (double)0.8725f) * (double)s * 127.0;
        x = (int)r;
        if (neg) x = -x;
    }
    return x;
}

void eagl_profile_look_shape(float *pitch, float *turn) {
    float a = fabsf(*pitch), b = fabsf(*turn);
    if (!(0.0f < a) || !(0.0f < b)) return; /* (0.0) */
    float mx = b > a ? b : a, mn = a > b ? b : a;
    /* x87 (53-bit): atan(max / min) x 2, stored as a float */
    float k = (float)(atan2((double)mx / (double)mn, 1.0) * 2.0);
    float na = k * a, nb = (float)((double)k * (double)b); /* SSE k |pitch|; x87 k |turn| (the same, rounded) */
    if (na > 1.0f)
        na = 1.0f;
    else if (na < 0.0f)
        na = 0.0f;
    if (nb > 1.0f)
        nb = 1.0f;
    else if (nb < 0.0f)
        nb = 0.0f;
    *pitch = *pitch > 0.0f ? na : 0.0f - na;
    *turn = *turn > 0.0f ? nb : 0.0f - nb;
}

int eagl_profile_layout(int cfg) {
    return cfg == 1 ? 0 : cfg == 4 ? 3 : cfg;
}

EaglStickTune eagl_stick_tune = { 0.14f, 0.12f, 0.95f, 2.2f, 116.0f / 127.0f }; /* (GERA's tuning) */
void eagl_stick_radial(int x, int y, float dz, float outer, float out[2]) {
    float fx = (float)x / 127.0f, fy = (float)y / 127.0f;
    fx = fx > 1.0f ? 1.0f : fx < -1.0f ? -1.0f : fx;
    fy = fy > 1.0f ? 1.0f : fy < -1.0f ? -1.0f : fy;
    float m = sqrtf(fx * fx + fy * fy);
    out[0] = out[1] = 0.0f;
    if (m <= dz || outer <= dz) return;
    float d = (m - dz) / (outer - dz);
    if (d > 1.0f) d = 1.0f;
    out[0] = fx / m * d;
    out[1] = fy / m * d;
}
float eagl_stick_look_curve(float d) {
    if (d <= 0.0f) return 0.0f;
    if (d > 1.0f) d = 1.0f;
    return eagl_stick_tune.full * powf(d, eagl_stick_tune.expo);
}
void eagl_sticks_actions(const EaglProfile *p, const int stick[4], float out[4]) {
    int code[4];
    eagl_profile_sticks(p, code);
    const EaglStickTune *t = &eagl_stick_tune;
    int look_on[2] = { 0, 0 }, look_n[2] = { 0, 0 }; /* per stick (0 right: codes 0x10 / 0x11, 1 left) */
    for (int k = 0; k < 4; k++) {
        if (code[k] < 0x10 || code[k] > 0x13) continue;
        int s = code[k] >= 0x12;
        if (k == 1 || k == 2) {
            look_on[s] = 1;
            look_n[s]++;
        }
    }
    int move_n[2] = { 0, 0 };
    for (int k = 0; k < 4; k++)
        if (code[k] >= 0x10 && code[k] <= 0x13 && (k == 0 || k == 3)) move_n[code[k] >= 0x12]++;
    float st[2][2];
    for (int s = 0; s < 2; s++) {
        float dz = look_on[s] ? t->look_dz : t->move_dz;
        if (look_n[s] && move_n[s]) {
            /* a stick that both moves and looks (Classic: forward and turn on the left stick) keeps its axes apart, as
             * tank controls want (full forward while turning hard): each axis with the dead zone on its own */
            for (int a = 0; a < 2; a++) {
                float o[2];
                eagl_stick_radial(a ? 0 : stick[2 * s], a ? stick[2 * s + 1] : 0, dz, t->outer, o);
                st[s][a] = o[a];
            }
        } else
            eagl_stick_radial(stick[2 * s], stick[2 * s + 1], dz, t->outer, st[s]);
    }
    for (int k = 0; k < 4; k++) {
        out[k] = 0.0f;
        if (code[k] < 0x10 || code[k] > 0x13) continue;
        int s = code[k] >= 0x12, a = (code[k] - 0x10) & 1;
        float v = st[s][a];
        if (k == 1 || k == 2) {
            if (look_n[s] == 2) { /* the whole stick looks: the curve on its deflection */
                float m = sqrtf(st[s][0] * st[s][0] + st[s][1] * st[s][1]);
                v = m > 0.0f ? v * (eagl_stick_look_curve(m) / m) : 0.0f;
            } else
                v = v < 0.0f ? -eagl_stick_look_curve(-v) : eagl_stick_look_curve(v);
        }
        out[k] = v;
    }
    float m = sqrtf(out[0] * out[0] + out[3] * out[3]); /* the move: no faster diagonals, whichever sticks */
    if (m > 1.0f) {
        out[0] /= m;
        out[3] /= m;
    }
}

void eagl_profile_sticks(const EaglProfile *p, int code[4]) { /* / the custom ones */
    static const uint8_t C[8][4] = { /* {[0] 0xc forward, [1] 0xf look, [2] 0xe turn, [3] 0xd strafe} */
                                     { 0x13, 0x11, 0x10, 0x12 }, { 0x13, 0x11, 0x10, 0x12 }, { 0x13, 0x11, 0x12, 0x10 },
                                     { 0x11, 0x13, 0x12, 0x10 }, { 0x11, 0x13, 0x12, 0x10 }, { 0x11, 0x13, 0x10, 0x12 },
                                     { 0x13, 0x11, 0x10, 0x12 }, { 0x11, 0x13, 0x12, 0x10 }
    };
    int cfg = p->b[PRF_BUTTONS];
    if (cfg < 8)
        for (int k = 0; k < 4; k++) code[k] = C[cfg][k];
    else { /* (cfg x 0x1e - 0xb0 from the profile: 8 -> +0x40, 9 -> +0x5e) */
        int o = cfg * 0x1e - 0xb0;
        for (int k = 0; k < 4; k++) code[k] = o >= 0 && o + 8 <= EAGL_PROFILE_SIZE ? get_u16(p, o + 2 * k) : 0;
    }
}

float eagl_profile_auto_level(EaglAutoLevel *a, int on, int zoomed, const float move[2], const float look[2],
                              float pitch, float delay, float rate, float step) {
    if (!on || zoomed) return 0.0f;
    const float th = 1.0000000116860974e-07f;
    if ((fabsf(move[0]) <= th && fabsf(move[1]) <= th) || th < fabsf(look[0]) || th < fabsf(look[1])) a->timer = delay;
    float t = a->timer - step, np = pitch;
    a->timer = t;
    if (t <= 0.0f) {
        a->timer = 0.0f;
        /* (GERA, 60 fps: the rate is per update, step60.h) */
        if (step_is_short(step)) rate = rate * step_fraction(step);
        int pos;
        if (pitch <= 0.0f) {
            np = rate + pitch;
            pos = np < 0.0f;
        } else {
            np = pitch - rate;
            pos = 0.0f < np;
        }
        if (!pos && np != 0.0f) np = 0.0f;
    }
    return np - pitch;
}
