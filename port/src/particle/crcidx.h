/* GERA: a definition table's CRCs sorted for a binary search (the particle definitions a bullet hit looks up; it
 * scanned them). crcidx_find gives what a scan from the start for the first entry of that CRC gives: equal CRCs keep
 * their table order, and the first of them is found. */
#pragma once
#include <stdint.h>
#include <stdlib.h>

typedef struct {
    uint32_t *key; /* the CRCs, ascending */
    int *at;       /* each one's table index (the lowest first among equal CRCs) */
    int n;
} CrcIdx;

typedef struct {
    uint32_t k;
    int i;
} CrcIdxPair;
static inline int crcidx_cmp(const void *a, const void *b) {
    const CrcIdxPair *x = a, *y = b;
    if (x->k != y->k) return x->k < y->k ? -1 : 1;
    return x->i < y->i ? -1 : x->i > y->i; /* (table order among equal CRCs) */
}
/* type(table, i): entry i's CRC. Returns 0 when it couldn't allocate (the index stays empty: crcidx_lookup scans) */
static inline int crcidx_build(CrcIdx *x, const void *table, int n, uint32_t (*type)(const void *, int)) {
    x->key = NULL;
    x->at = NULL;
    x->n = 0;
    if (n <= 0) return 1;
    CrcIdxPair *p = malloc((size_t)n * sizeof *p);
    x->key = malloc((size_t)n * sizeof *x->key);
    x->at = malloc((size_t)n * sizeof *x->at);
    if (!p || !x->key || !x->at) {
        free(p);
        free(x->key);
        free(x->at);
        x->key = NULL;
        x->at = NULL;
        return 0;
    }
    for (int i = 0; i < n; i++) {
        p[i].k = type(table, i);
        p[i].i = i;
    }
    qsort(p, (size_t)n, sizeof *p, crcidx_cmp);
    for (int i = 0; i < n; i++)
        if (!x->n || p[i].k != x->key[x->n - 1]) { /* the first of each CRC */
            x->key[x->n] = p[i].k;
            x->at[x->n] = p[i].i;
            x->n++;
        }
    free(p);
    return 1;
}
static inline void crcidx_free(CrcIdx *x) {
    free(x->key);
    free(x->at);
    x->key = NULL;
    x->at = NULL;
    x->n = 0;
}
/* the table index of the first entry of CRC k, -1 none */
static inline int crcidx_find(const CrcIdx *x, uint32_t k) {
    int lo = 0, hi = x->n - 1;
    while (lo <= hi) {
        int m = (lo + hi) >> 1;
        uint32_t v = x->key[m];
        if (v == k) return x->at[m];
        if (v < k)
            lo = m + 1;
        else
            hi = m - 1;
    }
    return -1;
}
/* crcidx_find, or with no index over the table's n entries (not built yet, or no room) the scan it replaces */
static inline int crcidx_lookup(const CrcIdx *x, const void *table, int n, uint32_t (*type)(const void *, int),
                                uint32_t k) {
    if (x->n || n <= 0) return crcidx_find(x, k);
    for (int i = 0; i < n; i++)
        if (type(table, i) == k) return i;
    return -1;
}
