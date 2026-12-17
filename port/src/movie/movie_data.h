/* Pre-rendered movie data: the EA movie container (.vp6), the subtitle timing table (.stf) and the subtitle string
 * table (.loc), as the shell's movie player reads them.
 * Original GERA code; no decoding here (pure parsing, host-testable: tools/movietest.c).
 *
 *  .vp6: chunks {char tag[4], u32 size (LE, header included)}: MVhd (VP6 header), SCHl (the soundtrack's PT/GSTR
 *        header), then MV0K / MV0F (key / inter frame: VP6 payload after the 8-byte chunk header) interleaved with
 *        the soundtrack's SCDl blocks, SCCl, SCEl.
 *  .stf: tab-separated text, a header row naming the columns (FRAME STRINGID X Y WIDTH HEIGHT JUSTIFY_X JUSTIFY_Y
 *        SHAPE A R G B, any order), one row per change; an empty cell repeats the row above.
 *  .loc: "LOCH" {u32 0x44, u32, u32 count, u32 offsets[count]} -> per language a "LOCL" {u32 size, u32, u32 n,
 *        u32 string offsets[n] from the LOCL start} with 8-bit strings. */
#pragma once
#include <stdint.h>
#include <stddef.h>

typedef struct {
    uint32_t codec;              /* +0x08 (0 in every movie of the game) */
    int width, height;           /* +0x0c / +0x0e */
    uint32_t frames;             /* +0x10 */
    uint32_t largest;            /* +0x14: the biggest frame chunk's payload */
    uint32_t rate_num, rate_den; /* +0x18 / +0x1c: frames per second = num / den (982047 / 32767 = 29.97) */
} MovieHeader;

/* the MVhd chunk at the start of a .vp6 (at least 32 bytes): 0 on success */
int movie_header_parse(const uint8_t *p, size_t n, MovieHeader *h);

enum { MOVIE_CHUNK_OTHER, MOVIE_CHUNK_KEY, MOVIE_CHUNK_INTER, MOVIE_CHUNK_AUDIO, MOVIE_CHUNK_END };
/* a chunk header (8 bytes): its kind and total size; -1 if not a chunk */
int movie_chunk(const uint8_t hdr[8], uint32_t *size);

/* ---- subtitles ---- */
/* the engine's justify values (unknown text keeps the row above's) */
enum { MOVIE_JUSTIFY_RIGHT, MOVIE_JUSTIFY_TOP, MOVIE_JUSTIFY_CENTER, MOVIE_JUSTIFY_LEFT, MOVIE_JUSTIFY_BOTTOM };
typedef struct {
    int frame;      /* the video frame it starts at */
    int string;     /* the .loc string (0 in every movie: the empty string, nothing shown) */
    int x, y, w, h; /* the box, in movie pixels */
    int justify_x, justify_y;
    int shape; /* a background image (0: none; no movie of the game has one) */
    uint8_t a, r, g, b;
} MovieSubRow;
typedef struct {
    MovieSubRow *rows;
    int nrows;
    /* the language's strings */
    char **str;
    int nstr;
    /* per row: its string word-wrapped to the box (RCMP::WordWrapString, set by the
     * player, movie.c), NULL where it fits as it is; freed with the rows */
    char **wrap;
} MovieSubs;

/* stf + loc file contents; lang = the LOCL index (0 English; the original maps the profile's language) */
int movie_subs_parse(MovieSubs *s, const char *stf, size_t stf_len, const uint8_t *loc, size_t loc_len, int lang);
/* the row in effect at a video frame (the last one starting at or before it), NULL before the first */
const MovieSubRow *movie_subs_at(const MovieSubs *s, int frame);
const char *movie_subs_text(const MovieSubs *s, const MovieSubRow *r); /* "" for none */
void movie_subs_free(MovieSubs *s);

/* the movie name of a trigger / config / FSCommand ("data\Shared\Movies\HK_IG01.mpc", "FK_IN01"): the
 * path and the extension stripped. Returns 0 for an empty name or "none". */
int movie_base_name(const char *name, char *base, int cap);
