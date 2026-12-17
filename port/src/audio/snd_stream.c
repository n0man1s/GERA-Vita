#include "audio/snd_stream.h"
#include <stdlib.h>
#include <string.h>
#include "core/bytes.h"

/* ------------------------------------------------------------------ BNKl */
int snd_bank_count(const uint8_t *b, size_t n) {
    if (n < 0x14 || memcmp(b, "BNKl", 4)) return 0;
    return b[6] | b[7] << 8;
}

int snd_bank_sound(const uint8_t *b, size_t n, int index, SndBankSound *o) {
    int count = snd_bank_count(b, n);
    if (index < 0 || index >= count) return -1;
    size_t at = 0x14 + 4 * (size_t)index;
    uint32_t rel = rd32(b + at);
    if (!rel || at + rel >= n) return -1;
    if (snd_header_parse(b + at + rel, n - at - rel, &o->h) < 0) return -1;
    o->bank = b;
    o->bank_len = n;
    if (o->h.data_off >= n) return -1;
    o->data = b + o->h.data_off;
    o->data_len = n - o->h.data_off;
    o->data1 = NULL;
    o->data1_len = 0;
    if (o->h.codec == SND_CODEC_XBOXADPCM && o->h.channels == 2 && o->h.has_off1 && o->h.data_off1 < n) {
        o->data1 = b + o->h.data_off1;
        o->data1_len = n - o->h.data_off1;
        if (o->h.data_off1 > o->h.data_off) o->data_len = o->h.data_off1 - o->h.data_off;
    }
    return 0;
}

float *snd_decode_ram(const SndBankSound *s, size_t *frames) {
    const SndHeader *h = &s->h;
    int ch = h->channels;
    size_t total = h->samples;
    float *out = calloc(total + 1152, (size_t)ch * sizeof(float));
    size_t got = 0;
    if (!out) {
        *frames = 0;
        return NULL;
    }
    switch (h->codec) {
        case SND_CODEC_XBOXADPCM: {
            size_t cap = (total + 63) / 64 * 64;
            float *tmp = malloc(cap * ch * sizeof(float));
            if (!tmp) break;
            if (s->data1) { /* planar: each channel's mono blocks, interleaved here */
                float *t1 = malloc(cap * sizeof(float));
                size_t g0 = t1 ? snd_xima_decode(s->data, s->data_len, 1, tmp, cap) : 0;
                size_t g1 = t1 ? snd_xima_decode(s->data1, s->data1_len, 1, t1, cap) : 0;
                got = g0 < g1 ? g0 : g1;
                if (got > total) got = total;
                for (size_t i = 0; i < got; i++) {
                    out[2 * i] = tmp[i];
                    out[2 * i + 1] = t1[i];
                }
                free(t1);
            } else {
                got = snd_xima_decode(s->data, s->data_len, ch, tmp, cap);
                if (got > total) got = total;
                memcpy(out, tmp, got * ch * sizeof(float));
            }
            free(tmp);
            break;
        }
        case SND_CODEC_MT10:
        case SND_CODEC_MT5:
            if (ch == 1) {
                SndMT *mt = malloc(sizeof *mt);
                snd_mt_start(mt, s->data, s->data + s->data_len, 1);
                got = (size_t)snd_mt_decode(mt, out, (int)total);
                free(mt);
            }
            break;
        case SND_CODEC_EAXA:
            if (ch == 1) {
                SndXA xa = { 0, 0 };
                const uint8_t *p = s->data;
                got = (size_t)snd_xa_decode(&xa, &p, s->data + s->data_len, out, (int)((total + 27) / 28 * 28));
                if (got > total) got = total;
            }
            break;
        case SND_CODEC_S16:
            for (size_t i = 0; i < total * ch && 2 * i + 1 < s->data_len; i++)
                out[i] = (float)(int16_t)(s->data[2 * i] | s->data[2 * i + 1] << 8);
            got = total;
            break;
        default: break;
    }
    *frames = got;
    return out;
}

/* ------------------------------------------------------------------ BIG4 */
int snd_big4_count(const uint8_t *d, size_t n) {
    if (n < 16 || memcmp(d, "BIG4", 4)) return 0;
    return (int)be32(d + 8);
}

int snd_big4_entry(const uint8_t *d, size_t n, int index, const uint8_t **data, size_t *len, const char **name) {
    int count = snd_big4_count(d, n);
    size_t o = 16;
    for (int i = 0; i < count && o + 8 < n; i++) {
        uint32_t off = be32(d + o), sz = be32(d + o + 4);
        const char *nm = (const char *)d + o + 8;
        size_t l = strnlen(nm, n - o - 8);
        if (i == index) {
            if (off + (size_t)sz > n || !sz) return -1;
            *data = d + off;
            *len = sz;
            if (name) *name = nm;
            return 0;
        }
        o += 8 + l + 1;
    }
    return -1;
}

