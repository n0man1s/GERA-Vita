/* Reads of fields from the game's files and memory images, at any alignment. The files are little-endian, like the
 * Xbox and the Vita, so the little-endian reads are plain loads; be32 reads the big-endian fields (APT movies, MOPP
 * code, some sound headers). Shared by every reader so each file format doesn't carry its own copy. */
#pragma once
#include <stdint.h>
#include <string.h>

static inline uint32_t rd32(const uint8_t *p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}
static inline uint16_t rd16(const uint8_t *p) {
    uint16_t v;
    memcpy(&v, p, 2);
    return v;
}
static inline int16_t rd16s(const uint8_t *p) {
    int16_t v;
    memcpy(&v, p, 2);
    return v;
}
static inline float read_float(const uint8_t *p) {
    float v;
    memcpy(&v, p, 4);
    return v;
}
static inline float bits_float(uint32_t v) {
    float f;
    memcpy(&f, &v, 4);
    return f;
}
static inline uint32_t be32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
