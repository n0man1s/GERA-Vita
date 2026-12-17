/* The in-game HUD: see eagl_hud.h. Original GERA code.
 *
 * Object fields keep the original offsets in comments (obj +0x..); the info
 * offsets (info +0x..) are the record payloads' of gehudobj.hud (each class's "create info", copied in place). */
#include "ui/eagl_hud.h"
#include "core/eagl_reset.h"
#include "render/eagl_shpx.h"
#include "ui/eagl_xfn.h"
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "core/bytes.h"

#define PI_F 3.14159265f

static EaglHudLog g_log;
static void logf_(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#include <stdarg.h>
static void logf_(const char *fmt, ...) {
    if (!g_log) return;
    char b[512];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof(b), fmt, a);
    va_end(a);
    g_log(b);
}

/* ------------------------------------------------------------------------------------------------ upper-case CRC
 * */
static uint32_t g_crct[256];
static void crc_init(void) {
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
        g_crct[i] = c;
    }
}
static uint32_t crc_up(const char *s) { /* each byte & 0xdf (digits too) */
    if (!s || !(*s & 0xdf)) return 0;
    uint32_t c = 0xffffffffu;
    for (; *s & 0xdf; s++) c = (c >> 8) ^ g_crct[(c ^ (uint8_t)(*s & 0xdf)) & 0xff];
    return ~c;
}

/* ------------------------------------------------------------------------------------------------ images */
static EaglHudImage g_img[16];
static int g_nimg;
int eagl_hud_image_count(void) {
    return g_nimg;
}
const EaglHudImage *eagl_hud_image(int i) {
    return i >= 0 && i < g_nimg ? &g_img[i] : NULL;
}

/* BITMAP (a CSprite of "<path>.xsh", the map keyed by +0) and BITMAPELEMENT
 * (a element {texture, info}, the map keyed by +0x84) */
typedef struct {
    uint32_t crc;
    int img, w, h;
} HPage;
typedef struct {
    uint32_t id;
    const HPage *pg;
    float u0, v0, u1, v1;
} HElem; /* +0x8c / +0x88 / +0x94 / +0x90 */
static HPage g_pg[8];
static int g_npg;
static HElem *g_el;
static int g_nel;
static const HElem *elem_find(uint32_t id) {
    for (int i = 0; i < g_nel; i++)
        if (g_el[i].id == id) return &g_el[i];
    return NULL;
}

/* ------------------------------------------------------------------------------------------------ fonts (FntX) */
/* .xfn files: eagl_xfn.h */
typedef struct {
    char name[64];
    EaglXfn x;
    uint32_t size;
    int img;
} HFont;
static HFont g_font[8];
static int g_nfont;
static const uint8_t *glyph_at(const HFont *f, uint32_t c) { /* the direct index, then binary search */
    const EaglXfn *x = &f->x;
    const uint8_t *tab = x->d + rd32(x->d + 0x14);
    if (c >= 0x20 && c - 0x20 < (uint32_t)x->n &&
        (uint32_t)(tab[(c - 0x20) * x->gs] | tab[(c - 0x20) * x->gs + 1] << 8) == c)
        return tab + (c - 0x20) * x->gs;
    return eagl_xfn_find(x, c);
}
static const uint8_t *glyph(const HFont *f, uint32_t c, uint32_t *used) { /* fallbacks: case, then 0x7f */
    const uint8_t *g = glyph_at(f, c);
    if (g) {
        *used = c;
        return g;
    }
    uint32_t alt = 0;
    if (c >= 0x41 && c <= 0x5a) alt = c + 0x20;
    /* (the original's 0x61..0x7a path keeps c; it then falls to 0x7f) */
    else if (c > 0x60 && c < 0x7b)
        alt = c - 0x20;
    else if ((c > 0xbf && c < 0xd7) || (c > 0xd7 && c < 0xdf))
        alt = c + 0x20;
    if (alt && (g = glyph_at(f, alt))) {
        *used = alt;
        return g;
    }
    *used = 0x7f;
    return glyph_at(f, 0x7f);
}
/* the strings are kept as UTF-8 (the original's are 8-bit for FONT / SIMPLEMESSAGE and UTF-16 for the rich text) */
static uint32_t u8next(const char **ps) {
    const uint8_t *s = (const uint8_t *)*ps;
    uint32_t c = *s++;
    if (c >= 0xe0 && s[0] && s[1]) {
        c = (c & 0xf) << 12 | (s[0] & 0x3f) << 6 | (s[1] & 0x3f);
        s += 2;
    } else if (c >= 0xc0 && s[0]) {
        c = (c & 0x1f) << 6 | (s[0] & 0x3f);
        s += 1;
    }
    *ps = (const char *)s;
    return c;
}
static int u8put(char *d, int cap, int k, uint32_t c) {
    if (c < 0x80) {
        if (k + 1 < cap) d[k++] = (char)c;
    } else if (c < 0x800) {
        if (k + 2 < cap) {
            d[k++] = (char)(0xc0 | c >> 6);
            d[k++] = (char)(0x80 | (c & 0x3f));
        }
    } else if (k + 3 < cap) {
        d[k++] = (char)(0xe0 | c >> 12);
        d[k++] = (char)(0x80 | ((c >> 6) & 0x3f));
        d[k++] = (char)(0x80 | (c & 0x3f));
    }
    d[k] = 0;
    return k;
}
/* at scale 1: the extent from the pen (FONT's size: max x / max y) */
static void font_measure(const HFont *f, const char *s, float *w, float *h) {
    float pen = 0, y = 0, mx = 1e30f, my = 1e30f, Mx = -1e30f, My = -1e30f;
    uint32_t prev = 0;
    while (*s) {
        uint32_t c = u8next(&s), used;
        const uint8_t *g = glyph(f, c, &used);
        if (c == 10) {
            y += (float)eagl_xfn_line_height(&f->x);
            pen = 0;
            prev = 0;
            continue;
        }
        if (!g) continue;
        pen += (float)eagl_xfn_kern(&f->x, g, prev);
        float x0 = pen + (int8_t)g[9], y0 = y + (int8_t)g[10];
        if (x0 < mx) mx = x0;
        if (y0 < my) my = y0;
        if (x0 + g[2] > Mx) Mx = x0 + g[2];
        if (y0 + g[3] > My) My = y0 + g[3];
        pen += eagl_xfn_advance(&f->x, g);
        prev = used;
    }
    /* (the extent plus the minimum: the maximum) */
    *w = mx < Mx ? Mx : 0;
    *h = my < My ? My : 0;
}
static HFont *font_get(const Viv *lv, const char *path) { /* FONT's: "<path>.xfn" */
    const char *base = strrchr(path, '\\');
    base = base ? base + 1 : path;
    char nm[64];
    snprintf(nm, sizeof(nm), "%s.xfn", base);
    for (int i = 0; i < g_nfont; i++)
        if (!strcasecmp(g_font[i].name, nm)) return &g_font[i];
    /* (no archive: eagl_hud_restart's re-walk, every font cached) */
    if (g_nfont == 8 || g_nimg == 16 || !lv) return NULL;
    const VivEntry *e = viv_find(lv, nm);
    if (!e) {
        logf_("hud: font %s not in the level", nm);
        return NULL;
    }
    HFont *f = &g_font[g_nfont];
    memset(f, 0, sizeof(*f));
    uint8_t *d = viv_read(lv, e);
    f->size = e->size;
    if (!d || memcmp(d, "FntX", 4)) {
        free(d);
        return NULL;
    }
    snprintf(f->name, sizeof(f->name), "%s", nm);
    eagl_xfn_init(&f->x, d);
    const uint8_t *im = f->x.d + rd32(f->x.d + 0x1c);
    int w = im[4] | im[5] << 8, h = im[6] | im[7] << 8;
    EaglHudImage *I = &g_img[g_nimg];
    I->w = w;
    I->h = h;
    I->rgba = malloc((size_t)w * h * 4);
    if (!I->rgba) return NULL;
    for (int p = 0; p < w * h; p++) {
        I->rgba[p * 4] = I->rgba[p * 4 + 1] = I->rgba[p * 4 + 2] = 255;
        I->rgba[p * 4 + 3] = im[16 + p];
    }
    f->img = g_nimg++;
    g_nfont++;
    logf_("hud: font %s: %u glyphs, atlas %dx%d", nm, f->x.n, w, h);
    return f;
}

/* ------------------------------------------------------------------------------------------------ variables */
enum { V_F, V_I, V_S };
typedef struct {
    uint32_t crc;
    int type;
    const void *p;
} HVar;
static HVar g_var[96];
static int g_nvar;
static void bind(const char *name, int type, const void *p) {
    uint32_t c = eagl_crc32_or0(name);
    for (int i = 0; i < g_nvar; i++)
        if (g_var[i].crc == c && g_var[i].type == type) {
            g_var[i].p = p;
            return;
        }
    if (g_nvar < 96) g_var[g_nvar++] = (HVar){ c, type, p };
}
static void bind_crc(uint32_t c, int type, const void *p) { /* (a name's CRC) */
    for (int i = 0; i < g_nvar; i++)
        if (g_var[i].crc == c && g_var[i].type == type) {
            g_var[i].p = p;
            return;
        }
    if (g_nvar < 96) g_var[g_nvar++] = (HVar){ c, type, p };
}
void eagl_hud_bind_float(const char *name, const float *p) {
    bind(name, V_F, p);
}
void eagl_hud_bind_int(const char *name, const int *p) {
    bind(name, V_I, p);
}
void eagl_hud_bind_str(const char *name, const char *p) {
    bind(name, V_S, p);
}
static const void *var_p(uint32_t c, int type) {
    for (int i = 0; i < g_nvar; i++)
        if (g_var[i].crc == c && g_var[i].type == type) return g_var[i].p;
    return NULL;
}
static float var_f(uint32_t c) {
    const float *p = var_p(c, V_F);
    return p ? *p : 0.0f;
}
static int var_i(uint32_t c) {
    const int *p = var_p(c, V_I);
    return p ? *p : 0;
}
static const char *var_s(uint32_t c) {
    const char *p = var_p(c, V_S);
    return p ? p : "";
}
static float var_value(uint32_t c) { /* MODIFYCOLORANIMKEY: the float map, else the int */
    float v = var_f(c);
    return v == 0.0f ? (float)var_i(c) : v;
}

/* the HUD's own variables (HeadsUpDisplay fields bound) */
static int g_last_key_state; /* +0x8e8 "lastKeyState": the last MODIFYCOLORANIMKEY's state */
static int g_ally_under_aim, g_enemy_under_aim, g_rendering_tut_box; /* +0x950 / +0x954 / +0x14 */
static EaglHudPlayer g_pl;

/* ------------------------------------------------------------------------------------------------ objects */
enum {
    C_HUDOBJECT,
    C_ANIMSPRITE,
    C_DYNCROSSHAIR,
    C_FONT,
    C_SIMPLEMESSAGE,
    C_METERBAR,
    C_EQMETERBAR,
    C_ALPHAMETER,
    C_PRIMWM,
    C_SECWM,
    C_ROTATINGSPRITE,
    C_DAMAGEDIRECTION,
    C_DDMANAGER,
    C_EYESELECTOR,
    C_EYEFRAME,
    C_CSABOX,
    C_INGAMEMESSAGE,
    C_RICHTEXTBOX,
    C_HANDGRENADE,
    C_OBJ3D2D,
    C_NCLS
};
static const char *const CLS[C_NCLS] = { "HUDOBJECT",
                                         "ANIMSPRITE",
                                         "DYNCROSSHAIR",
                                         "FONT",
                                         "SIMPLEMESSAGE",
                                         "METERBAR",
                                         "EQMETERBAR",
                                         "ALPHAMETER",
                                         "PRIMARYWEAPONMETER",
                                         "SECONDARYWEAPONMETER",
                                         "ROTATINGSPRITE",
                                         "DAMAGEDIRECTION",
                                         "DAMAGEDIRECTIONMANAGER",
                                         "EYESELECTOR",
                                         "EYEFRAME",
                                         "CSABOX",
                                         "INGAMEMESSAGE",
                                         "RICHTEXTBOX",
                                         "HANDGRENADE",
                                         "OBJ3DTO2DANIMSPRITE" };
static uint32_t g_clscrc[C_NCLS];
/* the SPRITE family (an image; the sprite draw) and its ANIMSPRITE branch */
static int cls_sprite(int c) {
    return c == C_ANIMSPRITE || c == C_DYNCROSSHAIR || c == C_METERBAR || c == C_EQMETERBAR || c == C_ALPHAMETER ||
           c == C_PRIMWM || c == C_SECWM || c == C_ROTATINGSPRITE || c == C_DAMAGEDIRECTION || c == C_EYESELECTOR ||
           c == C_HANDGRENADE || c == C_OBJ3D2D;
}
static int cls_anim(int c) {
    return cls_sprite(c) && c != C_DYNCROSSHAIR;
}
static int cls_font(int c) {
    return c == C_FONT || c == C_SIMPLEMESSAGE;
}

/* MODIFYCOLORANIMKEY (the key base). Its ANIMATION is the sprite's "behaviourAnimations"
 * (registered -> +0x134), run by every update (ready = 1, apply,
 * done = 0). The campaign's gehudobj.hud has no other key types and no other animations. */
typedef struct HKey {
    struct HKey *next;
    int en_a, en_r, en_g, en_b, en_rot, en_x, en_y, en_sx, en_sy; /* +0x2c +0x30 +0x34 +0x38 +0x50, +0x40..+0x4c */
    float rot;                                                    /* +0x54 (info +0xb0: degrees) */
    uint8_t col[4];                                               /* +0x58..+0x5b (info +0xa0..+0xac floats): R G B A */
    float x, y, sx, sy;   /* +0x60 +0x64 +0x70 +0x74 (info +0xc4.. ints; scales per mille) */
    int children;         /* +0x20 (info +0xd4): the colour goes down the subtree */
    int ping;             /* +0x1c (info +0x88): up and down while the condition holds */
    float up, down, hold; /* +0x80 +0x84 +0x88 (v-blanks) */
    float trig_hold;      /* +0x8c: a trigger holds this long */
    float cmp;            /* +0x98 */
    uint32_t cond, var;   /* +0x9c, +0x3c */
    float prev, cur;      /* +0x24, +0x28 */
    float t;              /* +0x78 */
    float trig_t, hold_t; /* +0x90, +0x94 */
    int rising;           /* +0xa0 */
    int state;            /* +0xc0 (written to lastKeyState) */
    float dt_cache;       /* +0xa4 the step */
} HKey;
static uint32_t K_DEC, K_INC, K_GT, K_LT, K_EQ, K_NE, K_BEHAVIOUR, ID_ENEMY_AIM, ID_PLAYER_AIM, ID_TUT_BOX;

typedef struct HObj HObj;
struct HObj {
    int cls, rec;
    const uint8_t *info;
    uint32_t isz;
    uint32_t id; /* +0xf8 (info +0xa8) */
    /* +0x5c, +0x60 */
    HObj *parent, **kid;
    int nkid, capkid;
    float pos[3]; /* +0x10 (info +0x80) */
    /* +0x20 (alignment), +0x30 (anchor), +0x40 (0x800: the view's offset) */
    float piv[2], anc[2], yoff;
    float w, h;         /* +0x44 / +0x48 (info +0x94 / +0x98) */
    float rot;          /* +0x4c (info +0x8c degrees) */
    float sx, sy;       /* +0x50 / +0x54 (info +0x9c / +0xa0 per mille) */
    int16_t lay;        /* +0x58 (info +0xb4): 0 -> draw layer 0, else 1 */
    uint8_t col[4];     /* +0xb0 (info +0x90): R G B A */
    int visible;        /* +0x104 */
    uint32_t alg, ancf; /* +0xfc (info +0xb0), +0x100 (info +0xac) */
    int top;            /* +0x108 (info +0xa4): "OnATopOfEveryThing" (none in the data) */
    /* +0xb8 the screen corners, +0xb5 */
    float cx[4], cy[4];
    int culled;
    const HElem *img; /* +0x110 */
    HKey *keys;       /* the behaviour animation (+0x134) */
    /* +0x13a.. the animated state */
    uint8_t acol[4];
    float apos[3], asx, asy, arot;
    int touched, animated, prop; /* +0x138, +0x139, +0x158 */
    int rest;                    /* (GERA) drawn since the update with prop set: in g_rest */
    float f[24];
    uint32_t u[8];
    HObj **list[2];
    int nlist[2], caplist[2];
    /* FONT +0x134 / the string +0x114 (UTF-8) */
    HFont *font;
    char text[256];
    /* RICHTEXTBOX / INGAMEMESSAGE state */
    struct Rtb *rtb;
    struct Igm *igm;
    struct Ef *ef; /* EYEFRAME state */
};
/* every registered object */
static HObj **g_obj;
static int g_nobj, g_capobj;
static void ef_new(HObj *o);
/* the manager's groups: 0 the HUD, 1 the letterbox */
static HObj **g_top[2];
static int g_ntop[2], g_captop[2];
static int g_group_hidden[2]; /* +0x10 of each group */
/* HeadsUpDisplay */
static HObj **g_xhair;
static int g_nxhair, g_capxhair;
static HObj *g_last_sprite;
static HKey **g_anim;       /* the open animation (its key list) */
static HObj *g_letter_top, *g_letter_bot, *g_subtitle;
static float g_letter_cur, g_letter_target; /* +0x8e0 / +0x8e4 */

static void push(void *arr, int *n, int *cap, void *p) {
    void ***a = arr;
    if (*n == *cap) {
        int c = *cap ? *cap * 2 : 16;
        void **q = realloc(*a, c * sizeof(void *));
        if (!q) return;
        *a = q;
        *cap = c;
    }
    (*a)[(*n)++] = p;
}
static void list_remove(HObj **a, int *n, HObj *o) {
    for (int i = 0; i < *n; i++)
        if (a[i] == o) {
            memmove(&a[i], &a[i + 1], (*n - i - 1) * sizeof(HObj *));
            (*n)--;
            i--;
        }
}
static HObj *obj_find(uint32_t id) {
    for (int i = 0; i < g_nobj; i++)
        if (g_obj[i]->id == id) return g_obj[i];
    return NULL;
}

/* the filter (over tokens, delimiter ","): "+" tokens must all hold, of the others one must; "!"
 * negates; tags compare. No tokens: true; with "+" tokens only the original returns false. */
static uint32_t g_tags[16];
static int g_ntags;
static void tag_set(const char *t) {
    if (g_ntags < 16) g_tags[g_ntags++] = crc_up(t);
}
static int tag_on(uint32_t c) {
    for (int i = 0; i < g_ntags; i++)
        if (g_tags[i] == c) return 1;
    return 0;
}
static int filter(const uint8_t *s) {
    char buf[0x81];
    memcpy(buf, s, 0x80);
    buf[0x80] = 0;
    if (!buf[0]) return 1;
    int any = 0;
    char *save = NULL;
    for (char *t = strtok_r(buf, ",", &save); t; t = strtok_r(NULL, ",", &save)) {
        int req = *t == '+';
        if (req) t++;
        int neg = *t == '!';
        if (neg) t++;
        int on = tag_on(crc_up(t));
        if (req) {
            if (on == neg) return 0;
        } else if (on != neg)
            any = 1;
    }
    return any;
}

/* the colour setters: base (alpha, +0x24 / +0x28 / +0x2c R G B, +0x30 all;: with
 * recursion the whole subtree) and animated (ANIMSPRITE alpha, +0x6c / +0x70 / +0x74 R G B;..: the
 * animated channel, and with "children" the subtree's base channel and the +0x158 flag) */
static void set_base_ch(HObj *o, int ch, uint8_t v, int rec) {
    o->col[ch] = v;
    if (rec)
        for (int i = 0; i < o->nkid; i++) set_base_ch(o->kid[i], ch, v, 1);
}
static void set_base_col(HObj *o, const uint8_t c[4], int rec) {
    memcpy(o->col, c, 4);
    if (rec)
        for (int i = 0; i < o->nkid; i++) set_base_col(o->kid[i], c, 1);
}
static void set_anim_ch(HObj *o, int ch, uint8_t v, int kids) {
    o->acol[ch] = v;
    if (kids) {
        o->prop = 1;
        for (int i = 0; i < o->nkid; i++) set_base_ch(o->kid[i], ch, v, 1);
    }
}
/* the value getter: ANIMSPRITE (0), ALPHAMETER (+0x1a8), PRIMARYWEAPONMETER (+0x168)
 */
static float obj_value(const HObj *o) {
    if (o->cls == C_ALPHAMETER) return o->f[17];
    if (o->cls == C_PRIMWM || o->cls == C_SECWM) return o->f[0];
    return 0.0f;
}
/* the animated colour getter: ANIMSPRITE (+0x13a); ALPHAMETER: its alpha is +0x19c's */
static void obj_anim_col(const HObj *o, uint8_t c[4]) {
    memcpy(c, o->acol, 4);
    if (o->cls == C_ALPHAMETER) c[3] = (uint8_t)(int)o->f[19];
}

