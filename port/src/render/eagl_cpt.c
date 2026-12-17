#include "render/eagl_cpt.h"
#include "render/eagl_model.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/bytes.h"

static int is_unit_normals(const uint32_t *w, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) {
        float v[3];
        eagl_unpack_normal(w[i], v);
        float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if ((l < 0.97f || l > 1.03f) && w[i]) return 0; /* zero = filler vertex */
    }
    return 1;
}

typedef struct {
    uint32_t n, hdr;
} Vb;

/* A render method's parameter table starts at RM+0x40: 8-byte entries {u32, pointer}, entry k feeding
 * command k of the parent render method's constant-upload list. Indices per family.
 * ps: pixel constants 0..3; vs: see EaglCptMesh.vs; fog: index of the constant whose .a is the fog
 * strength, or -1 for the Texture1 form (fog colour = ps1 (CFog::FogColor) x ps0.b, strength ps0.a). */
static const struct {
    const char *family;
    int8_t ps[4], vs[4], fog;
} RM_PARAMS[] = {
    { "Texture1", { 16, 17, -1, -1 }, { -1, -1, -1, -1 }, -1 },
    { "Texture1Lightmap", { 20, 21, -1, -1 }, { -1, -1, -1, -1 }, 1 },
    { "Texture1Envmap", { 22, 23, -1, -1 }, { 21, -1, -1, -1 }, 1 },
    { "Texture2", { 18, 19, 20, -1 }, { -1, -1, -1, -1 }, 2 },
    { "Texture2Lightmap", { 22, 23, 24, 25 }, { -1, -1, -1, -1 }, 3 },
    { "Falloff_Texture1", { 20, 21, -1, -1 }, { 11, 13, 14, 15 }, -1 },
    { "Falloff_Texture2", { 22, 23, 24, -1 }, { 13, 15, 16, 17 }, 2 },
};

/* GeoPrimState strings: "SetAlphaBlendMode=EAGL::ABM_BLEND;SetAlphaTestEnable=true;..." parsed as the
 * engine does; defaults as the engine's constructor. */
static uint16_t gl_factor(const char *v) {
    static const struct {
        const char *n;
        uint16_t gl;
    } F[] = { { "ZERO", 0 },
              { "ONE", 1 },
              { "SRCCOLOR", 0x300 },
              { "INVSRCCOLOR", 0x301 },
              { "SRCALPHASAT", 0x308 },
              { "SRCALPHA", 0x302 },
              { "INVSRCALPHA", 0x303 },
              { "DESTALPHA", 0x304 },
              { "INVDESTALPHA", 0x305 },
              { "DESTCOLOR", 0x306 },
              { "INVDESTCOLOR", 0x307 },
              { "CONSTANTCOLOR", 0x8001 },
              { "INVCONSTANTCOLOR", 0x8002 },
              { "CONSTANTALPHA", 0x8003 },
              { "INVCONSTANTALPHA", 0x8004 } };
    for (unsigned i = 0; i < sizeof(F) / sizeof(F[0]); i++) {
        size_t l = strlen(F[i].n);
        if (!strncmp(v, F[i].n, l) && (v[l] == ',' || v[l] == ';' || !v[l])) return F[i].gl;
    }
    return 1;
}
/* The engine applies the string's "key=value;" tokens in order (the XBOXEXTOBJ_ setters), so a
 * key given twice takes its last value, and SetAlphaBlendMode / XBOXEXTOBJ_SetAlphaBlend override each other by order
 * (both write the mode +0x14 and the factors +0x30..+0x38). 3,613 campaign strings: 18 repeat
 * SetAlphaTestEnable (true, then false) and 11 follow an XBF blend with ABM_BLEND. */
