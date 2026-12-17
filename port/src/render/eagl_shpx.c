#include "render/eagl_shpx.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "core/bytes.h"

static uint32_t rd24(const uint8_t *p) {
    return p[0] | p[1] << 8 | p[2] << 16;
}

/* Xbox swizzle: Morton order, interleaving x and y bits while each dimension lasts. */
static uint32_t swizzle_offset(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    uint32_t o = 0, bit = 0;
    while (w > 1 || h > 1) {
        if (w > 1) {
            o |= (x & 1) << bit++;
            x >>= 1;
            w >>= 1;
        }
        if (h > 1) {
            o |= (y & 1) << bit++;
            y >>= 1;
            h >>= 1;
        }
    }
    return o;
}

static int decode(const uint8_t *b, uint32_t size, uint32_t off, ShpxImage *img) {
    if (off + 16 > size) return -1;
    const uint8_t *h = b + off;
    uint32_t w = h[4] | h[5] << 8, ht = h[6] | h[7] << 8;
    img->type = h[0];
    img->width = w;
    img->height = ht;
    int swizzled = (rd32(h + 12) & SHPX_SWIZZLED) != 0;

    const uint8_t *pal = NULL;
    for (uint32_t a = off, n = rd24(h + 1); n;) {
        a += n;
        if (a + 16 > size) return -1;
        /* palette record: width = colour count (some hold fewer than 256, e.g. SPEC_SkinTexture: 228) */
        if (b[a] == 0x2A && a + 16 + 4u * (uint32_t)(b[a + 4] | b[a + 5] << 8) <= size) pal = b + a + 16;
        n = rd24(b + a + 1);
    }

    /* bytes per level in the file; DXT levels are whole 4x4 blocks */
    switch (img->type) {
        case SHPX_DXT1:
        case SHPX_DXT3:
        case SHPX_DXT5: img->compressed = 1; break;
        case SHPX_P8:
            if (!pal) return -2;
            break;
        case SHPX_ARGB:
        case SHPX_A8: break;
        default: return -3;
    }
#define LVSRC(lw, lh)                                                                                                  \
    (img->type == SHPX_DXT1   ? ((lw) + 3) / 4 * (((lh) + 3) / 4) * 8                                                  \
     : img->compressed        ? ((lw) + 3) / 4 * (((lh) + 3) / 4) * 16                                                 \
     : img->type == SHPX_ARGB ? (lw) * (lh) * 4                                                                        \
                              : (lw) * (lh))
    const uint8_t *src = h + 16;
    uint32_t next = rd24(h + 1);
    /* the image block: up to the next record */
    uint32_t avail = next ? (next > 16 ? next - 16 : 0) : size - off - 16;
    if (off + 16 + LVSRC(w, ht) > size) return -1;
    if (avail > size - off - 16) avail = size - off - 16;
    uint32_t want = (rd32(h + 12) >> 28) + 1, nl = 0, srcoff[SHPX_MAX_LEVELS], tot = 0, sum = 0;
    if (want > SHPX_MAX_LEVELS) want = SHPX_MAX_LEVELS;
    for (uint32_t l = 0; l < want; l++) {
        uint32_t lw = w >> l ? w >> l : 1, lh = ht >> l ? ht >> l : 1, n = LVSRC(lw, lh);
        if (sum + n > avail && l > 0) break; /* a chain longer than the block: keep what it holds */
        srcoff[l] = sum;
        sum += n;
        img->level_off[l] = tot;
        img->level_size[l] = img->compressed ? n : lw * lh * 4;
        tot += img->level_size[l];
        nl++;
    }
    img->levels = (uint8_t)nl;
    img->size = img->level_size[0];
    img->pixels = malloc(tot);
    if (!img->pixels) return -4;

    if (img->compressed) {
        memcpy(img->pixels, src, sum); /* the levels follow each other in the file */
        return 0;
    }
    /* (GERA) the swizzled offset from two per-level tables: swizzle_offset places x's bits and y's bits at positions
     * that depend only on (lw, lh), never the same position for both, so swizzle_offset(x, y) = swizzle_offset(x, 0) |
     * swizzle_offset(0, y). The same offsets as calling swizzle_offset per texel, without its bit loop. */
    uint32_t *sx = NULL, *sy = NULL;
    if (swizzled) {
        sx = malloc((size_t)w * sizeof(uint32_t));
        sy = malloc((size_t)ht * sizeof(uint32_t));
        if (!sx || !sy) {
            free(sx);
            free(sy);
            free(img->pixels);
            img->pixels = NULL;
            return -4;
        }
    }
    for (uint32_t l = 0; l < nl; l++) {
        uint32_t lw = w >> l ? w >> l : 1, lh = ht >> l ? ht >> l : 1;
        const uint8_t *ls = src + srcoff[l];
        uint8_t *ld = img->pixels + img->level_off[l];
        if (swizzled) {
            for (uint32_t x = 0; x < lw; x++) sx[x] = swizzle_offset(x, 0, lw, lh);
            for (uint32_t y = 0; y < lh; y++) sy[y] = swizzle_offset(0, y, lw, lh);
        }
        for (uint32_t y = 0; y < lh; y++)
            for (uint32_t x = 0; x < lw; x++) {
                uint32_t s = swizzled ? sx[x] | sy[y] : y * lw + x;
                uint8_t *d = ld + (y * lw + x) * 4;
                if (img->type == SHPX_A8) {
                    d[0] = d[1] = d[2] = 0;
                    d[3] = ls[s];
                    continue;
                }
                const uint8_t *c = img->type == SHPX_P8 ? pal + ls[s] * 4 : ls + s * 4;
                /* BGRA -> RGBA */
                d[0] = c[2];
                d[1] = c[1];
                d[2] = c[0];
                d[3] = c[3];
            }
    }
    free(sx);
    free(sy);
#undef LVSRC
    return 0;
}

