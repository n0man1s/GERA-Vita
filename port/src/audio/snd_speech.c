/* GERA audio runtime: the NPC speech manager. Reimplementation after
 * the executable:
 *   the voice line (request, built: VoiceType +0x3c, type +0x38, alias +0x44,
 *   distance +0x24, the 50 m limit +0x40), the repeat-avoiding choice, the scripted line, the entries' add / lookup /
 * end
 *   callback / removals, the step (every gameplay step after SndLib's frame) and
 *   the level reset.
 * The manager: +0x10 the entries (a pool of 75) {+0x1c speaker, +0x20 handle, +0x24 time after the
 * end, +0x28 class, +0x2c ended}; +0x44 / +0x48 / +0x4c three cooldowns; +0x50 held; +0x64 the recently
 * played samples (a pool of 32) {+8 sample index, +0xc bank key, +0x10 time}. Times in v-blanks. */
#include "audio/snd.h"
#include "core/eagl_reset.h"
#include "audio/snd_internal.h"
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include "core/eagl_bpd.h"

/* the line names (45; the empty ones are "") */
static const char *const LINE[45] = { "IDLE",   "HIT",    "DEATH",  "FALL",   "SQUISH", "GRAPLE", "PUNCH",  "BLOCK",
                                      "STUN",   "NECK",   "CLHELP", "GRNADE", "GRNRSP", "SURNDR", "BERSRK", "BLIND",
                                      "ATTACK", "MTSHLD", "MELEE",  "TKCOVR", "",       "",       "2WEAP",  "USEROC",
                                      "USEASS", "USEOME", "USESNP", "USESUB", "USEHVY", "RELOAD", "TRANQ",  "USEEYE",
                                      "SHIELD", "EXPLO",  "TKSHLD", "FRIEND", "",       "",       "FLANK",  "MOVEIN",
                                      "RETRET", "REINF",  "GPFIRE", "",       "" };

#define NENT 75
#define NREC 32
#define VB   59.94f
typedef struct {
    const void *spk;
    uint32_t h;
    float t;
    int cls;
    uint8_t ended;
} Ent;
typedef struct {
    int idx;
    uint32_t mask;
    float t;
} Rec;
static struct {
    /* +0x10, in insertion order */
    Ent e[NENT];
    int ne;
    /* +0x64 */
    Rec r[NREC];
    int nr;
    float cd_amb, cd_squad, cd_item; /* +0x44 (class 1), +0x48 (class 6), +0x4c (class 5) */
} M;
static SndLogFn2 g_log;
void snd_speech_set_log(SndLogFn2 fn) {
    g_log = fn;
}
#define SLOG(...)                                                                                                      \
    do {                                                                                                               \
        if (g_log) g_log(__VA_ARGS__);                                                                                 \
    } while (0)

/* min + (r & 0x7fffffff) x 2^-31 x (max - min), on the x87 */
static double rnd_float(float lo, float hi) {
    uint32_t r = snd_i_rand() & 0x7fffffffu;
    return (double)r * (double)4.656612873077393e-10f * ((double)hi - (double)lo) + (double)lo;
}

static void ent_del(int i) {
    memmove(M.e + i, M.e + i + 1, (size_t)(--M.ne - i) * sizeof(Ent));
}
static void rec_del(int i) {
    memmove(M.r + i, M.r + i + 1, (size_t)(--M.nr - i) * sizeof(Rec));
}
/* the class of the speaker's entry (the last one that matches), 0 none */
static int ent_class(const void *spk) {
    int c = 0;
    if (spk)
        for (int i = 0; i < M.ne; i++)
            if (M.e[i].spk == spk) c = M.e[i].cls;
    return c;
}
/* a recently played sample (its key through) */
static int recent(int idx, uint32_t mask) {
    for (int i = 0; i < M.nr; i++)
        if (M.r[i].idx == idx && M.r[i].mask == mask) return 1;
    return 0;
}
/* the speaker's old entry stopped and dropped (a scripted one first sends its completion,
 * none for the requests GERA makes), then the recent sample and the new entry appended */
static void ent_add(const void *spk, uint32_t h, float t, int cls, const Rec *rc) {
    for (int i = 0; i < M.ne; i++)
        if (M.e[i].spk == spk) {
            snd_stop(M.e[i].h);
            ent_del(i);
            break;
        }
    if (rc) {
        if (M.nr == NREC) rec_del(0); /* (the original's pool would run dry) */
        M.r[M.nr++] = *rc;
    }
    if (M.ne < NENT) M.e[M.ne++] = (Ent){ spk, h, t, cls, 0 };
}

void snd_speech_reset(void) /* (the entries) */
{
    memset(&M, 0, sizeof M);
}

/* unless held (+0x50): the cooldowns and the recent samples run down; an entry goes once its
 * line has ended (on the instance's end: +0x2c) and its time after the end has run out, or its speaker is
 * gone. The instances' end callbacks run in SndLib's frame, before this: GERA polls the handles here. */
void snd_speech_step(float vb) {
    if (snd_i_paused()) return;
    for (int i = 0; i < M.ne; i++) { /* the end callbacks */
        Ent *e = &M.e[i];
        if (e->ended || snd_playing(e->h)) continue;
        if (e->cls == 3) {
            ent_del(i--);
            continue;
        } /* dropped at its end */
        e->ended = 1;
    }
    M.cd_amb -= vb;
    if (M.cd_amb < 0.0f) M.cd_amb = 0;
    M.cd_squad -= vb;
    if (M.cd_squad < 0.0f) M.cd_squad = 0;
    M.cd_item -= vb;
    if (M.cd_item < 0.0f) M.cd_item = 0;
    for (int i = 0; i < M.nr; i++) {
        M.r[i].t -= vb;
        if (!(0.0f < M.r[i].t)) rec_del(i--);
    }
    for (int i = 0; i < M.ne; i++) {
        Ent *e = &M.e[i];
        if (!e->ended) continue;
        e->t -= vb;
        if (0.0f < e->t && e->spk) continue;
        ent_del(i--);
    }
}

