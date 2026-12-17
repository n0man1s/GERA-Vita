#include "core/eagl_bpd.h"
#include <stdlib.h>
#include <string.h>
#include "core/bytes.h"

/* table-driven: the same values as the bitwise loop (c = c & 1 ? (c >> 1) ^ 0xEDB88320 : c >> 1, 8 times a
 * byte), 8 times fewer steps */
static const uint32_t CRCT[256] = {
    0x00000000u, 0x77073096u, 0xee0e612cu, 0x990951bau, 0x076dc419u, 0x706af48fu, 0xe963a535u, 0x9e6495a3u, 0x0edb8832u,
    0x79dcb8a4u, 0xe0d5e91eu, 0x97d2d988u, 0x09b64c2bu, 0x7eb17cbdu, 0xe7b82d07u, 0x90bf1d91u, 0x1db71064u, 0x6ab020f2u,
    0xf3b97148u, 0x84be41deu, 0x1adad47du, 0x6ddde4ebu, 0xf4d4b551u, 0x83d385c7u, 0x136c9856u, 0x646ba8c0u, 0xfd62f97au,
    0x8a65c9ecu, 0x14015c4fu, 0x63066cd9u, 0xfa0f3d63u, 0x8d080df5u, 0x3b6e20c8u, 0x4c69105eu, 0xd56041e4u, 0xa2677172u,
    0x3c03e4d1u, 0x4b04d447u, 0xd20d85fdu, 0xa50ab56bu, 0x35b5a8fau, 0x42b2986cu, 0xdbbbc9d6u, 0xacbcf940u, 0x32d86ce3u,
    0x45df5c75u, 0xdcd60dcfu, 0xabd13d59u, 0x26d930acu, 0x51de003au, 0xc8d75180u, 0xbfd06116u, 0x21b4f4b5u, 0x56b3c423u,
    0xcfba9599u, 0xb8bda50fu, 0x2802b89eu, 0x5f058808u, 0xc60cd9b2u, 0xb10be924u, 0x2f6f7c87u, 0x58684c11u, 0xc1611dabu,
    0xb6662d3du, 0x76dc4190u, 0x01db7106u, 0x98d220bcu, 0xefd5102au, 0x71b18589u, 0x06b6b51fu, 0x9fbfe4a5u, 0xe8b8d433u,
    0x7807c9a2u, 0x0f00f934u, 0x9609a88eu, 0xe10e9818u, 0x7f6a0dbbu, 0x086d3d2du, 0x91646c97u, 0xe6635c01u, 0x6b6b51f4u,
    0x1c6c6162u, 0x856530d8u, 0xf262004eu, 0x6c0695edu, 0x1b01a57bu, 0x8208f4c1u, 0xf50fc457u, 0x65b0d9c6u, 0x12b7e950u,
    0x8bbeb8eau, 0xfcb9887cu, 0x62dd1ddfu, 0x15da2d49u, 0x8cd37cf3u, 0xfbd44c65u, 0x4db26158u, 0x3ab551ceu, 0xa3bc0074u,
    0xd4bb30e2u, 0x4adfa541u, 0x3dd895d7u, 0xa4d1c46du, 0xd3d6f4fbu, 0x4369e96au, 0x346ed9fcu, 0xad678846u, 0xda60b8d0u,
    0x44042d73u, 0x33031de5u, 0xaa0a4c5fu, 0xdd0d7cc9u, 0x5005713cu, 0x270241aau, 0xbe0b1010u, 0xc90c2086u, 0x5768b525u,
    0x206f85b3u, 0xb966d409u, 0xce61e49fu, 0x5edef90eu, 0x29d9c998u, 0xb0d09822u, 0xc7d7a8b4u, 0x59b33d17u, 0x2eb40d81u,
    0xb7bd5c3bu, 0xc0ba6cadu, 0xedb88320u, 0x9abfb3b6u, 0x03b6e20cu, 0x74b1d29au, 0xead54739u, 0x9dd277afu, 0x04db2615u,
    0x73dc1683u, 0xe3630b12u, 0x94643b84u, 0x0d6d6a3eu, 0x7a6a5aa8u, 0xe40ecf0bu, 0x9309ff9du, 0x0a00ae27u, 0x7d079eb1u,
    0xf00f9344u, 0x8708a3d2u, 0x1e01f268u, 0x6906c2feu, 0xf762575du, 0x806567cbu, 0x196c3671u, 0x6e6b06e7u, 0xfed41b76u,
    0x89d32be0u, 0x10da7a5au, 0x67dd4accu, 0xf9b9df6fu, 0x8ebeeff9u, 0x17b7be43u, 0x60b08ed5u, 0xd6d6a3e8u, 0xa1d1937eu,
    0x38d8c2c4u, 0x4fdff252u, 0xd1bb67f1u, 0xa6bc5767u, 0x3fb506ddu, 0x48b2364bu, 0xd80d2bdau, 0xaf0a1b4cu, 0x36034af6u,
    0x41047a60u, 0xdf60efc3u, 0xa867df55u, 0x316e8eefu, 0x4669be79u, 0xcb61b38cu, 0xbc66831au, 0x256fd2a0u, 0x5268e236u,
    0xcc0c7795u, 0xbb0b4703u, 0x220216b9u, 0x5505262fu, 0xc5ba3bbeu, 0xb2bd0b28u, 0x2bb45a92u, 0x5cb36a04u, 0xc2d7ffa7u,
    0xb5d0cf31u, 0x2cd99e8bu, 0x5bdeae1du, 0x9b64c2b0u, 0xec63f226u, 0x756aa39cu, 0x026d930au, 0x9c0906a9u, 0xeb0e363fu,
    0x72076785u, 0x05005713u, 0x95bf4a82u, 0xe2b87a14u, 0x7bb12baeu, 0x0cb61b38u, 0x92d28e9bu, 0xe5d5be0du, 0x7cdcefb7u,
    0x0bdbdf21u, 0x86d3d2d4u, 0xf1d4e242u, 0x68ddb3f8u, 0x1fda836eu, 0x81be16cdu, 0xf6b9265bu, 0x6fb077e1u, 0x18b74777u,
    0x88085ae6u, 0xff0f6a70u, 0x66063bcau, 0x11010b5cu, 0x8f659effu, 0xf862ae69u, 0x616bffd3u, 0x166ccf45u, 0xa00ae278u,
    0xd70dd2eeu, 0x4e048354u, 0x3903b3c2u, 0xa7672661u, 0xd06016f7u, 0x4969474du, 0x3e6e77dbu, 0xaed16a4au, 0xd9d65adcu,
    0x40df0b66u, 0x37d83bf0u, 0xa9bcae53u, 0xdebb9ec5u, 0x47b2cf7fu, 0x30b5ffe9u, 0xbdbdf21cu, 0xcabac28au, 0x53b39330u,
    0x24b4a3a6u, 0xbad03605u, 0xcdd70693u, 0x54de5729u, 0x23d967bfu, 0xb3667a2eu, 0xc4614ab8u, 0x5d681b02u, 0x2a6f2b94u,
    0xb40bbe37u, 0xc30c8ea1u, 0x5a05df1bu, 0x2d02ef8du,
};
uint32_t eagl_crc32(const char *s) {
    uint32_t c = ~0u;
    while (*s) c = CRCT[(c ^ (uint8_t)*s++) & 0xff] ^ (c >> 8);
    return ~c;
}

