/* EA Apt: the movie files, the display list and timelines, text fields, the draw list and the API (eagl_apt.h).
 * Original GERA code.
 *
 * Files (UserInterface/Apt in the game; "%s%s.big" from the AptObject's FlashFile, "scr/x.swf" -> FE/SCR/x.big):
 *  - BIGF archive: magic, size (LE), count and the first data offset (BE), entries {offset, size (BE), name}.
 *  - .const: "Apt constant file\x1a\0\0", +0x14 the movie's offset in .apt, +0x18 item count, +0x1c item table;
 *    items {type, value}: 1 string (offset in .const), 3 undefined, 4 register, 5 boolean, 6 float, 7 integer,
 *    8 constant-pool lookup. PushData's arrays hold item indices.
 *  - .apt: "Apt Data"; every pointer is an offset in the file. Characters {type, 0x09876543, ...}: 9 movie {frames,
 *    characters, 854 x 480, 33 ms, imports, exports}, 5 sprite {frames}, 1 shape {bounds, geometry id}, 2 text
 *    {bounds, font, align, ARGB colour, height, read-only, multiline, word wrap, text, variable}, 3 font {name},
 *    7 image {texture}. Frames {item count, item pointers}; items 1 action, 2 label, 3 place (PlaceObject2), 4 remove,
 *    5 background colour, 8 init action.
 *  - .o: an ELF32 data object of EAGL models, __Model:::<shape id> with one render method per fill
 *    (__RM:::__GP_RM_<id>_<k>: GouraudApt (colour) or TextureApt (texture, TAR SHAPENAME=<image>)), the vertices
 *    __VB:::__GPvb_<n>_<k>_<id> as 16-bit triples dequantised by the model's scale and offset (+0x4c / +0x5c),
 *    triangle strips, the fill colour and the bitmap's texel matrix.
 *  - .xsh: the movie's bitmaps (SHPX), named by the image id. */
#include "ui/eagl_apt.h"
#include "ui/eagl_apt_int.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include "core/bytes.h"

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#include "../../third_party/stb/stb_truetype.h"
#pragma GCC diagnostic pop

static AptHost H;
static AptVM g_vm;
static int g_open, g_active;
static stbtt_fontinfo g_font;
static int g_font_ok;
static uint32_t g_ms; /* the session's clock (GetTime) */
static unsigned g_tick;
static float g_acc;