int shpx_decode_named(const uint8_t *b, uint32_t size, const char *shape, ShpxImage *out) {
    memset(out, 0, sizeof(*out));
    if (size < 16 || memcmp(b, "SHPX", 4)) return -1;
    uint32_t count = rd32(b + 8);
    for (uint32_t k = 0; k < count && 24 + k * 8 <= size; k++)
        if (!strncmp((const char *)b + 16 + k * 8, shape, 4)) return decode(b, size, rd32(b + 20 + k * 8), out);
    return -1;
}

int shpx_decode_index(const uint8_t *b, uint32_t size, uint32_t k, ShpxImage *out) {
    memset(out, 0, sizeof(*out));
    if (size < 24 || memcmp(b, "SHPX", 4) || k >= rd32(b + 8) || 24 + k * 8 > size) return -1;
    return decode(b, size, rd32(b + 20 + k * 8), out);
}

int shpx_decode_at(const uint8_t *b, uint32_t size, uint32_t off, ShpxImage *out) {
    memset(out, 0, sizeof(*out));
    return decode(b, size, off, out);
}

int shpx_find(const Viv *v, const char *shape, ShpxImage *out) {
    memset(out, 0, sizeof(*out));
    for (uint32_t i = 0; i < v->count; i++) {
        const char *n = v->entries[i].name, *dot = strrchr(n, '.');
        if (!dot || (strcasecmp(dot, ".xsh") && strcasecmp(dot, ".csf"))) continue;
        /* Fast path: texture files are usually named <SHAPE>_<something>. */
        size_t sl = strlen(shape);
        if (strncasecmp(n, shape, sl) || (n[sl] != '_' && n[sl] != '.')) continue;
        uint8_t *b = viv_read(v, &v->entries[i]);
        if (!b) continue;
        uint32_t size = v->entries[i].size, count = size >= 16 ? rd32(b + 8) : 0;
        int rc = -1;
        if (!memcmp(b, "SHPX", 4))
            for (uint32_t k = 0; k < count && 24 + k * 8 <= size; k++) {
                char nm[5] = { 0 };
                memcpy(nm, b + 16 + k * 8, 4);
                if (!strncasecmp(nm, shape, 4)) {
                    rc = decode(b, size, rd32(b + 20 + k * 8), out);
                    break;
                }
            }
        free(b);
        if (rc == 0) return 0;
    }
    return -1;
}

void shpx_free(ShpxImage *img) {
    free(img->pixels);
    memset(img, 0, sizeof(*img));
}

/* The smallest alpha (0..255) any texel of one level can sample, as the GPU decodes it: DXT1 blocks in 3-colour mode
 * (c0 <= c1) have a transparent index 3 (GL_COMPRESSED_RGBA_S3TC_DXT1_EXT); DXT3 4-bit alphas x 17; DXT5 the
 * entries of each block's alpha table that its indices use (8-entry tables interpolate, so 255 only where an endpoint
 * is); RGBA the decoded bytes. Bilinear and mip filtering blend texels with weights summing to 1, so no sample is
 * below this. */
static int level_min_alpha(const ShpxImage *img, int l) {
    const uint8_t *p = img->pixels + img->level_off[l];
    uint32_t n = img->level_size[l];
    int mn = 255;
    if (!img->compressed) {
        for (uint32_t i = 3; i < n && mn; i += 4)
            if (p[i] < mn) mn = p[i];
        return mn;
    }
    if (img->type == SHPX_DXT1) {
        for (uint32_t o = 0; o + 8 <= n; o += 8) {
            uint16_t c0 = (uint16_t)(p[o] | p[o + 1] << 8), c1 = (uint16_t)(p[o + 2] | p[o + 3] << 8);
            uint32_t bits =
                (uint32_t)p[o + 4] | (uint32_t)p[o + 5] << 8 | (uint32_t)p[o + 6] << 16 | (uint32_t)p[o + 7] << 24;
            if (c0 <= c1)
                for (int i = 0; i < 16; i++)
                    if ((bits >> (2 * i) & 3) == 3) return 0;
        }
        return 255;
    }
    for (uint32_t o = 0; o + 16 <= n && mn; o += 16) {
        uint64_t a = 0;
        for (int i = 0; i < 8; i++) a |= (uint64_t)p[o + i] << (8 * i);
        if (img->type == SHPX_DXT3) {
            for (int i = 0; i < 16; i++) {
                int v = (int)(a >> (4 * i) & 15) * 17;
                if (v < mn) mn = v;
            }
            continue;
        }
        int a0 = p[o], a1 = p[o + 1], tab[8] = { a0, a1 };
        if (a0 > a1)
            for (int i = 0; i < 6; i++) tab[2 + i] = ((6 - i) * a0 + (1 + i) * a1) / 7;
        else {
            for (int i = 0; i < 4; i++) tab[2 + i] = ((4 - i) * a0 + (1 + i) * a1) / 5;
            tab[6] = 0;
            tab[7] = 255;
        }
        uint64_t idx = a >> 16;
        for (int i = 0; i < 16; i++) {
            int v = tab[idx >> (3 * i) & 7];
            if (v < mn) mn = v;
        }
    }
    return mn;
}

int shpx_min_alpha(const ShpxImage *img, int levels) {
    int mn = 255;
    if (levels > img->levels) levels = img->levels;
    for (int l = 0; l < levels && mn; l++) {
        int m = level_min_alpha(img, l);
        if (m < mn) mn = m;
    }
    return mn;
}