/* the lookup tables' string hash (FNV-1a) and probe */
static uint32_t shash(const char *s) {
    uint32_t h = 2166136261u;
    while (*s) {
        h ^= (uint8_t)*s++;
        h *= 16777619u;
    }
    return h;
}
static uint32_t *table_new(uint32_t n, uint32_t *mask) {
    uint32_t sz = 16;
    while (sz < 2 * n) sz <<= 1;
    *mask = sz - 1;
    return calloc(sz, sizeof(uint32_t));
}
/* insert index i under name s unless an earlier index with the same name is there (first one wins, as the scans) */
static void table_add(uint32_t *t, uint32_t mask, const char *s, uint32_t i, const char *(*name)(const Bpd *, uint32_t),
                      const Bpd *b) {
    for (uint32_t p = shash(s) & mask;; p = (p + 1) & mask) {
        if (!t[p]) {
            t[p] = i + 1;
            return;
        }
        if (!strcmp(name(b, t[p] - 1), s)) return;
    }
}
static int table_get(const uint32_t *t, uint32_t mask, const char *s, const char *(*name)(const Bpd *, uint32_t),
                     const Bpd *b) {
    for (uint32_t p = shash(s) & mask;; p = (p + 1) & mask) {
        if (!t[p]) return -1;
        if (!strcmp(name(b, t[p] - 1), s)) return (int)(t[p] - 1);
    }
}
static const char *obj_name(const Bpd *b, uint32_t i) {
    return b->obj[i].name;
}
static const char *cls_name(const Bpd *b, uint32_t i) {
    uint32_t s;
    memcpy(&s, b->cls[i], 4);
    return s < b->nstr ? b->strs[s] : "";
}