uint32_t apt_time_ms(void) {
    return g_ms;
}
void apt_trace(const char *s) {
    if (H.trace) H.trace(H.u, s);
}
const char *apt_extern_get(const char *name, char *buf, int cap) {
    return H.extern_get ? H.extern_get(H.u, name, buf, cap) : "";
}
const char *apt_loadvars_get(const char *url, char *buf, int cap) {
    return H.loadvars ? H.loadvars(H.u, url, buf, cap) : NULL;
}
void apt_fscommand(AptVM *vm, const char *cmd, const char *arg) {
    (void)vm;
    if (H.fscommand) H.fscommand(H.u, cmd, arg);
}
static void tracef(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#include <stdarg.h>
static void tracef(const char *fmt, ...) {
    char b[512];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    apt_trace(b);
}

/* ---------------------------------------------------------------- BIG */
typedef struct {
    const char *name;
    const uint8_t *d;
    uint32_t n;
} BigEnt;
static int big_entries(const uint8_t *b, uint32_t size, BigEnt *out, int max) {
    if (size < 16 || memcmp(b, "BIGF", 4)) return -1;
    uint32_t n = be32(b + 8), p = 16;
    int k = 0;
    for (uint32_t i = 0; i < n && k < max; i++) {
        if (p + 9 > size) return -1;
        uint32_t off = be32(b + p), sz = be32(b + p + 4);
        p += 8;
        const char *nm = (const char *)b + p;
        size_t l = strnlen(nm, size - p);
        p += (uint32_t)l + 1;
        if (off + sz > size) return -1;
        out[k].name = nm;
        out[k].d = b + off;
        out[k].n = sz;
        k++;
    }
    return k;
}

/* ---------------------------------------------------------------- the .o (ELF32 data object) */
typedef struct {
    const uint8_t *data;
    uint32_t dsize;
    struct {
        const char *name;
        uint32_t off;
    } *sym;
    int nsym;
    /* relocations against named (external) symbols */
    struct {
        uint32_t off;
        const char *name;
    } *rel;
    int nrel;
} Obj;
static int obj_open(Obj *o, const uint8_t *f, uint32_t n) {
    memset(o, 0, sizeof *o);
    if (n < 52 || memcmp(f,
                         "\x7f"
                         "ELF",
                         4))
        return -1;
    uint32_t shoff = rd32(f + 0x20);
    uint16_t shnum = f[0x30] | f[0x31] << 8, shstr = f[0x32] | f[0x33] << 8;
    if (shoff + (uint32_t)shnum * 40 > n || shstr >= shnum) return -1;
    const uint8_t *sh = f + shoff;
    const char *shs = (const char *)f + rd32(sh + shstr * 40 + 16);
    int idata = -1, isym = -1, irel = -1;
    for (int i = 0; i < shnum; i++) {
        uint32_t t = rd32(sh + i * 40 + 4);
        const char *nm = shs + rd32(sh + i * 40);
        if (t == 1 && !strcmp(nm, ".data")) idata = i;
        if (t == 2) isym = i;
        if (t == 9) irel = i;
    }
    if (idata < 0 || isym < 0) return -1;
    o->data = f + rd32(sh + idata * 40 + 16);
    o->dsize = rd32(sh + idata * 40 + 20);
    uint32_t so = rd32(sh + isym * 40 + 16), ss = rd32(sh + isym * 40 + 20), sl = rd32(sh + isym * 40 + 24);
    const char *str = (const char *)f + rd32(sh + sl * 40 + 16);
    int ns = (int)(ss / 16);
    o->sym = calloc((size_t)ns, sizeof *o->sym);
    const char **all = calloc((size_t)ns, sizeof(char *));
    if (!o->sym || !all) {
        free(all);
        return -1;
    }
    for (int i = 0; i < ns; i++) {
        const uint8_t *s = f + so + i * 16;
        all[i] = str + rd32(s);
        uint16_t shndx = s[14] | s[15] << 8;
        if (shndx == idata && all[i][0]) {
            o->sym[o->nsym].name = all[i];
            o->sym[o->nsym].off = rd32(s + 4);
            o->nsym++;
        }
    }
    if (irel >= 0) {
        uint32_t ro = rd32(sh + irel * 40 + 16), rs = rd32(sh + irel * 40 + 20);
        o->rel = calloc(rs / 8 + 1, sizeof *o->rel);
        for (uint32_t i = 0; o->rel && i < rs / 8; i++) {
            uint32_t off = rd32(f + ro + i * 8), info = rd32(f + ro + i * 8 + 4), si = info >> 8;
            if (si < (uint32_t)ns && all[si][0]) {
                o->rel[o->nrel].off = off;
                o->rel[o->nrel].name = all[si];
                o->nrel++;
            }
        }
    }
    free(all);
    return 0;
}
static void obj_close(Obj *o) {
    free(o->sym);
    free(o->rel);
    memset(o, 0, sizeof *o);
}
static int obj_sym(const Obj *o, const char *name) {
    for (int i = 0; i < o->nsym; i++)
        if (!strcmp(o->sym[i].name, name)) return (int)o->sym[i].off;
    return -1;
}
static const char *obj_rel(const Obj *o, uint32_t off) {
    for (int i = 0; i < o->nrel; i++)
        if (o->rel[i].off == off) return o->rel[i].name;
    return NULL;
}
static uint32_t obj_u32_at(const Obj *o, uint32_t off) {
    return off + 4 <= o->dsize ? rd32(o->data + off) : 0;
}
static float obj_f32_at(const Obj *o, uint32_t off) {
    return off + 4 <= o->dsize ? read_float(o->data + off) : 0.0f;
}

static int movie_tex_slot(AptMovie *mv, const char *name) {
    for (int i = 0; i < mv->ntex; i++)
        if (!strcmp(mv->tex[i].name, name)) return i;
    AptTex *t = realloc(mv->tex, (size_t)(mv->ntex + 1) * sizeof(AptTex));
    if (!t) return -1;
    mv->tex = t;
    memset(&t[mv->ntex], 0, sizeof(AptTex));
    snprintf(t[mv->ntex].name, sizeof t[0].name, "%s", name);
    t[mv->ntex].handle = -1; /* not created yet */
    return mv->ntex++;
}
/* the shape `id`'s fills (see the file comment) */
static void load_meshes(AptMovie *mv, const Obj *o, int id, AptChar *c) {
    char nm[64];
    snprintf(nm, sizeof nm, "__Model:::%d", id);
    int model = obj_sym(o, nm);
    if (model < 0) return;
    float sc[2] = { obj_f32_at(o, model + 0x4c), obj_f32_at(o, model + 0x50) },
          of[2] = { obj_f32_at(o, model + 0x5c), obj_f32_at(o, model + 0x60) };
    for (int k = 0; k < 64; k++) {
        snprintf(nm, sizeof nm, "__RM:::__GP_RM_%d_%d", id, k);
        int rm = obj_sym(o, nm);
        if (rm < 0) break;
        int vb = -1;
        char tail[32];
        snprintf(tail, sizeof tail, "_%d_%d", k, id);
        for (int i = 0; i < o->nsym; i++) {
            const char *s = o->sym[i].name;
            size_t l = strlen(s), tl = strlen(tail);
            if (!strncmp(s, "__VB:::__GPvb_", 14) && l > tl && !strcmp(s + l - tl, tail)) {
                vb = (int)o->sym[i].off;
                break;
            }
        }
        if (vb < 0) continue;
        uint32_t vsize = obj_u32_at(o, vb + 4), stride = obj_u32_at(o, vb + 8), vstart = obj_u32_at(o, vb + 16);
        if (stride != 6 || vstart + vsize > o->dsize) continue;
        uint32_t ptrs[8];
        int np = 0;
        const char *tar = NULL;
        for (uint32_t p = rm + 0x40; p < (uint32_t)rm + 0x40 + 8 * 24 && p + 8 <= o->dsize; p += 8) {
            const char *r = obj_rel(o, p);
            uint32_t w = obj_u32_at(o, p);
            if (r) {
                if (strstr(r, "EAGL::TAR")) tar = r;
                continue;
            }
            if (w == vstart) break;
            if (np < 8) ptrs[np++] = w;
        }
        int t0 = tar ? 1 : 0;
        if (np < 3 + t0) continue;
        uint32_t A = ptrs[t0], B = ptrs[t0 + 1], C = ptrs[t0 + 2];
        uint32_t ni = obj_u32_at(o, A);
        if (!ni || B + ni * 2 > o->dsize) continue;
        AptMesh *m = realloc(c->mesh, (size_t)(c->nmesh + 1) * sizeof(AptMesh));
        if (!m) return;
        c->mesh = m;
        m = &c->mesh[c->nmesh];
        memset(m, 0, sizeof *m);
        m->nv = (int)(vsize / 6);
        m->ni = (int)ni;
        m->xy = malloc((size_t)m->nv * 2 * sizeof(float));
        m->idx = malloc(ni * 2);
        if (!m->xy || !m->idx) {
            free(m->xy);
            free(m->idx);
            return;
        }
        for (int v = 0; v < m->nv; v++) {
            const uint8_t *q = o->data + vstart + v * 6;
            int16_t x = (int16_t)(q[0] | q[1] << 8), y = (int16_t)(q[2] | q[3] << 8);
            m->xy[v * 2] = (float)x * sc[0] * (1.0f / 32768.0f) + of[0];
            m->xy[v * 2 + 1] = (float)y * sc[1] * (1.0f / 32768.0f) + of[1];
        }
        for (uint32_t i = 0; i < ni; i++) m->idx[i] = (uint16_t)(o->data[B + i * 2] | o->data[B + i * 2 + 1] << 8);
        for (int i = 0; i < 4; i++) m->col[i] = obj_f32_at(o, C + 4 * i);
        m->tex = -1;
        if (tar) {
            uint32_t T = ptrs[0];
            m->tm[0] = obj_f32_at(o, T);
            m->tm[1] = obj_f32_at(o, T + 4);
            m->tm[2] = obj_f32_at(o, T + 16);
            m->tm[3] = obj_f32_at(o, T + 20);
            m->tm[4] = obj_f32_at(o, T + 48);
            m->tm[5] = obj_f32_at(o, T + 52);
            const char *s = strstr(tar, "SHAPENAME=");
            if (s) {
                char tn[16];
                size_t l = strcspn(s + 10, ",;");
                if (l > 15) l = 15;
                memcpy(tn, s + 10, l);
                tn[l] = 0;
                m->tex = movie_tex_slot(mv, tn);
            }
        }
        c->nmesh++;
    }
}

/* ---------------------------------------------------------------- the .apt / .const */
static const char *apt_str_at(const AptMovie *mv, uint32_t off) {
    return off && off < mv->apt_size ? (const char *)mv->apt + off : NULL;
}
static uint32_t apt_u32_at(const AptMovie *mv, uint32_t off) {
    return off + 4 <= mv->apt_size ? rd32(mv->apt + off) : 0;
}
static float apt_f32_at(const AptMovie *mv, uint32_t off) {
    return off + 4 <= mv->apt_size ? read_float(mv->apt + off) : 0.0f;
}
static int parse_frames(AptMovie *mv, uint32_t cnt, uint32_t ptr, AptFrame **out) {
    if (cnt > 100000) return 0;
    AptFrame *fr = calloc(cnt ? cnt : 1, sizeof(AptFrame));
    if (!fr) return 0;
    for (uint32_t f = 0; f < cnt; f++) {
        uint32_t n = apt_u32_at(mv, ptr + 8 * f), ip = apt_u32_at(mv, ptr + 8 * f + 4);
        if (n > 10000) n = 0;
        fr[f].items = calloc(n ? n : 1, sizeof(AptItem));
        fr[f].n = 0;
        for (uint32_t j = 0; fr[f].items && j < n; j++) {
            uint32_t o = apt_u32_at(mv, ip + 4 * j);
            AptItem *it = &fr[f].items[fr[f].n];
            memset(it, 0, sizeof *it);
            it->type = (uint8_t)apt_u32_at(mv, o);
            switch (it->type) {
                case FI_ACTION: it->code = mv->apt + apt_u32_at(mv, o + 4); break;
                case FI_LABEL: it->label = apt_str_at(mv, apt_u32_at(mv, o + 4)); break;
                case FI_PLACE: {
                    it->flags = apt_u32_at(mv, o + 4);
                    it->depth = (int32_t)apt_u32_at(mv, o + 8);
                    it->ch = (int32_t)apt_u32_at(mv, o + 12);
                    for (int k = 0; k < 6; k++) it->m[k] = apt_f32_at(mv, o + 16 + 4 * k);
                    it->mul = apt_u32_at(mv, o + 40);
                    it->add = apt_u32_at(mv, o + 44);
                    it->ratio = apt_f32_at(mv, o + 48);
                    it->name = apt_str_at(mv, apt_u32_at(mv, o + 52));
                    it->clipdepth = (int32_t)apt_u32_at(mv, o + 56);
                    uint32_t ce = apt_u32_at(mv, o + 60);
                    if (ce) {
                        uint32_t ne = apt_u32_at(mv, ce), ep = apt_u32_at(mv, ce + 4);
                        if (ne < 64) {
                            it->ev = calloc(ne ? ne : 1, sizeof(AptClipEvent));
                            it->nev = it->ev ? (int)ne : 0;
                            for (uint32_t e = 0; e < (uint32_t)it->nev; e++) {
                                it->ev[e].flags = apt_u32_at(mv, ep + 12 * e);
                                it->ev[e].code = mv->apt + apt_u32_at(mv, ep + 12 * e + 8);
                            }
                        }
                    }
                } break;
                case FI_REMOVE: it->depth = (int32_t)apt_u32_at(mv, o + 4); break;
                case FI_BGCOLOR: it->mul = apt_u32_at(mv, o + 4); break;
                case FI_INITACTION:
                    it->sprite = (int)apt_u32_at(mv, o + 4);
                    it->code = mv->apt + apt_u32_at(mv, o + 8);
                    break;
                default: continue;
            }
            fr[f].n++;
        }
    }
    *out = fr;
    return (int)cnt;
}
static void collect_labels(AptChar *c) {
    for (int f = 0; f < c->nframes; f++)
        for (int j = 0; j < c->frames[f].n; j++)
            if (c->frames[f].items[j].type == FI_LABEL && c->frames[f].items[j].label) {
                const char **l = realloc(c->labels, (size_t)(c->nlabels + 1) * sizeof(char *));
                int *lf = realloc(c->label_frame, (size_t)(c->nlabels + 1) * sizeof(int));
                if (l) c->labels = l;
                if (lf) c->label_frame = lf;
                if (!l || !lf) return;
                c->labels[c->nlabels] = c->frames[f].items[j].label;
                c->label_frame[c->nlabels] = f;
                c->nlabels++;
            }
}
static void movie_free(AptMovie *mv);
static AptMovie *movie_load(const char *url) {
    /* "scr/snPause.swf" -> "scr/snPause.big" (builds the path from the AptObject's FlashFile with "%s%s.big")
     */
    char path[128];
    snprintf(path, sizeof path, "%s", url);
    char *dot = strrchr(path, '.');
    if (dot && !strcasecmp(dot, ".swf")) *dot = 0;
    strncat(path, ".big", sizeof path - strlen(path) - 1);
    uint8_t *big = NULL;
    uint32_t bn = 0;
    if (!H.read || H.read(H.u, path, &big, &bn)) {
        tracef("apt: %s not found", path);
        return NULL;
    }
    BigEnt e[16];
    int ne = big_entries(big, bn, e, 16);
    AptMovie *mv = calloc(1, sizeof *mv);
    if (!mv || ne <= 0) {
        free(big);
        free(mv);
        tracef("apt: %s is not a BIG file", path);
        return NULL;
    }
    snprintf(mv->name, sizeof mv->name, "%s", url);
    const BigEnt *ea = NULL, *ec = NULL, *eo = NULL, *ex = NULL;
    for (int i = 0; i < ne; i++) {
        const char *x = strrchr(e[i].name, '.');
        if (!x) continue;
        if (!strcasecmp(x, ".apt"))
            ea = &e[i];
        else if (!strcasecmp(x, ".const"))
            ec = &e[i];
        else if (!strcasecmp(x, ".o"))
            eo = &e[i];
        else if (!strcasecmp(x, ".xsh"))
            ex = &e[i];
    }
    if (!ea || !ec) {
        free(big);
        free(mv);
        tracef("apt: %s has no .apt / .const", path);
        return NULL;
    }
    mv->apt = malloc(ea->n);
    mv->cst = malloc(ec->n);
    mv->apt_size = ea->n;
    mv->cst_size = ec->n;
    if (eo) {
        mv->obj = malloc(eo->n);
        if (mv->obj) memcpy(mv->obj, eo->d, eo->n);
    }
    uint8_t *xsh = NULL;
    uint32_t xn = 0;
    if (ex) {
        xsh = malloc(ex->n);
        if (xsh) {
            memcpy(xsh, ex->d, ex->n);
            xn = ex->n;
        }
    }
    uint32_t on = eo ? eo->n : 0;
    if (!mv->apt || !mv->cst) {
        free(big);
        free(xsh);
        movie_free(mv);
        return NULL;
    }
    memcpy(mv->apt, ea->d, ea->n);
    memcpy(mv->cst, ec->d, ec->n);
    free(big);
    mv->xsh = xsh;
    mv->xsh_size = xn;
    /* the constants */
    uint32_t moff = rd32(mv->cst + 0x14), nc = rd32(mv->cst + 0x18), it = rd32(mv->cst + 0x1c);
    if (nc > 200000 || it + nc * 8 > mv->cst_size) nc = 0;
    mv->consts = calloc(nc ? nc : 1, sizeof(AptVal));
    mv->nconsts = (int)nc;
    for (uint32_t i = 0; mv->consts && i < nc; i++) {
        uint32_t t = rd32(mv->cst + it + 8 * i), v = rd32(mv->cst + it + 8 * i + 4);
        AptVal x = av_undef();
        switch (t) {
            case 1: x = av_strv(apt_str_perm(v < mv->cst_size ? (const char *)mv->cst + v : "")); break;
            case 4:
                x.t = 0x84;
                x.i = (int32_t)v;
                break;
            case 5: x = av_bool((int)v); break;
            case 6: {
                float f;
                memcpy(&f, &v, 4);
                x = av_float(f);
            } break;
            case 7: x = av_int((int32_t)v); break;
            case 8:
                x.t = 0x88;
                x.i = (int32_t)v;
                break;
            default: break;
        }
        mv->consts[i] = x;
    }
    /* the movie character and the character table */
    if (moff + 56 > mv->apt_size || apt_u32_at(mv, moff) != CH_MOVIE || apt_u32_at(mv, moff + 4) != 0x09876543u) {
        tracef("apt: %s: no movie", path);
        movie_free(mv);
        return NULL;
    }
    uint32_t nch = apt_u32_at(mv, moff + 20), chp = apt_u32_at(mv, moff + 24);
    if (nch > 20000) nch = 0;
    mv->width = (int)apt_u32_at(mv, moff + 28);
    mv->height = (int)apt_u32_at(mv, moff + 32);
    mv->ms = (int)apt_u32_at(mv, moff + 36);
    mv->chars = calloc(nch ? nch : 1, sizeof(AptChar));
    mv->nchars = (int)nch;
    Obj o;
    int have_o = mv->obj && !obj_open(&o, mv->obj, on);
    for (uint32_t k = 0; mv->chars && k < nch; k++) {
        uint32_t co = k ? apt_u32_at(mv, chp + 4 * k) : moff;
        AptChar *c = &mv->chars[k];
        if (!co || apt_u32_at(mv, co + 4) != 0x09876543u) {
            c->type = 0;
            continue;
        }
        c->type = (uint8_t)apt_u32_at(mv, co);
        switch (c->type) {
            case CH_MOVIE:
            case CH_SPRITE:
                c->nframes = parse_frames(mv, apt_u32_at(mv, co + 8), apt_u32_at(mv, co + 12), &c->frames);
                collect_labels(c);
                break;
            case CH_SHAPE:
                for (int i = 0; i < 4; i++) c->bounds[i] = apt_f32_at(mv, co + 8 + 4 * i);
                if (have_o) load_meshes(mv, &o, (int)apt_u32_at(mv, co + 24), c);
                break;
            case CH_TEXT:
                for (int i = 0; i < 4; i++) c->bounds[i] = apt_f32_at(mv, co + 8 + 4 * i);
                c->font = (int)apt_u32_at(mv, co + 24);
                c->align = (int)apt_u32_at(mv, co + 28);
                c->color = apt_u32_at(mv, co + 32);
                c->height = apt_f32_at(mv, co + 36);
                c->readonly = (int)apt_u32_at(mv, co + 40);
                c->multiline = (int)apt_u32_at(mv, co + 44);
                c->wordwrap = (int)apt_u32_at(mv, co + 48);
                c->content = apt_str_at(mv, apt_u32_at(mv, co + 52));
                c->var = apt_str_at(mv, apt_u32_at(mv, co + 56));
                break;
            case CH_FONT: c->font_name = apt_str_at(mv, apt_u32_at(mv, co + 8)); break;
            case CH_IMAGE: c->image = (int)apt_u32_at(mv, co + 8); break;
            default: break;
        }
    }
    if (have_o) obj_close(&o);
    /* imports {library, name, id, -} (16 bytes): resolved against the library movie's exports when placed */
    uint32_t ni = apt_u32_at(mv, moff + 40), ip = apt_u32_at(mv, moff + 44);
    for (uint32_t k = 0; ni < 4096 && k < ni && ip + 16 * k + 12 <= mv->apt_size; k++) {
        uint32_t id = apt_u32_at(mv, ip + 16 * k + 8);
        if (id >= (uint32_t)mv->nchars) continue;
        mv->chars[id].imp_lib = apt_str_at(mv, apt_u32_at(mv, ip + 16 * k));
        mv->chars[id].imp_name = apt_str_at(mv, apt_u32_at(mv, ip + 16 * k + 4));
    }
    return mv;
}
extern void apt_pools_forget(const AptMovie *mv);
static void movie_free(AptMovie *mv) {
    if (!mv) return;
    for (int k = 0; k < mv->nchars; k++) {
        AptChar *c = &mv->chars[k];
        for (int f = 0; f < c->nframes; f++) {
            for (int j = 0; j < c->frames[f].n; j++) free(c->frames[f].items[j].ev);
            free(c->frames[f].items);
        }
        free(c->frames);
        free(c->labels);
        free(c->label_frame);
        for (int m = 0; m < c->nmesh; m++) {
            free(c->mesh[m].xy);
            free(c->mesh[m].idx);
        }
        free(c->mesh);
    }
    for (int i = 0; i < mv->ntex; i++)
        if (mv->tex[i].handle > 0 && H.tex_free) H.tex_free(H.u, mv->tex[i].handle);
    apt_pools_forget(mv);
    free(mv->tex);
    free(mv->chars);
    free(mv->consts);
    free(mv->apt);
    free(mv->cst);
    free(mv->obj);
    free(mv->xsh);
    free(mv);
}
static int import_resolve(AptMovie **mv, int *ch);

/* ---- GERA: the front end's background in 16:9 (the main menu widescreen, unstretched).
 * The stage is 854 x 480, but pgBG's two 512 x 512 background bitmaps (mcBG: the eye, the glow and the horizontal
 * light streaks) only hold a 320-texel strip each: together the 4:3 picture, 640 stage units wide. The rest of each
 * texture is black, so the streaks end square at stage x 107 / 747, with flat black beyond. The shapes themselves
 * already cover the whole stage, so the padding is filled here: each row's colour at the artwork's edge carried
 * outward (the streaks are horizontal lines, so they run on) and faded to black by the screen's edge. The artwork
 * itself is not touched or moved. */
static void dxt5_decode(const uint8_t *src, int w, int h, uint8_t *rgba) {
    for (int by = 0; by < h; by += 4)
        for (int bx = 0; bx < w; bx += 4, src += 16) {
            uint8_t a[8];
            a[0] = src[0];
            a[1] = src[1];
            if (a[0] > a[1])
                for (int i = 1; i < 7; i++) a[i + 1] = (uint8_t)(((7 - i) * a[0] + i * a[1]) / 7);
            else {
                for (int i = 1; i < 5; i++) a[i + 1] = (uint8_t)(((5 - i) * a[0] + i * a[1]) / 5);
                a[6] = 0;
                a[7] = 255;
            }
            uint64_t ab = 0;
            for (int i = 0; i < 6; i++) ab |= (uint64_t)src[2 + i] << (8 * i);
            uint16_t c0 = (uint16_t)(src[8] | src[9] << 8), c1 = (uint16_t)(src[10] | src[11] << 8);
            uint8_t c[4][3];
            for (int i = 0; i < 2; i++) {
                uint16_t v = i ? c1 : c0;
                c[i][0] = (uint8_t)((v >> 11) * 255 / 31);
                c[i][1] = (uint8_t)((v >> 5 & 63) * 255 / 63);
                c[i][2] = (uint8_t)((v & 31) * 255 / 31);
            }
            for (int k = 0; k < 3; k++) {
                c[2][k] = (uint8_t)((2 * c[0][k] + c[1][k]) / 3);
                c[3][k] = (uint8_t)((c[0][k] + 2 * c[1][k]) / 3);
            }
            uint32_t ci =
                (uint32_t)src[12] | (uint32_t)src[13] << 8 | (uint32_t)src[14] << 16 | (uint32_t)src[15] << 24;
            for (int p = 0; p < 16; p++) {
                int x = bx + (p & 3), y = by + (p >> 2);
                if (x >= w || y >= h) continue;
                uint8_t *o = rgba + ((size_t)y * w + x) * 4;
                const uint8_t *cc = c[ci >> (2 * p) & 3];
                o[0] = cc[0];
                o[1] = cc[1];
                o[2] = cc[2];
                o[3] = a[ab >> (3 * p) & 7];
            }
        }
}
/* img: a decoded pgBG bitmap; replaced by its RGBA with the padding filled. Returns 1 when it was changed. */
static int bg_widen(ShpxImage *img) {
    int w = img->width, h = img->height;
    if (!img->compressed || img->type != 0x62 || w != 512 || h != 512) return 0; /* (DXT5: the two mcBG bitmaps) */
    uint8_t *rgba = malloc((size_t)w * h * 4);
    if (!rgba) return 0;
    dxt5_decode(img->pixels, w, h, rgba);
    int c0 = w, c1 = -1; /* the artwork's columns: any texel brighter than 6 */
    for (int x = 0; x < w; x++)
        for (int y = 0; y < h; y++) {
            const uint8_t *p = rgba + ((size_t)y * w + x) * 4;
            if (p[0] > 6 || p[1] > 6 || p[2] > 6) {
                if (x < c0) c0 = x;
                if (x > c1) c1 = x;
                break;
            }
        }
    int left = c0 >= 16 && c1 >= w - 2, right = c1 <= w - 17 && c0 <= 1; /* the padding on one side only */
    if (!left && !right) {
        free(rgba);
        return 0;
    }
    /* the fade: (1 - d / L)^1.6 over L = 107 texels, which is where the main menu's screen edge falls (the shapes put
     * the artwork's edge at screen x 120 / 841 and draw 1.127 screen pixels per texel); each row's edge colour is the
     * mean of 3 columns from 2 texels inside the artwork (clear of the cut's DXT block) */
    const float L = 107.0f, k = 1.6f;
    const int in = 2, avg = 3;
    for (int y = 0; y < h; y++) {
        float e[4] = { 0, 0, 0, 0 };
        for (int j = 0; j < avg; j++) {
            int x = left ? c0 + in + j : c1 - in - j;
            const uint8_t *p = rgba + ((size_t)y * w + x) * 4;
            for (int q = 0; q < 4; q++) e[q] += p[q] / (float)avg;
        }
        for (int d = 1;; d++) { /* d texels beyond the edge */
            int x = left ? c0 - d : c1 + d;
            if (x < 0 || x >= w) break;
            float t = d / L;
            float f = t >= 1.0f ? 0.0f : powf(1.0f - t, k);
            uint8_t *o = rgba + ((size_t)y * w + x) * 4;
            for (int q = 0; q < 3; q++) o[q] = (uint8_t)(e[q] * f + 0.5f);
            o[3] = (uint8_t)(e[3] + 0.5f);
        }
    }
    free(img->pixels);
    img->pixels = rgba;
    img->compressed = 0;
    img->type = 0x7D;
    img->size = (uint32_t)w * h * 4;
    img->levels = 1;
    img->level_off[0] = 0;
    img->level_size[0] = img->size;
    return 1;
}
/* ---------------------------------------------------------------- GERA: the PS2's button images */
/* GERA: the menus keep the Vita's bindings (the Xbox's buttons by position: cross A, circle
 * B, square X, triangle Y) and show the PS2 image of the button pressed. The movies stay on the Xbox platform (their
 * key names and Xbox branches unchanged); each Xbox face-button image they draw is drawn as the PS2 image in the same
 * place on the pad, from the movies' own art (the PS2 frames of the same clips pair the buttons by meaning instead:
 * Back is triangle there). The Xbox images are shared by many movies, so they are recognised by content: {the movie
 * holding both, its Xbox image, its PS2 image}. The plain set (lib/sncont: about 30 movies' prompts), the set with a
 * lead line (lib/controls) and the small A (pgPkSid). Built once at apt_open; ~10 KB kept. */
static const struct {
    const char *big, *xbox, *ps2;
} GLYPH[] = { { "lib/sncont.big", "4", "5" },     { "lib/sncont.big", "3", "8" }, /* A -> cross, B -> circle */
              { "lib/sncont.big", "2", "7" },     { "lib/sncont.big", "1", "6" }, /* X -> square, Y -> triangle */
              { "lib/controls.big", "15", "13" }, { "lib/controls.big", "34", "25" },
              { "lib/controls.big", "27", "39" }, { "lib/controls.big", "41", "32" },
              { "scr/pgPkSid.big", "18", "16" } };
#define NGLYPH ((int)(sizeof GLYPH / sizeof GLYPH[0]))
static struct {
    uint32_t fp;
    ShpxImage ps2;
    int ok;
} g_glyph[NGLYPH];
static uint32_t img_fp(const ShpxImage *im) { /* FNV-1a over the size, type and top level */
    uint32_t h = 2166136261u;
    uint8_t hd[5] = { (uint8_t)im->width, (uint8_t)(im->width >> 8), (uint8_t)im->height, (uint8_t)(im->height >> 8),
                      im->type };
    for (int i = 0; i < 5; i++) h = (h ^ hd[i]) * 16777619u;
    for (uint32_t i = 0; i < im->level_size[0]; i++) h = (h ^ im->pixels[im->level_off[0] + i]) * 16777619u;
    return h;
}
static int xsh_image(const char *big_path, const char *name, ShpxImage *out) {
    uint8_t *big = NULL;
    uint32_t bn = 0;
    if (!H.read || H.read(H.u, big_path, &big, &bn)) return -1;
    BigEnt e[16];
    int ne = big_entries(big, bn, e, 16), r = -1;
    char nm4[8];
    snprintf(nm4, sizeof nm4, "%-4.4s", name);
    for (int i = 0; i < ne && r; i++) {
        const char *x = strrchr(e[i].name, '.');
        if (x && !strcasecmp(x, ".xsh")) r = shpx_decode_named(e[i].d, e[i].n, nm4, out);
    }
    free(big);
    return r;
}
/* GERA (bootscr.c): a named image of a UI .big as the movies get it (pgBG's two background bitmaps widened) */
int apt_ui_image(const char *big_path, const char *name, ShpxImage *out) {
    int r = xsh_image(big_path, name, out);
    if (!r && !strcasecmp(big_path, "scr/pgBG.big")) bg_widen(out);
    return r;
}
static void glyphs_load(void) {
    int n = 0;
    for (int i = 0; i < NGLYPH; i++) {
        ShpxImage x;
        if (xsh_image(GLYPH[i].big, GLYPH[i].xbox, &x)) continue;
        g_glyph[i].fp = img_fp(&x);
        int w = x.width, h = x.height;
        shpx_free(&x);
        if (xsh_image(GLYPH[i].big, GLYPH[i].ps2, &g_glyph[i].ps2)) continue;
        if (g_glyph[i].ps2.width != w || g_glyph[i].ps2.height != h) {
            shpx_free(&g_glyph[i].ps2);
            continue;
        }
        g_glyph[i].ok = 1;
        n++;
    }
    tracef("apt: %d of %d PS2 button images ready (GERA)", n, NGLYPH);
}
static void glyph_swap(const AptMovie *mv, const char *name, ShpxImage *img) {
    if (!img->pixels) return;
#ifdef APT_DEBUG
    if (getenv("APT_XBOX_GLYPHS")) return; /* (host checks: the Xbox images as they are) */
#endif
    uint32_t fp = img_fp(img);
    for (int i = 0; i < NGLYPH; i++) {
        if (!g_glyph[i].ok || g_glyph[i].fp != fp) continue;
        const ShpxImage *p = &g_glyph[i].ps2;
        uint32_t total = p->level_off[p->levels - 1] + p->level_size[p->levels - 1];
        uint8_t *px = malloc(total);
        if (!px) return;
        memcpy(px, p->pixels, total);
        shpx_free(img);
        *img = *p;
        img->pixels = px;
        tracef("apt: %s: image %s drawn as the PS2's (%s %s, GERA)", mv->name, name, GLYPH[i].big, GLYPH[i].ps2);
        return;
    }
}

static int movie_tex(AptMovie *mv, int slot) { /* the slot's texture, created on first use */
    if (slot < 0 || slot >= mv->ntex) return 0;
    AptTex *t = &mv->tex[slot];
    if (t->handle >= 0) return t->handle;
    t->handle = 0;
    ShpxImage img;
    /* (the SHPX entry names are padded with spaces) */
    char nm4[8];
    snprintf(nm4, sizeof nm4, "%-4.4s", t->name);
    if (mv->xsh && !shpx_decode_named(mv->xsh, mv->xsh_size, nm4, &img)) {
        t->w = img.width;
        t->h = img.height;
        if (!strcasecmp(mv->name, "scr/pgBG.swf") && !getenv("APT_BG_OFF") && bg_widen(&img))
            tracef("apt: %s: image %s widened to 16:9 (GERA)", mv->name, t->name);
        glyph_swap(mv, t->name, &img);
        t->handle = H.tex_image ? H.tex_image(H.u, &img) : 0;
#ifdef APT_DEBUG
        if (getenv("APT_TEXMAP"))
            tracef("apt: texture %d = %s image %s (%dx%d)", t->handle, mv->name, t->name, t->w, t->h);
#endif
        shpx_free(&img);
        return t->handle;
    }
    /* an imported image character: the library's image of the exported id */
    char *e;
    long id = strtol(t->name, &e, 10);
    AptMovie *lm = mv;
    int lch = (int)id;
    if (!*e && id >= 0 && id < mv->nchars && mv->chars[id].imp_lib && import_resolve(&lm, &lch) > 0 && lm->xsh) {
        snprintf(nm4, sizeof nm4, "%-4d", lch);
        if (!shpx_decode_named(lm->xsh, lm->xsh_size, nm4, &img)) {
            t->w = img.width;
            t->h = img.height;
            glyph_swap(lm, nm4, &img);
            t->handle = H.tex_image ? H.tex_image(H.u, &img) : 0;
            shpx_free(&img);
            return t->handle;
        }
    }
    tracef("apt: %s: image %s not found", mv->name, t->name);
    return t->handle;
}

/* the movies of a session (a movie loaded again comes from here; its functions may still be referenced) */
static AptMovie *g_movies[32];
static int g_nmovies;
static AptMovie *movie_get(const char *url) {
    for (int i = 0; i < g_nmovies; i++)
        if (!strcasecmp(g_movies[i]->name, url)) return g_movies[i];
    AptMovie *mv = movie_load(url);
    if (mv && g_nmovies < 32)
        g_movies[g_nmovies++] = mv;
    else if (mv) {
        movie_free(mv);
        mv = NULL;
    }
    return mv;
}

/* ---------------------------------------------------------------- nodes */
static AptNode *g_grave[256];
static int g_ngrave;
static void node_identity(AptNode *n) {
    n->xf_ok = 0;
    n->m[0] = n->m[3] = 1;
    n->m[1] = n->m[2] = n->m[4] = n->m[5] = 0;
    for (int i = 0; i < 4; i++) {
        n->mul[i] = 1;
        n->add[i] = 0;
    }
}
static AptNode *node_new(int kind, AptMovie *mv, int ch, AptNode *parent) {
    AptNode *n = calloc(1, sizeof *n);
    if (!n) return NULL;
    n->kind = (uint8_t)kind;
    n->mv = mv;
    n->ch = ch;
    n->parent = parent;
    n->def = mv && ch >= 0 && ch < mv->nchars ? &mv->chars[ch] : NULL;
    n->clipdepth = -1;
    node_identity(n);
    n->visible = 1;
    n->alpha = 100.0f;
    n->cur = -1;
    return n;
}
AptObj *apt_node_obj(AptVM *vm, AptNode *n) {
    if (!n || n->kind == NK_SHAPE) return NULL;
    if (!n->obj) {
        n->obj = apt_obj_new(vm, n->kind == NK_TEXT ? OC_TEXT : OC_CLIP,
                             n->kind == NK_TEXT ? vm->text_proto : vm->clip_proto);
        if (n->obj) n->obj->node = n;
    }
    return n->obj;
}
static void kid_insert(AptNode *p, AptNode *n) {
    if (p->nkids == p->ckids) {
        int c = p->ckids ? p->ckids * 2 : 8;
        AptNode **k = realloc(p->kids, (size_t)c * sizeof *k);
        if (!k) return;
        p->kids = k;
        p->ckids = c;
    }
    int i = p->nkids;
    while (i > 0 && p->kids[i - 1]->depth > n->depth) {
        p->kids[i] = p->kids[i - 1];
        i--;
    }
    p->kids[i] = n;
    p->nkids++;
    n->parent = p;
}
static AptNode *kid_at_depth(AptNode *p, int32_t d) {
    for (int i = 0; i < p->nkids; i++)
        if (p->kids[i]->depth == d) return p->kids[i];
    return NULL;
}
AptNode *apt_child_by_name(AptNode *clip, const AptStr *name) {
    for (int i = 0; i < clip->nkids; i++) {
        AptNode *k = clip->kids[i];
        if (k->name && k->kind != NK_SHAPE && k->name->len == name->len && !strncasecmp(k->name->s, name->s, name->len))
            return k;
    }
    return NULL;
}
static void run_events(AptNode *n, uint32_t flag);
/* the script objects forget the nodes; the nodes go to the grave */
static void node_detach_tree(AptNode *n) {
    for (int i = 0; i < n->nkids; i++) node_detach_tree(n->kids[i]);
    if (n->obj) n->obj->node = NULL;
    n->removed = 1;
}
static void node_free(AptNode *n) {
    for (int i = 0; i < n->nkids; i++) node_free(n->kids[i]);
    free(n->kids);
    free(n);
}
static void defer_free(AptNode *n) {
    if (g_ngrave < 256) g_grave[g_ngrave++] = n;
    /* (no action can still reference it past 256 removals in a frame) */
    else
        node_free(n);
}
static void kid_remove(AptNode *p, AptNode *n) {
    run_events(n, 0x04); /* onClipEvent(unload) */
    for (int i = 0; i < p->nkids; i++)
        if (p->kids[i] == n) {
            memmove(&p->kids[i], &p->kids[i + 1], (size_t)(p->nkids - i - 1) * sizeof(AptNode *));
            p->nkids--;
            break;
        }
    node_detach_tree(n);
    defer_free(n);
}
static void kids_clear(AptNode *p) {
    while (p->nkids) kid_remove(p, p->kids[p->nkids - 1]);
}

/* ---------------------------------------------------------------- the action queue */
static void queue_kind(AptNode *n, AptMovie *mv, const uint8_t *code, int frame) {
    AptVM *vm = &g_vm;
    if (!code) return;
    if (vm->nq == vm->cq) {
        int c = vm->cq ? vm->cq * 2 : 64;
        void *q = realloc(vm->q, (size_t)c * sizeof *vm->q);
        if (!q) return;
        vm->q = q;
        vm->cq = c;
    }
    vm->q[vm->nq].n = n;
    vm->q[vm->nq].code = code;
    vm->q[vm->nq].mv = mv;
    vm->q[vm->nq].frame = frame;
    vm->q[vm->nq].origin = vm->depth ? vm->serial : -1;
    vm->nq++;
}
static void queue(AptNode *n, AptMovie *mv, const uint8_t *code) {
    queue_kind(n, mv, code, 0);
}
/* two gotos on a clip in one action block: only the frame it ends on runs its actions (pgAVOp's frame 1:
 * _global.inactiveGUI.gotoAndStop("idle") on itself, then GotoFrame 15; frame 6's actions, which clear onEnterFrame,
 * must not run, or its sliders never scroll) */
static void queue_drop_frames(AptNode *n) {
    AptVM *vm = &g_vm;
    if (!vm->depth) return;
    for (int i = vm->qcur + 1; i < vm->nq; i++)
        if (vm->q[i].n == n && vm->q[i].frame && vm->q[i].origin == vm->serial) vm->q[i].code = NULL;
}
static void run_queue(void) {
    AptVM *vm = &g_vm;
    for (int i = 0; i < vm->nq && i < 100000; i++) {
        AptNode *n = vm->q[i].n;
        vm->qcur = i;
        if (n->removed || !vm->q[i].code) continue;
        apt_run(vm, n, vm->q[i].mv, vm->q[i].code);
    }
    vm->nq = 0;
    vm->qcur = -1;
}
static void run_events(AptNode *n, uint32_t flag) {
    for (int i = 0; i < n->nev; i++)
        if (n->ev[i].flags & flag) apt_run(&g_vm, n, n->ev_mv ? n->ev_mv : n->mv, n->ev[i].code);
}

/* ---------------------------------------------------------------- timelines */
static AptMovie *clip_movie(const AptNode *n) {
    return n->mv;
}
static AptMovie *movie_get(const char *url);
/* an imported character: the library movie ("lib/snCont" -> lib/snCont.big, kept in the cache) and its export */
static int import_resolve(AptMovie **mv, int *ch) {
    AptChar *c = &(*mv)->chars[*ch];
    if (!c->imp_lib) return 0;
    if (!c->imp_tried) {
        c->imp_tried = 1;
        AptMovie *lib = movie_get(c->imp_lib);
        if (lib) {
            uint32_t moff = rd32(lib->cst + 0x14), ne = apt_u32_at(lib, moff + 48), ep = apt_u32_at(lib, moff + 52);
            for (uint32_t k = 0; ne < 4096 && k < ne && ep + 8 * k + 8 <= lib->apt_size; k++)
                if (!strcmp(apt_str_at(lib, apt_u32_at(lib, ep + 8 * k)), c->imp_name)) {
                    c->imp_mv = lib;
                    c->imp_ch = (int)apt_u32_at(lib, ep + 8 * k + 4);
                    break;
                }
        }
        if (!c->imp_mv)
            tracef("apt: %s: import %s of %s not found", (*mv)->name, c->imp_name ? c->imp_name : "", c->imp_lib);
    }
    if (!c->imp_mv || c->imp_ch < 0 || c->imp_ch >= c->imp_mv->nchars) return -1;
    *mv = c->imp_mv;
    *ch = c->imp_ch;
    return 1;
}
static void colour_from(uint32_t c, float o[4]) {
    o[0] = (c >> 16 & 255) / 255.0f;
    o[1] = (c >> 8 & 255) / 255.0f;
    o[2] = (c & 255) / 255.0f;
    o[3] = (c >> 24 & 255) / 255.0f;
}
static void apply_place_props(AptNode *n, const AptItem *it, int fresh) {
    if (it->flags & 4) {
        if (!n->script_moved || fresh) {
            memcpy(n->m, it->m, sizeof n->m);
            n->xf_ok = 0;
        }
    } else if (fresh) {
        n->m[0] = n->m[3] = 1;
        n->m[1] = n->m[2] = n->m[4] = n->m[5] = 0;
        n->xf_ok = 0;
    }
    if (it->flags & 8) {
        colour_from(it->mul, n->mul);
        float a[4];
        colour_from(it->add, a);
        for (int i = 0; i < 4; i++) n->add[i] = a[i];
    }
    if (it->flags & 0x10) n->ratio = it->ratio;
    if ((it->flags & 0x20) && it->name) n->name = apt_str_perm(it->name);
}
static void clip_enter_first(AptNode *n);
/* (src: the frame's PlaceObject the node stands for, when `it` is a copy of it with changes) */
static AptNode *place_new(AptNode *parent, const AptItem *it, const AptItem *src) {
    AptMovie *mv = clip_movie(parent);
    if (!mv || it->ch < 0 || it->ch >= mv->nchars) return NULL;
    int chi = it->ch;
    if (mv->chars[chi].imp_lib && import_resolve(&mv, &chi) <= 0) return NULL;
    const AptChar *c = &mv->chars[chi];
    int kind = c->type == CH_SPRITE ? NK_CLIP : c->type == CH_SHAPE ? NK_SHAPE : c->type == CH_TEXT ? NK_TEXT : -1;
    if (kind < 0) {
        tracef("apt: %s: character %d of type %d placed (not drawn)", mv->name, chi, c->type);
        return NULL;
    }
    AptNode *n = node_new(kind, mv, chi, parent);
    if (!n) return NULL;
    n->pch = it->ch; /* (the placing movie's id, for the frame's comparisons) */
    n->placed_by = src;
#ifdef APT_DEBUG
    {
        extern int apt_debug_calls;
        if (apt_debug_calls && it->name)
            tracef("  place %s in %s (frame %d)", it->name, apt_node_path(&g_vm, parent)->s, parent->cur);
    }
#endif
    n->depth = it->depth;
    n->clipdepth = it->clipdepth;
    apply_place_props(n, it, 1);
    /* (the clip events are the placing movie's code) */
    n->ev = it->ev;
    n->nev = it->nev;
    n->ev_mv = clip_movie(parent);
    kid_insert(parent, n);
    if (kind == NK_TEXT) n->text = apt_str_perm(c->content ? c->content : "");
    if (kind == NK_CLIP) {
        n->frames = c->frames;
        n->nframes = c->nframes;
        n->playing = 1;
        run_events(n, 0x200); /* onClipEvent(initialize): the components' parameters */
        clip_enter_first(n);
    }
    return n;
}
static void apply_frame(AptNode *n, int f, int actions) {
    if (f < 0 || f >= n->nframes) return;
    const AptFrame *fr = &n->frames[f];
    /* the frame's own actions first (the children's first frames follow) */
    if (actions)
        for (int j = 0; j < fr->n; j++) {
            const AptItem *it = &fr->items[j];
            if (it->type == FI_ACTION)
                queue_kind(n, n->mv, it->code, 1);
            else if (it->type == FI_INITACTION)
                queue(n, n->mv, it->code);
        }
    for (int j = 0; j < fr->n; j++) {
        const AptItem *it = &fr->items[j];
        if (it->type == FI_PLACE) {
            AptNode *e = kid_at_depth(n, it->depth);
            if ((it->flags & 2) && !(it->flags & 1)) {
                if (e) kid_remove(n, e);
                place_new(n, it, it);
            } else if (it->flags & 1) {
                if (!e) {
                    if (it->flags & 2) place_new(n, it, it);
                    continue;
                }
                if ((it->flags & 2) && it->ch != e->pch) {
                    AptItem t = *it;
                    if (!(t.flags & 4)) {
                        memcpy(t.m, e->m, sizeof t.m);
                        t.flags |= 4;
                    }
                    kid_remove(n, e);
                    place_new(n, &t, it);
                } else
                    apply_place_props(e, it, 0);
            }
        } else if (it->type == FI_REMOVE) {
            AptNode *e = kid_at_depth(n, it->depth);
            if (e) kid_remove(n, e);
        }
    }
}
static void clip_enter_first(AptNode *n) {
    n->cur = 0;
    n->born = g_tick;
    apply_frame(n, 0, 1);
    if (!n->load_done) {
        n->load_done = 1;
        for (int i = 0; i < n->nev; i++)
            if (n->ev[i].flags & 0x01) queue(n, n->ev_mv ? n->ev_mv : n->mv, n->ev[i].code);
    }
}
/* going back: the display list rebuilt for `frame` from the first frame; objects at the same depth with the same
 * character stay (Flash's rule: their state and script-set positions are kept) */
static void clip_rebuild(AptNode *n, int frame) {
    typedef struct {
        const AptItem *place;
        AptItem cur;
        int alive;
    } Want;
    Want *w = calloc(256, sizeof *w);
    int nw = 0;
    if (!w) return;
    for (int f = 0; f <= frame && f < n->nframes; f++) {
        const AptFrame *fr = &n->frames[f];
        for (int j = 0; j < fr->n; j++) {
            const AptItem *it = &fr->items[j];
            if (it->type != FI_PLACE && it->type != FI_REMOVE) continue;
            int k = -1;
            for (int i = 0; i < nw; i++)
                if (w[i].alive && w[i].cur.depth == it->depth) {
                    k = i;
                    break;
                }
            if (it->type == FI_REMOVE) {
                if (k >= 0) w[k].alive = 0;
                continue;
            }
            if ((it->flags & 2) && !(it->flags & 1)) {
                if (k >= 0) w[k].alive = 0;
                if (nw < 256) {
                    w[nw].place = it;
                    w[nw].cur = *it;
                    w[nw].alive = 1;
                    nw++;
                }
            } else if (k >= 0) {
                AptItem *c = &w[k].cur;
                if (it->flags & 2) {
                    if (it->ch != c->ch) w[k].place = it; /* (a new object there, as apply_frame makes) */
                    c->ch = it->ch;
                    c->ev = it->ev;
                    c->nev = it->nev;
                }
                if (it->flags & 4) memcpy(c->m, it->m, sizeof c->m);
                if (it->flags & 8) {
                    c->mul = it->mul;
                    c->add = it->add;
                }
                if (it->flags & 0x20) c->name = it->name;
                c->flags |= it->flags & 0x3c;
            }
        }
    }
    for (int i = n->nkids - 1; i >= 0; i--) {
        AptNode *k = n->kids[i];
        int keep = -1;
        /* GERA: and made by that frame's own PlaceObject: an object placed after `frame` goes even with the same
         * character at the same depth (snPause's restart prompt left its No / Yes as the menu's button5 / button4,
         * labels and all, after its No went back to "mainIntro") */
        for (int j = 0; j < nw; j++)
            if (w[j].alive && w[j].cur.depth == k->depth && w[j].cur.ch == k->pch &&
                (!k->placed_by || k->placed_by == w[j].place)) {
                keep = j;
                break;
            }
        if (keep < 0) {
            kid_remove(n, k);
            continue;
        }
        apply_place_props(k, &w[keep].cur, 0);
        w[keep].alive = 2; /* (kept) */
    }
    for (int j = 0; j < nw; j++)
        if (w[j].alive == 1) {
            AptItem t = w[j].cur;
            t.flags = (t.flags & ~1u) | 2;
            place_new(n, &t, w[j].place);
        }
    free(w);
    const AptFrame *fr = &n->frames[frame];
    for (int j = 0; j < fr->n; j++)
        if (fr->items[j].type == FI_ACTION) queue_kind(n, n->mv, fr->items[j].code, 1);
}
void apt_clip_goto(AptVM *vm, AptNode *n, int frame, int play) {
    (void)vm;
    if (!n || n->kind != NK_CLIP || n->removed || !n->nframes) return;
    if (frame < 0) frame = 0;
    if (frame >= n->nframes) frame = n->nframes - 1;
    if (frame == n->cur) {
        n->playing = play;
        return;
    }
    queue_drop_frames(n);
    if (frame > n->cur) {
        for (int f = n->cur + 1; f <= frame; f++) apply_frame(n, f, f == frame);
    } else
        clip_rebuild(n, frame);
    n->cur = frame;
    n->playing = play;
}
int apt_clip_label(const AptNode *n, const char *label) {
    const AptChar *c = n->def;
    if (!c) return -1;
    /* GERA: the Button Layout page (pgButOp) shows its PS2 controller diagram. Its initButtonConfig
     * goes to buttonOptionShow's frame _global.platform + the layout's index, "XBOX0".."XBOX7" (the only such labels
     * in the movies); the same layout's PS2 frame is "PS2<n>" with the PS2 list's index (Precision 0, Classic 1, Angel
     * 2, Lefty Precision 4, Lefty Classic 5, Lefty Angel 6; the Xbox's V2 layouts, which GERA skips, as their plain
     * ones). The PS2 diagram has the same buttons in the same places. */
    if (!strncmp(label, "XBOX", 4) && label[4] >= '0' && label[4] <= '7' && !label[5]) {
        static const char PS2[8] = { '0', '0', '1', '4', '4', '5', '2', '6' };
        char l2[8] = { 'P', 'S', '2', PS2[label[4] - '0'], 0 };
        for (int i = 0; i < c->nlabels; i++)
            if (!strcmp(c->labels[i], l2)) return c->label_frame[i];
    }
    for (int i = 0; i < c->nlabels; i++)
        if (!strcasecmp(c->labels[i], label)) return c->label_frame[i];
    return -1;
}
static AptNode *g_root;
static struct {
    AptNode *n;
    char url[64];
} g_loads[8];
static int g_nloads;
/* GERA: movies loaded in place of others (apt_url_remap; the pause menu's options list) */
static struct {
    char from[48], to[48];
    int hit;
} g_remap[4];
static int g_nremap;
void apt_url_remap(const char *const *pairs, int n) {
    g_nremap = 0;
    memset(g_remap, 0, sizeof g_remap);
    for (int i = 0; i < n && g_nremap < 4; i++) {
        snprintf(g_remap[g_nremap].from, sizeof g_remap[0].from, "%s", pairs[2 * i]);
        snprintf(g_remap[g_nremap].to, sizeof g_remap[0].to, "%s", pairs[2 * i + 1]);
        g_remap[g_nremap].hit = 0;
        g_nremap++;
    }
}
int apt_url_remap_taken(const char *from) {
    for (int i = 0; i < g_nremap; i++)
        if (!strcasecmp(from, g_remap[i].from) && g_remap[i].hit) {
            g_remap[i].hit = 0;
            return 1;
        }
    return 0;
}
void apt_load_movie(AptVM *vm, AptNode *target, const char *url) {
    (void)vm;
    if (!target || target->kind != NK_CLIP) return;
    for (int i = 0; i < g_nremap; i++)
        if (!strcasecmp(url, g_remap[i].from)) {
            tracef("apt: loadMovie %s: %s in its place", url, g_remap[i].to);
            g_remap[i].hit = 1;
            url = g_remap[i].to;
            break;
        }
#ifdef APT_DEBUG
    { /* (host checks) APT_REMAP="from=to": one movie loaded in place of another */
        const char *r = getenv("APT_REMAP"), *eq = r ? strchr(r, '=') : NULL;
        if (eq && strlen(url) == (size_t)(eq - r) && !strncasecmp(url, r, (size_t)(eq - r))) url = eq + 1;
    }
#endif
    for (int i = 0; i < g_nloads; i++)
        if (g_loads[i].n == target) {
            snprintf(g_loads[i].url, sizeof g_loads[i].url, "%s", url);
            return;
        }
    if (g_nloads < 8) {
        g_loads[g_nloads].n = target;
        snprintf(g_loads[g_nloads].url, sizeof g_loads[0].url, "%s", url);
        g_nloads++;
    }
}
/* loadMovie: the movie replaces the clip's timeline next frame */
static void do_loads(void) {
    for (int i = 0; i < g_nloads; i++) {
        AptNode *n = g_loads[i].n;
        if (n->removed) continue;
        if (!g_loads[i].url[0]) {
            kids_clear(n);
            n->nframes = 0;
            n->frames = NULL;
            continue;
        }
        AptMovie *mv = movie_get(g_loads[i].url);
        if (!mv) continue;
        tracef("apt: loadMovie %s into %s", g_loads[i].url, n->name ? n->name->s : "?");
        kids_clear(n);
        if (n->obj) n->obj->nprops = 0; /* a fresh timeline: the old variables go */
        n->mv = mv;
        n->ch = 0;
        n->def = &mv->chars[0];
        n->frames = mv->chars[0].frames;
        n->nframes = mv->chars[0].nframes;
        n->loaded_root = 1;
        n->playing = 1;
        n->cur = -1;
        n->load_done = 0;
        clip_enter_first(n);
    }
    g_nloads = 0;
}
static void advance(AptNode *n) {
    if (n->removed) return;
    if (n->kind == NK_CLIP && n->playing && n->born != g_tick && n->nframes > 1) {
        int next = n->cur + 1;
        if (next >= n->nframes) next = 0;
        int was = n->cur;
        apt_clip_goto(&g_vm, n, next, 1);
        if (next == 0 && was != 0) n->playing = 1;
    }
    int nk = n->nkids;
    AptNode *snap[256];
    if (nk > 256) nk = 256;
    memcpy(snap, n->kids, (size_t)nk * sizeof(AptNode *));
    for (int i = 0; i < nk; i++)
        if (!snap[i]->removed && snap[i]->parent == n) advance(snap[i]);
}
static void enter_frame(AptNode *n) {
    if (n->removed) return;
    if (n->kind == NK_CLIP) {
        run_events(n, 0x02); /* onClipEvent(enterFrame) */
        if (n->obj) {
            AptProp *p = apt_own(n->obj, g_vm.s_onEnterFrame);
            if (p && p->v.t == AV_OBJ) apt_call(&g_vm, p->v, av_obj(n->obj), 0, NULL);
        }
    }
    int nk = n->nkids;
    AptNode *snap[256];
    if (nk > 256) nk = 256;
    memcpy(snap, n->kids, (size_t)nk * sizeof(AptNode *));
    for (int i = 0; i < nk; i++)
        if (!snap[i]->removed && snap[i]->parent == n) enter_frame(snap[i]);
}
static void key_events(AptNode *n, uint32_t flag) {
    if (n->removed) return;
    if (n->kind == NK_CLIP) run_events(n, flag);
    int nk = n->nkids;
    AptNode *snap[256];
    if (nk > 256) nk = 256;
    memcpy(snap, n->kids, (size_t)nk * sizeof(AptNode *));
    for (int i = 0; i < nk; i++)
        if (!snap[i]->removed && snap[i]->parent == n) key_events(snap[i], flag);
}
static void grave_empty(void) {
    for (int i = 0; i < g_ngrave; i++) node_free(g_grave[i]);
    g_ngrave = 0;
}

/* ---------------------------------------------------------------- script properties of clips and text fields */
static int key_is(const AptStr *k, const char *s) {
    return k->len == strlen(s) && !strncasecmp(k->s, s, k->len);
}
AptStr *apt_node_path(AptVM *vm, AptNode *n) {
    char b[256] = "", t[256];
    for (AptNode *p = n; p; p = p->parent) {
        const char *nm = p == g_root ? "_level0" : p->name ? p->name->s : "instance";
        size_t ln = strlen(nm), lb = strlen(b);
        if (ln + 1 + lb >= sizeof t) break; /* (no movie nests that deep) */
        memcpy(t, nm, ln);
        if (lb) {
            t[ln] = '.';
            memcpy(t + ln + 1, b, lb + 1);
        } else
            t[ln] = 0;
        memcpy(b, t, strlen(t) + 1);
    }
    return apt_strz(vm, b);
}
static float mat_sx(const AptNode *n) {
    return sqrtf(n->m[0] * n->m[0] + n->m[1] * n->m[1]);
}
static float mat_sy(const AptNode *n) {
    return sqrtf(n->m[2] * n->m[2] + n->m[3] * n->m[3]);
}
static float mat_rot(const AptNode *n) {
    return atan2f(n->m[1], n->m[0]) * 57.2957795f;
}
/* the transform's parts as a script sees them: taken out of the matrix once, then kept (n->xf_*). Decomposing the
 * matrix on every set lost the facing once a scale reached 0 (atan2(0, -0) = 180 degrees): the volume sliders' fill,
 * dragged to 0 and back, grew to the left out of its bar */
static void xf_take(AptNode *n) {
    if (n->xf_ok) return;
    n->xf_sx = mat_sx(n);
    n->xf_sy = mat_sy(n);
    n->xf_rot = mat_rot(n);
    n->xf_ky = atan2f(-n->m[2], n->m[3]) - atan2f(n->m[1], n->m[0]); /* (the skew) */
    n->xf_ok = 1;
}
static void mat_set(AptNode *n, float sx, float sy, float rot) {
    xf_take(n);
    n->xf_sx = sx;
    n->xf_sy = sy;
    n->xf_rot = rot;
    float r = rot * 0.0174532925f, c = cosf(r), s = sinf(r), ky = n->xf_ky;
    n->m[0] = sx * c;
    n->m[1] = sx * s;
    n->m[2] = -sy * sinf(r + ky);
    n->m[3] = sy * cosf(r + ky);
}
/* a clip's or text field's bounds in its parent's space, as the original's _width / _height (the clip's, then its
 * children's): the node's matrix, then every descendant's shape / text rectangle through the matrices
 * down to it. A child placed with a clip depth (a mask) is left out; _visible does not matter. Nothing inside: the
 * empty box {1e9, 1e9, -1e9, -1e9} (an extent below 0, read as 0). GERA had a clip's _width / _height as 0 and a
 * shape's as its rectangle times the scale: the Unlocked Content list (pgUnloc's mcUnlockableList) spaces its rows by
 * button0._height, so every row was drawn on the first */
static void mat_mul(float o[6], const float P[6], const float L[6]);
static void bounds_walk(const AptNode *n, const float pm[6], float b[4]) {
    float m[6];
    mat_mul(m, pm, n->m);
    if (n->kind == NK_CLIP) {
        for (int i = 0; i < n->nkids; i++)
            if (!n->kids[i]->removed && n->kids[i]->clipdepth < 0) bounds_walk(n->kids[i], m, b);
        return;
    }
    if (!n->def || (n->def->type != CH_SHAPE && n->def->type != CH_TEXT)) return;
    const float *r = n->def->bounds;
    const float cx[4] = { r[0], r[2], r[2], r[0] }, cy[4] = { r[1], r[1], r[3], r[3] };
    for (int i = 0; i < 4; i++) {
        float x = m[0] * cx[i] + m[2] * cy[i] + m[4], y = m[1] * cx[i] + m[3] * cy[i] + m[5];
        if (x < b[0]) b[0] = x;
        if (x > b[2]) b[2] = x;
        if (y < b[1]) b[1] = y;
        if (y > b[3]) b[3] = y;
    }
}
static void node_bounds(const AptNode *n, float b[4]) {
    static const float id[6] = { 1, 0, 0, 1, 0, 0 };
    b[0] = b[1] = 1e9f;
    b[2] = b[3] = -1e9f;
    bounds_walk(n, id, b);
}
AptVal apt_text_get(AptVM *vm, AptNode *n) {
    const char *var = n->def ? n->def->var : NULL;
    if (var && *var && n->parent) {
        AptVal v = apt_getvar_path(vm, n->parent, var);
        if (v.t != AV_UNDEF) return av_strv(apt_to_str(vm, v));
    }
    return av_strv(n->text ? n->text : vm->s_empty);
}
void apt_text_set(AptVM *vm, AptNode *n, AptVal v) {
    AptStr *s = apt_to_str(vm, v);
    n->text = s;
    const char *var = n->def ? n->def->var : NULL;
    if (var && *var && n->parent) {
        AptObj *po = apt_node_obj(vm, n->parent);
        if (!strchr(var, '.') && po) apt_own_set(vm, po, apt_strz(vm, var), av_strv(s));
    }
}
int apt_clip_prop_get(AptVM *vm, AptNode *n, const AptStr *k, AptVal *out) {
    if (!k->len || k->s[0] != '_') {
        if (n->kind == NK_TEXT && key_is(k, "text")) {
            *out = apt_text_get(vm, n);
            return 1;
        }
        return 0;
    }
    if (key_is(k, "_x")) {
        *out = av_float(n->m[4]);
        return 1;
    }
    if (key_is(k, "_y")) {
        *out = av_float(n->m[5]);
        return 1;
    }
    if (key_is(k, "_xscale")) {
        xf_take(n);
        *out = av_float(n->xf_sx * 100.0f);
        return 1;
    }
    if (key_is(k, "_yscale")) {
        xf_take(n);
        *out = av_float(n->xf_sy * 100.0f);
        return 1;
    }
    if (key_is(k, "_rotation")) {
        xf_take(n);
        *out = av_float(n->xf_rot);
        return 1;
    }
    if (key_is(k, "_alpha")) {
        *out = av_float(n->alpha);
        return 1;
    }
    if (key_is(k, "_visible")) {
        *out = av_bool(n->visible);
        return 1;
    }
    if (key_is(k, "_name")) {
        *out = av_strv(n->name ? n->name : vm->s_empty);
        return 1;
    }
    if (key_is(k, "_parent")) {
        *out = n->parent ? av_obj(apt_node_obj(vm, n->parent)) : av_undef();
        return 1;
    }
    if (key_is(k, "_currentframe")) {
        *out = av_int(n->cur + 1);
        return 1;
    }
    if (key_is(k, "_totalframes") || key_is(k, "_framesloaded")) {
        *out = av_int(n->nframes);
        return 1;
    }
    if (key_is(k, "_target")) {
        *out = av_strv(apt_node_path(vm, n));
        return 1;
    }
    if (key_is(k, "_width") || key_is(k, "_height")) { /* (getter ids 9 / 10, at least 0) */
        float b[4];
        node_bounds(n, b);
        float e = key_is(k, "_width") ? b[2] - b[0] : b[3] - b[1];
        *out = av_float(e < 0.0f ? 0.0f : e);
        return 1;
    }
    return 0;
}
int apt_clip_prop_set(AptVM *vm, AptNode *n, const AptStr *k, AptVal v) {
    if (!k->len || k->s[0] != '_') {
        if (n->kind == NK_TEXT && key_is(k, "text")) {
            apt_text_set(vm, n, v);
            return 1;
        }
        return 0;
    }
    float f = apt_to_float(v);
    if (key_is(k, "_x")) {
        n->m[4] = f;
        n->script_moved = 1;
        return 1;
    }
    if (key_is(k, "_y")) {
        n->m[5] = f;
        n->script_moved = 1;
        return 1;
    }
    if (key_is(k, "_xscale")) {
        xf_take(n);
        mat_set(n, f * 0.01f, n->xf_sy, n->xf_rot);
        n->script_moved = 1;
        return 1;
    }
    if (key_is(k, "_yscale")) {
        xf_take(n);
        mat_set(n, n->xf_sx, f * 0.01f, n->xf_rot);
        n->script_moved = 1;
        return 1;
    }
    if (key_is(k, "_rotation")) {
        xf_take(n);
        mat_set(n, n->xf_sx, n->xf_sy, f);
        n->script_moved = 1;
        return 1;
    }
    /* (setter cases 8 / 9) the scale that makes the bounds' extent the value: below 0 ignored, 0 taken as 1e-4, the
     * factor at least 1e-4; an extent of exactly 0 leaves it (an empty clip's -2e9 does not, as in the original) */
    if (key_is(k, "_width") || key_is(k, "_height")) {
        int w = key_is(k, "_width");
        if (!(f >= 0.0f)) return 1;
        if (f == 0.0f) f = 1e-4f;
        float b[4];
        node_bounds(n, b);
        float e = w ? b[2] - b[0] : b[3] - b[1];
        if (e == 0.0f) return 1;
        float s = f / e;
        if (s < 1e-4f) s = 1e-4f;
        xf_take(n);
        if (w)
            mat_set(n, s * n->xf_sx, n->xf_sy, n->xf_rot);
        else
            mat_set(n, n->xf_sx, s * n->xf_sy, n->xf_rot);
        n->script_moved = 1;
        return 1;
    }
    if (key_is(k, "_alpha")) {
        n->alpha = f;
        return 1;
    }
    if (key_is(k, "_visible")) {
        n->visible = apt_truth(v) || (v.t == AV_STR && !strcasecmp(v.s->s, "true"));
        return 1;
    }
    if (key_is(k, "_name")) {
        n->name = apt_to_str(vm, v);
        return 1;
    }
    return 0;
}

/* ---------------------------------------------------------------- MovieClip methods */
static AptNode *self_clip(AptVal t) {
    return t.t == AV_OBJ && t.o->cls == OC_CLIP ? t.o->node : NULL;
}
static void goto_arg(AptVM *vm, AptNode *n, AptVal f, int play) {
    if (!n) return;
    int fr;
    if (f.t == AV_STR) {
        char *e;
        long v = strtol(f.s->s, &e, 10);
        if (*f.s->s && !*e)
            fr = (int)v - 1;
        else {
            fr = apt_clip_label(n, f.s->s);
            if (fr < 0) {
                tracef("apt: no frame labelled '%s' in %s", f.s->s, apt_node_path(vm, n)->s);
                return;
            }
        }
    } else
        fr = apt_to_int(f) - 1;
    apt_clip_goto(vm, n, fr, play);
}
#define ARG(i) ((i) < argc ? argv[i] : av_undef())
static AptVal m_gotoAndStop(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    goto_arg(vm, self_clip(t), ARG(0), 0);
    return av_undef();
}
static AptVal m_gotoAndPlay(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    goto_arg(vm, self_clip(t), ARG(0), 1);
    return av_undef();
}
static AptVal m_play(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)vm;
    (void)s;
    (void)argc;
    (void)argv;
    AptNode *n = self_clip(t);
    if (n) n->playing = 1;
    return av_undef();
}
static AptVal m_stop(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)vm;
    (void)s;
    (void)argc;
    (void)argv;
    AptNode *n = self_clip(t);
    if (n) n->playing = 0;
    return av_undef();
}
static AptVal m_next(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    (void)argc;
    (void)argv;
    AptNode *n = self_clip(t);
    if (n) apt_clip_goto(vm, n, n->cur + 1, 0);
    return av_undef();
}
static AptVal m_prev(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    (void)argc;
    (void)argv;
    AptNode *n = self_clip(t);
    if (n) apt_clip_goto(vm, n, n->cur - 1, 0);
    return av_undef();
}
static AptVal m_loadMovie(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    AptNode *n = self_clip(t);
    if (n) apt_load_movie(vm, n, apt_to_str(vm, ARG(0))->s);
    return av_undef();
}
static AptVal m_unloadMovie(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    (void)argc;
    (void)argv;
    AptNode *n = self_clip(t);
    if (n) apt_load_movie(vm, n, "");
    return av_undef();
}
static AptVal m_bytes(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)vm;
    (void)s;
    (void)t;
    (void)argc;
    (void)argv;
    return av_int(100);
}
static AptVal m_getDepth(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)vm;
    (void)s;
    (void)argc;
    (void)argv;
    AptNode *n = self_clip(t);
    return n ? av_int(n->depth) : av_undef();
}
static AptVal m_getURL(AptVM *vm, AptObj *s, AptVal t, int argc, const AptVal *argv) {
    (void)s;
    (void)t;
    AptStr *u = apt_to_str(vm, ARG(0));
    if (!strncmp(u->s, "FSCommand:", 10)) apt_fscommand(vm, u->s + 10, apt_to_str(vm, ARG(1))->s);
    return av_undef();
}
void apt_clip_natives(AptVM *vm, AptObj *cp, AptObj *tp) {
    apt_define_native(vm, cp, "gotoAndStop", m_gotoAndStop);
    apt_define_native(vm, cp, "gotoAndPlay", m_gotoAndPlay);
    apt_define_native(vm, cp, "play", m_play);
    apt_define_native(vm, cp, "stop", m_stop);
    apt_define_native(vm, cp, "nextFrame", m_next);
    apt_define_native(vm, cp, "prevFrame", m_prev);
    apt_define_native(vm, cp, "loadMovie", m_loadMovie);
    apt_define_native(vm, cp, "unloadMovie", m_unloadMovie);
    apt_define_native(vm, cp, "getBytesLoaded", m_bytes);
    apt_define_native(vm, cp, "getBytesTotal", m_bytes);
    apt_define_native(vm, cp, "getDepth", m_getDepth);
    apt_define_native(vm, cp, "getURL", m_getURL);
    (void)tp;
}
extern void apt_gc_mark_obj(AptObj *o);
extern void apt_gc_mark_str(AptStr *s);
static void mark_tree(AptNode *n) {
    if (n->obj) apt_gc_mark_obj(n->obj);
    apt_gc_mark_str(n->name);
    apt_gc_mark_str(n->text);
    for (int i = 0; i < n->nkids; i++) mark_tree(n->kids[i]);
}
void apt_mark_display(AptVM *vm) {
    (void)vm;
    if (g_root) mark_tree(g_root);
}

