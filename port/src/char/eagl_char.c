/* Characters and the first-person viewmodel. Original GERA code; see eagl_char.h. */
#include "char/eagl_char.h"
#include "char/eagl_hitframe.h"
#include "core/eagl_reset.h"
#include <float.h>
#include "ai/eagl_hear.h"
#include "particle/eagl_part.h"
#include "render/eagl_irr.h"
#include "render/eagl_light.h"
#include "anim/eagl_graph.h"
#include "anim/eagl_mscale.h"
#include "core/step60.h"
#include "anim/eagl_track.h"
#include "char/eagl_easyaim.h"
#include "anim/eagl_skin.h"
#include "anim/skinjob.h"
#include "anim/eagl_anim.h"
#include "render/eagl_shpx.h"
#include "render/eagl_tex.h"
#include "char/eagl_move.h"
#include "ai/eagl_path.h"
#include "ai/eagl_ai.h"
#include "ai/eagl_percept.h"
#include "ai/eagl_vehai.h"
#include "ai/eagl_vehicle.h"
#include "audio/eagl_music.h"
#include "ai/eagl_npcsm.h"
#include "char/eagl_cshake.h"
#include "ai/eagl_squad.h"
#include "phys/player.h"
#include "phys/eagl_hk.h"
#include "phys/eagl_ragdoll.h"
#include "char/eagl_thrown.h"
#include "render/eagl_tracer.h"
#include "ui/eagl_hud.h"
#include "world/eagl_script.h"
#include "render/eagl_shadow.h"
#include "game/eagl_stats.h"
#include "char/eagl_eye.h"
#include <vitaGL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "core/bytes.h"
#include "core/vecmath.h"

static EaglCharLog g_log;
static void logf_(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#include <stdarg.h>
#include "render/rq.h" /* (last: GL calls through the render queue, rq.h) */
#ifdef GERA_PROF
/* (profile builds) the characters' load split: summed seconds of the mesh reads, eagl_skin_load, the GL
 * buffers, the textures, the .aso reads; meshes loaded and how many repeat a mesh already loaded */
#include <psp2/kernel/processmgr.h>
static uint64_t g_lc_us[5];
static int g_lc_mesh, g_lc_dup, g_lc_aso;
static char g_lc_names[64][48];
static int g_lc_nn;
#define LC_T0 uint64_t lc_t = sceKernelGetProcessTimeWide()
#define LC_ADD(k)                                                                                                      \
    do {                                                                                                               \
        uint64_t lc_x = sceKernelGetProcessTimeWide();                                                                 \
        g_lc_us[k] += lc_x - lc_t;                                                                                     \
        lc_t = lc_x;                                                                                                   \
    } while (0)
#else
#define LC_T0     ((void)0)
#define LC_ADD(k) ((void)0)
#endif
static void logf_(const char *fmt, ...) {
    if (!g_log) return;
    char b[512];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof(b), fmt, a);
    va_end(a);
    g_log(b);
}

/* ------------------------------------------------------------------ levelfile.lfc */
typedef struct {
    const uint8_t *d;
    uint32_t size;
} Lfc;
/* i-th object of class `cls` (CRC of the class name) with ObjectType == type (type 0: any), or -1 */
static int lfc_find(const Lfc *l, uint32_t cls, uint32_t type) {
    uint32_t n = rd32(l->d + 8), tab = rd32(l->d + 12), hot = eagl_crc32("ObjectType");
    for (uint32_t i = 0; i < n && tab + 12 * i + 12 <= l->size; i++) {
        const uint8_t *o = l->d + tab + 12 * i;
        if (rd32(o) != cls) continue;
        if (!type) return (int)i;
        uint32_t na = rd32(o + 4), off = rd32(o + 8);
        for (uint32_t k = 0; k < na && off + 4 * k + 4 <= l->size; k++) {
            uint32_t ro = rd32(l->d + off + 4 * k);
            if (ro + 16 <= l->size && rd32(l->d + ro) == hot && rd32(l->d + ro + 12) == type) return (int)i;
        }
    }
    return -1;
}
/* attribute record of object i, or NULL */
static const uint8_t *lfc_rec(const Lfc *l, int i, const char *name) {
    uint32_t tab = rd32(l->d + 12), h = eagl_crc32(name);
    const uint8_t *o = l->d + tab + 12 * i;
    uint32_t na = rd32(o + 4), off = rd32(o + 8);
    for (uint32_t a = 0; a < na && off + 4 * a + 4 <= l->size; a++) {
        uint32_t ro = rd32(l->d + off + 4 * a);
        if (ro + 16 <= l->size && rd32(l->d + ro) == h) return l->d + ro;
    }
    return NULL;
}
/* k-th string of a string attribute (arrays: consecutive strings on 4-byte boundaries) */
static const char *lfc_str(const Lfc *l, int i, const char *name, uint32_t k) {
    const uint8_t *r = lfc_rec(l, i, name);
    if (!r) return NULL;
    uint32_t t = rd32(r + 4), cnt = rd32(r + 8), v = rd32(r + 12);
    if ((t != 0 && t != 4) || v >= l->size || k >= cnt) return NULL;
    const char *s = (const char *)l->d + v;
    while (k--) {
        size_t len = strnlen(s, l->size - (uint32_t)(s - (const char *)l->d));
        s = (const char *)l->d + ((s - (const char *)l->d + len + 4) & ~3u);
    }
    return s;
}
/* COMMONDATA's string attribute (the original: the COMMONDATA resource, its entry by
 * name, the entry's +0xc) */
const char *eagl_chars_common_str(const uint8_t *lfc, uint32_t size, const char *name) {
    Lfc l = { lfc, size };
    int cd = lfc ? lfc_find(&l, eagl_crc32("COMMONDATA"), 0) : -1;
    return cd >= 0 ? lfc_str(&l, cd, name, 0) : NULL;
}
static int lfc_int(const Lfc *l, int i, const char *name, int d) {
    const uint8_t *r = lfc_rec(l, i, name);
    if (!r || (rd32(r + 4) != 1 && rd32(r + 4) != 3)) return d;
    return (int)rd32(r + 12);
}
static float lfc_float(const Lfc *l, int i, const char *name, float d) {
    const uint8_t *r = lfc_rec(l, i, name);
    if (!r || rd32(r + 4) != 2) return d;
    float f;
    memcpy(&f, r + 12, 4);
    return f;
}

/* ------------------------------------------------------------------ textures and GPU meshes */
typedef struct {
    char file[48], shape[8];
    GLuint t;
} TexC;
static TexC *g_tc;
static int g_ntc;
static const Viv *g_lv;                /* only during init */
static GLuint g_spec, g_envm, g_white; /* CharacterSpecularTexture / CharacterEnvMapTexture (COMMONDATA) */

/* Every level the image carries. Character, weapon, specular and env-map TARs name no SetMIPMAPMode, so they keep the
 * constructor's MMM_LINEAR (the skin TARs of every level.viv, and for the specular / env maps). */
static GLuint upload(const ShpxImage *img) {
    GLuint t = tex_upload(img);
    tex_mip_mode(t, TEX_MIP_DEFAULT);
    return t;
}
/* a shape out of one texture file of level.viv (characters name their texture files per LOD: the same shape
 * name, e.g. B341, lives in B341_SG_LOD1/2/3.csf at different sizes, and heads share H341 across files) */
/* (load time) what file_shape has read of each texture file during eagl_chars_init: the 4-character shape
 * names of its SHPX directory (the names and bounds shpx_decode_named searches), and the last file's bytes. A file that
 * lacks the shape is skipped without reading it again (shpx_decode_named would return -1 for it: t = 0), and further
 * shapes of the file just read reuse its bytes. Keyed by archive and name (viv_find's case-insensitive match); the
 * archive is read-only during the load. Cleared at eagl_chars_init's start and end (shd_clear). Before, each method's
 * texture lookup read its type's texture files whole until one held the shape. */
typedef struct {
    const Viv *lv;
    char *file;
    uint32_t n;
    char (*nm)[4];
} ShDir;
static ShDir *g_txd;
static int g_ntxd;
static struct {
    const Viv *lv;
    char *file;
    uint8_t *b;
    uint32_t size;
} g_shb; /* the last file read */
static void shd_clear(void) {
    for (int i = 0; i < g_ntxd; i++) {
        free(g_txd[i].file);
        free(g_txd[i].nm);
    }
    free(g_txd);
    g_txd = NULL;
    g_ntxd = 0;
    free(g_shb.file);
    free(g_shb.b);
    memset(&g_shb, 0, sizeof g_shb);
}
static const ShDir *shd_get(const char *file) {
    for (int i = 0; i < g_ntxd; i++)
        if (g_txd[i].lv == g_lv && !strcasecmp(g_txd[i].file, file)) return &g_txd[i];
    return NULL;
}
static void shd_put(const char *file, const uint8_t *b, uint32_t size) { /* b NULL: the archive has no such file */
    char *f = strdup(file);
    ShDir *g = realloc(g_txd, (g_ntxd + 1) * sizeof(ShDir));
    if (!f || !g) {
        free(f);
        if (g) g_txd = g;
        return;
    } /* (not recorded: the file is read as before) */
    g_txd = g;
    uint32_t n = 0;
    char (*nm)[4] = NULL;
    if (b && size >= 16 && !memcmp(b, "SHPX", 4)) { /* shpx_decode_named's loop: k < count, 24 + 8 k <= size */
        uint32_t count;
        memcpy(&count, b + 8, 4);
        while (n < count && 24 + n * 8 <= size) n++;
        nm = n ? malloc(n * 4) : NULL;
        if (n && !nm) {
            free(f);
            return;
        }
        for (uint32_t k = 0; k < n; k++) memcpy(nm[k], b + 16 + k * 8, 4);
    }
    g_txd[g_ntxd++] = (ShDir){ g_lv, f, n, nm };
}
static int shd_has(const ShDir *d, const char *shape) {
    for (uint32_t k = 0; k < d->n; k++)
        if (!strncmp(d->nm[k], shape, 4)) return 1; /* (strncmp stops at 4 bytes) */
    return 0;
}
static GLuint file_shape(const char *file, const char *shape) {
    if (!file || !shape || !shape[0]) return 0;
    for (int i = 0; i < g_ntc; i++)
        if (!strcasecmp(g_tc[i].file, file) && !strcmp(g_tc[i].shape, shape)) return g_tc[i].t;
    GLuint t = 0;
    const ShDir *d = g_lv ? shd_get(file) : NULL;
    /* (the file lacks it: the read below would find nothing) */
    if (d && !shd_has(d, shape)) return 0;
    const VivEntry *e = g_lv ? viv_find(g_lv, file) : NULL;
    uint8_t *b = NULL;
    uint32_t bsz = 0;
    if (e && g_shb.b && g_shb.lv == g_lv && !strcasecmp(g_shb.file, file)) {
        b = g_shb.b;
        bsz = g_shb.size;
    } else if (e && (b = viv_read(g_lv, e)) != NULL) {
        bsz = e->size;
        char *f = strdup(file);
        if (f) {
            free(g_shb.file);
            free(g_shb.b);
            g_shb.lv = g_lv;
            g_shb.file = f;
            g_shb.b = b;
            g_shb.size = bsz;
        } else { /* (kept only for this call) */
        }
    }
    if (g_lv && !d && (!e || b)) shd_put(file, b, bsz);
    ShpxImage img;
    if (b && shpx_decode_named(b, bsz, shape, &img) == 0) {
        t = upload(&img);
        shpx_free(&img);
    }
    if (b && b != g_shb.b) free(b);
    if (!t) return 0;
    g_tc = realloc(g_tc, (g_ntc + 1) * sizeof(TexC));
    snprintf(g_tc[g_ntc].file, sizeof(g_tc[g_ntc].file), "%s", file);
    snprintf(g_tc[g_ntc].shape, sizeof(g_tc[g_ntc].shape), "%s", shape);
    g_tc[g_ntc++].t = t;
    return t;
}
/* A shape the object's own files lack (1_3's USCommando: its body meshes' gear methods name GM20, which only
 * GM20_USCG_LOD1.csf of level.viv carries, bound by no file list of that type, and by USCommandoHelmet's
 * GearTexture on LOD1 only). The shipped game draws that gear textured on every LOD, not the executable's
 * "MISSING TEXTURE" default (bound by the TAR resolver when a name resolves nowhere), so GERA
 * resolves the name over the level's .csf files (viv order) after the object's own. */
static GLuint level_shape(const char *shape, const char **from) {
    if (!shape || !shape[0] || !g_lv) return 0;
    for (int i = 0; i < g_ntc; i++)
        if (!strcmp(g_tc[i].shape, shape)) {
            if (from) *from = g_tc[i].file;
            return g_tc[i].t;
        }
    for (uint32_t i = 0; i < g_lv->count; i++) {
        const char *n = g_lv->entries[i].name;
        size_t l = strlen(n);
        if (l < 4 || strcasecmp(n + l - 4, ".csf")) continue;
        GLuint t = file_shape(n, shape);
        if (t) {
            if (from) *from = n;
            return t;
        }
    }
    return 0;
}
static GLuint first_shape(const char *file) { /* a one-image file (SPEC_SkinTexture.csf -> SPEC) */
    char s[8] = { 0 };
    for (int i = 0; i < 4 && file[i] && file[i] != '_' && file[i] != '.'; i++) s[i] = file[i];
    return file_shape(file, s);
}

/* per drawn instance (see skin_upload / draw_skin): the pose's palette rows for every method (GPU skinning, the
 * vertex program reads them as the Xbox's op29 palette registers). n = the mesh's vertex count it was made for. */
typedef struct {
    GLuint b[2];
    uint32_t n;
    float (*pal)[4];
    uint32_t *off;
    uint32_t rows;
    int nm, ok;
    uint32_t pgen;
} SkinInst;
/* the skin worker (skinjob.h): an instance whose rows a queued stage writes holds pgen == g_skj_gen until the
 * next chars_skin_sync (which moves g_skj_gen on); its buffers are not freed or resized before that sync */
static uint32_t g_skj_gen = 1;
static GLuint g_silp; /* the shadow silhouettes' program (made when a level has shadows) */
static int skin_pending(const SkinInst *in) {
    return in->pgen == g_skj_gen;
}
static void chars_skin_sync(void);
static void skin_inst_free(SkinInst *in) {
    if (skin_pending(in)) chars_skin_sync();
    if (in->b[0] || in->b[1]) glDeleteBuffers(2, in->b);
    free(in->pal);
    free(in->off);
    memset(in, 0, sizeof(*in));
}
typedef struct {
    EaglSkinModel m;
    int ok;
    GLuint buf[5]; /* pos, uv, colour, normal, palette index */
    GLuint idx;    /* the methods' strip indices (u16, model vertex numbers) */
    GLuint *tex;   /* per method: stage 0 */
    /* (lazily) per method, per palette entry: its vertices' box
     * (min xyz, max xyz) in the model's bind space; sboff[r]: method r's first */
    float (*sbox)[6];
    int *sboff;
    /* (lazily) per method: its vertices' smallest alpha, its stage-0
     * texture's (tex_min_alpha; -1 unknown) */
    int16_t (*amin)[2];
    /* per method (bit r): not drawn, its visibility group hidden by
     * the type's HiddenGeometry (skin_hidden); 0 for meshes no type owns */
    uint64_t hide;
} SkinGpu;

static int skin_gpu_load(SkinGpu *g, const char *mesh, const char *const *texfiles, int ntex) {
    memset(g, 0, sizeof(*g));
    LC_T0;
    const VivEntry *e = mesh ? viv_find(g_lv, mesh) : NULL;
    uint8_t *b = e ? viv_read(g_lv, e) : NULL;
    if (!b) {
        logf_("characters: mesh %s missing", mesh ? mesh : "(none)");
        return -1;
    }
#ifdef GERA_PROF
    g_lc_mesh++;
    {
        int d = 0;
        for (int i = 0; i < g_lc_nn; i++)
            if (!strcmp(g_lc_names[i], mesh)) d = 1;
        if (d)
            g_lc_dup++;
        else if (g_lc_nn < 64)
            snprintf(g_lc_names[g_lc_nn++], 48, "%s", mesh);
    }
#endif
    LC_ADD(0);
    int rc = eagl_skin_load(&g->m, b, e->size);
    free(b); /* eagl_skin_load copies everything it keeps */
    LC_ADD(1);
    if (rc) {
        logf_("characters: mesh %s: load error %d", mesh, rc);
        return -2;
    }
    uint32_t n = g->m.nvert;
    float *pi = malloc(n * 4 + 4);
    for (uint32_t v = 0; v < n; v++) pi[v] = g->m.pidx[v];
    glGenBuffers(5, g->buf);
    const void *src[5] = { g->m.pos, g->m.uv, g->m.col, g->m.nrm, pi };
    const uint32_t sz[5] = { 12, 8, 4, 12, 4 };
    for (int s = 0; s < 5; s++) {
        glBindBuffer(GL_ARRAY_BUFFER, g->buf[s]);
        glBufferData(GL_ARRAY_BUFFER, n * sz[s], src[s], GL_STATIC_DRAW);
    }
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    free(pi);
    if (n > 65536) {
        logf_("characters: mesh %s: %u vertices, too many for u16 indices", mesh, n);
        eagl_skin_free(&g->m);
        return -3;
    }
    uint16_t *ix = malloc(g->m.nidx * 2 + 2); /* the methods' indexed strips (op14 / op2, see eagl_skin.h) */
    for (uint32_t i = 0; i < g->m.nidx; i++) ix[i] = (uint16_t)g->m.idx[i];
    glGenBuffers(1, &g->idx);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g->idx);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, g->m.nidx * 2, ix, GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    free(ix);
    LC_ADD(2);
    g->tex = calloc(g->m.nrm_, sizeof(GLuint));
    int missing = 0;
    for (int r = 0; r < g->m.nrm_; r++) {
        for (int f = 0; f < ntex && !g->tex[r]; f++) g->tex[r] = file_shape(texfiles[f], g->m.rm[r].tex0);
        if (!g->tex[r]) {
            const char *from = NULL;
            g->tex[r] = level_shape(g->m.rm[r].tex0, &from);
            if (g->tex[r])
                logf_("characters: mesh %s method %d: %s not in its own files, from %s", mesh, r, g->m.rm[r].tex0,
                      from);
        }
        if (!g->tex[r]) missing++;
    }
    LC_ADD(3);
    g->ok = 1;
    logf_("characters: mesh %s: %d methods, %u vertices, %u strip indices, %d textures missing", mesh, g->m.nrm_, n,
          g->m.nidx, missing);
    return 0;
}

/* ------------------------------------------------------------------ shaders (variant 0 of each family) */
/* Vertex program (Moh3_Skin_*0): a0 = the vertex's palette register; position
 * and normal through the entry's three rows; model rotation for the normal; irradiance quadratic
 * c0 + c1 x2 + c2 y2 + c3 z2 + c4 xy + c5 zx + c6 yz + c7 x + c8 y + c9 z, (+ twk.x) x twk.w -> oD0.rgb, vertex
 * alpha -> oD0.a; fog on clip w. Specular: uv1 = view-space normal xy x k + k (k = c11.x). EnvMap: R = reflect
 * (V, N) normalised (world space), uv1 = ((1 + R.y - R.x), (1 + R.y - R.z)) / (2 + 2 R.y). */
static const char *SKIN_VS =
    "attribute vec3 aPos; attribute vec2 aUv0; attribute vec4 aCol; attribute vec3 aNrm;\n"
    "#ifndef CPU_SKIN\n"
    "attribute float aPal; uniform vec4 pal[192];\n"
    "#endif\n"
    "uniform mat4 mvp; uniform mat4 mdl; uniform mat4 viewm; uniform vec4 irr[10];\n"
    "uniform vec4 twk; uniform vec3 camPos; uniform vec4 kv;\n"
    "varying vec4 vCol; varying vec2 vUv0; varying vec2 vUv1; varying float vDist;\n"
    "void main() {\n"
    "#ifdef CPU_SKIN\n"
    "  vec3 sp = aPos; vec3 sn = aNrm;   /* skinned on the CPU (skin_upload) */\n"
    "#else\n"
    /* the vertex's palette entry (a0 = v4.x): its three rows, as the original loads them and the CPU path computed */
    "  int i = int(aPal) * 3; vec4 q = vec4(aPos, 1.0);\n"
    "  vec3 sp = vec3(dot(pal[i], q), dot(pal[i + 1], q), dot(pal[i + 2], q));\n"
    "  vec3 sn = vec3(dot(pal[i].xyz, aNrm), dot(pal[i + 1].xyz, aNrm), dot(pal[i + 2].xyz, aNrm));\n"
    "#endif\n"
    "  gl_Position = mvp * vec4(sp, 1.0);\n"
    "  vec3 nrm = normalize(mat3(mdl) * sn);\n"
    "  vec3 sq = nrm * nrm; vec3 cr = nrm * nrm.yzx;\n"
    "  vec3 lit = irr[0].xyz + irr[1].xyz * sq.x + irr[2].xyz * sq.y + irr[3].xyz * sq.z + irr[4].xyz * cr.x\n"
    "           + irr[5].xyz * cr.z + irr[6].xyz * cr.y + irr[7].xyz * nrm.x + irr[8].xyz * nrm.y + irr[9].xyz * nrm.z;\n"
    "  vCol = clamp(vec4((lit + twk.x) * twk.w, aCol.a), 0.0, 1.0);\n"
    "  vUv0 = aUv0;\n"
    "#if FAM == 1\n"
    "  vec3 vn = mat3(viewm) * nrm;\n"
    "  vUv1 = vec2(vn.x * kv.x + kv.x, vn.y * kv.x + kv.x);\n"
    "#elif FAM == 2\n"
    "  vec3 wp = (mdl * vec4(sp, 1.0)).xyz;\n"
    "  vec3 vv = wp - camPos;\n"
    "  vec3 rr = normalize(vv - 2.0 * dot(vv, nrm) * nrm);\n"
    "  float dn = 1.0 / (rr.y * 2.0 + 2.0);\n"
    "  vUv1 = vec2(1.0 + rr.y - rr.x, 1.0 + rr.y - rr.z) * dn;\n"
    "#else\n"
    "  vUv1 = aUv0;\n"
    "#endif\n"
    "  vDist = gl_Position.w;\n"
    "}\n";
/* Pixel shaders (combiner stages clamp): Lit: c = v t0, a = v.a t0.a A; Specular: s = t0.a v k.a,
 * c = 2 (v t0 + s t1), a = A; EnvMap: c = 2 v t0 + t0.a t1, a = A. A = g_pMOHCharacterAlpha.w. Then the
 * hardware fog (no final combiner). */
static const char *SKIN_FS =
    "uniform sampler2D tex0; uniform sampler2D tex1; uniform vec4 kp; uniform float charA; uniform float aRef;\n"
    "uniform vec3 fogCol; uniform vec2 fogRange; uniform float fogOn;\n"
    "varying vec4 vCol; varying vec2 vUv0; varying vec2 vUv1; varying float vDist;\n"
    "void main() {\n"
    "  vec4 t0 = texture2D(tex0, vUv0);\n"
    "#if FAM == 0\n"
    "  vec3 c = clamp(vCol.rgb * t0.rgb, 0.0, 1.0); float a = clamp(vCol.a * t0.a, 0.0, 1.0) * charA;\n"
    "#elif FAM == 1\n"
    "  vec4 t1 = texture2D(tex1, vUv1);\n"
    "  vec3 s = clamp(clamp(t0.a * vCol.rgb, 0.0, 1.0) * kp.a, 0.0, 1.0);\n"
    "  vec3 c = clamp(2.0 * (vCol.rgb * t0.rgb + s * t1.rgb), 0.0, 1.0); float a = charA;\n"
    "#else\n"
    "  vec4 t1 = texture2D(tex1, vUv1);\n"
    "  vec3 c = clamp(2.0 * vCol.rgb * t0.rgb, 0.0, 1.0);\n"
    "  c = clamp(t0.a * t1.rgb + c, 0.0, 1.0); float a = charA;\n"
    "#endif\n"
    "  if (a < aRef) discard;\n"
    "  float f = clamp((fogRange.y - vDist) / (fogRange.y - fogRange.x), 0.0, 1.0);\n"
    "  c = mix(c, fogCol, (1.0 - f) * fogOn);\n"
    "  gl_FragColor = vec4(c, a);\n"
    "}\n";

typedef struct {
    GLuint p;
    GLint mvp, mdl, viewm, irr, twk, campos, kv, kp, chara, aref, fogcol, fogrange, fogon, pal;
} SkinProg;
static SkinProg g_prog[3];
/* GPU only, the same image, as mesh_fast's MF_NOTEST / MF_OPAQUE for the level meshes:
 * a skinned draw whose alpha test cannot fail (off, or the smallest alpha the program can make passes it with 2 / 255
 * to spare) uses the twin without the discard, and an SRCALPHA / INVSRCALPHA blend whose alpha is exactly 1 everywhere
 * (a copy: rgb x 1 + dest x 0, alpha 1) goes without the blend. The program's alpha: Lit = clamp(vertex a x stage-0 a)
 * x charA; Specular / EnvMap = charA. The vertex alphas are static (the model's colours), tex_min_alpha bounds every
 * sample of the texture. */
static SkinProg g_prog_nd[3];
enum { g_charnd_on = 1 };
uint32_t g_charnd_total; /* draws that went without the discard */
static const char *SKIN_ATEST = "  if (a < aRef) discard;\n";
static SkinProg make_prog_src(int fam, const char *fs_src);
static SkinProg make_prog(int fam) {
    return make_prog_src(fam, SKIN_FS);
}
/* SKIN_FS without the alpha test's line (an empty program if it is not there once) */
static SkinProg make_prog_nd(int fam) {
    SkinProg z;
    memset(&z, 0, sizeof(z));
    const char *k = strstr(SKIN_FS, SKIN_ATEST);
    if (!k || strstr(k + 1, SKIN_ATEST)) return z;
    size_t a = (size_t)(k - SKIN_FS), l = strlen(SKIN_ATEST);
    char *fs = malloc(strlen(SKIN_FS) - l + 1); /* (kept: vitaGL compiles at link time) */
    if (!fs) return z;
    memcpy(fs, SKIN_FS, a);
    strcpy(fs + a, k + l);
    SkinProg pr = make_prog_src(fam, fs);
    GLint ok = 0;
    glGetProgramiv(pr.p, GL_LINK_STATUS, &ok);
    if (!ok) {
        logf_("characters: skin program %d's no-discard twin FAILED to link: kept with the discard", fam);
        return z;
    }
    return pr;
}
static SkinProg make_prog_src(int fam, const char *fs_src) {
    SkinProg s;
    memset(&s, 0, sizeof(s));
    char head[48];
    snprintf(head, sizeof(head), "#define FAM %d\n", fam);
    const char *vs[2] = { head, SKIN_VS }, *fs[2] = { head, fs_src };
    GLuint v = glCreateShader(GL_VERTEX_SHADER), f = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(v, 2, vs, NULL);
    glCompileShader(v);
    glShaderSource(f, 2, fs, NULL);
    glCompileShader(f);
    GLint okv = 0, okf = 0, okp = 0;
    glGetShaderiv(v, GL_COMPILE_STATUS, &okv);
    glGetShaderiv(f, GL_COMPILE_STATUS, &okf);
    s.p = glCreateProgram();
    glAttachShader(s.p, v);
    glAttachShader(s.p, f);
    glBindAttribLocation(s.p, 0, "aPos");
    glBindAttribLocation(s.p, 1, "aUv0");
    glBindAttribLocation(s.p, 3, "aCol");
    glBindAttribLocation(s.p, 4, "aNrm");
    glBindAttribLocation(s.p, 5, "aPal");
    glLinkProgram(s.p);
    glGetProgramiv(s.p, GL_LINK_STATUS, &okp);
    s.mvp = glGetUniformLocation(s.p, "mvp");
    s.mdl = glGetUniformLocation(s.p, "mdl");
    s.viewm = glGetUniformLocation(s.p, "viewm");
    s.irr = glGetUniformLocation(s.p, "irr");
    s.twk = glGetUniformLocation(s.p, "twk");
    s.campos = glGetUniformLocation(s.p, "camPos");
    s.kv = glGetUniformLocation(s.p, "kv");
    s.kp = glGetUniformLocation(s.p, "kp");
    s.chara = glGetUniformLocation(s.p, "charA");
    s.aref = glGetUniformLocation(s.p, "aRef");
    s.fogcol = glGetUniformLocation(s.p, "fogCol");
    s.fogrange = glGetUniformLocation(s.p, "fogRange");
    s.fogon = glGetUniformLocation(s.p, "fogOn");
    s.pal = glGetUniformLocation(s.p, "pal");
    glUseProgram(s.p);
    glUniform1i(glGetUniformLocation(s.p, "tex0"), 0);
    glUniform1i(glGetUniformLocation(s.p, "tex1"), 1);
    glUseProgram(0);
    logf_("characters: skin program %d (%s skinning): vertex %s, fragment %s, link %s", fam, "GPU",
          okv ? "ok" : "FAILED", okf ? "ok" : "FAILED", okp ? "ok" : "FAILED");
    return s;
}

/* ------------------------------------------------------------------ lighting constants */
/* With no irradiance volume (IrradianceVolumeTrigger is not implemented yet) the sampler returns the default
 * irradiance: 27 floats {L0 rgb, a rgb, b rgb, 0...}; the original turns them into the ten vec4s
 * c0 = L0, c1 = a, c2 = -a, c3 = b, c4..c9 = the remaining coefficients (zero). */
/* Irradiance: every object samples the light volumes it is in (eagl_irr.c; character on its render node's sampler
 * +0xe0, at its position), expanded into c0..c9. */
static EaglIrr g_irrv;
/* the level's dynamic lights (eagl_light.c): muzzle / explosion spawns, the irradiance block's lights */
static EaglLights *g_lights;
/* LEVELSPECIFICDATA EnableIrradianceAmbience, IrradAmb_* */
static int g_amb_on;
static float g_amb_rgb[3], g_amb_near, g_amb_far;
static EaglIrrSampler g_vm_irr; /* the player's viewmodel (arms and weapon get the player's enter / exit) */
static const float TWK_NORMAL[4] = { 40.0f / 255.0f, 1, 1, 0.7f };  /* CLight::SkinVtxColorTwkNormal */
static const float TWK_SPECIAL[4] = { 40.0f / 255.0f, 1, 1, 0.4f }; /* CLight::SkinVtxColorTwkSpecial */

/* ------------------------------------------------------------------ character types, instances */
typedef struct {
    uint32_t type;
    int ok;
    EaglSkel skel;
    uint8_t *skelbuf;
    float (*ib)[16];
    SkinGpu body[3], head[3];
    float lod[3];
    /* the hit boxes: per .col record a box of half extents size x 0.5 placed by
     * its rows / translation in the named joint's space (world = L x joint x character) */
    int nbox;
    struct {
        int joint;
        char name[24];
        float L[16], h[3];
    } box[24];
    /* the rest pose and its model-space matrices, made for the first ragdoll */
    EaglJointPose *rest_pose;
    float (*rest)[16];
} CharType;
static CharType *g_ct;
static int g_nct;
static EaglProjectorDef g_shdef; /* the level's npcshadow PROJECTOR (eagl_chars_shadow_def) */

typedef struct { /* an .aso entry played step by step (as eagl_obj.c's requests) */
    EaglAsoEntry e;
    int step, done;
    EaglPlayback pb;
    char name[64];
    const uint8_t *aso;
    uint32_t asosize;
    char entry[48];
} Play;

struct VmTrack;
struct NpcWpnDef;
typedef struct {               /* an NPC's gun logic */
    const struct NpcWpnDef *d; /* +0x1d0 the tuning, +0xf4 the mesh; NULL: no gun in the slot */
    int16_t loaded, clip;      /* +0x1e8 / +0x1ea */
    float cooldown, burst_t;   /* +0x1ec / +0x1f0 (v-blanks) */
    int burst_n, mode;         /* +0x1f4, +0x1f8: 0 NPC burst, 1 idle, 2 fire one, 3 fire one and refill */
    float damage;
    /* +0x240: 1 refill due, 2 fired this step, 0x10 / 0x20 muzzle flash, 0x80 layer 0x1f */
    uint8_t flags;
    uint8_t updated, enabled, shown; /* +0x241 */
    float dir[3], muz[3], prev[3];   /* +0x210, +0x220, +0x230 */
    float speed_mul;                 /* +0x264: 1 */
    float acc_t;                     /* +0x2b4 */
    float flash_t, flash_roll;       /* +0x244, +0x24c */
    float flash_acc;                 /* (GERA, 60 fps: the roll's 30 Hz gate, step60.h) */
    int shots;                       /* (log) */
    /* +0x2c0 / +0x2bc: the hack's looping ParticleForNPCs */
    int pfx[8], npfx;
} NpcGun;
typedef struct {
    const void *npc; /* the .bpd NPC instance */
    int ct;
    Play play;
    int lod;
    float M[16];
    int seen;
    /* GERA (the debug menu's Stop Enemy AI): it has had an update (frozen from then on) */
    int dbg_upd;
    /* the character: its animation component's root (+0xe0), the provider's motion this step
     * (+0x1c0 displacement, world; +0x1e0 rotation, here its yaw), the transform GERA moves it by, its
     * AnimationSet, the character action (+0xb34) and the blackboard values its AI would own */
    struct VmTrack *trk;
    char entry[128];
    int entry_done;
    /* the track's pose state (+0x34: the last c811 value its graph reported, 99 none), the component's authored
     * transitions file (+0x14, the AnimationSet's AuthoredTransitions), and a
     * TransitionOperation's cross-fade request the track applies after its update */
    /* (an AsoFile) */
    int tstate;
    const void *trans;
    const uint8_t *rq_aso;
    uint32_t rq_size;
    int rq_idx;
    float rq_blend;
    int rq_on;
    int rq_lis, play_lis; /* the listener a faded TransitionOperation passes on */
    float pos[3], facing, disp[3], dyaw;
    const BpdObject *aset;
    EaglAction *act;
    float stance;
    int idx;
    /* the team's layers: +0x150 the layer hint (also the proxy's
     * filter) 8 / 6 / 3 / 0xff for encounter team 0 / 1 / 2 / other; the hit capsule's layer (+0x148) 0x33 for team 1,
     * else the default 29 */
    int team_hint;
    uint32_t body_layer;
    EaglAI ai;             /* the AI controller's movement parts (eagl_ai.c) */
    EaglAgent *ag;         /* its perception and target object (eagl_percept.c; fixed address) */
    EaglHearing *hear;     /* its hearing component (AI +0xda0, eagl_hear.c; fixed address) */
    const BpdObject *arch; /* the archetype (AI reads its fields) */
    EaglNpcSM *sm;         /* the NPC state machine and behaviours (eagl_npcsm.c; fixed address) */
    EaglSquadAI *sq;       /* its squad's AI (AI +0x1180; eagl_squad.c), NULL none */
    /* the NPCMutator (AI +0x2fd4, made from the archetype's NPCMutator): type 1 OddJob
     * (0xc bytes), 2 the miniboss bonus effect (0x18), 3 Dr. No (0xc); 4 makes
     * none (0 here) */
    /* OddJob +8; miniboss +8 / +0xc / +0x10 / +0x14 */
    struct {
        int type;
        uint8_t vuln;
        float armor, aggr, dmg, panic;
    } mut;
    EaglJointPose *pose;
    float (*Wm)[16], (*S)[16];
    /* the weapons (character +0xd84: WeaponSlot1, WeaponSlot2, GrenadeSlot, a fourth never filled), the hand +0xd94,
     * firing +0xea5, the muzzle locator +0xacc / +0xad0 / +0xae0, the attach slots (+0x780, 0x60 each; GERA keeps the
     * two hands) and +0x320 (animation event c811) */
    NpcGun gun[4];
    int hand;
    uint8_t firing, muz_on;
    int muz_slot;
    float muzM[16];
    struct {
        int on, gun, joint, has_hold;
        float H[16];
    } att[2];
    int x320;
    /* damage: health / armor (HitPoints x NPCHealth<difficulty>, ArmorPoints x NPCArmor<..>, the
     * state machine root's +0x28), +0x5c damage enabled, +0xe00 / +0xe04 the hit window / count, +0xdb2 hit before,
     * CFatalState (dead), the death drop done (+0xf20) */
    float health, armor, hit_t;
    int hit_n;
    uint8_t hit_before, dmg_on, dead, dropped;
    /* the root's field-named messages: the CRC-32 of the NPC instance's
     * MakeInvulnerable / MakeVulnerable strings (0 when empty), handled */
    uint32_t inv_msg, vul_msg;
    /* a hostage the player holds when its spawner lets it go (Kill / Freeze, 0x239 -> CMeatshieldedState
     * without an NPC captor: only the holder's 0x3b): the object lives on, no longer its spawner's, until its own death
     * destroys it. GERA keeps updating it apart from the script's list */
    uint8_t detached;
    int last_sector, last_type, last_zone; /* the AI root's last hit: +0x9c / +0xa0 / +0xa4 */
    char idle[128];
    SkinInst inst[3][2]; /* per LOD: body, head */
    /* its skin stage is queued on the skin worker (skinjob.h) until the
     * next chars_skin_sync */
    uint8_t skj_pend;
    /* the shadow silhouette's LOD (body, head): rows the worker made
     * alongside (optional: sil_done), else draw_silhouette makes them as before */
    SkinInst sil[2];
    uint8_t sil_done[2], sil_lod;
    float skj_pos[3]; /* (logging) its position at the queueing, for the skin diagnostic line */
    EaglIrrSampler irr;
    /* physics: its Havok character proxy (+0xed4; a fixed address, in the collision world's phantoms), the
     * stored vertical velocity (+0x1c8 x 59.94) and the log's counters */
    HkpProxy *px;
    float vz;
    int ph_logged;
    float ph_t;
    /* (GERA departure) the physics in fixed 2-v-blank steps: the clock (the
     * v-blank of root motion not stepped yet and its displacement), the last step's feet change per v-blank, and the
     * node translation saved while the draw shows it extrapolated by the clock's v-blank (eagl_chars_draw_begin / end)
     */
    HkpNpcClock fs;
    float fs_fx[3], fs_msave[3];
    uint8_t fs_saved;
    int tr_after, tr_on; /* (GERA_NPC_TRACE) frames left to trace after an approach; on the nav network */
    /* the ragdoll switch: +0xce9 pending (character: +0xcf0 the impulse's centre,
     * +0xcea, +0xcec its power, +0xd00 / +0xd04), +0xce8 ragdolling, +0xf1c the death-into-a-wall watch
     * AI +0x284 (4 for a Deathtrap, else 2) */
    uint8_t rd_pending, rd_flag, ragdoll, death_watch;
    float rd_center[3], rd_power, rd_d00, rd_d04;
    int ai284;
    /* the Ragdoll animation node: built on its first update, then the pose's source */
    EaglRagdoll rd;
    uint8_t rd_build;
    float rd_logt;
    /* a gag's settings on the character (ScriptedGag actions): the proxy's gravity (+0x281, 0 = the animation alone
     * moves it), the collision layer kept by ChangeCollision (its director's +8, -1 none), +0xa94 CanForceAim, +0xd1c
     * HeadTrackPlayer, the guns hidden */
    uint8_t gag_force_aim, gag_head_track, gag_hide_wpn;
    int gag_coll;
    uint8_t a95; /* +0xa95: set by the shooting states: the original leaves the aim alone */
    /* the joint trackers (eagl_track.h): +0x340 the aim, +0x4a8 the prop, +0x610 the head (set up from the character),
     * switched; +0xdb1 the head's last switch (read
     * only, which nothing calls) */
    EaglJTrack jt_aim, jt_prop, jt_head;
    uint8_t db1;
    /* +0xaa0 the head tracker's look point while +0xab0 (the grenade responses') */
    float look[3];
    uint8_t look_on;
    /* the death's aftermath: the character's fade (+0xa84: mode 2 = out, time, duration,
     * the visible fraction), hidden at 0 (+0xe98); the fatal state's done flag and its MarkForDestroy
     * timer (v-blanks), the destruction sent */
    struct {
        int mode;
        float t, dur, frac;
    } fade;
    uint8_t hidden, death_done, destroyed;
    float mfd_vb;
    /* vaporized (+0x2bc / +0xb24 render nodes and the guns +0xd20 off) */
    uint8_t vapor;
    /* its body node's CShadow and the shadow's CProjector (eagl_shadow.h; plain data: moves with the soldier) */
    EaglShadow sh;
    /* the meat shield: AI +0xd00 the partner, +0xd10 the offset (a half turn when
     * flipped, translation t), character +0x230 the placement mode (0 none, 1 / 3 placed and (1) turned by the
     * partner's world matrix, 2 by the player's camera matrix, 4 turned only, 6 moved over +0x238 v-blanks to a
     * matrix), +0x33ec the collision layer kept, the guns hidden */
    EaglAgent *ms_partner;
    int ms_mode, ms_flip;
    float ms_t[3];
    uint8_t rel_log;   /* (GERA log: steps left of a released hostage's physics diagnostics) */
    int16_t floor_snd; /* +0x286: the floor's material sound (0x28) */
    /* +0x281 cleared (the player's approach; set again only by the knock): z from the animation's motion, no gravity */
    uint8_t z_anim;
    /* +0x22b: hurtling, set by the Magnetic Field's per-step (its
       physics, no gravity and the EndHurtling* messages, is not ported) */
    uint8_t hurtle;
    uint32_t ms_kept_layer, ms_kept_body;
    uint8_t ms_hide, ms_kept;
    /* the layer last set, which also
       sets the phantom's filter (px->layer); at the death sets only the
       phantom's, so this stays (the ragdoll bump, the kept layers read it) */
    uint32_t char_layer;
    float ms_to[3], ms_to_yaw, ms_ldur; /* mode 6: the target (+0x240) and its v-blanks left (+0x238) */
    float ms_pitch;                     /* mode 2: X rotation, the camera's pitch */
    /* the render nodes' bucket (+700 / +0xb24 +0x74) 0x1e, the viewmodel's;
     * else the default 7 */
    uint8_t vm_bucket;
    /* the voice: the archetype's VoiceType (its first three characters); the lip sync weight LipsyncBlendWeight
     * (+0xec8; written by the speaking stream's filter
     * and kept after the line) */
    char voice[4];
    float lip;
    /* the MRI's see-through mark (the render node's +0xa8 bit 0x20) */
    uint8_t mri;
    /* the eye shield object's sounds (AI +0x2fe0 +0x1d0 NPC_Eye_Shield_On, +0x1e0 NPC_Eye_Energy_Loop, on the
     * character's node) */
    uint32_t sh_snd[2];
    /* the hit capsule body's translation (in the step's: +0xa0 after the
     * teleport, before the physics step moves the character); the casts after the world step meet it there */
    float cap[3];
} Soldier;
/* a gun's projectile layer (+0x200) from its owner's layer hint and its tuning's ProjectileBullet
 * (+0x1d0 -> +0x64): the player (2) 4 / 10, team 2 (3; also 0xe, 0x18) 5 / 11, team 1 (6) 7 / 12, else 0xff */
static uint32_t gun_layer(int hint, int projectile) {
    switch (hint) {
        case 2: return projectile ? 4u : 10u;
        case 3:
        case 0xe:
        case 0x18: return projectile ? 5u : 11u;
        case 6: return projectile ? 7u : 12u;
        default: return 0xffu;
    }
}
static Soldier *g_sol;
static int g_nsol, g_capsol;
/* the AI's live grenades */
static int g_glive[64];
static int g_nglive;
/* the meat shield's player side, defined with the melee code */
static int ms_cond(const void *v);
static void ms_arms_event(int type);
static void ms_release_anim(const char *entry);
static int ms_grabbable(void);
static const char *ms_grab(void);
static int ms_arms(const char *entry, int mode, int completion);
static int ms_arms_in(const char *f, const char *entry, int mode, int completion);
static const char *g_ms_grab_folder;
static void ms_restore(void);
static void ms_pitch_blend(float to, float vb);
static void ms_release(void);
static void ms_send_target(int id);
static int ms_blocks_pickup(int ptype);
static void ms_dead(void);
static int ms_sees_thoracic(const Soldier *t);

/* (diagnostics) the last skin_upload's non-finite count / largest |coordinate| */
static uint32_t g_skin_bad;
static float g_skin_max;
/* (logging builds) the soldier being updated, for the watchdog */
volatile const char *eagl_wd_sol, *eagl_wd_sub;
void (*eagl_prof_mark)(const char *label);
void (*eagl_chars_load_mark)(const char *what); /* NULL in release builds */
void (*eagl_chars_load_note)(const char *line); /* (profile builds) the LOADCHARS line */
void (*eagl_prof_note)(const char *line);       /* (profiling builds: a module's own prof.log line) */
#ifdef GERA_PROF
#define PMK(s) (eagl_prof_mark ? eagl_prof_mark(s) : (void)0)
#else
#define PMK(s) ((void)0)
#endif
#ifdef GERA_WD
#define WDS(n, s) (eagl_wd_sol = (n), eagl_wd_sub = (s), PMK(s))
#else
#define WDS(n, s) PMK(s)
#endif
static void npc_drop(Soldier *s);  /* (projectiles, below) */
static void mut_death(Soldier *s); /* the NPCMutator's */
static void sm_speech(void *u, int type);
static void npc_fire_op(void *u, int op, float p);
static Soldier *sol_of(const void *npc);
/* NPC gags (the level script's side), below */
static EaglCharGagHooks g_gh;
static int g_gh_on;
static int sol_gag_start(void *u, const char *gag);
static void sol_gag_stop(void *u);
static void sol_gag_event(void *u, int id);
/* the difficulty (eagl_chars_set_difficulty, from the profile at the level's load): (the level
 * load) copies the profile's, which the DifficultyTuning readers switch on: 0 Easy, 1 Medium, 2 Hard, 3 Legendary,
 * others 1.0 (as an absent DifficultyTuning);
 * is 2 before. The hit boxes read the profile's value with another mapping (1 Easy, 2 Medium,
 * 3 / others the full set). */
static const Bpd *g_bpd; /* the level's .bpd */
static int g_prof_diff = 2;
static float diff_f(const BpdObject *dt, const char *base) {
    static const char *const SUF[4] = { "Easy", "Medium", "Hard", "Legendary" };
    if (!dt || g_prof_diff < 0 || g_prof_diff > 3) return 1.0f;
    char k[48];
    snprintf(k, sizeof k, "%s%s", base, SUF[g_prof_diff]);
    return bpd_get_float(g_bpd, dt, k, 1.0f);
}
void eagl_chars_set_difficulty(int d) {
    g_prof_diff = d;
}
/* DifficultyTuning NPCHealth / NPCArmor<difficulty> */
static float g_npc_health = 1.0f, g_npc_armor = 1.0f;

typedef struct {
    char name[64];
    uint8_t *b;
    uint32_t size;
} AsoFile;
static AsoFile *g_aso;
static int g_naso;
static uint8_t *g_bankbuf;
static EaglAnimBank g_bank;
static int g_have_bank;
/* eagl_chars_set_bank_bytes */
static const uint8_t *g_bank_src;
static uint32_t g_bank_src_n;
void eagl_chars_set_bank_bytes(const uint8_t *b, uint32_t n) {
    g_bank_src = b;
    g_bank_src_n = b ? n : 0;
}
static const Lfc *g_lfc_tmp;

/* the instances whose ChildType is PlayerStart, in .bpd order: the first with SavePointID ==
 * sp and ID == sp, else the first with SavePointID == sp; NULL none */
const BpdObject *eagl_player_start(const Bpd *b, int sp) {
    const BpdObject *first = NULL;
    for (uint32_t i = 0; i < b->nobj; i++) {
        const BpdObject *o = &b->obj[i];
        const void *ct = bpd_field(b, o, "ChildType");
        if (!ct) continue;
        uint32_t si;
        memcpy(&si, ct, 4);
        const char *c = si && si < b->nstr ? b->strs[si] : NULL;
        if (!c) continue;
        const char *bn = strrchr(c, '\\'), *b2 = strrchr(c, '/');
        if (b2 && (!bn || b2 > bn)) bn = b2;
        bn = bn ? bn + 1 : c;
        if (strncasecmp(bn, "PlayerStart", 11) || (bn[11] && bn[11] != '.')) continue;
        int32_t sv = -1, id = -1;
        const void *f = bpd_field(b, o, "SavePointID");
        if (f) memcpy(&sv, f, 4);
        f = bpd_field(b, o, "ID");
        if (f) memcpy(&id, f, 4);
        if (sv != sp) continue;
        if (id == sp) return o;
        if (!first) first = o;
    }
    return first;
}
typedef struct {
    uint32_t type;
    int ok;
    EaglSkel skel;
    uint8_t *skelbuf;
    float (*ib)[16];
    SkinGpu mesh;
} AnimType;
typedef struct {
    int on, at;
    char name[48];
    float M[16];
    EaglJointPose *pose;
    float (*Wm)[16], (*S)[16];
    SkinInst inst;
    EaglGNode *g;
    const AsoFile *aso;
    int entry;
    EaglIrrSampler irr;
} AnimObj;
static AnimType *g_aot;
static int g_naot;
static AnimObj *g_ao;
static int g_nao;

static void animobj_level(const Lfc *l, const Bpd *bpd);
static const AsoFile *aso_file(const char *ref) { /* "path/file:Entry" -> file.aso (loaded at init) */
    const char *colon = strrchr(ref, ':'), *slash = strrchr(ref, '/');
    const char *bs = strrchr(ref, '\\');
    if (bs && (!slash || bs > slash)) slash = bs;
    const char *s = slash ? slash + 1 : ref;
    size_t l = colon ? (size_t)(colon - s) : strlen(s);
    char nm[64];
    snprintf(nm, sizeof(nm), "%.*s.aso", (int)l, s);
    for (int i = 0; i < g_naso; i++)
        if (!strcasecmp(g_aso[i].name, nm)) return &g_aso[i];
    if (!g_lv) return NULL;
    const VivEntry *e = viv_find(g_lv, nm);
    if (!e) { /* viv names are case-sensitive: scan */
        for (uint32_t i = 0; i < g_lv->count; i++)
            if (!strcasecmp(g_lv->entries[i].name, nm)) {
                e = &g_lv->entries[i];
                break;
            }
    }
    if (!e) return NULL;
    LC_T0;
    g_aso = realloc(g_aso, (g_naso + 1) * sizeof(AsoFile));
    AsoFile *a = &g_aso[g_naso++];
    snprintf(a->name, sizeof(a->name), "%s", nm);
    a->b = viv_read(g_lv, e);
    a->size = a->b ? e->size : 0;
    LC_ADD(4);
#ifdef GERA_PROF
    g_lc_aso++;
#endif
    return a;
}

/* (soldiers play through the graph runtime and the character action: npc_play / npc_step below) */

/* The type's HiddenGeometry. The factory builds one model
 * object per type and mesh slot (body / head per LOD, +0x50 .. +0x6c, each) and hands every
 * HiddenGeometry string to each of them: the string's CRC-32 (case-sensitive) against the
 * model's group map (+0x1c), whose keys made from the mesh's group names: a leading '*' dropped, at most 127
 * characters, cut at the first "__" ("DNL2GM1Shape__3~Moh3_Skin_Specular" -> "DNL2GM1Shape"). Every match is marked
 * hidden (+0x19 = 1); names no group has are ignored. Before each draw writes each group's slot 0 if hidden, else 1,
 * into the shared mesh, and the original skips a group whose slot is
 * 0 (methods in no group are never drawn while the mesh has groups). Nothing changes them afterwards for characters
 * (only other callers are the factory and the player's M008 sword shape). */
static void skin_hidden(SkinGpu *g, const Lfc *l, int o) {
    g->hide = 0;
    if (!g->ok || !g->m.ngrp) return;
    uint64_t all = g->m.nrm_ >= 64 ? ~0ull : (1ull << g->m.nrm_) - 1, in = 0;
    const uint8_t *r = lfc_rec(l, o, "HiddenGeometry");
    uint32_t nh = r ? rd32(r + 8) : 0;
    for (int k = 0; k < g->m.ngrp; k++) {
        in |= g->m.grp_rms[k];
        const char *n = g->m.grp_name[k];
        if (*n == '*') n++;
        char key[128];
        snprintf(key, sizeof(key), "%s", n);
        char *cut = strstr(key, "__");
        if (cut) *cut = 0;
        uint32_t c = eagl_crc32(key);
        for (uint32_t h = 0; h < nh; h++) {
            const char *hs = lfc_str(l, o, "HiddenGeometry", h);
            if (hs && eagl_crc32(hs) == c) {
                g->hide |= g->m.grp_rms[k];
                break;
            }
        }
    }
    g->hide = (g->hide | ~in) & all;
}

static int chartype(const Lfc *l, uint32_t type) {
    for (int i = 0; i < g_nct; i++)
        if (g_ct[i].type == type) return g_ct[i].ok ? i : -1;
    g_ct = realloc(g_ct, (g_nct + 1) * sizeof(CharType));
    CharType *c = &g_ct[g_nct];
    memset(c, 0, sizeof(*c));
    c->type = type;
    int idx = g_nct++;
    int o = lfc_find(l, eagl_crc32("ANIMOBJECT"), type);
    if (o < 0) {
        logf_("characters: no ANIMOBJECT with ObjectType %08x", (unsigned)type);
        return -1;
    }
    const char *sk = lfc_str(l, o, "Skeleton", 0);
    const VivEntry *e = sk ? viv_find(g_lv, sk) : NULL;
    c->skelbuf = e ? viv_read(g_lv, e) : NULL;
    if (!c->skelbuf || eagl_skel_load(&c->skel, c->skelbuf, e->size)) {
        logf_("characters: skeleton %s missing", sk ? sk : "?");
        return -1;
    }
    c->ib = malloc(c->skel.n * 64);
    for (uint32_t j = 0; j < c->skel.n; j++) memcpy(c->ib[j], c->skel.j[j].invbind, 64);
    static const char *const BM[3] = { "BodyMesh", "BodyMeshLOD2", "BodyMeshLOD3" }, *const HM[3] = { "HeadMesh",
                                                                                                      "HeadMeshLOD2",
                                                                                                      "HeadMeshLOD3" };
    static const char *const BT[3] = { "BodyTexture", "BodyTexture2", "BodyTexture3" }, *const HT[3] = {
        "HeadTexture", "HeadTexture2", "HeadTexture3"
    };
    static const char *const LD[3] = { "LODDistance1", "LODDistance2", "LODDistance3" };
    for (int k = 0; k < 3; k++) {
        const char *bt[4] = { 0 }, *ht[4] = { 0 };
        int nb = 0, nh = 0;
        for (uint32_t q = 0; q < 4; q++) {
            const char *s = lfc_str(l, o, BT[k], q);
            if (s) bt[nb++] = s;
        }
        for (uint32_t q = 0; q < 4; q++) {
            const char *s = lfc_str(l, o, HT[k], q);
            if (s) ht[nh++] = s;
        }
        skin_gpu_load(&c->body[k], lfc_str(l, o, BM[k], 0), bt, nb);
        skin_gpu_load(&c->head[k], lfc_str(l, o, HM[k], 0), ht, nh);
        skin_hidden(&c->body[k], l, o);
        skin_hidden(&c->head[k], l, o);
        if (c->body[k].hide || c->head[k].hide)
            logf_("characters: type %08x LOD%d: HiddenGeometry hides body methods %llx, head methods %llx",
                  (unsigned)type, k + 1, (unsigned long long)c->body[k].hide, (unsigned long long)c->head[k].hide);
        c->lod[k] = lfc_float(l, o, LD[k], 1e9f);
    }
    /* the hit boxes (none when CollisionData is empty; else by the profile's difficulty
     * 1 CollisionDataEasy, 2 CollisionDataMedium, 3 CollisionData, others CollisionData ("Unknown difficulty level.
     * Assuming Level Hard"), CollisionData when the chosen one is empty): .col {u8
     * version, u8, u8 count, u8; count x 0x4c-byte records {size xyz (full lengths), 3x3 rows, translation, +0x3c 0,
     * +0x40 part id, +0x44 name offset, +0x48 name length}} */
    {
        /* none without CollisionData; the difficulty's set when it has one, else CollisionData */
        const char *full = lfc_str(l, o, "CollisionData", 0),
                   *pick = g_prof_diff == 1   ? lfc_str(l, o, "CollisionDataEasy", 0)
                           : g_prof_diff == 2 ? lfc_str(l, o, "CollisionDataMedium", 0)
                                              : NULL;
        const char *cn = !full ? NULL : pick ? pick : full;
        const VivEntry *ce = cn ? viv_find(g_lv, cn) : NULL;
        uint8_t *cb = ce ? viv_read(g_lv, ce) : NULL;
        if (cb && ce->size >= 4) {
            uint32_t cnt = cb[2];
            for (uint32_t k = 0; k < cnt && c->nbox < 24 && 4 + 0x4c * (k + 1) <= ce->size; k++) {
                const uint8_t *r = cb + 4 + 0x4c * k;
                float f[15];
                memcpy(f, r, 60);
                uint32_t no = rd32(r + 0x44), ln = rd32(r + 0x48);
                if (no + ln > ce->size || ln >= sizeof(c->box[0].name)) continue;
                memcpy(c->box[c->nbox].name, cb + no, ln);
                c->box[c->nbox].name[ln] = 0;
                c->box[c->nbox].joint = eagl_skel_find(&c->skel, c->box[c->nbox].name);
                if (c->box[c->nbox].joint < 0) continue;
                for (int a = 0; a < 3; a++) c->box[c->nbox].h[a] = f[a] * 0.5f;
                float L[16] = {
                    f[3], f[4], f[5], 0, f[6], f[7], f[8], 0, f[9], f[10], f[11], 0, f[12], f[13], f[14], 1
                };
                memcpy(c->box[c->nbox].L, L, 64);
                c->nbox++;
            }
        }
        free(cb);
        logf_("characters: type %08x: hit boxes %s (%d)", (unsigned)type, cn ? cn : "-", c->nbox);
    }
    c->ok = c->body[0].ok;
    logf_("characters: type %08x: skeleton %s (%u joints), LOD distances %.1f %.1f %.1f", (unsigned)type, sk, c->skel.n,
          c->lod[0], c->lod[1], c->lod[2]);
    return c->ok ? idx : -1;
}

/* the .crp base name's CRC-32 is the ANIMOBJECT's ObjectType */
static uint32_t crp_type(const char *crp) {
    if (!crp) return 0;
    const char *s = strrchr(crp, '\\'), *t = strrchr(crp, '/');
    if (t && (!s || t > s)) s = t;
    s = s ? s + 1 : crp;
    char b[96];
    snprintf(b, sizeof(b), "%s", s);
    char *dot = strrchr(b, '.');
    if (dot) *dot = 0;
    return eagl_crc32(b);
}
static const char *bpd_str(const BpdObject *o, const char *f) {
    uint32_t t;
    const void *v = bpd_field_typed(g_bpd, o, f, &t);
    if (!v) return NULL;
    uint32_t si;
    memcpy(&si, v, 4);
    return si && si < g_bpd->nstr ? g_bpd->strs[si] : NULL;
}
static const BpdObject *bpd_named(const char *name) {
    return bpd_by_name(g_bpd, name); /* (the first of that name, by the table) */
}

/* ------------------------------------------------------------------ viewmodel */
typedef struct {
    int ok;
    EaglSkel skel;
    uint8_t *skelbuf;
    float (*ib)[16];
    SkinGpu mesh;
    EaglJointPose *pose;
    float (*Wm)[16], (*S)[16];
    SkinInst inst;
    struct VmTrack *cur; /* the component's root: a graph, or a cross-fade from older ones */
    const AsoFile *aso;
    char ref[160], entry[48];
    int approx, starts;
    /* the request's completion telegram (+0x2b4; -1 none); messages that reached
     * its listener (+0x2b0) since the last completions pass */
    int comp, comp_pend;
    const char *name; /* "hands" / "gun" (logs) */
    float pos[3];     /* the object's world position (attached sounds follow it) */
    uint32_t snd[8];  /* playing sounds attached to the object */
    /* the arms' masked layers (the animation component's map, keyed by the mask): [0] (the left
     * arm), [1] (root, spine, head, the right arm); +0x18 active, +0x1c weight; the completion slots +0x3dc /
     * */
    struct {
        struct VmTrack *t;
        float w;
        int on, comp, comp_pend;
        char entry[48];
    } lay[2];
    EaglJointPose *ltmp;
    struct PW *pw; /* a weapon object's part: its weapon (the events' handler) */
    /* a weapon object's copy of its definition's model: skeleton, mesh and
     * inverse binds belong to the definition */
    int shared;
} VmPart;
static VmPart g_arms;
/* per arms joint: is its complement */
static uint8_t *g_mask_r;
static char g_arms_folder[32]; /* the arms' (PLAYERMELEEWEAPON's) AnimFolder (+0x3a2): the original files */
/* the arms' type (its ObjectName CRC, the player's +0x25c): the melee's weapon */
static uint32_t g_arms_type;
static float g_vm_M[16], g_vm_L;
static int g_vm_ok, g_vm_cam = -1; /* the arms' JO_meatShieldCam */

/* ---- the player's weapons (dual wield: every weapon type, two guns, the grenade weapon).
 * WeaponTypeTuning (.bpd objects, loader, a 0x12c-byte record; the weapon's is the one whose WeaponCRPFile is
 * its crp, NPCWeapon 0): the fields GERA uses. The loader scales Accuracy / MaxRecoil / AccuracyRecover / Recoil x;
 * they only feed the projectiles' spread, kept raw here. */
typedef struct {
    int ok;
    const char *name;
    int16_t clip_size, fire_rate; /* +4 WeaponClipSize, +6 FireRate (v-blanks between shots) */
    float muzzle_speed;           /* +8 */
    uint32_t bullet_type, type;   /* +0xc BulletType (the inventory key), +0x10 ThisWeaponType */
    float accuracy, max_recoil, acc_recover, recoil, fire_z; /* +0x1c .. +0x2c */
    /* +0x30 SoundID, +0x32 SoundLoop */
    int16_t sound_id;
    uint8_t sound_loop;
    float loudness;                                                 /* +0x38 */
    int16_t projectile, number_fired, max_ammo, max_zoom, dec_clip; /* +0x64 +0x66 +0x68 +0x6c +0xe8 */
    float strafe_mod, fwd_mod; /* +0xb8 StrafeSpeedMod, +0xbc ForwardSpeedMod (two-handed only) */
    /* the gun's movement sway: +0xc0 MinStrafeConstraint, +0xc4 MaxStrafeConstraint, +0xc8
     * MinMoveConstraint, +0xcc MaxMoveConstraint, +0xd0 StrafeSpeed, +0xd4 MoveSpeed, +0xd8 StrafeRecover, +0xdc
     * MoveRecover, +0xe0 StrafeInterpolation, +0xe4 MoveInterpolation (the loader stores them as read) */
    float sw_min_s, sw_max_s, sw_min_m, sw_max_m, sw_speed_s, sw_speed_m, sw_rec_s, sw_rec_m, sw_int_s, sw_int_m;
    /* the zoom levels (+0x70 + 0x10 n for Scopex2 / 4 / 6 / 8, n = the player's +0x54c): TurnXSpeedMod,
     * TurnYSpeedMod (stored, never read: the original scales both axes by TurnX), Accuracy (degrees here: the loader's
     * x pi / 180) and AccuracyRecover (the loader does not convert it: used as radians per second as it is) */
    float scope[4][4];
    /* +0xb0 ScopeStrafeSpeedMod, +0xb4 ScopeForwardSpeedMod (x (1.4 - it)) */
    float scope_strafe, scope_fwd;
    uint8_t two_handed, unlimited, easy_aim; /* +0x119 +0x11a +0x11b */
    /* AIVoiceCallOnPickup: not stored reads it from the
     * .bpd object the loader keeps at +0x128 (0 when the class lacks the field) */
    int ai_pickup;
} WpnTuning;
/* ..: CRC("WEAPON_TYPE_<x>") */
static uint32_t WT_PISTOL, WT_SMG, WT_RIFLEAUTO, WT_RIFLEBOLT, WT_DETONATOR, WT_GRENADE, WT_DEATHTRAP;
/* a weapon's gun logic (the weapon's +0x420; created) */
typedef struct {
    int ok;
    WpnTuning t;             /* +0x1d0 */
    int16_t loaded, clip;    /* +0x1e8 rounds taken from the inventory not yet in the clip, +0x1ea clip */
    float cooldown, burst_t; /* +0x1ec (v-blanks), +0x1f0 */
    /* +0x1f4, +0x1f8 (1 idle, 2 fire one, 3 fire and auto-refill, 0 NPC burst) */
    int burst_n, mode;
    float damage;           /* +0x1fc */
    uint8_t flags, updated; /* +0x240 (1 refill pending, 2 fired this step, 8 full refill), +0x241 */
    /* +0x26c (the owner is a network replica, never in
     * the campaign; not a mounted gun), +0x284, +0x291, +0x2ac */
    uint8_t mounted, start_loop, enabled, refilled;
    /* +0x2a8 the last projectile (weakly linked, +0x294): its thrown id, while it
     * lives; a detonator is "active" while its charge does */
    int deployed;
    int extra;    /* +0x288 extra bullets per shot */
    float spread; /* +0x2b0: the player's spread (radians), each step */
    float acc_t;  /* +0x2b4 */
    /* +0x210 the fire direction: the weapon's update sets the aim
     * object's forward, easy aim its guided one */
    float dir[3];
    uint32_t loop; /* +0x280 the loop sound */
    /* +0x285: the owner's zoom; read only, the player's projectile
     * trail's muzzle offset, skipped while zoomed (that offset is not in GERA: its trails
     * always start at the projectile, as the original's zoomed ones do) */
    uint8_t zoomed;
    int shots; /* (log) */
} GunLogic;
/* a PLAYERWEAPON definition (the .lfc record, ObjectName = CRC of the crp's base name), loaded with the level while its
 * archive is open: the model and the hands' / object's files of its AnimFolder, the definition's fields, its
 * WeaponTypeTuning and muzzle effects. GERA loads every PLAYERWEAPON of the level (the swap can take any of them). */
typedef struct {
    int ok;
    uint32_t otype;
    int lfc;
    const char *crp;
    /* CRC of DisplayName: the WeaponTypeTuning's +0x60 (its loader takes it
     * from the first PLAYERWEAPON whose ObjectName is the tuning's type), the CSA
     * box's weapon icon (ShowCSABox +8); 0 without one */
    uint32_t disp;
    char folder[32]; /* AnimFolder (+0x3a2) */
    VmPart model;
    WpnTuning t;
    int aim_type, holsterable; /* AimType, IsHoldsterable (+0x438) */
    float zoom_fov, zoom_sens, kick_h, kick_v, kick_restore;
    /* MuzzleParticles (+0xec), DelayedMuzzleFlash (+0x118), JO_Fire_emit */
    uint32_t muz[8];
    int nmuz, muz_delayed, muz_joint;
    uint32_t muz_light; /* MuzzleLight (+0x42c): a LightFlashTuning name CRC, 0 none */
    /* ShellMesh (+0x434 count, +0x430 the object types) */
    uint32_t shell[8];
    int nshell;
    /* ShellX/Y/ZVel +0x490.., ShellX/Y/ZRotMin +0x4a0.., Max +0x4b0..
     * (ShellX/Y/ZScale +0x4c0.. are stored and never read) */
    float shell_vel[3], shell_rmin[3], shell_rmax[3];
    int shell_joint; /* JO_Shell_emit */
} PwDef;
static PwDef *g_pwd;
static int g_npwd;
/* a PLAYERWEAPON object (makes one from its definition): its FirstPersonViewScript fields +0x3c4 the
 * animation state (0 idle, 7 raised, 8 lowered, 1 / 2 / 4 firing, 3 dry fire, 5 reloading, 9 an active detonator),
 * +0x3c0 drawn (its object's requests are ignored while 0), +0x3c2 hidden,
 * +0x3c8 the condition, +0x3e8 / +0x3ec the fidget chance / flag, +0x438 holsterable, +0x440 bit 2 a raise pending,
 * +0x47c dry fired (an empty clip has played DryFire), +0x47d set by the hands' cb34 (EndFire's condition); +0x4e4 the
 * muzzle flash pending */
typedef struct PW {
    int on, id;
    const PwDef *def;
    VmPart v;    /* the weapon object's model and animation */
    GunLogic gl; /* +0x420 */
    int anim_state, drawn, enabled, hidden, cond;
    float fidget_chance;
    int fidget;
    int holsterable, raise_pending, dryfired, x47d, muz_pending;
    int muz_lh; /* the muzzle light following JO_Fire_emit (eagl_light.h handle, 0 none) */
    /* its gun logic's render node sampler (+0x420 -> +0x174 -> +0xc0): lights the
     * gun on the multiplayer avatar (eagl_avatar.inc) */
    EaglIrrSampler irr;
    /* the gun logic's +0x220 (0 in the weapon's update
     * while drawn): where its proximity entity is tested */
    float fire_pt[3];
} PW;
static PW g_pw[6];
static int g_pw_ids;
/* the player's slots: +0x24c the right weapon, +0x250 the left, +0x254 the third (holstered),
 * +0x258 a weapon pending for the right hand, +0x260 the grenade weapon ("PlayerGrenadeHE") */
static struct {
    PW *r, *l, *h, *pend, *g;
} g_slot;
#ifdef THIRDPERSON_EXPERIMENT
/* the multiplayer avatar's events from the player's script (eagl_avatar.inc) */
static void av_msg(int id);
static void av_hand_action(int hand, const char *name);
static void av_reload(int hand);
static void av_punch(const char *entry);
static void av_grenade_fire(void);
static void av_left_trigger(void);
static void av_hit(void);
static void av_raise_right(void);
static void av_death(void);
static void av_dead_over(void);
static int av_gun_draws(EaglGunDraw *out, int n, int max); /* the avatar's guns (eagl_avatar.inc) */
static void av_muzzle(const PW *w, uint32_t type); /* the muzzle effects' copies on the avatar's gun */
/* the avatar's MP gun models (eagl_avatar.inc) */
static int av_mp_mesh_count(void);
static const char *av_mp_mesh(int k);
#else
/* no multiplayer avatar (THIRDPERSON_EXPERIMENT off: eagl_avatar.inc is not compiled in): its events from the
 * player's script are empty and compile to nothing */
static inline void av_msg(int id) {
    (void)id;
}
static inline void av_hand_action(int hand, const char *name) {
    (void)hand;
    (void)name;
}
static inline void av_reload(int hand) {
    (void)hand;
}
static inline void av_punch(const char *entry) {
    (void)entry;
}
static inline void av_grenade_fire(void) {}
static inline void av_left_trigger(void) {}
static inline void av_hit(void) {}
static inline void av_raise_right(void) {}
static inline void av_death(void) {}
static inline void av_dead_over(void) {}
static inline void av_muzzle(const PW *w, uint32_t type) {
    (void)w;
    (void)type;
}
#endif
/* the player's fields for the hands: +0x280 / +0x281 the hand buttons (the left / right weapon pickup), +0x283 the left
 * trigger blocked until released (after an empty left weapon is dropped), +0x288 a weapon pickup touched this step */
/* hand_l / hand_r: +0x280 / +0x281; block_l: the left trigger held over a swap; pending: +0x288; hold_block: +0x282
 * (the press took a pickup: no hold drop until both hand buttons are up); tl / tr, fl / fr: the controller's hold
 * timers (+8, v-blanks) and their fired flags (+0x10 / +0x11) */
/* wtype: the offered pickup's (+0x28c) */
static struct {
    int hand_l, hand_r, block_l, pending, hold_block;
    float tl, tr;
    int fl, fr;
    uint32_t wtype;
} g_hand;
static int g_arms_state;  /* the arms' +0x3c4 (GetPlayerWeaponState; the original sets 0) */
static int g_arms_hidden; /* the arms' +0x3c2 (ScriptedGagHidePlayerWeapon) */
/* the player's reload fields: +0x538 dual reload (both weapons of one type), +0x53c the dual reload's random
 * animation index, +0x11d4 set by the hands' SetReloadChoice and cleared by fire / reload presses */
static struct {
    int dual_reload;
    uint32_t anim_index;
    int reload_choice;
} g_pl;
static int wt_auto(const PW *w) {
    return w && (w->gl.t.type == WT_SMG || w->gl.t.type == WT_RIFLEAUTO);
}
/* The variables the hands' and gun's graphs read, kept on the arms (PLAYERMELEEWEAPON) object and written by the
 * player each step: MovementSpeed, TurnRight +0x37c and TurnUp; the graphs' expressions read them through the variable
 * provider at object. */
static struct {
    float speed, turn_r, turn_u; /* +0x378 / +0x37c / +0x380 */
    float move_s, aim_r, aim_u;  /* the player's smoothed values (player +0x4ac, +0x4b0, +0x4b4) */
    int moving;                  /* player +0x208 */
} g_vmv;
/* easy aim (eagl_easyaim.h): player +0x284, the profile's isAutoAimOn (options +0x3c bit 0, copied every controller
 * step through; the player's constructor clears it). GERA: set from the profile
 * every step (main.c, eagl_profile.c);
 * on unless eagl_chars_set_auto_aim(0). It hides the DYNCROSSHAIR, keeps off TurnRight / TurnUp
 * and turns on target search, guided guns and arms' lean. */
static int g_auto_aim = 1;
/* the aim object at player: +0x18 its target, a weak reference:
 * here the target's AI, cleared when the soldier is freed */
static const EaglAgent *g_ea_target;
/* PlayerEasyAimFrustumWidth / Height / Near / Far (PlayerTuning +0xa4 .. +0xb0) */
static float g_ea_fr[4];
static float g_mturn_last; /* this step's melee turn, applied after the node's world copy */
/* MovementSpeed as stored; (TurnRight, TurnUp) kept inside the diamond |x| + |y| <= 1, otherwise
 * moved onto its edge (x : y kept) and scaled by 0.95 */
static int vm_var(void *u, const char *name, double *v) {
    (void)u;
    float r = fabsf(g_vmv.turn_r), up = fabsf(g_vmv.turn_u), tr = g_vmv.turn_r, tu = g_vmv.turn_u;
    float f7 = (1.0f - 0.0f) * (r - 0.0f) - (up - 0.0f) * 0.0f;
    float f8 = (0.0f - 1.0f) * (r - 0.0f) - (1.0f - 0.0f) * (up - 1.0f);
    float f9 = (r - 1.0f) * 0.0f - (0.0f - 1.0f) * (up - 0.0f);
    if (!((0.0f <= f7 && 0.0f <= f8 && 0.0f <= f9) || (f7 < 0.0f && f8 < 0.0f && f9 < 0.0f))) {
        float a = 1.0f / (up / r + 1.0f), b = 1.0f - a;
        if (g_vmv.turn_r < 0.0f) a = 0.0f - a;
        if (g_vmv.turn_u < 0.0f) b = 0.0f - b;
        tr = a * 0.95f;
        tu = b * 0.95f;
    }
    if (!strcmp(name, "MovementSpeed")) {
        *v = g_vmv.speed;
        return 1;
    }
    if (!strcmp(name, "TurnRight")) {
        *v = tr;
        return 1;
    }
    if (!strcmp(name, "TurnUp")) {
        *v = tu;
        return 1;
    }
    return 0;
}
/* the C functions the graphs' scripts call; no meat shield in GERA yet */
static const char *const VM_FN[] = { "GetPlayerWeaponCondtion",
                                     "GetPlayerWeaponHand",
                                     "GetPlayerWeaponState",
                                     "GetPlayerWeaponAnimIndex",
                                     "GetPlayerWeaponIsDualReload",
                                     "GetPlayerWeaponIsFidgetingRight",
                                     "GetPlayerWeaponIsFidgetingLeft",
                                     "SetReloadChoice",
                                     "DoBlindFiring",
                                     "RegisterMeleeAnim" };
static int vm_has(void *u, const char *name) {
    (void)u;
    for (size_t i = 0; i < sizeof(VM_FN) / sizeof(VM_FN[0]); i++)
        if (!strcmp(name, VM_FN[i])) return 1;
    return 0;
}
static int vm_call(void *u, const char *name, const double *a, int n, double *r) {
    (void)u;
    (void)a;
    (void)n;
    if (!strcmp(name, "GetPlayerWeaponIsFidgetingRight")) {
        /* the right weapon's fidget flag (+0x3ec); when set, its fidget chance is reset */
        PW *w = g_slot.r;
        r[0] = w && w->fidget ? 1 : 0;
        if (w && w->fidget) w->fidget_chance = 0;
        return 1;
    }
    if (!strcmp(name, "GetPlayerWeaponHand")) {
        /* 1 with a right weapon and a left one other than the grenade weapon (+0x260) */
        r[0] = g_slot.r && g_slot.l && g_slot.l != g_slot.g ? 1 : 0;
        return 1;
    }
    if (!strcmp(name, "GetPlayerWeaponState")) {
        r[0] = g_arms_state;
        return 1;
    } /* the arms' +0x3c4 */
    /* GetPlayerWeaponIsDualReload / GetPlayerWeaponAnimIndex: the arms' player (+0x538) / +0x124 (+0x53c);
     * SetReloadChoice: its +0x11d4 = 1 */
    if (!strcmp(name, "GetPlayerWeaponIsDualReload")) {
        r[0] = g_pl.dual_reload;
        return 1;
    }
    if (!strcmp(name, "GetPlayerWeaponAnimIndex")) {
        r[0] = (double)(int32_t)g_pl.anim_index;
        return 1;
    }
    if (!strcmp(name, "SetReloadChoice")) {
        g_pl.reload_choice = 1;
        return 0;
    }
    if (!strncmp(name, "Get", 3)) {
        /* GetPlayerWeaponCondtion: the object's +0x3c8 (the meat-shield condition);
         * GetPlayerWeaponIsFidgetingLeft: the global (cleared when read), never set: 0 */
        r[0] = !strcmp(name, "GetPlayerWeaponCondtion") ? ms_cond(u) : 0;
        return 1;
    }
    return 0;
}
/* RegisterMeleeAnim: 4 arguments (entry, reaction, sweet spot, 0 / 1 right / left) -> with the
 * script's object (- 0xc0: its folder +0x3a2) */
static void melee_register(const char *entry, const char *reaction, float sweet, int hand, const char *folder);
static void fpv_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static int vm_call_s(void *u, const char *name, const double *a, const char *const *sa, int n, double *r) {
    if (!strcmp(name, "RegisterMeleeAnim")) {
        const VmPart *v = u;
        if (n < 4 || !sa[0] || !sa[1]) {
            fpv_log("RegisterMeleeAnim: bad arguments (%d)", n);
            return 0;
        }
        const char *folder = v == &g_arms ? g_arms_folder : v && v->pw ? v->pw->def->folder : v ? v->name : NULL;
        melee_register(sa[0], sa[1], (float)a[2], (int)a[3], folder);
        return 0;
    }
    return vm_call(u, name, a, n, r);
}
/* ------------------------------------------------------------------ timed events (the owner's
 * handler). Every animated object (constructor, +0x30c) takes its events through:
 *   0xcaf0: play alias `value` attached to the object (unless the SFX are muted; the weapon's and
 *           arms' is 0, so, the positional path the doors take; the tracker follows the object);
 *   0xc804 / 0xc805 / 0xc807 / 0xc808 / 0xc809 / 0xc80a / 0xc80c / 0xc810 / 0xca82: telegram 0xce / 0xd0 / 0xd3 /
 *           0x135 / 0x136 / 0xfe / 0x109 / 0x148 / 0xd5 to the object (value as the parameter for 0xce, 0xd0, 0xfe):
 *           the weapon's handler (0xce fire, ...) belongs to the weapon logic, not ported yet;
 *   0xc811: the object's with a looked-up id; anything else is ignored (0xc803, 0xc806, 0xca1e,
 *           0xcb31, 0xcb34 ... in the Walther's files reach nothing on these objects). */
static void fpv_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* GERA: a constant name's CRC, made at its first use (the names a bullet hit plays or spawns) */
#define CRC_ONCE(s)                                                                                                    \
    ({                                                                                                                 \
        static uint32_t crc_;                                                                                          \
        static int crc_ok_;                                                                                            \
        if (!crc_ok_) {                                                                                                \
            crc_ = eagl_crc32(s);                                                                                      \
            crc_ok_ = 1;                                                                                               \
        }                                                                                                              \
        crc_;                                                                                                          \
    })
static uint32_t (*g_snd_play)(uint32_t, const float *);
static void (*g_snd_stop)(uint32_t);
static void (*g_snd_pos)(uint32_t, const float *);
static int (*g_snd_playing)(uint32_t);
void eagl_chars_set_audio(uint32_t (*play)(uint32_t, const float *), void (*stop)(uint32_t),
                          void (*set_pos)(uint32_t, const float *), int (*playing)(uint32_t)) {
    g_snd_play = play;
    g_snd_stop = stop;
    g_snd_pos = set_pos;
    g_snd_playing = playing;
}
/* GERA: a stop that doesn't wait for the sound lock (snd_stop_queued; the impact sounds' oldest) */
static void (*g_snd_stop_q)(uint32_t);
void eagl_chars_set_audio_stop_queued(void (*stop)(uint32_t)) {
    g_snd_stop_q = stop;
}
static EaglCharVoice g_vo;
static int g_vo_on;
void eagl_chars_set_voice(const EaglCharVoice *v) {
    g_vo_on = v != NULL;
    if (v) g_vo = *v;
}
static int (*g_co_find)(void *, uint32_t *);
static void (*g_co_spent)(void *, int);
static void *g_co_ctx;
void eagl_chars_set_callout(int (*find)(void *, uint32_t *), void (*spent)(void *, int), void *ctx) {
    g_co_find = find;
    g_co_spent = spent;
    g_co_ctx = ctx;
}
static void wpn_msg(PW *w, int id, uint32_t value);
/* "WpnRld_<name>" reload sounds (table, 45 names; none of them is in 1_10's audio.ubr)
 */
static const char *const RELOAD_SND[45] = {
    "m1_ejectclip",       "m1_reload",          "g98_boltaction",     "shot_pumpback",      "shot_loadshell",
    "shot_pumpfwd",       "shot_pumpaction",    "mp40_ejectmag",      "mp40_insertmag",     "mp40_pullslider",
    "thom_ejectmag",      "thom_insertmag",     "thom_pullslider",    "spring_boltaction1", "spring_boltaction2",
    "spring_boltaction3", "spring_boltaction4", "spring_insertround", "bar_ejectmag",       "bar_insertmag",
    "bar_pullslider",     "g43_ejectmag",       "g43_insertmag",      "g43_pullslider",     "panzer_reload",
    "stg44_ejectmag",     "stg44_insertmag",    "stg44_pullslider",   "p38_ejectmag",       "p38_insertmag",
    "p38_pullslid",       "sil_ejectmag",       "sil_insertmag",      "sil_pullslider",     "colt_ejectmag",
    "colt_insertmag",     "colt_pullslider",    "p38_npcejectmag",    "p38_npcinsertmag",   "p38_npcslapmag",
    "mp40_npcejectmag",   "mp40_npcinsertmag",  "mp40_npcpullslider", "panzer_npcreload",   "m1_npcreload"
};
/* an event telegram to the object: a weapon's go to its handler; the arms' handler forwards to
 * its +0x14c and the player (+0x330), which do not handle these ids (logged once per id) */
static uint32_t g_fpv_val; /* the value of a telegram from an animation event (+0xc) */
static void fpv_msg(int id);
static void vm_tele(VmPart *v, int type, int tele, uint32_t value) {
    static char seen[0x400];
    if (v->pw) {
        wpn_msg(v->pw, tele, value);
        return;
    }
    if (tele >= 0 && tele < (int)sizeof(seen) && !seen[tele]) {
        seen[tele] = 1;
        fpv_log("hands event %04x -> telegram 0x%x to the arms (+0x14c / the player): no handler ported",
                type, tele);
    }
}
/* The animated object's event listeners: the anim component calls the one, which handles its events and passes the rest
 * to the next listener (+0x30c; then "Unknown or Unhandled opcode"). */
static void melee_contact(uint32_t v);
static void mvmt_sound(int type, uint32_t value, int mat, const float pos[3]);
static void vm_event(void *ctx, int type, uint32_t value) {
    VmPart *v = ctx;
    switch (type) {
        case 0xc803: vm_tele(v, type, 0xcf, value); return;
        case 0xc806: {
            vm_tele(v, type, 0xd1, value);
            /* (unless the SFX are muted): "WpnRld_<table[value]>" at the object (value < 45) */
            if (value < 45) {
                char n[48];
                snprintf(n, sizeof(n), "WpnRld_%s", RELOAD_SND[value]);
                uint32_t h = g_snd_play ? g_snd_play(eagl_crc32(n), v->pos) : 0;
                fpv_log("%s reload sound %s%s", v->name, n, h ? "" : " (not played)");
            }
            return;
        }
        case 0xc811:
            fpv_log("%s event c811 (%08x): +0x320 / not ported", v->name, (unsigned)value);
            return;
        /* (plays nothing for ca1e) */
        case 0xca1e: vm_tele(v, type, 0x154, value); return;
        case 0xca80: vm_tele(v, type, 0x1c2 + (int)value, value); return;
        case 0xca81: vm_tele(v, type, 0xde, value == 0); return;
        case 0xcb04: vm_tele(v, type, 0x23c, 0); return;
        /* -> telegram 0x32 to the owner (MeleeCombatState: nothing) */
        case 0xcb0a:
            if (v == &g_arms) {
                fpv_msg(0x32);
                return;
            }
            vm_tele(v, type, 0x32, 0);
            return;
        case 0xcb0f:
        case 0xcb11:
        case 0xcb12:
        case 0xcb13: /* the meat shield: to the context's target */
            if (v == &g_arms) {
                ms_arms_event(type);
                return;
            }
            break;
        case 0xcb0c:
        case 0xcb0d: /* the grapple's 0x3c / 0x3e (no grapple in single player) */
            if (v == &g_arms) {
                fpv_log("hands event %04x (the grapple) not reached in single player", type);
                return;
            }
            break;
        /* the punch's contact (the value: the hand; 2 / 3 multiplayer) */
        case 0xcb0b:
            if (v == &g_arms) {
                melee_contact(value);
                return;
            }
            break;
        case 0xcb22: /* -> telegram 0xdf to the player (value: 0 right, 1 left) */
            if (v == &g_arms) {
                g_fpv_val = value;
                fpv_msg(0xdf);
                return;
            }
            vm_tele(v, type, 0xdf, value);
            return;
        /* -> telegram 0xde to the owner (MeleeCombatState:
         * the grab's weapons kept, hidden until 0xdf / the exit) */
        case 0xcb23:
            if (v == &g_arms) {
                g_fpv_val = 0;
                fpv_msg(0xde);
                return;
            }
            vm_tele(v, type, 0xde, 0);
            return;
        /* the chamber */
        case 0xcb2c:
            if (v == &g_arms) {
                fpv_msg(0x12f);
                return;
            }
            vm_tele(v, type, 0x12f, value);
            return;
        case 0xcb2d:
            if (v == &g_arms) {
                fpv_msg(0x130);
                return;
            }
            vm_tele(v, type, 0x130, value);
            return;
        /* rumble: on the owner's controller (multiplayer port lookup), strength 1, value x 0.1 s.
         * Stubbed: the Vita has no vibration motor */
        case 0xc80b: return;
        case 0xcb2e: vm_tele(v, type, 0xd4, value); return;
        case 0xcb31: vm_tele(v, type, 0x249, value); return;
        case 0xcb34: vm_tele(v, type, 0xd2, value); return;
        /* with the part (the arms / the guns: the base, so +0x286 =
         * 0x28): a movement sound for ca00 / ca0a / ca13 at the part's position (MeleeHands.aso's ca13 1:
         * Mvmt_Rustle_Dramatic); nothing for the rest of list (ca16 .. ca34) */
        case 0xca00:
        case 0xca0a:
        case 0xca13: mvmt_sound(type, value, 0x28, v->pos); return;
        case 0xca16:
        case 0xca18:
        case 0xca19:
        case 0xca22:
        case 0xca24:
        case 0xca29:
        case 0xca2f:
        case 0xca34: return;
        case 0xca38:
        case 0xca39:
        case 0xca3b:
        case 0xca3d:
        case 0xca43:
        case 0xca53:
        case 0xca5a:
        case 0xca5d:
        case 0xc80d:
        case 0xc80e:
        case 0xc80f:
        case 0xc900:
        case 0xcb00:
        case 0xcb01:
        case 0xcb02:
        case 0xcb03:
        case 0xcb05:
        case 0xcb06:
        case 0xcb07:
        case 0xcb32:
        case 0xcb33:
            fpv_log(
                "%s event %04x (%08x): case not ported (sounds by index, rumble, player / character state)",
                v->name, type, (unsigned)value);
            return;
    }
    if (0xcb0b <= type && type <= 0xcb2b) {
        fpv_log("%s event %04x: case not ported", v->name, type);
        return;
    }
    /* the next listener */
    static const struct {
        int ev, tele;
    } T[] = { { 0xc804, 0xce }, { 0xc805, 0xd0 },  { 0xc807, 0xd3 },  { 0xc808, 0x135 }, { 0xc809, 0x136 },
              { 0xc80a, 0xfe }, { 0xc80c, 0x109 }, { 0xc810, 0x148 }, { 0xca82, 0xd5 } };
    if (type == 0xcaf0) {
        uint32_t h = g_snd_play ? g_snd_play(value, v->pos) : 0;
        fpv_log("%s sound #%08x%s", v->name, (unsigned)value, h ? "" : " (not played)");
        if (h) { /* keep it attached: a free slot, else the oldest */
            int k = 0;
            for (int i = 0; i < 8; i++)
                if (!v->snd[i] || (g_snd_playing && !g_snd_playing(v->snd[i]))) {
                    k = i;
                    break;
                }
            v->snd[k] = h;
        }
        return;
    }
    for (unsigned i = 0; i < sizeof(T) / sizeof(T[0]); i++)
        if (T[i].ev == type) {
            vm_tele(v, type, T[i].tele, value);
            return;
        }
    fpv_log("%s event %04x (%08x): unknown or unhandled opcode", v->name, type, (unsigned)value);
}
/* attached sounds follow their object (the tracker re-reads the position each frame) */
static void vm_sounds_follow(VmPart *v) {
    for (int i = 0; i < 8; i++) {
        if (!v->snd[i]) continue;
        if (g_snd_playing && !g_snd_playing(v->snd[i])) {
            v->snd[i] = 0;
            continue;
        }
        if (g_snd_pos) g_snd_pos(v->snd[i], v->pos);
    }
}
static int vm_call_s(void *u, const char *name, const double *a, const char *const *sa, int n, double *r);
/* the viewmodel's listeners (the Play's callback objects: hand the component +0x2b0 for the root,
 * +0x3dc / +0x3d0 for the masked layers): a MessageOperation reaching one (slot 0) sends that
 * slot's completion telegram (+4) when it is >= 0. The id is the slot's latest Play's, whichever root sent it. */
#define VM_LIS_ROOT 1 /* listener ids: the root 1, the layers 2 + index */
static void vm_graph_msg_l(void *u, const char *msg, int l) {
    VmPart *v = u;
    (void)msg;
    if (l == VM_LIS_ROOT)
        v->comp_pend++;
    else if (l >= 2 && l < 4)
        v->lay[l - 2].comp_pend++;
}
static EaglGraphEnv vm_env(const VmPart *v) {
    EaglGraphEnv e;
    memset(&e, 0, sizeof(e));
    e.bank = &g_bank;
    e.skel = &v->skel;
    e.lua.u = (void *)v;
    e.lua.var = vm_var;
    e.lua.has_fn = vm_has;
    e.lua.call = vm_call;
    e.lua.call_s = vm_call_s;
    e.ev = vm_event;
    e.evctx = (void *)v;
    /* the engine's MessageOperation, as the soldiers' (eagl_graph.h) */
    e.msg_l = vm_graph_msg_l;
    e.msg_hold = 1;
    return e;
}
/* ------------------------------------------------------------------ the arms' and gun's animation component
 * (at object +0xe0). Play: the entry is instantiated now; on the full-body track
 * a blend time > 0 makes the new graph the "new" side of a transition node whose "old" side is
 * the current root; 0 replaces the root. The transition:
 * remaining -= dt (0 below 0.001); while > 0 the old side updates with dt 0 (frozen) into the pose, the new one with
 * dt into scratch, and per joint rotation = nlerp(w, new, old), translation = (old - new) x w + new, w = the
 * remaining fraction averaged over the step ((r0 / D + r1 / D) / 2); when it reaches 0 the old side is dropped and
 * the new graph replaces the node (and updates with dt). The request's completion telegram (+0x2b4) is sent to the
 * owner when the entry ends. */
typedef struct VmTrack {
    EaglGNode *g;
    struct VmTrack *old;
    float dur, rem;
    EaglJointPose *tmp;
    /* the file and entry the track loops */
    const uint8_t *aso;
    uint32_t aso_size;
    int entry;
    /* the old side's StaticPose: captured once */
    int fading;
    EaglJointPose *cap;
    /* the viewmodel's: nothing to loop (the last pose held) */
    int done;
} VmTrack;
static void track_free(VmTrack *t) {
    if (!t) return;
    track_free(t->old);
    eagl_graph_free(t->g);
    free(t->tmp);
    free(t->cap);
    free(t);
}
static void track_update(VmTrack *t, const EaglGraphEnv *e, float dt, EaglJointPose *pose, int nj) {
    if (!t) return;
    if (t->old && !t->fading) t->fading = 1;
    if (!t->fading) {
        eagl_graph_update(t->g, e, dt, pose);
        return;
    }
    float r0 = t->rem;
    t->rem = r0 - dt;
    if (0.001f > t->rem) t->rem = 0;
    if (t->rem != 0.0f) {
        float id = 1.0f / t->dur;
        float w = (id * r0 + id * t->rem) * 0.5f;
        if (t->old) { /* the StaticPose's first update: the old side once with dt 0 */
            EaglGraphEnv e0 = *e;
            e0.noeval = 1;
            if (!t->cap) t->cap = calloc(nj, sizeof(EaglJointPose));
            memcpy(t->cap, pose, nj * sizeof(EaglJointPose));
            track_update(t->old, &e0, 0.0f, t->cap, nj);
            track_free(t->old);
            t->old = NULL;
        }
        if (t->cap) memcpy(pose, t->cap, nj * sizeof(EaglJointPose));
        if (!t->tmp) t->tmp = calloc(nj, sizeof(EaglJointPose));
        memcpy(t->tmp, pose, nj * sizeof(EaglJointPose));
        eagl_graph_update(t->g, e, dt, t->tmp);
        {
            GPF_T(t0);
            eagl_xf_blend(w, t->tmp, pose, nj);
            GPF_ADD(7, t0);
            GPF_N(8, nj);
        }
        return;
    }
    track_free(t->old);
    t->old = NULL;
    free(t->cap);
    t->cap = NULL;
    t->fading = 0;
    eagl_graph_update(t->g, e, dt, pose);
}
static void fpv_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* a request: "ViewModel\<folder>\<folder>Hands:<entry>" / "...\<folder>:<entry>". Returns 1 when played. */
static int vm_request_ref(VmPart *v, const char *ref, const char *entry, int mode, int completion, float blend);
/* the hands play "ViewModel\<w's folder>\<w's folder>Hands:<entry>";
 * nothing without a weapon. (The arms' +0x3c0, which the original checks, is always set in GERA.) */
static int vm_hands(const PW *w, const char *entry, int mode, int completion, float blend) {
    if (!w || !w->def) return 0;
    char ref[160];
    snprintf(ref, sizeof(ref), "ViewModel/%s/%sHands:%s", w->def->folder, w->def->folder, entry);
    return vm_request_ref(&g_arms, ref, entry, mode, completion, blend);
}
/* on weapon w: "ViewModel\<folder>\<folder>:<entry>" on its own root, only while it
 * is drawn (+0x3c0); its +0x400 is always 0, so never cut */
static int vm_gun(PW *w, const char *entry, int completion, float blend) {
    if (!w || !w->def || !w->drawn) return 0;
    char ref[160];
    snprintf(ref, sizeof(ref), "ViewModel/%s/%s:%s", w->def->folder, w->def->folder, entry);
    return vm_request_ref(&w->v, ref, entry, 0, completion, blend);
}
/* with a built reference (above;: "ViewModel\<arms folder>\<arms folder>:<entry>"
 * on the hands, the arms' own file) */
static int vm_request_ref2(VmPart *v, const char *ref, const char *entry, int mode, int completion, float blend,
                           int own);
static int vm_request_ref(VmPart *v, const char *ref, const char *entry, int mode, int completion, float blend) {
    return vm_request_ref2(v, ref, entry, mode, completion, blend, 0);
}
/* own: (the arms' own file), whose mode 4 leaves the left arm's layer on */
static int vm_request_ref2(VmPart *v, const char *ref, const char *entry, int mode, int completion, float blend,
                           int own) {
    /* the hands: mode 0 deactivates both masked layers, mode 4 the left arm's
     * (component: they fade out);: mode 2 plays on the left arm's layer, mode 3 on
     * the right side's, activating it, the others on the component's root; mode 1 (the
     * gun's jo_Hop / jo_Strip bones) is not built */
    int li = v == &g_arms ? (mode == 2 ? 0 : mode == 3 ? 1 : -1) : -1;
    if (v == &g_arms && (mode == 0 || (mode == 4 && !own))) {
        v->lay[0].on = 0;
        if (mode == 0) v->lay[1].on = 0;
    }
    if (mode == 1)
        fpv_log("%s %s: mode 1 (the gun's bone mask) not built, played on the root", v->name ? v->name : "?", entry);
    /* a request whose mask differs from +0x400 is cut (blend 0). +0x400 is only ever written by the
     * constructor (0), so the masked layers' requests (modes 2 / 3) always cut and the root's keep their
     * blend; the gun's compares the same field with 0 and never cuts */
    if (li >= 0) blend = 0;
    v->aso = aso_file(ref);
    if (!v->aso || !v->aso->b || !g_have_bank) return 0;
    EaglGraphEnv e = vm_env(v);
    EaglGNode *g = eagl_graph_start(v->aso->b, v->aso->size, entry, &e, &v->approx);
    if (!g) {
        fpv_log("%s %s: no such entry", v->name ? v->name : "?", entry);
        return 0;
    }
    eagl_graph_set_listener(g, li >= 0 ? 2 + li : VM_LIS_ROOT); /* the new root's +0x10 */
    VmTrack *t = calloc(1, sizeof(VmTrack));
    t->g = g;
    t->aso = v->aso->b;
    t->aso_size = v->aso->size;
    t->entry = eagl_graph_entry_index(v->aso->b, v->aso->size, entry);
    /* a masked layer: new ones fade in (GERA assumption: from 0) */
    if (li >= 0) {
        if (blend != 0.0f && v->lay[li].t) {
            t->old = v->lay[li].t;
            t->dur = t->rem = blend;
        } else
            track_free(v->lay[li].t);
        v->lay[li].t = t;
        v->lay[li].on = 1;
        v->lay[li].comp = completion;
        v->lay[li].comp_pend = 0;
        snprintf(v->lay[li].entry, sizeof(v->lay[li].entry), "%s", entry);
        v->starts++;
        fpv_log("hands %s on the %s layer (completion %#x, blend %.2f)", entry, li ? "right side" : "left arm",
                (unsigned)completion, blend);
        return 1;
    }
    if (blend != 0.0f && v->cur) {
        t->old = v->cur;
        t->dur = t->rem = blend;
    } else {
        track_free(v->cur);
        if (!v->cur) eagl_skel_rest(&v->skel, v->pose);
    }
    v->cur = t;
    snprintf(v->ref, sizeof(v->ref), "%s", ref); /* (the root's entry, for the logs) */
    snprintf(v->entry, sizeof(v->entry), "%s", entry);
    v->comp = completion;
    v->comp_pend = 0;
    v->starts++;
    fpv_log("%s %s (completion %#x, blend %.2f)", v->name ? v->name : "?", entry, (unsigned)completion, blend);
    return 1;
}
#define BLEND 0.15f

static void npc_arm(Soldier *s);
static void npc_fire_op(void *u, int op, float p);
static int npc_anim_state(void *u);
static void npc_death_enter(void *u);
static void npc_fire_event(void *u, uint32_t v);
static void npc_fire_gag(void *u);
static void npc_weapons(Soldier *s, float dt);
static void npc_weapons_describe(const Soldier *s, char *b, size_t n);
/* ------------------------------------------------------------------ soldiers: the animation component, root motion
 * and the character action. Per character step:
 * the rotation +0x1e0 is reset, the animation component updates and, with root-motion extraction on (+0x19),
 * hands the root joint's motion (its translation and rotation since the last step) to the provider's
 * (the translation rotated by the character's orientation -> +0x1c0; z is not stored, +0x281; the rotation
 * -> +0x1e0) and resets the root joint; then the original runs the character action, whose move step reads that motion
 * back and hands its own (the animation's
 * displacement plus the nudging adjustment; the steering yaw) to. The Havok character proxy then applies it;
 * the NPC physics step (eagl_proxy.c hkp_npc_step) moves the soldier's proxy by it. */
static const EaglLoco *g_loco;
static const EaglNav *g_nav;
static float g_ai_clock; /* the AI clock, seconds */
void eagl_chars_set_nav(const EaglNav *n) {
    g_nav = n;
}
static int (*g_ground)(float x, float y, float ztop, float zbot, float *z);
void eagl_chars_set_loco(const EaglLoco *l) {
    g_loco = l;
}
void eagl_chars_set_ground(int (*fn)(float x, float y, float ztop, float zbot, float *z)) {
    g_ground = fn;
}
static CollWorld *g_cw; /* the collision world the soldiers' proxies live in (main.c g_coll) */
void eagl_chars_set_world(CollWorld *w) {
    g_cw = w;
    for (int i = 0; i < g_nsol; i++)
        if (g_sol[i].px && w) coll_char_add(w, g_sol[i].px);
}

/* ---- perception (eagl_percept.c): the player's AI agent, the soldiers' encounters
 */
static EaglAgent g_pl_ag;
static int g_pl_ag_on;
/* the player's health total, armour, its max and adrenaline (pickups, below) */
static float g_pl_hp_total = 100.0f, g_pl_armor, g_pl_armor_max = 100.0f, g_pl_adr;
static void ph_tuning(const BpdObject *tu); /* (the player's health section) */
static int (*g_npc_enc)(void *ctx, const void *npc, int *team);
static void *g_npc_enc_ctx;
static void (*g_enc_team)(void *ctx, int enc, int team);
static void *g_enc_team_ctx;
static EaglSquadAI *(*g_npc_sq)(void *ctx, const void *npc);
static void *g_npc_sq_ctx;
/* (set by eagl_chars_set_rand, below) */
static uint32_t (*g_rand)(void *);
static void *g_randctx;
static float g_difficulty = 0.9f; /* DifficultyTuning NPCAggressiveness<difficulty> */
static float g_npc_acc = 1.0f;    /* DifficultyTuning NPCAccuracy<difficulty> */
static int (*g_los)(void *ctx, const float a[3], const float b[3]);
static void *g_los_ctx;
static void percept_line(const char *l) {
    logf_("%s", l);
}
/* the game's random numbers, for the perception and the NPC state machines */
static uint32_t host_rand(void *ctx) {
    (void)ctx;
    return g_rand ? g_rand(g_randctx) : 0;
}
static void percept_telegram(void *ctx, EaglEncTable *t, int msg) { /* to every squad member's state */
    (void)ctx;
    EaglNpcMsg m = { msg, NULL };
    for (int i = 0; i < g_nsol; i++) {
        Soldier *s = &g_sol[i];
        if (s->ag && s->sm && s->ag->enc == t) eagl_npcsm_send(s->sm, &m);
    }
    eagl_vai_enc_telegram(t, msg); /* the squads' vehicles (eagl_vehai.c) */
}
static int percept_los(void *ctx, const float a[3], const float b[3]) {
    (void)ctx;
    return g_los ? g_los(g_los_ctx, a, b) : 0;
}
static int (*g_los_skip)(void *ctx, const float a[3], const float b[3], int skip_obj);
static void *g_los_skip_ctx;
static int percept_los_skip(void *ctx, const float a[3], const float b[3], int skip_obj) {
    (void)ctx;
    return g_los_skip ? g_los_skip(g_los_skip_ctx, a, b, skip_obj) : percept_los(NULL, a, b);
}
void eagl_chars_set_sight_skip(int (*fn)(void *ctx, const float a[3], const float b[3], int skip_obj), void *ctx) {
    g_los_skip = fn;
    g_los_skip_ctx = ctx;
}
static int (*g_threat)(void *ctx, int enc, float out[3]);
static void *g_threat_ctx;
static int percept_threat(void *ctx, int enc, float out[3]) {
    (void)ctx;
    return g_threat ? g_threat(g_threat_ctx, enc, out) : 0;
}
void eagl_chars_set_threat_point(int (*fn)(void *ctx, int enc, float out[3]), void *ctx) {
    g_threat = fn;
    g_threat_ctx = ctx;
}
static int (*g_cmd_point)(void *ctx, int enc, int letter, float out[3]);
static void *g_cmd_point_ctx;
void eagl_chars_set_cmd_point(int (*fn)(void *ctx, int enc, int letter, float out[3]), void *ctx) {
    g_cmd_point = fn;
    g_cmd_point_ctx = ctx;
}
/* the hearing's world (eagl_hear.h): on the AI network, the message to the listener's state machine */
static int hear_on_net(void *ctx, const float p[3]) {
    (void)ctx;
    return g_nav ? eagl_path_on_net(g_nav, p) : 0;
}
static void hear_deliver(void *ctx, EaglAgent *listener, int id, EaglAgent *src) {
    (void)ctx;
    for (int i = 0; i < g_nsol; i++)
        if (g_sol[i].ag == listener) {
            if (g_sol[i].sm) {
                EaglNpcMsg m = { id, src, 0, NULL };
                eagl_npcsm_send(g_sol[i].sm, &m);
            }
            return;
        }
}
void eagl_chars_set_sight(int (*fn)(void *ctx, const float a[3], const float b[3]), void *ctx) {
    g_los = fn;
    g_los_ctx = ctx;
}
void eagl_chars_set_npc_encounter(int (*fn)(void *ctx, const void *npc, int *team), void *ctx) {
    g_npc_enc = fn;
    g_npc_enc_ctx = ctx;
}
void eagl_chars_set_encounter_team_fn(void (*fn)(void *ctx, int enc, int team), void *ctx) {
    g_enc_team = fn;
    g_enc_team_ctx = ctx;
}
void eagl_chars_set_npc_squad(EaglSquadAI *(*fn)(void *ctx, const void *npc), void *ctx) {
    g_npc_sq = fn;
    g_npc_sq_ctx = ctx;
}
void eagl_chars_encounter_start(int enc, int team, int aware) {
    EaglEncTable *t = eagl_percept_encounter(enc, team);
    eagl_percept_encounter_start(t, aware);
}
/* the player's proxy listener's: the AI of the character whose phantom the player touches gets
 * "BumpedByPlayer" from the player */
static void player_bumped(const HkpProxy *player, const HkpProxy *ai) {
    (void)player;
    if (!g_pl_ag_on) return;
    for (int i = 0; i < g_nsol; i++)
        if (g_sol[i].px == ai && g_sol[i].sm) {
            EaglNpcMsg m = { NPCSM_BUMPED, &g_pl_ag, 0, NULL };
            eagl_npcsm_send(g_sol[i].sm, &m);
            return;
        }
}
static void box_touch(HkpProxy *box, HkpProxy *o);
static void koi_contact(HkpProxy *p, int hk);
static void percept_level(const Bpd *bpd) {
    eagl_percept_reset();
    const BpdObject *tu = bpd_find(bpd, "PlayerTuning", NULL), *pl = eagl_player_start(bpd, 0);
    EaglPerceptWorld w = { percept_los,      NULL,      0.0f,           g_log ? percept_line : NULL,
                           percept_telegram, host_rand, percept_threat, percept_los_skip };
    EaglHearWorld hw = { NULL, hear_on_net, hear_deliver, g_log ? percept_line : NULL };
    eagl_hear_world(&hw);
    w.player_target_bias =
        tu ? bpd_get_float(g_bpd, tu, "PlayerTargetBias", 0.0f) : 0.0f; /* PlayerTuning +0x15c */
    eagl_percept_world(&w);
    /* AIPlayer: Team (the Player object's), HP = Health x PlayerHealthTotal */
    float hp = (pl ? bpd_get_float(g_bpd, pl, "Health", 1.0f) : 1.0f) *
               (tu ? bpd_get_float(g_bpd, tu, "PlayerHealthTotal", 100.0f) : 100.0f);
    eagl_percept_agent_init(&g_pl_ag, 1, pl ? bpd_get_int(g_bpd, pl, "Team", 1) : 1, NULL, hp, NULL, "player");
    g_pl_hp_total = tu ? bpd_get_float(g_bpd, tu, "PlayerHealthTotal", 100.0f) : 100.0f; /* tuning +0xb4 */
    /* +0x498 <- tuning +0xc0 */
    g_pl_armor_max = tu ? bpd_get_float(g_bpd, tu, "PlayerArmorTotal", 100.0f) : 100.0f;
    /* (the constructor: adrenaline 100; the spawn sets health and armour) */
    g_pl_armor = 0.0f;
    g_pl_adr = 100.0f;
    { /* easy aim's frustum and its aim object */
        static const char *const K[4] = { "PlayerEasyAimFrustumWidth", "PlayerEasyAimFrustumHeight",
                                          "PlayerEasyAimFrustumNear", "PlayerEasyAimFrustumFar" };
        for (int k = 0; k < 4; k++) g_ea_fr[k] = tu ? bpd_get_float(g_bpd, tu, K[k], 0.0f) : 0.0f;
        g_ea_target = NULL;
        logf_("easy aim: %s, frustum %.3f x %.3f at 1 m, %.2f .. %.2f m", g_auto_aim ? "on" : "off", g_ea_fr[0],
              g_ea_fr[1], g_ea_fr[2], g_ea_fr[3]);
    }
    ph_tuning(tu);
    eagl_eye_load(g_bpd); /* (the eye's tuning; the manager's constructor state) */
    eagl_percept_agent_link(&g_pl_ag);
    g_pl_ag_on = 1;
    hkp_bumped_by_player = player_bumped;
    hkp_box_touch = box_touch;
    hkp_body_contact = koi_contact;
    logf_("perception: player team %d, health %.1f, PlayerTargetBias %.2f", g_pl_ag.team, hp, w.player_target_bias);
    /* the player's pressure volume (AIPlayer, values from PlayerTuning) */
    if (tu) {
        eagl_percept_pvol_init(
            &g_pl_ag, bpd_get_float(g_bpd, tu, "PressureVolumeHFov", 0),
            bpd_get_float(g_bpd, tu, "PressureVolumeVFov", 0), bpd_get_float(g_bpd, tu, "PressureMinDistance", 0),
            bpd_get_float(g_bpd, tu, "PressureMaxDistance", 0), bpd_get_float(g_bpd, tu, "PressureCorridorStart", 0),
            bpd_get_float(g_bpd, tu, "PressureFalloffStartAngle", 0),
            bpd_get_float(g_bpd, tu, "PressureCircleRadius", 0), bpd_get_float(g_bpd, tu, "AggressionCircleRadius", 0),
            bpd_get_float(g_bpd, tu, "AggressionCircleModifier", 0));
        logf_(
            "perception: pressure volume %.0f x %.0f deg, %.1f..%.1f m, circle %.1f m; aggression circle %.1f m (+%.2f)",
            bpd_get_float(g_bpd, tu, "PressureVolumeHFov", 0), bpd_get_float(g_bpd, tu, "PressureVolumeVFov", 0),
            g_pl_ag.pv.dmin, g_pl_ag.pv.dmax, g_pl_ag.pv.circle, sqrtf(g_pl_ag.pv.aggr_r2), g_pl_ag.pv.aggr_mod);
    }
    const BpdObject *dtu = bpd_find(bpd, "DifficultyTuning", NULL);
    g_difficulty = diff_f(dtu, "NPCAggressiveness");
    g_npc_acc = diff_f(dtu, "NPCAccuracy");
}
static int npc_target_pos(void *u, int led, float lead, float out[3]) {
    const Soldier *s = u;
    return led ? eagl_percept_led(s->ag, lead, out) : eagl_percept_last_known(s->ag, out);
}

/* the character's graph variables (getters..): MoveAngle +0xab8, SteerAngle +0xab4, MoveSpeed +0xabc,
 * Acceleration +0xac0, LipsyncBlendWeight +0xec8; Crouch / Berserk / Posture are not written by anything GERA runs (0)
 */
static int npc_var(void *u, const char *name, double *v) {
    const Soldier *s = u;
    const float *vr = s->act ? s->act->vars : NULL;
    if (!strcmp(name, "MoveAngle")) {
        *v = vr ? vr[EAGL_VAR_MOVEANGLE] : 0;
        return 1;
    }
    if (!strcmp(name, "SteerAngle")) {
        *v = vr ? vr[EAGL_VAR_STEER] : 0;
        return 1;
    }
    if (!strcmp(name, "MoveSpeed")) {
        *v = vr ? vr[EAGL_VAR_MOVESPEED] : 0;
        return 1;
    }
    if (!strcmp(name, "Acceleration")) {
        *v = vr ? vr[EAGL_VAR_ACCEL] : 0;
        return 1;
    }
    if (!strcmp(name, "LipsyncBlendWeight")) {
        *v = s->lip;
        return 1;
    } /* +0xec8 */
    if (!strcmp(name, "Crouch") || !strcmp(name, "Berserk") || !strcmp(name, "Posture")) {
        *v = 0;
        return 1;
    }
    /* not in the character's map: its AI's blackboard. (The AI reads
     * -1 for a name it does not have; GERA leaves those to the graph's own lookup as before) */
    if (!strcmp(name, "Stance")) {
        *v = s->stance;
        return 1;
    }
    float f;
    if (s->sm && eagl_npcsm_var(s->sm, name, &f)) {
        *v = f;
        return 1;
    }
    return 0;
}
/* the character's event listeners: c811 sets +0x320 (value & 0xffff); c804 is the shot
 * (telegram 0xce, value = hand) to its AI (+0x14c); the others: logged once per type */
static void player_melee_hit(Soldier *att, float damage);
static void sm_shock(void *u, EaglAgent *to, const EaglNpcMelee *m);
static Soldier *sol_by_agent(const EaglAgent *a);
static void npc_death_ragdoll(Soldier *s);
static void npc_ragdoll_build(Soldier *s);
static void npc_ragdoll_bump(Soldier *s, const float p[3], const float v[3]);
static void npc_go_ragdoll(Soldier *s);
/* a movement sound. The request (+4 the emitter, +0x20 / +0x24 the
 * distance and azimuth overrides (0), +0x28 the material, +0x2c the kind, +0x30 the volume factor (1), +0x34 1, +0x38
 * the pitch factor (1)).: a kind of 17 or more, a material above 45 or an audio zone (+0x80bc, never written:
 * zone 0, no _Zone names) above 99 plays nothing; the volume factor clamped to [0, 1], the pitch factor to [0, 2]; with
 * a material of 1 or more "Mvmt_<kind>_<material>" when the original chooses records for it,
 * else "Mvmt_<kind>"; the chosen records scaled and started (snd_play_scaled). With one local player no voice list
 * . Callers:
 *  - the characters' events ca00 / ca0a / ca13: kind 0 / 10 / 13 + the event's value, the character's
 *    floor material +0x286 (always 0x28: npc_step), at the character's position,
 * factors 1;
 *  - the player's footsteps and its landing (no emitter in single player: 2D, at the listener). */
static const char *const MVMT_SND[17] = {
    "Scuff_Short",     "Scuff_Long", "Skid",       "Tap",          "Step_Slow",    "Step_SlowWalk", "Step_Walk",
    "Step_SlowRun",    "Step_Run",   "Step_Hard",  "BodyFall_Sml", "BodyFall_Med", "BodyFall_Lrg",  "Rustle_Medium",
    "Rustle_Dramatic", "Step_Land",  "Step_Ladder"
};
static const char *const IMP_SND[46];
static int (*g_has_alias)(uint32_t);
static uint32_t (*g_snd_scaled)(const uint32_t *alias, int n, const float *pos, float vol, float pitch);
void eagl_chars_set_audio_scaled(uint32_t (*fn)(const uint32_t *alias, int n, const float *pos, float vol,
                                                float pitch)) {
    g_snd_scaled = fn;
}
static void mvmt_play(int kind, int mat, const float pos[3], float vol, float pitch);
static void mvmt_sound(int type, uint32_t value, int mat, const float pos[3]) {
    mvmt_play((type == 0xca00 ? 0 : type == 0xca0a ? 10 : 13) + (int)value, mat, pos, 1.0f, 1.0f);
}
static void mvmt_play(int kind, int mat, const float pos[3], float vol, float pitch) {
    /* (17, = 45; the kinds are never negative) */
    if (kind >= 17 || mat > 45 || kind < 0) return;
    if (!(0.0f <= vol))
        vol = 0.0f;
    else if (1.0f < vol)
        vol = 1.0f;
    if (pitch < 0.0f || 2.0f < pitch) pitch = pitch < 0.0f ? 0.0f : 2.0f;
    char nm[2][64];
    uint32_t a[2];
    int n = 0;
    if (mat >= 1) {
        snprintf(nm[n], sizeof nm[n], "Mvmt_%s_%s", MVMT_SND[kind], IMP_SND[mat]);
        a[n] = eagl_crc32(nm[n]);
        n++;
    }
    snprintf(nm[n], sizeof nm[n], "Mvmt_%s", MVMT_SND[kind]);
    a[n] = eagl_crc32(nm[n]);
    n++;
    uint32_t h = 0;
    if (g_snd_scaled) h = g_snd_scaled(a, n, pos, vol, pitch);
    /* (hosts without the scaled playback: the first alias the bank has) */
    else if (g_snd_play) {
        int k = 0;
        if (g_has_alias)
            while (k < n - 1 && !g_has_alias(a[k])) k++;
        h = g_snd_play(a[k], pos);
    }
    static int cnt;
    if (++cnt <= 40) {
        if (pos)
            logf_("movement sound %s at (%.2f %.2f %.2f)%s", nm[0], pos[0], pos[1], pos[2], h ? "" : " (not played)");
        else
            logf_("movement sound %s (2D, volume x%.2f, pitch x%.2f)%s", nm[0], vol, pitch, h ? "" : " (not played)");
    }
}
static void npc_event(void *ctx, int type, uint32_t value) {
    Soldier *s = ctx;
    if (type == 0xc811) {
        s->x320 = (int)(value & 0xffff);
        return;
    }
    /* c805 -> telegram 0xd0 {value} to the AI; only the root's map has 0xd0:
     * character, the voice line (3503 events in the campaign's death / stun / strike animations) */
    if (type == 0xc805) {
        sm_speech(s, (int)value);
        return;
    }
    /* cb32 / cb33 -> character: (+0xea5 firing on) / (off, each gun's
     * logic); in the gag / taunt animations (attackingpistol, attackingdualpistol,
     * AttackingDRNORIFLE, the Midas / Xenia taunts, s24_g02: 470 events) */
    if (type == 0xcb32) {
        npc_fire_op(s, EAGL_FIRE_BEGIN, 0.0f);
        return;
    }
    if (type == 0xcb33) {
        npc_fire_op(s, EAGL_FIRE_END, 0.0f);
        return;
    }
    /* c80d / c80e set / clear +0xd1c (HeadTrackPlayer; the campaign has one c80e, in s24_g02.aso) */
    if (type == 0xc80d || type == 0xc80e) {
        s->gag_head_track = type == 0xc80d;
        return;
    }
    if (type == 0xca00 || type == 0xca0a || type == 0xca13) {
        mvmt_sound(type, value, s->floor_snd, s->pos);
        return;
    }
    if (type == 0xcb1e) { /* the pistol whip's contact (NPCStrike.aso) */
        float r = s->arch ? bpd_get_float(g_bpd, s->arch, "MeleePistolWhipRange", 0.0f) : 0.0f;
        /* with a target within the range: 0x37 to the target's object, player or NPC alike, with the melee message
         * {player 0xff, type 0, damage
         * MeleePistolWhipDamage, reaction = the STRIKER's AI property PlayerHitReaction (default
         * "JabbedRight"; only the Lua LUANPCDescribeHitReaction sets it, which no campaign script calls), +0xc
         * the striker's AI}; with the AI's (the eye's shock state, not for soldiers) 0x57 instead */
        /* x87 */
        if (s->ag && eagl_percept_has_target(s->ag) && eagl_percept_d2_xy(s->ag) <= (double)r * r) {
            float d = s->arch ? bpd_get_float(g_bpd, s->arch, "MeleePistolWhipDamage", 0.0f) : 0.0f;
            Soldier *t = s->ag->ti.h.agent == &g_pl_ag ? NULL : sol_by_agent(s->ag->ti.h.agent);
            if (s->sm && eagl_npcsm_shield_up(s->sm)) {
                /* the striker's own eye shield up: 0x57 instead, damage = its energy x DischargeModifier
                 * all the energy taken */
                EaglNpcMelee m = { s->sm->sh.e * eagl_eye_shield_discharge(), "JabbedRight", 0, -1, s->ag, 0 };
                eagl_npcsm_shield_add(s->sm, 0.0f - s->sm->sh.e);
                sm_shock(s, s->ag->ti.h.agent, &m);
            } else if (s->ag->ti.h.agent == &g_pl_ag)
                player_melee_hit(s, d);
            else if (t && t->sm) { /* an NPC target: its root's 0x37 */
                EaglNpcMelee m = { d, "JabbedRight", 0, -1, s->ag, 0 };
                logf_("soldier %s: strike contact with %s: damage %.1f, reaction %s (health %.1f)",
                      ((const BpdObject *)s->npc)->name, ((const BpdObject *)t->npc)->name, d, m.reaction, t->health);
                EaglNpcMsg msg = { NPCSM_MELEE_HIT, s->ag, 0, &m };
                eagl_npcsm_send(t->sm, &msg);
            } else
                logf_("soldier %s: strike contact with a target that is not a character",
                      ((const BpdObject *)s->npc)->name);
        } else
            logf_("soldier %s: strike event: no target within %.1f m", ((const BpdObject *)s->npc)->name, r);
        if (s->sm) eagl_npcsm_to_behavior(s->sm, NPCSM_MADE_CONTACT); /* AI */
        return;
    }
    /* character: +700 */
    if (type == 0xcb27) {
        /* NPCDeath's melee deaths: the render nodes back in the characters' bucket 7 (from the held hostage's 0x1e) */
        if (s->vm_bucket) logf_("soldier %s: cb27: back in render bucket 7", ((const BpdObject *)s->npc)->name);
        s->vm_bucket = 0;
        return;
    }
    if (type == 0xcb28) {
        npc_death_ragdoll(s);
        return;
    } /* AI -> action: character */
    if (type == 0xcb0e || type == 0xcb1c || type == 0xcb1d) {
        if (s->sm) eagl_npcsm_meat_anim(s->sm, type, value);
        return;
    }
    if (type == 0xcb2b) {
        npc_drop(s);
        return;
    } /* character */
    if (type == 0xc804) {
        if (s->sm) {
            EaglNpcMsg m = { NPCSM_WEAPON_FIRE, NULL, value };
            eagl_npcsm_send(s->sm, &m);
        }
        return;
    }
    if (type == 0xc80a) { /* telegram 0xfe (the hand) to the AI */
        if (s->sm) {
            EaglNpcMsg m = { NPCSM_GRENADE_HAND, NULL, value };
            eagl_npcsm_send(s->sm, &m);
        }
        return;
    }
    if (type == 0xcb25) { /* a user message from the character */
        logf_("soldier %s: animation message #%08x", ((const BpdObject *)s->npc)->name, (unsigned)value);
        if (g_gh_on && g_gh.user_msg) g_gh.user_msg(g_gh.ctx, value);
        return;
    }
    if (type == 0xcaf0) {
        /* on a character the alias is a scripted line: attached to it,
         * its subtitle at the start, and on stream channels 1..5 the speaker's entry and the lip
         * sync. (skips Melee_PC_Melee_Miss only for the player.) */
        uint32_t h = g_vo_on && g_vo.scripted ? g_vo.scripted(s->npc, value, s->pos)
                     : g_snd_play             ? g_snd_play(value, s->pos)
                                              : 0;
        logf_("soldier %s: animation sound #%08x%s", ((const BpdObject *)s->npc)->name, (unsigned)value,
              h ? "" : " (not played)");
        return;
    }
    static uint8_t seen[0x400];
    int k = (type - 0xc800) & 0x3ff;
    if (!seen[k]) {
        seen[k] = 1;
        logf_("soldier event %04x (%08x): not ported for characters", type, (unsigned)value);
    }
}
/* the characters' script functions: GetHitLocation: for an AI character its AI root's, the zone of the last hit; (the
 * player: +0xce4, not reached here) */
static int npc_has(void *u, const char *name) {
    (void)u;
    return !strcmp(name, "GetHitLocation");
}
static int npc_call(void *u, const char *name, const double *a, int n, double *r) {
    const Soldier *s = u;
    (void)a;
    (void)n;
    if (!strcmp(name, "GetHitLocation")) {
        r[0] = (double)s->last_zone;
        return 1;
    }
    return 0;
}
static void npc_trans_play(void *ctx, const uint8_t *aso, uint32_t size, int idx, float blend);
/* a MessageOperation reached (its parent's up the parents to the first node holding a
 * listener (+0x10), then the listener's slot 0): the listener the root's Play was given, the action's entry done 0x28
 * or the move's 0x2b. With no listener on the way (a root
 * the track re-made after it stopped, an authored transition) the message is lost (eagl_graph routes it) */
static void npc_graph_msg_l(void *u, const char *msg, int l) {
    Soldier *s = u;
    (void)msg;
    if (s->act) eagl_action_listener_msg(s->act, l);
}
static EaglGraphEnv npc_env(Soldier *s) {
    EaglGraphEnv e;
    memset(&e, 0, sizeof(e));
    e.bank = &g_bank;
    e.skel = &g_ct[s->ct].skel;
    e.lua.u = s;
    e.lua.var = npc_var;
    e.lua.has_fn = npc_has;
    e.lua.call = npc_call;
    e.ev = npc_event;
    e.evctx = s;
    e.state = &s->tstate;
    e.play = npc_trans_play;
    e.playctx = s;
    /* the engine's MessageOperation (eagl_graph.h) */
    e.msg_l = npc_graph_msg_l;
    e.msg_hold = 1;
    e.play_lis = &s->play_lis;
    return e;
}
static void npc_trans_play(void *ctx, const uint8_t *aso, uint32_t size, int idx, float blend) {
    Soldier *s = ctx; /* (applied after the track's update: npc_step) */
    s->rq_aso = aso;
    s->rq_size = size;
    s->rq_idx = idx;
    s->rq_blend = blend;
    s->rq_on = 1;
    s->rq_lis = s->play_lis; /* the transition's listener, for the new root */
}
/* the track's Play of entry idx of a file: the pose state before (+0x34) and the new root's
 * after it is made decide an authored transition: with a transitions file, both states set (not 99) and different,
 * the file's transition from the one to the other plays between them: the root becomes
 * Sequence[cross-fade(old root -> transition), cross-fade(transition -> new root)] (both with the blend). Otherwise a
 * blend of 0 replaces the root, any other cross-fades from it (< 0 the authored kind); a cross-fade root
 * that has not advanced yet gives up its old side for this one's (+0x48 <= +0x44). */
static int npc_play_idx(Soldier *s, const uint8_t *aso, uint32_t size, int idx, float blend, const char *what,
                        int lis) {
    EaglGraphEnv e = npc_env(s);
    int approx = 0, old_state = s->tstate;
    EaglGNode *g = eagl_graph_start_index(aso, size, idx, &e, &approx);
    if (!g) {
        logf_("soldier play %s: no entry %d (%u bytes)", what, idx, (unsigned)size);
        return 0;
    }
    eagl_graph_set_listener(g, lis); /* the new root's +0x10 */
    int new_state = eagl_graph_state(g);
    VmTrack *t = s->trk;
    if (!t) {
        t = s->trk = calloc(1, sizeof(VmTrack));
    }
    EaglGNode *root = t->g;
    const char *how = "";
    const AsoFile *tf = s->trans;
    if (root && tf && tf->b && old_state != new_state && old_state != 99 && new_state != 99) {
        EaglGNode *seq = eagl_graph_seq_new();
        int ap2 = 0;
        EaglGNode *tr = eagl_graph_authored(tf->b, tf->size, old_state, new_state, seq, &e, &ap2);
        if (tr) {
            eagl_graph_ref(tr);
            eagl_graph_seq_add(seq, eagl_graph_xfade(root, tr, blend));
            eagl_graph_seq_add(seq, eagl_graph_xfade(tr, g, blend));
            root = seq;
            how = ", authored transition";
            approx |= ap2;
        } else
            eagl_graph_free(seq);
    }
    if (!*how) {
        if (blend == 0.0f || !root) {
            eagl_graph_free(root);
            root = g;
        } else {
            EaglGNode *o = eagl_graph_xfade_unstarted_old(root);
            if (o) {
                eagl_graph_ref(o);
                eagl_graph_free(root);
                root = o;
            }
            root = eagl_graph_xfade(root, g, blend);
        }
    }
    t->g = root;
    t->old = NULL;
    t->aso = aso;
    t->aso_size = size;
    t->entry = idx;
    s->entry_done = 0;
    logf_("soldier %s: plays %s (blend %.2f, state %d -> %d%s%s)", ((const BpdObject *)s->npc)->name, what, blend,
          old_state, new_state, how, approx ? ", approximated" : "");
    return 1;
}
/* character: "path/file:entry" (the last ':' splits; with
 * no entry, gives index 0: the file's first entry, its table +0x28 [0]). The move action passes -0.15
 * the authored cross-fade. */
static int npc_play_l(void *u, const char *ref, float blend, int lis) {
    Soldier *s = u;
    const AsoFile *f = aso_file(ref);
    const char *colon = strrchr(ref, ':');
    if (!f || !f->b || !g_have_bank) {
        logf_("soldier play %s: no .aso (%s)", ref, f ? "empty" : "not loaded");
        return 0;
    }
    int idx = eagl_graph_entry_index(f->b, f->size, colon ? colon + 1 : NULL);
    if (idx < 0) {
        logf_("soldier play %s: no entry in %s (%u bytes)", ref, f->name, (unsigned)f->size);
        return 0;
    }
    if (!npc_play_idx(s, f->b, f->size, idx, blend, ref, lis)) return 0;
    snprintf(s->entry, sizeof(s->entry), "%s", ref);
    return 1;
}
static int npc_play(void *u, const char *ref, float blend) {
    return npc_play_l(u, ref, blend, EAGL_LIS_ACTION);
}
static void npc_position(void *u, float p[3]) {
    memcpy(p, ((Soldier *)u)->pos, 12);
}
static float npc_facing(void *u) {
    return ((Soldier *)u)->facing;
}
static void npc_motion(void *u, float m[3]) {
    memcpy(m, ((Soldier *)u)->disp, 12);
}
static float npc_motion_yaw(void *u) {
    return ((Soldier *)u)->dyaw;
}
static void npc_set_motion(void *u, const float l[3], float yaw) {
    Soldier *s = u;
    float c = cosf(s->facing), sn = sinf(s->facing);
    /* z kept (+0x281) */
    s->disp[0] = l[0] * c - l[1] * sn;
    s->disp[1] = l[1] * c + l[0] * sn;
    if (s->z_anim) s->disp[2] = l[2]; /* (+0x281 clear: the animation's z) */
    s->dyaw = yaw;
}
/* provider: the character's own map, then its AI's blackboard: the movement's
 * Stance, PeekDirection, Pressure, AllowDiveRolls, AllowNudging; -1 for any other name */
static float npc_fvar(void *u, const char *name) {
    const Soldier *s = u;
    if (!strcmp(name, "Stance")) return s->stance;
    float v;
    if (s->sm && eagl_npcsm_var(s->sm, name, &v)) return v;
    return -1.0f;
}
static int npc_ai_mode(void *u) {
    const Soldier *s = u;
    return s->ag ? s->ag->mode : 1;
}
static int npc_has_target(void *u) {
    const Soldier *s = u;
    return s->ag && eagl_percept_has_target(s->ag);
}
/* on the AI's target object (AI +0xb0): its aim point (+0x80) while it has a target, else the AI's position
 * + 10 x its forward axis (the AI's copy of its character, +0x10 / +0x40) */
static void npc_ti_point(const Soldier *s, float b[3]) {
    if (s->ag && eagl_percept_aim(s->ag, b)) return;
    const float *p = s->ag && s->ag->have_pos ? s->ag->pos : s->M + 12,
                *f = s->ag && s->ag->have_pos ? s->ag->fwd : s->M + 4;
    for (int k = 0; k < 3; k++) b[k] = f[k] * 10.0f + p[k];
}
/* character: that point moved 0.15 against the right and up axes (eagl_jtrack_aim_point). It is
 * the aim tracker's target and (not the AI's facing position +0xb50) */
static void npc_target(void *u, float p[3]) {
    const Soldier *s = u;
    float b[3];
    npc_ti_point(s, b);
    eagl_jtrack_aim_point(b, s->M, p);
}
/* the world matrix's rows 0 / 1 */
static void npc_axes(void *u, float x[3], float y[3]) {
    const Soldier *s = u;
    memcpy(x, s->M, 12);
    memcpy(y, s->M + 4, 12);
}
/* unless +0xa95, the aim tracker on with +0xa94 (CanForceAim) and the request, and the target
 * object's +0x100 (the lead by the inaccuracy) the same; nothing while it is off and stays off */
static void npc_vt274(Soldier *s, int p) {
    if (s->a95) return;
    int on = s->gag_force_aim ? (p & 0xff) != 0 : 0;
    if (!s->jt_aim.on && !on) return;
    eagl_jtrack_set(&s->jt_aim, on);
    if (s->ag) s->ag->ti.lead_inacc = (uint8_t)on;
}
/* the head tracker on with +0xd1c (HeadTrackPlayer) and the request */
static void npc_vt278(Soldier *s, int p) {
    int on = s->gag_head_track ? (p & 0xff) != 0 : 0;
    if (!s->jt_head.on && !on) return;
    eagl_jtrack_set(&s->jt_head, on);
    s->db1 = (uint8_t)on;
}
static void npc_track(void *u, int which, int on) {
    if (which)
        npc_vt278(u, on);
    else
        npc_vt274(u, on);
}
/* +0xab0: only the grenade responses set it */
static int npc_head_held(void *u) {
    return ((Soldier *)u)->look_on;
}
/* the aim tracker set up again (its offsets reset) on JO_aim / JO_thoracic / JO_lumbar1 (0)
 * or JO_object_R / JO_shoulder_R alone (1: the meat shield's captor) */
static void npc_aim_joints(Soldier *s, int mode) {
    const EaglSkel *sk = &g_ct[s->ct].skel;
    int32_t par[256];
    int nj = (int)sk->n < 256 ? (int)sk->n : 256;
    for (int j = 0; j < nj; j++) par[j] = sk->j[j].parent;
    if (mode == 0)
        eagl_jtrack_init(&s->jt_aim, par, nj, 0, 2.0f, 0.43633196f, eagl_skel_find(sk, "JO_lumbar1"),
                         eagl_skel_find(sk, "JO_thoracic"), eagl_skel_find(sk, "JO_aim"));
    else if (mode == 1)
        eagl_jtrack_init(&s->jt_aim, par, nj, 0, 2.0f, 0.43633196f, eagl_skel_find(sk, "JO_shoulder_R"),
                         eagl_skel_find(sk, "JO_shoulder_R"), eagl_skel_find(sk, "JO_object_R"));
}
/* three set-ups (2 rad/s; 25 degrees 0x3edf66e7, the head 40 degrees 0x3f32b8b9) */
static void npc_trackers_init(Soldier *s) {
    const EaglSkel *sk = &g_ct[s->ct].skel;
    int32_t par[256];
    int nj = (int)sk->n < 256 ? (int)sk->n : 256;
    for (int j = 0; j < nj; j++) par[j] = sk->j[j].parent;
    eagl_jtrack_ctor(&s->jt_aim);
    eagl_jtrack_ctor(&s->jt_prop);
    eagl_jtrack_ctor(&s->jt_head);
    int lum1 = eagl_skel_find(sk, "JO_lumbar1"), tho = eagl_skel_find(sk, "JO_thoracic");
    int a = eagl_jtrack_init(&s->jt_aim, par, nj, 0, 2.0f, 0.43633196f, lum1, tho, eagl_skel_find(sk, "JO_aim"));
    eagl_jtrack_init(&s->jt_prop, par, nj, 0, 2.0f, 0.43633196f, lum1, tho, eagl_skel_find(sk, "JO_prop"));
    int h = eagl_jtrack_init(&s->jt_head, par, nj, 1, 2.0f, 0.69813114f, eagl_skel_find(sk, "JO_lumbar2"),
                             eagl_skel_find(sk, "JO_head"), eagl_skel_find(sk, "JO_head"));
    static int logged;
    if (!logged || !a || !h) {
        logged = 1;
        logf_("soldier %s: trackers: aim %d joints (chain %d), head %d (chain %d)%s", ((const BpdObject *)s->npc)->name,
              s->jt_aim.nlist, s->jt_aim.nch, s->jt_head.nlist, s->jt_head.nch, a && h ? "" : " - a joint is missing");
    }
}
/* the component's trackers after the tracks (in the order keeps: prop, aim, head). Their providers:
 * the world matrix (+0x70, this step's before the physics), the aim point
 * or the look point (+0xaa0 while +0xab0, else, +0.3 up) */
static void npc_trackers(Soldier *s, float dt) {
    float b[3], T[3];
    npc_ti_point(s, b);
    eagl_jtrack_aim_point(b, s->M, T);
    eagl_jtrack_eval(&s->jt_prop, dt, s->pose, s->M, T); /* (never switched on in the campaign: AIActivateAim) */
    eagl_jtrack_eval(&s->jt_aim, dt, s->pose, s->M, T);
    if (s->look_on)
        memcpy(T, s->look, 12); /* +0xaa0 while +0xab0 */
    else
        eagl_jtrack_look_point(b, T);
    eagl_jtrack_eval(&s->jt_head, dt, s->pose, s->M, T);
}
static double npc_target_dist(void *u) {
    const Soldier *s = u;
    return s->ag ? eagl_percept_d2(s->ag) : 1e30;
}
/* ---- the death's aftermath: CFatalState 0x22 / CMeleeFatalState 0x22, MarkForDestroy
 * and the character's fade (at +0xa84) */
static float fade_value(const Soldier *s) { /* 1 = opaque */
    if (!s->fade.mode) return 1.0f;
    float v = 0.0f, start = s->fade.dur * s->fade.frac;
    if (start < s->fade.t) {
        v = (s->fade.t - start) / ((1.0f - s->fade.frac) * s->fade.dur);
        if (1.0f <= v) v = 1.0f;
    }
    return s->fade.mode == 1 ? v : 1.0f - v;
}
static int fade_started(const Soldier *s) { /* fading out and past the visible part */
    return s->fade.mode == 2 && s->fade.frac * s->fade.dur <= s->fade.t;
}
static void npc_drop(Soldier *s);
static void (*g_destroy_fn)(void *ctx, const void *npc);
static void *g_destroy_ctx;
void eagl_chars_set_destroy_hook(void (*fn)(void *ctx, const void *npc), void *ctx) {
    g_destroy_fn = fn;
    g_destroy_ctx = ctx;
}
/* the death animation's completion (0x22) in CFatalState / CMeleeFatalState, once (+0x24 / +0x34): MarkForDestroy in
 * 0x4333d1eb = 179.82 v-blanks; the gun death also removes the character's attached VFXFile effects
 * not PAL (0): the character's (the fade out, unless
 * one has started; +0x1c0..+0x1c8 = 0). (The melee state calls the owner's first.) */
static void npc_death_done(Soldier *s, int melee) {
    if (s->death_done) return;
    s->death_done = 1;
    s->mfd_vb = 179.82f;
    /* melee: the AI's: +0xd00 = 0 and the move controller's, and the
     * collision layer +0x33ec restored only while > 0.1 (never for the dead): GERA's dead soldiers run no
     * AI update, so nothing moves them. Gun: the original removes what attached at creation from the
     * archetype's VFXFile, which no level sets */
    if (!fade_started(s)) {
        s->fade.mode = 2;
        s->fade.t = 0.0f;
        s->fade.dur = 3.0f;
        s->fade.frac = 0.5f;
    }
    s->disp[0] = s->disp[1] = s->disp[2] = 0.0f;
    logf_("soldier %s: the %s death animation ended: MarkForDestroy in 179.82 v-blanks, the fade (3.0 s, 0.5)",
          ((const BpdObject *)s->npc)->name, melee ? "melee" : "gun");
}
/* every step: the fade (at 0 it is reset and the character hidden, +0xe98; else adds
 * v-blanks / 59.94), the death drop when the fade starts (once, +0xdb0), the MarkForDestroy timer
 * ->: the AI's (the NPCMutator), MSGID_IDied (the spawner: eagl_script_npc_destroyed),
 * SquadMateDied to the squad's members (root: DeltaComposureSquadMateDied on the AI's
 * composure; composure is not ported), the object destroyed (the soldier goes with its spawner's removal) */
static void npc_aftermath(Soldier *s, float vb) {
    if (s->fade.mode && !s->hidden) {
        if (fade_value(s) == 0.0f) {
            s->fade.mode = 0;
            s->hidden = 1;
        } else
            s->fade.t += vb / 59.94f;
    }
    if (fade_started(s) && !s->dropped) npc_drop(s);
    if (s->death_done && !s->destroyed) {
        s->mfd_vb -= vb;
        if (s->mfd_vb <= 0.0f) {
            s->destroyed = 1;
            /* the AI's NPCMutator (+0x2fd4) (the miniboss's: its bonus effect off its squad /
             * encounter, once; mut_death). SquadMateDied -> changes the composure (AI +0x2f70), which only
             * Attack_MeleeGrabAndThrow reads and no level lists: nothing to port */
            mut_death(s);
            logf_("soldier %s: MarkForDestroy: MSGID_IDied, SquadMateDied, the object destroyed",
                  ((const BpdObject *)s->npc)->name);
            /* (a detached hostage's IDied finds a spawner that already let it go: GERA tells the script nothing) */
            if (g_destroy_fn && !s->detached) g_destroy_fn(g_destroy_ctx, s->npc);
        }
    }
}
/* the move request's token telegram -> the current behaviour */
static void npc_notify(void *u, int token) {
    Soldier *s = u;
    logf_("soldier %s: telegram %#x (request done)", ((const BpdObject *)s->npc)->name, (unsigned)token);
    if (token == NPCSM_ACTION_22 && s->dead) npc_death_done(s, s->sm && s->sm->state == NPCSM_MELEE_FATAL);
    if (s->sm && (token == NPCSM_MOVE_DONE || token == NPCSM_GAG_ANIM_DONE || token == NPCSM_STRIKE_DONE ||
                  token == NPCSM_ACTION_22 || token == NPCSM_FIRE_DONE || token == NPCSM_MS_GRAB_DONE ||
                  token == NPCSM_MS_KILL_DONE || token == NPCSM_MS_TOKEN_40 || token == NPCSM_KNOCK_DONE ||
                  token == NPCSM_UIO_EXIT_DONE || token == NPCSM_TOKEN_24 ||
                  /* (KnockbackAnimDone: no behaviour in
                   * CKnockBackState, so the original gives it to the state's table) */
                  token == NPCSM_DIVE_DONE))
        eagl_npcsm_to_behavior(s->sm, token);
    /* the stuck notice (eagl_move.c notifies -2 for = CRC "FailedToMakeProgressDuringMove") */
    if (s->sm && token == -2) eagl_npcsm_to_behavior(s->sm, NPCSM_FAILED_PROGRESS);
}
static const char *npc_anim_field(void *u, const char *f) {
    const Soldier *s = u;
    return s->aset ? bpd_str(s->aset, f) : NULL;
}
/* GERA log: eagl_chars_update calls (the frame stamp) */
static int g_cframe;
static void npc_log(void *u, const char *line) {
    logf_("soldier %s: [c%d] %s", ((const BpdObject *)((Soldier *)u)->npc)->name, g_cframe, line);
}

/* the state machine's host (eagl_npcsm.h) */
static float sm_arch_f(void *u, const char *f, float d) {
    const Soldier *s = u;
    return s->arch ? bpd_get_float(g_bpd, s->arch, f, d) : d;
}
static int sm_arch_i(void *u, const char *f, int d) {
    const Soldier *s = u;
    return s->arch ? bpd_get_int(g_bpd, s->arch, f, d) : d;
}
static const char *sm_npc_s(void *u, const char *f) {
    const Soldier *s = u;
    return bpd_str(s->npc, f);
}
static int sm_npc_b(void *u, const char *f, int d) {
    const Soldier *s = u;
    return bpd_get_int(g_bpd, s->npc, f, d);
}
static void sm_act_post(void *u, int id, int tok, int b, int c) {
    Soldier *s = u;
    if (s->act) eagl_action_post(s->act, id, tok, b, c);
}
static void sm_act_clear(void *u) {
    Soldier *s = u;
    if (s->act) eagl_action_clear(s->act);
}
static void sm_broadcast(void *u, const EaglNpcMsg *m) { /* the encounter's squads */
    const Soldier *me = u;
    if (!me->ag || !me->ag->enc) return;
    EaglEncTable *t = me->ag->enc;
    for (int i = 0; i < g_nsol; i++)
        if (g_sol[i].sm && g_sol[i].ag && g_sol[i].ag->enc == t) eagl_npcsm_send(g_sol[i].sm, m);
}

/* the archetype's BehaviorFile (a BehaviorSet object): its CRC lists (type 6: file offset of {count, items}) */
static const BpdObject *sm_bfile(const Soldier *s) {
    return s->arch ? bpd_named(bpd_str(s->arch, "BehaviorFile")) : NULL;
}
static int sm_beh_list(void *u, const char *list, uint32_t *crc, int max) {
    const BpdObject *bf = sm_bfile(u);
    if (!bf) return -1;
    uint32_t t;
    const void *v = bpd_field_typed(g_bpd, bf, list, &t);
    if (!v || t != 6) return 0;
    uint32_t off = rd32(v);
    if (off == 0xffffffffu || off + 4 > g_bpd->size) return 0;
    uint32_t n = rd32(g_bpd->file + off);
    if (off + 4 + 4 * (uint64_t)n > g_bpd->size) return 0;
    int k = 0;
    for (uint32_t i = 0; i < n && k < max; i++) crc[k++] = rd32(g_bpd->file + off + 4 + 4 * i);
    return k;
}
static int sm_beh_f(void *u, const char *f, float *out) {
    const BpdObject *bf = sm_bfile(u);
    const void *v = bf ? bpd_field(g_bpd, bf, f) : NULL;
    if (!v) return 0;
    memcpy(out, v, 4);
    return 1;
}
static EaglSquadAI *sm_squad(void *u) {
    return ((Soldier *)u)->sq;
}
static int sm_move_to(void *u, const float p[3]) { /* then */
    Soldier *s = u;
    eagl_ai_set_destination(&s->ai, p, 0, 0);
    int r = eagl_ai_replan(&s->ai, s->pos, 1);
    if (r < 0 && g_log) /* (GERA log: a refused move request, otherwise silent) */
        logf_("soldier %s: [c%d] path from (%.3f %.3f %.3f)%s to (%.2f %.2f %.2f) failed (%d)",
              ((const BpdObject *)s->npc)->name, g_cframe, s->pos[0], s->pos[1], s->pos[2],
              g_nav && !eagl_path_on_net(g_nav, s->pos) ? " [start off the network]" : "", p[0], p[1], p[2], r);
    return r;
}
static void sm_path_reset(void *u) {
    eagl_ai_finder_reset(&((Soldier *)u)->ai);
}
static void sm_stance(void *u, int crouch) {
    ((Soldier *)u)->stance = (float)crouch;
} /* +0x844 */
/* the NPC's encounter */
static int sm_cmd_point(void *u, int letter, float out[3]) {
    const Soldier *s = u;
    int team = 0;
    int enc = g_npc_enc ? g_npc_enc(g_npc_enc_ctx, s->npc, &team) : -1;
    return enc >= 0 && g_cmd_point ? g_cmd_point(g_cmd_point_ctx, enc, letter, out) : 0;
}
/* character: a voice line of the given type -> (the archetype's VoiceType, the speaker's
 * position and distance to the nearest player); types above 10 but 0x11 are dropped while the
 * squad check holds. The NPC voice system is not ported: logged once per type */
/* the squad check of the squad lines: 1 (nothing said) when the speaker's squad has at most one living member
 * and no other squad of its encounter has a living one */
static int npc_alone(const Soldier *s) {
    if (!s->sq) return 1;
    int mine = 0, others = 0, team = 0;
    int enc = g_npc_enc ? g_npc_enc(g_npc_enc_ctx, s->npc, &team) : -1;
    for (int i = 0; i < g_nsol; i++) {
        const Soldier *o = &g_sol[i];
        if (!o->sq || o->dead || !(0.0f < o->health)) continue;
        if (o->sq == s->sq)
            mine++;
        else if (enc >= 0) {
            int t;
            if ((g_npc_enc ? g_npc_enc(g_npc_enc_ctx, o->npc, &t) : -1) == enc) others++;
        }
    }
    return mine <= 1 && others == 0;
}
static float pl_dist(const float p[3]) { /* on the x87: the speaker to player 0's node */
    if (!g_pl_ag_on) return 0.0f;
    double dx = (double)p[0] - g_pl_ag.pos[0], dy = (double)p[1] - g_pl_ag.pos[1], dz = (double)p[2] - g_pl_ag.pos[2];
    return (float)sqrt(dx * dx + dy * dy + dz * dz);
}
static void npc_say(Soldier *s, int type, uint32_t alias) {
    if (!g_vo_on || !g_vo.say) {
        static int once;
        if (!once) {
            once = 1;
            logf_("npc voice: line type %#x (no voice host)", (unsigned)type);
        }
        return;
    }
    uint32_t h = g_vo.say(s->npc, s->voice, type, alias, s->pos, pl_dist(s->pos)); /* (no player: distance 0) */
    if (h)
        logf_("soldier %s: voice line %s_%d (handle %u)", ((const BpdObject *)s->npc)->name, s->voice, type,
              (unsigned)h);
}
static void sm_speech(void *u, int type) {
    Soldier *s = u;
    if ((type < 0 || (10 < type && type != 0x11)) && npc_alone(s)) return;
    npc_say(s, type, 0);
}

/* melee: defined with the damage below */
static const char *npc_hit_reaction(void *u);
static void npc_melee_op(void *u, int op, int p);
static void sm_damage(void *u, float d, int mode);
static float sm_health(void *u);
static float sm_now(void *u);
static void sm_melee_fatal(void *u);
static void sm_stunned(void *u, int on);
static void sm_ms_attach(void *u, EaglAgent *partner, int mode, int flip, const float t[3]);
static void sm_ms_detach(void *u);
static void sm_ms_layer(void *u, int layer);
static void sm_ms_flags(void *u, int on);
static void sm_shield_snd(void *u, int on);
static void sm_msg_list(void *u, const char *field);
static int sm_knock_entry(void *u, const float d[3]);
static void sm_hack_end(void *u);
static void sm_shield_display(void *u);
static void sm_ms_hide(void *u, int hide);
static void sm_set_health(void *u, float h);
static void sm_dmg_msg(void *u);
static void sm_user_msg(void *u, const char *msg);
static void sm_send(void *u, EaglAgent *to, int id);
static int sm_is_player(void *u, const EaglAgent *a);
static void sm_thrown(void *u, const float dir[3], float power);
static void sm_thrown_exit(void *u);
static float sm_slot_radius(void *u, const char *slot);
static float sm_max_throw(void *u);
static int sm_friend_near(void *u, const float t[3], float r);
static int sm_ray21(void *u, const float a[3], const float b[3], float *f);
static void sm_grenade_hand(void *u, int on, uint32_t hand);
static void sm_fire_power(void *u, float power);
static void sm_head_point(void *u, const float p[3]);
static void sm_head_hold(void *u, int on, int req);
static void sm_head_track(void *u, int on);
static int sm_nav_point_ok(void *u, const float p[3]);
static int sm_grenade_count(void *u);
static int sm_grenade_at(void *u, int i);
static int sm_grenade_get(void *u, int id, float pos[3], float v[3], float *r, int *team);
static int sm_move_to_ex(void *u, const float p[3], int mode, float lead, int partial);
static int sm_char_pos(void *u, float p[3]);
static void sm_target_clear(void *u);
static void sm_act_accept_field(void *u, int id, int tok, int b, const char *f);
static void sm_act_accept(void *u, int id, int tok, int b, int c);
static void sm_act_end_entry(void *u);
static EaglNpcSM *sm_npc_sm(void *u, const EaglAgent *a);
static void sm_collide_pair(void *u, EaglAgent *o, int on);
static void sm_ms_place(void *u, EaglAgent *captor);
static void sm_aim_joints(void *u, int on);
static void sm_var(void *u, const char *n, float v);
static void sm_force_aim(void *u, int on);
static float npc_frand(void *u, float lo, float hi);
static int sm_speaking(void *u);
static int sm_player_pos(void *u, float p[3]);
static int sm_callout_plt(void *u, uint32_t *alias);
static void sm_callout_spent(void *u, int plt);
static void sm_say_alias(void *u, uint32_t alias);
static float sm_uio_weight(void *u);
static int sm_uio_claim(void *u, float spot[3]);
static void sm_uio_use(void *u, int trig);
static const char *sm_uio_anim(void *u, int trig, int exit);
static uint32_t sm_uio_alias(void *u, int trig);
static void sm_act_post_field(void *u, int id, int tok, int b, const char *f);
static void sm_say_owned(void *u, uint32_t alias);
static int ms_step(Soldier *s, float vb);
static void ms_apply(Soldier *s);
static void npc_rebind(void) { /* the soldiers moved in memory: their hosts follow */
    for (int i = 0; i < g_nsol; i++) {
        if (g_sol[i].act) {
            g_sol[i].act->h.u = &g_sol[i];
            g_sol[i].act->mc = &g_sol[i].ai.mc;
        }
        g_sol[i].ai.u = &g_sol[i];
        if (g_sol[i].ag) g_sol[i].ag->u = &g_sol[i];
        if (g_sol[i].sm) g_sol[i].sm->h.u = &g_sol[i];
    }
}
/* ---------------------------------------------------------------- the NPCMutator */
static void mut_create(Soldier *s) {
    memset(&s->mut, 0, sizeof(s->mut));
    int t = s->arch ? bpd_get_int(g_bpd, s->arch, "NPCMutator", 0) : 0; /* AI */
    if (t < 1 || t > 3) return;                                         /* 4 (and others) make none */
    s->mut.type = t;
    /* +8 = 1 (its setter has no caller) */
    if (t == 1) s->mut.vuln = 1;
    /* the NPC instance's fields */
    if (t == 2) {
        const BpdObject *o = s->npc;
        s->mut.armor =
            (float)((double)bpd_get_float(g_bpd, o, "BonusEffectArmor", 0.0f) * (double)0.01f); /* x87 */
        s->mut.aggr = (float)((double)bpd_get_float(g_bpd, o, "BonusEffectAggression", 0.0f) * (double)0.01f);
        s->mut.dmg = (float)((double)bpd_get_float(g_bpd, o, "BonusEffectDamage", 0.0f) * (double)0.01f);
        s->mut.panic = bpd_get_float(g_bpd, o, "MinibossPanicTime", 0.0f);
        int be = bpd_get_int(g_bpd, o, "BonusEffect", 0);
        /* (keyed by the NPC instance: GERA's soldier records move when the array is compacted) */
        if (be == 1 || be == 2) eagl_bonus_add(s->sq, be, s->npc, s->mut.armor, s->mut.aggr, s->mut.dmg);
        logf_("soldier %s: miniboss NPCMutator: BonusEffect %d, armour %.3f, aggression %.3f, damage %.3f, panic %.2f",
              ((const BpdObject *)s->npc)->name, be, s->mut.armor, s->mut.aggr, s->mut.dmg, s->mut.panic);
    } else
        logf_("soldier %s: NPCMutator %d (%s)", ((const BpdObject *)s->npc)->name, t, t == 1 ? "OddJob" : "Dr. No");
    s->stance = 0.0f; /* AI (+0x844) */
}
/* (the damage, before the armour; only calls it with its third argument 0, which every caller passes).
 * OddJob: no damage while +8 is clear; 0. Dr. No: the floor s = StunMaxHPPercentage x HitPoints (the
 * archetype's int) x 0.01 (x87, stored as a float); when the health less the damage would fall below it the health is
 * brought down to s - 0.1 (if it is above s), the damage is 0 and it returns 1. The base 0. */
static int mut_damage(Soldier *s, float *dmg) {
    if (s->mut.type == 1) {
        if (!s->mut.vuln) *dmg = 0.0f;
        return 0;
    }
    if (s->mut.type != 3) return 0;
    int hp = s->arch ? bpd_get_int(g_bpd, s->arch, "HitPoints", 0) : 0;
    float pct = s->arch ? bpd_get_float(g_bpd, s->arch, "StunMaxHPPercentage", 0.0f) : 0.0f;
    float f = (float)((double)pct * (double)hp * (double)0.01f);
    if ((double)s->health - (double)*dmg < (double)f) {
        if (f < s->health) s->health = (float)((double)f - (double)0.1f);
        *dmg = 0.0f;
        return 1;
    }
    return 0;
}
static int mut_no_grab(const Soldier *s) {
    return s->mut.type == 1 || s->mut.type == 3;
} /* (1) */
/* (the magnetic field's entry and the eye power): base 1, OddJob 0, Dr. No = AI mode
 * (+0x28) 9 (CMeleeStunnedState's), the miniboss 1 */
static int mut_field_ok(const Soldier *s) {
    if (s->mut.type == 1) return 0;
    if (s->mut.type == 3) return s->ag && s->ag->mode == 9;
    return 1;
}
static int mut_shield_hold(const Soldier *s) {
    return s->mut.type == 3;
} /* (Dr. No) */
/* the aim offset (out vec4; base (0, 0, 0, 1)): OddJob (0, 0, 0) with a target he sees
 * else (0, 0, 15.238). Returns 0 without a mutator (the callers skip the add then). */
static int mut_offset(const Soldier *s, float o[3]) {
    if (!s->mut.type) return 0;
    o[0] = o[1] = o[2] = 0.0f;
    if (s->mut.type == 1 && !(s->ag && eagl_percept_has_target(s->ag) && eagl_percept_sees(s->ag)))
        o[2] = 15.237999916076660f;
    return 1;
}
/* at the death (MarkForDestroy, CFatalState Enter, CMeleeFatalState Enter; base a
 * printf). The miniboss: off its squad's list (BonusEffect 1) or its encounter's (2); the
 * sums again; when it was listed, MiniBossDied {MinibossPanicTime} through: to its squad's members
 * for 1, to the members of every squad of the encounter (+0x24) for 2 */
static void mut_death(Soldier *s) {
    if (s->mut.type != 2) return;
    int be = bpd_get_int(g_bpd, s->npc, "BonusEffect", 0);
    if (!eagl_bonus_remove(s->sq, be, s->npc)) return;
    float panic = s->mut.panic;
    logf_("soldier %s: miniboss died: its bonus effect off its %s, MiniBossDied (panic %.2f s)",
          ((const BpdObject *)s->npc)->name, be == 1 ? "squad" : "encounter", panic);
    EaglNpcMsg m = { NPCSM_MINIBOSS_DIED, s->ag, 0, &panic };
    const EaglEncTable *enc = s->sq ? s->sq->enc : NULL;
    EaglSquadAI *done[64];
    int nd = 0;
    for (int i = 0; i < g_nsol; i++) {
        EaglSquadAI *q = g_sol[i].sq;
        if (!q || (be == 1 ? q != s->sq : (!enc || q->enc != enc))) continue;
        int seen = 0;
        for (int k = 0; k < nd; k++)
            if (done[k] == q) seen = 1;
        if (seen || nd >= 64) continue;
        done[nd++] = q;
        for (int k = 0; k < q->nmem; k++) { /* the squad's members (node set +0x3200) */
            Soldier *o = sol_by_agent(q->mem[k]);
            if (o && o->sm) eagl_npcsm_send(o->sm, &m);
        }
    }
}
static int sm_mut_field(void *u) {
    return mut_field_ok(u);
}
static int sm_mut_offset(void *u, float o[3]) {
    return mut_offset(u, o);
}
static int sm_be_count(void *u) {
    const Soldier *s = u;
    return eagl_bonus_count(s->sq);
} /* on its squad */
static double sm_aggr_bonus(void *u) {
    const Soldier *s = u;
    return eagl_bonus_aggr(s->sq);
}
static void sm_mut_death(void *u) {
    mut_death(u);
}
static void npc_shot_friendly(Soldier *v, EaglAgent *att);
/* the attacker in the payload is the punching player's AI */
static void sm_shot_friendly(void *u) {
    npc_shot_friendly(u, &g_pl_ag);
}
static void npc_create(Soldier *s, const BpdObject *as) {
    /* (profiling builds) the creation's stages as sections of their own ("...: <stage>"; prof.log SPAWN
     * lines) */
    PMK("characters: a soldier created: transitions (aso)");
    s->aset = as;
    s->tstate = 99;      /* the track's */
    s->floor_snd = 0x28;
    { /* the AnimationSet's AuthoredTransitions file on the component (+0x14) */
        const char *tr = as ? bpd_str(as, "AuthoredTransitions") : NULL;
        const AsoFile *tf = tr && *tr ? aso_file(tr) : NULL;
        s->trans = tf && tf->b ? tf : NULL;
    }
    s->pos[0] = s->M[12];
    s->pos[1] = s->M[13];
    s->pos[2] = s->M[14];
    memcpy(s->cap, s->pos, 12);
    s->facing = atan2f(-s->M[4], s->M[5]); /* the model's +Y forward (row 1) */
    PMK("characters: a soldier created: proxy and collision");
    s->px = calloc(1, sizeof(HkpProxy)); /* (from the character) */
    if (s->px) {
        hkp_init_npc(s->px, s->pos);
        if (g_cw) coll_char_add(g_cw, s->px);
    }
    s->char_layer = 3;     /* (sets it from the team hint below) */
    s->vz = 0;             /* +0x229 at creation: the first step zeroes */
    s->gag_force_aim = 1;
    s->gag_head_track = 1;
    PMK("characters: a soldier created: trackers, action, AI init");
    npc_trackers_init(s);
    s->act = calloc(1, sizeof(EaglAction));
    EaglMoveHost h = { s,
                       npc_position,
                       npc_facing,
                       npc_motion,
                       npc_motion_yaw,
                       npc_set_motion,
                       npc_play,
                       npc_fvar,
                       npc_ai_mode,
                       npc_has_target,
                       npc_target,
                       npc_target_dist,
                       npc_notify,
                       npc_anim_field,
                       g_log ? npc_log : NULL,
                       npc_fire_op,
                       npc_anim_state,
                       npc_death_enter,
                       npc_hit_reaction,
                       npc_melee_op,
                       npc_frand,
                       npc_axes,
                       npc_track,
                       npc_head_held };
    h.play_l = npc_play_l; /* with its listener */
    eagl_action_init(s->act, &h, g_loco, &s->ai.mc);
    eagl_ai_init(&s->ai, g_nav, s->act);
    s->ai.target_pos = npc_target_pos;
    s->ai.u = s;
    /* the AI controller's perception (the squad's encounter Team, HitPoints; linked), then the
     * creation telegram 0x4e -> CIdleState */
    PMK("characters: a soldier created: encounter and perception");
    int team = 0, enc = g_npc_enc ? g_npc_enc(g_npc_enc_ctx, s->npc, &team) : -1;
    /* the squad's encounter +0x5dc (Team) -> the layer hint and, for team 1, the hit capsule's layer 0x33;
     * team 2 also counts the level's enemies and the stats' enemies spawned
     */
    s->body_layer = 29;
    s->gag_coll = -1; /* the director's +8 (ctor: -1) */
    switch (team) {
        case 0: s->team_hint = 8; break;
        case 1:
            s->team_hint = 6;
            s->body_layer = 0x33;
            break;
        /* (and the level's count) */
        case 2:
            s->team_hint = 3;
            eagl_stats_add(0, ST_SPAWNED);
            break;
        default:
            s->team_hint = 0xff;
            logf_("soldier %s: Unknown team affiliation (team %d)", ((const BpdObject *)s->npc)->name, team);
            break;
    }
    s->char_layer = (uint32_t)s->team_hint;
    /* +0x150 and the proxy's phantom filter */
    if (s->px) s->px->layer = (uint32_t)s->team_hint;
    s->ag = calloc(1, sizeof(EaglAgent));
    if (!s->ag) return;
    s->arch = bpd_named(bpd_str(s->npc, "ArchetypeFile"));
    {
        const char *vt = s->arch ? bpd_str(s->arch, "VoiceType") : NULL; /* AI */
        memset(s->voice, 0, sizeof(s->voice));
        if (vt) strncpy(s->voice, vt, 3);
    }
    eagl_percept_agent_init(s->ag, 0, team, enc >= 0 ? eagl_percept_encounter(enc, team) : NULL,
                            s->arch ? bpd_get_float(g_bpd, s->arch, "HitPoints", 100.0f) : 100.0f, s,
                            ((const BpdObject *)s->npc)->name);
    s->ag->time_best_aim = s->arch ? bpd_get_float(g_bpd, s->arch, "TimeUntilBestAim", 0.0f) : 0.0f;
    s->hear = calloc(1, sizeof(EaglHearing));
    if (s->hear) eagl_hear_init(s->hear, s->ag);
    if (s->arch) /* the aim tuning (target object +8 = AI +0xc00) */
        eagl_percept_aim_tuning(s->ag, g_npc_acc * bpd_get_float(g_bpd, s->arch, "InaccuracyLowest", 0.0f),
                                g_npc_acc * bpd_get_float(g_bpd, s->arch, "InaccuracyHighest", 0.0f),
                                bpd_get_float(g_bpd, s->arch, "BlindFiringAccuracy", 0.0f));
    eagl_percept_kin(s->ag, s->pos, s->facing, 0);
    eagl_percept_agent_link(s->ag);
    PMK("characters: a soldier created: squad and MUT");
    s->sm = calloc(1, sizeof(EaglNpcSM));
    if (!s->sm) return;
    s->sq = g_npc_sq ? g_npc_sq(g_npc_sq_ctx, s->npc) : NULL;
    if (s->sq) eagl_squad_add(s->sq, s->ag);
    /* (AI +0x2fd4), after the squad (+0x1180) */
    mut_create(s);
    PMK("characters: a soldier created: state machine init");
    EaglNpcHost sh = { s,
                       ((const BpdObject *)s->npc)->name,
                       sm_arch_f,
                       sm_arch_i,
                       sm_npc_s,
                       sm_npc_b,
                       sm_act_post,
                       sm_act_clear,
                       sm_broadcast,
                       g_log ? npc_log : NULL,
                       sm_beh_list,
                       sm_beh_f,
                       host_rand,
                       sm_squad,
                       sm_move_to,
                       sm_path_reset,
                       sm_stance,
                       g_difficulty,
                       npc_fire_event,
                       sol_gag_start,
                       sol_gag_stop,
                       sol_gag_event,
                       sm_damage,
                       sm_health,
                       sm_now,
                       sm_melee_fatal,
                       sm_stunned,
                       g_npc_health,
                       sm_speech,
                       sm_ms_attach,
                       sm_ms_detach,
                       sm_ms_layer,
                       sm_ms_flags,
                       sm_ms_hide,
                       sm_set_health,
                       sm_user_msg,
                       sm_dmg_msg,
                       sm_send,
                       sm_is_player,
                       sm_target_clear,
                       sm_act_accept_field,
                       sm_act_accept,
                       sm_act_end_entry,
                       sm_npc_sm,
                       sm_collide_pair,
                       sm_ms_place,
                       sm_aim_joints,
                       sm_var,
                       sm_force_aim,
                       sm_speaking,
                       sm_player_pos,
                       sm_callout_plt,
                       sm_callout_spent,
                       sm_say_alias };
    sh.uio_weight = sm_uio_weight;
    sh.uio_claim = sm_uio_claim;
    sh.uio_use = sm_uio_use;
    sh.uio_anim = sm_uio_anim;
    sh.uio_alias = sm_uio_alias;
    sh.act_post_field = sm_act_post_field;
    sh.say_owned = sm_say_owned;
    sh.shield_snd = sm_shield_snd;
    sh.msg_list = sm_msg_list;
    sh.shock = sm_shock;
    sh.knock_entry = sm_knock_entry;
    sh.hack_end = sm_hack_end;
    sh.shield_display = sm_shield_display;
    sh.thrown = sm_thrown;
    sh.thrown_exit = sm_thrown_exit;
    sh.slot_radius = sm_slot_radius;
    sh.max_throw = sm_max_throw;
    sh.friend_near = sm_friend_near;
    sh.ray21 = sm_ray21;
    sh.grenade_hand = sm_grenade_hand;
    sh.fire_power = sm_fire_power;
    sh.head_point = sm_head_point;
    sh.head_hold = sm_head_hold;
    sh.head_track = sm_head_track;
    sh.anim_state = npc_anim_state;
    sh.nav_point_ok = sm_nav_point_ok;
    sh.grenade_count = sm_grenade_count;
    sh.grenade_at = sm_grenade_at;
    sh.grenade_get = sm_grenade_get;
    sh.move_to_ex = sm_move_to_ex;
    sh.char_pos = sm_char_pos;
    sh.fire_setup = npc_fire_gag; /* CGagState 0xce */
    sh.mut_field = sm_mut_field;
    sh.mut_offset = sm_mut_offset;
    sh.be_count = sm_be_count;
    sh.aggr_bonus = sm_aggr_bonus;
    sh.mut_death = sm_mut_death;
    sh.shot_friendly = sm_shot_friendly;
    sh.cmd_point = sm_cmd_point;
    eagl_npcsm_init(s->sm, &sh, s->ag);
    /* the end of: the eye shield (ShieldPoints an int; the delays and the rate in seconds) */
    if (s->arch)
        eagl_npcsm_shield_init(s->sm, bpd_get_int(g_bpd, s->arch, "ShieldPoints", 0),
                               bpd_get_float(g_bpd, s->arch, "ShieldRechargeDelay", 0.0f),
                               bpd_get_float(g_bpd, s->arch, "ShieldRechargeRate", 0.0f),
                               bpd_get_float(g_bpd, s->arch, "ShieldDisplayTimerMin", 0.0f),
                               bpd_get_float(g_bpd, s->arch, "ShieldDisplayTimerMax", 0.0f));
    PMK("characters: a soldier created: arm (weapons)");
    npc_arm(s); /* the slots, then */
    PMK("characters: a soldier created: shadow, health");
    /* the body node's shadow (owner: the npcshadow projector), enabled (no character definition has the field, so on)
     * unless the NPC instance's
     * DisableShadow is set (26 instances on 1_3, 1_21, 1_55, 1_56, 1_81) */
    eagl_shadow_init(&s->sh, &g_shdef);
    {
        const uint8_t *ds = bpd_field(g_bpd, s->npc, "DisableShadow"); /* (a byte: the original compares [field] with 0) */
        s->sh.enabled = !(ds && ds[0]);
    }
    /* health = HitPoints x NPCHealth<difficulty>, armour = ArmorPoints x NPCArmor<..> */
    s->health = (s->arch ? (float)bpd_get_int(g_bpd, s->arch, "HitPoints", 100) : 100.0f) * g_npc_health;
    /* the AI's health +0xd60 and its maximum +0xd64 both this product (fraction, the meat shield's)
     */
    if (s->ag) s->ag->hp = s->ag->hp_max = s->health;
    s->armor = (s->arch ? (float)bpd_get_int(g_bpd, s->arch, "ArmorPoints", 0) : 0.0f) * g_npc_armor;
    s->dmg_on = 1; /* root +0x5c = 1 */
    {
        const char *a = bpd_str(s->npc, "MakeInvulnerable"), *b = bpd_str(s->npc, "MakeVulnerable");
        s->inv_msg = a && *a ? eagl_crc32(a) : 0;
        s->vul_msg = b && *b ? eagl_crc32(b) : 0;
        if (s->inv_msg || s->vul_msg)
            logf_("soldier %s: MakeInvulnerable '%s', MakeVulnerable '%s'", ((const BpdObject *)s->npc)->name,
                  a ? a : "", b ? b : "");
    }
    PMK("characters: a soldier created: creation telegram");
    eagl_npcsm_post(s->sm, NPCSM_CREATE); /* the creation telegram 0x4e */
}
/* the floor's material sound (+0x286) stays 0x28 for good: its only other writer is the
 * character's contact callback (the world contact with the largest normal z, its triangle's
 * material record +6 through), and nothing calls a character's. The contact records are built and passed to only by the
 * movers that cast their own way, on themselves:
 * the bullets and the thrown objects; the characters move by their proxies, whose listeners
 * don't report contacts, and the ragdolls' bodies have no property 1 (no owner). (GERA's old ray
 * at the feet, an approximation of that callback, is gone.) */
/* (GERA, the fixed physics steps) the clock and the draw's extrapolation cleared: after anything that places the
 * soldier other than its physics steps */
static void npc_fs_reset(Soldier *s) {
    hkp_npc_clock_reset(&s->fs);
    s->fs_fx[0] = s->fs_fx[1] = s->fs_fx[2] = 0.0f;
}
/* one step: animation (root motion out), the action, then the motion applied */
/* the physics step (every update, any state): the character below z -250 sends its AI 0x23a.
 * The handlers that reach the death notice (the root's, CMagneticFieldState's, CMeatshieldedState's while an NPC
 * captor links it) end with MSGID_IDied and the object destroyed, so a soldier whose compartment was unloaded under
 * it falls and is taken out; held by the player, CMeatshieldedState only sends 0x3b to the holder (kept) */
static void npc_fell(Soldier *s) {
    s->sm->notice = 0;
    EaglNpcMsg m = { 0x23a, NULL, 0, NULL };
    eagl_npcsm_send(s->sm, &m);
    if (!s->sm->notice) return;
    s->destroyed = 1;
    logf_("soldier %s: below z -250 at (%.2f %.2f %.2f): 0x23a: MSGID_IDied, SquadMateDied, the object destroyed",
          ((const BpdObject *)s->npc)->name, s->pos[0], s->pos[1], s->pos[2]);
    if (g_destroy_fn && !s->detached) g_destroy_fn(g_destroy_ctx, s->npc);
}
static void npc_step(Soldier *s, float dt) {
    CharType *c = &g_ct[s->ct];
    if (s->ai.mc.teleport_on) { /* the movement component's teleport */
        memcpy(s->pos, s->ai.mc.teleport, 12);
        s->ai.mc.teleport_on = 0;
        npc_fs_reset(s); /* (the fixed steps: nothing carried across a jump) */
    }
    EaglGraphEnv e = npc_env(s);
    s->dyaw = 0;
    memset(s->disp, 0, 12);
    if (s->ragdoll) {
        /* the base layer's node is the ragdoll: no animation, no root motion; its update (the first
         * one builds it) runs in the animation update, before the action, and reports to its layer: the
         * body's impacts (anim event 0xca0a to the character's handler), the finish (the track -> its
         * listener +0x10, the action that put there: its entry done) */
        if (s->rd_build) {
            s->rd_build = 0;
            npc_ragdoll_build(s);
        }
        if (s->rd.on) {
            EaglRagdollOut o;
            eagl_ragdoll_pose(&s->rd, &c->skel, c->rest_pose, s->Wm, &o);
            const char *nm = ((const BpdObject *)s->npc)->name;
            if (o.event) {
                logf_("soldier %s: ragdoll impact (event ca0a %u: Mvmt_BodyFall_%s), step %u", nm, (unsigned)o.value,
                      o.value == 0   ? "Sml"
                      : o.value == 1 ? "Med"
                                     : "Lrg",
                      (unsigned)s->rd.steps);
                npc_event(s, 0xca0a, o.value);
            }
            if (o.fell) logf_("soldier %s: ragdoll below z -250: the pelvis keyframed, the pose held (StaticPose)", nm);
            if (o.finished) {
                logf_("soldier %s: ragdoll finished at step %u (kinetic energy average %.2f): the action's entry done",
                      nm, (unsigned)s->rd.steps, s->rd.ke_avg);
                if (s->act) eagl_action_entry_done(s->act);
            }
            /* the bump (the end of, every update): the key body faster than 3.0 (x87 length)
             * queries the broadphase with an AABB of +-0.4 about its translation; each phantom
             * there whose owner is a character (= 3) and whose own AABB overlaps the box
             * gets telegram 0x58 with the body's velocity (the owner's: its AI root: CKnockBackState)
             */
            float bp[3], bv[3];
            if (eagl_ragdoll_key(&s->rd, bp, bv) &&
                3.0 < sqrt(((double)bv[2] * bv[2] + (double)bv[1] * bv[1]) + (double)bv[0] * bv[0]))
                npc_ragdoll_bump(s, bp, bv);
        }
    } else if (s->trk) {
        WDS(((const BpdObject *)s->npc)->name, "npc_step: graph");
#ifdef GERA_PROF
        eagl_gpf_on = 1; /* (the graph's split, eagl_anim.h) */
#endif
        track_update(s->trk, &e, dt, s->pose, (int)c->skel.n);
        if (s->rq_on) { /* a TransitionOperation's cross-fade */
            s->rq_on = 0;
            char w[192];
            snprintf(w, sizeof(w), "%s (TransitionOperation to entry %d)", s->entry, s->rq_idx);
            npc_play_idx(s, s->rq_aso, s->rq_size, s->rq_idx, s->rq_blend, w, s->rq_lis);
        }
    } else
        eagl_skel_rest(&c->skel, s->pose);
#ifdef GERA_PROF
    eagl_gpf_on = 0;
#endif
    PMK("npc_step: trackers");            /* (profile builds: was billed to the graph) */
    if (!s->ragdoll) npc_trackers(s, dt); /* (GERA: the ragdoll writes world matrices, no local pose) */
    PMK("npc_step: root motion and graph restart");
#ifdef GERA_PROF
    eagl_gpf_on = 1;
#endif
    if (s->trk && !s->ragdoll) { /* the root joint's motion, then the joint reset */
        const EaglJointPose *r = &s->pose[0];
        float l[3] = { r->p[0], r->p[1], r->p[2] };
        const float *q = r->q; /* x y z w; yaw as */
        float yaw = atan2f(2.0f * (q[0] * q[1] + q[3] * q[2]), q[3] * q[3] + q[0] * q[0] - q[1] * q[1] - q[2] * q[2]);
        npc_set_motion(s, l, yaw);
        s->pose[0].q[0] = s->pose[0].q[1] = s->pose[0].q[2] = 0;
        s->pose[0].q[3] = 1;
        s->pose[0].p[0] = s->pose[0].p[1] = s->pose[0].p[2] = 0;
        /* the track node: when its root stops playing it tells the character (its: no parent, so the animation
         * component being updated -> its owner, character: two internal requests 0x2a, each setting the move's
         * re-solve, eagl_action_root_stopped)
         * and re-instantiates the entry its root is in (+0x18: after a
         * TransitionOperation, the entry it went to) - an entry plays on in a loop until something else is played
         * (FK_heliPlayerSetup_Calibration_IdleLoop sends BondLoopEnd from every pass). Not ported: the 10-attempt
         * guard (its fallback gives no listener). (The old root's -> the new root's +0x10
         * is the listener, not a time: below.) */
        if (!s->entry_done && !eagl_graph_playing(s->trk->g)) {
            VmTrack *t = s->trk;
            if (s->act) eagl_action_root_stopped(s->act);
            int idx = eagl_graph_entry_now(t->g);
            if (idx < 0) idx = t->entry;
            int approx = 0;
            /* GERA: not for a dead soldier (how the engine keeps a finished death animation from looping - the
             * corpse's component, the ragdoll - is not traced; the last pose is held as before) */
            EaglGNode *ng = t->aso && !s->dead ? eagl_graph_start_index(t->aso, t->aso_size, idx, &e, &approx) : NULL;
            /* the new root gets the old one's listener, when it has one */
            if (ng) eagl_graph_set_listener(ng, eagl_graph_root_listener(t->g));
            if (ng && eagl_graph_playing(ng)) {
                eagl_graph_free(t->g);
                t->g = ng;
                t->entry = idx;
            } else {
                eagl_graph_free(ng);
                s->entry_done = 1;
            } /* nothing to loop: done once, the last pose held */
            /* nothing goes to the entry's listener here: the root's stop reaches only the provider's
             * above. The listener hears only MessageOperations (eagl_graph's routing), also those of the
             * root made again, which keeps it; a root left by an authored transition (a Sequence) has
             * none to pass on. */
        }
    }
#ifdef GERA_PROF
    eagl_gpf_on = 0;
#endif
    WDS(((const BpdObject *)s->npc)->name, "npc_step: action");
    if (s->act) eagl_action_update(s->act, dt);
    WDS(((const BpdObject *)s->npc)->name, "npc_step: physics / AI");
    s->facing += s->dyaw;
    while (s->facing > (float)M_PI) s->facing -= 2.0f * (float)M_PI;
    while (s->facing < -(float)M_PI) s->facing += 2.0f * (float)M_PI;
    /* the meat shield's placement: modes 1 / 2 / 3 / 6 zero the motion and place the character (/
     * the player's post-physics); modes 0 and 4 keep it, so mode 4 steps the physics, then only
     * turns */
    /* the physics step's fall test: the character's position before this step's move, strictly below -250 (an
     * ordered compare: a NaN sends nothing) */
    if (s->sm && !s->destroyed && s->pos[2] < -250.0f) npc_fell(s);
    memcpy(s->cap, s->pos, 12); /* the hit capsule moves here */
    if (s->ms_mode && s->ms_mode != 4) {
        ms_step(s, dt * 59.94f);
        npc_fs_reset(s);
    } /* (placed: no physics) */
    else if (s->px && g_cw) { /* the physics step (+0x281 on: z is physics') */
        float before[3];
        memcpy(before, s->pos, 12);
#ifdef GERA_PROF
        hkp_npf_on = 1; /* (the physics step's split, eagl_proxy.h) */
#endif
        /* (GERA departure) the original runs one step of the frame's length
         * (with the object manager's v-blanks); GERA runs fixed 2-v-blank steps, the Xbox's at 30 fps, as many
         * as the frame's v-blanks (with the one carried) give: at a 2 v-blank frame exactly the original's one step. A
         * long step past a slope's crest left the soldier airborne. The
         * frame's v-blanks are whole (framepace.c, scale 1.0; the world's clamp to 6) */
        int vb = (int)(dt * 59.94f + 0.5f), nst = 0;
        float fx[3];
        int sw =
            hkp_npc_step_fixed(s->px, g_cw, s->pos, s->disp, s->z_anim, &s->vz, vb, s->death_watch, &s->fs, fx, &nst);
#ifdef GERA_PROF
        hkp_npf_on = 0;
#endif
        if (sw) {
            s->fs_fx[0] = s->fs_fx[1] = s->fs_fx[2] = 0.0f;
        } else if (nst > 0)
            memcpy(s->fs_fx, fx, 12); /* (no step this frame: the last one's change kept) */
        s->ph_t += dt;
        if (s->rel_log) { /* (GERA log: a released hostage, from its release) */
            s->rel_log--;
            logf_(
                "soldier %s released: %d v-blanks (%d steps, %d carried), asked (%.3f %.3f %.3f) from (%.3f %.3f %.3f) to (%.3f %.3f %.3f), "
                "watch %d -> %d, ground %08x%s%s, manifold %d",
                ((const BpdObject *)s->npc)->name, vb, nst, s->fs.acc, s->disp[0], s->disp[1], s->disp[2], before[0],
                before[1], before[2], s->pos[0], s->pos[1], s->pos[2], s->death_watch, sw, (unsigned)s->px->ground_body,
                s->px->touch_ground ? " touch-ground" : "", s->px->touch_wall ? " touch-wall" : "", s->px->nman);
            if (sw) s->rel_log = 0;
        }
        if (sw) { /* the death states' watch (+0xf1c) */
            logf_("soldier %s: the death's ragdoll switch (+0xf1c): %s at (%.2f %.2f %.2f): ragdoll",
                  ((const BpdObject *)s->npc)->name,
                  sw == 1   ? "no support"
                  : sw == 2 ? "blocked (the position missed the prediction)"
                            : "a tilted floor",
                  s->pos[0], s->pos[1], s->pos[2]);
            npc_go_ragdoll(s);
        } else if (!s->ph_logged || s->ph_t >= 2.0f) { /* (GERA log) */
            float want = sqrtf(s->disp[0] * s->disp[0] + s->disp[1] * s->disp[1]);
            float got = sqrtf((s->pos[0] - before[0]) * (s->pos[0] - before[0]) +
                              (s->pos[1] - before[1]) * (s->pos[1] - before[1]));
            logf_(
                "soldier %s physics: feet (%.3f %.3f %.3f) vz %.2f, asked %.3f moved %.3f, ground %08x%s%s%s, manifold %d",
                ((const BpdObject *)s->npc)->name, s->pos[0], s->pos[1], s->pos[2], s->vz, want, got,
                (unsigned)s->px->ground_body, s->px->on_object ? " on-object" : "",
                s->px->touch_ground ? " touch-ground" : "", s->px->touch_wall ? " touch-wall" : "", s->px->nman);
            s->ph_logged = 1;
            s->ph_t = 0;
        }
    } else {
        s->pos[0] += s->disp[0];
        s->pos[1] += s->disp[1];
        if (s->z_anim) s->pos[2] += s->disp[2];
        npc_fs_reset(s); /* (no proxy: moved by the whole frame, nothing carried) */
    }
#ifdef GERA_NPC_TRACE
    /* (diagnostics, the soldiers that stand and stare) every step while the move processor is in
     * its approach (0x1b) and for 45 steps after, and whenever the feet go on / off the nav network (every 30 steps
     * while off): the feet, this step's asked displacement, the move states, the destination */
    {
        int st = s->act ? s->act->cur : -1, tg = s->act ? s->act->target : -1;
        int on = g_nav ? eagl_path_on_net(g_nav, s->pos) : 1;
        int log = st == 0x1b || s->tr_after > 0 || on != s->tr_on || (!on && (g_cframe % 30) == 0);
        if (st == 0x1b)
            s->tr_after = 45;
        else if (s->tr_after > 0)
            s->tr_after--;
        if (log && !s->dead) {
            const float *d = s->ai.mc.final_dest;
            float dx = d[0] - s->pos[0], dy = d[1] - s->pos[1];
            logf_(
                "soldier %s trace: [c%d] %s -> %s, feet (%.3f %.3f %.3f) asked (%.3f %.3f %.3f) vz %.2f%s%s, %s, dest (%.2f %.2f) %.2f m, "
                "facing %.1f, dyaw %.2f",
                ((const BpdObject *)s->npc)->name, g_cframe, eagl_action_state_name(st), eagl_action_state_name(tg),
                s->pos[0], s->pos[1], s->pos[2], s->disp[0], s->disp[1], s->disp[2], s->vz,
                s->px && s->px->touch_ground ? " ground" : " air", s->px && s->px->touch_wall ? " wall" : "",
                on ? "on-net" : "OFF-NET", d[0], d[1], sqrtf(dx * dx + dy * dy), s->facing * (180.0f / (float)M_PI),
                s->dyaw);
        }
        s->tr_on = on;
    }
#endif
    if (s->ms_mode == 4) ms_apply(s);         /* turned with the partner, its own position (mode 4) */
    if (s->dead && s->trk && s->dead < 200) { /* (GERA log: the death graph, every 20 steps) */
        if (s->dead++ % 20 == 1) {
            char d[256];
            eagl_graph_describe(s->trk->g, d, sizeof(d));
            logf_("soldier %s: dead, step %d: %s%s", ((const BpdObject *)s->npc)->name, s->dead, d, "");
        }
    }
    PMK("npc_step: perception kinematics");
    /* The character's calls its AI's every step, alive or dead: first
     * (then AI +0xd60 = the health, [[+0x24]+0x1c]+0x14, the float the root's +0x28 points
     * to), then the update only while the original says alive. +0xd60 is what AI returns: easy aim's
     * candidate / score test, the music's alive test. GERA's damage paths only write
     * s->health, so the copy is refreshed here, as the original does: a dying soldier drops out the step after. */
    if (s->ag) {
        eagl_percept_kin(s->ag, s->pos, s->facing, 0);
        s->ag->hp = s->health;
    }
    if (s->ag && !s->dead) { /* then the AI update's */
        /* (the behaviour set, 0x167) runs before; the AI's dt is the frame step in v-blanks.
         * GERA also counts the state machine's timers here. */
        PMK("npc_step: AI behaviours");
        if (s->sm) eagl_npcsm_step(s->sm, dt * 59.94f + 1e-4f);
        PMK("npc_step: AI think");
        eagl_percept_face_update(s->ag); /* (the end of) */
        eagl_percept_think(s->ag, dt, g_ai_clock);
    }
    if (!s->dead) {
        PMK("npc_step: AI update");
        eagl_ai_update(&s->ai, s->pos, g_ai_clock); /* character -> AI, after */
        if (s->sm) eagl_npcsm_ap_step(s->sm, dt * 59.94f + 1e-4f);
        /* the blackboard's Pressure (after the composure) */
        if (s->sm) eagl_npcsm_bb_step(s->sm);
        if (s->ag) {
            /* (after the composure), then the sweep */
            eagl_hear_step(s->hear, (float)(int)(dt * 59.94f + 0.5f));
            PMK("npc_step: vision sweep");
            /* near the update's end */
            eagl_percept_sense(s->ag, g_ai_clock, (float)(int)(dt * 59.94f + 0.5f));
        }
        if (s->sm) eagl_npcsm_shield_step(s->sm, dt * 59.94f + 1e-4f); /* the end of: the eye shield */
    }
    for (int k = 0; k < 2; k++) /* the shield's sounds follow the character's node */
        if (s->sh_snd[k] && g_snd_pos) g_snd_pos(s->sh_snd[k], s->pos);
    PMK("npc_step: the rest");
    float cf = cosf(s->facing), sf = sinf(s->facing);
    float M[16] = { cf, sf, 0, 0, -sf, cf, 0, 0, 0, 0, 1, 0, s->pos[0], s->pos[1], s->pos[2], 1 };
    memcpy(s->M, M, 64);
}
void eagl_chars_percept_describe(EaglCharLog log) {
    for (int i = 0; i < g_nsol; i++)
        if (g_sol[i].ag) eagl_percept_describe(g_sol[i].ag, log);
}
void eagl_chars_ai_describe(EaglCharLog log) {
    for (int i = 0; i < g_nsol; i++) {
        const Soldier *s = &g_sol[i];
        if (!s->sm) continue;
        char d[200], b[320];
        eagl_npcsm_describe(s->sm, d, sizeof(d));
        snprintf(b, sizeof(b), "  soldier %s: %s pos (%.2f %.2f %.2f)", ((const BpdObject *)s->npc)->name, d, s->pos[0],
                 s->pos[1], s->pos[2]);
        log(b);
    }
}
int eagl_chars_soldier_count(void) {
    return g_nsol;
}
const char *eagl_chars_soldier_name(int i) {
    return i >= 0 && i < g_nsol ? ((const BpdObject *)g_sol[i].npc)->name : "";
}
int eagl_chars_soldier_pos(int i, float p[3], float *facing) {
    if (i < 0 || i >= g_nsol) return 0;
    memcpy(p, g_sol[i].pos, 12);
    if (facing) *facing = g_sol[i].facing;
    return 1;
}
/* (tests) a soldier's joint in the world: Wm[joint] x the character's matrix */
int eagl_chars_soldier_joint(int i, const char *joint, float p[3]) {
    if (i < 0 || i >= g_nsol || !g_sol[i].Wm) return 0;
    const Soldier *s = &g_sol[i];
    int j = eagl_skel_find(&g_ct[s->ct].skel, joint);
    if (j < 0) return 0;
    const float *J = &s->Wm[j][12], *M = s->M;
    for (int k = 0; k < 3; k++) p[k] = J[0] * M[k] + J[1] * M[4 + k] + J[2] * M[8 + k] + M[12 + k];
    return 1;
}
/* what a behaviour does (MoveBehavior & co.): FinalDestination and Stance on the AI's blackboard, then request 2
 * with token 0xef */
int eagl_chars_soldier_move(int i, const float dest[3], float stance, int direct) {
    if (i < 0 || i >= g_nsol || !g_sol[i].act) return 0;
    Soldier *s = &g_sol[i];
    s->stance = stance;
    /* as the gag actions RunToPoint / RunToPointDirect, then request 2 with token 0xef */
    int ok = eagl_ai_run_to_point(&s->ai, s->pos, dest, direct);
    const EaglMovePath *pa = &s->ai.mc.path;
    logf_("soldier %s: %s to (%.2f %.2f %.2f): %s, mode %d, %d path points", ((const BpdObject *)s->npc)->name,
          direct ? "RunToPointDirect" : "RunToPoint", dest[0], dest[1], dest[2], ok ? "moving" : "no path",
          s->ai.mc.mode, pa->n);
    for (int k = 0; ok && k < pa->n; k++) logf_("  path %d (%.2f %.2f %.2f)", k, pa->p[k][0], pa->p[k][1], pa->p[k][2]);
    return ok;
}
void eagl_chars_soldier_describe(int i, EaglCharLog log) {
    if (i < 0 || i >= g_nsol || !g_sol[i].act) return;
    const Soldier *s = &g_sol[i];
    const EaglAction *a = s->act;
    const EaglMove *m = &a->m;
    char b[400], d[160];
    eagl_graph_describe(s->trk ? s->trk->g : NULL, d, sizeof(d));
    snprintf(b, sizeof(b),
             "  soldier %s state %s phase %d gait %d pos (%.2f %.2f %.2f) facing %.1f step %.3f m %.2f deg; "
             "MoveSpeed %.3f (x%.2f) MoveAngle %.3f SteerAngle %.3f Accel %.2f; to dest %.2f; %s",
             ((const BpdObject *)s->npc)->name, eagl_action_state_name(a->cur), m->phase, m->gait, s->pos[0], s->pos[1],
             s->pos[2], s->facing * 180.0f / (float)M_PI, sqrtf(s->disp[0] * s->disp[0] + s->disp[1] * s->disp[1]),
             s->dyaw * 180.0f / (float)M_PI, a->vars[EAGL_VAR_MOVESPEED], m->speed_mul, a->vars[EAGL_VAR_MOVEANGLE],
             a->vars[EAGL_VAR_STEER], a->vars[EAGL_VAR_ACCEL],
             sqrtf((m->final_dest[0] - s->pos[0]) * (m->final_dest[0] - s->pos[0]) +
                   (m->final_dest[1] - s->pos[1]) * (m->final_dest[1] - s->pos[1])),
             d);
    log(b);
    char w[300];
    npc_weapons_describe(s, w, sizeof(w));
    snprintf(b, sizeof(b), "    weapons: %s; +0x320 %d", w, s->x320);
    log(b);
    snprintf(b, sizeof(b), "    health %.1f armour %.1f%s%s", s->health, s->armor, s->dead ? " dead" : "",
             s->ragdoll ? " ragdoll" : "");
    log(b);
    if (s->rd.on) {
        float p[3], sp;
        if (eagl_ragdoll_state(&s->rd, p, &sp)) {
            snprintf(b, sizeof(b), "    ragdoll: pelvis (%.2f %.2f %.2f) speed %.2f, kinetic energy average %.1f%s",
                     p[0], p[1], p[2], sp, s->rd.ke_avg, s->rd.settled ? ", settled" : "");
            log(b);
        }
    }
    if (s->ag && eagl_percept_has_target(s->ag)) {
        float aim[3];
        eagl_percept_aim(s->ag, aim);
        snprintf(b, sizeof(b), "    aim (%.2f %.2f %.2f), inaccuracy %.4f, seen %.2f s", aim[0], aim[1], aim[2],
                 s->ag->aimt.inacc, s->ag->ti.seen_t);
        log(b);
    }
}
/* the test hook: a request straight to the soldier's character action (as a behaviour posts it) */
int eagl_chars_soldier_request(int i, int id) {
    if (i < 0 || i >= g_nsol || !g_sol[i].act) return 0;
    eagl_action_post(g_sol[i].act, id, -1, 2, 0);
    return 1;
}
int eagl_chars_soldier_shots(int i) {
    if (i < 0 || i >= g_nsol) return 0;
    int n = 0;
    for (int k = 0; k < 4; k++) n += g_sol[i].gun[k].shots;
    return n;
}
int eagl_chars_soldier_state(int i, int *mode, int *has_target) {
    if (i < 0 || i >= g_nsol || !g_sol[i].act) return -1;
    if (mode) *mode = g_sol[i].ag ? g_sol[i].ag->mode : 0;
    if (has_target) *has_target = g_sol[i].ag && eagl_percept_has_target(g_sol[i].ag) && eagl_percept_sees(g_sol[i].ag);
    return g_sol[i].act->cur;
}

/* ------------------------------------------------------------------ projectiles: declarations
 * (the pool, flight and hits are below the NPC weapons) */
static int bullet_spawn(uint32_t type, const float muz[3], const float dir[3], float speed, uint32_t layer, int player,
                        const void *owner_npc, uint32_t gun_key);
struct Bullet_;
static struct Bullet_ *g_bl_last; /* the last bullet bullet_spawn made (FireOneShot's piVar12) */
static void impact_rate(struct Bullet_ *b, float *acc_t, float bound, const WpnTuning *t);
/* the camera L of the last step (easy aim; the eye's hack frustum) */
static float g_view_L[16];
static int g_view_ok;
/* the player's camera: the aim object */
static float g_aim_eye[3], g_aim_fwd[3];
static int g_aim_on;
/* the camera node's, the player spread's axis: its world row 2 as
 * the last frame's camera update left it (eagl_chars_set_camera_node) */
static float g_aim_up[3] = { 0, 0, 1 };
void eagl_chars_set_camera_node(const float M[16]) {
    g_aim_up[0] = M[8];
    g_aim_up[1] = M[9];
    g_aim_up[2] = M[10];
}
static float g_cam_feet[3];
static float g_pl_yaw; /* (below: the player's yaw frame) */
static void pl_node_frame(float R[3][3]);
static void proj_sound_at_player(int mat, int proj, const float pos[3], int player);

/* ------------------------------------------------------------------ the player's weapons: inventory, gun logic, the
 * weapon objects' events (types and slots above, with the viewmodel) */
static int g_fire_flag; /* the player's +0x240 bit 22 (0x400000): fire held this step */
static EaglParts *g_parts;
/* the player's inventory: ammunition per bullet type (map; the original owned, count, set,
 * add) */
static struct {
    uint32_t type;
    int n;
} g_inv[16];
static int g_ninv;
/* GERA: the debug menu's switches (eagl_chars_debug_set) */
static struct {
    int god, ammo, freeze;
} g_dbg;
static int inv_find(uint32_t t) {
    for (int i = 0; i < g_ninv; i++)
        if (g_inv[i].type == t) return i;
    return -1;
}
static int inv_owned(uint32_t t) {
    return inv_find(t) >= 0;
}
static int inv_count(uint32_t t) {
    int i = inv_find(t);
    return i < 0 ? 0 : g_inv[i].n;
}
static void inv_set(uint32_t t, int n) {
    int i = inv_find(t);
    if (i < 0 && g_ninv < 16) {
        i = g_ninv++;
        g_inv[i].type = t;
    }
    if (i >= 0) g_inv[i].n = n;
}
static int inv_add(uint32_t t, int d, int max, int nocap) {
    int n = inv_count(t);
    if (!nocap && max < n + d) d = max - n;
    inv_set(t, n + d);
    return inv_count(t);
}
#define LOG_ONCE(...)                                                                                                  \
    do {                                                                                                               \
        static int once_;                                                                                              \
        if (!once_) {                                                                                                  \
            once_ = 1;                                                                                                 \
            fpv_log(__VA_ARGS__);                                                                                      \
        }                                                                                                              \
    } while (0)

/* the fire sounds: "WpnFire_<PC|NPC>_<name>" (+0x34 the player's, name, 65 entries),
 * "_LP" for a loop (+0x4c), "_END" for its tail (+0x4d), "_Zone<n>" for the sound system's zone (+0x80bc, never
 * written: 0). Three instance lists with limits (single player, one player: NPC 6, PC 6, PC loops 2); a full list stops
 * its oldest sound first. The player's sounds are not positional (+4 / +0x20 / +0x24 0).
 */
static const char *const FIRE_SND[65] = { "NPC_Model_14",
                                          "Spec9",
                                          "NPC_Colt_45",
                                          "Welrod",
                                          "NPC_Welrod",
                                          "NPC_Luger",
                                          "NPC_Arisaka_38",
                                          "Springfield",
                                          "NPC_Springfield",
                                          "M1_Garand",
                                          "NPC_M1_Garand",
                                          "NPC_Lee_Enfield",
                                          "Shotgun",
                                          "NPC_Shotgun",
                                          "Thompson",
                                          "NPC_Thompson",
                                          "NPC_Sten",
                                          "Sten_Silenced",
                                          "NPC_Sten_Silenced",
                                          "Model_11",
                                          "NPC_Model_11",
                                          "Model_99",
                                          "NPC_Model_99",
                                          "BAR",
                                          "NPC_BAR",
                                          "Model_99_Gren",
                                          "NPC_Model_99_Gren",
                                          "Mk2_Frag_Gren",
                                          "NPC_Mk2_Frag_Gren",
                                          "NPC_Mortar",
                                          "PTBoat_MG",
                                          "WC_MMG",
                                          "Model_11_MG",
                                          "Lewis_MG",
                                          "Howitzer",
                                          "AA_Gun",
                                          "Bazooka",
                                          "Mortar",
                                          "NPC_Model_11_MG",
                                          "NPC_PTBoat_MG",
                                          "NPC_WC_MMG",
                                          "NPC_Lewis_MG",
                                          "NPC_Howitzer",
                                          "NPC_AA_Gun",
                                          "NPC_Bazooka",
                                          "Jap_plane_MG",
                                          "Knife",
                                          "Shovel",
                                          "TankTurret",
                                          "P90",
                                          "DesEagle",
                                          "Rocket",
                                          "ASSRifle",
                                          "SniperRifle",
                                          "GoldGun",
                                          "Shotgun",
                                          "ViperInjector",
                                          "Walther",
                                          "Detonator",
                                          "OMEN",
                                          "RailGun",
                                          "OverCharger",
                                          "SabatogeCharge",
                                          "MiniGun",
                                          "GrenadeHE" };
static struct {
    uint32_t h[16];
    int n;
} g_fsl[3]; /* NPC, PC, PC loops */
static uint32_t wpn_fire_sound(int id, int pc, int lp, int end, const float *pos) {
    static const int LIMIT[3] = { 6, 6, 2 };
    int zone = 0;
    if (id < 0 || 65 <= id || 99 < zone) return 0;
    int li = !pc ? 0 : !lp ? 1 : 2;
    if (g_fsl[li].n == LIMIT[li]) { /* the oldest is stopped and dropped */
        if (g_snd_stop) g_snd_stop(g_fsl[li].h[0]);
        memmove(g_fsl[li].h, g_fsl[li].h + 1, (size_t)(--g_fsl[li].n) * 4);
    }
    char name[96];
    snprintf(name, sizeof(name), "WpnFire_%s_%s%s%s", pc ? "PC" : "NPC", FIRE_SND[id], lp ? "_LP" : "",
             end ? "_END" : "");
    if (zone > 0) {
        size_t k = strlen(name);
        snprintf(name + k, sizeof(name) - k, "_Zone%d", zone);
    }
    uint32_t h = g_snd_play ? g_snd_play(eagl_crc32(name), pos) : 0; /* (a missing zone alias falls back: zone 0) */
    fpv_log("fire sound %s%s", name, h ? "" : " (not played)");
    if (!h) return 0;
    g_fsl[li].h[g_fsl[li].n++] = h;
    return h;
}
#define OWNER_PLAYER EAGL_OWNER_PLAYER         /* the player's node as an owner id (soldiers: their index) */
#define OWNER_OBJ    200000                    /* a placed object (a vehicle composite) as an owner: + its index */
static struct EaglAgent *(*g_obj_ai)(int obj); /* a composite's vehicle AI, NULL none */
void eagl_chars_set_object_ai(struct EaglAgent *(*fn)(int obj)) {
    g_obj_ai = fn;
}
/* the AI of a GERA owner id: the player's, a soldier's; NULL for objects and vehicles (their
 * answers 0) */
static EaglAgent *owner_ai(int owner) {
    if (owner == OWNER_PLAYER) return g_pl_ag_on ? &g_pl_ag : NULL;
    if (owner >= 0 && owner < g_nsol) return g_sol[owner].ag;
    if (owner >= OWNER_OBJ && g_obj_ai) return g_obj_ai(owner - OWNER_OBJ); /* a vehicle's AI; a turret's: none */
    return NULL;
}
void eagl_chars_noise(int owner, const float pos[3], int type, float radius) {
    eagl_hear_noise(owner_ai(owner), pos, type, radius);
}
static float g_pl_disp[3]; /* node: translation - previous */
/* a fire sound's stop: the original takes the handle out of whichever instance list holds it (NPC, PC
 * PC loops); only then is it stopped (every voice of the instance) */
static void wpn_sound_stop(uint32_t h) {
    for (int li = 0; li < 3; li++)
        for (int i = 0; i < g_fsl[li].n; i++)
            if (g_fsl[li].h[i] == h) {
                memmove(g_fsl[li].h + i, g_fsl[li].h + i + 1, (size_t)(g_fsl[li].n - i - 1) * 4);
                g_fsl[li].n--;
                if (g_snd_stop) g_snd_stop(h);
                return;
            }
}
/* a looping weapon without its loop sound starts it with the next shot */
static void gl_want_loop(PW *w) {
    if (!w->gl.loop && w->gl.t.sound_loop) w->gl.start_loop = 1;
}
/* stop the loop sound and play its tail */
static void gl_stop_loop(PW *w) {
    if (!w || !w->gl.loop) return;
    wpn_sound_stop(w->gl.loop);
    w->gl.loop = 0;
    wpn_fire_sound(w->gl.t.sound_id, 1, 0, 1, NULL);
}
/* start the loop sound (a running one is stopped first) */
static void gl_start_loop(PW *w) {
    if (w->gl.loop) gl_stop_loop(w);
    w->gl.loop = wpn_fire_sound(w->gl.t.sound_id, 1, 1, 0, NULL);
}
/* the fire request */
static void gl_request(PW *w, int mode, float damage, float p4) {
    w->gl.damage = damage;
    w->gl.mode = mode;
    (void)p4; /* +0x208 is only written for a value other than -1 */
}
/* the clip and the rounds taken */
static void gl_set_clip(PW *w, int clip, int taken) {
    w->gl.clip = (int16_t)clip;
    w->gl.loaded = (int16_t)taken;
}
/* the clip is refilled from the owner's inventory */
static void gl_refill(PW *w) {
    GunLogic *g = &w->gl;
    const WpnTuning *t = &g->t;
    g->flags &= ~1;
    g->refilled = 1;
    if (inv_owned(t->bullet_type)) { /* the owner's inventory: the player's */
        int n = t->clip_size - g->clip, r = inv_count(t->bullet_type);
        if (r < n) n = r;
        if (!t->unlimited) inv_add(t->bullet_type, -n, t->max_ammo, 1); /* (the cheat also skips it) */
        g->loaded = (int16_t)n;
    }
    if (g->flags & 8) {
        g->clip = t->clip_size;
        return;
    }
    if (g->loaded + g->clip < t->clip_size) {
        g->clip = (int16_t)(g->clip + g->loaded);
        g->loaded = 0;
        return;
    }
    g->loaded = (int16_t)(g->loaded - t->clip_size + g->clip);
    g->clip = t->clip_size;
}
/* +0x2a8 is linked weakly (+0x294): it reads 0 once the projectile is gone */
static int thrown_alive(int id) {
    for (int i = 0; id && i < eagl_thrown_count(); i++) {
        const EaglThrown *o = eagl_thrown_get(i);
        if (o && o->on && o->id == id) return 1;
    }
    return 0;
}
static int gl_deployed(PW *w) {
    if (w->gl.deployed && !thrown_alive(w->gl.deployed)) w->gl.deployed = 0;
    return w->gl.deployed;
}
/* an active detonator (Detonator type with its last projectile, the charge, still out) */
static int wpn_active_det(PW *w) {
    return w && w->gl.t.type == WT_DETONATOR && gl_deployed(w);
}
/* one shot. Owner: the player. NumberFired (+ the extra) projectiles are spawned from
 * the muzzle (+0x220) along the camera's aim with the spread, at MuzzleSpeed x +0x264 (1; a tuning without
 * ProjectileBullet adds |the owner's|, this step's displacement: is never set), with the damage
 * (+0x1fc) and the layer (+0x200, 0, or 0x1f with +0x240 bit 7). ProjectileBullet 0 spawns a thrown projectile
 * (eagl_thrown.c), otherwise a bullet. A failed spawn returns. Each spawned projectile becomes
 * +0x2a8 (a detonator's charge). Per projectile the player's branch sends telegram 0x1c to its FirstPersonViewScript,
 * which has no handler for it (see pl_spread_dir). Then the clip, the sound (the player's: first the loop if one is
 * due), the AI noise (Loudness, 10) and, the owner being the player, the cooldown. */
/* the gun's: the weapon's CRC (its PLAYERWEAPON ObjectName), which the projectiles
 * carry (a bullet's damage telegram [0x14] by its gun, a thrown object's +0x1ac) and the stats key on */
static uint32_t gun_otype(const PW *w) {
    return w->def ? w->def->otype : w->gl.t.type;
}
/* FireOneShot's player branch, per projectile: the shot's direction off the aim +0x210.
 *  - axis: the player's camera node ((player +0x1e0, the camera made for it), its = world row 2 at +0x90: the camera's
 * up, the shake included (applies it to
 *    +0x70 in place)); with no camera, the player's (M160 x the node) row 2. The camera is attached
 *    to the player node (mode 3, M160 by pointer) after the arms, whose subtree holds
 * the weapons and their gun logics, so in pass 2 the gun fires before the camera re-places itself: the axis is the last
 *    frame's camera world (eagl_chars_set_camera_node). Not normalised, not made
 *    perpendicular to +0x210 (the NPC branch builds its perpendicular; easy aim's guided +0x210 is off the camera's
 *    forward, so its cone is a little narrower than the bound, as in the original).
 *  - bound = + +0x28c (written only by the gun logic's constructor: 0). The
 *    game-type-4 override (|+0x28c| >: the player +0xe0's +0x184) therefore never applies.
 *  - a; M; roll; +0x210 normalised in place (x87
 * length x^2 + y^2 + z^2, SSE 1 / l); M = M x; out = +0x210 x M (row
 * vector, the instructions' sums). Then owner (telegram 0x1c to the
 * FirstPersonViewScript, player +0x2ac; none of its states' tables, the start-up filled entries included, has 0x1c: no
 * effect) and out normalised (x87 z^2 + y^2 + x^2). Unlike the NPC branch, the player's runs whatever ProjectileBullet
 * is (thrown weapons get it too). */
static float rand_float(float lo, float hi);
__attribute__((optimize("fp-contract=off"))) static void pl_rot(float R[16], const float a[3],
                                                                float t) { /* (row vectors) */
    int32_t q = (int32_t)(t * 2670176.75f);                                /* x, truncated as on the x86 */
    /* sin / cos of the int x (53-bit) */
    double qa = (double)q * 3.7450703871400037e-07;
    float sn = (float)sin(qa), c = (float)cos(qa), k = 1.0f - c;
    float x = a[0], y = a[1], z = a[2], yx = y * x * k, zy = z * y * k, zx = z * x * k;
    float M[16] = { x * x * k + c,
                    z * sn + yx,
                    zx - y * sn,
                    0,
                    yx - z * sn,
                    y * y * k + c,
                    x * sn + zy,
                    0,
                    y * sn + zx,
                    zy - x * sn,
                    z * z * k + c,
                    0,
                    0,
                    0,
                    0,
                    1 };
    memcpy(R, M, 64);
}
__attribute__((optimize("fp-contract=off"))) static void
pl_mul(const float a[16], const float b[16], float o[16]) { /* 3 x 3, each sum in its order */
    o[0] = ((a[0] * b[0] + b[8] * a[2]) + a[1] * b[4]) + a[3] * b[12];
    o[1] = ((b[9] * a[2] + a[0] * b[1]) + a[1] * b[5]) + b[13] * a[3];
    o[2] = ((a[0] * b[2] + b[10] * a[2]) + a[1] * b[6]) + b[14] * a[3];
    o[4] = ((a[5] * b[4] + b[8] * a[6]) + a[7] * b[12]) + a[4] * b[0];
    o[5] = ((a[4] * b[1] + b[5] * a[5]) + b[9] * a[6]) + b[13] * a[7];
    o[6] = ((a[5] * b[6] + b[10] * a[6]) + b[14] * a[7]) + a[4] * b[2];
    o[8] = ((a[9] * b[4] + b[8] * a[10]) + a[11] * b[12]) + a[8] * b[0];
    o[9] = ((a[8] * b[1] + b[5] * a[9]) + b[13] * a[11]) + b[9] * a[10];
    o[10] = ((a[9] * b[6] + b[14] * a[11]) + b[10] * a[10]) + a[8] * b[2];
}
__attribute__((optimize("fp-contract=off"))) static void pl_spread_dir(GunLogic *g, float out[3]) {
    float bound = g->spread + 0.0f; /* +0x2b0 + +0x28c */
    float a = rand_float(bound, 0.0f - bound);
    float M[16], R[16], O[16];
    pl_rot(M, g_aim_up, a);
    float roll = rand_float(0.0f, 6.2831855f); /* 0x40c90fdb */
    float *d = g->dir;
    float l = (float)sqrt(((double)d[0] * d[0] + (double)d[1] * d[1]) + (double)d[2] * d[2]);
    if (l != 0.0f) {
        float k = 1.0f / l;
        d[0] *= k;
        d[1] *= k;
        d[2] *= k;
    }
    pl_rot(R, d, roll);
    pl_mul(M, R, O);                                    /* M = M x R */
    out[0] = (d[0] * O[0] + O[8] * d[2]) + O[4] * d[1];
    out[1] = (O[9] * d[2] + O[5] * d[1]) + O[1] * d[0];
    out[2] = (O[10] * d[2] + O[6] * d[1]) + O[2] * d[0];
    float m = (float)sqrt(((double)out[2] * out[2] + (double)out[1] * out[1]) + (double)out[0] * out[0]);
    if (m != 0.0f) {
        float k = 1.0f / m;
        out[0] *= k;
        out[1] *= k;
        out[2] *= k;
    }
}
static void gl_fire_one(PW *w) {
    GunLogic *g = &w->gl;
    const WpnTuning *t = &g->t;
    if (!g->enabled) return;
    /* the player is a network replica (game object +0 = 2 host / 3 joined client, set, and its +0x11fc net object owned
     * by another machine); 0 offline, so always 0 in the campaign.
     * With it set, would spawn the first MuzzleParticles here;
     * offline it never does */
    int mounted = 0;
    g->mounted = (uint8_t)mounted;
    /* per projectile from the muzzle +0x220 along the aim +0x210, both set by the weapon's update
     * from the owner's aim object: +0x220 = its translation + (0, 0, FirePointZOffset),
     * +0x210 = its row 1; easy aim's post-physics pass then gives a hand's AbleToUseEasyAim
     * weapon its guided direction before this update fires. GERA's aim object is the camera. Each projectile
     * leaves along +0x210 turned by the spread (pl_spread_dir). */
    float muz[3] = { g_aim_eye[0], g_aim_eye[1], g_aim_eye[2] + t->fire_z };
    float sp = t->muzzle_speed * 1.0f;
    if (!t->projectile)
        sp += sqrtf(g_pl_disp[0] * g_pl_disp[0] + g_pl_disp[1] * g_pl_disp[1] + g_pl_disp[2] * g_pl_disp[2]);
    uint32_t layer = (g->flags & 0x80) ? 0x1fu : gun_layer(2, t->projectile); /* the player's: 2 */
    LOG_ONCE("fire: projectiles from the camera + FirePointZOffset along the gun logic's +0x210 with the spread");
    for (int i = 0; i < t->number_fired + g->extra; i++) {
        float d[3];
        pl_spread_dir(g, d);
        if (t->projectile) {
            g_bl_last = NULL;
            if (!bullet_spawn(t->bullet_type, muz, d, sp, layer, 1, NULL, gun_otype(w))) return;
            impact_rate(g_bl_last, &g->acc_t, g->spread + 0.0f, t); /* (the bound: +0x2b0 + +0x28c, 0) */
            g->deployed = 0; /* (+0x2a8 = the bullet: only a detonator's is ever read) */
        } else {
            int id = eagl_thrown_spawn(t->bullet_type, muz, d, sp, layer, g->damage, OWNER_PLAYER, gun_otype(w));
            if (!id) return;
            g->deployed = id;
            /* (the muzzle-locator offset is drawn only in another player's view: nothing in single player) */
        }
    }
    g->clip = (int16_t)(g->clip - t->dec_clip); /* unless the cheat */
    g->flags |= 2;
    if (t->projectile) g->flags |= 0x60; /* per projectile: the muzzle flash for the weapon's update */
    if (!g->mounted) {                   /* the player's (+0x34 1) */
        if (g->start_loop) {
            gl_start_loop(w);
            g->start_loop = 0;
        }
    }
    wpn_fire_sound(t->sound_id, 1, 0, 0, NULL);
    eagl_chars_noise(OWNER_PLAYER, g_cam_feet, EAGL_NOISE_SHOT, t->loudness);
    g->cooldown += (float)t->fire_rate;
    g->shots++;
    fpv_log("%s shot %d: clip %d, inventory %d, cooldown %.0f", w == g_slot.l ? "left" : "right", g->shots, g->clip,
            inv_count(t->bullet_type), g->cooldown);
}
/* (dt in v-blanks; nofire: param_3) */
static void gl_step(PW *w, float dt, int nofire) {
    GunLogic *g = &w->gl;
    g->flags &= ~2;
    g->updated = 1;
    g->acc_t -= dt;
    switch (g->mode) {
        case 0: LOG_ONCE("gun logic mode 0 (NPC bursts) not ported"); break;
        case 1:
            g->burst_t = 0;
            g->burst_n = 0;
            g->cooldown -= dt;
            if (g->cooldown < 0.0f) g->cooldown = 0;
            break;
        case 2:
            g->mode = 1;
            if (!nofire) gl_fire_one(w);
            break;
        case 3:
            g->mode = 1;
            if (!nofire) {
                gl_fire_one(w);
                g->flags |= 2;
            }
            if (g->clip < 1 && !nofire) { /* the owner gets 0x20, then the refill */
                LOG_ONCE("gun logic mode 3: telegram 0x20 / not ported");
                gl_refill(w);
            }
            break;
    }
    g->flags &= ~4;
    /* flag 0x20 (the projectiles' 0x60) is taken by the weapon's update (wpn_muzzle); the gun logic's own
     * muzzle timer (+0x24c / +0x244 / +0x248) serves NPC weapons: not ported */
}
static void gl_update(PW *w, float dt) { /* (first: the object's placement) */
    if (!w || !w->gl.ok) return;
    if (!w->gl.updated) gl_step(w, dt, 0);
    w->gl.updated = 0;
}
/* a weapon's attach point on the arms: the right hand's JO_object_R (+0x5e0), the left's JO_object_L (+0x620)
 * a weapon in neither hand hangs nowhere (not drawn) */
static int pw_joint(const PW *w) {
    if (!w || !g_arms.ok) return -1;
    if (w == g_slot.r) return eagl_skel_find(&g_arms.skel, "JO_object_R");
    if (w == g_slot.l) return eagl_skel_find(&g_arms.skel, "JO_object_L");
    return -1;
}
/* the weapon object's world matrix (its skeleton root = its attach joint's world) */
static int pw_world(const PW *w, float GM[16]) {
    int jo = pw_joint(w);
    if (jo < 0) return 0;
    const float *A = g_arms.Wm[jo];
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
            GM[4 * r + c] = A[4 * r] * g_vm_M[c] + A[4 * r + 1] * g_vm_M[4 + c] + A[4 * r + 2] * g_vm_M[8 + c] +
                            A[4 * r + 3] * g_vm_M[12 + c];
    return 1;
}
/* a first-person muzzle effect: the system attached (mode 3) to its weapon's JO_Fire_emit, drawn after the
 * viewmodel (bucket 0x20), seen only from the owner's camera */
static int muz_parent(void *ctx, float M[16]) {
    PW *w = ctx;
    if (!g_vm_ok || !w || !w->on || !w->def || w->def->muz_joint < 0) return 0;
    float GM[16];
    if (!pw_world(w, GM)) return 0;
    const float *J = w->v.Wm[w->def->muz_joint];
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
            M[4 * r + c] =
                J[4 * r] * GM[c] + J[4 * r + 1] * GM[4 + c] + J[4 * r + 2] * GM[8 + c] + J[4 * r + 3] * GM[12 + c];
    return 1;
}
static void muz_spawn(PW *w, uint32_t type) {
    int h = g_parts ? eagl_parts_create(g_parts, type, 1) : -1;
    if (h >= 0) {
        eagl_parts_attach(g_parts, h, muz_parent, w);
        av_muzzle(w, type);
    }
}
/* (the weapon's update, after its animation) */
static void wpn_muzzle(PW *w) {
    if (!w || !w->def) return;
    if (w->def->muz_joint >= 0) { /* +0x440 bit 0: JO_Fire_emit / JO_Fire; not hidden (+0x3c2) */
        if (w->gl.flags & 0x20) {
            w->muz_pending = 1;
            w->gl.flags &= ~0x20;
        }
    }
    if (!w->gl.ok || w->def->muz_joint < 0) return;
    if (w->muz_pending) {
        if (!w->def->muz_delayed)
            for (int i = 0; i < w->def->nmuz; i++) muz_spawn(w, w->def->muz[i]);
        if (w->def->nmuz)
            fpv_log("muzzle flash: %d particle systems%s", w->def->nmuz, w->def->muz_delayed ? " (delayed: none)" : "");
        /* the lights (+0x18): a pooled light per MuzzleLight (the player's set of 2), attached in
         * mode 3 (+0xb4 = 3) to the gun's muzzle joint: it follows the muzzle while it lasts. MuzzleMeshs
         * (+0xc) are never shown. */
        float M[16];
        if (g_lights && w->def->muz_light && muz_parent(w, M)) {
            int h = eagl_lights_spawn(g_lights, EAGL_LIGHT_PLAYER_MUZZLE, w->def->muz_light, &M[12]);
            if (h >= 0) w->muz_lh = h;
        }
    }
    w->muz_pending = 0;
    if (w->muz_lh && g_lights) {
        float M[16];
        if (muz_parent(w, M)) eagl_lights_set_pos(g_lights, w->muz_lh, &M[12]);
    }
}
void eagl_chars_set_particles(EaglParts *P) {
    g_parts = P;
    eagl_parts_set_irr(P, &g_irrv);
}
const EaglIrr *eagl_chars_irr(void) {
    return &g_irrv;
}
void eagl_chars_set_lights(EaglLights *L) {
    g_lights = L;
}
void eagl_chars_set_irr_amb(int on, const float rgb[3], float near_, float far_) {
    g_amb_on = on;
    memcpy(g_amb_rgb, rgb, 12);
    g_amb_near = near_;
    g_amb_far = far_;
}
/* the character draw's extra light: with EnableIrradianceAmbience, a character farther than
 * IrradAmb_Near from the camera gets t x IrradAmb_Color added to L0, t = (d - Near) / (Far - Near) up to 1 */
static void irr_amb(float irr[10][4], const float p[3], const float eye[3]) {
    if (!g_amb_on) return;
    float d2 = (float)((((double)p[0] - eye[0]) * ((double)p[0] - eye[0]) +
                        ((double)p[1] - eye[1]) * ((double)p[1] - eye[1])) +
                       ((double)p[2] - eye[2]) * ((double)p[2] - eye[2]));
    float span = g_amb_far - g_amb_near;
    if (!((double)d2 > (double)g_amb_near * g_amb_near) || !(span > 0.0f)) return;
    float t = (float)((sqrt((double)d2) - g_amb_near) / span);
    if (!(t <= 1.0f)) t = 1.0f;
    irr[0][0] += t * g_amb_rgb[0];
    irr[0][1] += t * g_amb_rgb[1];
    irr[0][2] += t * g_amb_rgb[2];
} /* Irradiance systems lit by the volumes */
/* ------------------------------------------------------------------ shell casings (trace)
 * The gun's event c803 -> telegram 0xcf ->: each ShellMesh of the PLAYERWEAPON (+0x430 / +0x434) ->.
 * A shell is a STATICOBJECT of ClassType 4, EA's "thrown object" class (update, post-update), pooled in
 * CGameObjectFactory
 * (LEVELSPECIFICDATA ThrownObjectPoolSize, no recycling: threshold 0). Every campaign level has the same six ClassType
 * 4 definitions and only shells use them: dEagle_shellCasing (lifeTimer 30, momentumScale 0.4) and P90_shellCasing (30,
 * 0.1) are the ones weapons name.
 * It has no Havok body or phantom and nothing in the executable runs a collision query for it, so its contact callback
 * (normals, the bounce sound by the .cdb material), its response and its bullet reaction never run: a shell falls under
 * gravity through everything for lifeTimer v-blanks (0.5 s) and is killed (out of the world, then the
 * destructor queue releases its pool slot). It does not spin (the quaternion +0x210 that
 * writes is never read): its matrix keeps the gun's rotation. */
static float rand_float(float lo, float hi);
typedef struct {
    uint32_t type;
    int life, recyc, unlit;
    char mesh[64];
} ShellDef; /* unlit: DisableLighting */ /* lifeTimer, bIsRecycleable */
static ShellDef g_shd[16];
static int g_nshd;
typedef struct {
    int on, dying, fresh, def;
    uint32_t id; /* (GERA: its proximity entity's key) */
    /* +0x70 the object's matrix (the render node's +0x20 after each post-update) */
    float M[16];
    /* +0x120 velocity (units per v-blank), +0x1e0 last step's, +0x110 last position */
    float v[3], vprev[3], prev[3];
    float life; /* +0x1d0 (v-blanks) */
    /* +0x22c: -1 from the init; 0 would stop the timer and gravity (never set) */
    int state;
    /* +0x228: 1 gravity, 2 on the ground, 4 hit, 8 recyclable, 0x10 frozen, 0x20 killed */
    uint8_t flags;
    EaglIrrSampler irr; /* its node's sampler */
} Shell;
static Shell g_sh[64];
static int g_nsh, g_sh_cap, g_sh_used, g_sh_spawned, g_sh_refused;
/* the level's definitions and the pool */
static void shells_level(const Lfc *l) {
    uint32_t n = rd32(l->d + 8), tab = rd32(l->d + 12), cso = eagl_crc32("STATICOBJECT");
    g_nshd = 0;
    for (uint32_t i = 0; i < n && g_nshd < 16; i++) {
        /* flag 4 */
        if (rd32(l->d + tab + 12 * i) != cso || lfc_int(l, (int)i, "ClassType", 0) != 4) continue;
        ShellDef *d = &g_shd[g_nshd++];
        d->type = (uint32_t)lfc_int(l, (int)i, "ObjectType", 0);
        d->life = lfc_int(l, (int)i, "lifeTimer", 0);
        d->recyc = lfc_int(l, (int)i, "bIsRecycleable", 0);
        d->unlit = lfc_int(l, (int)i, "DisableLighting", 0) != 0;
        const char *m = lfc_str(l, (int)i, "Mesh", 0);
        snprintf(d->mesh, sizeof(d->mesh), "%s", m ? m : "");
    }
    int ls = lfc_find(l, eagl_crc32("LEVELSPECIFICDATA"), 0);
    g_sh_cap = ls >= 0 ? lfc_int(l, ls, "ThrownObjectPoolSize", 0) : 0;
    if (g_sh_cap > (int)(sizeof(g_sh) / sizeof(g_sh[0]))) {
        logf_("shells: ThrownObjectPoolSize %d, GERA keeps %d", g_sh_cap, (int)(sizeof(g_sh) / sizeof(g_sh[0])));
        g_sh_cap = (int)(sizeof(g_sh) / sizeof(g_sh[0]));
    }
    memset(g_sh, 0, sizeof(g_sh));
    g_nsh = g_sh_used = g_sh_spawned = g_sh_refused = 0;
    logf_("shells: %d thrown-object definitions, pool %d (ThrownObjectPoolSize)", g_nshd, g_sh_cap);
    for (int i = 0; i < g_nshd; i++)
        logf_("  shell def %08x: %s, lifeTimer %d%s", (unsigned)g_shd[i].type,
              g_shd[i].mesh[0] ? g_shd[i].mesh : "(no mesh)", g_shd[i].life, g_shd[i].recyc ? ", recyclable" : "");
}
/* R = Rot(axis, a) x R, translation kept; Rot: the angle in 2^24ths of a turn
 * (a x 2^24 / 2pi truncated), sin / cos from the x87 */
static void shell_rot(float R[16], float x, float y, float z, float a) {
    int32_t fx = (int32_t)(a * 2670176.75f);
    long double ang = (long double)fx * 3.7450703871400037e-07L;
    float s = (float)sinl(ang), c = (float)cosl(ang), t = 1.0f - c;
    float m[9], yx = y * x * t, zy = z * y * t, zx = z * x * t;
    m[0] = x * x * t + c;
    m[1] = z * s + yx;
    m[2] = zx - y * s;
    m[3] = yx - z * s;
    m[4] = y * y * t + c;
    m[5] = x * s + zy;
    m[6] = y * s + zx;
    m[7] = zy - x * s;
    m[8] = z * z * t + c;
    float o[9];
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 3; k++) /* row x column */
            o[3 * r + k] = m[3 * r] * R[k] + m[3 * r + 2] * R[8 + k] + m[3 * r + 1] * R[4 + k];
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 3; k++) R[4 * r + k] = o[3 * r + k];
}
/* the step's motion, semi-implicit: gravity (-9.8 / 59.94^2 per v-blank^2) */
static void shell_update(Shell *s, float dt) {
    memcpy(s->prev, &s->M[12], 12);
    memcpy(s->vprev, s->v, 12);
    /* +0x224, the pending bounce sound, is only set by the contact callback: never */
    if (s->life > 0.0f && s->state != 0) {
        s->life -= dt;
        if (s->life < 0.0f) s->life = 0.0f;
    }
    if (!(s->flags & 0x10)) {
        if ((s->flags & 1) && s->state != 0) s->v[2] = dt * -0.0027276750188320875f + s->vprev[2];
        for (int k = 0; k < 3; k++) s->M[12 + k] = s->prev[k] + s->v[k] * dt;
    }
}
/* one shell of type `type` at the weapon's JO_Shell_emit */
static void shell_spawn(PW *w, uint32_t type) {
    /* not in co-op (the game object's +0x23c = 5) and with (1, never written): always in the campaign */
    if (!w || !w->def || w->def->shell_joint < 0) return; /* < 0 */
    float W[16];                                          /* the weapon's world matrix (+0x70) */
    if (!pw_world(w, W)) return;
    /* only with at least 4 free slots in the pool (max - allocated), then */
    if (g_sh_cap - g_sh_used < 4) {
        if (!g_sh_refused++)
            fpv_log("shells: the thrown-object pool is full (%d of %d): no shell", g_sh_used, g_sh_cap);
        return;
    }
    int di = -1;
    for (int i = 0; i < g_nshd; i++)
        if (g_shd[i].type == type) {
            di = i;
            break;
        }
    if (di < 0) { /* would warn and make a CRATE: no level's data asks for an unknown shell */
        LOG_ONCE(
            "shells: ShellMesh type not among the level's ClassType 4 definitions (would default to CRATE): skipped");
        return;
    }
    /* such a definition would go to the other pool: none exists */
    if (!g_shd[di].recyc) {
        LOG_ONCE("shells: a non-recyclable shell definition: not ported");
        return;
    }
    Shell *s = NULL;
    for (int i = 0; i < (int)(sizeof(g_sh) / sizeof(g_sh[0])); i++)
        if (!g_sh[i].on) {
            s = &g_sh[i];
            break;
        }
    if (!s) return;
    memset(s, 0, sizeof(*s));
    s->on = 1;
    s->def = di;
    s->fresh = 1;
    eagl_irr_reset(&s->irr);
    if (s - g_sh >= g_nsh) g_nsh = (int)(s - g_sh) + 1;
    g_sh_used++;
    g_sh_spawned++;
    s->id = (uint32_t)g_sh_spawned;
    /* lifeTimer as a float, velocities 0, flags gravity | recyclable, state -1 (+0x22c), then
     * (+0x130: no Havok parts to pass it to) */
    s->life = (float)g_shd[di].life;
    s->flags = 1 | 8;
    s->state = -1;
    /* the velocity: ShellX/Y/ZVel (+0x490..) through R = Rz(-rz) Ry(-ry) Rx(-rx), each angle in that
     * order (ShellX/Y/ZRotMin +0x4a0.., Max +0x4b0..; radians), then the weapon's rotation, plus 0.5 x the
     * player's (this step's displacement) */
    const float *V = w->def->shell_vel;
    float R[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    shell_rot(R, 1, 0, 0, 0.0f - rand_float(w->def->shell_rmin[0], w->def->shell_rmax[0]));
    shell_rot(R, 0, 1, 0, 0.0f - rand_float(w->def->shell_rmin[1], w->def->shell_rmax[1]));
    shell_rot(R, 0, 0, 1, 0.0f - rand_float(w->def->shell_rmin[2], w->def->shell_rmax[2]));
    float r0 = (R[8] * V[2] + R[4] * V[1]) + R[0] * V[0];
    float r1 = (R[9] * V[2] + R[5] * V[1]) + R[1] * V[0];
    float r2 = (R[10] * V[2] + R[6] * V[1]) + R[2] * V[0];
    for (int k = 0; k < 3; k++) s->v[k] = 0.5f * g_pl_disp[k] + ((W[8 + k] * r2 + W[4 + k] * r1) + W[k] * r0);
    memcpy(s->vprev, s->v, 12); /* +0x120 and +0x1e0 */
    /* the matrix: the weapon's, translated to JO_Shell_emit's translation in the world
     */
    const float *J = &w->v.Wm[w->def->shell_joint][12];
    memcpy(s->M, W, 64);
    for (int k = 0; k < 3; k++) s->M[12 + k] = ((W[8 + k] * J[2] + W[4 + k] * J[1]) + W[k] * J[0]) + W[12 + k];
    /* (the quaternion +0x210 of W x R is written and never read; the original gives the render node the offset to the
     * gun
     * logic's locator e6e804d5 for other viewports than the owner's: one view in the campaign) */
    shell_update(s, 1.0f); /* at once */
    if (g_sh_spawned <= 3 || (g_sh_spawned % 50) == 0)
        fpv_log("shell %d (%s) at (%.3f %.3f %.3f) v (%.4f %.4f %.4f) per v-blank, pool %d of %d", g_sh_spawned,
                g_shd[di].mesh, s->M[12], s->M[13], s->M[14], s->v[0], s->v[1], s->v[2], g_sh_used, g_sh_cap);
}
/* the world update's passes for the shells: the destructor queue releases last step's dead, the
 * objects' updates (a shell made this step is still a pending add: none), then after the Havok steps the
 * post-updates (alive while lifeTimer > 0, else: out of the world) */
static void shells_pre(float vb) {
    for (int i = 0; i < g_nsh; i++) {
        Shell *s = &g_sh[i];
        if (!s->on) continue;
        if (s->dying) {
            s->on = 0;
            g_sh_used--;
            continue;
        }
        if (s->fresh) continue;
        shell_update(s, vb);
    }
}
static void shells_post(void) {
    for (int i = 0; i < g_nsh; i++) {
        Shell *s = &g_sh[i];
        if (!s->on || s->dying) continue;
        s->fresh = 0;
        if (s->flags & 0x10) continue;
        if (s->life > 0.0f) {
            memcpy(s->prev, &s->M[12], 12);
            memcpy(s->vprev, s->v, 12);
            s->flags = (uint8_t)((s->flags & 2 ? s->flags & ~1 : s->flags | 1) & 0xf9);
        } else {
            s->dying = 1;
            s->flags |= 0x20;
        }
    }
}
/* the weapon's telegram handler for its animation events */
static void wpn_msg(PW *w, int id, uint32_t value) {
    GunLogic *g = &w->gl;
    switch (id) {
        case 0xce: /* event c804: the shot */
            if (!wpn_active_det(w)) {
                if (g->clip != 0) {
                    gl_request(w, 2, 127.0f, -1.0f);
                    return;
                }
                if (w->dryfired && g->loaded != 0) {
                    w->dryfired = 0;
                    return;
                }
                return;
            }
            /* a deployed detonator: its charge is set off and the cooldown += FireRate */
            eagl_thrown_detonate(g->deployed);
            g->cooldown += (float)g->t.fire_rate;
            fpv_log("detonator: charge %d set off", g->deployed);
            return;
        /* event c806 */
        case 0xd1:
            gl_refill(w);
            fpv_log("refill: clip %d, inventory %d", g->clip, inv_count(g->t.bullet_type));
            return;
        case 0xd2: w->x47d = 1; return;
        case 0xcf: /* event c803:, each ShellMesh (+0x430 / +0x434) */
            for (int i = 0; i < w->def->nshell; i++) shell_spawn(w, w->def->shell[i]);
            return;
        case 0xd4: /* event cb2e:, tuning MuzzleParticles[value] */
            if ((int)value < w->def->nmuz) muz_spawn(w, w->def->muz[value]);
            fpv_log("muzzle particle %u", (unsigned)value);
            return;
        case 0x249: /* event cb31: the magazine comes out */
            /* with the player's inventory: unless unlimited (or the cheat) the clip's rounds go back to it
             * then the clip and the taken rounds are emptied */
            if (!g->t.unlimited) inv_add(g->t.bullet_type, g->clip, g->t.max_ammo, 1);
            g->loaded = 0;
            g->clip = 0;
            fpv_log("magazine out: clip 0, inventory %d", inv_count(g->t.bullet_type));
            return;
        default: /* forwarded to the arms' handlers / the player */
            fpv_log("%s telegram 0x%x (%08x): forwarded, not ported", w->v.name, (unsigned)id,
                    (unsigned)value);
            return;
    }
}
/* the tuning (map: the WeaponTypeTuning whose WeaponCRPFile is the weapon's crp, NPCWeapon 0) */
static void tuning_read(WpnTuning *t, const BpdObject *o) { /* (the fields GERA uses) */
    t->name = o->name;
    t->clip_size = (int16_t)bpd_get_int(g_bpd, o, "WeaponClipSize", 0);
    t->fire_rate = (int16_t)bpd_get_int(g_bpd, o, "FireRate", 0);
    t->muzzle_speed = bpd_get_float(g_bpd, o, "MuzzleSpeed", 0);
    t->bullet_type = (uint32_t)bpd_get_int(g_bpd, o, "BulletType", 0);
    t->type = (uint32_t)bpd_get_int(g_bpd, o, "ThisWeaponType", 0);
    t->accuracy = bpd_get_float(g_bpd, o, "Accuracy", 0);
    t->max_recoil = bpd_get_float(g_bpd, o, "MaxRecoil", 0);
    t->acc_recover = bpd_get_float(g_bpd, o, "AccuracyRecover", 0);
    t->recoil = bpd_get_float(g_bpd, o, "Recoil", 0);
    t->fire_z = bpd_get_float(g_bpd, o, "FirePointZOffset", 0);
    t->sound_id = (int16_t)bpd_get_int(g_bpd, o, "SoundID", 0);
    t->sound_loop = (uint8_t)bpd_get_int(g_bpd, o, "SoundLoop", 0);
    t->loudness = bpd_get_float(g_bpd, o, "Loudness", 0);
    t->projectile = (int16_t)bpd_get_int(g_bpd, o, "ProjectileBullet", 0);
    t->number_fired = (int16_t)bpd_get_int(g_bpd, o, "NumberFired", 0);
    t->max_ammo = (int16_t)bpd_get_int(g_bpd, o, "MaxAmunition", 0);
    t->max_zoom = (int16_t)bpd_get_int(g_bpd, o, "MaxZoom", 0);
    t->dec_clip = (int16_t)bpd_get_int(g_bpd, o, "DecrementClipPerShot", 0);
    t->two_handed = (uint8_t)bpd_get_int(g_bpd, o, "TwoHanded", 0);
    t->unlimited = (uint8_t)bpd_get_int(g_bpd, o, "UnlimitedAmmo", 0);
    t->easy_aim = (uint8_t)bpd_get_int(g_bpd, o, "AbleToUseEasyAim", 0);
    t->ai_pickup = bpd_get_int(g_bpd, o, "AIVoiceCallOnPickup", 0);
    t->strafe_mod = bpd_get_float(g_bpd, o, "StrafeSpeedMod", 0);
    t->fwd_mod = bpd_get_float(g_bpd, o, "ForwardSpeedMod", 0);
    t->sw_min_s = bpd_get_float(g_bpd, o, "MinStrafeConstraint", 0);
    t->sw_max_s = bpd_get_float(g_bpd, o, "MaxStrafeConstraint", 0);
    t->sw_min_m = bpd_get_float(g_bpd, o, "MinMoveConstraint", 0);
    t->sw_max_m = bpd_get_float(g_bpd, o, "MaxMoveConstraint", 0);
    t->sw_speed_s = bpd_get_float(g_bpd, o, "StrafeSpeed", 0);
    t->sw_speed_m = bpd_get_float(g_bpd, o, "MoveSpeed", 0);
    t->sw_rec_s = bpd_get_float(g_bpd, o, "StrafeRecover", 0);
    t->sw_rec_m = bpd_get_float(g_bpd, o, "MoveRecover", 0);
    t->sw_int_s = bpd_get_float(g_bpd, o, "StrafeInterpolation", 0);
    t->sw_int_m = bpd_get_float(g_bpd, o, "MoveInterpolation", 0);
    for (int z = 0; z < 4; z++) {
        static const char *const F[4] = { "TurnXSpeedMod", "TurnYSpeedMod", "Accuracy", "AccuracyRecover" };
        for (int k = 0; k < 4; k++) {
            char n[40];
            snprintf(n, sizeof(n), "Scopex%d%s", 2 * (z + 1), F[k]);
            t->scope[z][k] = bpd_get_float(g_bpd, o, n, 0);
        }
    }
    /* +0xb0 / +0xb4 */
    t->scope_strafe = bpd_get_float(g_bpd, o, "ScopeStrafeSpeedMod", 0);
    t->scope_fwd = bpd_get_float(g_bpd, o, "ScopeForwardSpeedMod", 0);
    t->ok = 1;
}
static const BpdObject *tuning_find(uint32_t otype) {
    for (uint32_t i = 0; i < g_bpd->nobj; i++) {
        const BpdObject *b = &g_bpd->obj[i];
        if (strcmp(b->cls, "WeaponTypeTuning") || bpd_get_int(g_bpd, b, "NPCWeapon", 0)) continue;
        const char *f = bpd_str(b, "WeaponCRPFile");
        if (f && crp_type(f) == otype) return b;
    }
    return NULL;
}
static const char *wt_name(uint32_t ty) {
    return ty == WT_PISTOL      ? "Pistol"
           : ty == WT_SMG       ? "SMG"
           : ty == WT_RIFLEAUTO ? "RifleAuto"
           : ty == WT_RIFLEBOLT ? "RifleBolt"
           : ty == WT_DETONATOR ? "Detonator"
           : ty == WT_GRENADE   ? "Grenade"
           : ty == WT_DEATHTRAP ? "Deathtrap"
                                : "other";
}
/* the definition's muzzle effects: MuzzleParticles (a t13 list of .crp paths -> PARTICLE ObjectTypes),
 * DelayedMuzzleFlash */
static void pwdef_muzzle(PwDef *d, const BpdObject *o) {
    uint32_t ty = 0;
    const void *v = bpd_field_typed(g_bpd, o, "MuzzleParticles", &ty);
    uint32_t off = 0;
    if (v) memcpy(&off, v, 4);
    if (v && (ty == 13 || ty == 6) && off != 0xFFFFFFFFu && off + 4 <= g_bpd->size) {
        uint32_t n;
        memcpy(&n, g_bpd->file + off, 4);
        for (uint32_t k = 0; k < n && d->nmuz < 8 && off + 8 + 4 * k <= g_bpd->size; k++) {
            uint32_t si;
            memcpy(&si, g_bpd->file + off + 4 + 4 * k, 4);
            if (si < g_bpd->nstr) d->muz[d->nmuz++] = crp_type(g_bpd->strs[si]);
        }
    }
    d->muz_delayed = (bpd_get_int(g_bpd, o, "DelayedMuzzleFlash", 0) & 0xFF) != 0;
}

/* ------------------------------------------------------------------ NPC weapons.
 * The NPC spawn fills the character's slots +0xd84 from the archetype's
 * WeaponSlot1 / WeaponSlot2 / GrenadeSlot (a .crp path; key = CRC of its base name) with gun logics
 * (the weapon-definition map, filled by the WeaponTypeTuning loader keyed by
 * WeaponCRPFile; an NPCWeapon tuning takes the Mesh of the ENEMYWEAPON whose ObjectType is that key), then
 * equips them: WeaponSlot2's gun at lt_hand with the AnimationSet's
 * HoldPointNameA, WeaponSlot1's at rt_hand with HoldPointNameB, and the muzzle locator of the hand's gun
 * . Each character step runs every gun: one in NPC-burst mode is re-aimed
 * and stepped; a shot marks the target object (+0x101), raises the aggression
 * and spawns the MuzzleParticles at the muzzle. The shot itself is. */
#define NPC_ONCE(...)                                                                                                  \
    do {                                                                                                               \
        static int once_;                                                                                              \
        if (!once_) {                                                                                                  \
            once_ = 1;                                                                                                 \
            logf_(__VA_ARGS__);                                                                                        \
        }                                                                                                              \
    } while (0)
static float rand_float(float lo, float hi);
typedef struct NpcWpnDef {
    uint32_t key; /* CRC of the .crp base name (the map's key) */
    int missing;  /* no tuning: the original returns 0, the slot stays empty */
    char base[48];
    WpnTuning t;
    const BpdObject *o; /* tuning +0x128: the .bpd object (the NPC burst fields are read from it) */
    /* NPCBurstNumShots / NPCBurstLength / NPCBurstDelay (handles..) */
    int nshots;
    float blen, bdelay;
    /* MuzzleParticles (+0xec) */
    uint32_t muz[8];
    int nmuz;
    uint32_t muz_light; /* the ENEMYWEAPON's MuzzleLight (the character's +0x25c) */
    char mesh[64];      /* the ENEMYWEAPON's Mesh (definition +0x3c) */
    /* its locators (.msh +0x30 count, 0x50-byte records from +0x50) */
    int nloc;
    uint32_t loc_h[8];
    float loc[8][16];
} NpcWpnDef;
static NpcWpnDef *g_nwd;
static int g_nnwd;
/* the guns' model bounding boxes (the host's mesh bounds, eagl_chars_set_gun_bounds; the original reads the model's LOD
 * boxes +0x6c / +0x7c) and the dropped guns: dump objects with their Havok bodies (eagl_hk.c) */
static float g_gbmin[128][3], g_gbmax[128][3];
static uint8_t g_gbok[128];
/* a pickup record (fills it from the definition, files it in the registry):
 * [0] the count level (0 low, 1 medium, 2 high), [1] the amount, [2] PickupWeaponType, [3] / [4] the prompts (not
 * used: no HUD), [5] PickupSpecial, [6] DumpSound, [7] PickupSound, [8] the object told about it (0xc1 picked up,
 * 0x50 recycled, PowerupAmmoTaken; GERA: a script entity, -1 none), [9] the type */
typedef struct {
    int level, amount;
    uint32_t wtype;
    int special;
    uint32_t dump_snd, pick_snd;
    int owner, ptype;
} PkRec;
/* the dump objects: pooled static objects with a Havok body when they have gravity, and, as pickups, a
 * layer-15 sphere of dumpObjectCollisionRadius and their record. def: the NPC gun mesh (fallback), pd: the
 * pickup definition (its mesh is gun-mesh index g_nnwd + pd). prot: not recyclable (flag; the original recycles
 * the oldest other one when the pool is full). delay: the pick-up timer (death-drop items 1.5 s). */
typedef struct {
    int on, body, def, logged_rest;
    float M[16];
    float t, tlog;
    char name[32];
    int pd, prot, has_rec;
    uint32_t seq;
    float delay;
    /* its proximity entity's creation test (type 2, at the drop point) not fed to the script yet */
    uint8_t prox_new;
    float prox_at[3];
    PkRec rec;
    /* irr: its CStaticObj node's sampler */
    EaglIrrSampler irr;
} DroppedGun;
static DroppedGun g_dg[48];
static int g_ndg;
static uint32_t g_dg_seq;
void eagl_chars_set_gun_bounds(int i, const float bmin[3], const float bmax[3]) {
    if (i < 0 || i >= 128) return;
    memcpy(g_gbmin[i], bmin, 12);
    memcpy(g_gbmax[i], bmax, 12);
    g_gbok[i] = 1;
}
#define LOC_MUZZLE 0xe6e804d5u /* the muzzle locator */
static const NpcWpnDef *npc_wpn_def(uint32_t key) {
    for (int i = 0; i < g_nnwd; i++)
        if (g_nwd[i].key == key) return g_nwd[i].missing ? NULL : &g_nwd[i];
    return NULL;
}
/* at init (the level's tuning objects; the .msh from level.viv): one definition per NPC weapon .crp */
static void npc_wpn_load(const Lfc *l, const char *crp) {
    if (!crp || !*crp) return;
    uint32_t key = crp_type(crp);
    for (int i = 0; i < g_nnwd; i++)
        if (g_nwd[i].key == key) return;
    const BpdObject *o = NULL;
    for (uint32_t i = 0; i < g_bpd->nobj && !o; i++) {
        const BpdObject *b = &g_bpd->obj[i];
        if (strcmp(b->cls, "WeaponTypeTuning")) continue;
        const char *f = bpd_str(b, "WeaponCRPFile");
        if (f && crp_type(f) == key) o = b;
    }
    NpcWpnDef *n = realloc(g_nwd, (size_t)(g_nnwd + 1) * sizeof(*n));
    if (!n) return;
    g_nwd = n;
    NpcWpnDef *d = &g_nwd[g_nnwd++];
    memset(d, 0, sizeof(*d));
    d->key = key;
    d->o = o;
    /* (ThrownBulletTuning's loader): a thrown bullet whose BulletCRPFile has no WeaponTypeTuning gets a weapon
     * record of its own in the same map: clip 1, FireRate = FrameLife, MuzzleSpeed 1, its BulletType, not
     * a ProjectileBullet, NumberFired 1, MaxAmunition = MaxAmmoCount, no spread or recoil, its SoundID / SoundLoop,
     * Loudness 0, ThisWeaponType, ScoreMultiplier, and the Mesh of the first level object whose ObjectType is that crp
     * . The NPCs' GrenadeSlot (NpcWpn_Grenade, OddJob's NpcWpn_OddJobHat) is such a weapon. */
    const BpdObject *tb = NULL;
    if (!o)
        for (uint32_t i = 0; i < g_bpd->nobj && !tb; i++) {
            const BpdObject *b = &g_bpd->obj[i];
            if (strcmp(b->cls, "ThrownBulletTuning")) continue;
            const char *f = bpd_str(b, "BulletCRPFile");
            if (f && crp_type(f) == key) tb = b;
        }
    if (!o && !tb) {
        d->missing = 1;
        logf_("npc weapon %s: no properties (WeaponTypeTuning): the slot stays empty", crp);
        return;
    }
    {
        const char *s = strrchr(crp, '\\'), *t = strrchr(crp, '/');
        if (t && (!s || t > s)) s = t;
        s = s ? s + 1 : crp;
        snprintf(d->base, sizeof(d->base), "%s", s);
        char *dot = strrchr(d->base, '.');
        if (dot) *dot = 0;
    }
    if (tb) {
        WpnTuning *t = &d->t;
        memset(t, 0, sizeof(*t));
        t->name = tb->name;
        t->clip_size = 1;
        t->fire_rate = (int16_t)bpd_get_int(g_bpd, tb, "FrameLife", 0);
        t->muzzle_speed = 1.0f;
        t->bullet_type = (uint32_t)bpd_get_int(g_bpd, tb, "BulletType", 0);
        t->projectile = 0;
        t->number_fired = 1;
        t->max_ammo = (int16_t)bpd_get_int(g_bpd, tb, "MaxAmmoCount", 0);
        t->sound_id = (int16_t)bpd_get_int(g_bpd, tb, "SoundID", 0);
        t->sound_loop = (uint8_t)bpd_get_int(g_bpd, tb, "SoundLoop", 0);
        t->type = (uint32_t)bpd_get_int(g_bpd, tb, "ThisWeaponType", 0);
        t->ok = 1;
        /* (the record's +0x128 is not set: no burst fields) */
        o = tb;
        uint32_t n2 = rd32(l->d + 8), tab = rd32(l->d + 12), hot = eagl_crc32("ObjectType");
        for (uint32_t i = 0; i < n2 && tab + 12 * i + 12 <= l->size && !d->mesh[0]; i++) {
            const uint8_t *ob = l->d + tab + 12 * i;
            uint32_t na = rd32(ob + 4), off = rd32(ob + 8);
            for (uint32_t k = 0; k < na && off + 4 * k + 4 <= l->size; k++) {
                uint32_t ro = rd32(l->d + off + 4 * k);
                if (ro + 16 <= l->size && rd32(l->d + ro) == hot && rd32(l->d + ro + 12) == key) {
                    const char *m = lfc_str(l, (int)i, "Mesh", 0);
                    if (m) snprintf(d->mesh, sizeof(d->mesh), "%s", m);
                    break;
                }
            }
        }
    } else {
        tuning_read(&d->t, o);
        d->nshots = bpd_get_int(g_bpd, o, "NPCBurstNumShots", 0);
        d->blen = bpd_get_float(g_bpd, o, "NPCBurstLength", 0);
        d->bdelay = bpd_get_float(g_bpd, o, "NPCBurstDelay", 0);
    }
    uint32_t ty = 0;
    const void *v = bpd_field_typed(g_bpd, o, "MuzzleParticles", &ty);
    uint32_t off = 0;
    if (v) memcpy(&off, v, 4);
    if (v && (ty == 13 || ty == 6) && off != 0xFFFFFFFFu && off + 4 <= g_bpd->size) {
        uint32_t cnt;
        memcpy(&cnt, g_bpd->file + off, 4);
        for (uint32_t k = 0; k < cnt && d->nmuz < 8 && off + 8 + 4 * k <= g_bpd->size; k++) {
            uint32_t si;
            memcpy(&si, g_bpd->file + off + 4 + 4 * k, 4);
            if (si < g_bpd->nstr) d->muz[d->nmuz++] = crp_type(g_bpd->strs[si]);
        }
    }
    if (!tb && bpd_get_int(g_bpd, o, "NPCWeapon", 0)) { /* the ENEMYWEAPON */
        int e = lfc_find(l, eagl_crc32("ENEMYWEAPON"), key);
        const char *m = e >= 0 ? lfc_str(l, e, "Mesh", 0) : NULL;
        if (e >= 0) d->muz_light = (uint32_t)lfc_int(l, e, "MuzzleLight", 0);
        if (m) snprintf(d->mesh, sizeof(d->mesh), "%s", m);
    }
    const VivEntry *ve = d->mesh[0] && g_lv ? viv_find(g_lv, d->mesh) : NULL;
    uint8_t *mb = ve ? viv_read(g_lv, ve) : NULL;
    if (mb && ve->size >= 0x50 && rd32(mb) == 0x12) {
        uint32_t cnt = rd32(mb + 0x30);
        for (uint32_t k = 0; k < cnt && d->nloc < 8 && 0x50 + 0x50 * k + 0x44 <= ve->size; k++) {
            memcpy(d->loc[d->nloc], mb + 0x50 + 0x50 * k, 64);
            d->loc_h[d->nloc++] = rd32(mb + 0x50 + 0x50 * k + 0x40);
        }
    }
    free(mb);
    logf_(
        "npc weapon %s: tuning %s, burst %d shots in %.2f s, delay %.2f s, muzzle speed %.1f, bullet type %u%s, sound %d %s, "
        "%d muzzle particle systems, mesh %s (%d locators%s)",
        d->base, o->name, d->nshots, d->blen, d->bdelay, d->t.muzzle_speed, (unsigned)d->t.bullet_type,
        d->t.projectile ? "" : " (not a ProjectileBullet)", d->t.sound_id,
        0 <= d->t.sound_id && d->t.sound_id < 65 ? FIRE_SND[d->t.sound_id] : "?", d->nmuz, d->mesh[0] ? d->mesh : "-",
        d->nloc, d->nloc ? "" : ", no muzzle");
}
static const float *npc_loc(const NpcWpnDef *d, uint32_t h) {
    for (int i = 0; d && i < d->nloc; i++)
        if (d->loc_h[i] == h) return d->loc[i];
    return NULL;
}
static void m4inv(const float M[16], float R[16]) { /* an affine inverse (3x3 by cofactors, translation) */
    float a = M[0], b = M[1], c = M[2], d = M[4], e = M[5], f = M[6], g = M[8], h = M[9], i = M[10];
    float A = e * i - f * h, B = f * g - d * i, C = d * h - e * g, det = a * A + b * B + c * C;
    float k = det != 0.0f ? 1.0f / det : 0.0f;
    float I[9] = { A * k, (c * h - b * i) * k, (b * f - c * e) * k, B * k, (a * i - c * g) * k, (c * d - a * f) * k,
                   C * k, (b * g - a * h) * k, (a * e - b * d) * k };
    for (int r = 0; r < 3; r++) {
        for (int q = 0; q < 3; q++) R[4 * r + q] = I[3 * r + q];
        R[4 * r + 3] = 0;
    }
    for (int q = 0; q < 3; q++) R[12 + q] = -(M[12] * I[q] + M[13] * I[3 + q] + M[14] * I[6 + q]);
    R[15] = 1;
}

static void gun_refill(NpcGun *g) { /* without an inventory (NPC owners) */
    const WpnTuning *t = &g->d->t;
    g->flags &= ~1;
    if (g->flags & 8) {
        g->clip = t->clip_size;
        return;
    }
    if (g->loaded + g->clip < t->clip_size) {
        g->clip = (int16_t)(g->clip + g->loaded);
        g->loaded = 0;
        return;
    }
    g->loaded = (int16_t)(g->loaded - t->clip_size + g->clip);
    g->clip = t->clip_size;
}
static void gun_take(NpcGun *g, int n) {
    if (g->clip + g->loaded == 0) g->flags |= 1;
    int v = g->loaded + n;
    if (v > g->d->t.max_ammo) v = g->d->t.max_ammo;
    g->loaded = (int16_t)v;
    /* (ThisWeaponType 7 keeps one round back: no NPC tuning has it) */
}
static void gun_init(NpcGun *g, const NpcWpnDef *d) {
    memset(g, 0, sizeof(*g));
    g->d = d;
    if (!d) return;
    g->mode = 1;
    g->speed_mul = 1.0f;
    g->acc_t = -1.0f;
    g->loaded = (int16_t)(999 < d->t.max_ammo ? 999 : d->t.max_ammo);
    gun_refill(g);
}
static void gun_mode(NpcGun *g, int mode, float damage) {
    g->damage = damage;
    g->mode = mode;
}

/* an attach slot (rt_hand / lt_hand -> JO_object_R / JO_object_L); the hold point's inverse
 * (+0x790) when the gun's mesh has that locator.: the muzzle locator of `gun` in that slot's joint space. */
static int npc_attach(Soldier *s, int slot, int gun, uint32_t hold) {
    if (s->att[slot].on) return 0;
    int j = eagl_skel_find(&g_ct[s->ct].skel, slot == 0 ? "JO_object_R" : "JO_object_L");
    if (j < 0) return 0;
    s->att[slot].on = 1;
    s->att[slot].gun = gun;
    s->att[slot].joint = j;
    s->att[slot].has_hold = 0;
    const float *L = hold ? npc_loc(s->gun[gun].d, hold) : NULL;
    if (L) {
        m4inv(L, s->att[slot].H);
        s->att[slot].has_hold = 1;
    }
    return 1;
}
static void npc_muzzle_attach(Soldier *s, int gun, int slot) {
    const NpcWpnDef *d = s->gun[gun].d;
    if (!d || !s->att[slot].on || d->nloc <= 0) return;
    const float *L = npc_loc(d, LOC_MUZZLE);
    if (!L) {
        s->muz_slot = 0;
        s->muz_on = 0;
        return;
    }
    s->muz_slot = slot;
    if (s->att[slot].has_hold)
        mat4_mul(L, s->att[slot].H, s->muzM);
    else
        memcpy(s->muzM, L, 64);
    s->muz_on = 1;
}
/* the spawn's slots and the equip */
static void npc_arm(Soldier *s) {
    static const char *const SL[3] = { "WeaponSlot1", "WeaponSlot2", "GrenadeSlot" };
    for (int k = 0; k < 4; k++) {
        const char *crp = k < 3 && s->arch ? bpd_str(s->arch, SL[k]) : NULL;
        gun_init(&s->gun[k], crp && *crp ? npc_wpn_def(crp_type(crp)) : NULL);
    }
    s->hand = 0;
    int hand = -1;
    uint32_t ha = s->aset ? (uint32_t)bpd_get_int(g_bpd, s->aset, "HoldPointNameA", 0) : 0,
             hb = s->aset ? (uint32_t)bpd_get_int(g_bpd, s->aset, "HoldPointNameB", 0) : 0;
    if (s->gun[1].d && npc_attach(s, 1, 1, ha)) {
        s->gun[1].shown = 1;
        hand = 1;
    }
    if (s->gun[0].d && npc_attach(s, 0, 0, hb)) {
        s->gun[0].shown = 1;
        hand = 0;
    }
    if (hand < 0) return;
    s->hand = hand;
    npc_muzzle_attach(s, hand, hand);
    logf_("soldier %s: weapons %s / %s / %s, hand %d, muzzle locator %s", ((const BpdObject *)s->npc)->name,
          s->gun[0].d ? s->gun[0].d->base : "-", s->gun[1].d ? s->gun[1].d->base : "-",
          s->gun[2].d ? s->gun[2].d->base : "-", s->hand, s->muz_on ? "yes" : "no");
}
/* the muzzle's world matrix: +0xae0 x the slot's joint x the character (else +0xd20: not traced, GERA
 * uses the character's matrix) */
static void npc_muzzle(const Soldier *s, float M[16]) {
    if (s->muz_on && s->att[s->muz_slot].on) {
        mat4_mul(s->muzM, s->Wm[s->att[s->muz_slot].joint], M);
        mat4_mul(M, s->M, M);
        return;
    }
    memcpy(M, s->M, 64);
}
/* the guns as drawn: the original shows each attach slot's object while the slot is used (+0x7d8); the gun's
 * post-update (attach mode 3: bits 1 and 2) makes its world matrix: the parent's
 * (+0x70), then x the joint (+0xb0, premultiplies) and x its local matrix (+0x30 = the inverse hold
 * point). GERA computes it from the pose being drawn. The draw takes variant 4 when
 * the model's (lighting on unless DisableLighting) or a fade test says so; a held NPC gun is lit by its
 * owner (gun_owner_light), everything else by its own sampler (gun_light). */
static int pk_ndefs(void);
static const char *pk_mesh(int i);
static int pk_def_find(uint32_t type);
static int pk_unlit(int i);
/* the thrown objects' ContainerRenderNode samplers (+0x100; the object's entity +0x1b0 is type 2), by pool
 * slot and the object's id */
static struct {
    int id;
    EaglIrrSampler irr;
} *g_tirr;
static int g_ntirr;
static EaglIrrSampler *thrown_irr(int i, const EaglThrown *o) {
    if (i >= g_ntirr) {
        int n = eagl_thrown_count();
        void *p = realloc(g_tirr, (size_t)(n > 0 ? n : 1) * sizeof(*g_tirr));
        if (!p) return NULL;
        g_tirr = p;
        for (int k = g_ntirr; k < n; k++) g_tirr[k].id = 0;
        g_ntirr = n;
        if (i >= g_ntirr) return NULL;
    }
    /* (registered: its first
     * test is the next proximity pass) */
    if (g_tirr[i].id != o->id) {
        g_tirr[i].id = o->id;
        eagl_irr_reset(&g_tirr[i].irr);
    }
    return &g_tirr[i].irr;
}
/* the light-volume state of everything eagl_chars_gun_draws lights from its own sampler. The game step runs the
 * script tick, whose last call is the proximity pass, before the world update, then the frame
 * is drawn. The pass (first merges the entities registered since) tests every entity whose is
 * true at its owner's and sends the enters / exits; then
 * each object's update steps its sampler's transition. So: guns_light_track at the start of the characters'
 * step (the positions as the last update left them), guns_light_update after it.
 *  - the player's gun logics: = +0x290 (1, never cleared); = +0x220, the fire point: 0, set every update
 *    of a drawn weapon. An NPC's gun logic drops its entity at its init (it has an owner character, whose
 *    light its render node takes: gun_owner_light), so it is never tested;
 *  - shells and thrown objects: registered (always), = +0xa0
 *    (their matrix's translation);
 *  - dump objects: tested once when made (never registered for the pass): dump_create. */
static void guns_light_track(void) {
    for (int k = 0; k < (int)(sizeof(g_pw) / sizeof(g_pw[0])); k++)
        if (g_pw[k].on) eagl_irr_track(&g_irrv, &g_pw[k].irr, g_pw[k].fire_pt);
    for (int i = 0; i < g_nsh; i++)
        if (g_sh[i].on && !g_sh[i].dying) eagl_irr_track(&g_irrv, &g_sh[i].irr, &g_sh[i].M[12]);
    for (int i = 0; i < eagl_thrown_count(); i++) {
        const EaglThrown *o = eagl_thrown_get(i);
        EaglIrrSampler *t = o ? thrown_irr(i, o) : NULL;
        if (t) eagl_irr_track(&g_irrv, t, &o->M[12]);
    }
}
static void guns_light_update(float vb) { /* in each object's update */
    for (int k = 0; k < (int)(sizeof(g_pw) / sizeof(g_pw[0])); k++)
        if (g_pw[k].on) eagl_irr_update(&g_pw[k].irr, vb);
    for (int i = 0; i < g_ndg; i++)
        if (g_dg[i].on) eagl_irr_update(&g_dg[i].irr, vb);
    for (int i = 0; i < g_nsh; i++)
        if (g_sh[i].on && !g_sh[i].dying) eagl_irr_update(&g_sh[i].irr, vb);
    for (int i = 0; i < eagl_thrown_count(); i++) {
        const EaglThrown *o = eagl_thrown_get(i);
        EaglIrrSampler *t = o ? thrown_irr(i, o) : NULL;
        if (t) eagl_irr_update(t, vb);
    }
}
#ifdef THIRDPERSON_EXPERIMENT
int eagl_chars_gun_mesh_count(void) {
    return g_nnwd + pk_ndefs() + g_nshd + av_mp_mesh_count();
}
int eagl_chars_gun_mesh_mp(int i) {
    return i >= g_nnwd + pk_ndefs() + g_nshd && i < eagl_chars_gun_mesh_count();
}
#else
int eagl_chars_gun_mesh_count(void) {
    return g_nnwd + pk_ndefs() + g_nshd;
}
#endif
const char *eagl_chars_gun_mesh(int i) {
#ifdef THIRDPERSON_EXPERIMENT
    /* the avatar's MP models (eagl_avatar.inc) */
    if (eagl_chars_gun_mesh_mp(i)) return av_mp_mesh(i - g_nnwd - pk_ndefs() - g_nshd);
#endif
    /* shells */
    if (i >= g_nnwd + pk_ndefs()) return i - g_nnwd - pk_ndefs() < g_nshd ? g_shd[i - g_nnwd - pk_ndefs()].mesh : "";
    if (i >= g_nnwd) return pk_mesh(i - g_nnwd); /* the pickup definitions' meshes (Mesh / staticMesh) */
    return i >= 0 && i < g_nnwd && !g_nwd[i].missing ? g_nwd[i].mesh : "";
}
/* an entry's light: the draw (the ContainerRenderNode's for the thrown
 * objects) takes variant 4 when the model is lit (model, +8: 1 unless a STATICOBJECT's DisableLighting; the gun
 * logics' mesh records are always lit), with the block(the node's sampler, the node's world
 * translation, cache: RigidRenderNode +0x180 = 1, ContainerRenderNode 0) +: the visible
 * dynamic lights reaching that point (no IrradAmb: characters only) */
#ifdef GERA_LOG
static int g_gl_calls;
#endif
static void gun_light_block(EaglGunDraw *d, EaglIrrSampler *smp, const float p[3], int cache, float alpha) {
    eagl_irr_expand(eagl_irr_sample_cached(&g_irrv, smp, p, cache), d->irr);
    eagl_lights_sh(g_lights, &d->M[12], alpha, d->irr);
#ifdef GERA_LOG
    { /* (logging builds) the lit entries of every 300th draw list */
        static int nl;
        if (nl < 3000 && (g_gl_calls % 300) == 1) {
            nl++;
            logf_(
                "gun light: mesh %s at (%.2f %.2f %.2f) cache %d volumes %d %d %d %d (from %d, %.2f s left) c0 %.3f %.3f %.3f "
                "up (z) %.3f",
                eagl_chars_gun_mesh(d->mesh), d->M[12], d->M[13], d->M[14], cache, smp->list[0], smp->list[1],
                smp->list[2], smp->list[3], smp->old, smp->rem, d->irr[0][0], d->irr[0][1], d->irr[0][2],
                d->irr[0][0] + d->irr[3][0] + d->irr[9][0]);
        }
    }
#endif
}
static void gun_light(EaglGunDraw *d, EaglIrrSampler *smp, int cache, int unlit) {
    d->lit = smp && !unlit;
    if (d->lit) gun_light_block(d, smp, &d->M[12], cache, 1.0f);
}
/* a held NPC gun: the gun logic's init gives its render node an owner (+0x188: the NPC owner; cleared when the
 * gun leaves it), whose skinned body node lights it instead of the gun's own sampler: the owner's sampler at its
 * JO_thoracic point (joint 4's model-space translation through the matrix) with the cache on, then the visible
 * dynamic lights reaching the gun's origin with the owner's fade as the alpha. The soldier's draw samples the same
 * sampler at its origin with the cache off (which makes the cache valid), so while the chest stays within the
 * cache distance the gun shows the soldier's own light. */
static void gun_owner_light(EaglGunDraw *d, Soldier *s) {
    float p[3];
    if (g_ct[s->ct].skel.n > 4) {
        const float *J = &s->Wm[4][12], *M = s->M;
        p[0] = M[8] * J[2] + M[4] * J[1] + M[0] * J[0] + M[12];
        p[1] = M[9] * J[2] + M[1] * J[0] + M[5] * J[1] + M[13];
        p[2] = M[10] * J[2] + M[2] * J[0] + M[6] * J[1] + M[14];
    } else
        memcpy(p, &s->M[12], 12);
    d->lit = 1;
    gun_light_block(d, &s->irr, p, 1, fade_value(s));
}
/* the characters' module's type-2 proximity entities (0x247 / 0x248), appended from n on as
 * eagl_script_obj_proximity's rows (at most max); the new n:
 *  - the player's gun logics: updated every pass at the fire point +0x220 (0 until the weapon is first drawn). An NPC's
 *    gun logic drops its entity at its init (it has an owner character), so it has none;
 *  - shells: registered at their init, updated every pass at their matrix's translation until killed;
 *  - dump objects: one test when made, at the drop point, then never updated (no row: nothing more is sent). */
int eagl_chars_entities(uint32_t *key, float *pos, uint8_t *upd, int n, int max) {
    for (int k = 0; k < (int)(sizeof(g_pw) / sizeof(g_pw[0])) && n < max; k++) {
        if (!g_pw[k].on) continue;
        key[n] = EAGL_ENT_PGUN | ((uint32_t)g_pw[k].id & EAGL_ENT_ID);
        memcpy(pos + 3 * n, g_pw[k].fire_pt, 12);
        upd[n++] = 1 | EAGL_ENT_TYPE2;
    }
    for (int i = 0; i < g_nsh && n < max; i++) {
        const Shell *s = &g_sh[i];
        if (!s->on || s->dying) continue;
        key[n] = EAGL_ENT_SHELL | (s->id & EAGL_ENT_ID);
        memcpy(pos + 3 * n, &s->M[12], 12);
        upd[n++] = 1 | EAGL_ENT_TYPE2;
    }
    for (int i = 0; i < g_ndg && n < max; i++) {
        DroppedGun *g = &g_dg[i];
        if (!g->on || !g->prox_new) continue;
        g->prox_new = 0;
        key[n] = EAGL_ENT_DUMP | (g->seq & EAGL_ENT_ID);
        memcpy(pos + 3 * n, g->prox_at, 12);
        upd[n++] = 1 | EAGL_ENT_TYPE2;
    }
    return n;
}
int eagl_chars_gun_draws(EaglGunDraw *out, int max) {
    int n = 0;
#ifdef GERA_LOG
    g_gl_calls++;
#endif
    for (int i = 0; i < g_nsol; i++) {
        const Soldier *s = &g_sol[i];
        if (!s->Wm) continue;
        for (int k = 0; k < 2; k++) {
            if (!s->att[k].on) continue;
            const NpcGun *g = &s->gun[s->att[k].gun];
            if (!g->d || !g->shown || s->gag_hide_wpn || s->ms_hide || s->vapor || !g->d->mesh[0] || n >= max) continue;
            EaglGunDraw *d = &out[n++];
            d->mesh = (int)(g->d - g_nwd);
            if (s->att[k].has_hold)
                mat4_mul(s->att[k].H, s->Wm[s->att[k].joint], d->M);
            else
                memcpy(d->M, s->Wm[s->att[k].joint], 64);
            mat4_mul(d->M, s->M, d->M);
            gun_owner_light(d, &g_sol[i]);
        }
    }
    /* thrown objects: BulletCRPFile's STATICOBJECT */
    for (int i = 0; i < eagl_thrown_count() && n < max; i++) {
        const EaglThrown *o = eagl_thrown_get(i);
        if (!o || !o->d->crp_type) continue;
        int pd = pk_def_find(o->d->crp_type);
        if (pd < 0 || !pk_mesh(pd)[0]) continue;
        out[n].mesh = g_nnwd + pd;
        memcpy(out[n].M, o->M, 64);
        gun_light(&out[n], thrown_irr(i, o), 0, pk_unlit(pd));
        n++;
    }
    for (int i = 0; i < g_ndg && n < max; i++) { /* dropped guns: the static object's matrix */
        const DroppedGun *g = &g_dg[i];
        if (!g->on) continue;
        int mi = g->pd >= 0 && pk_mesh(g->pd)[0] ? g_nnwd + g->pd : g->def;
        if (mi < 0 || (mi < g_nnwd && !g_nwd[mi].mesh[0])) continue;
        out[n].mesh = mi;
        memcpy(out[n].M, g->M, 64);
        gun_light(&out[n], &g_dg[i].irr, 1, mi >= g_nnwd && pk_unlit(mi - g_nnwd));
        n++;
    }
#ifdef THIRDPERSON_EXPERIMENT
    n = av_gun_draws(out, n, max); /* the multiplayer avatar's guns (eagl_avatar.inc) */
#endif
    for (int i = 0; i < g_nsh && n < max; i++) { /* shells: the render node's */
        const Shell *s = &g_sh[i];
        if (!s->on || s->dying || !g_shd[s->def].mesh[0]) continue;
        out[n].mesh = g_nnwd + pk_ndefs() + s->def;
        memcpy(out[n].M, s->M, 64);
        gun_light(&out[n], &g_sh[i].irr, 1, g_shd[s->def].unlit);
        n++;
    }
    return n;
}
/* the world update's order: the objects update first - a dump object takes its matrix from its body
 * then the Havok world steps (one hkWorld::stepDeltaTime per v-blank) */
/* the soldiers' pass after the world step: the lift snap */
void eagl_chars_post_physics(void) {
    if (!g_cw) return;
    for (int i = 0; i < g_nsol; i++)
        if (g_sol[i].px) npc_post_physics(g_cw, g_sol[i].px, g_sol[i].pos);
}
void eagl_chars_physics(float dt) {
    /* (static ones have none) */
    for (int i = 0; i < g_ndg; i++)
        if (g_dg[i].on && g_dg[i].body >= 0) hk_body_object_matrix(g_dg[i].body, g_dg[i].M);
    { /* the shells: the objects' updates take the world update's v-blanks (clamped to 6) */
        float vb = dt * 59.94f;
        shells_pre(vb > 6.0f ? 6.0f : vb);
    }
    hk_step_vblanks(dt * 59.94f);
    PMK("chars_physics: after the world step");
    if (g_parts) eagl_parts_projectiles(g_parts, 1);
    eagl_thrown_post(dt * 59.94f); /* the thrown objects', after the step */
    if (g_parts) eagl_parts_projectiles(g_parts, 0);
    shells_post(); /* the shells' */
    for (int i = 0; i < g_ndg; i++) {
        DroppedGun *g = &g_dg[i];
        if (!g->on) continue;
        g->t += dt;
        float p[3], v[3], w[3];
        int np = 0;
        if (!hk_body_state(g->body, p, v, w, &np)) continue;
        int act = hk_body_active(g->body);
        if ((act && g->t >= g->tlog) || (!act && !g->logged_rest)) {
            logf_(
                "dropped gun %s (body %d) t %.2f: %s at (%.3f %.3f %.3f) v (%.2f %.2f %.2f) w (%.2f %.2f %.2f), %d contact points",
                g->name, g->body, g->t, act ? "active" : "deactivated", p[0], p[1], p[2], v[0], v[1], v[2], w[0], w[1],
                w[2], np);
            g->tlog = g->t + 0.25f;
            if (!act) g->logged_rest = 1;
        }
        if (act) g->logged_rest = 0;
    }
}
/* ------------------------------------------------------------------ projectiles
 * ProjectileBulletTuning (loader; the map by BulletType): +0 BulletType, +4 SoundBulletId, +8 Weight
 * (x the muzzle speed: units per v-blank), +0x50 Damage, +0x54 VehicleDamageMultiplier, +0x58 TracerScale, +0x5c /
 * +0x60 TracerOffsetMin / Max, +0x64 DrawDelay, +0x6c FrameLife (v-blanks), +0x6e GetKnockDownCount, +0x70 flags
 * (1 Distortion, 2 HasStunProperty, 4 PassThroughWalls, 8 VaporizeTarget, 0x10 CauseEyeDistortion, 0x20 KnockNPCBack,
 * 0x40 LaserEffect, 0x80 NoHeadShot, 0x100 PassThroughShield), +0x74 AttachPFX. */
typedef struct {
    uint32_t type;
    const char *name;
    float weight, damage, tracer_scale, tr_min, tr_max, draw_delay;
    int frame_life, knockdown;
    uint32_t flags;
    /* +0x68: 100 / ParticlePercent, the impact effects' rate scale */
    float pfx_k;
    float veh;           /* +0x54 VehicleDamageMultiplier */
    uint32_t attach_pfx; /* +0x74: AttachPFX's definition (CRC of the .crp base name; 0 none) */
    float energy;        /* +0x84 EnergyDamage (the eye's drain with CauseEyeDistortion) */
    /* +0x78 ShieldDamageMultiplier (the eye shields' spheres) */
    float sdm;
    float stun_t; /* +0x7c StunTimeInSeconds x 59.94 (x87): v-blanks */
} BulletDef;
static BulletDef g_bd[64];
static int g_nbd;
#ifdef GERA_PROF
/* (profiling) the bullets' update split, read and reset by main.c's prof_report: us in 0 the
 * world ray, 1 the cast's other targets, 2 a world hit's effects, 3 its decal, 4 its sound, 5 the AI noise, 6 the hits
 * on a soldier, 7 on the player, 8 on a placed object, 9 the rest of the hits; counts: 10 bullets stepped, 11 casts, 12
 * world hits, 13 soldier hits, 14 object hits, 15 systems made, 16 timed regions, 17 the player's bullets stepped, 18
 * the soldiers', 19 others' */
uint64_t eagl_bpf[24];
#define BPF_T(v)       uint64_t v = sceKernelGetProcessTimeWide()
#define BPF_ADD(i, t0) (eagl_bpf[i] += sceKernelGetProcessTimeWide() - (t0), eagl_bpf[16]++)
#define BPF_N(i, k)    (eagl_bpf[i] += (uint64_t)(k))
#else
#define BPF_T(v)       ((void)0)
#define BPF_ADD(i, t0) ((void)0)
#define BPF_N(i, k)    ((void)0)
#endif
static const BulletDef *bullet_def(uint32_t t) {
    for (int i = 0; i < g_nbd; i++)
        if (g_bd[i].type == t) return &g_bd[i];
    return NULL;
}
static const BulletDef *wtype_bullet(uint32_t wtype);
/* a ProjectileBullet: +0xa0 position (the matrix's
 * translation), +0xe0 / +0xf0 the previous one, +0x200 the one before, +0x210 the last hit point, row 1 (+0x80) the
 * direction, +0x1e4 speed, +0x100 life, +0x1ec / +0x1f0 the draw delay, +0x1e8 the tracer offset, +0xd0 the layer,
 * +0x1b0 owner, +0x1e0 the gun, +0x1f4 flags (1 hit pending, 2 stopped, 0x10 Distortion, 0x20 passed through, 0x80
 * no headshot) */
typedef struct Bullet_ {
    int on;
    const BulletDef *d;
    float pos[3], prev[3], prev2[3], hit[3], dir[3], spawn[3]; /* (spawn: GERA's, for the log) */
    float speed, life, delay, delay_mark, tr_off;
    uint32_t layer, gun_key;
    int player;
    const void *owner_npc;
    /* GERA: a hacked turret's bullet: its hacker (the turret AI's +0x34), -1 none */
    int hacker;
    const float *owner_pos; /* the owner node's position (the soldier's, read when it hits) */
    /* flags 0x40: the impact effects (set by the gun's FireOneShot) */
    uint8_t flags;
    int id;
    /* 1; only the AllowDecal shooter sets it */
    uint8_t allow_decal;
    float row0[3], row2[3]; /* the matrix's rows 0 / 2 (row 1 is dir) */
    int trail;              /* +0x2c0: the AttachPFX system (eagl_part handle, -1 none) */
    struct {
        struct Bullet_ *b;
        int id;
    } tctx; /* the trail's parent link */
    /* the tracer: a gun (+0x1e0; the vehicles' and shooters' passes none) and its
     * ObjectType for the gun's TracerTexture (the ENEMYWEAPON of that ObjectType) */
    uint8_t gun;
    uint32_t tr_key;
    /* released by its post-update (bit 0, out of the world, onto the destructor queue with one step):
     * its render node is still in the render list (links every pooled bullet's), and the pool slot is freed
     * (bit 2) only by the next step's flush. So it is drawn once more as it was, and its
     * slot cannot be taken before then (eagl_chars_world_begin) */
    uint8_t ghost;
    /* (logging builds) a vehicle's round: its closest pass by the player's eye */
    uint8_t veh;
    float vmin;
    uint32_t vno;
} Bullet;
static const float *g_bl_owner_pos;            /* (bullet_spawn's owner position, for the NPC shots) */
static EaglAgent *bullet_ai(const Bullet *b) { /* the projectile's (its owner, +0x1b0) */
    if (b->player) return owner_ai(OWNER_PLAYER);
    if (b->owner_npc)
        for (int i = 0; i < g_nsol; i++)
            if (g_sol[i].npc == b->owner_npc) return g_sol[i].ag;
    return NULL; /* (a turret's host: no vehicle AI) */
}
/* FireOneShot after a ProjectileBullet spawned: the impact effects' rate. bound = the spread the
 * shot was rolled within (+0x2b0 + +0x28c for a gun with an owner), interval = (bound - Accuracy) x the bullet's
 * 100 / ParticlePercent (+0x68) x +0x2b8 (1 / (MaxRecoil - Accuracy), set) x 3; the
 * bullet gets flag 0x40 (spawns the impact particles only then) and +0x2b4 the interval when +0x2b4 < 0 or >
 * it. +0x2b4 starts at -1 and loses dt every gun step. The angles are the tuning's in radians (as +0x2b0).
 */
static void impact_rate(struct Bullet_ *b, float *acc_t, float bound, const WpnTuning *t) {
    if (!b) return;
    float acc = t->accuracy * 0.017453292f, k = 1.0f / (t->max_recoil * 0.017453292f - acc);
    float x = (bound - acc) * b->d->pfx_k;
    x = x * k;
    x = x * 3.0f;
    if (0.0f > *acc_t || *acc_t > x) {
        b->flags |= 0x40;
        *acc_t = x;
    }
}
/* the pool */
static Bullet *g_bl;
static int g_nbl;
static int g_bl_spawned, g_bl_hits, g_bl_full;
/* / d8 / d0 */
static float g_dmg_head = 1.0f, g_dmg_body = 1.0f, g_dmg_limb = 1.0f;
static float g_npc_on_npc = 1.0f; /* DifficultyTuning NPCOnNPCDamageMultiplier */
static float g_pl_radius = 0.39f; /* the player's proxy: PlayerTuning ClsnRadius (+0x154) */
static int (*g_wray)(void *ctx, const float a[3], const float b[3], uint32_t layer, float *f, float n[3]);
static void *g_wray_ctx;
void eagl_chars_set_world_ray(int (*fn)(void *ctx, const float a[3], const float b[3], uint32_t layer, float *f,
                                        float n[3]),
                              void *ctx) {
    g_wray = fn;
    g_wray_ctx = ctx;
}
static int (*g_wmat)(void *ctx, const float a[3], const float b[3], uint32_t layer, float *f, float n[3], int *mat,
                     int *comp);
/* the placed objects' scripts (main.c -> eagl_script.c): a bullet's hit on an object and an explosion's
 * placed-object targets */
static int (*g_obj_bullet)(void *ctx, int obj, const EaglObjHit *h, const float dir[3]);
static int (*g_obj_expl)(void *ctx, const EaglExplosion *e);
/* the host's placed-object queries: an object's position, a CharacterProxy object (its phantom box is an
 * ownerless ray hit: the bullet's finds no property 1 and goes on, missing what lies behind it this step) */
static void (*g_obj_pos)(int obj, float p[3]);
static int (*g_obj_ghost)(int obj);
void eagl_chars_set_object_queries(void (*pos)(int obj, float p[3]), int (*ghost)(int obj)) {
    g_obj_pos = pos;
    g_obj_ghost = ghost;
}
static int (*g_obj_credit)(int obj);
void eagl_chars_set_object_credit(int (*credit)(int obj)) {
    g_obj_credit = credit;
}
static void *g_obj_ctx;
void eagl_chars_set_object_hooks(int (*bullet)(void *ctx, int obj, const EaglObjHit *h, const float dir[3]),
                                 int (*expl)(void *ctx, const EaglExplosion *e), void *ctx) {
    g_obj_bullet = bullet;
    g_obj_expl = expl;
    g_obj_ctx = ctx;
}
/* the explosion's occlusion ray leaving one object out (eagl_thrown.h ray_skip) */
static int (*g_wray_skip)(void *ctx, const float a[3], const float b[3], uint32_t layer, int skip_obj, float *f,
                          float n[3]);
void eagl_chars_set_world_ray_skip(int (*fn)(void *ctx, const float a[3], const float b[3], uint32_t layer,
                                             int skip_obj, float *f, float n[3])) {
    g_wray_skip = fn;
}
void eagl_chars_set_world_ray_mat(int (*fn)(void *ctx, const float a[3], const float b[3], uint32_t layer, float *f,
                                            float n[3], int *mat, int *comp)) {
    g_wmat = fn;
}
static void thrown_level(int pool);
static void impact_level(void);
static void bullets_level(const Lfc *l) {
    g_nbd = 0;
    for (uint32_t i = 0; i < g_bpd->nobj && g_nbd < 64; i++) {
        const BpdObject *o = &g_bpd->obj[i];
        if (strcmp(o->cls, "ProjectileBulletTuning")) continue;
        BulletDef *d = &g_bd[g_nbd++];
        d->type = (uint32_t)bpd_get_int(g_bpd, o, "BulletType", 0);
        d->name = o->name;
        d->weight = bpd_get_float(g_bpd, o, "Weight", 0);
        d->damage = bpd_get_float(g_bpd, o, "Damage", 0);
        d->tracer_scale = bpd_get_float(g_bpd, o, "TracerScale", 0);
        d->veh = bpd_get_float(g_bpd, o, "VehicleDamageMultiplier", 0);
        d->energy = bpd_get_float(g_bpd, o, "EnergyDamage", 0);
        d->sdm = bpd_get_float(g_bpd, o, "ShieldDamageMultiplier", 0);
        d->stun_t = (float)((double)bpd_get_float(g_bpd, o, "StunTimeInSeconds", 0) * (double)59.939998626708984f);
        d->tr_min = bpd_get_float(g_bpd, o, "TracerOffsetMin", 0);
        d->tr_max = bpd_get_float(g_bpd, o, "TracerOffsetMax", 0);
        d->draw_delay = bpd_get_float(g_bpd, o, "DrawDelay", 0);
        d->frame_life = (int16_t)bpd_get_int(g_bpd, o, "FrameLife", 0);
        d->knockdown = (int16_t)bpd_get_int(g_bpd, o, "GetKnockDownCount", 0);
        d->pfx_k = 100.0f / bpd_get_float(g_bpd, o, "ParticlePercent", 0);
        {
            const char *ap = bpd_str(o, "AttachPFX");
            d->attach_pfx = ap && ap[0] ? crp_type(ap) : 0;
        }
        static const char *const FL[9] = { "Distortion",     "HasStunProperty",    "PassThroughWalls",
                                           "VaporizeTarget", "CauseEyeDistortion", "KnockNPCBack",
                                           "LaserEffect",    "NoHeadShot",         "PassThroughShield" };
        d->flags = 0;
        for (int k = 0; k < 9; k++)
            if (bpd_get_int(g_bpd, o, FL[k], 0)) d->flags |= 1u << k;
    }
    int ls = lfc_find(l, eagl_crc32("LEVELSPECIFICDATA"), 0);
    thrown_level(ls >= 0 ? lfc_int(l, ls, "ThrownBulletPoolSize", 20) : 20);
    int pool = ls >= 0 ? lfc_int(l, ls, "ProjectileBulletPoolSize", 100) : 100;
    free(g_bl);
    g_bl = calloc((size_t)(pool > 0 ? pool : 1), sizeof(Bullet));
    g_nbl = g_bl ? pool : 0;
    const BpdObject *dt = bpd_find(g_bpd, "DamageTuning", NULL), *df = bpd_find(g_bpd, "DifficultyTuning", NULL);
    if (dt) {
        g_dmg_limb = bpd_get_float(g_bpd, dt, "LimbShotMultiplier", 1);
        g_dmg_head = bpd_get_float(g_bpd, dt, "HeadShotMultiplier", 1);
        g_dmg_body = bpd_get_float(g_bpd, dt, "BodyShotMultiplier", 1);
    }
    if (df) {
        g_npc_on_npc = bpd_get_float(g_bpd, df, "NPCOnNPCDamageMultiplier", 1);
    }
    g_npc_health = diff_f(df, "NPCHealth");
    g_npc_armor = diff_f(df, "NPCArmor");
    const BpdObject *tu = bpd_find(g_bpd, "PlayerTuning", NULL);
    if (tu) g_pl_radius = bpd_get_float(g_bpd, tu, "ClsnRadius", 0.39f);
    impact_level();
    logf_(
        "projectiles: %d bullet types, pool %d; damage multipliers head %.1f body %.1f limb %.1f, NPC on NPC %.2f; NPC health x %.2f, "
        "armour x %.2f (medium); player proxy radius %.2f",
        g_nbd, g_nbl, g_dmg_head, g_dmg_body, g_dmg_limb, g_npc_on_npc, g_npc_health, g_npc_armor, g_pl_radius);
}

/* the trail's parent (mode 3 without a joint: local (identity) x the bullet's matrix); once the bullet is
 * released (the trail stops emitting) the system keeps its last world */
static int bullet_trail_parent(void *ctx, float M[16]) {
    const struct {
        struct Bullet_ *b;
        int id;
    } *c = ctx;
    const Bullet *b = c->b;
    if (!b || !b->on || b->id != c->id) return 0;
    float W[16] = { b->row0[0], b->row0[1], b->row0[2], 0, b->dir[0], b->dir[1], b->dir[2], 0,
                    b->row2[0], b->row2[1], b->row2[2], 0, b->pos[0], b->pos[1], b->pos[2], 1 };
    memcpy(M, W, 64);
    return 1;
}
/* pool (ProjectileBullet weapons; the others, the Detonator's physical object
 * are not ported: GERA logs them). 0 when the pool is full (FireOneShot then returns). */
static int bullet_spawn(uint32_t type, const float muz[3], const float dir[3], float speed, uint32_t layer, int player,
                        const void *owner_npc, uint32_t gun_key) {
    const BulletDef *d = bullet_def(type);
    if (!d) {
        static int once;
        if (!once) {
            once = 1;
            logf_("projectiles: no ProjectileBulletTuning for bullet type %u", (unsigned)type);
        }
        return 0;
    }
    Bullet *b = NULL;
    /* (a released one) */
    for (int i = 0; i < g_nbl && !b; i++)
        if (!g_bl[i].on && !g_bl[i].ghost) b = &g_bl[i];
    if (!b) {
        g_bl_full++;
        return 0;
    }
    uint8_t keep = b->flags & 0x18;
    memset(b, 0, sizeof(*b));
    b->on = 1;
    b->d = d;
    b->id = ++g_bl_spawned;
    g_bl_last = b;
    b->allow_decal = 1; /* +0xd4 = 1 */
    /* (shots: eagl_chars_vehicle_shot clears them) */
    b->gun = 1;
    b->tr_key = gun_key;
    b->life = (float)d->frame_life; /* +0x100 */
    b->speed = d->weight * speed;   /* +0x1e4 */
    /* +0x1ec, +0x1f0 */
    b->delay = d->draw_delay;
    b->delay_mark = -1.0f;
    b->tr_off = rand_float(d->tr_min, d->tr_max); /* +0x1e8 */
    memcpy(b->pos, muz, 12);
    memcpy(b->prev, muz, 12);
    memcpy(b->prev2, muz, 12);
    memcpy(b->hit, muz, 12);
    memcpy(b->spawn, muz, 12);
    float l = sqrtf(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
    for (int k = 0; k < 3; k++) b->dir[k] = l != 0.0f ? dir[k] / l : dir[k];
    b->layer = layer;
    b->player = player;
    b->owner_npc = owner_npc;
    b->gun_key = gun_key;
    b->hacker = -1;
    if (player && gun_key) eagl_stats_weapon(0, gun_key, 0); /* a gun and a player owner: an attack */
    b->owner_pos = g_bl_owner_pos;
    g_bl_owner_pos = NULL;
    /* +0x1f4 &= 0x18, then bit 4 (Distortion) replaced by the tuning's bit 0: bit 3 survives from the slot's
     * previous bullet, bit 4 does not (OR-ing it would give player bullets the NPC bullets' distortion) */
    b->flags = (uint8_t)((keep & 0x08) | ((d->flags & 1) << 4));
    { /* the rows from the direction (not normalised: as the executable) */
        const float *v = b->dir;
        if (fabsf(v[0]) <= fabsf(v[2])) {
            float sg = v[1] < 0.0f ? -1.0f : 1.0f;
            float u[3] = { v[2] * 0.0f - v[1] * 0.0f, v[0] * 0.0f - v[2] * sg, v[1] * sg - v[0] * 0.0f };
            b->row0[0] = v[1] * u[2] - v[2] * u[1];
            b->row0[1] = v[2] * u[0] - u[2] * v[0];
            b->row0[2] = u[1] * v[0] - v[1] * u[0];
            memcpy(b->row2, u, 12);
        } else {
            float r[3] = { v[1] - v[2] * 0.0f, v[2] * 0.0f - v[0], v[0] * 0.0f - v[1] * 0.0f };
            memcpy(b->row0, r, 12);
            b->row2[0] = v[2] * r[1] - v[1] * r[2];
            b->row2[1] = r[2] * v[0] - v[2] * r[0];
            b->row2[2] = v[1] * r[0] - r[1] * v[0];
        }
    }
    b->trail = -1;
    /* attached */
    if (d->attach_pfx && g_parts) {
        b->trail = eagl_parts_create(g_parts, d->attach_pfx, 0);
        if (b->trail >= 0) {
            b->tctx.b = b;
            b->tctx.id = b->id;
            eagl_parts_attach(g_parts, b->trail, bullet_trail_parent, &b->tctx);
        }
    }
    return 1;
}

/* ---- the Havok ray cast's targets. The bullet's collector: the closest hit
 * with its fraction starting at 8 (+0x24); a hit whose root collidable's owner (entry type 1) answers (the
 * characters with a collision set, character +0x148) is refined: the per-bone boxes along the
 * ray extended 8 times, the fraction scaled back; without a box hit there is no hit. */
enum { HIT_NONE, HIT_WORLD, HIT_NPC, HIT_PLAYER, HIT_AREA, HIT_SHIELD, HIT_DUMP };
/* HIT_DUMP: a dump object's body (dump: its slot) */ /* HIT_SHIELD: an eye shield's sphere (s: the NPC, NULL the
                                                         player) */
typedef struct {
    int kind;
    float f, n[3];
    Soldier *s;
    int box;
    int mat;
    int area;
    int comp;
    int dump;
} BHit; /* comp: the world body's owner (bullet_ray_mat) */ /* mat: the world triangle's material (-1 none); area: a
                                                               ParticleArea */
static int (*g_area_ray)(void *ctx, const float a[3], const float b[3], float *f);
static void *g_area_ctx;
static void (*g_area_hit)(void *ctx, int area, const float pos[3], uint32_t *snd, uint32_t *fx);
static void area_impact(Bullet *b, const BHit *h);
static void world_impact(const Bullet *b, const BHit *h);
/* hkBoxShape (in a transform shape) castRay: the segment's entry into the box (none from inside); the face normal
 * in the box's frame */
static int ray_box(const float a[3], const float b[3], const float h[3], float *t, int *axis, float *sign) {
    float t0 = 0.0f, t1 = 1.0f;
    int ax = -1;
    float sg = 0;
    int inside = 1;
    for (int k = 0; k < 3; k++) {
        float d = b[k] - a[k];
        if (a[k] < -h[k] || a[k] > h[k]) inside = 0;
        if (fabsf(d) < 1e-12f) {
            if (a[k] < -h[k] || a[k] > h[k]) return 0;
            continue;
        }
        float ta = (-h[k] - a[k]) / d, tb = (h[k] - a[k]) / d, s = -1.0f;
        if (ta > tb) {
            float x = ta;
            ta = tb;
            tb = x;
            s = 1.0f;
        }
        if (ta > t0) {
            t0 = ta;
            ax = k;
            sg = s;
        }
        if (tb < t1) t1 = tb;
        if (t0 > t1) return 0;
    }
    if (inside || ax < 0) return 0;
    *t = t0;
    *axis = ax;
    *sign = sg;
    return 1;
}
/* character: the ray into the character's space, the boxes of LOD 2 posed (box x joint), the nearest; the joint's name
 * hash becomes +0xcd8 */
static int npc_ray_boxes(const Soldier *s, const float a[3], const float b[3], float *t, int *box, float n[3]) {
    const CharType *c = &g_ct[s->ct];
    float bt = 2.0f;
    int bi = -1;
    float bn[3] = { 0, 0, 1 };
    for (int i = 0; i < c->nbox; i++) {
        float W[16], I[16];
        mat4_mul(c->box[i].L, s->Wm[c->box[i].joint], W);
        mat4_mul(W, s->M, W);
        m4inv(W, I);
        float la[3], lb[3];
        for (int k = 0; k < 3; k++) {
            la[k] = a[0] * I[k] + a[1] * I[4 + k] + a[2] * I[8 + k] + I[12 + k];
            lb[k] = b[0] * I[k] + b[1] * I[4 + k] + b[2] * I[8 + k] + I[12 + k];
        }
        float tt;
        int axk;
        float sg;
        if (!ray_box(la, lb, c->box[i].h, &tt, &axk, &sg) || tt >= bt) continue;
        bt = tt;
        bi = i;
        for (int k = 0; k < 3; k++) bn[k] = W[4 * axk + k] * sg;
    }
    if (bi < 0) return 0;
    float l = sqrtf(bn[0] * bn[0] + bn[1] * bn[1] + bn[2] * bn[2]);
    for (int k = 0; k < 3; k++) n[k] = l > 0 ? bn[k] / l : bn[k];
    *t = bt;
    *box = bi;
    return 1;
}
/* ---- the eye shields' spheres. The shield overlays own a Havok sphere body
 * while their state is 2 / next 2 / (4, 4): an NPC's radius 1.1 on layer 0x1d at its
 * AI's position + 1 in z, the player's the EyeEffectShield's SphereRadius on layer 0x1c at the
 * proxy's position + that radius in z. Cast as Havok does (eagl_hk.c hk_ray_sphere_world:
 * hkSphereShape::castRay in the phantom's unrotated frame): no hit unless the ray heads for the centre
 * (D . F < 0); a start inside misses, one exactly on the surface heading in hits at 0; a tangent (disc = 0) misses; the
 * normal is the hit point x float(1 / r). */
static int ray_sphere(const float a[3], const float b[3], const float c[3], float r, float *t, float n[3]) {
    return hk_ray_sphere_world(a, b, c, r, t, n);
}
static void npc_bubble_centre(const Soldier *s, float c[3]) {
    const float *p = s->ag ? s->ag->pos : s->pos; /* AI */
    c[0] = p[0];
    c[1] = p[1];
    c[2] = p[2] + 1.0f;
}
static void shield_spheres(uint32_t layer, const float a[3], const float b[3], BHit *h) {
    float f, n[3], c[3];
    if (coll_filter(layer, 0x1d))
        for (int i = 0; i < g_nsol; i++) {
            Soldier *o = &g_sol[i];
            if (!o->sm || !eagl_npcsm_shield_bubble(o->sm)) continue;
            npc_bubble_centre(o, c);
            if (ray_sphere(a, b, c, 1.1f, &f, n) && f < h->f) {
                h->kind = HIT_SHIELD;
                h->f = f;
                h->s = o;
                memcpy(h->n, n, 12);
            }
        }
    if (g_aim_on && eagl_eye_bubble_on() && coll_filter(layer, 0x1c)) {
        float r = eagl_eye_shield_radius();
        c[0] = g_cam_feet[0];
        c[1] = g_cam_feet[1];
        c[2] = g_cam_feet[2] + r;
        if (ray_sphere(a, b, c, r, &f, n) && f < h->f) {
            h->kind = HIT_SHIELD;
            h->f = f;
            h->s = NULL;
            memcpy(h->n, n, 12);
        }
    }
}
/* the sphere's for a bullet: the bullet's hit flag (+0x1f4 bit 0) cleared (it flies on) and the
 * overlay's (the damage: the NPC's, the player's); then the hit matrix (re-traced):
 * identity with row 3 the contact point, row 1 the reflected direction r = d - 2 (d . n) n, row 2
 * = r x row 0 of the identity, row 0 = row 2 x r; then M = Ry(rand x (1 / 32767) x 2 pi) x M
 * (the CRT rand, a rotation about y with the 2^24-step angle and the x87 sin /
 * cos), which turns rows 0 / 2 about the new direction. The bullet's matrix = M unless the tuning
 * has PassThroughShield (+0x70 0x100); the overlay's always gets M:
 *  - the player's: EyeEffectShield Particle, ParticleLocal (only the owner's viewport: +0x138 |= 3, +0x13d)
 * and ParticleNotLocal (every viewport but the owner's: +0x138 bit 1 cleared; never drawn in single player) at M, each
 *    then Eye_Shield__BulletHit on the player;
 *  - an NPC's: only while the overlay's +0x1c4 <= 0 (then +1; the original zeroes it each update): Particle and
 *    ParticleNotLocal (no viewer bits: drawn) at M.
 * The campaign's EyeEffectShield: Particle = Pls_Eye_shield01 / 03 / 04 in every level, the Local / NotLocal lists
 * empty. Then the stimulus. */
static void shield_fx(const float M[16], int which) {
    if (!g_parts) return;
    const uint32_t *l;
    int n = eagl_eye_pfx(which, &l);
    for (int i = 0; i < n; i++) {
        int h = eagl_parts_create(g_parts, l[i], 0);
        if (h >= 0)
            eagl_parts_set_matrix(g_parts, h, M);
        else
            logf_("eye: shield hit particle %08x is not defined", (unsigned)l[i]);
    }
}
/* the NPC shield's periodic display (the root's 0x8e; eagl_npcsm.c root_shield_display): player 0 and its node's world
 * matrix +0x40 (translation: the feet, this step's); the
 * character's world matrix with its translation t moved to t - 0.5 unit(t - feet) (the x87
 * length, not divided when 0; 1 / it in SSE), z + 1; then the shield (AI +0x2fe0) (its
 * overlay +0x1f0) (itself): Particle and ParticleNotLocal at it while +0x1c4 <= 0 */
/* (defined with the player update below) */
static float g_prev_feet[3];
static int g_prev_feet_ok;
static void sm_shield_display(void *u) {
    Soldier *s = u;
    if (!s->sm || !g_prev_feet_ok) return;
    float M[16];
    memcpy(M, s->M, 64);
    float d[3] = { M[12] - g_prev_feet[0], M[13] - g_prev_feet[1], M[14] - g_prev_feet[2] };
    float l = (float)sqrtl(((long double)d[0] * d[0] + (long double)d[1] * d[1]) + (long double)d[2] * d[2]);
    if (l != 0.0f) {
        float r = 1.0f / l;
        d[0] *= r;
        d[1] *= r;
        d[2] *= r;
    }
    M[12] = M[12] - d[0] * 0.5f;
    M[13] = M[13] - d[1] * 0.5f;
    M[14] = (M[14] - d[2] * 0.5f) + 1.0f;
    if (eagl_npcsm_shield_hit_fx(s->sm)) {
        shield_fx(M, EYE_PFX_SHIELD);
        shield_fx(M, EYE_PFX_SHIELD_NOTLOCAL);
    }
#ifdef GERA_LOG
    logf_("eye: %s's shield display at (%.2f %.2f %.2f)", ((const BpdObject *)s->npc)->name, M[12], M[13], M[14]);
#endif
}
/* hit matrix (shared by the bullets and, the thrown objects): d the hitter's */
static void shield_matrix(const float d[3], const float n[3], const float pt[3], float M[16]) {
    float k = ((d[0] * n[0] + d[1] * n[1]) + d[2] * n[2]) * -2.0f;
    float r[3] = { d[0] + n[0] * k, d[1] + n[1] * k, d[2] + n[2] * k };
    const float R0[3] = { 1.0f, 0.0f, 0.0f };
    float x[3] = { r[1] * R0[2] - r[2] * R0[1], r[2] * R0[0] - r[0] * R0[2], r[0] * R0[1] - r[1] * R0[0] };
    float y[3] = { r[1] * x[2] - r[2] * x[1], r[2] * x[0] - r[0] * x[2], r[0] * x[1] - r[1] * x[0] };
    /* x x */
    float a = (float)eagl_crt_rand() * 3.0518509447574615e-05f * 6.2831854820251465f;
    int32_t q = (int32_t)(a * 2670176.75f);                     /* x, truncated as on the x86 */
    long double ang = (long double)q * 3.7450703871400037e-07L;
    float sn = (float)sinl(ang), cs = (float)cosl(ang);
    /* Ry = [c 0 -s; 0 1 0; s 0 c]: row 0 = c y - s x, row 2 = s y + c x (rows of Ry x M) */
    for (int i = 0; i < 3; i++) {
        M[i] = cs * y[i] + (0.0f - sn) * x[i];
        M[4 + i] = r[i];
        M[8 + i] = sn * y[i] + cs * x[i];
        M[12 + i] = pt[i];
    }
    M[3] = M[7] = M[11] = 0.0f;
    M[15] = 1.0f;
}
/* the overlay's at M: an NPC's (its +0x1c4 gate), the player's */
static void shield_burst(Soldier *t, const float M[16]) {
    if (t) {
        if (t->sm && eagl_npcsm_shield_hit_fx(t->sm)) {
            shield_fx(M, EYE_PFX_SHIELD);
            shield_fx(M, EYE_PFX_SHIELD_NOTLOCAL);
        }
        /* (Local: the owner's viewport; NotLocal: not drawn here) */
    } else {
        shield_fx(M, EYE_PFX_SHIELD);
        shield_fx(M, EYE_PFX_SHIELD_LOCAL);
        if (g_snd_play) g_snd_play(CRC_ONCE("Eye_Shield__BulletHit"), NULL); /* on the player's node */
    }
}
static void shield_impact(Bullet *b, const BHit *h) {
    b->flags &= ~1;
    float dmg = b->d->damage * b->d->sdm; /* (+0x50) x ShieldDamageMultiplier (+0x78) */
    if (h->s) {
        Soldier *t = h->s;
        if (!b->player && b->owner_npc) dmg = g_npc_on_npc * dmg; /* an NPC's bullet */
        if (t->sm) {
            eagl_npcsm_shield_add(t->sm, 0.0f - dmg);
            eagl_npcsm_shield_restart(t->sm);
        } /* +0x1c0 is 1 */
        logf_("bullet %d: on %s's eye shield: %.1f (left %.1f)", b->id, ((const BpdObject *)t->npc)->name, dmg,
              t->sm ? t->sm->sh.e : 0.0f);
    } else
        eagl_eye_bubble_hit(dmg);
    float M[16];
    shield_matrix(b->dir, h->n, b->hit, M);
    if (!(b->d->flags & 0x100u)) { /* unless PassThroughShield */
        memcpy(b->dir, M + 4, 12);
        memcpy(b->pos, b->hit, 12);
        memcpy(b->row0, M, 12);
        memcpy(b->row2, M + 8, 12);
    }
    shield_burst(h->s, M);
    eagl_hear_noise(bullet_ai(b), b->hit, EAGL_NOISE_IMPACT, 6.0f);
}
/* with the bullet's collector: the world's triangles (static .cdb bodies by their section type, placed
 * objects' bodies layer 1: coll_layer_ray), the soldiers' bodies (a capsule (0, 0, 0)-(0, 0, 1.25) of
 * radius 0.75 on layer 29 at the character, refined by the boxes) and the player's proxy (a capsule
 * (0, 0, r + 0.05)-(0, 0, r + 1) of the tuning's radius on layer 2; no refinement, false) */
static int bullet_cast(const Bullet *bl, const float a[3], const float b[3], BHit *h) {
    memset(h, 0, sizeof(*h));
    h->kind = HIT_NONE;
    h->f = 8.0f;
    float f, n[3];
    int mt = -1, cp = -1;
    BPF_N(11, 1);
    BPF_T(bt0);
    COLL_RAY_TAG(3); /* (profile builds: the ray split) */
    int wh = g_wmat ? g_wmat(g_wray_ctx, a, b, bl->layer, &f, n, &mt, &cp)
                    : g_wray && g_wray(g_wray_ctx, a, b, bl->layer, &f, n);
    COLL_RAY_TAG(0);
    if (wh)
        if (f < h->f) {
            h->kind = HIT_WORLD;
            h->f = f;
            memcpy(h->n, n, 12);
            h->mat = mt;
            h->comp = cp;
        }
    BPF_ADD(0, bt0);
    BPF_T(bt1);
    /* the dump objects' bodies (filter 0, then the object's: layer 15, which no bullet layer
     * meets, so the filter below drops them all; kept for parity of the chain) in the same collector (per
     * body: the world filter, the ray in the body's frame, its hkListShape; the original keeps a strictly closer
     * fraction).
     * The early-out is the best so far below 1 (lowers it with each kept hit) */
    for (int i = 0; i < g_ndg; i++) {
        const DroppedGun *g = &g_dg[i];
        if (!g->on || g->body < 0 || !coll_filter(bl->layer, hk_body_layer(g->body))) continue;
        float fd, nd[3];
        if (hk_dump_ray(g->body, a, b, h->f < 1.0f ? h->f : 1.0f, h->f, &fd, nd)) {
            h->kind = HIT_DUMP;
            h->f = fd;
            memcpy(h->n, nd, 12);
            h->dump = i;
        }
    }
    for (int i = 0; i < g_nsol; i++) {
        Soldier *s = &g_sol[i];
        if (!coll_filter(bl->layer, s->body_layer)) continue;    /* the team's hit-capsule layer (29 / 0x33) */
        if (!s->Wm || !g_ct[s->ct].nbox || s->ragdoll) continue; /* (freed the collision set) */
        const float *cp = s->cap; /* the capsule body, unrotated ((0, 0, 1.25) .. 0) */
        float fc;
        if (!hk_ray_capsule_world(a, b, cp, 1.25f, 0.0f, 0.75f, &fc, NULL) || !(fc < (h->f < 1.0f ? h->f : 1.0f)))
            continue;
        float e[3] = { a[0] + 8.0f * (b[0] - a[0]), a[1] + 8.0f * (b[1] - a[1]), a[2] + 8.0f * (b[2] - a[2]) };
        float fb;
        int bx;
        if (!npc_ray_boxes(s, a, e, &fb, &bx, n)) continue;
        fb *= 8.0f;
        if (fb < h->f) {
            h->kind = HIT_NPC;
            h->f = fb;
            h->s = s;
            h->box = bx;
            memcpy(h->n, n, 12);
        }
    }
    shield_spheres(bl->layer, a, b, h);             /* the eye shields' spheres */
    if (g_area_ray && coll_filter(bl->layer, 51)) { /* the ParticleAreas' phantoms (layer 51) */
        float fa;
        int k = g_area_ray(g_area_ctx, a, b, &fa);
        if (k >= 0 && fa < h->f) {
            h->kind = HIT_AREA;
            h->f = fa;
            h->area = k;
            h->n[0] = h->n[1] = 0;
            h->n[2] = 1;
        }
    }
    if (g_aim_on && coll_filter(bl->layer, 2)) {
        float fp, np[3]; /* v0 (0, 0, r + 1), v1 (0, 0, r + 0.05) at the feet */
        if (hk_ray_capsule_world(a, b, g_cam_feet, g_pl_radius + 1.0f, g_pl_radius + 0.05f, g_pl_radius, &fp, np) &&
            fp < h->f) {
            h->kind = HIT_PLAYER;
            h->f = fp;
            memcpy(h->n, np, 12); /* the capsule's normal */
        }
    }
    BPF_ADD(1, bt1);
    if (h->kind == HIT_WORLD && h->comp <= -10 && g_obj_ghost && g_obj_ghost(-10 - h->comp)) {
        h->kind = HIT_NONE;
        return 0;
    }
    return h->kind != HIT_NONE;
}

/* ---- the damage telegram 0x2e: [2] the attacker's telegram target, [3] the
 * attacker, [8..10] a position (the attacker's, for knock-backs), [0xc] damage, [0xf] the hit count, [0x10] the
 * sector, [0x11] the damage type, [0x12] the zone, [0x13] the application (2 armour then health, 0 health only, 1
 * armour only), [0x14] the attacker's weapon type */
typedef struct {
    float damage;
    int count, sector, type, zone, mode;
    uint32_t wtype;
    int player;
    uint8_t flags;
    uint32_t snd;
    /* blast: [4],
     * pos: [8..10]; att_team: [3] (-1
     * none); att: [3] (its AI) */
    int blast;
    float pos[3];
    int att_team;
    EaglAgent *att;
    int hacker;
} DmgMsg;
/* a new message's fields (the hit count 1, the damage type -1, the rest 0); [0x15] flags (bit 0: the kill is a
 * blast death, the player's +0x4a4), [0x20] a death sound in place of PL_DEATH (the player's +0x12f0) */
static void dmg_init(DmgMsg *m) {
    memset(m, 0, sizeof(*m));
    m->count = 1;
    m->type = -1;
    m->att_team = -1;
    m->hacker = -1;
}
/* hacker: GERA's, the player who hacked the turret that fired (its AI +0x34), -1 none */
/* (and the root's inline kind 1): with my team not 1 and an attacker ([2]), its
 * WeaponScoringEvent {kind, [0x14] the weapon type}; a kill (2) also its ObjectScoringEvents: PerfectShot for the zone
 * 0 / 1 with a hit count below 2 and not the Deathtrap's type, ShotThroughWall for the damage type 0x21, Explosive for
 * 5 / 3 / 0x15. The attacker's handlers: the player's; a turret's WeaponScoringEvent
 * a kill gives its hacker (AI +0x34) EMHack; other attackers take none */
static void npc_score(const Soldier *s, const DmgMsg *m, int kind) {
    if (s->ag && s->ag->team == 1) return;
    if (!m->player) {
        if (m->hacker >= 0 && kind == 2) eagl_stats_object_event(m->hacker, ST_EMHACK);
        return;
    }
    eagl_stats_weapon_event(0, m->wtype, kind);
    if (kind != 2) return;
    if ((m->zone == 0 || m->zone == 1) && m->count < 2 && m->wtype != WT_DEATHTRAP)
        eagl_stats_object_event(0, ST_PERFECT);
    if (m->type == 0x21) eagl_stats_object_event(0, ST_THROUGHWALL);
    if (m->type == 5 || m->type == 3 || m->type == 0x15) eagl_stats_object_event(0, ST_EXPLOSIVE);
}
/* the zone table (17 x {joint name[0x20], zone}); = character */
static int hit_zone(const char *joint, int sector) {
    static const struct {
        const char *n;
        int z;
    } Z[17] = { { "JO_head", 1 },       { "JO_neck", 2 },     { "JO_wrist_R", 6 },  { "JO_elbow_R", 7 },
                { "JO_shoulder_R", 8 }, { "JO_wrist_L", 3 },  { "JO_elbow_L", 4 },  { "JO_shoulder_L", 5 },
                { "JO_thoracic", 12 },  { "JO_lumbar2", 11 }, { "JO_ankle_R", 16 }, { "JO_knee_R", 17 },
                { "JO_hip_R", 18 },     { "JO_ankle_L", 13 }, { "JO_knee_L", 14 },  { "JO_hip_L", 15 },
                { "JO_pelvis", 20 } };
    int z = -1;
    for (int i = 0; i < 17; i++)
        if (!strcmp(joint, Z[i].n)) {
            z = Z[i].z;
            break;
        }
    if (z < 0) return 0x7fffffff; /* (not in the table: the joint's hash comes back) */
    if (sector == 1) {
        if (z == 1) return 0;
        if (z == 0x14) return 0x13;
    }
    return z;
}
/* the hit's sector from the bullet's direction against the character's forward (row 1) and right (row 0) */
static int hit_sector(const float d[3], const float f[3], const float r[3]) {
    float x = d[0] * r[0] + d[1] * r[1] + d[2] * r[2];
    if (0.0f <= d[0] * f[0] + d[1] * f[1] + d[2] * f[2]) {
        if (-0.924f <= x) {
            if (x < -0.383f) return 6;
            if (0.924f < x) return 2;
            if (x <= 0.383f) return 1;
            return 7;
        }
    } else if (-0.924f <= x) {
        if (x < -0.383f) return 4;
        if (0.924f < x) return 2;
        if (x <= 0.383f) return 0;
        return 5;
    }
    return 3;
}
/* the bullet's damage type */
static int bullet_dtype(const Bullet *b) {
    uint32_t f = b->d->flags;
    if (f & 2) return 0x20;
    if ((f & 4) && (b->flags & 0x20)) return 0x21;
    if (f & 8) return 0x22;
    return (f & 0x20) ? 1 : -1;
}
static void npc_drop(Soldier *s);
/* with damage enabled (+0x5c); the NPCMutator's (its result is); mode != 0: the
 * armour absorbs damage at the scale = encounter +0x5b8 + squad +0x58. Both are created as 1.0, but the AI's frame
 * update (the object manager) rebuilds them every frame: the
 * encounter's as 0 plus its bonus effects, the squad's as 1 plus its bonus effects; without bonus effects the scale is
 * 1 (was 2, from the creation values; the minibosses' lists:
 * eagl_bonus_*). mode != 1: the health loses the rest (not below 0) */
/* +0x5b8 / +0x58 */
static double npc_bonus_armor(const Soldier *s) {
    return eagl_bonus_armor(s ? s->sq : NULL);
}
/* +0x5bc / +0x5c */
static double npc_bonus_damage(const Soldier *s) {
    return eagl_bonus_damage(s ? s->sq : NULL);
}
/* the knock-back's entry: the direction flat (z = 0) and normalised (x87 length, SSE
 * 1 / it); its dot with the forward (matrix +0x40, row 1) > 0.707: KnockFront, the landing point 1.5 m ahead; < -0.707
 * KnockBack (1.5 m behind); else by the right (row 0): KnockRight (1.5 m right) / KnockLeft. When the point is off the
 * AI network or in another zone (+7) than the character's area, KnockInPlace. */
static int npc_knock_entry(const Soldier *s, float d[3]) {
    d[2] = 0.0f;
    float l = (float)sqrt(((double)d[0] * d[0] + (double)d[1] * d[1]) + (double)d[2] * d[2]);
    if (l != 0.0f) {
        float k = 1.0f / l;
        d[0] = d[0] * k;
        d[1] = d[1] * k;
        d[2] = d[2] * k;
    }
    const float *R = &s->M[0], *F = &s->M[4];
    float df = (F[1] * d[1] + F[0] * d[0]) + F[2] * d[2];
    float dr = (R[1] * d[1] + R[0] * d[0]) + R[2] * d[2];
    const float *ax;
    float k;
    int entry;
    if (df > 0.7070000171661377f) {
        ax = F;
        k = 1.5f;
        entry = 0;
    } else if (-0.7070000171661377f <= df) {
        if (dr > 0.7070000171661377f) {
            ax = R;
            k = 1.5f;
            entry = 2;
        } else {
            ax = R;
            k = -1.5f;
            entry = 3;
        }
    } else {
        ax = F;
        k = -1.5f;
        entry = 1;
    }
    float p[3] = { ax[0] * k + s->pos[0], ax[1] * k + s->pos[1], ax[2] * k + s->pos[2] };
    if (g_nav && eagl_path_on_net(g_nav, p)) {
        int a0 = eagl_path_area(g_nav, s->pos), a1 = eagl_path_area(g_nav, p);
        if (a0 >= 0 && a1 >= 0 && g_nav->a[a0].zone == g_nav->a[a1].zone) return entry;
    }
    return 4;
}
/* (no_hook: third argument; only the root's 0xd9 handler passes 1, which skips the NPCMutator) */
static int npc_apply_damage_x(Soldier *s, float dmg, int mode, int no_hook) {
    if (!s->dmg_on) return 0;
    int r = s->mut.type && !no_hook ? mut_damage(s, &dmg) : 0;
    if (mode != 0 && 0.0f < s->armor) {
        /* the scale stored as a float, x the armour (x87: the compare against the unrounded product, the
         * float for the subtraction); the absorbed case divides by a fresh (the unrounded sum; the result rounded to float)
         */
        double sd = npc_bonus_armor(s), capx = (double)(float)sd * (double)s->armor;
        float cap = (float)capx;
        if ((double)dmg <= capx) {
            s->armor = (float)((double)s->armor - (double)dmg / sd);
            dmg = 0;
        } else {
            dmg = dmg - cap;
            s->armor = 0;
        }
    }
    if (mode != 1) {
        s->health -= dmg;
        if (s->health <= 0.0f) s->health = 0.0f;
    }
    return r;
}
static int npc_apply_damage(Soldier *s, float dmg, int mode) {
    return npc_apply_damage_x(s, dmg, mode, 0);
}
/* CFatalState Enter: the target object cleared, the encounter's counts, the behaviour ended
 * the action reset and request 0x1b (token 0x22, b 2, c 0: state 0x15 plays DeathAnimation), the guns'
 * firing off, MSGID_IDied, the NPCMutator's */
static void sm_msg_list(void *u, const char *field);
static void fatal_enter(Soldier *s);
static void npc_fatal(Soldier *s) {
    if (s->dead) return;
    s->dead = 1;
    fatal_enter(s);
}
/* CFatalState's Enter: no guard of its own, so a state that leaves for it again (CThrownState's Enter ends in
 * SetState("CFatalState")) runs all of it a second time on a soldier already dead: an Omen XR kill (the
 * 0x2e, then the 0x3e) sends its NPCDeathMessage list twice, as the Xbox does */
static void fatal_enter(Soldier *s) {
    if (s->sm) eagl_npcsm_fatal(s->sm); /* the behaviour ended, CFatalState */
    if (s->act) {
        eagl_action_clear(s->act);
        eagl_action_accept(s->act, 0x1b, 0x22, 2, 0);
    }
    /* the character's -- its proxy's phantom filter info = 0x1a (layer 26) written straight (no
     * updateCollisionFilterOnPhantom). Layer 26 meets only 0, 1 and the .cdb layers 35..40: the dying soldier stops
     * meeting the player (2) and other characters, and now meets layers 36 / 39 (the player-only .cdb sections); a
     * pair with the player's phantom it already had stays until their AABBs part (hkp_set_filter_info). Only
     * CFatalState's Enter calls it: CMeleeFatalState's deaths keep their layer */
    if (s->px) hkp_set_filter_info(s->px, g_cw, 0x1a);
    /* the state's (the root's): each CRC of the NPC's
     * NPCDeathMessage list as a user message (no once-flag; the death happens once) */
    sm_msg_list(s, "NPCDeathMessage");
    s->firing = 0;
    for (int k = 0; k < 4; k++)
        if (s->gun[k].d) gun_mode(&s->gun[k], 1, 0);
    /* NPCDied to the encounters: out of their target tables (what it saw
     * released) first; MSGID_IDied comes with MarkForDestroy (npc_aftermath) */
    if (s->ag) {
        eagl_percept_release_seen(s->ag);
        eagl_percept_npc_died(s->ag);
    }
    logf_("soldier %s: CFatalState (health 0): death request 0x1b (DeathAnimation), NPCDied",
          ((const BpdObject *)s->npc)->name);
    /* 2 DEATH, 4 SQUISH (a Deathtrap's) */
    sm_speech(s, s->ai284 ? s->ai284 : 2);
    mut_death(s); /* the NPCMutator's */
}
/* CThrownState's Enter, the character's part after AI mode 8: +0xa94 = 0, +0xd1c = 0; the impulse's
 * centre = JO_lumbar2 (its model point through the world matrix) + (-0.5 x the unit direction) (the ragdoll pending,
 * every body kicked at half strength);
 * health 0; the stimulus; DEATH; then SetState(CFatalState): its Exit (sm_thrown_exit) and CFatalState's Enter
 * (npc_fatal: DEATH
 * again, the request 0x1b whose death state starts the pending ragdoll) */
static void sm_thrown(void *u, const float dir[3], float power) {
    Soldier *s = u;
    s->gag_force_aim = 0;
    s->gag_head_track = 0;
    float P[3] = { s->M[12], s->M[13], s->M[14] };
    int j = s->Wm ? eagl_skel_find(&g_ct[s->ct].skel, "JO_lumbar2") : -1;
    if (j >= 0) ea_joint_point(&s->Wm[j][12], s->M, P);
    float d0 = dir[0], d1 = dir[1], d2 = dir[2];
    float l = (float)sqrt(((double)d2 * d2 + (double)d1 * d1) + (double)d0 * d0); /* x87 */
    if (l != 0.0f) {
        float k = 1.0f / l;
        d0 = k * d0;
        d1 = d1 * k;
        d2 = d2 * k;
    }
    float c[3] = { P[0] + (0.0f - d0 * 0.5f), P[1] + (0.0f - d1 * 0.5f), P[2] + (0.0f - d2 * 0.5f) };
    s->rd_pending = 1;
    memcpy(s->rd_center, c, 12);
    s->rd_flag = 1;
    s->rd_power = power;
    s->rd_d00 = 0;
    s->rd_d04 = 0;
    s->health = 0.0f;
    if (s->ag) s->ag->hp = 0.0f;
    logf_(
        "soldier %s: thrown (CThrownState): the ragdoll pending, centre (%.2f %.2f %.2f) = JO_lumbar2 - 0.5 x (%.3f %.3f %.3f), "
        "power %.2f, every body",
        ((const BpdObject *)s->npc)->name, c[0], c[1], c[2], d0, d1, d2, power);
    eagl_chars_noise(OWNER_PLAYER, s->pos, EAGL_NOISE_IMPACT, 10.0f);
    sm_speech(s, 2);
    if (s->dead)
        fatal_enter(s); /* already dead (an Omen XR kill): CFatalState again */
    else
        npc_fatal(s);
}
static void sm_thrown_exit(void *u) { /* (+0x282 = 0: a flag only the player's physics reads) */
    Soldier *s = u;
    s->gag_force_aim = 1;
    s->gag_head_track = 1;
    if (s->act) eagl_action_clear(s->act);
}
static void npc_fire_setup(Soldier *s, float damage, int chance);
/* ---- the grenade and RPG behaviours' host */
/* +0xc (BulletType) ->: the ThrownBulletTuning's BlastRadius (+0x68). Every
 * archetype with the grenade / RPG behaviours has its slot's weapon; 0 for one without (the original would read the
 * missing record's +0xc) */
static float sm_slot_radius(void *u, const char *slot) {
    const Soldier *s = u;
    const char *crp = s->arch ? bpd_str(s->arch, slot) : NULL;
    const NpcWpnDef *d = crp && *crp ? npc_wpn_def(crp_type(crp)) : NULL;
    const EaglThrownDef *td = d ? eagl_thrown_def(d->t.bullet_type) : NULL;
    if (!td) {
        NPC_ONCE("soldier %s: %s has no thrown bullet (BlastRadius 0)", ((const BpdObject *)s->npc)->name, slot);
        return 0.0f;
    }
    return td->blast_radius;
}
/* GlobalAITuning's MaxGrenadeThrowDistance (the class loader keeps the object); 15
 * without the object, 0 without the field (every campaign level has the object with 15) */
static float sm_max_throw(void *u) {
    (void)u;
    for (uint32_t i = 0; g_bpd && i < g_bpd->nobj; i++)
        if (!strcmp(g_bpd->obj[i].cls, "GlobalAITuning"))
            return bpd_get_float(g_bpd, &g_bpd->obj[i], "MaxGrenadeThrowDistance", 0.0f);
    return 15.0f;
}
/* loop: the AI list's NPC AIs but this one, the ones the thrower's team is not an
 * enemy of, not attached to a partner (+0xd00: the meat shield's hostages; its partner always
 * has an AI), within r of t: r x r (x87) above the squared distance from their position (+0x30 block +0x10) */
static int sm_friend_near(void *u, const float t[3], float r) {
    const Soldier *me = u;
    for (int i = 0; i < g_nsol; i++) {
        const Soldier *o = &g_sol[i];
        if (o == me || !o->ag || !o->sm || !me->ag) continue;
        if (eagl_hear_hostile(o->ag->team, me->ag->team)) continue;
        if (o->ms_partner) continue;
        const float *p = o->ag->pos;
        double z = (double)p[2] - t[2], y = (double)p[1] - t[1], x = (double)p[0] - t[0];
        if ((double)r * r > (x * x + y * y) + z * z) return 1;
    }
    return 0;
}
/* a Havok world ray on layer 0x21's filter from a to b, the character's own
 * collidable at 0xff for the cast. Layer 0x21 pairs only with the world's sections, the placed
 * objects (1) and 0x2a (a meat-shield hostage's proxy: not in GERA's ray); the characters' 2 / 3 / 0x1d never */
static int sm_ray21(void *u, const float a[3], const float b[3], float *f) {
    const Soldier *me = u;
    float n[3], best = 1.0f, t;
    int hit = g_wray && g_wray(g_wray_ctx, a, b, 0x21, &t, n);
    if (hit) best = t;
    /* the held hostages' proxies (layer 0x2a, which 0x21 pairs with: player.c coll_filter): an NPC's
     * sphere of 0.3 at its phantom's position, the caster's own collidable left out (0xff for the cast) */
    for (int i = 0; i < g_nsol; i++) {
        const Soldier *o = &g_sol[i];
        if (o == me || !o->px || o->px->layer != 0x2a || !coll_filter(0x21, 0x2a)) continue;
        const float *c = o->px->pos;
        int ok = o->px->za == o->px->zb ? hk_ray_sphere_world(a, b, c, o->px->radius, &t, n) /* (an hkSphereShape) */
                                        : hk_ray_capsule_world(a, b, c, o->px->zb, o->px->za, o->px->radius, &t, n);
        if (ok && t < best) {
            best = t;
            hit = 1;
        }
    }
    if (hit && f) *f = best;
    return hit;
}
/* on 0 every gun hidden and both hands emptied,
 * then WeaponSlot2's gun at lt_hand (HoldPointNameA) and WeaponSlot1's at rt_hand (HoldPointNameB), the last one the
 * hand +0xd94 with its muzzle locator; on 1 with a GrenadeSlot weapon: the hand's gun off (lt_hand for 2,
 * else rt_hand) and hidden, the grenade there (HoldPointNameA / B by the hand), shown, the hand 2
 */
static void npc_detach(Soldier *s, int slot) {
    s->att[slot].on = 0;
    if (s->muz_slot == slot) s->muz_on = 0; /* +0xad0 == the slot: +0xacc = 0 */
}
static void sm_grenade_hand(void *u, int on, uint32_t hand) {
    Soldier *s = u;
    uint32_t ha = s->aset ? (uint32_t)bpd_get_int(g_bpd, s->aset, "HoldPointNameA", 0) : 0,
             hb = s->aset ? (uint32_t)bpd_get_int(g_bpd, s->aset, "HoldPointNameB", 0) : 0;
    if (on == 0) {
        npc_detach(s, 0);
        npc_detach(s, 1);
        for (int k = 0; k < 4; k++) s->gun[k].shown = 0;
        int k = -1;
        if (s->gun[1].d && npc_attach(s, 1, 1, ha)) {
            s->gun[1].shown = 1;
            k = 1;
        }
        if (s->gun[0].d && npc_attach(s, 0, 0, hb)) {
            s->gun[0].shown = 1;
            k = 0;
        }
        if (k < 0) return;
        s->hand = k;
        npc_muzzle_attach(s, k, k);
        return;
    }
    if (on != 1 || !s->gun[2].d) return;
    int slot = hand == 2 ? 1 : 0;
    npc_detach(s, slot);
    s->gun[slot].shown = 0; /* (+0x78) */
    if (npc_attach(s, slot, 2, slot == 1 ? ha : hb)) s->gun[2].shown = 1;
    s->hand = 2;
    npc_muzzle_attach(s, 2, slot);
    logf_("soldier %s: grenade in the %s hand", ((const BpdObject *)s->npc)->name, slot ? "left" : "right");
}
static void sm_fire_power(void *u, float power) {
    npc_fire_setup(u, power, 0);
}
static void sm_head_point(void *u, const float p[3]) {
    memcpy(((Soldier *)u)->look, p, 12);
} /* +0xaa0 */
static void sm_head_hold(void *u, int on, int req) { /* +0xab0, then */
    Soldier *s = u;
    s->look_on = (uint8_t)on;
    if (req) npc_vt278(s, 1);
}
static void sm_head_track(void *u, int on) {
    ((Soldier *)u)->gag_head_track = (uint8_t)on;
} /* +0xd1c */
static int sm_nav_point_ok(void *u, const float p[3]) { /* test (zone +7) */
    const Soldier *s = u;
    if (!g_nav || !s->ag) return 0;
    int a0 = eagl_path_area(g_nav, s->ag->pos), a1 = eagl_path_area(g_nav, p);
    return a0 >= 0 && a1 >= 0 && eagl_path_on_net(g_nav, p) && g_nav->a[a0].zone == g_nav->a[a1].zone;
}
static int sm_grenade_count(void *u) {
    (void)u;
    return g_nglive;
}
static int sm_grenade_at(void *u, int i) {
    (void)u;
    return i >= 0 && i < g_nglive ? g_glive[i] : 0;
}
static int sm_grenade_get(void *u, int id, float pos[3], float v[3], float *r, int *team) {
    (void)u;
    const EaglThrown *o = eagl_thrown_by_id(id);
    if (!o || !o->d) return 0;
    /* +0xa0, +0x2b0 */
    memcpy(pos, &o->M[12], 12);
    memcpy(v, o->v, 12);
    *r = o->d->blast_radius;
    const EaglAgent *a = owner_ai(o->owner);
    *team = a ? a->team : -1;
    return 1;
}
static int sm_move_to_ex(void *u, const float p[3], int mode, float lead, int partial) {
    Soldier *s = u;
    if (lead >= 0.0f) s->ai.mc.lead = lead;         /* movement +0x894 */
    eagl_ai_set_destination(&s->ai, p, mode, 0);
    return eagl_ai_replan(&s->ai, s->pos, partial);
}
static int sm_char_pos(void *u, float p[3]) {
    const Soldier *s = u;
    memcpy(p, &s->M[12], 12);
    return 1;
}
/* ---- melee: the soldier's side of the NPC state machine's melee states */
static void sm_damage(void *u, float d, int mode) { /* root */
    Soldier *s = u;
    float h0 = s->health;
    npc_apply_damage(s, d, mode);
    logf_("soldier %s: melee damage %.2f (mode %d): health %.2f -> %.2f", ((const BpdObject *)s->npc)->name, d, mode,
          h0, s->health);
}
static float sm_health(void *u) {
    return ((Soldier *)u)->health;
}
static double melee_clock(void);
static float sm_now(void *u) {
    (void)u;
    return (float)melee_clock();
}
/* CMeleeFatalState's Enter: health 0, dead; the guns stop (the melee death animations carry no cb2b: nothing
 * is dropped) */
static void sm_melee_fatal(void *u) {
    Soldier *s = u;
    s->health = 0.0f;
    if (s->dead) return;
    s->dead = 1;
    s->firing = 0;
    for (int k = 0; k < 4; k++)
        if (s->gun[k].d) gun_mode(&s->gun[k], 1, 0);
    sm_msg_list(s, "NPCDeathMessage"); /* as CFatalState's */
    logf_("soldier %s: CMeleeFatalState: request 0x1a (MeleeDeath:%s)", ((const BpdObject *)s->npc)->name,
          s->sm ? s->sm->hit_reaction : "?");
}
/* CMeleeStunnedState Enter (on = 0) / Exit (on = 1): +0xa94 CanForceAim, +0xd1c HeadTrackPlayer,
 * on entry the speech */
static void sm_stunned(void *u, int on) {
    Soldier *s = u;
    s->gag_force_aim = (uint8_t)on;
    s->gag_head_track = (uint8_t)on;
    npc_vt274(s, on);
    logf_("soldier %s: %s (CanForceAim / HeadTrackPlayer %d; aim tracker %d)", ((const BpdObject *)s->npc)->name,
          on ? "stun over" : "stunned", on, on);
    if (on) return;
    /* the entry's character (attached to it) Melee_NPC_Punch_lg, then STUN */
    if (g_vo_on && g_vo.play_owned) g_vo.play_owned(eagl_crc32("Melee_NPC_Punch_lg"), s->pos, s->npc, 0);
    sm_speech(s, 8);
}
/* ------------------------------------------------------------------ the meat shield's character side */
/* the player's camera matrix (M160 x M40; rows right, fwd, up, pos) */
static float g_pl_cam[16];
static int g_pl_cam_ok;
static EaglAgent *g_fpv_src; /* the sender of the FirstPersonViewScript message being handled */
/* the field overlay's particles' parents (eye_field_pfx below): the character's key and the overlay's matrix */
typedef struct {
    const EaglAgent *key;
    const float *J;
} FieldPfxCtx;
static FieldPfxCtx g_fpctx[8];
static int g_nfpctx;
static const char *sol_name(const Soldier *s) {
    return s ? ((const BpdObject *)s->npc)->name : "?";
}
/* the partner's matrix (rows right, forward, up, position): for modes 2 / 5 (the player: its camera matrix), (the world
 * matrix) otherwise */
static int ms_partner_matrix(const Soldier *s, float P[16]) {
    const EaglAgent *a = s->ms_partner;
    if (!a) return 0;
    if (a == &g_pl_ag) {
        if ((s->ms_mode == 2 || s->ms_mode == 5) && g_pl_cam_ok) {
            memcpy(P, g_pl_cam, 64);
            return 1;
        }
        const float *f = g_pl_ag.fwd;
        float M[16] = { f[1],           -f[0],          0, 0, f[0], f[1], 0, 0, 0, 0, 1, 0, g_pl_ag.pos[0],
                        g_pl_ag.pos[1], g_pl_ag.pos[2], 1 };
        memcpy(P, M, 64);
        return 1;
    }
    const Soldier *o = sol_by_agent(a);
    if (!o) return 0;
    memcpy(P, o->M, 64);
    return 1;
}
/* character: placed by the partner. Modes 1 / 2 / 4: the heading of the offset x matrix (atan2 of
 * its right row; a half turn when flipped); modes 1 / 2 / 3: the position t x the matrix's rows + its translation; 4
 * keeps the position */
static void ms_apply(Soldier *s) {
    float P[16];
    if (!s->ms_mode || s->ms_mode == 6 || !ms_partner_matrix(s, P)) return;
    if (s->ms_mode == 1 || s->ms_mode == 2 || s->ms_mode == 4) {
        float y = atan2f(P[1], P[0]) + (s->ms_flip ? (float)M_PI : 0.0f);
        while (y > (float)M_PI) y -= 2.0f * (float)M_PI;
        s->facing = y;
    }
    s->ms_pitch = 0.0f;
    if (s->ms_mode == 2) {
        /* second block (modes 2 / 5): first angle, asin(-row 1 z) (the camera's pitch, + down;
         * +-pi/2 when row 0 z >= 1 / <= -1), negated when turned, then the matrix = (an X rotation) x it:
         * the hostage pitches with the camera. (Mode 5 has an NPC partner, whose is the empty: not
         * applied.) */
        float a = !(P[2] < 1.0f) ? 1.5707963705062866f : -1.0f < P[2] ? asinf(-P[6]) : -1.5707963705062866f;
        if (s->ms_flip) a = 0.0f - a;
        s->ms_pitch = 0.0f - a;
    }
    if (s->ms_mode != 4)
        for (int k = 0; k < 3; k++)
            s->pos[k] = s->ms_t[0] * P[k] + s->ms_t[1] * P[4 + k] + s->ms_t[2] * P[8 + k] + P[12 + k];
}
/* the character update's placement for the attached modes, and mode 6's move; the proxy follows
 */
static int ms_step(Soldier *s, float vb) {
    if (!s->ms_mode) return 0;
    /* tail: the target matrix +0x240, +0x238 v-blanks */
    if (s->ms_mode == 6) {
        s->facing = s->ms_to_yaw; /* the rotation rows copied every step */
        /* the position: (target - it) / the v-blanks left; then -= the step's */
        if (0.0f < s->ms_ldur) {
            float f = 1.0f / s->ms_ldur;
            for (int k = 0; k < 3; k++) s->pos[k] += (s->ms_to[k] - s->pos[k]) * f;
            s->ms_ldur -= vb;
        }
    } else
        ms_apply(s);
    if (s->px) hkp_set_position(s->px, s->pos);
    s->vz = 0.0f;
    return 1;
}
static void sm_ms_attach(void *u, EaglAgent *partner, int mode, int flip, const float t[3]) {
    Soldier *s = u;
    s->ms_partner = partner;
    s->ms_mode = mode;
    s->ms_flip = flip;
    memcpy(s->ms_t, t, 12);
    if (mode != 0 && mode != 2 && mode != 4 && !s->ms_kept) { /* the layer kept (+0x33ec), 0x2a; the hit body 0x1d */
        s->ms_kept = 1;
        /* (+0x150) */
        s->ms_kept_layer = s->char_layer;
        s->ms_kept_body = s->body_layer;
        s->char_layer = 0x2a;
        if (s->px) s->px->layer = 0x2a;
        s->body_layer = 0x1d;
    }
    logf_("soldier %s: attached to %s, mode %d%s, offset (%.3f %.3f %.3f)", sol_name(s),
          partner == &g_pl_ag ? "the player" : sol_name(sol_by_agent(partner)), mode, flip ? " (turned)" : "", t[0],
          t[1], t[2]);
    ms_step(s, 0.0f);
}
static void sm_ms_detach(void *u) {
    Soldier *s = u;
    if (s->ms_mode) logf_("soldier %s: detached (mode %d)", sol_name(s), s->ms_mode);
    /* (GERA log: the released hostage's height against the player's) */
    if (s->ms_mode == 2 && s->ms_partner == &g_pl_ag) {
        if (g_log) s->rel_log = 40;
        logf_("soldier %s: released at (%.3f %.3f %.3f): player feet (%.3f %.3f %.3f), camera z %.3f (feet + %.3f), "
              "camera pitch %.1f deg, hostage feet - player feet %.3f, z from the animation %d",
              sol_name(s), s->pos[0], s->pos[1], s->pos[2], g_cam_feet[0], g_cam_feet[1], g_cam_feet[2], g_pl_cam[14],
              g_pl_cam[14] - g_cam_feet[2], asinf(fmaxf(-1.0f, fminf(1.0f, g_pl_cam[6]))) * 57.29578f,
              s->pos[2] - g_cam_feet[2], s->z_anim);
    }
    s->ms_partner = NULL;
    s->ms_mode = 0;
    if (s->ms_kept && 0.1f < s->health) { /* the kept layer back while alive */
        s->char_layer = s->ms_kept_layer;
        if (s->px) s->px->layer = s->ms_kept_layer;
        s->body_layer = s->ms_kept_body;
    }
    s->ms_kept = 0;
    if (s->px) hkp_set_position(s->px, s->pos);
}
static void sm_ms_layer(void *u, int layer) { /* character */
    Soldier *s = u;
    /* 0x1f, the hit body none */
    if (layer < 0) {
        s->char_layer = 0x1f;
        if (s->px) s->px->layer = 0x1f;
        s->body_layer = 0xff;
        /* the body and head render nodes' bucket (+0x74, node) 0x1e, the viewmodel's
         * after the 0x1d depth / stencil clear: the held hostage is drawn with the arms. Only the melee
         * deaths' cb27 puts it back (7) */
        s->vm_bucket = 1;
        return;
    }
    s->char_layer = (uint32_t)layer;
    if (s->px) s->px->layer = (uint32_t)layer;
    if (s->body_layer == 0xff) s->body_layer = s->team_hint == 6 ? 0x33 : 29; /* (the hit capsule back) */
}
static void sm_ms_flags(void *u, int on) {
    Soldier *s = u;
    s->gag_force_aim = s->gag_head_track = (uint8_t)on;
    npc_vt274(s, on);
}
static void sm_grenade_hand(void *u, int on, uint32_t hand);
/* character:
 *  - 1: both hands emptied (on "rt_hand" / "lt_hand"), then each of the four guns hidden and each system of its +0x2c0
 * list given, which is, a ret 4 in both particle
 *    the hack's systems stay alive and attached to the gun, which no longer
 *    follows the hand (its last world matrix), until the hack ends (0x8c -> the root's: CMeatshieldedState's
 *    table has no 0x8c row) or the gun is destroyed;
 *  - 0: (+0xd98 is only ever written 0): the guns back in the
 *    hands; the shown guns' systems (the same no-op). */
static void sm_ms_hide(void *u, int hide) {
    Soldier *s = u;
    s->ms_hide = (uint8_t)(hide != 0);
    if (hide) {
        npc_detach(s, 0);
        npc_detach(s, 1);
        for (int k = 0; k < 4; k++) s->gun[k].shown = 0;
    } else
        sm_grenade_hand(s, 0, 1);
}
static void sm_set_health(void *u, float h) {
    Soldier *s = u;
    s->health = h;
    if (s->ag) s->ag->hp = h;
}
/* root: each CRC of the NPC's NPCDamageMessage list (t6) as a user message, the
 * NPC the sender, on the bus; once per NPC (root +0x2c, kept by the state machine) */
static void sm_msg_list(void *u, const char *field) { /* root field */
    Soldier *s = u;
    const BpdObject *o = s->npc;
    uint32_t ty = 0;
    const void *v = bpd_field_typed(g_bpd, o, field, &ty);
    uint32_t off = 0;
    if (v) memcpy(&off, v, 4);
    if (!v || ty != 6 || off == 0xFFFFFFFFu || off + 4 > g_bpd->size) return;
    uint32_t n;
    memcpy(&n, g_bpd->file + off, 4);
    for (uint32_t k = 0; k < n && off + 8 + 4 * k <= g_bpd->size; k++) {
        uint32_t crc;
        memcpy(&crc, g_bpd->file + off + 4 + 4 * k, 4);
        logf_("soldier %s: %s #%08x", o->name, field, (unsigned)crc);
        if (g_gh_on && g_gh.user_msg) g_gh.user_msg(g_gh.ctx, crc);
    }
}
/* the NPC shield object's (NPC_Eye_Shield_On, NPC_Eye_Energy_Loop through on the character's
 * node, +0x1d0 / +0x1e0) and */
static void sm_shield_snd(void *u, int on) {
    Soldier *s = u;
    for (int k = 0; k < 2; k++)
        if (s->sh_snd[k]) {
            if (g_snd_stop) g_snd_stop(s->sh_snd[k]);
            s->sh_snd[k] = 0;
        }
    if (!on) return;
    s->sh_snd[0] = g_snd_play ? g_snd_play(eagl_crc32("NPC_Eye_Shield_On"), s->pos) : 0;
    s->sh_snd[1] = g_snd_play ? g_snd_play(eagl_crc32("NPC_Eye_Energy_Loop"), s->pos) : 0;
}
static void fpv_root_shock(const EaglNpcMelee *m);
/* a discharge (0x57 with the melee message) to an agent: the player's FirstPersonViewScript, an NPC's root */
static void sm_shock(void *u, EaglAgent *to, const EaglNpcMelee *m) {
    Soldier *s = u;
    if (!to || to == &g_pl_ag) {
        if (g_vm_ok) fpv_root_shock(m);
        return;
    }
    Soldier *t = sol_by_agent(to);
    if (!t || !t->sm) return;
    logf_("soldier %s: discharge %.1f at %s (0x57)", ((const BpdObject *)s->npc)->name, m->damage,
          ((const BpdObject *)t->npc)->name);
    EaglNpcMsg msg = { NPCSM_EYE_SHOCK, s->ag, 0, m };
    eagl_npcsm_send(t->sm, &msg);
}
static int npc_knock_entry(const Soldier *s, float d[3]);
static int sm_knock_entry(void *u, const float d[3]) {
    float e[3] = { d[0], d[1], d[2] };
    return npc_knock_entry(u, e);
}
/* on a gun: every system of its +0x2c0 list removed, the count +0x2bc = 0. Callers: the hack's end
 * the player's, and the gun's destructor (a death drop's, the character's end) */
static void gun_pfx_kill(NpcGun *g) {
    for (int i = 0; i < g->npfx; i++)
        if (g_parts) eagl_parts_kill(g_parts, g->pfx[i]);
    g->npfx = 0;
}
static void sm_hack_end(void *u) {
    Soldier *s = u;
    for (int k = 0; k < 4; k++) gun_pfx_kill(&s->gun[k]);
}
static void sm_dmg_msg(void *u) {
    Soldier *s = u;
    const BpdObject *o = s->npc;
    uint32_t ty = 0;
    const void *v = bpd_field_typed(g_bpd, o, "NPCDamageMessage", &ty);
    uint32_t off = 0;
    if (v) memcpy(&off, v, 4);
    if (!v || ty != 6 || off == 0xFFFFFFFFu || off + 4 > g_bpd->size) return;
    uint32_t n;
    memcpy(&n, g_bpd->file + off, 4);
    for (uint32_t k = 0; k < n && off + 8 + 4 * k <= g_bpd->size; k++) {
        uint32_t crc;
        memcpy(&crc, g_bpd->file + off + 4 + 4 * k, 4);
        logf_("soldier %s: NPCDamageMessage #%08x", o->name, (unsigned)crc);
        if (g_gh_on && g_gh.user_msg) g_gh.user_msg(g_gh.ctx, crc);
    }
}
static void sm_user_msg(void *u, const char *msg) {
    (void)u;
    if (g_gh_on && g_gh.user_msg) g_gh.user_msg(g_gh.ctx, eagl_crc32(msg));
}
static void fpv_msg_from(EaglAgent *src, int id);
static void sm_send(void *u, EaglAgent *to, int id) { /* (a telegram to the agent) */
    Soldier *s = u;
    if (to == &g_pl_ag) {
        fpv_msg_from(s->ag, id);
        return;
    }
    Soldier *o = sol_by_agent(to);
    if (o && o->sm) {
        EaglNpcMsg m = { id, s->ag, 0, NULL };
        eagl_npcsm_send(o->sm, &m);
    }
}
static int sm_is_player(void *u, const EaglAgent *a) {
    (void)u;
    return a == &g_pl_ag;
}
static void sm_target_clear(void *u) {
    Soldier *s = u;
    if (s->ag) eagl_percept_clear(s->ag);
}
static void sm_act_accept_field(void *u, int id, int tok, int b, const char *f) {
    Soldier *s = u;
    if (s->act) eagl_action_accept_field(s->act, id, tok, b, f);
}
static void sm_act_accept(void *u, int id, int tok, int b, int c) {
    Soldier *s = u;
    if (s->act) eagl_action_accept(s->act, id, tok, b, c);
}
static void sm_act_end_entry(void *u) {
    Soldier *s = u;
    if (s->act) eagl_action_entry_done(s->act);
}
static EaglNpcSM *sm_npc_sm(void *u, const EaglAgent *a) {
    (void)u;
    Soldier *o = sol_by_agent(a);
    return o ? o->sm : NULL;
}
/* NPC phantoms (3) never meet each other */
static void sm_collide_pair(void *u, EaglAgent *o, int on) {
    (void)u;
    (void)o;
    (void)on;
}
/* the hostage moved in front of its captor over 20 v-blanks (mode 6): the captor's rotation, its position plus
 * the offset (-0.08418, 1.05133, 0) in its frame */
static void sm_ms_place(void *u, EaglAgent *captor) {
    Soldier *s = u, *c = sol_by_agent(captor);
    if (!c) return;
    static const float O[3] = { -0.09031999856233597f + 0.006140000186860561f,
                                0.3601199984550476f + 0.6912099719047546f, 0.0f };
    for (int k = 0; k < 3; k++) s->ms_to[k] = O[0] * c->M[k] + O[1] * c->M[4 + k] + O[2] * c->M[8 + k] + c->M[12 + k];
    s->ms_to_yaw = c->facing; /* the captor's rotation (keeps its rows) */
    /* character */
    s->ms_ldur = 20.0f;
    s->ms_mode = 6;
    logf_("soldier %s: meat shield: placed in front of %s over 20 v-blanks, at (%.2f %.2f %.2f)", sol_name(s),
          sol_name(c), s->ms_to[0], s->ms_to[1], s->ms_to[2]);
}
static void sm_aim_joints(void *u, int on) {
    npc_aim_joints(u, on);
}
/* (kept in the state machine's bb) */
static void sm_var(void *u, const char *n, float v) {
    (void)u;
    (void)n;
    (void)v;
}
static void sm_force_aim(void *u, int on) {
    ((Soldier *)u)->gag_force_aim = (uint8_t)on;
} /* +0xa94 (CanForceAim) */
static int sm_speaking(void *u) {
    Soldier *s = u;
    return g_vo_on && g_vo.speaking ? g_vo.speaking(s->npc) != 0 : 0;
}
static int sm_player_pos(void *u, float p[3]) {
    (void)u;
    if (!g_pl_ag_on) return 0;
    memcpy(p, g_pl_ag.pos, 12);
    return 1;
}
static int sm_callout_plt(void *u, uint32_t *alias) {
    (void)u;
    return g_co_find ? g_co_find(g_co_ctx, alias) : -1;
}
static void sm_callout_spent(void *u, int plt) {
    (void)u;
    if (g_co_spent) g_co_spent(g_co_ctx, plt);
}
static void sm_say_alias(void *u, uint32_t alias) {
    npc_say((Soldier *)u, 1, alias);
}
/* ---- the death traps: Action_UseInteractiveObject's host */
static EaglCharsUio g_uio;
static int g_uio_on;
void eagl_chars_set_uio(const EaglCharsUio *h) {
    g_uio_on = h != NULL;
    if (h) g_uio = *h;
}
static float sm_uio_weight(void *u) {
    Soldier *s = u;
    return g_uio_on && g_uio.weight ? g_uio.weight(g_uio.ctx, s->npc) : 0.0f;
}
static int sm_uio_claim(void *u, float spot[3]) {
    Soldier *s = u;
    return g_uio_on && g_uio.claim ? g_uio.claim(g_uio.ctx, s->npc, spot) : -1;
}
static void sm_uio_use(void *u, int trig) {
    Soldier *s = u;
    if (g_uio_on && g_uio.use) g_uio.use(g_uio.ctx, s->npc, trig);
}
static const char *sm_uio_anim(void *u, int trig, int exit) {
    (void)u;
    return g_uio_on && g_uio.anim ? g_uio.anim(g_uio.ctx, trig, exit) : "";
}
static uint32_t sm_uio_alias(void *u, int trig) {
    (void)u;
    return g_uio_on && g_uio.alias ? g_uio.alias(g_uio.ctx, trig) : 0;
}
static void sm_act_post_field(void *u, int id, int tok, int b, const char *f) {
    Soldier *s = u;
    if (s->act) eagl_action_post_field(s->act, id, tok, b, f);
}
static void sm_say_owned(void *u, uint32_t alias) { /* character */
    Soldier *s = u;
    uint32_t h = g_vo_on && g_vo.play_owned ? g_vo.play_owned(alias, s->pos, s->npc, 0) : 0;
    logf_("soldier %s: sound #%08x on it%s", ((const BpdObject *)s->npc)->name, (unsigned)alias,
          h ? "" : " (not played)");
}
/* a user message on the level's bus: every soldier's state machine is a listener (in the root ctor).
 * No state's map has the field-named messages, so they reach the root's: MakeInvulnerable: root +0x5c = 0
 * (no damage: the original returns at once) and AI +0x3390 = 0; MakeVulnerable: both 1. (AI +0x3390 has no reader
 * in the executable; the MakeInvulnerable entry, registered first, would win were both names the same: none is. The
 * empty fields' id 0 is never broadcast.) Campaign: 1_91 Dr. No (DrNO_Invunerable from DrNO_Inunerable_Trig's
 * UserOnPlayerEnter; DrNO_Vulnerable from the DrNO_Enc_001 GEAR's CSendUserMessageAction, which also sets off the
 * DR_NO_Shield mech's SuicideMessage); 1_3's four 2ndBalcony soldiers (no sender found in the level) */
/* Action_Vanish (0x19d, CGagState): the NPCMutator's (then MSGID_IDied and the
 * object destroyed: the script's side); marked destroyed, so the spawner's removal sends it no 0x239 */
void eagl_chars_npc_vanish(const void *npc) {
    Soldier *s = sol_of(npc);
    if (!s || s->destroyed) return;
    if (s->sm && eagl_npcsm_state(s->sm) != NPCSM_GAG) { /* 0x19d is only in CGagState's table */
        logf_("soldier %s: Action_Vanish outside CGagState: 0x19d not handled (GERA still removes it)", sol_name(s));
        return;
    }
    mut_death(s);
    s->destroyed = 1;
}
void eagl_chars_user_message(uint32_t crc) {
    if (!crc) return;
    for (int i = 0; i < g_nsol; i++) {
        Soldier *s = &g_sol[i];
        if (!s->sm || s->destroyed) continue;
        if (crc == s->inv_msg) {
            s->dmg_on = 0;
            logf_("soldier %s: MakeInvulnerable: no damage", sol_name(s));
        } else if (crc == s->vul_msg) {
            s->dmg_on = 1;
            logf_("soldier %s: MakeVulnerable: damage on", sol_name(s));
        }
    }
}
void eagl_chars_force_behavior(EaglAgent *ag, uint32_t crc) { /* ForceBehavior */
    for (int i = 0; i < g_nsol; i++)
        if (g_sol[i].ag == ag && g_sol[i].sm) {
            EaglNpcMsg m = { NPCSM_FORCE_BEHAVIOR, NULL, crc, NULL };
            eagl_npcsm_send(g_sol[i].sm, &m);
            return;
        }
}
static float npc_frand(void *u, float lo, float hi) { /* on the game's generator */
    (void)u;
    uint32_t r = g_rand ? g_rand(g_randctx) : 0;
    return (hi - lo) * (float)(int32_t)(r & 0x7fffffffu) * 4.656612873e-10f + lo;
}
static const char *npc_hit_reaction(void *u) {
    const Soldier *s = u;
    return s->sm ? s->sm->hit_reaction : NULL;
}
static void npc_melee_op(void *u, int op, int p) {
    Soldier *s = u;
    if (op == EAGL_MELEE_TORSO) {
        npc_vt274(s, p);
        return;
    } /* (the shooting states) */
    if (op == EAGL_MELEE_A95) {
        s->a95 = (uint8_t)p;
        return;
    } /* +0xa95 */
    if (op == EAGL_MELEE_SPEECH)
        sm_speech(s, p);
    else if (op == EAGL_MELEE_DEATH_ENTER) {
        s->gag_force_aim = 0;                /* +0xa94 = 0 */
        npc_vt278(s, 0);                     /* (the action sets its +0x14c) */
    }
}
/* the NPC AI's SetTeam: the target cleared; team 2 (from another team) tells the
 * stats tracker (an enemy spawned); the character's layer hint and
 * proxy filter (3 for team 2, 6 for team 1, else 0xff) and its hit
 * capsule (0x1d / 0x33 / 0xff); the four weapon slots' layers (+0xd84: from the hint;
 * GERA derives a gun's layer from team_hint when it fires, gun_layer); the sensor's team mask
 * (+0xb14 +0x1c +0x18 = 0) */
static void npc_set_team(Soldier *s, int team) {
    if (!s->ag) return;
    int was = s->ag->team;
    int hint = team == 2 ? 3 : team == 1 ? 6 : 0xff;
    uint32_t body = team == 2 ? 0x1du : team == 1 ? 0x33u : 0xffu;
    if (team == 2 && was != 2) eagl_stats_add(0, ST_SPAWNED);
    s->team_hint = hint;
    s->char_layer = (uint32_t)hint;
    if (s->px) s->px->layer = (uint32_t)hint;
    s->body_layer = body;
    eagl_percept_set_team(s->ag, team);
    logf_("soldier %s: SetTeam(%d) (was %d): layer hint %d, hit capsule %#x", ((const BpdObject *)s->npc)->name, team,
          was, hint, (unsigned)body);
}
/* on the encounter: its Team (+0x5dc) and target table emptied; then for each of its squads
 * (+0x24), each member of the squad's node set (+0xc -> +0x3200, copied): AI (an NPC AI's
 * the vehicle AI's is, a bare return) and NPCChangedTeam {the member} on the bus,
 * which every encounter takes off its target table */
static void enc_set_team(EaglEncTable *t, int team) {
    eagl_percept_enc_set_team(t, team);
    if (g_enc_team) g_enc_team(g_enc_team_ctx, t->id, team);
    EaglSquadAI *done[64];
    int nd = 0;
    for (int i = 0; i < g_nsol; i++) {
        EaglSquadAI *q = g_sol[i].sq;
        if (!q || q->enc != t) continue;
        int seen = 0;
        for (int k = 0; k < nd; k++)
            if (done[k] == q) seen = 1;
        if (seen || nd >= 64) continue;
        done[nd++] = q;
        for (int k = 0; k < q->nmem; k++) {
            EaglAgent *a = q->mem[k];
            Soldier *o = sol_by_agent(a);
            if (o && o->destroyed) continue; /* (the AI's destructor took it off the squad) */
            if (o) npc_set_team(o, team);
            eagl_percept_changed_team(a);
        }
    }
}
/* PlayerShotFriendly {team, encounter, attacker} at every listener (the root's; GERA: the soldiers in creation
 * order). One whose AI team (+0xb4c) is the payload's and whose squad's encounter is the payload's says
 * FRIEND (0x23); with that team 1 (the allies), its encounter turns to team 2 (every member's team changes
 * at once, so the later listeners of that encounter no longer match and say nothing), and with an attacker the
 * attacker is added to its own encounter's table and released (root +0x60::
 * known to the encounter, seen by nobody; telegram 0x80 to the members when new) */
static void npc_shot_friendly(Soldier *v, EaglAgent *att) {
    int t = 0, enc = g_npc_enc ? g_npc_enc(g_npc_enc_ctx, v->npc, &t) : -1, team = v->ag ? v->ag->team : -1;
    for (int i = 0; i < g_nsol; i++) {
        Soldier *o = &g_sol[i];
        if (!o->ag || !o->sm || o->destroyed || o->ag->team != team) continue;
        int t2 = 0, e2 = g_npc_enc ? g_npc_enc(g_npc_enc_ctx, o->npc, &t2) : -1;
        if (e2 != enc) continue;
        sm_speech(o, 0x23);
        if (o->ag->team != 1) continue;
        EaglEncTable *et = o->ag->enc;
        if (!et) continue;
        logf_("soldier %s: PlayerShotFriendly at an ally: encounter %d turns hostile (team 2), attacker %s",
              ((const BpdObject *)o->npc)->name, et->id,
              att && att->name  ? att->name
              : att == &g_pl_ag ? "the player"
                                : "none");
        enc_set_team(et, 2);
        if (att) eagl_percept_enc_learn(o->ag->enc, att);
    }
}
/* the root's 0x2e handler, the parts GERA has: the AI's last-hit fields (+0x9c sector, +0xa0 type, +0xa4
 * zone), the damage, then (health left) the hit reaction / (none) CFatalState */
static void npc_damage(Soldier *s, const DmgMsg *m) {
    float h0 = s->health, a0 = s->armor;
    /* the 0x2e goes to the AI's state machine (from the current state up, the first table with the id ends
     * it): CFatalState's table maps 0x2e to, nothing. So a dying soldier (from the killing hit until
     * MarkForDestroy) takes no damage, no NPCDamageMessage, no hit or kill score and no friendly-fire line or
     * PlayerShotFriendly from any later bullet, explosion, trap or kill-on-impact contact */
    if (s->sm && eagl_npcsm_state(s->sm) == NPCSM_FATAL) {
        logf_("soldier %s: hit (telegram 0x2e) in CFatalState: swallowed", ((const BpdObject *)s->npc)->name);
        return;
    }
    if (s->sm && eagl_npcsm_field_bullet(s->sm)) { /* CMagneticFieldState's 0x2e */
        const char *nm = ((const BpdObject *)s->npc)->name;
        if (eagl_npcsm_field_bullet(s->sm) == 1) { /* +0x40 clear (not ready yet): nothing happens */
            logf_("soldier %s: hit (telegram 0x2e) while being lifted: dropped", nm);
            return;
        }
        /* ready: the last-hit fields (+0xa0 sector, +0x9c type, +0xa4 zone, +0xa8 = 0),
         * the damage, (the attacker's telegram: not ported) the NPCDamageMessage,
         * (the composure: nothing to port); then dead or the MagneticFieldTakeHit */
        s->last_sector = m->sector;
        s->last_type = m->type;
        s->last_zone = m->zone;
        (void)rand_float(1.0f, 4.0f);
        npc_apply_damage(s, m->damage, m->mode);
        if (s->ag) s->ag->hp = s->health;
        eagl_npcsm_damage_message(s->sm);
        npc_score(s, m, 1);
        logf_("soldier %s: hit (telegram 0x2e) while held by the magnetic field: damage %.2f: health %.2f -> %.2f", nm,
              m->damage, h0, s->health);
        if (s->health <= 0.0f) {
            EaglAgent *src = eagl_npcsm_field_src(s->sm);
            eagl_npcsm_field_hit(s->sm, 1);
            npc_fatal(s);
            npc_score(s, m, 2);
            if (src) sm_send(s, src, 0x5c);
        } else
            eagl_npcsm_field_hit(s->sm, 0);
        return;
    }
    int st0 = s->sm ? eagl_npcsm_state(s->sm) : NPCSM_NONE;
    /* CTakeMeleeHitState / CMeleeFatalState: the state's */
    if (s->sm && eagl_npcsm_melee_bullet(s->sm)) {
        if (st0 == NPCSM_TAKE_MELEE_HIT) { /* the hit; dead */
            npc_score(s, m, 1);
            if (s->health <= 0.0f) npc_score(s, m, 2);
        }
        logf_("soldier %s: hit (telegram 0x2e) in %s: health %.2f -> %.2f", ((const BpdObject *)s->npc)->name,
              eagl_npcsm_state_name(s->sm), h0, s->health);
        return;
    }
    if (s->sm && eagl_npcsm_gag_hit(s->sm)) { /* CGagNoInterruptionState's 0x2e: no damage */
        logf_("soldier %s: hit (telegram 0x2e) in CGagNoInterruptionState: no damage, NPCDamageMessage",
              ((const BpdObject *)s->npc)->name);
        return;
    }
    /* start (not for a Deathtrap's weapon type): the shield's delay restarts; with the shield up
     * it takes DamageModifier x the damage and the damage is 0; then with the energy down
     * to 0.001 and an NPCMutator whose says so (Dr. No), the hit ends there */
    float dmg_in = m->damage;
    if (m->wtype != WT_DEATHTRAP && s->sm) {
        eagl_npcsm_shield_restart(s->sm);
        if (eagl_npcsm_shield_up(s->sm)) {
            float e = (float)((long double)eagl_eye_shield_damage_mod() * (long double)dmg_in);
            eagl_npcsm_shield_add(s->sm, 0.0f - e);
            logf_("soldier %s: the eye shield takes %.2f damage for %.2f (left %.1f)",
                  ((const BpdObject *)s->npc)->name, dmg_in, e, s->sm->sh.e);
            dmg_in = 0.0f;
            if (s->sm->sh.e <= 0.0010000000474974513f && s->mut.type && mut_shield_hold(s)) {
                logf_("soldier %s: the eye shield is spent: the NPCMutator ends the hit",
                      ((const BpdObject *)s->npc)->name);
                return;
            }
        }
    }
    s->last_sector = m->sector;
    s->last_type = m->type;
    s->last_zone = m->zone;
    (void)rand_float(1.0f, 4.0f);                    /* AI */
    int mres = npc_apply_damage(s, dmg_in, m->mode); /* root */
    logf_(
        "soldier %s: hit (telegram 0x2e): damage %.2f, zone %d, sector %d, type %d, mode %d, count %d: health %.2f -> %.2f, "
        "armour %.2f -> %.2f",
        ((const BpdObject *)s->npc)->name, m->damage, m->zone, m->sector, m->type, m->mode, m->count, h0, s->health, a0,
        s->armor);
    NPC_ONCE("npc damage: the composure update is not ported");
    if (s->sm && eagl_npcsm_is_meatshielded(s->sm)) { /* CMeatshieldedState's 0x2e */
        if (s->ag) s->ag->hp = s->health;
        npc_score(s, m, 1);
        if (eagl_npcsm_meat_bullet(s->sm) == 1) return; /* alive: the captor gets 0x47 */
        if (s->dead) return;
        npc_fatal(s);       /* dead: CFatalState */
        npc_score(s, m, 2);
        return;
    }
    /* the attacker of my own team (friendly fire): with health left my FRIEND line (0x23); killed, PlayerShotFriendly
     * {my team, my squad's encounter, the attacker} goes to every listener */
    int team = s->ag ? s->ag->team : -1;
    if (m->att_team >= 0 && m->att_team == team) {
        if (0.0f < s->health)
            sm_speech(s, 0x23);
        else
            npc_shot_friendly(s, m->att);
    }
    if (s->sm) eagl_npcsm_damage_message(s->sm); /* root, before the health test */
    npc_score(s, m, 1);                          /* (after the composure) */
    if (0.0f < s->health) {
        if (m->type == 0x20 || mres == 1) {
            /* the stun (a Viper's type 0x20 hit, or the NPCMutator's said 1): the hit weapon's bullet gives
             * CMeleeStunnedState +0x34 its StunTimeInSeconds x 59.94 (+0x7c), else the state's own
             * StunTime; SetState(CMeleeStunnedState) (its Enter plays the STUN line) */
            const BulletDef *bd = wtype_bullet(m->wtype);
            logf_("soldier %s: stunned by the hit (%s)", ((const BpdObject *)s->npc)->name,
                  mres == 1 ? "the NPCMutator" : "type 0x20");
            if (s->sm) eagl_npcsm_stun(s->sm, bd != NULL, bd ? bd->stun_t : 0.0f);
            return;
        }
        /* (the knock-back only with no eye shield or one at 0 energy: AI +0x33b0 / +0x33b4) */
        if ((m->type == 5 || m->type == 0x10 || m->type == 1) && s->sm && (!s->sm->sh.on || s->sm->sh.e <= 0.0f)) {
            /* the knock-back types (soldiers have no AI +0x33b0 boss shock): the direction from the hit's
             * position (+0x20) to the character (its matrix +0x10) goes in a message (id -1, the vector as
             * its data) to the root's, which only copies it to root +0x1d0: the CKnockBackState
             * the root holds, its +0x20, which its Enter reads (nothing else
             * reads it). Then SetState(CKnockBackState) (Exit and Enter even when already in
             * it), then the HIT line below. GERA hands the direction straight to the entry choice (npc_knock_entry,
             * the Enter's arithmetic) */
            float d[3] = { s->pos[0] - m->pos[0], s->pos[1] - m->pos[1], s->pos[2] - m->pos[2] };
            int entry = npc_knock_entry(s, d);
            eagl_npcsm_knockback(s->sm, entry);
            sm_speech(s, 1); /* HIT */
            return;
        }
        /* other than the knock-back types (5, 0x10, 1): the current behaviour takes the damage when its
         * says so (the meat-shield behaviours) unless character +0x320 is 4: no line then */
        if (!(m->type == 5 || m->type == 0x10 || m->type == 1) && s->x320 != 4 && s->sm &&
            eagl_npcsm_cur_takes(s->sm, 2))
            return;
        sm_speech(s, 1); /* HIT */
        return;
    }
    if (s->dead) return;
    /* killed by an explosion ([4]): the character's: the ragdoll is pending
     * (+0xce9) with the blast's centre (+0xcf0) and power 1 (+0xcec); AI +0x284 = 4 for a Deathtrap's, else 2 */
    if (m->blast) {
        s->rd_pending = 1;
        memcpy(s->rd_center, m->pos, 12);
        s->rd_flag = 0;
        s->rd_power = 1.0f;
        s->rd_d00 = 0;
        s->rd_d04 = 0;
        s->ai284 = m->wtype == WT_DEATHTRAP ? 4 : 2;
        logf_("soldier %s: killed by an explosion: the ragdoll is pending (centre (%.2f %.2f %.2f), power 1)",
              ((const BpdObject *)s->npc)->name, m->pos[0], m->pos[1], m->pos[2]);
    }
    npc_fatal(s);
    npc_score(s, m, 2);
}
/* character: (once: +0xce8, the animation component's base layer becomes the ragdoll), the proxy and the collision set
 * removed (+0xedc, +0xed8, the
 * phantom +0xed4, the hit body +0x148), then the death drop */
/* the base layer's new node (centre +0xcf0, +0xcea, power +0xcec, +0xd00,
 * +0xd04); its first update builds the bodies, so GERA builds them before the next pose */
static void npc_ragdoll_start(Soldier *s) {
    s->rd_build = 1;
}
/* the ragdoll's bump (the end of): the characters' phantoms in the world (soldiers with a proxy: a ragdolled
 * one has none). The broadphase entries of type 2 (phantoms) whose owner (property 1) has the collision layer 3
 * (+0x150, set: a hostage's 0x1f / 10 / 0x2a are left out) and a character (the
 * player's is 0). The overlap is against the phantom's own AABB (its shape's getAabb with the world's
 * collision tolerance, collision input +8 = cinfo +0x60 = 0.1): the sphere's position
 * +- (radius + 0.1, added on the x87, stored as a float) */
static void npc_ragdoll_bump(Soldier *s, const float p[3], const float v[3]) {
    const float mn[3] = { p[0] - 0.4f, p[1] - 0.4f, p[2] - 0.4f }, mx[3] = { p[0] + 0.4f, p[1] + 0.4f, p[2] + 0.4f };
    for (int i = 0; i < g_nsol; i++) {
        Soldier *o = &g_sol[i];
        /* (+0x150, not the phantom's filter) */
        if (o == s || !o->px || !o->sm || o->char_layer != 3) continue;
        const float r = (float)((double)o->px->radius + (double)0.1f), *c = o->px->pos;
        const float omn[3] = { c[0] - r, c[1] - r, c[2] + o->px->za - r },
                    omx[3] = { c[0] + r, c[1] + r, c[2] + o->px->zb + r };
        if (!(mn[0] <= omx[0] && mn[1] <= omx[1] && mn[2] <= omx[2] && omn[0] <= mx[0] && omn[1] <= mx[1] &&
              omn[2] <= mx[2]))
            continue;
        {
            static int n;
            if (++n <= 40)
                logf_("soldier %s: bumped by %s's ragdoll (0x58, velocity %.2f %.2f %.2f)",
                      ((const BpdObject *)o->npc)->name, ((const BpdObject *)s->npc)->name, v[0], v[1], v[2]);
        }
        EaglNpcMsg m = { NPCSM_FIELD_BUMP, NULL, 0, v };
        eagl_npcsm_send(o->sm, &m);
    }
}
static void npc_ragdoll_build(Soldier *s) {
    CharType *c = &g_ct[s->ct];
    if (!c->rest) {
        c->rest_pose = malloc(c->skel.n * sizeof(EaglJointPose));
        c->rest = malloc(c->skel.n * 64);
        if (!c->rest_pose || !c->rest) {
            free(c->rest_pose);
            free(c->rest);
            c->rest_pose = NULL;
            c->rest = NULL;
            return;
        }
        eagl_skel_rest(&c->skel, c->rest_pose);
        eagl_skel_fk(&c->skel, c->rest_pose, c->rest);
    }
    EaglRagdollKick k = {
        { s->rd_center[0], s->rd_center[1], s->rd_center[2] }, s->rd_flag, s->rd_power, NULL, s->rd_d04
    };
    int e = eagl_ragdoll_start(&s->rd, &c->skel, (const float (*)[16])c->rest, (const float (*)[16])s->Wm, s->M, &k);
    float p[3] = { 0, 0, 0 }, sp = 0;
    eagl_ragdoll_state(&s->rd, p, &sp);
    logf_("soldier %s: ragdoll %s (centre (%.2f %.2f %.2f), power %.1f): pelvis (%.2f %.2f %.2f) speed %.2f",
          ((const BpdObject *)s->npc)->name, e ? "failed" : "built", s->rd_center[0], s->rd_center[1], s->rd_center[2],
          s->rd_power, p[0], p[1], p[2], sp);
    if (e)
        logf_("soldier %s: ragdoll build error %d (a joint missing or the Havok pools full)",
              ((const BpdObject *)s->npc)->name, e);
}
static void npc_go_ragdoll(Soldier *s) {
    if (!s->ragdoll) {
        s->ragdoll = 1;
        npc_ragdoll_start(s);
    }
    if (s->px) {
        if (g_cw) coll_char_remove(g_cw, s->px);
        free(s->px);
        s->px = NULL;
    }
    npc_drop(s);
}
/* the skeleton's matrices: the animation's pose, or the ragdoll's bodies (with the rest pose for the
 * joints without a body) */
static void npc_pose(Soldier *s, float dt) {
    CharType *c = &g_ct[s->ct];
    if (!s->rd.on) {
        eagl_skel_fk(&c->skel, s->pose, s->Wm);
        return;
    } /* (the ragdoll posed in npc_step) */
    s->rd_logt += dt;
    if (s->rd_logt >= 1.0f && s->rd.steps < 600) { /* (GERA log, every second for 20 s) */
        s->rd_logt = 0;
        float p[3], sp;
        if (eagl_ragdoll_state(&s->rd, p, &sp))
            logf_("soldier %s: ragdoll pelvis (%.2f %.2f %.2f) speed %.2f, kinetic energy average %.1f%s",
                  ((const BpdObject *)s->npc)->name, p[0], p[1], p[2], sp, s->rd.ke_avg,
                  s->rd.settled ? " settled" : "");
    }
}
/* the action's death state after DeathAnimation: character +0x320 == 4
 * with the centre a stack vector the function zeroes first ((0, 0, 0), w 1.0): the world origin, so
 * the impulse's falloff (1 - (d - 0.75) x 0.1, clamped at 0) is 0 more than 10.75 m from it; then
 * a pending ragdoll starts now, and +0xf1c = the action (the
 * death-into-a-wall watch of the character step) */
/* character: a pending ragdoll starts now; +0xf1c = the action */
static void npc_death_ragdoll(Soldier *s) {
    if (s->rd_pending) {
        s->rd_pending = 0;
        npc_go_ragdoll(s);
    }
    s->death_watch = 1;
}
static void npc_death_enter(void *u) {
    Soldier *s = u;
    if (s->x320 == 4) {
        s->rd_pending = 1;
        s->rd_flag = 0;
        s->rd_power = 1.0f;
        s->rd_d00 = 0;
        s->rd_d04 = 0;
        /* (was the feet, a full-power kick) */
        s->rd_center[0] = 0.0f;
        s->rd_center[1] = 0.0f;
        s->rd_center[2] = 0.0f;
        NPC_ONCE("npc death: +0x320 == 4: the ragdoll impulse from the world origin");
    }
    if (s->rd_pending) {
        s->rd_pending = 0;
        npc_go_ragdoll(s);
    }
    s->death_watch = 1; /* +0xf1c: the physics step's watch (hkp_npc_step) */
}
static void npc_vaporize_dir(Soldier *s, uint32_t pfx, const float dir[3]); /* without IsDeathTrap */
/* character for a bullet */
static void npc_bullet_hit(Soldier *s, Bullet *b, const BHit *h, const float pt[3]) {
    int type = bullet_dtype(b);
    if (type == 0x1c) return;
    DmgMsg m = { 0 };
    m.hacker = b->hacker;
    m.damage = b->d->damage;                                  /* def +0x50 */
    if (!b->player && b->owner_npc) m.damage *= g_npc_on_npc; /* the owner is not a player */
    m.mode = 2;
    m.type = type;
    m.player = b->player;
    /* the attacker [3] */
    {
        EaglAgent *a = bullet_ai(b);
        m.att_team = a ? a->team : -1;
        m.att = a;
    }
    if (type == 1) s->hit_t = 0.25f; /* +0xe00 */
    if (0.0f < s->hit_t) {           /* +0xe04 counts the hits inside the window */
        m.count = ++s->hit_n;
        if (b->d->knockdown < m.count && (b->d->flags & 0x20))
            NPC_ONCE("npc hit: knock-down count reached (the attacker's position for the knock-back)");
    } else {
        s->hit_n = 0;
        m.count = 1;
    }
    const float *f = s->M + 4, *r = s->M;
    m.sector = hit_sector(b->dir, f, r);
    const CharType *c = &g_ct[s->ct];
    int zone = hit_zone(c->box[h->box].name, m.sector);
    if ((zone == 0 || zone == 1) && ((b->flags & 0x80) || (b->d->flags & 0x80))) zone = 9; /* NoHeadShot */
    float mult = -1.0f;
    switch (zone) {
        case 0:
        case 1:
            mult = 1.0f;
            /* against +0xda8: the helmet (no helmet is attached in GERA, so no knock-off) */
            (void)rand_float(0.0f, 100.0f);
            mult *= g_dmg_head;
            m.mode = 0;
            break;
        case 2:
        case 9:
        case 10:
        case 11:
        case 12: mult = g_dmg_body; break;
        case 3:
        case 4:
        case 5:
        case 6:
        case 7:
        case 8:
        case 0xd:
        case 0xe:
        case 0xf:
        case 0x10:
        case 0x11:
        case 0x12:
        case 0x13:
        case 0x14:
            /* (players == 1) */
            mult = g_dmg_limb;
            break;
        default: break;
    }
    if (mult >= 0.0f) m.damage *= mult;
    m.zone = zone;
    m.wtype = b->gun_key;
    if (s->hit_before) m.count++;
    /* a player's bullet at an enemy (team 2) with the hit count below 2: the hit's region */
    if (b->player && s->ag && s->ag->team == 2 && m.count < 2) {
        int rg = -1;
        switch (zone) {
            case 0:
            case 1: rg = 0; break;
            case 2:
            case 9:
            case 10:
            case 11:
            case 12: rg = 3; break;
            case 3:
            case 4:
            case 5: rg = 1; break;
            case 6:
            case 7:
            case 8: rg = 2; break;
            case 0xd:
            case 0xe:
            case 0xf: rg = 4; break;
            case 0x10:
            case 0x11:
            case 0x12: rg = 5; break;
            case 0x13:
            case 0x14: rg = 6; break;
            default: break;
        }
        if (rg >= 0) eagl_stats_region(0, rg);
    }
    npc_damage(s, &m);                                               /* 0x2e to the AI's state machine */
    eagl_hear_noise(bullet_ai(b), s->pos, EAGL_NOISE_IMPACT, 10.0f);
    /* (0x29 Flesh, or 1 MetalLight when the original knocked a helmet off (none in GERA), 1 Bullet, the
     * contact's +0x10, 0) */
    proj_sound_at_player(0x29, 1, pt, 0);
    /* "enemyhit" at the contact */
    if (g_parts) {
        int ph = eagl_parts_create(g_parts, CRC_ONCE("enemyhit"), 0);
        /* its frame (eagl_hitframe.h) */
        if (ph >= 0) {
            float M[16];
            eagl_enemyhit_frame(h->n, pt, M);
            eagl_parts_set_matrix(g_parts, ph, M);
        }
    }
    /* VaporizeTarget (tuning +0x70 bit 8: bullet_OMEN / npcbullet_Omen in every level): the projectile's
     * (its matrix row 1, b->dir) normalized, then(dir, "enemyvaporize", no death
     * trap, no player). Every such hit takes it, after the 0x2e above, killing or not: the 0x3e throw does the rest */
    if (b->d->flags & 8) {
        float d[3] = { b->dir[0], b->dir[1], b->dir[2] };
        eagl_norm_1f0b0(d);
        npc_vaporize_dir(s, CRC_ONCE("enemyvaporize"), d);
    }
    s->hit_before = 1; /* +0xdb2 */
}
/* ------------------------------------------------------------------ the player's health and armour
 * Health is the player's AI record [0] (AIPlayer +0xd60, here g_pl_ag.hp), armour its [1] (g_pl_armor); the maxima
 * (PlayerHealthTotal, tuning +0xb4) and (+0x498, PlayerArmorTotal
 * +0xc0 while negative). PlayerTuning: +0xb8 PlayerHealthRegenerationRate, +0xbc
 * PlayerHealthRegenerateDelay, +0x164 TimeTillFallDamage, +0x168 FallTimeVsDamageMultiplier, +0x10 PlayerStunLength x
 * 0.0166834, +0xc PlayerStunSpeedModifier; the loader's constants +0x16c 0.4 (low health) and +0x174 / +0x178 0.66
 * (the heartbeat's interval at no health / at the threshold). Not ported: the eye (+0x108: its shield +0x4a0,
 * the Regeneration power, the knock-out in place of death), the HUD (the meters +0x1200 ..
 * +0x1208, the damage direction), rumble, the screen fades and multiplayer. (+0x694,
 * listed here once as the meat shield, is the eye's active flag: its shield's share of the damage is
 * eagl_eye_shield_hit.) */
static struct {
    float regen_rate, regen_delay_t, fall_after, fall_mult, stun_len, stun_mod;
    float regen_delay;    /* +0x494 (seconds; the original sets it to the tuning's delay on damage) */
    float fall;           /* +0x20c: seconds without support */
    float stun;           /* +0x204 (sets it, counts it down in v-blanks) */
    int viper;            /* +0x11d1: a HasStunProperty hit's stun (sets it, clears it) */
    double clock, beat_t; /* GERA's game clock; +0x42c the last heartbeat */
    /* +0x240: 0x40 invulnerable (scripts), 0x200000 lowered (DeadState), bit 0 crouched
     * (player.c's, copied each step); the original starts it with 0x40000300 (bit 30 gravity,
     * bit 9 crouching allowed, bit 8) */
    uint32_t flags;
    uint8_t regen_on, low, blast; /* +0x1254 the recharge sound played, +0x1255 low health, +0x4a4 a blast death */
    /* +0x428: HUD_PopUp played for the prompt now up (0) */
    uint8_t popup;
    uint32_t regen_snd, death_snd;       /* +0x1258 the recharge sound, +0x12f0 a death sound in place of PL_DEATH */
    int sector;                          /* +0x1160: the last bullet's sector, DeadState's animation */
    int death_type, dead_on, dead_faded; /* DeadState +0x74 (the killing damage type), +0x38, +0x39 */
    int respawn;                         /* GERA: DeadState ended (the game's mission failure): respawn wanted */
    /* the camera follows the arms' JO_meatShieldCam */
    int cam_on;
    /* +0x1e8 (radians, levelled by PlayerTuning +0x180 AutoLevelRateInRadians per step) */
    float cam_pitch, auto_level;
    float last_pitch; /* (GERA: the camera's pitch, degrees, as last passed in) */
    float cam_M[16];  /* the death camera's world matrix (rows right, forward, up, position) */
    int hits;         /* (log) */
} g_ph = { 7.0f, 4.5f, 100.0f, 10.0f, 0.3f * 0.0166834f, 0.6f, .flags = 0x40000300u };
/* a HasStunProperty hit's stun (+0x204 = t, +0x11d1) and Viper_Hit_Mix in mix slot 2 (the game-mode-4 branch through
 * aside); cleared with the mix when the stun runs out, and
 * by the player's constructor */
static void (*g_mix_set)(uint32_t mix, int slot), (*g_mix_clear)(uint32_t mix, int slot);
void eagl_chars_set_mix(void (*set)(uint32_t, int), void (*clear)(uint32_t, int)) {
    g_mix_set = set;
    g_mix_clear = clear;
}
static void viper_on(float t) {
    g_ph.stun = t;
    g_ph.viper = 1;
    if (g_mix_set) g_mix_set(eagl_crc32("Viper_Hit_Mix"), 2);
}
static void viper_off(void) {
    g_ph.viper = 0;
    if (g_mix_clear) g_mix_clear(eagl_crc32("Viper_Hit_Mix"), 2);
}
static float g_death_t = -1.0f; /* (tests) seconds since the death animation's request */
static const DmgMsg *g_fpv_arg; /* the telegram being dispatched to the FirstPersonViewScript (0x2e / 0x238) */
static void fpv_msg(int id);
static uint32_t ph_snd(const char *alias) {
    return g_snd_play ? g_snd_play(eagl_crc32(alias), NULL) : 0;
}
static void ph_tuning(const BpdObject *tu) {
    if (tu) {
        g_ph.regen_rate = bpd_get_float(g_bpd, tu, "PlayerHealthRegenerationRate", 0.0f);
        g_ph.regen_delay_t = bpd_get_float(g_bpd, tu, "PlayerHealthRegenerateDelay", 0.0f);
        g_ph.fall_after = bpd_get_float(g_bpd, tu, "TimeTillFallDamage", 0.0f);
        g_ph.fall_mult = bpd_get_float(g_bpd, tu, "FallTimeVsDamageMultiplier", 0.0f);
        g_ph.stun_len = bpd_get_float(g_bpd, tu, "PlayerStunLength", 0.0f) * 0.0166834f;
        g_ph.stun_mod = bpd_get_float(g_bpd, tu, "PlayerStunSpeedModifier", 0.0f);
        g_ph.auto_level = bpd_get_float(g_bpd, tu, "AutoLevelRateInRadians", 0.0f);
    }
    logf_(
        "player: health total %.0f, armour total %.0f, regeneration %.1f/s after %.1f s, fall damage after %.1f s (x %.1f), "
        "stun %.4f (speed x %.2f)",
        g_pl_hp_total, g_pl_armor_max, g_ph.regen_rate, g_ph.regen_delay_t, g_ph.fall_after, g_ph.fall_mult,
        g_ph.stun_len, g_ph.stun_mod);
}
/* (amount, the HUD flag): armour; a loss larger than what is left takes the rest and plays HUD_armor_Low
 * (the HUD meter's pulses aside) */
static void ph_armor(float a) {
    if (a < 0.0f) {
        float d = -a;
        if (g_pl_armor < d) {
            d = g_pl_armor;
            ph_snd("HUD_armor_Low");
        }
        g_pl_armor -= d;
    } else if (g_pl_armor < g_pl_armor_max) {
        float d = a;
        if (g_pl_armor_max < a + g_pl_armor) d = g_pl_armor_max - g_pl_armor;
        g_pl_armor += d;
    }
}
/* the death sound at the player: +0x12f0 (then cleared) or PL_DEATH (PL_XENIA_DEATH in one multiplayer
 * mode) */
static void ph_death_sound(void) {
    uint32_t a = g_ph.death_snd ? g_ph.death_snd : eagl_crc32("PL_DEATH");
    g_ph.death_snd = 0;
    uint32_t h = g_snd_play ? g_snd_play(a, NULL) : 0;
    logf_("player: death sound %08x%s", (unsigned)a, h ? "" : " (not played)");
}
/* (message, -): the death. The HUD meters (+0x1210), the message's death sound (+0x80 -> +0x12f0), telegram
 * 0x238 to the player (its FirstPersonViewScript: DeadState); the eye's and the electrocution loop (+0x534)
 * are not ported */
static void ph_die(const DmgMsg *m) {
    if (m && m->snd) g_ph.death_snd = m->snd;
    logf_("player: killed (damage type %d, last sector %d): telegram 0x238", m ? m->type : -1, g_ph.sector);
    const DmgMsg *prev = g_fpv_arg;
    g_fpv_arg = m;
    fpv_msg(0x238);
    g_fpv_arg = prev;
}
/* (amount, message, -, the HUD flag): health. A gain stops at PlayerHealthTotal; a loss (with health left)
 * restarts the regeneration delay (the eye's Regeneration power would zero it), takes at most the health
 * left, and at 0 kills (with the eye, a melee hit of type 0x19 or a type 0x20 hit knocks out instead:
 * health 1, telegram 0x4a). The deep-water death (in game state 2 a hit of exactly -888 on a level
 * whose number (+0x511d, the l of m_l, set) is 15 or 25: the atlan_small_splash 1..5 particles,
 * the death camera rand & 3 and Mvmt_BodyFall_Lrg_WaterDeep) belongs to the multiplayer maps 2_15 and
 * 2_25 (DATA/2): no campaign level is x_15 or x_25. Not ported: another player's kill credit and the attacker's
 * telegram (game type 4). */
static void ph_health(float a, const DmgMsg *m) {
    float *hp = &g_pl_ag.hp;
    if (g_dbg.god && a < 0.0f) return; /* GERA: the debug menu's God Mode (falls and the rest) */
    if (0.0f <= a) {
        if (g_pl_hp_total <= *hp) return;
        float d = a;
        if (g_pl_hp_total < a + *hp) d = g_pl_hp_total - *hp;
        *hp += d;
        return;
    }
    if (*hp <= 0.0f) return;
    g_ph.regen_delay = g_ph.regen_delay_t;
    float d = -a;
    if (*hp < d) d = *hp;
    *hp -= d;
    if (0.0f < *hp) return;
    ph_die(m);
    /* (not game type 3) the death, then with a message: no attacker, the player
     * itself or one that is not a player is a suicide; another player's kill is multiplayer
     */
    eagl_stats_add(0, ST_DEATHS);
    if (m) eagl_stats_add(0, ST_SUICIDE);
}
/* (the player's damage: the FirstPersonViewScript's 0x2e handler and the explosions, eye fields ... that call
 * it directly): returns 0 when it leaves the player dead. Nothing while dead. 500 or more skips the shield
 * and the armour. The eye's shield (+0x4a0; telegrams 0x44 / 0x45 / 0x46) is 0 here. Application (message
 * [0x13]) 1 or 2: the armour takes what it can (one for one; the meat shield would take it instead). Unless
 * the player is invulnerable (+0x240 bit 6): the attacker's telegram (DamagedTarget: not ported), the blast flag
 * (+0x4a4) when this kills, then. */
static float ms_shield_now(void);
static void ms_shield_take(float d);
static int ph_damage(DmgMsg *m) {
    if (g_pl_ag.hp <= 0.0f) return 0;
    /* GERA: God Mode: hits land (the HUD, the stun) but take nothing */
    if (g_dbg.god) m->damage = 0.0f;
    eagl_hud_damage_hit(m->pos, m->damage); /* (the HUD) -> "DamageHit" */
    int big = 500.0f <= m->damage;
    float shield = ms_shield_now(); /* +0x4a0 (the meat shield) */
    if (m->type != 0x22 || shield <= 0.0f || (g_ph.flags & 0x200000u)) {
        if (big) goto health;
    } else
        m->damage = 0.0f;
    shield = ms_shield_now();
    if (0.0f < shield && !(g_ph.flags & 0x200000u)) { /* the hostage takes the hit */
        ms_shield_take(m->damage);
        if (shield <= m->damage) {
            fpv_msg(m->type == 0x22 ? 0x46 : 0x45);
            m->damage -= shield;
        } else {
            if (m->type == 0x22) {
                fpv_msg(0x46);
                m->damage -= shield;
            } else {
                fpv_msg(0x44);
                m->damage = 0.0f;
            }
        }
    }
    if (m->mode == 1 || m->mode == 2) {
        /* the eye's shield: DamageModifier x damage from the energy */
        m->damage = eagl_eye_shield_hit(m->damage);
        float ar = g_pl_armor;
        if (0.0f < m->damage && 0.0f < ar) {
            ph_armor(-m->damage);
            m->damage = m->damage <= ar ? 0.0f : m->damage - ar;
        }
    }
health:
    if (m->mode == 0 || m->mode == 1 || m->mode == 2) {
        if (!(g_ph.flags & 0x40u)) {
            if (g_pl_ag.hp - m->damage <= 0.0f && (m->flags & 1)) g_ph.blast = 1;
            ph_health(-m->damage, m);
        }
        if (g_pl_ag.hp == 0.0f) {
            if (m->flags & 1) g_ph.blast = 1;
            return 0;
        }
    }
    return 1;
}
/* (message, -, the HUD flag), with health left: the hit sound, the eye drain; outside the
 * meat-shield states (+0x240 bits 18 / 20) the stun: +0x204 = the tuning's +0x10 (unless +0x11d1). Not here: its HUD
 * damage direction (on the point below; GERA's goes from ph_damage), the rumble (type 5: stubbed, no
 * motor) and type 0x20's */
/* the hit's weapon type (the WeaponTypeTuning whose WeaponCRPFile it is) -> its bullet */
/* (GERA: a lookup cache; level state: kb points into the level's g_bd, and g_bpd is the same object every level, so
 * the cache is cleared with the level, CHARS_LEVEL_STATE) */
static uint32_t g_wtb_kw[16];
static const BulletDef *g_wtb_kb[16];
static int g_wtb_n;
static const BulletDef *wtype_bullet(uint32_t wtype) {
    uint32_t *kw = g_wtb_kw;
    const BulletDef **kb = g_wtb_kb;
    int nk = g_wtb_n;
    for (int i = 0; i < nk; i++)
        if (kw[i] == wtype) return kb[i];
    const BulletDef *r = NULL;
    for (uint32_t i = 0; g_bpd && wtype && i < g_bpd->nobj; i++) {
        const BpdObject *b = &g_bpd->obj[i];
        if (strcmp(b->cls, "WeaponTypeTuning")) continue;
        const char *f = bpd_str(b, "WeaponCRPFile");
        if (!f || crp_type(f) != wtype) continue;
        r = bullet_def((uint32_t)bpd_get_int(g_bpd, b, "BulletType", 0));
        break;
    }
    if (nk < 16) {
        kw[nk] = wtype;
        kb[nk++] = r;
        g_wtb_n = nk;
    }
    return r;
}
static void ph_hit_react(const DmgMsg *m) {
    if (g_pl_ag.hp <= 0.0f) return;
    /* the point one unit from the feet along the node's forward (row 1) turned about z by
     * the sector's angle (x c - y s, y c + x s with the x87 sin / cos stored as floats; table at +0x40: pi,
     * 0, -pi/2, pi/2, 3pi/4, -3pi/4, pi/4, -pi/4), subtracted (in single): the HUD's DamageHit point (msg +0x20) and the
     * hit sound(Flesh 0x29, or Armor 0x2d with armour left (> 0) outside the meat-shield states
     * (+0x240 bits 20 / 18), 1 Bullet, the point, 1) */
    {
        static const float SA[8] = { 3.1415927410125732f,  0.0f,
                                     -1.5707963705062866f, 1.5707963705062866f,
                                     2.356194496154785f,   -2.356194496154785f,
                                     0.7853981852531433f,  -0.7853981852531433f };
        float R[3][3];
        pl_node_frame(R);
        float a = m->sector >= 0 && m->sector < 8 ? SA[m->sector] : 0.0f;
        float sn = (float)sin((double)a), cs = (float)cos((double)a);
        float vx = R[1][0] * cs - R[1][1] * sn, vy = R[1][1] * cs + R[1][0] * sn;
        float pt[3] = { g_cam_feet[0] - vx, g_cam_feet[1] - vy, g_cam_feet[2] - R[1][2] };
        int mat = (g_ph.flags & (1u << 20 | 1u << 18)) || !(0.0f < g_pl_armor) ? 0x29 : 0x2d;
        proj_sound_at_player(mat, 1, pt, 1);
    }
    if (!(g_ph.flags & (1u << 20 | 1u << 18))) {
        /* the camera's shake: the player's forward turned about z by the hit's sector's angle */
        static const float SA[8] = { (float)M_PI,         0.0f,
                                     (float)-M_PI / 2,    (float)M_PI / 2,
                                     3 * (float)M_PI / 4, -3 * (float)M_PI / 4,
                                     (float)M_PI / 4,     (float)-M_PI / 4 };
        float a = m->sector >= 0 && m->sector < 8 ? SA[m->sector] : 0.0f, c = cosf(a), sn = sinf(a);
        float f[3] = { g_pl_ag.fwd[0] * c - g_pl_ag.fwd[1] * sn, g_pl_ag.fwd[0] * sn + g_pl_ag.fwd[1] * c, 0.0f };
        eagl_cshake_type(0, f);
        if (!g_ph.viper) g_ph.stun = g_ph.stun_len; /* not over a Viper stun (+0x11d1) */
    }
    /* the hit's weapon type (msg +0x50) -> its bullet: CauseEyeDistortion (+0x70 bit 0x10)
     * drains EnergyDamage (+0x84) from the eye (the HUD's distortion timer, is not ported);
     * a type 0x20 hit (HasStunProperty: the Viper injectors) ->. (Its skip when the
     * selected power is the Magnetic Field and the manager's +0x17 is set never happens: only its
     * constructor writes +0x17, with 0.) */
    {
        const BulletDef *bd = wtype_bullet(m->wtype);
        if (bd && (bd->flags & 0x10u)) {
            eagl_eye_add(0.0f - bd->energy, 1);
            logf_("player: %s drains %.1f eye energy (left %.1f)", bd->name, bd->energy, eagl_eye_energy());
        }
        if (bd && m->type == 0x20) {
            viper_on(bd->stun_t);
            logf_("player: %s stuns for %.1f v-blanks (Viper_Hit_Mix)", bd->name, bd->stun_t);
        }
    }
}
/* the player's for a bullet: a multiplayer team check aside; with the eye active (player
 * +0x694: not the meat shield, as this note said before) and the shield selected, only the shield
 * overlay's (DamageModifier x the bullet's x its ShieldDamageMultiplier (+0x78) from the
 * energy; the message its fills is not used) and nothing else (no telegram, no sector); otherwise
 * fills the damage telegram 0x2e: type, damage (def +0x50) x the
 * shooter's (its encounter's +0x5bc + its squad's +0x5c: 1), application (1), [2] / [3] the
 * shooter, [8..10] its position, [0x14] its weapon's type; no damage while the player is invulnerable;
 * the sector from the bullet's direction against the player's axes (node / +0x48: rows 1 / 0 of the
 * +0x80 matrix; GERA: the yaw's). It goes to the player's AI: the FirstPersonViewScript (0x2e). Then +0x1160 = the
 * sector. */
static void player_bullet_hit(Bullet *b) {
    /* GERA: the player's own bullets start at GERA's eye height (feet + 1.778, about 0.2 above the traced 1.573), just
     * above the capsule's top sphere, so a downward shot can enter it (logged above); in the game they start inside the
     * capsule, where its ray cast has no hit. Ignored here. */
    if (b->player) return;
    if (eagl_eye_shield_on()) {             /* (a shooter inside the sphere) */
        float x = b->d->damage * b->d->sdm; /* (x87) x +0x78, stored as a float */
        logf_("player hit by bullet %d (%s) with the eye shield on: to the shield, no damage", b->id,
              b->d->name);
        eagl_eye_bubble_hit(x);
        return;
    }
    DmgMsg m;
    dmg_init(&m);
    m.type = bullet_dtype(b);
    m.damage = b->d->damage;
    /* the shooter's squad (x87) */
    if (b->owner_npc) m.damage = (float)(npc_bonus_damage(sol_of(b->owner_npc)) * (double)m.damage);
    m.mode = 1;
    m.wtype = b->gun_key;
    if (b->owner_pos) memcpy(m.pos, b->owner_pos, 12);
    if (g_ph.flags & 0x40u) m.damage = 0.0f;
    float f[3] = { g_pl_ag.fwd[0], g_pl_ag.fwd[1], 0.0f }, r[3] = { g_pl_ag.fwd[1], -g_pl_ag.fwd[0], 0.0f };
    m.sector = hit_sector(b->dir, f, r);
    float h0 = g_pl_ag.hp, a0 = g_pl_armor, d0 = m.damage;
    g_fpv_arg = &m;
    fpv_msg(0x2e);
    g_fpv_arg = NULL;
    g_ph.sector = m.sector;
    if (++g_ph.hits <= 60 || g_ph.hits % 25 == 0)
        logf_(
            "player hit %d by bullet %d (%s): damage %.2f, type %d, sector %d: health %.1f -> %.1f, armour %.1f -> %.1f",
            g_ph.hits, b->id, b->d->name, d0, m.type, m.sector, h0, g_pl_ag.hp, a0, g_pl_armor);
}
/* ------------------------------------------------------------------ thrown projectiles and explosions
 * (eagl_thrown.c). ThrownBulletTuning, the pool
 * (LEVELSPECIFICDATA ThrownBulletPoolSize), the world as the projectiles' host: the ray (with the bullets'
 * collector: the triangles, the soldiers' bodies refined by their boxes, the player's proxy), the explosion's targets
 * (a layer-34 sphere of BlastRadius: the soldiers' hit capsules (layer 29) and the player's proxy (layer 2)),
 * sounds and particles. */
/* the player's translation last step (+0x140) */
static float g_prev_feet[3];
static int g_prev_feet_ok;
/* the C library's rand: the one state */
static int th_crt_rand(void *u) {
    (void)u;
    return eagl_crt_rand();
}
static const char *list_str(const BpdObject *o, const char *f, int k) { /* a t13 list's k-th string */
    uint32_t ty = 0;
    const void *v = bpd_field_typed(g_bpd, o, f, &ty);
    uint32_t off = 0;
    if (v) memcpy(&off, v, 4);
    if (!v || (ty != 13 && ty != 6) || off == 0xFFFFFFFFu || off + 4 > g_bpd->size) return NULL;
    uint32_t n;
    memcpy(&n, g_bpd->file + off, 4);
    if ((uint32_t)k >= n || off + 8 + 4 * (uint32_t)k > g_bpd->size) return NULL;
    uint32_t si;
    memcpy(&si, g_bpd->file + off + 4 + 4 * k, 4);
    return si < g_bpd->nstr ? g_bpd->strs[si] : NULL;
}
static int list_count(const BpdObject *o, const char *f) { /* a t13 list's count (+0) */
    uint32_t ty = 0;
    const void *v = bpd_field_typed(g_bpd, o, f, &ty);
    uint32_t off = 0;
    if (v) memcpy(&off, v, 4);
    if (!v || (ty != 13 && ty != 6) || off == 0xFFFFFFFFu || off + 4 > g_bpd->size) return 0;
    uint32_t n;
    memcpy(&n, g_bpd->file + off, 4);
    return (int)n;
}
/* Particle names: (the part after the last '\\' or '/', cut at the FIRST '.': is strchr),
 * then (the CRC-32; 0 for an empty string). The campaign's are .crp paths ("Z:\\GE2\\...\\mPak_X.crp"). */
static uint32_t impact_name_crc(const char *p) {
    const char *a = strrchr(p, '\\'), *b = strrchr(p, '/');
    const char *s = a ? a + 1 : p;
    if (b && b + 1 > s) s = b + 1;
    char t[256];
    snprintf(t, sizeof t, "%s", s);
    char *dot = strchr(t, '.');
    if (dot) *dot = 0;
    return eagl_crc32(t);
}
/* ---- bullet impacts on the world (the world render node's)
 * The hit triangle's material (the .cdb triangle's fourth u16) indexes the shared .cdb's material table (the level.viv
 * .cdb's header +0x10 count, +0x14 the 16-byte records {+0 the section type, +4 flags, +6 the
 * impact sound, +8 the DECAL ObjectType, +0xc the impact effect}; read them). Then:
 *  - the frame: f = the direction reflected about the normal (v - 2 (n.v) n, x87 length..), a side vector from
 *    f x (1, 0, 0) (or f x (0, 0, 1) when |f.x| > 0.9999), normalised, rows (s, f x s or s x f, f), at the
 * hit;
 *  - with the bullet's flag 0x40 (its gun's impact rate, impact_rate) and an effect (record +0xc): a name in
 *    the map (a PARTICLE or MESHPARTICLES definition) is created there (a
 * sprite system, else a mesh one), else the ImpactParticleSystemTuning of that name creates each of its (up
 * to 8) Particles (the CullDistance against the nearest player, squared); each faces player 0's
 * node (the last player the loop read) when OrientEmitter. Every campaign material's
 *    effect is a tuning (tools/impactsurvey.py, 406 records; 66 name nothing in the data: no effect there either);
 *  - (multiplayer, game mode 4: the effect only when 0x2000 / allow it; not in single player)
 *  - who gets here: the hit body's owner (property 1) is the compartment its .cdb
 *    sections belong to (on it: the streamed ones from the loader's state 0x16, the shared one), whose
 *    this is; the bullet's calls it. So every hit on level geometry comes here (every level's shared
 *    .cdb is empty: all of it is compartments). The streaming host's owns no body: never reached;
 *  - the decal (the bullet's +0xd4 AllowDecal, 1 from the projectile's): eagl_decal.h;
 *  - the sound: when |v|^2 >= 0.01, "ProjType_Bullet_<material sound>" (table, 1..45),
 *    the zone suffix (+0x80bc, never written), else "ProjType_Bullet"; at most 3 at once (the oldest stopped);
 *  - the AI stimulus (eagl_hear.c). */
/* the shared .cdb's material records */
static const uint8_t *g_mat;
static int g_nmat;
/* ImpactParticleSystemTuning: CRC of the name, the Particles */
typedef struct {
    uint32_t name, part[8];
} ImpTun;
static ImpTun *g_imp;
static int g_nimp;
static int (*g_has_alias)(uint32_t);
void eagl_chars_set_materials(const uint8_t *cdb, uint32_t size) {
    g_mat = NULL;
    g_nmat = 0;
    if (!cdb || size < 0x20) return;
    uint32_t n, off;
    memcpy(&n, cdb + 0x10, 4);
    memcpy(&off, cdb + 0x14, 4);
    if (!n || off + 16ull * n > size) return;
    g_mat = cdb + off;
    g_nmat = (int)n;
}
void eagl_chars_set_alias_query(int (*has)(uint32_t)) {
    g_has_alias = has;
}
/* record m's movement-sound material (u16 +6) of the shared .cdb's table (records +0x14,
 * count +0x10); 0 without a table (GERA: also for an index past the table) */
int eagl_chars_material_sound(int m) {
    if (!g_mat || m < 0 || m >= g_nmat) return 0;
    return (int16_t)(g_mat[16 * m + 6] | g_mat[16 * m + 7] << 8);
}
static const ImpTun *imp_find(uint32_t c) {
    for (int i = 0; i < g_nimp; i++)
        if (g_imp[i].name == c) return &g_imp[i];
    return NULL;
}
static int g_nimp_snd;
static void impact_level(void) {
    g_nimp_snd = 0;
    free(g_imp);
    g_imp = NULL;
    g_nimp = 0;
    int n = 0;
    for (uint32_t i = 0; i < g_bpd->nobj; i++)
        if (!strcmp(g_bpd->obj[i].cls, "ImpactParticleSystemTuning")) n++;
    g_imp = calloc(n ? n : 1, sizeof(ImpTun));
    for (uint32_t i = 0; i < g_bpd->nobj && g_imp; i++) {
        const BpdObject *o = &g_bpd->obj[i];
        if (strcmp(o->cls, "ImpactParticleSystemTuning")) continue;
        uint32_t nm = o->name && o->name[0] ? eagl_crc32(o->name) : 0xffffffffu; /* (only for a name) */
        if (imp_find(nm)) continue; /* the map keeps the first */
        ImpTun *t = &g_imp[g_nimp++];
        t->name = nm;
        int np = list_count(o, "Particle");
        if (np > 8)
            logf_("impacts: %s has %d Particles (the original writes past its 0x24-byte record): 8 kept", o->name, np);
        for (int k = 0; k < 8; k++) {
            const char *p = k < np ? list_str(o, "Particle", k) : NULL;
            t->part[k] = p ? impact_name_crc(p) : 0;
        }
    }
    logf_("impacts: %d material records, %d ImpactParticleSystemTunings", g_nmat, g_nimp);
}
static void norm_1f0b0(float v[3]) { /* x87 length, then SSE */
    float L = (float)sqrt((double)v[0] * v[0] + (double)v[1] * v[1] + (double)v[2] * v[2]);
    if (L == 0.0f) return;
    float r = 1.0f / L;
    v[0] = v[0] * r;
    v[1] = r * v[1];
    v[2] = r * v[2];
}
/* the impact frame (rows, translation in row 3) */
static void impact_frame(const float v[3], const float n[3], const float at[3], float M[16]) {
    float d = n[0] * v[0];
    d = d + v[1] * n[1];
    d = d + n[2] * v[2];
    float k = d * -2.0f;
    float f[3] = { n[0] * k + v[0], n[1] * k + v[1], n[2] * k + v[2] };
    float L = (float)sqrt((double)f[2] * f[2] + (double)f[1] * f[1] + (double)f[0] * f[0]);
    if (L != 0.0f) {
        float r = 1.0f / L;
        f[0] = r * f[0];
        f[1] = f[1] * r;
        f[2] = f[2] * r;
    }
    float y0 = (float)((double)f[1] * 0.0), z0 = (float)((double)f[2] * 0.0), x0 = f[0] * 0.0f;
    double sum = fabs((double)y0 + (double)f[0] + (double)z0);
    float r0[3], r1[3];
    if (!(0.9998999834060669 < sum)) { /* a = f x (1, 0, 0), b = a x f; rows b, a */
        float a[3] = { y0 - z0, f[2] - x0, x0 - f[1] };
        norm_1f0b0(a);
        r0[0] = a[1] * f[2] - a[2] * f[1];
        r0[1] = a[2] * f[0] - f[2] * a[0];
        r0[2] = f[1] * a[0] - a[1] * f[0];
        memcpy(r1, a, 12);
    } else { /* c = f x (0, 0, 1), rows c, f x c */
        float c[3] = { f[1] - z0, z0 - f[0], x0 - y0 };
        norm_1f0b0(c);
        memcpy(r0, c, 12);
        r1[0] = c[2] * f[1] - c[1] * f[2];
        r1[1] = f[2] * c[0] - c[2] * f[0];
        r1[2] = c[1] * f[0] - f[1] * c[0];
    }
    float W[16] = { r0[0], r0[1], r0[2], 0, r1[0], r1[1], r1[2], 0, f[0], f[1], f[2], 0, at[0], at[1], at[2], 1 };
    memcpy(M, W, 64);
}
static const char *const IMP_SND[46] = { NULL,
                                         "MetalLight",
                                         "MetalMedium",
                                         "MetalHeavy",
                                         "WoodHollow",
                                         "WoodSolid",
                                         "Brick",
                                         "Concrete",
                                         "Ceramic",
                                         "DirtWet",
                                         "DirtDry",
                                         "SandWet",
                                         "SandDry",
                                         "Mud",
                                         "GlassSpiderweb",
                                         "GlassBulletproof",
                                         "GlassShatter",
                                         "GlassShatterLarge",
                                         "GlassShatterPanes",
                                         "GlassBullethole",
                                         "Pillow",
                                         "Cloth",
                                         "Rug",
                                         "WaterShallow",
                                         "WaterDeep",
                                         "Spray",
                                         "Vapor",
                                         "Stream",
                                         "Foliage",
                                         "GrassTallMatted",
                                         "GrassShortMatted",
                                         "GrassShort",
                                         "GrassTall",
                                         "GrassDryMatted",
                                         "GrassDry",
                                         "Rice",
                                         "Bulb",
                                         "Rubber",
                                         "Gravel",
                                         "StoneSoft",
                                         "StoneHard",
                                         "Flesh",
                                         "Snow",
                                         "Bell",
                                         "Gong",
                                         "Armor" };
static const char *const PROJ_SND[9] = { NULL,    "Bullet", "Grenade", "Sword", "Helmet",
                                         "Melee", "Knife",  "Bayonet", "Shovel" };
/* the started impact sounds */
static uint32_t g_imp_snd[3];
static int g_nimp_snd;
static uint32_t (*g_snd_fixed)(const uint32_t *alias, int n, float dist, int az16);
void eagl_chars_set_audio_fixed(uint32_t (*fn)(const uint32_t *alias, int n, float dist, int az16)) {
    g_snd_fixed = fn;
}
/* a request's alias names: "ProjType_<type>_<material>" (material 1 or more), then "ProjType_<type>"; their count */
static int proj_names(int proj, int mat, char nm[2][64]) {
    int n = 0;
    if (mat >= 1) {
        snprintf(nm[n], sizeof nm[n], "ProjType_%s_%s", PROJ_SND[proj], IMP_SND[mat]);
        n++;
    }
    snprintf(nm[n], sizeof nm[n], "ProjType_%s", PROJ_SND[proj]);
    return n + 1;
}
/* GERA: their CRCs, made at the first request: [type][material] the first name's ([type][0]: "ProjType_<type>") */
static uint32_t g_proj_crc[9][46];
static int g_proj_crc_ok;
static void proj_crcs(void) {
    char nm[2][64];
    for (int p = 1; p <= 8; p++)
        for (int m = 0; m <= 45; m++) {
            proj_names(p, m, nm);
            g_proj_crc[p][m] = eagl_crc32(nm[0]);
        }
    g_proj_crc_ok = 1;
}
/* the projectile sound of a request (projectile type +0x38, 1..8; material +0x28, 0..45). Not while the
 * speech manager is held (never during GERA's gameplay steps). With three started already, the
 * oldest is stopped first and dropped. "ProjType_<type>_<material>" (tables;
 * the zone suffix never applies: +0x80bc is 0) when the material is 1 or more and the original chooses records for it,
 * else
 * "ProjType_<type>"; each record takes the request's azimuth / distance and emitter;
 * started, the handle joins the list. fixed: request (distance and azimuth set, no emitter),
 * else (the emitter at pos, overrides 0) */
static void proj_request(int proj, int mat, const float pos[3], int fixed, float dist, int az16) {
    if (proj < 1 || 8 < proj || 45 < mat) return;
    if (!g_proj_crc_ok) proj_crcs();
    uint32_t a[2];
    int n = 0;
    if (mat >= 1) a[n++] = g_proj_crc[proj][mat];
    a[n++] = g_proj_crc[proj][0];
    if (g_nimp_snd == 3) { /* (= 3: the oldest goes first; queued, it still lands before the new start) */
        if (g_snd_stop_q)
            g_snd_stop_q(g_imp_snd[0]);
        else if (g_snd_stop)
            g_snd_stop(g_imp_snd[0]);
        memmove(g_imp_snd, g_imp_snd + 1, 2 * sizeof(uint32_t));
        g_nimp_snd--;
    }
    uint32_t h = 0;
    if (fixed && g_snd_fixed)
        h = g_snd_fixed(a, n, dist, az16);
    else if (!fixed && g_snd_scaled)
        h = g_snd_scaled(a, n, pos, 1.0f, 1.0f);
    else if (g_snd_play) { /* (hosts without them: the first alias the bank has) */
        int k = 0;
        if (g_has_alias)
            while (k < n - 1 && !g_has_alias(a[k])) k++;
        h = g_snd_play(a[k], fixed ? NULL : pos);
    }
    static int cnt;
    if (++cnt <= 30) {
        char nm[2][64];
        proj_names(proj, mat, nm);
        if (fixed)
            logf_("impact sound %s (distance %.2f, azimuth %04x)%s", nm[0], dist, (unsigned)(az16 & 0xffff),
                  h ? "" : " (not played)");
        else
            logf_("impact sound %s at (%.2f %.2f %.2f)%s", nm[0], pos[0], pos[1], pos[2], h ? "" : " (not played)");
    }
    if (h) g_imp_snd[g_nimp_snd++] = h;
}
/* for a bullet: projectile type 2 - (!= 0) = 1 (the bullets' is
 * 0: no per-projectile count +0x358, which only the thrown objects keep, three at most) */
static void proj_sound(int proj, int mat, const float pos[3]) {
    proj_request(proj, mat, pos, 0, 0.0f, 0);
}
/* skipped while the SFX are muted. The listener is player
 * 0's node (game mode 4 takes the nearest player): the azimuth = the point
 * in the node's frame (its inverse: x = (R02 dz + R01 dy) + R00 dx, y the same with row 1; in single
 * precision), 0 unless x^2 + y^2 > 1e-4, else (short)(int)(atan2(x, y) x 0.15915494 x 65536) (x87,
 * 53-bit); the distance sqrt((dz^2 + dy^2) + dx^2) (x87) + 0.5: added on the x87 before the float store with player 0
 * as a float after it with 1. Then with them and no emitter; with 1 in game
 * mode 4 also "PL_HIT" on the hit player (multiplayer only). GERA's player node: the feet and the yaw frame (rows (cos
 * y, sin y, 0),
 * (-sin y, cos y, 0), (0, 0, 1)). */
static void pl_node_frame(float R[3][3]) {
    float y = g_pl_yaw * (float)M_PI / 180.0f, cy = cosf(y), sy = sinf(y);
    R[0][0] = cy;
    R[0][1] = sy;
    R[0][2] = 0.0f;
    R[1][0] = -sy;
    R[1][1] = cy;
    R[1][2] = 0.0f;
    R[2][0] = 0.0f;
    R[2][1] = 0.0f;
    R[2][2] = 1.0f;
}
static void proj_sound_at_player(int mat, int proj, const float pos[3], int player) {
    int az = 0;
    float dist = 0.5f;
    if (g_aim_on) {
        const float *L = g_cam_feet;
        float R[3][3];
        pl_node_frame(R);
        float dx = pos[0] - L[0], dy = pos[1] - L[1], dz = pos[2] - L[2];
        float x = (R[0][2] * dz + R[0][1] * dy) + R[0][0] * dx, yy = (R[1][2] * dz + R[1][1] * dy) + R[1][0] * dx;
        if (0.0000999999974737875f < x * x + yy * yy)
            az = (int16_t)(int64_t)(atan2((double)x, (double)yy) * (double)0.15915493667125702f * 65536.0);
        double ex = (double)pos[0] - L[0], ey = (double)pos[1] - L[1], ez = (double)pos[2] - L[2];
        double r = sqrt((ez * ez + ey * ey) + ex * ex);
        dist = player ? (float)r + 0.5f : (float)(r + 0.5);
    }
    proj_request(proj, mat, pos, 1, dist, az);
}
/* the map's entry (on; none: nothing). A sprite entry: its CullDistance (def +0x124) 0 or dist2 <= it^2 (SSE), then;
 * refused or culled, the entry's
 * (0 for a sprite entry) leaves nothing. A mesh entry: its CullDistance (the lfc
 * field) 0 or it^2 >= dist2, then. Either is added to the scene. Then sets the
 * frame and, OrientEmitter (mesh systems: 0), faces tgt */
static int impact_part(uint32_t c, const float M[16], float dist2, const float tgt[3]) {
    if (!g_parts) return -1;
    int h = -1;
    if (eagl_parts_has_def(g_parts, c)) {
        float cull = eagl_parts_def_cull(g_parts, c);
        if (cull == 0.0f || dist2 <= cull * cull) h = eagl_parts_create(g_parts, c, 0);
    } else if (eagl_parts_is_mesh(g_parts, c)) {
        float cull = eagl_parts_mesh_cull(g_parts, c);
        /* (COMISS / JC: unordered culls) */
        if (cull == 0.0f || cull * cull >= dist2) h = eagl_parts_create(g_parts, c, 0);
    }
    if (h < 0) return -1;
    eagl_parts_set_matrix(g_parts, h, M);
    eagl_parts_orient(g_parts, h, tgt);
    return h;
}
/* the nearest player's distance squared from p (over the 8 player slots; GERA: player 0, its node's
 * g_cam_feet): (p - q)^2 summed x, y, z (SSE), the minimum starting at 999999 (COMISS: NaN keeps
 * it) */
static float nearest_player_d2(const float p[3]) {
    float dx = p[0] - g_cam_feet[0], dy = p[1] - g_cam_feet[1], dz = p[2] - g_cam_feet[2];
    float d2 = dx * dx + dy * dy;
    d2 = d2 + dz * dz;
    float m = 999999.0f;
    if (m > d2) m = d2;
    return m;
}
/* the material's DECAL ObjectType (record +8) to the decal manager (eagl_decal.h)
 * with the hit normal, the projectile's (its matrix row 1 +0x80, the unit direction, not the
 * velocity flip is n . that > 1e-4, the same dot as its reflection) and the hit point */
static int (*g_decal_add)(uint32_t type, const float n[3], const float v[3], const float hit[3]);
void eagl_chars_set_decal_hook(int (*fn)(uint32_t type, const float n[3], const float v[3], const float hit[3])) {
    g_decal_add = fn;
}
static void impact_decal(const Bullet *b, const BHit *h, uint32_t decal) {
    if (!decal || !g_decal_add) return;
    int made = g_decal_add(decal, h->n, b->dir, b->hit);
    static int n;
    if (++n <= 20)
        logf_("decal %08x at (%.2f %.2f %.2f)%s", (unsigned)decal, b->hit[0], b->hit[1], b->hit[2],
              made ? "" : " (no DECAL definition)");
}
static void world_impact(const Bullet *b, const BHit *h) {
    const uint8_t *r = g_mat && h->mat >= 0 && h->mat < g_nmat ? g_mat + 16 * h->mat : NULL;
    BPF_T(wt0);
    float M[16];
    impact_frame(b->dir, h->n, b->hit, M);
    uint32_t eff = 0, decal = 0;
    int snd = 0;
    if (r) {
        memcpy(&eff, r + 0xc, 4);
        memcpy(&decal, r + 8, 4);
        snd = r[6] | r[7] << 8;
    }
    if ((b->flags & 0x40) && eff) {
        float d2 = nearest_player_d2(b->hit);
        int made = 0;
        /* in the map */
        if (g_parts && (eagl_parts_has_def(g_parts, eff) || eagl_parts_is_mesh(g_parts, eff))) {
            int ph = eagl_parts_create(g_parts, eff, 0); /* (a sprite system, or a mesh one) */
            if (ph >= 0) {
                eagl_parts_set_matrix(g_parts, ph, M);
                eagl_parts_orient(g_parts, ph, g_cam_feet);
                made++;
            }
        } else {
            const ImpTun *t = imp_find(eff);
            static int nw;
            ++nw;
            for (int k = 0; t && k < 8; k++) {
                int ph = t->part[k] ? impact_part(t->part[k], M, d2, g_cam_feet) : -1;
                if (ph < 0) continue;
                made++;
                /* (logging) */
                if (g_log && nw <= 6) eagl_parts_watch(g_parts, ph, 0xa0000000u | (uint32_t)nw << 4 | (uint32_t)k);
            }
        }
        BPF_N(15, made);
        static int n;
        if (++n <= 30)
            logf_("impact on material %d (effect %08x): %d systems at (%.2f %.2f %.2f), normal (%.3f %.3f %.3f)",
                  h->mat, (unsigned)eff, made, b->hit[0], b->hit[1], b->hit[2], h->n[0], h->n[1], h->n[2]);
    }
    BPF_ADD(2, wt0);
    BPF_T(wt1);
    if (b->allow_decal) impact_decal(b, h, decal); /* (the bullet's +0xd4) */
    BPF_ADD(3, wt1);
    BPF_T(wt2);
    float v2 = b->dir[0] * b->speed * (b->dir[0] * b->speed) + b->dir[1] * b->speed * (b->dir[1] * b->speed) +
               b->dir[2] * b->speed * (b->dir[2] * b->speed);
    /* (projectile type 1: is the bullet); only with a sound */
    if (snd && v2 >= 0.01f) proj_sound(1, snd, b->hit);
    BPF_ADD(4, wt2);
    BPF_T(wt3);
    if (snd) eagl_hear_noise(bullet_ai(b), b->hit, EAGL_NOISE_IMPACT, 6.0f);
    BPF_ADD(5, wt3);
}
/* (the streaming host's: the same frame, then a PARTICLE / MESHPARTICLES effect
 * only (no tuning lookup, no 0x40 test) facing player 0, the decal, the sound and the AI noise always, and
 * the bullet's pass-through for a material with flag bit 0. No Havok body has the host as its owner (
 * callers: the original runs on the compartments), so no bullet reaches it: not ported.) */
static void impact_at(uint32_t tuning, const float pos[3], const float n[3]) {
    eagl_chars_impact_fx(tuning, pos, n);
}
/* ParticleArea's: its BulletImpactSound at the hit and its
 * BulletImpactParticles (with the normal (0, 0, 1)); the bullet then passes through */
static void area_impact(Bullet *b, const BHit *h) {
    uint32_t snd = 0, fx = 0;
    if (g_area_hit) g_area_hit(g_area_ctx, h->area, b->hit, &snd, &fx);
    if (snd && g_snd_play) g_snd_play(snd, b->hit);
    static const float up[3] = { 0, 0, 1 };
    if (fx) impact_at(fx, b->hit, up);
}
void eagl_chars_set_areas(int (*ray)(void *, const float *, const float *, float *),
                          void (*hit)(void *, int, const float *, uint32_t *, uint32_t *), void *ctx) {
    g_area_ray = ray;
    g_area_hit = hit;
    g_area_ctx = ctx;
}
/* the living soldiers' .bpd instances and positions (for the script's NPC proximity); returns the count */
int eagl_chars_npc_proximity(const void **npc, float *pos, uint8_t *alive, uint8_t *knock, int max) {
    int n = 0;
    for (int i = 0; i < g_nsol && n < max; i++) {
        const Soldier *s = &g_sol[i];
        if (!s->npc) continue;
        memcpy(pos + 3 * n, s->pos, 12); /* the character's */
        npc[n] = s->npc;
        alive[n] = !s->dead && s->health > 0.0f; /* the AI's (health +0xd60) > 0 */
        knock[n] = s->ag && s->ag->mode == 5;    /* (+0x28) = 5: CKnockBackState */
        n++;
    }
    return n;
}
/* the character's proximity point: its matrix's translation; while ragdolling (+0xce8) joint 4's model-space
 * translation (+0x138 + 4 x 0x40, row 3: JO_thoracic on GE2Human) times the matrix */
int eagl_chars_npc_positions(const void **npc, float *pos, uint8_t *knock, int max) {
    int n = 0;
    for (int i = 0; i < g_nsol && n < max; i++) {
        const Soldier *s = &g_sol[i];
        if (!s->npc) continue;
        float *p = pos + 3 * n;
        if (s->ragdoll && s->Wm && g_ct[s->ct].skel.n > 4) {
            const float *J = &s->Wm[4][12], *M = s->M;
            for (int k = 0; k < 3; k++) p[k] = J[0] * M[k] + J[1] * M[4 + k] + J[2] * M[8 + k] + M[12 + k];
        } else
            memcpy(p, s->M + 12, 12);
        npc[n] = s->npc;
        knock[n] = s->ag && s->ag->mode == 5; /* (+0x28) = 5: CKnockBackState */
        n++;
    }
    return n;
}
static void th_log(void *u, const char *l) {
    (void)u;
    logf_("%s", l);
}
static int th_owner_is_npc(void *u, int o) {
    (void)u;
    return o >= 0 && o < OWNER_PLAYER;
} /* (EAGL_OWNER_GONE: 1) */
static int th_owner_offset(void *u, int o, float off[3]) { /* the thrower's NPCMutator */
    (void)u;
    if (o < 0 || o >= g_nsol || o >= OWNER_PLAYER) return 0; /* (a removed thrower: EAGL_OWNER_GONE) */
    return mut_offset(&g_sol[o], off);
}
static void th_sound(void *u, const char *alias, const float pos[3]) {
    (void)u;
    uint32_t h = g_snd_play ? g_snd_play(eagl_crc32(alias), pos) : 0;
    static int n;
    if (++n <= 40)
        logf_("thrown: sound %s at (%.2f %.2f %.2f)%s", alias, pos[0], pos[1], pos[2], h ? "" : " (not played)");
}
/* the thrown objects' attached ImpactPFX (a stuck charge's, a settled grenade's) */
static struct {
    int id, h;
} g_blinky[32];
static int th_parent(void *ctx, float M[16]) {
    int id = (int)(intptr_t)ctx;
    for (int i = 0; i < eagl_thrown_count(); i++) {
        const EaglThrown *o = eagl_thrown_get(i);
        if (o && o->id == id) {
            memcpy(M, o->M, 64);
            return 1;
        }
    }
    return 0;
}
static void th_particle(void *u, uint32_t type, const float M[16], int att) {
    (void)u;
    int h = g_parts ? eagl_parts_create(g_parts, type, 0) : -1;
    if (h < 0) return;
    eagl_parts_set_matrix(g_parts, h, M);
    if (att) {
        /* then the system's(this, 0, 0, 0): no local matrix, so its
         * local is reset to the identity and it sits on the object. */
        eagl_parts_attach_reset(g_parts, h, th_parent, (void *)(intptr_t)att);
        for (int i = 0; i < 32; i++)
            if (!g_blinky[i].id) {
                g_blinky[i].id = att;
                g_blinky[i].h = h;
                break;
            }
        static int n;
        if (++n <= 20)
            logf_("thrown %d: particle %08x attached at (%.2f %.2f %.2f)", att, (unsigned)type, M[12], M[13], M[14]);
    }
}
/* the smoke trail of a thrown object: the object's matrix
 * (GERA's set_matrix does both: local = world, the dynamics reset); the velocity */
static int th_trail(void *u, uint32_t type, const float M[16], const float vel[3]) {
    (void)u;
    int h = g_parts ? eagl_parts_create(g_parts, type, 0) : -1;
    if (h < 0) return -1;
    eagl_parts_set_matrix(g_parts, h, M);
    eagl_parts_set_velocity(g_parts, h, vel);
    static int n;
    if (++n <= 20)
        logf_("thrown: smoke trail %08x at (%.2f %.2f %.2f), %.1f m/s", (unsigned)type, M[12], M[13], M[14],
              sqrtf(vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2]));
    return h;
}
static void th_trail_stop(void *u, int h) {
    (void)u;
    if (g_parts) eagl_parts_stop(g_parts, h);
}
/* the AI's live grenades: the original appends a grenade at its init (ThisWeaponType WEAPON_TYPE_Grenade), erases it
 * keeping the order (memmove) at its explosion or its
 * release; emptied at the AI's level start. Read by the grenade responses
 * . */
/* a thrown object leaves the world: the systems attached to it leave the scene with its node */
static void th_gone(void *u, int id) {
    (void)u;
    for (int i = 0; i < 32; i++)
        if (g_blinky[i].id == id) {
            if (g_parts) eagl_parts_kill(g_parts, g_blinky[i].h);
            g_blinky[i].id = 0;
        }
}
static void th_ai_grenade(void *u, int id, int added, const float pos[3]) {
    (void)u;
    (void)pos;
    if (added) {
        if (g_nglive < 64) g_glive[g_nglive++] = id;
        return;
    }
    for (int i = 0; i < g_nglive; i++)
        if (g_glive[i] == id) {
            memmove(&g_glive[i], &g_glive[i + 1], (size_t)(g_nglive - i - 1) * sizeof(int));
            g_nglive--;
            break;
        }
}
/* the world ray of a thrown object (with the collector): the closest hit of the triangles, the
 * soldiers' layer-29 bodies (refined by their boxes, as the bullets' cast) and the player's proxy; each hit with its
 * owner (property 1) and the owner's layer (a character's +0x150 = 3, the player's node 2). Sight rays
 * (layer 0x20, the explosion's occlusion test) see the triangles only. */
/* the thrown objects' world ray with the hit's owner (main.c): comp as bullet_ray_mat's (a compartment's chunk, -1
 * none, -2 the merged static boxes, -3 a moving part without its object, -10 - i placed object i's moving triangles)
 * and part the moving triangle's collision part; mat the .cdb triangle's material */
static int (*g_thray)(void *ctx, const float a[3], const float b[3], uint32_t layer, float *f, float n[3], int *mat,
                      int *comp, int *part);
static int (*g_part_frame)(void *ctx, int obj, int part, float M[16]);
void eagl_chars_set_thrown_world(int (*ray)(void *ctx, const float a[3], const float b[3], uint32_t layer, float *f,
                                            float n[3], int *mat, int *comp, int *part),
                                 int (*part_frame)(void *ctx, int obj, int part, float M[16])) {
    g_thray = ray;
    g_part_frame = part_frame;
}
static int th_ray(void *u, const float a[3], const float b[3], uint32_t layer, EaglThrownHit *h) {
    (void)u;
    float best = 2.0f, f, n[3];
    int hit = 0;
    h->att = EAGL_ATT_NONE;
    h->att_a = h->att_b = -1;
    h->mat = -1;
    if (g_thray) {
        int mat = -1, comp = -1, part = -1;
        if (g_thray(g_wray_ctx, a, b, layer, &f, n, &mat, &comp, &part) && f < best) {
            best = f;
            memcpy(h->n, n, 12);
            h->owner = EAGL_OWNER_WORLD;
            h->layer = 0;
            hit = 1;
            /* the hit body's property 1: the compartment for level geometry, a placed object's part (a
             * composite's bone proxy / a CStaticObj), the static boxes of objects without a script (GERA merges them:
             * static) */
            if (comp <= -10) {
                h->att = EAGL_ATT_OBJ;
                h->att_a = -10 - comp;
                h->att_b = part;
            } else if (comp <= -2)
                h->att = EAGL_ATT_STATIC;
            else {
                h->att = EAGL_ATT_COMP;
                h->att_a = comp;
                h->mat = mat;
            }
        }
    } else if (g_wray && g_wray(g_wray_ctx, a, b, layer, &f, n) && f < best) {
        best = f;
        memcpy(h->n, n, 12);
        h->owner = EAGL_OWNER_WORLD;
        h->layer = 0;
        hit = 1;
        h->att = EAGL_ATT_STATIC;
    }
    if (layer != 0x20)
        for (int i = 0; i < g_nsol; i++) {
            Soldier *s = &g_sol[i];
            if (!coll_filter(layer, s->body_layer)) continue;
            if (!s->Wm || !g_ct[s->ct].nbox || s->ragdoll) continue;
            const float *cp = s->cap; /* the capsule body, unrotated ((0, 0, 1.25) .. 0) */
            float fc;
            if (!hk_ray_capsule_world(a, b, cp, 1.25f, 0.0f, 0.75f, &fc, NULL) || !(fc < (best < 1.0f ? best : 1.0f)))
                continue;
            float e[3] = { a[0] + 8.0f * (b[0] - a[0]), a[1] + 8.0f * (b[1] - a[1]), a[2] + 8.0f * (b[2] - a[2]) };
            float fb;
            int bx;
            if (!npc_ray_boxes(s, a, e, &fb, &bx, n)) continue;
            fb *= 8.0f;
            if (fb < best) { /* +0x150 */
                best = fb;
                memcpy(h->n, n, 12);
                h->owner = i;
                h->layer = s->team_hint;
                hit = 1;
                /* keeps the box's joint (+0xcd8), which a sticking charge's finds in the skeleton */
                h->att = EAGL_ATT_SOLDIER;
                h->att_a = i;
                h->att_b = g_ct[s->ct].box[bx].joint;
                h->mat = -1;
            }
        }
    if (layer != 0x20 && g_aim_on && coll_filter(layer, 2)) {
        float fp, np[3]; /* v0 (0, 0, r + 1), v1 (0, 0, r + 0.05) at the feet */
        if (hk_ray_capsule_world(a, b, g_cam_feet, g_pl_radius + 1.0f, g_pl_radius + 0.05f, g_pl_radius, &fp, np) &&
            fp < best) {
            best = fp;
            hit = 1;
            h->owner = OWNER_PLAYER;
            h->layer = 2;
            h->att = EAGL_ATT_PLAYER;
            h->att_a = h->att_b = -1;
            h->mat = -1;
            memcpy(h->n, np, 12); /* the capsule's normal */
        }
    }
    /* the eye shields' sphere bodies (layer 0x1d the NPCs', 0x1c the player's; the player's grenades (10) meet
     * 0x1d, the enemies' (11) 0x1c, the allies' (12) neither), as the bullets' cast has them (shield_spheres); the
     * owner's is 0xff */
    {
        float fs, ns[3], c[3];
        if (coll_filter(layer, 0x1d))
            for (int i = 0; i < g_nsol; i++) {
                Soldier *o = &g_sol[i];
                if (!o->sm || !eagl_npcsm_shield_bubble(o->sm)) continue;
                npc_bubble_centre(o, c);
                if (ray_sphere(a, b, c, 1.1f, &fs, ns) && fs < best) {
                    best = fs;
                    memcpy(h->n, ns, 12);
                    h->owner = EAGL_OWNER_SHIELD;
                    h->shield = i;
                    h->layer = 0xff;
                    hit = 1;
                }
            }
        if (g_aim_on && eagl_eye_bubble_on() && coll_filter(layer, 0x1c)) {
            float r = eagl_eye_shield_radius();
            c[0] = g_cam_feet[0];
            c[1] = g_cam_feet[1];
            c[2] = g_cam_feet[2] + r;
            if (ray_sphere(a, b, c, r, &fs, ns) && fs < best) {
                best = fs;
                memcpy(h->n, ns, 12);
                h->owner = EAGL_OWNER_SHIELD;
                h->shield = -1;
                h->layer = 0xff;
                hit = 1;
            }
        }
    }
    if (hit) h->f = best;
    return hit;
}
/* the occlusion rays of an explosion (with the collector): the triangles on the layer, leaving out
 * one placed object's (the target's); characters are not on those layers' pairs */
static int th_ray_skip(void *u, const float a[3], const float b[3], uint32_t layer, int skip_obj, EaglThrownHit *h) {
    if (!g_wray_skip) return th_ray(u, a, b, layer, h);
    float f, n[3];
    if (!g_wray_skip(g_wray_ctx, a, b, layer, skip_obj, &f, n)) return 0;
    h->f = f;
    memcpy(h->n, n, 12);
    h->owner = EAGL_OWNER_WORLD;
    h->layer = 0;
    return 1;
}
static float seg_dist(const float p[3], const float a[3], const float b[3]) {
    float ab[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] }, ap[3] = { p[0] - a[0], p[1] - a[1], p[2] - a[2] };
    float l = ab[0] * ab[0] + ab[1] * ab[1] + ab[2] * ab[2],
          t = l > 0 ? (ap[0] * ab[0] + ap[1] * ab[1] + ap[2] * ab[2]) / l : 0;
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    float q[3] = { ap[0] - ab[0] * t, ap[1] - ab[1] * t, ap[2] - ab[2] * t };
    return sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
}
/* an eye shield hit by a thrown object (to its thrown branch; eagl_thrown.c shield_hit does the rest) */
static void th_shield(void *u, int shield, int owner, const float d[3], const float n[3], const float pt[3],
                      float M[16]) {
    (void)u;
    Soldier *t = shield >= 0 && shield < g_nsol ? &g_sol[shield] : NULL;
    shield_matrix(d, n, pt, M);
    shield_burst(t, M);
    eagl_chars_noise(owner, pt, EAGL_NOISE_IMPACT, 6.0f);
    logf_("thrown: on %s's eye shield at (%.2f %.2f %.2f)", t ? sol_name(t) : "the player", pt[0], pt[1], pt[2]);
}
/* a sticking charge's parent frame now (mode 3: the parent's, a character's with the bone's
 * model-space matrix before it); 0 when the parent is gone */
static int th_parent_frame(void *u, int att, int a, int b, float M[16]) {
    (void)u;
    static const float I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    switch (att) {
        /* (its unload: eagl_thrown_parent_gone) */
        case EAGL_ATT_COMP:
        case EAGL_ATT_STATIC: memcpy(M, I, 64); return 1;
        case EAGL_ATT_OBJ: return g_part_frame && g_part_frame(g_wray_ctx, a, b, M);
        case EAGL_ATT_SOLDIER: {
            if (a < 0 || a >= g_nsol) return 0;
            const Soldier *s = &g_sol[a];
            if (!s->Wm || b < 0 || b >= (int)g_ct[s->ct].skel.n) return 0;
            const float *J = s->Wm[b];
            for (int r = 0; r < 4; r++)
                for (int c = 0; c < 4; c++)
                    M[4 * r + c] = J[4 * r] * s->M[c] + J[4 * r + 1] * s->M[4 + c] + J[4 * r + 2] * s->M[8 + c] +
                                   J[4 * r + 3] * s->M[12 + c];
            return 1;
        }
        case EAGL_ATT_PLAYER: { /* the player's node: the yaw frame at the feet */
            float R[3][3];
            pl_node_frame(R);
            for (int r = 0; r < 3; r++) {
                for (int c = 0; c < 3; c++) M[4 * r + c] = R[r][c];
                M[4 * r + 3] = 0.0f;
            }
            M[12] = g_cam_feet[0];
            M[13] = g_cam_feet[1];
            M[14] = g_cam_feet[2];
            M[15] = 1.0f;
            return 1;
        }
        default: return 0;
    }
}
/* the compartment's for a thrown object: nothing without the material's sound; then the
 * request (projectile type 2 - (!= 0) = 2, "Grenade") when the thrown side allowed it, and the stimulus */
static void th_world_hit(void *u, int owner, int mat, const float pt[3], int sound) {
    (void)u;
    int snd = eagl_chars_material_sound(mat);
    if (!snd) return;
    if (sound) proj_sound(2, snd, pt);
    eagl_chars_noise(owner, pt, EAGL_NOISE_IMPACT, 6.0f);
}
static void ph_explosion(const EaglExplDamage *d);
/* the sphere's penetrations (hkSimpleShapePhantom of BlastRadius on layer 34 pairs with 29 and 2), each owner
 * once through the record's */
static void th_explode(void *u, const EaglExplosion *e) {
    (void)u;
    WDS("explosion", "the AI stimulus");
    if (!e->no_light && e->damage > 1.0000000116860974e-07f) /* unless +0x44, the AI stimulus first */
        eagl_chars_noise(e->owner, e->center, EAGL_NOISE_EXPLOSION, 40.0f);
    WDS("explosion", "light and soldiers");
    /* unless +0x44, "ExplosionLight" (a set of 2) at +0x10 */
    if (!e->no_light && g_lights)
        eagl_lights_spawn(g_lights, EAGL_LIGHT_EXPLOSION, eagl_crc32("ExplosionLight"), e->center);
    int n = 0;
    for (int i = 0; i < g_nsol; i++) {
        Soldier *s = &g_sol[i];
        if (!s->Wm || s->ragdoll) continue;
        /* the hit capsule body unrotated at the position ((0, 0, 1.25) .. 0) */
        float p0[3] = { s->cap[0], s->cap[1], s->cap[2] }, p1[3] = { s->cap[0], s->cap[1], s->cap[2] + 1.25f };
        /* the owner once by any of its collidables the layer-34 sphere meets: the hit capsule (29 meets 34,
         * team 1's 0x33 does not) or the proxy's phantom (the hint: 6 and 8 meet 34, 3 does not) */
        int in = coll_filter(34, s->body_layer) && seg_dist(e->center, p0, p1) < e->radius + 0.75f;
        if (!in && s->px && coll_filter(34, s->px->layer)) {
            float q[3] = { e->center[0] - s->px->pos[0], e->center[1] - s->px->pos[1], e->center[2] - s->px->pos[2] };
            in = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]) < e->radius + 0.3f;
        }
        if (!in) continue;
        EaglExplTarget t;
        memset(&t, 0, sizeof(t));
        t.id = i;
        memcpy(t.pos, &s->M[12], 12);
        t.fwd[0] = s->M[4];
        t.fwd[1] = s->M[5];
        t.fwd[2] = s->M[6];
        int hj = eagl_skel_find(&g_ct[s->ct].skel, "JO_head");
        t.head_z = hj >= 0 ? s->Wm[hj][12] * s->M[2] + s->Wm[hj][13] * s->M[6] + s->Wm[hj][14] * s->M[10] + s->M[14]
                           : s->M[14] + 1.7f;
        t.character = 1;
        t.closeable = 1;
        t.dispatch = 1;
        EaglExplDamage d;
        if (eagl_explosion_hit(e, &t, &d) != 1) {
            logf_("explosion: soldier %s inside the sphere but out of range or behind cover",
                  ((const BpdObject *)s->npc)->name);
            continue;
        }
        n++;
        DmgMsg m;
        dmg_init(&m);
        m.damage = d.damage;
        m.sector = d.sector;
        m.type = d.type;
        m.zone = d.zone;
        m.mode = d.mode;
        m.wtype = d.wtype;
        m.player = d.attacker == OWNER_PLAYER;
        m.blast = d.blast;
        memcpy(m.pos, d.pos, 12);
        {
            EaglAgent *a = owner_ai(d.attacker);
            m.att_team = a ? a->team : -1;
            m.att = a;
        }
        logf_("explosion: soldier %s at %.2f m (falloff %.2f): damage %.1f, type %d, zone %d, sector %d",
              ((const BpdObject *)s->npc)->name, d.dist, d.falloff, d.damage, d.type, d.zone, d.sector);
        WDS(((const BpdObject *)s->npc)->name, "explosion: the soldier's damage");
        npc_damage(s, &m);
    }
    WDS("explosion", "the player");
    if (g_aim_on && g_pl_ag_on && coll_filter(34, 2)) {
        float p0[3] = { g_cam_feet[0], g_cam_feet[1], g_cam_feet[2] + g_pl_radius + 0.05f };
        float p1[3] = { g_cam_feet[0], g_cam_feet[1], g_cam_feet[2] + g_pl_radius + 1.0f };
        if (seg_dist(e->center, p0, p1) < e->radius + g_pl_radius) {
            EaglExplTarget t;
            memset(&t, 0, sizeof(t));
            t.id = OWNER_PLAYER;
            memcpy(t.pos, g_cam_feet, 12);
            t.fwd[0] = g_pl_ag.fwd[0];
            t.fwd[1] = g_pl_ag.fwd[1];
            t.fwd[2] = 0;
            t.player = 1;
            t.closeable = 1;
            t.dispatch = 1;
            t.invulnerable = (g_ph.flags & 0x40u) != 0;
            EaglExplDamage d;
            if (eagl_explosion_hit(e, &t, &d) == 1) {
                n++;
                ph_explosion(&d);
            } else
                logf_("explosion: the player inside the sphere but out of range or behind cover");
        }
    }
    WDS("explosion", "the thrown objects");
    /* ExplodesFromExplosion's phantoms (+0x3b0: a 0.05 sphere on the object's layer; the player's charges are
     * on layer 10, which meets 34; the soldiers' 11 / 12 do not): projectile branch sets the object off unless the
     * three sight rays are blocked. is
     * the object's position (+0xa0), its +0x80 row */
    for (int i = 0; i < eagl_thrown_count(); i++) {
        float pp[3];
        uint32_t ly;
        int id = eagl_thrown_blast_phantom(i, pp, &ly);
        if (!id || !coll_filter(34, ly)) continue;
        float q[3] = { e->center[0] - pp[0], e->center[1] - pp[1], e->center[2] - pp[2] };
        if (!(sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]) < e->radius + 0.05f)) continue;
        const EaglThrown *o = eagl_thrown_get(i);
        EaglExplTarget t;
        memset(&t, 0, sizeof(t));
        t.id = id;
        memcpy(t.pos, &o->M[12], 12);
        memcpy(t.fwd, &o->M[4], 12);
        t.closeable = 1;
        t.projectile = 1;
        t.obj = -1;
        EaglExplDamage d;
        if (eagl_explosion_hit(e, &t, &d) == 2) {
            logf_("explosion: thrown %d (%s) set off", id, o->d && o->d->name ? o->d->name : "?");
            eagl_thrown_detonate(id);
        }
    }
    WDS("explosion", "the placed objects");
    if (g_obj_expl) n += g_obj_expl(g_obj_ctx, e); /* the placed objects (mechanics) */
    WDS("explosion", "done");
    logf_("explosion at (%.2f %.2f %.2f): %d target(s) damaged", e->center[0], e->center[1], e->center[2], n);
}
void eagl_chars_explode(const EaglExplosion *e) {
    th_explode(NULL, e);
}
/* (ParticleArea's BulletImpactParticles, ImpactComponent, the mechanics): an
 * ImpactParticleSystemTuning at pos facing n (rows: two from n x (0, 0, 1) when |n.x| > 0.9999, else n x (1, 0, 0),
 * each normalised; n; pos), each of its systems through with the nearest player's squared distance
 * (999999 at most), facing player 0 */
void eagl_chars_impact_fx(uint32_t tuning, const float pos[3], const float n[3]) {
    const ImpTun *t = imp_find(tuning);
    if (!t) return;
    float r0[3], r1[3];
    float z0 = n[2] * 0.0f;
    if (0.9998999834060669f < fabsf(n[2] * 0.0f + n[1] * 0.0f + n[0])) {
        float a[3] = { n[1] - z0, z0 - n[0], n[0] * 0.0f - n[1] * 0.0f };
        norm_1f0b0(a);
        memcpy(r0, a, 12);
        float bb[3] = { a[2] * n[1] - n[2] * a[1], n[2] * a[0] - a[2] * n[0], a[1] * n[0] - n[1] * a[0] };
        norm_1f0b0(bb);
        memcpy(r1, bb, 12);
    } else {
        float a[3] = { n[1] * 0.0f - z0, n[2] - n[0] * 0.0f, n[0] * 0.0f - n[1] };
        norm_1f0b0(a);
        memcpy(r1, a, 12);
        float bb[3] = { n[2] * a[1] - a[2] * n[1], a[2] * n[0] - n[2] * a[0], n[1] * a[0] - a[1] * n[0] };
        norm_1f0b0(bb);
        memcpy(r0, bb, 12);
    }
    float M[16] = { r0[0], r0[1], r0[2], 0, r1[0], r1[1], r1[2], 0, n[0], n[1], n[2], 0, pos[0], pos[1], pos[2], 1 };
    float d2 = nearest_player_d2(pos);
    int made = 0;
    static int nl;
    ++nl;
    for (int k = 0; k < 8; k++) {
        int h = t->part[k] ? impact_part(t->part[k], M, d2, g_cam_feet) : -1;
        if (h < 0) continue;
        made++;
        /* (logging) */
        if (g_log && nl <= 12) eagl_parts_watch(g_parts, h, 0xc0000000u | (uint32_t)nl << 4 | (uint32_t)k);
    }
    if (nl <= 30)
        logf_(
            "object impact effect %08x (watch c%07x): %d systems at (%.2f %.2f %.2f), normal (%.3f %.3f %.3f), player %.1f m",
            (unsigned)tuning, (unsigned)(nl << 4), made, pos[0], pos[1], pos[2], n[0], n[1], n[2], sqrtf(d2));
}
/* for a placed object: the bullet's direction against the object's rows 1 / 0 */
int eagl_chars_hit_sector(const float dir[3], const float fwd[3], const float right[3]) {
    return hit_sector(dir, fwd, right);
}
/* the player's node as the explosion's target: its handler (the FirstPersonViewScript's 0x2e) takes
 * the stack telegram: mode 2 (armour, then health), type 5, the zone and sector by the blast's side */
static void ph_explosion(const EaglExplDamage *d) {
    DmgMsg m;
    dmg_init(&m);
    m.damage = d->damage;
    m.sector = d->sector;
    m.type = d->type;
    m.zone = d->zone;
    m.mode = d->mode;
    m.wtype = d->wtype;
    m.blast = d->blast;
    memcpy(m.pos, d->pos, 12);
    m.player = d->attacker == OWNER_PLAYER;
    {
        EaglAgent *a = owner_ai(d->attacker);
        m.att_team = a ? a->team : -1;
        m.att = a;
    }
    float h0 = g_pl_ag.hp, a0 = g_pl_armor;
    g_fpv_arg = &m;
    fpv_msg(0x2e);
    g_fpv_arg = NULL;
    g_ph.sector = m.sector;
    logf_(
        "explosion: the player at %.2f m (falloff %.2f): damage %.1f, type %d, sector %d: health %.1f -> %.1f, armour %.1f -> %.1f",
        d->dist, d->falloff, d->damage, d->type, d->sector, h0, g_pl_ag.hp, a0, g_pl_armor);
}
static void thrown_level(int pool) {
    EaglThrownHost h = { 0 };
    h.shield = th_shield;
    h.ray = th_ray;
    h.explode = th_explode;
    h.sound = th_sound;
    h.particle = th_particle;
    h.log = g_log ? th_log : NULL;
    h.owner_offset = th_owner_offset;
    h.crt_rand = th_crt_rand;
    h.owner_is_npc = th_owner_is_npc;
    h.ai_grenade = th_ai_grenade;
    h.ray_skip = th_ray_skip;
    h.parent_frame = th_parent_frame;
    h.world_hit = th_world_hit;
    h.trail = th_trail;
    h.trail_stop = th_trail_stop;
    h.player_pos = sm_player_pos;
    h.gone = th_gone;
    eagl_thrown_init(&h, pool);
    eagl_thrown_clear();
    memset(g_blinky, 0, sizeof(g_blinky));
    g_nglive = 0;
    eagl_npcsm_level_start();
    int nd = 0;
    for (uint32_t i = 0; i < g_bpd->nobj; i++) {
        const BpdObject *o = &g_bpd->obj[i];
        if (strcmp(o->cls, "ThrownBulletTuning")) continue;
        EaglThrownDef d;
        memset(&d, 0, sizeof(d));
        d.type = (uint32_t)bpd_get_int(g_bpd, o, "BulletType", 0);
        d.name = o->name;
        d.weight = bpd_get_float(g_bpd, o, "Weight", 0);
        d.damage = bpd_get_float(g_bpd, o, "Damage", 0);
        d.veh_mult = bpd_get_float(g_bpd, o, "VehicleDamageMultiplier", 0);
        d.frame_life = (int16_t)bpd_get_int(g_bpd, o, "FrameLife", 0);
        d.min_power = bpd_get_float(g_bpd, o, "MinPower", 0);
        d.max_power = bpd_get_float(g_bpd, o, "MaxPower", 0);
        d.friction = bpd_get_float(g_bpd, o, "Friction", 0);
        d.bounciness = bpd_get_float(g_bpd, o, "Bounciness", 0);
        d.blast_inner = bpd_get_float(g_bpd, o, "BlastInnerRadius", 0);
        d.blast_radius = bpd_get_float(g_bpd, o, "BlastRadius", 0);
        d.blast_hoff = bpd_get_float(g_bpd, o, "BlastHeightOffset", 0);
        d.does_explode = (uint8_t)bpd_get_int(g_bpd, o, "DoesExplode", 0);
        d.apply_gravity = (uint8_t)bpd_get_int(g_bpd, o, "ApplyGravity", 0);
        d.min_frame_life = bpd_get_int(g_bpd, o, "MinFrameLife", 0);
        d.explode_on_contact = (uint8_t)bpd_get_int(g_bpd, o, "ExplodeOnContact", 0);
        d.particle_dist = bpd_get_float(g_bpd, o, "ParticleDistance", 0);
        d.wtype = (uint32_t)bpd_get_int(g_bpd, o, "ThisWeaponType", 0);
        d.pitch = bpd_get_float(g_bpd, o, "PitchInDegrees", 0) * 0.01745329238474369f;
        d.det_beep = bpd_get_float(g_bpd, o, "DetonatorBeepFrequency", 0);
        d.gren_beep = bpd_get_float(g_bpd, o, "GrenadeBeepFrequency", 0);
        d.det_settle = bpd_get_float(g_bpd, o, "DetonatorSettleTime", 0);
        d.gren_settle = bpd_get_float(g_bpd, o, "GrenadeSettleTime", 0);
        d.npc_gren_settle = bpd_get_float(g_bpd, o, "NPCGrenadeSettleTime", 0);
        d.prox_delay = bpd_get_float(g_bpd, o, "ProximityEnableDelayInTicks", 0);
        d.activate_radius = bpd_get_float(g_bpd, o, "ActivateRadius", 0);
        uint32_t fl = 0;
        if (bpd_get_int(g_bpd, o, "IsEyePower", 0) & 0xff) fl |= 8;
        if (bpd_get_int(g_bpd, o, "IsProximityExplode", 0) & 0xff) fl |= 0x10;
        if (bpd_get_int(g_bpd, o, "NoHeadShot", 0) & 0xff) fl |= 0x40;
        if (bpd_get_int(g_bpd, o, "ExplodesFromExplosion", 0) & 0xff) fl |= 0x80;
        if (bpd_get_int(g_bpd, o, "ActivateFromPlayerRadius", 0) & 0xff) fl |= 0x100;
        int hi = bpd_get_int(g_bpd, o, "HowToHandleImpacts", 0);
        fl |= (hi == 3 ? 0x24u : 0) | (hi == 2 ? 4u : 0) | (hi == 1 ? 2u : 0) | (hi == 0 ? 1u : 0);
        d.flags = fl;
        const char *st = bpd_str(o, "SmokeTrail"), *ip = bpd_str(o, "ImpactPFX"), *bc = bpd_str(o, "BulletCRPFile");
        d.smoke_trail = st && *st ? crp_type(st) : 0;
        d.impact_pfx = ip && *ip ? crp_type(ip) : 0;
        d.crp_type = bc && *bc ? crp_type(bc) : 0;
        for (int k = 0; k < 8; k++) {
            const char *ps = list_str(o, "ExplosionParticles", k);
            if (!ps) break;
            d.parts[d.nparts++] = crp_type(ps);
        }
        eagl_thrown_add_def(&d);
        nd++;
    }
    logf_("thrown projectiles: %d ThrownBulletTuning types, pool %d", nd, pool);
}

/* (PassThroughWalls): the bullet moves 0.02 past the hit along its direction and goes on */
static void bullet_pass(Bullet *b) {
    for (int k = 0; k < 3; k++) {
        b->prev[k] = b->hit[k] + 0.02f * b->dir[k];
        b->pos[k] = b->prev[k];
    }
    b->flags &= ~1;
}
/* a placed object's for a bullet: the force (10 x the velocity, z + 100; ->
 * motion applyForce) on its body, nothing on a fixed or keyframed one (every placed object's: only the dump
 * objects' bodies are dynamic, dump_impact), then, when it has a script (+0x100), the record to it
 * as 0x2e: [0] the bullet owner's script, [1] the damage, [2] the sector (with
 * the object's rows 1 / 0), [3] the type, [9] the gun's weapon type, +0x30 the hit,
 * +0x40 its normal, [0x14] VehicleDamageMultiplier; the script's part (the damage states) is
 * eagl_script_obj_bullet; +0x10 (the hit's +0x24), +0x1c / +0x20 (the hit's x / y from the object's position) are not
 * kept: no 0x2e handler a placed static object has reads them. Never the world's material effect. */
static int obj_impact(Bullet *b, const BHit *h) {
    int obj = -10 - h->comp;
    if (!g_obj_bullet) return 0;
    EaglObjHit r;
    memset(&r, 0, sizeof(r));
    r.attacker = -1;
    if (b->player)
        r.attacker = OWNER_PLAYER;
    else
        for (int i = 0; i < g_nsol; i++)
            if (b->owner_npc && g_sol[i].npc == b->owner_npc) {
                r.attacker = i;
                break;
            }
    /* [9] / the composites' +0x50: the gun's +0x1e4 (+0x1e0, 0 for a gun-less shot) */
    r.damage = b->d->damage;
    r.type = bullet_dtype(b);
    r.wtype = b->gun ? b->gun_key : 0;
    r.veh = b->d->veh;
    r.mode = 0;
    memcpy(r.pos, b->hit, 12);
    memcpy(r.n, h->n, 12);
    return g_obj_bullet(g_obj_ctx, obj, &r, b->dir); /* (the host fills [2] from the object's rows) */
}
/* a dump object's (CStaticObj objects have no script, +0x100 = 0): the body wrapper (+0xdc) gets the force F = (v x 10,
 * v.z x 10 + 100, 0) with v the bullet's velocity (row 1 x
 * +0x1e4), the body woken first; nothing else. The bullet stops there (flag 1 kept) unless PassThroughWalls: the
 * object's is 0 */
static void dump_impact(Bullet *b, const BHit *h) {
    DroppedGun *g = &g_dg[h->dump];
    if (!g->on || g->body < 0) return;
    float v[3] = { b->dir[0] * b->speed, b->dir[1] * b->speed, b->dir[2] * b->speed };
    float F[4] = { v[0] * 10.0f, v[1] * 10.0f, v[2] * 10.0f + 100.0f, 0.0f };
    hk_body_apply_force(g->body, F);
    static int n;
    if (++n <= 30) logf_("bullet %d hit dump object %s: force (%.1f %.1f %.1f)", b->id, g->name, F[0], F[1], F[2]);
}
/* the target's, the pass-through, then stop unless the target cleared flag 1 */
static void bullet_impact(Bullet *b, const BHit *h, float dt) {
    if (b->flags & 2) return;
    b->flags |= 1;
    g_bl_hits++;
    {
        static int n;
        if (++n <= 30 || n % 40 == 0)
            logf_(
                "bullet %d (%s, %s, layer %u) hit %d: %s%s%s at (%.2f %.2f %.2f) fraction %.3f, normal (%.2f %.2f %.2f)",
                b->id, b->d->name, b->player ? "player's" : "npc's", (unsigned)b->layer, n,
                h->kind == HIT_NPC      ? "soldier "
                : h->kind == HIT_PLAYER ? "the player"
                                        : "the world",
                h->kind == HIT_NPC ? ((const BpdObject *)h->s->npc)->name : "",
                h->kind == HIT_NPC ? g_ct[h->s->ct].box[h->box].name : "", b->hit[0], b->hit[1], b->hit[2], h->f,
                h->n[0], h->n[1], h->n[2]);
    }
#ifdef GERA_LOG
    if (b->veh) {
        float e[3] = { b->hit[0] - g_aim_eye[0], b->hit[1] - g_aim_eye[1], b->hit[2] - g_aim_eye[2] };
        logf_("[veh] round %u hit %s at (%.2f %.2f %.2f), %.2f m from the player's eye%s", b->vno,
              h->kind == HIT_PLAYER   ? "THE PLAYER"
              : h->kind == HIT_NPC    ? "a soldier"
              : h->comp <= -10        ? "an object"
              : h->kind == HIT_SHIELD ? "the eye shield"
                                      : "the world",
              b->hit[0], b->hit[1], b->hit[2], sqrtf(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]),
              h->kind == HIT_NPC ? "" : "");
        b->veh = 0;
    }
#endif
    BPF_T(ht);
    if (h->kind == HIT_NPC)
        npc_bullet_hit(h->s, b, h, b->hit);
    else if (h->kind == HIT_PLAYER) {
        if (b->player) {
            static int n;
            if (++n <= 10)
                logf_(
                    "bullet %d: the player's own bullet hit the player's capsule: from (%.3f %.3f %.3f) dir (%.3f %.3f %.3f), "
                    "feet (%.3f %.3f %.3f), fraction %.3f",
                    b->id, b->spawn[0], b->spawn[1], b->spawn[2], b->dir[0], b->dir[1], b->dir[2], g_cam_feet[0],
                    g_cam_feet[1], g_cam_feet[2], h->f);
        }
        player_bullet_hit(b);
    } else if (h->kind == HIT_AREA) {
        area_impact(b, h);
        bullet_pass(b);
    } /* then the bullet's */
    else if (h->kind == HIT_SHIELD)
        shield_impact(b, h); /* the sphere's */
    else if (h->kind == HIT_DUMP)
        dump_impact(b, h); /* the dump object's */
    /* a placed object's (a composite's) */
    else if (h->comp <= -10)
        obj_impact(b, h);
    /* -2 GERA's merged boxes of the objects without a script, -3 a
     * moving part without its object: their owners' have only the force on a fixed or keyframed body */
    else if (h->comp <= -2) {
    } else
        world_impact(b, h); /* the compartment's: any level geometry */
#ifdef GERA_PROF
    if (h->kind == HIT_NPC) {
        BPF_ADD(6, ht);
        BPF_N(13, 1);
    } else if (h->kind == HIT_PLAYER)
        BPF_ADD(7, ht);
    else if (h->kind == HIT_WORLD && h->comp <= -10) {
        BPF_ADD(8, ht);
        BPF_N(14, 1);
    } else if (h->kind == HIT_WORLD && h->comp > -2)
        BPF_N(12, 1);
    else
        BPF_ADD(9, ht);
#endif
    /* PassThroughWalls (+0x70 bit 4), or a target with (the shield spheres) and PassThroughShield */
    if ((b->d->flags & 4) || (h->kind == HIT_SHIELD && (b->d->flags & 0x100u))) {
        b->flags |= 0x21;
        bullet_pass(b);
    }
    if (!(b->flags & 1)) {
        b->delay_mark = dt;
        return;
    }
    b->flags = (uint8_t)((b->flags & ~1) | 2);
}
/* up to four passes: the step along the direction, the cast from the old to the new position, the impact
 * at the hit point (+0x210); a bullet still flying goes on with the remaining part of the step */
static void bullet_fly(Bullet *b, float dt) {
    if (b->flags & 3) return;
    float len = b->speed * dt;
    for (int it = 0; it < 4; it++) {
        float a[3] = { b->pos[0], b->pos[1], b->pos[2] }, e[3];
        for (int k = 0; k < 3; k++) e[k] = a[k] + b->dir[k] * len;
        memcpy(b->pos, e, 12);
        BHit h;
        if (!bullet_cast(b, a, e, &h)) return;
        for (int k = 0; k < 3; k++) b->hit[k] = a[k] + (e[k] - a[k]) * h.f;
        bullet_impact(b, &h, dt);
        if (b->flags & 3) return;
        len *= 1.0f - h.f;
    }
}
/* tail, after the positions (every post-update, the releasing one too; not in game mode 4, multiplayer):
 * a bullet with flag 0x10 (its tuning's Distortion) and not 4 whose last move L = |+0xe0 - +0x200| exceeds its speed x
 * 0.25 passes the camera closely enough: with both ends in
 * front (forward . (end - camera) >= 0) an end nearer than 4 L, else an end nearer than 2 L. Then the
 * distortion manager spawns BulletDistortion at scale(1, L, 1) x the bullet's matrix (+0x70) with
 * its translation at +0x200: the mesh's y along the bullet's path, from the earlier end. */
static void (*g_distort)(void *ctx, const float M[16], float len);
static void *g_distort_ctx;
void eagl_chars_set_distortion(void (*fn)(void *ctx, const float M[16], float len), void *ctx) {
    g_distort = fn;
    g_distort_ctx = ctx;
}
static void bullet_distortion(const Bullet *b) {
    if (!g_distort || !g_aim_on || !(b->flags & 0x10) || (b->flags & 4)) return;
    float d[3] = { b->prev[0] - b->prev2[0], b->prev[1] - b->prev2[1], b->prev[2] - b->prev2[2] };
    float L = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (!(L > b->speed * 0.25f)) return;
    float a[3], c[3];
    for (int k = 0; k < 3; k++) {
        a[k] = b->prev2[k] - g_aim_eye[k];
        c[k] = b->prev[k] - g_aim_eye[k];
    }
    const float *F = g_aim_fwd;
    int front = !(0.0f > F[0] * a[0] + F[1] * a[1] + F[2] * a[2]) && !(0.0f > F[0] * c[0] + F[1] * c[1] + F[2] * c[2]);
    float T = front ? L * 4.0f : L + L;
    float la = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]), lc = sqrtf(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
    if (!(T > la) && !(T > lc)) return;
    float M[16] = { b->row0[0], b->row0[1], b->row0[2], 0, b->dir[0] * L, b->dir[1] * L, b->dir[2] * L, 0,
                    b->row2[0], b->row2[1], b->row2[2], 0, b->prev2[0],   b->prev2[1],   b->prev2[2],   1 };
    g_distort(g_distort_ctx, M, L);
}
static void bullets_step(float dt) {
    for (int i = 0; i < g_nbl; i++) {
        Bullet *b = &g_bl[i];
        if (!b->on) continue;
        if (!(b->flags & 2)) {
            if (b->delay_mark != -1.0f) {
                b->delay += dt - b->delay_mark;
                b->delay_mark = -1.0f;
            }
            b->delay -= dt;
            memcpy(b->prev2, b->prev, 12);
            memcpy(b->prev, b->pos, 12);
            if (0.0f < b->life) {
                b->life -= dt;
                if (b->life < 0.0f) b->life = 0.0f;
            }
            BPF_N(10, 1);
            BPF_N(b->player ? 17 : b->owner_npc ? 18 : 19, 1);
            bullet_fly(b, dt);
#ifdef GERA_LOG
            if (b->veh) { /* the segment's closest point to the player's eye */
                float d[3], q[3];
                for (int k = 0; k < 3; k++) {
                    d[k] = b->pos[k] - b->prev[k];
                    q[k] = g_aim_eye[k] - b->prev[k];
                }
                float dd = d[0] * d[0] + d[1] * d[1] + d[2] * d[2],
                      t = dd > 0.0f ? (q[0] * d[0] + q[1] * d[1] + q[2] * d[2]) / dd : 0.0f;
                if (t < 0.0f) t = 0.0f;
                if (t > 1.0f) t = 1.0f;
                float r[3] = { q[0] - d[0] * t, q[1] - d[1] * t, q[2] - d[2] * t },
                      m = sqrtf(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
                if (m < b->vmin) b->vmin = m;
            }
#endif
        }
        if (!(b->flags & 2) || (b->flags & 1)) {
            if (b->life <= 0.0f || (b->flags & 1)) { /* released (its trail stops emitting) */
                if (b->trail >= 0 && g_parts) {
                    /* GERA: detached, so the system keeps its last world (as the engine's) without holding a pointer
                     * into this pool slot, which the next bullet_spawn clears (a NULL parent: Vita crash) */
                    eagl_parts_attach(g_parts, b->trail, NULL, NULL);
                    eagl_parts_stop(g_parts, b->trail);
                }
#ifdef GERA_LOG
                if (b->veh) {
                    logf_("[veh] round %u hit nothing (life over); closest pass %.2f m from the player's eye", b->vno,
                          b->vmin);
                    b->veh = 0;
                }
#endif
                /* +0x1f4 |= 1 */
                b->trail = -1;
                b->on = 0;
                b->ghost = 1;
                b->flags |= 1;
                bullet_distortion(b);
                continue;
            }
            memcpy(b->prev2, b->prev, 12);
            memcpy(b->prev, b->pos, 12);
            memcpy(b->hit, b->prev, 12);
        } else {
            b->flags |= 1;
            memcpy(b->prev, b->hit, 12);
            memcpy(b->pos, b->prev, 12);
        }
        bullet_distortion(b);
    }
}
int eagl_chars_soldier_health(int i, float *health, float *armor) {
    if (i < 0 || i >= g_nsol) return 0;
    if (health) *health = g_sol[i].health;
    if (armor) *armor = g_sol[i].armor;
    return g_sol[i].dead;
}
/* ---- the tracers (eagl_tracer.c). Their textures: LEVELSPECIFICDATA's BulletTracer (
 * at the level's load: the default) and the gun's +0x1e0, which (the player's guns) and
 * (the soldiers') load from the TracerTexture of the ENEMYWEAPON whose ObjectType is the gun's (
 * over CRC("ENEMYWEAPON"): the first one, as lfc_find; no such object or no attribute: 0, the default). */
static struct {
    uint32_t key;
    char tex[64];
} g_trt[64];
static int g_ntrt;
static char g_trdef[64];
static void tracer_table(const Lfc *l) {
    g_ntrt = 0;
    g_trdef[0] = 0;
    int ls = lfc_find(l, eagl_crc32("LEVELSPECIFICDATA"), 0);
    const char *d = ls >= 0 ? lfc_str(l, ls, "BulletTracer", 0) : NULL;
    if (d) snprintf(g_trdef, sizeof(g_trdef), "%s", d);
    uint32_t n = rd32(l->d + 8), tab = rd32(l->d + 12), cls = eagl_crc32("ENEMYWEAPON");
    for (uint32_t i = 0; i < n && tab + 12 * i + 12 <= l->size; i++) {
        if (rd32(l->d + tab + 12 * i) != cls) continue;
        uint32_t key = (uint32_t)lfc_int(l, (int)i, "ObjectType", 0);
        int seen = 0;
        for (int k = 0; k < g_ntrt && !seen; k++) seen = g_trt[k].key == key;
        if (seen) continue; /* the first of an ObjectType answers (lfc_find) */
        if (g_ntrt == 64) {
            logf_("tracers: more than 64 ENEMYWEAPON ObjectTypes; the rest take the default");
            break;
        }
        const char *t = lfc_str(l, (int)i, "TracerTexture", 0);
        g_trt[g_ntrt].key = key;
        snprintf(g_trt[g_ntrt].tex, sizeof(g_trt[0].tex), "%s", t ? t : "");
        g_ntrt++;
    }
    logf_("tracers: BulletTracer %s, %d ENEMYWEAPON ObjectTypes", g_trdef[0] ? g_trdef : "(none)", g_ntrt);
}
const char *eagl_chars_tracer_texture(int i) {
    if (i == 0) return g_trdef;
    return i > 0 && i <= g_ntrt ? g_trt[i - 1].tex : NULL;
}
/* at the next step's start: the bullets released last step leave the render list and free their slots */
void eagl_chars_world_begin(void) {
    for (int i = 0; i < g_nbl; i++) g_bl[i].ghost = 0;
}
static int g_view_own = 1; /* the drawing camera's +0x3c4 is the player's viewport (not -1) */
#ifdef THIRDPERSON_EXPERIMENT
void eagl_chars_set_view_own(int own) {
    g_view_own = own ? 1 : 0;
}
#endif
int eagl_chars_tracers(EaglTracerDraw *out, int max, const float cam[3], const float fwd[3], const float up[3]) {
    if (!out) return g_nbl; /* (the pool's size) */
    int n = 0;
    for (int i = 0; i < g_nbl && n < max; i++) {
        const Bullet *b = &g_bl[i];
        if (!b->on && !b->ghost) continue; /* (a free slot: +0x1f4 bit 2) */
        const BulletDef *d = b->d;
        if (!d) continue;
        /* the owner's camera: give the camera's +0x3c4 the player's (0..8, never -1), so a
         * player's own bullet (owner, a gun) is never drawn in the campaign's one view; the death camera's
         * (GERA: the Third Person camera, g_view_own 0) draws them */
        if (!eagl_tracer_submits(d->tracer_scale, d->flags, b->player && b->gun, g_view_own, b->flags, b->delay))
            continue;
        /* LaserEffect: beam (only bullet_WeldingTorch, unused) */
        if (d->flags & 0x40) {
            static int once;
            if (!once) {
                once = 1;
                logf_("tracers: %s has LaserEffect: the laser beam is not ported", d->name ? d->name : "?");
            }
            continue;
        }
        EaglTracerIn in;
        memcpy(in.p0, b->prev, 12);
        memcpy(in.p1, b->prev2, 12);
        memcpy(in.q, b->spawn, 12);
        in.w[0] = in.w[1] = in.w[2] = 0.0f; /* +0x2e0: the original zeros */
        in.speed = b->speed;
        in.off = b->tr_off;
        in.scale = d->tracer_scale;
        in.swap = (b->flags & 8) != 0;
        memcpy(in.fwd, fwd, 12);
        memcpy(in.up, up, 12);
        if (!eagl_tracer_quad(&in, out[n].v)) continue;
        out[n].key = eagl_tracer_key(b->pos, cam);
        out[n].tex = 0;
        if (b->gun && b->tr_key)
            for (int k = 0; k < g_ntrt; k++)
                if (g_trt[k].key == b->tr_key) {
                    out[n].tex = g_trt[k].tex[0] ? k + 1 : 0;
                    break;
                }
        n++;
    }
    return n;
}
int eagl_chars_bullet_stats(int *live, int *hits, int *full) {
    int n = 0;
    for (int i = 0; i < g_nbl; i++) n += g_bl[i].on;
    if (live) *live = n;
    if (hits) *hits = g_bl_hits;
    if (full) *full = g_bl_full;
    return g_bl_spawned;
}
/* ------------------------------------------------------------------ pickups
 * The static object definitions (table, 0x70 bytes): STATICOBJECTs carry PickupType (Health 1, Ammo 2, Adrenaline 3,
 * Weapon 4, Armor 5, Berserk 6, EyeOvercharge 7, Regeneration 8, SpeedLoader 9,
 * AdrenalineMP 10, else 0), PickupWeaponType, Low/Med/HighPickupCount, DumpSound, PickupSound, the prompts and
 * PickupSpecial; PLAYERWEAPONs are type 4 Weapon with their ObjectName as both type and PickupWeaponType and
 * Low/Med/HighAmmoCount as the counts. GERA keeps the pickup ones (type != 0) with their mesh (Mesh / staticMesh). */
typedef struct {
    uint32_t type;
    int ptype;
    uint32_t wtype;
    int cnt[3];
    uint32_t dump_snd, pick_snd;
    int special, unlit;
    char mesh[64];
} PkDef;
static PkDef g_pkd[64];
static int g_npkd;
static float g_dump_r = 0.5f; /* LEVELSPECIFICDATA dumpObjectCollisionRadius */
static void (*g_pk_hook)(void *ctx, int owner, uint32_t msg);
static void *g_pk_ctx;
static int g_pk_logged;
static int pk_ndefs(void) {
    return g_npkd;
}
static const char *pk_mesh(int i) {
    return i >= 0 && i < g_npkd ? g_pkd[i].mesh : "";
}
static int pk_unlit(int i) {
    return i >= 0 && i < g_npkd && g_pkd[i].unlit;
}
static uint32_t lfc_raw(const Lfc *l, int i, const char *name, uint32_t d) {
    const uint8_t *r = lfc_rec(l, i, name);
    return r && rd32(r + 8) == 1 ? rd32(r + 12) : d;
}
static int pk_enum(uint32_t c) {
    static const char *const N[] = { "Health",  "Ammo",          "Adrenaline",   "Weapon",      "Armor",
                                     "Berserk", "EyeOvercharge", "Regeneration", "SpeedLoader", "AdrenalineMP" };
    static const int V[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 };
    for (int k = 0; k < 10; k++)
        if (c == eagl_crc32(N[k])) return V[k];
    return 0;
}
static int pk_def_find(uint32_t type) {
    for (int i = 0; i < g_npkd; i++)
        if (g_pkd[i].type == type) return i;
    return -1;
}
static void pk_defs_load(const Lfc *l) {
    uint32_t n = rd32(l->d + 8), tab = rd32(l->d + 12);
    uint32_t cso = eagl_crc32("STATICOBJECT"), cpw = eagl_crc32("PLAYERWEAPON");
    g_npkd = 0;
    for (uint32_t i = 0; i < n && g_npkd < 64; i++) {
        uint32_t cls = rd32(l->d + tab + 12 * i);
        PkDef d;
        memset(&d, 0, sizeof(d));
        const char *m = NULL;
        if (cls == cso) {
            if (!lfc_rec(l, (int)i, "PickupType")) continue;
            d.ptype = pk_enum(lfc_raw(l, (int)i, "PickupType", 0));
            if (!d.ptype) continue;
            d.type = lfc_raw(l, (int)i, "ObjectType", 0);
            d.wtype = lfc_raw(l, (int)i, "PickupWeaponType", 0);
            d.cnt[0] = (int)lfc_raw(l, (int)i, "LowPickupCount", 0);
            d.cnt[1] = (int)lfc_raw(l, (int)i, "MedPickupCount", 0);
            d.cnt[2] = (int)lfc_raw(l, (int)i, "HighPickupCount", 0);
            m = lfc_str(l, (int)i, "Mesh", 0);
            d.unlit = lfc_raw(l, (int)i, "DisableLighting", 0) != 0; /* STATICOBJECTs only */
        } else if (cls == cpw) {
            d.ptype = 4;
            d.type = d.wtype = lfc_raw(l, (int)i, "ObjectName", 0);
            d.cnt[0] = (int)lfc_raw(l, (int)i, "LowAmmoCount", 0);
            d.cnt[1] = (int)lfc_raw(l, (int)i, "MedAmmoCount", 0);
            d.cnt[2] = (int)lfc_raw(l, (int)i, "HighAmmoCount", 0);
            m = lfc_str(l, (int)i, "staticMesh", 0);
        } else
            continue;
        d.dump_snd = lfc_raw(l, (int)i, "DumpSound", 0);
        d.pick_snd = lfc_raw(l, (int)i, "PickupSound", 0);
        d.special = lfc_raw(l, (int)i, "PickupSpecial", 0) != 0;
        snprintf(d.mesh, sizeof(d.mesh), "%s", m ? m : "");
        g_pkd[g_npkd++] = d;
    }
    int ls = lfc_find(l, eagl_crc32("LEVELSPECIFICDATA"), 0);
    const uint8_t *r = ls >= 0 ? lfc_rec(l, ls, "dumpObjectCollisionRadius") : NULL;
    if (r) {
        float f;
        uint32_t v = rd32(r + 12);
        memcpy(&f, &v, 4);
        g_dump_r = f;
    }
    logf_("pickups: %d pickup definitions, dumpObjectCollisionRadius %.2f", g_npkd, g_dump_r);
    for (int i = 0; i < g_npkd; i++)
        logf_("  pickup def %08x: type %d, weapon type %08x, counts %d / %d / %d, sound %08x, mesh %s",
              (unsigned)g_pkd[i].type, g_pkd[i].ptype, (unsigned)g_pkd[i].wtype, g_pkd[i].cnt[0], g_pkd[i].cnt[1],
              g_pkd[i].cnt[2], (unsigned)g_pkd[i].pick_snd, g_pkd[i].mesh[0] ? g_pkd[i].mesh : "(none)");
}
void eagl_chars_set_pickup_hook(void (*fn)(void *ctx, int owner, uint32_t msg), void *ctx) {
    g_pk_hook = fn;
    g_pk_ctx = ctx;
}

/* ------------------------------------------------------------------ NPC gags: the soldiers' side (CGagState,
 * eagl_npcsm.c; the director is the level script's, eagl_script_npc_gag) */
void eagl_chars_set_gag_hooks(const EaglCharGagHooks *h) {
    g_gh_on = h != NULL;
    if (h) g_gh = *h;
}
/* (the script's soldier first: a detached one shares its instance) */
static Soldier *sol_of(const void *npc) {
    Soldier *d = NULL;
    for (int i = 0; i < g_nsol; i++)
        if (g_sol[i].npc == npc) {
            if (!g_sol[i].detached) return &g_sol[i];
            if (!d) d = &g_sol[i];
        }
    return d;
}
static int sol_gag_start(void *u, const char *gag) {
    Soldier *s = u;
    return g_gh_on && g_gh.start ? g_gh.start(g_gh.ctx, s->npc, gag) : 0;
}
static void sol_gag_stop(void *u) {
    Soldier *s = u;
    if (g_gh_on && g_gh.stop) g_gh.stop(g_gh.ctx, s->npc);
}
static void sol_gag_event(void *u, int id) {
    Soldier *s = u;
    if (g_gh_on && g_gh.event) g_gh.event(g_gh.ctx, s->npc, id);
}
/* the soldier's AI */
int eagl_chars_npc_health(const void *npc, float *hp, float *hp_max) {
    const Soldier *s = sol_of(npc);
    if (!s || !s->ag) return 0;
    *hp = s->ag->hp;
    *hp_max = s->ag->hp_max;
    return 1;
}
/* the soldier's AI counts as a living squad member (CConditionTestNumInSquad): health +0xd60 above 0 and
 * not held by the player as a meat shield (its partner +0xd00 is the player's AI) */
int eagl_chars_npc_squad_alive(const void *npc) {
    const Soldier *s = sol_of(npc);
    if (!s || !s->ag || !(0.0f < s->ag->hp)) return 0;
    return !(s->sm && eagl_npcsm_ms_player_held(s->sm));
}
int eagl_chars_npc_pos(const void *npc, float out[3]) { /* character */
    const Soldier *s = sol_of(npc);
    if (!s) return 0;
    memcpy(out, s->pos, 12);
    return 1;
}
void eagl_chars_npc_line(const void *npc, uint32_t alias) { /* MSGID_PlaySoundOnNPC */
    Soldier *s = sol_of(npc);
    if (!s) return;
    uint32_t h = g_vo_on && g_vo.scripted ? g_vo.scripted(npc, alias, s->pos) : 0;
    logf_("soldier %s: scripted line #%08x%s", ((const BpdObject *)npc)->name, (unsigned)alias,
          h ? "" : " (not played)");
}
void eagl_chars_npc_sound(const void *npc, uint32_t alias) { /* CPlaySoundFromSquadAction */
    Soldier *s = sol_of(npc);
    if (!s) return;
    uint32_t h = g_vo_on && g_vo.play_owned ? g_vo.play_owned(alias, s->pos, npc, 0) : 0;
    logf_("soldier %s: squad sound #%08x%s", ((const BpdObject *)npc)->name, (unsigned)alias, h ? "" : " (not played)");
}
/* ---- the death traps' character side */
int eagl_chars_trap_npc(const void *npc, int *team, float pos[3], int *uio_ok, int *uio_running) {
    Soldier *s = sol_of(npc);
    if (!s || !s->sm || !s->ag) return 0;
    /* AI (+0xb4c) */
    *team = s->ag->team;
    memcpy(pos, s->pos, 12);
    *uio_ok = eagl_npcsm_uio_state(s->sm, uio_running);
    return 1;
}
void eagl_chars_npc_uio_cancel(const void *npc) { /* AI */
    Soldier *s = sol_of(npc);
    if (s && s->sm) eagl_npcsm_to_behavior(s->sm, NPCSM_UIO_CANCEL);
}
int eagl_chars_npc_shape(const void *npc, float a[3], float b[3], float *r) { /* AI +0xed4: the proxy's 0.3 sphere */
    Soldier *s = sol_of(npc);
    if (!s || !s->px) return 0; /* (torn down: ragdoll) */
    memcpy(a, s->px->pos, 12);
    memcpy(b, s->px->pos, 12);
    *r = s->px->radius;
    return 1;
}
/* telegram 0xd9 at a soldier's root: (no hostage redirection),
 * then at 0 health (team != 1 with a player attacker, the record's +0xc: its DeathTrap stat), the root's
 * timer stopped and CFatalState. CFatalState swallows it. CMeleeFatalState has
 * no 0xd9, so a soldier in its melee death (health 0 since its Enter) reaches the root and is switched to
 * CFatalState too: the switch runs the state's exit (its timers stopped, so a MarkForDestroy started by its
 * 0x22 is cancelled), then CFatalState's Enter (NPCDied, the death request 0x1b, the DEATH /
 * SQUISH line); the new death animation's 0x22 starts MarkForDestroy again. The character's fade (+0xa84,
 * not a state timer) keeps running when the melee death's 0x22 had started it (starts none while one runs). */
void eagl_chars_npc_direct(const void *npc, float damage, int type, int attacker, const char *trig) {
    Soldier *s = sol_of(npc);
    if (!s || !s->sm) return;
    if (s->sm->state == NPCSM_FATAL) {
        logf_("soldier %s: direct damage (0xd9) from %s swallowed (CFatalState)", sol_name(s), trig);
        return;
    }
    float h0 = s->health, a0 = s->armor;
    npc_apply_damage_x(s, damage, type, 1);
    logf_("soldier %s: direct damage (0xd9) %.2f type %d from %s: health %.2f -> %.2f, armour %.2f -> %.2f",
          sol_name(s), damage, type, trig, h0, s->health, a0, s->armor);
    if (s->ag) s->ag->hp = s->health;
    if (s->health <= 0.0f) {
        if (!(s->ag && s->ag->team == 1) && attacker >= 0) eagl_stats_object_event(attacker, ST_DEATHTRAP);
        if (s->sm->state == NPCSM_MELEE_FATAL) { /* CMeleeFatalState's exit first */
            logf_("soldier %s: CMeleeFatalState -> CFatalState (0xd9)%s", sol_name(s),
                  s->death_done ? ": its MarkForDestroy timer stopped" : "");
            s->death_done = 0;
            s->mfd_vb = 0.0f;
            s->dead = 0; /* (npc_fatal: CFatalState's Enter) */
        }
        npc_fatal(s);
    }
}
/* the FirstPersonViewScript's root 0xd9: the record as a 0x2e message ([0xc] damage, [0x13] the
 * type as the application, [0x15] bit 0 the instagib byte, [8..10] the trigger's position, [0x20] the death sound),
 * then alone (no hit reaction); DeadState swallows it */
static void fpv_root_direct(DmgMsg *m) {
    float h0 = g_pl_ag.hp, a0 = g_pl_armor;
    (void)ph_damage(m);
    logf_("player: direct damage %.2f (application %d%s): health %.1f -> %.1f, armour %.1f -> %.1f", m->damage, m->mode,
          m->flags & 1 ? ", instagib" : "", h0, g_pl_ag.hp, a0, g_pl_armor);
}
void eagl_chars_player_direct(float damage, int type, int instagib, uint32_t death_sound, const float src[3],
                              const char *trig) {
    DmgMsg m;
    dmg_init(&m);
    m.damage = damage;
    m.mode = type;
    m.flags = (uint8_t)(instagib & 1);
    if (death_sound) m.snd = death_sound;
    if (src) memcpy(m.pos, src, 12);
    (void)trig;
    g_fpv_arg = &m;
    fpv_msg(0xd9);
    g_fpv_arg = NULL;
}
/* VaporizeNPCTrigger's on a soldier: the ParticleFX definition on 17 joints (attached
 * with to the joint's matrix), its render nodes +0x2bc / +0xb24 and its guns (+0xd20) off
 * then IsDeathTrap: the 0x2e telegram {damage 10000, [4] 2, application 2, type -1, the
 * Deathtrap weapon type, flags | 1, [2] the player when one used the switch}. Without IsDeathTrap the character's
 * +0x281 = 1 and (no campaign trigger) */
static struct {
    const void *npc;
    int joint;
} g_vp_par[256];
static int g_vp_n;
static int vp_parent(void *ctx, float M[16]) {
    int i = (int)(intptr_t)ctx;
    const Soldier *s = sol_of(g_vp_par[i].npc);
    if (!s || !s->Wm || g_vp_par[i].joint < 0) return 0;
    mat4_mul(s->Wm[g_vp_par[i].joint], s->M, M);
    return 1;
}
static void vaporize(Soldier *s, uint32_t pfx, int deathtrap, int by_player, const float dir[3]) {
    const void *npc = s->npc;
    static const char *const J[17] = { "JO_head",    "JO_neck",    "JO_wrist_R",    "JO_elbow_R",  "JO_shoulder_R",
                                       "JO_wrist_L", "JO_elbow_L", "JO_shoulder_L", "JO_thoracic", "JO_lumbar2",
                                       "JO_ankle_R", "JO_knee_R",  "JO_hip_R",      "JO_ankle_L",  "JO_knee_L",
                                       "JO_hip_L",   "JO_pelvis" };
    int made = 0;
    for (int k = 0; k < 17; k++) {
        int h = g_parts && eagl_parts_has_def(g_parts, pfx) ? eagl_parts_create(g_parts, pfx, 0) : -1;
        if (h < 0) continue;
        int slot = g_vp_n++ & 255;
        g_vp_par[slot].npc = npc;
        g_vp_par[slot].joint = s->Wm ? eagl_skel_find(&g_ct[s->ct].skel, J[k]) : -1;
        eagl_parts_attach(g_parts, h, vp_parent, (void *)(intptr_t)slot);
        made++;
    }
    s->hidden = 1;
    s->vapor = 1;
    logf_("soldier %s: vaporized (%d particle systems #%08x on its joints, body and guns hidden)%s", sol_name(s), made,
          (unsigned)pfx, deathtrap ? ": death trap" : ": thrown (0x3e)");
    if (!deathtrap) {
        /* other branch: the record {dir, 1.0, 0.1}, the character's +0x281 = 1 (its
         * gravity on: GERA's inverse z_anim), then: telegram 0x3e with the record, no sender, to the
         * state machine. Its root handler takes it in any state, CFatalState included: CThrownState, whose
         * Enter (sm_thrown) starts the ragdoll; its start drops the guns and armour */
        s->z_anim = 0;
        float rec[5] = { dir ? dir[0] : 0.0f, dir ? dir[1] : 0.0f, dir ? dir[2] : 0.0f, 1.0f, 0.1f };
        EaglNpcMsg msg = { NPCSM_FIELD_THROW, NULL, 0, rec };
        if (s->sm) eagl_npcsm_send(s->sm, &msg);
        return;
    }
    DmgMsg m;
    dmg_init(&m);
    m.damage = 10000.0f;
    m.blast = 2;
    m.mode = 2;
    m.wtype = WT_DEATHTRAP;
    m.flags |= 1;
    m.player = by_player;
    npc_damage(s, &m);
}
void eagl_chars_npc_vaporize(const void *npc, uint32_t pfx, int deathtrap, int by_player) {
    Soldier *s = sol_of(npc);
    if (s) vaporize(s, pfx, deathtrap, by_player, NULL);
}
static void npc_vaporize_dir(Soldier *s, uint32_t pfx, const float dir[3]) {
    vaporize(s, pfx, 0, 0, dir);
}
void eagl_chars_player_death_camera(int index) {
    logf_("player: death camera %d (+0x1218 set, so DeadState makes none) not ported", index);
}
int eagl_chars_player_shape(float a[3], float b[3], float *r) {
    a[0] = b[0] = g_cam_feet[0];
    a[1] = b[1] = g_cam_feet[1];
    a[2] = g_cam_feet[2] + g_pl_radius + 0.05f;
    b[2] = g_cam_feet[2] + g_pl_radius + 1.0f;
    *r = g_pl_radius;
    return 1;
}
/* a CharacterProxy object's box touching a character's phantom in its integration: the character's proxy velocity v +
 * (box v - v); an AI character: its +0xee0 += box v, then, its health
 * above 0; the player: its +0x470 += box v, then, unless invulnerable (+0x240 bit
 * 6). (KillsOnImpact, and a component of the box's velocity at least 0.001 in size):
 * the 0x2e telegram {damage 10000, [4] 2, application 2, type -1, WEAPON_TYPE_Deathtrap, flags
 * | 1, [8..10] the object's position, the sector 10 with [0xe] 1 when the character's (row 1) . the
 * velocity is above 0, else 9 and 0; [2] the object's, [3] left 0} to the character's
 * script. +0x168 is the last play's credit: the activating MSGID_Activate's +0x10, the use telegram's
 * sender. For the player's use that is its node's, whose is the player's +0x10 node
 * so [2] = its: the same target as the player's bullets ([2]). The
 * soldier's death then sends it WeaponScoringEvent {kill, WEAPON_TYPE_Deathtrap}: GERA m.player (npc_score:
 * kills and DeathTrap with its icon). */
static void box_touch(HkpProxy *box, HkpProxy *o) {
    const float *v = box->box_v;
    float d[3] = { v[0] - o->vel[0], v[1] - o->vel[1], v[2] - o->vel[2] };
    o->vel[0] = o->vel[0] + d[0];
    o->vel[1] = o->vel[1] + d[1];
    o->vel[2] = o->vel[2] + d[2];
    Soldier *s = NULL;
    for (int i = 0; i < g_nsol; i++)
        if (g_sol[i].px == o) {
            s = &g_sol[i];
            break;
        }
    if (!s && o->npc) return;                                     /* (no character owns it) */
    for (int k = 0; k < 3; k++) o->ext_v[k] = o->ext_v[k] + v[k]; /* +0xee0 / +0x470 */
    if (s) {
        if (!(s->health > 0.0f)) return;
    } else if (g_ph.flags & 0x40u)
        return;
    if (!box->kills || !(0.001f <= fabsf(v[0]) || 0.001f <= fabsf(v[1]) || 0.001f <= fabsf(v[2]))) return;
    DmgMsg m;
    dmg_init(&m);
    m.damage = 10000.0f;
    m.blast = 2;
    m.mode = 2;
    m.wtype = WT_DEATHTRAP;
    m.flags |= 1;
    float f[3];
    if (s) {
        f[0] = s->M[4];
        f[1] = s->M[5];
        f[2] = s->M[6];
    } else {
        float R[3][3];
        pl_node_frame(R);
        f[0] = R[1][0];
        f[1] = R[1][1];
        f[2] = R[1][2];
    }
    m.sector = 0.0f < (f[0] * v[0] + f[1] * v[1]) + f[2] * v[2] ? 10 : 9;
    if (g_obj_pos) g_obj_pos(box->owner, m.pos);
    m.player = g_obj_credit && g_obj_credit(box->owner) == 1; /* [2]: player 0 (single player) */
    if (s) {
        logf_("soldier %s: KillsOnImpact%s (a CharacterProxy object, v %.2f %.2f %.2f): 0x2e 10000", sol_name(s),
              m.player ? " (credit: the player)" : "", v[0], v[1], v[2]);
        npc_damage(s, &m);
    } else {
        float h0 = g_pl_ag.hp;
        g_fpv_arg = &m;
        fpv_msg(0x2e);
        g_fpv_arg = NULL;
        logf_("player: KillsOnImpact (a CharacterProxy object, v %.2f %.2f %.2f): 0x2e 10000: health %.1f -> %.1f",
              v[0], v[1], v[2], h0, g_pl_ag.hp);
    }
}
/* ---- KillOnImpactComponent (eagl_koi.h): a proxy's contact with a composite's part (hkp_body_contact, from the
 * listeners) */
static int (*g_koi)(int hk, const char **name);
void eagl_chars_set_kill_on_impact(int (*contact)(int hk, const char **name)) {
    g_koi = contact;
}
/* the character's: unless its fade has started, the fade out (+0xa84 = 2, the
 * time 0, the duration, the visible fraction) and +0x1c0..+0x1c8 = 0; then (the shadow's ground ray, layer
 * 0x29: +0x288 .. +0x2a8) and (the thrown objects stuck to it: none stick in GERA), not modelled
 */
static void npc_fade_out(Soldier *s, float dur, float frac) {
    if (fade_started(s)) return;
    s->fade.mode = 2;
    s->fade.t = 0.0f;
    s->fade.dur = dur;
    s->fade.frac = frac;
    s->disp[0] = s->disp[1] = s->disp[2] = 0.0f;
}
static void koi_contact(HkpProxy *p, int hk) {
    if (!g_koi || p->box) return;
    Soldier *s = NULL;
    for (int i = 0; i < g_nsol; i++)
        if (g_sol[i].px == p) {
            s = &g_sol[i];
            break;
        }
    if (!s && p->npc) return; /* (no character owns it) */
    /* an NPC's owner is a character with an AI whose (+0xd60, the health copy:
     * s->ag->hp) is above 0 (not with a NaN) */
    if (s && !(s->ag && s->ag->hp > 0.0f)) return;
    const char *nm = "?";
    int n = g_koi(hk, &nm);
    for (int k = 0; k < n; k++) {
        DmgMsg m;
        dmg_init(&m);
        /* [0x13] 2, [0x11] -1 */
        m.damage = 10000.0f;
        m.mode = 2;
        m.wtype = WT_DEATHTRAP;
        if (!s) {
            /* [4] 2, flags | 1; straight on the player (the contact's), not its
             * FirstPersonViewScript */
            m.blast = 2;
            m.flags |= 1;
            float h0 = g_pl_ag.hp;
            (void)ph_damage(&m);
            logf_("player: KillOnImpact (%s, message 0x7b): 0x2e 10000: health %.1f -> %.1f", nm, h0,
                  g_pl_ag.hp);
        } else {
            /* [4] 0, the sector 1, flags & ~1, the normal +0x70 (0, 0, -1) (read by no NPC handler), [2]
             * player 0's target (not in game type 4): the player's
             * kill (npc_score); to the character's target, then */
            m.sector = 1;
            m.player = 1;
            float h0 = s->health;
            /* (the AI's copy refreshes next step, so a second contact in this step still passes the test above: its
             * 0x2e then finds the character in CFatalState and is swallowed there, npc_damage) */
            npc_damage(s, &m);
            if (h0 != s->health || s->health > 0.0f)
                logf_(
                    "soldier %s: KillOnImpact (%s, message 0x7c): 0x2e 10000 (credit: the player): health %.2f -> %.2f; the fade (1.0 s, 0.3)",
                    sol_name(s), nm, h0, s->health);
            npc_fade_out(s, 1.0f, 0.3f);
        }
    }
}
/* the player's FirstPersonViewScript 0x2e */
void eagl_chars_player_vaporize(void) {
    DmgMsg m;
    dmg_init(&m);
    m.damage = 10000.0f;
    m.blast = 2;
    m.mode = 2;
    m.wtype = WT_DEATHTRAP;
    m.flags |= 1;
    float h0 = g_pl_ag.hp;
    g_fpv_arg = &m;
    fpv_msg(0x2e);
    g_fpv_arg = NULL;
    logf_("player: vaporized (0x2e, 10000): health %.1f -> %.1f", h0, g_pl_ag.hp);
}
void eagl_chars_npc_start_gag(const void *npc, const char *gag) { /* MSGID_StartScriptedGag */
    Soldier *s = sol_of(npc);
    if (s && s->sm && !s->dead) eagl_npcsm_gag(s->sm, gag);
}
int eagl_chars_npc_gag_anim(const void *npc, const char *ref, int wait) {
    Soldier *s = sol_of(npc);
    if (!s || !s->act || !ref || !ref[0]) return 0;
    if (!aso_file(ref)) {
        logf_("soldier %s: gag animation %s: no .aso", ((const BpdObject *)npc)->name, ref);
        return 0;
    }
    eagl_action_gag_anim(s->act, ref, wait ? NPCSM_GAG_ANIM_DONE : -1);
    return 1;
}
int eagl_chars_npc_run_to(const void *npc, const float p[3], int direct) {
    Soldier *s = sol_of(npc);
    /* (the record's own place in the array; s->idx was its index at creation and went stale when earlier
     * soldiers were removed (the compaction in the update), sending the order to another soldier or to none: 1_3's
     * Amb02_Dead_Commando01 / 02 RunToPoint reached Amb_Enc_002_Squad_01_NPC_01 and the commandos stayed put) */
    return s ? eagl_chars_soldier_move((int)(s - g_sol), p, s->stance, direct) : 0;
}
void eagl_chars_npc_gag_end(const void *npc) {
    Soldier *s = sol_of(npc);
    if (s && s->sm) eagl_npcsm_gag_end(s->sm);
}
void eagl_chars_npc_gag_flag(const void *npc, int what, int value) {
    Soldier *s = sol_of(npc);
    if (!s) return;
    const char *nm = ((const BpdObject *)npc)->name;
    switch (what) {
        /* Action_SetGravity's exec: director (the character) +0x281 = Gravity, nothing else. +0x281
         * clear is GERA's z_anim: the physics step still runs, its z from the animation's motion
         * (zeroes +0x1c8 only with +0x281 set) and no gravity (1_40's rappelling commandos descend this way).
         */
        case EAGL_GAG_GRAVITY:
            s->z_anim = value ? 0 : 1;
            logf_("soldier %s: gravity %s (gag: +0x281 = %d)", nm, value ? "on" : "off", value != 0);
            break;
        case EAGL_GAG_COLLISION:
            /* on the director's: CollisionType 1 keeps (+0x150, the
             * proxy's layer) in the director's +8 and sets (+0x150 and the phantom's filter) 0x1d; 2 the same with 0xff
             * (meets nothing); 0 puts the kept one back, or warns when none was
             * ever kept */
            if (!s->px) break;
            if (value == 1 || value == 2) {
                s->gag_coll = (int)s->char_layer; /* (+0x150) */
                s->char_layer = s->px->layer = value == 1 ? 0x1du : 0xffu;
                logf_("soldier %s: ChangeCollision %d: the proxy's layer %d -> %d", nm, value, s->gag_coll,
                      (int)s->px->layer);
            } else if (value == 0) {
                if (s->gag_coll == -1) {
                    logf_(
                        "soldier %s: WARNING: Tried to restore collision on an object that has never had its collision type "
                        "stored with Action_ChangeCollision(false), bailing out!",
                        nm);
                    break;
                }
                s->char_layer = s->px->layer = (uint32_t)s->gag_coll;
                logf_("soldier %s: ChangeCollision 0: the proxy's layer back to %d", nm, s->gag_coll);
            }
            break;
        case EAGL_GAG_FORCE_AIM: s->gag_force_aim = (uint8_t)value; break;
        case EAGL_GAG_HEAD_TRACK: s->gag_head_track = (uint8_t)value; break;
        case EAGL_GAG_HIDE_WEAPON:
            s->gag_hide_wpn = (uint8_t)(value != 0);
            logf_("soldier %s: weapons %s (gag)", nm, value ? "hidden" : "shown");
            break;
        case EAGL_GAG_INTERRUPT:
            if (s->sm) eagl_npcsm_gag_interrupt(s->sm, value);
            break;
    }
}
static void pk_tell(int owner, uint32_t msg) {
    if (owner >= 0 && g_pk_hook) g_pk_hook(g_pk_ctx, owner, msg);
}
static void dump_free(DroppedGun *g) { /* the object's destructor, then */
    if (g->body >= 0) hk_body_remove(g->body);
    g->on = 0;
}
/* a free slot, or the oldest recyclable one (its owner gets 0x50) */
static DroppedGun *dump_slot(void) {
    for (int q = 0; q < 48; q++)
        if (!g_dg[q].on) return &g_dg[q];
    DroppedGun *o = NULL;
    for (int q = 0; q < 48; q++)
        if (!g_dg[q].prot && (!o || g_dg[q].seq < o->seq)) o = &g_dg[q];
    if (!o) return NULL;
    logf_("dump object %s recycled (the pool is full)", o->name);
    if (o->has_rec) pk_tell(o->rec.owner, 0x50);
    dump_free(o);
    return o;
}
/* (single player, param_11 -1): the matrix raised by dumpObjectCollisionRadius x (1 - 0.8), the
 * definition's record at count level `level` (amount -1: the definition's count), the body when gravity is on (the
 * model's box), the layer-15 sphere, registered with `prot` and the owner. */
static DroppedGun *dump_create(int pd, int npcdef, const float Win[16], int level, int gravity, int prot, int owner,
                               int amount, const char *name) {
    DroppedGun *dg = dump_slot();
    if (!dg) return NULL;
    float W[16];
    memcpy(W, Win, 64);
    W[14] += g_dump_r - g_dump_r * 0.8f;
    memset(dg, 0, sizeof(*dg));
    dg->on = 1;
    dg->body = -1;
    dg->def = npcdef;
    dg->pd = pd;
    dg->prot = prot;
    dg->seq = ++g_dg_seq;
    memcpy(dg->M, W, 64);
    snprintf(dg->name, sizeof(dg->name), "%s", name);
    /* its proximity entity (type 2, then registered) at the drop point: the volumes it is in from
     * then on, as its entity is never moved again (a static's only while its +0x150 mover plays; a
     * dump object has none) */
    eagl_irr_reset(&dg->irr);
    eagl_irr_track(&g_irrv, &dg->irr, &W[12]);
    dg->prox_new = 1;
    memcpy(dg->prox_at, &W[12], 12);
    int bi = pd >= 0 ? g_nnwd + pd : npcdef;
    if (gravity && bi >= 0 && bi < 128 && g_gbok[bi]) dg->body = hk_dump_body_create(W, g_gbmin[bi], g_gbmax[bi]);
    /* then the object's (+0x130 = 0xf, and the body +0xdc through and the sphere +0xe0
     * through): the body is on layer 15, which pairs only with 0, 1 (the placed objects) and 35..40 (the
     * level's sections). So no character proxy (2, 3, 6, 8, 0x1d), bullet, ragdoll, blast or sight ray meets a dropped
     * gun or item, and they don't meet each other */
    if (dg->body >= 0) hk_body_set_layer(dg->body, 0xf);
    if (pd >= 0) {
        const PkDef *d = &g_pkd[pd];
        PkRec *r = &dg->rec;
        dg->has_rec = 1;
        r->level = level;
        r->amount = amount >= 0 ? amount : d->cnt[level < 0 ? 0 : level > 2 ? 2 : level];
        r->wtype = d->wtype;
        r->special = d->special;
        r->dump_snd = d->dump_snd;
        r->pick_snd = d->pick_snd;
        r->owner = owner;
        r->ptype = d->ptype;
    }
    if (dg - g_dg >= g_ndg) g_ndg = (int)(dg - g_dg) + 1;
    logf_("dump object %s at (%.2f %.2f %.2f): %s%s, pickup type %d amount %d%s", name, W[12], W[13], W[14],
          dg->body >= 0 ? "Havok body"
          : gravity     ? "no body (no model box)"
                        : "static",
          prot ? ", protected" : "", dg->has_rec ? dg->rec.ptype : 0, dg->has_rec ? dg->rec.amount : 0,
          owner >= 0 ? ", owned by a script object" : "");
    return dg;
}
/* the script's BasicPowerup spawns: def = the ChildType's type (CRC of its base name) */
int eagl_chars_pickup_spawn(uint32_t def, const float M[16], int level, int gravity, int prot, int owner) {
    int pd = pk_def_find(def);
    if (pd < 0) {
        logf_("pickup spawn: no pickup definition %08x", (unsigned)def);
        return -1;
    }
    char nm[32];
    snprintf(nm, sizeof(nm), "pickup %08x", (unsigned)def);
    DroppedGun *g = dump_create(pd, -1, M, level, gravity, prot, owner, -1, nm);
    return g ? (int)(g - g_dg) : -1;
}
/* GERA: the debug menu */
void eagl_chars_debug_set(int god, int inf_ammo, int freeze_npcs) {
    g_dbg.god = god;
    g_dbg.ammo = inf_ammo;
    g_dbg.freeze = freeze_npcs;
}
/* the level's player weapons that have a pickup (the PLAYERWEAPON's own: its ObjectName and staticMesh) */
int eagl_chars_debug_weapons(uint32_t *type, const char **folder, int max) {
    int n = 0;
    for (int i = 0; i < g_npwd && n < max; i++) {
        const PwDef *d = &g_pwd[i];
        int pd = d->ok ? pk_def_find(d->otype) : -1;
        if (pd < 0 || g_pkd[pd].ptype != 4 || !g_pkd[pd].mesh[0]) continue;
        type[n] = d->otype;
        folder[n] = d->folder;
        n++;
    }
    return n;
}
void eagl_chars_pickup_remove(int h) {
    if (h >= 0 && h < 48 && g_dg[h].on) dump_free(&g_dg[h]);
}
/* (ClearDumpObjectsTrigger): every registered dump object without the protected byte (+0x2c) destroyed
 * (vt[0](1)) and unregistered; their owners are not told */
int eagl_chars_dump_clear(void) {
    int n = 0;
    for (int q = 0; q < 48; q++)
        if (g_dg[q].on && !g_dg[q].prot) {
            dump_free(&g_dg[q]);
            n++;
        }
    logf_("dump objects: %d unprotected deleted", n);
    return n;
}
/* the player's health, armour and adrenaline. Health: the AI agent's (AIPlayer +0xd60, Health x PlayerHealthTotal); max
 * PlayerHealthTotal (tuning +0xb4). Armour: (the health record's +4), max
 * (+0x498, from PlayerArmorTotal (tuning +0xc0) while negative). Adrenaline +0xe8, max 100. GERA: armour and
 * adrenaline start at 0 (their initial values are not traced). */
void eagl_chars_player_stats(float *hp, float *armor, float *adr) {
    if (hp) *hp = g_pl_ag.hp;
    if (armor) *armor = g_pl_armor;
    if (adr) *adr = g_pl_adr;
}
static int pw_total(const PW *w);
static int pw_swap(uint32_t otype, int amount);
static void pl_weapon_event(int ev, const char *why);
/* a pickup of w's type with more than a clip, when w has rounds
 * the inventory takes amount - ClipSize (capped by MaxAmunition), the pickup keeps ClipSize and its owner
 * gets PowerupAmmoTaken. Not when the inventory is full and the clip loaded, nor with rounds in the inventory but an
 * empty clip. */
static int pk_take_ammo(PW *w, PkRec *r) {
    if (!w || !w->gl.ok) return 0;
    const WpnTuning *t = &w->gl.t;
    int inv = inv_count(t->bullet_type);
    if (t->max_ammo <= inv && w->gl.clip != 0) return 0;
    if (inv != 0 && w->gl.clip == 0) return 0;
    if (w->def->otype != r->wtype) return 0;
    int csz = t->clip_size;
    if (pw_total(w) != 0 && r->amount != csz && csz < r->amount) {
        inv_add(t->bullet_type, r->amount - csz, t->max_ammo, 0);
        r->amount = csz;
        pk_tell(r->owner, eagl_crc32("PowerupAmmoTaken"));
        logf_("pickup: ammo taken into the %s weapon (%s): inventory %d, the pickup keeps %d",
              w == g_slot.r   ? "right"
              : w == g_slot.l ? "left"
                              : "third",
              t->name, inv_count(t->bullet_type), r->amount);
        return 1;
    }
    return 0;
}
/* the player touches pickup g */
static void pk_touch(DroppedGun *g) {
    PkRec *r = &g->rec;
    if (g->delay > 0.0f) return; /* the drop's timer still runs */
    /* the meat-shield states (+0x240 bits 18 / 19 / 20): nothing but armour with PlayerTuning ArmorPickupWhileMeat */
    if (ms_blocks_pickup(r->ptype)) return;
    int used = 0, took = 0;
    switch (r->ptype) {
        case 1: /* health */
            if (!(g_pl_ag.hp < g_pl_hp_total)) return;
            ph_health((float)r->amount, NULL);
            used = 1;
            break;
        case 3: /* adrenaline */
            if (g_pl_adr == 100.0f) return;
            g_pl_adr = fminf(fmaxf(g_pl_adr + (float)r->amount, 0.0f), 100.0f);
            used = 1;
            break;
        case 5: /* armour */
            if (!(g_pl_armor < g_pl_armor_max)) return;
            ph_armor((float)r->amount);
            used = 1;
            break;
        case 2:
        case 4: {
            /* single player (is the multiplayer path): with a left weapon of the right one's type (the gun
             * logic's +0x1e4) the right one alone, unless one of them is reloading (the inventory is shared); otherwise
             * the right, then the left (not the grenade weapon); then the third (holstered) weapon */
            PW *R = g_slot.r, *L = g_slot.l;
            if (L && R && R->def->otype == L->def->otype) {
                if (R->anim_state != 5 && L->anim_state != 5) took = pk_take_ammo(R, r);
            } else {
                if (R) took = pk_take_ammo(R, r);
                if (L && L != g_slot.g && !took) took = pk_take_ammo(L, r);
            }
            if (g_slot.h && !took) took = pk_take_ammo(g_slot.h, r);
            /* a GrenadeHE / GrenadeHEMP pickup, or one of the grenade weapon's type: one more grenade in its inventory
             * a change in the count uses the pickup up */
            if (g_slot.g && (r->wtype == eagl_crc32("GrenadeHE") || r->wtype == eagl_crc32("GrenadeHEMP") ||
                             r->wtype == g_slot.g->def->otype)) {
                const WpnTuning *t = &g_slot.g->gl.t;
                int before = inv_count(t->bullet_type);
                inv_add(t->bullet_type, 1, t->max_ammo, 0);
                if (before != inv_count(t->bullet_type)) used = 1;
                logf_("pickup: grenade %d -> %d", before, inv_count(t->bullet_type));
            }
            if (r->amount == 0) used = 1;
            /* a Weapon not used up: +0x288 (a weapon pickup is here; the hand buttons may set +0x280 / +0x281); +0x28c
             * / +0x290 its definition's prompts (no HUD), +0x294 the record. With a hand button set:
             * InternalUserMessageWeaponWasPickedUp to the pickup's owner, then the swap; done,
             * the buttons and +0x288 are cleared and the pickup is used up. */
            if (!g_hand.pending && r->ptype == 4) {
                g_hand.pending = !used;
                /* +0x28c / +0x290 / +0x294: the weapon definition, its prompt */
                if (g_hand.pending) g_hand.wtype = r->wtype;
                if (g_hand.pending && !g_pk_logged) {
                    g_pk_logged = 1;
                    logf_("pickup: weapon %08x offered (square: left hand, cross: right hand)", (unsigned)r->wtype);
                }
            }
            if (g_hand.pending && (g_hand.hand_l || g_hand.hand_r)) {
                pk_tell(r->owner, eagl_crc32("InternalUserMessageWeaponWasPickedUp"));
                if (pw_swap(r->wtype, r->amount)) {
                    g_hand.hand_l = g_hand.hand_r = 0;
                    g_hand.pending = 0;
                    used = 1;
                    break;
                }
            }
            if (!used && !took) return;
            break;
        }
        /* the GoldenEye powers need the eye (+0x108): none in GERA */
        case 6:
        case 7:
        case 8:
        case 9:
        case 10: return;
        default: return;
    }
    if (r->pick_snd && g_snd_play) g_snd_play(r->pick_snd, NULL); /* PickupSound (on the player's node) */
    logf_("pickup: %s (type %d, amount %d)%s: health %.1f armour %.1f adrenaline %.1f", g->name, r->ptype, r->amount,
          used ? " used up" : "", g_pl_ag.hp, g_pl_armor, g_pl_adr);
    if (used) {
        pk_tell(r->owner, 0xc1);
        dump_free(g);
    }
}
/* The tail of the player's physics step: an AABB phantom over the player phantom's box collects the
 * overlapping phantoms whose owner is a dump object (type 0xf); each whose sphere's box (its transform, tolerance
 * 0.01) meets the player's box goes to. Also the pickups' timers (GERA: here, with the step's dt). The
 * player's update clears +0x288 just before its physics step. */
void eagl_chars_player_pickups(const float feet[3], float r, float za, float zb, float dt) {
    g_hand.pending = 0;
    float pmn[3] = { feet[0] - r, feet[1] - r, feet[2] + za - r },
          pmx[3] = { feet[0] + r, feet[1] + r, feet[2] + zb + r };
    for (int i = 0; i < g_ndg; i++) {
        DroppedGun *g = &g_dg[i];
        if (!g->on || !g->has_rec) continue;
        if (g->delay > 0.0f) g->delay -= dt;
        float R = g_dump_r + 0.01f, *c = &g->M[12];
        if (c[0] + R < pmn[0] || c[0] - R > pmx[0] || c[1] + R < pmn[1] || c[1] - R > pmx[1] || c[2] + R < pmn[2] ||
            c[2] - R > pmx[2])
            continue;
        pk_touch(g);
    }
}
static int pw_can_take(void);
/* the hand buttons (controller: actions 0xd2 / 0xd3 -> player; GERA: only its weapon pickup
 * part). With health above 0, a weapon pickup here (+0x288), (no weapon raising or lowered) and +0x11d0 /
 * +0x4c8 clear (never set in GERA): the left button sets +0x280, the right one +0x281, both +0x282. They stay set until
 * a swap happens (or the next spawn). The swap itself is the next pickup touch's (the original reads the
 * buttons in the player's update, before its physics step: the same frame; GERA: the next one). */
int eagl_chars_hand_pending(void) {
    return g_hand.pending;
} /* +0x288: a weapon pickup is offered */
int eagl_chars_hand_pickup_ready(void) {
    return 0.0f < g_pl_ag.hp && g_hand.pending && pw_can_take();
}
void eagl_chars_hand_buttons(int left, int right) {
    if (!(left || right) || !(0.0f < g_pl_ag.hp)) return;
    if (!g_hand.pending || !pw_can_take()) {
        logf_("player: %s hand button: %s", left ? "left" : "right",
              !g_hand.pending ? "no weapon pickup here" : "a weapon is raising or lowered");
        return;
    }
    if (left)
        g_hand.hand_l = 1;
    else
        g_hand.hand_r = 1;
    g_hand.hold_block = 1;
    logf_("player: %s hand button: the weapon pickup (+0x%x)", left ? "left" : "right", left ? 0x280 : 0x281);
}

/* (character; the death animation's event 0xcb2b): once (+0xf20): the hand guns' world matrices
 * and their player weapon types (the NPC -> player weapon map, "NPC weapon to player weapon mapping not
 * found") go to with the archetype's DeathDropPackage (10: none). That spawns each as a dump object (a pooled static
 * object with a dynamic Havok rigid body and a layer-15 pickup sphere of
 * dumpObjectCollisionRadius), then DeathDrop_Package items by Item0<n>Chance. Then the guns are detached
 * and freed. GERA: the guns become dropped guns with Havok bodies (eagl_hk.c); the package items:
 * npc_drop_package. */
static void mat_rows(const BpdObject *o, float M[16]);
/* package part: the DeathDropPackage whose DeathDropPackageName
 * is pkg (map, filled; the campaign has every used package and no duplicates); Item01..06
 * (6) each with probability Item0<n>Chance % (0.01 < chance, then <= chance). The
 * item's definition through: the PowerUpModifier registered for it (map by SourceAsset; the
 * campaign's one: Armor -> Low / Med / HighArmor) picks TargetAssets[i] for the first TargetValues[i] above the value
 * (else the last), the value being 1.0, or with PowerUpType 0 the dying character's armour (its -> +4, the chain of the
 * player's armour getter); no modifier: the item itself. Each item: the
 * centre matrix (the character's matrix with its joint 1 moved into it, T(joint 1) x W), moved by the
 * offset in its own frame, the offset = the instance placement's row 1 x 0.27,
 * turned about z by pi/2 after each item with a definition (on the offset); with velocity 0, count
 * level 1, gravity, recyclable; the pick-up timer 1.5. */
static void npc_drop_package(Soldier *s, int pkg, const float C[16]) {
    const BpdObject *dp = NULL;
    for (uint32_t q = 0; q < g_bpd->nobj && !dp; q++)
        if (!strcmp(g_bpd->obj[q].cls, "DeathDropPackage") &&
            bpd_get_int(g_bpd, &g_bpd->obj[q], "DeathDropPackageName", -1) == pkg)
            dp = &g_bpd->obj[q];
    logf_("soldier %s: Dropping package ID: DeathDrop_Package0%d%s", ((const BpdObject *)s->npc)->name, pkg + 1,
          dp ? "" : " (no such package)");
    if (!dp) return; /* (the engine would read the fields from a stale object: no campaign case) */
    float P[16];
    mat_rows((const BpdObject *)s->npc, P);
    float off[3] = { P[4] * 0.27f, P[5] * 0.27f, P[6] * 0.27f };
    for (int n = 1; n <= 6; n++) {
        char f[24];
        snprintf(f, sizeof(f), "Item0%dChance", n);
        float ch = bpd_get_float(g_bpd, dp, f, 0.0f);
        if (!(0.01f < ch)) continue;
        float roll = rand_float(0.0f, 100.0f);
        if (!(roll <= ch)) continue;
        snprintf(f, sizeof(f), "Item0%d", n);
        const char *it = bpd_str(dp, f);
        if (!it || !*it) continue; /* (key 0: the original finds nothing and returns 0) */
        uint32_t def = crp_type(it);
        float val = 1.0f;
        for (uint32_t q = 0; q < g_bpd->nobj; q++) {
            const BpdObject *pm = &g_bpd->obj[q];
            if (strcmp(pm->cls, "PowerUpModifier") || crp_type(bpd_str(pm, "SourceAsset")) != def) continue;
            if (bpd_get_int(g_bpd, pm, "PowerUpType", 0) == 0) val = s->armor; /* the dying character's armour */
            const void *tv = bpd_field(g_bpd, pm, "TargetValues"), *ta = bpd_field(g_bpd, pm, "TargetAssets");
            if (!tv || !ta) break;
            uint32_t o1, o2;
            memcpy(&o1, tv, 4);
            memcpy(&o2, ta, 4);
            if (o1 + 4 > g_bpd->size || o2 + 4 > g_bpd->size) break;
            int nv = (int)rd32(g_bpd->file + o1), na = (int)rd32(g_bpd->file + o2), k = 0;
            for (; k < nv && o1 + 8 + 4 * (uint32_t)k <= g_bpd->size; k++) {
                float tvk;
                memcpy(&tvk, g_bpd->file + o1 + 4 + 4 * k, 4);
                if (tvk > val) break;
            }
            if (k >= nv) k = nv - 1;
            if (k >= 0 && k < na && o2 + 8 + 4 * (uint32_t)k <= g_bpd->size) {
                uint32_t si = rd32(g_bpd->file + o2 + 4 + 4 * k);
                if (si < g_bpd->nstr) def = crp_type(g_bpd->strs[si]);
            }
            break;
        }
        int pd = pk_def_find(def);
        /* then: the offset in W's frame */
        float W[16];
        memcpy(W, C, 64);
        for (int a = 0; a < 3; a++) W[12 + a] += off[0] * W[a] + off[1] * W[4 + a] + off[2] * W[8 + a];
        logf_(
            "soldier %s: package item %d (%s, chance %.0f, roll %.1f; armour %.1f): definition %08x at (%.2f %.2f %.2f)%s",
            ((const BpdObject *)s->npc)->name, n, it, ch, roll, val, (unsigned)def, W[12], W[13], W[14],
            pd < 0 ? " (no pickup definition)" : "");
        if (pd >= 0) {
            DroppedGun *dg = dump_create(pd, -1, W, 1, 1, 0, -1, -1, strrchr(it, '\\') ? strrchr(it, '\\') + 1 : it);
            if (dg) dg->delay = 1.5f;
        }
        const float ang = 1.57079637f, c = cosf(ang), sn = sinf(ang); /* on the offset */
        float x = off[0], y = off[1];
        off[0] = x * c - y * sn;
        off[1] = y * c + x * sn;
    }
}
static void npc_drop(Soldier *s) {
    if (s->dropped) return;
    s->dropped = 1;
    /* DeathDropPackage is the NPC instance's field (1_10: 11 x 33, 0 x 23, 1 x 7, 2 x 3); 10 drops nothing and keeps
     * the guns in the hands, 11 drops the guns only */
    int pkg = bpd_get_int(g_bpd, (const BpdObject *)s->npc, "DeathDropPackage", 10);
    logf_("soldier %s: death drop event (0xcb2b): DeathDropPackage %d%s", ((const BpdObject *)s->npc)->name, pkg,
          pkg == 10 ? " (nothing dropped, the guns stay in the hands)" : "");
    if (pkg == 10) return;
    /* the package items' centre: identity with joint 1's translation (+0x138: the joint matrices, model
     * space) times the character's matrix (+0x70) */
    float C[16];
    memcpy(C, s->M, 64);
    if (s->Wm)
        for (int a = 0; a < 3; a++)
            C[12 + a] = s->Wm[1][12] * s->M[a] + s->Wm[1][13] * s->M[4 + a] + s->Wm[1][14] * s->M[8 + a] + s->M[12 + a];
    for (int k = 0; k < 2; k++) {
        if (!s->att[k].on) continue;
        const NpcGun *g = &s->gun[s->att[k].gun];
        if (!g->d) continue;
        float W[16];
        if (s->att[k].has_hold)
            mat4_mul(s->att[k].H, s->Wm[s->att[k].joint], W);
        else
            memcpy(W, s->Wm[s->att[k].joint], 64);
        mat4_mul(W, s->M, W);
        /* (no type override, -1: not a network drop): the object's matrix is the gun's, raised by
         * dumpObjectCollisionRadius x (1 - 0.8) (the radius is 0.5 in 1_10), the velocity 0
         * (passes a zero vector); then the body (no collision set, so) */
        /* the player weapon type (the NPCtoPlayerWeaponLookup objects, NPCWeapon -> PlayerWeapon); the dump
         * object is that PLAYERWEAPON definition (type 4 Weapon, count level 1: MedAmmoCount, gravity, recyclable) */
        int di = (int)(g->d - g_nwd), pd = -1;
        for (uint32_t q = 0; q < g_bpd->nobj && pd < 0; q++) {
            const BpdObject *lk = &g_bpd->obj[q];
            if (strcmp(lk->cls, "NPCtoPlayerWeaponLookup")) continue;
            const char *nw = bpd_str(lk, "NPCWeapon"), *pw = bpd_str(lk, "PlayerWeapon");
            if (nw && pw && crp_type(nw) == g->d->key) pd = pk_def_find(crp_type(pw));
        }
        /* finds no mapping: 0 and the original drops nothing for that hand */
        if (pd < 0) {
            logf_("soldier %s: %s: NPC weapon to player weapon mapping not found (nothing dropped)",
                  ((const BpdObject *)s->npc)->name, g->d->base);
            continue;
        }
        DroppedGun *dg = dump_create(pd, di, W, 1, 1, 0, -1, -1, g->d->base);
        int bi = pd >= 0 ? g_nnwd + pd : di;
        logf_(
            "soldier %s: drops %s (%s hand) at (%.2f %.2f %.2f): dump object, Havok body %d (box (%.3f %.3f %.3f)-(%.3f %.3f %.3f))",
            ((const BpdObject *)s->npc)->name, g->d->base, k ? "left" : "right", W[12], W[13], W[14],
            dg ? dg->body : -1, bi >= 0 && bi < 128 ? g_gbmin[bi][0] : 0.0f,
            bi >= 0 && bi < 128 ? g_gbmin[bi][1] : 0.0f, bi >= 0 && bi < 128 ? g_gbmin[bi][2] : 0.0f,
            bi >= 0 && bi < 128 ? g_gbmax[bi][0] : 0.0f, bi >= 0 && bi < 128 ? g_gbmax[bi][1] : 0.0f,
            bi >= 0 && bi < 128 ? g_gbmax[bi][2] : 0.0f);
    }
    if (pkg != 11) npc_drop_package(s, pkg, C);
    /* detached and freed
     * (the destructor's) */
    for (int k = 0; k < 4; k++) {
        gun_pfx_kill(&s->gun[k]);
        gun_init(&s->gun[k], NULL);
    }
    s->att[0].on = s->att[1].on = 0;
    s->muz_on = 0;
}

static void npc_shot_log(const Soldier *s, const NpcGun *g, const float p[3], const float d[3], float speed,
                         int layer) {
    static int n;
    if (++n > 60 && n % 25) return;
    logf_(
        "soldier %s: shot %d (%s): bullet type %u from (%.2f %.2f %.2f) dir (%.3f %.3f %.3f) speed %.1f, layer %s, damage %.0f "
        "(projectile spawned)",
        ((const BpdObject *)s->npc)->name, g->shots, g->d->base, (unsigned)g->d->t.bullet_type, p[0], p[1], p[2], d[0],
        d[1], d[2], speed, layer < 0 ? "the gun's (+0x200)" : "0x1f", g->damage);
}
static void rot_axis(float v[3], const float ax[3], float ang) { /* Rodrigues; ax unit */
    float c = cosf(ang), sn = sinf(ang), d = ax[0] * v[0] + ax[1] * v[1] + ax[2] * v[2];
    float x[3] = { ax[1] * v[2] - ax[2] * v[1], ax[2] * v[0] - ax[0] * v[2], ax[0] * v[1] - ax[1] * v[0] };
    for (int k = 0; k < 3; k++) v[k] = v[k] * c + x[k] * sn + ax[k] * d * (1.0f - c);
}
/* for an NPC owner (the owner is not a player: NULL) */
static void npc_fire_one(Soldier *s, NpcGun *g) {
    const WpnTuning *t = &g->d->t;
    if (!g->enabled) return;
    for (int i = 0; i < t->number_fired; i++) { /* (+0x288: 0) */
        float d[3] = { g->dir[0], g->dir[1], g->dir[2] }, ax[3];
        if (fabsf(d[0]) <= fabsf(d[2])) {
            ax[0] = 0;
            ax[1] = -d[2];
            ax[2] = d[1];
        } /* X x dir */
        else {
            ax[0] = d[1];
            ax[1] = -d[0];
            ax[2] = 0;
        } /* dir x Z */
        float al = sqrtf(ax[0] * ax[0] + ax[1] * ax[1] + ax[2] * ax[2]);
        if (al != 0.0f) {
            ax[0] /= al;
            ax[1] /= al;
            ax[2] /= al;
        }
        float spread = rand_float(t->accuracy, 0.0f - t->accuracy); /* (NPC tunings: Accuracy 0) */
        if (t->projectile) {
            /* tilted by the spread about the perpendicular, then rolled about the direction by
             * 0..2pi (GERA: as two rotations; the same for the campaign's spread 0) */
            float dl = sqrtf(g->dir[0] * g->dir[0] + g->dir[1] * g->dir[1] + g->dir[2] * g->dir[2]);
            float u[3] = { g->dir[0], g->dir[1], g->dir[2] };
            if (dl != 0.0f) {
                u[0] /= dl;
                u[1] /= dl;
                u[2] /= dl;
            }
            float roll = rand_float(0.0f, 6.2831855f);
            rot_axis(d, ax, spread);
            rot_axis(d, u, roll);
        }
        float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (l != 0.0f) {
            d[0] /= l;
            d[1] /= l;
            d[2] /= l;
        }
        float speed = t->muzzle_speed * g->speed_mul;
        if (!t->projectile) /* (is never set) + the owner's step */
            speed += sqrtf(s->disp[0] * s->disp[0] + s->disp[1] * s->disp[1] + s->disp[2] * s->disp[2]);
        /* the layer is 0x1f
         * with the chance flag (bit 7), else the gun's +0x200, set at the equip from the owner's
         * layer hint. A full pool ends FireOneShot here (no clip, sound or noise). */
        uint32_t layer = (g->flags & 0x80) ? 0x1fu : gun_layer(s->team_hint, t->projectile);
        if (!t->projectile) {
            /* with -1 ->: a thrown object owned by the character, the damage (+0x1fc: a
             * grenade's power, which eagl_thrown takes as its speed) and the gun's weapon type */
            int id = eagl_thrown_spawn(t->bullet_type, g->muz, d, speed, layer, g->damage, (int)(s - g_sol), t->type);
            if (!id) return;
            g->shots++;
            npc_shot_log(s, g, g->muz, d, speed, (g->flags & 0x80) ? 0x1f : -1);
            /* (is 0 for thrown objects; +0x208 stays unset: -1 does not store it) the muzzle
             * flash's flags only with a SmokeTrail (the object's +400 +0x78) */
            const EaglThrownDef *td = eagl_thrown_def(t->bullet_type);
            if (td && td->smoke_trail) g->flags |= 0x60;
            continue;
        } else {
            g_bl_owner_pos = s->pos;
            g_bl_last = NULL;
            if (!bullet_spawn(t->bullet_type, g->muz, d, speed, layer, 0, s->npc, g->d->key)) return;
            /* (GERA's NPC spread bound: the Accuracy) */
            impact_rate(g_bl_last, &g->acc_t, t->accuracy * 0.017453292f, t);
        }
        g->shots++;
        npc_shot_log(s, g, g->muz, d, speed, (g->flags & 0x80) ? 0x1f : -1);
        g->flags |= 0x60; /* (a ProjectileBullet weapon: always) */
    }
    g->clip = (int16_t)(g->clip - t->dec_clip);
    g->flags |= 2;
    /* the sound: the NPC list; positional at the owner for a ProjectileBullet weapon, else the
     * struct's position fields stay 0 (GERA: not positional) */
    wpn_fire_sound(t->sound_id, 0, 0, 0, t->projectile ? s->pos : NULL);
    if (s->ag) eagl_hear_noise(s->ag, s->pos, EAGL_NOISE_SHOT, t->loudness);
}
static void npc_gun_step(Soldier *s, NpcGun *g, float dt) {
    const NpcWpnDef *d = g->d;
    g->flags &= ~2;
    g->updated = 1;
    g->acc_t -= dt;
    switch (g->mode) {
        case 0: /* NPC bursts */
            if (g->cooldown > 0.0f) {
                g->cooldown -= dt;
                break;
            }
            if (g->burst_t <= 0.0f) {
                int n = d->nshots;
                npc_fire_one(s, g);
                g->burst_n++;
                g->flags |= 2;
                if (g->burst_n < n)
                    g->burst_t = d->blen * 59.94f / (float)n + g->burst_t;
                else {
                    g->burst_n = 0;
                    g->cooldown = d->bdelay * 59.94f + g->cooldown;
                }
            }
            g->burst_t -= dt;
            break;
        case 1:
            g->burst_t = 0;
            g->burst_n = 0;
            g->cooldown -= dt;
            if (g->cooldown < 0.0f) g->cooldown = 0;
            break;
        case 2:
            g->mode = 1;
            npc_fire_one(s, g);
            break;
        case 3:
            g->mode = 1;
            npc_fire_one(s, g);
            g->flags |= 2;
            if (g->clip < 1) {
                NPC_ONCE("npc gun: out of rounds, telegram 0x20 to the owner (not ported)");
                gun_take(g, d->t.clip_size);
                gun_refill(g);
            }
            break;
    }
    if (g->flags & 4) g->flags &= ~4;
    /* the muzzle flash's roll and time (+0x24c, +0x244 / +0x248) */
    if (g->flags & 0x20) {
        /* (GERA, 60 fps) the roll is drawn once per update of the original: a new flash's at once, then at the 30 Hz
         * gate, so the game's generator is drawn at the same rate per second (every frame at 30 fps, as before) */
        if (!(g->flags & 0x10)) g->flash_acc = 0.0f;
        if (!(g->flags & 0x10) || step_gate(&g->flash_acc, dt) >= 0.0f) g->flash_roll = rand_float(0.0f, 12.566371f);
        uint8_t f = g->flags;
        g->flags |= 0x10;
        if (!(f & 2)) {
            g->flash_t += dt;
            if (4.0f < g->flash_t) {
                g->flags = f & 0xcf;
                g->flash_t = 0;
            }
        }
    }
}
/* place the gun (direction + enabled, muzzle with
 * FirePointZOffset), the layer bit, then the mode: not a ProjectileBullet -> 3 (one shot), firing -> 0 (bursts) */
static int npc_fire_dir(Soldier *s, int hand, const float pos[3], const float dir[3], float damage, int flag) {
    NpcGun *g = &s->gun[s->hand];
    if (!g->d) {
        NPC_ONCE("npc fire: WEAPON WARNING (a person without a weapon in the slot fires)");
        return 0;
    }
    g = &s->gun[hand];
    if (!g->d) return 0;
    float d[3], p[3];
    if (!s->muz_on) {
        /* the joint +0xe20 (not traced; GERA: the hand's JO_object_R / L) and the direction kept within 40 degrees
         * of the character's forward (with 0.766; GERA: clamped onto that cone) */
        int j = eagl_skel_find(&g_ct[s->ct].skel, hand == 1 ? "JO_object_L" : "JO_object_R");
        float W[16];
        if (j >= 0)
            mat4_mul(s->Wm[j], s->M, W);
        else
            memcpy(W, s->M, 64);
        memcpy(p, W + 12, 12);
        memcpy(d, dir, 12);
        float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (l != 0.0f) {
            d[0] /= l;
            d[1] /= l;
            d[2] /= l;
        }
        const float *f = s->M + 4;
        float c = d[0] * f[0] + d[1] * f[1] + d[2] * f[2];
        if (c < 0.766f) {
            float q[3] = { d[0] - f[0] * c, d[1] - f[1] * c, d[2] - f[2] * c },
                  ql = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
            if (ql != 0.0f)
                for (int k = 0; k < 3; k++) d[k] = f[k] * 0.766f + q[k] / ql * 0.6428f;
            else
                memcpy(d, f, 12);
        }
        NPC_ONCE("npc fire: no muzzle locator: the joint fallback (+0xe20, the 0.766 cone) is a GERA approximation");
    } else {
        g->flags |= 0x20;
        memcpy(p, pos, 12);
        memcpy(d, dir, 12);
        float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (l != 0.0f) {
            d[0] /= l;
            d[1] /= l;
            d[2] /= l;
        }
    }
    memcpy(g->dir, d, 12);
    g->enabled = 1;
    memcpy(g->prev, g->muz, 12);
    memcpy(g->muz, p, 12);
    g->muz[2] += g->d->t.fire_z;
    g->flags = (uint8_t)((g->flags & 0x7f) | (flag ? 0x80 : 0));
    /* the muzzle-locator branch also needs ThisWeaponType != WEAPON_TYPE_Detonator (its static initialiser) for mode 3;
     * the joint fallback does not */
    if (!g->d->t.projectile && (!s->muz_on || g->d->t.type != WT_DETONATOR))
        gun_mode(g, 3, damage);
    else if (s->firing)
        gun_mode(g, 0, damage);
    return 1;
}
/* aim the hand's gun at the target object's aim point (+0x80, plus the
 * NPCMutator's offset: AI), or along the muzzle without a target */
static void npc_fire_setup(Soldier *s, float damage, int chance) {
    NpcGun *g = &s->gun[s->hand];
    if (g->d && (g->flags & 1)) {
        gun_refill(g);
        gun_take(g, 0x14);
    }
    float M[16];
    npc_muzzle(s, M);
    float p[3] = { M[12], M[13], M[14] }, d[3], aim[3];
    int flag = 0;
    if (s->ag && eagl_percept_aim(s->ag, aim)) {
        float o[3];
        if (mut_offset(s, o)) {
            aim[0] = aim[0] + o[0];
            aim[1] = o[1] + aim[1];
            aim[2] = o[2] + aim[2];
        }
        for (int k = 0; k < 3; k++) d[k] = aim[k] - p[k];
        if (chance == 1) flag = eagl_percept_aim_chance(s->ag);
    } else
        memcpy(d, M + 4, 12);
    npc_fire_dir(s, s->hand, p, d, damage, flag);
}
static void npc_select(Soldier *s, int k) {
    s->hand = k;
    if (k == 0)
        npc_muzzle_attach(s, 0, 0);
    else if (k == 1)
        npc_muzzle_attach(s, 1, 1);
    npc_fire_setup(s, 0, 0);
}
static void npc_hand(Soldier *s, uint32_t v) { /* (+0xd98, the equip mode, is 0) */
    for (;;) {
        if (v == 1) {
            if (s->hand == 0 || !s->gun[0].d) return;
            s->hand = 0;
            npc_muzzle_attach(s, 0, 0);
            return;
        }
        if (v == 2) break;
        if (v != 3) return;
        if (s->hand == 1)
            v = 1;
        else if (s->hand == 0)
            v = 2;
        else
            return;
    }
    if (s->hand != 1 && s->gun[1].d) {
        s->hand = 1;
        npc_muzzle_attach(s, 1, 1);
    }
}
/* the character's weapon calls (eagl_move.h EAGL_FIRE_*) */
static void npc_fire_op(void *u, int op, float p) {
    Soldier *s = u;
    switch (op) {
        case EAGL_FIRE_BEGIN: s->firing = 1; return;
        case EAGL_FIRE_END:
            s->firing = 0;
            for (int k = 0; k < 4; k++)
                if (s->gun[k].d) gun_mode(&s->gun[k], 1, 0);
            return;
        case EAGL_FIRE_RIGHT:
            if (s->gun[0].d) gun_mode(&s->gun[0], 0, 0);
            return;
        case EAGL_FIRE_BOTH:
            if (!s->gun[0].d) return;
            gun_mode(&s->gun[0], 0, 0);
            if (!s->gun[1].d) return;
            gun_mode(&s->gun[1], 0, 0);
            if (s->gun[0].cooldown > 0.0f || s->gun[1].cooldown > 0.0f) return;
            s->gun[1].cooldown = p;
            return;
    }
}
static int npc_anim_state(void *u) {
    return ((Soldier *)u)->x320;
}
/* CAttackState 0xce without a behaviour taking it: hand select, then AI */
/* CGagState 0xce: character with the hand as it is */
static void npc_fire_gag(void *u) {
    Soldier *s = u;
    NPC_ONCE("npc fire: a gag animation's c804 (CGagState 0xce): the fire setup");
    npc_fire_setup(s, 0, 0);
}
static void npc_fire_event(void *u, uint32_t v) {
    Soldier *s = u;
    npc_hand(s, v);
    npc_fire_setup(s, 0, 0);
}
/* the weapons' part of the character step, after the animation (the joints are this step's) */
static void npc_weapons(Soldier *s, float dt) {
    if (s->hit_t <= 0.0f) {
        if (s->hit_t < 0.0f) {
            s->hit_t = 0.0f;
            s->hit_n = 0;
        }
    } /* +0xe00 / +0xe04 */
    else
        s->hit_t -= dt;
    for (int k = 0; k < 4; k++) {
        NpcGun *g = &s->gun[k];
        if (!g->d) continue;
        if (g->mode == 0) npc_select(s, k);
        npc_gun_step(s, g, dt);
        if (!(g->flags & 2)) continue;
        if (s->ag) eagl_percept_aim_fired(s->ag); /* AI -> +0x101 */
        if (s->sm) eagl_npcsm_fired(s->sm);       /* AI */
        float M[16];
        npc_muzzle(s, M);
        float d2 = 1.0f; /* with a target (squared), then squared again */
        if (s->ag && eagl_percept_has_target(s->ag)) d2 = eagl_percept_dist2(s->ag);
        for (int i = 0; g_parts && i < g->d->nmuz; i++) { /* CullDistance (def +0x124) */
            float cull = eagl_parts_def_cull(g_parts, g->d->muz[i]);
            if (cull < 0.0f || (cull != 0.0f && !(d2 * d2 <= cull * cull))) continue;
            int h = eagl_parts_create(g_parts, g->d->muz[i], 0);
            if (h >= 0) eagl_parts_set_matrix(g_parts, h, M);
            NPC_ONCE(
                "npc fire: muzzle particles %08x at (%.2f %.2f %.2f): system %d (CullDistance %.1f, test value %.0f)",
                (unsigned)g->d->muz[i], M[12], M[13], M[14], h, cull, d2 * d2);
        }
        /* the muzzle flash mesh (the STATICOBJECT 0xb095be01, muzzleNPC.msh, DisableLighting) through the
         * gun's node +0x250 at MuzzleFlashScale x R(local Y, -roll) x +0xae0 x the joint x the character, and the
         * MuzzleLight (+0x25c) moved there. shows that node with the byte while the hand's gun has
         * flag 0x20, but nothing writes (BSS, one reader): the flash mesh never shows. The light only
         * matters to variant-4 lighting (not ported). */
        /* (the NPCs' set of 3), at the muzzle */
        if (g_lights && g->d->muz_light) eagl_lights_spawn(g_lights, EAGL_LIGHT_NPC_MUZZLE, g->d->muz_light, &M[12]);
        NPC_ONCE("npc fire: the muzzle flash mesh stays hidden (its show flag is never set)");
    }
}
static void npc_weapons_describe(const Soldier *s, char *b, size_t n) {
    size_t k = 0;
    k += (size_t)snprintf(b + k, n - k, "hand %d%s", s->hand, s->firing ? " firing" : "");
    for (int i = 0; i < 4 && k < n; i++) {
        const NpcGun *g = &s->gun[i];
        if (!g->d) continue;
        k += (size_t)snprintf(b + k, n - k, "; %s mode %d cool %.1f burst %.1f/%d shots %d clip %d", g->d->base,
                              g->mode, g->cooldown, g->burst_t, g->burst_n, g->shots, g->clip);
    }
}

/* ------------------------------------------------------------------ FirstPersonViewScript (gamescripts; class
 * registered, factory, pool FirstPersonViewScriptPoolSize). Hierarchical states (vtables
 * {.., +0xc Init, +0x10 Enter, +0x14 Exit, +0x18 Name, +0x1c Dispatch}); a message goes to the current state's
 * table and, if the state has no handler, to the root's. SetState: Exit, then Enter.
 *   root: Init (the six children), Enter (with a player: IdleState)
 *   IdleState: Enter, Exit
 *   SwitchWeaponState: Enter; never entered: its only SetState has no caller
 *     or pointer anywhere, so the game has no switch to the holstered weapon (not ported)
 *   MeleeCombatState
 *   MeleeBlockState, MeleeHitReactionState, DeadState, StunnedState
 * Timers: v-blanks counted down by the frame step; at <= 0 the telegram is sent. */
enum { FS_ROOT, FS_IDLE, FS_SWITCH, FS_MELEE, FS_BLOCK, FS_HITREACT, FS_DEAD, FS_STUNNED };
static const char *const FS_NAME[] = {
    "FirstPersonViewScript", "IdleState", "SwitchWeaponState", "MeleeCombatState", "MeleeBlockState",
    "MeleeHitReactionState", "DeadState", "StunnedState"
};
enum {                        /* telegram ids as the handlers use them */
       M_ATTACH = 0x4e,       /* root: the player hands itself over */
       M_IDLE_DONE = 0x23,    /* IdleState: an idle request (completion 0x23) ended */
       M_RIGHT_DONE = 0x25,   /* IdleState: a right-hand request (completion 0x25) ended */
       M_LEFT_DONE = 0x26,    /* IdleState: a left-hand request ended */
       M_FIDGET_TIMER = 0x8c, /* IdleState: the 240 v-blank timer */
       M_LOWER = 0x15,        /* IdleState: lower the weapons */
       M_RAISE = 0x14,        /* IdleState: raise them (again) */
       M_FIRE = 0x10,         /* IdleState: the player fires */
};
static struct {
    int state, have_player, moving;
    /* (the telegram the timer sends) */
    float timer_vb;
    int timer_on, timer_msg;
    char seen[0x1100]; /* unported ids already logged (0x1000 + n: weapon state n) */
    double t;          /* seconds since the level started (log) */
} g_fpv;
/* (eagl_chars_use_offer: the prompt's eUseAnim during its 0x1f) */
static int g_use_kind = -1;
static void fpv_log(const char *fmt, ...) {
    if (!g_log) return; /* no log (GERA_LOG off): nothing formatted */
    char b[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    if (g_log) {
        char c[300];
        snprintf(c, sizeof(c), "[fpv %.2f] %s", g_fpv.t, b);
        g_log(c);
    }
}
static uint32_t (*g_rand)(void *);
static void *g_randctx;
void eagl_chars_set_rand(uint32_t (*fn)(void *), void *ctx) {
    g_rand = fn;
    g_randctx = ctx;
}
static float rand_float(float lo, float hi) { /* the game's generator */
    uint32_t r = g_rand ? g_rand(g_randctx) : 0;
    return (hi - lo) * (float)(r & 0x7fffffff) * 4.656612873077393e-10f + lo;
}
/* (re-arming sets the time) */
static void fpv_timer_msg(float vb, int msg) {
    g_fpv.timer_vb = vb;
    g_fpv.timer_on = 1;
    g_fpv.timer_msg = msg;
}
static void fpv_timer(float vb) {
    fpv_timer_msg(vb, M_FIDGET_TIMER);
}

/* the meat-shield states (+0x240 bits 20 / 18) */
static int pl_meat(void) {
    return (g_ph.flags & (1u << 20 | 1u << 18)) != 0;
}
/* (eagl_music.h): the music's combat intensity for player 0 at its node position */
int eagl_chars_music_combat(const float pos[3]) {
    return eagl_music_combat_level(g_pl_ag_on, g_ph.flags, g_pl_hp_total, g_pl_ag.hp, pos, eagl_percept_agents());
}
/* the right hand's requests go on the right side's layer (3) with a drawn left weapon (+0x3c0) or
 * in the meat-shield states, otherwise full body (0); the left hand's are full body (4: only the left arm's layer goes
 * out), so with a weapon in each hand the left hand's animation drives the body and the right hand's overlays its side
 */
static int vm_hand_mode(void) {
    return (g_slot.l && g_slot.l->drawn) || pl_meat() ? 3 : 0;
}
/* on the arms (PLAYERMELEEWEAPON): "ViewModel\<arms folder>\<arms folder>:<entry>" on their root (no mask:
 * the layers stay as they are) */
static void vm_arms_own(const char *entry, int completion, float blend) {
    char ref[96];
    snprintf(ref, sizeof(ref), "ViewModel/%s/%s:%s", g_arms_folder, g_arms_folder, entry);
    vm_request_ref(&g_arms, ref, entry, -1, completion, blend);
}

/* ---- the weapon objects */
static const PwDef *pwdef_find(uint32_t otype) {
    for (int i = 0; i < g_npwd; i++)
        if (g_pwd[i].ok && g_pwd[i].otype == otype) return &g_pwd[i];
    return NULL;
}
/* the weapon's rounds: clip + inventory + taken (+0x1e8) */
static int pw_total(const PW *w) {
    return w->gl.clip + inv_count(w->gl.t.bullet_type) + w->gl.loaded;
}
/* a PLAYERWEAPON object (the constructor clears +0x3c2 / +0x3c4 /
 * +0x400). With ammo >= 0: a holsterable one (+0x438 = IsHoldsterable) puts ammo into the inventory (for a
 * new bullet type, else capped by MaxAmunition) and starts with a full clip; the others get nothing and an
 * empty clip. Then (+0x3c1). GERA: the object shares its definition's skeleton, mesh and
 * inverse binds; the pose, animation and skinned buffers are its own. */
static PW *pw_create(uint32_t otype, int ammo) {
    const PwDef *d = pwdef_find(otype);
    if (!d) {
        logf_("weapon: no PLAYERWEAPON loaded for %08x", (unsigned)otype);
        return NULL;
    }
    PW *w = NULL;
    for (int i = 0; i < (int)(sizeof(g_pw) / sizeof(g_pw[0])) && !w; i++)
        if (!g_pw[i].on) w = &g_pw[i];
    if (!w) {
        logf_("weapon: no free weapon object for %s", d->t.name ? d->t.name : "?");
        return NULL;
    }
    memset(w, 0, sizeof(*w));
    w->on = 1;
    w->id = ++g_pw_ids;
    w->def = d;
    eagl_irr_reset(&w->irr);
    VmPart *v = &w->v;
    *v = d->model; /* skeleton, mesh, inverse binds: the definition's */
    v->pose = calloc(v->skel.n, sizeof(EaglJointPose));
    v->Wm = calloc(v->skel.n, 64);
    v->S = calloc(v->skel.n, 64);
    memset(&v->inst, 0, sizeof(v->inst));
    v->cur = NULL;
    v->aso = NULL;
    v->ref[0] = v->entry[0] = 0;
    v->approx = v->starts = 0;
    v->comp = -1;
    v->comp_pend = 0;
    memset(v->snd, 0, sizeof(v->snd));
    memset(v->lay, 0, sizeof(v->lay));
    v->ltmp = NULL;
    v->pw = w;
    v->shared = 1;
    v->name = d->folder;
    eagl_skel_rest(&v->skel, v->pose);
    /* mode 1, the timers 0 */
    w->gl.t = d->t;
    w->gl.mode = 1;
    w->gl.enabled = 1;
    w->gl.ok = d->t.ok;
    w->gl.refilled = 1;  /* +0x2ac (the sniper's chamber clears it, 0x130) */
    w->gl.acc_t = -1.0f;
    /* (+0x210: GERA sets it now; the weapon's update sets it each step) */
    memcpy(w->gl.dir, g_aim_fwd, 12);
    w->holsterable = d->holsterable;
    if (ammo >= 0) {
        const WpnTuning *t = &w->gl.t;
        int a = w->holsterable ? ammo : 0;
        if (!inv_owned(t->bullet_type))
            inv_set(t->bullet_type, a);
        else
            inv_add(t->bullet_type, a, t->max_ammo, 0);
        gl_set_clip(w, w->holsterable ? t->clip_size : 0, 0);
    }
    w->enabled = 1;
    logf_("weapon: %s object %d (%s, folder %s): clip %d, inventory %d, holsterable %d, two-handed %d",
          d->t.name ? d->t.name : "?", w->id, wt_name(d->t.type), d->folder, w->gl.clip, inv_count(d->t.bullet_type),
          w->holsterable, d->t.two_handed);
    return w;
}
static void pw_destroy(PW *w) { /* the object's destructor */
    if (!w || !w->on) return;
    if (skin_pending(&w->v.inst)) chars_skin_sync(); /* (its S and rows: a queued skin stage's targets) */
    track_free(w->v.cur);
    w->v.cur = NULL;
    free(w->v.pose);
    free(w->v.Wm);
    free(w->v.S);
    skin_inst_free(&w->v.inst);
    logf_("weapon: %s object %d destroyed", w->def && w->def->t.name ? w->def->t.name : "?", w->id);
    memset(w, 0, sizeof(*w));
}
static void slot_unequip_left(void);
static void slot_fill_left(void);
/* the right weapon out: its loop sound off (+0x3c0), destroyed; the
 * HUD's weapon icons (no HUD in GERA) */
static void slot_unequip_right(void) {
    PW *w = g_slot.r;
    if (!w) return;
    gl_stop_loop(w);
    w->enabled = 0;
    w->drawn = 0;
    g_slot.r = NULL;
    pw_destroy(w);
}
/* the left weapon out (the same, not destroyed when it is the grenade weapon), then */
static void slot_unequip_left(void) {
    PW *w = g_slot.l;
    if (!w) return;
    gl_stop_loop(w);
    w->enabled = 0;
    w->drawn = 0;
    g_slot.l = NULL;
    if (w != g_slot.g)
        pw_destroy(w);
    else
        fpv_log("left hand: the grenade weapon out");
    slot_fill_left();
}
/* the slot takes w (the old one out first), (+0x3c0 drawn), the HUD's
 * icons, the attach (the right weapon at the arms' +0x5e0, JO_object_R, the left at +0x620, JO_object_L) */
static void slot_equip_right(PW *w) {
    if (!w) return;
    if (g_slot.r) slot_unequip_right();
    g_slot.r = w;
    w->enabled = 1;
    w->drawn = 1;
    fpv_log("right hand: %s equipped", w->def->t.name ? w->def->t.name : "?");
}
static void slot_equip_left(PW *w) {
    if (!w) return;
    if (g_slot.l) slot_unequip_left();
    g_slot.l = w;
    w->enabled = 1;
    w->drawn = 1;
    fpv_log("left hand: %s equipped", w == g_slot.g    ? "the grenade weapon"
                                                 : w->def->t.name ? w->def->t.name
                                                                  : "?");
}
/* an empty left hand with a one-handed right weapon (+0x119 TwoHanded clear) outside the meat-shield state
 * (+0x240 bit 18) takes the grenade weapon; the grenade weapon's +0x3c2 = 1, +0x3c4 = 0 */
static void slot_fill_left(void) {
    if (!g_slot.l && g_slot.r && !g_slot.r->gl.t.two_handed && !(g_ph.flags & (1u << 18))) slot_equip_left(g_slot.g);
    if (g_slot.g) {
        g_slot.g->hidden = 1;
        g_slot.g->anim_state = 0;
    }
}
/* the grenade weapon out of the left hand (the slot cleared before, so nothing else is undone: it
 * stays drawn); +0x3c2 = 1, +0x3c4 = 0 */
static void slot_clear_grenade(void) {
    if (g_slot.g && g_slot.l == g_slot.g) {
        g_slot.l = NULL;
        fpv_log("left hand: the grenade weapon taken out");
    }
    if (g_slot.g) {
        g_slot.g->hidden = 1;
        g_slot.g->anim_state = 0;
    }
}
/* a weapon may be taken: no right weapon raising (7) or lowered (8), nor a left one (other than the grenade
 * weapon) */
static int pw_can_take(void) {
    if (g_slot.r && (g_slot.r->anim_state == 7 || g_slot.r->anim_state == 8)) return 0;
    PW *l = g_slot.l;
    if (l && l != g_slot.g) return l->anim_state != 7 && l->anim_state != 8;
    return 1;
}
/* the player's matrix (+0x80; GERA: its yaw frame at the feet) for the drops */
static float g_pl_yaw;
/* GERA (the debug menu's Spawn Weapon): a pickup of the weapon one unit in front of the player's feet, half a unit up,
 * falling (gravity), not protected, with its HighAmmoCount; 1 when made */
int eagl_chars_debug_spawn_weapon(uint32_t type) {
    float y = g_pl_yaw * (float)M_PI / 180.0f, cy = cosf(y), sy = sinf(y);
    float M[16] = {
        cy, sy, 0, 0, -sy, cy, 0, 0, 0, 0, 1, 0, g_cam_feet[0] - sy, g_cam_feet[1] + cy, g_cam_feet[2] + 0.5f, 1
    };
    return eagl_chars_pickup_spawn(type, M, 2, 1, 0, -1) >= 0;
}
/* drop weapon w. The grenade weapon only leaves the hand (returns 0). An active detonator's
 * charge is set off first. The pickup's matrix: RotY(-60 deg) x T(0, 0, 0.5) x the player's
 * matrix x T(0.3, 0, 0) (row vectors). An empty clip takes a ClipSize from an inventory above MaxAmunition, else
 * DecrementClip- PerShot from what is left. Then: a weapon that is not holsterable
 * (+0x438) becomes a dump object of its type (velocity 0, not protected, count level 3, gravity, no owner)
 * with its clip as the amount; the HUD's "HUD_dropweapon". Returns 1. The caller takes it out of its
 * slot. */
static DroppedGun *dump_create(int pd, int npcdef, const float Win[16], int level, int gravity, int prot, int owner,
                               int amount, const char *name);
static int pk_def_find(uint32_t type);
static int pw_drop(PW *w) {
    if (!w) return 0;
    if (w == g_slot.g) {
        slot_clear_grenade();
        return 0;
    }
    if (wpn_active_det(w)) eagl_thrown_detonate(w->gl.deployed);
    float c = cosf(-1.0471976f), s = sinf(-1.0471976f);
    float A[16] = { c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, 0, 0, 0.5f, 1 }; /* RotY x T(0, 0, 0.5) */
    float y = g_pl_yaw * (float)M_PI / 180.0f, cy = cosf(y), sy = sinf(y);
    float P[16] = { cy, sy, 0, 0, -sy, cy, 0, 0, 0, 0, 1, 0, g_cam_feet[0], g_cam_feet[1], g_cam_feet[2], 1 };
    float M[16];
    for (int r = 0; r < 4; r++)
        for (int k = 0; k < 4; k++)
            M[4 * r + k] =
                A[4 * r] * P[k] + A[4 * r + 1] * P[4 + k] + A[4 * r + 2] * P[8 + k] + A[4 * r + 3] * P[12 + k];
    M[12] += 0.3f; /* x T(0.3, 0, 0) */
    const WpnTuning *t = &w->gl.t;
    if (w->gl.clip == 0) {
        int inv = inv_count(t->bullet_type);
        if (t->max_ammo < inv) {
            gl_set_clip(w, t->clip_size, 0);
            inv_add(t->bullet_type, -t->clip_size, t->max_ammo, 0);
        } else if (0 < inv) {
            gl_set_clip(w, t->dec_clip, 0);
            inv_add(t->bullet_type, -t->dec_clip, t->max_ammo, 0);
        }
    }
    if (!w->holsterable) {
        int amount = w->gl.clip;
        gl_set_clip(w, amount, 0);
        int pd = pk_def_find(w->def->otype);
        char nm[48];
        snprintf(nm, sizeof(nm), "dropped %s", w->def->folder);
        if (pd >= 0)
            dump_create(pd, -1, M, 3, 1, 0, -1, amount, nm);
        else
            logf_("weapon drop: %s has no pickup definition", w->def->folder);
    }
    fpv_log("weapon %s dropped (clip %d, inventory %d)%s", w->def->folder, w->gl.clip, inv_count(t->bullet_type),
            w->holsterable ? " (holsterable: no pickup)" : "");
    return 1;
}
/* the empty right weapon is dropped for the holstered one (+0x254): its loop sound off, the holstered
 * weapon's +0x3c8 = the right one's; dropped, it leaves the slot, the holstered one takes it,
 * holsterable (+0x438 = 1), refilled; +0x254 = 0 */
static void pw_drop_right_empty(void) {
    PW *h = g_slot.h, *r = g_slot.r;
    if (!h || !r) return;
    gl_stop_loop(r);
    h->cond = r->cond;
    if (!pw_drop(r)) return;
    slot_unequip_right();
    slot_equip_right(h);
    h->holsterable = 1;
    gl_refill(h);
    g_slot.h = NULL;
    slot_fill_left();
}
/* the empty left weapon is dropped (the grenade weapon only leaves the hand) */
static void pw_drop_left_empty(void) {
    PW *l = g_slot.l;
    if (!l) return;
    if (l == g_slot.g) {
        slot_clear_grenade();
        return;
    }
    gl_stop_loop(l);
    if (pw_drop(l)) slot_unequip_left();
}
static void fpv_msg(int id);
/* take a weapon pickup into a hand (the hand buttons +0x280 left / +0x281 right). Not in the
 * meat-shield / grapple states (+0x240 bits 18 / 19 / 20), with +0x11d0 or +0x10a0 > 0, bits 28 / 10, nor when
 * refuses; not GrenadeHE / GrenadeHEMP / the grenade weapon's type. The new weapon takes the
 * pickup's amount: the clip first, the rest into the inventory; it is not holsterable (+0x438 = 0).
 *   neither it nor the right weapon two-handed: the left button drops the left weapon and the new
 *     one takes the left hand; the right button holsters a holsterable right weapon (+0x254)
 *     or drops it, and the new one takes the right hand;
 *   otherwise: the left weapon dropped (and the grenade weapon out), the right one holstered or dropped; then
 *     the new one in the right hand, or, a one-handed one taken with the left button over a two-handed right
 *     weapon, in the left hand with the holstered weapon back in the right.
 * Then the attach, the raise (telegram 0x14 to itself), the weapons' and arms' +0x3c8 = 0, then two
 * PlayerWeaponUpdateEvents: the new weapon's AIVoiceCallOnPickup when 0x14 < it < 0x24
 * and 0x16 when the swap made the player dual-wield: right and left weapons, the left not the grenade
 * weapon, after the swap but not before it (the byte, taken after). The multiplayer
 * parts (an MP-only branch on) are not ported. Returns 1 when it took the weapon. */
static int pw_swap(uint32_t otype, int amount) {
    if (g_ph.flags & (1u << 20 | 1u << 18 | 1u << 19 | 1u << 28 | 1u << 10)) return 0;
    if (!pw_can_take()) return 0;
    if (otype == eagl_crc32("GrenadeHEMP") || otype == eagl_crc32("GrenadeHE") ||
        (g_slot.g && otype == g_slot.g->def->otype))
        return 0;
    PW *n = pw_create(otype, -1);
    if (!n) return 0;
    const WpnTuning *t = &n->gl.t;
    if (amount < t->clip_size) {
        gl_set_clip(n, amount, 0);
        amount = 0;
    } else {
        gl_set_clip(n, t->clip_size, 0);
        amount -= t->clip_size;
    }
    if (!inv_owned(t->bullet_type))
        inv_set(t->bullet_type, amount);
    else
        inv_add(t->bullet_type, amount, t->max_ammo, 0);
    n->holsterable = 0;
    int was_dual = g_slot.r && g_slot.l && g_slot.l != g_slot.g;
    PW *r = g_slot.r;
    int r_hol = r && r->holsterable, n2 = t->two_handed, r2 = r ? r->gl.t.two_handed : 0;
    fpv_log("weapon swap: %s into the %s hand (clip %d, inventory %d)%s", t->name ? t->name : "?",
            g_hand.hand_l ? "left" : "right", n->gl.clip, inv_count(t->bullet_type), n2 || r2 ? " (two-handed)" : "");
    if (!n2 && !r2) {
        if (g_hand.hand_l) {
            if (g_slot.l) {
                pw_drop(g_slot.l);
                slot_unequip_left();
            }
            slot_equip_left(n);
        } else if (g_hand.hand_r) {
            if (r_hol) {
                r->enabled = 0;
                r->drawn = 0;
                g_slot.h = r;
                g_slot.r = NULL;
                slot_unequip_right();
                slot_equip_right(n);
            } else {
                pw_drop(r);
                slot_unequip_right();
                slot_equip_right(n);
            }
        }
    } else {
        if (g_slot.l) {
            pw_drop(g_slot.l);
            slot_unequip_left();
            slot_clear_grenade();
        }
        if (g_slot.r) {
            if (r_hol) {
                r->enabled = 0;
                r->drawn = 0;
                g_slot.h = r;
                g_slot.r = NULL;
            } else
                pw_drop(g_slot.r);
            slot_unequip_right();
        }
        if (!r2 || n2 || !g_hand.hand_l) {
            slot_equip_right(n);
            slot_fill_left();
        } else {
            slot_equip_left(n);
            slot_equip_right(g_slot.h);
            g_slot.h = NULL;
        }
    }
    fpv_msg(0x14); /* (to itself: the raise) */
    if (g_slot.l) g_slot.l->cond = 0;
    if (g_slot.r) g_slot.r->cond = 0;
    if (0x14 < t->ai_pickup && t->ai_pickup < 0x24) pl_weapon_event(t->ai_pickup, "weapon picked up");
    if (!was_dual && g_slot.r && g_slot.l && g_slot.l != g_slot.g) pl_weapon_event(0x16, "now dual-wielding");
    return 1;
}

/* the hold drop. With health above 0, outside multiplayer, +0x240 bits 20 / 18 / 19 / 28 / 10 clear,
 * +0x11d0 clear (never set in GERA) and: a two-handed right weapon makes it a right drop. right: a holsterable
 * right weapon (+0x438: the start pistol) or none: nothing. Otherwise it is dropped, leaves the slot
 * the holstered weapon (+0x254) takes the right hand, holsterable, refilled, +0x254 =
 * 0, (the grenade weapon into an empty left hand); left: the left weapon being the grenade weapon (+0x260;
 * also both missing): nothing. No left weapon: a two-handed right one is dropped for the holstered one (unreachable: a
 * two-handed right weapon already made it a right drop). Otherwise the left weapon is dropped and leaves the slot
 * (which refills it with the grenade weapon). Then the attach and the raise (telegram 0x14 to
 * itself). The original dereferences a missing holstered weapon on the right path; GERA does nothing then. */
static void pw_hold_drop(int left) {
    if (!(0.0f < g_pl_ag.hp)) return;
    if (g_ph.flags & (1u << 20 | 1u << 18 | 1u << 19 | 1u << 28 | 1u << 10)) return;
    if (!pw_can_take()) return;
    PW *r = g_slot.r, *l = g_slot.l, *h = g_slot.h;
    if (r && r->gl.t.two_handed) left = 0;
    if (!left) {
        if (!r || r->holsterable) {
            fpv_log("hold drop (right): %s", !r ? "no right weapon" : "the right weapon is holsterable: kept");
            return;
        }
        if (!h) {
            fpv_log("hold drop (right): no holstered weapon (the original would crash): kept");
            return;
        }
        fpv_log("hold drop (right): %s for the holstered %s", r->def->folder, h->def->folder);
        pw_drop(r);
        slot_unequip_right();
        slot_equip_right(h);
        h->holsterable = 1;
        gl_refill(h);
        g_slot.h = NULL;
        slot_fill_left();
    } else {
        if (l == g_slot.g) {
            fpv_log("hold drop (left): %s", l ? "the grenade weapon: kept" : "no left weapon");
            return;
        }
        if (!l) {
            if (!r || !r->gl.t.two_handed || !h) return;
            pw_drop(r);
            slot_unequip_right();
            slot_equip_right(h);
            h->holsterable = 1;
            g_slot.h = NULL;
        } else {
            fpv_log("hold drop (left): %s", l->def->folder);
            pw_drop(l);
            slot_unequip_left();
        }
    }
    fpv_msg(0x14); /* (to itself: the raise) */
}
/* the hand buttons held (controller, actions 0xd4 X / 0xd5 A, held): a timer past 7 v-blanks fires
 * once per hold, before this step's time is added: X ->, A -> (health above 0, not
 * multiplayer); each drops unless +0x282 is set. A button up resets its timer and flag. Then the player's
 * update: +0x282 cleared once neither hand button (actions 0xd0 / 0xd1) is held. */
void eagl_chars_hand_hold(int left_held, int right_held, float vb) {
    if (7.0f < g_hand.tl && !g_hand.fl) {
        if (!g_hand.hold_block) pw_hold_drop(1);
        g_hand.fl = 1;
    }
    if (7.0f < g_hand.tr && !g_hand.fr) {
        if (0.0f < g_pl_ag.hp && !g_hand.hold_block) pw_hold_drop(0);
        g_hand.fr = 1;
    }
    if (!left_held) {
        g_hand.tl = 0;
        g_hand.fl = 0;
    } else
        g_hand.tl += vb;
    if (!right_held) {
        g_hand.tr = 0;
        g_hand.fr = 0;
    } else
        g_hand.tr += vb;
    if (g_hand.hold_block && !left_held && !right_held) g_hand.hold_block = 0;
}

static void fpv_idle_right(void);
static void fpv_idle_left(void);
static void dead_enter(void);
static void melee_enter(void);
static void melee_exit(void);
static void fpv_set_state(int st) {
    int prev = g_fpv.state;
    /* Exit of the current state */
    if (prev == FS_IDLE) { /* the weapons' +0x3c4 = 0 */
        if (g_slot.r) g_slot.r->anim_state = 0;
        if (g_slot.l) g_slot.l->anim_state = 0;
    }
    if (prev == FS_MELEE) melee_exit();
    g_fpv.state = st;
    fpv_log("state %s -> %s", FS_NAME[prev], FS_NAME[st]);
    /* Enter */
    if (st == FS_IDLE) {
        /* clears the player's flag bit 21 (+0x240); in the meat-shield states (bits 18 / 19) the
         * hostage's 0x40 (the struggle; also on entering from the grab); then, no left weapon in its
         * state 7, (right idle) and (left idle) */
        g_ph.flags &= ~0x200000u;
        if (g_ph.flags & (1u << 18 | 1u << 19)) ms_send_target(NPCSM_MS_HOLD);
        if (!(g_slot.l && g_slot.l->anim_state == 7)) fpv_idle_right();
        fpv_idle_left();
    } else if (st == FS_DEAD) {
        dead_enter();
    } else if (st == FS_MELEE) {
        melee_enter();
    } else if (st != FS_ROOT)
        fpv_log("Enter %s not ported", FS_NAME[st]);
}
/* the hands' "<name><Right|Left>" from that hand's weapon's Hands
 * file (the right hand with mode, the left with 4) and, if it plays, the weapon object's "<name>" ("<name>
 * <Right|Left>" with the full-name flag) and the weapon's state. (fire and the other actions) and
 * (the reload, full name) call it; their third-person "Actions<weapon>:..." on the player's +0x108 has no counterpart
 * in GERA, and the controller rumble is stubbed (no motor on the Vita). */
static void fpv_hand_action(int hand, const char *name, int completion, int state, int full) {
    PW *w = hand ? g_slot.r : g_slot.l;
    char h[64];
    snprintf(h, sizeof(h), "%s%s", name, hand ? "Right" : "Left");
    if (!vm_hands(w, h, hand ? vm_hand_mode() : 4, completion, BLEND)) return;
    vm_gun(w, full ? h : name, -1, BLEND);
    w->anim_state = state;
}
/* the hands' entry from w's file and, if it
 * plays, w's object entry, its state */
static int fpv_play(PW *w, const char *gun, const char *hands, int mode, int completion, int state, int blend) {
    if (!vm_hands(w, hands, mode, completion, blend ? BLEND : 0.0f)) return 0;
    vm_gun(w, gun, -1, BLEND);
    w->anim_state = state;
    return 1;
}
/* the right weapon's idle (none while it reloads, state 5): its object's Idle (ActiveIdle for an active
 * detonator), the hands' IdleRight (ActiveIdleRight; MultiplayerIdleRight in the multiplayer modes) with
 * mode and completion 0x23; with no weapon at all the arms' own Idle; the right weapon's state 0, and the 240
 * v-blank timer (first clears the player's +0x540, a zoom field: no zoom in GERA) */
static void fpv_idle_right(void) {
    PW *r = g_slot.r;
    if (r) {
        if (r->anim_state == 5) return;
        int act = wpn_active_det(r);
        vm_gun(r, act ? "ActiveIdle" : "Idle", -1, BLEND);
        vm_hands(r, act ? "ActiveIdleRight" : "IdleRight", vm_hand_mode(), 0x23, BLEND);
    }
    if (!g_slot.l && !r) vm_arms_own("Idle", -1, BLEND);
    if (r) r->anim_state = 0;
    fpv_timer(240.0f);
}
/* the left weapon's idle (none while it reloads): its object's Idle (ActiveIdle), the hands' IdleLeft
 * (ActiveIdleLeft), mode 4, completion 0x23; in the meat-shield states the right weapon's file's IdleLeft;
 * with no weapon at all the arms' own Idle; the left weapon's state 0, and the timer */
static void fpv_idle_left(void) {
    PW *l = g_slot.l;
    if (l) {
        if (l->anim_state == 5) return;
        int act = wpn_active_det(l);
        vm_gun(l, act ? "ActiveIdle" : "Idle", -1, BLEND);
        vm_hands(l, act ? "ActiveIdleLeft" : "IdleLeft", 4, 0x23, BLEND);
    }
    if (!pl_meat()) {
        if (!l) {
            if (!g_slot.r) vm_arms_own("Idle", -1, BLEND);
            fpv_timer(240.0f);
            return;
        }
    } else {
        vm_hands(g_slot.r, "IdleLeft", 4, 0x23, BLEND);
        if (!l) {
            fpv_timer(240.0f);
            return;
        }
    }
    l->anim_state = 0;
    fpv_timer(240.0f);
}
/* a left weapon's raise: mode 2 (the left arm's layer) for the grenade weapon, 4 otherwise; with rounds in
 * its clip (+0x1ea) the hands' RaiseLeft (completion 0x26, no blend), its object's Raise and state 7; otherwise
 * */
static void fpv_raise_left(PW *w) {
    int mode = w == g_slot.g ? 2 : 4;
    if (w && w->gl.clip != 0) {
        if (!vm_hands(w, "RaiseLeft", mode, 0x26, 0.0f)) return;
        vm_gun(w, "Raise", -1, BLEND);
        w->anim_state = 7;
        return;
    }
    fpv_idle_left();
}
/* the right weapon's RaiseRight (mode, completion 0x25, no blend), its Raise, state 7 (the
 * third-person draw on +0x108 aside) */
static void fpv_raise_right(PW *w) {
    if (!vm_hands(w, "RaiseRight", vm_hand_mode(), 0x25, 0.0f)) return;
    vm_gun(w, "Raise", -1, BLEND);
    w->anim_state = 7;
    av_raise_right(); /* on the avatar */
}
/* ------------------------------------------------------------------ the zoom / scope
 * The player's +0x541 on, +0x54c the level n, +0x548 the magnification (n + 1) x 2, +0x544 the base FOV (the
 * PlayerTuning's +0x2c, PlayerCameraFOV x 0.5, a half angle in degrees) and +0x1f4 the FOV now (the camera takes it
 * every update while the player holds it). +0x550 .. +0x558: the HUD frame's state:
 * +0x550 the scope frame, +0x551 the eye frame, +0x552 an eye frame just begun, +0x554 the active power's Name CRC,
 * +0x558 the state. ZoomFOV / ZoomSensitivity (PLAYERWEAPON, -> +0x464 / +0x468) are stored and never read. */
static struct {
    int on, level;
    float mag, fov_base, fov;
    uint8_t scope, eye, eye_new;
    uint32_t eye_crc;
    int st;
} g_zoom = { 0, 0, 0.0f, 35.0f, 35.0f, 0, 0, 0, 0xffffffffu, 0 };
/* while zoomed, the level n and the FOV +0x544 / ((n + 1) x 2), +0x548 the magnification */
static void zoom_level(int n) {
    if (!g_zoom.on) return;
    g_zoom.level = n;
    float m = (float)(n + 1) * 2.0f; /* as a float, x 2.0 */
    g_zoom.fov = g_zoom.fov_base / m;
    g_zoom.mag = m;
}
/* nothing without a right weapon (+0x24c); on refused with +0x240 bit 10 (a ladder / zip line) or 28; a
 * right weapon being raised (state 7) turns it off. +0x541 and the right gun logic's +0x285 = on. Off: the FOV back to
 * +0x544, and unless +0x240 bit 23 (0x800000) the right weapon (+0x24c) and the hands (+0x25c) shown (+0x3c2 = 0); on:
 * both hidden. Off runs all of this whether the view was zoomed or not. Then the HUD (+0x2e4) gets
 * no object of gehudobj.hud has an animation of either name
 * (their CRCs appear nowhere in the file), so nothing plays. */
static void zoom_set(int on) {
    PW *r = g_slot.r;
    if (!r) return;
    if ((g_ph.flags & (1u << 10 | 1u << 28)) && on == 1) return;
    if (r->anim_state == 7) on = 0;
    int was = g_zoom.on;
    g_zoom.on = on;
    r->gl.zoomed = (uint8_t)on;
    if (!on) {
        g_zoom.fov = g_zoom.fov_base;
        if (!(g_ph.flags & 0x800000u)) {
            r->hidden = 0;
            g_arms_hidden = 0;
        }
    } else {
        r->hidden = 1;
        g_arms_hidden = 1;
    }
    if (was != on) fpv_log("zoom %s (FOV %.2f)", on ? "on" : "off", g_zoom.fov * 2.0f);
}
/* IdleState 0x18 (action 0xd6, the left trigger's press, -> player -> telegram 0x18): a left
 * hand that holds anything but the grenade weapon (+0x260's gun logic) stops it, as does no right weapon, a MaxZoom of
 * 1 or less or a right weapon reloading (state 5). Not zoomed:, then level 3 (x 8) for MaxZoom 6 or more,
 * else level 0 (x 2). Zoomed: the next level n + 1 while 2 (n + 1) < MaxZoom, else off. (The campaign's tunings: the
 * assault rifle MaxZoom 2, x 2 then off; the Omen and the sniper rifle 8, x 8 then off.) */
static void fpv_zoom(void) {
    PW *l = g_slot.l, *r = g_slot.r;
    if (l && (!g_slot.g || l != g_slot.g)) return;
    if (!r || r->gl.t.max_zoom <= 1 || r->anim_state == 5) return;
    if (!g_zoom.on) {
        zoom_set(1);
        zoom_level(6 <= r->gl.t.max_zoom ? 3 : 0);
    } else {
        int n = g_zoom.level + 1;
        if (n + n >= r->gl.t.max_zoom)
            zoom_set(0);
        else
            zoom_level(n);
    }
    if (g_zoom.on) fpv_log("zoom level %d (x %.0f, FOV %.2f)", g_zoom.level, g_zoom.mag, g_zoom.fov * 2.0f);
}
/* (the player update, before the eye's step): the HUD frame's state. +0x550 / +0x552 cleared, then
 *   0: zoomed -> 1 with +0x550; the eye active (+0x694) -> 1; else +0x551 = 0, +0x554 = -1;
 *   1: zoomed -> +0x550; the eye active -> 2 with +0x552 / +0x551 and +0x554 = CRC(the selected power's Name);
 *      else 0 (+0x551 / +0x554 kept);
 *   2: zoomed -> 1 with +0x550 (+0x551 / +0x554 kept); the eye active -> +0x551 and the CRC again; else +0x551 = 0,
 *      +0x554 = -1 and 0. */
static void zoom_frame_state(void) {
    g_zoom.scope = 0;
    g_zoom.eye_new = 0;
    int eye = eagl_eye_active();
    switch (g_zoom.st) {
        case 0:
            if (g_zoom.on) {
                g_zoom.st = 1;
                g_zoom.scope = 1;
            } else if (eye)
                g_zoom.st = 1;
            else {
                g_zoom.eye = 0;
                g_zoom.eye_crc = 0xffffffffu;
                g_zoom.st = 0;
            }
            break;
        case 1:
            if (g_zoom.on)
                g_zoom.scope = 1;
            else if (eye) {
                g_zoom.st = 2;
                g_zoom.eye_new = 1;
                g_zoom.eye = 1;
                g_zoom.eye_crc = eagl_eye_name_crc();
            } else
                g_zoom.st = 0;
            break;
        case 2:
            if (g_zoom.on) {
                g_zoom.st = 1;
                g_zoom.scope = 1;
            } else if (eye) {
                g_zoom.eye = 1;
                g_zoom.eye_crc = eagl_eye_name_crc();
            } else {
                g_zoom.eye = 0;
                g_zoom.eye_crc = 0xffffffffu;
                g_zoom.st = 0;
            }
            break;
        default: break;
    }
}
float eagl_chars_player_fov(void) {
    return g_zoom.fov;
}
int eagl_chars_player_zoomed(void) {
    return g_zoom.on;
}
void eagl_chars_zoom_off(void) {
    zoom_set(0);
}
/* while zoomed with a right weapon: x (1.4 - ScopeStrafeSpeedMod) / (1.4 - ScopeForwardSpeedMod) */
int eagl_chars_player_zoom_move(float *strafe, float *forward) {
    if (!g_zoom.on || !g_slot.r) return 0;
    *strafe = 1.4f - g_slot.r->gl.t.scope_strafe;
    *forward = 1.4f - g_slot.r->gl.t.scope_fwd;
    return 1;
}
/* the sniper rifle's chamber (sniperriflehands.aso's events cb2c / cb2d -> -> telegrams 0x12f / 0x130 to the
 * arms, which pass them on to the player, -> +0x330): IdleState 0x12f / 0x130 set / clear
 * the right gun logic's +0x2ac; the post-physics pass sends 0x131 while it is clear
 * and the right weapon is in state 0: IdleState 0x131 plays the hands' ForceChamber (mode,
 * completion 0x25, blend) and, if it plays, the weapon's Raise (-1, the same blend), state 7 */
static void fpv_chamber(int id) {
    PW *r = g_slot.r;
    if (!r) return;
    if (id == 0x12f) {
        r->gl.refilled = 1;
        return;
    }
    if (id == 0x130) {
        r->gl.refilled = 0;
        return;
    }
    if (!vm_hands(r, "ForceChamber", vm_hand_mode(), 0x25, BLEND)) return;
    vm_gun(r, "Raise", -1, BLEND);
    r->anim_state = 7;
    fpv_log("ForceChamber");
}

/* IdleState 0x14: the raise. A weapon pending for the right hand (+0x258: the two-handed one the zip line
 * put aside) takes the right hand back (the right one out, not destroyed) and the right one
 * goes back to the holster (+0x254). A left weapon other than the grenade weapon (outside the meat-shield states) is
 * raised now and shown (+0x3c2 = 0); the
 * grenade weapon in the left hand comes out of it to be raised after the right weapon (+0x440 bit 2); the
 * right weapon is raised and shown. (With a left weapon the player's DualWieldMessages are sent: no level
 * has any.) Then, the zoom off. */
static void fpv_raise(void) {
    PW *r = g_slot.r, *l = g_slot.l;
    if (g_slot.pend) {
        if (g_slot.r) {
            g_slot.r->enabled = 0;
            g_slot.r->drawn = 0;
            g_slot.r = NULL;
        }
        PW *p = g_slot.pend;
        slot_equip_right(p);
        g_slot.pend = NULL;
        g_slot.h = r;
        r = g_slot.r;
        fpv_log("raise: the pending weapon back in the right hand, the other holstered");
    }
    if (l && !pl_meat() && l != g_slot.g) {
        fpv_raise_left(l);
        l->hidden = 0;
    } else if (l == g_slot.g && l) {
        slot_clear_grenade();
        l->raise_pending = 1;
    }
    if (r) {
        fpv_raise_right(r);
        r->hidden = 0;
    }
    zoom_set(0);
}
/* IdleState 0x15: the lower: the right weapon's LowerRight (mode, completion 0x25, no
 * blend; its Lower), the left one's LowerLeft (mode 4, completion 0x26), each then state 8 */
static void fpv_lower(void) {
    PW *r = g_slot.r, *l = g_slot.l;
    if (r) {
        fpv_play(r, "Lower", "LowerRight", vm_hand_mode(), 0x25, 0, 0);
        r->anim_state = 8;
    }
    if (l) {
        fpv_play(l, "Lower", "LowerLeft", 4, 0x26, 0, 0);
        l->anim_state = 8;
    }
}
/* IdleState 0x60 (the player's sends it when a zip line starts, its completions send it again):
 * the hands take the line. A two-handed right weapon (+0x119) not lowered yet (state 8) lowers (LowerRight
 * mode, completion 0x60; its Lower; state 8). Otherwise, with no left weapon: a two-handed right weapon is put aside
 * for the right hand (+0x258), the holstered one (+0x254) takes the right hand (+0x254 = 0) and
 * raises (Raise / RaiseRight, mode, completion 0x25, state 0, blended); with a left weapon not
 * lowered yet: it lowers (LowerLeft, mode 4, completion 0x60; Lower; state 8); a lowered one is hidden (+0x3c2).
 * Then the arms' own ZipLineAttach (mode 4, completion 0x25, blended). (The original reads the right
 * weapon's definition without a test: it always has one; GERA skips its part when there is none.) */
static void fpv_zipline(void) {
    PW *r = g_slot.r, *l = g_slot.l;
    if (r && r->gl.t.two_handed && r->anim_state != 8) {
        if (vm_hands(r, "LowerRight", vm_hand_mode(), 0x60, BLEND)) {
            vm_gun(r, "Lower", -1, BLEND);
            r->anim_state = 8;
        }
        return;
    }
    if (!l) {
        if (r && r->gl.t.two_handed) {
            g_slot.pend = r;
            r->enabled = 0;
            r->drawn = 0;
            g_slot.r = NULL;
            PW *h = g_slot.h;
            /* (nothing without one) */
            slot_equip_right(h);
            g_slot.h = NULL;
            fpv_log("zip line: the two-handed weapon put aside, the holstered one in the right hand");
            fpv_play(g_slot.r, "Raise", "RaiseRight", vm_hand_mode(), 0x25, 0, 1);
        }
    } else {
        if (l->anim_state != 8) {
            if (vm_hands(l, "LowerLeft", 4, 0x60, BLEND)) {
                vm_gun(l, "Lower", -1, BLEND);
                l->anim_state = 8;
            }
            return;
        }
        l->hidden = 1;
    }
    char ref[96];
    snprintf(ref, sizeof(ref), "ViewModel/%s/%s:%s", g_arms_folder, g_arms_folder, "ZipLineAttach");
    if (!vm_request_ref2(&g_arms, ref, "ZipLineAttach", 4, 0x25, BLEND, 1))
        fpv_log("zip line: ZipLineAttach did not play");
}
/* the right weapon's reload. None while it reloads (5), with no rounds in the inventory, for an active
 * detonator or with the player's bit 28; otherwise (the grenade weapon out of the left hand: with no left
 * weapon ReloadRight drives the whole body, the left arm included; state 5 puts it back), outside the MP
 * modes the Reload and the zoom off. The rounds go in at the event c806 (0xd1) or
 * when the Reload ends (state 5). Returns 1 when it went ahead. */
static int fpv_reload_right(PW *w) {
    if (w) {
        if (w->anim_state == 5) return 0;
        if (inv_count(w->gl.t.bullet_type) < 1) return 0;
    }
    if (!w || wpn_active_det(w)) return 0;
    if (g_ph.flags & (1u << 28)) return 0;
    slot_clear_grenade();
    fpv_hand_action(1, "Reload", 0x25, 5, 1);
    av_reload(1); /* avatar part */
    zoom_set(0);
    fpv_log("reload right: clip %d, inventory %d", w->gl.clip, inv_count(w->gl.t.bullet_type));
    return 1;
}
/* the left weapon's reload: none while it reloads, with no rounds in its inventory or for an active
 * detonator; otherwise: the hands' ReloadLeft (mode 4) and its object's ReloadLeft. For the
 * grenade weapon this is the deploy (its c806 at frame 40 loads the clip). Returns 1 when it went ahead. */
static int fpv_reload_left(PW *w) {
    if (w) {
        if (w->anim_state == 5) return 0;
        if (inv_count(w->gl.t.bullet_type) < 1) return 0;
    }
    if (!w || wpn_active_det(w)) return 0;
    fpv_hand_action(0, "Reload", 0x26, 5, 1);
    av_reload(0); /* avatar part */
    if (w != g_slot.g) fpv_log("reload left: clip %d, inventory %d", w->gl.clip, inv_count(w->gl.t.bullet_type));
    return 1;
}
/* the weapon's +0x3cc is a time before which it may not reload; only sets
 * it, never in GERA yet: 0 */
static int wpn_locked(const PW *w) {
    (void)w;
    return 0;
}
/* IdleState 0x11: the reload button: the left weapon first (not the grenade weapon), then the right one,
 * each unless locked, lowered (8), firing (1, 2) or ending its fire (4), or with a full clip; each reload call is
 * followed by PlayerWeaponUpdateEvent 0x1d, whatever the call
 * did (no inventory, an active detonator: still sent). 0x13 / 0x12: the automatic reload of the
 * right / left weapon (not locked, not lowered, not an active detonator, the clip not full). None with the player's
 * bits 10 / 28. */
static void fpv_reload_msg(int id) {
    if (g_ph.flags & 0x10000400u) return;
    PW *r = g_slot.r, *l = g_slot.l;
    if (id == 0x11) {
        if (l && l != g_slot.g && !wpn_locked(l)) {
            int st = l->anim_state;
            if (st != 8 && st != 1 && st != 2 && st != 4 && l->gl.clip != l->gl.t.clip_size) {
                fpv_reload_left(l);
                pl_weapon_event(0x1d, "reload left");
            }
        }
        if (r && !wpn_locked(r)) {
            int st = r->anim_state;
            if (st != 8 && st != 1 && st != 2 && st != 4 && r->gl.clip != r->gl.t.clip_size) {
                fpv_reload_right(r);
                pl_weapon_event(0x1d, "reload right");
            }
        }
        return;
    }
    PW *w = id == 0x13 ? r : l;
    if (!w || wpn_locked(w) || w->anim_state == 8 || wpn_active_det(w)) return;
    if (w->gl.clip == w->gl.t.clip_size) return;
    if (id == 0x13)
        fpv_reload_right(w);
    else
        fpv_reload_left(w);
}
/* IdleState 0x10: fire the right weapon. An empty clip (not an active detonator): a first dry fire (+0x47c),
 * then the reload when there are rounds (not while reloading, nor during a single shot's state 2); with rounds the
 * weapon fires unless it is firing / raising / lowering (1, 2, 7, 8): automatic weapons StartFire (state 1, +0x47d
 * cleared), the others Fire (state 2) once the cooldown is over, an active detonator ActiveFire (state 9); first the
 * loop sound is due. Then, with the player's +0x11d4 and a left weapon not lowered, its idle. The
 * shot itself is the weapon object's c804 event (0xce, wpn_msg). */
static void fpv_fire_right(void) {
    PW *w = g_slot.r;
    if (!w) return;
    GunLogic *g = &w->gl;
    int st = w->anim_state, au = wt_auto(w);
    if (g->clip == 0 && !wpn_active_det(w)) {
        if (w->dryfired || st == 5 || (st == 2 && !au)) {
            int inv = inv_count(g->t.bullet_type);
            if (0 < inv && st != 5 && (st != 2 || au)) {
                fpv_reload_right(w);
                return;
            }
            if (0 < inv || st == 5 || (st == 2 && !au)) return;
        }
        gl_stop_loop(w);
        fpv_play(w, "DryFire", "DryFireRight", vm_hand_mode(), 0x25, 3, 1);
        w->dryfired = 1;
        fpv_log("dry fire right (clip empty)");
        return;
    }
    if (st == 1 || st == 2 || st == 7 || st == 8) return;
    gl_want_loop(w);
    /* (each also requests the avatar's "Actions<folder>:<name>Right": av_hand_action) */
    if (au) {
        w->x47d = 0;
        fpv_hand_action(1, "StartFire", 0x25, 1, 0);
        av_hand_action(1, "StartFire");
    } else if (0.0f < g->cooldown || g->t.type != WT_DETONATOR) {
        if (g->cooldown <= 0.0f) {
            fpv_hand_action(1, "Fire", 0x25, 2, 0);
            av_hand_action(1, "Fire");
        }
    } else if (!wpn_active_det(w)) {
        fpv_hand_action(1, "Fire", 0x25, 2, 0);
        av_hand_action(1, "Fire");
    } else {
        fpv_hand_action(1, "ActiveFire", 0x25, 9, 0);
        av_hand_action(1, "ActiveFire");
    }
    if (g_pl.reload_choice && g_slot.l && g_slot.l->anim_state != 8) fpv_idle_left();
}
/* IdleState 0x17: fire the left weapon (LT: the controller's action 0x1b). An empty clip (not an
 * active detonator): a first dry fire (not the grenade weapon; not while reloading, nor during a single shot's state
 * 2), then the reload with rounds (not lowered either), else the dry fire again when nothing is left; with rounds: not
 * in states 1 / 2 / 8 (nor 7 for a weapon other than the grenade weapon); the loop sound due; SMG / RifleAuto StartFire
 * (1), a detonator with no cooldown Fire / ActiveFire, the others (the grenade weapon too: its type is Pistol) after
 * the cooldown: the grenade weapon's +0x3c2 = 1 and Fire (2). Then, with the player's +0x11d4 and a right weapon not
 * lowered, its idle. */
static void fpv_fire_left(void) {
    PW *w = g_slot.l;
    if (!w) return;
    GunLogic *g = &w->gl;
    int au = wt_auto(w);
    if (g->clip == 0 && !wpn_active_det(w)) {
        int st = w->anim_state;
        if (!w->dryfired && w != g_slot.g && st != 5 && (st != 2 || au)) {
            gl_stop_loop(w);
            fpv_play(w, "DryFire", "DryFireLeft", 4, 0x26, 3, 1);
            w->dryfired = 1;
            return;
        }
        int inv = inv_count(g->t.bullet_type);
        if (0 < inv && st != 8 && st != 5 && (st != 2 || au)) {
            fpv_reload_left(w);
            return;
        }
        if (0 < inv || st == 5 || (st == 2 && !au)) return;
        gl_stop_loop(w);
        fpv_play(w, "DryFire", "DryFireLeft", 4, 0x26, 3, 1);
        w->dryfired = 1;
        return;
    }
    int st = w->anim_state;
    if (st == 1 || st == 2 || (w != g_slot.g && st == 7) || st == 8) return;
    gl_want_loop(w);
    if (au) {
        w->x47d = 0;
        fpv_hand_action(0, "StartFire", 0x26, 1, 0);
        av_hand_action(0, "StartFire");
    } else if (0.0f < g->cooldown || g->t.type != WT_DETONATOR) {
        if (g->cooldown <= 0.0f) {
            if (w == g_slot.g)
                fpv_log("left weapon: Fire (the throw), clip %d, inventory %d", g->clip, inv_count(g->t.bullet_type));
            if (g_slot.g) g_slot.g->hidden = 1; /* the grenade weapon's +0x3c2, whatever the left weapon */
            fpv_hand_action(0, "Fire", 0x26, 2, 0);
            av_hand_action(0, "Fire");
            if (w == g_slot.g) av_grenade_fire(); /* the avatar's ActionsDEagle:GrenadeThrow */
        }
    } else if (!wpn_active_det(w)) {
        fpv_hand_action(0, "Fire", 0x26, 2, 0);
        av_hand_action(0, "Fire");
    } else {
        fpv_hand_action(0, "ActiveFire", 0x26, 9, 0);
        av_hand_action(0, "ActiveFire");
    }
    if (g_pl.reload_choice && g_slot.r && g_slot.r->anim_state != 8) fpv_idle_right();
}
/* an automatic weapon's StartFire ended: the hands' FireLeft (4) / FireRight with
 * no completion and the object's Fire, state 2 (the loop runs until the trigger is let go: 0xeb / 0xea) */
static void fpv_autofire(PW *w, int hand) {
    if (!vm_hands(w, hand ? "FireRight" : "FireLeft", hand ? vm_hand_mode() : 4, -1, BLEND)) return;
    vm_gun(w, "Fire", -1, BLEND);
    w->anim_state = 2;
}
/* the hand's EndFire, only once the weapon's +0x47d is set (the hands'
 * event cb34 -> 0xd2) */
static void fpv_endfire(int hand, int completion, int state) {
    PW *w = hand ? g_slot.r : g_slot.l;
    if (w && !w->x47d) return;
    fpv_hand_action(hand, "EndFire", completion, state, 0);
    av_msg(0x10); /* on the avatar */
}
/* IdleState 0xea / 0xeb: the right / left trigger is up this step (the player's update, bits 22 /
 * 24 clear): an automatic weapon in state 2 ends its fire (EndFire, completion 0x25 / 0x26, state 4); the others only
 * tell the third-person body (0x10 on +0x108: none in GERA). 0xeb then sets the arms' +0x3c4 = 0. */
static void fpv_trigger_up(int hand) {
    PW *w = hand ? g_slot.r : g_slot.l;
    if (w && w->anim_state == 2) {
        if (wt_auto(w))
            fpv_endfire(hand, hand ? 0x25 : 0x26, 4);
        else
            av_msg(0x10); /* the others: on the avatar */
    }
    if (!hand) g_arms_state = 0;
}
static void fpv_unported(int id) {
    if (id >= 0 && id < (int)sizeof(g_fpv.seen) && !g_fpv.seen[id]) {
        g_fpv.seen[id] = 1;
        fpv_log("message %#x in %s not ported (needs weapon / melee / damage systems)", (unsigned)id,
                FS_NAME[g_fpv.state]);
    }
}
/* IdleState 0x26: a left-hand request ended. No left weapon or the meat-shield states ->; then by the
 * left weapon's type (its WeaponTypeTuning ThisWeaponType; the player's grenade is WEAPON_TYPE_Pistol):
 *   SMG / RifleAuto: 0 / 7 state 0 and the idle; 1 (StartFire) the fire loop; 3 (dry fire) state 0, the dry
 *     fire again unless +0x47c, then the reload or the idle; 5 (reload) the refill and
 * as 4; 4 (EndFire) +0x47c cleared, the loop sound off, state 0 and the idle; Pistol: 3 as above; 5 the refill, then as
 * 2; 2 +0x47c cleared, then as 0 / 7; 0 / 7 the loop sound off unless the right trigger is held (the player's), state
 * 0; then the idle. (A RifleBolt left weapon has no case: nothing.) Detonator: 2 state 9
 * (active), the loop sound off, +0x47c cleared, the idle; 3 as above; 5 the loop sound off unless the right trigger is
 * held, +0x47c cleared, the refill, then state 0 and the idle; 0 / 7 / 9 state 0 and the idle. */
static void fpv_left_done(void) {
    PW *w = g_slot.l;
    if (pl_meat() || !w) {
        fpv_idle_left();
        return;
    }
    uint32_t ty = w->gl.t.type;
    if (ty == WT_SMG || ty == WT_RIFLEAUTO) {
        switch (w->anim_state) {
            case 0:
            case 7:
                w->anim_state = 0;
                fpv_idle_left();
                break;
            case 1: fpv_autofire(w, 0); break;
            case 3:
                w->anim_state = 0;
                if (!w->dryfired) fpv_play(w, "DryFire", "DryFireLeft", 4, 0x26, 3, 1);
                if (!fpv_reload_left(w)) fpv_idle_left();
                break;
            case 5:
                gl_refill(w);
                fpv_log("left refill: clip %d, inventory %d", w->gl.clip, inv_count(w->gl.t.bullet_type));
                /* fall through */
            case 4:
                w->dryfired = 0;
                gl_stop_loop(w);
                w->anim_state = 0;
                fpv_idle_left();
                break;
        }
    }
    if (ty == WT_PISTOL) {
        switch (w->anim_state) {
            case 3:
                w->anim_state = 0;
                if (!w->dryfired) fpv_play(w, "DryFire", "DryFireLeft", 4, 0x26, 3, 1);
                if (fpv_reload_left(w)) return;
                fpv_idle_left();
                return;
            case 5:
                gl_refill(w);
                if (w != g_slot.g)
                    fpv_log("left refill: clip %d, inventory %d", w->gl.clip, inv_count(w->gl.t.bullet_type));
                /* fall through */
            case 2:
                w->dryfired = 0;
                /* fall through */
            case 0:
            case 7:
                if (!g_fire_flag) gl_stop_loop(w);
                w->anim_state = 0;
                fpv_idle_left();
                return;
            default: return;
        }
    }
    if (ty == WT_DETONATOR) {
        switch (w->anim_state) {
            case 2:
                w->anim_state = 9;
                gl_stop_loop(w);
                w->dryfired = 0;
                fpv_idle_left();
                return;
            case 3:
                w->anim_state = 0;
                if (!w->dryfired) fpv_play(w, "DryFire", "DryFireLeft", 4, 0x26, 3, 1);
                if (!fpv_reload_left(w)) fpv_idle_left();
                return;
            case 5:
                if (!g_fire_flag) gl_stop_loop(w);
                w->dryfired = 0;
                gl_refill(w);
                /* fall through */
            case 0:
            case 7:
            case 9:
                w->anim_state = 0;
                fpv_idle_left();
                return;
        }
    }
}
/* IdleState 0x25: a right-hand request ended. First: a raised right weapon (7) with no grenade weapon in the
 * left hand fills it (not with +0x240 bits 28 / 10); a left weapon to raise (+0x440 bit 2): outside the
 * meat-shield states the right idle, the bit cleared, the right idle again. Then by the right
 * weapon's type:
 *   SMG / RifleAuto: 1 the fire loop; 3 state 0, the dry fire again unless +0x47c, the reload
 *     or the idle; 5, the refill, then as 4; 4 +0x47c cleared, the loop sound off, then as 0 / 7;
 *     0 / 7 state 0, the idle, then (no grenade weapon in the left hand, bits 28 / 10 clear);
 *   Pistol / RifleBolt: 3 as above; 5, the refill, then as 2; 2 the loop sound off unless the trigger is held,
 *     +0x47c cleared; 0 / 7 state 0, the idle (and the third-person 0x1c9), then as above;
 *   Detonator: 2 state 9, the loop sound off, +0x47c cleared, the idle; 3 as above; 5, the loop sound off
 * unless the trigger is held, +0x47c cleared, the refill, then as 0 / 7 / 9: state 0 and the idle. */
static void fpv_right_done(void) {
    PW *w = g_slot.r;
    if (!w) return;
    int bits = (g_ph.flags & (1u << 28 | 1u << 10)) != 0;
    if (w->anim_state == 7 && g_slot.l != g_slot.g && !bits) slot_fill_left();
    if (g_slot.l && g_slot.l->raise_pending) {
        if (!pl_meat()) {
            fpv_idle_right();
            fpv_raise_left(g_slot.l);
            g_slot.l->raise_pending = 0;
            fpv_idle_right();
        }
        if (g_slot.l) g_slot.l->raise_pending = 0;
    }
    uint32_t ty = w->gl.t.type;
    if (ty == WT_SMG || ty == WT_RIFLEAUTO) {
        switch (w->anim_state) {
            case 1: fpv_autofire(w, 1); break;
            case 3:
                w->anim_state = 0;
                if (!w->dryfired) fpv_play(w, "DryFire", "DryFireRight", vm_hand_mode(), 0x25, 3, 1);
                if (!fpv_reload_right(w)) fpv_idle_right();
                break;
            case 5:
                slot_fill_left();
                gl_refill(w);
                fpv_log("refill: clip %d, inventory %d", w->gl.clip, inv_count(w->gl.t.bullet_type));
                /* fall through */
            case 4:
                w->dryfired = 0;
                gl_stop_loop(w);
                /* fall through */
            case 0:
            case 7:
                w->anim_state = 0;
                fpv_idle_right();
                if (g_slot.l != g_slot.g && !bits) slot_fill_left();
                break;
        }
    }
    if (ty == WT_PISTOL || ty == WT_RIFLEBOLT) {
        switch (w->anim_state) {
            case 3:
                w->anim_state = 0;
                if (!w->dryfired) fpv_play(w, "DryFire", "DryFireRight", vm_hand_mode(), 0x25, 3, 1);
                if (!fpv_reload_right(w)) fpv_idle_right();
                break;
            case 5:
                slot_fill_left();
                gl_refill(w);
                fpv_log("refill: clip %d, inventory %d", w->gl.clip, inv_count(w->gl.t.bullet_type));
                /* fall through */
            case 2:
                if (!g_fire_flag) gl_stop_loop(w);
                w->dryfired = 0;
                /* fall through */
            case 0:
            case 7:
                w->anim_state = 0;
                fpv_idle_right();
                av_msg(0x1c9); /* on the avatar */
                if (g_slot.l != g_slot.g && !bits) slot_fill_left();
                break;
        }
    }
    if (ty == WT_DETONATOR) {
        switch (w->anim_state) {
            case 2:
                w->anim_state = 9;
                gl_stop_loop(w);
                w->dryfired = 0;
                fpv_idle_right();
                return;
            case 3:
                w->anim_state = 0;
                if (!w->dryfired) fpv_play(w, "DryFire", "DryFireRight", vm_hand_mode(), 0x25, 3, 1);
                if (!fpv_reload_right(w)) fpv_idle_right();
                break;
            case 5:
                slot_fill_left();
                if (!g_fire_flag) gl_stop_loop(w);
                w->dryfired = 0;
                gl_refill(w);
                /* fall through */
            case 0:
            case 7:
            case 9:
                w->anim_state = 0;
                fpv_idle_right();
                return;
        }
    }
}
/* IdleState 0x8c: the fidget timer. With a right weapon and no left one (the grenade weapon counts as none),
 * not an active detonator, the player not moving (+0x208) and not in state 18: chance += 0.05 (clamped to
 * [0, 1]); in state 0 a draw below the chance sets the fidget flag; a fidget plays the hands' IdleRight
 * with completion 0x25 (its script then takes the fidget branch). Every other way ends with the flag and the chance
 * cleared. Then the timer again. */
static void fpv_fidget(void) {
    PW *r = g_slot.r, *l = g_slot.l == g_slot.g ? NULL : g_slot.l;
    if (r) {
        int clear = 1;
        if (!l && !wpn_active_det(r) && !g_fpv.moving && !(g_ph.flags & (1u << 18))) {
            float c = r->fidget_chance + 0.05f;
            if (1.0f < c) c = 1.0f;
            if (c <= 0.0f) c = 0.0f;
            r->fidget_chance = c;
            r->fidget = 0;
            if (r->anim_state == 0) {
                float x = rand_float(0.0f, 1.0f);
                r->fidget = x < r->fidget_chance;
                fpv_log("fidget roll %.3f vs chance %.2f%s", x, r->fidget_chance, r->fidget ? ": fidget" : "");
            }
            if (!r->fidget)
                clear = 0;
            else
                vm_hands(r, "IdleRight", vm_hand_mode(), 0x25, BLEND);
        }
        if (clear) {
            r->fidget = 0;
            r->fidget_chance = 0.0f;
        }
    }
    fpv_timer(240.0f);
}
/* ---- the health telegrams in the script */
/* root 0x2e: in the meat-shield states (+0x240 bits 20 / 18) a type 0x20 hit becomes -1
 * (its result in the script's +0x230), then the eye's with health left (no eye) */
static void fpv_root_damage(DmgMsg *m) {
    if ((g_ph.flags & (1u << 20 | 1u << 18)) && m->type == 0x20) m->type = -1;
    (void)ph_damage(m);
    ph_hit_react(m);
    /* health left -> the avatar's */
    av_hit();
}
/* DeadState 0x26 (also its Enter without a right weapon): (+0x1140 and the hands' +0x3c2), the
 * death sound, the weapons' +0x3c2, then the hands' death animation by the last hit's sector (+0x1160:
 * 0 / 4 / 5 DeathBack, 1 / 6 / 7 DeathForward, 2 DeathRight, 3 DeathLeft, others DeathRight) with completion 0x22
 * (mode 3 with a drawn left weapon). GERA: when the animation does not play, 0x22 at once. */
static void dead_anim(void) {
    g_ph.cam_on = 1;
    g_ph.cam_pitch = g_ph.last_pitch * (float)M_PI / 180.0f; /* +0x1e8: the pitch at that moment */
    ph_death_sound();
    static const char *const N[8] = { "DeathBack", "DeathForward", "DeathRight",   "DeathLeft",
                                      "DeathBack", "DeathBack",    "DeathForward", "DeathForward" };
    const char *n = g_ph.sector >= 0 && g_ph.sector < 8 ? N[g_ph.sector] : "DeathRight";
    char ref[96];
    snprintf(ref, sizeof(ref), "ViewModel/%s/%s:%s", g_arms_folder, g_arms_folder, n);
    g_death_t = 0.0f;
    if (g_slot.r) g_slot.r->hidden = 1;
    if (g_slot.l) g_slot.l->hidden = 1;
    if (!vm_request_ref(&g_arms, ref, n, g_slot.l && g_slot.l->drawn ? 3 : 0, 0x22, BLEND)) {
        fpv_log("hands %s did not play: GERA sends 0x22 itself", n);
        fpv_msg(0x22);
    }
}
/* DeadState Enter, once (+0x38): without the blast flag a type 0x22 death plays the death sound and fades
 * white over 25 v-blanks, others flash white (3 / 15); with it a black fade over 5 v-blanks and the
 * 25 v-blank timer (0x8a) and the death sound. The flags: bit 21 set (no movement, aiming:; firing ends with the
 * script's state), bits 11 / 30 cleared; bit 28 set: bit 30 and; bit
 * 28 cleared. The zoom goes off (before bit 21). The meat-shield / electrocution parts (bits 21 / 29
 * before) are not ported; the eye is
 * deactivated after the lowering.
 * Both weapons' loop sounds stop and both lower: the right with the hands' LowerRight (mode 3 with
 * a drawn left weapon, else 0; completion 0x26), the left with LowerLeft (mode 4, completion 0x25), each with its gun's
 * Lower and state 8. Without a right weapon, at once (GERA: also when its lowering does not play). */
/* the screen fades (to a colour over n v-blanks, then held;: a flash, out / in) drawn by the host */
static void (*g_scr_fade)(uint32_t argb, float out_vb, float in_vb);
void eagl_chars_set_screen_fade(void (*fn)(uint32_t argb, float out_vb, float in_vb)) {
    g_scr_fade = fn;
}
static void scr_fade(uint32_t argb, float out_vb, float in_vb) {
    if (g_scr_fade) g_scr_fade(argb, out_vb, in_vb);
}
static void dead_enter(void) {
    if (g_ph.dead_on) return;
    g_ph.dead_on = 1;
    ms_dead(); /* the hostage is let go (0x41) */
    if (!g_ph.blast) {
        if (g_ph.death_type == 0x22) {
            ph_death_sound();
            fpv_log("screen fade: white over 25 v-blanks");
            scr_fade(0xffffffffu, 25.0f, 0.0f);
        } else {
            fpv_log("screen flash: white, 3 / 15");
            scr_fade(0xffffffffu, -3.0f, 15.0f);
        }
    } else {
        fpv_log("screen fade: black over 5 v-blanks, the 25 v-blank timer");
        scr_fade(0xff000000u, 5.0f, 0.0f);
        fpv_timer_msg(25.0f, 0x8a);
        ph_death_sound();
    }
    zoom_set(0);
    g_ph.flags |= 0x200000u;
    g_ph.flags &= ~(0x800u | 0x40000000u);
    if (g_ph.flags & 0x10000000u) {
        g_ph.flags |= 0x40000000u;
        fpv_log("screen fade: black over 60 v-blanks, the 80 v-blank timer");
        scr_fade(0xff000000u, 60.0f, 0.0f);
        fpv_timer_msg(80.0f, 0x8a);
    }
    g_ph.flags &= ~0x10000000u;
    /* the right and left weapons, each: its gun logic's loop sound stopped, then. The left one lowers too: LowerLeft,
     * mode 4, completion 0x25 (no
     * handler in DeadState or the root: dropped), state 8. results are not read. */
    int lowered = 0;
    if (g_slot.r) {
        gl_stop_loop(g_slot.r);
        lowered = fpv_play(g_slot.r, "Lower", "LowerRight", g_slot.l && g_slot.l->drawn ? 3 : 0, 0x26, 8, 1);
    }
    if (g_slot.l) {
        gl_stop_loop(g_slot.l);
        if (!fpv_play(g_slot.l, "Lower", "LowerLeft", 4, 0x25, 8, 1)) fpv_log("hands LowerLeft did not play");
    }
    /* with a multiplayer power-up object (+0x108; 0 in single player) its and, without
     * +0x1218; then always the eye's deactivation (only an active power plays its off
     * sound, deactivates and turns its overlay off; a field holding a character not ready yet stays on), before
     * */
    av_death(); /* the avatar's */
    eagl_eye_deactivate();
    if (lowered) return;
    if (g_slot.r) fpv_log("hands LowerRight did not play: GERA goes on with the death animation");
    dead_anim();
}
/* DeadState 0x22: once (+0x39) a fade to black over 60 v-blanks (a flash for type 0x22) and the
 * 80 v-blank timer -> 0x8a */
static int g_death_anim_end; /* (tests) set the step DeathBack's 0x22 arrives */
static void dead_fade(void) {
    g_death_anim_end = 1;
    if (!g_ph.dead_faded) {
        fpv_log("screen fade: black over 60 v-blanks, the 80 v-blank timer");
        /* fades to black; for 0x22 turns the
         * running (white) fade's target colour to black over 60 (GERA: a fade to black from where it is) */
        scr_fade(0xff000000u, 60.0f, 0.0f);
        fpv_timer_msg(80.0f, 0x8a);
    }
    g_ph.dead_faded = 1;
}
/* DeadState 0x8a / 0x1db: +0x39 cleared, the script's timers stopped, the eye's; in
 * single player (level info +0x23c not 4 / 5) the game's flags: the profile's difficulty 3 (One Life Mode) clears
 * currentLevel and goes back to the front end (the game's +4 bit 0); otherwise +0x10 bit 0 and
 * (the mission failed: the level restarts at its last save point). The multiplayer modes respawn
 * here and go back to IdleState. GERA: main.c takes it (eagl_chars_player_take_respawn):
 * one_life_over or level_restart. */
static void dead_over(void) {
    av_dead_over(); /* the avatar's */
    g_ph.dead_faded = 0;
    g_fpv.timer_on = 0;
    logf_(
        "player: DeadState over: the mission failed (the last save point, or One Life Mode's return to the front end)");
    g_ph.respawn = 1;
}
/* DeadState 0x2e: a blast hit (flags bit 0) fades to black over 5 v-blanks and sets the 25
 * v-blank timer -> 0x8a */
static void dead_hit(void) {
    if (g_fpv_arg && (g_fpv_arg->flags & 1)) {
        fpv_log("screen fade: black over 5 v-blanks, the 25 v-blank timer");
        scr_fade(0xff000000u, 5.0f, 0.0f);
        fpv_timer_msg(25.0f, 0x8a);
    }
}
/* ------------------------------------------------------------------ melee
 * The melee registry (0x50-byte records, key CRC("<entry><animset>")): the level's
 * MeleeMove objects (Damage, MaxReachDistance, SSDistanceTolerance, SSAngleTolerance, AdrenalineCost; every
 * campaign level has MeleeRight 12 / MeleeLeft 6) and the arms' RegisterAnims script (MeleeHands.aso: RegisterMeleeAnim
 * (entry, reaction, sweet spot, hand): MeleeRight / MeleeLeft, 1.0, 0 / 1). */
typedef struct {
    char name[16], reaction[16];
    uint32_t key;
    int animset, punch, damage;
    float reach, ss_dist, ss_ang;
    int adr;
    float sweet;
    uint32_t folder;
    int hand;
} MeleeRec;
static MeleeRec g_mrec[32];
static int g_nmrec;
/* the player's melee context (AIPlayer +0xca0): +4 the target, +0xc / +0x10 the hands' records, +0x24 / +0x28
 * their damage, +0x50 the hand last chosen */
/* +8 kind */
static struct {
    EaglAgent *target;
    int rec[2];
    float dmg[2];
    int hand;
    uint32_t frame;
    int kind;
} g_mc;
/* PlayerTuning PlayerMeleeRange (+0xd0), MeleeHitRecoveryTime (+0xdc) */
static float g_mel_range = 2.0f, g_mel_recovery = 0.5f;
static int g_mel_hand = 1;
/* MeleeCombatState: +0x94 a grab may follow (0x8a clears it 6 v-blanks into the punch), +0x95 ready, +0x8c the
 * meat-shield neck snap; root +0x11c the request */
static struct {
    uint8_t can_grab, ready, x8c;
    int req;
    int post23;
} g_mcs = { 1, 1, 0, 0, 0 };
static struct {
    float t30, b38, b3c, b48, c40, c44;
    PW *keep_r, *keep_l;
    uint8_t keep, x90;
    float shield, shield_max;
    /* PlayerTuning PlayerMeatshieldRange, DamageToMeatshieldModifier, ArmorPickupWhileMeat */
    float range, dmg_mod;
    int armor_pickup;
    int arms_cond; /* the arms' +0x3c8 */
} g_ms = { .range = 3.0f, .dmg_mod = 0.6f };
static uint8_t g_ms_enabled = 1;
static uint8_t g_pl_x11d2;       /* player +0x11d2 */
static uint8_t g_pl_punching;    /* player +0x11d0 */
static struct {
    float total, t, dur;
    int on;
} g_mturn;                 /* player: the turn to the target */
static float g_mel_yaw;    /* (the camera's yaw as last passed in) */
static double g_arms_lock; /* the arms' */
static double melee_clock(void) {
    return g_ph.clock;
}

static MeleeRec *mrec_get(const char *name, int animset) { /* (sorted insert in the original) */
    char k[48];
    snprintf(k, sizeof(k), "%s%d", name, animset);
    uint32_t key = eagl_crc32(k);
    for (int i = 0; i < g_nmrec; i++)
        if (g_mrec[i].key == key) return &g_mrec[i];
    if (g_nmrec >= 32) return NULL;
    MeleeRec *r = &g_mrec[g_nmrec++];
    memset(r, 0, sizeof(*r));
    snprintf(r->name, sizeof(r->name), "%s", name);
    r->key = key;
    return r;
}
static void melee_register(const char *entry, const char *reaction, float sweet, int hand, const char *folder) {
    MeleeRec *r = mrec_get(entry, 0);
    if (!r) return;
    snprintf(r->reaction, sizeof(r->reaction), "%s", reaction ? reaction : "");
    r->sweet = sweet;
    r->hand = hand;
    r->folder = eagl_crc32(folder ? folder : "");
    fpv_log("RegisterMeleeAnim(%s, %s, %.2f, %d) from %s", entry, r->reaction, sweet, hand, folder ? folder : "?");
}
static void melee_level(void) { /* the MeleeMove objects */
    g_nmrec = 0;
    memset(&g_mc, 0, sizeof(g_mc));
    g_mel_hand = 1;
    g_mcs.can_grab = g_mcs.ready = 1;
    g_mcs.x8c = 0;
    g_mturn.on = 0;
    g_arms_lock = 0;
    const BpdObject *tu = bpd_find(g_bpd, "PlayerTuning", NULL);
    if (tu) {
        g_mel_range = bpd_get_float(g_bpd, tu, "PlayerMeleeRange", 2.0f);
        g_mel_recovery = bpd_get_float(g_bpd, tu, "MeleeHitRecoveryTime", 0.5f);
    }
    memset(&g_ms, 0, sizeof(g_ms));
    g_mc.kind = 0;
    g_pl_x11d2 = 0;
    g_ms.range = tu ? bpd_get_float(g_bpd, tu, "PlayerMeatshieldRange", 3.0f) : 3.0f;        /* +0xd8 */
    g_ms.dmg_mod = tu ? bpd_get_float(g_bpd, tu, "DamageToMeatshieldModifier", 0.6f) : 0.6f; /* +0xc4 */
    g_ms.armor_pickup = tu ? bpd_get_int(g_bpd, tu, "ArmorPickupWhileMeat", 0) : 0;
    for (uint32_t i = 0; i < g_bpd->nobj; i++) {
        const BpdObject *o = &g_bpd->obj[i];
        if (strcmp(o->cls, "MeleeMove")) continue;
        if (bpd_get_int(g_bpd, o, "MP", 0)) continue; /* single player: the multiplayer moves are skipped */
        const char *e = bpd_str(o, "AnimEntryPoint");
        MeleeRec *r = mrec_get(e ? e : "", bpd_get_int(g_bpd, o, "MeleeAttackAnimSet", 0));
        if (!r) continue;
        r->animset = bpd_get_int(g_bpd, o, "MeleeAttackAnimSet", 0);
        r->punch = bpd_get_int(g_bpd, o, "PunchType", 0);
        r->damage = bpd_get_int(g_bpd, o, "Damage", 0);
        r->reach = bpd_get_float(g_bpd, o, "MaxReachDistance", 0);
        r->ss_dist = bpd_get_float(g_bpd, o, "SSDistanceTolerance", 0);
        r->ss_ang = (float)bpd_get_int(g_bpd, o, "SSAngleTolerance", 0) * 0.017453f;
        r->adr = bpd_get_int(g_bpd, o, "AdrenalineCost", 0);
        logf_("melee: MeleeMove %s: damage %d, reach %.2f, sweet-spot tolerance %.2f m / %.0f deg", r->name, r->damage,
              r->reach, r->ss_dist, r->ss_ang * 57.29578f);
    }
}
/* a record of the hand at random, its reaction and damage */
static void melee_pick(int hand) {
    int c[32], n = 0;
    for (int i = 0; i < g_nmrec; i++)
        if (g_mrec[i].hand == hand) c[n++] = i;
    g_mc.hand = hand;
    if (!n) {
        g_mc.rec[hand] = -1;
        g_mc.dmg[hand] = 0;
        return;
    }
    int64_t r = (g_rand ? g_rand(g_randctx) : 0) & 0x7fffffff;
    int k = (int)((r * n) >> 31);
    g_mc.rec[hand] = c[k];
    g_mc.dmg[hand] = (float)g_mrec[c[k]].damage;
}
static const MeleeRec *melee_rec(int hand) {
    int i = g_mc.rec[hand & 1];
    return i >= 0 && i < g_nmrec ? &g_mrec[i] : NULL;
}
static Soldier *sol_by_agent(const EaglAgent *a) {
    for (int i = 0; a && i < g_nsol; i++)
        if (g_sol[i].ag == a) return &g_sol[i];
    return NULL;
}
/* the sweet spot: within MaxReachDistance; inside the sweet spot 1, else 1 - |sweet - d| / tolerance
 * (none past the tolerance); then the angle between the player's facing and the target (acos, up to SSAngleTolerance):
 * (1 - angle / tolerance) x that x 100, truncated */
static int melee_sweet(int hand) {
    const MeleeRec *r = melee_rec(hand);
    EaglAgent *t = g_mc.target;
    if (!t || !r) return 0;
    float d[3] = { t->pos[0] - g_pl_ag.pos[0], t->pos[1] - g_pl_ag.pos[1], t->pos[2] - g_pl_ag.pos[2] };
    float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (l > r->reach) return 0;
    float f;
    if (l < r->sweet)
        f = 1.0f;
    else {
        float x = fabsf(r->sweet - l);
        if (x > r->ss_dist) return 0;
        f = 1.0f - x / r->ss_dist;
    }
    if (l != 0.0f) {
        d[0] /= l;
        d[1] /= l;
        d[2] /= l;
    }
    float dot = g_pl_ag.fwd[0] * d[0] + g_pl_ag.fwd[1] * d[1] + g_pl_ag.fwd[2] * d[2];
    if (dot > 1.0f)
        dot = 1.0f;
    else if (dot < 0.0f)
        dot = 0.0f;
    float a = acosf(dot);
    if (a > r->ss_ang) return 0;
    return (int)((1.0f - fabsf(a) / r->ss_ang) * f * 100.0f);
}
/* the target's side facing the player: 0 front (its facing . (it - player) <= -0.3), 2 back (>= 0.3), else 1
 * right / 3 left */
static int melee_side(const Soldier *t) {
    float f[3] = { t->M[4], t->M[5], t->M[6] };
    float d[3] = { t->pos[0] - g_pl_ag.pos[0], t->pos[1] - g_pl_ag.pos[1], t->pos[2] - g_pl_ag.pos[2] };
    float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (l != 0.0f) {
        d[0] /= l;
        d[1] /= l;
        d[2] /= l;
    }
    float dot = f[0] * d[0] + f[1] * d[1] + f[2] * d[2];
    if (dot <= -0.3f) return 0;
    if (dot < 0.3f) return d[1] * f[0] - f[1] * d[0] <= 0.0f ? 3 : 1;
    return 2;
}
/* the reaction: from the side or the back JabbedLeft / JabbedRight / JabbedBack, else the record's
 * reaction (types 0 / 1 append nothing; 4..9 append B / E / R / L / SpecialPunchReactionAppendedChar: none in single
 * player) */
static const char *melee_reaction(const Soldier *t, int type) {
    static const char *const J[4] = { NULL, "JabbedRight", "JabbedBack", "JabbedLeft" };
    int sd = melee_side(t);
    if (sd) return J[sd];
    const MeleeRec *r = melee_rec(type);
    return r ? r->reaction : "";
}
/* AIPlayer, every fourth step: the melee target. A new one after none: the original picks the
 * hands' records (with arms). Targets with the archetype's IsMelee (the bosses) set the context's lock flags (+0x4c),
 * read only by the unused. */
static void melee_target_step(void) {
    if (!g_vm_ok || !g_pl_ag_on || (g_mc.frame++ & 3)) return;
    if (g_mc.kind) return; /* (held while the context's kind is set) */
    EaglAgent *c = eagl_percept_melee_query(&g_pl_ag, g_mel_range, 45.0f * 2.0f);
    if (c) {
        if (!g_mc.target) {
            melee_pick(0);
            melee_pick(1);
        }
        if (c != g_mc.target) {
            Soldier *s = sol_by_agent(c);
            fpv_log("melee target: %s", s ? ((const BpdObject *)s->npc)->name : c->name ? c->name : "?");
        }
        g_mc.target = c;
    } else {
        if (g_mc.target) fpv_log("melee target: none");
        g_mc.target = NULL;
    }
}
/* MeleeCombatState Enter for 0x33 / 0x34: the punch */
static int melee_mode(int hand) {
    PW *R = g_slot.r, *L = g_slot.l;
    int m = hand == 1 ? 4 : 3;
    if (hand == 0 && R) {
        if (!L || L == g_slot.g) return 0;
    }
    if (R && L && R->gl.t.type == L->gl.t.type) return 0;
    return m;
}
static void melee_punch(void) {
    g_mel_hand = g_mel_hand != 1;
    int hand = g_mel_hand;
    if (g_slot.g) g_slot.g->hidden = 1; /* player +0x260 +0x3c2 */
    /* the punch sphere: at the right weapon (else the arms), radius 0.5, inner 1, damage
     * 8, type 0x19, +0x44: only objects whose definition has DestroyByMelee */
    {
        EaglExplosion e;
        memset(&e, 0, sizeof(e));
        const float *p = g_slot.r ? g_slot.r->v.pos : g_arms.pos;
        memcpy(e.center, p, 12);
        e.radius = 0.5f;
        e.inner = 1.0f;
        e.one = 1.0f;
        e.damage = 8.0f;
        e.veh_mult = 1.0f;
        e.type = 0x19;
        e.owner = OWNER_PLAYER;
        e.no_light = 1;
        e.x3d = 1;
        th_explode(NULL, &e); /* (the mechanics: eagl_script_explosion_objects) */
    }
    int mode = melee_mode(hand);
    PW *W = hand == 0 ? g_slot.r : g_slot.l;
    const char *folder = W ? W->def->folder : g_slot.r ? g_slot.r->def->folder : g_arms_folder;
    const MeleeRec *r = melee_rec(hand);
    char ch = 0;
    EaglAgent *t = g_mc.target;
    /* no target 'M' (miss); with one, the target archetype's PercentageBlock / Evade / Counter ('B' / 'E' /
     * 'C': all 0 in the campaign, not ported) and 0; the hand's record chosen again */
    if (!t) ch = 'M';
    melee_pick(hand);
    char entry[48], ref[160];
    snprintf(entry, sizeof(entry), "%s%s", r ? r->name : (hand ? "MeleeLeft" : "MeleeRight"), ch ? "M" : "");
    snprintf(ref, sizeof(ref), "ViewModel/%s/%sMelee:%s", folder, folder, entry);
    /* player +0x540 = 1 (no reader), the arms play it with completion 0x23 */
    if (!vm_request_ref(&g_arms, ref, entry, mode, 0x23, BLEND)) {
        fpv_log("melee: %s did not play: GERA ends the punch itself (0x23)", ref);
        g_mcs.post23 = 1;
    }
    /* the avatar's "<class>Melee:<entry>" */
    av_punch(entry);
    fpv_log("melee: punch %s (hand %d, mode %d), target %s", ref, hand, mode,
            t ? (sol_by_agent(t) ? ((const BpdObject *)sol_by_agent(t)->npc)->name : "?") : "none");
    Soldier *ts = sol_by_agent(t);
    /* the turn to the target over 26 x 0.5 v-blanks (+0x1170) */
    if (t && ts && 0.0f < ts->health) {
        float e[3] = { g_cam_feet[0], g_cam_feet[1], g_cam_feet[2] }; /* (the camera; its yaw is what is turned) */
        float dx = t->pos[0] - e[0], dy = t->pos[1] - e[1];
        float want = atan2f(-dx, dy) * 57.29578f, a = want - g_mel_yaw;
        while (a > 180.0f) a -= 360.0f;
        while (a < -180.0f) a += 360.0f;
        g_mturn.total = a;
        g_mturn.t = 0;
        g_mturn.dur = 26.0f * 0.5f;
        g_mturn.on = 1;
        g_ph.flags |= 0x800u;
    }
    fpv_timer_msg(6.0f, 0x8a); /* 0x40c00000, message */
    g_mcs.can_grab = 1;
    g_mcs.ready = 0;
    /* the arms' type: an attack */
    if (g_arms_type) eagl_stats_weapon(0, g_arms_type, 0);
}
static void melee_enter(void) {
    if (!g_mcs.ready) return;
    g_mcs.x8c = 0;
    g_pl_punching = 1;
    PW *H[2] = { g_slot.r, g_slot.l }; /* a reload's taken rounds go back */
    for (int k = 0; k < 2; k++)
        if (H[k] && H[k]->gl.loaded) {
            inv_add(H[k]->gl.t.bullet_type, H[k]->gl.loaded, H[k]->gl.t.max_ammo, 0);
            gl_set_clip(H[k], H[k]->gl.clip, 0);
        }
    int req = g_mcs.req;
    if (req == 0x44)
        fpv_log("melee: request 0x44 (HitByBullet) not reached");
    else if (req == 0x43)
        ms_release_anim("ReleaseSuffocated");
    else if (req == 0x1e)
        ms_release_anim("ReleaseLeft");
    else if (req == 0x45 || req == 0x46) {
        ms_release_anim("MeatshieldDeath");
        eagl_stats_add(0, ST_HOSTAGE); /* end */
    } else if (!(g_ph.flags & (1u << 18 | 1u << 19))) {
        if (req == 0x33 || req == 0x34) melee_punch();
        /* the grab, the arms' reference */
        else if (req == 0x35) {
            /* (a target whose NPCMutator's says so, OddJob and Dr. No, gets the miss as an ungrabbable
             * one) */
            Soldier *gt = sol_by_agent(g_mc.target);
            if (ms_grabbable() && !(gt && gt->mut.type && mut_no_grab(gt))) {
                const char *e = ms_grab();
                /* the folder is taken before the original empties the slot (after it, always the bare hands'
                 * MeleeHandsMeatshield) */
                if (!ms_arms_in(g_ms_grab_folder, e, 0, 0x23)) g_mcs.post23 = 1;
                g_ms.keep_l = NULL; /* (the left hand is not given back) */
                ms_restore();
            } else {
                fpv_log("melee: grab: the target cannot be grabbed (grapple: not in single player)");
                g_mcs.post23 = 1;
            }
        } else
            fpv_log("melee: request %#x outside the meat shield", (unsigned)req);
    } else if ((g_ph.flags & (1u << 18)) && !(g_ph.flags & (1u << 21)) && req == 0x3b) {
        g_ms.x90 = 1; /* the neck snap: 26 / 3 v-blanks, then 0x8e */
        g_ph.flags |= 0x200000u;
        fpv_timer_msg(26.0f / 3.0f, 0x8e);
        ms_pitch_blend(0.0f, 26.0f / 3.0f);
        eagl_stats_add(0, ST_MELEETHROW);
    }
    if (g_mcs.post23) {
        g_mcs.post23 = 0;
        fpv_msg(0x23);
    }
}
static void melee_exit(void) {
    g_mcs.can_grab = 1;
    g_mcs.ready = 1;
    g_pl_punching = 0;
    g_pl_x11d2 = 0;
    if (g_ms.keep && !(g_ph.flags & (1u << 19))) ms_restore();
    if (g_mcs.x8c) {
        g_mcs.x8c = 0;
        ms_release();
    }
    g_fpv.timer_on = 0;
    g_ph.flags &= ~0x800u;
}
/* ------------------------------------------------------------------ the player's meat shield.
 * The melee context (AIPlayer +0xca0): +4 the target (g_mc.target, held while +8 is set
 * returns early), +8 the kind (3 meat shield, 2 grapple: single player never grapples), +0x30 the approach timer,
 * +0x38 / +0x3c the pitch blend, +0x48 its pitch, +0x40 / +0x44 the approach offsets. MeleeCombatState +0x74 / +0x78
 * the weapons kept, +0x88 kept, +0x90 the neck snap's press. The player: +0x4a0 / +0x49c the shield and its maximum,
 * +0xe8 the adrenaline, +0x240 bit 18 meat shield, 21 busy, 25 a use. */
static void fpv_msg_from(EaglAgent *src, int id) {
    EaglAgent *o = g_fpv_src;
    g_fpv_src = src;
    fpv_msg(id);
    g_fpv_src = o;
}
static float ms_tf(const Soldier *t, const char *f, float d) {
    return t && t->arch ? bpd_get_float(g_bpd, t->arch, f, d) : d;
}
static void ms_send_target(int id) { /* to the context's target */
    Soldier *t = sol_by_agent(g_mc.target);
    if (t && t->sm) {
        EaglNpcMsg m = { id, &g_pl_ag, 0, NULL };
        eagl_npcsm_send(t->sm, &m);
    }
}
/* the target may be grabbed: stunned (AI +0x2fcc 6), IsPlayerMeatshieldable, within
 * PlayerMeatshieldRange and, past 0.9, seen from the player's aim to its JO_thoracic */
static int ms_grabbable(void) {
    Soldier *t = sol_by_agent(g_mc.target);
    if (!t || !t->sm || t->sm->mstate != 6) return 0;
    if (!t->arch || !bpd_get_int(g_bpd, t->arch, "IsPlayerMeatshieldable", 0)) return 0;
    float d[3] = { t->pos[0] - g_pl_ag.pos[0], t->pos[1] - g_pl_ag.pos[1], t->pos[2] - g_pl_ag.pos[2] };
    float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (l > g_ms.range) return 0;
    /* past 0.9 m (not in game mode 4): with the AIPlayer's owner (+0xd68) and its aim object (the player's +0x10e0 ->
     * the camera's): a layer-4 ray from the aim object's world position lowered by 1.0 to the
     * target's JO_thoracic (its pose x its world matrix), with the aim collector (the closest hit; a
     * character's body refined by its boxes along the ray x 8, as the bullets'); visible when that hit's owner is the
     * target */
    if (0.9f < l && g_aim_on) return ms_sees_thoracic(t);
    return 1;
}
static int ms_sees_thoracic(const Soldier *t) {
    const CharType *c = &g_ct[t->ct];
    int j = t->Wm ? eagl_skel_find(&c->skel, "JO_thoracic") : -1;
    if (j < 0) return 1; /* (no pose yet: GERA lets the grab through) */
    float J[16];
    mat4_mul(t->Wm[j], t->M, J);
    float a[3] = { g_aim_eye[0], g_aim_eye[1], g_aim_eye[2] - 1.0f }, b[3] = { J[12], J[13], J[14] };
    float best = 8.0f, f, n[3];
    const Soldier *hit = NULL;
    if (g_wray && g_wray(g_wray_ctx, a, b, 4, &f, n) && f < best) best = f;
    for (int i = 0; i < g_nsol; i++) {
        const Soldier *o = &g_sol[i];
        if (!coll_filter(4, o->body_layer) || !o->Wm || !g_ct[o->ct].nbox || o->ragdoll) continue;
        const float *cp = o->cap; /* the capsule body, unrotated ((0, 0, 1.25) .. 0) */
        float fc;
        if (!hk_ray_capsule_world(a, b, cp, 1.25f, 0.0f, 0.75f, &fc, NULL) || !(fc < (best < 1.0f ? best : 1.0f)))
            continue;
        float e[3] = { a[0] + 8.0f * (b[0] - a[0]), a[1] + 8.0f * (b[1] - a[1]), a[2] + 8.0f * (b[2] - a[2]) };
        float fb;
        int bx;
        if (!npc_ray_boxes(o, a, e, &fb, &bx, n)) continue;
        fb *= 8.0f;
        if (fb < best) {
            best = fb;
            hit = o;
        }
    }
    /* the ParticleAreas' phantoms (no owner: not the target) */
    if (g_area_ray && coll_filter(4, 51)) {
        float fa;
        int k = g_area_ray(g_area_ctx, a, b, &fa);
        if (k >= 0 && fa < best) {
            best = fa;
            hit = NULL;
        }
    }
    return hit == t;
}
/* grabbed from the front: the target's forward . (target - player) <= 0 */
static int ms_front(const Soldier *t) {
    float d[3] = { t->pos[0] - g_pl_ag.pos[0], t->pos[1] - g_pl_ag.pos[1], t->pos[2] - g_pl_ag.pos[2] };
    float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (l != 0.0f)
        for (int k = 0; k < 3; k++) d[k] /= l;
    return t->M[4] * d[0] + t->M[5] * d[1] + t->M[6] * d[2] <= 0.0f;
}
static const char *ms_folder(void) {
    return g_slot.r ? g_slot.r->def->folder : g_arms_folder;
}
/* the grab's folder: the original takes the right weapon (the arms, without one) after the drops and
 * before the weapons leave the slots, and the original builds "<its +0x3a2>Meatshield:Grab" from it */
/* with a built reference */
static int ms_arms_in(const char *f, const char *entry, int mode, int completion) {
    char ref[160];
    snprintf(ref, sizeof(ref), "ViewModel/%s/%sMeatshield:%s", f, f, entry);
    if (vm_request_ref(&g_arms, ref, entry, mode, completion, BLEND)) {
        fpv_log("meat shield: %s", ref);
        return 1;
    }
    fpv_log("meat shield: %s did not play", ref);
    return 0;
}
/* "<folder>Meatshield:<entry>" */
static int ms_arms(const char *entry, int mode, int completion) {
    return ms_arms_in(ms_folder(), entry, mode, completion);
}
static void ms_pitch_blend(float to, float vb) {
    g_ms.b48 = to;
    g_ms.b38 = vb;
    g_ms.b3c = vb;
}
/* / the grab's: kept, out of the slots */
static void ms_keep(void) {
    g_ms.keep = 1;
    g_ms.keep_r = g_slot.r;
    g_ms.keep_l = g_slot.l;
    if (g_slot.r) {
        g_slot.r->enabled = 0;
        g_slot.r->drawn = 0;
        g_slot.r = NULL;
    }
    if (g_slot.l) {
        g_slot.l->enabled = 0;
        g_slot.l->drawn = 0;
        g_slot.l = NULL;
    }
}
static void ms_restore(void) {
    g_ms.keep = 0;
    if (g_ms.keep_r) {
        slot_equip_right(g_ms.keep_r);
        g_ms.keep_r->hidden = 0;
    }
    if (g_ms.keep_l) {
        slot_equip_left(g_ms.keep_l);
        g_ms.keep_l->hidden = 0;
    }
    g_ms.keep_r = g_ms.keep_l = NULL;
}
static void ms_cond_clear(void) {
    g_ms.arms_cond = 0;
    if (g_slot.r) {
        g_slot.r->cond = 0;
        g_slot.r->hidden = 0;
    }
    /* context +8 (+0xc: the right hand's record) */
    g_mc.kind = 0;
    slot_fill_left();
}
static void ms_release(void) {
    g_ph.flags &= ~(0xfu << 18);
    g_ms.shield = g_ms.shield_max = 0.0f;
    ms_cond_clear();
}
/* the shield: a value sets both; a negative one takes min(shield, -v x DamageToMeatshieldModifier) */
static void ms_shield(float v) {
    if (0.0f <= v) {
        g_ms.shield = g_ms.shield_max = v;
        return;
    }
    float d = -v * g_ms.dmg_mod;
    if (g_ms.shield < d) d = g_ms.shield;
    g_ms.shield -= d;
    if (g_ms.shield == 0.0f) g_ms.shield = g_ms.shield_max = 0.0f;
}
/* (the grab, the target grabbable): the zoom off; a two-handed right weapon is
 * dropped for the holstered one, else a left weapon is dropped (+0x11d2); the weapons' condition 1; the
 * grab's reference (Grab, GrabForward from the front) and the hostage's 0x3f {1, front}; the weapons kept; the
 * context: kind 3, offsets (0.6 / -0.75 in front of it, 0), the pitch blend to 0 over 26 x 25 / 26, the approach 26;
 * bits 18 / 21; the shield ArmorIncreaseWhileMeatshielded x health fraction x 100, its maximum x 100; the turn to it
 * over 13 v-blanks. Returns the entry to play. */
static const char *ms_grab(void) {
    Soldier *t = sol_by_agent(g_mc.target);
    g_ms.x90 = 0;
    zoom_set(0);
    if (g_slot.r && g_slot.r->gl.t.two_handed) {
        g_pl_x11d2 = 1;
        pw_drop_right_empty();
    }
    else if (g_slot.l) {
        g_pl_x11d2 = 1;
        pw_drop_left_empty();
    }
    if (g_slot.r && g_slot.r->gl.t.two_handed) pw_drop_right_empty();
    if (g_slot.r) g_slot.r->cond = 1;
    g_ms.arms_cond = 1;
    int front = ms_front(t);
    const char *entry = front ? "GrabForward" : "Grab";
    EaglNpcMsGrab gm = { 1, (uint8_t)front };
    if (t->sm) {
        EaglNpcMsg m = { NPCSM_MS_GRAB, &g_pl_ag, 0, &gm };
        eagl_npcsm_send(t->sm, &m);
    }
    g_ms_grab_folder = ms_folder(); /* before */
    ms_keep();
    g_mcs.can_grab = g_mcs.ready = 0;
    g_mc.kind = 3;
    g_ms.c40 = front ? -0.75f : 0.6f;
    g_ms.c44 = 0.0f;
    g_ms.b48 = 0.0f;
    g_ms.b38 = 25.0f;
    g_ms.b3c = 26.0f;
    g_ms.t30 = 26.0f;
    g_ph.flags |= 0x240000u;
    /* the target's AI (its health +0xd60 over its maximum
     * +0xd64, divided on the x87, stored as a float) x the archetype's ArmorIncreaseWhileMeatshielded x 100 */
    float ai = ms_tf(t, "ArmorIncreaseWhileMeatshielded", 0.0f),
          hmax = t->ag && t->ag->hp_max > 0.0f ? t->ag->hp_max : 1.0f;
    float hfrac = (float)((double)(t->ag ? t->ag->hp : t->health) / (double)hmax);
    ms_shield(ai * hfrac * 100.0f);
    g_ms.shield_max = ai * 100.0f;
    /* the turn (13 v-blanks) */
    if (0.0f < t->health) {
        float dx = t->pos[0] - g_cam_feet[0], dy = t->pos[1] - g_cam_feet[1];
        float a = atan2f(-dx, dy) * 57.29578f - g_mel_yaw;
        while (a > 180.0f) a -= 360.0f;
        while (a < -180.0f) a += 360.0f;
        g_mturn.total = a;
        g_mturn.t = 0;
        g_mturn.dur = 13.0f;
        g_mturn.on = 1;
    }
    /* the grab's (kind 1) last step on every path, the turn or not */
    pl_weapon_event(0x22, "hostage taken");
    logf_("player: meat shield: %s grabbed from the %s, shield %.1f / %.1f", sol_name(t), front ? "front" : "back",
          g_ms.shield, g_ms.shield_max);
    return entry;
}
/* the release animations (bit 21, +0x540 = 1 (no reader), x8c: the exit releases) */
static void ms_release_anim(const char *entry) {
    g_ph.flags |= 0x200000u;
    if (!ms_arms(entry, 0, 0x23)) g_mcs.post23 = 1;
    g_mcs.x8c = 1;
}
/* the cross button (0xd3 path, alive): 1 when the meat shield takes the press */
int eagl_chars_meat_use(void) {
    if (!g_vm_ok || !g_fpv.have_player || !(0.0f < g_pl_ag.hp)) return 0;
    if (!ms_grabbable()) {
        if (!(g_ph.flags & (1u << 20 | 1u << 19)) && !pl_meat()) return 0;
        g_ph.flags |= 0x2000000u;
        fpv_msg(0x3b);
        return 1;
    }
    if (!(g_ph.flags & 1u) && !(g_ph.flags & (1u << 18)) && !(g_ph.flags & (1u << 28 | 1u << 10 | 1u << 21)) &&
        g_ms_enabled)
        fpv_msg(0x35);
    return 1;
}
/* IdleState 0x44: the shield took a hit: the right weapon's MeatHit, mode 4, completion 0x26; the hostage
 * 0x44 */
static void ms_hit(void) {
    ms_arms("MeatHit", 4, 0x26);
    ms_send_target(NPCSM_MS_HIT);
}
/* the player update's meat-shield parts, each step before the physics (vb the step in v-blanks; eye the camera's world
 * position, the player's translation; pitch in degrees):
 *  -, while the context's approach timer (+0x30) is above 0 and its kind is set: the timer counts
 *    down; f = 0 at 0, else min(1, 1 - timer / 26); the point behind (or in front of) the target (its position - its
 *    forward x +0x40 - its right x +0x44); the player matrix's xy = the camera's xy + (point - camera xy) x f (its z
 *    the camera's: the physics overwrites it from the proxy, so GERA leaves it out), replacing the stick's move of the
 *    step (ran before, from the controllers); the target's z = zt + (its z - zt) x f with zt = camera
 *    z - 1.72 (behind) / - 1.72 - 0.1 (in front), placed there with +0x281 cleared;
 *  - the physics then moves the proxy by the matrix's xy - the last position, divided by the step's time
 *    while the timer is still above 0 and the kind set, so the player reaches the point in one step,
 *    colliding; on the step the timer ends it is taken as a speed (not divided);
 *  - the pitch blend (returned, degrees), the pitch limit (degrees), the adrenaline drain. */
float eagl_chars_meat_step(float vb, const float eye[3], float pitch, float *pitch_lim, EaglMeatMove *mv) {
    *pitch_lim = (g_ms.b38 <= 0.0f && (g_ph.flags & (1u << 20 | 1u << 18 | 1u << 19))) ? 0.304f * 57.29578f
                                                                                       : 1.5607964f * 57.29578f;
    mv->on = 0;
    float dp = 0.0f;
    if (0.0f < g_ms.t30 && g_mc.kind) {
        Soldier *t = sol_by_agent(g_mc.target);
        /* (no target, the kind cleared) */
        if (!t)
            g_mc.kind = 0;
        else {
            g_ms.t30 -= vb;
            if (g_ms.t30 <= 0.0f) g_ms.t30 = 0.0f;
            float f = 0.0f;
            if (g_ms.t30 != 0.0f) {
                f = 1.0f - g_ms.t30 * (1.0f / 26.0f);
                if (f > 1.0f) f = 1.0f;
            }
            for (int k = 0; k < 2; k++) {
                float want = t->pos[k] - t->M[4 + k] * g_ms.c40 - t->M[k] * g_ms.c44;
                mv->xy[k] = eye[k] + (want - eye[k]) * f;
            }
            mv->on = 1;
            mv->divide = 0.0f < g_ms.t30 && g_mc.kind;
            float zt = ms_front(t) ? eye[2] + (-1.72f - 0.1f) : eye[2] - 1.72f;
            t->pos[2] = zt + (t->pos[2] - zt) * f;
            if (t->px) hkp_set_position(t->px, t->pos);
            t->z_anim = 1;                              /* +0x281 = 0 */
        }
    }
    if (0.0f < g_ms.b38) {
        float f = g_ms.b38 != 0.0f ? (g_ms.b3c - g_ms.b38) / g_ms.b3c : 0.0f;
        if (f > 1.0f) f = 1.0f;
        dp = (g_ms.b48 * 57.29578f - pitch) * f;
        g_ms.b38 -= vb;
    }
    /* in the meat-shield states, not busy: the adrenaline drains by AdrenalineDrainWhileMeatshielded per
     * second; empty, the hostage is let go (0x1e: ReleaseLeft) */
    if (pl_meat() && !(g_ph.flags & (1u << 21)) && g_mc.target) {
        float dr = ms_tf(sol_by_agent(g_mc.target), "AdrenalineDrainWhileMeatshielded", 0.0f);
        g_pl_adr -= vb * (1.0f / 59.94f) * dr;
        if (g_pl_adr < 0.0f) g_pl_adr = 0.0f;
        if (g_pl_adr == 0.0f) fpv_msg(0x1e);
    }
    return dp;
}
/* the meat-shield rates (the movement, the turn) of the hostage's archetype */
static int ms_rates(float *mv, float *lk) {
    if (!(g_ph.flags & (1u << 20 | 1u << 18 | 1u << 19)) || !g_mc.target) return 0;
    Soldier *t = sol_by_agent(g_mc.target);
    *mv *= ms_tf(t, "MovementRateWhileMeatshielded", 1.0f);
    *lk *= ms_tf(t, "TurnRateWhileMeatshielded", 1.0f);
    return 1;
}
/* the frame's camera matrix; then the player's post-physics placement of a held hostage (character
 * when the context's kind is set and bits 20 / 18 / 19), in the same frame as the
 * camera: modes 2 (the camera's frame) and 4 (turned with the player) */
void eagl_chars_set_player_camera(const float M[16]) {
    memcpy(g_pl_cam, M, 64);
    g_pl_cam_ok = 1;
    if (!g_mc.kind || !(g_ph.flags & (1u << 20 | 1u << 18 | 1u << 19))) return;
    for (int i = 0; i < g_nsol; i++) {
        Soldier *s = &g_sol[i];
        if (s->ms_partner != &g_pl_ag || (s->ms_mode != 2 && s->ms_mode != 4)) continue;
        ms_apply(s);
        if (s->ms_mode == 2 && s->px) hkp_set_position(s->px, s->pos);
        float cf = cosf(s->facing), sf = sinf(s->facing);
        float W[16] = { cf, sf, 0, 0, -sf, cf, 0, 0, 0, 0, 1, 0, s->pos[0], s->pos[1], s->pos[2], 1 };
        if (s->ms_mode == 2 && s->ms_pitch != 0.0f) {
            /* rows (1, 0, 0), (0, c, s), (0, -s, c), times the turned matrix: rows 1 / 2 mix
             */
            float c = cosf(s->ms_pitch), sn = sinf(s->ms_pitch);
            float r1[3] = { c * W[4] + sn * W[8], c * W[5] + sn * W[9], c * W[6] + sn * W[10] };
            float r2[3] = { c * W[8] - sn * W[4], c * W[9] - sn * W[5], c * W[10] - sn * W[6] };
            memcpy(&W[4], r1, 12);
            memcpy(&W[8], r2, 12);
        }
        memcpy(s->M, W, 64);
        if (s->ag) eagl_percept_kin(s->ag, s->pos, s->facing, 0);
    }
}
/* the arms' events: cb0f / cb11 0x41 (let go), cb12 0x42 (the neck snap), cb13 0x45 (the shield's death) to
 * the context's target (AIPlayer +0xca4) */
static void ms_arms_event(int type) {
    int id = type == 0xcb12 ? NPCSM_MS_NECKSNAP : type == 0xcb13 ? NPCSM_MS_DEATH : NPCSM_MS_FREE;
    fpv_log("hands event %04x: telegram %#x to the hostage", type, (unsigned)id);
    ms_send_target(id);
}
static float ms_shield_now(void) {
    return g_ms.shield;
}
/* bits 18 / 19 / 20, armour with ArmorPickupWhileMeat */
static int ms_blocks_pickup(int ptype) {
    return (g_ph.flags & (1u << 18 | 1u << 19 | 1u << 20)) && !(ptype == 5 && g_ms.armor_pickup);
}
static void ms_dead(void) {
    if (g_mc.kind) ms_send_target(NPCSM_MS_FREE);
}
/* 0 when |the maximum +0x49c| is below 1e-7, else +0x4a0 / +0x49c */
static float ms_shield_pct(void) {
    return fabsf(g_ms.shield_max) < 1.0000000116860974e-07f ? 0.0f : g_ms.shield / g_ms.shield_max;
}
static void ms_shield_take(float d) {
    ms_shield(-d);
}
static int ms_cond(const void *v) { /* the object's +0x3c8 */
    if (v == (const void *)&g_arms) return g_ms.arms_cond;
    for (int i = 0; i < 6; i++)
        if ((const void *)&g_pw[i].v == v) return g_pw[i].cond;
    return 0;
}
/* the root's 0x33 / 0x34: not with the right weapon lowered (8) nor the grenade weapon in the left hand
 * deploying (5); the weapons' Idle (state 0), then MeleeCombatState */
static void melee_request(int id) {
    PW *R = g_slot.r, *L = g_slot.l;
    if (R && R->anim_state == 8) return;
    if (L && L == g_slot.g && L->anim_state == 5) return;
    if (R) {
        vm_gun(R, "Idle", -1, BLEND);
        R->anim_state = 0;
    }
    if (L) {
        vm_gun(L, "Idle", -1, BLEND);
        L->anim_state = 0;
    }
    g_mcs.req = id;
    fpv_set_state(FS_MELEE);
}
/* the arms' event cb0b: in single player only values 0 / 1 (the hand) count: a living target (or a stunned
 * one) in the sweet spot (with the context's hand) gets 0x37 {reaction, damage +0x24 / +0x28,
 * type, player 0}; then telegram 0x38 to the player */
static void melee_contact(uint32_t v) {
    if (v > 1) return;
    EaglAgent *t = g_mc.target;
    Soldier *s = sol_by_agent(t);
    if (!t || !s || !s->sm) return;
    if (!(0.0f < s->health) && s->sm->mstate != 6) return;
    int q = melee_sweet(g_mc.hand);
    if (!q) {
        fpv_log("melee: cb0b %u: %s outside the sweet spot", (unsigned)v, ((const BpdObject *)s->npc)->name);
        return;
    }
    /* +0x10: the hands' */
    EaglNpcMelee m = { g_mc.dmg[v & 1], melee_reaction(s, (int)v), (int)v, 0, &g_pl_ag, g_arms_type };
    fpv_log("melee: cb0b %u: %s hit (sweet spot %d): damage %.0f, reaction %s", (unsigned)v,
            ((const BpdObject *)s->npc)->name, q, m.damage, m.reaction);
    EaglNpcMsg msg = { NPCSM_MELEE_HIT, &g_pl_ag, 0, &m };
    eagl_npcsm_send(s->sm, &msg);
    LOG_ONCE("melee: the player's rumble telegram 0x38 has no motor on the Vita");
}
/* a soldier's pistol whip reached the player (event cb1e -> the FirstPersonViewScript root's 0x37): damage
 * type 0x19 to the health alone (application 0), then: the attacker's telegram 0x16 (not ported), and with
 * damage the first drawn of the arms / right / left weapon locked for MeleeHitRecoveryTime (the arms are
 * drawn) */
static Soldier *g_mel_att;
static float g_mel_dmg;
static void player_melee_hit(Soldier *att, float damage) {
    if (!g_vm_ok) return;
    g_mel_att = att;
    g_mel_dmg = damage;
    fpv_msg(0x37);
    g_mel_att = NULL;
}
/* the root's 0x57: an eye shield's discharge (the melee message: +0x18 the damage). Application 0x19, mode 2;
 * with the eye's shield active (+0x694, the power's) no damage and all the energy goes,
 * else (not invulnerable, +0x240 bit 6) the damage through; then either way */
static const EaglNpcMelee *g_shock_msg;
static void fpv_root_shock_msg(const EaglNpcMelee *mm) {
    DmgMsg m;
    dmg_init(&m);
    m.type = 0x19;
    m.mode = 2;
    float h0 = g_pl_ag.hp;
    if (eagl_eye_shield_on()) {
        m.damage = 0.0f;
        eagl_eye_add(0.0f - eagl_eye_energy(), 1);
        logf_("player: a discharge of %.1f on the eye shield: the energy goes", mm->damage);
    } else if (!(g_ph.flags & 0x40u)) {
        m.damage = mm->damage;
        g_fpv_arg = &m;
        (void)ph_damage(&m);
        g_fpv_arg = NULL;
        logf_("player: a discharge of %.1f (0x57): health %.1f -> %.1f", mm->damage, h0, g_pl_ag.hp);
    }
    eagl_cshake_type(1, NULL);
}
static void fpv_root_shock(const EaglNpcMelee *m) {
    g_shock_msg = m;
    fpv_msg(0x57);
    g_shock_msg = NULL;
}
/* out = A x B (row vectors) in the original's summation order, element by element */
static void mat_mul_engine_order(float O[16], const float A[16], const float B[16]) {
    float R[16];
    R[0] = ((A[0] * B[0] + B[8] * A[2]) + A[1] * B[4]) + A[3] * B[12];
    R[1] = ((B[9] * A[2] + A[0] * B[1]) + A[1] * B[5]) + B[13] * A[3];
    R[2] = ((A[0] * B[2] + B[10] * A[2]) + A[1] * B[6]) + B[14] * A[3];
    R[3] = ((A[1] * B[7] + A[3] * B[15]) + B[3] * A[0]) + B[11] * A[2];
    R[4] = ((A[5] * B[4] + B[8] * A[6]) + A[7] * B[12]) + A[4] * B[0];
    R[5] = ((A[4] * B[1] + B[5] * A[5]) + B[9] * A[6]) + B[13] * A[7];
    R[6] = ((A[5] * B[6] + B[10] * A[6]) + B[14] * A[7]) + A[4] * B[2];
    R[7] = ((A[4] * B[3] + A[7] * B[15]) + A[6] * B[11]) + A[5] * B[7];
    R[8] = ((A[9] * B[4] + B[8] * A[10]) + A[11] * B[12]) + A[8] * B[0];
    R[9] = ((A[8] * B[1] + B[5] * A[9]) + B[13] * A[11]) + B[9] * A[10];
    R[10] = ((A[9] * B[6] + B[14] * A[11]) + B[10] * A[10]) + A[8] * B[2];
    R[11] = ((A[8] * B[3] + A[11] * B[15]) + A[10] * B[11]) + A[9] * B[7];
    R[12] = ((A[13] * B[4] + A[15] * B[12]) + A[14] * B[8]) + A[12] * B[0];
    R[13] = ((A[14] * B[9] + A[12] * B[1]) + B[5] * A[13]) + B[13] * A[15];
    R[14] = ((A[13] * B[6] + B[14] * A[15]) + A[14] * B[10]) + A[12] * B[2];
    R[15] = ((A[14] * B[11] + A[12] * B[3]) + A[15] * B[15]) + A[13] * B[7];
    memcpy(O, R, 64);
}
static void eye_player_frame(void *c, float M[16], float st[2], float pos[3]);
/* the discharge's burst, single player (game type 4 skips it): with the selected power the shield
 * A = the arms' (player: +0x25c) JO_object_R in their model space (+0x138 + j x
 * 0x40, its current pose: g_arms.Wm), W = the player node's world matrix (its yaw frame at the feet) moved by
 * 0.5 x its row 1 (row 3 += t), A = A x W; then the shield's overlay at A: Particle, ParticleLocal and
 * Eye_Shield__BulletHit on the player */
static void shield_burst(Soldier *t, const float M[16]);
static void melee_discharge_burst(void) {
    if (eagl_eye_kind() != EYE_SHIELD) return;
    int jo = g_arms.ok ? eagl_skel_find(&g_arms.skel, "JO_object_R") : -1;
    /* (answers 0) */
    if (jo < 0) {
        logf_("player: the discharge's burst: no JO_object_R on the arms");
        return;
    }
    float A[16], W[16], st[2], pos[3];
    memcpy(A, g_arms.Wm[jo], 64);
    eye_player_frame(NULL, W, st, pos);
    float t[3] = { W[4] * 0.5f, W[5] * 0.5f, W[6] * 0.5f };
    W[12] = t[0] + W[12];
    W[13] = t[1] + W[13];
    W[14] = t[2] + W[14];
    mat_mul_engine_order(A, A, W);
    shield_burst(NULL, A);
    logf_("player: the discharge's burst at (%.2f %.2f %.2f)", A[12], A[13], A[14]);
}
static void fpv_root_melee_hit(void) {
    /* with the eye's shield active and an NPC attacker (+8 = 0xff): the discharge instead of the hit. The
     * attacker's AI (+0xc) gets 0x57 with damage = energy x DischargeModifier, at most its health (the energy
     * spent then energy - (damage - health) / modifier); the shield's burst at the arms' JO_object_R; then
     * that much energy goes and the attacker gets 0x57. */
    if (eagl_eye_shield_on() && g_mel_att && g_mel_att->ag) {
        float mult = eagl_eye_shield_discharge(), e = eagl_eye_energy(), d = e * mult, h = g_mel_att->ag->hp;
        if (h < d) {
            e = e - (d - h) / mult;
            d = h;
        }
        EaglNpcMelee sh = { d, NULL, 0, 0, NULL, 0 }; /* (+8: the player's index) */
        logf_("player: meleed by %s on the eye shield: discharge %.1f for %.1f energy",
              ((const BpdObject *)g_mel_att->npc)->name, d, e);
        melee_discharge_burst();
        eagl_eye_add(0.0f - e, 1);
        if (g_mel_att->sm) {
            EaglNpcMsg msg = { NPCSM_EYE_SHOCK, &g_pl_ag, 0, &sh };
            eagl_npcsm_send(g_mel_att->sm, &msg);
        }
        return;
    }
    DmgMsg m;
    dmg_init(&m);
    m.type = 0x19;
    m.mode = 0;
    m.damage = g_mel_dmg;
    if (g_mel_att) memcpy(m.pos, g_mel_att->pos, 12);
    float h0 = g_pl_ag.hp;
    g_fpv_arg = &m;
    (void)ph_damage(&m);
    g_fpv_arg = NULL;
    logf_("player: pistol-whipped by %s: damage %.1f (type 0x19): health %.1f -> %.1f",
          g_mel_att ? ((const BpdObject *)g_mel_att->npc)->name : "?", g_mel_dmg, h0, g_pl_ag.hp);
    eagl_cshake_type(1, NULL); /* the camera's shake type 1 */
    if (0.0f < m.damage && 0.0f < g_pl_ag.hp) {
        g_arms_lock = g_ph.clock + g_mel_recovery; /* the arms' +0x3cc (drawn) */
        fpv_log("melee: the arms locked for %.2f s", g_mel_recovery);
    }
}
/* (action 0xd3) with a prompt held (+0x4c8, not +0x4ca, not +0x240 bit 10): the hand to
 * +0x240 |= 0x2000000, telegram 0x1f to the player's FirstPersonViewScript, then +0x4c8 cleared
 * and the use event. The root's 0x1f: group message 0xef, then with the
 * prompt record (+0x4c0) valid (+8) its use animation (+4, the CSO's eUseAnim): 2 -> telegram 0x34 to the
 * player (its FirstPersonViewScript: the melee request); 0, 1, 3, 4 nothing. */
/* gates for the use: the player alive (> 0) and, for both the prompt's 0x1f and the plain use event
 * +0x240 bit 10 clear (with it set the press does neither) */
int eagl_chars_debug_can_warp(void) {
    return eagl_chars_player_alive() && !(g_ph.flags & 0x400u) && !pl_meat();
}
int eagl_chars_use_ok(void) {
    return (!g_pl_ag_on || g_pl_ag.hp > 0.0f) && !(g_ph.flags & 0x400u);
}
void eagl_chars_use_offer(int kind) {
    if (!g_vm_ok || !g_fpv.have_player) return;
    fpv_log("use on a prompt (eUseAnim %d): telegram 0x1f", kind);
    g_ph.flags |= 0x2000000u;
    g_use_kind = kind;
    fpv_msg(0x1f);
    g_use_kind = -1;
}
void eagl_chars_melee_button(void) { /* action 0xe0 -> player */
    if (!g_vm_ok || !g_fpv.have_player) return;
    if (g_ph.flags & (1u << 20 | 1u << 19 | 1u << 18 | 0x30000400u)) return;
    if (g_zoom.on) zoom_set(0);
    fpv_log("melee button");
    fpv_msg(0x34);
}
/* the player update's on +0x1170 (not with +0x240 bit 10): this step's share of the turn, degrees */
float eagl_chars_player_health(void) {
    return g_pl_ag.hp;
}
float eagl_chars_melee_turn(float vb) {
    g_mturn_last = 0.0f;
    if (!g_mturn.on || (g_ph.flags & 0x400u)) return 0.0f;
    float d = vb;
    if (g_mturn.dur <= g_mturn.t + d) {
        d = g_mturn.dur - g_mturn.t;
        g_mturn.on = 0;
    }
    g_mturn.t += d;
    g_mturn_last = g_mturn.total * d / g_mturn.dur;
    return g_mturn_last;
}

/* returns 1 when the state had no handler (the root is tried next) */
static int fpv_state_msg(int st, int id) {
    switch (st) {
        case FS_IDLE:
            switch (id) {
                case M_IDLE_DONE:
                    /* (+0x240 bit 21 cleared; the meat-shield camera telegram aside) the right idle unless the left
                     * weapon is being raised (7), then the left idle */
                    g_ph.flags &= ~0x200000u;
                    if (g_ph.flags & (1u << 18 | 1u << 19))
                        ms_send_target(NPCSM_MS_HOLD); /* the hostage struggles (0x40) */
                    if (!(g_slot.l && g_slot.l->anim_state == 7)) fpv_idle_right();
                    fpv_idle_left();
                    return 0;
                case M_FIDGET_TIMER: fpv_fidget(); return 0;
                case M_RIGHT_DONE: fpv_right_done(); return 0;
                case M_FIRE: fpv_fire_right(); return 0;
                case M_LEFT_DONE: fpv_left_done(); return 0;
                case M_LOWER: fpv_lower(); return 0;
                case M_RAISE: fpv_raise(); return 0;
                case 0x11:
                case 0x12:
                case 0x13: fpv_reload_msg(id); return 0;
                case 0x17: fpv_fire_left(); return 0;
                case 0xea: fpv_trigger_up(1); return 0;
                case 0xeb: fpv_trigger_up(0); return 0;
                case 0xd6: /* (GERA never sends it) */
                    if (g_slot.r && g_slot.r->anim_state == 0) fpv_idle_right();
                    if (g_slot.l && g_slot.l->anim_state == 0) fpv_idle_left();
                    return 0;
                case 0xdf:
                    /* the hands' cb22: value 0 shows the right weapon (+0x3c2 = 0), 1 the left one */
                    if (g_fpv_val == 0 && g_slot.r)
                        g_slot.r->hidden = 0;
                    else if (g_fpv_val == 1 && g_slot.l)
                        g_slot.l->hidden = 0;
                    return 0;
                /* the zoom */
                case 0x18: fpv_zoom(); return 0;
                case 0x44: ms_hit(); return 0;
                case 0x60: fpv_zipline(); return 0;
                case 0x12f:
                case 0x130:
                case 0x131: fpv_chamber(id); return 0;
                case 0x12d:
                case 0x12e:
                    /* the zoom kept and turned off / put back, sent by the animation
                     * events cb29 / cb2a: no .aso of the campaign has either, so they never arrive */
                    fpv_unported(id);
                    return 0;
            }
            return 1;
        case FS_MELEE: /* table */
            switch (id) {
                case 0x33:
                case 0x34: /* not while zoomed */
                    if (!g_zoom.on && g_mcs.ready) {
                        g_mcs.req = id;
                        fpv_set_state(FS_MELEE);
                    }
                    return 0;
                case 0x23:
                    g_mcs.can_grab = g_mcs.ready = 1;
                    fpv_set_state(FS_IDLE);
                    return 0;
                case 0x8a: g_mcs.can_grab = 0; return 0;
                case 0x32:
                case 0x14:
                case 0x17:
                case 0x10: return 0;
                case 0x35:
                    if (g_mcs.can_grab) {
                        g_mcs.req = id;
                        fpv_set_state(FS_MELEE);
                    }
                    return 0;
                case 0x8e: /* the neck snap */
                    g_ph.flags |= 0x200000u;
                    if (!ms_arms("NeckSnapL", 0, 0x23)) fpv_msg(0x23);
                    g_mcs.x8c = 1;
                    ms_pitch_blend(0.0f, 13.0f);
                    return 0;
                case 0x24:
                    g_ph.flags &= 0xffc3ffffu;
                    ms_shield(-1000.0f);
                    g_mc.kind = 0;
                    g_mcs.x8c = 0;
                    ms_cond_clear();
                    g_mcs.can_grab = g_mcs.ready = 1;
                    fpv_set_state(FS_IDLE);
                    return 0;
                case 0xdf:
                    if (g_fpv_val == 0 || g_fpv_val == 3) {
                        if (g_fpv_val == 3) g_ms.keep_r = NULL;
                        g_ms.keep_l = NULL;
                    }
                    if (g_ms.keep && !(g_ph.flags & (1u << 19))) ms_restore();
                    return 0;
                case 0xde: ms_keep(); return 0;
                case 0x49:
                case 0x4d:
                    /* blocks */
                    fpv_unported(id);
                    return 0;
            }
            return 1;
        case FS_DEAD: /* table */
            switch (id) {
                case 0x26: dead_anim(); return 0;
                case 0x22: dead_fade(); return 0;
                case 0x8a:
                case 0x1db: dead_over(); return 0;
                case 0x2e: dead_hit(); return 0;
                case 0x93:
                case 0x10:
                case 0x14:
                case 0x11:
                case 0x1d8:
                case 0x33:
                case 0x3b:
                case 0x34:
                case 0x35:
                case 0x3d:
                case 0x37:
                case 0x57:
                case 0xd6:
                case 0x43:
                case 0x1e:
                case 0x5a:
                case 0x5b:
                case 0x5c:
                case 0x5d:
                case 0x45:
                case 0x238:
                case 0x1f:
                case 0xd9:
                    /* swallowed. 0xd9 (DirectDamageTrigger's, the only senders) is one of
                     * the entries appends at start-up: CRC("ScriptedGagDisablePlayerWeapon"),
                     * 0xd9, 0x154, 0x1f5..0x1f7, CRC("MSGID_InGameMovieStart"), 0x3f; the others have no GERA root
                     * handler */
                    return 0;
            }
            return 1;
        default: return 1;
    }
}
static void fpv_msg(int id) {
    if (!fpv_state_msg(g_fpv.state, id)) return;
    switch (id) { /* root table */
        case M_ATTACH:
            /* the player (+0x22c); the hands' IdleRight, full body, no completion; the hands' joint masks
             * IdleState */
            g_fpv.have_player = 1;
            vm_hands(g_slot.r, "IdleRight", 0, -1, BLEND);
            fpv_set_state(FS_IDLE);
            return;
        case 0x2e:
            if (g_fpv_arg) fpv_root_damage((DmgMsg *)g_fpv_arg);
            return;
        case 0xd9:
            if (g_fpv_arg) fpv_root_direct((DmgMsg *)g_fpv_arg);
            return;
        case 0x238:
            /* the killing message's damage type (+0x74; -1 without a message), a telegram 0x162 through the player's AI
             * links, DeadState */
            g_ph.death_type = g_fpv_arg ? g_fpv_arg->type : -1;
            fpv_set_state(FS_DEAD);
            return;
        case 0x33:
        case 0x34:
        case 0x35:
        case 0x3b:
        case 0x3d: melee_request(id); return;
        case 0x1e:
        case 0x43:
        case 0x45:
        case 0x46: /* the meat shield's releases */
            g_mcs.req = id;
            fpv_set_state(FS_MELEE);
            return;
        case 0x37:
            if (g_mel_att || g_mel_dmg != 0.0f) fpv_root_melee_hit();
            return;
        /* the shake (the rumble stubbed) */
        case 0x38: eagl_cshake_type(1, NULL); return;
        /* (single player) */
        case 0x5c:
        case 0x5d: eagl_eye_deactivate(); return;
        case 0x57:
            if (g_shock_msg) fpv_root_shock_msg(g_shock_msg);
            return;
        case 0x1d8:
            /* (the weapons hidden / shown, lock800_*), the only senders.
             * SetState("IdleState") (the active state's Exit, then IdleState's Enter, even when
             * it is the current state), then the right and left weapons' loop sounds off
             * . Only DeadState catches 0x1d8 first; IdleState and MeleeCombatState have
             * no row. */
            fpv_set_state(FS_IDLE);
            gl_stop_loop(g_slot.r);
            gl_stop_loop(g_slot.l);
            return;
        case 0xd6:
        case 0x5a:
        case 0x5b: eagl_eye_field_msg(id, g_fpv_src); return;
        case 0x92:
        case 0x93:
        case 0x4a: fpv_unported(id); return;
        case 0x1f:
            /* group message 0xef = MSGID_ActivateGuns (the player the sender, to its groups): its id global
             * and the mirror have no reader besides the copy, so nothing in the game takes it */
            if (g_use_kind == 2) fpv_msg(0x34);
            return;
    }
    /* no handler anywhere: dropped */
}
/* one step: the timer, then the parts' completions (sent when their entry ends) */
static void fpv_step(float dt, int moving) {
    g_fpv.moving = moving;
    g_fpv.t += dt;
    if (g_fpv.timer_on) {
        g_fpv.timer_vb -= (float)(int)(dt * 59.94f + 0.5f); /* the frame step in v-blanks */
        if (g_fpv.timer_vb <= 0.0f) {
            g_fpv.timer_on = 0;
            fpv_msg(g_fpv.timer_msg);
        }
    }
}
static void fpv_completions(void) {
    /* the listeners' messages (vm_graph_msg_l): the arms' root (+0x2b0) and masked layers (+0x3dc / +0x3d0); each
     * message that reached one sends its completion (only when >= 0). The weapon objects' requests never
     * have one (with -1), so their messages are dropped. */
    VmPart *v = &g_arms;
    while (v->comp_pend > 0) {
        v->comp_pend--;
        if (v->comp == -1) continue;
        fpv_log("hands %s: message to the listener, telegram %#x", v->entry, (unsigned)v->comp);
        fpv_msg(v->comp);
    }
    for (int i = 0; i < 2; i++) {
        while (v->lay[i].comp_pend > 0) {
            v->lay[i].comp_pend--;
            if (v->lay[i].comp == -1) continue;
            fpv_log("hands %s (%s layer): message to the listener, telegram %#x", v->lay[i].entry,
                    i ? "right side" : "left arm", (unsigned)v->lay[i].comp);
            fpv_msg(v->lay[i].comp);
        }
    }
    for (int k = 0; k < 6; k++)
        if (g_pw[k].on) g_pw[k].v.comp_pend = 0;
}
/* one player step's inputs to the arms' variables */
void eagl_chars_vm_input(float cmd_speed, float strafe_speed, float look_x, float look_y, float vb) {
    /* MovementSpeed: the commanded speed over PlayerStrafeSpeed, smoothed (+0.05 / -0.1 per
     * step), then (s - 0.2) x 1.25 from 0.2 up. (GERA, 60 fps: these per-update limits, here and in TurnRight / TurnUp
     * below, scale with a step shorter than 2 v-blanks, step60.h; the original's expressions otherwise) */
    float f = strafe_speed > 0 ? cmd_speed / strafe_speed : 0;
    g_vmv.moving = f < -1e-7f || 1e-7f < f;
    if ((0.0f < f && g_vmv.move_s < 0.0f) || (f < 0.0f && 0.0f < g_vmv.move_s)) g_vmv.move_s = 0;
    float d = g_vmv.move_s - f;
    if (!step_is_short(vb)) {
        if (0.05f < d || d < -0.1f) f = (d <= 0.0f ? 0.05f : -0.1f) + g_vmv.move_s;
    } else {
        float h = step_fraction(vb), up = 0.05f * h, dn = 0.1f * h;
        if (up < d || d < 0.0f - dn) f = (d <= 0.0f ? up : 0.0f - dn) + g_vmv.move_s;
    }
    g_vmv.move_s = f;
    g_vmv.speed = 0.2f <= f ? (f - 0.2f) * 1.25f : 0.0f;
    /* TurnRight / TurnUp: the look rate in units of the full aiming speed (GERA's look stick),
     * smoothed by 0.08 per step (0.2 near 0), scaled by the arms' +0x3f0 (0.4) / +0x3f4 (0.2) x 0.2. Signs:
     * yaw applies M x Rz(a), a > 0 turning +Y towards -X as GERA's yaw, and
     * TurnRight = -a / (rate x frames): positive turning right (GERA's look x); pitch applies Rx(a) x M160,
     * a > 0 looking up, TurnUp = +a / (rate x frames) (GERA's look y). With easy aim on (+0x284) skips this
     * whole part: +0x4b0 / +0x4b4 and TurnUp keep their values and TurnRight is (ea_step). */
    if (g_auto_aim) return;
    float *acc[2] = { &g_vmv.aim_r, &g_vmv.aim_u }, tgt[2] = { look_x, look_y }, k[2] = { 0.4f * 0.2f, 0.2f * 0.2f };
    float *out[2] = { &g_vmv.turn_r, &g_vmv.turn_u };
    for (int i = 0; i < 2; i++) {
        float p = tgt[i], step = (p < 0.1f && -0.1f < p) ? 0.2f : 0.08f, e = *acc[i] - p;
        if (step_is_short(vb)) step = step * step_fraction(vb);
        if (step < e || e < 0.0f - step) p = *acc[i] + (0.0f < e ? 0.0f - step : step);
        *acc[i] = p;
        *out[i] = p * k[i];
    }
}

static int vm_part(VmPart *v, const Lfc *l, int o) {
    memset(v, 0, sizeof(*v));
    const char *sk = lfc_str(l, o, "skeleton", 0), *mesh = lfc_str(l, o, "animatedMesh", 0);
    const VivEntry *e = sk ? viv_find(g_lv, sk) : NULL;
    v->skelbuf = e ? viv_read(g_lv, e) : NULL;
    if (!v->skelbuf || eagl_skel_load(&v->skel, v->skelbuf, e->size)) return -1;
    const char *tf[4] = { 0 };
    int nt = 0;
    for (uint32_t q = 0; q < 4; q++) {
        const char *s = lfc_str(l, o, "texture", q);
        if (s) tf[nt++] = s;
    }
    if (skin_gpu_load(&v->mesh, mesh, tf, nt)) return -2;
    v->ib = malloc(v->skel.n * 64);
    for (uint32_t j = 0; j < v->skel.n; j++) memcpy(v->ib[j], v->skel.j[j].invbind, 64);
    v->pose = calloc(v->skel.n, sizeof(EaglJointPose));
    v->Wm = calloc(v->skel.n, 64);
    v->S = calloc(v->skel.n, 64);
    eagl_skel_rest(&v->skel, v->pose);
    v->ok = 1;
    return 0;
}

/* ------------------------------------------------------------------ init */
/* (single player, no carry-over): the start's weapons (below at the init; again at the level restart) */
static void player_start_weapons(const BpdObject *ps) {
    static const char *const WS[3] = { "Weapon1", "Weapon2", "Weapon3" };
    PW *sw[3] = { NULL, NULL, NULL };
    for (int k = 0; k < 3; k++) {
        const char *c = ps ? bpd_str(ps, WS[k]) : NULL;
        if (c && *c) sw[k] = pw_create(crp_type(c), 100);
    }
    g_slot.h = sw[0];
    if (sw[1]) slot_equip_right(sw[1]);
    if (sw[2]) slot_equip_left(sw[2]);
    if (!g_slot.r && g_slot.h) {
        g_slot.r = g_slot.h;
        g_slot.h = NULL;
        g_slot.r->enabled = 1;
        g_slot.r->drawn = 1;
    }
    g_slot.g = pw_create(eagl_crc32("PlayerGrenadeHE"), 100);
    if (g_slot.g && !g_slot.l && g_slot.r && !g_slot.r->gl.t.two_handed) slot_equip_left(g_slot.g);
    int gcnt = ps ? bpd_get_int(g_bpd, ps, "GrenadeStartCnt", 0) : 0;
    /* (after the attach): every bullet type's count in the inventory map (+0x270) set to 0, the
     * entries kept (so the holsterable weapons' 100 goes too) */
    for (int i = 0; i < g_ninv; i++) g_inv[i].n = 0;
    /* a right weapon other than the holstered one gets min(MaxAmunition (+0x68), 100) + ClipSize
     * (+4) added to its bullet type's count, uncapped (count + n written through). Single player:
     * the 100 is the local set (the multiplayer path overwrites it with MaxAmunition). Without
     * this the start's Weapon2 (non-holsterable, so gave it nothing) has no rounds: the empty-weapon check
     * dropped it for the holstered Walther once its raise ended (1_50's Shotgun; the 1_32 / 1_90 P90, the 1_52
     * / 1_55 / 1_56 / 1_81 assault rifle savepoint starts) */
    if (g_slot.r && g_slot.r != g_slot.h) {
        const WpnTuning *t = &g_slot.r->gl.t;
        int n = (t->max_ammo <= 100 ? t->max_ammo : 100) + t->clip_size;
        inv_set(t->bullet_type, inv_count(t->bullet_type) + n);
    }
    if (g_slot.h && inv_owned(g_slot.h->gl.t.bullet_type))
        inv_add(g_slot.h->gl.t.bullet_type, 9999, g_slot.h->gl.t.max_ammo, 0);
    if (g_slot.r) gl_refill(g_slot.r);
    if (g_slot.h && g_slot.h != g_slot.r) gl_refill(g_slot.h);
    if (g_slot.l && g_slot.l != g_slot.g) gl_refill(g_slot.l);
    if (g_slot.g && inv_owned(g_slot.g->gl.t.bullet_type))
        inv_add(g_slot.g->gl.t.bullet_type, gcnt, g_slot.g->gl.t.max_ammo, 0);
    logf_(
        "player: right %s (clip %d, inventory %d), left %s, holstered %s, grenade weapon %s (inventory %d, GrenadeStartCnt %d)",
        g_slot.r ? g_slot.r->def->t.name : "none", g_slot.r ? g_slot.r->gl.clip : 0,
        g_slot.r ? inv_count(g_slot.r->gl.t.bullet_type) : 0,
        g_slot.l ? (g_slot.l == g_slot.g ? "the grenade weapon" : g_slot.l->def->t.name) : "none",
        g_slot.h ? g_slot.h->def->t.name : "none", g_slot.g ? "yes" : "MISSING",
        g_slot.g ? inv_count(g_slot.g->gl.t.bullet_type) : 0, gcnt);
}
/* the skin programs and the white texture: made at the first level, kept across levels (GERA's renderer state) */
static __attribute__((noinline)) void chars_gl_once(void) {
    if (!g_prog[0].p)
        for (int f = 0; f < 3; f++) {
            g_prog[f] = make_prog(f);
            g_prog_nd[f] = make_prog_nd(f);
        }
    if (!g_white) {
        uint8_t w[4] = { 255, 255, 255, 255 };
        glGenTextures(1, &g_white);
        glBindTexture(GL_TEXTURE_2D, g_white);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, w);
    }
}
static void animobjs_draw(const EaglCharView *v);
static void draw_skin(const SkinGpu *g, SkinInst *in, const float M[16], const float *P, const float *V,
                      const EaglCharView *v, int fog, const float irr[10][4], float alpha);
static void skin_upload(const SkinGpu *g, SkinInst *in, const float (*S)[16], int nb);
#ifdef THIRDPERSON_EXPERIMENT
#include "char/eagl_avatar.inc"
#endif
int eagl_chars_init(const Viv *lv, const uint8_t *lfc, uint32_t lfc_size, const Bpd *bpd, const char *bank_path,
                    EaglCharLog log) {
    g_log = log;
    g_lv = lv;
    g_bpd = bpd;
    shd_clear(); /* (file_shape's per-load caches) */
    Lfc l = { lfc, lfc_size };
    g_lfc_tmp = &l;
    percept_level(bpd);
    eagl_irr_init(&g_irrv, bpd);
    eagl_irr_reset(&g_vm_irr);
    logf_("characters: %d irradiance volumes, %d IrradianceVolumeTriggers", g_irrv.n, g_irrv.ntrig);
    chars_gl_once();
    if (g_bank_src && g_bank_src_n) { /* the bytes main.c read from bank_path this load: a copy */
        g_bankbuf = malloc(g_bank_src_n);
        if (g_bankbuf) {
            memcpy(g_bankbuf, g_bank_src, g_bank_src_n);
            if (!eagl_bank_open(&g_bank, g_bankbuf, g_bank_src_n)) g_have_bank = 1;
        }
    } else {
        FILE *bf = fopen(bank_path, "rb");
        if (bf) {
            setvbuf(bf, NULL, _IONBF, 0); /* whole file in one read, not 1 KB at a time; the same bytes */
            fseek(bf, 0, SEEK_END);
            uint32_t bs = (uint32_t)ftell(bf);
            fseek(bf, 0, SEEK_SET);
            g_bankbuf = malloc(bs);
            if (g_bankbuf && fread(g_bankbuf, 1, bs, bf) == bs && !eagl_bank_open(&g_bank, g_bankbuf, bs))
                g_have_bank = 1;
            fclose(bf);
        }
    }
    /* (one load only) */
    g_bank_src = NULL;
    g_bank_src_n = 0;
    if (eagl_chars_load_mark) eagl_chars_load_mark("chars: set-up, anim.bnk");
    /* COMMONDATA: the skin families' second textures */
    int cd = lfc_find(&l, eagl_crc32("COMMONDATA"), 0);
    const char *sp = cd >= 0 ? lfc_str(&l, cd, "SkinSpecularTexture", 0) : NULL,
               *en = cd >= 0 ? lfc_str(&l, cd, "SkinEnvMapTexture", 0) : NULL;
    g_spec = sp ? first_shape(sp) : 0;
    g_envm = en ? first_shape(en) : 0;
    tracer_table(&l);
    /* sets both TARs' address modes to 3 (CM_CLAMP) */
    for (int k = 0; k < 2; k++) {
        GLuint t = k ? g_envm : g_spec;
        if (!t) continue;
        glBindTexture(GL_TEXTURE_2D, t);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    logf_("characters: CharacterSpecularTexture %s %s, CharacterEnvMapTexture %s %s", sp ? sp : "?",
          g_spec ? "ok" : "MISSING", en ? en : "?", g_envm ? "ok" : "MISSING");
    if (eagl_chars_load_mark) eagl_chars_load_mark("chars: skin textures, tracers");
    /* every NPC instance's character type and idle animation, loaded up front (the level's pools are too) */
    int nnpc = 0, nfail = 0;
    for (uint32_t i = 0; i < bpd->nobj; i++) {
        const BpdObject *o = &bpd->obj[i];
        if (strcmp(o->cls, "NPC")) continue;
        nnpc++;
        const char *crp = bpd_str(o, "ChildType");
        if (!crp || chartype(&l, crp_type(crp)) < 0) nfail++;
        const BpdObject *ar = bpd_named(bpd_str(o, "ArchetypeFile"));
        const BpdObject *as = ar ? bpd_named(bpd_str(ar, "AnimationFile")) : NULL;
        /* the AnimationSet's graphs the stand and move states play (the move records' entries are in the MoveCycle
         * ... files: loco.dat's names are those references with an entry index) */
        static const char *const AF[] = { "IdleAnimation",   "AlertAnimation", "CrouchIdle",          "CrouchAlert",
                                          "AttackIdleStand", "StandingTurn",   "AuthoredTransitions", "MoveStart",
                                          "MoveCycle",       "MoveStop",       "ShortMove",           "CrouchMoveStart",
                                          "CrouchMoveCycle", "CrouchMoveStop", "IdleWalkStart",       "IdleWalkCycle",
                                          "IdleWalkStop",    "SlowMoveStart",  "SlowMoveCycle",       "SlowMoveStop" };
        for (size_t k = 0; as && k < sizeof(AF) / sizeof(AF[0]); k++) {
            const char *r = bpd_str(as, AF[k]);
            if (r && *r) aso_file(r);
        }
        /* the firing graphs and the archetype's weapons (x 3) */
        static const char *const FF[] = {
            "FireAnimation", "CrouchFireAnimation", "AlternateFireAnimation", "GroupFire_Fire", "MeatShieldFire",
            "AttackIdleStandAlternate", "DeathAnimation",
            /* the melee states' graphs (action states 9 / 0xb / 0x11 / 0x14) */
            "MeleeStrike", "MeleeHitReaction", "MeleeStun", "MeleeDeath", "Knockback",
            /* the meat shield's (action states 3 / 0xc..0x10 / 0x19 / 0x1c / 0x1d) */
            "MeatShieldingIdle", "MeleeMeatshield", "MeleeMeatshieldFront", "MeleeMeatshieldBackPVN",
            "MeleeStruggleMeatshield", "MeleePVNStruggleMeatshield", "MeatShieldHit", "MeatShieldKill",
            "MeatShieldGrab", "MeatShieldingMoveStart", "MeatShieldingMoveCycle", "MeatShieldingMoveStop",
            /* the grenade throw and dive (action states 5 / 0x20) */
            "GrenadeThrow", "GrenadeDive",
            /* the magnetic field's states (action states 0x13 / 0x12 / 0xa: NPCMagneticField.aso) and the switch use
             * (UseInteractiveObject.aso): across every campaign AnimationSet, the only graph fields whose file nothing
             * else here loads */
            "MagneticFieldEnter", "MagneticFieldFloat", "MagneticFieldTakeHit", "PushButton"
        };
        for (size_t k = 0; as && k < sizeof(FF) / sizeof(FF[0]); k++) {
            const char *r = bpd_str(as, FF[k]);
            if (r && *r) aso_file(r);
        }
        static const char *const SL[3] = { "WeaponSlot1", "WeaponSlot2", "GrenadeSlot" };
        for (int k = 0; ar && k < 3; k++) npc_wpn_load(&l, bpd_str(ar, SL[k]));
    }
    if (eagl_chars_load_mark) eagl_chars_load_mark("chars: NPC types, graphs, guns");
    { /* the gags' character animations (Action_PlayAnimation on NPCs), while the archive is open */
        int na = g_naso, ng = 0;
        for (uint32_t i = 0; i < bpd->nobj; i++)
            if (!strcmp(bpd->obj[i].cls, "Action_PlayAnimation")) {
                const char *r = bpd_str(&bpd->obj[i], "anim");
                if (r && *r && aso_file(r)) ng++;
            }
        logf_("characters: %d gag animation references, %d new graph files", ng, g_naso - na);
    }
    logf_("characters: %d NPC instances, %d character types, %d without a type, %d graph files", nnpc, g_nct, nfail,
          g_naso);
    if (eagl_chars_load_mark) eagl_chars_load_mark("chars: gag graphs");
    bullets_level(&l);
    pk_defs_load(&l); /* the static object definitions' pickups */
    shells_level(&l); /* the thrown-object definitions and their pool (shells) */
    /* the arms (PLAYERMELEEWEAPON) and the player's weapons: every PLAYERWEAPON of the level (keyed by ObjectName = CRC
     * of the crp base name) loaded as a definition while the archive is open; then the start's weapons */
    if (eagl_chars_load_mark) eagl_chars_load_mark("chars: bullets, pickups, shells");
    const BpdObject *ps = eagl_player_start(bpd, 0); /* the level's start (save point 0) */
    WT_PISTOL = eagl_crc32("WEAPON_TYPE_Pistol");
    WT_SMG = eagl_crc32("WEAPON_TYPE_SMG");
    WT_RIFLEAUTO = eagl_crc32("WEAPON_TYPE_RifleAuto");
    WT_RIFLEBOLT = eagl_crc32("WEAPON_TYPE_RifleBolt");
    WT_DETONATOR = eagl_crc32("WEAPON_TYPE_Detonator");
    WT_GRENADE = eagl_crc32("WEAPON_TYPE_Grenade");
    WT_DEATHTRAP = eagl_crc32("WEAPON_TYPE_Deathtrap");
    g_ninv = 0;
    memset(g_fsl, 0, sizeof(g_fsl));
    memset(g_pw, 0, sizeof(g_pw));
    memset(&g_slot, 0, sizeof(g_slot));
    memset(&g_hand, 0, sizeof(g_hand));
    {
        uint32_t n = rd32(lfc + 8), tab = rd32(lfc + 12), cls = eagl_crc32("PLAYERWEAPON");
        int cnt = 0, nok = 0;
        for (uint32_t i = 0; i < n; i++)
            if (rd32(lfc + tab + 12 * i) == cls) cnt++;
        free(g_pwd);
        g_pwd = calloc(cnt ? cnt : 1, sizeof(PwDef));
        g_npwd = 0;
        for (uint32_t i = 0; i < n; i++) {
            if (rd32(lfc + tab + 12 * i) != cls) continue;
            const uint8_t *r = lfc_rec(&l, (int)i, "ObjectName");
            if (!r) continue;
            PwDef *d = &g_pwd[g_npwd++];
            d->otype = rd32(r + 12);
            d->lfc = (int)i;
            {
                const char *dn = lfc_str(&l, (int)i, "DisplayName", 0); /* CRC of its string */
                d->disp = dn && dn[0] ? eagl_crc32(dn) : 0;
            }
            const char *af = lfc_str(&l, (int)i, "AnimFolder", 0);
            snprintf(d->folder, sizeof(d->folder), "%s", af ? af : "");
            const BpdObject *tu = tuning_find(d->otype);
            if (!tu) {
                logf_("weapon definition %08x (folder %s): no WeaponTypeTuning", (unsigned)d->otype, d->folder);
                continue;
            }
            if (vm_part(&d->model, &l, (int)i)) {
                logf_("weapon definition %s: no model", tu->name);
                continue;
            }
            d->model.name = d->folder;
            tuning_read(&d->t, tu);
            pwdef_muzzle(d, tu);
            d->aim_type = lfc_int(&l, (int)i, "AimType", 0);
            d->zoom_fov = lfc_float(&l, (int)i, "ZoomFOV", 0);
            d->zoom_sens = lfc_float(&l, (int)i, "ZoomSensitivity", 0);
            d->kick_h = lfc_float(&l, (int)i, "KickMag_Horz", 0);
            d->kick_v = lfc_float(&l, (int)i, "KickMag_Vert", 0);
            d->kick_restore = lfc_float(&l, (int)i, "KickRestore", 0);
            if (d->kick_restore == 0.0f) d->kick_restore = 1.0f;
            d->holsterable = lfc_int(&l, (int)i, "IsHoldsterable", 0);
            d->muz_light = (uint32_t)lfc_int(&l, (int)i, "MuzzleLight", 0);
            d->muz_joint = eagl_skel_find(&d->model.skel, "JO_Fire_emit");
            if (d->muz_joint < 0) d->muz_joint = eagl_skel_find(&d->model.skel, "JO_Fire");
            /* ShellMesh (an array record: count +8, the values inline from +0xc) and the shell parameters */
            {
                const uint8_t *sm = lfc_rec(&l, (int)i, "ShellMesh");
                uint32_t cnt = sm ? rd32(sm + 8) : 0;
                for (uint32_t k = 0; k < cnt && d->nshell < 8 && sm + 16 + 4 * k <= l.d + l.size; k++)
                    d->shell[d->nshell++] = rd32(sm + 12 + 4 * k);
                static const char *const SV[3] = { "ShellXVel", "ShellYVel", "ShellZVel" };
                static const char *const SN[3] = { "ShellXRotMin", "ShellYRotMin", "ShellZRotMin" };
                static const char *const SX[3] = { "ShellXRotMax", "ShellYRotMax", "ShellZRotMax" };
                for (int k = 0; k < 3; k++) {
                    d->shell_vel[k] = lfc_float(&l, (int)i, SV[k], 0);
                    d->shell_rmin[k] = lfc_float(&l, (int)i, SN[k], 0);
                    d->shell_rmax[k] = lfc_float(&l, (int)i, SX[k], 0);
                }
                d->shell_joint = eagl_skel_find(&d->model.skel, "JO_Shell_emit");
            }
            char f1[96], f2[96]; /* the hands' and the object's files, while the archive is open */
            snprintf(f1, sizeof(f1), "ViewModel/%s/%sHands:Idle", d->folder, d->folder);
            snprintf(f2, sizeof(f2), "ViewModel/%s/%s:Idle", d->folder, d->folder);
            int files = (aso_file(f1) != NULL) + (aso_file(f2) != NULL);
            { /* the punches' file ("ViewModel\<folder>\<folder>Melee:<entry>"), also while it is open */
                char f3[96];
                snprintf(f3, sizeof(f3), "ViewModel/%s/%sMelee:MeleeRight", d->folder, d->folder);
                if (!aso_file(f3)) logf_("weapon definition %s: no %sMelee.aso", d->t.name, d->folder);
            }
            { /* the meat shield's file ("<folder>Meatshield:<entry>") */
                char f4[96];
                snprintf(f4, sizeof(f4), "ViewModel/%s/%sMeatshield:MeatHit", d->folder, d->folder);
                if (!aso_file(f4)) logf_("weapon definition %s: no %sMeatshield.aso", d->t.name, d->folder);
            }
            d->ok = 1;
            nok++;
            logf_(
                "weapon definition %s (%s, folder %s, files %d/2): clip %d, fire rate %d, muzzle speed %.1f, bullet type %u, "
                "sound %d %s%s, %d per shot, max ammo %d%s%s%s, holsterable %d, muzzle %d particle systems%s",
                d->t.name, wt_name(d->t.type), d->folder, files, d->t.clip_size, d->t.fire_rate, d->t.muzzle_speed,
                (unsigned)d->t.bullet_type, d->t.sound_id,
                0 <= d->t.sound_id && d->t.sound_id < 65 ? FIRE_SND[d->t.sound_id] : "?",
                d->t.sound_loop ? " (loop)" : "", d->t.number_fired, d->t.max_ammo, d->t.unlimited ? ", unlimited" : "",
                d->t.two_handed ? ", two-handed" : "", d->t.projectile ? "" : ", thrown", d->holsterable, d->nmuz,
                d->muz_joint < 0 ? " (no JO_Fire_emit)" : "");
        }
        logf_("player weapons: %d PLAYERWEAPON definitions, %d loaded", g_npwd, nok);
    }
    if (eagl_chars_load_mark) eagl_chars_load_mark("chars: player weapons");
    int mo = lfc_find(&l, eagl_crc32("PLAYERMELEEWEAPON"), 0);
    {
        const uint8_t *on = mo >= 0 ? lfc_rec(&l, mo, "ObjectName") : NULL;
        g_arms_type = on ? rd32(on + 12) : 0;
    }
    if (mo >= 0 && !vm_part(&g_arms, &l, mo)) {
        g_arms.name = "hands";
        const char *mf = lfc_str(&l, mo, "AnimFolder", 0);
        snprintf(g_arms_folder, sizeof(g_arms_folder), "%s", mf ? mf : "");
        { /* the arms' own file (the death animations), loaded while the level's archive is open */
            char r[96];
            snprintf(r, sizeof(r), "ViewModel/%s/%s:DeathBack", g_arms_folder, g_arms_folder);
            logf_("viewmodel: arms folder %s (%s)", g_arms_folder, aso_file(r) ? "loaded" : "missing");
            /* unarmed punches */
            snprintf(r, sizeof(r), "ViewModel/%s/%sMelee:MeleeRight", g_arms_folder, g_arms_folder);
            if (!aso_file(r)) logf_("viewmodel: no %sMelee.aso", g_arms_folder);
            /* the bare hands' grab */
            snprintf(r, sizeof(r), "ViewModel/%s/%sMeatshield:Grab", g_arms_folder, g_arms_folder);
            if (!aso_file(r)) logf_("viewmodel: no %sMeatshield.aso", g_arms_folder);
        }
        g_vm_cam = eagl_skel_find(&g_arms.skel, "JO_meatShieldCam");
        /* the right side's joint set on the arms; the left arm's is its complement */
        static const char *const MR[] = { "character_root", "JO_pelvis",        "JO_lumbar1",
                                          "JO_lumbar2",     "JO_thoracic",      "JO_neck",
                                          "JO_head",        "JO_meatShieldCam", "JO_clavicleScapula_R",
                                          "JO_shoulder_R",  "JO_uparm_R",       "JO_elbow_R",
                                          "JO_loarm_R",     "JO_wrist_R",       "JO_metaThmb_R",
                                          "JO_thmb1_R",     "JO_thmb2_R",       "JO_thumbline_R",
                                          "JO_pnt1_R",      "JO_pnt2_R",        "JO_pnt3_R",
                                          "JO_mid1_R",      "JO_mid2_R",        "JO_mid3_R",
                                          "JO_rng1_R",      "JO_rng2_R",        "JO_rng3_R",
                                          "JO_pnk1_R",      "JO_pnk2_R",        "JO_pnk3_R",
                                          "JO_object_R",    "JO_losleeve_R",    "JO_upsleeve_R" };
        g_mask_r = calloc(g_arms.skel.n ? g_arms.skel.n : 1, 1);
        int nm = 0;
        for (size_t k = 0; k < sizeof(MR) / sizeof(MR[0]); k++) {
            int j = eagl_skel_find(&g_arms.skel, MR[k]);
            if (j >= 0) {
                g_mask_r[j] = 1;
                nm++;
            }
        }
        logf_("viewmodel: masks: %d of %u arms joints on the right side's layer, the rest on the left arm's", nm,
              (unsigned)g_arms.skel.n);
        /* (single player, no carry-over): Weapon1 -> +0x254, Weapon2 -> the right hand, Weapon3 ->
         * the left, each; no right weapon: Weapon1 takes the right hand; "PlayerGrenadeHE" -> +0x260, into an empty
         * left hand with a one-handed
         * right weapon; the attach. Then: the holstered weapon's bullet type gets 9999 more (capped), the
         * right, holstered and left (not grenade) weapons are refilled, and the grenade weapon's inventory
         * gets GrenadeStartCnt (capped by MaxAmunition) */
        player_start_weapons(ps);
        /* the FirstPersonViewScript is created with the player and receives it (0x4e) */
        g_vm_ok = 1;
        memset(&g_fpv, 0, sizeof(g_fpv));
        g_fpv.state = FS_ROOT;
        g_arms_hidden = 0;
        g_arms.comp = -1;
        g_arms.comp_pend = 0;
        /* melee: the MeleeMove objects; the attach and the weapons' equip play the
         * arms' RegisterAnims (its script registers the hands' moves, then it goes on to Idle) and pick the hands'
         * records */
        melee_level();
        vm_arms_own("RegisterAnims", -1, BLEND);
        melee_pick(0);
        melee_pick(1);
        fpv_msg(M_ATTACH);
    }
    logf_("characters: viewmodel %s (arms folder %s, right weapon %s)", g_vm_ok ? "loaded" : "MISSING", g_arms_folder,
          g_slot.r ? g_slot.r->def->folder : "none");
    if (eagl_chars_load_mark) eagl_chars_load_mark("chars: arms, start weapons");
    animobj_level(&l, bpd);
    skj_reset(); /* the skin worker's slots, empty (skinjob.h) */
    logf_("characters: skin worker %s", skj_on ? "on" : "off");
    if (eagl_chars_load_mark) eagl_chars_load_mark("chars: animated objects, skin worker");
#ifdef THIRDPERSON_EXPERIMENT
    /* the multiplayer avatar's data (eagl_avatar.inc; not in the front end), read at every level load from the
     * multiplayer map AV_MAP, DATA/2/2_46 (none of it is in the campaign's levels):
     *  - level.viv: its levelfile.lfc (the character type MPSkin0 names, goldeneye_mp: skeleton, body and head meshes,
     *    textures, .col hit boxes), its *_P.bpd's MPProperties (MPSkin0, the deathCam* tunings), the 36
     *    MultiplayerAvatar*.aso graphs, and which PLAYERWEAPON models are the guns' MP ones (<gun>MP.msh);
     *  - anim.bnk: the avatar's animation bank (held for the level);
     *  - symbols.rtc: only looked for here; main.c reads it with level.viv to build those MP gun meshes. */
    if (ps) av_load(bank_path);
#endif
#ifdef GERA_PROF
    if (eagl_chars_load_note) {
        char ln[256];
        snprintf(ln, sizeof ln,
                 "LOADCHARS mesh reads %.3f s, eagl_skin_load %.3f, GL buffers %.3f, textures %.3f, .aso reads %.3f; "
                 "%d meshes (%d repeat one already loaded), %d .aso files",
                 g_lc_us[0] / 1e6, g_lc_us[1] / 1e6, g_lc_us[2] / 1e6, g_lc_us[3] / 1e6, g_lc_us[4] / 1e6, g_lc_mesh,
                 g_lc_dup, g_lc_aso);
        eagl_chars_load_note(ln);
    }
    memset(g_lc_us, 0, sizeof g_lc_us);
    g_lc_mesh = g_lc_dup = g_lc_aso = g_lc_nn = 0;
#endif
    shd_clear();
    g_lv = NULL;
    g_lfc_tmp = NULL;
    return 0;
}

/* One player step's weapon part.
 * The update clears the fire bits (+0x240 bits 22 / 24); the grenade weapon in the left hand is hidden (+0x3c2) unless
 * it is being deployed (5) or raised (7) (or with the player's +0x240 bit 1: never set in GERA); the hands' cb22 (0xdf)
 * shows it during those. Then (after the fall timer, player_step, whose bits 2 / 10 / 28 test ends: this
 * part has no such test):
 *   the right weapon with no rounds at all, not holsterable, in state 0 (or automatic), not an active
 *   detonator, without bit 28: dropped for the holstered one, then the raise (telegram 0x14);
 *   the left weapon likewise (not the grenade weapon): dropped, the left trigger blocked until it is let go
 *   (+0x283), the raise; and nothing else this step;
 *   otherwise each weapon with an empty clip in state 0 and rounds left gets telegram 0x13 (right) / 0x12 (left): the
 *   automatic reload.
 * Then the components: 0x13 the right trigger, held (every step while it is down)
 * (unless the player's bit 29: telegram 0x10 to itself, bit 22 set, +0x538 / +0x11d4 cleared); 0x1b the left trigger,
 * held -> (not +0x283, none of the bits 18 / 19 / 20 / 0x30000000, a right weapon that is not two-handed:
 * telegram 0x17, bit 24, +0x538 / +0x11d4 = 0); 0x14 the reload button, on its press -> (a right and a left
 * weapon of one type, neither reloading nor full: +0x538 = 1 (dual reload), +0x53c = a random number
 * otherwise +0x538 / +0x11d4 = 0; then telegram 0x11). After them: bit 22 clear -> telegram 0xea; bit 24
 * clear -> telegram 0xeb and bit 27 set; +0x283 is cleared once the left trigger's action is no longer active. The
 * telegrams to the player reach the FirstPersonViewScript. */
void eagl_chars_vm_buttons(int fire_held, int reload_pressed, int fire_left_held) {
    static int was, wasl;
    PW *R = g_slot.r, *L = g_slot.l;
    if (fire_held != was)
        fpv_log("fire button %s (right weapon state %d, clip %d, cooldown %.0f)", fire_held ? "down" : "up",
                R ? R->anim_state : -1, R ? R->gl.clip : 0, R ? R->gl.cooldown : 0.0f);
    if (fire_left_held != wasl && L && L != g_slot.g)
        fpv_log("left trigger %s (left weapon state %d, clip %d, cooldown %.0f)", fire_left_held ? "down" : "up",
                L->anim_state, L->gl.clip, L->gl.cooldown);
    was = fire_held;
    wasl = fire_left_held;
    g_fire_flag = 0;
    g_ph.flags &= ~(0x400000u | 0x1000000u);
    if (g_slot.g && L == g_slot.g && L->anim_state != 5 && L->anim_state != 7) L->hidden = 1;
    if (!g_vm_ok || !g_fpv.have_player) return;
    int skip = 0;
    {
        int raise = 0;
        if (R && pw_total(R) < 1 && !R->holsterable && (R->anim_state == 0 || wt_auto(R)) &&
            !(g_ph.flags & (1u << 28)) && !wpn_active_det(R)) {
            fpv_log("the right weapon is empty: dropped for the holstered one%s",
                    g_slot.h ? "" : " (none: kept)");
            pw_drop_right_empty();
            raise = 1;
        }
        L = g_slot.l;
        if (L && pw_total(L) < 1 && !L->holsterable && (L->anim_state == 0 || wt_auto(L)) && !wpn_active_det(L) &&
            L != g_slot.g) {
            fpv_log("the left weapon is empty: dropped");
            pw_drop_left_empty();
            g_hand.block_l = 1;
            fpv_msg(0x14);
            skip = 1;
        } else if (raise)
            fpv_msg(0x14);
        else {
            R = g_slot.r;
            L = g_slot.l;
            if (R && R->gl.clip == 0 && R->anim_state == 0 && pw_total(R) > 0) fpv_msg(0x13);
            L = g_slot.l;
            if (L && L->gl.clip == 0 && L->anim_state == 0 && pw_total(L) > 0) fpv_msg(0x12);
        }
    }
    (void)skip;
    if (fire_held && !(g_ph.flags & (1u << 29))) {
        fpv_msg(M_FIRE);
        g_fire_flag = 1;
        g_ph.flags |= 0x400000u;
        g_pl.dual_reload = 0;
        g_pl.reload_choice = 0;
    }
    if (fire_left_held && !g_hand.block_l && !(g_ph.flags & (1u << 20 | 1u << 19 | 1u << 18 | 0x30000000u)) &&
        g_slot.r && !g_slot.r->gl.t.two_handed) {
        fpv_msg(0x17);
        g_ph.flags |= 0x1000000u;
        g_pl.dual_reload = 0;
        g_pl.reload_choice = 0;
    }
    /* the controller's 0x1b on the avatar */
    if (fire_left_held) av_left_trigger();
    if (reload_pressed) {
        R = g_slot.r;
        L = g_slot.l;
        fpv_log("reload button (right state %d, clip %d; left state %d, clip %d)", R ? R->anim_state : -1,
                R ? R->gl.clip : 0, L ? L->anim_state : -1, L ? L->gl.clip : 0);
        if (R && L && R->def->otype == L->def->otype && R->anim_state != 5 && L->anim_state != 5 &&
            R->gl.clip != R->gl.t.clip_size && L->gl.clip != L->gl.t.clip_size) {
            g_pl.dual_reload = 1;
            g_pl.anim_index = (g_rand ? g_rand(g_randctx) : 0) & 0x7fffffffu;
            fpv_log("dual reload (animation index %u)", (unsigned)g_pl.anim_index);
        } else {
            g_pl.dual_reload = 0;
            g_pl.reload_choice = 0;
        }
        fpv_msg(0x11);
    }
    if (!(g_ph.flags & 0x400000u)) fpv_msg(0xea);
    if (!(g_ph.flags & 0x1000000u)) {
        fpv_msg(0xeb);
        g_ph.flags |= 0x8000000u;
    }
    /* +0x240 bit 25 (a use press this step: the prompt's or the neck snap's) -> telegram 0x1f again
     * (the prompt record is cleared by now: the root's sends only MSGID_ActivateGuns, which nothing handles),
     * then the bit is cleared */
    if (g_ph.flags & 0x2000000u) fpv_msg(0x1f);
    g_ph.flags &= ~0x2000000u;
    if (g_hand.block_l && !fire_left_held) g_hand.block_l = 0;
}

/* Level start (per player, when play begins): the weapons are equipped and attached to the
 * arms, then the player sends itself 0x14: the draw (IdleState:
 * RaiseRight completion 0x25, gun Raise, state 7; 0x25 -> idle). */
void eagl_chars_level_start(void) {
    if (g_vm_ok) fpv_msg(M_RAISE);
}
/* ------------------------------------------------------------------ the player's health: the host's calls */
/* the (re)spawn: health = the start's Health (<= 0: 1) x PlayerHealthTotal (<= 0: the total), armour = its
 * Armor (< 0: 0) x the armour total; without a start; +0x1254 / +0x1255 cleared. GERA: also the
 * regeneration delay, DeadState's fields, the stun and the fall timer, and after a death IdleState (as
 * multiplayer path). The starts with CarryOverHealthArmorEyeJuice (1_11, 1_41, 1_51, 1_52, 1_55, 1_56) take the
 * previous level's values (not ported: GERA starts every level fresh). */
static void sway_reset(void);
void eagl_chars_player_spawn(const void *start) {
    const BpdObject *o = start;
    sway_reset(); /* first call */
    /* clears +0x541 / +0x550 (no: the weapons are made again), then +0x554 = -1, +0x544 =
     * +0x1f4 = the PlayerTuning's +0x2c (PlayerCameraFOV x 0.5), +0x558 = 0 */
    {
        const BpdObject *tu = g_bpd ? bpd_find(g_bpd, "PlayerTuning", NULL) : NULL;
        g_zoom.on = 0;
        g_zoom.scope = 0;
        g_zoom.eye_crc = 0xffffffffu;
        g_zoom.fov_base = g_zoom.fov = (tu ? bpd_get_float(g_bpd, tu, "PlayerCameraFOV", 70.0f) : 70.0f) * 0.5f;
        g_zoom.st = 0;
    }
    { /* the start's powers (without a start the bits stay), the eye's reset, the MRI */
        uint32_t has = eagl_eye_has();
        if (o)
            has = (bpd_get_int(g_bpd, o, "HasMagneticField", 0) != 0) |
                  (bpd_get_int(g_bpd, o, "HasMagneticShield", 0) != 0) << 1 |
                  (bpd_get_int(g_bpd, o, "HasMagneticControl", 0) != 0) << 2 |
                  (bpd_get_int(g_bpd, o, "HasMRI", 0) != 0) << 3;
        eagl_eye_spawn(has);
    }
    if (o) {
        float h = bpd_get_float(g_bpd, o, "Health", 0.0f);
        if (h <= 0.0f) h = 1.0f;
        float hp = g_pl_hp_total * h;
        if (hp <= 0.0f) hp = g_pl_hp_total;
        g_pl_ag.hp = hp;
        float a = bpd_get_float(g_bpd, o, "Armor", 0.0f);
        if (a < 0.0f) a = 0.0f;
        float ar = g_pl_armor_max * a;
        g_pl_armor = 0.0f <= ar ? ar : 0.0f;
    } else
        ph_health(g_pl_hp_total, NULL);
    int was_dead = g_ph.dead_on || g_ph.respawn;
    g_ph.regen_on = 0;
    g_ph.low = 0;
    g_ph.regen_delay = 0.0f;
    g_ph.stun = 0.0f;
    g_ph.fall = 0.0f;
    viper_off();
    /* (+0x1140) */
    g_ph.dead_on = 0;
    g_ph.dead_faded = 0;
    g_ph.respawn = 0;
    g_ph.blast = 0;
    g_ph.cam_on = 0;
    if (was_dead) {
        g_fpv.timer_on = 0;
        fpv_set_state(FS_IDLE);
    }
    logf_("player: spawned at %s: health %.1f, armour %.1f", o ? o->name : "(no start)", g_pl_ag.hp, g_pl_armor);
    eagl_eye_spawn_end(); /* the end of: an active power deactivated */
}
/* the player's update, its health parts, before the physics step: the fall timer (+0x240 bits
 * 2 / 10 / 28 clear: += v-blanks x 0.0166834; otherwise, at TimeTillFallDamage or more, health - FallTimeVsDamage-
 * Multiplier x the time (a message from the player itself: type -1, application 0), then 0); later the low-health
 * heartbeat: 0 < health < 0.4 x the total during the regeneration delay, HUD_Health_low every (health / threshold) x
 * (0.66 - 0.66) + 0.66 s of clock, with a rumble (stubbed, no motor on the Vita) */
/* GERA: the debug menu's Infinite Reserve Ammo: the weapons in hand and holstered keep a full inventory (MaxAmunition,
 * at most 999, at least a clip); the grenades, which have no reserve, and the unlimited ones are left alone */
static void dbg_ammo_fill(void) {
    PW *const ws[3] = { g_slot.r, g_slot.l, g_slot.h };
    for (int k = 0; k < 3; k++) {
        PW *w = ws[k];
        if (!w || w == g_slot.g || !w->gl.ok) continue;
        const WpnTuning *t = &w->gl.t;
        if (t->unlimited || !inv_owned(t->bullet_type)) continue;
        int full = t->max_ammo > 999 ? 999 : t->max_ammo;
        if (full < t->clip_size) full = t->clip_size;
        if (inv_count(t->bullet_type) < full) inv_set(t->bullet_type, full);
    }
}
void eagl_chars_player_step(int grounded, float vb) {
    if (g_dbg.ammo) dbg_ammo_fill();
    zoom_frame_state();
    /* the active power's (the MRI's lists) */
    eagl_eye_step(g_cam_feet);
    g_ph.clock += vb / 59.94;
    if (!grounded && !(g_ph.flags & (1u << 10 | 1u << 28)))
        g_ph.fall += vb * 0.0166834f;
    else {
        if (g_ph.fall_after <= g_ph.fall) {
            DmgMsg m;
            dmg_init(&m);
            logf_("player: fall damage after %.2f s unsupported: %.1f", g_ph.fall, g_ph.fall_mult * g_ph.fall);
            ph_health(-(g_ph.fall_mult * g_ph.fall), &m);
        }
        g_ph.fall = 0.0f;
    }
    float hp = g_pl_ag.hp, thr = g_pl_hp_total * 0.4f;
    if (0.0f < hp && hp < thr && 0.0f < g_ph.regen_delay &&
        (double)((hp / thr) * (0.66f - 0.66f) + 0.66f) < g_ph.clock - g_ph.beat_t) {
        g_ph.beat_t = g_ph.clock;
        ph_snd("HUD_Health_low");
    }
}
/* (from the post-physics pass, in v-blanks): no health: (+0x240 bits 0x10000400:, not
 * ported); below the total: +0x1255 = below 0.4 of it; the regeneration delay counts down (clearing +0x1254); after it
 * the health gains PlayerHealthRegenerationRate per second, the first step playing HUD_Health_recharge
 * (its handle in +0x1258; its stop at full, sits behind a second "below the total" test and
 * never runs) */
/* ------------------------------------------------------------------ the HUD's player side (eagl_hud.c).
 * The player publishes its HUD variables (binds them by name, computes them each
 * step from the post-physics update), the guns' spread (the same update: the crosshair's
 * DYNCROSSHAIR reads the larger) and the character under the aim (the aim component +0x10e0). Not ported: the eye
 * (eyeJuicePercentage = the eye's +0x3cd through, eyeDraining
 * +0x1a6, the magnetic powers' +0x437 bits; 0 here), the meat shield (+0x3f2, +0x40a: 0) and the zoom (+0x541: 0).
 * eyePowerSelected (+0x3cc) keeps the object's zero. The waypoint arrow comes from
 * the level script's current waypoint. The DYNCROSSHAIR is hidden while easy aim is on (player +0x284, the profile's
 * isAutoAimOn) and the view is not zoomed. */
static int (*g_wp_fn)(void *ctx, float pos[3], int *type);
static void *g_wp_ctx;
void eagl_chars_set_waypoint(int (*fn)(void *ctx, float pos[3], int *type), void *ctx) {
    g_wp_fn = fn;
    g_wp_ctx = ctx;
}
static struct {
    float health, armor, prim, sec, bucket, regen, meat, wpdir, wptype, sqr, wpx, wpy, wpz; /* +0x3ec .. */
    int eyej, eyedr, eyesel, pres, sres, pmin, smin, pact, sact, ngren, wtype, meats, mf, ms, mc, mri;
    char pclip[24], sclip[24]; /* +0x3fc, +0x402 ("%d") */
    const PW *last_r, *last_l; /* +0x47d / +0x47e: the weapons last step */
    float range;               /* the aim component's +0x50: the right weapon's range */
    /* PlayerTuning: PlayerAccuracyCrouch / Walk / Standing /
     * DrawDistance (every level: 0, 0, 0, 30) */
    float pa_crouch, pa_walk, pa_stand, pa_draw;
    float acc_mul; /* +0x490: 1 */
} g_hv = { .wpdir = 0.1f, .wptype = -1.0f, .pa_draw = 30.0f, .acc_mul = 1.0f };
/* (the tuning's Accuracy / MaxRecoil / AccuracyRecover / Recoil are kept in degrees: the loader's x pi / 180) */
#define HUD_DEG 0.017453292f
/* (the player, the weapon, dt in v-blanks): the spread recovers by AccuracyRecover per second down to
 * Accuracy, grows by Recoil x dt on a step that fired (+0x240 bit 1), the movement terms (+0x240 bit 0 crouched, bit 14
 * / 15 / 16 moving; PlayerAccuracy* x dt, 0 in every level), x +0x490, at most MaxRecoil (+0x490 = 1), at least
 * Accuracy */
static float gl_spread(const PW *w, float vb) {
    float dt = vb * 0.0166834f, s = 0.0f;
    const WpnTuning *t = w ? &w->gl.t : NULL;
    /* zoomed (+0x541): the level's Accuracy (+0x78 + 0x10 n, converted) and AccuracyRecover (+0x7c + 0x10 n, not
     * converted by the loader) in place of the tuning's */
    const float *zl = t && g_zoom.on ? t->scope[g_zoom.level & 3] : NULL;
    if (t) {
        float acc = zl ? zl[2] * HUD_DEG : t->accuracy * HUD_DEG;
        s = w->gl.spread - (zl ? zl[3] : t->acc_recover * HUD_DEG) * dt;
        if (acc > s) s = acc;
        /* (GERA, 60 fps) the kick of a step that fired is Recoil x the step: a step shorter than the original's
         * 2-v-blank update takes the 2 v-blanks' kick, so a shot kicks as much at 60 fps (step60.h) */
        if (w->gl.flags & 2) s += t->recoil * HUD_DEG * (step_is_short(vb) ? 2.0f * 0.0166834f : dt);
    }
    int crouch = (g_ph.flags & 1u) != 0;
    if (crouch) s += g_hv.pa_crouch * dt;
    if (g_ph.flags & 0x4000u)
        s += g_hv.pa_walk * dt;
    else if (g_ph.flags & 0x18000u)
        s += g_hv.pa_walk * dt;
    else if (!crouch)
        s += g_hv.pa_stand * dt;
    s *= g_hv.acc_mul;
    if (t) {
        if (g_hv.acc_mul == 1.0f && s > t->max_recoil * HUD_DEG) s = t->max_recoil * HUD_DEG;
        float acc = zl ? zl[2] * HUD_DEG : t->accuracy * HUD_DEG; /* (the zoom read again) */
        if (acc > s) s = acc;
    }
    return s;
}
/* the weapon's range: a ProjectileBullet's FrameLife x Weight (else the thrown tuning's +0x70: 1 here) x the
 * MuzzleSpeed */
static float wpn_range(const PW *w) {
    const BulletDef *d = w->gl.t.projectile ? bullet_def(w->gl.t.bullet_type) : NULL;
    float r = d ? (float)d->frame_life * d->weight : 1.0f;
    return r * w->gl.t.muzzle_speed;
}
/* a ray from the camera along its forward for the range (layer 4, the closest body, collector); the
 * hit body's property 1, dropped when its (an AI) has +0xe94 set. Property 1 is a
 * character, a compartment, a CStaticObj or a composite's bone proxy. Out: the soldier
 * (alive: the AI's +0xe94), or *obj = the placed object whose triangles the ray met first (-1 none). The HUD
 * reads only characters and bone proxies: the compartment's and CStaticObj's / +0xec / +0x128 are (0)
 */
static const Soldier *hud_aim(int *obj) {
    if (obj) *obj = -1;
    if (!g_aim_on || g_hv.range <= 0.0f) return NULL;
    float a[3], b[3];
    for (int k = 0; k < 3; k++) {
        a[k] = g_aim_eye[k];
        b[k] = a[k] + g_aim_fwd[k] * g_hv.range;
    }
    float best = 1.0f, f, n[3];
    int mt = -1, wcp = -1, wh;
    COLL_RAY_TAG(1); /* (profile builds: the ray split) */
    wh = g_wmat ? g_wmat(g_wray_ctx, a, b, 4, &f, n, &mt, &wcp) : g_wray && g_wray(g_wray_ctx, a, b, 4, &f, n);
    COLL_RAY_TAG(0);
    if (wh && f < best)
        best = f;
    else
        wcp = -1;
    const Soldier *hit = NULL;
    for (int i = 0; i < g_nsol; i++) {
        const Soldier *s = &g_sol[i];
        if (!coll_filter(4, s->body_layer)) continue; /* 29, or team 1's 0x33: layer 4 meets both */
        if (!s->Wm || !g_ct[s->ct].nbox || s->ragdoll) continue;
        const float *cp = s->cap; /* the capsule body, unrotated ((0, 0, 1.25) .. 0) */
        float fc, fb;
        int bx;
        if (!hk_ray_capsule_world(a, b, cp, 1.25f, 0.0f, 0.75f, &fc, NULL) || !(fc < best)) continue;
        if (!npc_ray_boxes(s, a, b, &fb, &bx, n) || !(fb < best)) continue;
        best = fb;
        hit = s;
    }
    if (hit) return hit->dead || hit->health <= 0.0f ? NULL : hit; /* (its AI's +0xe94) */
    /* a placed object's triangles (its part: CStaticObj / bone proxy) */
    if (obj && wcp <= -10) *obj = -10 - wcp;
    return NULL;
}
static const Soldier *hud_aim_soldier(void) {
    return hud_aim(NULL);
}
/* second test for a placed object under the aim: a bone proxy's is 0, its the
 * composite's vehicle AI (the VehicleAIComponent +0x1e0), else its turret's AI
 * (the turret component +0x1e4); then that AI's, its team (vehicle AI: +0xb4c,
 * the squad's encounter Team at creation; turret AI: +0x30): 1 the ally (+0x950), else +0x954. No AI (a
 * CStaticObj, a composite without either): neither. The proxy's is 0, so a wreck is still flagged */
static int hud_obj_team(int obj) {
    int v = eagl_vai_index(obj);
    const EaglAgent *ag = v >= 0 ? eagl_vai_agent(v) : NULL;
    if (ag) return ag->team;
    return eagl_veh_turret_team(obj);
}
/* a weapon's meter values (per-hand part) */
static void hud_weapon(const PW *w, float *pct, int *res, int *minres, int *act, char *clip) {
    if (!w) {
        *pct = 0;
        *act = 0;
        *res = 0;
        clip[0] = 0;
        return;
    }
    const WpnTuning *t = &w->gl.t;
    *pct = t->clip_size ? (float)w->gl.clip / (float)t->clip_size * 100.0f : 0.0f;
    *res = inv_count(t->bullet_type);
    if (t->unlimited) *res = 9999;    /* (or the cheat) */
    *act = 1;
    *minres = *res <= t->clip_size;
    snprintf(clip, 24, "%d", w->gl.clip);
}
static float ms_shield_pct(void);
/* tail (the player's, every step under the same gate as below): the
 * left weapon (+0x250), then the right (+0x24c): one not firing (neither 1 nor 2) has its loop sound
 * stopped (with its _END tail); a firing one, unless the weapons are hidden (+0x240 bit 23), gets its loop
 * due (it starts with the next shot). So a loop never outlives the firing states, whichever way they end.
 * (Its first part, the muzzle locators +0x5e0 / +0x620 from the arms' joints, is GERA's elsewhere.) */
static void wpn_loop_step(PW *w) {
    if (!w) return;
    if (w->anim_state != 1 && w->anim_state != 2)
        gl_stop_loop(w);
    else if (!(g_ph.flags & 0x800000u))
        gl_want_loop(w);
}
static void hud_step(float vb) {
    wpn_loop_step(g_slot.l);
    wpn_loop_step(g_slot.r);
    if (g_slot.r) g_slot.r->gl.spread = gl_spread(g_slot.r, vb);
    if (g_slot.l) g_slot.l->gl.spread = gl_spread(g_slot.l, vb);
    /* the right gun logic's +0x2ac clear and the right weapon in state 0: telegram 0x131 (the chamber) */
    if (g_slot.r && !g_slot.r->gl.refilled && g_slot.r->anim_state == 0 && g_vm_ok && g_fpv.have_player) fpv_msg(0x131);
    PW *r = g_slot.r, *l = g_slot.l;
    g_hv.health = g_pl_hp_total > 0.0f ? g_pl_ag.hp / g_pl_hp_total * 100.0f : 0.0f;
    g_hv.armor = g_pl_armor_max > 0.0f ? g_pl_armor / g_pl_armor_max * 100.0f : 0.0f;
    /* x 100 into +0xfc8 ("meatshieldArmorPercentage": the red ALPHAMETER reads 0..100),
     * then 0 when the health percentage (+0xfb0) is 0 (a NaN health keeps it) */
    g_hv.meat = (float)((double)ms_shield_pct() * 100.0);
    if (g_hv.health == 0.0f) g_hv.meat = 0.0f;
    g_hv.regen = (g_ph.regen_delay_t > 0.0f ? 1.0f - g_ph.regen_delay / g_ph.regen_delay_t : 1.0f) * 100.0f;
    if (99.0f < g_hv.health) g_hv.regen = 0.0f;
    g_hv.wtype = 0;
    int pclip = 0, sclip = 0;
    hud_weapon(r, &g_hv.prim, &g_hv.pres, &g_hv.pmin, &g_hv.pact, g_hv.pclip);
    if (r) {
        if (r->gl.t.two_handed) g_hv.wtype = 1;
        if (1 < r->gl.t.max_zoom) g_hv.wtype = 4;
        /* zoomed (the BlackMaskAnchor's key: weaponType == 5) */
        if (g_zoom.on) g_hv.wtype = 5;
        pclip = r->gl.clip;
    }
    hud_weapon(l, &g_hv.sec, &g_hv.sres, &g_hv.smin, &g_hv.sact, g_hv.sclip);
    if (l) sclip = l->gl.clip;
    if (g_hv.last_r != r || g_hv.pres + pclip == 0) {
        g_hv.pact = 0;
        g_hv.last_r = r;
    }
    if (g_hv.last_l != l || g_hv.sres + sclip == 0) {
        g_hv.sact = 0;
        g_hv.last_l = l;
    }
    /* the left hand is the grenade weapon (or both none) */
    if (l == g_slot.g && g_hv.wtype == 0) g_hv.wtype = 3;
    g_hv.ngren = 0;
    if (g_slot.g) g_hv.ngren = inv_count(g_slot.g->gl.t.bullet_type) + g_slot.g->gl.loaded + g_slot.g->gl.clip;
    /* the eye: eyeDraining (+0x698), the powers (+0x10dc bits; the unlock cheat is not there), the energy x
     * 100 / EyeEnergyMax truncated (on the x87), eyePowerSelected (+0xf30) */
    {
        uint32_t has = eagl_eye_has();
        g_hv.eyedr = eagl_eye_draining() != 0;
        g_hv.mf = has & 1;
        g_hv.ms = has >> 1 & 1;
        g_hv.mc = has >> 2 & 1;
        g_hv.mri = has >> 3 & 1;
        float mx = eagl_eye_energy_max();
        g_hv.eyej = mx != 0.0f ? (int)((long double)eagl_eye_energy() / (long double)mx * 100.0L) : 0;
        g_hv.eyesel = eagl_eye_selected();
    }
    g_hv.meats = 0; /* +0x240 bits 20 / 18 (the meat shield): 1, weaponType 1 */
    if (g_ph.flags & (1u << 20 | 1u << 18)) {
        g_hv.meats = 1;
        g_hv.wtype = 1;
    }
    if (g_ph.flags & 2u) {
        g_hv.wtype = 0;
        g_hv.pact = 0;
        g_hv.sact = 0;
    }
    /* the waypoint: without a current, drawn waypoint the direction 0.1 and the type -1; else
     * its Type, the squared distance across the ground, and the arrow's angle: the facing's heading less the
     * waypoint's (atan2(x, y) of the forward row and of the offset, normalised by the full 3D distance), wrapped to
     * [0, 2 pi), turned half a circle with the back quarter-circles pinned to +-pi/2, then wrapped to [-pi, pi] */
    {
        float wp[3];
        int wt = 0;
        if (!g_wp_fn || !g_wp_fn(g_wp_ctx, wp, &wt)) {
            g_hv.wpdir = 0.1f;
            g_hv.wptype = -1.0f;
        } else {
            g_hv.wptype = (float)wt;
            const float *P = g_cam_feet; /* node */
            float dx = wp[0] - P[0], dy = wp[1] - P[1], dz = wp[2] - P[2];
            float l = sqrtf(dz * dz + dx * dx + dy * dy);
            g_hv.sqr = dx * dx + dy * dy;
            if (l != 0.0f) {
                float k = 1.0f / l;
                dx *= k;
                dy *= k;
            }
            float a = atan2f(g_pl_ag.fwd[0], g_pl_ag.fwd[1]) - atan2f(dx, dy); /* (the node's row 1) */
            const float TWO_PI = 6.2831855f, PI_ = 3.1415927f, HALF = 1.5707964f;
            if (a > TWO_PI)
                a -= (float)(int)(a * 0.15915494f) * TWO_PI;
            else if (a < 0.0f)
                a -= (float)(int)(a * 0.15915494f - 1.0f) * TWO_PI;
            if (HALF < a && a < 4.712389f) a = PI_ > a ? HALF : -HALF;
            a -= PI_;
            while (a > PI_) a -= TWO_PI;
            while (a < -PI_) a += TWO_PI;
            g_hv.wpdir = a;
            g_hv.wpx = wp[0];
            g_hv.wpy = wp[1];
            g_hv.wpz = wp[2];
        }
    }
    /* the HUD's reads of the player */
    if (r) g_hv.range = wpn_range(r);
    EaglHudPlayer hp;
    memset(&hp, 0, sizeof(hp));
    memcpy(hp.pos, g_cam_feet, 12);
    hp.fwd[0] = g_pl_ag.fwd[0];
    hp.fwd[1] = g_pl_ag.fwd[1];
    hp.right[0] = g_pl_ag.fwd[1];
    hp.right[1] = -g_pl_ag.fwd[0];
    for (int i = 0; i < 2; i++) {
        const PW *w = i ? l : r;
        if (!w) continue;
        hp.have_gun = 1;
        if (hp.spread < w->gl.spread) hp.spread = w->gl.spread;
        if (hp.spread_base < w->gl.t.accuracy * HUD_DEG) hp.spread_base = w->gl.t.accuracy * HUD_DEG;
    }
    hp.draw_distance = g_hv.pa_draw;
    hp.hide_crosshair = g_auto_aim && !g_zoom.on; /* +0x284 and not zoomed (+0x541) */
    /* +0x550 */
    hp.scope = g_zoom.scope;
    hp.scope_level = g_zoom.level;
    hp.eye_frame = g_zoom.eye;
    hp.eye_new = g_zoom.eye_new;
    hp.eye_crc = g_zoom.eye_crc;
    /* a character's is 0, its itself its AI (+0xea0) and
     * that AI's the team (+0xb4c): 1 an ally (+0x950), else +0x954. A bone proxy: hud_obj_team
     * (so vehicles and turrets get their ally / enemy reticle too, e.g. Pussy Galore's helicopter in 1_33) */
    int aobj = -1;
    const Soldier *s = hud_aim(&aobj);
    if (s)
        hp.target = s->ag ? (s->ag->team == 1 ? 1 : 2) : 0;
    else if (aobj >= 0) {
        int t = hud_obj_team(aobj);
        hp.target = t < 0 ? 0 : t == 1 ? 1 : 2;
    }
    /* SIMPLEMESSAGE enemy_under_aim: a character's: its archetype's NPCMutator 2 or 4 -> its
     * MinibossName (the NPC instance's, a text key's CRC) */
    hp.target_name = 0;
    if (s && s->arch) {
        int mt = bpd_get_int(g_bpd, s->arch, "NPCMutator", 0);
        if (mt == 2 || mt == 4) hp.target_name = (uint32_t)bpd_get_int(g_bpd, s->npc, "MinibossName", 0);
    }
    if (g_slot.g) hp.grenade_rounds = g_slot.g->gl.clip + g_slot.g->gl.loaded;
    hp.has_left = l && l != g_slot.g;
    eagl_hud_set_player(&hp);
}
/* the player's variables by name (after eagl_hud_load), and the tuning's PlayerAccuracy* */
void eagl_chars_hud_bind(void) {
    const BpdObject *tu = g_bpd ? bpd_find(g_bpd, "PlayerTuning", NULL) : NULL;
    if (tu) {
        g_hv.pa_crouch = bpd_get_float(g_bpd, tu, "PlayerAccuracyCrouch", 0);
        g_hv.pa_walk = bpd_get_float(g_bpd, tu, "PlayerAccuracyWalk", 0);
        g_hv.pa_stand = bpd_get_float(g_bpd, tu, "PlayerAccuracyStanding", 0);
        g_hv.pa_draw = bpd_get_float(g_bpd, tu, "PlayerAccuracyDrawDistance", 30.0f);
    }
    g_hv.last_r = g_hv.last_l = NULL;
    eagl_hud_bind_float("sqrDistanceToWaypoint", &g_hv.sqr);
    eagl_hud_bind_float("healthPercentage", &g_hv.health);
    eagl_hud_bind_float("armorPercentage", &g_hv.armor);
    eagl_hud_bind_float("primaryWeaponPercentage", &g_hv.prim);
    eagl_hud_bind_float("bucketCounterPercentage", &g_hv.bucket);
    eagl_hud_bind_float("secondaryWeaponPercentage", &g_hv.sec);
    eagl_hud_bind_float("healthRegenPercentage", &g_hv.regen);
    eagl_hud_bind_float("meatshieldArmorPercentage", &g_hv.meat);
    eagl_hud_bind_int("eyeJuicePercentage", &g_hv.eyej);
    eagl_hud_bind_int("eyeDraining", &g_hv.eyedr);
    eagl_hud_bind_int("eyePowerSelected", &g_hv.eyesel);
    eagl_hud_bind_int("primaryWeaponReserve", &g_hv.pres);
    eagl_hud_bind_int("secondaryWeaponReserve", &g_hv.sres);
    eagl_hud_bind_int("primaryWeaponMinReserve", &g_hv.pmin);
    eagl_hud_bind_int("secondaryWeaponMinReserve", &g_hv.smin);
    eagl_hud_bind_int("primaryWeaponActive", &g_hv.pact);
    eagl_hud_bind_int("secondaryWeaponActive", &g_hv.sact);
    eagl_hud_bind_int("numHandGrenade", &g_hv.ngren);
    eagl_hud_bind_int("weaponType", &g_hv.wtype);
    eagl_hud_bind_int("meatShield", &g_hv.meats);
    eagl_hud_bind_int("magneticField", &g_hv.mf);
    eagl_hud_bind_int("magneticShield", &g_hv.ms);
    eagl_hud_bind_int("magneticControl", &g_hv.mc);
    eagl_hud_bind_int("MRI", &g_hv.mri);
    eagl_hud_bind_str("primaryWeaponClipCount", g_hv.pclip);
    eagl_hud_bind_str("secondaryWeaponClipCount", g_hv.sclip);
    eagl_hud_bind_float("wayPointDirection", &g_hv.wpdir);
    eagl_hud_bind_float("wayPointType", &g_hv.wptype);
    eagl_hud_bind_float("waypointxpos", &g_hv.wpx);
    eagl_hud_bind_float("waypointypos", &g_hv.wpy);
    eagl_hud_bind_float("waypointzpos", &g_hv.wpz);
}
static void csa_step(void);
static void ph_regen(float vb);
void eagl_chars_player_post(float vb) {
    /* before the HUD's */
    eagl_eye_update(vb, g_pl_ag.hp, g_view_ok ? g_view_L : NULL);
    hud_step(vb);
    ph_regen(vb);
    csa_step();   /* (the CSA box) */
}
static void ph_regen(float vb) {
    float hp = g_pl_ag.hp;
    if (hp <= 0.0f || !(hp < g_pl_hp_total)) return;
    if (g_pl_hp_total * 0.4f <= hp)
        g_ph.low = 0;
    else if (!g_ph.low)
        g_ph.low = 1;
    float s = vb * 0.0166834f;
    if (0.0f < g_ph.regen_delay) {
        g_ph.regen_delay -= s;
        if (g_ph.regen_delay < 0.0f) g_ph.regen_delay = 0.0f;
        g_ph.regen_on = 0;
        return;
    }
    if (!g_ph.regen_on) {
        g_ph.regen_on = 1;
        g_ph.regen_snd = ph_snd("HUD_Health_recharge");
        logf_("player: health regenerating from %.1f (%.1f/s)", hp, g_ph.regen_rate);
    }
    ph_health(g_ph.regen_rate * s, NULL);
}
/* the movement and aiming parts the health affects, once per step: +0x240 bits 11 / 4 stop the
 * movement altogether (no stun count-down either), bits 21 / 29 zero it, bits 21 / 29 / 12 zero the aiming; the stun
 * (+0x204 > 0) scales the movement by PlayerStunSpeedModifier while counting down in v-blanks (the eye's speed powers,
 * the meat-shield and ladder / zip-line rates are not ported) */
static int ms_rates(float *mv, float *lk);
void eagl_chars_player_move_scale(float vb, float *move, float *look) {
    float mv = 1.0f, lk = 1.0f;
    if (g_ph.flags & (0x800u | 0x10u))
        mv = 0.0f;
    else {
        if (g_ph.flags & 0x20200000u) mv = 0.0f;
        /* x 0.2 for a Viper stun, else the tuning's */
        if (0.0f < g_ph.stun) {
            mv *= g_ph.viper ? 0.200000003f : g_ph.stun_mod;
            g_ph.stun -= vb;
            if (g_ph.viper && !(0.0f < g_ph.stun)) viper_off();
        }
    }
    if (g_ph.flags & 0x20201000u) lk = 0.0f;
    /* the meat shield's rate; otherwise, zoomed with a right weapon, both axes x the level's TurnXSpeedMod
     * (+0x70 + 0x10 n: the executable reads TurnX for the pitch too) */
    if (!ms_rates(&mv, &lk) && g_zoom.on && g_slot.r) lk *= g_slot.r->gl.t.scope[g_zoom.level & 3][0];
    *move = mv;
    *look = lk;
}
float eagl_chars_player_death_time(void) {
    return g_death_t;
}
int eagl_chars_player_death_anim_end(void) {
    int r = g_death_anim_end;
    g_death_anim_end = 0;
    return r;
}
int eagl_chars_player_camera(float M[16]) {
    if (!g_ph.cam_on || g_vm_cam < 0) return 0;
    memcpy(M, g_ph.cam_M, 64);
    return 1;
}
int eagl_chars_player_take_respawn(void) {
    int r = g_ph.respawn;
    g_ph.respawn = 0;
    return r;
}
void eagl_chars_player_invulnerable(int on) {
    if (on)
        g_ph.flags |= 0x40u;
    else
        g_ph.flags &= ~0x40u;
}
uint32_t eagl_chars_player_flags(void) {
    return g_ph.flags;
}
/* +0x1e4: the grenade weapon's (+0x260) gun type; 0 without one (never returns null for a made
 * weapon: the original dereferences it) */
int eagl_chars_grenade_type(uint32_t *type) {
    if (!g_slot.g) return 0;
    *type = gun_otype(g_slot.g);
    return 1;
}
void eagl_chars_player_set_crouched(int on) {
    if (on)
        g_ph.flags |= 1u;
    else
        g_ph.flags &= ~1u;
}
/* the ladder / zip line (eagl_ladder.c): on +0x240, a telegram to the FirstPersonViewScript, the sounds on the player's
 * node, Step_Ladder */
/* +0x240:
 *  - 0x1000: also 0x800000, and the original cleared / set (eagl_hud_on);
 *  - 0x800000 set: the right (+0x24c) and left (+0x250) weapons hidden (+0x3c2 = 1), their loops stopped, +0x3c4 = 0;
 * (the grenade weapon +0x260 hidden, +0x3c4 = 0; its with no left weapon,
 *    a right one whose def +0x119 is 0 and no bit 18: not ported); telegram 0x1d8 to the FirstPersonViewScript; the
 *    hands (+0x25c) hidden; the eye's active flag kept (+0xfa0 = +0x694) and the eye deactivated; the bit
 * set, then the zoom off (which leaves them hidden with the bit);
 *  - 0x800000 cleared: nothing while the health is 0 or less (the bit stays); else the weapons and the hands shown,
 *    the loops stopped, telegram 0x1d8, and the eye active again when it was.
 * Every other bit is only set / cleared. */
static uint8_t g_eye_parked; /* +0xfa0 */
static void lock800_set(void) {
    PW *w[2] = { g_slot.r, g_slot.l };
    for (int k = 0; k < 2; k++)
        if (w[k]) {
            w[k]->hidden = 1;
            gl_stop_loop(w[k]);
        }
    if (g_slot.g) g_slot.g->hidden = 1;
    fpv_msg(0x1d8);
    g_arms_hidden = 1;
    g_eye_parked = (uint8_t)eagl_eye_active();
    eagl_eye_deactivate();
    g_ph.flags |= 0x800000u;
    zoom_set(0); /* after the bit, so the weapons stay hidden */
}
static int lock800_clear(void) {
    if (!(0.0f < g_pl_ag.hp)) return 0;
    PW *w[2] = { g_slot.r, g_slot.l };
    for (int k = 0; k < 2; k++)
        if (w[k]) {
            w[k]->hidden = 0;
            gl_stop_loop(w[k]);
        }
    fpv_msg(0x1d8);
    g_arms_hidden = 0;
    if (g_eye_parked) eagl_eye_activate();
    return 1;
}
void eagl_chars_player_set_flags(uint32_t set, uint32_t clear) {
    if (set & 0x1000u) {
        eagl_hud_set_on(0);
        lock800_set();
    } else if (set & 0x800000u)
        lock800_set();
    if (clear & 0x1000u) {
        if (lock800_clear()) g_ph.flags &= ~0x800000u;
        eagl_hud_set_on(1);
    } else if (clear & 0x800000u) {
        if (!lock800_clear()) clear &= ~0x800000u;
    }
    g_ph.flags = (g_ph.flags | set) & ~clear;
}
int eagl_chars_player_alive(void) {
    return !g_pl_ag_on || 0.0f < g_pl_ag.hp;
} /* > 0 */
int eagl_chars_player_viper(float *stun_vb) {
    if (stun_vb) *stun_vb = g_ph.stun;
    return g_ph.viper;
}
void eagl_chars_fpv_telegram(int id) {
    if (g_vm_ok && g_fpv.have_player) fpv_msg(id);
}
uint32_t eagl_chars_player_sound(uint32_t alias) {
    return g_snd_play && alias ? g_snd_play(alias, NULL) : 0;
}
void eagl_chars_player_sound_stop(uint32_t h) {
    if (g_snd_stop && h) g_snd_stop(h);
}
void eagl_chars_player_step_sound(int kind, int material, float vol, float pitch) {
    mvmt_play(kind, material, NULL, vol, pitch);
}
int eagl_chars_player_speed_mods(float *strafe, float *forward) {
    if (!g_slot.r || !g_slot.r->gl.ok || !g_slot.r->gl.t.two_handed) return 0;
    *strafe = g_slot.r->gl.t.strafe_mod;
    *forward = g_slot.r->gl.t.fwd_mod;
    return 1;
}
void eagl_chars_player_eye(const float feet[3], float yaw, float cam_h, float stand, float eye_offset, float out[3]) {
    float C[3] = { 0.0f, 0.0f, stand }; /* no JO_meatShieldCam: (0, 0, tuning +0x30) */
    if (g_vm_ok && g_vm_cam >= 0) memcpy(C, &g_arms.Wm[g_vm_cam][12], 12); /* its current pose */
    float f = stand != 0.0f ? cam_h / stand : 0.0f;
    /* (x / y: x 0) */
    float t[3] = { C[0] * f - eye_offset * 0.0f, C[1] * f - eye_offset * 0.0f, C[2] * f - eye_offset };
    float y = yaw * (float)M_PI / 180.0f, cy = cosf(y), sy = sinf(y);
    out[0] = feet[0] + cy * t[0] - sy * t[1];
    out[1] = feet[1] + sy * t[0] + cy * t[1];
    out[2] = feet[2] + t[2];
}

/* ------------------------------------------------------------------ update */
static void mat_rows(const BpdObject *o, float M[16]) { /* instance: rotation rows, position (row vectors) */
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) M[4 * r + c] = o->rot[3 * r + c];
        M[4 * r + 3] = 0;
    }
    M[12] = o->pos[0];
    M[13] = o->pos[1];
    M[14] = o->pos[2];
    M[15] = 1;
}
/* the component's update for the masked layers, in the map's order: an active
 * layer's weight rises by 8 x the step to 1, an inactive one's falls to 0; a layer with weight evaluates
 * its graph on its mask's joints, blended with what is there by the weight */
/* the track node's update (ported for the soldiers, npc_step): when its root stops playing - a cross-fade root
 * plays while it fades, then as its new side - the entry the root is in (eagl_graph_entry_now: after a
 * TransitionOperation, the entry it went to) is instantiated again and keeps the old root's listener, so an
 * entry with no MessageOperation at its end plays on in a loop until something else is played (the P90's Fire: two or
 * three c804 shots per 3-frame pass while the trigger is held; the hands' FireRight; WalkRight; the arms' own Idle).
 * An entry ending in a message holds there (msg_hold), sends it to the listener and never stops. The root's stop
 * itself only reaches the provider's (the arms / weapon objects: nothing). Not ported: the 10-attempt guard
 * a new root that is not playing at once leaves the last pose held, as the soldiers'. */
static void vm_track_loop(VmPart *v, VmTrack *t, const EaglGraphEnv *e) {
    if (!t || t->done || t->fading || !t->aso || eagl_graph_playing(t->g)) return;
    int idx = eagl_graph_entry_now(t->g);
    if (idx < 0) idx = t->entry;
    int approx = 0;
    EaglGNode *ng = idx >= 0 ? eagl_graph_start_index(t->aso, t->aso_size, idx, e, &approx) : NULL;
    if (ng) eagl_graph_set_listener(ng, eagl_graph_root_listener(t->g));
    if (ng && eagl_graph_playing(ng)) {
        eagl_graph_free(t->g);
        t->g = ng;
        t->entry = idx;
        v->approx |= approx;
    } else {
        eagl_graph_free(ng);
        t->done = 1;
    }
}
static void pose_layers(VmPart *v, float dt) {
    int n = (int)v->skel.n;
    for (int i = 0; i < 2; i++) {
        if (!v->lay[i].t || !g_mask_r) continue;
        float *w = &v->lay[i].w;
        if (v->lay[i].on) {
            if (*w < 1.0f) *w += dt * 8.0f;
        } else if (0.0f < *w)
            *w -= dt * 8.0f;
        if (*w > 1.0f) *w = 1.0f;
        if (*w <= 0.0f) {
            *w = 0.0f;
            continue;
        }
        if (!v->ltmp) v->ltmp = calloc(n, sizeof(EaglJointPose));
        memcpy(v->ltmp, v->pose, n * sizeof(EaglJointPose));
        EaglGraphEnv e = vm_env(v);
        track_update(v->lay[i].t, &e, dt, v->ltmp, n);
        vm_track_loop(v, v->lay[i].t, &e);
        for (int j = 0; j < n; j++) {
            if ((g_mask_r[j] != 0) != (i == 1)) continue;
            if (*w >= 1.0f) {
                v->pose[j] = v->ltmp[j];
                continue;
            }
            quat_nlerp(*w, v->pose[j].q, v->ltmp[j].q, v->pose[j].q);
            for (int k = 0; k < 3; k++) v->pose[j].p[k] += (v->ltmp[j].p[k] - v->pose[j].p[k]) * *w;
        }
    }
}
static void pose_part(VmPart *v, float dt) {
    if (v->cur) {
        EaglGraphEnv e = vm_env(v);
        track_update(v->cur, &e, dt, v->pose, (int)v->skel.n);
        vm_track_loop(v, v->cur, &e);
    } else
        eagl_skel_rest(&v->skel, v->pose);
    if (v == &g_arms) pose_layers(v, dt);
    eagl_skel_fk(&v->skel, v->pose, v->Wm);
    /* the skin matrices S with the palette rows, in vm_skin (nothing reads S before them) */
}
static float g_last_eye[3];
static int g_have_eye;
static void skin_upload(const SkinGpu *g, SkinInst *in, const float (*S)[16], int nb);
static int skin_inst_prep(const SkinGpu *g, SkinInst *in);
/* a viewmodel part's skin stage (the arms, the hands' weapons): S from the pose_part's joints, then its mesh's
 * palette rows, on the skin worker (skinjob.h; the viewmodel's draw syncs first) or here. m: the mesh model the job
 * reads (a weapon's: its definition's, the same data as its copy's, alive for the level, unlike the weapon object) */
static void vm_skin(VmPart *v, const EaglSkinModel *m) {
    /* (the same part twice in one step: the first one's results first) */
    if (skin_pending(&v->inst)) chars_skin_sync();
    SkjReq r;
    memset(&r, 0, sizeof(r));
    r.ib = (const float (*)[16])v->ib;
    r.W = (const float (*)[16])v->Wm;
    r.nb = (int)v->skel.n;
    r.S = v->S;
    /* (handed over at the sync; v never moves: g_arms, g_pw[]) */
    r.Sp = &v->S;
    if (skin_inst_prep(&v->mesh, &v->inst)) {
        r.mesh[0].m = m;
        r.mesh[0].pal = v->inst.pal;
        r.mesh[0].off = v->inst.off;
        r.mesh[0].palp = &v->inst.pal;
        r.mesh[0].offp = &v->inst.off;
    }
    if (skj_submit(&r)) {
        v->inst.pgen = g_skj_gen;
        return;
    }
    eagl_skin_matrices(r.ib, r.W, r.nb, r.S); /* (here: as pose_part and skin_upload did) */
    if (r.mesh[0].m) {
        eagl_skin_palettes(&v->mesh.m, (const float (*)[16])r.S, r.nb, v->inst.pal, v->inst.off);
    }
}
static int skin_inst_prep(const SkinGpu *g, SkinInst *in);
static void chars_skin_sync(void);
/* LOD by the last camera's distance against LODDistance1/2 (GERA assumption: the selection code, is not
 * fully traced), the distance divided by the magnification while zoomed (d^2 / +0x548^2), then the skin stage
 * for that LOD's body and head: the skin matrices S and the meshes' palette rows. The stage goes
 * to the skin worker (skinjob.h) when it takes it, with its results in place by the next chars_skin_sync, which every
 * reader of S and the palette rows calls first (the draws); else it runs here, as it always did. */
#ifdef GERA_LOG
static void soldier_skin_diag_log(Soldier *s, const float pos[3]);
#endif
/* the skin stage at the soldier's LOD (s->lod): queued on the skin worker, or here when it doesn't take it */
static void soldier_skin_stage(Soldier *s) {
    CharType *c = &g_ct[s->ct];
    /* (a second stage in one step: the first one's results first) */
    if (s->skj_pend) chars_skin_sync();
    SkinGpu *g[2] = { &c->body[s->lod], &c->head[s->lod] };
    SkinInst *in[2] = { &s->inst[s->lod][0], &s->inst[s->lod][1] };
    SkjReq r;
    memset(&r, 0, sizeof(r));
    r.ib = (const float (*)[16])c->ib;
    r.W = (const float (*)[16])s->Wm;
    r.nb = (int)c->skel.n;
    r.S = s->S;
    /* the fields that hold the targets: the sync hands the worker's buffers over through them. g_sol's records
     * move only after a sync (the realloc at a soldier's creation and sol_remove_unseen's compaction sync first) */
    r.Sp = &s->S;
    for (int k = 0; k < 2; k++)
        if (skin_inst_prep(g[k], in[k])) {
            r.mesh[k].m = &g[k]->m;
            r.mesh[k].pal = in[k]->pal;
            r.mesh[k].off = in[k]->off;
            r.mesh[k].palp = &in[k]->pal;
            r.mesh[k].offp = &in[k]->off;
        }
    /* (optional, the worker only) the shadow silhouette's LOD (eagl_chars_draw_silhouette: the lowest loaded) when it
     * is not the drawn one, for a level with shadows: rows draw_silhouette would otherwise make while drawing */
    s->sil_done[0] = s->sil_done[1] = 0;
    int L = 2;
    while (L > 0 && !c->body[L].ok) L--;
    s->sil_lod = (uint8_t)L;
    if (g_silp && skj_on && !s->hidden && L != s->lod) {
        SkinGpu *gs[2] = { &c->body[L], &c->head[L] };
        for (int k = 0; k < 2; k++)
            if (skin_inst_prep(gs[k], &s->sil[k])) {
                r.mesh[2 + k].m = &gs[k]->m;
                r.mesh[2 + k].pal = s->sil[k].pal;
                r.mesh[2 + k].off = s->sil[k].off;
                r.mesh[2 + k].palp = &s->sil[k].pal;
                r.mesh[2 + k].offp = &s->sil[k].off;
                r.mesh[2 + k].opt = 1;
                r.mesh[2 + k].done = &s->sil_done[k];
            }
    }
    if (skj_submit(&r)) {
        s->skj_pend = 1;
        memcpy(s->skj_pos, &s->M[12], 12);
        for (int k = 0; k < 2; k++) {
            in[k]->pgen = g_skj_gen;
            s->sil[k].pgen = g_skj_gen;
        }
        return;
    }
    /* here: the same functions in the same order as the worker's skj_stage (S, the body's rows, the head's) */
    eagl_skin_matrices(r.ib, r.W, r.nb, r.S);
    PMK("skin: body");
    if (r.mesh[0].m) eagl_skin_palettes(r.mesh[0].m, (const float (*)[16])r.S, r.nb, r.mesh[0].pal, r.mesh[0].off);
    PMK("skin: head");
    if (r.mesh[1].m) eagl_skin_palettes(r.mesh[1].m, (const float (*)[16])r.S, r.nb, r.mesh[1].pal, r.mesh[1].off);
#ifdef GERA_LOG
    soldier_skin_diag_log(s, &s->M[12]);
#endif
}
static void soldier_skin(Soldier *s) {
    CharType *c = &g_ct[s->ct];
    float d = 0;
    if (g_have_eye) {
        float dx = s->M[12] - g_last_eye[0], dy = s->M[13] - g_last_eye[1], dz = s->M[14] - g_last_eye[2];
        d = sqrtf(dx * dx + dy * dy + dz * dz);
        if (g_zoom.on && g_zoom.mag > 0.0f) d /= g_zoom.mag;
    }
    s->lod = d < c->lod[0] ? 0 : d < c->lod[1] ? 1 : 2;
    if (!c->body[s->lod].ok) s->lod = 0;
    soldier_skin_stage(s);
}
#ifdef GERA_LOG
static void skin_diag(const SkinGpu *g, const SkinInst *in);
/* (diagnostics) once a second per soldier, and at once when broken: the palette rows its vertices read (as the
 * program does); pos: where it was at its skin stage */
static void soldier_skin_diag_log(Soldier *s, const float pos[3]) {
    CharType *c = &g_ct[s->ct];
    skin_diag(&c->body[s->lod], &s->inst[s->lod][0]);
    uint32_t bb = g_skin_bad;
    float bm = g_skin_max;
    skin_diag(&c->head[s->lod], &s->inst[s->lod][1]);
    static int n;
    if (bb || g_skin_bad || bm > 1000.0f || g_skin_max > 1000.0f || (n++ % 120) == 0)
        logf_(
            "skin %s lod %d: body palette %u non-finite, max |t| %.1f; head palette %u non-finite, max |t| %.1f; pos (%.2f %.2f %.2f)",
            ((const BpdObject *)s->npc)->name, s->lod, (unsigned)bb, bm, (unsigned)g_skin_bad, g_skin_max, pos[0],
            pos[1], pos[2]);
}
#endif
/* every queued skin stage's results in place (skinjob.h: copied from the worker, or computed here; never a
 * wait). Called first by every reader of the soldiers' S and palette rows (the draws), before a soldier's buffers are
 * freed, and at the start of the characters' update */
static void chars_skin_sync(void) {
    skj_sync();
    g_skj_gen++; /* (no instance pending now) */
    if (!g_skj_gen) g_skj_gen = 1;
    for (int i = 0; i < g_nsol; i++)
        if (g_sol[i].skj_pend) {
            g_sol[i].skj_pend = 0;
#ifdef GERA_LOG
            soldier_skin_diag_log(&g_sol[i], g_sol[i].skj_pos);
#endif
        }
}
/* the shadow casters' deadline: only soldier s's queued stage in place (its silhouette and box read only its
 * own S and rows); the others stay with the worker until the characters' draw syncs them all */
static void chars_skin_sync_one(Soldier *s) {
    if (!s->skj_pend || !s->S) return;
    skj_sync_target(s->S); /* (its slot's r.S is s->S until the sync hands S over) */
    /* (its stage is in place; its instances still hold the
     * generation: a free before the next sync syncs all first) */
    s->skj_pend = 0;
#ifdef GERA_LOG
    soldier_skin_diag_log(s, s->skj_pos);
#endif
}
/* the arms' world matrix (row vectors): world = (v - (0, 0, |C|)) R^T + camera, R = Rz(yaw) Rx(pitch) (column-vector
 * rotation; GERA yaw 0 faces +Y and positive turns towards -X); GERA's camera stands in for M160 x the player */
static float g_vm_eye[3]; /* the camera position vm_place last used */
/* ------------------------------------------------------------------ the gun's movement sway (player +0x11e0 / +0x11e4
 * / +0x11e8, +0x11f0). An offset added to the arms' player-local matrix M1a0's translation (+0x1d0) every
 * post-physics pass (right after rebuilt M1a0), so the arms and the guns they hold lag behind the
 * movement. It is in the player's (yaw) frame, not the camera's: looking up or down, the arms still hang along the
 * camera's up axis (vm_place) but the sway stays horizontal. Fed by the movement step with
 * the step's final strafe / forward amounts, negated, unless +0x11f0; zeroed by the spawn. */
static float g_sway[3];     /* +0x11e0 (right), +0x11e4 (forward), +0x11e8 (always 0) */
static uint8_t g_sway_hold; /* +0x11f0: set it while the weapons are busy */
static float g_sway_w[3];   /* (GERA) the world offset now inside g_vm_M */
static float g_sway_m[3];   /* (GERA) the offset the last added to M1a0 */
/* nothing without a right weapon (+0x24c); its gun logic's tuning (+0x1d0) */
__attribute__((optimize("fp-contract=off"))) static void sway_step(float x, float y, float vb) {
    if (!g_slot.r) return;
    const WpnTuning *t = &g_slot.r->gl.t;
    float rx = t->sw_int_s, ry = t->sw_int_m; /* +0xe0 / +0xe4 */
    x = t->sw_speed_s * 0.1f * x;             /* +0xd0 x, x the input */
    y = t->sw_speed_m * 0.1f * y;             /* +0xd4 */
    float ox = g_sway[0], oy = g_sway[1];
    g_sway[0] = g_sway[0] + x;
    g_sway[1] = g_sway[1] + y;
    if (x == 0.0f) {
        ox = g_sway[0];
        g_sway[0] = 0.0f;
        rx = t->sw_rec_s;
    } /* +0xd8 */
    if (y == 0.0f) {
        oy = g_sway[1];
        g_sway[1] = 0.0f;
        ry = t->sw_rec_m;
    } /* +0xdc */
    float nx = (g_sway[0] - ox) * rx + ox, ny = (g_sway[1] - oy) * ry + oy;
    if (step_is_short(vb)) {
        /* (GERA, 60 fps, step60.h) a step shorter than the original's update: a moving axis gains its x rate x the
         * input for the fraction of the update (linear); a recovering axis keeps (1 - Recover)^(vb / 2) (the update's
         * decay to the same rate per second) */
        float h = step_fraction(vb);
        nx = x == 0.0f ? ox * step_pow(1.0f - rx, vb) : ox + (g_sway[0] - ox) * rx * h;
        ny = y == 0.0f ? oy * step_pow(1.0f - ry, vb) : oy + (g_sway[1] - oy) * ry * h;
    }
    float hi = t->sw_max_s * 0.1f, lo = t->sw_min_s * 0.1f; /* +0xc4 / +0xc0 x */
    float v = hi;
    if (!(nx > hi)) {
        v = 0.0f - lo;
        if (!(v > nx)) v = nx;
    }
    g_sway[0] = v;
    /* +0xc8 / +0xcc (as the instructions read them) */
    hi = t->sw_min_m * 0.1f;
    lo = t->sw_max_m * 0.1f;
    v = hi;
    if (!(ny > hi)) {
        v = 0.0f - lo;
        if (!(v > ny)) v = ny;
    }
    g_sway[1] = v;
    g_sway[2] = 0.0f;
}
/* the offset in the world: x along the player's right, y along its forward (the node's rows 0 / 1) */
static void sway_world(const float v[3], float yaw, float o[3]) {
    float y = yaw * (float)M_PI / 180.0f, cy = cosf(y), sy = sinf(y);
    o[0] = v[0] * cy - v[1] * sy;
    o[1] = v[0] * sy + v[1] * cy;
    o[2] = v[2];
}
/* the movement step's sway (main.c, after player_update; the step returns before it with +0x106
 * clear or bits 0x800 / 0x10, and the controller does not call it while bit 31 holds) */
void eagl_chars_player_sway_move(float strafe, float fwd, float vb) {
    if (!g_sway_hold) sway_step(0.0f - strafe, 0.0f - fwd, vb);
}
/* (the post-physics pass): a hand's weapon reloading (+0x3c4 5), +0x240 bits 28 / 10 /
 * 22, or the right / left weapon or the arms (+0x25c) not idle: and +0x11f0 = 1; else +0x11f0 = 0. Then
 * M1a0's translation += the offset. While the death camera holds (+0x1140) does not rebuild M1a0, so the adds
 * pile up. */
void eagl_chars_vm_sway_post(float vb) {
    if (!g_vm_ok) return;
    PW *r = g_slot.r, *l = g_slot.l;
    uint32_t f = g_ph.flags;
    int busy = (r && r->anim_state == 5) || (l && l->anim_state == 5) || (f & (1u << 28 | 1u << 10 | 1u << 22)) ||
               (r && r->anim_state != 0) || (l && l->anim_state != 0) || g_arms_state != 0;
    if (busy) sway_step(0.0f, 0.0f, vb);
    g_sway_hold = (uint8_t)(busy != 0);
    memcpy(g_sway_m, g_sway, sizeof(g_sway_m));
    float o[3];
    sway_world(g_sway_m, g_pl_yaw, o);
    if (g_ph.cam_on) {
        for (int c = 0; c < 3; c++) {
            g_vm_M[12 + c] += o[c];
            g_arms.pos[c] += o[c];
        }
        return;
    }
    for (int c = 0; c < 3; c++) {
        float d = o[c] - g_sway_w[c];
        g_vm_M[12 + c] += d;
        g_arms.pos[c] += d;
        g_sway_w[c] = o[c];
    }
}
static void sway_reset(void) {
    memset(g_sway, 0, sizeof(g_sway));
    memset(g_sway_m, 0, sizeof(g_sway_m));
    g_sway_hold = 0;
}
static void vm_place(float L, const float eye[3], float yaw, float pitch) {
    memcpy(g_vm_eye, eye, 12);
    float y = yaw * (float)M_PI / 180.0f, p = pitch * (float)M_PI / 180.0f;
    float cy = cosf(y), sy = sinf(y), cp = cosf(p), sp = sinf(p);
    float R[3][3] = { { cy, -sy * cp, sy * sp }, { sy, cy * cp, -cy * sp }, { 0, sp, cp } };
    const float *e = eye; /* the camera: M160 x the player */
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) g_vm_M[4 * r + c] = R[c][r];
        g_vm_M[4 * r + 3] = 0;
    }
    for (int c = 0; c < 3; c++) g_vm_M[12 + c] = e[c] - L * R[c][2];
    g_vm_M[15] = 1;
    /* M1a0 as the last post-physics pass left it: with the sway */
    sway_world(g_sway_m, yaw, g_sway_w);
    for (int c = 0; c < 3; c++) g_vm_M[12 + c] += g_sway_w[c];
}

/* the player node's post-physics pass runs after the world step: the arms
 * are drawn at M1a0 x the player's final matrix, so they follow the lift snap's move of the player (GERA placed them
 * before it: on a descending lift they were drawn up to a frame's descent above the camera, bobbing as the snap and
 * the support check alternate) */
void eagl_chars_vm_follow(const float eye[3]) {
    if (!g_vm_ok || g_ph.cam_on) return; /* (the meat-shield / death camera is the arms' own) */
    for (int c = 0; c < 3; c++) {
        float d = eye[c] - g_vm_eye[c];
        g_vm_M[12 + c] += d;
        g_arms.pos[c] += d;
        g_vm_eye[c] = eye[c];
    }
}
/* ------------------------------------------------------------------ easy aim (eagl_easyaim.h) */
/* the target's point, its JO_thoracic (the joint's model-space translation, -> +0x138, through its
 * world matrix); a character without a skeleton gives its world translation. (is 0 for characters: the
 * rider substitution does not apply.) */
static void ea_thoracic(const Soldier *s, float P[3]) {
    int j = s->Wm ? eagl_skel_find(&g_ct[s->ct].skel, "JO_thoracic") : -1;
    if (j < 0) {
        P[0] = s->M[12];
        P[1] = s->M[13];
        P[2] = s->M[14];
        return;
    }
    ea_joint_point(&s->Wm[j][12], s->M, P);
}
/* 999999 unless the AI lives (> 0), its JO_thoracic as a 0.1 sphere
 * is not outside the frustum and the ray from the view's position to it on layer 0x1f (
 * with the closest-hit collector) hits nothing; then |position (+0xa0) - the view's position|^2.
 * Layer 0x1f meets layers 0 / 1 / 35 / 37 / 40 and the .cdb types that pair with it: the world's triangles, the placed
 * objects' and the moving ones; not the characters (2, 3, 29, 0x33). GERA's rigid bodies (dropped guns) are not in the
 * ray (their layer is not traced). */
static float ea_score(const Soldier *s, const EaFrustum *f, const float L[16]) {
    if (!s->ag || !(s->ag->hp > 0.0f)) return 999999.0f;
    float P[3];
    ea_thoracic(s, P);
    if (ea_frustum_sphere(f, P, 0.1f) == 1) return 999999.0f;
    const float eye[3] = { L[12], L[13], L[14] };
    float fr, nrm[3];
    COLL_RAY_TAG(2); /* (profile builds: the ray split) */
    int blk = g_wray && g_wray(g_wray_ctx, eye, P, 0x1fu, &fr, nrm);
    COLL_RAY_TAG(0);
    if (blk) return 999999.0f;
    const float pos[3] = { s->M[12], s->M[13], s->M[14] };
    return ea_dist2(pos, eye);
}
/* (single player): the frustum from PlayerTuning through the view L. The last target (+0x18) is
 * kept while its score is below 999999; otherwise every world node (in the tree's order: GERA's soldiers in creation
 * order) whose AI is on team 2 with hit points and scores below the best so far (from 999998): the
 * nearest seen enemy in the frustum. The aim object's +0x18 becomes the result (NULL: none). */
static const Soldier *ea_find(const float L[16]) {
    EaFrustum f;
    ea_frustum(&f, g_ea_fr[0], g_ea_fr[1], g_ea_fr[2], g_ea_fr[3], L);
    const Soldier *r = NULL;
    if (g_ea_target) {
        const Soldier *s = sol_by_agent(g_ea_target);
        if (s && 999999.0f > ea_score(s, &f, L)) r = s;
    }
    if (!r) {
        float best = 999998.0f;
        for (int i = 0; i < g_nsol; i++) {
            const Soldier *s = &g_sol[i];
            if (!s->ag || s->ag->team != 2 || !(s->ag->hp > 0.0f)) continue;
            float sc = ea_score(s, &f, L);
            if (best > sc) {
                best = sc;
                r = s;
            }
        }
    }
    g_ea_target = r ? r->ag : NULL;
    return r;
}
/* (from the player's post-physics pass, after the turn and the camera; the gun logics fire after it):
 * while the player lives, easy aim is on (+0x284) and not zoomed (+0x541). The view
 * L = M160 x the node's world matrix (+0x80, copied before this step's melee turn is applied),
 * orthonormalised; D = the unit vector from L's position to the target's JO_thoracic, else L's forward. A
 * hand's weapon (+0x24c / +0x250) whose tuning has AbleToUseEasyAim gets D as its gun logic's direction;
 * with one, the arms' TurnRight leans towards D (ea_turn). GERA's M160 / M80: the pitch and the camera's offset, the
 * yaw at the feet; with the meat-shield / death camera on, that camera's matrix (the previous step's). */
static void ea_step(const float feet[3], float yaw, float pitch, const float eye[3], float vb) {
    float A[16], B[16], L[16];
    if (g_ph.cam_on) {
        static const float I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
        memcpy(A, I, 64);
        memcpy(B, g_ph.cam_M, 64);
    } else {
        float y1 = yaw * (float)M_PI / 180.0f, c1 = cosf(y1), s1 = sinf(y1);
        float y0 = (yaw - g_mturn_last) * (float)M_PI / 180.0f, c0 = cosf(y0), s0 = sinf(y0);
        float p = pitch * (float)M_PI / 180.0f, cp = cosf(p), sp = sinf(p);
        float dx = eye[0] - feet[0], dy = eye[1] - feet[1], dz = eye[2] - feet[2];
        const float a[16] = { 1, 0, 0, 0, 0, cp, sp, 0, 0, -sp, cp, 0, c1 * dx + s1 * dy, c1 * dy - s1 * dx, dz, 1 };
        const float b[16] = { c0, s0, 0, 0, -s0, c0, 0, 0, 0, 0, 1, 0, feet[0], feet[1], feet[2], 1 };
        memcpy(A, a, 64);
        memcpy(B, b, 64);
    }
    ea_view(A, B, L);
    memcpy(g_view_L, L, 64);
    g_view_ok = 1;
    if (!g_auto_aim || !(g_pl_ag.hp > 0.0f) || g_zoom.on) return;
    float D[3] = { L[4], L[5], L[6] };
    const Soldier *t = ea_find(L);
    if (t) {
        float P[3];
        ea_thoracic(t, P);
        ea_dir(P, L, D);
    }
    PW *const ws[2] = { g_slot.r, g_slot.l };
    int any = 0;
    for (int h = 0; h < 2; h++) {
        if (!ws[h] || !ws[h]->gl.t.easy_aim) continue;
        memcpy(ws[h]->gl.dir, D, 12);
        ws[h]->gl.enabled = 1;
        any = 1;
    }
    static const EaglAgent *logged = (const EaglAgent *)1;
    if (g_ea_target != logged) {
        logged = g_ea_target;
        if (t) { /* (the distance scores: the position to the view's) */
            const float pos[3] = { t->M[12], t->M[13], t->M[14] }, ey[3] = { L[12], L[13], L[14] };
            logf_("easy aim: target %s at %.1f m (frustum far %.0f m)", ((const BpdObject *)t->npc)->name,
                  sqrtf(ea_dist2(pos, ey)), g_ea_fr[3]);
        } else
            logf_("easy aim: target none");
    }
    if (!any) return;
    g_vmv.turn_r = ea_turn(L, D, g_vmv.turn_r, vb);
}
void eagl_chars_set_auto_aim(int on) {
    g_auto_aim = on != 0;
}
int eagl_chars_auto_aim(void) {
    return g_auto_aim;
}

/* the soldiers no longer listed (seen clear) removed: the others let go of them first */
#ifdef GERA_PROF
uint32_t g_rm_stat[2]; /* (profile builds) removed-soldier passes skipped (nothing removed) / run in full */
#endif
static void sol_remove_unseen(int by_spawner) {
    /* the spawners' 0x239 (a restart destroys the objects outright) */
    if (by_spawner)
        for (int i = 0; i < g_nsol; i++) {
            if (g_sol[i].seen || g_sol[i].detached || g_sol[i].destroyed || !g_sol[i].sm) continue;
            {
                /* the spawner's 0x239: the root's for every
                 * state without its own entry (the behaviour ended: the NPCMutator's),
                 * CMagneticFieldState's (0x5c to the player first), CMeatshieldedState's (only
                 * held by an NPC captor, else 0x3b to the holder), CFatalState / CMeleeFatalState ignore it.
                 * (A soldier that destroyed itself, MarkForDestroy or Action_Vanish, got no 0x239: it was gone before
                 * its spawner heard) */
                int keep = eagl_npcsm_is_meatshielded(g_sol[i].sm) && !eagl_npcsm_ms_npc_held(g_sol[i].sm);
                EaglNpcMsg m = { 0x239, NULL, 0, NULL };
                eagl_npcsm_send(g_sol[i].sm, &m);
                if (keep) {
                    g_sol[i].detached = 1;
                    g_sol[i].seen = 1;
                    logf_("soldier %s: let go by its spawner while the player holds it: kept until its death",
                          sol_name(&g_sol[i]));
                }
            }
        }
    /* nothing to remove: the compaction below would copy every record onto itself (7 KB each), set every
     * idx to its own index and npc_rebind() would write the hosts' pointers they already hold, every frame. Skipped
     * only when that is so, checked here for each record (the same fields npc_rebind writes), so the outcome is the
     * same; otherwise the full pass runs as before */
    {
        int all = 1;
        for (int i = 0; i < g_nsol && all; i++) {
            const Soldier *q = &g_sol[i];
            all = q->seen && q->idx == i && q->ai.u == q && (!q->ag || q->ag->u == q) && (!q->sm || q->sm->h.u == q) &&
                  (!q->act || (q->act->h.u == q && q->act->mc == &q->ai.mc));
        }
#ifdef GERA_PROF
        g_rm_stat[all ? 0 : 1]++;
#endif
        if (all) return;
    }
    for (int i = 0; i < g_nsol; i++) {
        if (g_sol[i].seen) continue;
        for (int j = 0; j < g_nsol; j++)
            if (j != i) eagl_npcsm_forget(g_sol[j].sm, g_sol[i].sm, g_sol[i].ag);
        eagl_eye_forget(g_sol[i].ag); /* the field's key) */
        /* (its particles' parent gone) */
        for (int q = 0; q < 8; q++)
            if (g_fpctx[q].key == g_sol[i].ag) g_fpctx[q].key = NULL;
    }
    /* a removed soldier's buffers are freed below, and the records that stay move down: a queued stage holds
     * its record's fields (soldier_skin_stage), so any queued one first */
    for (int i = 0; i < g_nsol; i++)
        if (g_sol[i].skj_pend) {
            chars_skin_sync();
            break;
        }
    int k = 0, *map = malloc((size_t)(g_nsol ? g_nsol : 1) * sizeof(int)); /* removed soldiers */
    for (int i = 0; i < g_nsol; i++) {
        if (map) map[i] = g_sol[i].seen ? k : EAGL_OWNER_GONE;
        if (g_sol[i].seen) {
            g_sol[k] = g_sol[i];
            g_sol[k].idx = k;
            k++;
            continue;
        } /* (idx follows the record) */
        if (g_sol[i].sq && g_sol[i].ag) eagl_squad_remove(g_sol[i].sq, g_sol[i].ag);
        for (int q = 0; q < 4; q++) gun_pfx_kill(&g_sol[i].gun[q]); /* the guns' destructor */
        if (g_vo_on) {                                              /* the handles' weak references to it */
            if (g_vo.speaker_gone) g_vo.speaker_gone(g_sol[i].npc, 0);
            if (g_vo.owner_gone) g_vo.owner_gone(g_sol[i].npc);
        }
        /* GERA: the node is freed */
        if (g_sol[i].sm && g_sol[i].sm->claim) eagl_node_claim(&g_sol[i].sm->claim, NULL);
        /* the aim object's weak reference */
        if (g_sol[i].ag && g_ea_target == g_sol[i].ag) g_ea_target = NULL;
        if (g_sol[i].ag) {
            eagl_hear_forget(g_sol[i].ag);
            eagl_percept_agent_unlink(g_sol[i].ag);
            free(g_sol[i].ag);
        }
        free(g_sol[i].hear);
        free(g_sol[i].sm);
        eagl_play_stop(&g_sol[i].play.pb);
        track_free(g_sol[i].trk);
        free(g_sol[i].act);
        for (int l = 0; l < 3; l++)
            for (int h = 0; h < 2; h++) skin_inst_free(&g_sol[i].inst[l][h]);
        for (int h = 0; h < 2; h++) skin_inst_free(&g_sol[i].sil[h]);
        eagl_ragdoll_free(&g_sol[i].rd);
        free(g_sol[i].pose);
        free(g_sol[i].Wm);
        free(g_sol[i].S);
        if (g_sol[i].px) {
            if (g_cw) coll_char_remove(g_cw, g_sol[i].px);
            free(g_sol[i].px);
        }
    }
    /* the thrown objects' owners are soldier indices (handle in the original): renumbered with the array, a
     * removed soldier's to EAGL_OWNER_GONE (still an NPC's for the settle time; matches no soldier) */
    if (map && k != g_nsol) eagl_thrown_owner_remap(map, g_nsol);
    free(map);
    g_nsol = k;
    npc_rebind();
}
static void animobjs_step(float dt);
void eagl_chars_update(const void *const *npcs, int n, const float feet[3], float yaw, float pitch, const float eye[3],
                       float stand, float dt) {
    g_cframe++;
    g_mel_yaw = yaw;
    if (!g_bpd) return; /* eagl_chars_init not run */
    guns_light_track(); /* the proximity pass, before the world update */
    /* the player node's: this step's translation - the previous one (the thrown weapons' speed) */
    for (int k = 0; k < 3; k++) g_pl_disp[k] = g_prev_feet_ok ? feet[k] - g_prev_feet[k] : 0.0f;
    memcpy(g_prev_feet, feet, 12);
    g_prev_feet_ok = 1;
    g_ai_clock += dt; /* GERA stand-in for the AI clocks */
    if (g_pl_ag_on) {
        /* AIPlayer; its = the player's: NPC vision then looks at the
         * player's feet + 0.8 instead of + 1.5 */
        eagl_percept_kin(&g_pl_ag, feet, yaw * (float)M_PI / 180.0f, (g_ph.flags & 1u) != 0);
        /* AIPlayer step: the pressure volume at the player's position, along its forward axis */
        if (g_pl_ag.pv.on) eagl_percept_pvol_place(&g_pl_ag, g_pl_ag.pos, g_pl_ag.fwd);
        melee_target_step(); /* every fourth step */
    }
    chars_skin_sync(); /* (none pending: the last frame's draw took them) */
    PMK("characters: the soldiers' updates");
    /* the script's soldiers, then the detached ones (no longer any spawner's, alive until their death destroys them) */
    const void **all = NULL;
    int nl = n;
    {
        int nd = 0;
        for (int i = 0; i < g_nsol; i++)
            if (g_sol[i].detached && !g_sol[i].destroyed) nd++;
        if (nd && (all = malloc((size_t)(n + nd) * sizeof(*all)))) {
            memcpy(all, npcs, (size_t)n * sizeof(*all));
            for (int i = 0; i < g_nsol; i++)
                if (g_sol[i].detached && !g_sol[i].destroyed) all[nl++] = g_sol[i].npc;
            npcs = (const void *const *)all;
        } else
            nl = n;
    }
    for (int i = 0; i < g_nsol; i++) g_sol[i].seen = 0;
    for (int k = 0; k < nl; k++) {
        PMK("characters: soldier lookup"); /* (profiling: was billed to the previous "done") */
        const BpdObject *o = npcs[k];
        Soldier *s = NULL;
        /* (a spawner may make the same NPC instance again meanwhile) */
        int want_detached = k >= n;
        for (int i = 0; i < g_nsol; i++)
            if (g_sol[i].npc == o && g_sol[i].detached == want_detached) {
                s = &g_sol[i];
                break;
            }
        if (!s && want_detached) continue;
        if (!s) { /* created: its type and the archetype's idle */
            PMK("characters: a soldier created");
            const char *crp = bpd_str(o, "ChildType");
            int ct = -1;
            for (int i = 0; crp && i < g_nct; i++)
                if (g_ct[i].type == crp_type(crp) && g_ct[i].ok) ct = i;
            if (ct < 0) continue;
            if (g_nsol == g_capsol) {
                /* (queued stages hold their records' fields: before they move) */
                chars_skin_sync();
                g_capsol = g_capsol ? g_capsol * 2 : 16;
                g_sol = realloc(g_sol, g_capsol * sizeof(Soldier));
                npc_rebind();
            }
            s = &g_sol[g_nsol++];
            memset(s, 0, sizeof(*s));
            s->npc = o;
            s->ct = ct;
            eagl_irr_reset(&s->irr);
            CharType *c = &g_ct[ct];
            s->pose = calloc(c->skel.n, sizeof(EaglJointPose));
            s->Wm = calloc(c->skel.n, 64);
            s->S = calloc(c->skel.n, 64);
            const BpdObject *ar = bpd_named(bpd_str(o, "ArchetypeFile"));
            const BpdObject *as = ar ? bpd_named(bpd_str(ar, "AnimationFile")) : NULL;
            const char *idle = as ? bpd_str(as, "IdleAnimation") : NULL;
            snprintf(s->idle, sizeof(s->idle), "%s", idle ? idle : "");
            s->play.done = 1; /* the stand state picks the idle */
            mat_rows(o, s->M);
            s->idx = g_nsol - 1;
            npc_create(s, as);
            PMK("characters: a soldier created: end");
            logf_("characters: soldier %s created (type %08x, idle %s)", o->name, (unsigned)c->type, s->idle);
        }
        s->seen = 1;
        /* GERA: the debug menu's Stop Enemy AI: held as it is, no update */
        if (g_dbg.freeze && s->dbg_upd) continue;
        s->dbg_upd = 1; /* (a soldier made while it is on gets its first update) */
        PMK("characters: voice position and lip sync");
        /* its sounds follow it (SndLib's tracker); the lip sync */
        if (g_vo_on) {
            if (g_vo.owner_pos) g_vo.owner_pos(s->npc, s->pos);
            uint32_t h = g_vo.handle ? g_vo.handle(s->npc) : 0;
            float w;
            if (h && g_vo.lip && g_vo.lip(h, &w)) s->lip = w;
        }
        WDS(o->name, "npc_step");
        npc_step(s, dt);
        WDS(o->name, "npc_pose");
        npc_pose(s, dt);
        WDS(o->name, "npc_weapons");
        npc_weapons(s, dt * 59.94f); /* the guns, after the animation */
        npc_aftermath(s, dt * 59.94f);
        WDS(o->name, "skin: matrices");
        soldier_skin(s);                             /* (the skin worker's, or here: skinjob.h) */
        WDS(o->name, "characters: irradiance");      /* (was "done") */
        eagl_irr_update(&s->irr, dt * 59.94f);       /* in the object update */
        eagl_irr_track(&g_irrv, &s->irr, &s->M[12]); /* NPC enter / exit 0x15e / 0x15f */
    }
    free(all);
    PMK("characters: anim objects"); /* (profiling: was billed to the last soldier's "done") */
    animobjs_step(dt);               /* eBinding_AnimatedMech objects */
    PMK("characters: removed soldiers");
    sol_remove_unseen(1);
    PMK("chars_update: player aim and projectiles");
    /* the player's aim (GERA: the camera; forward = Rz(yaw) Rx(pitch) (0, 1, 0)) and the projectiles (each an object
     * of the world's update) */
    {
        float y = yaw * (float)M_PI / 180.0f, p = pitch * (float)M_PI / 180.0f;
        g_aim_fwd[0] = -sinf(y) * cosf(p);
        g_aim_fwd[1] = cosf(y) * cosf(p);
        g_aim_fwd[2] = sinf(p);
        memcpy(g_aim_eye, eye, 12); /* the camera object (M160 x the player) */
        memcpy(g_cam_feet, feet, 12);
        g_aim_on = 1;
    }
    /* viewmodel. The player keeps the camera's player-local matrix M160 (+0x160; the camera object is attached
     * with it) and the arms' M1a0 (+0x1a0; attached with it), both rebuilt every step: M1a0 = M160 moved by -|C| along
     * M160's z axis, C = the arms' JO_meatShieldCam in their model
     * space. The arms therefore hang |C| below the camera along its up axis, turning with it.
     * GERA's camera stands in for M160 x the player's matrix; its height is still GERA's.
     */
    eagl_irr_update(&g_vm_irr, dt * 59.94f);
    if (eagl_irr_track(&g_irrv, &g_vm_irr, feet)) /* player enter / exit 0x160 / 0x161 */
    {
        /* the target, without the transition */
        float c[27];
        EaglIrrSampler t = g_vm_irr;
        t.old = -1;
        memcpy(c, eagl_irr_sample(&g_irrv, &t, feet), sizeof(c));
        logf_(
            "characters: player light volumes %d %d %d %d (transition %.2f s); target L0 %.3f %.3f %.3f a %.3f b %.3f",
            g_vm_irr.list[0], g_vm_irr.list[1], g_vm_irr.list[2], g_vm_irr.list[3], g_vm_irr.rem, c[0], c[1], c[2],
            c[3], c[6]);
    }
    if (g_vm_ok) {
        PMK("viewmodel: animation and gun logic");
        memcpy(g_cam_feet, feet, 12);
        /* the objects' world positions at the start of their update (places the object, then
         * the animation advances and fires its events): the arms at M1a0 x player with the last pose's |C|, the
         * weapon at their JO_object_R; their attached sounds follow */
        g_ph.last_pitch = pitch;
        /* (death branch keeps M1a0) */
        if (!g_ph.cam_on) vm_place(g_vm_L > 0 ? g_vm_L : stand, eye, yaw, pitch);
        memcpy(g_arms.pos, &g_vm_M[12], 12);
        g_pl_yaw = yaw;
        for (int h = 0; h < 2; h++) { /* the weapons at the arms' JO_object_R / JO_object_L */
            PW *w = h ? g_slot.l : g_slot.r;
            int jo = pw_joint(w);
            if (!w || jo < 0) continue;
            const float *A = &g_arms.Wm[jo][12];
            for (int c = 0; c < 3; c++)
                w->v.pos[c] = A[0] * g_vm_M[c] + A[1] * g_vm_M[4 + c] + A[2] * g_vm_M[8 + c] + g_vm_M[12 + c];
            vm_sounds_follow(&w->v);
        }
        vm_sounds_follow(&g_arms);
        fpv_step(dt, g_vmv.moving);
        pose_part(&g_arms, dt);
        if (g_slot.r) pose_part(&g_slot.r->v, dt);
        if (g_slot.l) pose_part(&g_slot.l->v, dt);
        wpn_muzzle(g_slot.r);
        wpn_muzzle(g_slot.l);
        /* the end of the weapon's update: the gun logic's muzzle and direction from the aim object (GERA: the muzzle is
         * taken at the shot, the direction here) */
        {
            PW *const ws[3] = { g_slot.r, g_slot.l, g_slot.g };
            for (int k = 0; k < 3; k++)
                if (ws[k]) memcpy(ws[k]->gl.dir, g_aim_fwd, 12);
            /* runs only while the weapon is drawn (+0x3c0): +0x220 = the aim object's translation
             * + (0, 0, FirePointZOffset). GERA keeps it for the light-volume tracking (guns_light_track) */
            for (int k = 0; k < 3; k++)
                if (ws[k] && ws[k]->drawn) {
                    memcpy(ws[k]->fire_pt, g_aim_eye, 12);
                    ws[k]->fire_pt[2] += ws[k]->gl.t.fire_z;
                }
        }
        fpv_completions();
        /* the player's post-physics pass comes before the gun logics': its easy aim
         * */
        /* (the update's v-blanks, as the gun logics' below) */
        ea_step(feet, yaw, pitch, eye, (float)(int)(dt * 59.94f + 0.5f));
        /* each gun logic is its own world object, updated after its weapon (created after it): the hands'
         * weapons and the grenade weapon */
        {
            float vb = (float)(int)(dt * 59.94f + 0.5f);
            gl_update(g_slot.r, vb);
            if (g_slot.l != g_slot.r) gl_update(g_slot.l, vb);
            if (g_slot.g && g_slot.g != g_slot.l) gl_update(g_slot.g, vb);
        }
        float L = stand; /* no JO_meatShieldCam: C = (0, 0, stand) */
        if (g_vm_cam >= 0) {
            const float *c = &g_arms.Wm[g_vm_cam][12];
            L = sqrtf(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
        }
        g_vm_L = L;
        if (g_ph.cam_on && 0.0f <= g_death_t)
            g_death_t += dt;
        else
            g_death_t = -1.0f;
        if (!g_ph.cam_on)
            vm_place(L, eye, yaw, pitch);
        else if (g_vm_cam >= 0) {
            /* with +0x1140: +0x1e8 levels by AutoLevelRateInRadians; M160 = the arms' JO_meatShieldCam (model
             * space) turned about its own x row, its position kept. GERA: the
             * camera's world = that x the player's yaw frame at the arms' (frozen) root */
            float p = g_ph.cam_pitch, rt = g_ph.auto_level;
            { /* (GERA, 60 fps) AutoLevelRateInRadians is per update: scaled for a step shorter than 2 v-blanks */
                float uvb = (float)(int)(dt * 59.94f + 0.5f);
                if (step_is_short(uvb)) rt = rt * step_fraction(uvb);
            }
            if (0.0f < p) {
                p -= rt;
                if (p < 0.0f) p = 0.0f;
            } else {
                p += rt;
                if (0.0f < p) p = 0.0f;
            }
            g_ph.cam_pitch = p;
            const float *J = g_arms.Wm[g_vm_cam];
            float a[3] = { J[0], J[1], J[2] }, al = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
            if (al != 0.0f)
                for (int k = 0; k < 3; k++) a[k] /= al;
            float c = cosf(p), sn = sinf(p), t = 1.0f - c;
            float R[3][3] = { { a[0] * a[0] * t + c, a[1] * a[0] * t + a[2] * sn, a[2] * a[0] * t - a[1] * sn },
                              { a[0] * a[1] * t - a[2] * sn, a[1] * a[1] * t + c, a[0] * sn + a[2] * a[1] * t },
                              { a[1] * sn + a[2] * a[0] * t, a[2] * a[1] * t - a[0] * sn, a[2] * a[2] * t + c } };
            float Mr[3][3];
            for (int i = 0; i < 3; i++)
                for (int k = 0; k < 3; k++) Mr[i][k] = R[i][0] * J[k] + R[i][1] * J[4 + k] + R[i][2] * J[8 + k];
            float P0[3][3] = { { g_vm_M[0], g_vm_M[1], 0 }, { -g_vm_M[1], g_vm_M[0], 0 }, { 0, 0, 1 } };
            float pl = sqrtf(P0[0][0] * P0[0][0] + P0[0][1] * P0[0][1]);
            if (pl != 0.0f)
                for (int k = 0; k < 2; k++) {
                    P0[0][k] /= pl;
                    P0[1][k] /= pl;
                }
            float *C = g_ph.cam_M;
            for (int i = 0; i < 3; i++) {
                for (int k = 0; k < 3; k++)
                    C[4 * i + k] = Mr[i][0] * P0[0][k] + Mr[i][1] * P0[1][k] + Mr[i][2] * P0[2][k];
                C[4 * i + 3] = 0;
            }
            for (int k = 0; k < 3; k++)
                C[12 + k] = J[12] * P0[0][k] + J[13] * P0[1][k] + J[14] * P0[2][k] + g_vm_M[12 + k];
            C[15] = 1;
        }
        PMK("viewmodel: arms skinning");
        vm_skin(&g_arms, &g_arms.mesh.m);
        for (int h = 0; h < 2; h++) {
            PW *w = h ? g_slot.l : g_slot.r;
            if (w) vm_skin(&w->v, &w->def->model.mesh.m); /* (the definition's mesh: alive for the level) */
        }
    }
#ifdef THIRDPERSON_EXPERIMENT
    /* the multiplayer avatar's node (the scene root's last child from the spawn on, after the soldiers): its first pass
     * (eagl_avatar.inc) */
    PMK("characters: the avatar");
    av_step(dt);
#endif
    /* the projectiles, after every object that fires them (the soldiers above, the player's gun logic): a bullet
     * spawned this step flies this step against the shooter where it stands now (GERA order: a player bullet cast
     * one step later started behind the walking player, 2 mm inside the top of its capsule, and hit it) */
    PMK("projectiles: bullets");
    /* projectile passes: their systems wait a frame */
    if (g_parts) eagl_parts_projectiles(g_parts, 1);
    bullets_step(dt * 59.94f);
    PMK("projectiles: thrown");
    eagl_thrown_update(dt * 59.94f); /* the thrown objects' */
    /* their light volumes' transitions (guns_light_track: the start) */
    guns_light_update(dt * 59.94f);
    if (g_parts) eagl_parts_projectiles(g_parts, 0);
}

/* ------------------------------------------------------------------ draw */
static void mul_cm(const float *a, const float *b, float *o) { /* column-major: o = a x b */
    for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++) {
            float v = 0;
            for (int k = 0; k < 4; k++) v += a[k * 4 + r] * b[c * 4 + k];
            o[c * 4 + r] = v;
        }
}
/* GPU skinning (the default): the pose's palette rows of every method into the instance, at the same point of the game
 * step as the CPU path skinned (so the draw shows this step's pose, as before); the vertex program applies them to the
 * bind-pose positions and normals (SkinGpu buf[0] / buf[3], palette index buf[4]) with the same three dot products per
 * row. Methods sharing a palette share its rows (eagl_skin_palettes). */
static void skin_upload(const SkinGpu *g, SkinInst *in, const float (*S)[16], int nb) {
    if (!skin_inst_prep(g, in)) return;
    eagl_skin_palettes(&g->m, S, nb, in->pal, in->off);
#ifdef GERA_LOG
    skin_diag(g, in);
#endif
}
/* the instance's palette buffers sized for g's mesh (allocated here, on the main thread, before the stage fills them);
 * 0: g not loaded, or no memory (the instance then not drawable) */
static int skin_inst_prep(const SkinGpu *g, SkinInst *in) {
    if (!g || !g->ok) return 0;
    uint32_t rows = eagl_skin_palette_rows(&g->m);
    if (in->n != g->m.nvert || in->nm != g->m.nrm_ || in->rows != rows || !in->pal || !in->off) {
        free(in->pal);
        free(in->off);
        in->pal = malloc((rows ? rows : 1) * 16);
        in->off = malloc((g->m.nrm_ ? g->m.nrm_ : 1) * sizeof(uint32_t));
        in->ok = 0;
        if (!in->pal || !in->off) {
            free(in->pal);
            free(in->off);
            in->pal = NULL;
            in->off = NULL;
            in->n = 0;
            return 0;
        }
        in->n = g->m.nvert;
        in->nm = g->m.nrm_;
        in->rows = rows;
    }
    /* (its rows: by the next chars_skin_sync for a queued stage) */
    in->ok = 1;
    return 1;
}
#ifdef GERA_LOG
static void skin_diag(const SkinGpu *g, const SkinInst *in) {
    if (!g || !g->ok || !in->pal || !in->off || in->nm != g->m.nrm_) return; /* (as skin_upload's early return) */
    /* (diagnostics) the vertices' palette rows (as the program reads them; the unused padding entries hold NaN in the
     * data): non-finite values, and the largest |translation| */
    {
        uint32_t bad = 0;
        float mx = 0;
        for (int r = 0; r < g->m.nrm_; r++) {
            const EaglSkinRM *rm = &g->m.rm[r];
            for (uint32_t v = rm->first; v < rm->first + rm->count; v++) {
                const float (*e)[4] = in->pal + in->off[r] + 3 * g->m.pidx[v];
                for (int k = 0; k < 3; k++)
                    for (int c = 0; c < 4; c++) {
                        if (!isfinite(e[k][c]))
                            bad++;
                        else if (c == 3 && fabsf(e[k][c]) > mx)
                            mx = fabsf(e[k][c]);
                    }
            }
        }
        g_skin_bad = bad;
        g_skin_max = mx;
    }
}
#endif
/* the instance holds this mesh's pose (skin_upload ran for it) */
static int inst_drawable(const SkinGpu *g, const SkinInst *in) {
    if (!g || !g->ok || in->n != g->m.nvert) return 0;
    return in->ok && in->nm == g->m.nrm_;
}
/* the vertex streams of a skinned draw: GPU skinning reads the bind pose (buf[0] / buf[3]) and the palette index
 * (buf[4], attribute 5) */
static void skin_bind_pos(const SkinGpu *g, const SkinInst *in, int with_nrm) {
    (void)in;
    glBindBuffer(GL_ARRAY_BUFFER, g->buf[0]);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, 0);
    if (with_nrm) {
        glBindBuffer(GL_ARRAY_BUFFER, g->buf[3]);
        glVertexAttribPointer(4, 3, GL_FLOAT, GL_FALSE, 0, 0);
    }
    glBindBuffer(GL_ARRAY_BUFFER, g->buf[4]);
    glVertexAttribPointer(5, 1, GL_FLOAT, GL_FALSE, 0, 0);
}
/* method r's palette into the bound program's pal[] (GPU skinning), when it isn't the one the program last got from
 * this draw: *last = the row offset uploaded (~0u: none yet / another program) */
static void skin_pal_set(const SkinGpu *g, const SkinInst *in, int r, GLint loc, uint32_t *last) {
    int np = g->m.rm[r].npal;
    if (np <= 0 || in->off[r] == *last) return;
    glUniform4fv(loc, np * 3, &in->pal[in->off[r]][0]);
    *last = in->off[r];
}
static void draw_skin(const SkinGpu *g, SkinInst *in, const float M[16], const float *P, const float *V,
                      const EaglCharView *v, int fog, const float irr[10][4], float alpha) {
    if (!inst_drawable(g, in)) return;
    /* a row-vector model matrix as a float[16] is the column-major GL matrix of the same transform */
    float VM[16], MVP[16];
    mul_cm(V, M, VM);
    mul_cm(P, VM, MVP);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(3);
    glEnableVertexAttribArray(4);
    glEnableVertexAttribArray(5);
    int cur = -1;
    uint32_t palat = ~0u;
    if (!g->amin && g->m.nrm_ > 0) { /* (lazily: the methods' smallest vertex / texture alphas) */
        SkinGpu *gw = (SkinGpu *)g;
        gw->amin = malloc((size_t)g->m.nrm_ * sizeof(*gw->amin));
        for (int r = 0; gw->amin && r < g->m.nrm_; r++) {
            const EaglSkinRM *rm = &g->m.rm[r];
            int va = 255;
            for (uint32_t i = rm->first; i < rm->first + rm->count && i < g->m.nvert; i++) {
                int a = (int)(g->m.col[i] >> 24);
                if (a < va) va = a;
            }
            /* stage 0: the method's texture, or the 1 x 1 white (alpha 255) drawn in its place */
            int ta = g->tex[r] ? tex_min_alpha(g->tex[r]) : 255;
            gw->amin[r][0] = (int16_t)va;
            gw->amin[r][1] = (int16_t)ta;
        }
    }
    for (int r = 0; r < g->m.nrm_; r++) {
        if (g->hide >> r & 1) continue; /* (its visibility group hidden: skin_hidden) */
        const EaglSkinRM *rm = &g->m.rm[r];
        /* SpecularEnvMap: unused in the data seen */
        int fam = rm->fam == SKIN_LIT ? 0 : rm->fam == SKIN_ENVMAP ? 2 : 1;
        const EaglCptMesh *st = &rm->state;
        /* (see g_prog_nd) the smallest alpha the program can make: Lit clamp(v.a x t0.a) x charA (the
         * clamp keeps v.a x t0.a's lower bound), the others charA */
        int va = g->amin ? g->amin[r][0] : -1, ta = g->amin ? g->amin[r][1] : -1;
        float amin = fam == 0 ? (va >= 0 && ta >= 0 ? (float)(va * ta) / 65025.0f * alpha : -1.0f) : alpha;
        int nd = g_charnd_on && g_prog_nd[fam].p && (!st->st.atest || amin >= (st->st.aref + 2) / 255.0f);
        int copy = nd && st->st.blend && st->st.src == GL_SRC_ALPHA && st->st.dst == GL_ONE_MINUS_SRC_ALPHA &&
                   st->st.eq == GL_FUNC_ADD && !st->st.const_alpha && alpha == 1.0f &&
                   (fam != 0 || (va == 255 && ta == 255));
        g_charnd_total += nd;
        const SkinProg *pr = nd ? &g_prog_nd[fam] : &g_prog[fam];
        if (fam + 3 * nd != cur) {
            glUseProgram(pr->p);
            cur = fam + 3 * nd;
            palat = ~0u;
            glUniformMatrix4fv(pr->mvp, 1, GL_FALSE, MVP);
            glUniformMatrix4fv(pr->mdl, 1, GL_FALSE, M);
            glUniformMatrix4fv(pr->viewm, 1, GL_FALSE, V);
            glUniform4fv(pr->irr, 10, &irr[0][0]);
            glUniform4fv(pr->twk, 1, fam == 0 ? TWK_NORMAL : TWK_SPECIAL);
            glUniform3fv(pr->campos, 1, v->eye);
            glUniform1f(pr->chara, alpha); /* g_pMOHCharacterAlpha.w (1, 1, 1, the fade) */
            glUniform3fv(pr->fogcol, 1, v->fog_rgb);
            glUniform2f(pr->fogrange, v->fog_start, v->fog_end);
            glUniform1f(pr->fogon, fog && v->fog_on ? 1.0f : 0.0f);
        }
        skin_bind_pos(g, in, 1);
        skin_pal_set(g, in, r, pr->pal, &palat);
        glBindBuffer(GL_ARRAY_BUFFER, g->buf[1]);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 0, 0);
        glBindBuffer(GL_ARRAY_BUFFER, g->buf[2]);
        glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, 0, 0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glUniform4fv(pr->kv, 1, rm->vsk[1]);
        glUniform4fv(pr->kp, 1, rm->psk);
        if (copy)
            glDisable(GL_BLEND); /* (an exact copy: see g_prog_nd) */
        else if (st->st.blend) {
            glEnable(GL_BLEND);
            glBlendFunc(st->st.src, st->st.dst);
            glBlendEquation(st->st.eq);
        } else if (alpha < 1.0f) {
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glBlendEquation(GL_FUNC_ADD);
        } else
            glDisable(GL_BLEND);
        if (st->st.cull)
            glEnable(GL_CULL_FACE);
        else
            glDisable(GL_CULL_FACE);
        glDepthMask(st->st.zwrite ? GL_TRUE : GL_FALSE);
        if (pr->aref >= 0) glUniform1f(pr->aref, st->st.atest ? st->st.aref / 255.0f : -1.0f);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, rm->stage1 == 1   ? (g_spec ? g_spec : g_white)
                                     : rm->stage1 == 2 ? (g_envm ? g_envm : g_white)
                                                       : g_white);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, g->tex[r] ? g->tex[r] : g_white);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g->idx);
        glDrawElements(GL_TRIANGLE_STRIP, rm->icount, GL_UNSIGNED_SHORT, (void *)(uintptr_t)(rm->ifirst * 2));
    }
    glDisableVertexAttribArray(0);
    glDisableVertexAttribArray(1);
    glDisableVertexAttribArray(3);
    glDisableVertexAttribArray(4);
    glDisableVertexAttribArray(5);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

/* ------------------------------------------------------------------ the MRI's see-through pass (bucket 5)
 * queues a skinned node a second time into bucket 5 when its +0xa8 has bit 0x20 (the MRI's mark) and
 * not bit 8, and the original finds the viewer in +0x79..+0x7d (single player: the draw's viewer is -1 and an unused
 * slot
 * holds -1, so a marked node always passes); the copy's flags keep bit 0x20. then draws it:
 *  - every GeoPrimState: +0x24 0 (textures off: the original unbinds stages 0..3), +0x10 0x207 (depth ALWAYS, NV097
 * 0x354),
 *    +0x18 0 (no alpha test, 0x300), +0x48 0 (no depth writes, 0x35c); the method's blend (+0x28 / +0x34 / +0x38),
 *    cull and fill stay (every campaign character state is TM_ALPHA + ABM_BLEND);
 *  -: no lights, g_pMOHCharacterAlpha.w = a = (the fade) x 0.1
 *    x (1 - min(d, R) / R), d = |camera (+0xe4 +0xa0) - the character| (a true distance), R = the
 *    MRI's Range (23);
 *  - ComputationIndex 3: Moh3_Skin_*3, the same for all four families: the skinned position, oD0 = 1 (sge), oFog = clip
 *    w; pixel r0.rgb = sat(v0 x 2) + c0.a = 1, r0.a = c0.a (c0 = g_pMOHCharacterAlpha), no final combiner (the hardware
 *    fog). So a white ghost of alpha a, seen through walls.
 * Draw order: bucket 5 holds the copies only (is the one
 * call with 5; the rigid / particle / compartment submits never reach it). The normal item goes to the node's +0x74,
 * which is 7 for every character (the base only switches it between 7 and the held hostage's
 * 0x1e), or 7 / 0x1b while fading. drains the buckets in index order, so every copy is drawn after the
 * compartments' model 0 (3) and the placed objects and guns (4), and **before every character's normal draw** (7), the
 * decals (8) and the compartments' translucent models (9). A visible character's own draw (depth-tested) therefore
 * covers its ghost; only what stays hidden shows white. Among the copies: the heap key is item +0 = the type's model
 * (+0xa0) +0xc, the mesh's __Model inside the loaded .mesh.o, second word 0, i.e. a heap
 * address of the main heap, which survives level switches (no reproducible order). White under ABM_BLEND commutes, so
 * that order only shows through the fog; GERA keeps the soldier order. */
static const char *MRI_VS =
    "attribute vec3 aPos; attribute float aPal; uniform vec4 pal[192]; uniform mat4 mvp; varying float vDist;\n"
    "void main() { int i = int(aPal) * 3; vec4 q = vec4(aPos, 1.0);\n"
    "  gl_Position = mvp * vec4(dot(pal[i], q), dot(pal[i + 1], q), dot(pal[i + 2], q), 1.0); vDist = gl_Position.w; }\n";
static const char *MRI_FS =
    "uniform float charA; uniform vec3 fogCol; uniform vec2 fogRange; uniform float fogOn; varying float vDist;\n"
    "void main() { float f = clamp((fogRange.y - vDist) / (fogRange.y - fogRange.x), 0.0, 1.0);\n"
    "  gl_FragColor = vec4(mix(vec3(1.0), fogCol, (1.0 - f) * fogOn), charA); }\n";
static GLuint g_mrip;
static GLint g_mri_mvp, g_mri_a, g_mri_fogcol, g_mri_fogrange, g_mri_fogon, g_mri_pal;
static void mri_prog(void) {
    if (g_mrip) return;
    GLuint vs = glCreateShader(GL_VERTEX_SHADER), fs = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(vs, 1, &MRI_VS, NULL);
    glCompileShader(vs);
    glShaderSource(fs, 1, &MRI_FS, NULL);
    glCompileShader(fs);
    g_mrip = glCreateProgram();
    glAttachShader(g_mrip, vs);
    glAttachShader(g_mrip, fs);
    glBindAttribLocation(g_mrip, 0, "aPos");
    glBindAttribLocation(g_mrip, 5, "aPal");
    glLinkProgram(g_mrip);
    GLint ok = 0;
    glGetProgramiv(g_mrip, GL_LINK_STATUS, &ok);
    g_mri_mvp = glGetUniformLocation(g_mrip, "mvp");
    g_mri_a = glGetUniformLocation(g_mrip, "charA");
    g_mri_fogcol = glGetUniformLocation(g_mrip, "fogCol");
    g_mri_fogrange = glGetUniformLocation(g_mrip, "fogRange");
    g_mri_fogon = glGetUniformLocation(g_mrip, "fogOn");
    g_mri_pal = glGetUniformLocation(g_mrip, "pal");
    logf_("characters: MRI see-through program (Moh3_Skin_*3): link %s", ok ? "ok" : "FAILED");
}
static void draw_skin_mri(const SkinGpu *g, SkinInst *in, const float M[16], const float *P, const float *V,
                          const EaglCharView *v, float a) {
    if (!inst_drawable(g, in)) return;
    float VM[16], MVP[16];
    mul_cm(V, M, VM);
    mul_cm(P, VM, MVP);
    glUseProgram(g_mrip);
    glUniformMatrix4fv(g_mri_mvp, 1, GL_FALSE, MVP);
    glUniform1f(g_mri_a, a);
    glUniform3fv(g_mri_fogcol, 1, v->fog_rgb);
    glUniform2f(g_mri_fogrange, v->fog_start, v->fog_end);
    glUniform1f(g_mri_fogon, v->fog_on ? 1.0f : 0.0f);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(5);
    skin_bind_pos(g, in, 0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g->idx);
    glDepthFunc(GL_ALWAYS);
    glDepthMask(GL_FALSE);
    uint32_t palat = ~0u;
    for (int r = 0; r < g->m.nrm_; r++) {
        if (g->hide >> r & 1) continue; /* (skin_hidden: the original runs before this pass too) */
        const EaglSkinRM *rm = &g->m.rm[r];
        skin_pal_set(g, in, r, g_mri_pal, &palat);
        const EaglCptMesh *st = &rm->state;
        if (st->st.blend) {
            glEnable(GL_BLEND);
            glBlendFunc(st->st.src, st->st.dst);
            glBlendEquation(st->st.eq);
        } else
            glDisable(GL_BLEND);
        if (st->st.cull)
            glEnable(GL_CULL_FACE);
        else
            glDisable(GL_CULL_FACE);
        glDrawElements(GL_TRIANGLE_STRIP, rm->icount, GL_UNSIGNED_SHORT, (void *)(uintptr_t)(rm->ifirst * 2));
    }
    glDepthFunc(GL_LEQUAL);
    glDisableVertexAttribArray(0);
    glDisableVertexAttribArray(5);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
}
static void chars_draw_mri(const EaglCharView *v) {
    const float R = eagl_eye_mri_range();
    int any = 0;
    for (int i = 0; i < g_nsol && !any; i++) any = g_sol[i].mri && !g_sol[i].hidden;
    if (!any) return;
    mri_prog();
    for (int i = 0; i < g_nsol; i++) {
        Soldier *s = &g_sol[i];
        CharType *c = &g_ct[s->ct];
        if (!s->mri || s->hidden) continue;
        float d =
            sqrtf((v->eye[0] - s->M[12]) * (v->eye[0] - s->M[12]) + (v->eye[1] - s->M[13]) * (v->eye[1] - s->M[13]) +
                  (v->eye[2] - s->M[14]) * (v->eye[2] - s->M[14]));
        float t = R < d ? R : d; /* (min(d, R) / R; R 0 would divide by 0 there) */
        float a = (1.0f - t / R) * (fade_value(s) * 0.1f);
        draw_skin_mri(&c->body[s->lod], &s->inst[s->lod][0], s->M, v->P, v->V, v, a);
        draw_skin_mri(&c->head[s->lod], &s->inst[s->lod][1], s->M, v->P, v->V, v, a);
    }
}

static void animobjs_draw(const EaglCharView *v);
/* (GERA, the fixed physics steps) the frame's draw shows each stepping soldier where its
 * clock says it is now: the physics position, one v-blank behind when a v-blank is carried, moved on by the last step's
 * change per v-blank. Only the node translation (s->M row 3) changes, saved and put back by eagl_chars_draw_end, so
 * everything drawn from the node (body, head, guns, shadows, the eye powers' ghosts) moves with it and the update's
 * readers keep the physics position. At 2 v-blank frames nothing is carried: no change. */
static int g_fs_draw;
#ifdef GERA_HOST
static int g_fs_hn, g_fs_hf, g_fs_hbad;
static float g_fs_hmax;
#endif
void eagl_chars_draw_begin(void) {
    if (g_fs_draw) return;
    g_fs_draw = 1;
    for (int i = 0; i < g_nsol; i++) {
        Soldier *s = &g_sol[i];
        s->fs_saved = 0;
        if (!s->fs.acc || !s->px || s->rd.on || (s->fs_fx[0] == 0.0f && s->fs_fx[1] == 0.0f && s->fs_fx[2] == 0.0f))
            continue;
        float a = (float)s->fs.acc;
        memcpy(s->fs_msave, &s->M[12], 12);
        s->fs_saved = 1;
        for (int k = 0; k < 3; k++) s->M[12 + k] = s->fs_msave[k] + s->fs_fx[k] * a;
#ifdef GERA_HOST
        { /* (host check) how many and how far, every 300 frames */
            float d = sqrtf(s->fs_fx[0] * s->fs_fx[0] + s->fs_fx[1] * s->fs_fx[1] + s->fs_fx[2] * s->fs_fx[2]) * a;
            g_fs_hn++;
            if (d > g_fs_hmax) g_fs_hmax = d;
        }
#endif
    }
#ifdef GERA_HOST
    if (++g_fs_hf % 300 == 0) {
        logf_(
            "characters: fixed steps: draws extrapolated over the last 300 frames %d, the largest %.4f m; s->M written in the draw %d",
            g_fs_hn, g_fs_hmax, g_fs_hbad);
        g_fs_hn = 0;
        g_fs_hmax = 0;
    }
#endif
}
void eagl_chars_draw_end(void) {
    if (!g_fs_draw) return;
    g_fs_draw = 0;
    for (int i = 0; i < g_nsol; i++) {
        Soldier *s = &g_sol[i];
        if (s->fs_saved) {
#ifdef GERA_HOST
            { /* (host check) nothing in the draw may write the node: it would be lost here */
                float a = (float)s->fs.acc;
                for (int k = 0; k < 3; k++) {
                    /* (rounded to float as the store was: x87 hosts) */
                    volatile float w = s->fs_msave[k] + s->fs_fx[k] * a;
                    if (s->M[12 + k] != w) {
                        g_fs_hbad++;
                        break;
                    }
                }
            }
#endif
            memcpy(&s->M[12], s->fs_msave, 12);
            s->fs_saved = 0;
        }
    }
}
void eagl_chars_draw(const EaglCharView *v) {
    /* (the MRI copies and the characters read the palette rows) */
    chars_skin_sync();
    memcpy(g_last_eye, v->eye, 12);
    g_have_eye = 1;
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    /* the opaque bucket (3), then the fading characters in the translucent one (4) with their fade as the
     * character alpha; hidden ones (+0xe98) are not drawn */
    chars_draw_mri(v); /* bucket 5: the MRI copies, before every character (7) */
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < g_nsol; i++) {
            Soldier *s = &g_sol[i];
            CharType *c = &g_ct[s->ct];
            if (s->hidden || (s->fade.mode != 0) != pass) continue;
            if (s->vm_bucket) continue; /* bucket 0x1e: drawn with the viewmodel */
            float irr[10][4], a = fade_value(s);
            /* (cache off: a held gun's cached sample, gun_owner_light, reuses this one) */
            eagl_irr_expand(eagl_irr_sample_cached(&g_irrv, &s->irr, &s->M[12], 0), irr);
            eagl_lights_sh(g_lights, &s->M[12], a, irr); /* the visible lights reaching the node's origin */
            irr_amb(irr, &s->M[12], v->eye);
            draw_skin(&c->body[s->lod], &s->inst[s->lod][0], s->M, v->P, v->V, v, 1, irr, a);
            draw_skin(&c->head[s->lod], &s->inst[s->lod][1], s->M, v->P, v->V, v, 1, irr, a);
        }
    }
    animobjs_draw(v); /* the CAnimObjects' SkinnedRenderNodes (bucket 7 too) */
#ifdef THIRDPERSON_EXPERIMENT
    av_draw(v); /* the multiplayer avatar (eagl_avatar.inc) */
#endif
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_TRUE);
    glUseProgram(0);
}

/* ------------------------------------------------------------------ character shadows (eagl_shadow.h)
 * The soldiers are the scene's shadow casters (type 2:; the player, its weapons and arms are
 * types 0 / 3 / 4, the eye-power holograms type 1, none of them ported as casters). GERA's scene list is the soldier
 * array in its order; hidden soldiers (+0xe98) are not in the scene. */
void eagl_chars_shadow_def(const EaglProjectorDef *d) {
    if (d)
        g_shdef = *d;
    else
        memset(&g_shdef, 0, sizeof(g_shdef));
}
static EaglShadowCaster *g_shc;
static EaglShadow **g_shs;
static int *g_shi, g_nsh, g_capsh;
static EaglShadowFrame g_shf;
/* the inputs: the position, the JO_ball_L / JO_ball_R midpoint in the world, the
 * character's box (half extents 0.375 / 0.3 / 0.8 about (0, 0, 0.8); GERA assumption: carried by the
 * character's matrix) */
static void shadow_caster(const Soldier *s, EaglShadowCaster *c, const EaglShadowView *v) {
    const float *M = s->M;
    memset(c, 0, sizeof(*c));
    c->ok = 1;
    for (int k = 0; k < 3; k++) c->pos[k] = M[12 + k];
    const CharType *ct = &g_ct[s->ct];
    int jl = s->Wm ? eagl_skel_find(&ct->skel, "JO_ball_L") : -1,
        jr = s->Wm ? eagl_skel_find(&ct->skel, "JO_ball_R") : -1;
    if (jl >= 0 && jr >= 0) {
        float x = (s->Wm[jr][12] + s->Wm[jl][12]) * 0.5f, y = (s->Wm[jr][13] + s->Wm[jl][13]) * 0.5f;
        float z = (s->Wm[jr][14] + s->Wm[jl][14]) * 0.5f;
        for (int k = 0; k < 3; k++) c->spt[k] = M[8 + k] * z + M[4 + k] * y + M[k] * x + M[12 + k];
    } else
        memcpy(c->spt, c->pos, 12); /* (the base class's: the position) */
    c->obb[0] = 0.375f;
    c->obb[1] = 0.3f;
    c->obb[2] = 0.8f;
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 3; k++) c->obb[3 + 3 * r + k] = M[4 * r + k];
    for (int k = 0; k < 3; k++) c->obb[12 + k] = 0.8f * M[8 + k] + M[12 + k];
    c->visible = eagl_shadow_obb_in_view(c->obb, v); /* the box against the view */
}
int eagl_chars_shadow_frame(const EaglShadowView *v) {
    if (g_nsol > g_capsh) {
        int cap = g_nsol + 16;
        EaglShadowCaster *a = realloc(g_shc, cap * sizeof(*a));
        if (a) g_shc = a;
        EaglShadow **b = realloc(g_shs, cap * sizeof(*b));
        if (b) g_shs = b;
        int *ix = realloc(g_shi, cap * sizeof(*ix));
        if (ix) g_shi = ix;
        if (!a || !b || !ix) {
            g_nsh = 0;
            return 0;
        }
        g_capsh = cap;
    }
    int n = 0;
    for (int i = 0; i < g_nsol; i++) {
        Soldier *s = &g_sol[i];
        if (s->hidden || !g_ct[s->ct].body[s->lod].ok) continue;
        g_shi[n] = i;
        g_shs[n] = &s->sh;
        shadow_caster(s, &g_shc[n], v);
        n++;
    }
    g_nsh = n;
    eagl_shadow_collect(&g_shf, g_shs, g_shc, n, v);
    for (int k = 0; k < n; k++)                      /* the scene walk: each drawn body node's */
        if (g_shc[k].visible) eagl_shadow_render(g_shs[k], &g_shc[k], v, fade_value(&g_sol[g_shi[k]]));
    return eagl_shadow_slots(&g_shf, g_shs, v);
}
EaglShadowFrame *eagl_chars_shadow_slots_data(void) {
    return &g_shf;
}
EaglShadow *eagl_chars_shadow(int k) {
    return k >= 0 && k < g_nsh ? g_shs[k] : NULL;
}
const EaglShadowCaster *eagl_chars_shadow_caster(int k) {
    return k >= 0 && k < g_nsh ? &g_shc[k] : NULL;
}
float eagl_chars_shadow_radius(int k) { /* the node's model (its current LOD, +0xa0 -> +0xc) +0x98 */
    if (k < 0 || k >= g_nsh) return 0.0f;
    const Soldier *s = &g_sol[g_shi[k]];
    return g_ct[s->ct].body[s->lod].m.sphere[3];
}
/* the silhouette pass (character: the body node and the head node through with
 * the node's +0xa8 bits 0x14): the original takes the last LOD (+0x1a2), runs the skin methods as variant 1 with
 * every GeoPrimState's texture stage off and no irradiance block: colour 0, alpha =
 * the vertex alpha x the character alpha (t0 reads as 1 with no texture); the method's own blend, alpha test and
 * culling. The target has no depth buffer. */
/* GERA: the coarsest LOD is skinned in the vertex program from the method's palette (as the Xbox's own op29 palette
 * registers and stream-4 index), as the normal draw (SKIN_VS) is: the same 3 x 4 rows, the same products */
static const char *SIL_VS =
    "attribute vec3 aPos; attribute vec4 aCol; attribute float aPal; uniform vec4 pal[192];\n"
    "uniform mat4 mvp; uniform float charA; varying float vA;\n"
    "void main() { int i = int(aPal) * 3; vec4 q = vec4(aPos, 1.0);\n"
    "  vec4 p = mvp * vec4(dot(pal[i], q), dot(pal[i + 1], q), dot(pal[i + 2], q), 1.0);\n"
    /* D3D samples a pixel at its integer corner: the image half a texel up and left of GL's (as the glow filter's) */
    "  gl_Position = vec4(p.x + p.w * 0.0078125, p.y - p.w * 0.0078125, p.z, p.w); vA = aCol.a * charA; }\n";
static const char *SIL_FS = "uniform float aRef; varying float vA;\n"
                            "void main() { if (!(vA > aRef)) discard; gl_FragColor = vec4(0.0, 0.0, 0.0, vA); }\n";
static GLint g_sil_mvp, g_sil_a, g_sil_aref, g_sil_pal; /* (g_silp: with the skin instances above) */
void eagl_chars_shadow_gl_init(void) {
    if (g_silp) return;
    GLuint vs = glCreateShader(GL_VERTEX_SHADER), fs = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(vs, 1, &SIL_VS, NULL);
    glCompileShader(vs);
    glShaderSource(fs, 1, &SIL_FS, NULL);
    glCompileShader(fs);
    GLint okv = 0, okf = 0, okp = 0;
    glGetShaderiv(vs, GL_COMPILE_STATUS, &okv);
    glGetShaderiv(fs, GL_COMPILE_STATUS, &okf);
    if (!okv || !okf) {
        logf_("characters: silhouette program: vertex %s, fragment %s", okv ? "ok" : "FAILED", okf ? "ok" : "FAILED");
        return;
    }
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glBindAttribLocation(p, 0, "aPos");
    glBindAttribLocation(p, 3, "aCol");
    glBindAttribLocation(p, 5, "aPal");
    glLinkProgram(p);
    glGetProgramiv(p, GL_LINK_STATUS, &okp);
    logf_("characters: silhouette program: link %s", okp ? "ok" : "FAILED");
    if (!okp) return;
    g_silp = p;
    g_sil_mvp = glGetUniformLocation(p, "mvp");
    g_sil_a = glGetUniformLocation(p, "charA");
    g_sil_aref = glGetUniformLocation(p, "aRef");
    g_sil_pal = glGetUniformLocation(p, "pal");
}
/* pre: this mesh's palette rows for S already made (the skin worker's optional rows, or the drawn LOD's own: the same
 * eagl_skin_palettes values, row off[r] for method r), else NULL: made here per palette as before (eagl_skin_palette, a
 * new one when the method's table or count changes: the same runs eagl_skin_palettes shares, so the same rows) */
static void draw_silhouette(const SkinGpu *g, const float (*S)[16], int nb, const float M[16], const float *P,
                            const float *V, float alpha, const SkinInst *pre) {
    if (!g || !g->ok) return;
    float VM[16], MVP[16];
    mul_cm(V, M, VM);
    mul_cm(P, VM, MVP);
    glUniformMatrix4fv(g_sil_mvp, 1, GL_FALSE, MVP);
    glUniform1f(g_sil_a, alpha);
    glBindBuffer(GL_ARRAY_BUFFER, g->buf[0]);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, 0);
    glBindBuffer(GL_ARRAY_BUFFER, g->buf[2]);
    glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, 0, 0);
    glBindBuffer(GL_ARRAY_BUFFER, g->buf[4]);
    glVertexAttribPointer(5, 1, GL_FLOAT, GL_FALSE, 0, 0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g->idx);
    float pal[64 * 3][4];
    const uint8_t *cur = NULL;
    int curn = -1;
    for (int r = 0; r < g->m.nrm_; r++) {
        if (g->hide >> r & 1) continue; /* (skin_hidden: the shadow pass's draw runs too) */
        const EaglSkinRM *rm = &g->m.rm[r];
        if (rm->pal != cur || rm->npal != curn) { /* the method's palette (inherited from the previous one) */
            if (pre) {
                if (rm->npal > 0) glUniform4fv(g_sil_pal, rm->npal * 3, &pre->pal[pre->off[r]][0]);
            } else {
                int np = eagl_skin_palette(rm, S, nb, pal);
                if (np > 0) glUniform4fv(g_sil_pal, np * 3, &pal[0][0]);
            }
            cur = rm->pal;
            curn = rm->npal;
        }
        const EaglCptMesh *st = &rm->state;
        if (st->st.blend) {
            glEnable(GL_BLEND);
            glBlendFunc(st->st.src, st->st.dst);
            glBlendEquation(st->st.eq);
        } else
            glDisable(GL_BLEND);
        if (st->st.cull)
            glEnable(GL_CULL_FACE);
        else
            glDisable(GL_CULL_FACE);
        glUniform1f(g_sil_aref, st->st.atest ? st->st.aref / 255.0f : -1.0f);
        glDrawElements(GL_TRIANGLE_STRIP, rm->icount, GL_UNSIGNED_SHORT, (void *)(uintptr_t)(rm->ifirst * 2));
    }
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
}
/* caster k's silhouette into the bound 128 x 128 target (cleared by the caller) through the light's P and V
 * (column-major) */
void eagl_chars_draw_silhouette(int k, const float P[16], const float V[16]) {
    if (k < 0 || k >= g_nsh || !g_silp) return;
    Soldier *s = &g_sol[g_shi[k]];
    CharType *c = &g_ct[s->ct];
    chars_skin_sync_one(s); /* (reads its S and rows) */
    if (!s->S) return;
    int L = 2;
    while (L > 0 && !c->body[L].ok) L--;
    PMK("draw: shadow silhouettes: draw");
    glUseProgram(g_silp);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(3);
    glEnableVertexAttribArray(5);
    float a = fade_value(s);
    const float (*S)[16] = (const float (*)[16])s->S;
    /* the rows already made for this LOD this step: the drawn LOD's own, or the skin worker's optional ones */
    const SkinInst *pre[2] = { NULL, NULL };
    const SkinGpu *gl2[2] = { &c->body[L], &c->head[L] };
    for (int h = 0; h < 2; h++) {
        if (!gl2[h]->ok) continue;
        if (L == s->lod)
            pre[h] = inst_drawable(gl2[h], &s->inst[L][h]) && s->inst[L][h].pal ? &s->inst[L][h] : NULL;
        else if (s->sil_done[h] && s->sil_lod == L && s->sil[h].pal && s->sil[h].nm == gl2[h]->m.nrm_)
            pre[h] = &s->sil[h];
    }
    draw_silhouette(&c->body[L], S, c->skel.n, s->M, P, V, a, pre[0]);
    draw_silhouette(&c->head[L], S, c->skel.n, s->M, P, V, a, pre[1]);
    glDisableVertexAttribArray(0);
    glDisableVertexAttribArray(3);
    glDisableVertexAttribArray(5);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glUseProgram(0);
}

/* the screen box of caster k's silhouette as eagl_chars_draw_silhouette draws it through P and V: every
 * vertex of the drawn LOD's methods is rigid on one palette entry (aPal), so the box of each (method, entry)'s
 * bind-space vertices through that entry's rows, M, V, P and SIL_VS's half-texel shift bounds the vertices exactly as
 * the GPU places them (up to float rounding: the caller adds a margin). box: viewport pixels (x0, y0, x1, y1), 0..128
 * from the bottom left. 0: no box (a vertex at or behind the light's eye plane, or nothing to draw). */
static int sil_boxes(SkinGpu *g) {
    if (g->sbox) return 1;
    const EaglSkinModel *m = &g->m;
    int tot = 0;
    for (int r = 0; r < m->nrm_; r++) tot += m->rm[r].npal > 0 ? m->rm[r].npal : 0;
    g->sboff = calloc((size_t)m->nrm_ + 1, sizeof(int));
    g->sbox = malloc((size_t)(tot ? tot : 1) * sizeof(*g->sbox));
    if (!g->sboff || !g->sbox) {
        free(g->sboff);
        free(g->sbox);
        g->sboff = NULL;
        g->sbox = NULL;
        return 0;
    }
    int o = 0;
    for (int r = 0; r < m->nrm_; r++) {
        const EaglSkinRM *rm = &m->rm[r];
        int np = rm->npal > 0 ? rm->npal : 0;
        g->sboff[r] = o;
        for (int e = 0; e < np; e++) {
            float *b = g->sbox[o + e];
            b[0] = b[1] = b[2] = INFINITY;
            b[3] = b[4] = b[5] = -INFINITY;
        }
        for (uint32_t v = rm->first; v < rm->first + rm->count && v < m->nvert; v++) {
            int e = m->pidx[v];
            if (e >= np) {
                g->sboff[r] = -1;
                break;
            } /* (an entry the method does not have: no box for it) */
            const float *p = &m->pos[3 * v];
            float *b = g->sbox[o + e];
            for (int a = 0; a < 3; a++) {
                if (p[a] < b[a]) b[a] = p[a];
                if (p[a] > b[3 + a]) b[3 + a] = p[a];
            }
        }
        o += np;
    }
    g->sboff[m->nrm_] = o;
    return 1;
}
static int sil_box(SkinGpu *g, const float (*S)[16], int nb, const float M[16], const float *P, const float *V,
                   const SkinInst *pre, float box[4], int *any) {
    if (!g || !g->ok) return 1;
    if (!sil_boxes(g)) return 0;
    float VM[16], MVP[16];
    mul_cm(V, M, VM);
    mul_cm(P, VM, MVP);
    float pal[64 * 3][4];
    const float (*rows)[4] = NULL;
    const uint8_t *cur = NULL;
    int curn = -1;
    for (int r = 0; r < g->m.nrm_; r++) {
        if (g->hide >> r & 1) continue; /* (as draw_silhouette: not drawn, so not in the box) */
        const EaglSkinRM *rm = &g->m.rm[r];
        if (rm->pal != cur || rm->npal != curn) { /* the rows draw_silhouette loads for this method */
            if (pre)
                rows = rm->npal > 0 ? (const float (*)[4]) & pre->pal[pre->off[r]][0] : NULL;
            else {
                int np = eagl_skin_palette(rm, S, nb, pal);
                rows = np > 0 ? (const float (*)[4])pal : NULL;
            }
            cur = rm->pal;
            curn = rm->npal;
        }
        if (!rm->count || !rm->icount) continue;
        if (g->sboff[r] < 0 || !rows) return 0;
        for (int e = 0; e < rm->npal; e++) {
            const float *b = g->sbox[g->sboff[r] + e];
            if (!(b[0] <= b[3])) continue; /* (no vertex on this entry) */
            for (int c = 0; c < 8; c++) {
                float q[4] = { b[c & 1 ? 3 : 0], b[c & 2 ? 4 : 1], b[c & 4 ? 5 : 2], 1.0f }, mp[4] = { 0, 0, 0, 1 },
                      cp[4];
                for (int k = 0; k < 3; k++)
                    mp[k] = rows[e * 3 + k][0] * q[0] + rows[e * 3 + k][1] * q[1] + rows[e * 3 + k][2] * q[2] +
                            rows[e * 3 + k][3];
                for (int k = 0; k < 4; k++)
                    cp[k] = MVP[k] * mp[0] + MVP[4 + k] * mp[1] + MVP[8 + k] * mp[2] + MVP[12 + k];
                if (!(cp[3] > 1e-4f)) return 0;
                float x = ((cp[0] + cp[3] * 0.0078125f) / cp[3] * 0.5f + 0.5f) * 128.0f;
                float y = ((cp[1] - cp[3] * 0.0078125f) / cp[3] * 0.5f + 0.5f) * 128.0f;
                if (!(x == x) || !(y == y)) return 0;
                if (x < box[0]) box[0] = x;
                if (y < box[1]) box[1] = y;
                if (x > box[2]) box[2] = x;
                if (y > box[3]) box[3] = y;
                *any = 1;
            }
        }
    }
    return 1;
}
int eagl_chars_silhouette_box(int k, const float P[16], const float V[16], float box[4]) {
    if (k < 0 || k >= g_nsh || !g_silp) return 0;
    Soldier *s = &g_sol[g_shi[k]];
    CharType *c = &g_ct[s->ct];
    chars_skin_sync_one(s); /* (reads its S and rows) */
    if (!s->S) return 0;
    int L = 2;
    while (L > 0 && !c->body[L].ok) L--;
    const float (*S)[16] = (const float (*)[16])s->S;
    const SkinInst *pre[2] = { NULL, NULL }; /* (as eagl_chars_draw_silhouette chooses them) */
    SkinGpu *gl2[2] = { &c->body[L], &c->head[L] };
    for (int h = 0; h < 2; h++) {
        if (!gl2[h]->ok) continue;
        if (L == s->lod)
            pre[h] = inst_drawable(gl2[h], &s->inst[L][h]) && s->inst[L][h].pal ? &s->inst[L][h] : NULL;
        else if (s->sil_done[h] && s->sil_lod == L && s->sil[h].pal && s->sil[h].nm == gl2[h]->m.nrm_)
            pre[h] = &s->sil[h];
    }
    box[0] = box[1] = INFINITY;
    box[2] = box[3] = -INFINITY;
    int any = 0;
    if (!sil_box(gl2[0], S, c->skel.n, s->M, P, V, pre[0], box, &any)) return 0;
    if (!sil_box(gl2[1], S, c->skel.n, s->M, P, V, pre[1], box, &any)) return 0;
    return any;
}

static float g_shear = EAGL_CAM_SHEAR_Y;
float eagl_chars_shear(void) {
    return g_shear;
}
void eagl_chars_set_shear(float y) {
    g_shear = y;
}
/* ScriptedGagHidePlayerWeapon / ScriptedGagShowPlayerWeapon, FirstPersonViewScript root table
 * the right (+0x24c) and left (+0x250) weapons' loop sounds stop, +0x3c2
 * hidden and state 8 (lowered) / not hidden and state 0; the hands (+0x25c) +0x3c2; the player's (+0x240 bit 1); the
 * show also sends telegram 0x14 (the raise) to the player */
void eagl_chars_player_weapon_visible(int visible) {
    PW *w[2] = { g_slot.r, g_slot.l };
    for (int k = 0; k < 2; k++) {
        if (!w[k]) continue;
        gl_stop_loop(w[k]);
        w[k]->hidden = !visible;
        w[k]->anim_state = visible ? 0 : 8;
    }
    g_arms_hidden = !visible;
    if (visible) {
        g_ph.flags &= ~2u;
        fpv_log("ScriptedGagShowPlayerWeapon: weapons shown, the raise (0x14)");
        fpv_msg(0x14);
    } else {
        g_ph.flags |= 2u;
        fpv_log("ScriptedGagHidePlayerWeapon: weapons and hands hidden");
    }
}
void eagl_chars_draw_viewmodel(const EaglCharView *v) {
    chars_skin_sync(); /* (the held soldiers in bucket 0x1e) */
    if (!g_vm_ok) return;
    /* GERA assumption: its own projection (same field of view, near plane 0.05), drawn in front of the level
     * through a narrow depth range */
    float P[16] = { 0 }, n = 0.05f, f = 50.0f, t = tanf(v->fovy * 0.5f * (float)M_PI / 180.0f);
    P[0] = 1.0f / (t * v->vw / v->vh);
    P[5] = 1.0f / t;
    P[10] = -(f + n) / (f - n);
    P[11] = -1;
    P[14] = -2 * f * n / (f - n);
    P[9] = -g_shear; /* the projection shear, as the level's (eagl_char.h) */
    glDepthRangef(0.0f, 0.02f);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    float irr[10][4];
    /* bucket 0x1e also holds a player's hostage: drawn here, in the arms' depth */
    for (int i = 0; i < g_nsol; i++) {
        Soldier *s = &g_sol[i];
        CharType *c = &g_ct[s->ct];
        if (!s->vm_bucket || s->hidden) continue;
        float a = fade_value(s);
        eagl_irr_expand(eagl_irr_sample_cached(&g_irrv, &s->irr, &s->M[12], 0), irr);
        eagl_lights_sh(g_lights, &s->M[12], a, irr);
        irr_amb(irr, &s->M[12], v->eye);
        draw_skin(&c->body[s->lod], &s->inst[s->lod][0], s->M, P, v->V, v, 1, irr, a);
        draw_skin(&c->head[s->lod], &s->inst[s->lod][1], s->M, P, v->V, v, 1, irr, a);
    }
    eagl_irr_expand(eagl_irr_sample(&g_irrv, &g_vm_irr, &g_vm_M[12]), irr);
    eagl_lights_sh(g_lights, &g_vm_M[12], 1.0f, irr);
    irr_amb(irr, &g_vm_M[12], v->eye);
    if (!g_arms_hidden) draw_skin(&g_arms.mesh, &g_arms.inst, g_vm_M, P, v->V, v, 0, irr, 1.0f);
    /* the weapons hang off the hands' JO_object_R / JO_object_L (their skeleton root = that joint's world, model
     * space); not while hidden (+0x3c2) */
    for (int h = 0; h < 2; h++) {
        PW *w = h ? g_slot.l : g_slot.r;
        float GM[16];
        if (!w || w->hidden || !w->v.ok || !pw_world(w, GM)) continue;
        eagl_irr_expand(eagl_irr_sample(&g_irrv, &g_vm_irr, &GM[12]), irr);
        eagl_lights_sh(g_lights, &GM[12], 1.0f, irr);
        irr_amb(irr, &GM[12], v->eye);
        draw_skin(&w->v.mesh, &w->v.inst, GM, P, v->V, v, 0, irr, 1.0f);
    }
    glDepthRangef(0.0f, 1.0f);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_TRUE);
    glUseProgram(0);
}

void eagl_chars_describe(EaglCharLog log) {
    char b[768];
    for (int i = 0; i < g_nsol; i++) {
        const Soldier *s = &g_sol[i];
        const BpdObject *o = s->npc;
        snprintf(b, sizeof(b), "  soldier %s type %08x LOD %d at (%.2f, %.2f, %.2f) anim %s step %d%s", o->name,
                 (unsigned)g_ct[s->ct].type, s->lod + 1, s->M[12], s->M[13], s->M[14], s->idle, s->play.step,
                 s->play.done ? " (done)" : "");
        log(b);
    }
    int jo = g_vm_ok ? eagl_skel_find(&g_arms.skel, "JO_object_R") : -1;
    float h[3] = { 0, 0, 0 };
    if (jo >= 0)
        for (int c = 0; c < 3; c++)
            h[c] = g_arms.Wm[jo][12] * g_vm_M[c] + g_arms.Wm[jo][13] * g_vm_M[4 + c] +
                   g_arms.Wm[jo][14] * g_vm_M[8 + c] + g_vm_M[12 + c];
    snprintf(
        b, sizeof(b),
        "  viewmodel %s: hands %s, right weapon %s, left %s; JO_object_R world (%.3f %.3f %.3f), feet (%.2f %.2f %.2f), |C| %.3f",
        g_vm_ok && g_slot.r ? g_slot.r->def->folder : "none", g_arms.ref, g_slot.r ? g_slot.r->v.ref : "-",
        g_slot.l ? g_slot.l->v.ref : "-", h[0], h[1], h[2], g_cam_feet[0], g_cam_feet[1], g_cam_feet[2], g_vm_L);
    log(b);
    if (g_vm_ok) {
        char d[200];
        eagl_graph_describe(g_arms.cur ? g_arms.cur->g : NULL, d, sizeof(d));
        snprintf(b, sizeof(b), "    hands (%d starts%s): %s; vars speed %.3f turn %.3f %.3f", g_arms.starts,
                 g_arms.approx ? ", approximated" : "", d, g_vmv.speed, g_vmv.turn_r, g_vmv.turn_u);
        log(b);
        for (int k = 0; k < 2; k++) {
            PW *w = k ? g_slot.l : g_slot.r;
            if (!w) continue;
            eagl_graph_describe(w->v.cur ? w->v.cur->g : NULL, d, sizeof(d));
            snprintf(b, sizeof(b), "    %s weapon %s (%d starts%s): %s", k ? "left" : "right", w->def->folder,
                     w->v.starts, w->v.approx ? ", approximated" : "", d);
            log(b);
        }
    }
}

/* ------------------------------------------------------------------ the checkpoint (eagl_ckpt.h) */
/* the level restart (the level's objects destroyed and made again): every soldier
 * (the encounters and their spawners start over), the projectiles, thrown objects, shells, dumped guns and pickups
 * gone; the player made again as at the level's load: the AI side (percept_level), the start's weapons, the arms'
 * script and the melee / meat-shield records, health and
 * armour by the start (the host spawns the player). A checkpoint then overrides the player's carry-over. */
void eagl_chars_restart(const void *start) {
    if (!g_bpd) return;
    /* (the BS objects destroyed and made again) */
    for (int i = 0; i < g_nao; i++) eagl_chars_animobj_free(i);
    g_nimp_snd = 0; /* the sound restart's */
    for (int i = 0; i < g_nsol; i++) {
        g_sol[i].seen = 0;
        g_sol[i].detached = 0;
    }
    sol_remove_unseen(0);
    for (int q = 0; q < 48; q++)
        if (g_dg[q].on) dump_free(&g_dg[q]); /* every dump object, protected or not */
    for (int i = 0; i < g_nbl; i++) g_bl[i].on = g_bl[i].ghost = 0;
    /* GERA: the live thrown objects only (eagl_thrown_clear would also empty the level's ThrownBulletTuning table,
     * which a restart, Restart Level or checkpoint reload still needs) */
    eagl_thrown_reset();
    memset(g_blinky, 0, sizeof(g_blinky));
    g_nglive = 0; /* (each thrown object's release) */
    memset(g_sh, 0, sizeof(g_sh));
    g_nsh = g_sh_used = 0;
    for (int i = 0; i < (int)(sizeof(g_pw) / sizeof(g_pw[0])); i++)
        if (g_pw[i].on) {
            gl_stop_loop(&g_pw[i]);
            pw_destroy(&g_pw[i]);
        }
    memset(&g_slot, 0, sizeof(g_slot));
    memset(&g_hand, 0, sizeof(g_hand));
    memset(&g_pl, 0, sizeof(g_pl));
#ifdef THIRDPERSON_EXPERIMENT
    /* (the avatar as the level load made it: no stale weapon pointers) */
    av_restart();
#endif
    g_ninv = 0;
    for (int k = 0; k < 3; k++) {
        for (int j = 0; j < g_fsl[k].n; j++)
            if (g_snd_stop && g_fsl[k].h[j]) g_snd_stop(g_fsl[k].h[j]);
        g_fsl[k].n = 0;
    }
    percept_level(g_bpd); /* AIPlayer (no agents left) */
    g_ea_target = NULL;
    { /* the player node's state: flags 0x40000300, DeadState's and the stun cleared */
        uint32_t keep = g_ph.flags & 1u; /* (crouched: player.c's own, copied each step) */
        g_ph.flags = 0x40000300u | keep;
        g_ph.regen_delay = 0;
        g_ph.fall = 0;
        g_ph.stun = 0;
        g_ph.regen_on = g_ph.low = g_ph.blast = 0;
        g_ph.popup = 0; /* (+0x428) */
        viper_off();    /* the constructor */
        g_ph.death_type = 0;
        g_ph.dead_on = 0;
        g_ph.dead_faded = 0;
        g_ph.respawn = 0;
        g_ph.cam_on = 0;
        g_ph.death_snd = 0;
    }
    g_death_t = -1.0f;
    g_arms_state = 0;
    g_arms_hidden = 0;
    g_use_kind = -1;
    g_fire_flag = 0;
    eagl_eye_load(g_bpd); /* the new player's eye (the constructor's state) */
    player_start_weapons(start ? start : eagl_player_start(g_bpd, 0));
    if (g_vm_ok) {
        memset(&g_fpv, 0, sizeof(g_fpv));
        g_fpv.state = FS_ROOT;
        g_arms.comp = -1;
        g_arms.comp_pend = 0;
        melee_level();
        vm_arms_own("RegisterAnims", -1, BLEND);
        melee_pick(0);
        melee_pick(1);
        fpv_msg(M_ATTACH);
    }
    logf_("characters: level restart: soldiers, projectiles and pickups gone; the player made again (right %s)",
          g_slot.r ? g_slot.r->def->t.name : "none");
}
/* (a weapon reloading, +0x3c4 5): the clip with the rounds being loaded, the inventory without them */
static void carry_reloading(const PW *w, int *clip, int *ammo) {
    int c = w->gl.clip, take = w->gl.loaded, cs = w->gl.t.clip_size;
    if (inv_owned(w->gl.t.bullet_type)) {
        take = cs - c;
        int inv = inv_count(w->gl.t.bullet_type);
        if (inv < take) take = inv;
        *ammo = inv - take;
    }
    *clip = c + take < cs ? c + take : cs;
}
static void carry_weapon(EaglCkptCarry *cc, int slot, const PW *w, int grenade) {
    if (!w || !w->def) return;
    int clip = w->gl.clip, ammo = inv_count(w->gl.t.bullet_type); /* (+0x1ea), the inventory's */
    if (!grenade && w->anim_state == 5) carry_reloading(w, &clip, &ammo);
    cc->w[slot][0] = (int32_t)w->def->otype;
    cc->w[slot][1] = clip;
    cc->w[slot][2] = ammo;
}
/* (the checkpoint save, and the level's end): health, armour, the eye power
 * (+0xf34; GERA has none: 0); the weapons {type, clip, rounds in the inventory}: 0 the right one (+0x24c;
 * on a ladder, +0x240 bit 28, the one put away for it, +0x258), 1 the left one (+0x250, not the grenade weapon),
 * 2 the holstered one (+0x254; on a ladder the right one), 3 the grenade weapon (+0x260); the eye bits (+0x10dc: 0) */
void eagl_chars_carry_save(EaglCkptCarry *cc) {
    memset(cc, 0, sizeof(*cc));
    cc->health = g_pl_ag.hp;
    cc->armor = g_pl_armor;
    cc->eye = 0.0f;
    int lad = (g_ph.flags & (1u << 28)) != 0;
    carry_weapon(cc, 0, lad && g_slot.pend ? g_slot.pend : g_slot.r, 0);
    if (g_slot.l != g_slot.g) carry_weapon(cc, 1, g_slot.l, 0);
    carry_weapon(cc, 2, lad && g_slot.pend ? g_slot.r : g_slot.h, 0);
    carry_weapon(cc, 3, g_slot.g, 1);
}
/* . mode 0, a checkpoint (after a death or at a boot at a save point): everything
 * restored. mode 1, the level carry-over (at play begin with no save point and the state's +0x511c bit 26,
 * which the previous level's end set unless its show_stats): only what the level's start (the player's
 * +0x2ac -> +4, a Player object) asks for with its flags (absent = no):
 *   CarryOverHealthArmorEyeJuice: health, armour (not below 0) and, with, the eye (GERA: no eye in the
 *     carry-over, as the checkpoint's);
 *   CarryOverWeapon1 (right, with the holstered one), CarryOverWeapon2 (left), CarryOverGrenades (the grenade weapon):
 *     each only when the carried slot has a weapon whose type is none of CarryOverExcludeWeapon1..4
 *     (the strings' CRC). CarryOverWeapon3's test (the holstered slot) is made and its answer
 *     dropped: the holstered weapon goes with CarryOverWeapon1.
 * The weapons going out: with the left carried, the right too when it is carried, else the left alone unless the
 * start's right weapon is two-handed (then the left is not carried either); the right alone when only it is carried;
 * with the right, the holstered one destroyed; with the grenades, the grenade weapon destroyed. Then each kept one made
 * again with its clip and its
 * bullet type's rounds: the holstered one, the right one (not holsterable while a holstered one
 * exists), the left one, the grenade weapon (into an empty left hand); the
 * attach and the raise. */
static int carry_flag(const BpdObject *ps, const char *f) {
    return ps && (bpd_get_int(g_bpd, ps, f, 0) & 0xFF) != 0;
}
static int carry_allowed(const BpdObject *ps, uint32_t type) {
    static const char *const EX[4] = { "CarryOverExcludeWeapon1", "CarryOverExcludeWeapon2", "CarryOverExcludeWeapon3",
                                       "CarryOverExcludeWeapon4" };
    for (int k = 0; k < 4; k++) {
        const char *c = bpd_str(ps, EX[k]);
        if (type == (c ? eagl_crc32(c) : 0u)) return 0;
    }
    return 1;
}
static void carry_restore(const EaglCkptCarry *cc, const BpdObject *ps, int mode) {
    if (!g_vm_ok) return;
    int hp = !mode || carry_flag(ps, "CarryOverHealthArmorEyeJuice");
    int d = 1, e = 1, f = 1;
    if (mode) {
        d = carry_flag(ps, "CarryOverWeapon1") && cc->w[0][0] && carry_allowed(ps, (uint32_t)cc->w[0][0]);
        e = carry_flag(ps, "CarryOverWeapon2") && cc->w[1][0] && carry_allowed(ps, (uint32_t)cc->w[1][0]);
        if (carry_flag(ps, "CarryOverWeapon3") && cc->w[2][0]) (void)carry_allowed(ps, (uint32_t)cc->w[2][0]);
        f = carry_flag(ps, "CarryOverGrenades") && cc->w[3][0] && carry_allowed(ps, (uint32_t)cc->w[3][0]);
    }
    if (hp) {
        g_pl_ag.hp = cc->health;
        g_pl_armor = cc->armor >= 0.0f ? cc->armor : 0.0f;
    }
    if (e && !d && g_slot.r && g_slot.r->gl.t.two_handed)
        e = 0;
    else {
        if (d) slot_unequip_right();
        if (e) slot_unequip_left();
    }
    if (d && g_slot.h) {
        pw_destroy(g_slot.h);
        g_slot.h = NULL;
    }
    if (f && g_slot.g) {
        if (g_slot.l == g_slot.g) g_slot.l = NULL;
        pw_destroy(g_slot.g);
        g_slot.g = NULL;
    }
    static const int ORDER[4] = { 2, 0, 1, 3 };
    for (int k = 0; k < 4; k++) {
        int slot = ORDER[k];
        if (!cc->w[slot][0] || !(slot == 1 ? e : slot == 3 ? f : d)) continue;
        PW *w = pw_create((uint32_t)cc->w[slot][0], 100);
        if (!w) continue;
        if (slot == 2)
            g_slot.h = w;
        else if (slot == 0) {
            slot_equip_right(w);
            if (g_slot.h) w->holsterable = 0;
        } else if (slot == 1) {
            slot_equip_left(w);
            w->holsterable = 0;
        } else {
            g_slot.g = w;
            slot_fill_left();
        }
        gl_set_clip(w, cc->w[slot][1], 0);
        inv_set(w->gl.t.bullet_type, cc->w[slot][2]);
    }
    logf_("player: %s: health %.1f, armour %.1f%s; right %s (clip %d), left %s, holstered %s, grenades %d",
          mode ? "level carry-over" : "checkpoint restore", g_pl_ag.hp, g_pl_armor, hp ? "" : " (not carried)",
          g_slot.r ? g_slot.r->def->t.name : "none", g_slot.r ? g_slot.r->gl.clip : 0,
          g_slot.l ? (g_slot.l == g_slot.g ? "the grenade weapon" : g_slot.l->def->t.name) : "none",
          g_slot.h ? g_slot.h->def->t.name : "none", g_slot.g ? inv_count(g_slot.g->gl.t.bullet_type) : 0);
    if (mode)
        logf_("player: carry-over flags (%s): weapon1 %d, weapon2 %d, grenades %d", ps ? ps->name : "no start", d, e,
              f);
}
void eagl_chars_carry_restore(const EaglCkptCarry *cc) {
    carry_restore(cc, NULL, 0);
}
void eagl_chars_carry_restore_level(const EaglCkptCarry *cc, const BpdObject *start) {
    carry_restore(cc, start, 1);
}

/* one line per frame: the arms' root entry, the layers' weights, JO_object_R and the camera joint (arms model space) */
void eagl_chars_vm_trace(EaglCharLog log, int frame) {
    if (!g_vm_ok) return;
    int jr = eagl_skel_find(&g_arms.skel, "JO_object_R"), jp = eagl_skel_find(&g_arms.skel, "JO_pelvis");
    float z[3] = { 0, 0, 0 };
    const float *C = g_vm_cam >= 0 ? &g_arms.Wm[g_vm_cam][12] : z, *R = jr >= 0 ? &g_arms.Wm[jr][12] : z,
                *P = jp >= 0 ? &g_arms.Wm[jp][12] : z;
    char b[320];
    snprintf(
        b, sizeof(b),
        "  vmtrace f%d root %s | L %s %.2f%s | R %s %.2f%s | object_R (%.3f %.3f %.3f) cam (%.3f %.3f %.3f) pelvis (%.3f %.3f %.3f)",
        frame, g_arms.entry, g_arms.lay[0].t ? g_arms.lay[0].entry : "-", g_arms.lay[0].w,
        g_arms.lay[0].on ? "" : " off", g_arms.lay[1].t ? g_arms.lay[1].entry : "-", g_arms.lay[1].w,
        g_arms.lay[1].on ? "" : " off", R[0], R[1], R[2], C[0], C[1], C[2], P[0], P[1], P[2]);
    log(b);
}
void eagl_chars_vm_describe(EaglCharLog log) {
    if (!g_vm_ok) return;
    char d[200], b[320];
    eagl_graph_describe(g_arms.cur ? g_arms.cur->g : NULL, d, sizeof(d));
    snprintf(b, sizeof(b), "  viewmodel hands %s (%d starts); speed %.3f turn %.3f %.3f", d, g_arms.starts, g_vmv.speed,
             g_vmv.turn_r, g_vmv.turn_u);
    log(b);
    for (int k = 0; k < 4; k++) {
        static const char *const SN[4] = { "right", "left", "holstered", "grenade" };
        PW *w = k == 0 ? g_slot.r : k == 1 ? g_slot.l : k == 2 ? g_slot.h : g_slot.g;
        if (!w) continue;
        snprintf(
            b, sizeof(b),
            "  %s weapon %s (%s): state %d clip %d inventory %d cooldown %.0f shots %d drawn %d hidden %d entry %s",
            SN[k], w->def->t.name ? w->def->t.name : "?", wt_name(w->gl.t.type), w->anim_state, w->gl.clip,
            inv_count(w->gl.t.bullet_type), w->gl.cooldown, w->gl.shots, w->drawn, w->hidden, w->v.entry);
        log(b);
    }
    { /* dual wield: the layers, the left object, the joints relative to the camera joint (arms model space) */
        int jl = eagl_skel_find(&g_arms.skel, "JO_object_L"), jr = eagl_skel_find(&g_arms.skel, "JO_object_R"),
            jw = eagl_skel_find(&g_arms.skel, "JO_wrist_L");
        const float *C = g_vm_cam >= 0 ? &g_arms.Wm[g_vm_cam][12] : NULL;
        float z[3] = { 0, 0, 0 };
        if (!C) C = z;
        const float *L = jl >= 0 ? &g_arms.Wm[jl][12] : z, *R = jr >= 0 ? &g_arms.Wm[jr][12] : z,
                    *W = jw >= 0 ? &g_arms.Wm[jw][12] : z;
        snprintf(b, sizeof(b),
                 "  viewmodel layers: left arm %s w %.2f on %d, right side %s w %.2f on %d; "
                 "from the camera joint: object_L (%.2f %.2f %.2f) wrist_L (%.2f %.2f %.2f) object_R (%.2f %.2f %.2f)",
                 g_arms.lay[0].t ? g_arms.lay[0].entry : "-", g_arms.lay[0].w, g_arms.lay[0].on,
                 g_arms.lay[1].t ? g_arms.lay[1].entry : "-", g_arms.lay[1].w, g_arms.lay[1].on, L[0] - C[0],
                 L[1] - C[1], L[2] - C[2], W[0] - C[0], W[1] - C[1], W[2] - C[2], R[0] - C[0], R[1] - C[1],
                 R[2] - C[2]);
        log(b);
    }
}

/* ---- the vehicle weapons (eagl_vehicle.c: VehicleWeaponTurretComponent / HardPoint).: the weapon-definition
 * map's entry for the component's Weapon .crp (the WeaponTypeTuning whose WeaponCRPFile it is, NPCWeapon or not):
 * MuzzleSpeed (+8), BulletType (+0xc), ProjectileBullet (+0x64). */
int eagl_chars_weapon_tuning(const char *crp, float *speed, uint32_t *btype, int *proj, uint32_t *key) {
    if (!g_bpd || !crp || !*crp) return 0;
    uint32_t k = crp_type(crp);
    for (uint32_t i = 0; i < g_bpd->nobj; i++) {
        const BpdObject *b = &g_bpd->obj[i];
        if (strcmp(b->cls, "WeaponTypeTuning")) continue;
        const char *f = bpd_str(b, "WeaponCRPFile");
        if (!f || crp_type(f) != k) continue;
        WpnTuning t;
        memset(&t, 0, sizeof(t));
        tuning_read(&t, b);
        *speed = t.muzzle_speed;
        *btype = t.bullet_type;
        *proj = t.projectile;
        *key = k;
        return 1;
    }
    return 0;
}
/* effects: the muzzle flashes (the joint matrix) and the projectile
 * . A
 * non-ProjectileBullet weapon (layer 0xb, or 0xff for a fake round) fires a thrown object (with -1 ->
 * eagl_thrown, the vehicle as its owner, no gun: +0x1ac = 0; the 512 damage only matters for an
 * NPC's grenade; AllowDecal goes to its +0xd4, which no thrown-object code reads). For a bullet the owner's position
 * for the hit's direction is the shot's. Returns 1 when a projectile was made. */
void eagl_chars_muzzle_flashes(const uint32_t *flash, int nflash, const float Mj[16]) { /* first part */
    for (int i = 0; g_parts && flash && i < nflash; i++) {
        int h = eagl_parts_create(g_parts, flash[i], 0);
        if (h >= 0) eagl_parts_set_matrix(g_parts, h, Mj);
    }
}
/* the centre of the player's bullet capsule above the feet ((0, 0, r + 0.05) .. (0, 0, r + 1)) */
float eagl_chars_player_hit_centre(void) {
    return g_pl_radius + 0.525f;
}
int eagl_chars_vehicle_shot(uint32_t btype, uint32_t key, int proj, int owner_obj, const float pos[3],
                            const float dir[3], float speed, uint32_t layer, int allow_decal, const uint32_t *flash,
                            int nflash, const float Mj[16], int hacker) {
    eagl_chars_muzzle_flashes(flash, nflash, Mj);
    if (!proj) {
        int id =
            eagl_thrown_spawn(btype, pos, dir, speed, layer, 512.0f, owner_obj >= 0 ? OWNER_OBJ + owner_obj : -1, 0);
        (void)allow_decal;
        (void)key;
        return id != 0;
    }
    static float opos[3];
    memcpy(opos, pos, 12);
    g_bl_owner_pos = opos;
    g_bl_last = NULL;
    if (!bullet_spawn(btype, pos, dir, speed, layer, 0, NULL, key)) return 0;
    if (g_bl_last) {
        g_bl_last->allow_decal = (uint8_t)(allow_decal != 0);
        g_bl_last->hacker = hacker;
        g_bl_last->gun = 0;
        g_bl_last->tr_key = 0;
    }
#ifdef GERA_LOG
    if (g_bl_last && owner_obj >= 0) { /* [veh]: where the round is headed, against the player's eye */
        static uint32_t vno;
        Bullet *b = g_bl_last;
        b->veh = 1;
        b->vmin = 1e9f;
        b->vno = ++vno;
        float e[3] = { g_aim_eye[0] - pos[0], g_aim_eye[1] - pos[1], g_aim_eye[2] - pos[2] };
        float l = sqrtf(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]),
              c = l > 0.0f ? (e[0] * dir[0] + e[1] * dir[1] + e[2] * dir[2]) / l : 1.0f;
        if (c > 1.0f) c = 1.0f;
        if (c < -1.0f) c = -1.0f;
        float ang = acosf(c) * 57.29578f;
        logf_(
            "[veh] round %u (bullet %d) from object %d, layer %u%s, speed %.1f, %.1f m from the player's eye, aimed %.2f deg off it (%.2f m at that range)",
            b->vno, b->id, owner_obj, (unsigned)layer, layer == 0xffu ? " (fake: hits nothing)" : "", speed, l, ang,
            l * sinf(ang / 57.29578f));
    }
#endif
    return 1;
}

/* (player, from the player's): the stats tracker's weapon records (each type
 * once) for the level's PLAYERWEAPON types (+0x264), the arms', the grenade weapon's (+0x260: its gun
 * +0x1e4) and the Deathtrap's; each with its WeaponTypeTuning's ScoreMultiplier (+0x11c: the
 * tunings keyed by their crp, a ThrownBulletTuning's too; 1.0 without one) */
static float stats_mult(uint32_t type) {
    const BpdObject *t = tuning_find(type);
    if (!t)
        for (uint32_t i = 0; g_bpd && i < g_bpd->nobj && !t; i++) {
            const BpdObject *b = &g_bpd->obj[i];
            if (strcmp(b->cls, "ThrownBulletTuning")) continue;
            const char *f = bpd_str(b, "BulletCRPFile");
            if (f && crp_type(f) == type) t = b;
        }
    return t ? bpd_get_float(g_bpd, t, "ScoreMultiplier", 0.0f) : 1.0f;
}
void eagl_chars_stats_weapons(void) {
    for (int i = 0; i < g_npwd; i++) eagl_stats_add_weapon(g_pwd[i].otype, stats_mult(g_pwd[i].otype));
    if (g_arms_type) eagl_stats_add_weapon(g_arms_type, stats_mult(g_arms_type));
    if (g_slot.g) eagl_stats_add_weapon(gun_otype(g_slot.g), stats_mult(gun_otype(g_slot.g)));
    eagl_stats_add_weapon(WT_DEATHTRAP, stats_mult(WT_DEATHTRAP));
}

/* ------------------------------------------------------------------ the eye powers' player side (eagl_eye.c) */
static uint32_t eye_play(void *c, uint32_t a) {
    (void)c;
    uint32_t h = g_snd_play ? g_snd_play(a, NULL) : 0;
    return h;
}
static void eye_stop(void *c, uint32_t h) {
    (void)c;
    if (g_snd_stop && h) g_snd_stop(h);
}
/* the user message PlayerWeaponUpdateEvent ([4] the name's CRC, [8] the player's AI = player
 * [0xc] ev) dispatched at once (each listener of) to every soldier's state
 * machine; only CAttackState takes it (team 2, the player seen in its encounter -> the voice line of type ev,
 * AI). Its seven callers: the eye powers (0x1f)
 * (0x20), the reload (0x1d, twice), the swap (AIVoiceCallOnPickup; 0x16), the grab (0x22). */
static void pl_weapon_event(int ev, const char *why) {
    logf_("player: PlayerWeaponUpdateEvent %#x (%s)", (unsigned)ev, why);
    for (int i = 0; i < g_nsol; i++)
        if (g_sol[i].sm) {
            EaglNpcMsg m = { NPCSM_PLAYER_WEAPON, &g_pl_ag, (uint32_t)ev, NULL };
            eagl_npcsm_send(g_sol[i].sm, &m);
        }
}
static void eye_hud_event(void *c, int ev) {
    (void)c;
    pl_weapon_event(ev, ev == 0x1f ? "eye power selected" : "eye shield on");
}
static void eye_tell(void *c, int id) {
    (void)c;
    fpv_msg(id);
}
static int eye_chars(void *c) {
    (void)c;
    return g_nsol;
}
/* the scene list's characters: (the world matrix's translation) */
static int eye_char_pos(void *c, int k, float p[3]) {
    (void)c;
    if (k < 0 || k >= g_nsol || !g_sol[k].npc) return 0;
    p[0] = g_sol[k].M[12];
    p[1] = g_sol[k].M[13];
    p[2] = g_sol[k].M[14];
    return 1;
}
static void eye_mark(void *c, int k, int on) {
    (void)c;
    if (k < 0 || k >= g_nsol || g_sol[k].mri == (on != 0)) return;
    g_sol[k].mri = on != 0;
    /* the character's (the body node's shadow +4, eagl_shadow.h) — a
     * marked character casts no shadow; the unmark turns it on again whatever DisableShadow said (as the original) */
    g_sol[k].sh.enabled = on ? 0 : 1;
    logf_("eye: MRI %s %s", on ? "shows" : "drops", ((const BpdObject *)g_sol[k].npc)->name);
}
static int eye_aim(void *c) {
    (void)c;
    return hud_aim_soldier() != NULL;
}
/* ---- the EM hack's soldiers */
/* a Havok ray on layer 4 with the closest-hit collector: clear when nothing is
 * hit or the hit's owner is the one ignored. Hit here: the world, the soldiers' hit capsules (no refinement by the
 * boxes), the eye shields' spheres (owned by their overlays: never the one ignored) and the ParticleAreas (no owner).
 */
static int line_of_sight4(const float a[3], const float b[3], const Soldier *ignore) {
    float best = 2.0f, f, n[3];
    const Soldier *hit = NULL;
    if (g_wray && g_wray(g_wray_ctx, a, b, 4, &f, n) && f < best) best = f;
    for (int i = 0; i < g_nsol; i++) {
        const Soldier *o = &g_sol[i];
        if (!coll_filter(4, o->body_layer) || !o->Wm || !g_ct[o->ct].nbox || o->ragdoll) continue;
        const float *cp = o->cap; /* the capsule body, unrotated ((0, 0, 1.25) .. 0) */
        if (hk_ray_capsule_world(a, b, cp, 1.25f, 0.0f, 0.75f, &f, NULL) && f < best) {
            best = f;
            hit = o;
        }
    }
    BHit h;
    memset(&h, 0, sizeof(h));
    h.f = best;
    shield_spheres(4, a, b, &h);
    if (h.kind == HIT_SHIELD) {
        best = h.f;
        hit = NULL;
    }
    if (g_area_ray && coll_filter(4, 51)) {
        int k = g_area_ray(g_area_ctx, a, b, &f);
        if (k >= 0 && f < best) {
            best = f;
            hit = NULL;
        }
    }
    if (best > 1.0f) return 1;
    return ignore && hit == ignore;
}
/* every scene object (in its order) whose character has an AI with the archetype's
 * IsEyeHackable, health above 0 (+0xd60), not attached to a partner and not of team 1:
 * its JO_thoracic (the pose's translation through the world matrix) as a sphere of 0.2
 * against the frustum FrustumWidth x FrustumHeight, near 2, far Range along the camera: the squared distance from the
 * camera when not outside, else 999999; the smallest below 999998 wins. Then
 * the camera must see its JO_thoracic or else its position with. (The loop over
 * its four guns' is a getter whose result is dropped.) */
static int eye_hack_soldier(void *c, const float L[16], float range, float fw, float fh) {
    (void)c;
    EaFrustum F;
    ea_frustum(&F, fw, fh, 2.0f, range, L);
    const float cam[3] = { L[12], L[13], L[14] };
    float best = 999998.0f;
    int tgt = -1;
    float tp[3] = { 0, 0, 0 };
    for (int i = 0; i < g_nsol; i++) {
        Soldier *o = &g_sol[i];
        if (!o->ag || !o->sm || !o->arch || !bpd_get_int(g_bpd, o->arch, "IsEyeHackable", 0)) continue;
        if (!(0.0f < o->ag->hp) || o->sm->ms_partner || o->ag->team == 1) continue;
        int j = o->Wm ? eagl_skel_find(&g_ct[o->ct].skel, "JO_thoracic") : -1;
        if (j < 0) continue;
        float p[3];
        ea_joint_point(&o->Wm[j][12], o->M, p);
        float d = ea_frustum_sphere(&F, p, 0.2f) != 1 ? ea_dist2(p, cam) : 999999.0f;
        if (d < best) {
            best = d;
            tgt = i;
            memcpy(tp, p, 12);
        }
    }
    if (tgt < 0) return -1;
    if (line_of_sight4(cam, tp, &g_sol[tgt])) return tgt;
    if (line_of_sight4(cam, g_sol[tgt].pos, &g_sol[tgt])) return tgt;
    return -1;
}
/* soldier part: 0xdc {timer, modifier} to the soldier's telegram list (its AI root) */
static void eye_hack_soldier_use(void *c, int i, float timer_vb, float mod) {
    (void)c;
    if (i < 0 || i >= g_nsol || !g_sol[i].sm) return;
    float d[2] = { timer_vb, mod };
    EaglNpcMsg m = { NPCSM_EYE_HACK, &g_pl_ag, 0, d };
    logf_("eye: soldier %s hacked (0xdc)", ((const BpdObject *)g_sol[i].npc)->name);
    eagl_npcsm_send(g_sol[i].sm, &m);
}
int eagl_chars_hack_clear(const float a[3], const float b[3]) {
    return line_of_sight4(a, b, NULL);
}

/* ------------------------------------------------------------------ the EM hack's reticle and On particles
 * The list (the power's vectors +8 near / +0x14 far, 0x3e0-byte entries {+0 the object, +4 the box count, +0x10 the
 * boxes' matrices (0x40 each, up to 10), +0x290 their mins, +0x330 their maxes, +0x3d0 the range, +0x3d4 / +0x3d5 /
 * +0x3d6 the flags}) is emptied and rebuilt at the start of every idle update (also emptied by
 * the deactivation). files an entry in the near list when the truncated distance
 * from the player (+4) to its first box's centre through its first matrix is at most the hack's Range
 * (always Range, whatever the entry's range), else in the far list (never drawn or read here). Sources, in order:
 *  1. every AI agent's character with an AI chain and
 *     its eye shield not up: its four guns shown with a model (+0xf4): the
 *     model's box at the gun's world matrix, Range, flags {the hack's soldier target (+0x1fc),
 *     hacked (the AI target +0x120 != 1), 0}. No team, health or view test;
 *  2. the scene list's other players (+0x490): multiplayer only;
 *  3. the map: value [0] (an AnimatedMovingMech) +0xd8's model box and matrix, Range,
 *     {the switch's mech (+0x1f8) unless a target is flagged already, 0, 0}; value [2] (EyePowerSensitiveComponent):
 *     no campaign data;
 *  4. the EyeSensitive turrets enabled (+0x30), TurretRange, {+0x1f4 unless flagged already, 0, team 1}.
 * GERA: one box per entry (the guns' boxes are the mesh bounds, eagl_chars_set_gun_bounds; the mechs' and turrets' are
 * their models' local boxes, where the original takes their parts through). */
typedef struct {
    int sol, gun;
    float M[16], mn[3], mx[3], range;
    uint8_t a, b, c;
} HackEnt;
static HackEnt g_he[96];
static int g_nhe;
static int (*g_hack_objs)(void *ctx, int trig, int tur, int *found, EaglHackObj *out, int max, float pos[3]);
static void *g_hack_objs_ctx;
void eagl_chars_set_hack_objs(int (*fn)(void *, int, int, int *, EaglHackObj *, int, float *), void *ctx) {
    g_hack_objs = fn;
    g_hack_objs_ctx = ctx;
}
static int gun_world(const Soldier *s, int k, float M[16]) { /* the gun's (as eagl_chars_gun_draws) */
    if (!s->Wm) return 0;
    for (int j = 0; j < 2; j++) {
        if (!s->att[j].on || s->att[j].gun != k) continue;
        if (s->att[j].has_hold)
            mat4_mul(s->att[j].H, s->Wm[s->att[j].joint], M);
        else
            memcpy(M, s->Wm[s->att[j].joint], 64);
        mat4_mul(M, s->M, M);
        return 1;
    }
    return 0;
}
static void box_centre_world(const float M[16], const float mn[3], const float mx[3], float c[3]) {
    float l[3] = { (mx[0] - mn[0]) * 0.5f + mn[0], (mx[1] - mn[1]) * 0.5f + mn[1], (mx[2] - mn[2]) * 0.5f + mn[2] };
    for (int a = 0; a < 3; a++) c[a] = M[8 + a] * l[2] + M[4 + a] * l[1] + M[a] * l[0] + M[12 + a];
}
static void he_add(int sol, int gun, const float M[16], const float mn[3], const float mx[3], float range, int a, int b,
                   int c, float near_r) {
    float ctr[3];
    box_centre_world(M, mn, mx, ctr);
    const float *p = g_pl_ag.pos;
    float d0 = p[0] - ctr[0], d1 = p[1] - ctr[1], d2 = p[2] - ctr[2];
    long double l = sqrtl((long double)d2 * d2 + (long double)d1 * d1 + (long double)d0 * d0); /* (extended) */
    long long t = (long long)l;
    double d = (double)(int32_t)t;
    if ((int32_t)t < 0) d += 4294967296.0;
    if (!((double)near_r >= d) || g_nhe >= 96) return; /* the far list (+0x14) */
    HackEnt *e = &g_he[g_nhe++];
    e->sol = sol;
    e->gun = gun;
    memcpy(e->M, M, 64);
    memcpy(e->mn, mn, 12);
    memcpy(e->mx, mx, 12);
    e->range = range;
    e->a = (uint8_t)a;
    e->b = (uint8_t)b;
    e->c = (uint8_t)c;
}
static void hack_list_clear(void *c) {
    (void)c;
    g_nhe = 0;
}
static void hack_list(void *c, int sol, int trig, int tur) {
    (void)c;
    g_nhe = 0;
    float range = 0, trange = 0;
    eagl_eye_hack_ranges(&range, &trange);
    int found = 0;
    for (int i = 0; i < g_nsol; i++) {
        Soldier *o = &g_sol[i];
        if (!o->ag || !o->sm || eagl_npcsm_shield_up(o->sm)) continue;
        int hacked = o->ag->ti.mul != 1.0f, tg = sol == i;
        if (tg) found = 1;
        for (int k = 0; k < 4; k++) {
            const NpcGun *g = &o->gun[k];
            if (!g->d || !g->shown || !g->d->mesh[0]) continue;
            int mi = (int)(g->d - g_nwd);
            float M[16];
            if (mi < 0 || mi >= 128 || !g_gbok[mi] || !gun_world(o, k, M)) continue;
            he_add(i, k, M, g_gbmin[mi], g_gbmax[mi], range, tg, hacked, 0, range);
        }
    }
    if (g_hack_objs) {
        EaglHackObj ob[32];
        int n = g_hack_objs(g_hack_objs_ctx, trig, tur, &found, ob, 32, NULL);
        for (int i = 0; i < n; i++)
            he_add(-1, -1, ob[i].M, ob[i].mn, ob[i].mx, ob[i].range, ob[i].a, 0, ob[i].c, range);
    }
}
/* the hack overlay's On, single player (the game-type-4 paths aside): the target's position (the soldier
 * else the switch; else the turret; none: nothing), then of
 * the near list the first entry flagged +0x3d4, else the nearest (none: nothing). A soldier target: each of
 * its four guns shown gets the ParticleForNPCs systems: a looping one
 * goes in the gun's +0x2c0 list and is attached only while that list was empty when
 * the gun came up, else it is removed; a finite one is attached. Otherwise the Particle systems at the entry's
 * first box centre through its object's world matrix (GERA: the matrix the list took this step). */
/* the parent is the gun object itself. GERA keys it by the soldier's agent (heap, stable) and the
 * gun slot in its low bits: soldier indices move when the array is compacted (a removed soldier), and an index key made
 * a system follow whichever soldier took the slot */
static int gun_parent(void *ctx, float M[16]) {
    uintptr_t v = (uintptr_t)ctx;
    int k = (int)(v & 3);
    const Soldier *s = sol_by_agent((const EaglAgent *)(v & ~(uintptr_t)3));
    return s && gun_world(s, k, M);
}
static void hack_on_fx(void *c, int sol, int trig, int tur) {
    (void)c;
    float pos[3];
    if (sol >= 0 && sol < g_nsol)
        memcpy(pos, &g_sol[sol].M[12], 12);
    else if ((trig >= 0 || tur >= 0) && g_hack_objs) {
        int f = 0;
        if (!g_hack_objs(g_hack_objs_ctx, trig, tur, &f, NULL, 0, pos)) return;
    } else
        return;
    int best = -1;
    float bd = 0.0f;
    for (int i = 0; i < g_nhe; i++) {
        if (g_he[i].a) {
            best = i;
            break;
        }
        float ctr[3];
        box_centre_world(g_he[i].M, g_he[i].mn, g_he[i].mx, ctr);
        float d = sqrtf((pos[0] - ctr[0]) * (pos[0] - ctr[0]) + (pos[1] - ctr[1]) * (pos[1] - ctr[1]) +
                        (pos[2] - ctr[2]) * (pos[2] - ctr[2]));
        if (best < 0 || d < bd) {
            bd = d;
            best = i;
        }
    }
    if (best < 0 || !g_parts) return;
    const uint32_t *l;
    int n;
    if (sol >= 0 && sol < g_nsol) {
        Soldier *o = &g_sol[sol];
        n = eagl_eye_pfx(EYE_PFX_HACK_NPC, &l);
        for (int k = 0; k < 4 && o->ag; k++) { /* (GERA: the parent key is the agent) */
            NpcGun *g = &o->gun[k];
            if (!g->d || !g->shown) continue;
            int first = g->npfx <= 0;
            for (int i = 0; i < n; i++) {
                int h = eagl_parts_create(g_parts, l[i], 0);
                if (h < 0) {
                    logf_("eye: hack particle %08x is not defined", (unsigned)l[i]);
                    continue;
                }
                if (eagl_parts_infinite(g_parts, h)) {
                    if (!first) {
                        eagl_parts_kill(g_parts, h);
                        continue;
                    }
                    if (g->npfx < 8) g->pfx[g->npfx++] = h;
                }
                eagl_parts_attach(g_parts, h, gun_parent, (void *)((uintptr_t)o->ag | (uintptr_t)k));
            }
        }
        logf_("eye: the hack's particles on %s's guns", sol_name(o));
        return;
    }
    const HackEnt *e = &g_he[best];
    float M[16];
    memcpy(M, e->M, 64);
    if (e->sol >= 0) gun_world(&g_sol[e->sol], e->gun, M);
    float ctr[3];
    box_centre_world(M, e->mn, e->mx, ctr);
    memcpy(&M[12], ctr, 12); /* T(centre) x W: W's rows, the centre's world position */
    n = eagl_eye_pfx(EYE_PFX_HACK, &l);
    for (int i = 0; i < n; i++) {
        int h = eagl_parts_create(g_parts, l[i], 0);
        if (h >= 0)
            eagl_parts_set_matrix(g_parts, h, M);
        else
            logf_("eye: hack particle %08x is not defined", (unsigned)l[i]);
    }
}
/* the brackets (the hack overlay's, then): for the overlay's owner viewport, the player alive
 * and the overlay's state (+0x180) not 0, each near entry: d = |player - its first box centre|, r its range:
 * alpha 255 while d <= r / 2, else trunc((1 - min(d, r) / r) x 2 x 255); the item (alpha | the box
 * count << 8 | 0x10000 a | 0x20000 b | 0x40000 c) to bucket 0x1c with:
 *  - every box's 8 corners through its matrix and the viewport's view-projection (+0x150): the clip-space min / max of
 *    all four components (no divide); centre c and half h; s = max(hx, hy); wmin = cw - hw; aw = |wmin|; z = cz - hz;
 *    culled when z > aw or -aw > z; arm = min(0.04 aw, 0.4 x 2s); thickness t = 0.017 aw
 * ;
 *  - colour: a: 0xffff0000 x alpha; else b: red at alpha / 2; else c: 0x5c5c5c at alpha / 2; else 0xffc800; the outer
 *    vertices the same rgb at alpha 0;
 *  - four L-shaped 6-vertex triangle strips (GeoPrimState type 5) at the square's corners (x0 = cx - s .. x1 = cx + s),
 *    each {(x0, y0 + arm), (x0 - t, y0 + arm), (x0, y0), (x0 - t, y0 - t), (x0 + arm, y0), (x0 + arm, y0 - t)} and its
 *    mirrors, at (z, wmin), taken back through the inverse view-projection
 *    and drawn through it again with an identity matrix: the same clip positions;
 *  -: no depth writes (restored after); depth LEQUAL (0x203), ABM_BLEND, blending on
 *    no alpha test, no culling, no texture.
 * GERA: the clip space is GL's (z in -w .. w): the cull test takes the D3D depth (z + w) / 2 of the near corner. */
static const char *RET_VS = "attribute vec4 aPos; attribute vec4 aCol; varying vec4 vCol;\n"
                            "void main() { vCol = aCol; gl_Position = aPos; }\n";
static const char *RET_FS = "varying vec4 vCol;\nvoid main() { gl_FragColor = vCol; }\n";
static GLuint g_retp, g_retvbo;
static void ret_prog(void) {
    if (g_retp) return;
    GLuint vs = glCreateShader(GL_VERTEX_SHADER), fs = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(vs, 1, &RET_VS, NULL);
    glCompileShader(vs);
    glShaderSource(fs, 1, &RET_FS, NULL);
    glCompileShader(fs);
    g_retp = glCreateProgram();
    glAttachShader(g_retp, vs);
    glAttachShader(g_retp, fs);
    glBindAttribLocation(g_retp, 0, "aPos");
    glBindAttribLocation(g_retp, 3, "aCol");
    glLinkProgram(g_retp);
    glGenBuffers(1, &g_retvbo);
}
/* the eye powers' programs at the start-up, with the others (main.c): compiled at their first use they
 * stalled the frame ~0.4-0.5 s (MRI vision's first draw in "draw: characters", the hack reticle's in the particles'
 * bucket 0x1c). The same programs, made earlier. */
void eagl_chars_eye_gl_init(void) {
    mri_prog();
    ret_prog();
}
void eagl_chars_draw_hack_reticle(const EaglCharView *v) {
    if (!g_nhe || !eagl_eye_reticle_on() || !(0.0f < g_pl_ag.hp)) return;
    ret_prog();
    float VP[16];
    mul_cm(v->P, v->V, VP);
    static float buf[96 * 24 * 8];
    int nv = 0;
    for (int i = 0; i < g_nhe; i++) {
        const HackEnt *e = &g_he[i];
        float ctr[3];
        box_centre_world(e->M, e->mn, e->mx, ctr);
        const float *p = g_pl_ag.pos;
        float d = sqrtf((p[0] - ctr[0]) * (p[0] - ctr[0]) + (p[1] - ctr[1]) * (p[1] - ctr[1]) +
                        (p[2] - ctr[2]) * (p[2] - ctr[2]));
        int alpha = 0xff;
        if (e->range * 0.5f < d) {
            float q = d > e->range ? e->range : d;
            alpha = (int)((1.0f - q / e->range) * 2.0f * 255.0f);
        }
        /* / 58 */
        float mn[4] = { FLT_MAX, FLT_MAX, FLT_MAX, FLT_MAX }, mx[4] = { -FLT_MAX, -FLT_MAX, -FLT_MAX, -FLT_MAX };
        for (int k = 0; k < 8; k++) {
            float l[3] = { k & 1 ? e->mx[0] : e->mn[0], k & 2 ? e->mx[1] : e->mn[1], k & 4 ? e->mx[2] : e->mn[2] };
            float w[3];
            for (int a = 0; a < 3; a++) w[a] = l[0] * e->M[a] + l[1] * e->M[4 + a] + l[2] * e->M[8 + a] + e->M[12 + a];
            float cc[4];
            for (int r = 0; r < 4; r++) cc[r] = VP[r] * w[0] + VP[4 + r] * w[1] + VP[8 + r] * w[2] + VP[12 + r];
            cc[2] = (cc[2] + cc[3]) * 0.5f; /* the corner's D3D clip z (GL's -w..w to D3D's 0..w) */
            for (int r = 0; r < 4; r++) {
                if (cc[r] < mn[r]) mn[r] = cc[r];
                if (cc[r] > mx[r]) mx[r] = cc[r];
            }
        }
        float hx = (mx[0] - mn[0]) * 0.5f, hy = (mx[1] - mn[1]) * 0.5f, hz = (mx[2] - mn[2]) * 0.5f,
              hw = (mx[3] - mn[3]) * 0.5f;
        float cx = hx + mn[0], cy = hy + mn[1], cz = hz + mn[2], cw = hw + mn[3];
        float s = hx < hy ? hy : hx, wmin = cw - hw, aw = fabsf(wmin), z = cz - hz;
        if (z > aw || -aw > z) continue; /* (D3D clip z, as the original's) */
        float zg = z * 2.0f - wmin;      /* the strips' (z, wmin) back to GL clip space */
        float t = aw * 0.017f, arm = aw * 0.04f;
        if (arm > 2.0f * s * 0.4f) arm = 2.0f * s * 0.4f;
        uint32_t rgb = 0xffc800;
        int ca = alpha;
        if (e->a)
            rgb = 0xff0000;
        else if (e->b) {
            rgb = 0xff0000;
            ca = alpha / 2;
        } else if (e->c) {
            rgb = 0x5c5c5c;
            ca = alpha / 2;
        }
        float cr = (float)(rgb >> 16 & 0xff) / 255.0f, cg = (float)(rgb >> 8 & 0xff) / 255.0f,
              cb = (float)(rgb & 0xff) / 255.0f;
        float x0 = cx - s, x1 = cx + s, y0 = cy - s, y1 = cy + s;
        const float C[4][2] = { { x0, y0 }, { x1, y0 }, { x0, y1 }, { x1, y1 } };
        const float S[4][2] = { { 1, 1 }, { -1, 1 }, { 1, -1 }, { -1, -1 } }; /* the arms' directions */
        for (int q = 0; q < 4 && nv + 6 <= 96 * 24; q++) {
            float X = C[q][0], Y = C[q][1], sx = S[q][0], sy = S[q][1];
            const float P6[6][2] = {
                { X, Y + sy * arm },        { X - sx * t, Y + sy * arm }, { X, Y },
                { X - sx * t, Y - sy * t }, { X + sx * arm, Y },          { X + sx * arm, Y - sy * t }
            };
            for (int j = 0; j < 6; j++) {
                float *o = &buf[(nv + j) * 8];
                o[0] = P6[j][0];
                o[1] = P6[j][1];
                o[2] = zg;
                o[3] = wmin;
                o[4] = cr;
                o[5] = cg;
                o[6] = cb;
                o[7] = (j & 1) ? 0.0f : (float)ca / 255.0f;
            }
            nv += 6;
        }
    }
    if (!nv) return;
    glUseProgram(g_retp);
    for (int i = 0; i < 8; i++) glDisableVertexAttribArray(i);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(3);
    glBindBuffer(GL_ARRAY_BUFFER, g_retvbo);
    glBufferData(GL_ARRAY_BUFFER, nv * 32, buf, GL_DYNAMIC_DRAW);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 32, (void *)0);
    glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, 32, (void *)16);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glBlendEquation(GL_FUNC_ADD);
    for (int q = 0; q < nv; q += 6) glDrawArrays(GL_TRIANGLE_STRIP, q, 6);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glDisableVertexAttribArray(0);
    glDisableVertexAttribArray(3);
    glUseProgram(0);
}
/* ---- the Magnetic Field. A soldier is named by its AI agent (stable) */
/* single player: every scene object (in its order) whose character has an AI alive
 * (above 0) and not of team 1: its JO_thoracic as a 0.1 sphere
 * against the frustum w x h, near 1, far Range; the original squared distance from the camera (999999 outside), the
 * smallest below 999998 wins. No line of sight. */
static const void *eye_field_find(void *c, const float L[16], float range, float fw, float fh) {
    (void)c;
    EaFrustum F;
    ea_frustum(&F, fw, fh, 1.0f, range, L);
    const float cam[3] = { L[12], L[13], L[14] };
    float best = 999998.0f;
    const void *tgt = NULL;
#ifdef GERA_LOG_EYE
    /* (diagnostics, GERA_LOG_EYE builds: a summary every 60 calls, i.e. about every 2 s while the field is selected) */
    static int calls;
    int dbg = (calls++ % 60) == 0, nall = 0, nai = 0, nlive = 0, njoint = 0, nin = 0;
    float nd = 1e30f;
    const Soldier *ns = NULL;
    int nsin = 0;
#endif
    for (int i = 0; i < g_nsol; i++) {
        Soldier *o = &g_sol[i];
#ifdef GERA_LOG_EYE
        nall++;
#endif
        if (!o->ag || !o->sm) continue;
#ifdef GERA_LOG_EYE
        nai++;
#endif
        if (!(0.0f < o->ag->hp) || o->ag->team == 1) continue;
#ifdef GERA_LOG_EYE
        nlive++;
#endif
        int j = o->Wm ? eagl_skel_find(&g_ct[o->ct].skel, "JO_thoracic") : -1;
        if (j < 0) continue;
        float p[3];
        ea_joint_point(&o->Wm[j][12], o->M, p);
        int in = ea_frustum_sphere(&F, p, 0.1f) != 1;
        float d = in ? ea_dist2(p, cam) : 999999.0f;
#ifdef GERA_LOG_EYE
        njoint++;
        nin += in;
        float dd = ea_dist2(p, cam);
        if (dd < nd) {
            nd = dd;
            ns = o;
            nsin = in;
        }
#endif
        if (d < best) {
            best = d;
            tgt = o->ag;
        }
    }
#ifdef GERA_LOG_EYE
    if (dbg)
        logf_(
            "eye: field search (range %.1f, frustum %.2f x %.2f; cam %.1f %.1f %.1f row 1 %.2f %.2f %.2f): soldiers %d, with AI %d, "
            "alive enemies %d, with JO_thoracic %d, in the frustum %d; nearest %s at %.1f m (%s); target %s",
            range, fw, fh, cam[0], cam[1], cam[2], L[4], L[5], L[6], nall, nai, nlive, njoint, nin,
            ns ? sol_name(ns) : "-", ns ? sqrtf(nd) : 0.0f, ns ? (nsin ? "inside" : "outside") : "-",
            tgt ? sol_name(sol_by_agent((const EaglAgent *)tgt)) : "none");
#endif
    return tgt;
}
/* tests.: in a meat-shield state (+0x240 bits 20 / 18) the target whose AI (character +0xea0, its
 * returns itself) is the player AI's +0xca4 (the player node's: player +0x2b0, the AI the
 * FirstPersonViewScript made) is let go: +0xca4 is the player's meat-shield target, the same chain
 * (the adrenaline drain), read: GERA's g_mc.target. Then its NPC instance's MagFieldSensitive
 * the NPCMutator +0x2fd4's, its eye shield up, AI health below 0 (
 * against 0.0: 0 itself passes): let go. AI mode 8: nothing, the link kept */
static int eye_field_check(void *c, const void *k) {
    (void)c;
    Soldier *s = sol_by_agent(k);
    if (!s || !s->ag || !s->sm) return -1;
    if ((g_ph.flags & (1u << 20 | 1u << 18)) && g_mc.target == s->ag) return -1;
    /* MagFieldSensitive is a field of the NPC instance class, not the Archetype's: the original pushes the name
     * for (ret 4) on the character's, the placement instance (the death drops' same chain).
     * Campaign: 1,738 NPC instances 1, 23 are 0; no Archetype schema has the field */
    if (!s->npc || !bpd_get_int(g_bpd, (const BpdObject *)s->npc, "MagFieldSensitive", 0)) {
        logf_("eye: %s is not MagFieldSensitive", sol_name(s));
        return -1;
    }
    if (s->mut.type && !mut_field_ok(s)) {
        logf_("eye: %s's NPCMutator says no", sol_name(s));
        return -1;
    }
    if (eagl_npcsm_shield_up(s->sm)) {
        logf_("eye: %s has its eye shield up", sol_name(s));
        return -1;
    }
    if (s->ag->hp < 0.0f) return -1;
    if (s->ag->mode == 8) return 0;
    return 1;
}
/* the turn to the camera: the forward (row 1) against the flat unit direction to the camera's position
 * acos (the CRT's), negated when f.y d.x - d.y f.x > 0; on a copy of the
 * character's world matrix (+0x70), then = the scene object's, which (no parent, +0x18)
 * writes the local matrix +0x30 only. A character never uses it: its world matrix +0x70 is copied from +0x30 only for
 * objects placed by a parent (with +0xb8, set on attached objects), and its physics step
 * rebuilds +0x70 from the orientation quaternion +0x188 (set and the step's slerp to
 * +0x200), which the turn leaves alone. So in the shipped game the NPC does not turn: GERA only logs the angle */
static void eye_field_face(void *c, const void *k, const float cam[3]) {
    (void)c;
    Soldier *s = sol_by_agent(k);
    if (!s) return;
    float fx = s->M[4], fy = s->M[5];
    float dx = cam[0] - s->M[12], dy = cam[1] - s->M[13], dz = 0.0f;
    float l = (float)sqrt(((double)dz * dz + (double)dy * dy) + (double)dx * dx);
    if (l != 0.0f) {
        float kk = 1.0f / l;
        dx = kk * dx;
        dy = kk * dy;
        dz = kk * dz;
    }
    float a = (float)acos((double)((fx * dx + fy * dy) + dz * 0.0f));
    if (0.0f < fy * dx - dy * fx) a = 0.0f - a;
    logf_(
        "eye: the magnetic field's turn of %s (%.3f rad) goes to its unused local matrix (+0x30): no turn",
        sol_name(s), a);
}
static void eye_field_grab(void *c, const void *k) { /* 0x59 {the multiplayer tuning, the player} */
    (void)c;
    Soldier *s = sol_by_agent(k);
    if (!s || !s->sm) return;
    logf_("eye: the magnetic field takes %s (0x59)", sol_name(s));
    EaglNpcMsg m = { NPCSM_FIELD_GRAB, &g_pl_ag, 0, NULL };
    eagl_npcsm_send(s->sm, &m);
}
static void eye_field_fx(void *c, const void *k, const float L[16], const uint32_t *pfx, int n, float dist) {
    (void)c;
    Soldier *s = sol_by_agent(k);
    if (!s || !g_parts) return;
    int j = s->Wm ? eagl_skel_find(&g_ct[s->ct].skel, "JO_thoracic") : -1;
    if (j < 0) return;
    /* x2 */
    float W[16];
    mat4_mul(s->Wm[j], s->M, W);
    float d[3] = { W[12] - L[12], W[13] - L[13], W[14] - L[14] };
    float l = (float)sqrt(((double)d[2] * d[2] + (double)d[1] * d[1]) + (double)d[0] * d[0]);
    if (l != 0.0f) {
        float kk = 1.0f / l;
        d[0] = kk * d[0];
        d[1] = d[1] * kk;
        d[2] = d[2] * kk;
    }
    W[12] = L[12] + d[0] * dist;
    W[13] = d[1] * dist + L[13];
    W[14] = d[2] * dist + L[14];
    for (int i = 0; i < n; i++) {
        int h = eagl_parts_create(g_parts, pfx[i], 0);
        if (h >= 0)
            eagl_parts_set_matrix(g_parts, h, W);
        else
            logf_("eye: the magnetic field's particle %08x is not defined", (unsigned)pfx[i]);
    }
}
/* the field overlay's particles. The holder's system follows mode 3
 * (+0xb4 = 3): world = local (the identity: local argument is 0) x J x the parent's world matrix (GERA's s->M), J the
 * overlay's +0x1d0 / +0x210 read again every update. J x W order: J's rows 0..2 are
 * the identity, so W's rows; its row 3 (t, 1) gives the position below. A parent gone (the weak link +0x18 cleared)
 * leaves world = local. */
static int field_pfx_parent(void *ctx, float R[16]) {
    const FieldPfxCtx *c = ctx;
    Soldier *s = c->key ? sol_by_agent(c->key) : NULL;
    if (!s) {
        static const float I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
        memcpy(R, I, 64);
        return 1;
    }
    const float *J = c->J, *W = s->M;
    float tx = J[12], ty = J[13], tz = J[14], tw = J[15];
    float x = ((ty * W[4] + tw * W[12]) + tz * W[8]) + tx * W[0];
    float y = ((tz * W[9] + tx * W[1]) + ty * W[5]) + W[13] * tw;
    float z = ((ty * W[6] + W[14] * tw) + tz * W[10]) + tx * W[2];
    memcpy(R, W, 48);
    R[12] = x;
    R[13] = y;
    R[14] = z;
    R[15] = 1.0f;
    return 1;
}
static int eye_field_joint(void *c, const void *k, float p[3], float W[16]) {
    (void)c;
    Soldier *s = sol_by_agent(k);
    if (!s || !s->Wm) return 0;
    if (!p) return 1;
    int j = eagl_skel_find(&g_ct[s->ct].skel, "JO_thoracic");
    if (j < 0) {
        logf_("eye: %s has no JO_thoracic: the field's particles stay", sol_name(s));
        return 0;
    }
    memcpy(p, &s->Wm[j][12], 12); /* +0x138 + j x 0x40, row 3 */
    memcpy(W, s->M, 64);
    return 1;
}
static int eye_field_pfx(void *c, const void *k, uint32_t crc, const float *J) {
    (void)c;
    Soldier *s = sol_by_agent(k);
    if (!s || !g_parts) return -1;
    int h = eagl_parts_create(g_parts, crc, 0);
    if (h < 0) {
        logf_("eye: the field's particle %08x is not defined", (unsigned)crc);
        return -1;
    }
    FieldPfxCtx *x = &g_fpctx[g_nfpctx++ & 7];
    x->key = s->ag;
    x->J = J;
    eagl_parts_attach(g_parts, h, field_pfx_parent, x); /* +0xb8 = 1, +0xb4 = 3 */
    /* the holder links a looping one */
    return eagl_parts_infinite(g_parts, h) ? h : -1;
}
static void eye_pfx_kill(void *c, int h) {
    (void)c;
    if (g_parts) eagl_parts_destroy(g_parts, h);
}
static int eye_field_pos(void *c, const void *k, float p[3]) {
    (void)c;
    Soldier *s = sol_by_agent(k);
    if (!s) return 0;
    p[0] = s->M[12];
    p[1] = s->M[13];
    p[2] = s->M[14];
    return 1;
}
static void eye_field_gravity(void *c, const void *k, int on) { /* +0x281 (GERA's z_anim: 1 = +0x281 cleared) */
    (void)c;
    Soldier *s = sol_by_agent(k);
    if (s) s->z_anim = on ? 0 : 1;
}
/* only in the placement modes 0 / 4 (+0x230) and without +0x284 (GERA has none): hurtling (+0x22b = 1),
 * +0x229 = 0;: +0x22b = 0 */
static void eye_field_hurtle(void *c, const void *k, int on) {
    (void)c;
    Soldier *s = sol_by_agent(k);
    if (!s) return;
    if (!on) {
        s->hurtle = 0;
        return;
    }
    if ((s->ms_mode == 0 || s->ms_mode == 4) && !s->hurtle) {
        s->hurtle = 1;
        /* hurtling (skips the animation's motion and turn, keeps +0x1c0 (the last step's velocity),
         * adds no gravity; touching ground or a wall: +0x22b = 0 and EndHurtlingHitGround / Wall, which only
         * CThrownState takes). The field sets it at the player's update and clears it at the throw in its
         * post-physics pass, in the same frame. The original can step an NPC once in between (the bus timers
         * tick before the objects update, so EyePowerTargetReady can arrive before the player's update and an
         * NPC updated after the player then moves with its last velocity for that step). In GERA the timer and the
         * animation's token both arrive in the NPC's own step (objects_step), which runs after the player's per-step:
         * the flag is never up during an NPC step, so its motion is not modelled */
    }
}
static void eye_field_throw(void *c, const void *k, const float dir[3], float power) { /* 0x3e */
    (void)c;
    Soldier *s = sol_by_agent(k);
    if (!s || !s->sm) return;
    float d[5] = { dir[0], dir[1], dir[2], 1.0f, power };
    EaglNpcMsg m = { NPCSM_FIELD_THROW, &g_pl_ag, 0, d };
    eagl_npcsm_send(s->sm, &m);
}
static void eye_field_release(void *c, const void *k) { /* 0x5e */
    (void)c;
    Soldier *s = sol_by_agent(k);
    if (!s || !s->sm) return;
    EaglNpcMsg m = { NPCSM_FIELD_RELEASE, &g_pl_ag, 0, NULL };
    eagl_npcsm_send(s->sm, &m);
}
static void eye_field_tell(void *c, int id, const void *k) {
    (void)c;
    fpv_msg_from((EaglAgent *)k, id);
}
static float g_pl_move[2]; /* +0x2a4 / +0x2a8 */
void eagl_chars_set_player_move(const float mv[2]) {
    g_pl_move[0] = mv[0];
    g_pl_move[1] = mv[1];
}
static void eye_player_frame(void *c, float M[16], float st[2], float pos[3]) {
    (void)c;
    float y = g_pl_yaw * (float)M_PI / 180.0f, cy = cosf(y), sy = sinf(y);
    float W[16] = { cy, sy, 0, 0, -sy, cy, 0, 0, 0, 0, 1, 0, g_cam_feet[0], g_cam_feet[1], g_cam_feet[2], 1 };
    memcpy(M, W, 64);
    st[0] = g_pl_move[0];
    st[1] = g_pl_move[1];
    pos[0] = g_cam_feet[0];
    pos[1] = g_cam_feet[1];
    pos[2] = g_cam_feet[2];
}
static int eye_char_shielded(void *c, int k) {
    (void)c;
    return k >= 0 && k < g_nsol && eagl_npcsm_shield_up(g_sol[k].sm);
}
/* (GERA casts the sphere in bullet_cast when it is up) */
static void eye_bubble(void *c, int on) {
    (void)c;
    (void)on;
}
void eagl_chars_eye_host(const EaglEyeHost *base) {
    EaglEyeHost h;
    memset(&h, 0, sizeof(h));
    if (base) h = *base;
    h.play = eye_play;
    h.stop = eye_stop;
    h.hud_event = eye_hud_event;
    h.tell_self = eye_tell;
    h.chars = eye_chars;
    h.char_pos = eye_char_pos;
    h.char_mark = eye_mark;
    h.aim_char = eye_aim;
    h.hack_soldier = eye_hack_soldier;
    h.hack_soldier_use = eye_hack_soldier_use;
    h.char_shielded = eye_char_shielded;
    h.bubble = eye_bubble;
    h.field_find = eye_field_find;
    h.field_check = eye_field_check;
    h.field_face = eye_field_face;
    h.field_grab = eye_field_grab;
    h.field_joint = eye_field_joint;
    h.field_pfx = eye_field_pfx;
    h.pfx_kill = eye_pfx_kill;
    h.field_fx = eye_field_fx;
    h.field_pos = eye_field_pos;
    h.field_gravity = eye_field_gravity;
    h.field_hurtle = eye_field_hurtle;
    h.field_throw = eye_field_throw;
    h.field_release = eye_field_release;
    h.field_tell = eye_field_tell;
    h.player_frame = eye_player_frame;
    h.hack_list = hack_list;
    h.hack_list_clear = hack_list_clear;
    h.hack_on_fx = hack_on_fx;
    if (!h.log) h.log = logf_;
    eagl_eye_set_host(&h);
}
int eagl_chars_player_dead_flag(void) {
    return g_ph.dead_on;
} /* +0xf60 (DeadState; GERA: its +0x38) */

/* ------------------------------------------------------------------ the CSA box's driver
 * From the post-physics pass (after the HUD's values), with a HUD, its prompts shown (1) and the
 * HUD on (eagl_hud_on: else it returns, the box keeping its state), every step:
 *  1. a grabbable soldier, not crouched (+0x240 bit 0) nor bit 21, unless the eye's shield is on: alive and
 *     (1): "CSA_take_hostage", the Action button;
 *  2. a prompt held (+0x4c8; a hack prompt only with the EM hack selected, and not over a weapon pickup): outside the
 *     meat-shield states, without bit 10, alive: its text with the Action button; no text drops the prompt;
 *  3. a weapon pickup offered (+0x288): not +0x11d3 / +0x11d0, the hands not raising / lowering (states 7 /
 * 8), outside the meat-shield states, alive, not a grenade (PlayerGrenadeHE[MP], GrenadeHE[MP]): the weapon's
 * ToyBoxName
 *     ("Weapon name here!" without one), its DisplayName icon, ActionL and ActionR;
 *  otherwise HideCSABox. */
static int (*g_pr_state)(void *ctx, int *hack, uint32_t *text);
static void (*g_pr_drop)(void *ctx);
static void *g_pr_ctx;
void eagl_chars_set_prompt_host(int (*st)(void *, int *, uint32_t *), void (*drop)(void *), void *ctx) {
    g_pr_state = st;
    g_pr_drop = drop;
    g_pr_ctx = ctx;
}
/* The player update's prompt sound (after the physics step's pickups, the
 * footsteps and the auto level; before the heartbeat). Its own tests, not the CSA driver's (no
 * grenade, alive, bit 21 or hack-selection tests where has them):
 *  - a weapon pickup offered (+0x288): outside the meat-shield states (+0x240 bits 20 / 18), the hands not raising /
 *    lowering, not +0x11d0 (taken as 0, as in the driver), health above 0;
 *  - a prompt held (+0x4c8, a hack prompt too): outside bits 20 / 18 and bit 10;
 *  - a grabbable soldier, not crouched (+0x240 bit 0), the eye's shield not on (+0x694).
 * None: +0x428 = 0. One, with +0x428 still 0: HUD_PopUp (2D, no node: with the alias CRC at +0x20) unless
 * (multiplayer only: game mode 2 / 3), then +0x428 = 1. So it plays once each time a prompt comes up. */
void eagl_chars_player_popup(void) {
    const uint32_t f = g_ph.flags;
    const int meat = (f & (1u << 20)) || (f & (1u << 18));
    const int weapon = g_hand.pending && !meat && pw_can_take() && 0.0f < g_pl_ag.hp;
    int held = g_pr_state ? g_pr_state(g_pr_ctx, NULL, NULL) : 0;
    const int prompt = held && !meat && !(f & (1u << 10));
    const int hostage = ms_grabbable() && !(f & 1u) && !eagl_eye_shield_on();
    if (!weapon && !prompt && !hostage) {
        g_ph.popup = 0;
        return;
    }
    if (g_ph.popup) return;
    ph_snd("HUD_PopUp"); /* (0 in single player) */
    logf_("player: HUD_PopUp (%s)", weapon ? "weapon pickup" : prompt ? "prompt" : "hostage");
    g_ph.popup = 1;
}
static void csa_step(void) {
    if (!eagl_hud_on()) return;
    const int alive = 0.0f < g_pl_ag.hp, meat = (g_ph.flags & (1u << 20 | 1u << 18)) != 0;
    if (ms_grabbable() && !(g_ph.flags & 1u) && !(g_ph.flags & (1u << 21)) && !eagl_eye_shield_on() && alive) {
        eagl_hud_csa_show_key(eagl_crc32("CSA_take_hostage"), 0, 4);
        return;
    }
    int hack = 0;
    uint32_t key = 0;
    int held = g_pr_state ? g_pr_state(g_pr_ctx, &hack, &key) : 0;
    int prompt = held && (!hack || (eagl_eye_kind() == EYE_CONTROL && !g_hand.pending));
    int weapon = !held || hack; /* (the held, non-hack prompt that cannot show still reaches 3) */
    if (prompt) {
        if (!meat && !(g_ph.flags & (1u << 10)) && alive) {
            const uint16_t *t = key ? eagl_hud_text(key) : NULL;
            if (!t) {
                if (g_pr_drop) g_pr_drop(g_pr_ctx);
                return;
            }
            eagl_hud_csa_show(t, 0, 4);
            return;
        }
    }
    (void)weapon;
    if (g_hand.pending && pw_can_take() && !meat && alive) {
        uint32_t w = g_hand.wtype, toy = 0, disp = 0;
        int found = 0;
        for (uint32_t i = 0; g_bpd && i < g_bpd->nobj; i++) { /* the WeaponTypeTuning */
            const BpdObject *b = &g_bpd->obj[i];
            if (strcmp(b->cls, "WeaponTypeTuning")) continue;
            const char *f = bpd_str(b, "WeaponCRPFile");
            if (!f || crp_type(f) != w) continue;
            const char *tn = bpd_str(b, "ToyBoxName");
            toy = tn && tn[0] ? eagl_crc32(tn) : 0;
            found = 1;
            break;
        }
        /* the icon: the tuning's +0x60, which its loader takes from the PLAYERWEAPON record's DisplayName (the .lfc,
         * not the WeaponTypeTuning's BPD object, which has no such field) */
        for (int i = 0; found && i < g_npwd; i++)
            if (g_pwd[i].otype == w) {
                disp = g_pwd[i].disp;
                break;
            }
        if (w != eagl_crc32("PlayerGrenadeHE") && w != eagl_crc32("PlayerGrenadeHEMP") &&
            w != eagl_crc32("GrenadeHE") && w != eagl_crc32("GrenadeHEMP")) {
            static const uint16_t NONE[] = { 'W', 'e', 'a', 'p', 'o', 'n', ' ', 'n', 'a',
                                             'm', 'e', ' ', 'h', 'e', 'r', 'e', '!', 0 };
            const uint16_t *t = toy ? eagl_hud_text(toy) : NONE;
            if (!found) NPC_ONCE("csa: the offered weapon has no WeaponTypeTuning");
            eagl_hud_csa_show(t, disp, 3);
            return;
        }
    }
    eagl_hud_csa_hide();
}

static void skin_gpu_free(SkinGpu *g);
/* ------------------------------------------------------------------ CAnimObject: eBinding_AnimatedMech's object
 * (1_40's commando ropes). The spawner's makes it through the character factory in mode 0
 * (pool +0x40; mode 0 is used by no other caller): a
 * LIGHTANIMOBJECT of levelfile.lfc (Skeleton, Mesh, Texture), drawn by the characters' SkinnedRenderNode (the
 * soldiers' draw: irradiance at its origin, lights, IrradAmb, fog).
 *  - placement: the original resets the matrix +0x70 to identity, sets its
 *    translation to the instance's position; the instance's angles (the third negated) go to the orientation quaternion
 * +0x188 only. Nothing of this class rebuilds +0x70
 *    from +0x188 (only the soldiers' physics step and do), and the world matrix is, so the object keeps the identity
 * rotation. (All three ropes have an identity instance rotation.)
 *  - the update: the animation component advances; its root motion goes to,
 *    which is (a plain ret) for this class: the object never moves. The component's takes the root
 *    joint's motion out of the pose (the root joint reset), as the soldiers' track.
 *  - the script's Enter: +0x281 = 0, then the original plays the AnimGraph
 *    "file:entry" on the component, done handler +0x2b0 (+0x315 = 1, no message for id
 *    -1). An entry that ends in a MessageOperation holds its last pose and never stops (eagl_graph.h msg_hold).
 *  - type +0x31c = the factory's mode (0): not a shadow caster (takes types 1 and 2 only); no MRI mark.
 *  - its proximity entity (type 0 at +0x2c0) sends NPC enters: GERA tracks the irradiance volumes with it (as
 *    the soldiers' eagl_irr_track); other volumes are the script's (none contains a rope in the campaign). */
static int animtype(const Lfc *l, uint32_t type) {
    for (int i = 0; i < g_naot; i++)
        if (g_aot[i].type == type) return g_aot[i].ok ? i : -1;
    AnimType *n = realloc(g_aot, (g_naot + 1) * sizeof(AnimType));
    if (!n) return -1;
    g_aot = n;
    AnimType *t = &g_aot[g_naot];
    memset(t, 0, sizeof(*t));
    t->type = type;
    int idx = g_naot++;
    int o = lfc_find(l, eagl_crc32("LIGHTANIMOBJECT"), type);
    if (o < 0) {
        logf_("anim objects: no LIGHTANIMOBJECT with ObjectType %08x", (unsigned)type);
        return -1;
    }
    const char *sk = lfc_str(l, o, "Skeleton", 0);
    const VivEntry *e = sk ? viv_find(g_lv, sk) : NULL;
    t->skelbuf = e ? viv_read(g_lv, e) : NULL;
    if (!t->skelbuf || eagl_skel_load(&t->skel, t->skelbuf, e->size)) {
        logf_("anim objects: skeleton %s missing", sk ? sk : "?");
        return -1;
    }
    t->ib = malloc(t->skel.n * 64);
    for (uint32_t j = 0; j < t->skel.n; j++) memcpy(t->ib[j], t->skel.j[j].invbind, 64);
    const char *tx[4] = { 0 };
    int nt = 0;
    for (uint32_t q = 0; q < 4; q++) {
        const char *s = lfc_str(l, o, "Texture", q);
        if (s) tx[nt++] = s;
    }
    skin_gpu_load(&t->mesh, lfc_str(l, o, "Mesh", 0), tx, nt);
    t->ok = t->mesh.ok;
    logf_("anim objects: type %08x: skeleton %s (%u joints), mesh %s, AlwaysVisible %d, EnableReflection %d",
          (unsigned)type, sk, t->skel.n, t->ok ? "ok" : "MISSING", lfc_int(l, o, "AlwaysVisible", 0),
          lfc_int(l, o, "EnableReflection", 0));
    return t->ok ? idx : -1;
}
/* eagl_chars_init: every eBinding_AnimatedMech instance's type and graph file, loaded up front (g_lv is the init's) */
static void animobj_level(const Lfc *l, const Bpd *bpd) {
    int n = 0;
    for (uint32_t i = 0; i < bpd->nobj; i++) {
        const BpdObject *o = &bpd->obj[i];
        const void *f = bpd_field(bpd, o, "eRuntimeBinding");
        uint32_t b = 0;
        if (f) memcpy(&b, f, 4);
        if (b != eagl_crc32("eBinding_AnimatedMech")) continue;
        const char *crp = bpd_str(o, "ChildType"), *ag = bpd_str(o, "AnimGraph");
        int t = crp ? animtype(l, crp_type(crp)) : -1;
        const AsoFile *a = ag && *ag ? aso_file(ag) : NULL;
        logf_("anim objects: %s: %s, AnimGraph %s (%s)", o->name, t >= 0 ? "type ok" : "NO TYPE", ag ? ag : "-",
              a && a->b ? "loaded" : "missing");
        n++;
    }
    if (n) logf_("anim objects: %d eBinding_AnimatedMech instances", n);
}
static EaglGraphEnv animobj_env(const AnimType *t) {
    EaglGraphEnv e;
    memset(&e, 0, sizeof(e));
    e.bank = &g_bank;
    e.skel = &t->skel;
    /* the engine's MessageOperation (eagl_graph.h); no listener (id -1) */
    e.msg_hold = 1;
    return e;
}
/* + the script's Enter; -1 when the type is missing */
int eagl_chars_animobj_new(const char *name, const char *crp, const float pos[3], const float rot[9],
                           const char *graph) {
    uint32_t type = crp_type(crp);
    int ti = -1;
    for (int i = 0; i < g_naot; i++)
        if (g_aot[i].type == type && g_aot[i].ok) ti = i;
    if (ti < 0) {
        logf_("anim object %s: type %08x not loaded", name, (unsigned)type);
        return -1;
    }
    AnimType *t = &g_aot[ti];
    int h = -1;
    for (int i = 0; i < g_nao; i++)
        if (!g_ao[i].on) {
            h = i;
            break;
        }
    if (h < 0) {
        AnimObj *n = realloc(g_ao, (g_nao + 1) * sizeof(AnimObj));
        if (!n) return -1;
        g_ao = n;
        h = g_nao++;
        memset(&g_ao[h], 0, sizeof(AnimObj));
    }
    AnimObj *a = &g_ao[h];
    SkinInst keep = a->inst; /* (a slot's palette rows / GL buffers are reused) */
    memset(a, 0, sizeof(*a));
    a->inst = keep;
    a->on = 1;
    a->at = ti;
    snprintf(a->name, sizeof(a->name), "%s", name);
    static const float I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    memcpy(a->M, I, 64);
    a->M[12] = pos[0];
    a->M[13] = pos[1];
    a->M[14] = pos[2];
    if (rot && (rot[0] != 1.0f || rot[4] != 1.0f || rot[8] != 1.0f))
        logf_(
            "anim object %s: its instance rotation goes to the quaternion only (+0x188): drawn unrotated, as the original",
            name);
    a->pose = calloc(t->skel.n, sizeof(EaglJointPose));
    a->Wm = calloc(t->skel.n, 64);
    a->S = calloc(t->skel.n, 64);
    eagl_skel_rest(&t->skel, a->pose);
    eagl_irr_reset(&a->irr);
    a->aso = graph && *graph ? aso_file(graph) : NULL;
    const char *colon = graph ? strrchr(graph, ':') : NULL;
    if (a->aso && a->aso->b && colon) {
        EaglGraphEnv e = animobj_env(t);
        int approx = 0;
        a->entry = eagl_graph_entry_index(a->aso->b, a->aso->size, colon + 1);
        a->g = a->entry >= 0 ? eagl_graph_start_index(a->aso->b, a->aso->size, a->entry, &e, &approx) : NULL;
        if (!a->g) logf_("anim object %s: Failed to find ASG entrypoint: %s", name, graph); /* message */
    } else
        logf_("anim object %s: graph %s not loaded", name, graph ? graph : "-");
    logf_("anim object %s made (%s) at (%.2f %.2f %.2f), playing %s", name, crp, pos[0], pos[1], pos[2],
          a->g ? graph : "nothing");
    return h;
}
void eagl_chars_animobj_free(int h) {
    if (h < 0 || h >= g_nao || !g_ao[h].on) return;
    AnimObj *a = &g_ao[h];
    logf_("anim object %s destroyed", a->name);
    eagl_graph_free(a->g);
    free(a->pose);
    free(a->Wm);
    free(a->S);
    /* (the GL buffers stay with the slot) */
    a->g = NULL;
    a->pose = NULL;
    a->Wm = a->S = NULL;
    a->on = 0;
}
static void animobjs_step(float dt) {
    for (int i = 0; i < g_nao; i++) {
        AnimObj *a = &g_ao[i];
        if (!a->on) continue;
        AnimType *t = &g_aot[a->at];
        if (a->g) {
            EaglGraphEnv e = animobj_env(t);
            eagl_graph_update(a->g, &e, dt, a->pose);
            /* the track: a root that stopped is made again from its entry; one ending in a message never
             * stops */
            if (!eagl_graph_playing(a->g)) {
                int idx = eagl_graph_entry_now(a->g);
                if (idx < 0) idx = a->entry;
                int approx = 0;
                EaglGNode *ng = eagl_graph_start_index(a->aso->b, a->aso->size, idx, &e, &approx);
                if (ng && eagl_graph_playing(ng)) {
                    eagl_graph_free(a->g);
                    a->g = ng;
                    a->entry = idx;
                } else
                    eagl_graph_free(ng);
            }
            /* the root joint's motion out of the pose */
            a->pose[0].q[0] = a->pose[0].q[1] = a->pose[0].q[2] = 0;
            a->pose[0].q[3] = 1;
            a->pose[0].p[0] = a->pose[0].p[1] = a->pose[0].p[2] = 0;
        }
        eagl_skel_fk(&t->skel, a->pose, a->Wm);
        eagl_skin_matrices((const float (*)[16])t->ib, (const float (*)[16])a->Wm, t->skel.n, a->S);
        skin_upload(&t->mesh, &a->inst, (const float (*)[16])a->S, t->skel.n);
        eagl_irr_update(&a->irr, dt * 59.94f);
        eagl_irr_track(&g_irrv, &a->irr, &a->M[12]);
    }
}
static void animobjs_draw(const EaglCharView *v) {
    for (int i = 0; i < g_nao; i++) {
        AnimObj *a = &g_ao[i];
        if (!a->on) continue;
        float irr[10][4];
        eagl_irr_expand(eagl_irr_sample(&g_irrv, &a->irr, &a->M[12]), irr);
        eagl_lights_sh(g_lights, &a->M[12], 1.0f, irr);
        irr_amb(irr, &a->M[12], v->eye);
        draw_skin(&g_aot[a->at].mesh, &a->inst, a->M, v->P, v->V, v, 1, irr, 1.0f);
    }
}
static void animobjs_free(void) {
    for (int i = 0; i < g_nao; i++) {
        eagl_chars_animobj_free(i);
        skin_inst_free(&g_ao[i].inst);
    }
    free(g_ao);
    g_ao = NULL;
    g_nao = 0;
    for (int i = 0; i < g_naot; i++) {
        skin_gpu_free(&g_aot[i].mesh);
        eagl_skel_free(&g_aot[i].skel);
        free(g_aot[i].skelbuf);
        free(g_aot[i].ib);
    }
    free(g_aot);
    g_aot = NULL;
    g_naot = 0;
}

/* ------------------------------------------------------------------ the level's teardown
 * The original destroys the characters' subsystems with the level (the soldiers and their AI, the weapons, the player's
 * state, the character types, the animation bank, the projectiles, the shells, the impact tuning;...) and makes them
 * again from the next level's data. GERA frees what eagl_chars_init
 * and the play allocated, then puts every static below back as it was at the process start. Kept across levels: the
 * skin / MRI / silhouette / reticle programs and the white texture (GERA's renderer state, made once), the weapon type
 * and sound CRC tables (from names). */
// clang-format off
#define CHARS_LEVEL_STATE(X)                                                                                           \
    X(g_wtb_kw) X(g_wtb_kb) X(g_wtb_n) X(g_ph) X(g_ms) X(g_hv) X(g_pl_armor_max) X(g_prof_diff) X(g_pl_radius)         \
    X(g_npc_on_npc) X(g_mel_hand) X(g_mel_range) X(g_mel_recovery) X(g_dump_r) X(g_npc_acc) X(g_difficulty)            \
    X(g_npc_health) X(g_npc_armor) X(g_pl_hp_total) X(g_auto_aim) X(g_use_kind) X(g_death_t) X(g_dmg_limb)             \
    X(g_dmg_head) X(g_dmg_body) X(g_vm_cam) X(g_shear) X(g_snd_pos) X(g_snd_playing) X(g_rand) X(g_randctx) X(g_los)   \
    X(g_los_ctx) X(g_threat) X(g_threat_ctx) X(g_npc_enc) X(g_npc_enc_ctx) X(g_cmd_point) X(g_cmd_point_ctx)           \
    X(g_nsol) X(g_sol) X(g_ninv) X(g_inv) X(g_obj_ai) X(g_pl_ag_on) X(g_pl_ag) X(g_nnwd) X(g_nwd) X(g_nbd) X(g_bd)     \
    X(g_nglive) X(g_glive) X(g_vo_on) X(g_vo) X(g_co_find) X(g_co_ctx) X(g_co_spent) X(g_uio_on) X(g_uio) X(g_nimp)    \
    X(g_imp) X(g_cam_feet) X(g_npkd) X(g_pkd) X(g_gh_on) X(g_gh) X(g_pk_hook) X(g_pk_ctx) X(g_slot) X(g_scr_fade)      \
    X(g_nmrec) X(g_mrec) X(g_mc) X(g_snd_play) X(g_snd_stop) X(g_nhe) X(g_pl_armor) X(g_mix_clear) X(g_vp_par)         \
    X(g_bpd) X(g_arms) X(g_vm_M) X(g_vm_ok) X(g_log) X(g_snd_scaled) X(g_has_alias) X(g_cframe) X(g_fpv) X(g_ct)       \
    X(g_distort) X(g_aim_on) X(g_aim_eye) X(g_aim_fwd) X(g_aim_up) X(g_sway) X(g_sway_hold) X(g_sway_w) X(g_sway_m)    \
    X(g_distort_ctx) X(g_wray) X(g_wray_ctx) X(g_area_ray) X(g_area_ctx) X(g_wray_skip) X(g_naso) X(g_aso) X(g_lv)     \
    X(g_parts) X(g_vmv) X(g_pw) X(g_arms_state) X(g_pl) X(g_fsl) X(g_pl_yaw) X(g_pl_move) X(g_amb_on) X(g_amb_near)    \
    X(g_amb_far) X(g_amb_rgb) X(g_enc_team) X(g_enc_team_ctx) X(g_nav) X(g_arms_folder) X(g_sh_refused) X(g_sh_cap)    \
    X(g_sh_used) X(g_nshd) X(g_shd) X(g_sh) X(g_nsh) X(g_sh_spawned) X(g_pl_disp) X(g_nbl) X(g_bl) X(g_bl_spawned)     \
    X(g_bl_last) X(g_bl_full) X(g_bl_owner_pos) X(g_blinky) X(g_pl_cam_ok) X(g_pl_cam) X(g_ntc) X(g_tc) X(g_he)        \
    X(g_ea_target) X(g_cw) X(g_lights) X(g_skin_bad) X(g_skin_max) X(g_wmat) X(g_ndg) X(g_dg) X(g_obj_ghost)           \
    X(g_spec) X(g_envm) X(g_gbok) X(g_gbmax) X(g_gbmin) X(g_hack_objs) X(g_hack_objs_ctx) X(g_bank) X(g_have_bank)     \
    X(g_mask_r) X(g_mcs) X(g_mturn) X(g_vm_eye) X(g_dg_seq) X(g_prev_feet_ok) X(g_prev_feet) X(g_nimp_snd)             \
    X(g_snd_fixed) X(g_imp_snd) X(g_loco) X(g_npc_sq) X(g_npc_sq_ctx) X(g_shdef) X(g_npwd) X(g_pwd) X(g_pw_ids)        \
    X(g_destroy_fn) X(g_destroy_ctx) X(g_nct) X(g_pl_adr) X(g_ea_fr) X(g_obj_expl) X(g_obj_ctx) X(g_fpv_arg)           \
    X(g_mel_yaw) X(g_arms_type) X(g_fire_flag) X(g_fpv_val) X(g_death_anim_end) X(g_mix_set) X(g_mel_att)              \
    X(g_mel_dmg) X(g_shock_msg) X(g_fpv_src) X(g_dbg) X(g_obj_pos) X(g_arms_hidden) X(g_eye_parked) X(g_fpctx)         \
    X(g_nfpctx) X(g_ai_clock) X(g_irrv) X(g_obj_bullet) X(g_mat) X(g_nmat) X(g_decal_add) X(g_area_hit) X(g_bl_hits)   \
    X(g_vp_n) X(g_hand) X(g_pk_logged) X(g_mturn_last) X(g_vm_irr) X(g_bankbuf) X(g_wp_fn) X(g_wp_ctx) X(g_view_ok)    \
    X(g_view_L) X(g_pr_state) X(g_pr_ctx) X(g_pr_drop) X(g_capsol) X(g_have_eye) X(g_last_eye) X(g_vm_L) X(g_capsh)    \
    X(g_shc) X(g_shs) X(g_shi) X(g_shf) X(g_zoom) X(g_trt) X(g_ntrt) X(g_trdef) X(g_koi) X(g_thray) X(g_part_frame)    \
    X(g_aot) X(g_naot) X(g_ao) X(g_nao)
// clang-format on
#define CHARS_LEVEL_NONE(X)
LEVEL_STATE(CHARS_LEVEL_STATE, CHARS_LEVEL_NONE)
static void skin_gpu_free(SkinGpu *g) {
    if (g->buf[0]) glDeleteBuffers(5, g->buf);
    if (g->idx) glDeleteBuffers(1, &g->idx);
    free(g->tex); /* (its textures are g_tc's) */
    free(g->sbox);
    free(g->sboff);
    free(g->amin);
    eagl_skin_free(&g->m);
    memset(g, 0, sizeof(*g));
}
/* a part of its own (not a weapon object's copy of its definition's) */
static void vm_part_free(VmPart *v) {
    if (skin_pending(&v->inst)) chars_skin_sync();
    track_free(v->cur);
    for (int k = 0; k < 2; k++) track_free(v->lay[k].t);
    free(v->ltmp);
    free(v->pose);
    free(v->Wm);
    free(v->S);
    skin_inst_free(&v->inst);
    if (!v->shared) {
        skin_gpu_free(&v->mesh);
        eagl_skel_free(&v->skel);
        free(v->skelbuf);
        free(v->ib);
    }
    memset(v, 0, sizeof(*v));
}
void eagl_chars_free(void) {
    chars_skin_sync();
    /* the skin worker out of every slot: the types are freed below */
    skj_free();
    if (!g_bpd) {
        level_state_reset();
        return;
    }
    /* the dynamic side first, as the level restart's (eagl_chars_restart): the soldiers with their AI, the dump
     * objects, the projectiles, the thrown objects, the weapon objects, the player's sounds */
    for (int i = 0; i < g_nsol; i++) {
        g_sol[i].seen = 0;
        g_sol[i].detached = 0;
    }
    sol_remove_unseen(0);
    for (int q = 0; q < 48; q++)
        if (g_dg[q].on) dump_free(&g_dg[q]);
    eagl_thrown_clear();
    for (int i = 0; i < (int)(sizeof(g_pw) / sizeof(g_pw[0])); i++)
        if (g_pw[i].on) {
            gl_stop_loop(&g_pw[i]);
            pw_destroy(&g_pw[i]);
        }
    for (int k = 0; k < 3; k++) {
        for (int j = 0; j < g_fsl[k].n; j++)
            if (g_snd_stop && g_fsl[k].h[j]) g_snd_stop(g_fsl[k].h[j]);
        g_fsl[k].n = 0;
    }
    free(g_sol);
#ifdef THIRDPERSON_EXPERIMENT
    av_free(); /* the multiplayer avatar (eagl_avatar.inc) */
#endif
    /* the level's definitions: the viewmodel's arms, the player weapons' models, the character types, the textures */
    vm_part_free(&g_arms);
    for (int i = 0; i < g_npwd; i++) {
        g_pwd[i].model.shared = 0;
        vm_part_free(&g_pwd[i].model);
    }
    free(g_pwd);
    for (int i = 0; i < g_nct; i++) {
        CharType *c = &g_ct[i];
        for (int k = 0; k < 3; k++) {
            skin_gpu_free(&c->body[k]);
            skin_gpu_free(&c->head[k]);
        }
        eagl_skel_free(&c->skel);
        free(c->skelbuf);
        free(c->ib);
        free(c->rest_pose);
        free(c->rest);
    }
    animobjs_free();
    free(g_ct);
    for (int i = 0; i < g_ntc; i++)
        if (g_tc[i].t) glDeleteTextures(1, &g_tc[i].t); /* (g_spec / g_envm among them) */
    free(g_tc);
    for (int i = 0; i < g_naso; i++) free(g_aso[i].b);
    free(g_aso);
    free(g_bankbuf);
    free(g_mask_r);
    free(g_nwd);
    free(g_bl);
    free(g_imp);
    free(g_shc);
    free(g_shs);
    free(g_shi);
    eagl_irr_free(&g_irrv);
    eagl_percept_reset();
    level_state_reset();
    logf_("characters: the level's characters freed");
}