/* ---- MODIFYCOLORANIMKEY's apply */
static int key_cond(HKey *k) {
    int trig;
    if (k->cond == K_DEC)
        trig = k->prev > k->cur;
    else if (k->cond == K_INC)
        trig = k->cur > k->prev;
    else if (k->cond == K_GT)
        trig = k->cur > k->cmp;
    else if (k->cond == K_LT)
        trig = k->cmp > k->cur;
    else if (k->cond == K_EQ)
        trig = k->cur == k->cmp;
    else if (k->cond == K_NE)
        trig = k->cur != k->cmp;
    else
        trig = 0;
    if (trig) {
        k->trig_t = k->trig_hold;
        return 1;
    }
    k->trig_t -= k->dt_cache;
    return k->trig_t > 0.0f;
}
static void key_up(HKey *k) {
    k->t += k->dt_cache / k->up;
    if (k->t > 1.0f) k->t = 1.0f;
    k->hold_t = k->hold;
}
static void key_down(HKey *k) {
    k->hold_t -= k->dt_cache;
    if (0.0f >= k->hold_t) {
        k->t -= k->dt_cache / k->down;
        k->hold_t = 0;
        if (0.0f > k->t) k->t = 0;
    }
}
static void key_run(HKey *k, HObj *s) {
    if (key_cond(k) && !s->touched) {
        s->touched = 1;
        if (!k->ping) {
            key_up(k);
            return;
        }
        if (k->rising) {
            key_up(k);
            if (k->t >= 1.0f) k->rising = 0;
        } else {
            key_down(k);
            if (0.0f >= k->t) k->rising = 1;
        }
        return;
    }
    if (s->touched) {
        k->hold_t = 0;
        k->t = 0;
        return;
    }
    k->rising = 1;
    if (k->t > 0.0f) k->state = 2;
    k->hold_t -= k->dt_cache;
    if (0.0f >= k->hold_t) {
        k->t -= k->dt_cache / k->down;
        k->hold_t = 0;
        if (0.0f > k->t) k->t = 0;
    }
    if (k->state == 2 && 0.0f >= k->t) k->state = 1;
}
static uint8_t blend8(uint8_t a, uint8_t b, float t) {
    return (uint8_t)(int)((float)a * (1.0f - t) + (float)b * t);
}
static void key_apply(HKey *k, HObj *s, float dt) {
    k->state = 0;
    if (!k->var)
        k->cur = obj_value(s);
    else
        k->cur = var_value(k->var);
    k->dt_cache = dt;
    key_run(k, s);
    if (k->t > 0.0f) {
        s->animated = 1;
        uint8_t c[4];
        if (k->en_a) {
            obj_anim_col(s, c);
            set_anim_ch(s, 3, blend8(c[3], k->col[3], k->t), k->children);
        }
        if (k->en_r) {
            obj_anim_col(s, c);
            set_anim_ch(s, 0, blend8(c[0], k->col[0], k->t), k->children);
        }
        if (k->en_g) {
            obj_anim_col(s, c);
            set_anim_ch(s, 1, blend8(c[1], k->col[1], k->t), k->children);
        }
        if (k->en_b) {
            obj_anim_col(s, c);
            set_anim_ch(s, 2, blend8(c[2], k->col[2], k->t), k->children);
        }
        float u = 1.0f - k->t;
        if (k->en_x) s->apos[0] = u * s->apos[0] + k->x * k->t;
        if (k->en_rot) s->arot = u * s->arot + k->rot * k->t;
        if (k->en_y) s->apos[1] = u * s->apos[1] + k->y * k->t;
        if (k->en_sx) s->asx = u * s->asx + k->sx * k->t;
        if (k->en_sy) s->asy = u * s->asy + k->sy * k->t;
    }
    k->prev = k->cur;
    g_last_key_state = k->state;
}

/* ---- the base constructor, SPRITE, ANIMSPRITE */
static HObj *obj_new(int cls, const uint8_t *p, uint32_t sz, int rec) {
    HObj *o = calloc(1, sizeof(*o));
    if (!o) return NULL;
    o->cls = cls;
    o->info = p;
    o->isz = sz;
    o->rec = rec;
    o->pos[0] = read_float(p + 0x80);
    o->pos[1] = read_float(p + 0x84);
    o->pos[2] = read_float(p + 0x88);
    o->rot = read_float(p + 0x8c) * 0.0174532924f;
    memcpy(o->col, p + 0x90, 4);
    o->w = read_float(p + 0x94);
    o->h = read_float(p + 0x98);
    o->sx = read_float(p + 0x9c) * 0.001f;
    o->sy = read_float(p + 0xa0) * 0.001f;
    o->top = (int)rd32(p + 0xa4);
    o->id = rd32(p + 0xa8);
    o->ancf = rd32(p + 0xac);
    o->alg = rd32(p + 0xb0);
    o->lay = rd16s(p + 0xb4);
    o->visible = 1;
    return o;
}
static void sprite_init(HObj *o) {
    uint32_t im = rd32(o->info + 0xb8);
    const HElem *e = im ? elem_find(im) : NULL;
    if (!e) return;
    o->img = e;
    if (o->w == 0.0f) {
        o->w = (e->u1 - e->u0) * (float)e->pg->w;
        if (o->w < 0) o->w = -o->w;
    }
    if (o->h == 0.0f) {
        o->h = (e->v1 - e->v0) * (float)e->pg->h;
        if (o->h < 0) o->h = -o->h;
    }
}
static void anim_init(HObj *o) {
    sprite_init(o);
    memcpy(o->acol, o->col, 4);
    memcpy(o->apos, o->pos, 12);
    o->asx = o->sx;
    o->asy = o->sy;
    o->arot = o->rot;
}

/* an id already there is not registered */
static void obj_register(HObj *o) {
    if (obj_find(o->id)) {
        o->rec = -1;
        return;
    }
    push(&g_obj, &g_nobj, &g_capobj, o);
    push(&g_top[0], &g_ntop[0], &g_captop[0], o);
}
static void link_objs(uint32_t pid, uint32_t cid) { /* LINK */
    HObj *p = obj_find(pid), *c = obj_find(cid);
    if (!p || !c) return;
    list_remove(g_top[0], &g_ntop[0], c);
    if (c->parent) list_remove(c->parent->kid, &c->parent->nkid, c);
    push(&p->kid, &p->nkid, &p->capkid, c);
    c->parent = p;
}

static void rtb_new(HObj *o, const Viv *lv, const uint8_t *p);
static void rtb_fade_new(HObj *o, const Viv *lv, const uint8_t *p);
static int rtb_is_fade(const HObj *o);
static void rtb_fade_bind(HObj *o);
static void igm_new(HObj *o, const uint8_t *p);
/* ---- the record handlers (first map; the second.., does nothing) */
static void create(const Viv *lv, uint32_t type, const uint8_t *p, uint32_t sz, int rec) {
    if (type == eagl_crc32("LINK")) {
        if (filter(p)) link_objs(rd32(p + 0x80), rd32(p + 0x84));
        return;
    }
    /* the keys after it join it; a filtered-out ANIMATION
     * leaves the previous one open */
    if (type == eagl_crc32("ANIMATION")) {
        if (!filter(p)) return;
        static HKey *orphan;
        orphan = NULL;
        g_anim = &orphan;
        if (g_last_sprite && rd32(p + 0x80) == K_BEHAVIOUR) g_anim = &g_last_sprite->keys;
        return;
    }
    if (type == eagl_crc32("MODIFYCOLORANIMKEY")) { /* appended */
        if (!filter(p) || !g_anim) return;
        HKey *k = calloc(1, sizeof(*k));
        if (!k) return;
        k->ping = rd32(p + 0x88) != 0;
        k->en_a = rd32(p + 0x8c) != 0;
        k->en_r = rd32(p + 0x90) != 0;
        k->en_g = rd32(p + 0x94) != 0;
        k->en_b = rd32(p + 0x98) != 0;
        k->en_rot = rd32(p + 0x9c) != 0;
        for (int c = 0; c < 4; c++) k->col[c] = (uint8_t)(int)read_float(p + 0xa0 + c * 4);
        k->rot = (float)(int32_t)rd32(p + 0xb0) * 0.0174532924f;
        k->en_x = rd32(p + 0xb4) != 0;
        k->en_y = rd32(p + 0xb8) != 0;
        k->en_sx = rd32(p + 0xbc) != 0;
        k->en_sy = rd32(p + 0xc0) != 0;
        k->x = (float)(int32_t)rd32(p + 0xc4);
        k->y = (float)(int32_t)rd32(p + 0xc8);
        k->sx = (float)(int32_t)rd32(p + 0xcc) * 0.001f;
        k->sy = (float)(int32_t)rd32(p + 0xd0) * 0.001f;
        k->children = rd32(p + 0xd4) != 0;
        k->up = read_float(p + 0xd8);
        k->down = read_float(p + 0xdc);
        k->hold = read_float(p + 0xe0);
        k->trig_hold = read_float(p + 0xe4);
        k->cmp = read_float(p + 0xe8);
        k->cond = rd32(p + 0xec);
        k->var = rd32(p + 0xf0);
        k->rising = 1;
        HKey **t = g_anim;
        while (*t) t = &(*t)->next;
        *t = k;
        return;
    }
    if (type == eagl_crc32("SPRITESHOWANIMKEY") || type == eagl_crc32("SPRITETRANSITIONTOCOLORANIMKEY") ||
        type == eagl_crc32("KILLMESSAGE") || type == eagl_crc32("SCOREBOX") || type == eagl_crc32("GRENADEWIDGET") ||
        type == eagl_crc32("GLOBALCOLORKEY")) {
        /* none of these is created by the campaign: no SHOW / TRANSITION keys or GRENADEWIDGET records, and
         * KILLMESSAGE / SCOREBOX are multiplayer-only ("1MP" ...); GLOBALCOLORKEY sets two globals that only
         * GRENADEWIDGET / SCOREBOX read */
        if (filter(p) && type != eagl_crc32("GLOBALCOLORKEY"))
            logf_("hud: record %d (type %08x) not ported", rec, (unsigned)type);
        return;
    }
    int cls = -1;
    for (int c = 0; c < C_NCLS; c++)
        if (type == g_clscrc[c]) cls = c;
    if (cls < 0) {
        logf_("hud: record %d: unknown type %08x", rec, (unsigned)type);
        return;
    }
    if (!filter(p)) return;
    HObj *o = obj_new(cls, p, sz, rec);
    if (!o) return;
    /* (and "oninitialize" to the previous one: no such animation) */
    if (cls_anim(cls)) {
        anim_init(o);
        g_last_sprite = o;
    } else if (cls == C_DYNCROSSHAIR)
        sprite_init(o);
    switch (cls) {
        /* the direction +0x120 / +0x124, the base position +0x140 */
        case C_DYNCROSSHAIR:
            o->f[0] = read_float(p + 0xbc);
            o->f[1] = read_float(p + 0xc0);
            o->f[2] = o->pos[0];
            o->f[3] = o->pos[1];
            o->f[4] = o->pos[2];
            /* +0x130 the spread, +0x134 the draw distance */
            o->f[5] = 0.0f;
            o->f[6] = 10.0f;
            break;
        case C_FONT:
        case C_SIMPLEMESSAGE: /* (+0x140 / +0x144 / +0x148 / +0x14c) */
            o->font = font_get(lv, (const char *)p + 0xb8);
            if (cls == C_SIMPLEMESSAGE)
                for (int i = 0; i < 4; i++) o->u[i] = rd32(p + 0x1b8 + i * 4);
            break;
        /* +0x160 shown, +0x164 target, +0x168 / +0x16c rates */
        case C_METERBAR:
        case C_EQMETERBAR:
            o->u[0] = rd32(p + 0xc0);
            o->f[3] = read_float(p + 0xc4);
            o->f[0] = 0.0f;
            o->f[1] = 0.0f;
            o->f[2] = cls == C_METERBAR ? 0.01f : 0.2f;
            o->f[4] = cls == C_METERBAR ? 0.01f : 0.03f;
            o->f[5] = 0.0f; /* EQMETERBAR +0x180 (the comm EQ's level) */
            break;
        case C_ALPHAMETER:
            o->u[0] = rd32(p + 0xc0);
            o->f[0] = read_float(p + 0xc4);
            /* c0 A R G B (+0x160..) */
            o->f[1] = o->col[3];
            o->f[2] = o->col[0];
            o->f[3] = o->col[1];
            o->f[4] = o->col[2];
            for (int c = 0; c < 4; c++) {
                o->f[5 + c] = p[0xc8 + c];
                o->f[9 + c] = p[0xcc + c];
            } /* c1, c2 R G B A */
            /* t0 t1 t2 */
            o->f[13] = read_float(p + 0xd4);
            o->f[14] = read_float(p + 0xd8);
            o->f[15] = read_float(p + 0xdc);
            o->f[16] = read_float(p + 0xd0);       /* +0x1a0 */
            o->f[17] = o->f[18] = o->f[19] = 0.0f; /* +0x1a8 shown, +0x1ac target, +0x19c the gradient's alpha */
            break;
        /* the base position (+0x190); +0x168 (bound as
         * "rw_ammo_bucket" / "lw_ammo_bucket") is never set */
        case C_PRIMWM:
        case C_SECWM:
            o->f[0] = 0.0f;
            o->f[1] = o->pos[0];
            o->f[2] = o->pos[1];
            o->f[3] = o->pos[2];
            break;
        /* the variable (ANIMSPRITE +0x120 = info +0xbc), radius +0x160 */
        case C_ROTATINGSPRITE:
            o->u[0] = rd32(p + 0xbc);
            o->f[0] = read_float(p + 0xc0);
            break;
        case C_DAMAGEDIRECTION: /* then */
            /* +0x168 intensity, +0x16c timer, +0x170 the time */
            o->f[0] = 1.0f;
            o->f[1] = 0.0f;
            o->f[2] = 30.0f;
            o->sy = o->asy = 1.6f;
            o->f[3] = read_float(p + 0xc0);
            o->pos[0] = o->apos[0] = -o->f[3];
            break;
        /* the plain box unless one of info
         * +0x1c0..+0x1cc picks another kind (only multiplayer / shell
         * records do) */
        case C_RICHTEXTBOX:
            if (sz >= 0x1e8 && !rd32(p + 0x1c0) && !rd32(p + 0x1c4) && !rd32(p + 0x1c8) && !rd32(p + 0x1cc))
                rtb_new(o, lv, p);
            else if (sz >= 0x1e8 && !rd32(p + 0x1c0) && rd32(p + 0x1c4))
                rtb_fade_new(o, lv, p);
            else
                logf_("hud: record %d: RICHTEXTBOX kind not ported (multiplayer / shell)", rec);
            break;
        case C_INGAMEMESSAGE:
            if (sz >= 0x1b8) igm_new(o, p);
            break;
        /* (info 0xb8) */
        case C_EYEFRAME: ef_new(o); break;
        case C_EYESELECTOR: /* "eyePowerSelected" (+0x184), the step +0x18c */
            o->u[0] = eagl_crc32("eyePowerSelected");
            o->f[0] = 0.16f;
            o->u[1] = (uint32_t)-1;
            break;
        default: break;
    }
    obj_register(o);
    if (cls == C_DYNCROSSHAIR && o->rec >= 0) push(&g_xhair, &g_nxhair, &g_capxhair, o);
}

/* ------------------------------------------------------------------------------------------------ transforms */
/* 2D affine, row vectors (the engine's D3D convention): x' = x a + y c + tx, y' = x b + y d + ty */
typedef struct {
    float a, b, c, d, tx, ty;
} Aff;
static const Aff IDENT = { 1, 0, 0, 1, 0, 0 };
static Aff aff_mul(Aff m, Aff n) { /* m then n */
    return (Aff){ m.a * n.a + m.b * n.c, m.a * n.b + m.b * n.d,          m.c * n.a + m.d * n.c,
                  m.c * n.b + m.d * n.d, m.tx * n.a + m.ty * n.c + n.tx, m.tx * n.b + m.ty * n.d + n.ty };
}
static Aff aff_translate(float x, float y) {
    return (Aff){ 1, 0, 0, 1, x, y };
}
static Aff aff_scale(float x, float y) {
    return (Aff){ x, 0, 0, y, 0, 0 };
}
/* D3DXMatrixRotationZ */
static Aff aff_rotate(float r) {
    float c = cosf(r), s = sinf(r);
    return (Aff){ c, s, -s, c, 0, 0 };
}

/* the screen: the virtual 624 x 440 HUD box (+0x840) and the view's pixel matrix (+0x880,
 * for the 0x800 objects). GERA: the box is 3/4 of the 960-pixel width in widescreen, the whole width otherwise. The
 * view's units: x = the viewport's height / x the backbuffer width / 640 (x 0.5625 / 0.75 in
 * widescreen, 0x631b), y = the viewport's height / x, with the backbuffer
 * height and = that height x 1/448: so 640 x 448 units on the Xbox (a y unit is
 * 1.0714 x an x unit, which Sy(1.0714) / Sy(0.9333) compensates when rotating). GERA: x = the screen width
 * / 640 (x 0.75 in widescreen: the Xbox's anamorphic 640 on a 16:9 display), y = the screen height / 448. */
#define HUD_VIEW_H 448.0f
static float g_sw = 960, g_sh = 544, g_box_w, g_box_h, g_vx, g_vy;
static Aff g_m840, g_m880;
/* the main screen region's projection y offset (PTR_DAT_00466828 + 0x14: -0.333, set by the HUD's
 * through; cleared by NoCameraSheer); the same number as the camera's projection shear (eagl_char.h) */
static float g_view_off = -0.333f;
void eagl_hud_set_view_offset(float y) {
    g_view_off = y;
}

/* the alignment (+0xfc: 1 top, 4 bottom, 8 left, 0x20 right) and the anchor in the parent (+0x100, the
 * parent's size or 624 x 440); 0x800 objects get the view's vertical offset (+0x40) */
static void align(HObj *o) {
    if (o->alg & 1)
        o->piv[1] = o->h * -0.5f;
    else if (o->alg & 4)
        o->piv[1] = o->h * 0.5f;
    if (o->alg & 8)
        o->piv[0] = o->w * -0.5f;
    else if (o->alg & 0x20)
        o->piv[0] = o->w * 0.5f;
    float pw = o->parent ? o->parent->w : 624.0f, ph = o->parent ? o->parent->h : 440.0f;
    if (o->ancf & 8)
        o->anc[0] = pw * -0.5f;
    else if (o->ancf & 0x20)
        o->anc[0] = pw * 0.5f;
    if (o->ancf & 1)
        o->anc[1] = ph * -0.5f;
    else if (o->ancf & 4)
        o->anc[1] = ph * 0.5f;
    /* 0x800: * 0.5 * the screen region's +0x14 (recomputed every placement), i.e.
     * 448 x 0.5 x -0.333 = -74.6 units: the view's centre, where the projection shear puts the aim point, 1/6 of the
     * screen above the middle (the crosshair follows the camera, as in the original) */
    if (o->alg & 0x800) o->yoff = HUD_VIEW_H * 0.5f * g_view_off;
}
/* T(-alignment) . Sy(1.0714) R(-rot) Sy(0.9333) . S(scale) . T(anchor) . T(position) */
static Aff local(const HObj *o) {
    Aff m = aff_translate(-o->piv[0], -o->piv[1]);
    if (o->rot != 0.0f)
        m = aff_mul(aff_mul(aff_mul(m, aff_scale(1, 1.0714285f)), aff_rotate(-o->rot)), aff_scale(1, 0.93333334f));
    m = aff_mul(m, aff_scale(o->sx, o->sy));
    m = aff_mul(m, aff_translate(o->anc[0], o->anc[1]));
    return aff_mul(m, aff_translate(o->pos[0], o->pos[1]));
}
/* the corners (+0xb8) of (+-w/2, +-h/2) through local . parent . the screen; culled (+0xb5) when
 * all four are left of, above, right of or below the screen */
static void corners(HObj *o, Aff parent) {
    align(o);
    Aff scr = g_m840;
    if (o->alg & 0x800) {
        parent.ty += o->yoff;
        scr = g_m880;
    }
    Aff m = aff_mul(local(o), aff_mul(parent, scr));
    float hx = o->w * -0.5f, hy = o->h * -0.5f;
    const float px[4] = { hx, -hx, -hx, hx }, py[4] = { hy, hy, -hy, -hy };
    for (int i = 0; i < 4; i++) {
        o->cx[i] = px[i] * m.a + py[i] * m.c + m.tx;
        o->cy[i] = px[i] * m.b + py[i] * m.d + m.ty;
    }
    int l = 1, t = 1, r = 1, b = 1;
    for (int i = 0; i < 4; i++) {
        l &= o->cx[i] < 0;
        t &= o->cy[i] < 0;
        r &= o->cx[i] > g_sw;
        b &= o->cy[i] > g_sh;
    }
    o->culled = l || t || r || b;
}

/* ------------------------------------------------------------------------------------------------ the draw manager */
/* HudDrawManager (adds a sprite, a string; the original flushes): per layer (the object's
 * +0x58 != 0) a map of texture -> its sprites in order; then the strings, newest first */
typedef struct {
    const HElem *e;
    float x[4], y[4];
    uint8_t col[4];
    int aref, layer;
} DQuad;
typedef struct {
    const HFont *f;
    float x, y, sx, sy;
    uint8_t col[4];
    char s[256];
} DText;
static DQuad *g_dq;
static int g_ndq, g_capdq;
static DText *g_dt;
static int g_ndt, g_capdt;
static EaglHudQuad *g_out;
static int g_nout, g_capout;

