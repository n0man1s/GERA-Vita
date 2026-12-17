#include "render/eagl_tex.h"
#include <psp2/gxm.h>
#include "render/rq.h"
#ifdef GERA_PROF
#include <psp2/kernel/processmgr.h>
#include <stdio.h>
#include <string.h>
#endif

#define NTEX 16384
static uint8_t g_levels[NTEX];                 /* levels uploaded, 0 = unknown (1) */
static uint8_t g_mode[NTEX];                   /* minification set: mode + 1, 0 = the upload's (off) */
static unsigned g_nup, g_nchain, g_chainbytes; /* uploads, those with mips, bytes of their lower levels */
static uint16_t g_amin[NTEX];                  /* the minimum alpha over the levels uploaded, + 1 (0 = unknown) */

/* (profile builds) the alpha scan's time while tex_pf_on (main.c: a streamed compartment's build), us */
uint64_t tex_pf_minalpha_us;
int tex_pf_on;
/* (logging builds) tex_upload_pre's given minimum alpha checked against the scan: the checks, the mismatches */
unsigned tex_amin_checked, tex_amin_mismatch;
#ifdef GERA_PROF
/* (profile builds; while tex_pf_on) the uploads: [order: 0 level 0 / last / the rest, 1 in order (unused since the
 * in-order A/B was retired)] x { chained DXT textures, their levels, us in glCompressedTexImage2D, us in
 * sceGxmTransferFinish }; tex_pf_misc: one-level DXT textures, their us, uncompressed textures, their us; tex_pf_chk:
 * the order self-check's textures compared, differing */
uint64_t tex_pf_ord[2][4], tex_pf_misc[4];
uint32_t tex_pf_chk[2];
char tex_pf_bad[96];
/* (profile builds) the uncompressed uploads with levels past the top: textures, those levels, us in the top's
 * glTexImage2D, the chain's allocation (glTexImage2D of the last level, data NULL: vitaGL's downscale queued), its
 * wait, the levels' glTexSubImage2D */
uint64_t tex_pf_unc[6];
static uint64_t tpf_now(void) {
    return sceKernelGetProcessTimeWide();
}
#endif
/* set by main.c's cpt_gpu_build around its texture loop, which waits for every transfer once at its end */
int tex_in_build;

/* one DXT level into the bound texture (vitaGL: gpu_alloc_compressed_texture; the swizzling transfer queued) */
static void dxt_level(const ShpxImage *img, GLenum f, int l) {
    int lw = img->width >> l ? img->width >> l : 1, lh = img->height >> l ? img->height >> l : 1;
    glCompressedTexImage2D(GL_TEXTURE_2D, l, f, lw, lh, 0, img->level_size[l], img->pixels + img->level_off[l]);
}
/* A chain of nl DXT levels into the bound texture.
 * vitaGL 2bdbe89 (gpu_alloc_compressed_texture) reallocates the texture's memory (vgl_realloc) for a level past the
 * chain it holds (tex->mip_count - 1 < level), to the chain's size up to that level; a level inside the chain is
 * written in place. A realloc that moves the block while an earlier level's swizzling transfer is still writing into it
 * corrupts the pool (a data abort in sceClibMspaceRealloc on 1_3's c3), so every realloc must follow a
 * sceGxmTransferFinish. In order (0, 1, .. nl-1): a realloc and a wait per level. Here: level 0, the wait, the last
 * level (the one realloc, to the whole chain: tex->mip_count = nl), then levels 1 .. nl-2 in place (no realloc, so no
 * wait). Each level goes to the same offset (gpu_get_compressed_mip_offset of the level and the top's size); the last
 * call's descriptor is the same (vglInitSwizzledTexture: the top's size, the format, mip_count nl; then the same
 * parameter setters). cpt_gpu_build waits for the transfers once at the end of its texture loop. */