/* ------------------------------------------------------------------ SCHl streams */
#define CHUNK 4032 /* decode chunk: a multiple of EA-XA's 28-sample frames */
struct SndStream {
    SndHeader h;
    uint8_t hdrbuf[256];
    /* source */
    const uint8_t *mem;
    size_t mem_len;
    FILE *f;
    long f_off, f_len;
    long pos, first_block;
    uint8_t *blk;
    size_t blk_cap, blk_len;
    int started; /* a block has been decoded since open/rewind */
    int done;
    /* per-channel decoders */
    SndMT *mt[2];
    SndXA xa[2];
    const uint8_t *xa_p[2], *xa_end[2];
    SndL3 *l3;
    /* current block */
    uint32_t blk_samples, blk_done;
    float *chbuf; /* per-channel scratch */
    /* decoded chunk (interleaved) */
    float *pcm;
    int pcm_len, pcm_pos;
};

static int src_read(SndStream *s, long at, void *dst, size_t n) {
    if (s->mem) {
        if (at < 0 || (size_t)at + n > s->mem_len) return -1;
        memcpy(dst, s->mem + at, n);
        return 0;
    }
    if (at < 0 || at + (long)n > s->f_len) return -1;
    if (fseek(s->f, s->f_off + at, SEEK_SET) || fread(dst, 1, n, s->f) != n) return -1;
    return 0;
}

static SndStream *open_common(SndStream *s) {
    uint8_t t[8];
    if (src_read(s, 0, t, 8) || memcmp(t, "SCHl", 4)) {
        free(s);
        return NULL;
    }
    uint32_t hl = rd32(t + 4);
    if (hl < 12 || hl > sizeof s->hdrbuf + 8 || src_read(s, 8, s->hdrbuf, hl - 8)) {
        free(s);
        return NULL;
    }
    if (snd_header_parse(s->hdrbuf, hl - 8, &s->h) < 0 || s->h.channels < 1 || s->h.channels > 2) {
        free(s);
        return NULL;
    }
    s->first_block = (long)hl;
    s->pos = s->first_block;
    if (s->h.codec == SND_CODEC_EAL3) {
        /* EALayer3 plays at its MPEG frames' own rate: the movies' extras (*_UL.vp6) have no rate tag (24000 by
         * default) over 48 kHz frames. The first SCDl block's first frame header (marker byte, then version 2 bits,
         * sample rate index 2 bits). */
        static const int SR[4][3] = {
            { 11025, 12000, 8000 }, { 0, 0, 0 }, { 22050, 24000, 16000 }, { 44100, 48000, 32000 }
        };
        long at = s->first_block;
        for (int k = 0; k < 64; k++) {
            uint8_t c[8];
            if (src_read(s, at, c, 8)) break;
            uint32_t sz = rd32(c + 4);
            if (sz < 8 || !memcmp(c, "SCEl", 4)) break;
            if (!memcmp(c, "SCDl", 4)) {
                int ch = s->h.channels;
                uint8_t b[24];
                if (sz < 12 + 4 * (uint32_t)ch + 2 || src_read(s, at + 8, b, 4 + 4 * (size_t)ch)) break;
                uint32_t off = s->h.gstr ? be32(b + 4) : rd32(b + 4);
                uint8_t f[2];
                if (src_read(s, at + 12 + 4 * ch + (long)off, f, 2)) break;
                int ver = f[1] >> 6 & 3, sr = f[1] >> 4 & 3;
                if (sr < 3 && SR[ver][sr] && SR[ver][sr] != s->h.rate) s->h.rate = SR[ver][sr];
                break;
            }
            at += (long)sz;
        }
    }
    s->chbuf = malloc(CHUNK * sizeof(float));
    s->pcm = malloc(CHUNK * sizeof(float) * 2);
    if (s->h.codec == SND_CODEC_EAL3) s->l3 = snd_l3_new(s->h.channels);
    for (int c = 0; c < s->h.channels; c++)
        if (s->h.codec == SND_CODEC_MT10 || s->h.codec == SND_CODEC_MT5) s->mt[c] = calloc(1, sizeof(SndMT));
    return s;
}

SndStream *snd_stream_open_mem(const uint8_t *d, size_t n) {
    SndStream *s = calloc(1, sizeof *s);
    s->mem = d;
    s->mem_len = n;
    return open_common(s);
}

SndStream *snd_stream_open_file(FILE *f, long offset, long len) {
    SndStream *s = calloc(1, sizeof *s);
    s->f = f;
    s->f_off = offset;
    s->f_len = len;
    return open_common(s);
}

const SndHeader *snd_stream_header(const SndStream *s) {
    return &s->h;
}