/* ---------------------------------------------------------------- text: the TrueType font, a glyph atlas */
#define ATLAS 512
typedef struct {
    uint32_t cp;
    uint16_t px;
    int16_t x, y, w, h, ox, oy;
    float adv;
} Glyph;
static Glyph *g_gl;
static int g_ngl, g_cgl;
static uint8_t *g_atlas;
static int g_ax, g_ay, g_arow, g_atex, g_adirty;
static const Glyph *glyph(uint32_t cp, int px) {
    for (int i = 0; i < g_ngl; i++)
        if (g_gl[i].cp == cp && g_gl[i].px == px) return &g_gl[i];
    if (!g_font_ok || !g_atlas) return NULL;
    float sc = stbtt_ScaleForMappingEmToPixels(&g_font, (float)px);
    int x0, y0, x1, y1, adv, lsb;
    stbtt_GetCodepointBitmapBox(&g_font, (int)cp, sc, sc, &x0, &y0, &x1, &y1);
    stbtt_GetCodepointHMetrics(&g_font, (int)cp, &adv, &lsb);
    int w = x1 - x0, h = y1 - y0;
    if (w < 0) w = 0;
    if (h < 0) h = 0;
    if (g_ax + w + 1 > ATLAS) {
        g_ax = 1;
        g_ay += g_arow + 1;
        g_arow = 0;
    }
    if (g_ay + h + 1 > ATLAS) { /* full: start again (the next frame re-adds what it draws) */
        memset(g_atlas, 0, ATLAS * ATLAS * 4);
        g_ngl = 0;
        g_ax = g_ay = 1;
        g_arow = 0;
        for (int i = 0; i < ATLAS * ATLAS; i++) {
            g_atlas[i * 4] = g_atlas[i * 4 + 1] = g_atlas[i * 4 + 2] = 255;
        }
    }
    if (g_ngl == g_cgl) {
        int c = g_cgl ? g_cgl * 2 : 256;
        Glyph *n = realloc(g_gl, (size_t)c * sizeof *n);
        if (!n) return NULL;
        g_gl = n;
        g_cgl = c;
    }
    Glyph *g = &g_gl[g_ngl++];
    g->cp = cp;
    g->px = (uint16_t)px;
    g->x = (int16_t)g_ax;
    g->y = (int16_t)g_ay;
    g->w = (int16_t)w;
    g->h = (int16_t)h;
    g->ox = (int16_t)x0;
    g->oy = (int16_t)y0;
    g->adv = adv * sc;
    if (w && h) {
        uint8_t *tmp = malloc((size_t)w * h);
        if (tmp) {
            stbtt_MakeCodepointBitmap(&g_font, tmp, w, h, w, sc, sc, (int)cp);
            for (int yy = 0; yy < h; yy++)
                for (int xx = 0; xx < w; xx++) g_atlas[((g_ay + yy) * ATLAS + g_ax + xx) * 4 + 3] = tmp[yy * w + xx];
            free(tmp);
        }
        g_adirty = 1;
    }
    g_ax += w + 1;
    if (h > g_arow) g_arow = h;
    return g;
}
static uint32_t utf8_next(const char **p) {
    const uint8_t *s = (const uint8_t *)*p;
    uint32_t c = *s++;
    if (c >= 0xc0 && c < 0xe0 && (*s & 0xc0) == 0x80) {
        c = (c & 0x1f) << 6 | (*s++ & 0x3f);
    } else if (c >= 0xe0 && c < 0xf0 && (s[0] & 0xc0) == 0x80 && (s[1] & 0xc0) == 0x80) {
        c = (c & 0x0f) << 12 | (s[0] & 0x3f) << 6 | (s[1] & 0x3f);
        s += 2;
    }
    *p = (const char *)s;
    return c;
}