static void dxt_chain(const ShpxImage *img, GLenum f, int nl, int old) {
#ifdef GERA_PROF
    uint64_t *o = tex_pf_ord[old ? 1 : 0], t0 = tex_pf_on ? tpf_now() : 0, w = 0;
#define TPF_WAIT()                                                                                                     \
    do {                                                                                                               \
        uint64_t w0 = tex_pf_on ? tpf_now() : 0;                                                                       \
        sceGxmTransferFinish();                                                                                        \
        if (tex_pf_on) w += tpf_now() - w0;                                                                            \
    } while (0)
#else
#define TPF_WAIT() sceGxmTransferFinish()
#endif
    if (old) {
        for (int l = 0; l < nl; l++) {
            dxt_level(img, f, l);
            if (l + 1 < nl) TPF_WAIT();
        }
    } else {
        dxt_level(img, f, 0);
        TPF_WAIT();
        dxt_level(img, f, nl - 1);
        for (int l = 1; l < nl - 1; l++) dxt_level(img, f, l);
        /* outside a compartment build (the level load's character, particle, water and HUD textures) nothing waits
         * later: the middle levels done here, so at most the last level's transfer is left running, as in order */
        if (nl > 2 && !tex_in_build) TPF_WAIT();
    }
#undef TPF_WAIT
#ifdef GERA_PROF
    if (tex_pf_on) {
        o[0]++;
        o[1] += (uint64_t)nl;
        o[2] += tpf_now() - t0 - w;
        o[3] += w;
    }
#endif
}
#if defined(GERA_PROF) && !defined(GERA_HOST)
/* the self-checks below upload every 8th chain a second time (with waits) inside the measured build: on only
 * with -DGERA_TEX_SELFCHECK, so profile builds measure the uploads as release builds make them */
static const int tex_selfcheck = 0;
/* (profile builds) the order self-check: the same image uploaded in order into a scratch texture, both waited for, the
 * chain's bytes (vitaGL's size: the top's power-of-two size halved down, 4x4 blocks of 8 or 16 bytes) and the
 * descriptor's fields compared. t is bound on return. */
static void dxt_chain_check(const ShpxImage *img, GLenum f, int nl, GLuint t) {
    GLuint s;
    glGenTextures(1, &s);
    glBindTexture(GL_TEXTURE_2D, s);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    int on = tex_pf_on;
    tex_pf_on = 0;
    dxt_chain(img, f, nl, 1);
    tex_pf_on = on;
    sceGxmTransferFinish();
    SceGxmTexture gs = *vglGetGxmTexture(GL_TEXTURE_2D);
    const uint8_t *ds = vglGetTexDataPointer(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, t);
    SceGxmTexture gt = *vglGetGxmTexture(GL_TEXTURE_2D);
    const uint8_t *dt = vglGetTexDataPointer(GL_TEXTURE_2D);
    uint32_t w = 1, h = 1, bs = img->type == SHPX_DXT1 ? 8 : 16, n = 0;
    while (w < (uint32_t)img->width) w <<= 1;
    while (h < (uint32_t)img->height) h <<= 1;
    for (int l = 0; l < nl; l++) {
        n += ((w + 3) / 4) * ((h + 3) / 4) * bs;
        if (w > 1) w >>= 1;
        if (h > 1) h >>= 1;
    }
    const char *why = !ds || !dt          ? "no data"
                      : memcmp(ds, dt, n) ? "bytes"
                      : sceGxmTextureGetWidth(&gs) != sceGxmTextureGetWidth(&gt) ||
                              sceGxmTextureGetHeight(&gs) != sceGxmTextureGetHeight(&gt)
                          ? "size"
                      : sceGxmTextureGetFormat(&gs) != sceGxmTextureGetFormat(&gt)           ? "format"
                      : sceGxmTextureGetMipmapCount(&gs) != sceGxmTextureGetMipmapCount(&gt) ? "mip count"
                      : sceGxmTextureGetUAddrMode(&gs) != sceGxmTextureGetUAddrMode(&gt) ||
                              sceGxmTextureGetVAddrMode(&gs) != sceGxmTextureGetVAddrMode(&gt)
                          ? "address modes"
                      : sceGxmTextureGetMinFilter(&gs) != sceGxmTextureGetMinFilter(&gt) ||
                              sceGxmTextureGetMagFilter(&gs) != sceGxmTextureGetMagFilter(&gt) ||
                              sceGxmTextureGetMipFilter(&gs) != sceGxmTextureGetMipFilter(&gt)
                          ? "filters"
                          : NULL;
    tex_pf_chk[0]++;
    if (why) {
        tex_pf_chk[1]++;
        snprintf(tex_pf_bad, sizeof tex_pf_bad, "%dx%d type %d, %d levels, %u bytes: %s", img->width, img->height,
                 img->type, nl, (unsigned)n, why);
    }
    glDeleteTextures(1, &s);
}
#endif

