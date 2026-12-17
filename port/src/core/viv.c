#include "core/viv.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static uint32_t read_be(const uint8_t *p, int n) {
    uint32_t v = 0;
    while (n--) v = (v << 8) | *p++;
    return v;
}

int viv_open(Viv *v, const char *path) {
    memset(v, 0, sizeof(*v));
    v->fp = fopen(path, "rb");
    if (!v->fp) return -1;
    /* (GERA) unbuffered: every read here is a seek and one whole entry, which stdio then reads in one go
     * instead of through its 1 KB buffer (newlib on the Vita: a system call per KB). The same bytes either way. */
    setvbuf(v->fp, NULL, _IONBF, 0);

    uint8_t hdr[16];
    if (fread(hdr, 1, 16, v->fp) != 16) goto fail;

    int c0fb = hdr[0] == 0xC0 && hdr[1] == 0xFB;
    int bigf = !memcmp(hdr, "BIGF", 4) || !memcmp(hdr, "BIG4", 4);
    if (!c0fb && !bigf) goto fail;

    uint32_t hsize = c0fb ? read_be(hdr + 2, 2) : read_be(hdr + 12, 4);
    v->count = c0fb ? read_be(hdr + 4, 2) : read_be(hdr + 8, 4);
    uint32_t start = c0fb ? 6 : 16, field = c0fb ? 3 : 4;

    /* The stored header size can stop short of the final name, so read with slack. */
    uint32_t want = hsize + 1024;
    uint8_t *dir = malloc(want);
    v->entries = calloc(v->count, sizeof(VivEntry));
    if (!dir || !v->entries) {
        free(dir);
        goto fail;
    }
    fseek(v->fp, 0, SEEK_SET);
    hsize = (uint32_t)fread(dir, 1, want, v->fp);
    if (hsize < start) {
        free(dir);
        goto fail;
    }

    uint32_t o = start;
    for (uint32_t i = 0; i < v->count && o + 2 * field < hsize; i++) {
        VivEntry *e = &v->entries[i];
        e->offset = read_be(dir + o, field);
        e->size = read_be(dir + o + field, field);
        o += 2 * field;
        size_t n = strnlen((const char *)dir + o, hsize - o);
        snprintf(e->name, sizeof(e->name), "%.*s", (int)n, (const char *)dir + o);
        o += n + 1;
    }
    free(dir);
    return 0;
fail:
    viv_close(v);
    return -1;
}

const VivEntry *viv_find(const Viv *v, const char *name) {
    for (uint32_t i = 0; i < v->count; i++)
        if (!strcasecmp(v->entries[i].name, name)) return &v->entries[i];
    return NULL;
}

uint8_t *viv_read(const Viv *v, const VivEntry *e) {
    uint8_t *buf = malloc(e->size ? e->size : 1);
    if (!buf) return NULL;
    if (fseek(v->fp, e->offset, SEEK_SET) || fread(buf, 1, e->size, v->fp) != e->size) {
        free(buf);
        return NULL;
    }
    return buf;
}

void viv_close(Viv *v) {
    if (v->fp) fclose(v->fp);
    free(v->entries);
    memset(v, 0, sizeof(*v));
}