/* ---------------------------------------------------------------- the draw list */
static float *g_vx;
static uint8_t *g_vc;
static int g_nv, g_cv;
static AptBatch *g_b;
static int g_nb, g_cb;
static float g_ss, g_sox, g_soy; /* stage -> screen */
static float g_backdrop;         /* GERA: apt_set_backdrop */
static int vertices_reserve(int n) {
    if (g_nv + n <= g_cv) return 1;
    int c = g_cv ? g_cv : 4096;
    while (c < g_nv + n) c *= 2;
    float *v = realloc(g_vx, (size_t)c * 4 * sizeof(float));
    if (!v) return 0;
    g_vx = v;
    uint8_t *cc = realloc(g_vc, (size_t)c * 4);
    if (!cc) return 0;
    g_vc = cc;
    g_cv = c;
    return 1;
}
static AptBatch *batch(int tex, const float add[4]) {
    if (g_nb == g_cb) {
        int c = g_cb ? g_cb * 2 : 64;
        AptBatch *b = realloc(g_b, (size_t)c * sizeof *b);
        if (!b) return NULL;
        g_b = b;
        g_cb = c;
    }
    AptBatch *b = &g_b[g_nb++];
    b->tex = tex;
    b->nv = 0;
    b->xyuv = (const float *)(uintptr_t)(size_t)g_nv;
    b->rgba = NULL;
    for (int i = 0; i < 4; i++) b->add[i] = add[i];
    return b;
}
static void push_vertex(const float W[6], float x, float y, float u, float v, const float c[4]) {
    float X = W[0] * x + W[2] * y + W[4], Y = W[1] * x + W[3] * y + W[5];
    float *o = g_vx + g_nv * 4;
    uint8_t *cc = g_vc + g_nv * 4;
    o[0] = X * g_ss + g_sox;
    o[1] = Y * g_ss + g_soy;
    o[2] = u;
    o[3] = v;
    for (int i = 0; i < 4; i++) {
        float f = c[i] < 0 ? 0 : c[i] > 1 ? 1 : c[i];
        cc[i] = (uint8_t)(f * 255.0f + 0.5f);
    }
    g_nv++;
}
static void mat_mul(float o[6], const float P[6], const float L[6]) { /* o = P x L (L applied first) */
    float r[6];
    r[0] = P[0] * L[0] + P[2] * L[1];
    r[1] = P[1] * L[0] + P[3] * L[1];
    r[2] = P[0] * L[2] + P[2] * L[3];
    r[3] = P[1] * L[2] + P[3] * L[3];
    r[4] = P[0] * L[4] + P[2] * L[5] + P[4];
    r[5] = P[1] * L[4] + P[3] * L[5] + P[5];
    memcpy(o, r, sizeof r);
}
static void draw_shape(AptNode *n, const float W[6], const float mul[4], const float add[4]) {
    const AptChar *c = n->def;
    if (!c) return;
    for (int k = 0; k < c->nmesh; k++) {
        const AptMesh *m = &c->mesh[k];
        int tex = 0;
        float tw = 1, th = 1;
        if (m->tex >= 0) {
            tex = movie_tex(n->mv, m->tex);
            if (tex) {
                tw = (float)n->mv->tex[m->tex].w;
                th = (float)n->mv->tex[m->tex].h;
            }
        }
        float col[4];
        for (int i = 0; i < 4; i++) col[i] = m->col[i] * mul[i];
        if (m->ni < 3 || !vertices_reserve((m->ni - 2) * 3)) continue;
        AptBatch *b = batch(tex, add);
        if (!b) return;
        int v0 = g_nv;
        for (int i = 2; i < m->ni; i++) {
            int a = m->idx[i - 2], bb = m->idx[i - 1], cc = m->idx[i];
            if (a == bb || bb == cc || a == cc || a >= m->nv || bb >= m->nv || cc >= m->nv) continue;
            if (i & 1) {
                int t = a;
                a = bb;
                bb = t;
            }
            int id[3] = { a, bb, cc };
            for (int q = 0; q < 3; q++) {
                float x = m->xy[id[q] * 2], y = m->xy[id[q] * 2 + 1];
                float u = 0, v = 0;
                if (tex) {
                    u = (m->tm[0] * x + m->tm[2] * y + m->tm[4]) / tw;
                    v = (m->tm[1] * x + m->tm[3] * y + m->tm[5]) / th;
                }
                push_vertex(W, x, y, u, v, col);
            }
        }
        b->nv = g_nv - v0;
        if (!b->nv) g_nb--;
    }
}
/* The text callback sends a string through the token expander only when it starts with '$' or '#'
 * any other string is drawn as UTF-8. The expander walks the whole string:
 *
 *  - a byte other than '$' / '#' is copied as one character (the byte zero-extended, Latin-1);
 *  - a token runs from after the '$' / '#' to the next space, newline or the end (the ending character is copied
 *    as a plain one);
 *  - an empty token (the '$' / '#' followed by a space, a newline or the end) makes the whole output "$" and ends
 *    the walk (wcscpy into the output's start);
 *  - '$KEY': the host's lookup (H.localize: the HUD objectives, LoadSaveMgr's keys, the string
 *    tables); none found: the token itself, '$' included;
 *  - '#KEY': the entry of that id in a table +0x550 (not ported: no campaign string has a '#' token);
 *    none found: "". */
