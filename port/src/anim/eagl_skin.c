/* Skinned EAGL meshes: loader, palette and CPU skinning reference. Original GERA code; see eagl_skin.h. */
#include "anim/eagl_skin.h"
#include "render/eagl_elf.h"
#include "render/eagl_model.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/bytes.h"

/* external symbol a relocated word refers to, or NULL for a local pointer / no relocation */
static const char *ext_at(const EaglElf *e, uint32_t off) {
    int si = eagl_elf_reloc_sym(e, off);
    if (si < 0) return NULL;
    const EaglSym *s = &e->syms[si];
    if ((s->info & 0xF) == 3 || s->shndx == e->data_index) return NULL;
    return eagl_sym_name(e, si);
}
static int has_rel(const EaglElf *e, uint32_t off) {
    return eagl_elf_reloc_sym(e, off) >= 0;
}
/* local pointer target (relocated word) inside .data, or NULL */
static const uint8_t *local_at(const EaglElf *e, uint32_t off, uint32_t need) {
    if (off + 4 > e->size || !has_rel(e, off) || ext_at(e, off)) return NULL;
    const uint8_t *t = (const uint8_t *)(uintptr_t)rd32(e->data + off);
    return t >= e->data && t + need <= e->data + e->size ? t : NULL;
}

static int family(const char *n) {
    if (!n) return -1;
    if (strstr(n, "Moh3_Skin_SpecularEnvMap")) return SKIN_SPECENV;
    if (strstr(n, "Moh3_Skin_Specular")) return SKIN_SPECULAR;
    if (strstr(n, "Moh3_Skin_EnvMap")) return SKIN_ENVMAP;
    if (strstr(n, "Moh3_Skin_LitTextureObjectFog")) return SKIN_LIT;
    return -1;
}

typedef struct {
    uint32_t off;
    unsigned k;
} RmRef;
static int cmp_rm(const void *a, const void *b) {
    const RmRef *x = a, *y = b;
    return x->k < y->k ? -1 : x->k > y->k;
}