void snd_stream_rewind(SndStream *s) {
    s->pos = s->first_block;
    s->done = 0;
    s->started = 0;
    s->blk_samples = s->blk_done = 0;
    s->pcm_len = s->pcm_pos = 0;
    if (s->l3) snd_l3_reset(s->l3);
}

void snd_stream_close(SndStream *s) {
    if (!s) return;
    for (int c = 0; c < 2; c++) free(s->mt[c]);
    snd_l3_free(s->l3);
    free(s->blk);
    free(s->chbuf);
    free(s->pcm);
    free(s);
}

/* Loads the next SCDl block and sets up the decoders. Returns 0, or -1 at the end. */
static int next_block(SndStream *s) {
    for (;;) {
        uint8_t t[8];
        if (src_read(s, s->pos, t, 8)) return -1;
        uint32_t sz = rd32(t + 4);
        if (!memcmp(t, "SCEl", 4) || sz < 8) return -1;
        long at = s->pos;
        s->pos += sz;
        if (memcmp(t, "SCDl", 4)) continue; /* SCCl and others */
        if (sz > s->blk_cap) {
            s->blk_cap = sz;
            s->blk = realloc(s->blk, sz);
        }
        if (src_read(s, at, s->blk, sz)) return -1;
        s->blk_len = sz;
        int ch = s->h.channels, nofs = s->h.gstr ? 2 : ch; /* GSTR: two offset slots, one interleaved stream */
        if (s->h.codec == SND_CODEC_EAL3) nofs = ch;
        uint32_t (*rd)(const uint8_t *) = s->h.gstr ? be32 : rd32;
        uint32_t ns = rd(s->blk + 8);
        /* queues each block with bit 31 = "not the first block": decoders keep their state */
        int keep = s->started;
        s->blk_samples = ns & 0x7fffffff;
        s->blk_done = 0;
        size_t base = 12 + 4 * (size_t)nofs;
        if (base > sz) return -1;
        for (int c = 0; c < ch; c++) {
            uint32_t off = rd(s->blk + 12 + 4 * c);
            const uint8_t *p = s->blk + base + off, *end = s->blk + sz;
            if (p > end) p = end;
            if (s->h.codec == SND_CODEC_EAL3) {
                if (c == 0) {
                    if (!keep) snd_l3_reset(s->l3);
                    snd_l3_feed(s->l3, p, (size_t)(end - p), s->blk_samples);
                }
            } else if (s->mt[c]) {
                /* data + 1; the header is parsed in the first block only, later blocks continue */
                snd_mt_continue(s->mt[c], p + 1, end, !keep);
            } else if (s->h.codec == SND_CODEC_EAXA) {
                s->xa_p[c] = p;
                s->xa_end[c] = end;
                if (!keep) s->xa[c].h1 = s->xa[c].h2 = 0;
            }
        }
        s->started = 1;
        return 0;
    }
}

/* Decodes the next chunk of the current block into s->pcm. Returns frames, 0 at the end. */
static int decode_chunk(SndStream *s) {
    int ch = s->h.channels;
    while (s->blk_done >= s->blk_samples) {
        if (next_block(s) < 0) {
            s->done = 1;
            return 0;
        }
    }
    int k = CHUNK;
    if ((uint32_t)k > s->blk_samples - s->blk_done) k = (int)(s->blk_samples - s->blk_done);
    if (s->h.codec == SND_CODEC_EAL3) {
        int got = snd_l3_read(s->l3, s->pcm, k);
        if (got < k) memset(s->pcm + (size_t)got * ch, 0, (size_t)(k - got) * ch * sizeof(float));
    } else {
        for (int c = 0; c < ch; c++) {
            int g = 0;
            if (s->mt[c])
                g = snd_mt_decode(s->mt[c], s->chbuf, k);
            else if (s->h.codec == SND_CODEC_EAXA) {
                g = snd_xa_decode(&s->xa[c], &s->xa_p[c], s->xa_end[c], s->chbuf, (k + 27) / 28 * 28);
                if (g > k) g = k;
            }
            for (int i = g; i < k; i++) s->chbuf[i] = 0;
            for (int i = 0; i < k; i++) s->pcm[(size_t)i * ch + c] = s->chbuf[i];
        }
    }
    s->blk_done += (uint32_t)k;
    s->pcm_len = k;
    s->pcm_pos = 0;
    return k;
}

int snd_stream_read(SndStream *s, float *out, int n) {
    int ch = s->h.channels, done = 0;
    while (done < n) {
        if (s->pcm_pos >= s->pcm_len) {
            if (s->done || decode_chunk(s) <= 0) break;
        }
        int k = s->pcm_len - s->pcm_pos;
        if (k > n - done) k = n - done;
        memcpy(out + (size_t)done * ch, s->pcm + (size_t)s->pcm_pos * ch, (size_t)k * ch * sizeof(float));
        s->pcm_pos += k;
        done += k;
    }
    return done;
}