static void tok_put(char *o, size_t *n, size_t cap, uint32_t c) { /* one character as UTF-8 */
    char b[3];
    size_t k;
    if (c < 0x80) {
        b[0] = (char)c;
        k = 1;
    } else if (c < 0x800) {
        b[0] = (char)(0xc0 | c >> 6);
        b[1] = (char)(0x80 | (c & 63));
        k = 2;
    } else {
        b[0] = (char)(0xe0 | c >> 12);
        b[1] = (char)(0x80 | (c >> 6 & 63));
        b[2] = (char)(0x80 | (c & 63));
        k = 3;
    }
    if (*n + k >= cap) return;
    memcpy(o + *n, b, k);
    *n += k;
    o[*n] = 0;
}
static const char *tok_expand(const char *s, char *out, size_t cap) {
    size_t n = 0;
    out[0] = 0;
    while (*s) {
        unsigned char ch = (unsigned char)*s;
        if (ch != '$' && ch != '#') {
            tok_put(out, &n, cap, ch);
            s++;
            continue;
        }
        const char *k = s + 1, *e = k;
        while (*e && *e != ' ' && *e != '\n') e++;
        if (e == k) {
            snprintf(out, cap, "$");
            return out;
        }
        char key[256], loc[1024];
        size_t kl = (size_t)(e - k);
        if (kl > sizeof key - 1) kl = sizeof key - 1;
        memcpy(key, k, kl);
        key[kl] = 0;
        const char *r = ch == '$' ? H.localize(H.u, key, loc, sizeof loc) : "";
        if (r) {
            for (; *r && n + 1 < cap; r++) {
                out[n++] = *r;
            }
            out[n] = 0;
        } /* (the host's text is UTF-8) */
        else
            for (const char *q = s; q < e; q++) tok_put(out, &n, cap, (unsigned char)*q);
        s = e;
    }
    return out;
}
static void draw_text(AptNode *n, const float W[6], const float mul[4], const float add[4]) {
    const AptChar *c = n->def;
    if (!c || !g_font_ok) return;
    AptVal tv = apt_text_get(&g_vm, n);
    const char *s = tv.t == AV_STR ? tv.s->s : "";
    char loc[1024];
    if ((s[0] == '$' || s[0] == '#') && H.localize) s = tok_expand(s, loc, sizeof loc);
    if (!*s) return;
    float sy = sqrtf(W[2] * W[2] + W[3] * W[3]) * g_ss;
    int px = (int)(c->height * sy + 0.5f);
    if (px < 4) return;
    if (px > 96) px = 96;
    float inv = c->height / (float)px; /* atlas pixels -> the field's units */
    float sc = stbtt_ScaleForMappingEmToPixels(&g_font, (float)px);
    int asc, desc, gap;
    stbtt_GetFontVMetrics(&g_font, &asc, &desc, &gap);
    float ascent = asc * sc * inv, lh = (asc - desc + gap) * sc * inv;
    float l = c->bounds[0] + 2.0f, r = c->bounds[2] - 2.0f, top = c->bounds[1] + 2.0f;
    float col[4];
    col[0] = (c->color >> 16 & 255) / 255.0f * mul[0];
    col[1] = (c->color >> 8 & 255) / 255.0f * mul[1];
    col[2] = (c->color & 255) / 255.0f * mul[2];
    col[3] = (c->color >> 24 & 255) / 255.0f * mul[3];
    /* lines: explicit breaks, and word wrap at the field's width */
    typedef struct {
        const char *a, *b;
        float w;
    } Line;
    Line lines[64];
    int nl = 0;
    const char *p = s;
    while (*p && nl < 64) {
        const char *ls = p, *brk = NULL;
        float w = 0, wbrk = 0;
        uint32_t prev = 0;
        while (*p && *p != '\n' && *p != '\r') {
            const char *q = p;
            uint32_t cp = utf8_next(&q);
            const Glyph *g = glyph(cp, px);
            float a = g ? g->adv * inv : 0;
            if (prev) a += stbtt_GetCodepointKernAdvance(&g_font, (int)prev, (int)cp) * sc * inv;
            if (cp == ' ') {
                brk = p;
                wbrk = w;
            }
            if (c->wordwrap && c->multiline && w + a > r - l && brk && p != ls) {
                p = brk + 1;
                w = wbrk;
                break;
            }
            w += a;
            prev = cp;
            p = q;
        }
        const char *le = (brk && p == brk + 1) ? brk : p;
        lines[nl].a = ls;
        lines[nl].b = le;
        lines[nl].w = w;
        nl++;
        if (*p == '\r') {
            p++;
            if (*p == '\n') p++;
        } else if (*p == '\n')
            p++;
        if (!c->multiline) break;
    }
    if (!vertices_reserve(4096)) return;
    if (g_adirty && H.tex_rgba) {
        g_atex = H.tex_rgba(H.u, g_atex, ATLAS, ATLAS, g_atlas);
        g_adirty = 0;
    }
    AptBatch *b = batch(g_atex, add);
    if (!b) return;
    int v0 = g_nv;
    for (int li = 0; li < nl; li++) {
        float x = c->align == 1 ? r - lines[li].w : c->align == 2 ? (l + r - lines[li].w) * 0.5f : l;
        float base = top + ascent + lh * li;
        uint32_t prev = 0;
        for (const char *q = lines[li].a; q < lines[li].b;) {
            uint32_t cp = utf8_next(&q);
            const Glyph *g = glyph(cp, px);
            if (!g) continue;
            if (prev) x += stbtt_GetCodepointKernAdvance(&g_font, (int)prev, (int)cp) * sc * inv;
            if (g->w && g->h && vertices_reserve(6)) {
                float x0 = x + g->ox * inv, y0 = base + g->oy * inv, x1 = x0 + g->w * inv, y1 = y0 + g->h * inv;
                float u0 = (float)g->x / ATLAS, v0t = (float)g->y / ATLAS, u1 = (float)(g->x + g->w) / ATLAS,
                      v1 = (float)(g->y + g->h) / ATLAS;
                push_vertex(W, x0, y0, u0, v0t, col);
                push_vertex(W, x1, y0, u1, v0t, col);
                push_vertex(W, x1, y1, u1, v1, col);
                push_vertex(W, x0, y0, u0, v0t, col);
                push_vertex(W, x1, y1, u1, v1, col);
                push_vertex(W, x0, y1, u0, v1, col);
            }
            x += g->adv * inv;
            prev = cp;
        }
    }
    if (g_adirty && H.tex_rgba) {
        g_atex = H.tex_rgba(H.u, g_atex, ATLAS, ATLAS, g_atlas);
        g_adirty = 0;
        b->tex = g_atex;
    }
    b->nv = g_nv - v0;
    if (!b->nv) g_nb--;
}
static void draw_node(AptNode *n, const float PW[6], const float pmul[4], const float padd[4]) {
    if (!n->visible || n->removed) return;
    float W[6];
    mat_mul(W, PW, n->m);
    float mul[4], add[4];
    float a = n->alpha * 0.01f;
    for (int i = 0; i < 4; i++) {
        float lm = n->mul[i] * (i == 3 ? a : 1.0f);
        mul[i] = pmul[i] * lm;
        add[i] = padd[i] * lm + n->add[i];
    }
    if (n->kind == NK_SHAPE)
        draw_shape(n, W, mul, add);
    else if (n->kind == NK_TEXT)
        draw_text(n, W, mul, add);
    for (int i = 0; i < n->nkids; i++) draw_node(n->kids[i], W, mul, add);
}
int apt_render(int sw, int sh, const AptBatch **out) {
    g_nv = 0;
    g_nb = 0;
    if (!g_active || !g_root) {
        *out = NULL;
        return 0;
    }
    float w = g_root->mv ? (float)g_root->mv->width : 854.0f, h = g_root->mv ? (float)g_root->mv->height : 480.0f;
    if (w < 1) w = 854;
    if (h < 1) h = 480;
    g_ss = fminf(sw / w, sh / h);
    g_sox = (sw - w * g_ss) * 0.5f;
    g_soy = (sh - h * g_ss) * 0.5f;
    float I[6] = { 1, 0, 0, 1, 0, 0 }, one[4] = { 1, 1, 1, 1 }, zero[4] = { 0, 0, 0, 0 };
    if (g_backdrop > 0 && vertices_reserve(6)) { /* GERA: the backdrop over the whole screen, under the movie */
        AptBatch *b = batch(0, zero);
        if (b) {
            static const float P[6][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 0 }, { 1, 1 }, { 0, 1 } };
            const float c[4] = { 0, 0, 0, g_backdrop };
            for (int i = 0; i < 6; i++) {
                float *o = g_vx + g_nv * 4;
                uint8_t *cc = g_vc + g_nv * 4;
                o[0] = P[i][0] * (float)sw;
                o[1] = P[i][1] * (float)sh;
                o[2] = 0;
                o[3] = 0;
                for (int k = 0; k < 4; k++) cc[k] = (uint8_t)(c[k] * 255.0f + 0.5f);
                g_nv++;
            }
            b->nv = 6;
        }
    }
    draw_node(g_root, I, one, zero);
    for (int i = 0; i < g_nb; i++) { /* offsets -> pointers (the arrays may have moved) */
        size_t o = (size_t)(uintptr_t)g_b[i].xyuv;
        g_b[i].xyuv = g_vx + o * 4;
        g_b[i].rgba = g_vc + o * 4;
    }
    *out = g_b;
    return g_nb;
}