int eagl_skin_load(EaglSkinModel *m, const uint8_t *file, uint32_t fsize) {
    memset(m, 0, sizeof(*m));
    EaglModel mo; /* the five streams per submesh (eagl_model.c) */
    if (eagl_model_load(&mo, file, fsize, NULL, NULL)) return -1;
    EaglElf e;
    if (eagl_elf_open(&e, file, fsize, NULL, NULL)) {
        eagl_model_free(&mo);
        return -2;
    }
    m->data = e.data;
    m->size = e.size;
    uint32_t mdl = ~0u;
    for (uint32_t i = 0; i < e.nsym; i++) { /* the __Model's bounding sphere (+0x8c .. +0x98) */
        if (strncmp(eagl_sym_name(&e, i), "__Model:::", 10)) continue;
        uint32_t o = e.syms[i].value;
        if (o + 0x9c <= e.size) memcpy(m->sphere, e.data + o + 0x8c, 16);
        mdl = o;
        break;
    }

    RmRef refs[64];
    int nr = 0;
    for (uint32_t i = 0; i < e.nsym && nr < 64; i++) {
        const char *nm = eagl_sym_name(&e, i);
        if (strncmp(nm, "__RM:::", 7)) continue;
        const char *us = strrchr(nm, '_');
        refs[nr].off = e.syms[i].value;
        refs[nr].k = us ? (unsigned)atoi(us + 1) : 0;
        nr++;
    }
    /* the model draw hands the methods to the interpreter in render-method-table order: by index (as stored) */
    qsort(refs, nr, sizeof(refs[0]), cmp_rm);
    uint32_t total = 0;
    for (int i = 0; i < nr; i++)
        if (refs[i].k < mo.sub_count) total += mo.subs[refs[i].k].count;
    m->rm = calloc(nr ? nr : 1, sizeof(EaglSkinRM));
    m->pos = malloc(total * 12 + 12);
    m->uv = malloc(total * 8 + 8);
    m->nrm = malloc(total * 12 + 12);
    m->col = malloc(total * 4 + 4);
    m->pidx = calloc(total + 1, 1);
    if (!m->rm || !m->pos || !m->uv || !m->nrm || !m->col || !m->pidx) goto bad;
    uint32_t icap = 0;
    for (int a = 0; a < 3; a++) {
        m->bmin[a] = INFINITY;
        m->bmax[a] = -INFINITY;
    }

    /* interpreter state carried from method to method */
    int fam = -1, npal = 0, r1 = 0, n1 = 0, r2 = 0, n2 = 0, stage1 = 0;
    char tex0[32] = { 0 }; /* stage 0: the last op15 (stage 0) TAR's SHAPENAME */
    const uint8_t *pal = NULL, *ib = NULL;
    uint32_t icnt = 0;
    float vsk[2][4] = { { 0, 1, 2, 3 }, { 0.5f, 1, 2, 1 } }, psk[4] = { 1, 1, 1, 1 };
    EaglCptMesh st;
    memset(&st, 0, sizeof(st));
    eagl_cpt_parse_state(&st, NULL);
    uint32_t at = 0;
    for (int i = 0; i < nr; i++) {
        uint32_t rm = refs[i].off;
        if (refs[i].k >= mo.sub_count || rm + 0x40 > e.size) continue;
        const EaglSubmesh *sm = &mo.subs[refs[i].k];
        EaglSkinRM *r = &m->rm[m->nrm_];
        memset(r, 0, sizeof(*r));
        r->rmoff = rm;
        int f = family(ext_at(&e, rm + 0x1c));
        if (f >= 0) fam = f;
        r->first = at;
        r->count = sm->count;
        /* the method's own command list (RM + 0), command k's data pointer at RM + 0x40 + 8k */
        const uint8_t *cl = local_at(&e, rm, 4);
        int vs_local = 0;
        for (int k = 0; cl && k < 64; k++) {
            if (cl + 4 > e.data + e.size) break;
            uint32_t w = rd32(cl), op = w >> 16, len = w & 0xffff;
            if (!w) break;
            const uint8_t *a = cl + 4;
            uint32_t poff = rm + 0x40 + 8 * (uint32_t)k;
            const char *ext = poff + 4 <= e.size ? ext_at(&e, poff) : NULL;
            switch (op) {
                /* GeoPrimState */
                case 16:
                    if (ext) eagl_cpt_parse_state(&st, ext);
                    break;
                case 15: /* texture stage (flags, stage) */
                    /* op15: binds the command's own TAR to the stage. Stage 0 = the method's
                     * base texture. (Was: the first SHAPENAME relocation within RM + 0x200 in relocation-table order,
                     * which for a model's last method can run into the model's TAR table and pick another method's
                     * texture: HM01's goggles (HGM5) drawn with the face, HM01.) */
                    if (len >= 3 && rd32(a + 4) == 0 && ext) {
                        const char *p = strstr(ext, "SHAPENAME=");
                        if (p) {
                            p += 10;
                            size_t l = strcspn(p, ",;");
                            if (l >= sizeof(tex0)) l = sizeof(tex0) - 1;
                            memcpy(tex0, p, l);
                            tex0[l] = 0;
                        }
                    }
                    if (len >= 3 && rd32(a + 4) == 1)
                        stage1 = ext && strstr(ext, "CharacterSpecularTexture") ? 1
                                 : ext && strstr(ext, "CharacterEnvMapTexture") ? 2
                                                                                : 0;
                    break;
                case 31: { /* palette table: {count, entries} */
                    const uint8_t *t = local_at(&e, poff, 16);
                    uint32_t cnt = poff + 8 <= e.size ? rd32(e.data + poff + 4) : 0;
                    if (t && cnt <= 64 && t + 16 * cnt <= e.data + e.size) {
                        pal = t;
                        npal = (int)cnt;
                    }
                    break;
                }
                case 2: { /* draw block: +0 index count */
                    const uint8_t *t = local_at(&e, poff, 4);
                    if (t) icnt = rd32(t);
                    break;
                }
                /* index buffer (u16) */
                case 14: ib = local_at(&e, poff, 2); break;
                case 29: /* palette upload ranges */
                    if (len >= 6) {
                        r1 = (int32_t)rd32(a + 4);
                        n1 = (int32_t)rd32(a + 8);
                        r2 = (int32_t)rd32(a + 12);
                        n2 = (int32_t)rd32(a + 16);
                    }
                    break;
                /* VS constants: keep the local ones */
                case 5:
                case 6: {
                    const uint8_t *t = local_at(&e, poff, 16);
                    if (t && !ext && vs_local < 2) {
                        memcpy(vsk[vs_local++], t, 16);
                    }
                    break;
                }
                case 34: { /* PS constant (local): Specular c1 */
                    const uint8_t *t = local_at(&e, poff, 16);
                    if (t) memcpy(psk, t, 16);
                    break;
                }
            }
            cl += 4 * (len ? len : 1);
        }
        r->fam = fam;
        r->pal = pal;
        r->npal = npal;
        r->r1 = r1;
        r->n1 = n1;
        r->r2 = r2;
        r->n2 = n2;
        for (int i = 0; i < npal; i++) { /* the palette entries decoded once (eagl_skin_palette) */
            const uint8_t *en = pal + 16 * i;
            float pk;
            memcpy(r->pw[i], en, 12);
            memcpy(&pk, en + 12, 4);
            /* ROUND (to the nearest int); padding entries hold NaN */
            uint32_t u = isfinite(pk) ? (uint32_t)(int64_t)lrintf(pk) : 0;
            r->pb[i][0] = (uint8_t)(u >> 24);
            r->pb[i][1] = (uint8_t)(u >> 16 & 0xff);
            r->pb[i][2] = (uint8_t)(u >> 8 & 0xff);
        }
        /* the bound stage-0 texture carries over like the rest of the state; the model loader's scan only if
         * no method has bound one yet (not seen) */
        snprintf(r->tex0, sizeof(r->tex0), "%s", tex0[0] ? tex0 : sm->texture);
        r->stage1 = stage1;
        memcpy(r->vsk, vsk, sizeof(vsk));
        memcpy(r->psk, psk, sizeof(psk));
        r->state = st;
        /* indices: the method's strip (op14, op2's count); without them (not seen) the vertices in order */
        r->ifirst = m->nidx;
        uint32_t ni = ib && icnt && ib + 2 * icnt <= e.data + e.size ? icnt : sm->count;
        if (m->nidx + ni > icap) {
            icap = (m->nidx + ni) * 2;
            uint32_t *t = realloc(m->idx, icap * 4);
            if (!t) goto bad;
            m->idx = t;
        }
        for (uint32_t j = 0; j < ni; j++) {
            uint32_t x = ni == icnt && ib ? (uint32_t)(ib[2 * j] | ib[2 * j + 1] << 8) : j;
            m->idx[m->nidx + j] = at + (x < sm->count ? x : 0);
        }
        m->nidx += ni;
        r->icount = ni;
        /* vertices */
        for (uint32_t v = 0; v < sm->count; v++) {
            memcpy(m->pos + 3 * (at + v), sm->pos + 3 * v, 12);
            memcpy(m->uv + 2 * (at + v), sm->uv + 2 * v, 8);
            m->col[at + v] = sm->color[v];
            eagl_unpack_normal(sm->normal[v], m->nrm + 3 * (at + v));
            int reg = sm->bone[v], idx;
            if (reg >= r1 && reg < r1 + n1)
                idx = (reg - r1) / 4;
            else if (reg >= r2 && reg < r2 + n2)
                idx = n1 / 4 + (reg - r2) / 4;
            else
                idx = 0;
            if (idx >= npal) idx = 0;
            m->pidx[at + v] = (uint8_t)idx;
            for (int c = 0; c < 3; c++) {
                float p = sm->pos[3 * v + c];
                if (p < m->bmin[c]) m->bmin[c] = p;
                if (p > m->bmax[c]) m->bmax[c] = p;
            }
        }
        at += sm->count;
        m->nrm_++;
    }
    m->nvert = at;
    /* the visibility groups (per group k its name (+0xa0)[k] and its slot (+0xc4) + 4 + 4k; the draw
     * walks +0xcc: a leading word, then per group {n, n method pointers}). Every campaign character mesh (770, all
     * levels): each pointer is a method's RM + 0x38, each method in exactly one group, in method order. */
    if (mdl != ~0u && mdl + 0xd0 <= e.size && m->nrm_ <= 64) {
        uint32_t ng = rd32(e.data + mdl + 0x9c);
        const uint8_t *nam = ng ? local_at(&e, mdl + 0xa0, 4 * ng) : NULL;
        const uint8_t *gl = ng ? local_at(&e, mdl + 0xcc, 4) : NULL;
        if (nam && gl && ng <= 64) {
            m->grp_name = calloc(ng, sizeof(*m->grp_name));
            m->grp_rms = calloc(ng, sizeof(*m->grp_rms));
            if (!m->grp_name || !m->grp_rms) goto bad;
            uint32_t q = (uint32_t)(gl - e.data) + 4;
            for (uint32_t k = 0; k < ng; k++) {
                const uint8_t *sn = local_at(&e, (uint32_t)(nam - e.data) + 4 * k, 1);
                m->grp_name[k] = sn && memchr(sn, 0, (size_t)(e.data + e.size - sn)) ? (const char *)sn : "";
                uint32_t n = q + 4 <= e.size ? rd32(e.data + q) : 0;
                q += 4;
                for (uint32_t j = 0; j < n && q + 4 <= e.size; j++, q += 4) {
                    const uint8_t *t = local_at(&e, q, 1);
                    uint32_t off = t ? (uint32_t)(t - e.data) : ~0u;
                    for (int r = 0; r < m->nrm_; r++)
                        if (m->rm[r].rmoff + 0x38 == off) m->grp_rms[k] |= 1ull << r;
                }
            }
            m->ngrp = (int)ng;
        }
    }
    free(e.sorted);
    eagl_model_free(&mo);
    return m->nrm_ ? 0 : -3;
bad:
    free(e.sorted);
    eagl_model_free(&mo);
    eagl_skin_free(m);
    return -4;
}

