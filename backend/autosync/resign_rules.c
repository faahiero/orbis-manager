#include "resign_rules.h"

#include "http_client.h"

#include <string.h>
#include <sys/stat.h>

typedef int (*AutoSyncResignRuleFn)(
    const char *save_dir,
    const uint8_t old_aid_le[8],
    const uint8_t new_aid_le[8]
);

typedef struct {
    const char *title_id;
    AutoSyncResignRuleFn apply_fn;
} AutoSyncResignRuleEntry;

/*
 * Tabela extensível de regras pós-resign por TITLE_ID.
 *
 * Exemplo de uso futuro:
 *   { "CUSA00000", patch_example_game_save },
 *
 * Cada callback recebe o diretório do save já extraído e com param.sfo
 * atualizado, além dos Account IDs antigo e novo em 8 bytes little-endian, e
 * deve validar limites, operar com O_NOFOLLOW e preservar integridade atômica
 * antes de retornar 0.
 */
static const AutoSyncResignRuleEntry g_resign_rules[] = {
    { NULL, NULL }
};

static bool is_uniform_byte(const uint8_t aid[8]) {
    uint8_t first = aid[0];
    for (size_t i = 1; i < 8u; i++) {
        if (aid[i] != first) return false;
    }
    return true;
}

static bool is_all_byte(const uint8_t aid[8], uint8_t val) {
    for (size_t i = 0; i < 8u; i++) {
        if (aid[i] != val) return false;
    }
    return true;
}

static const AutoSyncResignRuleEntry *find_rule(const char *title_id) {
    if (!autosync_is_valid_title_id(title_id)) return NULL;
    for (size_t i = 0; g_resign_rules[i].title_id != NULL; i++) {
        if (strcmp(g_resign_rules[i].title_id, title_id) == 0) {
            return &g_resign_rules[i];
        }
    }
    return NULL;
}

int autosync_resign_replace_embedded_aid_le(
    uint8_t *buf,
    size_t size,
    const uint8_t old_aid_le[8],
    const uint8_t new_aid_le[8],
    size_t *out_replacements
) {
    if (out_replacements) *out_replacements = 0;
    if (!buf || !old_aid_le || !new_aid_le) return -1;

    /* Bloqueia padrões uniformes (0x00.., 0xFF.., etc.) para não corromper padding. */
    if (is_uniform_byte(old_aid_le)) return -1;
    if (is_all_byte(new_aid_le, 0x00u) || is_all_byte(new_aid_le, 0xFFu)) return -1;

    if (size < 8u || memcmp(old_aid_le, new_aid_le, 8u) == 0) {
        return 0;
    }

    size_t count = 0;
    size_t pos = 0;
    size_t limit = size - 8u;
    while (pos <= limit) {
        if (memcmp(buf + pos, old_aid_le, 8u) == 0) {
            memcpy(buf + pos, new_aid_le, 8u);
            count++;
            pos += 8u;
        } else {
            pos += 1u;
        }
    }

    if (out_replacements) *out_replacements = count;
    return 0;
}

bool autosync_resign_title_needs_extra_check(const char *title_id) {
    return find_rule(title_id) != NULL;
}

int autosync_resign_apply_game_rules(
    const char *save_dir,
    const char *title_id,
    const uint8_t old_aid_le[8],
    const uint8_t new_aid_le[8]
) {
    if (!save_dir || save_dir[0] == '\0' || !old_aid_le || !new_aid_le) {
        return -1;
    }
    if (!autosync_is_valid_title_id(title_id)) {
        return -1;
    }

    struct stat st;
    if (lstat(save_dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
        return -1;
    }

    if (memcmp(old_aid_le, new_aid_le, 8u) == 0) {
        return 0;
    }

    const AutoSyncResignRuleEntry *rule = find_rule(title_id);
    if (!rule || !rule->apply_fn) {
        return 0;
    }
    return rule->apply_fn(save_dir, old_aid_le, new_aid_le);
}