/* The levels tex_upload keeps (no GL): the same rules as its two branches below. */
int tex_upload_levels(const ShpxImage *img) {
    int nl = img->levels ? img->levels : 1;
    if (img->compressed) {
        for (int l = 1; l < nl; l++) { /* (the branch's stop above a level under 4x4) */
            int lw = img->width >> l ? img->width >> l : 1, lh = img->height >> l ? img->height >> l : 1;
            if (lw < 4 || lh < 4) return l;
        }
        return nl;
    }
    int cap = 1;
    for (int w = img->width, h = img->height; w > 1 && h > 1; w >>= 1, h >>= 1) cap++;
    if ((img->width & (img->width - 1)) || (img->height & (img->height - 1))) cap = 1;
    return nl > cap ? cap : nl;
}
/* tex_upload's minimum alpha, made off the main thread (main.c prep_run): shpx_min_alpha over tex_upload_levels */
int tex_upload_min_alpha(const ShpxImage *img) {
    return shpx_min_alpha(img, tex_upload_levels(img));
}

/* An uncompressed image's levels into the bound texture. The top: vitaGL's gpu_alloc_texture (a copy into the texture's
 * memory, row pitch the width rounded up to 8). With nl > 1, glTexImage2D of level nl - 1 with no data makes vitaGL
 * 2bdbe89 allocate the chain (gpu_alloc_mipmaps: a vgl_realloc to the whole chain down to a side of 1, each level at
 * the sum of the levels above it, MAX(w, 8) x h x 4 bytes each, pitch its width rounded up to 8; mip count nl) and
 * queue a downscale of each level from the one above (sceGxmTransferDownscale); the game's own levels are then written
 * over them (glTexSubImage2D: the same offsets and pitch, each level's full width x height), so the wait is for the
 * downscale. skip (GERA_VGL_NODOWNSCALE, tools/vitagl-nodownscale.patch): vgl_skip_mip_downscale set around that call,
 * so vitaGL allocates and describes the chain the same way without the downscale; nothing is queued, so no wait. The
 * texels the game writes are the same either way; the bytes neither writes (the pitch's padding, levels past nl) are
 * never sampled. */
static void unc_levels(const ShpxImage *img, int nl, int skip, int timed) {
#ifdef GERA_PROF
    int on = timed && tex_pf_on;
    uint64_t u0 = on ? tpf_now() : 0;
#else
    (void)timed;
#endif
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, img->width, img->height, 0, GL_RGBA, GL_UNSIGNED_BYTE, img->pixels);
    if (nl > 1) {
#ifdef GERA_PROF
        uint64_t c1 = on ? tpf_now() : 0;
#endif
        int lw = img->width >> (nl - 1), lh = img->height >> (nl - 1);
#ifdef GERA_VGL_NODOWNSCALE
        extern int vgl_skip_mip_downscale;
        vgl_skip_mip_downscale = skip;
#endif
        glTexImage2D(GL_TEXTURE_2D, nl - 1, GL_RGBA, lw ? lw : 1, lh ? lh : 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
#ifdef GERA_VGL_NODOWNSCALE
        vgl_skip_mip_downscale = 0;
#endif
#ifdef GERA_PROF
        uint64_t c2 = on ? tpf_now() : 0;
#endif
        if (!skip) sceGxmTransferFinish();
#ifdef GERA_PROF
        uint64_t c3 = on ? tpf_now() : 0;
#endif
        for (int l = 1; l < nl; l++) {
            int w2 = img->width >> l ? img->width >> l : 1, h2 = img->height >> l ? img->height >> l : 1;
            glTexSubImage2D(GL_TEXTURE_2D, l, 0, 0, w2, h2, GL_RGBA, GL_UNSIGNED_BYTE, img->pixels + img->level_off[l]);
        }
#ifdef GERA_PROF
        if (on) {
            uint64_t *u = tex_pf_unc;
            u[0]++;
            u[1] += (uint64_t)(nl - 1);
            u[2] += c1 - u0;
            u[3] += c2 - c1;
            u[4] += c3 - c2;
            u[5] += tpf_now() - c3;
        }
#endif
    }
#ifdef GERA_PROF
    if (on) {
        tex_pf_misc[2]++;
        tex_pf_misc[3] += tpf_now() - u0;
    }
#endif
}
#if defined(GERA_PROF) && defined(GERA_VGL_NODOWNSCALE) && !defined(GERA_HOST)
/* (profile builds) the downscale self-check: the same image uploaded into a scratch texture with vitaGL's downscale and
 * the wait (as before), then each level's texels (rows of w x 4 bytes at the chain's offsets and pitch) and the
 * descriptor's fields compared with t's. t is bound on return. */