static int tok_is(const char *t, size_t tl, const char *k, const char **v) {
    size_t kl = strlen(k);
    if (tl <= kl || strncmp(t, k, kl) || t[kl] != '=') return 0;
    *v = t + kl + 1;
    return 1;
}
static void parse_state(EaglCptMesh *m, const char *s) {
    m->st.blend = 0;
    m->st.atest = 1;
    m->st.aref = 16;
    m->st.zwrite = 1;
    m->st.cull = 0;
    m->st.src = 0x302;
    m->st.dst = 0x303;
    m->st.eq = 0x8006;
    m->st.colour = 0;
    m->st.const_alpha = 0;
    if (!s) return;
    const char *p = strstr(s, ":::");
    p = p ? p + 3 : s;
    while (*p) {
        size_t tl = strcspn(p, ";");
        const char *v;
        if (tok_is(p, tl, "SetTransparencyMethod", &v))
            m->st.blend = !strncmp(v, "EAGL::TM_ALPHA", 14);
        else if (tok_is(p, tl, "SetAlphaBlendMode", &v) && !strncmp(v, "EAGL::ABM_", 10)) {
            v += 10;
            static const struct {
                const char *n;
                uint16_t s, d, e;
            } M[] = {
                { "OFF", 1, 0, 0x8006 },           { "BLEND", 0x302, 0x303, 0x8006 }, { "ADD", 0x302, 1, 0x8006 },
                { "ATTENUATE", 0x302, 0, 0x8006 }, { "MODULATE", 0x306, 0, 0x8006 },  { "SUBTRACT", 1, 1, 0x800B }
            };
            for (unsigned i = 0; i < sizeof(M) / sizeof(M[0]); i++)
                if (!strncmp(v, M[i].n, strlen(M[i].n)) && (v[strlen(M[i].n)] == ';' || !v[strlen(M[i].n)])) {
                    m->st.src = M[i].s;
                    m->st.dst = M[i].d;
                    m->st.eq = M[i].e;
                }
        } else if (tok_is(p, tl, "XBOXEXTOBJ_SetAlphaBlend", &v) && !strncmp(v, "EAGL::XBF_", 10)) {
            const char *q = v + 10;
            m->st.src = gl_factor(q);
            if ((q = strstr(q, ",EAGL::XBF_")) && q < p + tl) {
                q += 11;
                m->st.dst = gl_factor(q);
                if ((q = strstr(q, ",EAGL::XBO_")) && q < p + tl) {
                    q += 11;
                    m->st.eq = !strncmp(q, "REVSUBTRACT", 11) ? 0x800B
                               : !strncmp(q, "SUBTRACT", 8)   ? 0x800A
                               : !strncmp(q, "MIN", 3)        ? 0x8007
                               : !strncmp(q, "MAX", 3)        ? 0x8008
                                                              : 0x8006;
                }
            }
        } else if (tok_is(p, tl, "SetAlphaTestEnable", &v))
            m->st.atest = !strncmp(v, "true", 4);
        else if (tok_is(p, tl, "SetAlphaCompareValue", &v))
            m->st.aref = (uint8_t)atoi(v);
        else if (tok_is(p, tl, "XBOXEXTOBJ_SetZWritesEnable", &v))
            m->st.zwrite = !strncmp(v, "true", 4);
        else if (tok_is(p, tl, "SetCullEnable", &v))
            m->st.cull = !strncmp(v, "true", 4);
        /* read like the engine's sscanf("0x%x"): only the low 32 bits survive (e.g. 0x1c5FFFFFF -> 0xc5FFFFFF) */
        else if (tok_is(p, tl, "XBOXEXTOBJ_SetBlendColour", &v) && !strncmp(v, "0x", 2))
            m->st.colour = (uint32_t)strtoull(v + 2, NULL, 16);
        p += tl;
        if (*p == ';') p++;
    }
    m->st.const_alpha = m->st.src == 0x8003 || m->st.dst == 0x8003 || m->st.dst == 0x8004;
}

void eagl_cpt_parse_state(EaglCptMesh *m, const char *s) {
    parse_state(m, s);
}

/* 1 = local vec4 copied to out, 2 = external symbol (name in *ext), 0 = absent */
static int rm_param(const EaglElf *e, uint32_t rm, int k, float out[4], const char **ext) {
    uint32_t off = rm + 0x40 + 8 * (uint32_t)k;
    if (off + 4 > e->size) return 0;
    int si = eagl_elf_reloc_sym(e, off);
    if (si < 0) return 0;
    const EaglSym *s = &e->syms[si];
    if ((s->info & 0xF) != 3 && s->shndx != e->data_index) {
        *ext = eagl_sym_name(e, si);
        return 2;
    }
    const uint8_t *t = (const uint8_t *)(uintptr_t)rd32(e->data + off);
    if (t < e->data || t + 16 > e->data + e->size) return 0;
    memcpy(out, t, 16);
    return 1;
}

/* Vertex-program registers per shader family (main variant): position scale S (origin S + 1) and
 * uv scale U, as the vertex programs use them: pos = v * c[S].xyz + c[S+1].xyz, uv = v * c[U].x. */
static const struct {
    const char *family;
    int8_t s, u;
} VS_DEQUANT[] = {
    { "Texture1", -53, -51 },         { "Texture1Lightmap", -44, -42 }, { "Texture1Envmap", -44, -42 },
    { "Texture2", -49, -47 },         { "Texture2Lightmap", -40, -36 }, { "Falloff_Texture1", -49, -47 },
    { "Falloff_Texture2", -45, -43 },
};

/* The vec4 that the render method's own command list (RM+0; words op << 16 | length) writes to VS
 * register reg with an op 5/6 command; command k's data pointer is parameter k (RM+0x40+8k).
 * Returns 1 and fills out, or 0. */
static int vs_const(const EaglElf *e, uint32_t rm, int reg, float out[4]) {
    if (rm + 4 > e->size || eagl_elf_reloc_sym(e, rm) < 0) return 0;
    const uint8_t *p = (const uint8_t *)(uintptr_t)rd32(e->data + rm), *end = e->data + e->size;
    if (p < e->data || p >= end) return 0;
    for (int k = 0; k < 128 && p + 4 <= end; k++) {
        uint32_t w = rd32(p), op = w >> 16, n = w & 0xFFFF;
        if (!w) break;
        if ((op == 5 || op == 6) && n > 2 && p + 12 <= end && (int32_t)rd32(p + 8) == reg) {
            const char *ext = NULL;
            return rm_param(e, rm, k, out, &ext) == 1;
        }
        p += 4 * (n ? n : 1);
    }
    return 0;
}

/* The data pointer (16 floats) that the method's op 5/6 command for VS register reg uploads, when it is the object's
 * own data (an internal parameter), else NULL */