/* the corners and the colour at this moment */
static void dm_sprite(const HObj *o, int aref) {
    if (o->culled || !o->img) return;
    if (g_ndq == g_capdq) {
        int c = g_capdq ? g_capdq * 2 : 256;
        DQuad *q = realloc(g_dq, c * sizeof(DQuad));
        if (!q) return;
        g_dq = q;
        g_capdq = c;
    }
    DQuad *q = &g_dq[g_ndq++];
    q->e = o->img;
    memcpy(q->x, o->cx, 16);
    memcpy(q->y, o->cy, 16);
    memcpy(q->col, o->col, 4);
    q->aref = aref;
    q->layer = o->lay != 0;
}
static void dm_text(HObj *o) {
    if (o->culled || o->w <= 0.0f || o->h <= 0.0f || !o->font || !o->text[0]) return;
    if (g_ndt == g_capdt) {
        int c = g_capdt ? g_capdt * 2 : 64;
        DText *q = realloc(g_dt, c * sizeof(DText));
        if (!q) return;
        g_dt = q;
        g_capdt = c;
    }
    DText *t = &g_dt[g_ndt++];
    t->f = o->font;
    t->x = o->cx[0];
    t->y = o->cy[0];
    t->sx = (o->cx[1] - o->cx[0]) / o->w;
    t->sy = (o->cy[2] - o->cy[1]) / o->h;
    memcpy(t->col, o->col, 4);
    snprintf(t->s, sizeof(t->s), "%s", o->text);
}
static void out_quad(int img, const float x[4], const float y[4], float u0, float v0, float u1, float v1,
                     const uint8_t c[4], int aref) {
    if (g_nout == g_capout) {
        int n = g_capout ? g_capout * 2 : 512;
        EaglHudQuad *q = realloc(g_out, n * sizeof(EaglHudQuad));
        if (!q) return;
        g_out = q;
        g_capout = n;
    }
    EaglHudQuad *q = &g_out[g_nout++];
    q->img = img;
    memcpy(q->x, x, 16);
    memcpy(q->y, y, 16);
    q->u[0] = u0;
    q->v[0] = v0;
    q->u[1] = u1;
    q->v[1] = v0;
    q->u[2] = u1;
    q->v[2] = v1;
    q->u[3] = u0;
    q->v[3] = v1;
    q->argb = (uint32_t)c[3] << 24 | (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2];
    q->aref = aref;
}
static void dm_flush(void) { /* (appends to the step's quads) */
    /* per layer: the textures in order, their sprites in order */
    for (int layer = 0; layer < 2; layer++)
        for (int pg = 0; pg < g_npg; pg++)
            for (int i = 0; i < g_ndq; i++) {
                const DQuad *q = &g_dq[i];
                if (q->layer != layer || !q->e || q->e->pg != &g_pg[pg]) continue;
                out_quad(g_pg[pg].img, q->x, q->y, q->e->u0, q->e->v0, q->e->u1, q->e->v1, q->col, q->aref);
            }
    for (int i = g_ndt - 1; i >= 0; i--) { /* the strings, newest first */
        const DText *t = &g_dt[i];
        const HFont *f = t->f;
        float pen = t->x, y = t->y;
        uint32_t prev = 0;
        const uint8_t *im = f->x.d + rd32(f->x.d + 0x1c);
        float aw = (float)(im[4] | im[5] << 8), ah = (float)(im[6] | im[7] << 8);
        for (const char *s = t->s; *s;) {
            uint32_t c = u8next(&s), used;
            if (c == 10) {
                y += (float)(int)((float)eagl_xfn_line_height(&f->x) * t->sy);
                pen = t->x;
                prev = 0;
                continue;
            }
            const uint8_t *g = glyph(f, c, &used);
            if (!g) continue;
            pen += (float)eagl_xfn_kern(&f->x, g, prev) * t->sx;
            float gx = pen + (int8_t)g[9] * t->sx, gy = y + (int8_t)g[10] * t->sy, gw = g[2] * t->sx, gh = g[3] * t->sy;
            if (g[2] && g[3]) {
                float x[4] = { gx, gx + gw, gx + gw, gx }, yy[4] = { gy, gy, gy + gh, gy + gh };
                float u0 = (g[4] | g[5] << 8) / aw, v0 = (g[6] | g[7] << 8) / ah;
                out_quad(f->img, x, yy, u0, v0, u0 + g[2] / aw, v0 + g[3] / ah, t->col, 0);
            }
            pen += eagl_xfn_advance(&f->x, g) * t->sx;
            prev = used;
        }
    }
    g_ndq = g_ndt = 0;
}

static void obj_init(HObj *o);
static void kids_init(HObj *o) {
    align(o);
    for (int i = 0; i < o->nkid; i++) obj_init(o->kid[i]);
}
static void obj_init(HObj *o) {
    kids_init(o);
    switch (o->cls) {
        /* the DAMAGEDIRECTION children, hidden, in pairs */
        case C_DDMANAGER:
            for (int i = 0, first = 1; i < o->nkid; i++)
                if (o->kid[i]->cls == C_DAMAGEDIRECTION) {
                    push(&o->list[0], &o->nlist[0], &o->caplist[0], o->kid[i]);
                    o->kid[i]->visible = 0;
                    o->kid[i]->u[0] = (uint32_t)first;
                    first = !first;
                }
            break;
        /* the ANIMSPRITE children alternate: +0x160 / +0x16c */
        case C_EYESELECTOR:
            for (int i = 0, n = 0; i < o->nkid; i++)
                if (cls_anim(o->kid[i]->cls)) {
                    push(&o->list[n & 1], &o->nlist[n & 1], &o->caplist[n & 1], o->kid[i]);
                    n++;
                }
            for (int i = 0; i < 8; i++) o->f[4 + i] = 0.0f; /* +0x178: each pair's level */
            o->u[1] = (uint32_t)-1;
            break;
        /* the fading kind's: its counter as the variable of its id */
        case C_RICHTEXTBOX:
            if (rtb_is_fade(o)) rtb_fade_bind(o);
            break;
        /* +0x178 = the radius, +0x17c = it x the ratio of
         * two values (the screen's; 1 here) */
        case C_ROTATINGSPRITE:
            o->f[1] = o->f[0];
            o->f[2] = o->f[0];
            break;
        default: break;
    }
}

/* ------------------------------------------------------------------------------------------------ update */
static void kids_update(HObj *o, float dt);
/* ------------------------------------------------------------------------------------------------ EYEFRAME The scope's
 * and the eye powers' frame: its own children (the four outer-ring quarters and INNERFRAME with
 * the inner ring's four), and by name the sniper reticles and BlackMaskAnchor with its four corners. Update; draw (the
 * base draw while +0x118, which the constructor sets); messages the base's
 * . The scope's targets per zoom level come from HudSniperScopeTweakInfo (the table: five
 * slots, searched by ZoomLevel = level + 1; 0 the unzoomed "home"), the eye's from two nine-key sequences (IN
 * / OUT, static data that each power's HudEyeFrameTweakInfo overwrites in part: -> table,
 * four slots, applied). */
/* 0x20 bytes: type, values +4 .. +0x14, +0x18 the wait */
typedef struct {
    int type;
    float a, b, c, d, e, t, t2;
} EfKey;
/* (process-lifetime, as the executable's .data: the tweaks write into them and nothing puts them back between levels;
 * the waits' timers are set at each sequence's start) */
static EfKey g_ef_in[9] = {
    { 4, -80.0f, 0.15f },      { 5, 255.0f, 255.0f, 0.0f, 170.0f, 0.05f }, { 7, 0.2f }, { 1, 3.14159274f, 0.3f },
    { 0, -3.14159274f, 0.2f }, { 6, 255.0f, 255.0f, 0.0f, 170.0f, 0.05f }, { 7, 0.4f }, { 2, 0.6f, 0.3f },
    { 3, 0.6f, 0.25f }
};
static EfKey g_ef_out[9] = { { 2, 1.0f, 0.1f },
                             { 3, 1.0f, 0.2f },
                             { 7, 0.3f },
                             { 4, 0.0f, 0.15f },
                             { 7, 0.6f },
                             { 1, 0.0f, 0.2f },
                             { 0, 0.0f, 0.15f },
                             { 6, FLT_MAX, FLT_MAX, FLT_MAX, FLT_MAX, 0.05f },
                             { 5, FLT_MAX, FLT_MAX, FLT_MAX, FLT_MAX, 0.05f } };
/* HudEyeFrameTweakInfo (0x64 bytes): +0 CRC(PowerTuningObName), A_ .. X_ (R_ at +0x4c, S_ at +0x48), the colours bytes
 */
typedef struct {
    uint32_t crc;
    float a;
    uint8_t b[4];
    float c, d, e, f, g, h;
    uint8_t i[4];
    float j, k, l, m, n, o, p, q, s, r, t, u, v, w, x;
} EfEye;
/* HudSniperScopeTweakInfo (0x44 bytes) */
typedef struct {
    int32_t zoom;
    float i_rot, i_rot_r, i_scale, i_scale_r;
    uint8_t i_col[4];
    float i_col_r, o_rot, o_rot_r, o_scale, o_scale_r;
    uint8_t o_col[4];
    float o_col_r, ret_delta, ret_tr_r;
    uint8_t ret_col[4];
    float ret_col_r;
} EfScope;
/* (process-lifetime as the executable's: the counts go back to 0 at each level's HUD; the slots keep what an
 * earlier level wrote. The static constructors leave the colours' alpha at 0xff.) */
static EfEye g_ef_eye[4] = { { .b = { 0, 0, 0, 0xff }, .i = { 0, 0, 0, 0xff } },
                             { .b = { 0, 0, 0, 0xff }, .i = { 0, 0, 0, 0xff } },
                             { .b = { 0, 0, 0, 0xff }, .i = { 0, 0, 0, 0xff } },
                             { .b = { 0, 0, 0, 0xff }, .i = { 0, 0, 0, 0xff } } };
static EfScope g_ef_scope[5] = {
    { .i_col = { 0, 0, 0, 0xff }, .o_col = { 0, 0, 0, 0xff }, .ret_col = { 0, 0, 0, 0xff } },
    { .i_col = { 0, 0, 0, 0xff }, .o_col = { 0, 0, 0, 0xff }, .ret_col = { 0, 0, 0, 0xff } },
    { .i_col = { 0, 0, 0, 0xff }, .o_col = { 0, 0, 0, 0xff }, .ret_col = { 0, 0, 0, 0xff } },
    { .i_col = { 0, 0, 0, 0xff }, .o_col = { 0, 0, 0, 0xff }, .ret_col = { 0, 0, 0, 0xff } },
    { .i_col = { 0, 0, 0, 0xff }, .o_col = { 0, 0, 0, 0xff }, .ret_col = { 0, 0, 0, 0xff } }
};
static int g_ef_neye, g_ef_nscope;
typedef struct Ef {
    int init;                                                                 /* +0x119 */
    HObj *inner, *ret_b, *ret_l, *ret_r, *anchor, *m_ur, *m_ul, *m_br, *m_bl; /* +0x1bc .. +0x20c */
    /* +0x110 / +0x114 */
    EfKey *seq;
    int nseq;
    int scope_id;                                                 /* +0x11c */
    float o_rot_t, i_rot_t, o_scale_t, ret_out_t, i_scale_t, y_t; /* +0x120 +0x124 +0x128 +0x12c +0x130 +0x134 */
    float o_scale, i_scale;                                       /* +0x148 / +0x14c */
    float r_orot, r_oscale, r_iscale, r_irot, r_y;                /* +0x150 +0x154 +0x158 +0x15c +0x164 */
    float spread;                                                 /* +0x168 */
    int level;                                                    /* +0x16c */
    float kick, kick_v;                                           /* +0x170 / +0x174 */
    uint32_t eye_crc;                                             /* +0x17c (the allocator zeroes it: 0) */
    /* +0x180 +0x184 +0x188 +0x18c +0x190 +0x194 */
    uint8_t o_col[4], i_col[4], o_def[4], i_def[4], o_tgt[4], i_tgt[4];
    float r_icol, r_ocol;                             /* +0x198 / +0x19c */
    float ret_out;                                    /* +0x1a0 */
    uint8_t ret_tgt[4], ret_col[4];                   /* +0x1a4 / +0x1a8 */
    float r_retcol, r_retout, ret_delta, ret_delta_t; /* +0x1ac (0: zeroed) +0x1b0 +0x1b4 +0x1b8 */
    int fortknox;                                     /* +0x220: the "FortKnox" tag */
    /* +0x1d0 .. +0x21c: per corner its element and that element's u0 / u1 / v0 / v1 as the first update found them
     * the destructor puts them back (ef_free) */
    HElem *uv_el[4];
    float uv_keep[4][4];
} Ef;
/* (the destructor): the corners' elements get back the UVs the first update found, so a restart's HUD
 * (eagl_hud_restart: the elements kept, as the original's gehudimg.hud is read
 * once a level) sizes the corners from the file's UVs again, not from the last frame's scale */
static void ef_free(Ef *e) {
    for (int c = 0; c < 4; c++) {
        HElem *m = e->uv_el[c];
        if (m) {
            m->u0 = e->uv_keep[c][0];
            m->u1 = e->uv_keep[c][1];
            m->v0 = e->uv_keep[c][2];
            m->v1 = e->uv_keep[c][3];
        }
    }
}
static void ef_new(HObj *o) { /* (the HUD's allocator zeroes the object) */
    Ef *e = calloc(1, sizeof(Ef));
    if (!e) return;
    static const uint8_t K[4] = { 0, 0, 0, 0xff };
    memcpy(e->o_col, K, 4);
    memcpy(e->i_col, K, 4);
    memcpy(e->o_def, K, 4);
    memcpy(e->i_def, K, 4);
    memcpy(e->o_tgt, K, 4);
    memcpy(e->i_tgt, K, 4);
    memcpy(e->ret_tgt, K, 4);
    memcpy(e->ret_col, K, 4);
    e->r_y = e->r_ocol = e->r_icol = e->r_orot = e->r_oscale = 0.15f; /* (+0x160 too: never read) */
    e->r_iscale = 0.3f;
    e->r_irot = 0.1f;
    e->r_retout = 0.1f;
    e->o_rot_t = e->i_rot_t = e->y_t = 0.0f;
    e->o_scale_t = e->i_scale_t = 1.0f;
    e->ret_out_t = 1.0f;
    e->ret_out = 1.0f;
    e->ret_delta = e->ret_delta_t = 30.0f;
    e->spread = 1.0f;
    e->level = -1;
    e->scope_id = -1;
    e->fortknox = tag_on(crc_up("FortKnox"));
    o->ef = e;
}
/* each channel (3, 0, 1, 2) cur + (target - cur) x t on the x87, truncated */
static void ef_lerp_col(uint8_t cur[4], const uint8_t tgt[4], float t) {
    static const int CH[4] = { 3, 0, 1, 2 };
    for (int i = 0; i < 4; i++) {
        int c = CH[i];
        cur[c] = (uint8_t)(int)((double)cur[c] + ((double)tgt[c] - (double)cur[c]) * (double)t);
    }
}
static uint8_t ef_ftol(float v) {
    return (uint8_t)(int32_t)v;
} /* the low byte */
/* the sequence's keys in order until a wait that has time left: 0 / 1 the inner / outer rotation (+0x124
 * / +0x120, rates +0x15c / +0x150), 2 / 3 the inner / outer scale (+0x130 / +0x128, +0x158 / +0x154), 4 the frame's y
 * (+0x134, +0x164), 5 / 6 the inner / outer colour (+0x194 / +0x190 from a .. d, FLT_MAX: the default +0x18c / +0x188;
 * the rate e: +0x198 / +0x19c), 7 a wait of a seconds (its timer +0x18, minus dt / 59.94) */
static void ef_seq(Ef *e, float dt) {
    while (e->seq && e->nseq) {
        EfKey *k = e->seq;
        switch (k->type) {
            case 0:
                e->i_rot_t = k->a;
                e->r_irot = k->b;
                break;
            case 1:
                e->o_rot_t = k->a;
                e->r_orot = k->b;
                break;
            case 2:
                e->i_scale_t = k->a;
                e->r_iscale = k->b;
                break;
            case 3:
                e->o_scale_t = k->a;
                e->r_oscale = k->b;
                break;
            case 4:
                e->y_t = k->a;
                e->r_y = k->b;
                break;
            case 5: {
                const float v[4] = { k->a, k->b, k->c, k->d };
                for (int c = 0; c < 4; c++) e->i_tgt[c] = v[c] == FLT_MAX ? e->i_def[c] : ef_ftol(v[c]);
                e->r_icol = k->e;
                break;
            }
            case 6: {
                const float v[4] = { k->a, k->b, k->c, k->d };
                for (int c = 0; c < 4; c++) e->o_tgt[c] = v[c] == FLT_MAX ? e->o_def[c] : ef_ftol(v[c]);
                e->r_ocol = k->e;
                break;
            }
            case 7:
                if (k->t == FLT_MAX) k->t = k->a;
                k->t -= dt / 59.94f;
                if (k->t > 0.0f) return;
                break;
            default: break; /* (> 7: no key; skipped) */
        }
        e->seq++;
        e->nseq--;
        if (!e->nseq) e->seq = NULL;
    }
}
/* a power's tweak into the sequences' keys */
static void ef_eye_apply(const EfEye *t) {
    EfKey *I = g_ef_in, *O = g_ef_out;
    I[0].b = t->a;
    I[1].a = t->b[0];
    I[1].b = t->b[1];
    I[1].c = t->b[2];
    I[1].d = t->b[3];
    I[1].e = t->c;
    I[2].a = t->d;
    I[3].a = t->e;
    I[3].b = t->f;
    I[4].a = t->g;
    I[4].b = t->h;
    I[5].a = t->i[0];
    I[5].b = t->i[1];
    I[5].c = t->i[2];
    I[5].d = t->i[3];
    I[5].e = t->j;
    I[6].a = t->k;
    I[7].a = t->l;
    I[7].b = t->m;
    I[8].a = t->n;
    I[8].b = t->o;
    O[0].b = t->p;
    O[1].b = t->q;
    O[2].a = t->r;
    O[3].b = t->s;
    O[4].a = t->t;
    O[5].b = t->u;
    O[6].b = t->v;
    O[7].e = t->w;
    O[8].e = t->x;
}
/* the running sequence stopped; the slot whose ZoomLevel is level + 1 sets the rings', the reticles'
 * and the colours' targets and rates; unzoomed (-1): +0x11c = -1, the frame's y 0, the reticles out (+0x12c = 1);
 * zoomed: y -80, the reticles in (0), +0x11c = the level. No slot: only the stop. */
static void ef_scope(Ef *e, int level) {
    e->seq = NULL;
    e->nseq = 0;
    const EfScope *t = NULL;
    for (int k = 0; k < 5 && !t; k++)
        if (g_ef_scope[k].zoom == level + 1) t = &g_ef_scope[k];
    if (!t) return;
    e->i_rot_t = t->i_rot;
    e->r_irot = t->i_rot_r;
    e->i_scale_t = t->i_scale;
    e->r_iscale = t->i_scale_r;
    memcpy(e->i_tgt, t->i_col, 4);
    e->r_icol = t->i_col_r;
    e->o_rot_t = t->o_rot;
    e->r_orot = t->o_rot_r;
    e->o_scale_t = t->o_scale;
    e->r_oscale = t->o_scale_r;
    memcpy(e->o_tgt, t->o_col, 4);
    e->r_ocol = t->o_col_r;
    e->ret_delta_t = t->ret_delta;
    e->r_retout = t->ret_tr_r;
    memcpy(e->ret_tgt, t->ret_col, 4);
    e->r_retcol = t->ret_col_r;
    if (level == -1) {
        e->scope_id = -1;
        e->y_t = 0.0f;
        e->ret_out_t = 1.0f;
    } else {
        e->y_t = -80.0f;
        e->ret_out_t = 0.0f;
        e->scope_id = level;
    }
}
/* the eye's frame. +0x552 (a frame just begun) forgets the power (+0x17c = -1). On (+0x551) with another
 * power than +0x17c: the IN sequence for it; off with a power still kept: the OUT one for that. Unzoomed (+0x16c -1)
 * the power's tweak (by +0x554's CRC) goes into the keys first. A new sequence stops the running one and sets its
 * waits' timers (+0x18, +0x1c) to FLT_MAX. +0x17c = the CRC read this update. */
