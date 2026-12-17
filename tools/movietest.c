/* Host check of movie_data.c on the user's own movie files: every .vp6's header and chunk layout (frame chunks
 * against MVhd's count and largest frame, the soundtrack's SCHl header through snd_codec), and every subtitle pair
 * (.stf + .loc) parsed and printed.
 *   cc -O2 -Iport/src -Iport/third_party/minimp3 tools/movietest.c port/src/movie/movie_data.c port/src/audio/snd_codec.c \
 *      port/src/audio/snd_stream.c -lm -o /tmp/movietest
 *   /tmp/movietest "GoldenEye Rogue Agent/DATA/SHARED/MOVIES" [name ...]
 * The soundtrack's rate is the one snd_stream.c plays it at (EALayer3: its frames' own). */
#include "movie/movie_data.h"
#include "audio/snd_codec.h"
#include "audio/snd_stream.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <ctype.h>

static uint8_t *slurp(const char *p, size_t *n)
{
    FILE *f = fopen(p, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); long l = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *d = malloc((size_t)l + 1);
    if (d && fread(d, 1, (size_t)l, f) != (size_t)l) { free(d); d = NULL; }
    fclose(f);
    if (d) { d[l] = 0; *n = (size_t)l; }
    return d;
}

static int check(const char *dir, const char *base, int show)
{
    char p[512]; size_t n;
    snprintf(p, sizeof p, "%s/%s.vp6", dir, base);
    uint8_t *d = slurp(p, &n);
    if (!d) { printf("%s: missing\n", base); return 1; }
    MovieHeader h; int bad = 0;
    if (movie_header_parse(d, n, &h)) { printf("%s: bad MVhd\n", base); free(d); return 1; }
    size_t o = d[4] | d[5] << 8 | d[6] << 16 | (size_t)d[7] << 24;
    uint32_t frames = 0, keys = 0, largest = 0, audio = 0; int ended = 0; SndHeader sh; memset(&sh, 0, sizeof sh);
    uint64_t samples = 0;
    while (o + 8 <= n) {
        uint32_t sz; int k = movie_chunk(d + o, &sz);
        if (k < 0 || o + sz > n) { printf("%s: bad chunk at 0x%zx\n", base, o); bad = 1; break; }
        if (!memcmp(d + o, "SCHl", 4) && snd_header_parse(d + o + 8, sz - 8, &sh)) { printf("%s: bad SCHl\n", base); bad = 1; }
        if (k == MOVIE_CHUNK_KEY || k == MOVIE_CHUNK_INTER) { frames++; keys += k == MOVIE_CHUNK_KEY; if (sz - 8 > largest) largest = sz - 8; }
        if (k == MOVIE_CHUNK_AUDIO) {
            audio++;
            const uint8_t *b = d + o + 8;   /* the block's sample count (GSTR: big-endian) */
            uint32_t ns = sh.gstr ? (uint32_t)b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3] : (uint32_t)(b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24);
            samples += ns & 0x7fffffff;
        }
        if (k == MOVIE_CHUNK_END) ended = 1;            /* the soundtrack's end: video frames may follow (HO_IG02) */
        o += sz;
    }
    size_t mv = d[4] | d[5] << 8 | d[6] << 16 | (size_t)d[7] << 24;
    SndStream *ss = snd_stream_open_mem(d + mv, n - mv);
    if (ss) { sh.rate = snd_stream_header(ss)->rate; snd_stream_close(ss); } else { printf("%s: soundtrack not opened\n", base); bad = 1; }
    double fps = (double)h.rate_num / h.rate_den;
    printf("%-9s %dx%d %5u frames (%u chunks, %u key) %.3f fps %6.1f s | largest %u (MVhd %u) | audio codec 0x%02x %d ch %d Hz, %u blocks, %llu samples (%.1f s, header %u)%s%s\n",
           base, h.width, h.height, h.frames, frames, keys, fps, h.frames / fps, largest, h.largest, sh.codec, sh.channels,
           sh.rate, audio, (unsigned long long)samples, sh.rate ? (double)samples / sh.rate : 0.0, sh.samples,
           ended ? "" : " NO SCEl", o == n ? "" : " (trailing bytes)");
    if (frames != h.frames || largest > h.largest + 2 || o != n) bad = 1;   /* (MVhd's largest is 2 short of some) */
    free(d);
    /* the subtitles */
    char lb[64]; snprintf(lb, sizeof lb, "%s", base);
    for (char *c = lb; *c; c++) *c = (char)tolower((unsigned char)*c);
    size_t ns = 0, nl = 0; uint8_t *stf, *loc;
    snprintf(p, sizeof p, "%s/%s.stf", dir, base); stf = slurp(p, &ns);
    if (!stf) { snprintf(p, sizeof p, "%s/%s.stf", dir, lb); stf = slurp(p, &ns); }
    snprintf(p, sizeof p, "%s/%s.loc", dir, base); loc = slurp(p, &nl);
    if (!loc) { snprintf(p, sizeof p, "%s/%s.loc", dir, lb); loc = slurp(p, &nl); }
    if (stf || loc) {
        MovieSubs s;
        if (!stf || !loc || movie_subs_parse(&s, (const char *)stf, ns, loc, nl, 0)) { printf("  subtitles: %s%s\n", stf ? "" : "no .stf ", loc ? "" : "no .loc"); if (stf && loc) bad = 1; }
        else {
            printf("  subtitles: %d rows, %d strings\n", s.nrows, s.nstr);
            for (int i = 0; show && i < s.nrows; i++) {
                const MovieSubRow *r = &s.rows[i];
                printf("    f%5d (%6.2f s) box %d,%d %dx%d j%d/%d argb %d,%d,%d,%d: \"%s\"\n", r->frame, r->frame / fps, r->x, r->y,
                       r->w, r->h, r->justify_x, r->justify_y, r->a, r->r, r->g, r->b, movie_subs_text(&s, r));
                if (r->frame >= (int)h.frames) { printf("    (past the last frame)\n"); }
            }
            movie_subs_free(&s);
        }
    }
    free(stf); free(loc);
    return bad;
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: movietest <MOVIES dir> [name ...]\n"); return 2; }
    int bad = 0;
    if (argc > 2) { for (int i = 2; i < argc; i++) bad |= check(argv[1], argv[i], 1); return bad; }
    DIR *dd = opendir(argv[1]);
    if (!dd) return 2;
    struct dirent *e; char names[64][64]; int nn = 0;
    while ((e = readdir(dd)) && nn < 64) {
        size_t l = strlen(e->d_name);
        if (l > 4 && !strcasecmp(e->d_name + l - 4, ".vp6")) { snprintf(names[nn], 64, "%.*s", (int)(l - 4), e->d_name); nn++; }
    }
    closedir(dd);
    qsort(names, (size_t)nn, 64, (int (*)(const void *, const void *))strcmp);
    for (int i = 0; i < nn; i++) bad |= check(argv[1], names[i], 0);
    printf("%d movies, %s\n", nn, bad ? "PROBLEMS" : "all consistent");
    return bad;
}
