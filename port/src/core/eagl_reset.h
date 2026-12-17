/* A module's level state, put back as it was at the process start at the level's teardown (the original frees and
 * makes again every level-made subsystem between levels; GERA's modules keep theirs in file-scope statics).
 *
 *   #define LEVEL_INIT(X) X(g_a) X(g_b)       statics with an initializer: copied before main, copied back
 *   #define LEVEL_ZERO(X) X(g_big) X(g_n)     statics that start as zero: cleared
 *   LEVEL_STATE(LEVEL_INIT, LEVEL_ZERO)       defines level_state_reset
 *
 * The module frees what its statics point to first, then calls level_state_reset. Statics left out of both lists
 * are kept across levels on purpose (the start-up's GL programs, the process-wide registries); say why where they are
 * declared. tools/levelhost checks the result: every static of a module back to its start-up value after a teardown. */
#ifndef EAGL_RESET_H
#define EAGL_RESET_H
#include <string.h>
#define LEVEL_STATE_FIELD_(v) __typeof__(v) v;
#define LEVEL_STATE_SAVE_(v)  memcpy((void *)&lvl_init_.v, (const void *)&(v), sizeof(v));
#define LEVEL_STATE_LOAD_(v)  memcpy((void *)&(v), (const void *)&lvl_init_.v, sizeof(v));
#define LEVEL_STATE_CLEAR_(v) memset((void *)&(v), 0, sizeof(v));
#define LEVEL_STATE(INIT, ZERO)                                                                                        \
    static struct {                                                                                                    \
        int unused_;                                                                                                   \
        INIT(LEVEL_STATE_FIELD_)                                                                                       \
    } lvl_init_;                                                                                                       \
    __attribute__((constructor)) static void lvl_init_save_(void) {                                                    \
        INIT(LEVEL_STATE_SAVE_)                                                                                        \
    }                                                                                                                  \
    static void level_state_reset(void) {                                                                              \
        INIT(LEVEL_STATE_LOAD_) ZERO(LEVEL_STATE_CLEAR_)                                                               \
    }
#endif
