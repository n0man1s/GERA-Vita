/* The localised text tables. Original GERA code; see eagl_text.h. */
#include "ui/eagl_text.h"
#include "core/eagl_bpd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

typedef struct {
    uint32_t crc;
    uint16_t *s;
} TEntry;
static TEntry *g_t;
static int g_n, g_cap;
static EaglTextLog g_log;
static void text_log(const char *fmt, ...) {
    if (!g_log) return;
    char l[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(l, sizeof(l), fmt, ap);
    va_end(ap);
    g_log(l);
}

int eagl_text_len(const uint16_t *s) {
    int n = 0;
    if (s)
        while (s[n]) n++;
    return n;
}
static TEntry *find(uint32_t c) {
    for (int i = 0; i < g_n; i++)
        if (g_t[i].crc == c) return &g_t[i];
    return NULL;
}
/* the key's CRC is the narrow key's (keeps each character's low byte; at most 254 characters) */
static uint32_t key_crc(const uint16_t *k, int n) {
    char b[256];
    if (n > 0xfe) return 0;
    for (int i = 0; i < n; i++) b[i] = (char)k[i];
    b[n] = 0;
    return eagl_crc32(b);
}
/* the file's lines; the leading byte-order marks are skipped, "\r\n" ends a line, a '#' line is a comment,
 * a tab ends the key; an empty key or value adds nothing; a key already present keeps its first string */
static int parse(const uint16_t *d, int n) {
    int i = 0, added = 0;
    while (i < n && d[i] == 0xfeff) i++;
    while (i < n) {
        int e = i; /* the line: up to "\r\n" or the end */
        while (e < n && !(d[e] == 13 && e + 1 < n && d[e + 1] == 10)) e++;
        if (d[i] != '#') {
            int t = i;
            while (t < e && d[t] != 9) t++;
            int klen = t - i, vlen = t < e ? e - t - 1 : 0;
            if (klen > 0 && vlen > 0) {
                uint32_t c = key_crc(d + i, klen);
                if (c && !find(c)) {
                    if (g_n == g_cap) {
                        int nc = g_cap ? g_cap * 2 : 512;
                        TEntry *q = realloc(g_t, (size_t)nc * sizeof(TEntry));
                        if (!q) return added;
                        g_t = q;
                        g_cap = nc;
                    }
                    uint16_t *s = malloc((size_t)(vlen + 1) * 2);
                    if (!s) return added;
                    memcpy(s, d + t + 1, (size_t)vlen * 2);
                    s[vlen] = 0;
                    g_t[g_n++] = (TEntry){ c, s };
                    added++;
                }
            }
        }
        i = e + 2;
    }
    return added;
}
static int load_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        text_log("text: could not load %s", path);
        return -1;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = sz > 1 ? malloc((size_t)sz) : NULL;
    if (!b || fread(b, 1, (size_t)sz, f) != (size_t)sz) {
        fclose(f);
        free(b);
        return -1;
    }
    fclose(f);
    int n = (int)(sz / 2);
    uint16_t *d = malloc((size_t)n * 2);
    if (!d) {
        free(b);
        return -1;
    }
    for (int i = 0; i < n; i++) d[i] = (uint16_t)(b[2 * i] | b[2 * i + 1] << 8);
    free(b);
    int a = parse(d, n);
    free(d);
    text_log("text: %s: %d strings", path, a);
    return a;
}
int eagl_text_load(const char *dir, const char *lang, int mission, int level, EaglTextLog log) {
    g_log = log;
    eagl_text_free();
    char p[256];
    snprintf(p, sizeof(p), "%sshare%s.txt", dir, lang);
    load_file(p);
    snprintf(p, sizeof(p), "%s%d%d%s.txt", dir, mission, level, lang);
    load_file(p);
    /* GERA: the front end's (1_99's) strings in every level too, after the level's own (which win on a clash): the
     * pause menu's options list uses the front end's Profile Options, A/V Options and Calibrate screens, whose
     * strings ($AV_Options, $AV_OPTIONS_Caps, $Sound_FX_Volume ...) are only in 199<lang>.txt
     * */
    if (!(mission == 1 && level == 99)) {
        snprintf(p, sizeof(p), "%s199%s.txt", dir, lang);
        load_file(p);
    }
    return g_n;
}
const uint16_t *eagl_text_get(uint32_t c) {
    TEntry *e = find(c);
    return e ? e->s : NULL;
}
const uint16_t *eagl_text_get_name(const char *k) {
    return eagl_text_get(eagl_crc32(k));
}
void eagl_text_free(void) {
    for (int i = 0; i < g_n; i++) free(g_t[i].s);
    free(g_t);
    g_t = NULL;
    g_n = g_cap = 0;
    g_log = NULL;
}
