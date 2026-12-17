#include "render/eagl_elf.h"
#include <stdlib.h>
#include <string.h>
#include "core/bytes.h"

typedef struct {
    uint32_t name, type, flags, addr, offset, size, link, info, align, entsize;
} Shdr;
#define R_MIPS_32   2
#define STT_SECTION 3

static int cmp_rel(const void *a, const void *b) {
    uint32_t x = ((const EaglRel *)a)->offset, y = ((const EaglRel *)b)->offset;
    return x < y ? -1 : x > y;
}

int eagl_elf_open(EaglElf *e, const uint8_t *f, uint32_t fsize, EaglResolver resolve, void *user) {
    memset(e, 0, sizeof(*e));
    if (fsize < 0x34 || memcmp(f,
                               "\x7f"
                               "ELF\x01\x01",
                               6))
        return -1;
    uint32_t shoff = rd32(f + 0x20);
    uint16_t shnum, shstrndx;
    memcpy(&shnum, f + 0x30, 2);
    memcpy(&shstrndx, f + 0x32, 2);
    if (shnum > 16 || shstrndx >= shnum || shoff + (uint64_t)shnum * sizeof(Shdr) > fsize) return -2;
    Shdr sh[16];
    memcpy(sh, f + shoff, shnum * sizeof(Shdr));

    int data = -1, symtab = -1, strtab = -1, rel = -1;
    for (int i = 0; i < shnum; i++) {
        if (sh[i].offset + (uint64_t)sh[i].size > fsize) return -2;
        const char *n = (const char *)f + sh[shstrndx].offset + sh[i].name;
        if (!strcmp(n, ".data"))
            data = i;
        else if (!strcmp(n, ".symtab"))
            symtab = i;
        else if (!strcmp(n, ".strtab"))
            strtab = i;
        else if (!strcmp(n, ".rel.data"))
            rel = i;
    }
    if (data < 0 || symtab < 0 || strtab < 0) return -3;

    e->size = sh[data].size;
    e->data = malloc(e->size ? e->size : 1); /* 8-byte aligned: enough for float and pointer fields */
    if (!e->data) return -4;
    memcpy(e->data, f + sh[data].offset, e->size);
    e->data_index = (uint16_t)data;
    e->syms = (const EaglSym *)(f + sh[symtab].offset);
    e->nsym = sh[symtab].size / sizeof(EaglSym);
    e->str = (const char *)f + sh[strtab].offset;
    e->rels = rel >= 0 ? (const EaglRel *)(f + sh[rel].offset) : NULL;
    e->nrel = rel >= 0 ? sh[rel].size / sizeof(EaglRel) : 0;

    /* R_MIPS_32: word = S + A. S is the .data base for section symbols, base + value for
     * symbols defined in .data, or the resolver's answer for external engine objects. */
    for (uint32_t i = 0; i < e->nrel; i++) {
        uint32_t off = e->rels[i].offset, si = e->rels[i].info >> 8;
        if ((e->rels[i].info & 0xFF) != R_MIPS_32 || si >= e->nsym || off + 4 > e->size) {
            eagl_elf_close(e);
            return -5;
        }
        const EaglSym *s = &e->syms[si];
        uintptr_t S = 0;
        if ((s->info & 0xF) == STT_SECTION)
            S = (uintptr_t)e->data;
        else if (s->shndx == (uint32_t)data)
            S = (uintptr_t)e->data + s->value;
        else if (resolve)
            S = resolve(e->str + s->name, user);
        uint32_t v = (uint32_t)(S + rd32(e->data + off));
        memcpy(e->data + off, &v, 4);
    }

    /* Sorted copy for lookups by offset (compartments have ~17k relocations). */
    e->sorted = malloc((e->nrel ? e->nrel : 1) * sizeof(EaglRel));
    if (!e->sorted) {
        eagl_elf_close(e);
        return -4;
    }
    memcpy(e->sorted, e->rels, e->nrel * sizeof(EaglRel));
    qsort(e->sorted, e->nrel, sizeof(EaglRel), cmp_rel);
    return 0;
}

int eagl_elf_reloc_sym(const EaglElf *e, uint32_t offset) {
    uint32_t lo = 0, hi = e->nrel;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        if (e->sorted[mid].offset < offset)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < e->nrel && e->sorted[lo].offset == offset ? (int)(e->sorted[lo].info >> 8) : -1;
}

void eagl_elf_close(EaglElf *e) {
    free(e->data);
    free(e->sorted);
    memset(e, 0, sizeof(*e));
}