static void ef_eye(Ef *e) {
    uint32_t crc = g_pl.eye_crc;
    if (g_pl.eye_new) e->eye_crc = 0xffffffffu;
    int in;
    uint32_t key;
    if (g_pl.eye_frame) {
        if (crc == e->eye_crc) {
            e->eye_crc = crc;
            return;
        }
        in = 1;
        key = crc;
    } else {
        if (e->eye_crc == 0xffffffffu) {
            e->eye_crc = crc;
            return;
        }
        in = 0;
        key = e->eye_crc;
    }
    if (key == 0xffffffffu) {
        e->eye_crc = crc;
        return;
    }
    if (e->level == -1)
        for (int k = 0; k < g_ef_neye; k++)
            if (g_ef_eye[k].crc == key) {
                ef_eye_apply(&g_ef_eye[k]);
                break;
            }
    e->seq = NULL;
    e->nseq = 0;
    EfKey *q = in ? g_ef_in : g_ef_out;
    for (int k = 0; k < 9; k++) q[k].t = q[k].t2 = FLT_MAX;
    e->nseq = 9;
    e->seq = q;
    e->eye_crc = crc;
    logf_("hud: EYEFRAME %s sequence (power %08x)", in ? "IN" : "OUT", (unsigned)key);
}
static float ef_lerp(float cur, float tgt, float t) {
    return (tgt - cur) * t + cur;
}
static void ef_update(HObj *o, float dt) {
    Ef *e = o->ef;
    if (!e) {
        kids_update(o, dt);
        return;
    }
    if (!e->init) {
        /* (+0x138 .. +0x144 and: the main screen region's offset, eagl_hud_set_view_offset) */
        e->spread = g_pl.spread; /* player */
        e->inner = obj_find(eagl_crc32("INNERFRAME"));
        e->ret_b = obj_find(eagl_crc32("sniper_reticle_bottom"));
        e->ret_l = obj_find(eagl_crc32("sniper_reticle_left"));
        e->ret_r = obj_find(eagl_crc32("sniper_reticle_right"));
        e->anchor = obj_find(eagl_crc32("BlackMaskAnchor"));
        e->m_ur = obj_find(eagl_crc32("BlackMaskur"));
        e->m_ul = obj_find(eagl_crc32("BlackMaskul"));
        e->m_br = obj_find(eagl_crc32("BlackMaskbr"));
        e->m_bl = obj_find(eagl_crc32("BlackMaskbl"));
        /* the corners' elements' UVs kept (+0x1d4 .. +0x21c) for the destructor to restore: the elements are shared
         * and outlive this HUD (a restart's new HUD sizes the corners from them) */
        HObj *const mk[4] = { e->m_ur, e->m_ul, e->m_br, e->m_bl };
        for (int c = 0; c < 4; c++) {
            HElem *m = mk[c] && mk[c]->img ? (HElem *)mk[c]->img : NULL;
            e->uv_el[c] = m;
            if (m) {
                e->uv_keep[c][0] = m->u0;
                e->uv_keep[c][1] = m->u1;
                e->uv_keep[c][2] = m->v0;
                e->uv_keep[c][3] = m->v1;
            }
        }
        if (o->nkid) memcpy(e->o_def, o->kid[0]->col, 4); /* (the first child) */
        memcpy(e->o_tgt, e->o_def, 4);
        if (e->inner && e->inner->nkid) memcpy(e->i_def, e->inner->kid[0]->col, 4);
        memcpy(e->i_tgt, e->i_def, 4);
        e->level = -1;
        e->init = 1;
        if (e->ret_l) memcpy(e->ret_tgt, e->ret_l->col, 4);
        memcpy(e->ret_col, e->ret_tgt, 4);
    }
    ef_seq(e, dt);
    int level = g_pl.scope ? g_pl.scope_level : -1;
    if (level != e->level) {
        ef_scope(e, level);
        e->level = level;
    }
    ef_eye(e);
    float sp = g_pl.spread;
    if (e->spread > sp && e->scope_id != -1) { /* the spread falls while zoomed: a kick and a quarter turn */
        e->kick_v = 0.3f;
        e->o_rot_t = (float)fmod((double)e->o_rot_t + (double)1.57f, (double)6.28f);
    }
    e->spread = sp;
    e->kick_v -= 0.02f;
    e->kick += e->kick_v;
    if (e->kick > 1.0f) {
        e->kick = 1.0f;
        e->kick_v = 0.0f;
    }
    if (0.0f > e->kick) e->kick = 0.0f;
    float k4 = e->kick * 0.05f;
    o->rot = ef_lerp(o->rot, e->o_rot_t, e->r_orot);
    if (e->inner) {
        e->inner->rot = ef_lerp(e->inner->rot, e->i_rot_t, e->r_irot);
        e->i_scale = ef_lerp(e->i_scale, e->i_scale_t, e->r_iscale);
        e->inner->sx = e->i_scale + k4;
        e->inner->sy = e->i_scale + k4;
    }
    e->ret_delta = (e->ret_delta_t - e->ret_delta) * 0.1f + e->ret_delta;
    e->ret_out = ef_lerp(e->ret_out, e->ret_out_t, e->r_retout);
    float spr = (e->kick + 1.0f) * e->ret_delta;
    if (e->ret_l && e->ret_r && e->ret_b) {
        float off = e->ret_out * 600.0f;
        e->ret_l->pos[0] = 0.0f - spr - off;
        e->ret_r->pos[0] = off + spr;
        e->ret_b->pos[1] = off + spr;
        ef_lerp_col(e->ret_col, e->ret_tgt, e->r_retcol);
        set_base_col(e->ret_l, e->ret_col, 0);
        set_base_col(e->ret_r, e->ret_col, 0);
        set_base_col(e->ret_b, e->ret_col, 0);
    }
    e->o_scale = ef_lerp(e->o_scale, e->o_scale_t, e->r_oscale);
    float sc = (e->o_scale + k4) * 1.25f;
    o->sx = sc;
    o->sy = sc;
    if (e->anchor) {
        /* the corners' elements (shared data, as the executable's sprite elements): their outer edges follow the scale
         */
        float k = 0.857142866f / (sc * 0.8f);
        float A = (k + 1.0f) * 128.0f * 0.00390625f, B = (k * 120.0f + 136.0f) * 0.00390625f;
        if (e->m_ul && e->m_ul->img) {
            HElem *m = (HElem *)e->m_ul->img;
            m->u0 = A;
            m->v0 = B;
        }
        if (e->m_ur && e->m_ur->img) {
            HElem *m = (HElem *)e->m_ur->img;
            m->u1 = A;
            m->v0 = B;
        }
        if (e->m_bl && e->m_bl->img) {
            HElem *m = (HElem *)e->m_bl->img;
            m->u0 = A;
            m->v1 = B;
        }
        if (e->m_br && e->m_br->img) {
            HElem *m = (HElem *)e->m_br->img;
            m->u1 = A;
            m->v1 = B;
        }
    }
    o->pos[1] = ef_lerp(o->pos[1], e->y_t, e->r_y); /* (with z and w = 1) */
    if (e->anchor) memcpy(e->anchor->pos, o->pos, 12);
    ef_lerp_col(e->o_col, e->o_tgt, e->r_ocol);
    ef_lerp_col(e->i_col, e->i_tgt, e->r_icol);
    if (!e->fortknox) {               /* (or the unlock cheat: not in GERA) */
        set_base_col(o, e->o_col, 1);
        if (e->inner) set_base_col(e->inner, e->i_col, 1);
    }
    kids_update(o, dt);
}
/* the level's tweaks, in the property data's order (as the class loaders meet them); the counts
 * start at 0 with each level's HUD */
static void bpd_color(const Bpd *b, const BpdObject *o, const char *k, uint8_t c[4]) {
    const uint8_t *v = bpd_field(b, o, k);
    if (v) memcpy(c, v, 4);
}
void eagl_hud_frame_tweaks(const Bpd *b) {
    g_ef_neye = g_ef_nscope = 0;
    if (!b) return;
    for (uint32_t i = 0; i < b->nobj; i++) {
        const BpdObject *o = &b->obj[i];
        if (!strcmp(o->cls, "HudEyeFrameTweakInfo")) {
            if (g_ef_neye == 4) {
                logf_("hud: HudEyeFrameTweakInfo %s: no slot left (the executable's table holds 4)", o->name);
                continue;
            }
            EfEye *t = &g_ef_eye[g_ef_neye++];
            const uint32_t *ni = bpd_field(b, o, "PowerTuningObName");
            t->crc = ni && *ni && *ni < b->nstr ? eagl_crc32_or0(b->strs[*ni]) : 0;
            t->a = bpd_get_float(b, o, "A_fFrameTranslationInterpFac_IN", 0.0f);
            bpd_color(b, o, "B_InnerFrameColor_IN", t->b);
            t->c = bpd_get_float(b, o, "C_fInnerFrameColorInterpFac_IN", 0.0f);
            t->d = bpd_get_float(b, o, "D_fWait0_IN", 0.0f);
            t->e = bpd_get_float(b, o, "E_fOuterRingRot_IN", 0.0f);
            t->f = bpd_get_float(b, o, "F_fOuterRingRotInterpFac_IN", 0.0f);
            t->g = bpd_get_float(b, o, "G_fInnerRingRot_IN", 0.0f);
            t->h = bpd_get_float(b, o, "H_fInnerRingRotInterpFac_IN", 0.0f);
            bpd_color(b, o, "I_OuterFrameColor_IN", t->i);
            t->j = bpd_get_float(b, o, "J_fOuterFrameColorInterpFac_IN", 0.0f);
            t->k = bpd_get_float(b, o, "K_fWait1_IN", 0.0f);
            t->l = bpd_get_float(b, o, "L_fScaleInnerRing_IN", 0.0f);
            t->m = bpd_get_float(b, o, "M_fScaleInnerRingInterpFac_IN", 0.0f);
            t->n = bpd_get_float(b, o, "N_fScaleOuterRing_IN", 0.0f);
            t->o = bpd_get_float(b, o, "O_fScaleOuterRingInterpFac_IN", 0.0f);
            t->p = bpd_get_float(b, o, "P_fHomeScaleInnerRingInterpFac_OUT", 0.0f);
            t->q = bpd_get_float(b, o, "Q_fHomeScaleOuterRingInterpFac_OUT", 0.0f);
            t->r = bpd_get_float(b, o, "R_fWait0_OUT", 0.0f);
            t->s = bpd_get_float(b, o, "S_fFrameHomeTranslationInterpFac_OUT", 0.0f);
            t->t = bpd_get_float(b, o, "T_fWait1_OUT", 0.0f);
            t->u = bpd_get_float(b, o, "U_fOuterRingHomeRotInterpFac_OUT", 0.0f);
            t->v = bpd_get_float(b, o, "V_fInnerRingHomeRotInterpFac_OUT", 0.0f);
            t->w = bpd_get_float(b, o, "W_fOuterFrameHomeColorInterpFac_OUT", 0.0f);
            t->x = bpd_get_float(b, o, "X_fInnerFrameHomeColorInterpFac_OUT", 0.0f);
        } else if (!strcmp(o->cls, "HudSniperScopeTweakInfo")) {
            if (g_ef_nscope == 5) {
                logf_("hud: HudSniperScopeTweakInfo %s: no slot left (the executable's table holds 5)", o->name);
                continue;
            }
            EfScope *t = &g_ef_scope[g_ef_nscope++];
            const int32_t *z = bpd_field(b, o, "ZoomLevel");
            t->zoom = z ? *z : 0;
            t->i_rot = bpd_get_float(b, o, "fInnerRingRot", 0.0f);
            t->i_rot_r = bpd_get_float(b, o, "fInnerRingRotInterpFac", 0.0f);
            t->i_scale = bpd_get_float(b, o, "fInnerRingScale", 0.0f);
            t->i_scale_r = bpd_get_float(b, o, "fInnerRingScaleInterpFac", 0.0f);
            bpd_color(b, o, "InnerRingColor", t->i_col);
            t->i_col_r = bpd_get_float(b, o, "fInnerRingColorInterpFac", 0.0f);
            t->o_rot = bpd_get_float(b, o, "fOuterRingRot", 0.0f);
            t->o_rot_r = bpd_get_float(b, o, "fOuterRingRotInterpFac", 0.0f);
            t->o_scale = bpd_get_float(b, o, "fOuterRingScale", 0.0f);
            t->o_scale_r = bpd_get_float(b, o, "fOuterRingScaleInterpFac", 0.0f);
            bpd_color(b, o, "OuterRingColor", t->o_col);
            t->o_col_r = bpd_get_float(b, o, "fOuterRingColorInterpFac", 0.0f);
            t->ret_delta = bpd_get_float(b, o, "fReticleOffsetDelta", 0.0f);
            t->ret_tr_r = bpd_get_float(b, o, "fReticleTranslationInterpFac", 0.0f);
            bpd_color(b, o, "ReticleColor", t->ret_col);
            t->ret_col_r = bpd_get_float(b, o, "fReticleColorInterpFac", 0.0f);
        }
    }
    logf_("hud: frame tweaks: %d eye powers, %d zoom levels", g_ef_neye, g_ef_nscope);
}

static void obj_update(HObj *o, float dt);
static void rtb_update(HObj *o, float dt);
static void rtb_fade_update(HObj *o, float dt);
static void igm_update(HObj *o, float dt);
static void rtb_draw(HObj *o, Aff parent);
static int igm_active(const HObj *o);
static void csa_update(HObj *o, float dt);
static int csa_drawn(const HObj *o);
static void kids_update(HObj *o, float dt) {
    for (int i = 0; i < o->nkid; i++) obj_update(o->kid[i], dt);
}
static void anim_update(HObj *o, float dt) {
    memcpy(o->acol, o->col, 4);
    memcpy(o->apos, o->pos, 12);
    o->asx = o->sx;
    o->asy = o->sy;
    o->arot = o->rot;
    o->touched = o->animated = 0;
    if (o->keys) {
        g_last_key_state = 0;
        for (HKey *k = o->keys; k; k = k->next) key_apply(k, o, dt);
    }
    kids_update(o, dt);
}
static void font_update(HObj *o, float dt) { /* the size is the string's */
    float w = 0, h = 0;
    if (o->font && o->text[0]) font_measure(o->font, o->text, &w, &h);
    o->w = w;
    o->h = h;
    kids_update(o, dt);
}
static const uint16_t *text_get(uint32_t key);
static void obj_update(HObj *o, float dt) {
    switch (o->cls) {
        case C_ANIMSPRITE:
        case C_HANDGRENADE:
        case C_OBJ3D2D: anim_update(o, dt); break;
        case C_DYNCROSSHAIR: {
            float s = tanf(o->f[5]) * o->f[6];
            s += s;
            o->pos[0] = o->f[2];
            o->pos[1] = o->f[3];
            o->pos[2] = 1.0f;
            if (o->w <= o->h) {
                o->sy = 1.0f;
                o->pos[1] = o->f[3] * s * 2.0f;
            } else {
                o->sx = 1.0f;
                o->pos[0] = o->f[2] * s * 2.0f;
            }
            o->pos[2] = o->f[4];
            kids_update(o, dt);
            o->visible = !g_pl.hide_crosshair;
            break;
        }
        case C_FONT: font_update(o, dt); break;
        case C_SIMPLEMESSAGE:
            if (o->id == ID_ENEMY_AIM) { /* the key looked up: the original sets it, else "" */
                const uint16_t *t = g_pl.target_name ? text_get(g_pl.target_name) : NULL;
                int n = 0;
                o->text[0] = 0;
                for (const uint16_t *q = t; q && *q; q++) n = u8put(o->text, sizeof(o->text), n, *q);
            } else if (o->id == ID_PLAYER_AIM)
                o->text[0] = 0; /* (multiplayer: the aimed player's name) */
            else if (o->u[2]) { /* a timer (seconds) */
                int v = var_i(o->u[2]), m = v / 60, sec = v % 60;
                const char *fmt = sec < 10 ? (v < 600 && v > -600     ? "  %d:0%d"
                                              : v < 6000 && v > -6000 ? " %d:0%d"
                                                                      : "%d:0%d")
                                           : (v < 600 && v > -600     ? "  %d:%d"
                                              : v < 6000 && v > -6000 ? " %d:%d"
                                                                      : "%d:%d");
                snprintf(o->text, sizeof(o->text), fmt, m, sec);
            } else if (o->u[0])
                snprintf(o->text, sizeof(o->text), "%d", var_i(o->u[0]));
            else if (o->u[3])
                snprintf(o->text, sizeof(o->text), "%s", var_s(o->u[3]));
            font_update(o, dt);
            break;
        case C_METERBAR:
        case C_EQMETERBAR: { /* +0x160 follows +0x164 */
            float *shown = &o->f[0], *target = &o->f[1];
            if (*shown <= *target) {
                if (*shown < *target) {
                    *shown += o->f[2] * dt;
                    if (*shown > *target) *shown = *target;
                }
            } else {
                *shown -= o->f[4] * dt;
                if (*shown < *target) *shown = *target;
            }
            if (o->cls == C_METERBAR) {
                float t = var_f(o->u[0]) * 0.01f;
                if (o->f[3] < 0.0f) t = 1.0f - t;
                *target = t;
                anim_update(o, dt);
            } else {
                if (o->f[5] != 0.0f) *target = o->f[5];
                if (*shown == *target) {
                    o->f[5] = 0;
                    *target = 0;
                }
                kids_update(o, dt);
            }
            break;
        }
        case C_ALPHAMETER: {
            float *shown = &o->f[17], *target = &o->f[18];
            if (*shown <= *target) {
                if (*shown < *target) {
                    *shown += dt;
                    if (*shown > *target) *shown = *target;
                }
            } else {
                if (*target == 0.0f)
                    *shown -= dt * 3.0f;
                else if (*shown - *target <= 0.25f)
                    *shown -= dt;
                else
                    *shown -= dt * 2.0f;
                if (*shown < *target) *shown = *target;
            }
            float v = var_f(o->u[0]);
            if (o->f[0] < 0.0f) v = 100.0f - v;
            *target = v;
            float c[4], s = *shown; /* R G B A */
            const float c0[4] = { o->f[2], o->f[3], o->f[4], o->f[1] };
            if (s >= o->f[13])
                memcpy(c, c0, 16);
            else if (s >= o->f[14]) {
                float f = (s - o->f[14]) / (o->f[13] - o->f[14]);
                for (int i = 0; i < 4; i++) c[i] = o->f[5 + i] * (1 - f) + c0[i] * f;
            } else if (s >= o->f[15]) {
                float f = (s - o->f[15]) / (o->f[14] - o->f[15]);
                for (int i = 0; i < 4; i++) c[i] = o->f[9 + i] * (1 - f) + o->f[5 + i] * f;
            } else
                for (int i = 0; i < 4; i++) c[i] = o->f[9 + i];
            o->f[19] = c[3];
            uint8_t b[4];
            for (int i = 0; i < 4; i++) b[i] = (uint8_t)(int)c[i];
            set_base_col(o, b, 1);
            anim_update(o, dt);
            break;
        }
        case C_SECWM: /* the children shown with a left weapon */
            for (int i = 0; i < o->nkid; i++) o->kid[i]->visible = g_pl.has_left;
            /* fall through */
        /* back to the base position; the HANDGRENADE children
         * (none in the data) lit by the grenade count */
        case C_PRIMWM:
            o->pos[0] = o->f[1];
            o->pos[1] = o->f[2];
            o->pos[2] = o->f[3];
            anim_update(o, dt);
            break;
        case C_ROTATINGSPRITE: {
            float a = var_f(o->u[0]);
            o->pos[0] = sinf(a) * o->f[1];
            o->pos[1] = cosf(a) * o->f[2];
            o->rot = a + PI_F;
            anim_update(o, dt);
            break;
        }
        case C_DAMAGEDIRECTION:
            if (o->f[1] > 0.0f) {
                float d[3] = { o->f[8] - g_pl.pos[0], o->f[9] - g_pl.pos[1], o->f[10] - g_pl.pos[2] };
                float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                if (l != 0.0f) {
                    d[0] /= l;
                    d[1] /= l;
                    d[2] /= l;
                }
                float fa = g_pl.fwd[0] * d[0] + g_pl.fwd[1] * d[1] + g_pl.fwd[2] * d[2];
                float ra = g_pl.right[0] * d[0] + g_pl.right[1] * d[1] + g_pl.right[2] * d[2];
                o->rot = atan2f(fa, ra) + 3.14159f; /* + */
                anim_update(o, dt);
                o->col[3] = (uint8_t)(int)(o->f[0] / o->f[2] * o->f[1] * 255.0f);
                o->f[1] -= dt;
                if (0.0f >= o->f[1]) o->visible = 0;
            }
            break;
        case C_EYESELECTOR: {
            anim_update(o, dt);
            int sel = var_i(o->u[0]);
            o->u[1] = (uint32_t)sel;
            int n = o->nlist[0] < o->nlist[1] ? o->nlist[0] : o->nlist[1];
            for (int i = 0; i < n && i < 8; i++) {
                float *lv = &o->f[4 + i];
                if (i == sel) {
                    *lv += o->f[0];
                    if (*lv > 1.0f) *lv = 1.0f;
                } else {
                    *lv -= o->f[0];
                    if (0.0f > *lv) *lv = 0.0f;
                }
                HObj *a = o->list[0][i], *b = o->list[1][i];
                a->col[3] = (uint8_t)(int)(*lv * 128.0f);
                b->col[3] = (uint8_t)(int)((1.0f - *lv) * 0.4f * 128.0f);
                float s = (*lv + 1.0f) * 0.5f;
                a->sx = a->sy = b->sx = b->sy = s;
            }
            break;
        }
        case C_INGAMEMESSAGE: /* its first update hides the comm pieces */
            if (o->igm)
                igm_update(o, dt);
            else
                kids_update(o, dt);
            break;
        case C_RICHTEXTBOX: /* the fading kind */
            if (rtb_is_fade(o))
                rtb_fade_update(o, dt);
            else if (o->rtb)
                rtb_update(o, dt);
            else
                kids_update(o, dt);
            break;
        case C_EYEFRAME: ef_update(o, dt); break;
        case C_CSABOX: csa_update(o, dt); break;
        /* HUDOBJECT, DAMAGEDIRECTIONMANAGER */
        default: kids_update(o, dt); break;
    }
}