/* ---------------------------------------------------------------- API */
int apt_open(const AptHost *h, const uint8_t *ttf, uint32_t ttf_size) {
    H = *h;
    g_font_ok = ttf && ttf_size && stbtt_InitFont(&g_font, ttf, stbtt_GetFontOffsetForIndex(ttf, 0));
    if (!g_font_ok) apt_trace("apt: the menu font did not load (text will not show)");
    g_atlas = calloc(ATLAS * ATLAS, 4);
    if (g_atlas)
        for (int i = 0; i < ATLAS * ATLAS; i++) {
            g_atlas[i * 4] = g_atlas[i * 4 + 1] = g_atlas[i * 4 + 2] = 255;
        }
    g_ax = g_ay = 1;
    glyphs_load(); /* (GERA: the PS2 button images) */
    g_open = 1;
    return g_font_ok ? 0 : 1;
}
int apt_active(void) {
    return g_active;
}
static void *g_perm_mark; /* the permanent strings before the movie started (apt_stop frees the newer) */
int apt_start(const char *swf) {
    if (!g_open) return -1;
    if (g_active) apt_stop();
    g_perm_mark = apt_perm_mark();
    apt_vm_init(&g_vm);
    g_apt_vm = &g_vm;
    g_ms = 0;
    g_tick = 1;
    g_acc = 0;
    AptMovie *mv = movie_get(swf);
    if (!mv) {
        apt_vm_free(&g_vm);
        return -1;
    }
    g_root = node_new(NK_CLIP, mv, 0, NULL);
    if (!g_root) {
        apt_vm_free(&g_vm);
        return -1;
    }
    g_root->name = apt_str_perm("_level0");
    g_root->frames = mv->chars[0].frames;
    g_root->nframes = mv->chars[0].nframes;
    g_root->loaded_root = 1;
    g_root->playing = 1;
    g_vm.level0 = g_root;
    g_active = 1;
    clip_enter_first(g_root);
    run_queue();
    grave_empty();
    return 0;
}
void apt_stop(void) {
    if (!g_active) return;
    g_active = 0;
    g_backdrop = 0;
    if (g_root) {
        node_detach_tree(g_root);
        node_free(g_root);
        g_root = NULL;
    }
    grave_empty();
    g_nloads = 0;
    apt_vm_free(&g_vm);
    for (int i = 0; i < g_nmovies; i++) movie_free(g_movies[i]);
    g_nmovies = 0;
    /* GERA: the movie's run gone entirely (the permanent strings its load and nodes made, the VM's values), so the next
     * movie (another level's) starts from the runtime's own state */
    apt_perm_release(g_perm_mark);
    g_perm_mark = NULL;
    memset(&g_vm, 0, sizeof g_vm);
    g_apt_vm = NULL;
    memset(g_movies, 0, sizeof g_movies);
    memset(g_loads, 0, sizeof g_loads);
    g_tick = 0;
    g_ms = 0;
    g_acc = 0;
}
void apt_key(int code, int controller, int down) {
    if (!g_active || !g_root) return;
    g_vm.key_code = code;
    g_vm.key_ctrl = controller;
    key_events(g_root, down ? 0x40 : 0x80);
    run_queue();
    grave_empty();
}
static void step(void) {
    g_tick++;
    do_loads();
    run_queue();
    advance(g_root);
    run_queue();
    enter_frame(g_root);
    run_queue();
    if (g_nloads) {
        do_loads();
        run_queue();
    }
    grave_empty();
    apt_gc(&g_vm, 0);
}
void apt_tick(float dt) {
    if (!g_active || !g_root) return;
    float ft = (g_root->mv && g_root->mv->ms > 0 ? g_root->mv->ms : 33) / 1000.0f;
    g_acc += dt;
    g_ms += (uint32_t)(dt * 1000.0f);
    int n = 0;
    while (g_acc >= ft * 0.999f && n < 3 && g_active) {
        g_acc -= ft;
        step();
        n++;
    }
    if (g_acc > ft) g_acc = 0;
}
/* A menu button switched off the way the movies do it themselves (pgMnMnu's greyed entries): _alpha, and its up /
 * down neighbours (neighbor[2] / [3]) linked past it, so the focus skips it. Only while the clip at clip_path holds
 * the movie url. Returns how many buttons were found. */
