#ifndef AUTOSYNC_HTTP_CLIENT_H
#define AUTOSYNC_HTTP_CLIENT_H

#include "config.h"
#include <stdbool.h>
#include <stddef.h>

/*
 * Transporte HTTP em texto claro (LAN confiável). Para redes não confiáveis,
 * utilize um proxy TLS ou túnel VPN/WireGuard.
 *
 * Envia um arquivo regular em streaming (buffer fixo de 64 KiB, sem carregar
 * tudo em RAM) para POST /api/saves/<title_id>/upload.
 * Retorna o código HTTP (ex.: 200, 201) ou < 0 em erro.
 */
int autosync_http_upload_file(
    const AutoSyncConfig *cfg,
    const char *title_id,
    const char *game_name,
    const char *file_path,
    bool decrypted
);

/*
 * Variante estendida do upload que envia opcionalmente o cabeçalho
 * X-Content-SHA256 quando sha256_hex contém 64 caracteres hexadecimais válidos.
 * Também trata respostas antecipadas do servidor (200/4xx/5xx) se o envio do
 * corpo for interrompido (ex.: deduplicação por hash).
 */
int autosync_http_upload_file_ex(
    const AutoSyncConfig *cfg,
    const char *title_id,
    const char *game_name,
    const char *file_path,
    bool decrypted,
    const char *sha256_hex
);

/*
 * Variante v2 do upload que acrescenta opcionalmente os parâmetros de query
 * &app_ver=... e &dir_name=... (estritamente validados e codificados em URL).
 */
int autosync_http_upload_file_v2(
    const AutoSyncConfig *cfg,
    const char *title_id,
    const char *game_name,
    const char *app_ver,
    const char *dir_name,
    const char *file_path,
    bool decrypted,
    const char *sha256_hex
);

/*
 * Publica o Account ID no endpoint POST /api/profile (Modo Espelho).
 * Valida o Account ID localmente, faz escape seguro de JSON e valida status HTTP.
 */
int autosync_http_publish_profile(
    const AutoSyncConfig *cfg,
    const char *account_id_hex
);

/*
 * Obtém o JSON bruto de GET /api/profile para sincronizar o Account ID.
 * Retorna o código HTTP (ex.: 200) ou < 0 em erro.
 */
int autosync_http_get_profile(
    const AutoSyncConfig *cfg,
    char *out_json,
    size_t out_size
);

/* Obtém o JSON bruto de GET /api/health. */
int autosync_http_health(
    const AutoSyncConfig *cfg,
    char *out_json,
    size_t out_size
);

/* Obtém o JSON bruto de GET /api/saves. */
int autosync_http_list_saves(
    const AutoSyncConfig *cfg,
    char *out_json,
    size_t out_size
);

/* Obtém o JSON bruto de GET /api/saves/<TITLE_ID>. */
int autosync_http_list_versions(
    const AutoSyncConfig *cfg,
    const char *title_id,
    char *out_json,
    size_t out_size
);

/*
 * Remove um backup remoto via POST /api/saves/<TITLE_ID>/delete (opcionalmente ?version=...).
 * Nunca altera saves locais do PS4.
 * Retorna o código HTTP (ex.: 200, 404) ou < 0 em erro.
 */
int autosync_http_delete_save(
    const AutoSyncConfig *cfg,
    const char *title_id,
    const char *version_id
);

/*
 * Baixa o save de GET /api/saves/<title_id>/download (opcionalmente ?version=...)
 * em streaming para um arquivo temporário (limite máximo de 256 MiB) e faz
 * rename atômico para dest_path.
 * Retorna o código HTTP (ex.: 200) ou < 0 em erro.
 */
int autosync_http_download_file(
    const AutoSyncConfig *cfg,
    const char *title_id,
    const char *version_id,
    const char *dest_path
);

/*
 * Variante estendida do download:
 *   - Se resign_account_id_hex for não-vazio, valida via autosync_hex_to_aid_le()
 *     e envia ?resign_account_id=<hex>.
 *   - Calcula SHA-256 em streaming dos bytes recebidos.
 *   - Se o servidor enviar X-Content-SHA256, exige correspondência exata em tempo
 *     constante antes do rename() atômico (removendo o arquivo temporário em falha).
 *   - Se out_sha256_hex != NULL, grava o hash hexadecimal calculado.
 */
int autosync_http_download_file_ex(
    const AutoSyncConfig *cfg,
    const char *title_id,
    const char *version_id,
    const char *resign_account_id_hex,
    const char *dest_path,
    char out_sha256_hex[65]
);

/*
 * Desbloqueia imediatamente qualquer socket HTTP ativo (ex.: em module_stop
 * ou evento de Rest Mode do PS4) via shutdown(fd, SHUT_RDWR) e sinaliza abort.
 */
void autosync_http_abort_active(void);

/* Limpa o sinal de abort ao iniciar/recarregar o plugin. */
void autosync_http_reset_abort(void);

/* Utilitários expostos para reutilização/testes. */
int autosync_url_encode(const char *src, char *dst, size_t dst_size);
int autosync_json_escape(const char *src, char *dst, size_t dst_size);
bool autosync_is_valid_title_id(const char *title_id);

#endif /* AUTOSYNC_HTTP_CLIENT_H */
