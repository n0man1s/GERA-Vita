/* Reader for EA .viv archives (BIGF and C0FB variants). Original GERA code. */
#pragma once
#include <stdint.h>
#include <stdio.h>

typedef struct {
    char name[128];
    uint32_t offset;
    uint32_t size;
} VivEntry;

typedef struct {
    FILE *fp;
    uint32_t count;
    VivEntry *entries;
} Viv;

int viv_open(Viv *v, const char *path); /* 0 on success */
const VivEntry *viv_find(const Viv *v, const char *name);
/* Reads an entry into a new malloc'd buffer (caller frees). NULL on failure. */
uint8_t *viv_read(const Viv *v, const VivEntry *e);
void viv_close(Viv *v);