static const float *vs_constant_ptr(const EaglElf *e, uint32_t rm, int reg) {
    if (rm + 4 > e->size || eagl_elf_reloc_sym(e, rm) < 0) return NULL;
    const uint8_t *p = (const uint8_t *)(uintptr_t)rd32(e->data + rm), *end = e->data + e->size;
    if (p < e->data || p >= end) return NULL;
    for (int k = 0; k < 128 && p + 4 <= end; k++) {
        uint32_t w = rd32(p), op = w >> 16, n = w & 0xFFFF;
        if (!w) break;
        if ((op == 5 || op == 6) && n > 2 && p + 12 <= end && (int32_t)rd32(p + 8) == reg) {
            uint32_t off = rm + 0x40 + 8 * (uint32_t)k;
            if (off + 4 > e->size) return NULL;
            int si = eagl_elf_reloc_sym(e, off);
            if (si < 0) return NULL;
            const EaglSym *s = &e->syms[si];
            if ((s->info & 0xF) != 3 && s->shndx != e->data_index) return NULL;
            const uint8_t *t = (const uint8_t *)(uintptr_t)rd32(e->data + off);
            if (t < e->data || t + 64 > end) return NULL;
            return (const float *)t;
        }
        p += 4 * (n ? n : 1);
    }
    return NULL;
}

/* vs_constant_ptr when the data is a material UV animation's matrix: the data of a named entry {name, 0x10040, count,
 * data} whose name is "MOHMatrix::...::MatAnim<n>" (the compartment methods' c[-58] / c[-54] are those even when
 * nothing animates them; matched by name so another family's constant there is never taken for a matrix) */
/* (GERA) the scan goes over the object's offsets whose type word is 0x10040 (ma_cands: every o, o + 16 <=
 * size, step 4, ascending), with the same tests in the same order: the first match is the first match of the whole-data
 * scan, which re-read the object's data for every mesh (95 % of a compartment's parse). */
typedef struct {
    uint32_t *o;
    uint32_t n;
    int made;
} MaCands;
static void ma_cands(const EaglElf *e, MaCands *mc) {
    mc->made = 1;
    mc->n = 0;
    mc->o = NULL;
    uint32_t cap = 0;
    for (uint32_t o = 0; o + 16 <= e->size; o += 4) {
        if (rd32(e->data + o + 4) != 0x10040) continue;
        if (mc->n == cap) {
            uint32_t *g = realloc(mc->o, (cap = cap ? cap * 2 : 64) * sizeof(uint32_t));
            if (!g) {
                free(mc->o);
                mc->o = NULL;
                mc->made = -1;
                return;
            }
            mc->o = g;
        }
        mc->o[mc->n++] = o;
    }
}
/* the entry at o names a material animation's matrix and points at t (the whole-data scan's tests, in its order) */
static int ma_match(const EaglElf *e, uint32_t o, const float *t) {
    const uint8_t *end = e->data + e->size;
    if ((const float *)(uintptr_t)rd32(e->data + o + 12) != t || rd32(e->data + o + 4) != 0x10040) return 0;
    const char *nm = (const char *)(uintptr_t)rd32(e->data + o);
    if ((const uint8_t *)nm < e->data || (const uint8_t *)nm >= end) return 0;
    size_t l = strnlen(nm, (size_t)(end - (const uint8_t *)nm));
    return l < (size_t)(end - (const uint8_t *)nm) && !strncmp(nm, "MOHMatrix::", 11) && strstr(nm, "::MatAnim");
}
static const float *vs_ma_ptr(const EaglElf *e, uint32_t rm, int reg, MaCands *mc) {
    const float *t = vs_constant_ptr(e, rm, reg);
    if (!t) return NULL;
    if (!mc->made) ma_cands(e, mc);
    if (mc->made > 0) { /* the candidates, ascending */
        for (uint32_t ci = 0; ci < mc->n; ci++)
            if (ma_match(e, mc->o[ci], t)) return t;
        return NULL;
    }
    for (uint32_t o = 0; o + 16 <= e->size; o += 4)
        if (ma_match(e, o, t)) return t; /* (no list: the whole data) */
    return NULL;
}