uint32_t tex_pf_uchk[2];
char tex_pf_ubad[96];
static void unc_chain_check(const ShpxImage *img, int nl, GLuint t) {
    GLuint s;
    glGenTextures(1, &s);
    glBindTexture(GL_TEXTURE_2D, s);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    unc_levels(img, nl, 0, 0);
    sceGxmTransferFinish();
    SceGxmTexture gs = *vglGetGxmTexture(GL_TEXTURE_2D);
    const uint8_t *ds = vglGetTexDataPointer(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, t);
    SceGxmTexture gt = *vglGetGxmTexture(GL_TEXTURE_2D);
    const uint8_t *dt = vglGetTexDataPointer(GL_TEXTURE_2D);
    const char *why = !ds || !dt ? "no data"
                      : sceGxmTextureGetWidth(&gs) != sceGxmTextureGetWidth(&gt) ||
                              sceGxmTextureGetHeight(&gs) != sceGxmTextureGetHeight(&gt)
                          ? "size"
                      : sceGxmTextureGetFormat(&gs) != sceGxmTextureGetFormat(&gt) ? "format"
                      : sceGxmTextureGetType(&gs) != sceGxmTextureGetType(&gt) ||
                              sceGxmTextureGetStride(&gs) != sceGxmTextureGetStride(&gt)
                          ? "type / stride"
                      : sceGxmTextureGetMipmapCount(&gs) != sceGxmTextureGetMipmapCount(&gt) ? "mip count"
                      : sceGxmTextureGetUAddrMode(&gs) != sceGxmTextureGetUAddrMode(&gt) ||
                              sceGxmTextureGetVAddrMode(&gs) != sceGxmTextureGetVAddrMode(&gt)
                          ? "address modes"
                      : sceGxmTextureGetMinFilter(&gs) != sceGxmTextureGetMinFilter(&gt) ||
                              sceGxmTextureGetMagFilter(&gs) != sceGxmTextureGetMagFilter(&gt) ||
                              sceGxmTextureGetMipFilter(&gs) != sceGxmTextureGetMipFilter(&gt)
                          ? "filters"
                          : NULL;
    uint32_t off = 0, bad_l = 0;
    for (int l = 0; !why && l < nl; l++) {
        uint32_t w = (uint32_t)img->width >> l, h = (uint32_t)img->height >> l, pitch = ((w + 7) & ~7u) * 4;
        for (uint32_t y = 0; y < h && !why; y++)
            if (memcmp(ds + off + y * pitch, dt + off + y * pitch, w * 4)) {
                why = "texels";
                bad_l = (uint32_t)l;
            }
        off += (w > 8 ? w : 8) * h * 4;
    }
    tex_pf_uchk[0]++;
    if (why) {
        tex_pf_uchk[1]++;
        snprintf(tex_pf_ubad, sizeof tex_pf_ubad, "%dx%d, %d levels: %s (level %u)", img->width, img->height, nl, why,
                 (unsigned)bad_l);
    }
    glDeleteTextures(1, &s);
}
#endif

