#ifndef AUTOSYNC_ARCHIVE_H
#define AUTOSYNC_ARCHIVE_H

#include <stddef.h>

/*
 * Empacota recursivamente um diretório de save descriptografado em um arquivo
 * TAR (POSIX ustar) streaming em buffer fixo de 64 KiB.
 * Ignora symlinks e arquivos especiais.
 * Retorna 0 em sucesso, -1 em erro.
 */
int autosync_tar_pack_dir(const char *src_dir, const char *dest_tar_path);

/*
 * Extrai um arquivo TAR (POSIX ustar) para dest_dir.
 * Bloqueia path traversal (.., / absoluto), symlinks, hardlinks e dispositivos.
 * Se resign_account_id_hex != NULL, aplica patch automático em sce_sys/param.sfo
 * (ou param.sfo) antes de gravar — resign nativo sem Apollo Save Tool.
 * Retorna 0 em sucesso, -1 em erro.
 */
int autosync_tar_extract_dir(
    const char *tar_path,
    const char *dest_dir,
    const char *resign_account_id_hex,
    size_t max_file_bytes
);

/* Valida se um caminho relativo de entrada TAR é seguro (sem /, .., \). */
int autosync_tar_is_safe_relpath(const char *rel_path);

#endif /* AUTOSYNC_ARCHIVE_H */
