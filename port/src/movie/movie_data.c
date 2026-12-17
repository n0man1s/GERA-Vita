/* Pre-rendered movie data (see movie_data.h). Original GERA code. */
#include "movie/movie_data.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "core/bytes.h"

int movie_header_parse(const uint8_t *p, size_t n, MovieHeader *h) {
    if (n < 32 || memcmp(p, "MVhd", 4) || rd32(p + 4) < 32) return -1;
    h->codec = rd32(p + 8);
    h->width = rd16s(p + 12);
    h->height = rd16s(p + 14);
    h->frames = rd32(p + 16);
    h->largest = rd32(p + 20);
    h->rate_num = rd32(p + 24);
    h->rate_den = rd32(p + 28);
    if (h->width <= 0 || h->height <= 0 || !h->rate_num || !h->rate_den) return -1;
    return 0;
}

int movie_chunk(const uint8_t hdr[8], uint32_t *size) {
    *size = rd32(hdr + 4);
    if (*size < 8) return -1;
    if (!memcmp(hdr, "MV0K", 4)) return MOVIE_CHUNK_KEY;
    if (!memcmp(hdr, "MV0F", 4)) return MOVIE_CHUNK_INTER;
    if (!memcmp(hdr, "SCDl", 4)) return MOVIE_CHUNK_AUDIO;
    if (!memcmp(hdr, "SCEl", 4)) return MOVIE_CHUNK_END;
    return MOVIE_CHUNK_OTHER;
}

int movie_base_name(const char *name, char *base, int cap)
{
    if (!name || !*name || !strncasecmp(name, "none", 5)) return 0;
    int dot = -1, start = 0, i = 0;
    for (; name[i]; i++) {
        if (name[i] == '.')
            dot = i;
        else if (name[i] == '/' || name[i] == ':' || name[i] == '\\')
            start = i + 1;
    }
    if (dot < start) dot = i;
    int len = dot - start;
    if (len <= 0 || len >= cap) return 0;
    memcpy(base, name + start, (size_t)len);
    base[len] = 0;
    return 1;
}

/* ------------------------------------------------------------------ subtitles */
enum { C_FRAME, C_STRING, C_X, C_Y, C_W, C_H, C_JX, C_JY, C_SHAPE, C_A, C_R, C_G, C_B, C_N };
static const char *const COLS[C_N] = { "FRAME",     "STRINGID", "X", "Y", "WIDTH", "HEIGHT", "JUSTIFY_X",
                                       "JUSTIFY_Y", "SHAPE",    "A", "R", "G",     "B" }; /* names */

static int justify(const char *s, int prev)
{
    static const char *const N[5] = { "RIGHT", "TOP", "CENTER", "LEFT", "BOTTOM" };
    for (int i = 0; i < 5; i++)
        if (!strcmp(s, N[i])) return i;
    return prev;
}

/* splits one line into cells (tabs; a trailing '\r' dropped); returns the count */
static int cells(char *line, char **c, int max) {
    int n = 0;
    char *p = line;
    size_t l = strlen(line);
    if (l && line[l - 1] == '\r') line[l - 1] = 0;
    while (n < max) {
        c[n++] = p;
        char *t = strchr(p, '\t');
        if (!t) break;
        *t = 0;
        p = t + 1;
    }
    return n;
}

static int loc_parse(MovieSubs *s, const uint8_t *d, size_t n, int lang) {
    if (n < 16 || memcmp(d, "LOCH", 4)) return -1;
    uint32_t count = rd32(d + 12);
    if (lang < 0 || (uint32_t)lang >= count || 16 + 4 * (size_t)count > n) return -1;
    uint32_t lo = rd32(d + 16 + 4 * (size_t)lang);
    if (lo + 16 > n || memcmp(d + lo, "LOCL", 4)) return -1;
    uint32_t ns = rd32(d + lo + 12);
    if (lo + 16 + 4 * (size_t)ns > n) return -1;
    s->str = calloc(ns ? ns : 1, sizeof(char *));
    if (!s->str) return -1;
    for (uint32_t i = 0; i < ns; i++) {
        size_t o = lo + rd32(d + lo + 16 + 4 * i), e = o;
        while (e < n && d[e]) e++;
        if (o > n) o = e = n;
        s->str[i] = malloc(e - o + 1);
        if (!s->str[i]) return -1;
        memcpy(s->str[i], d + o, e - o);
        s->str[i][e - o] = 0;
        s->nstr = (int)i + 1;
    }
    return 0;
}