/* ------------------------------------------------------------------------------------------------ draw */
static void obj_draw(HObj *o, Aff parent);
static void base_draw(HObj *o, Aff parent) {
    if (!o->visible || !o->nkid) return;
    Aff w = aff_mul(local(o), parent);
    for (int i = 0; i < o->nkid; i++)
        if (o->kid[i]->visible) obj_draw(o->kid[i], w);
}
static int img_ok(const HObj *o) {
    return o->img && o->img->u0 != o->img->u1 && o->img->v0 != o->img->v1;
}
static void self_draw(HObj *o, Aff parent) {
    if (o->cls == C_ALPHAMETER) {            /* the alpha test's reference from the meter's value */
        int aref = (int)(o->f[17] * o->f[16] * 0.01f * 1.28f + 127.0f);
        o->col[3] = 0xff;
        corners(o, parent);
        dm_sprite(o, aref);
        return;
    }
    corners(o, parent);
    dm_sprite(o, 0);
}
static void sprite_draw(HObj *o, Aff parent) {
    if (!o->visible) return;
    if (img_ok(o) && o->col[3]) self_draw(o, parent);
    base_draw(o, parent);
}
/* GERA (60 FPS Mode): the HUD is updated at 30 Hz (the gate) and drawn every frame, where the
 * original draws once per update. anim_draw's last step gives the subtree its own base colour back (a key with children
 * wrote the keyed one into it), so a second draw before the next update showed the children without their key: the
 * armour / health bars and the ammo counts flashed. That step waits here, in its order, for the next update's start;
 * nothing reads the children's colours in between but the draws. */
static HObj **g_rest;
static int g_nrest, g_caprest;
static void rest_run(void) {
    for (int i = 0; i < g_nrest; i++) {
        HObj *o = g_rest[i];
        o->rest = 0;
        o->prop = 0;
        set_base_col(o, o->col, 1);
    }
    g_nrest = 0;
}
static void anim_draw(HObj *o, Aff parent) {
    uint8_t col[4];
    memcpy(col, o->col, 4);
    float pos[3];
    memcpy(pos, o->pos, 12);
    float sx = o->sx, sy = o->sy, rot = o->rot;
    if (o->animated) {
        memcpy(o->col, o->acol, 4);
        memcpy(o->pos, o->apos, 12);
        o->sx = o->asx;
        o->sy = o->asy;
        o->rot = o->arot;
    }
    if (!o->top) sprite_draw(o, parent);
    if (o->animated) {
        memcpy(o->col, col, 4); /* with it, the subtree too (rest_run) */
        if (o->prop && !o->rest) {
            push(&g_rest, &g_nrest, &g_caprest, o);
            if (g_nrest && g_rest[g_nrest - 1] == o)
                o->rest = 1;
            else {
                set_base_col(o, col, 1);
                o->prop = 0;
            } /* (no memory: at once) */
        }
        memcpy(o->pos, pos, 12);
        o->sx = sx;
        o->sy = sy;
        o->rot = rot;
    }
}
static void obj_draw(HObj *o, Aff parent) {
    switch (o->cls) {
        case C_DYNCROSSHAIR: sprite_draw(o, parent); break;
        case C_FONT:
        case C_SIMPLEMESSAGE:
            corners(o, parent);
            dm_text(o);
            base_draw(o, parent);
            break;
        case C_METERBAR:
        case C_EQMETERBAR: { /* the width x the shown fraction */
            float w = o->w, f = o->f[3] >= 0.0f ? o->f[0] : 1.0f - o->f[0];
            o->w = f * o->w;
            anim_draw(o, parent);
            o->w = w;
            break;
        }
        case C_DAMAGEDIRECTION: { /* the parent's matrix turned by -rot, its own rot 0 */
            float r = o->rot;
            o->rot = 0.0f;
            anim_draw(o, aff_mul(aff_rotate(-r), parent));
            o->rot = r;
            break;
        }
        case C_INGAMEMESSAGE: /* with a message (+0x14c) */
            if (igm_active(o)) base_draw(o, parent);
            break;
        case C_RICHTEXTBOX:
            if (o->rtb) rtb_draw(o, parent);
            break;
        case C_CSABOX:
            if (csa_drawn(o)) base_draw(o, parent);
            break;
        case C_EYEFRAME: /* the base draw while +0x118 (its constructor's 1) */ base_draw(o, parent); break;
        default:
            if (cls_anim(o->cls))
                anim_draw(o, parent);
            else
                base_draw(o, parent);
            break;
    }
}

/* ------------------------------------------------------------------------------------------------ the rich text box */
/* RICHTEXTBOX (UserInterface; the plain kind). Its text (UTF-16 from the
 * text tables) is parsed into elements (0x3c bytes each): runs of text in one font / scale / colour, and
 * images; a run that passes the box's width wraps at its last space. The draw places the FONT and
 * the image children once per element, line by line from the scroll position, then draws the box's own children (the
 * background). Tags: <font:n> <scale:f> <dim:w,h> <chkpos:x,y> <pos:x,y> <justify:left|center|right> <rgba:r,g,b,a>
 * <bg_rgba:r,g,b,a> <image:[#]name> <imageCRC:[#]n> <nl>; anything else (the subtitles' <0.0,4.0> timings) is skipped.
 */
static void set_visible(HObj *o, int v) {
    if (o) o->visible = v;
}
typedef struct {
    int type; /* +0: 0 text, 1 image */
    /* +4 / +8 */
    int font;
    float scale;
    uint16_t *str; /* +0xc */
    /* +0x10: 1 a line starts here, 2 an image by the controller map, 0x80000000 the last */
    uint32_t flags;
    float h, w;       /* +0x14 / +0x18 */
    uint32_t img_crc; /* +0x20 (flag 2) */
    const HElem *img; /* +0x24 */
    uint8_t col[4];   /* +0x28 */
    int just;         /* +0x2c: 0 left, 1 centre, 2 right */
    /* +0x30 / +0x34 / +0x38 */
    int chk;
    float cx, cy;
} RElem;
typedef struct Rtb {
    /* +0x128 / +0x12c */
    HFont *fonts[4];
    int nfont;
    uint32_t font_id, img_id; /* +0x118 / +0x120 (info +0x1b8 / +0x1bc) */
    HObj *font_o, *img_o;     /* +0x114 / +0x11c */
    /* +0x371 / +0x378: the FONT child's colour and scale */
    uint8_t def_col[4];
    float def_scale;
    /* +0x130, +0x138 (the open element's index while parsing) */
    RElem *el;
    int nel, cap;
    uint16_t *src; /* +0x13c */
    /* +0x148 / +0x348 */
    uint16_t buf[256];
    int blen;
    float lw, lh;            /* +0x34c / +0x350: the open line's width and height */
    int nl_flag, nl_pending; /* +0x35c, +0x37c */
    int nlines;              /* +0x358 (lines + 1) */
    /* +0x360 / +0x364 / +0x368 per line (index 0: 20, 0, none) */
    float *hgt, *wid;
    int *first;
    /* +0x36c / +0x370 */
    uint8_t bg[4];
    int has_bg;
    float ow, oh, opos[3];  /* +0x380 / +0x384 / +0x390 */
    int inited, center_all; /* +0x3a0 / +0x3a1 */
    /* +0x3a2 / +0x3a4 */
    int done;
    float done_t;
    /* +0x3a8 / +0x3ac */
    int last_line;
    float last_frac;
    float scroll, delay;     /* +0x3b0 / +0x3b4 */
    float speed, line_delay; /* +0x3b8 / +0x3bc (info +0x1e0 / +0x1e4) */
    int justify, scrolling;  /* +0x3c0 / +0x3c4 */
    int alpha;               /* +0x124 (-1: each element's own) */
    /* the fading kind (info +0x1c4: on; the campaign's KillIcon0..3, the skills'
     * icons): a text fades in, holds and fades out (+0x3d0 the timer, +0x3d4 / +0x3dc / +0x3e4 the times, info +0x1d8 /
     * +0x1d4 (FLT_MAX when < 0) / +0x1dc, v-blanks; +0x3d8 / +0x3e0 / +0x3e8 the phases); a new text while one shows
     * hands the old one (+0x3f4) to the box info +0x1d0 names (+0x3f0); +0x480 counts 3 .. 0 from each new text, the
     * HUD variable named by the box's id; +0x110: the text drawn in the box's colour with the fade's alpha
     */
    int fade;
    float ft, fin, fhold, fout;
    int in, hold, out;
    uint32_t next_id;
    uint16_t ftext[70];
    int counter, col_box;
} Rtb;

/* the image map: an action name's CRC and the controller configuration -> a sprite;
 * filled from the level's ControllerConfig objects of the Xbox (Platform 1); GERA: each image as the PS2's
 * in the same place (ps2_image) */
typedef struct {
    uint32_t action;
    int config;
    uint32_t img;
} HMap;
/* HeadsUpDisplay +0x78 /: the profile's */
static HMap g_map[64];
static int g_nmap;
static int g_config;
/* GERA: the Vita keeps its bindings (the Xbox's buttons by position: cross A, circle B, square
 * X, triangle Y, L / R the triggers) and shows the PS2 image of the button in that position: each Xbox button image of
 * the Xbox ControllerConfigs is taken as the PS2 sprite of the same place on the pad (the sprites are on the same HUD
 * pages). White and Black, which the PS2 lacks, take the PS2 configurations' images for their
 * actions (ActivateEye L2, Melee R2). */
static uint32_t ps2_image(uint32_t img) {
    static const uint32_t M[][2] = { { 0xcd3e5d10u, 0x266e7a04u },   /* right trigger -> R1 (Shoot) */
                                     { 0x37316073u, 0xf22f45dbu },   /* left trigger -> L1 (Grenade, ActivateScope) */
                                     { 0x77d128eau, 0x70eac2a9u },   /* A -> cross (Action, ActionR, Accept) */
                                     { 0xeed87950u, 0x6e1f4b81u },   /* B -> circle (Crouch, Cancel) */
                                     { 0x13ba802au, 0x774b4651u },   /* X -> square (ActionL) */
                                     { 0x64bdb0bcu, 0xdf24b155u },   /* Y -> triangle (Reload) */
                                     { 0x5564842cu, 0x6b261461u },   /* White -> L2 (ActivateEye) */
                                     { 0x9e2ef3a0u, 0xbf672bbeu },   /* Black -> R2 (Melee) */
                                     { 0x5a84761eu, 0xb8765bd3u },   /* left stick */
                                     { 0xa08b4b7du, 0x427966b0u },   /* right stick */
                                     { 0xaf5cb1f7u, 0xdb8e332fu },   /* D-pad (Shield) */
                                     { 0x41d862b5u, 0xdc465c80u },   /* D-pad (MRI) */
                                     { 0xa24da8c8u, 0xf463f2d5u },   /* D-pad (Hack) */
                                     { 0xbbd75fd6u, 0x264961e3u } }; /* D-pad (EyeThrow) */
    for (unsigned i = 0; i < sizeof M / sizeof M[0]; i++)
        if (M[i][0] == img) return M[i][1];
    logf_("HUDIMAGEMAP: no PS2 image for sprite CRC=0x%08x (kept)", (unsigned)img);
    return img;
}
void eagl_hud_image_map_add(uint32_t action, int config, uint32_t img) {
    img = ps2_image(img);                                                /* (GERA) */
    for (int i = 0; i < g_nmap; i++)
        if (g_map[i].action == action && g_map[i].config == config) {
            logf_("HUDIMAGEMAP: We already have an entry for item CRC=0x%08x, filter=%d", (unsigned)img, config);
            return;
        }
    if (g_nmap < 64) g_map[g_nmap++] = (HMap){ action, config, img };
}
void eagl_hud_set_controller_config(int c) {
    g_config = c;
}
static const HElem *image_map(uint32_t action) {
    for (int i = 0; i < g_nmap; i++)
        if (g_map[i].action == action && g_map[i].config == g_config) {
            const HElem *e = elem_find(g_map[i].img);
            if (!e) logf_("HUDIMAGEMAP: Failed to find sprite image CRC=0x%08x", (unsigned)g_map[i].img);
            return e;
        }
    return NULL;
}

static EaglHudHost g_host;
void eagl_hud_set_host(const EaglHudHost *h) {
    if (h) g_host = *h;
}
static const uint16_t *text_get(uint32_t key) {
    return g_host.text ? g_host.text(key) : NULL;
}
const uint16_t *eagl_hud_text(uint32_t key) {
    return text_get(key);
}

/* the wide measure at the font's scale (sets +0x38 / +0x3c), as the original returns it: the extent's
 * far edges (min + size) */
static const uint8_t *glyph_w(const HFont *f, uint32_t c, uint32_t *used) { /* fallbacks */
    const uint8_t *g = glyph_at(f, c);
    if (g) {
        *used = c;
        return g;
    }
    uint32_t alt = 0;
    if ((c >= 0x41 && c <= 0x5a) || (c > 0xbf && c < 0xd7) || (c > 0xd7 && c < 0xdf))
        alt = c + 0x20;
    else if ((c > 0x60 && c < 0x7b) || (c > 0xdf && c < 0xf7) || (c > 0xf7 && c < 0xff))
        alt = c - 0x20;
    if (alt && (g = glyph_at(f, alt))) {
        *used = alt;
        return g;
    }
    *used = 0x7f;
    return glyph_at(f, 0x7f);
}
static void measure_w(const HFont *f, float scale, const uint16_t *s, int n, float *w, float *h) {
    float pen = 0, y = 0, mx = 1e30f, my = 1e30f, Mx = -1e30f, My = -1e30f;
    uint32_t prev = 0;
    for (int i = 0; f && i < n && s[i]; i++) {
        uint32_t c = s[i], used;
        const uint8_t *g = glyph_w(f, c, &used);
        if (!g) {
            if (c == 10) {
                y += (float)(int)((float)eagl_xfn_line_height(&f->x) * scale);
                pen = 0;
                prev = 0;
            }
            continue;
        }
        pen += (float)eagl_xfn_kern(&f->x, g, prev) * scale;
        float x0 = (int8_t)g[9] * scale + pen, y0 = (int8_t)g[10] * scale + y;
        if (x0 < mx) mx = x0;
        if (y0 < my) my = y0;
        if (g[2] * scale + x0 > Mx) Mx = g[2] * scale + x0;
        if (g[3] * scale + y0 > My) My = g[3] * scale + y0;
        pen += eagl_xfn_advance(&f->x, g) * scale;
        prev = used;
    }
    *w = mx < Mx ? Mx : 0.0f;
    *h = my < My ? My : 0.0f;
}
static int wide_len(const uint16_t *s) {
    int n = 0;
    if (s)
        while (s[n]) n++;
    return n;
}
/* a run's size with its spaces measured as '_' */
static void measure_run(const HFont *f, float scale, const uint16_t *s, float *w, float *h) {
    uint16_t b[256];
    int n = 0;
    for (; s && s[n] && n < 255; n++) b[n] = s[n] == 0x20 ? 0x5f : s[n];
    b[n] = 0;
    measure_w(f, scale, b, n, w, h);
}