void eagl_skin_free(EaglSkinModel *m) {
    free(m->data);
    free(m->pos);
    free(m->uv);
    free(m->nrm);
    free(m->col);
    free(m->pidx);
    free(m->rm);
    free(m->idx);
    free(m->grp_name);
    free(m->grp_rms);
    memset(m, 0, sizeof(*m));
}

static void mul44(const float *a, const float *b, float *o) { /* row vectors: o = a x b */
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
            o[4 * r + c] =
                a[4 * r] * b[c] + a[4 * r + 1] * b[4 + c] + a[4 * r + 2] * b[8 + c] + a[4 * r + 3] * b[12 + c];
}
void eagl_skin_matrices(const float (*invbind)[16], const float (*W)[16], int n, float (*S)[16]) {
    for (int i = 0; i < n; i++) mul44(invbind[i], W[i], S[i]);
}

/* the method's palette rows for the bones S: entry i = w0 S[b0] (+ w1 S[b1] if w1 (+ w2 S[b2] if w2)), transposed into
 * three rows. The entries are decoded at load (pb / pw); only the 12 components the rows use are summed, in
 * the same order from 0 (the same values as summing all 16) */
int eagl_skin_palette(const EaglSkinRM *r, const float (*S)[16], int nbones, float (*out)[4]) {
    /* row rr: M[rr], M[4 + rr], M[8 + rr], M[12 + rr] */
    static const uint8_t K[12] = { 0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14 };
    for (int i = 0; i < r->npal; i++) {
        const float *w = r->pw[i];
        const uint8_t *b = r->pb[i];
        float m[12] = { 0 };
        for (int j = 0; j < 3; j++) {
            if (j == 1 && w[1] == 0.0f) break; /* bone 1 only if w1 != 0, */
            if (j == 2 && w[2] == 0.0f) break; /* bone 2 only if w1 and w2 != 0 */
            if (b[j] >= nbones) continue;
            const float *s = S[b[j]];
            float wj = w[j];
            for (int q = 0; q < 12; q++) m[q] += s[K[q]] * wj;
        }
        memcpy(out[3 * i], m, 48);
    }
    return r->npal;
}

