#ifndef AUTOSYNC_SHA256_H
#define AUTOSYNC_SHA256_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t data[64];
    size_t datalen;
} AutoSyncSha256;

/* Inicializa o contexto SHA-256 (FIPS 180-4). */
void autosync_sha256_init(AutoSyncSha256 *ctx);

/* Alimenta dados arbitrários no contexto SHA-256. */
void autosync_sha256_update(AutoSyncSha256 *ctx, const uint8_t *data, size_t len);

/* Finaliza o cálculo e grava o digest binário de 32 bytes em out_digest. */
void autosync_sha256_final(AutoSyncSha256 *ctx, uint8_t out_digest[32]);

/* Converte um digest binário de 32 bytes em string hexadecimal minúscula (64 chars + NUL). */
void autosync_sha256_hex(const uint8_t digest[32], char out_hex[65]);

/*
 * Calcula o SHA-256 de um arquivo regular usando O_RDONLY | O_NOFOLLOW,
 * validação fstat(S_ISREG) e buffer fixo de 64 KiB no heap.
 * Retorna 0 em sucesso, -1 em erro.
 */
int autosync_sha256_file(const char *path, char out_hex[65]);

/*
 * Compara duas strings SHA-256 hexadecimais (estritamente 64 chars hex,
 * case-insensitive) em tempo constante.
 */
bool autosync_sha256_eq_ci(const char *a, const char *b);

#endif /* AUTOSYNC_SHA256_H */