static void rtb_new(HObj *o, const Viv *lv, const uint8_t *p) {
    Rtb *r = calloc(1, sizeof(*r));
    if (!r) return;
    o->rtb = r;
    r->speed = read_float(p + 0x1e0);
    r->line_delay = read_float(p + 0x1e4);
    r->font_id = rd32(p + 0x1b8);
    r->img_id = rd32(p + 0x1bc);
    r->alpha = -1;
    r->delay = 5.0f;
    r->bg[3] = 0xff;
    memset(r->def_col, 0xff, 4);
    r->def_scale = 1.0f;
    /* the fonts, "," separated */
    char list[0x101];
    memcpy(list, p + 0xb8, 0x100);
    list[0x100] = 0;
    char *save = NULL;
    for (char *t = strtok_r(list, ",", &save); t && r->nfont < 4; t = strtok_r(NULL, ",", &save))
        r->fonts[r->nfont++] = font_get(lv, t);
}
static void rtb_init(HObj *o) { /* (once, from the update / text / clear) */
    Rtb *r = o->rtb;
    r->inited = 0;
    if (!r->font_o) {
        r->font_o = obj_find(r->font_id);
        if (r->font_o) {
            memcpy(r->def_col, r->font_o->col, 4);
            r->def_scale = r->font_o->sx;
        }
    }
    if (!r->img_o) r->img_o = obj_find(r->img_id);
    r->oh = o->h;
    r->ow = o->w;
    memcpy(r->opos, o->pos, 12);
    r->inited = 1;
}
static void rtb_clear(HObj *o) {
    Rtb *r = o->rtb;
    if (!r->el) return;
    for (int i = 0; i < r->nel; i++)
        if (r->el[i].type == 0) free(r->el[i].str);
    free(r->el);
    free(r->hgt);
    free(r->wid);
    free(r->first);
    r->el = NULL;
    r->hgt = r->wid = NULL;
    r->first = NULL;
    r->delay = 2.0f;
    r->nel = r->cap = 0;
    r->nlines = 0;
    r->nl_flag = 0;
    r->scrolling = 1;
    r->scroll = 0;
}
static RElem *rtb_cur(Rtb *r) {
    return r->nel > 0 ? &r->el[r->nel - 1] : NULL;
} /* the open element (+0x138) */
static void rtb_close_run(Rtb *r) { /* the open text run takes the buffer */
    RElem *e = rtb_cur(r);
    if (!e || e->type != 0) return;
    free(e->str);
    e->str = malloc((size_t)(r->blen + 1) * 2);
    if (e->str) {
        memcpy(e->str, r->buf, (size_t)r->blen * 2);
        e->str[r->blen] = 0;
    }
}
static int rtb_reserve(Rtb *r, int n) {
    if (n <= r->cap) return 1;
    int c = r->cap ? r->cap * 2 : 16;
    while (c < n) c *= 2;
    RElem *q = realloc(r->el, (size_t)c * sizeof(RElem));
    if (!q) return 0;
    r->el = q;
    r->cap = c;
    return 1;
}
static RElem *rtb_new_el(Rtb *r, int type) {
    rtb_close_run(r);
    if (!rtb_reserve(r, r->nel + 1)) return NULL;
    RElem *e = &r->el[r->nel++];
    memset(e, 0, sizeof(*e));
    e->type = type;
    e->flags = r->nl_pending != 0;
    e->just = r->justify;
    r->nl_flag = 0;
    r->blen = 0;
    r->buf[0] = 0;
    return e;
}
static void rtb_wrap(HObj *o) { /* the open run passed the box's width */
    Rtb *r = o->rtb;
    if (!r->nel || !rtb_reserve(r, r->nel + 1)) return;
    RElem *e = &r->el[r->nel - 1], *n = &r->el[r->nel];
    /* the next element starts as a copy */
    *n = *e;
    n->str = NULL;
    if (e->type != 0) {
        r->nel++;
        r->lw = r->lh = 0;
        return;
    }
    int n0 = r->blen;
    if (n0 > 0 && r->buf[n0 - 1] != 0x20) {
        int sp = -1, keep = -1, seen = 0; /* the last space, and the last letter before it */
        for (int i = n0 - 1; i >= 0; i--) {
            if (seen) {
                if (r->buf[i] != 0x20) {
                    keep = i;
                    break;
                }
            } else if (r->buf[i] == 0x20) {
                seen = 1;
                sp = i;
            }
        }
        if ((sp == -1 || keep != -1) && seen) {
            free(e->str);
            e->str = malloc((size_t)(keep + 2) * 2);
            if (e->str) {
                memcpy(e->str, r->buf, (size_t)(keep + 1) * 2);
                e->str[keep + 1] = 0;
            }
            int rest = n0 - sp - 1;
            memmove(r->buf, r->buf + sp + 1, (size_t)rest * 2);
            r->blen = rest;
            r->buf[rest] = 0;
            r->nel++; /* the copy goes on: a new line */
            n->flags |= 1;
            measure_run(r->fonts[n->font < r->nfont ? n->font : 0], n->scale, r->buf, &r->lw, &r->lh);
            return;
        }
        e->flags |= 1; /* one word: it moves to the next line whole */
        measure_run(r->fonts[e->font < r->nfont ? e->font : 0], e->scale, r->buf, &r->lw, &r->lh);
        return;
    }
    rtb_close_run(r); /* (it ends in spaces) */
    r->nel++;
    n->flags |= 1;
    r->blen = 0;
    r->buf[0] = 0;
    r->lw = r->lh = 0;
}
static void rtb_char(HObj *o, uint16_t c, int font, float scale, const uint8_t col[4], int chk, float cx, float cy) {
    Rtb *r = o->rtb;
    if (r->nel == 0) {
        RElem *e = rtb_new_el(r, 0);
        if (!e) return;
        e->scale = scale;
        e->font = font;
        memcpy(e->col, col, 4);
        e->cy = cy;
        e->flags = 1;
        e->chk = chk;
        e->cx = cx;
    }
    RElem *e = rtb_cur(r);
    int same = e->type == 0 && e->scale == scale && e->font == font && !chk && !memcmp(e->col, col, 4) && !r->nl_flag &&
               r->blen < 0xff;
    if (!same) {
        e = rtb_new_el(r, 0);
        if (!e) return;
        e->font = font;
        e->scale = scale;
        memcpy(e->col, col, 4);
        r->blen = 0;
        r->buf[0] = 0;
        if (r->nl_pending) {
            r->lw = r->lh = 0;
        }
        r->nl_flag = 0;
        r->nl_pending = 0;
        e->cy = cy;
        e->chk = chk;
        e->cx = cx;
    }
    int idx = r->nel - 1;
    const HFont *f = r->fonts[font < r->nfont ? font : 0];
    static const uint16_t A[2] = { 0x61, 0 }, SA[3] = { 0x20, 0x61, 0 };
    float w, h, wa, ha, wsa, hsa;
    measure_w(f, scale, &c, 1, &w, &h);
    measure_w(f, scale, A, 1, &wa, &ha);
    measure_w(f, scale, SA, 2, &wsa, &hsa);
    if (c == 0x20 || c == 0xa0) w = wsa - wa;
    if (r->lw + w > o->w) rtb_wrap(o);
    if (ha > r->el[idx].h) r->el[idx].h = ha; /* (the element before any wrap, as the original's pointer) */
    if (r->blen < 255) {
        r->buf[r->blen++] = c;
        r->buf[r->blen] = 0;
    }
    r->lw += w;
    if (ha > r->lh) r->lh = ha;
}
static void rtb_image(HObj *o, uint32_t id, int by_map, float scale, const uint8_t col[4], int chk, float cx,
                      float cy) {
    Rtb *r = o->rtb;
    RElem *e = rtb_new_el(r, 1);
    if (!e) return;
    const HElem *im;
    if (!by_map) {
        im = elem_find(id);
        e->img = im;
        if (!im) logf_("Could not find sprite in HeadsUpDisplay's sprite map, CRC=%08x", (unsigned)id);
    } else {
        e->flags |= 2;
        e->img = NULL;
        e->img_crc = id;
        im = image_map(id);
        if (!im) logf_("Could not find sprite in gehudimg.xml, CRC=%08x", (unsigned)id);
    }
    float w = 10.0f, h = 10.0f;
    if (im) {
        w = fabsf((im->u1 - im->u0) * (float)im->pg->w * scale);
        h = fabsf((im->v1 - im->v0) * (float)im->pg->h * scale);
    }
    if (r->lw + w > o->w) {
        e->flags |= 1;
        r->lw = r->lh = 0;
    }
    r->lw += w;
    e->scale = scale;
    e->h = h;
    memcpy(e->col, col, 4);
    e->w = w;
    e->cx = cx;
    e->chk = chk;
    e->cy = cy;
}
/* a tag's arguments (over ":,") */
static int tag_args(const char *tag, char out[6][128]) {
    int n = 0;
    const char *s = tag;
    while (n < 6) {
        const char *e = s;
        while (*e && *e != ':' && *e != ',') e++;
        int l = (int)(e - s);
        if (l > 127) l = 127;
        memcpy(out[n], s, (size_t)l);
        out[n][l] = 0;
        n++;
        if (!*e) break;
        s = e + 1;
    }
    return n;
}
static void rtb_parse(HObj *o) {
    Rtb *r = o->rtb;
    const uint16_t *s = r->src;
    int font = 0;
    float scale = r->def_scale;
    uint8_t col[4];
    memcpy(col, r->def_col, 4);
    int chk = 0;
    float cx = 0, cy = 0;
    r->nel = 0;
    r->justify = 0;
    r->blen = 0;
    r->buf[0] = 0;
    r->lw = r->lh = 0;
    r->nl_pending = 0;
    r->nlines = 0;
    r->has_bg = 0;
    r->nl_flag = 0;
    memcpy(o->pos, r->opos, 12);
    while (s && *s) {
        if (*s == 0x3c) {
            const uint16_t *e = s + 1;
            while (*e && *e != 0x3e) e++;
            char tag[256];
            int n = 0;
            for (const uint16_t *q = s + 1; q < e && n < 255; q++) tag[n++] = (char)*q;
            tag[n] = 0;
            char a[6][128];
            int na = tag_args(tag, a);
            if (!strcasecmp(a[0], "font")) {
                if (na > 1) font = atoi(a[1]);
            } else if (!strcasecmp(a[0], "scale")) {
                if (na > 1) scale = strtof(a[1], NULL);
            } else if (!strcasecmp(a[0], "dim")) {
                if (na > 1) o->w = strtof(a[1], NULL);
                if (na > 2) o->h = strtof(a[2], NULL);
            } else if (!strcasecmp(a[0], "chkpos")) {
                chk = 1;
                cx = na > 1 ? strtof(a[1], NULL) : 0;
                cy = na > 2 ? strtof(a[2], NULL) : 0;
            } else if (!strcasecmp(a[0], "pos")) {
                if (na > 1) o->pos[0] = strtof(a[1], NULL);
                if (na > 2) o->pos[1] = strtof(a[2], NULL);
            } else if (!strcasecmp(a[0], "justify")) {
                if (!strcmp(a[1], "center"))
                    r->justify = 1;
                else if (!strcmp(a[1], "left"))
                    r->justify = 0;
                else if (!strcmp(a[1], "right"))
                    r->justify = 2;
                else
                    logf_("Unrecognized argument to justify: '%s'", a[1]);
            } else if (!strcasecmp(a[0], "rgba")) {
                for (int i = 0; i < 4; i++) col[i] = (uint8_t)atol(na > i + 1 ? a[i + 1] : "0");
            } else if (!strcasecmp(a[0], "bg_rgba")) {
                r->has_bg = 1;
                for (int i = 0; i < 4; i++) r->bg[i] = (uint8_t)atol(na > i + 1 ? a[i + 1] : "0");
            } else if (!strcasecmp(a[0], "image")) {
                if (a[1][0] == '#')
                    rtb_image(o, eagl_crc32_or0(a[1] + 1), 1, scale, col, chk, cx, cy);
                else
                    rtb_image(o, eagl_crc32_or0(a[1]), 0, scale, col, chk, cx, cy);
                chk = 0;
            } else if (!strcasecmp(a[0], "imageCRC")) {
                if (a[1][0] == '#')
                    rtb_image(o, (uint32_t)atol(a[1] + 1), 1, scale, col, chk, cx, cy);
                else
                    rtb_image(o, (uint32_t)atol(a[1]), 0, scale, col, chk, cx, cy);
                chk = 0;
            } else if (!strcasecmp(a[0], "nl")) {
                r->nl_pending = 1;
                r->nl_flag = 1;
            }
            s = *e ? e + 1 : e;
            continue;
        }
        rtb_char(o, *s, font, scale, col, chk, cx, cy);
        chk = 0;
        s++;
    }
    rtb_close_run(r); /* the end */
    r->nlines = 0;
    for (int i = 0; i < r->nel; i++) {
        if (i == 0) r->el[i].flags |= 1;
        if (r->el[i].flags & 1) r->nlines++;
    }
    r->nlines++;
    r->hgt = malloc((size_t)r->nlines * sizeof(float));
    r->wid = malloc((size_t)r->nlines * sizeof(float));
    r->first = malloc((size_t)r->nlines * sizeof(int));
    if (!r->hgt || !r->wid || !r->first) {
        r->nlines = 0;
        return;
    }
    r->hgt[0] = 20.0f;
    r->wid[0] = 0;
    r->first[0] = -1;
    int L = 0;
    for (int i = 0; i < r->nel; i++) {
        RElem *e = &r->el[i];
        if (e->flags & 1) {
            L++;
            r->hgt[L] = 0;
            r->wid[L] = 0;
            r->first[L] = i;
            if (r->center_all) e->just = 1;
        }
        if (r->hgt[L] < e->h) r->hgt[L] = e->h;
        if (e->type == 0) {
            float h;
            measure_run(r->fonts[e->font < r->nfont ? e->font : 0], e->scale, e->str, &e->w, &h);
            e->w *= 0.97f; /* _DAT_0040a9d4 */
            for (uint16_t *q = e->str; q && *q; q++)
                if (*q == 0xa0) *q = 0x20;
        }
        r->wid[L] += e->w;
    }
    if (r->nel) r->el[r->nel - 1].flags |= 0x80000000u;
}
static void rtb_set_text(HObj *o, const uint16_t *t) {
    Rtb *r = o->rtb;
    if (!r->inited) rtb_init(o);
    free(r->src);
    int n = wide_len(t);
    r->src = malloc((size_t)(n + 1) * 2);
    if (r->src) {
        memcpy(r->src, t, (size_t)n * 2);
        r->src[n] = 0;
    }
    rtb_clear(o);
    rtb_parse(o);
    r->scroll = 0;
    r->done = 0;
    r->done_t = 0;
}
static void rtb_restore(HObj *o) { /* the box's size from its record */
    Rtb *r = o->rtb;
    if (!r->inited) rtb_init(o);
    o->w = r->ow;
    o->h = r->oh;
}
static void rtb_scroll(Rtb *r, float dt) {
    if (r->delay == 0.0f) {
        if ((r->last_line == r->nlines - 1 && r->last_frac == 0.0f) || r->done) {
            r->done = 1;
            return;
        }
        float s = r->speed * dt, before = r->scroll;
        if ((r->scroll - (float)(int)r->scroll) + s <= 1.0f)
            r->scroll += s;
        else
            r->scroll += 1.0f;
        if ((int)before != (int)r->scroll) {
            r->scroll = (float)(int)r->scroll;
            r->delay = r->line_delay;
        }
    } else {
        r->delay -= dt / 59.94f;
        if (r->delay < 0.0f) r->delay = 0.0f;
    }
}
static void rtb_update(HObj *o, float dt) {
    Rtb *r = o->rtb;
    if (!r->inited) rtb_init(o);
    if (!r->scrolling)
        r->done = 1;
    else
        rtb_scroll(r, dt);
    if (r->done) r->done_t += dt / 59.94f;
    kids_update(o, dt);
}
static void rtb_draw(HObj *o, Aff parent) {
    Rtb *r = o->rtb;
    if (!r->nlines || !o->visible || !r->font_o) return;
    if (o->id == ID_TUT_BOX) g_rendering_tut_box = 1; /* (HeadsUpDisplay +0x14) */
    Aff m = aff_mul(local(o), parent);                /* the children draw under the box's matrix */
    HObj *fo = r->font_o, *io = r->img_o;
    int s0 = (int)r->scroll + 1, L = s0;
    float frac = r->scroll - (float)(int)r->scroll, keep = 1.0f - frac;
    float y = r->hgt[s0 - 1 < r->nlines ? s0 - 1 : 0] * keep + o->pos[1];
    float bottom = o->h + o->pos[1];
    while (L < r->nlines && y + r->hgt[L] < bottom) {
        set_visible(io, 0);
        fo->visible = 0;
        r->last_frac = frac;
        r->last_line = L;
        float x = o->pos[0];
        int fi = r->first[L];
        if (fi < 0) break;
        if (r->el[fi].just == 1)
            x += (o->w - r->wid[L]) * 0.5f;
        else if (r->el[fi].just == 2)
            x += o->w - r->wid[L];
        for (int k = fi; k < r->nel; k++) {
            RElem *e = &r->el[k];
            if (k > fi && (e->flags & 1)) break;
            set_visible(io, 0);
            fo->visible = 0;
            if (e->chk) x = e->cx;
            HObj *d = NULL;
            if (e->type == 0) {
                int n = 0;
                fo->text[0] = 0;
                for (const uint16_t *q = e->str; q && *q; q++) n = u8put(fo->text, sizeof(fo->text), n, *q);
                fo->visible = 1;
                fo->font = r->fonts[e->font < r->nfont ? e->font : 0];
                fo->w = e->w;
                fo->h = e->h;
                if (e->chk) x -= e->w;
                fo->pos[0] = x;
                fo->pos[1] = r->hgt[L] + y;
                fo->pos[2] = o->pos[2];
                fo->sx = fo->sy = e->scale;
                d = fo;
                x += e->w;
            } else if (io) {
                io->visible = 1;
                io->pos[0] = x;
                io->pos[1] = y;
                io->pos[2] = 1.0f;
                const HElem *im = e->flags & 2 ? image_map(e->img_crc) : e->img;
                if (im) {
                    io->img = im;
                    memcpy(io->col, e->col, 4);
                    io->sx = io->sy = e->scale;
                    io->w = e->w;
                    io->h = e->h;
                    d = io;
                }
                x += e->w;
            } else
                x += e->w;
            if (d) {
                uint8_t c[4];
                memcpy(c, e->col, 4);
                if (r->alpha < 0) {
                    if (L == s0) c[3] = (uint8_t)(int)((float)e->col[3] * keep); /* the line scrolling out fades */
                    if (e->type == 1) c[3] = 0xff;
                } else {
                    if (r->col_box) memcpy(c, o->col, 3); /* +0x110: the box's colour (+0xb0) */
                    c[3] = (uint8_t)r->alpha;
                }
                memcpy(d->col, c, 4); /* (the base colour only) */
                /* then. The image sprite is an ANIMSPRITE: its draw uses the keyed colour, position,
                 * scale and rotation its update made, when a key ran (+0x139). The skill icons' sprite
                 * (KillIcon0's 0x3c164324) has three keys on KillIcon0's 3 .. 0 counter: the new icon starts at
                 * alpha 0 and scale 0.6, fades in over 20 v-blanks and grows to 0.666 over 60 */
                obj_draw(d, m);
            }
            if (e->flags & 0x80000000u) break;
        }
        y += r->hgt[L];
        L++;
    }
    fo->visible = 0;
    set_visible(r->img_o, 0);
    base_draw(o, parent); /* the background */
}

/* the fading kind */
static void rtb_fade_new(HObj *o, const Viv *lv, const uint8_t *p) {
    rtb_new(o, lv, p);
    Rtb *r = o->rtb;
    if (!r) return;
    r->fade = 1;
    r->ft = 0.0f;
    r->fin = read_float(p + 0x1d8);
    r->in = 0;
    r->fhold = read_float(p + 0x1d4);
    if (r->fhold < 0.0f) r->fhold = 3.4028234663852886e38f;
    r->hold = 0;
    r->fout = read_float(p + 0x1dc);
    r->out = 0;
    o->visible = 0; /* (+0x104) */
    r->next_id = rd32(p + 0x1d0);
    r->ftext[0] = 0;
    r->col_box = 1;
    r->counter = 0;
}
static int rtb_is_fade(const HObj *o) {
    return o->rtb && o->rtb->fade;
}
static void rtb_fade_bind(HObj *o) {
    bind_crc(o->id, V_I, &o->rtb->counter);
}
static void rtb_fade_text(HObj *o, const uint16_t *t);
static void obj_set_text(HObj *o, const uint16_t *t) {
    if (o->cls == C_RICHTEXTBOX && o->rtb) {
        if (o->rtb->fade)
            rtb_fade_text(o, t);
        else
            rtb_set_text(o, t);
    }
}
static void rtb_fade_text(HObj *o, const uint16_t *t) {
    Rtb *r = o->rtb;
    r->counter = 3;
    if ((r->in || r->out || r->hold) && r->next_id) { /* the text shown so far moves down to the next box */
        HObj *n = obj_find(r->next_id);
        if (n) obj_set_text(n, r->ftext);
    }
    int k = 0;
    for (; t && t[k] && k < 69; k++) r->ftext[k] = t[k];
    r->ftext[k] = 0; /* (wcscpy) */
    r->in = 1;
    r->out = 0;
    r->hold = 0;
    r->ft = r->fin;
    o->visible = 1;
    rtb_set_text(o, t);
}
static void rtb_fade_update(HObj *o, float dt) {
    Rtb *r = o->rtb;
    if (r->counter != 0) r->counter--;
    if (!r->inited) rtb_init(o); /* (+0x114 / +0x11c found once) */
    r->scrolling = 0;
    r->scroll = 0.0f;
    r->delay = 5.0f;
    int a = o->col[3]; /* +0xb3 */
    if (r->in) {
        r->ft = r->ft - dt;
        if (r->ft < 0.0f) {
            r->alpha = a;
            r->in = 0;
            r->hold = 1;
            r->ft = r->fhold;
        } else
            r->alpha = (int)((float)a - ((float)(int)r->ft / r->fin) * (float)a);
    } else if (r->hold) {
        r->ft = r->ft - dt;
        if (r->ft < 0.0f) {
            r->ft = r->fout;
            r->hold = 0;
            r->out = 1;
        } else
            r->alpha = a;
    } else if (r->out) {
        r->ft = r->ft - dt;
        if (r->ft < 0.0f) {
            r->alpha = 0;
            r->out = 0;
            o->visible = 0;
        }
        else
            r->alpha = (int)((float)a / r->fout * r->ft);
    } else {
        r->ft = 0.0f;
        r->alpha = 0;
    }
    kids_update(o, dt);
}
/* the HUD's "Command" message (each object's): the object whose id is its [0]:
 * [1] shown, [2] hidden, [3] a text (widened, at most 10000 characters) through */
void eagl_hud_command(uint32_t id, int show, int hide, const char *text) {
    HObj *o = obj_find(id);
    if (!o) return;
    if (show) o->visible = 1;
    if (hide) o->visible = 0; /* (the fading kind's sets it too) */
    if (text) {
        int n = (int)strlen(text);
        if (n > 10000) return;
        uint16_t *w = malloc((size_t)(n + 1) * 2);
        if (!w) return;
        for (int i = 0; i < n; i++) w[i] = (uint8_t)text[i];
        w[n] = 0;
        obj_set_text(o, w);
        free(w);
    }
}
void eagl_hud_command_name(const char *id, int show, int hide, const char *text) {
    eagl_hud_command(eagl_crc32_or0(id), show, hide, text);
}

/* ------------------------------------------------------------------------------------------------ in-game messages */
/* INGAMEMESSAGE: four task slots (+0x1fc, 0x10 each: kind, id, the time, the order);
 * kind 1 a text key in the briefing box for 180 steps (objective / hint prompts), kind 2 an
 * InGameMessage object's definition with its box style, icon, voice, EQ and comm ring. */
