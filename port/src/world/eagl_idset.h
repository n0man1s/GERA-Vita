/* An unordered set of ids: the proximity volumes' "who is inside" lists (the proximity manager's membership),
 * kept by the doors (eagl_obj.c) and the triggers (eagl_script.c). Add appends, remove moves the last entry into the
 * freed slot, so the order is the order the callers' passes leave. Original GERA code. */
#pragma once
#include <stdint.h>
#include <stdlib.h>

/* Name: the set type; fn: its functions' prefix; T: the id type */
#define EAGL_IDSET_DEFINE(Name, fn, T)                                                                                 \
    typedef struct {                                                                                                   \
        T *v;                                                                                                          \
        int n, cap;                                                                                                    \
    } Name;                                                                                                            \
    /* the id's slot, or -1 */                                                                                         \
    static inline int fn##_find(const Name *s, T id) {                                                                 \
        for (int k = 0; k < s->n; k++)                                                                                 \
            if (s->v[k] == id) return k;                                                                               \
        return -1;                                                                                                     \
    }                                                                                                                  \
    /* appends id (the caller has checked it is not in the set); 0 when the set could not grow */                      \
    static inline int fn##_add(Name *s, T id) {                                                                        \
        if (s->n == s->cap) {                                                                                          \
            int c = s->cap ? s->cap * 2 : 8;                                                                           \
            T *a = realloc(s->v, c * sizeof(T));                                                                       \
            if (!a) return 0;                                                                                          \
            s->v = a;                                                                                                  \
            s->cap = c;                                                                                                \
        }                                                                                                              \
        s->v[s->n++] = id;                                                                                             \
        return 1;                                                                                                      \
    }                                                                                                                  \
    /* drops slot k: the last id takes its place */                                                                    \
    static inline void fn##_remove_at(Name *s, int k) {                                                                \
        s->v[k] = s->v[--s->n];                                                                                        \
    }                                                                                                                  \
    static inline void fn##_free(Name *s) {                                                                            \
        free(s->v);                                                                                                    \
        s->v = NULL;                                                                                                   \
        s->n = s->cap = 0;                                                                                             \
    }

EAGL_IDSET_DEFINE(EaglPtrSet, eagl_ptrset, const void *) /* characters, by their .bpd instance */
EAGL_IDSET_DEFINE(EaglKeySet, eagl_keyset, uint32_t)     /* object entities, by their key */
