/* The checkpoint game state and its bitstream (eagl_ckpt.h). Original GERA code. */
#include "game/eagl_ckpt.h"
#include "game/eagl_stats.h"
#include "game/eagl_profile.h"
#include <stdio.h>
#include <string.h>

uint32_t eagl_ckpt_u32(const EaglCkpt *c, int off) {
    uint32_t v;
    memcpy(&v, c->st + off, 4);
    return v;
}
void eagl_ckpt_set_u32(EaglCkpt *c, int off, uint32_t v) {
    memcpy(c->st + off, &v, 4);
}
float eagl_ckpt_f(const EaglCkpt *c, int off) {
    float v;
    memcpy(&v, c->st + off, 4);
    return v;
}
void eagl_ckpt_set_f(EaglCkpt *c, int off, float v) {
    memcpy(c->st + off, &v, 4);
}
int eagl_ckpt_savepoint(const EaglCkpt *c) {
    return c->st[CK_SAVEPOINT];
}
void eagl_ckpt_set_savepoint(EaglCkpt *c, int id) {
    c->st[CK_SAVEPOINT] = (uint8_t)id;
}

/* ---------------------------------------------------------------- the bitstream */
void eagl_bits_wbegin(EaglCkpt *c, uint8_t *buf) { /* 0x280 dwords cleared, byte 0, 8 bits left */
    c->wbuf = buf;
    memset(buf, 0, CK_STREAM_SIZE);
    c->wbyte = 0;
    c->wbits = 8;
}
void eagl_bits_rbegin(EaglCkpt *c, uint8_t *buf) {
    c->rbuf = buf;
    c->rbyte = 0;
    c->rbits = 8;
}
/* the room left is (0x9ff - byte) x 8 + bits left (none from byte 0xa00 on); a value that does not fit is not
 * written at all. Bit k of the value goes to bit (8 - bits left) of the current byte; a byte filled moves on and clears
 * the next one (at the very end that is the byte after the buffer: the state's spare bytes, as in the original). */
int eagl_bits_write(EaglCkpt *c, uint32_t v, uint32_t n) {
    uint32_t room = c->wbyte < CK_STREAM_SIZE ? (uint32_t)c->wbits + (CK_STREAM_SIZE - 1 - c->wbyte) * 8u : 0;
    if (n > room) return 0;
    for (; n; n--) {
        if (v & 1) c->wbuf[c->wbyte] |= (uint8_t)(1u << (8 - c->wbits));
        v >>= 1;
        if (--c->wbits == 0) {
            c->wbyte++;
            c->wbits = 8;
            c->wbuf[c->wbyte] = 0;
        }
    }
    return 1;
}
/* the same room test (0 when it does not fit, nothing consumed); bits LSB first; 1 < n < 32 sign-extends */
uint32_t eagl_bits_read(EaglCkpt *c, uint32_t n) {
    uint32_t room = c->rbyte < CK_STREAM_SIZE ? (uint32_t)c->rbits + (CK_STREAM_SIZE - 1 - c->rbyte) * 8u : 0;
    if (n > room) return 0;
    uint32_t v = 0;
    for (uint32_t k = 0; k < n; k++) {
        if (c->rbuf[c->rbyte] & (1u << (8 - c->rbits))) v |= 1u << k;
        if (--c->rbits == 0) {
            c->rbyte++;
            c->rbits = 8;
        }
    }
    if (n > 1 && n < 32 && (v & (1u << (n - 1)))) v |= 0xFFFFFFFFu << n;
    return v;
}
uint32_t eagl_bits_used(const EaglCkpt *c) {
    return c->wbyte + (c->wbits < 8);
}

/* ---------------------------------------------------------------- the serializers */
int eagl_ckpt_reading(const EaglCkpt *c) {
    return c->mode == 2;
}
int eagl_ckpt_writing(const EaglCkpt *c) {
    return c->mode == 1;
}
static int writes_bits(const EaglCkpt *c) {
    return c->mode == 1 || c->mode == 3;
}
void eagl_ckpt_int(EaglCkpt *c, int32_t *v, int bits) { /* (the same code twice) */
    if (writes_bits(c))
        eagl_bits_write(c, (uint32_t)*v, (uint32_t)bits);
    else if (c->mode == 2)
        *v = (int32_t)eagl_bits_read(c, (uint32_t)bits);
}
void eagl_ckpt_u8(EaglCkpt *c, uint8_t *v) {
    if (writes_bits(c))
        eagl_bits_write(c, *v, 9);
    else if (c->mode == 2)
        *v = (uint8_t)eagl_bits_read(c, 9);
}
void eagl_ckpt_bool(EaglCkpt *c, uint8_t *v) {
    if (writes_bits(c))
        eagl_bits_write(c, *v, 1);
    else if (c->mode == 2)
        *v = eagl_bits_read(c, 1) != 0;
}
void eagl_ckpt_word(EaglCkpt *c, uint32_t *v) {
    if (writes_bits(c))
        eagl_bits_write(c, *v, 32);
    else if (c->mode == 2)
        *v = eagl_bits_read(c, 32);
}
void eagl_ckpt_float(EaglCkpt *c, float *v) {
    uint32_t u;
    memcpy(&u, v, 4);
    eagl_ckpt_word(c, &u);
    memcpy(v, &u, 4);
}
void eagl_ckpt_quat(EaglCkpt *c, float q[4]) { /* +4, +8, +0xc, then +0 */
    eagl_ckpt_float(c, &q[1]);
    eagl_ckpt_float(c, &q[2]);
    eagl_ckpt_float(c, &q[3]);
    eagl_ckpt_float(c, &q[0]);
}
/* writing, one bit "every float as ref"; then (not that) per float a bit "changed" and the float. Mode 3
 * writes the bits as 1 (all) / 0 (per float) without comparing. */