/* Parses one relocated object. Appends meshes to c->meshes. */
static int parse_object(EaglCpt *c, const EaglElf *e) {
    /* placed-object meshes dequantise with their __Model's scale (+0x4c) and origin (+0x5c) */
    float modelq[8], *model = NULL, centre[3] = { 0, 0, 0 };
    for (uint32_t i = 0; i < e->nsym; i++)
        if (!strncmp(eagl_sym_name(e, i), "__Model:::", 10) && e->syms[i].value + 0x68 <= e->size) {
            memcpy(modelq, e->data + e->syms[i].value + 0x4c, 32);
            model = modelq;
            if (e->syms[i].value + 0x98 <= e->size) memcpy(centre, e->data + e->syms[i].value + 0x8c, 12);
        }
    /* the model's centre (+0x8c), object c->nobj's: bucket 9's key for a compartment's models 1.. */
    float (*oc)[3] = realloc(c->ocentre, (c->nobj + 1) * sizeof(*oc));
    if (!oc) return -4;
    c->ocentre = oc;
    memcpy(oc[c->nobj], centre, 12);
    /* Render methods __RM:::__GP_RM_<...>_<k>, vertex buffers __VB:::__GPvb_<n>_<k>_<...>. */
    uint32_t maxk = 0;
    for (uint32_t i = 0; i < e->nsym; i++) {
        unsigned n, k;
        if (sscanf(eagl_sym_name(e, i), "__VB:::__GPvb_%u_%u_", &n, &k) == 2 && k + 1 > maxk) maxk = k + 1;
    }
    if (!maxk) return 0;
    Vb(*vbs)[8] = calloc(maxk, sizeof(*vbs));
    uint8_t *nvb = calloc(maxk, 1);
    uint32_t *rm = malloc(maxk * sizeof(uint32_t));
    if (!vbs || !nvb || !rm) {
        free(vbs);
        free(nvb);
        free(rm);
        return -4;
    }
    for (uint32_t k = 0; k < maxk; k++) rm[k] = ~0u;
    MaCands mac = { NULL, 0, 0 }; /* (made at the first vs_ma_ptr: compartment families only) */

    for (uint32_t i = 0; i < e->nsym; i++) {
        const char *nm = eagl_sym_name(e, i);
        unsigned n, k;
        if (sscanf(nm, "__VB:::__GPvb_%u_%u_", &n, &k) == 2 && nvb[k] < 8) {
            Vb v = { n, e->syms[i].value };
            int j = nvb[k]++;
            while (j > 0 && vbs[k][j - 1].n > n) {
                vbs[k][j] = vbs[k][j - 1];
                j--;
            } /* keep sorted by n */
            vbs[k][j] = v;
        } else if (!strncmp(nm, "__RM:::", 7)) {
            const char *us = strrchr(nm, '_');
            unsigned kk = us ? (unsigned)atoi(us + 1) : ~0u;
            if (kk < maxk) rm[kk] = e->syms[i].value;
        }
    }

    int rc = 0;
    for (uint32_t k = 0; k < maxk && rc == 0; k++) {
        if (rm[k] == ~0u || nvb[k] < 3) continue;
        uint32_t h[8][5];
        for (int s = 0; s < nvb[k]; s++) {
            if (vbs[k][s].hdr + 20 > e->size) {
                rc = -5;
                break;
            }
            memcpy(h[s], e->data + vbs[k][s].hdr, 20); /* end, size, stride, flag, start */
        }
        if (rc) break;
        uint32_t pstride = h[0][2];
        if (pstride != 6 && pstride != 12) {
            rc = -6;
            break;
        }
        uint32_t n = h[0][1] / pstride;
        for (int s = 1; s < nvb[k]; s++)
            if (h[s][2] != 4 || h[s][1] / 4 != n) {
                rc = -6;
                break;
            }
        if (rc) break;
#define PTR(x) ((const uint8_t *)(uintptr_t)(x))

        /* Texture stages: the method's own op15 commands (flags, stage), each binding its TAR (parameter k) to that
         * stage. (Was: the first three SHAPENAME relocations within RM + 0x200 by
         * offset, as stages 0..2; that window also reaches the model's TAR table, so single-texture placed meshes got
         * their base again as a second texture. Same result otherwise on all 53 levels: tools/cptbindcheck.py.) Stages
         * bound to an unnamed TAR (gMOH3ProjectorTexture, the projector stage) stay empty. Methods without op15 (Color,
         * Glow) sample no texture. */
        char tex[8] = { 0 }, texs[3][8] = { { 0 } }, family[32] = { 0 };
        uint8_t clamp[3] = { 0 }, mip[3] = { 2, 2, 2 };
        uint32_t ntex = 0;
        if (rm[k] + 4 <= e->size && eagl_elf_reloc_sym(e, rm[k]) >= 0) {
            const uint8_t *p = PTR(rd32(e->data + rm[k])), *end = e->data + e->size;
            for (int c = 0; c < 128 && p >= e->data && p + 4 <= end; c++) {
                uint32_t w = rd32(p), op = w >> 16, n = w & 0xFFFF;
                if (!w) break;
                float unused[4];
                const char *nm = NULL;
                uint32_t stage = n >= 3 && p + 12 <= end ? rd32(p + 8) : ~0u;
                if (op == 15 && stage < 3 && rm_param(e, rm[k], c, unused, &nm) == 2) {
                    const char *sh = strstr(nm, "SHAPENAME=");
                    if (sh) {
                        sh += 10;
                        size_t l = strcspn(sh, ",;");
                        if (l > 7) l = 7;
                        memset(texs[stage], 0, sizeof(texs[stage]));
                        memcpy(texs[stage], sh, l);
                        clamp[stage] = (strstr(nm, "SetClampU=EAGL::XBOXCM_CLAMP") ? 1 : 0) |
                                       (strstr(nm, "SetClampV=EAGL::XBOXCM_CLAMP") ? 2 : 0);
                        /* SetMIPMAPMode (the TAR parser -> +0x1c; the original writes it as D3DTSS_MIPFILTER) */
                        const char *mm = strstr(nm, "SetMIPMAPMode=EAGL::MMM_");
                        mip[stage] = !mm                               ? 2
                                     : !strncmp(mm + 24, "OFF", 3)     ? 0
                                     : !strncmp(mm + 24, "NEAREST", 7) ? 1
                                                                       : 2;
                    }
                }
                p += 4 * (n ? n : 1);
            }
            memcpy(tex, texs[0], sizeof(tex));
            while (ntex < 3 && texs[ntex][0]) ntex++; /* the bound named stages from 0 (textures[i] = stage i) */
        }
        /* Scan the render method's relocated pointers: family, render state, index list. */
        const uint16_t *idx = NULL;
        uint32_t nidx = 0;
        const char *gps = NULL;
        for (uint32_t off = rm[k]; off < rm[k] + 0x200 && off + 4 <= e->size; off += 4) {
            int si = eagl_elf_reloc_sym(e, off);
            if (si < 0) continue;
            const EaglSym *s = &e->syms[si];
            if ((s->info & 0xF) != 3 && s->shndx != e->data_index) {
                const char *nm = eagl_sym_name(e, si);
                if (strstr(nm, "SHAPENAME=")) {
                    /* texture stages: from op15 above */
                } else if (!gps && strstr(nm, "GeoPrimState")) {
                    gps = nm;
                } else if (!family[0] && !strncmp(nm, "ParentRM_Moh3_Cpt_", 18)) {
                    snprintf(family, sizeof(family), "%s", nm + 18);
                } else if (!family[0] && !strncmp(nm, "ParentRM_Moh3_Msh_", 18)) {
                    snprintf(family, sizeof(family), "Msh_%s", nm + 18);
                }
                continue;
            }
            const uint8_t *t = PTR(rd32(e->data + off));
            if (t < e->data || t + 0x24 > e->data + e->size) continue;
            if (!idx) {
                uint32_t cnt = rd32(t);
                const uint8_t *list = t + 0x20;
                if (cnt == 0 || cnt > 200000 || list + 2 * cnt > e->data + e->size) continue;
                /* the render method must also point at the list itself */
                int listed = 0;
                for (uint32_t o2 = rm[k]; o2 < rm[k] + 0x200 && o2 + 4 <= e->size; o2 += 4)
                    if (rd32(e->data + o2) == (uint32_t)(uintptr_t)list && eagl_elf_reloc_sym(e, o2) >= 0) {
                        listed = 1;
                        break;
                    }
                if (!listed) continue;
                const uint16_t *l16 = (const uint16_t *)list;
                uint32_t mx = 0;
                for (uint32_t i = 0; i < cnt; i++)
                    if (l16[i] > mx) mx = l16[i];
                if (mx < n) {
                    idx = l16;
                    nidx = cnt;
                }
            }
        }
        if (!idx) {
            rc = -7;
            break;
        }
        float scale[4] = { 0 }, origin[4] = { 0 }, uvc[4] = { 1.0f / 1024, 0, 0, 0 };
        int msh = !strncmp(family, "Msh_", 4);
        if (msh) {
            /* placed objects: the model draw (used by command 38) builds the dequantisation
             * from the __Model's scale (+0x4c) and origin (+0x5c) x 1/32767; UV scale c[-71] / c[-64] */
            /* uv scale: Texture1 c[-71].x, Texture1Envmap c[-64].x, Texture2 c[-67].x (both sets; Moh3_Msh_Texture23)
             */
            int ureg = !strcmp(family, "Msh_Texture1Envmap")                ? -64
                       : !strcmp(family, "Msh_Texture2")                    ? -67
                       : !strcmp(family, "Msh_Refractive_Texture1")         ? -70
                       : !strcmp(family, "Msh_Refractive_Texture1Lightmap") ? -59
                                                                            : -71;
            if (vs_const(e, rm[k], ureg, uvc) && uvc[0] == 0) uvc[0] = 1.0f / 1024;
            if (pstride == 6) {
                if (!model) {
                    rc = -8;
                    break;
                }
                for (int a = 0; a < 3; a++) {
                    scale[a] = model[a] / 32767.0f;
                    origin[a] = model[4 + a];
                }
            }
        } else if (pstride == 6) {
            unsigned f = 0, nf = sizeof(VS_DEQUANT) / sizeof(VS_DEQUANT[0]);
            while (f < nf && strcmp(family, VS_DEQUANT[f].family)) f++;
            if (f == nf || !vs_const(e, rm[k], VS_DEQUANT[f].s, scale) ||
                !vs_const(e, rm[k], VS_DEQUANT[f].s + 1, origin)) {
                rc = -7;
                break;
            }
            vs_const(e, rm[k], VS_DEQUANT[f].u, uvc);
        }

        /* Streams after position end with colour, normal; before them: [tangent] uv [second uv] [...]. */
        const uint8_t *st[8];
        for (int s = 0; s < nvb[k]; s++) st[s] = PTR(h[s][4]);
        int nrest = nvb[k] - 1, first = 1;
        /* A tangent stream only occurs with 4+ streams; with 3 the first is always UV (whose values can
         * happen to decode as unit vectors, e.g. UVs of exactly 0 and 1). */
        int known = !strcmp(family, "Color") || !strncmp(family, "Msh_", 4);
        for (unsigned f = 0; f < sizeof(VS_DEQUANT) / sizeof(VS_DEQUANT[0]); f++)
            known |= !strcmp(family, VS_DEQUANT[f].family);
        /* known families declare position, UV sets, colour, normal (op9 stream commands) */
        if (!known && nrest > 3 && is_unit_normals((const uint32_t *)st[1], n)) first = 2;
        int nuv = nvb[k] - 2 - first;

        EaglCptMesh *m = &c->meshes[c->nmesh];
        memset(m, 0, sizeof(*m));
        /* the compartment's model (vis-tree leaf index) and group (= k) */
        m->obj = (uint16_t)c->nobj;
        m->rmk = (uint16_t)k;
        m->count = n;
        m->indices = idx;
        m->nindices = nidx;
        memcpy(m->texture, tex, sizeof(tex));
        memcpy(m->textures, texs, sizeof(texs));
        m->ntextures = ntex;
        memcpy(m->clamp, clamp, sizeof(clamp));
        memcpy(m->mip, mip, sizeof(mip));
        memcpy(m->family, family, sizeof(family));
        for (int j = 0; j < 4; j++)
            for (int a = 0; a < 4; a++) {
                m->ps[j][a] = a >= 2 ? 1.0f : 0.0f;
                m->vs[j][a] = 0;
            }
        m->fog_c = 1;
        m->fog_k = 1;
        parse_state(m, gps);
        for (unsigned f = 0; f < sizeof(RM_PARAMS) / sizeof(RM_PARAMS[0]); f++) {
            if (strcmp(family, RM_PARAMS[f].family)) continue;
            const char *ext = NULL;
            int fogcol = 0;
            float v[4];
            for (int j = 0; j < 4; j++) {
                if (RM_PARAMS[f].ps[j] < 0) continue;
                int r = rm_param(e, rm[k], RM_PARAMS[f].ps[j], v, &ext);
                if (r == 1)
                    memcpy(m->ps[j], v, 16);
                else if (r == 2 && strstr(ext, "CFog::FogColor") && j == 1)
                    fogcol = 1;
            }
            for (int j = 0; j < 4; j++)
                if (RM_PARAMS[f].vs[j] >= 0 && rm_param(e, rm[k], RM_PARAMS[f].vs[j], v, &ext) == 1)
                    memcpy(m->vs[j], v, 16);
            if (RM_PARAMS[f].fog < 0) {
                if (fogcol) {
                    m->fog_c = m->ps[0][2];
                    m->fog_k = m->ps[0][3];
                }
            } else
                m->fog_k = m->ps[(int)RM_PARAMS[f].fog][3];
        }
        if (msh) {
            /* pixel constants from the command list (op34/35 write c[index]); fog colour is the fog render state
             * (level fog), strength the final combiner's constant .a: c0 for Texture1, c1 for Texture1Envmap */
            const uint8_t *p = (const uint8_t *)(uintptr_t)rd32(e->data + rm[k]);
            for (int kk = 0; kk < 128 && p >= e->data && p + 4 <= e->data + e->size; kk++) {
                uint32_t w = rd32(p), op = w >> 16, nw = w & 0xFFFF;
                if (!w) break;
                if ((op == 34 || op == 35) && nw > 2) {
                    int32_t ix = (int32_t)rd32(p + 8);
                    const char *ext = NULL;
                    float v[4];
                    if (ix >= 0 && ix < 4 && rm_param(e, rm[k], kk, v, &ext) == 1) memcpy(m->ps[ix], v, 16);
                }
                p += 4 * (nw ? nw : 1);
            }
            m->fog_c = 1;
            /* Moh3_Msh_Texture2*: the final combiner's constant is c2 (its stages use c0 / c1) */
            m->fog_k = !strcmp(family, "Msh_Color") ? 0.0f
                                                    : m->ps[!strcmp(family, "Msh_Texture1Envmap") ? 1
                                                            : !strcmp(family, "Msh_Texture2")     ? 2
                                                                                                  : 0][3];
            /* the texture matrices (VS c[-76] / c[-75], c[-71]: decoded Moh3_Msh_Texture13 / Texture23 /
             * Texture1Envmap3) */
            int r0 = !strcmp(family, "Msh_Texture2")                                              ? -75
                     : (!strcmp(family, "Msh_Texture1") || !strcmp(family, "Msh_Texture1Envmap")) ? -76
                                                                                                  : 0;
            if (r0) m->texm[0] = vs_constant_ptr(e, rm[k], r0);
            if (!strcmp(family, "Msh_Texture2")) m->texm[1] = vs_constant_ptr(e, rm[k], -71);
            /* Msh_Refractive_* (decoded Moh3_Msh_Refractive_Texture13 / Texture1Lightmap3 / Falloff3, the bindings of
             * 1_3's DLW_Cooridor_glass / NXA_ATRIUM_1stFloor and BulletDistortion): the screen offset's constants
             * (rfr); the texture matrices (Texture1: stage 0 c[-76]; Texture1Lightmap: stage 0 c[-69], the lightmap
             * c[-65]); the final combiner's fog strength c0.a (Texture1, Falloff) or 1 (Texture1Lightmap: F = 1 - 0);
             * Falloff's colour terms as the Falloff families' vs[]: clamp c[-67], offset / scale c[-65], facing c[-64],
             * edge-on c[-63] */
            if (!strncmp(family, "Msh_Refractive_", 15)) {
                const char *f2 = family + 15;
                int kr = !strcmp(f2, "Texture1")           ? -72
                         : !strcmp(f2, "Texture1Lightmap") ? -61
                         : !strcmp(f2, "Falloff")          ? -68
                                                           : 0;
                int sr = !strcmp(f2, "Texture1")           ? -67
                         : !strcmp(f2, "Texture1Lightmap") ? -56
                         : !strcmp(f2, "Falloff")          ? -60
                                                           : 0;
                float kv[4] = { 0 }, sv[4] = { 0 };
                if (kr && vs_const(e, rm[k], kr, kv) && vs_const(e, rm[k], sr, sv)) {
                    memcpy(m->rfr, kv, 12);
                    m->rfr[3] = sv[0];
                }
                if (!strcmp(f2, "Texture1")) m->texm[0] = vs_constant_ptr(e, rm[k], -76);
                if (!strcmp(f2, "Texture1Lightmap")) {
                    m->texm[0] = vs_constant_ptr(e, rm[k], -69);
                    m->texm[1] = vs_constant_ptr(e, rm[k], -65);
                    m->fog_k = 1.0f;
                }
                if (!strcmp(f2, "Falloff")) {
                    static const int8_t FR[4] = { -67, -65, -64, -63 };
                    for (int j = 0; j < 4; j++) vs_const(e, rm[k], FR[j], m->vs[j]);
                }
            }
        } else {
            /* compartment families (decoded Moh3_Cpt_<family>3): oT0 = UV0 x the matrix at c[-58] (rows 0, 1, 3 at -58,
             * -57, -55) in every family; the second set (Texture2*, Falloff_Texture2: second base; Texture1Lightmap:
             * the lightmap) x the matrix at c[-54]. The compartment's MatAnim entries write them
             * (eagl_matanim_load_cpt). */
            m->texm[0] = vs_ma_ptr(e, rm[k], -58, &mac);
            m->texm[1] = vs_ma_ptr(e, rm[k], -54, &mac);
        }
        m->normal = (const uint32_t *)st[nvb[k] - 1];
        m->pos = malloc(n * 12);
        m->rgba = malloc(n * 4);
        if (nuv >= 1) m->uv = malloc(n * 8);
        if (nuv >= 2) m->uv2 = malloc(n * 8);
        if (nuv >= 3) m->uv3 = malloc(n * 8);
        if (!m->pos || !m->rgba || (nuv >= 1 && !m->uv) || (nuv >= 2 && !m->uv2) || (nuv >= 3 && !m->uv3)) {
            rc = -4;
            break;
        }

        if (!strcmp(family, "Msh_Texture1Envmap")) {
            /* the env-map program's vertex position for the view vector: v0 x c[-62] x c[-67].x + c[-61];
             * planar mode flag c[-63].x (>= 0.5 planar) */
            float sc[4] = { 0 }, k67[4] = { 0 }, org[4] = { 0 }, pl[4] = { 0 };
            vs_const(e, rm[k], -62, sc);
            vs_const(e, rm[k], -67, k67);
            vs_const(e, rm[k], -61, org);
            vs_const(e, rm[k], -63, pl);
            m->vs[0][0] = pl[0];
            m->envpos = malloc(n * 12);
            if (!m->envpos) {
                rc = -4;
                break;
            }
            for (uint32_t i = 0; i < n; i++) {
                float q[3];
                if (pstride == 6) {
                    int16_t s16[3];
                    memcpy(s16, st[0] + i * 6, 6);
                    for (int a = 0; a < 3; a++) q[a] = s16[a];
                } else
                    memcpy(q, st[0] + i * 12, 12);
                for (int a = 0; a < 3; a++) m->envpos[i * 3 + a] = q[a] * sc[a] * k67[0] + org[a];
            }
        }
        for (uint32_t i = 0; i < n; i++) {
            if (pstride == 6) {
                int16_t q[3];
                memcpy(q, st[0] + i * 6, 6);
                for (int a = 0; a < 3; a++) m->pos[i * 3 + a] = origin[a] + q[a] * scale[a];
            } else
                memcpy(m->pos + i * 3, st[0] + i * 12, 12);
            for (int u = 0; u < nuv && u < 3; u++) {
                int16_t q[2];
                memcpy(q, st[first + u] + i * 4, 4);
                float *dst = u == 2 ? m->uv3 : u ? m->uv2 : m->uv;
                dst[i * 2] = q[0] * uvc[0];
                dst[i * 2 + 1] = q[1] * uvc[0];
            }
            const uint8_t *bgra = st[nvb[k] - 2] + i * 4;
            m->rgba[i * 4 + 0] = bgra[2];
            m->rgba[i * 4 + 1] = bgra[1];
            m->rgba[i * 4 + 2] = bgra[0];
            m->rgba[i * 4 + 3] = bgra[3];
            for (int a = 0; a < 3; a++) {
                float v = m->pos[i * 3 + a];
                if (v < c->bmin[a]) c->bmin[a] = v;
                if (v > c->bmax[a]) c->bmax[a] = v;
            }
        }
        c->nmesh++;
#undef PTR
    }
    free(vbs);
    free(nvb);
    free(rm);
    free(mac.o);
    return rc;
}