int bpd_load(Bpd *b, uint8_t *f, uint32_t size) {
    memset(b, 0, sizeof(*b));
    b->file = f;
    b->size = size;
    if (size < 0x60 || rd32(f) != 0x10) return -1;
    uint32_t st = rd32(f + 0x54); /* string table: {count, offsets from table start} */
    if (st + 4 > size) return -2;
    b->nstr = rd32(f + st);
    if ((uint64_t)st + 4 + 4ull * b->nstr > size) return -2;
    b->strs = malloc(b->nstr * sizeof(char *));
    for (uint32_t i = 0; i < b->nstr; i++) {
        uint32_t o = st + rd32(f + st + 4 + 4 * i);
        if (o >= size) return -2;
        b->strs[i] = (const char *)(f + o);
    }
#define STR(i) ((i) < b->nstr ? b->strs[i] : "")
    uint32_t co = rd32(f + 0x40), cn = rd32(f + 0x44); /* class schemas: {name, size, parent, nfields, fields} */
    b->cls = malloc(cn * sizeof(uint8_t *));
    for (uint32_t i = 0; i < cn; i++) {
        if (co + 16 > size) return -3;
        b->cls[b->ncls++] = f + co;
        uint32_t s = rd32(f + co + 4);
        if (!s) return -3;
        co += s;
    }
    uint32_t oo = rd32(f + 0x48), on = rd32(f + 0x4c); /* instances */
    b->obj = calloc(on, sizeof(BpdObject));
    for (uint32_t i = 0; i < on; i++) {
        if (oo + 0x3c > size) return -4;
        BpdObject *o = &b->obj[b->nobj++];
        o->name = STR(rd32(f + oo));
        o->cls = STR(rd32(f + oo + 4));
        o->size = rd32(f + oo + 8);
        o->rec = f + oo;
        memcpy(o->rot, f + oo + 12, 36);
        memcpy(o->pos, f + oo + 48, 12);
        if (!o->size) return -4;
        oo += o->size;
    }
    /* the lookup tables (without them, bpd_by_name / bpd_field scan as before) */
    if ((b->oh = table_new(b->nobj, &b->ohm)) != NULL)
        for (uint32_t i = 0; i < b->nobj; i++) table_add(b->oh, b->ohm, b->obj[i].name, i, obj_name, b);
    if ((b->ch = table_new(b->ncls, &b->chm)) != NULL)
        for (uint32_t i = 0; i < b->ncls; i++) table_add(b->ch, b->chm, cls_name(b, i), i, cls_name, b);
    return 0;
}

void bpd_free(Bpd *b) {
    free(b->oh);
    free(b->ch);
    free(b->strs);
    free(b->cls);
    free(b->obj);
    free(b->file);
    memset(b, 0, sizeof(*b));
}

const BpdObject *bpd_by_name(const Bpd *b, const char *name) {
    if (!name) return NULL;
    if (b->oh) {
        int i = table_get(b->oh, b->ohm, name, obj_name, b);
        return i < 0 ? NULL : &b->obj[i];
    }
    for (uint32_t i = 0; i < b->nobj; i++)
        if (!strcmp(b->obj[i].name, name)) return &b->obj[i];
    return NULL;
}

const BpdObject *bpd_find(const Bpd *b, const char *cls, const char *suffix) {
    size_t ls = suffix ? strlen(suffix) : 0;
    for (uint32_t i = 0; i < b->nobj; i++) {
        const BpdObject *o = &b->obj[i];
        size_t ln = strlen(o->name);
        if (cls && strcmp(o->cls, cls)) continue;
        if (suffix && (ln < ls || strcmp(o->name + ln - ls, suffix))) continue;
        return o;
    }
    return NULL;
}

const void *bpd_field(const Bpd *b, const BpdObject *o, const char *field) {
    return bpd_field_typed(b, o, field, NULL);
}

const void *bpd_field_typed(const Bpd *b, const BpdObject *o, const char *field, uint32_t *type) {
    uint32_t h = eagl_crc32(field);
    const char *cls = o->cls;
    for (int depth = 0; cls && *cls && depth < 64; depth++) {
        const uint8_t *c = NULL;
        if (b->ch) {
            int i = table_get(b->ch, b->chm, cls, cls_name, b);
            if (i >= 0) c = b->cls[i];
        } else
            for (uint32_t i = 0; i < b->ncls; i++)
                if (!strcmp(STR(rd32(b->cls[i])), cls)) {
                    c = b->cls[i];
                    break;
                }
        if (!c) return NULL;
        uint32_t nf = rd32(c + 12);
        for (uint32_t k = 0; k < nf; k++) /* fields: {name crc, type, offset} */
            if (rd32(c + 16 + 12 * k) == h) {
                uint32_t off = rd32(c + 16 + 12 * k + 8);
                if (0x3c + off + 4 > o->size) return NULL;
                if (type) *type = rd32(c + 16 + 12 * k + 4);
                return o->rec + 0x3c + off;
            }
        cls = STR(rd32(c + 8));
    }
    return NULL;
}