int movie_subs_parse(MovieSubs *s, const char *stf, size_t stf_len, const uint8_t *loc, size_t loc_len, int lang) {
    memset(s, 0, sizeof *s);
    char *t = malloc(stf_len + 1);
    if (!t) return -1;
    memcpy(t, stf, stf_len);
    t[stf_len] = 0;
    int col[C_N];
    for (int i = 0; i < C_N; i++) col[i] = -1;
    int have_header = 0, cap = 0;
    MovieSubRow prev;
    memset(&prev, 0, sizeof prev);
    prev.justify_x = prev.justify_y = MOVIE_JUSTIFY_CENTER;
    for (char *line = t; line && *line;) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        char *c[32];
        int nc = cells(line, c, 32);
        if (!have_header) { /* the first row naming a column is the header */
            for (int k = 0; k < nc; k++)
                for (int i = 0; i < C_N; i++)
                    if (!strcmp(c[k], COLS[i])) {
                        col[i] = k;
                        have_header = 1;
                    }
        } else {
            int any = 0;
            for (int k = 0; k < nc; k++)
                if (c[k][0]) any = 1;
            if (any) {
                MovieSubRow r = prev;
                int *f[C_N] = { &r.frame, &r.string, &r.x, &r.y, &r.w, &r.h, NULL,
                                NULL,     &r.shape,  NULL, NULL, NULL, NULL };
                for (int i = 0; i < C_N; i++) {
                    if (col[i] < 0 || col[i] >= nc || !c[col[i]][0]) continue; /* empty: the row above's */
                    const char *v = c[col[i]];
                    if (f[i])
                        *f[i] = (int)strtol(v, NULL, 10);
                    else if (i == C_JX)
                        r.justify_x = justify(v, r.justify_x);
                    else if (i == C_JY)
                        r.justify_y = justify(v, r.justify_y);
                    else {
                        uint8_t b = (uint8_t)strtol(v, NULL, 10);
                        if (i == C_A)
                            r.a = b;
                        else if (i == C_R)
                            r.r = b;
                        else if (i == C_G)
                            r.g = b;
                        else
                            r.b = b;
                    }
                }
                if (s->nrows == cap) {
                    cap = cap ? cap * 2 : 32;
                    MovieSubRow *nr = realloc(s->rows, (size_t)cap * sizeof *nr);
                    if (!nr) {
                        free(t);
                        return -1;
                    }
                    s->rows = nr;
                }
                s->rows[s->nrows++] = r;
                prev = r;
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    free(t);
    if (!have_header || loc_parse(s, loc, loc_len, lang)) {
        movie_subs_free(s);
        return -1;
    }
    return 0;
}

const MovieSubRow *movie_subs_at(const MovieSubs *s, int frame) {
    const MovieSubRow *r = NULL;
    for (int i = 0; i < s->nrows && s->rows[i].frame <= frame; i++) r = &s->rows[i];
    return r;
}

const char *movie_subs_text(const MovieSubs *s, const MovieSubRow *r) {
    if (!r || r->string < 0 || r->string >= s->nstr) return "";
    return s->str[r->string];
}

void movie_subs_free(MovieSubs *s) {
    if (s->wrap) {
        for (int k = 0; k < s->nrows; k++) free(s->wrap[k]);
        free(s->wrap);
        s->wrap = NULL;
    }
    for (int i = 0; i < s->nstr; i++) free(s->str[i]);
    free(s->str);
    free(s->rows);
    memset(s, 0, sizeof *s);
}