#define IGM_MAX 128
/* map */
static EaglHudIgmDef g_igm_def[IGM_MAX];
static int g_nigm_def;
typedef struct {
    int kind;
    uint32_t id;
    float t;
    uint32_t seq;
} IgmTask;
typedef struct Igm {
    int inited; /* +0x1ad */
    /* +0x118.., +0x12c, +0x134, +0x138, +0x114, +0x148, +0x130 */
    HObj *eq[4], *head, *brief, *hint, *geq, *ring, *box;
    uint8_t hint_bg[4], brief_bg[4]; /* +0x1f0 / +0x1f4 */
    int state, cnt;                  /* +0x14c, +0x150 */
    EaglHudIgmDef *cur;              /* +0x158 */
    float t;                         /* +0x1a8 */
    int lip_wait;                    /* +0x1b0 */
    uint32_t voice;                  /* +0x1b4 */
    /* +0x1fc, +0x1f8 */
    IgmTask task[4];
    uint32_t seq;
    float text_t; /* +0x1e8 */
} Igm;
static const char *const IGM_ICON[4] = { "Goldfinger", "Scaramanga", "PussyGalore", "Informant" };
static int g_igm_nicon; /* +0x15c: the names the record lists (info +0xb8) */
static HObj *igm_obj(void) {
    HObj *o = obj_find(eagl_crc32("InGameMessage"));
    return o && o->igm ? o : NULL;
}
static void igm_show_all(Igm *g, int v) {
    for (int i = 0; i < 4; i++) set_visible(g->eq[i], v);
    set_visible(g->head, v);
    set_visible(g->box, v);
    set_visible(g->ring, v);
    set_visible(g->geq, v);
}
static void ring_scale(Igm *g, float s) {
    if (g->ring) {
        g->ring->sx = s;
        g->ring->sy = s;
    }
}
static void igm_new(HObj *o, const uint8_t *p) {
    Igm *g = calloc(1, sizeof(*g));
    if (!g) return;
    o->igm = g;
    memset(g->hint_bg, 0, 3);
    g->hint_bg[3] = 0xff;
    memset(g->brief_bg, 0, 3);
    g->brief_bg[3] = 0xff;
    /* the talking heads' names */
    char list[0x101];
    memcpy(list, p + 0xb8, 0x100);
    list[0x100] = 0;
    g_igm_nicon = 0;
    char *save = NULL;
    for (char *t = strtok_r(list, ",", &save); t; t = strtok_r(NULL, ",", &save)) g_igm_nicon++;
}
static void igm_first(Igm *g) {
    for (int i = 0; i < 4; i++) {
        char n[16];
        snprintf(n, sizeof(n), "EqBar%d", i);
        g->eq[i] = obj_find(eagl_crc32_or0(n));
        set_visible(g->eq[i], 0);
    }
    HObj *hb = obj_find(eagl_crc32("IGMRichText_HintBG")), *bb = obj_find(eagl_crc32("IGMRichText_BriefingBG"));
    if (hb) memcpy(g->hint_bg, hb->col, 4);
    if (bb) memcpy(g->brief_bg, bb->col, 4);
    g->head = obj_find(eagl_crc32("TalkingHeadPlaceholder"));
    set_visible(g->head, 0);
    g->brief = obj_find(eagl_crc32("IGMRichText_Briefing"));
    set_visible(g->brief, 0);
    g->hint = obj_find(eagl_crc32("IGMRichText_Hint"));
    set_visible(g->hint, 0);
    g->geq = obj_find(eagl_crc32("GraphicEQ"));
    set_visible(g->geq, 0);
    g->ring = obj_find(eagl_crc32("CommRing"));
    set_visible(g->ring, 0);
    if (g->brief && !g->brief->rtb) g->brief = NULL;
    if (g->hint && !g->hint->rtb) g->hint = NULL;
    g->inited = 1;
}
static void igm_add(Igm *g, int kind, uint32_t id, float t) {
    if (g->cur && g->cur->id == id) return;
    int k = -1;
    for (int i = 0; i < 4; i++)
        if (!g->task[i].kind) k = i; /* (the last free slot) */
    if (k < 0) {
        logf_("All InGameMessage task slots full!");
        return;
    }
    g->task[k] = (IgmTask){ kind, id, t, g->seq };
}
static void igm_state(Igm *g, int st) {
    switch (st) {
        case 0:
            igm_show_all(g, 0);
            g->voice = 0;
            break;
        case 1:
        case 3:
            igm_show_all(g, 0);
            g->cnt = 0;
            set_visible(g->ring, 1);
            ring_scale(g, st == 1 ? 0.0f : 1.0f);
            break;
        case 2: {
            EaglHudIgmDef *d = g->cur;
            if (d->sound && d->sound != eagl_crc32("none") && g_host.play) {
                g->voice = g_host.play(d->sound);
                if (g->voice && g_host.mix_set) g_host.mix_set(eagl_crc32("HUD_Dialog_Mix"), 0);
            }
            g->lip_wait = 2;
            igm_show_all(g, 1);
            if (!d->eq)
                for (int i = 0; i < 4; i++) set_visible(g->eq[i], 0);
            set_visible(g->head, 0);
            if (d->icon) {
                const HElem *e = d->icon <= (uint32_t)g_igm_nicon && d->icon <= 4
                                     ? elem_find(eagl_crc32_or0(IGM_ICON[d->icon - 1]))
                                     : NULL;
                if (e && g->head) {
                    g->head->img = e;
                    set_visible(g->head, 1);
                } else if (!e)
                    logf_("igm: icon %u has no sprite (the original reads past its 4 names)", (unsigned)d->icon);
            }
            break;
        }
        case 4:
            igm_show_all(g, 0);
            set_visible(g->box, 1);
            g->cnt = 180;
            break;
        default: return;
    }
    g->state = st;
    g->t = 0;
}
static void igm_open(HObj *o, Igm *g, int slot) {
    IgmTask tk = g->task[slot];
    g->task[slot].kind = 0;
    if (tk.kind == 1) { /* a text key */
        if (!g->brief) return;
        const uint16_t *t = text_get(tk.id);
        g->box = g->brief;
        g->text_t = tk.t;
        static const uint16_t NF[] = { '_', 'N', 'o', 't', 'F', 'o', 'u', 'n', 'd', 0 };
        if (!t) t = text_get(eagl_crc32("_NotFound"));
        if (!t) t = NF;
        g->box->rtb->center_all = 1;
        rtb_set_text(g->box, t);
        g->box->rtb->center_all = 0;
        g->box->rtb->scrolling = 0;
        g->box->rtb->scroll = 0;
        g->box->rtb->delay = 5.0f;
        igm_show_all(g, 0);
        set_visible(g->box, 1);
        g->cnt = 180;
        g->state = 4;
        g->t = 0;
        logf_("igm: text #%08x for 180 steps", (unsigned)tk.id);
        return;
    }
    if (tk.kind != 2) return;
    EaglHudIgmDef *d = NULL;
    for (int i = 0; i < g_nigm_def; i++)
        if (g_igm_def[i].id == tk.id) d = &g_igm_def[i];
    if (!d) {
        logf_("Failed to find in-game-message CRC=0x%08x", (unsigned)tk.id);
        return;
    }
    g->cur = d;
    HObj *bg = NULL;
    const uint8_t *bgc = NULL;
    if (d->style == 0) {
        g->box = g->brief;
        bg = obj_find(eagl_crc32("IGMRichText_BriefingBG"));
        bgc = g->brief_bg;
    } else {
        g->box = g->hint;
        if (d->style == 1) {
            bg = obj_find(eagl_crc32("IGMRichText_HintBG"));
            bgc = g->hint_bg;
        }
    }
    if (!g->box) return;
    rtb_restore(g->box);
    igm_show_all(g, 1);
    if (d->pause) logf_("igm: #%08x pauses the game (not ported; no campaign message does)", (unsigned)d->id);
    const uint16_t *t = text_get(d->text);
    if (t) {
        rtb_set_text(g->box, t);
        Rtb *r = g->box->rtb;
        r->scrolling = d->scroll;
        r->scroll = 0;
        r->delay = d->init_delay;
    } else {
        const uint16_t *nf = text_get(eagl_crc32("_NotFound"));
        static const uint16_t NF[] = { '_', 'N', 'o', 't', 'F', 'o', 'u', 'n', 'd', 0 };
        rtb_set_text(g->box, nf ? nf : NF);
    }
    if (bg) {
        memcpy(bg->col, g->box->rtb->has_bg ? g->box->rtb->bg : bgc, 4);
        memcpy(bg->pos, g->box->pos, 12);
        bg->w = g->box->w;
        bg->h = g->box->h;
    }
    logf_("igm: #%08x (text #%08x, style %u, icon %u, voice #%08x%s%s)", (unsigned)d->id, (unsigned)d->text,
          (unsigned)d->style, (unsigned)d->icon, (unsigned)d->sound, d->ring ? ", ring" : "",
          d->scroll ? ", scrolling" : "");
    if (!d->ring) {
        igm_state(g, 2);
        set_visible(g->ring, 0);
        return;
    }
    igm_state(g, 1);
}
static void igm_next(HObj *o, Igm *g) { /* definitions first, then texts; the oldest */
    int best = -1;
    for (int pass = 2; pass >= 1 && best < 0; pass--)
        for (int i = 0; i < 4; i++)
            if (g->task[i].kind == pass && (best < 0 || g->task[i].seq < g->task[best].seq)) best = i;
    if (best >= 0) igm_open(o, g, best);
}
static const char *const ACTION[20] = {
    "Shoot",       "Reload",   "Grenade", "Action", "ActionL",   "ActionR", "ActivateScope",
    "ActivateEye", "Move",     "Strafe",  "Turn",   "AimUpDown", "Shield",  "MRI",
    "Hack",        "EyeThrow", "Crouch",  "Melee",  "Accept",    "Cancel"
};
static void igm_close(Igm *g) {
    g->cur->closing = 0;
    if (!g->cur->ring) {
        igm_show_all(g, 0);
        g->voice = 0;
        g->state = 0;
    } else {
        igm_show_all(g, 0);
        g->cnt = 0;
        set_visible(g->ring, 1);
        ring_scale(g, 1.0f);
        g->state = 3;
    }
    g->t = 0;
    g->cur = NULL;
    g->cnt = 0;
}
static void igm_lipsync(Igm *g) { /* per HUD step from the voice's loudest sample */
    if (!g->voice || g->lip_wait || !g_host.peak) return;
    float v = g_host.peak(g->voice);
    if (!(v > 13000.0f)) return;
    v *= 3.7037036e-05f;
    if (v > 1.0f) v = 1.0f;
    for (int i = 0, a = 2, b = -2; i < 4; i++, a--, b++) {
        if (!g->eq[i]) continue;
        int k = a <= b ? b : a;
        uint32_t r = g_host.rand ? g_host.rand(g_host.rand_ctx) : 0;
        float rr = (v - v * 0.25f) * (float)(int32_t)(r & 0x7fffffffu) * 4.656612873e-10f + v * 0.25f;
        float val = ((1.0f - (float)k * 0.5f) * 0.6f + 0.4f) * rr;
        if (val > g->eq[i]->f[0]) g->eq[i]->f[5] = val;
    }
}
static void igm_update(HObj *o, float dt) {
    Igm *g = o->igm;
    g->seq++;
    g->t += dt / 59.94f;
    if (!g->inited) igm_first(g);
    if (g->state == 0) igm_next(o, g);
    if (g->lip_wait && --g->lip_wait == 0 && g->voice) logf_("igm: voice #%08x lip sync on", (unsigned)g->voice);
    if (g->voice && g_host.playing && !g_host.playing(g->voice)) { /* the voice's end */
        g->voice = 0;
        if (g_host.mix_clear) g_host.mix_clear(eagl_crc32("HUD_Dialog_Mix"), 0);
    }
    igm_lipsync(g);
    switch (g->state) {
        case 0: return;
        case 1:
            g->cnt++;
            ring_scale(g, (float)g->cnt * 0.1f);
            if (g->cnt == 10) {
                igm_state(g, 2);
                g->cnt = 0;
                kids_update(o, dt);
                return;
            }
            break;
        case 2: {
            EaglHudIgmDef *d = g->cur;
            int close = 0;
            if (d->closing)
                close = 1;
            else if (!d->dismiss) {
                Rtb *r = g->box ? g->box->rtb : NULL;
                if (d->min_time != 0.0f && r && r->done && r->done_t > 3.0f) close = 1;
            } else if (!g->voice) {
                for (int a = 0; a < 20; a++)
                    if ((d->hotkeys >> a & 1) && g_host.pressed && g_host.pressed(a)) {
                        if (g_host.post) g_host.post(eagl_crc32_or0(ACTION[a])); /* the action's message */
                        close = 1;
                    }
            }
            if (close && !g->voice) igm_close(g);
            if (g->ring) g->ring->rot += 0.1f; /* +0x4c + */
            break;
        }
        case 3:
            g->cnt++;
            ring_scale(g, 1.0f - (float)g->cnt * 0.1f);
            if (g->cnt == 10) {
                igm_show_all(g, 0);
                g->cnt = 0;
                g->voice = 0;
                g->state = 0;
                g->t = 0;
            }
            break;
        case 4:
            if (--g->cnt == 0) {
                igm_show_all(g, 0);
                g->voice = 0;
                g->state = 0;
                g->t = 0;
            }
            break;
    }
    kids_update(o, dt);
}
/* the posts and the definitions */
int eagl_hud_igm_define(const EaglHudIgmDef *d) {
    for (int i = 0; i < g_nigm_def; i++)
        if (g_igm_def[i].id == d->id) {
            logf_("ERROR: Duplicate key name found in in-game messages! Ignoring...");
            return 0;
        }
    if (g_nigm_def < IGM_MAX) g_igm_def[g_nigm_def++] = *d;
    return 1;
}
void eagl_hud_igm_reset(void) {
    g_nigm_def = 0;
}
void eagl_hud_igm_activate(uint32_t id) { /* the definition's MessageName */
    for (int i = 0; i < g_nigm_def; i++)
        if (g_igm_def[i].id == id) g_igm_def[i].closing = 0;
    HObj *o = igm_obj();
    if (o) igm_add(o->igm, 2, id, 0.0f);
}
void eagl_hud_igm_deactivate(uint32_t id) { /* DeActivateMessageName */
    for (int i = 0; i < g_nigm_def; i++)
        if (g_igm_def[i].id == id) g_igm_def[i].closing = 1;
    HObj *o = igm_obj();
    if (!o) return;
    Igm *g = o->igm;
    if (g->cur && g->cur->id == id) return;
    for (int i = 0; i < 4; i++)
        if (g->task[i].kind && g->task[i].id == id) g->task[i].kind = 0;
}
void eagl_hud_igm_text(uint32_t key, float secs) {
    HObj *o = igm_obj();
    if (o) igm_add(o->igm, 1, key, secs);
}
static int igm_active(const HObj *o) {
    return o->igm && o->igm->state != 0;
} /* drawn with a message */

/* ------------------------------------------------------------------------------------------------ messages */
void eagl_hud_damage_hit(const float att[3], float damage) { /* "DamageHit" -> DAMAGEDIRECTIONMANAGER */
    for (int i = 0; i < g_nobj; i++) {
        HObj *m = g_obj[i];
        if (m->cls != C_DDMANAGER || m->nlist[0] < 2) continue;
        int np = m->nlist[0] / 2, pick = -1;
        for (int p = 0; p < np; p++)
            if (0.0f >= m->list[0][p * 2]->f[1]) {
                pick = p;
                break;
            }
        if (pick < 0) {
            float best = 100000.0f;
            for (int p = 0; p < np; p++)
                if (m->list[0][p * 2]->f[1] < best) {
                    best = m->list[0][p * 2]->f[1];
                    pick = p;
                }
        }
        if (pick < 0) continue;
        for (int h = 0; h < 2; h++) {
            HObj *d = m->list[0][pick * 2 + h];
            float s = damage > 2.5f ? 2.5f : damage;
            d->f[1] = d->f[2];
            d->f[0] = s * 0.4f;
            d->f[8] = att[0];
            d->f[9] = att[1];
            d->f[10] = att[2];
            d->visible = 1;
        }
    }
}
void eagl_hud_set_player(const EaglHudPlayer *p) {
    g_pl = *p;
}

/* ------------------------------------------------------------------------------------------------ the subtitles */
/* HeadsUpDisplay +0x7c .., shown with the profile's subtitle option
 * (profile +0x3c bit 0, settings record +0x40: the front end's "subtitles"; eagl_hud_set_subtitle_option). A text table
 * entry keyed by the sound's alias holds one or more segments "<start,duration>line|line..." (seconds). */
static struct {
    /* +0x80 the text, +0x7c the '<' count, +0x484 their offsets, +0x4c4 */
    uint16_t buf[514];
    int nseg, seg[16], cur;
    float start, dur; /* +0x8cc / +0x8d0 */
    /* +0x4cc (0x100 bytes each), +0x8d4 */
    uint16_t line[4][128];
    int nline;
} g_sub;
static int g_sub_on = 1;
void eagl_hud_set_subtitle_option(int on) {
    g_sub_on = on != 0;
} /* the profile's (eagl_profile.h PRF_FLAGS bit 0) */
/* the text of the alias's key; its '<' positions; the segment index -1 (the next step takes the first) */
void eagl_hud_subtitle(uint32_t alias) {
    if (!g_sub_on) return;
    const uint16_t *t = text_get(alias);
    if (!t) return;
    int i = 0;
    g_sub.nseg = 0;
    for (; t[i] && i < 513; i++) {
        if (t[i] == '<' && g_sub.nseg < 16) g_sub.seg[g_sub.nseg++] = i;
        g_sub.buf[i] = t[i];
    }
    g_sub.buf[i] = 0;
    g_sub.cur = -1;
    logf_("hud: subtitle #%08x (%d segments)", (unsigned)alias, g_sub.nseg);
}
/* "<start,duration>" (both only when sscanf reads two), then up to four lines split at '|' */
static void sub_parse(const uint16_t *p) {
    if (!p || p[0] != '<') {
        logf_("hud: Invalid subtitle text. Missing opening '<' for markup info");
        return;
    }
    const uint16_t *q = p;
    while (*q != '>') {
        if (!*q) {
            logf_("hud: Invalid subtitle text. Missing opening '<' for markup info");
            return;
        }
        q++;
    }
    /* the wide characters narrowed */
    char nb[128];
    int n = (int)(q - p) - 1;
    if (n > 127) n = 127;
    for (int k = 0; k < n; k++) nb[k] = (char)p[1 + k];
    nb[n < 0 ? 0 : n] = 0;
    float a, b;
    if (sscanf(nb, "%f,%f", &a, &b) == 2) {
        g_sub.dur = b;
        g_sub.start = a;
    }
    const uint16_t *src = NULL;
    int len = 0, last = 0;
    g_sub.nline = 0;
    for (const uint16_t *c = q + 1; *c; c++) {
        int flush = 0;
        if (c[1] == 0) {
            last = 1;
            len++;
            flush = 1;
        } else if (last) {
            len++;
            flush = 1;
        } else if (*c == '|')
            flush = 1;
        else {
            if (!src) src = c;
            len++;
        }
        if (!flush) continue;
        uint16_t *d = g_sub.line[g_sub.nline];
        int k = 0;
        for (; src && k < len && k < 127 && src[k]; k++) d[k] = src[k]; /* wcsncpy */
        d[k] = 0;
        src = NULL;
        if (++g_sub.nline > 3) return;
        len = 0;
    }
}
/* the start delay, then the duration count down (seconds: the step / 59.94); at its end, or with no
 * segment yet, the next segment (cut at the following '<' while it is parsed); after the last, nothing */
static void sub_step(float vb) {
    if (!g_sub_on || !g_sub.nseg) return;
    float dt = vb / 59.94f;
    int adv = 0;
    if (g_sub.dur != 0.0f) {
        if (g_sub.start != 0.0f) {
            g_sub.start -= dt;
            if (0.0f < g_sub.start) return;
            g_sub.start = 0;
        }
        g_sub.dur -= dt;
        if (g_sub.dur <= 0.0f) {
            g_sub.dur = 0;
            adv = 1;
        }
    }
    if (g_sub.cur != -1 && !adv) return;
    if (g_sub.nseg <= ++g_sub.cur) {
        g_sub.nseg = 0;
        return;
    }
    int more = g_sub.cur != g_sub.nseg - 1;
    if (more) g_sub.buf[g_sub.seg[g_sub.cur + 1]] = 0;
    sub_parse(g_sub.buf + g_sub.seg[g_sub.cur]);
    if (more) g_sub.buf[g_sub.seg[g_sub.cur + 1]] = '<';
}
/* after the HUD's objects: the "Subtitle" object (a FONT) drawn once per line, each 1.1 x the line's height
 * below the last (at the font's own scale), while the duration runs and the start delay is over; then its text
 * is emptied and its position restored, and the draw manager flushed */
static void sub_draw(void) {
    if (!g_sub_on || !g_subtitle || g_sub.dur == 0.0f || g_sub.start != 0.0f) return;
    HObj *o = g_subtitle;
    float p0[3];
    memcpy(p0, o->pos, 12);
    float p[3];
    memcpy(p, p0, 12);
    for (int i = 0; i < g_sub.nline; i++) {
        int k = 0;
        o->text[0] = 0;
        for (const uint16_t *c = g_sub.line[i]; *c; c++) k = u8put(o->text, sizeof(o->text), k, *c);
        memcpy(o->pos, p, 12);
        obj_update(o, 0.0f);
        obj_draw(o, IDENT);
        float w = 0, h = 0;
        measure_w(o->font, 1.0f, g_sub.line[i], wide_len(g_sub.line[i]), &w, &h);
        p[1] += h * 1.1f;
    }
    o->text[0] = 0;
    memcpy(o->pos, p0, 12);
    obj_update(o, 0.0f);
    dm_flush();
}

/* ------------------------------------------------------------------------------------------------ CSABOX
 * The context-sensitive action box (update, draw, messages):
 * the prompts the player's post-physics pass sends each step (ShowCSABox with a record, else HideCSABox). Its
 * children by name on the first update: CSATextBox (a RICHTEXTBOX), CSATextBelowBox (a FONT), buttonL /
 * buttonR / csa_action_buttonC, the four ItemWorldObBracket corners and CSAIconFrame (its width kept, +0x154). The
 * record's info +0xb8 lists the weapon icons' names (",", their CRCs at +0x148). Its world-object brackets need +0x14c,
 * which nothing sets: they are only ever hidden. Its fadeIn / fadeOut animations (+0x110) have no records. */
typedef struct {
    HObj *o, *text, *below, *bl, *br, *bc, *frame, *brk[4];
    int inited, state, cnt, last, shown; /* +0x150, +0x138 (1 icon, 2 text), +0x13c, +0x140, +0x158 */
    float frame_w;                       /* +0x154 */
    /* +0x164, +0x15c */
    uint32_t icon;
    uint16_t txt[256];
    /* +0x148 / +0x144 */
    uint32_t names[32];
    int nnames;
} Csa;
static Csa g_csa;
static void csa_init(HObj *o) { /* (and the names from the constructor) */
    Csa *c = &g_csa;
    if (c->o != o) {
        memset(c, 0, sizeof(*c));
        c->o = o;
    }
    c->text = obj_find(eagl_crc32("CSATextBox"));
    c->below = obj_find(eagl_crc32("CSATextBelowBox"));
    c->bl = obj_find(eagl_crc32("buttonL"));
    c->br = obj_find(eagl_crc32("buttonR"));
    c->bc = obj_find(eagl_crc32("csa_action_buttonC"));
    static const char *const BR[4] = { "ItemWorldObBracketUL", "ItemWorldObBracketUR", "ItemWorldObBracketBL",
                                       "ItemWorldObBracketBR" };
    for (int k = 0; k < 4; k++) c->brk[k] = obj_find(eagl_crc32_or0(BR[k]));
    c->frame = obj_find(eagl_crc32("CSAIconFrame"));
    c->frame_w = c->frame ? c->frame->w : 0.0f;
    c->nnames = 0;
    if (o->info && o->isz > 0xb8) {
        const char *l = (const char *)o->info + 0xb8;
        char b[256];
        size_t n = strnlen(l, o->isz - 0xb8);
        if (n > 255) n = 255;
        memcpy(b, l, n);
        b[n] = 0;
        for (char *t = b, *e; t && *t && c->nnames < 32; t = e) {
            e = strchr(t, ',');
            if (e) *e++ = 0;
            c->names[c->nnames++] = eagl_crc32_or0(t);
        }
    }
    c->inited = 1;
}
static void csa_update(HObj *o, float dt) {
    Csa *c = &g_csa;
    if (!c->inited || c->o != o) csa_init(o);
    c->cnt++;
    if (2 < c->cnt - c->last) c->state = 0;
    kids_update(o, dt);
}
static int csa_drawn(const HObj *o) {
    Csa *c = &g_csa;
    for (int k = 0; k < 4; k++) set_visible(c->brk[k], 0); /* (+0x14c is never set: the brackets stay hidden) */
    if (c->o != o || !c->shown) return 0;
    HObj *im = obj_find(eagl_crc32("InGameMessage")); /* not over a hint box (TextBoxStyle 1) */
    if (im && im->igm && im->igm->state != 0 && im->igm->cur && im->igm->cur->style == 1) return 0;
    return 1;
}
static void csa_icons(Csa *c, uint32_t id) {
    for (int i = 0; i < c->nnames; i++) set_visible(obj_find(c->names[i]), c->names[i] == id);
}
static int wcmp16(const uint16_t *a, const uint16_t *b) {
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a != *b;
}
static int wlen16(const uint16_t *a) {
    int n = 0;
    while (a && a[n]) n++;
    return n;
}
static void csa_button(HObj *b, int on, const char *action) {
    if (!b) return;
    set_visible(b, on);
    const HElem *e = image_map(eagl_crc32_or0(action));
    if (e) b->img = e;
}
/* ShowCSABox: rec {+0 the text, +8 the icon (0: the text box), +0x14 the buttons (1 ActionL, 2 ActionR,
 * 4 Action)}; the same kind and icon / text as shown is not applied again */