#ifdef GERA_PROF
#include <psp2/kernel/processmgr.h>
/* (profile builds) eagl_cpt_load's parts, us: 0 the objects joined (malloc + copies), 1 eagl_elf_open, 2 the
 * render-method count, 3 parse_object; read and cleared by main.c's report (the reader thread adds, the report swaps)
 */
uint64_t eagl_cpt_pf[4];
#define CPF_T(v)       uint64_t v = sceKernelGetProcessTimeWide()
#define CPF_ADD(i, t0) __atomic_fetch_add(&eagl_cpt_pf[i], sceKernelGetProcessTimeWide() - (t0), __ATOMIC_RELAXED)
#else
#define CPF_T(v)       ((void)0)
#define CPF_ADD(i, t0) ((void)0)
#endif
int eagl_cpt_load(EaglCpt *c, uint8_t *cpt, uint32_t cs, const uint8_t *rtc, uint32_t rs) {
    memset(c, 0, sizeof(*c));
    c->cpt = cpt;
    c->cpt_size = cs;
    for (int a = 0; a < 3; a++) {
        c->bmin[a] = INFINITY;
        c->bmax[a] = -INFINITY;
    }
    if (cs < 0x80 || rd32(cpt) != 0x25 || rs < 0x18 || memcmp(rtc, "RTC", 4)) return -1;

    uint32_t packsz = rd32(cpt + 0x0C);
    if (packsz && 0x80 + packsz <= cs && !memcmp(cpt + 0x80, "SHPX", 4)) {
        c->pack = cpt + 0x80;
        c->pack_size = packsz;
    }

    uint32_t tab = rd32(cpt + 0x2C), nobj = rd32(rtc + 0x10);
    if (tab + 4 + nobj * 8 > cs || 0x18 + nobj * 12 > rs || nobj > 16) return -2;

    /* Upper bound on meshes: count render-method symbols while stitching. */
    c->objdata = calloc(nobj, sizeof(uint8_t *));
    c->meshes = NULL;
    uint32_t cap = 0;
    int rc = 0;
    for (uint32_t i = 0; i < nobj && rc == 0; i++) {
        uint32_t co = rd32(cpt + tab + 4 + i * 8), csz = rd32(cpt + tab + 8 + i * 8);
        uint32_t ro = rd32(rtc + 0x18 + i * 12 + 4), rl = rd32(rtc + 0x18 + i * 12 + 8);
        if (co + csz > cs || ro + rl > rs) {
            rc = -2;
            break;
        }
        /* The object is split: .cpt holds its header and .data, .rtc holds everything after. */
        CPF_T(p0);
        uint8_t *elf = malloc(csz + rl);
        if (!elf) {
            rc = -4;
            break;
        }
        memcpy(elf, cpt + co, csz);
        memcpy(elf + csz, rtc + ro, rl);
        CPF_ADD(0, p0);
        EaglElf e;
        CPF_T(p1);
        rc = eagl_elf_open(&e, elf, csz + rl, NULL, NULL);
        CPF_ADD(1, p1);
        if (rc == 0) {
            CPF_T(p2);
            uint32_t rms = 0;
            for (uint32_t s = 0; s < e.nsym; s++)
                if (!strncmp(eagl_sym_name(&e, s), "__RM:::", 7)) rms++;
            CPF_ADD(2, p2);
            CPF_T(p3);
            EaglCptMesh *grown = realloc(c->meshes, (cap + rms) * sizeof(EaglCptMesh));
            if (!grown)
                rc = -4;
            else {
                c->meshes = grown;
                cap += rms;
                rc = parse_object(c, &e);
            }
            CPF_ADD(3, p3);
            uint32_t *osz = realloc(c->objsize, (c->nobj + 1) * sizeof(uint32_t));
            if (osz) {
                c->objsize = osz;
                osz[c->nobj] = e.size;
            }
            c->objdata[c->nobj++] = e.data; /* meshes point into it */
            free(e.sorted);
        }
        free(elf);
    }
    if (rc) {
        eagl_cpt_free(c);
        c->cpt = NULL;
    }
    return rc;
}

