/* The EAGL font file (.xfn, "FntX"; the font driver: load, measure, draw), read by the HUD
 * (eagl_hud.c) and the movie subtitles (movie.c). Header: +0xa glyph count, +0xc flags (0x40000: 16-byte glyphs),
 * +0x12 / +0x13 the line height's two parts, +0x14 the glyph table (sorted by character), +0x18 the kerning table,
 * +0x1c the atlas (a 16-byte image header: type, width +4, height +6). Glyph: u16 char, u8 w, u8 h, u16 x, u16 y,
 * s8 advance (+8; s16 at +0xe with 16-byte glyphs), s8 x offset (+9), s8 y offset (+0xa), u8 kerning pairs (+0xb).
 * Kerning: count, then {u16 previous, s8 adjust, u8 char}. Original GERA code. */
#pragma once
#include <stdint.h>
#include "core/bytes.h"

typedef struct {
    uint8_t *d;     /* the file (the caller owns it and has checked the "FntX" tag) */
    int n;          /* glyphs */
    uint32_t flags; /* +0xc */
    int gs;         /* a glyph's size: 12, or 16 with flag 0x40000 */
} EaglXfn;

static inline void eagl_xfn_init(EaglXfn *f, uint8_t *d) {
    f->d = d;
    f->n = d[10] | d[11] << 8;
    f->flags = rd32(d + 0xc);
    f->gs = f->flags & 0x40000 ? 16 : 12;
}
/* the glyph table's binary search: the character's glyph, or NULL */
static inline const uint8_t *eagl_xfn_find(const EaglXfn *f, uint32_t c) {
    const uint8_t *tab = f->d + rd32(f->d + 0x14);
    int lo = 0, hi = f->n - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        uint32_t k = tab[m * f->gs] | tab[m * f->gs + 1] << 8;
        if (k == c) return tab + m * f->gs;
        if (k < c)
            lo = m + 1;
        else
            hi = m - 1;
    }
    return NULL;
}
/* the pen's advance after glyph g (+0xe / +8) */
static inline int eagl_xfn_advance(const EaglXfn *f, const uint8_t *g) {
    return f->flags & 0x40000 ? rd16s(g + 0xe) : (int8_t)g[8];
}
/* the kerning before glyph g when the previous character was prev (none with 16-byte glyphs) */
static inline int eagl_xfn_kern(const EaglXfn *f, const uint8_t *g, uint32_t prev) {
    if (!g[0xb] || (f->flags & 0x40000)) return 0;
    const uint8_t *k = f->d + rd32(f->d + 0x18);
    int n = (int)rd32(k);
    for (int i = 0; i < n; i++) {
        const uint8_t *e = k + 4 + i * 4;
        if ((uint32_t)(e[0] | e[1] << 8) == prev && e[3] == g[0]) return (int8_t)e[2];
    }
    return 0;
}
/* the line height (+0x12 + +0x13) */
static inline int eagl_xfn_line_height(const EaglXfn *f) {
    return f->d[0x12] + f->d[0x13];
}
