/* The localised text tables. Original GERA code.
 *
 * The game keeps one map from a key's CRC-32 to its UTF-16 string. It is filled from two files of the player's own
 * DATA/SHARED/LANG/<lang>/ directory: share<lang>.txt first, then <mission><level><lang>.txt,
 * both UTF-16LE text of "key<TAB>value<CR><LF>" lines ('#' starts a comment); the first definition of a key wins
 * . Lookups (by CRC, by name) return the string or NULL. */
#pragma once
#include <stdint.h>

typedef void (*EaglTextLog)(const char *line);

/* Loads the shared and the level's table from dir ("ux0:data/GERA/DATA/SHARED/LANG/Eng/"); lang: "eng".
 * Returns the number of strings. */
int eagl_text_load(const char *dir, const char *lang, int mission, int level, EaglTextLog log);
const uint16_t *eagl_text_get(uint32_t key_crc);
const uint16_t *eagl_text_get_name(const char *key);
int eagl_text_len(const uint16_t *s);
void eagl_text_free(void);