void eagl_hud_csa_show(const uint16_t *text, uint32_t icon, uint32_t flags) {
    Csa *c = &g_csa;
    if (!c->o) return;
    if (!c->inited) csa_init(c->o);
    c->last = c->cnt;
    int kind = (icon == 0) + 1;
    if (c->state == kind) {
        if (kind == 1 ? c->icon == icon : !wcmp16(text ? text : (const uint16_t *)L"", c->txt)) return;
    }
    int n = 0;
    if (text)
        for (; text[n] && n < 255; n++) c->txt[n] = text[n];
    c->txt[n] = 0;
    c->icon = icon;
    csa_icons(c, 0);
    set_visible(c->text, 0);
    if (c->below) c->below->text[0] = 0;
    if (kind == 1) {
        if (c->frame) c->frame->w = c->frame_w;
        csa_icons(c, icon);
        if (text && c->below) {
            int k = 0;
            c->below->text[0] = 0;
            for (const uint16_t *q = text; *q; q++) k = u8put(c->below->text, sizeof(c->below->text), k, *q);
        }
    } else {
        const uint16_t *t = text ? text : text_get(eagl_crc32("_NotFound"));
        int chars = 0, tag = 0; /* the characters outside <...> */
        for (const uint16_t *q = t; q && *q; q++) {
            if (tag) {
                if (*q == '>') tag = 0;
            } else if (*q == '<')
                tag = 1;
            else if (*q != '>')
                chars++;
        }
        float w = (float)chars * 13.0f;
        if (c->frame) c->frame->w = w;
        if (c->text) {
            c->text->w = w;
            if (c->text->rtb) {
                c->text->rtb->center_all = 1; /* +0x3a1 */
                if (t) rtb_set_text(c->text, t);
                c->text->rtb->scrolling = 0;
                c->text->rtb->scroll = 0;
                c->text->rtb->delay = 5.0f;
            }
            set_visible(c->text, 1);
        }
    }
    c->shown = 1;
    csa_button(c->bl, flags & 1, "ActionL");
    csa_button(c->br, flags >> 1 & 1, "ActionR");
    csa_button(c->bc, flags >> 2 & 1, "Action");
    c->state = kind;
    logf_("hud: ShowCSABox (%s, icon %08x, buttons %u, %d characters)", kind == 1 ? "icon" : "text", (unsigned)icon,
          (unsigned)flags, wlen16(c->txt));
}
void eagl_hud_csa_show_key(uint32_t key, uint32_t icon, uint32_t flags) {
    eagl_hud_csa_show(key ? text_get(key) : NULL, icon, flags);
}
void eagl_hud_csa_hide(void) { /* HideCSABox */
    Csa *c = &g_csa;
    if (c->shown) logf_("hud: HideCSABox");
    c->state = 0;
    c->shown = 0;
}

/* ------------------------------------------------------------------------------------------------ the HUD's step */
void eagl_hud_update(float vb) {
    if (!g_nobj) return;
    rest_run(); /* (the last draw's end) */
    if (!g_subtitle) g_subtitle = obj_find(eagl_crc32("Subtitle"));
    if (!g_letter_bot && (g_letter_bot = obj_find(eagl_crc32("LetterboxBottom"))) != NULL) { /* to group 1 */
        list_remove(g_top[0], &g_ntop[0], g_letter_bot);
        push(&g_top[1], &g_ntop[1], &g_captop[1], g_letter_bot);
    }
    if (!g_letter_top && (g_letter_top = obj_find(eagl_crc32("LetterboxTop"))) != NULL) {
        list_remove(g_top[0], &g_ntop[0], g_letter_top);
        push(&g_top[1], &g_ntop[1], &g_captop[1], g_letter_top);
    }
    sub_step(vb);
    if (g_letter_top && g_letter_bot) {
        if (g_letter_target == 0.0f && g_letter_cur == 0.0f)
            g_letter_top->visible = g_letter_bot->visible = 0;
        else {
            g_letter_top->visible = g_letter_bot->visible = 1;
            if (g_letter_target <= g_letter_cur) {
                g_letter_cur -= vb * 0.03f;
                if (g_letter_cur < g_letter_target) g_letter_cur = g_letter_target;
            } else {
                g_letter_cur += vb * 0.03f;
                if (g_letter_cur > g_letter_target) g_letter_cur = g_letter_target;
            }
            g_letter_top->pos[1] = -60.0f - (1.0f - g_letter_cur) * 60.0f;
            g_letter_bot->pos[1] = ((1.0f - g_letter_cur) + 1.0f) * 60.0f;
        }
    }
    g_ally_under_aim = g_pl.target == 1; /* +0x950 / +0x954 */
    g_enemy_under_aim = g_pl.target == 2;
    for (int i = 0; i < g_nxhair; i++) {
        g_xhair[i]->f[5] = g_pl.spread;
        g_xhair[i]->f[6] = g_pl.draw_distance;
    }
    /* ("crosshair_fire_start" / "_end" go out as PlayAnimation when the spread leaves / returns to the tuning's
     * Accuracy by 0.01: no HUD object has an animation of those names) */
    for (int g = 0; g < 2; g++)
        for (int i = 0; i < g_ntop[g]; i++) obj_update(g_top[g][i], vb);
    g_rendering_tut_box = 0;
}
static uint8_t g_hud_on = 1; /* (eagl_hud.h) */
int eagl_hud_on(void) {
    return g_hud_on;
}
void eagl_hud_letterbox(int on) {
    g_group_hidden[0] = on != 0;
    g_letter_target = on ? 1.0f : 0.0f;
}
void eagl_hud_set_on(int on) {
    g_hud_on = on ? 1 : 0;
}
int eagl_hud_render(const EaglHudQuad **out) { /* then the subtitles */
    g_ndq = g_ndt = 0;
    g_nout = 0;
    *out = g_out;
    if (!g_hud_on) return 0; /* nothing without */
    for (int g = 0; g < 2; g++)
        if (!g_group_hidden[g])
            for (int i = 0; i < g_ntop[g]; i++) obj_draw(g_top[g][i], IDENT);
    dm_flush();
    sub_draw();
    *out = g_out;
    return g_nout;
}

int eagl_hud_font_load(const Viv *lv, const char *path) {
    HFont *f = path && *path ? font_get(lv, path) : NULL;
    return f ? (int)(f - g_font) : -1;
}
int eagl_hud_text_quads(int font, const uint16_t *s, float x, float y, float sx, float sy, const uint8_t rgba[4],
                        const EaglHudQuad **out) {
    g_ndq = g_ndt = 0;
    g_nout = 0;
    *out = g_out;
    if (font < 0 || font >= g_nfont || !s) return 0;
    DText t = { &g_font[font], x, y, sx, sy, { rgba[0], rgba[1], rgba[2], rgba[3] }, { 0 } };
    for (int i = 0, k = 0; s[i]; i++) k = u8put(t.s, sizeof(t.s), k, s[i]);
    if (g_ndt == g_capdt) {
        int c = g_capdt ? g_capdt * 2 : 64;
        DText *q = realloc(g_dt, c * sizeof(DText));
        if (!q) return 0;
        g_dt = q;
        g_capdt = c;
    }
    g_dt[g_ndt++] = t;
    dm_flush();
    *out = g_out;
    return g_nout;
}

/* ------------------------------------------------------------------------------------------------ loading */
static int walk(const uint8_t *b, uint32_t size, void (*fn)(void *, uint32_t, const uint8_t *, uint32_t, int),
                void *ctx) {
    if (size < 12 || rd32(b) != 0x1010f00fu) return -1;
    uint32_t n = rd32(b + 8), o = 12;
    for (uint32_t i = 0; i < n; i++) {
        if (o + 8 > size) return -1;
        uint32_t t = rd32(b + o), s = rd32(b + o + 4);
        if (o + 8 + s > size) return -1;
        fn(ctx, t, b + o + 8, s, (int)i);
        o += 8 + s;
    }
    return 0;
}
static void img_record(void *ctx, uint32_t t, const uint8_t *p, uint32_t s, int rec) { /* gehudimg.hud */
    const Viv *lv = ctx;
    (void)rec;
    if (t == eagl_crc32("BITMAP") && s >= 0x18c && filter(p + 0x10c) && g_npg < 8 && g_nimg < 16) {
        char path[257];
        memcpy(path, p + 0xc, 256);
        path[256] = 0;
        const char *base = strrchr(path, '\\');
        base = base ? base + 1 : path;
        char nm[300];
        snprintf(nm, sizeof(nm), "%s.xsh", base);
        const VivEntry *e = viv_find(lv, nm);
        uint8_t *b = e ? viv_read(lv, e) : NULL;
        ShpxImage im;
        if (!b || shpx_decode_index(b, e->size, 0, &im) || im.compressed) {
            logf_("hud: texture %s not loaded", nm);
            free(b);
            return;
        }
        free(b);
        g_img[g_nimg] = (EaglHudImage){ im.width, im.height, im.pixels };
        g_pg[g_npg++] = (HPage){ rd32(p), g_nimg++, im.width, im.height };
        logf_("hud: page %s %dx%d", nm, im.width, im.height);
    } else if (t == eagl_crc32("BITMAPELEMENT") && s >= 0x98 && filter(p)) {
        const HPage *pg = NULL;
        for (int i = 0; i < g_npg; i++)
            if (g_pg[i].crc == rd32(p + 0x80)) pg = &g_pg[i];
        if (!pg) return;
        HElem *n = realloc(g_el, (g_nel + 1) * sizeof(HElem));
        if (!n) return;
        g_el = n;
        g_el[g_nel++] =
            (HElem){ rd32(p + 0x84),      pg, read_float(p + 0x8c), read_float(p + 0x88), read_float(p + 0x94),
                     read_float(p + 0x90) };
    }
}
static void obj_record(void *ctx, uint32_t t, const uint8_t *p, uint32_t s, int rec) {
    create(ctx, t, p, s, rec);
}

static uint8_t *g_objfile;
static uint32_t g_objfile_size;
int eagl_hud_load(const Viv *lv, int mission, int level, float sw, float sh, int widescreen, EaglHudLog log) {
    memset(&g_csa, 0, sizeof(g_csa));      /* (the CSA box of the level before is gone) */
    g_letter_cur = g_letter_target = 0.0f; /* the new HUD (+0x8e0 / +0x8e4), its groups shown */
    g_group_hidden[0] = g_group_hidden[1] = 0;
    g_log = log;
    crc_init();
    for (int c = 0; c < C_NCLS; c++) g_clscrc[c] = eagl_crc32_or0(CLS[c]);
    K_DEC = eagl_crc32("Decreasing");
    K_INC = eagl_crc32("Increasing");
    K_GT = eagl_crc32("ValueGreaterThan");
    K_LT = eagl_crc32("ValueLessThan");
    K_EQ = eagl_crc32("ValueEqualTo");
    K_NE = eagl_crc32("ValueDifferentFrom");
    K_BEHAVIOUR = eagl_crc32("behaviourAnimations");
    ID_ENEMY_AIM = eagl_crc32("enemy_under_aim");
    ID_PLAYER_AIM = eagl_crc32("player_under_aim");
    ID_TUT_BOX = eagl_crc32("IGMRichText_Hint");
    /* the tags: FortKnox in levels 2 and 3 of mission 1, Widescreen, Fullscreen, XBOX. GERA:
     * PS2 in place of XBOX, for the PS2 button images (gehudobj's only platform-tagged records are the weapon-pickup
     * box's two button sprites 0xf53aa88b (ActionL) / 0xf3595e8 (ActionR), one per platform: the PS2's square / cross
     * are the Xbox's X / A by position) */
    g_ntags = 0;
    if (mission == 1 && (level == 2 || level == 3)) tag_set("FortKnox");
    if (widescreen) tag_set("Widescreen");
    tag_set("Fullscreen");
    tag_set("PS2");
    g_sw = sw;
    g_sh = sh;
    g_box_w = widescreen ? sw * 0.75f : sw;
    g_box_h = sh;
    g_vx = sw / 640.0f * (widescreen ? 0.75f : 1.0f);
    g_vy = sh / HUD_VIEW_H;
    g_m840 = aff_mul(aff_scale(g_box_w / 624.0f, g_box_h / 440.0f), aff_translate(sw * 0.5f, sh * 0.5f));
    g_m880 = aff_mul(aff_scale(g_vx, g_vy), aff_translate(sw * 0.5f, sh * 0.5f));
    /* the variables the HUD itself publishes */
    eagl_hud_bind_int("lastKeyState", &g_last_key_state);
    eagl_hud_bind_int("allyUnderAim", &g_ally_under_aim);
    eagl_hud_bind_int("enemyUnderAim", &g_enemy_under_aim);
    eagl_hud_bind_int("renderingTutBox", &g_rendering_tut_box);
    static const float zero_f = 0.0f;
    eagl_hud_bind_float("rw_ammo_bucket", &zero_f); /* PRIMARYWEAPONMETER's +0x168, never written */
    eagl_hud_bind_float("lw_ammo_bucket", &zero_f);
    const VivEntry *ei = viv_find(lv, "gehudimg.hud"), *eo = viv_find(lv, "gehudobj.hud");
    if (!ei || !eo) {
        logf_("hud: gehudimg.hud / gehudobj.hud not in the level");
        return -1;
    }
    uint8_t *bi = viv_read(lv, ei);
    if (!bi || walk(bi, ei->size, img_record, (void *)lv)) {
        free(bi);
        return -1;
    }
    free(bi); /* (the elements copied what they need) */
    /* the objects keep pointers into their records */
    g_objfile = viv_read(lv, eo);
    g_objfile_size = eo->size;
    if (!g_objfile || walk(g_objfile, eo->size, obj_record, (void *)lv)) return -1;
    for (int g = 0; g < 2; g++)
        for (int i = 0; i < g_ntop[g]; i++) obj_init(g_top[g][i]);
    int nk = 0;
    for (int i = 0; i < g_nobj; i++)
        for (HKey *k = g_obj[i]->keys; k; k = k->next) nk++;
    logf_("hud: %d pages, %d sprites, %d fonts, %d objects (%d top), %d keys, %d crosshair arms", g_npg, g_nel, g_nfont,
          g_nobj, g_ntop[0], nk, g_nxhair);
    return 0;
}

/* ---- the level's restart: the camera node deleted (frees the
 * HUD) and a new one made (a new HUD, + load). So every
 * restart starts with fresh HUD objects: the in-game message panel's task slots and state, the CSA box, the subtitle,
 * the letterbox, the meters, the damage arrows, the eye frame. GERA makes the objects again from the kept gehudobj.hud
 * records; the pages, sprites, fonts (already loaded: every font cached), the tags, the controller image map (level
 * data; the profile's configuration set each frame), the variables' bindings (the game's own are static; the
 * fade boxes bind again in obj_init) and the in-game message definitions (made again with the level script) are kept.
 */
static void obj_free(HObj *o);
void eagl_hud_restart(void) {
    if (!g_objfile || !g_nobj) return;
    uint32_t size = g_objfile_size;
    g_nrest = 0;
    for (int i = 0; i < g_nobj; i++) obj_free(g_obj[i]);
    free(g_obj);
    free(g_top[0]);
    free(g_top[1]);
    free(g_xhair);
    g_obj = NULL;
    g_nobj = g_capobj = 0;
    g_top[0] = g_top[1] = NULL;
    g_ntop[0] = g_ntop[1] = g_captop[0] = g_captop[1] = 0;
    g_xhair = NULL;
    g_nxhair = g_capxhair = 0;
    g_last_sprite = NULL;
    g_anim = NULL;
    g_letter_top = g_letter_bot = g_subtitle = NULL;
    g_ndq = g_ndt = 0;
    g_nout = 0;
    memset(&g_csa, 0, sizeof(g_csa));
    memset(&g_sub, 0, sizeof(g_sub)); /* +0x7c .. +0x8d4 (+0x4c4 = -1: no segment, as cur below) */
    g_sub.cur = -1;
    g_letter_cur = g_letter_target = 0.0f; /* +0x8e0 / +0x8e4 */
    g_group_hidden[0] = g_group_hidden[1] = 0;
    g_last_key_state = 0;
    g_ally_under_aim = g_enemy_under_aim = 0;
    g_rendering_tut_box = 0;
    if (walk(g_objfile, size, obj_record, NULL)) {
        logf_("hud: restart: gehudobj.hud records not walked");
        return;
    }
    for (int g = 0; g < 2; g++)
        for (int i = 0; i < g_ntop[g]; i++) obj_init(g_top[g][i]);
    logf_("hud: restart: %d objects made again (%d top)", g_nobj, g_ntop[0]);
}

static void describe(HObj *o, int dep, EaglHudLog log) {
    char b[512];
    snprintf(b, sizeof(b), "%*s%s %08x pos (%.1f %.1f) size %.1fx%.1f col %02x%02x%02x%02x %s%s%s", dep * 2, "",
             CLS[o->cls], (unsigned)o->id, o->pos[0], o->pos[1], o->w, o->h, o->col[0], o->col[1], o->col[2], o->col[3],
             o->visible ? "" : "hidden ", cls_font(o->cls) ? "text " : "", cls_font(o->cls) ? o->text : "");
    log(b);
    for (int i = 0; i < o->nkid; i++) describe(o->kid[i], dep + 1, log);
}
void eagl_hud_describe(EaglHudLog log) {
    for (int g = 0; g < 2; g++)
        for (int i = 0; i < g_ntop[g]; i++) describe(g_top[g][i], 0, log);
}

/* ---- the level's teardown (the HUD, the message panel's map) Every object of the level's .hud files with its keys,
 * rich text and message state, the images and fonts,
 * the sprite table, the variables' bindings, the draw queues; then every static below as at the process start. Kept:
 * the CRC table and the class / key CRCs (from names), the profile's subtitle option and the controller configuration
 * (set again by profile_apply / hud_level), the view offset (set each draw). */
// clang-format off
#define HUD_LEVEL_STATE(X)                                                                                             \
    X(g_nel) X(g_el) X(g_nvar) X(g_var) X(g_nobj) X(g_obj) X(g_ntags) X(g_tags) X(g_host) X(g_log) X(g_nmap)           \
    X(g_map) X(g_ndq) X(g_capdq) X(g_dq) X(g_nout) X(g_capout) X(g_out) X(g_nfont) X(g_font) X(g_nimg) X(g_img)        \
    X(g_csa) X(g_igm_nicon) X(g_npg) X(g_pg) X(g_m840) X(g_m880) X(g_sw) X(g_sh) X(g_ndt) X(g_capdt) X(g_dt)           \
    X(g_rendering_tut_box) X(g_pl) X(g_nigm_def) X(g_igm_def) X(g_last_key_state) X(g_ntop) X(g_top) X(g_anim)         \
    X(g_last_sprite) X(g_capobj) X(g_captop) X(g_capxhair) X(g_nxhair) X(g_xhair) X(g_sub) X(g_subtitle)               \
    X(g_letter_bot) X(g_letter_top) X(g_letter_target) X(g_letter_cur) X(g_ally_under_aim) X(g_enemy_under_aim)        \
    X(g_hud_on) X(g_group_hidden) X(g_objfile) X(g_objfile_size) X(g_box_w) X(g_box_h) X(g_vx) X(g_vy) X(g_ef_neye)    \
    X(g_ef_nscope) X(g_rest) X(g_nrest) X(g_caprest)
// clang-format on
#define HUD_LEVEL_NONE(X)
LEVEL_STATE(HUD_LEVEL_STATE, HUD_LEVEL_NONE)
static void obj_free(HObj *o) {
    for (HKey *k = o->keys; k;) {
        HKey *n = k->next;
        free(k);
        k = n;
    }
    if (o->rtb) {
        Rtb *r = o->rtb;
        for (int i = 0; i < r->nel; i++) free(r->el[i].str);
        free(r->el);
        free(r->src);
        free(r->hgt);
        free(r->wid);
        free(r->first);
        free(r);
    }
    if (o->ef) ef_free(o->ef);
    free(o->igm);
    free(o->ef);
    free(o->kid);
    free(o->list[0]);
    free(o->list[1]);
    free(o);
}
void eagl_hud_free(void) {
    for (int i = 0; i < g_nobj; i++) obj_free(g_obj[i]); /* (every object is registered: the kids among them) */
    free(g_obj);
    free(g_top[0]);
    free(g_top[1]);
    free(g_xhair);
    for (int i = 0; i < g_nimg; i++) free(g_img[i].rgba); /* (the pages' pixels and the fonts' atlases) */
    for (int i = 0; i < g_nfont; i++) free(g_font[i].x.d);
    free(g_el);
    free(g_dq);
    free(g_dt);
    free(g_out);
    free(g_rest);
    free(g_objfile);
    level_state_reset();
}