void eagl_ckpt_matrix(EaglCkpt *c, const float ref[16], float m[16]) {
    int same = 1;
    if (c->mode == 1) {
        for (int k = 0; k < 16; k++)
            if (ref[k] != m[k]) {
                same = 0;
                break;
            }
    } else if (c->mode == 2)
        same = eagl_bits_read(c, 1) != 0;
    else if (c->mode != 3)
        return;
    if (c->mode == 1 || c->mode == 3) eagl_bits_write(c, (uint32_t)same, 1);
    if (same) return;
    for (int k = 0; k < 16; k++) {
        int ch = 0;
        if (c->mode == 1) {
            ch = ref[k] != m[k];
            eagl_bits_write(c, (uint32_t)ch, 1);
        } else if (c->mode == 3)
            eagl_bits_write(c, 0, 1);
        else
            ch = eagl_bits_read(c, 1) != 0;
        if (ch) eagl_ckpt_float(c, &m[k]);
    }
}

/* ---------------------------------------------------------------- the copies */
void eagl_ckpt_keep(EaglCkpt *c) {
    memcpy(c->copy, c->st, CK_STATE_SIZE);
} /* tail: +0x511c -> +0xa0 */
void eagl_ckpt_take(EaglCkpt *c) {
    memcpy(c->st, c->copy, CK_STATE_SIZE);
}
/* a level with no checkpoint: the mission and level in the flags, no save point, the compartments 0 / 1 / 2 / 3
 * (a one-compartment level keeps them; GERA's stream requests chunk 0 itself), no music event, an empty
 * stream. The copy follows (at the level's start). */
void eagl_ckpt_clear(EaglCkpt *c, int mission, int level) {
    memset(c->st, 0, CK_STATE_SIZE);
    eagl_ckpt_set_u32(c, CK_FLAGS, (uint32_t)(mission & 0xff) | (uint32_t)(level & 0xff) << 8);
    for (int i = 0; i < 4; i++) eagl_ckpt_set_u32(c, CK_CPT + 4 * i, (uint32_t)i);
    eagl_ckpt_set_u32(c, CK_MUSIC, 0xFFFFFFFFu);
    eagl_stats_block_clear(c->st + CK_STATS); /* (the weapon keys) */
    c->mode = 0;
    c->pending = c->pending2 = 0;
    eagl_ckpt_keep(c);
}

/* ---------------------------------------------------------------- GERA: the memory-card file */
#define CK_MAGIC   0x4b435247u /* "GRCK" */
#define CK_VERSION 1u
typedef struct {
    uint32_t magic, version, size, crc;
    char level[16];
} CkHeader;
int eagl_ckpt_file_write(const EaglCkpt *c, const char *path, const char *level) {
    CkHeader h;
    memset(&h, 0, sizeof h);
    h.magic = CK_MAGIC;
    h.version = CK_VERSION;
    h.size = CK_STATE_SIZE;
    snprintf(h.level, sizeof h.level, "%s", level);
    h.crc = eagl_profile_crc(c->copy, CK_STATE_SIZE);
    char tmp[256];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return -1;
    int ok = fwrite(&h, sizeof h, 1, f) == 1 && fwrite(c->copy, CK_STATE_SIZE, 1, f) == 1;
    if (fclose(f)) ok = 0;
    if (!ok) {
        remove(tmp);
        return -1;
    }
    remove(path); /* (sceIoRename does not replace) */
    return rename(tmp, path) ? -1 : 0;
}
int eagl_ckpt_file_read(EaglCkpt *c, const char *path, const char *level) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    CkHeader h;
    static uint8_t b[CK_STATE_SIZE];
    int ok = fread(&h, sizeof h, 1, f) == 1 && fread(b, CK_STATE_SIZE, 1, f) == 1;
    fclose(f);
    if (!ok) return -2;
    if (h.magic != CK_MAGIC || h.version != CK_VERSION || h.size != CK_STATE_SIZE ||
        h.crc != eagl_profile_crc(b, CK_STATE_SIZE))
        return -3;
    if (strncmp(h.level, level, sizeof h.level)) return -4;
    memcpy(c->copy, b, CK_STATE_SIZE);
    return 0;
}
