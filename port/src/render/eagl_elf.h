/* Data-only ELF32 relocatable objects used by EAGL (models, compartments). Original GERA code. */
#pragma once
#include <stdint.h>

typedef struct {
    uint32_t name, value, size;
    uint8_t info, other;
    uint16_t shndx;
} EaglSym;
typedef struct {
    uint32_t offset, info;
} EaglRel;

typedef struct {
    uint8_t *data; /* malloc'd copy of .data with relocations applied */
    uint32_t size;
    const EaglSym *syms; /* point into the source file: keep it alive while using these */
    uint32_t nsym;
    const char *str;
    const EaglRel *rels;
    uint32_t nrel;
    uint16_t data_index;
    EaglRel *sorted; /* relocations sorted by offset, for eagl_elf_reloc_sym (owned) */
} EaglElf;

/* Resolves an external symbol to an address. NULL or returning 0 leaves the reference as its addend. */
typedef uintptr_t (*EaglResolver)(const char *name, void *user);

int eagl_elf_open(EaglElf *e, const uint8_t *file, uint32_t size, EaglResolver resolve, void *user);
void eagl_elf_close(EaglElf *e);
static inline const char *eagl_sym_name(const EaglElf *e, uint32_t i) {
    return e->str + e->syms[i].name;
}
/* Symbol targeted by the relocation at a .data offset, or -1. Binary search. */
int eagl_elf_reloc_sym(const EaglElf *e, uint32_t offset);