void eagl_skin_vertex(const EaglSkinModel *m, int rm, uint32_t v, const float (*pal)[4], float out[3]) {
    const float *p = m->pos + 3 * v;
    int e = m->pidx[v];
    (void)rm;
    for (int r = 0; r < 3; r++)
        out[r] = pal[3 * e + r][0] * p[0] + pal[3 * e + r][1] * p[1] + pal[3 * e + r][2] * p[2] + pal[3 * e + r][3];
}

/* GERA (GPU skinning): every method's palette for one pose, computed once per run of consecutive methods
 * that share one palette (the same op31 table and count: the state carries over, so their eagl_skin_palette results
 * are the same rows). off[r] = method r's first row in out. The vertex program reads row off[r] + 3 x pidx + k. */
uint32_t eagl_skin_palette_rows(const EaglSkinModel *m) {
    uint32_t rows = 0;
    for (int r = 0; r < m->nrm_; r++) {
        const EaglSkinRM *rm = &m->rm[r];
        if (r == 0 || rm->pal != m->rm[r - 1].pal || rm->npal != m->rm[r - 1].npal) rows += 3 * (uint32_t)rm->npal;
    }
    return rows;
}
uint32_t eagl_skin_palettes(const EaglSkinModel *m, const float (*S)[16], int nbones, float (*out)[4], uint32_t *off) {
    uint32_t rows = 0;
    for (int r = 0; r < m->nrm_; r++) {
        const EaglSkinRM *rm = &m->rm[r];
        if (r == 0 || rm->pal != m->rm[r - 1].pal || rm->npal != m->rm[r - 1].npal) {
            off[r] = rows;
            rows += 3 * (uint32_t)eagl_skin_palette(rm, S, nbones, out + rows);
        } else
            off[r] = off[r - 1];
    }
    return rows;
}