void eagl_cpt_init(EaglCpt *c) {
    memset(c, 0, sizeof(*c));
    for (int a = 0; a < 3; a++) {
        c->bmin[a] = INFINITY;
        c->bmax[a] = -INFINITY;
    }
}

int eagl_cpt_add_object(EaglCpt *c, const uint8_t *elf, uint32_t size) {
    EaglElf e;
    int rc = eagl_elf_open(&e, elf, size, NULL, NULL);
    if (rc) return rc;
    uint32_t rms = 0;
    for (uint32_t s = 0; s < e.nsym; s++)
        if (!strncmp(eagl_sym_name(&e, s), "__RM:::", 7)) rms++;
    EaglCptMesh *grown = realloc(c->meshes, (c->nmesh + rms) * sizeof(EaglCptMesh));
    uint8_t **od = realloc(c->objdata, (c->nobj + 1) * sizeof(uint8_t *));
    if (od) c->objdata = od;
    uint32_t *osz = realloc(c->objsize, (c->nobj + 1) * sizeof(uint32_t));
    if (osz) {
        c->objsize = osz;
        osz[c->nobj] = e.size;
    }
    if (!grown || !od)
        rc = -4;
    else {
        c->meshes = grown;
        rc = parse_object(c, &e);
    }
    if (od)
        c->objdata[c->nobj++] = e.data; /* meshes point into it */
    else
        free(e.data);
    free(e.sorted);
    return rc;
}