uint32_t snd_speech_say(const void *spk, const char *voice, int type, uint32_t alias, const float pos[3], float dist) {
    char vt[4] = { 0, 0, 0, 0 }; /* strncpy(+0x3c, VoiceType, 3), +0x3f = 0 */
    if (voice) strncpy(vt, voice, 3);
    /* the audio zone (SndLib +0x80bc) is 0 in this game (only write it, with 0): no "_Zone<n>" */
    if (type < 0 || type >= 45 || !vt[0]) return 0;
    int cls;
    if (0x14 < type && type < 0x24) {
        cls = 5;
        if (M.cd_item != 0.0f) return 0;
    } /* 0x15..0x23: the items */
    else if (0x25 < type && type < 0x2b) {
        cls = 6;
        if (M.cd_squad != 0.0f) return 0;
    } /* 0x26..0x2a: the squad's */
    else
        switch (type) { /* the table */
            case 1:
            case 5:
            case 8:
            case 0x11: cls = 2; break;
            case 2:
            case 3:
            case 4:
            case 9: cls = 4; break;
            default:
                cls = 1;
                if (50.0f < dist) return 0;                   /* +0x40 (50.0) <= +0x24, not equal */
                if (0.0f < M.cd_amb && 0.0f < dist) return 0; /* (never written: 0) < the distance */
                break;
        }
    int cur = ent_class(spk);
    if (cls == 1 && cur != 0) return 0; /* the speaker has a line */
    if (cls == 2 && cur == 3) return 0; /* the speaker has a scripted line */
    char name[64];
    snprintf(name, sizeof name, "%s_%s", vt, LINE[type]);
    uint32_t a = alias ? alias : eagl_crc32(name);        /* +0x44, else the name's CRC */
    /* up to five choices until the first record's sample is not a recent one (all five recent: refused) */
    SndPick p[32];
    int n = 0, k;
    for (k = 0; k < 5; k++) {
        n = snd_i_choose(a, p, 32);
        if (!n) break;
        int idx;
        uint32_t m;
        snd_i_pick_key(&p[0], &idx, &m);
        if (!recent(idx, m)) break;
    }
    if (!n) return 0;
    if (k == 5) {
        SLOG("speech: %s refused (five recent choices)", name);
        return 0;
    }
    uint32_t h = snd_i_start(p, n, pos, spk, 0);
    if (!h) return 0;
    float post = 0, hold = 0;
    if (cls == 1) { /* 12 .. 15 s; 5 s after it; 30 s held */
        M.cd_amb = (float)(rnd_float(12.0f, 15.0f) * (double)VB);
        post = 5.0f * VB;
        hold = 30.0f * VB;
    } else if (cls == 5)
        M.cd_item = (float)(rnd_float(15.0f, 20.0f) * (double)VB);
    else if (cls == 6)
        M.cd_squad = (float)(rnd_float(15.0f, 20.0f) * (double)VB);
    else
        hold = 299.7f;
    Rec rc;
    snd_i_pick_key(&p[0], &rc.idx, &rc.mask);
    rc.t = hold;
    ent_add(spk, h, post, cls, &rc);
    SLOG("speech: %s (type %#x, class %d, distance %.2f): handle %u", name, (unsigned)type, cls, dist, (unsigned)h);
    return h;
}

uint32_t snd_speech_scripted(const void *spk, uint32_t alias, const float pos[3]) {
    SndPick p[32];
    int n = snd_i_choose(alias, p, 32); /* the alias attached to the speaker, callback */
    uint32_t h = snd_i_start(p, n, pos, spk, alias); /* (on its start: the subtitle) */
    if (!h || !spk) return h;
    int ch = snd_i_pick_chan(&p[0]); /* of its first instance */
    if (1 <= ch && ch <= 5) {
        snd_i_lip_on(h); /* the speaker's lip sync */
        ent_add(spk, h, 0, 3, NULL);
    }
    SLOG("speech: scripted line #%08x (stream channel %d): handle %u", (unsigned)alias, ch, (unsigned)h);
    return h;
}

void snd_speech_speaker_gone(const void *spk, int stop) {
    if (!spk) return;
    for (int i = 0; i < M.ne; i++) {
        if (M.e[i].spk != spk) continue;
        if (stop) {
            snd_stop(M.e[i].h);
            ent_del(i--);
        }
        else
            M.e[i].spk = NULL; /* the handle's weak reference */
    }
}
int snd_speech_class(const void *spk) {
    return ent_class(spk);
} /* (CallOutPlayerLocation) */
uint32_t snd_speech_handle(const void *spk) {
    uint32_t h = 0;
    if (spk)
        for (int i = 0; i < M.ne; i++)
            if (M.e[i].spk == spk) h = M.e[i].h;
    return h;
}

/* the level's teardown: the speech manager (snd_speech_reset) and its log; every static of the level's as at the
 * process start (eagl_reset.h) */
#define SND_SPEECH_LEVEL_FREE_INIT(X) X(M) X(g_log)
#define SND_SPEECH_LEVEL_FREE_ZERO(X)
LEVEL_STATE(SND_SPEECH_LEVEL_FREE_INIT, SND_SPEECH_LEVEL_FREE_ZERO)
void snd_speech_level_free(void) {
    snd_speech_reset();
    level_state_reset();
}