int apt_disable_buttons(const char *clip_path, const char *url, const char *const *names, int n, float alpha) {
    if (!g_active || !g_root) return 0;
    AptVal mc = apt_getvar_path(&g_vm, g_root, clip_path);
    if (mc.t != AV_OBJ || !mc.o->node || !mc.o->node->mv || strcasecmp(mc.o->node->mv->name, url)) return 0;
    AptStr *k_nb = apt_strz(&g_vm, "neighbor"), *k2 = apt_strz(&g_vm, "2"), *k3 = apt_strz(&g_vm, "3"),
           *ka = apt_strz(&g_vm, "_alpha");
    int found = 0;
    for (int i = 0; i < n; i++) {
        AptVal b = apt_get(&g_vm, mc, apt_strz(&g_vm, names[i]));
        if (b.t != AV_OBJ || !b.o->node) continue;
        found++;
        apt_clip_prop_set(&g_vm, b.o->node, ka, av_float(alpha));
        AptVal nb = apt_get(&g_vm, b, k_nb);
        if (nb.t != AV_OBJ) continue;
        AptVal up = apt_get(&g_vm, nb, k2), dn = apt_get(&g_vm, nb, k3);
        if (up.t == AV_OBJ) {
            AptVal un = apt_get(&g_vm, up, k_nb);
            if (un.t == AV_OBJ) apt_set(&g_vm, un, k3, dn);
        }
        if (dn.t == AV_OBJ) {
            AptVal dnn = apt_get(&g_vm, dn, k_nb);
            if (dnn.t == AV_OBJ) apt_set(&g_vm, dnn, k2, up);
        }
    }
    return found;
}
/* the clip at clip_path's own _alpha (0..100), while it holds the movie url (NULL: any movie). Returns 1 when set. */
int apt_clip_alpha(const char *clip_path, const char *url, float alpha) {
    if (!g_active || !g_root) return 0;
    AptVal mc = apt_getvar_path(&g_vm, g_root, clip_path);
    if (mc.t != AV_OBJ || !mc.o->node || !mc.o->node->mv || (url && strcasecmp(mc.o->node->mv->name, url))) return 0;
    apt_clip_prop_set(&g_vm, mc.o->node, apt_strz(&g_vm, "_alpha"), av_float(alpha));
    return 1;
}
/* a button's label (its "label" member, which its text field shows; a text without '$' is shown as it is), while the
 * clip at clip_path holds the movie url; set only when it differs. Returns 1 when the button is there. */
