#ifndef AUTOSYNC_SFO_H
#define AUTOSYNC_SFO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    char title_id[16];
    char title[128];
    char maintitle[128];
    char subtitle[128];
    char detail[256];
    char savedata_dir[64];
    char app_ver[16];
    char category[8];
    char account_id_hex[17];
    bool has_account_id;
    uint64_t savedata_blocks;
    bool has_savedata_blocks;
    uint32_t savedata_list_param;
    bool has_savedata_list_param;
} AutoSyncSfoInfo;

/*
 * Compara duas strings APP_VER estritamente no formato MM.mm (1 a 4 dígitos
 * decimais de cada lado do ponto).
 * Retorna -1 se a < b, 0 se iguais, 1 se a > b, ou -2 em formato inválido/NULL.
 */
int autosync_sfo_compare_app_ver(const char *a, const char *b);

/*
 * Faz parse de um buffer PARAM.SFO do PS4 (\0PSF, little-endian) com validação
 * estrita de limites contra buffer overflow / arquivos corrompidos.
 * Retorna 0 em sucesso, -1 em erro.
 */
int autosync_sfo_parse(const uint8_t *buf, size_t size, AutoSyncSfoInfo *out);

/*
 * Atualiza in-place o campo ACCOUNT_ID dentro de um buffer PARAM.SFO.
 * Aceita hex de 16 caracteres (com ou sem prefixo 0x).
 * Suporta formato nativo PS4 (binário 8 bytes little-endian, data_fmt 0x0004).
 * Retorna 0 em sucesso, -1 se inválido ou campo ausente/incompatível.
 */
int autosync_sfo_patch_account_id(uint8_t *buf, size_t size, const char *account_id_hex);

/*
 * Atualiza in-place PARAMS->user_id (offset 0x04, uint32 LE) e zera
 * fake_owner/corrupt_flag, garantindo consistência de title_id_1 -> title_id_2.
 * Necessário ao restaurar um save para outro usuário local (ex.: Usuario1 -> Usuario2).
 * Retorna 0 em sucesso, 1 se o SFO não possuir PARAMS compatível, -1 em erro.
 */
int autosync_sfo_patch_params_user_id(uint8_t *buf, size_t size, uint32_t user_id);

/*
 * Atualiza in-place PARAMS->psid_hmac (offset 0x08, 32 bytes) com HMAC-SHA256
 * do OpenPSID do console de destino (necessário para outro console / wipe).
 * Retorna 0 em sucesso, 1 se o SFO não possuir PARAMS compatível, -1 em erro.
 */
int autosync_sfo_patch_params_psid(uint8_t *buf, size_t size, const uint8_t psid[16]);

/*
 * Atualiza in-place o campo SAVEDATA_DIRECTORY (UTF-8) com verificação de
 * limites (strlen + 1 <= data_max), unicidade e não-sobreposição.
 * Retorna 0 em sucesso, 1 se ausente, -1 em erro.
 */
int autosync_sfo_patch_savedata_dir(uint8_t *buf, size_t size, const char *dir_name);

/*
 * Atualiza in-place o campo SAVEDATA_BLOCKS (4 ou 8 bytes LE) com verificação
 * de formato, unicidade e não-sobreposição.
 * Retorna 0 em sucesso, 1 se ausente, -1 em erro.
 */
int autosync_sfo_patch_savedata_blocks(uint8_t *buf, size_t size, uint64_t blocks);

/* Helpers estritos de conversão de Account ID (8 bytes LE <-> 16 hex chars). */
int autosync_hex_to_aid_le(const char *hex, uint8_t out_le[8]);
void autosync_aid_le_to_hex(const uint8_t in_le[8], char out_hex[17]);

#endif /* AUTOSYNC_SFO_H */
