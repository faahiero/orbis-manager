#ifndef AUTOSYNC_RESIGN_RULES_H
#define AUTOSYNC_RESIGN_RULES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Motor extensível de regras pós-resign por jogo (100% independente do Apollo
 * Save Tool).
 *
 * Para adicionar suporte a um título específico que grave Account ID embutido
 * ou checksum interno nos arquivos do save, registre o TITLE_ID e a função de
 * patch na tabela interna de common/resign_rules.c.
 */

/*
 * Substitui ocorrências não sobrepostas de old_aid_le (8 bytes LE) por
 * new_aid_le em um buffer em memória.
 *
 * Rejeita old_aid_le uniforme (ex.: all-0x00, all-0xFF ou qualquer byte
 * repetido nos 8 bytes) e new_aid_le all-0x00/all-0xFF para evitar corromper
 * padding ou sentinelas dentro dos dados do save.
 *
 * Retorna 0 em sucesso (preenchendo *out_replacements se não-NULL) ou -1 em
 * parâmetros inválidos / padrão inseguro.
 */
int autosync_resign_replace_embedded_aid_le(
    uint8_t *buf,
    size_t size,
    const uint8_t old_aid_le[8],
    const uint8_t new_aid_le[8],
    size_t *out_replacements
);

/*
 * Indica se um TITLE_ID possui regra extra registrada na tabela de pós-resign
 * (ex.: recálculo de checksum interno ou patch de Account ID embutido).
 * Retorna false por padrão para títulos sem regra especial.
 */
bool autosync_resign_title_needs_extra_check(const char *title_id);

/*
 * Ponto de hook para aplicar regras pós-resign específicas do jogo em save_dir.
 * Valida save_dir (diretório existente, sem symlink), title_id e ponteiros de
 * Account ID.
 * Retorna 0 quando nenhuma regra extra é necessária ou quando a regra foi
 * aplicada com sucesso; -1 em erro de validação ou falha de patch.
 */
int autosync_resign_apply_game_rules(
    const char *save_dir,
    const char *title_id,
    const uint8_t old_aid_le[8],
    const uint8_t new_aid_le[8]
);

#endif /* AUTOSYNC_RESIGN_RULES_H */