int apt_button_label(const char *clip_path, const char *url, const char *button, const char *text) {
    if (!g_active || !g_root) return 0;
    AptVal mc = apt_getvar_path(&g_vm, g_root, clip_path);
    if (mc.t != AV_OBJ || !mc.o->node || !mc.o->node->mv || strcasecmp(mc.o->node->mv->name, url)) return 0;
    AptVal b = apt_get(&g_vm, mc, apt_strz(&g_vm, button));
    if (b.t != AV_OBJ || !b.o->node) return 0;
    AptStr *k = apt_strz(&g_vm, "label");
    AptVal cur = apt_get(&g_vm, b, k);
    if (cur.t != AV_STR || strcmp(cur.s->s, text)) apt_set(&g_vm, b, k, av_strv(apt_strz(&g_vm, text)));
    return 1;
}
int apt_child_label(const char *clip_path, const char *url, const char *child, char *out, int cap) {
    if (!g_active || !g_root) return 0;
    AptVal mc = apt_getvar_path(&g_vm, g_root, clip_path);
    if (mc.t != AV_OBJ || !mc.o->node || !mc.o->node->mv || strcasecmp(mc.o->node->mv->name, url)) return 0;
    AptVal b = apt_get(&g_vm, mc, apt_strz(&g_vm, child));
    if (b.t != AV_OBJ) return 0;
    AptVal l = apt_get(&g_vm, b, apt_strz(&g_vm, "label"));
    if (l.t == AV_UNDEF) return 0;
    snprintf(out, (size_t)cap, "%s", apt_to_str(&g_vm, l)->s);
    return 1;
}
int apt_clip_call(const char *clip_path, const char *url, const char *fn) {
    if (!g_active || !g_root) return 0;
    AptVal mc = apt_getvar_path(&g_vm, g_root, clip_path);
    if (mc.t != AV_OBJ || !mc.o->node || !mc.o->node->mv || strcasecmp(mc.o->node->mv->name, url)) return 0;
    AptVal self = mc;
    const char *dot = strchr(fn, '.');
    if (dot) {
        char child[64];
        size_t l = (size_t)(dot - fn);
        if (l >= sizeof child) return 0;
        memcpy(child, fn, l);
        child[l] = 0;
        self = apt_get(&g_vm, mc, apt_strz(&g_vm, child));
        if (self.t != AV_OBJ) return 0;
        fn = dot + 1;
    }
    AptVal f = apt_get(&g_vm, self, apt_strz(&g_vm, fn));
    if (f.t != AV_OBJ) return 0;
    apt_call(&g_vm, f, self, 0, NULL);
    if (!g_vm.depth) run_queue();
    return 1;
}
int apt_clip_holds(const char *clip_path, const char *url) {
    if (!g_active || !g_root) return 0;
    AptVal mc = apt_getvar_path(&g_vm, g_root, clip_path);
    return mc.t == AV_OBJ && mc.o->node && mc.o->node->mv && !strcasecmp(mc.o->node->mv->name, url);
}
/* the clip _global.<name> refers to (the menus' activeGUI / inactiveGUI, set by their loadScreen) holds url (NULL: any
 * movie) */
int apt_global_clip_holds(const char *name, const char *url) {
    if (!g_active || !g_root) return 0;
    AptVal g = apt_getvar_path(&g_vm, g_root, "_global");
    if (g.t != AV_OBJ) return 0;
    AptVal mc = apt_get(&g_vm, g, apt_strz(&g_vm, name));
    return mc.t == AV_OBJ && mc.o->node && mc.o->node->mv && (!url || !strcasecmp(mc.o->node->mv->name, url));
}
void apt_set_backdrop(float alpha) {
    g_backdrop = alpha < 0 ? 0 : alpha > 1 ? 1 : alpha;
}
/* _global.<name> as a number (0: not set or not a number) / set to a number */
int apt_global_num(const char *name, double *out) {
    if (!g_active || !g_root) return 0;
    AptVal g = apt_getvar_path(&g_vm, g_root, "_global");
    if (g.t != AV_OBJ) return 0;
    AptVal v = apt_get(&g_vm, g, apt_strz(&g_vm, name));
    if (v.t == AV_UNDEF) return 0;
    *out = apt_to_float(v);
    return 1;
}
void apt_global_set_num(const char *name, double v) {
    if (!g_active || !g_root) return;
    AptVal g = apt_getvar_path(&g_vm, g_root, "_global");
    if (g.t == AV_OBJ) apt_set(&g_vm, g, apt_strz(&g_vm, name), av_float((float)v));
}
int apt_path_str(const char *path, char *out, int cap) {
    if (!g_active || !g_root || cap < 1) return 0;
    AptVal v = apt_getvar_path(&g_vm, g_root, path);
    if (v.t == AV_UNDEF) return 0;
    snprintf(out, (size_t)cap, "%s", apt_to_str(&g_vm, v)->s);
    return 1;
}
int apt_path_set_str(const char *obj_path, const char *name, const char *val) {
    if (!g_active || !g_root) return 0;
    AptVal o = apt_getvar_path(&g_vm, g_root, obj_path);
    if (o.t != AV_OBJ) return 0;
    apt_set(&g_vm, o, apt_strz(&g_vm, name), av_strv(apt_strz(&g_vm, val)));
    return 1;
}
int apt_path_call(const char *fn_path, const char *this_path) {
    if (!g_active || !g_root) return 0;
    AptVal f = apt_getvar_path(&g_vm, g_root, fn_path), self = apt_getvar_path(&g_vm, g_root, this_path);
    if (f.t != AV_OBJ || self.t != AV_OBJ) return 0;
    apt_call(&g_vm, f, self, 0, NULL);
    if (!g_vm.depth) run_queue();
    return 1;
}
void apt_call_root(const char *fn, int argc, const char *const *argv) {
    if (!g_active || !g_root) return;
    AptVal a[8];
    if (argc > 8) argc = 8;
    for (int i = 0; i < argc; i++) a[i] = av_strv(apt_strz(&g_vm, argv[i]));
    AptVal f = apt_getvar_path(&g_vm, g_root, fn);
    if (f.t != AV_OBJ) {
        tracef("apt: callback %s not found", fn);
        return;
    }
    apt_call(&g_vm, f, av_obj(apt_node_obj(&g_vm, g_root)), argc, a);
    /* (called from an fscommand inside an action: the queue runs later) */
    if (!g_vm.depth) run_queue();
}
#ifdef APT_DEBUG
/* (host checks) <object path>.<name> = a string */
void apt_debug_set(const char *obj, const char *name, const char *val) {
    if (g_active && g_root && !apt_path_set_str(obj, name, val)) tracef("apt: debug set: %s not an object", obj);
}
/* (host checks) the value of a path from _level0, as a string */
const char *apt_debug_eval(const char *path) {
    if (!g_active || !g_root) return "(inactive)";
    AptVal v = apt_getvar_path(&g_vm, g_root, path);
    if (v.t == AV_UNDEF) return "undefined";
    if (v.t == AV_OBJ && v.o->cls == OC_ARRAY) {
        static char b[512];
        int n = snprintf(b, sizeof b, "[");
        for (int i = 0; i < v.o->alen && n < 480; i++) {
            AptVal e = v.o->arr[i];
            n += snprintf(b + n, sizeof b - n, "%s%s", i ? ", " : "",
                          e.t == AV_UNDEF              ? "undefined"
                          : e.t == AV_OBJ && e.o->node ? apt_node_path(&g_vm, e.o->node)->s
                                                       : apt_to_str(&g_vm, e)->s);
        }
        snprintf(b + n, sizeof b - n, "]");
        return b;
    }
    return apt_to_str(&g_vm, v)->s;
}
#endif
