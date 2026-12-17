/* Level property data (.bpd, lfc class PROPERTYDATA): strings, class schemas and object instances.
 * Original GERA code; layout per the engine's reader. */
#pragma once
#include <stdint.h>
#include <string.h>

typedef struct {
    const char *name, *cls;
    const uint8_t *rec; /* record: {name, class, size, rotation 3x3, position 3, fields from +0x3c} */
    uint32_t size;
    float rot[9], pos[3];
} BpdObject;

typedef struct {
    uint8_t *file; /* owned */
    uint32_t size;
    const char **strs; /* malloc'd array into file */
    uint32_t nstr;
    const uint8_t **cls; /* class schema records */
    uint32_t ncls;
    BpdObject *obj;
    uint32_t nobj;
    /* lookup tables built by bpd_load: per distinct object name its first instance, per distinct class name
     * its first schema (open addressing, 1 + index; 0 empty). The answers are the linear scans'. */
    uint32_t *oh, ohm; /* object names: mask = size - 1 */
    uint32_t *ch, chm; /* class names */
} Bpd;

uint32_t eagl_crc32(const char *s); /* the engine's name hash (standard CRC-32) */
/* eagl_crc32 that also takes NULL, as 0 (the same as ""): how callers that may lack a name use it */
static inline uint32_t eagl_crc32_or0(const char *s) {
    return s ? eagl_crc32(s) : 0;
}
int bpd_load(Bpd *b, uint8_t *file, uint32_t size); /* takes ownership of file */
void bpd_free(Bpd *b);
const BpdObject *bpd_find(const Bpd *b, const char *cls, const char *name_suffix);
/* The first instance with this exact name, or NULL (as a scan of obj[] in order). */
const BpdObject *bpd_by_name(const Bpd *b, const char *name);
/* Field of an instance by name (searching its class and parents). Returns a pointer to the 4-byte value or NULL. */
const void *bpd_field(const Bpd *b, const BpdObject *o, const char *field);
/* the same with the field's type (2 string, 4 float, 5 bool, 6 list {count, items} by file offset, ...) */
const void *bpd_field_typed(const Bpd *b, const BpdObject *o, const char *field, uint32_t *type);

/* A field's value read as a 32-bit int / float, or dflt when the object has no such field (the engine's readers,
 * e.g. ints and floats, give 0 for a missing field). */
static inline int32_t bpd_get_int(const Bpd *b, const BpdObject *o, const char *field, int32_t dflt) {
    const void *p = bpd_field(b, o, field);
    int32_t v;
    if (!p) return dflt;
    memcpy(&v, p, 4);
    return v;
}
static inline float bpd_get_float(const Bpd *b, const BpdObject *o, const char *field, float dflt) {
    const void *p = bpd_field(b, o, field);
    float v;
    if (!p) return dflt;
    memcpy(&v, p, 4);
    return v;
}
/* A string field (an index into strs), or "" when it is missing or out of range. */
static inline const char *bpd_get_str(const Bpd *b, const BpdObject *o, const char *field) {
    const void *p = bpd_field(b, o, field);
    uint32_t si;
    if (!p) return "";
    memcpy(&si, p, 4);
    return si < b->nstr ? b->strs[si] : "";
}
/* The CRC of a string field (the engine keeps names as CRCs), 0 when it is missing or empty. */
static inline uint32_t bpd_get_crc(const Bpd *b, const BpdObject *o, const char *field) {
    const char *s = bpd_get_str(b, o, field);
    return s[0] ? eagl_crc32(s) : 0;
}