GLuint tex_upload(const ShpxImage *img) {
    return tex_upload_pre(img, -1);
}
GLuint tex_upload_pre(const ShpxImage *img, int amin) {
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    int nl = img->levels ? img->levels : 1;
    if (img->compressed) {
        GLenum f = img->type == SHPX_DXT1   ? GL_COMPRESSED_RGBA_S3TC_DXT1_EXT
                   : img->type == SHPX_DXT3 ? GL_COMPRESSED_RGBA_S3TC_DXT3_EXT
                                            : GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
        /* vitaGL copies each level into its swizzled chain; a level under 4x4 would be a zero-size transfer there,
         * so a chain stops above it (no campaign DXT chain goes below 4x4) */
        for (int l = 1; l < nl; l++) {
            int lw = img->width >> l ? img->width >> l : 1, lh = img->height >> l ? img->height >> l : 1;
            if (lw < 4 || lh < 4) {
                nl = l;
                break;
            }
        }
        if (nl == 1) {
#ifdef GERA_PROF
            uint64_t t0 = tex_pf_on ? tpf_now() : 0;
#endif
            dxt_level(img, f, 0);
#ifdef GERA_PROF
            if (tex_pf_on) {
                tex_pf_misc[0]++;
                tex_pf_misc[1] += tpf_now() - t0;
            }
#endif
        } else {
            int old = 0;
            dxt_chain(img, f, nl, old);
#if defined(GERA_PROF) && !defined(GERA_HOST)
            {
                static unsigned k;
                if (tex_pf_on && tex_selfcheck && !old && (k++ & 7) == 0) dxt_chain_check(img, f, nl, t);
            }
#endif
        }
    } else {
        /* vitaGL's chain stops once either side reaches 1 (and assumes power-of-two sizes, as every swizzled Xbox
         * texture is): keep the levels it holds */
        int cap = 1;
        for (int w = img->width, h = img->height; w > 1 && h > 1; w >>= 1, h >>= 1) cap++;
        if ((img->width & (img->width - 1)) || (img->height & (img->height - 1))) cap = 1;
        if (nl > cap) nl = cap;
        int skip = 0;
#ifdef GERA_VGL_NODOWNSCALE
        skip = 1;
#endif
        unc_levels(img, nl, skip, 1);
#if defined(GERA_PROF) && defined(GERA_VGL_NODOWNSCALE) && !defined(GERA_HOST)
        {
            static unsigned k;
            if (tex_pf_on && tex_selfcheck && skip && nl > 1 && (k++ & 7) == 0) unc_chain_check(img, nl, t);
        }
#endif
    }
    if (t < NTEX) {
        g_levels[t] = (uint8_t)nl;
        g_mode[t] = 0;
#ifdef GERA_PROF
        uint64_t a0 = tex_pf_on ? sceKernelGetProcessTimeWide() : 0;
#endif
#ifdef GERA_LOG
        if (amin >= 0) { /* (the check: the scan here, as without a given value) */
            tex_amin_checked++;
            if (amin != shpx_min_alpha(img, nl) || nl != tex_upload_levels(img)) tex_amin_mismatch++;
        }
#endif
        g_amin[t] = (uint16_t)((amin >= 0 ? amin : shpx_min_alpha(img, nl)) + 1);
#ifdef GERA_PROF
        if (tex_pf_on) tex_pf_minalpha_us += sceKernelGetProcessTimeWide() - a0;
#endif
    }
    g_nup++;
    if (nl > 1) {
        g_nchain++;
        for (int l = 1; l < nl; l++) g_chainbytes += img->level_size[l];
    }
    return t;
}

void tex_delete(GLuint t) {
    if (t < NTEX) g_levels[t] = g_mode[t] = g_amin[t] = 0;
    glDeleteTextures(1, &t);
}

int tex_min_alpha(GLuint t) {
    return t < NTEX ? (int)g_amin[t] - 1 : -1;
}

int tex_levels(GLuint t) {
    return t < NTEX && g_levels[t] ? g_levels[t] : 1;
}

int tex_mips_off;

void tex_mip_mode(GLuint t, int mode) {
    if (tex_mips_off) mode = TEX_MIP_OFF;
    if (t >= NTEX || g_levels[t] < 2) return; /* one level: every mode samples the top */
    uint8_t want = (uint8_t)(mode + 1);
    if (g_mode[t] == want) return;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER,
                    mode == TEX_MIP_LINEAR    ? GL_LINEAR_MIPMAP_LINEAR
                    : mode == TEX_MIP_NEAREST ? GL_LINEAR_MIPMAP_NEAREST
                                              : GL_LINEAR);
    g_mode[t] = want;
}

void tex_stats(unsigned *uploads, unsigned *chains, unsigned *chain_bytes) {
    *uploads = g_nup;
    *chains = g_nchain;
    *chain_bytes = g_chainbytes;
}
