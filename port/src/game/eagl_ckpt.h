/* The checkpoint (save point) game state: SCoreGameSettings +0x511c (0xcb4 bytes, the "game state"), its bitstream
 * and CGameSettings' copy (+0xa0).
 *
 * The original keeps the state in memory only: a death restarts the level in place and restores the copy
 * . GERA extension: every checkpoint save is
 * also written to the memory card next to the profile (ux0:data/GERA/SAVE/<name>/CKPT), a death reloads it from
 * there, and a boot with a checkpoint for the built level continues at it. The profile's DATA file keeps the
 * original's 0x1040-byte format. Original GERA code. */
#pragma once
#include <stdint.h>

#define CK_STATE_SIZE  0xcb4 /* 0x32d dwords */
#define CK_STREAM_SIZE 0xa00 /* the bitstream's buffer (clears 0x280 dwords;: < 0xa00) */

/* the state's fields (offsets from the state, = SCoreGameSettings +0x511c + offset) */
enum {
    /* u32: byte 0 the mission, byte 1 the level, bit 16 the level ended with
     * success, bits 17..24, bit 26 the carry-over is valid */
    CK_FLAGS = 0x000,
    CK_SAVEPOINT = 0x004, /* u8: 0 none */
    CK_AMB = 0x008,       /* u32 the ambient track */
    CK_BANK = 0x00c,      /* u32 the async bank (at the restart) */
    CK_MUSIC = 0x010,     /* i32 the last music event */
    CK_AMBVOL = 0x014,    /* u32 the ambient volume */
    CK_WEAPONS = 0x018,   /* 4 x {type, clip, ammo}: 0 right, 1 left, 2 holstered, 3 grenade */
    CK_STATS = 0x048,     /* 0x1d8: the level-start stats */
    CK_PLAYERS = 0x220,   /* 4 x {health, armour, eye} floats */
    CK_EYEBITS = 0x250,   /* u32 */
    CK_CPT = 0x258,       /* 4 x i32 the resident / requested compartments */
    CK_CPT_DONE = 0x268,  /* 4 x u8: 1 resident, 0 only requested */
    CK_CPT_NAME = 0x26c,  /* char[0x40] the last request's sender */
    CK_STREAM = 0x2ac,    /* the bitstream, CK_STREAM_SIZE bytes */
};

typedef struct EaglCkpt_ {
    uint8_t st[CK_STATE_SIZE];   /* the live state (SCoreGameSettings +0x511c) */
    uint8_t copy[CK_STATE_SIZE]; /* CGameSettings +0xa0: the last checkpoint (copy; the original restores it) */
    int mode;                    /* CGameSettings +0x98: 0 none, 1 writing, 2 reading (3: writing too, unused) */
    uint8_t pending, pending2;   /* +0x9c: a SavePoint was entered */
    /* the bitstream's cursors (.. : the write side byte / bits left, the read side) */
    uint32_t wbyte, rbyte;
    uint8_t wbits, rbits;
    uint8_t *wbuf, *rbuf;
} EaglCkpt;

/* ---- the state's accessors */
uint32_t eagl_ckpt_u32(const EaglCkpt *c, int off);
void eagl_ckpt_set_u32(EaglCkpt *c, int off, uint32_t v);
float eagl_ckpt_f(const EaglCkpt *c, int off);
void eagl_ckpt_set_f(EaglCkpt *c, int off, float v);
int eagl_ckpt_savepoint(const EaglCkpt *c);
void eagl_ckpt_set_savepoint(EaglCkpt *c, int id);

/* ---- the bitstream (begin writing: the buffer cleared; begin reading; end) */
void eagl_bits_wbegin(EaglCkpt *c, uint8_t *buf);
void eagl_bits_rbegin(EaglCkpt *c, uint8_t *buf);
/* LSB first; 0 (nothing) when it does not fit */
int eagl_bits_write(EaglCkpt *c, uint32_t v, uint32_t n);
/* sign-extended for 1 < n < 32; 0 past the end */
uint32_t eagl_bits_read(EaglCkpt *c, uint32_t n);
uint32_t eagl_bits_used(const EaglCkpt *c); /* the bytes written */

/* ---- CGameSettings' serializers (the mode picks write or read): every object's 0x207 handler uses these */
int eagl_ckpt_reading(const EaglCkpt *c);              /* mode 2 */
int eagl_ckpt_writing(const EaglCkpt *c);              /* mode 1 */
void eagl_ckpt_int(EaglCkpt *c, int32_t *v, int bits);
void eagl_ckpt_u8(EaglCkpt *c, uint8_t *v);            /* 9 bits */
void eagl_ckpt_bool(EaglCkpt *c, uint8_t *v);
void eagl_ckpt_word(EaglCkpt *c, uint32_t *v);         /* 32 bits */
void eagl_ckpt_float(EaglCkpt *c, float *v);           /* on a float's bits */
void eagl_ckpt_quat(EaglCkpt *c, float q[4]);          /* [1], [2], [3], then [0] */
/* one bit "as ref", else a bit per float */
void eagl_ckpt_matrix(EaglCkpt *c, const float ref[16], float m[16]);

/* ---- the copies and the level's fresh state (part the GERA port uses) */
void eagl_ckpt_keep(EaglCkpt *c);                          /* state -> copy */
void eagl_ckpt_take(EaglCkpt *c);                          /* copy -> state */
void eagl_ckpt_clear(EaglCkpt *c, int mission, int level); /* the state of a level never saved */

/* ---- GERA: the memory-card file (ux0:data/GERA/SAVE/<name>/CKPT). Header "GRCK", version, the level ("1/1_3"),
 * the CRC-32 (the profile's) of the copy; then the copy. 0 written / read; read: -1 missing, -2 size,
 * -3 magic / version / CRC, -4 another level. */
int eagl_ckpt_file_write(const EaglCkpt *c, const char *path, const char *level);
int eagl_ckpt_file_read(EaglCkpt *c, const char *path, const char *level);