void eagl_cpt_transform(EaglCpt *c, uint32_t first, const float M[16]) {
    for (uint32_t k = first; k < c->nmesh; k++) {
        EaglCptMesh *m = &c->meshes[k];
        for (int pass = 0; pass < 2; pass++) {
            float *p = pass ? m->envpos : m->pos;
            if (!p) continue;
            for (uint32_t i = 0; i < m->count; i++) {
                float x = p[i * 3], y = p[i * 3 + 1], z = p[i * 3 + 2], o[3];
                for (int a = 0; a < 3; a++) o[a] = x * M[a] + y * M[4 + a] + z * M[8 + a] + M[12 + a];
                memcpy(p + i * 3, o, 12);
                if (!pass)
                    for (int a = 0; a < 3; a++) {
                        if (o[a] < c->bmin[a]) c->bmin[a] = o[a];
                        if (o[a] > c->bmax[a]) c->bmax[a] = o[a];
                    }
            }
        }
    }
}

void eagl_cpt_free(EaglCpt *c) {
    for (uint32_t i = 0; i < c->nmesh; i++) {
        free(c->meshes[i].pos);
        free(c->meshes[i].envpos);
        free(c->meshes[i].uv);
        free(c->meshes[i].uv2);
        free(c->meshes[i].uv3);
        free(c->meshes[i].rgba);
    }
    free(c->meshes);
    for (uint32_t i = 0; i < c->nobj; i++) free(c->objdata[i]);
    free(c->objdata);
    free(c->objsize);
    free(c->ocentre);
    free(c->cpt);
    memset(c, 0, sizeof(*c));
}
