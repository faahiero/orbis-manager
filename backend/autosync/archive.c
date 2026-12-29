#include "archive.h"
#include "sfo.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define TAR_BLOCK_SIZE     512u
#define TAR_BUF_SIZE       (64u * 1024u)
#define MAX_SFO_BYTES      (256u * 1024u)
#define MAX_TAR_DEPTH      16
#define MAX_TAR_ENTRIES    1024u
#define MAX_ARCHIVE_BYTES  (256ULL * 1024ULL * 1024ULL)

#if defined(__ORBIS__) && !defined(O_NOFOLLOW)
#error "PS4 Orbis requer O_NOFOLLOW para extração/leitura segura contra symlinks"
#endif

#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif

#if defined(__ORBIS__)
#include <sys/syscall.h>
static int as_sys_wrap(long r) {
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}
static int as_mkdirat(int fd, const char *path, mode_t mode) {
    return as_sys_wrap(syscall(SYS_mkdirat, fd, path, (int)mode));
}
static int as_openat(int fd, const char *path, int flags, mode_t mode) {
    return as_sys_wrap(syscall(SYS_openat, fd, path, flags, (int)mode));
}
static int as_unlinkat(int fd, const char *path, int flag) {
    return as_sys_wrap(syscall(SYS_unlinkat, fd, path, flag));
}
static int as_renameat(int oldfd, const char *oldpath, int newfd, const char *newpath) {
    return as_sys_wrap(syscall(SYS_renameat, oldfd, oldpath, newfd, newpath));
}
#else
#define as_mkdirat(fd, path, mode) mkdirat((fd), (path), (mode))
#define as_openat(fd, path, flags, mode) openat((fd), (path), (flags), (mode))
#define as_unlinkat(fd, path, flag) unlinkat((fd), (path), (flag))
#define as_renameat(oldfd, oldpath, newfd, newpath) renameat((oldfd), (oldpath), (newfd), (newpath))
#endif

static bool is_ascii_alpha(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

static char ascii_lower(char c) {
    if (c >= 'A' && c <= 'Z') return (char)(c + ('a' - 'A'));
    return c;
}

static int normalize_relpath(const char *raw, char *out, size_t out_size) {
    if (!raw || raw[0] == '\0' || !out || out_size == 0) return -1;
    if (raw[0] == '/' || raw[0] == '\\') return -1;
    if (strlen(raw) >= 2 && is_ascii_alpha((unsigned char)raw[0]) && raw[1] == ':') return -1;

    size_t pos = 0;
    const char *p = raw;
    while (*p) {
        while (*p == '/') p++;
        if (*p == '\0') break;
        const char *seg_start = p;
        while (*p && *p != '/') {
            if (*p == '\\' || (unsigned char)*p < 0x20u || *p == 0x7Fu) return -1;
            p++;
        }
        size_t seg_len = (size_t)(p - seg_start);
        if (seg_len == 1 && seg_start[0] == '.') continue;
        if (seg_len == 2 && seg_start[0] == '.' && seg_start[1] == '.') return -1;

        if (pos > 0) {
            if (pos + 1 >= out_size) return -1;
            out[pos++] = '/';
        }
        if (pos + seg_len >= out_size) return -1;
        memcpy(out + pos, seg_start, seg_len);
        pos += seg_len;
    }
    if (pos == 0) return -1;
    out[pos] = '\0';
    return 0;
}

int autosync_tar_is_safe_relpath(const char *rel_path) {
    char norm[257];
    return normalize_relpath(rel_path, norm, sizeof(norm)) == 0 ? 1 : 0;
}

static unsigned int tar_checksum(const uint8_t hdr[TAR_BLOCK_SIZE]) {
    unsigned int sum = 0;
    for (size_t i = 0; i < TAR_BLOCK_SIZE; i++) {
        if (i >= 148 && i < 156) {
            sum += ' ';
        } else {
            sum += hdr[i];
        }
    }
    return sum;
}

static int parse_octal(const uint8_t *p, size_t len, unsigned long long *out) {
    size_t i = 0;
    while (i < len && p[i] == ' ') i++;
    if (i == len || p[i] == '\0') {
        *out = 0;
        return 0;
    }

    unsigned long long val = 0;
    size_t digits = 0;
    for (; i < len && p[i] != '\0' && p[i] != ' '; i++) {
        if (p[i] < '0' || p[i] > '7') return -1;
        if (val > (0xFFFFFFFFFFFFFFFFULL >> 3)) return -1;
        val = (val << 3) | (unsigned long long)(p[i] - '0');
        digits++;
    }
    if (digits == 0) return -1;
    while (i < len && (p[i] == ' ' || p[i] == '\0')) i++;
    if (i != len) return -1;
    *out = val;
    return 0;
}

static int write_zeros(FILE *out, size_t count) {
    static const uint8_t zeros[TAR_BLOCK_SIZE] = {0};
    while (count > 0) {
        size_t chunk = (count < TAR_BLOCK_SIZE) ? count : TAR_BLOCK_SIZE;
        if (fwrite(zeros, 1, chunk, out) != chunk) return -1;
        count -= chunk;
    }
    return 0;
}

static int split_ustar_path(
    const char *rel_path,
    const char **out_prefix,
    size_t *out_prefix_len,
    const char **out_name,
    size_t *out_name_len
) {
    size_t len = strlen(rel_path);
    if (len == 0 || len > 256) return -1;
    if (len <= 100) {
        *out_prefix = "";
        *out_prefix_len = 0;
        *out_name = rel_path;
        *out_name_len = len;
        return 0;
    }
    /* Procura '/' mais à direita tal que name <= 100 e prefix <= 155. */
    for (size_t i = (len > 156 ? 155 : len - 1); i > 0; i--) {
        if (rel_path[i] == '/') {
            size_t prefix_len = i;
            size_t name_len = len - i - 1;
            if (prefix_len <= 155 && name_len > 0 && name_len <= 100) {
                *out_prefix = rel_path;
                *out_prefix_len = prefix_len;
                *out_name = rel_path + i + 1;
                *out_name_len = name_len;
                return 0;
            }
        }
    }
    return -1;
}

static int write_ustar_header(
    FILE *out,
    const char *rel_path,
    unsigned long long size,
    unsigned int mode,
    char typeflag
) {
    uint8_t hdr[TAR_BLOCK_SIZE];
    memset(hdr, 0, sizeof(hdr));

    const char *prefix = NULL;
    const char *name = NULL;
    size_t prefix_len = 0;
    size_t name_len = 0;
    if (size > 077777777777ULL ||
        split_ustar_path(rel_path, &prefix, &prefix_len, &name, &name_len) != 0) {
        return -1;
    }
    memcpy(hdr + 0, name, name_len);
    if (prefix_len > 0) {
        memcpy(hdr + 345, prefix, prefix_len);
    }

    snprintf((char *)(hdr + 100), 8, "%07o", mode & 0777u);
    snprintf((char *)(hdr + 108), 8, "%07o", 0u);
    snprintf((char *)(hdr + 116), 8, "%07o", 0u);
    snprintf((char *)(hdr + 124), 12, "%011llo", size);
    snprintf((char *)(hdr + 136), 12, "%011o", 0u);
    memset(hdr + 148, ' ', 8);
    hdr[156] = (uint8_t)typeflag;
    memcpy(hdr + 257, "ustar", 6);
    memcpy(hdr + 263, "00", 2);

    unsigned int sum = tar_checksum(hdr);
    /* Formato POSIX ustar padrão: 6 dígitos octais, NUL, espaço. */
    snprintf((char *)(hdr + 148), 7, "%06o", sum);
    hdr[154] = '\0';
    hdr[155] = ' ';

    return (fwrite(hdr, 1, TAR_BLOCK_SIZE, out) == TAR_BLOCK_SIZE) ? 0 : -1;
}

static void fsync_parent_dir(const char *path) {
    char dir[1024];
    int n = snprintf(dir, sizeof(dir), "%s", path);
    if (n < 0 || (size_t)n >= sizeof(dir)) return;
    char *slash = strrchr(dir, '/');
    if (!slash) {
        dir[0] = '.';
        dir[1] = '\0';
    } else if (slash == dir) {
        dir[1] = '\0';
    } else {
        *slash = '\0';
    }
    int dfd = open(dir, O_RDONLY | O_DIRECTORY);
    if (dfd >= 0) {
        (void)fsync(dfd);
        close(dfd);
    }
}

typedef struct {
    char rel_dir[257];
    int depth;
} PackDirFrame;

/* Travessia iterativa com pilha em heap para não sobrecarregar a stack no PS4. */
static int pack_dir_iterative(
    FILE *out,
    const char *base_dir,
    uint8_t *buf
) {
    PackDirFrame *stack = (PackDirFrame *)malloc(sizeof(PackDirFrame) * (MAX_TAR_ENTRIES + 1u));
    char *full_dir = (char *)malloc(1024);
    char *rel_path = (char *)malloc(257);
    char *full_path = (char *)malloc(1024);
    char *dir_name = (char *)malloc(300);
    if (!stack || !full_dir || !rel_path || !full_path || !dir_name) {
        free(stack);
        free(full_dir);
        free(rel_path);
        free(full_path);
        free(dir_name);
        return -1;
    }

    size_t sp = 0;
    stack[sp].rel_dir[0] = '\0';
    stack[sp].depth = 0;
    sp++;

    unsigned int entry_count = 0;
    unsigned long long total_bytes = 0;
    int rc = 0;

    while (sp > 0 && rc == 0) {
        sp--;
        char cur_rel[257];
        memcpy(cur_rel, stack[sp].rel_dir, sizeof(cur_rel));
        int depth = stack[sp].depth;

        if (depth > MAX_TAR_DEPTH) {
            rc = -1;
            break;
        }

        int dn = (cur_rel[0] == '\0')
                     ? snprintf(full_dir, 1024, "%s", base_dir)
                     : snprintf(full_dir, 1024, "%s/%s", base_dir, cur_rel);
        if (dn < 0 || (size_t)dn >= 1024) {
            rc = -1;
            break;
        }

        DIR *dp = opendir(full_dir);
        if (!dp) {
            rc = -1;
            break;
        }

        struct dirent *ent;
        while ((ent = readdir(dp)) != NULL) {
            if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
                continue;
            }

            int rn = (cur_rel[0] == '\0')
                         ? snprintf(rel_path, 257, "%s", ent->d_name)
                         : snprintf(rel_path, 257, "%s/%s", cur_rel, ent->d_name);
            if (rn < 0 || (size_t)rn >= 257 || !autosync_tar_is_safe_relpath(rel_path)) {
                rc = -1;
                break;
            }

            int fn = snprintf(full_path, 1024, "%s/%s", base_dir, rel_path);
            if (fn < 0 || (size_t)fn >= 1024) {
                rc = -1;
                break;
            }

            struct stat st;
            if (lstat(full_path, &st) != 0) {
                rc = -1;
                break;
            }

            if (S_ISDIR(st.st_mode)) {
                entry_count++;
                if (entry_count > MAX_TAR_ENTRIES || sp >= MAX_TAR_ENTRIES) {
                    rc = -1;
                    break;
                }
                int dlen = snprintf(dir_name, 300, "%s/", rel_path);
                if (dlen < 0 || (size_t)dlen >= 300 ||
                    write_ustar_header(out, dir_name, 0, 0755u, '5') != 0) {
                    rc = -1;
                    break;
                }
                memcpy(stack[sp].rel_dir, rel_path, (size_t)rn + 1u);
                stack[sp].depth = depth + 1;
                sp++;
            } else if (S_ISREG(st.st_mode)) {
                entry_count++;
                if (entry_count > MAX_TAR_ENTRIES) {
                    rc = -1;
                    break;
                }
                int ffd = open(full_path, O_RDONLY | O_NOFOLLOW);
                if (ffd < 0) {
                    rc = -1;
                    break;
                }
                struct stat fst;
                if (fstat(ffd, &fst) != 0 || !S_ISREG(fst.st_mode) || fst.st_size < 0) {
                    close(ffd);
                    rc = -1;
                    break;
                }
                unsigned long long fsize = (unsigned long long)fst.st_size;
                if (fsize > MAX_ARCHIVE_BYTES - total_bytes) {
                    close(ffd);
                    rc = -1;
                    break;
                }
                total_bytes += fsize;

                FILE *fp = fdopen(ffd, "rb");
                if (!fp) {
                    close(ffd);
                    rc = -1;
                    break;
                }
                if (write_ustar_header(out, rel_path, fsize, 0644u, '0') != 0) {
                    fclose(fp);
                    rc = -1;
                    break;
                }
                unsigned long long remaining = fsize;
                while (remaining > 0) {
                    size_t to_read = (remaining < TAR_BUF_SIZE) ? (size_t)remaining : TAR_BUF_SIZE;
                    size_t n = fread(buf, 1, to_read, fp);
                    if (n == 0 || fwrite(buf, 1, n, out) != n) {
                        rc = -1;
                        break;
                    }
                    remaining -= n;
                }
                fclose(fp);
                if (rc != 0) break;

                size_t pad = (size_t)((TAR_BLOCK_SIZE - (fsize % TAR_BLOCK_SIZE)) % TAR_BLOCK_SIZE);
                if (pad > 0 && write_zeros(out, pad) != 0) {
                    rc = -1;
                    break;
                }
            }
        }
        closedir(dp);
    }

    if (rc == 0 && entry_count == 0) {
        errno = ENOENT;
        rc = -1;
    }

    free(stack);
    free(full_dir);
    free(rel_path);
    free(full_path);
    free(dir_name);
    return rc;
}

int autosync_tar_pack_dir(const char *src_dir, const char *dest_tar_path) {
    if (!src_dir || src_dir[0] == '\0' || !dest_tar_path || dest_tar_path[0] == '\0') return -1;

    char tmp_path[1040];
    int tn = snprintf(tmp_path, sizeof(tmp_path), "%s.XXXXXX", dest_tar_path);
    if (tn < 0 || (size_t)tn >= sizeof(tmp_path)) return -1;

    int fd = mkstemp(tmp_path);
    if (fd < 0) return -1;

    FILE *out = fdopen(fd, "wb");
    if (!out) {
        close(fd);
        unlink(tmp_path);
        return -1;
    }

    uint8_t *buf = (uint8_t *)malloc(TAR_BUF_SIZE);
    if (!buf) {
        fclose(out);
        unlink(tmp_path);
        return -1;
    }

    int rc = pack_dir_iterative(out, src_dir, buf);
    int saved_errno = (rc != 0) ? errno : 0;
    free(buf);

    if (rc == 0 && write_zeros(out, TAR_BLOCK_SIZE * 2u) != 0) {
        saved_errno = errno;
        rc = -1;
    }
    if (rc == 0 && (fflush(out) != 0 || fsync(fileno(out)) != 0)) {
        saved_errno = errno;
        rc = -1;
    }
    if (fclose(out) != 0 && rc == 0) {
        saved_errno = errno;
        rc = -1;
    }

    if (rc != 0 || rename(tmp_path, dest_tar_path) != 0) {
        if (rc == 0) saved_errno = errno;
        unlink(tmp_path);
        errno = saved_errno ? saved_errno : EIO;
        return -1;
    }
    fsync_parent_dir(dest_tar_path);
    return 0;
}

static int mkdir_p(const char *path) {
    if (!path || path[0] == '\0') return -1;
    char tmp[1024];
    int n = snprintf(tmp, sizeof(tmp), "%s", path);
    if (n < 0 || (size_t)n >= sizeof(tmp)) return -1;
    size_t len = (size_t)n;
    while (len > 1 && tmp[len - 1] == '/') tmp[--len] = '\0';

    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (tmp[0] != '\0') {
                if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
                struct stat st;
                if (lstat(tmp, &st) != 0 || !S_ISDIR(st.st_mode)) return -1;
            }
            *p = '/';
        }
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
    struct stat st;
    if (lstat(tmp, &st) != 0 || !S_ISDIR(st.st_mode)) return -1;
    return 0;
}

/* Remove recursivamente (de forma iterativa em heap) um diretório de staging/backup. */
static void rm_rf_dir(const char *root_path) {
    if (!root_path || root_path[0] == '\0') return;
    struct stat rst;
    if (lstat(root_path, &rst) != 0) return;
    if (!S_ISDIR(rst.st_mode)) {
        (void)unlink(root_path);
        return;
    }

    size_t cap = 32;
    size_t sp = 0;
    char **paths = (char **)malloc(sizeof(char *) * cap);
    unsigned char *visited = (unsigned char *)malloc(cap);
    if (!paths || !visited) {
        free(paths);
        free(visited);
        return;
    }

    size_t rlen = strlen(root_path);
    char *root_copy = (char *)malloc(rlen + 1u);
    if (!root_copy) {
        free(paths);
        free(visited);
        return;
    }
    memcpy(root_copy, root_path, rlen + 1u);
    paths[sp] = root_copy;
    visited[sp] = 0;
    sp++;

    while (sp > 0) {
        size_t idx = sp - 1;
        char *cur = paths[idx];
        if (visited[idx]) {
            (void)rmdir(cur);
            free(cur);
            sp--;
            continue;
        }
        visited[idx] = 1;

        DIR *dp = opendir(cur);
        if (!dp) {
            (void)unlink(cur);
            free(cur);
            sp--;
            continue;
        }

        struct dirent *ent;
        bool oom = false;
        while ((ent = readdir(dp)) != NULL) {
            if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
            size_t clen = strlen(cur) + 1u + strlen(ent->d_name) + 1u;
            char *child = (char *)malloc(clen);
            if (!child) continue;
            snprintf(child, clen, "%s/%s", cur, ent->d_name);

            struct stat st;
            if (lstat(child, &st) != 0) {
                free(child);
                continue;
            }
            if (S_ISDIR(st.st_mode)) {
                if (sp == cap) {
                    size_t new_cap = cap * 2u;
                    char **np = (char **)realloc(paths, sizeof(char *) * new_cap);
                    unsigned char *nv = np ? (unsigned char *)realloc(visited, new_cap) : NULL;
                    if (!np || !nv) {
                        if (np) paths = np;
                        if (nv) visited = nv;
                        free(child);
                        oom = true;
                        break;
                    }
                    paths = np;
                    visited = nv;
                    cap = new_cap;
                }
                paths[sp] = child;
                visited[sp] = 0;
                sp++;
            } else {
                (void)unlink(child);
                free(child);
            }
        }
        closedir(dp);
        if (oom) break;
    }

    for (size_t i = 0; i < sp; i++) free(paths[i]);
    free(paths);
    free(visited);
}

static int str_eq_ci(const char *a, const char *b) {
    while (*a && *b) {
        if (ascii_lower(*a) != ascii_lower(*b)) return 0;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static int is_param_sfo_path(const char *norm_rel_path) {
    return str_eq_ci(norm_rel_path, "sce_sys/param.sfo") ||
           str_eq_ci(norm_rel_path, "param.sfo");
}

static int skip_bytes(FILE *in, unsigned long long count) {
    uint8_t sink[TAR_BLOCK_SIZE];
    while (count > 0) {
        size_t chunk = (count < sizeof(sink)) ? (size_t)count : sizeof(sink);
        if (fread(sink, 1, chunk, in) != chunk) return -1;
        count -= chunk;
    }
    return 0;
}

static int is_zero_block(const uint8_t hdr[TAR_BLOCK_SIZE]) {
    for (size_t i = 0; i < TAR_BLOCK_SIZE; i++) {
        if (hdr[i] != 0) return 0;
    }
    return 1;
}

/*
 * Cria subdiretórios relativos dentro de root_fd usando apenas mkdirat/openat
 * com O_DIRECTORY | O_NOFOLLOW (impede escape por diretório pai symlink).
 * Retorna um dir_fd aberto para o diretório pai do leaf (caller deve close()).
 */
static int open_parent_dir_nofollow(int root_fd, const char *norm_rel_path, const char **out_leaf) {
    int cur_fd = dup(root_fd);
    if (cur_fd < 0) return -1;

    const char *p = norm_rel_path;
    for (;;) {
        const char *slash = strchr(p, '/');
        if (!slash) {
            *out_leaf = p;
            return cur_fd;
        }
        size_t seg_len = (size_t)(slash - p);
        if (seg_len == 0 || seg_len > 255) {
            close(cur_fd);
            return -1;
        }
        char seg[256];
        memcpy(seg, p, seg_len);
        seg[seg_len] = '\0';

        if (as_mkdirat(cur_fd, seg, 0755) != 0 && errno != EEXIST) {
            close(cur_fd);
            return -1;
        }
        int next_fd = as_openat(cur_fd, seg, O_RDONLY | O_DIRECTORY | O_NOFOLLOW, 0);
        close(cur_fd);
        if (next_fd < 0) return -1;
        cur_fd = next_fd;
        p = slash + 1;
    }
}

static int ensure_dir_nofollow(int root_fd, const char *norm_rel_path) {
    const char *leaf = NULL;
    int parent_fd = open_parent_dir_nofollow(root_fd, norm_rel_path, &leaf);
    if (parent_fd < 0) return -1;
    int rc = 0;
    if (as_mkdirat(parent_fd, leaf, 0755) != 0 && errno != EEXIST) {
        rc = -1;
    } else {
        int check_fd = as_openat(parent_fd, leaf, O_RDONLY | O_DIRECTORY | O_NOFOLLOW, 0);
        if (check_fd < 0) rc = -1;
        else close(check_fd);
    }
    close(parent_fd);
    return rc;
}

static _Atomic uint64_t g_tmp_seq = 0;

static int write_entry_stream_at(
    int root_fd,
    const char *norm_rel_path,
    FILE *in,
    unsigned long long fsize,
    const uint8_t *mem_data,
    uint8_t *buf
) {
    const char *leaf = NULL;
    int parent_fd = open_parent_dir_nofollow(root_fd, norm_rel_path, &leaf);
    if (parent_fd < 0) return -1;

    char tmp_name[64];
    unsigned long long seq = (unsigned long long)atomic_fetch_add(&g_tmp_seq, 1u);
    int tn = snprintf(tmp_name, sizeof(tmp_name), ".tmp.%llu", seq);
    if (tn < 0 || (size_t)tn >= sizeof(tmp_name)) {
        close(parent_fd);
        return -1;
    }

    int out_fd = as_openat(parent_fd, tmp_name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0644);
    if (out_fd < 0) {
        close(parent_fd);
        return -1;
    }

    FILE *out = fdopen(out_fd, "wb");
    if (!out) {
        close(out_fd);
        (void)as_unlinkat(parent_fd, tmp_name, 0);
        close(parent_fd);
        return -1;
    }

    int ok = 1;
    if (mem_data != NULL) {
        if (fsize > 0 && fwrite(mem_data, 1, (size_t)fsize, out) != (size_t)fsize) {
            ok = 0;
        }
    } else {
        unsigned long long remaining = fsize;
        while (remaining > 0) {
            size_t to_read = (remaining < TAR_BUF_SIZE) ? (size_t)remaining : TAR_BUF_SIZE;
            size_t n = fread(buf, 1, to_read, in);
            if (n == 0 || fwrite(buf, 1, n, out) != n) {
                ok = 0;
                break;
            }
            remaining -= n;
        }
    }

    if (ok && (fflush(out) != 0 || fsync(fileno(out)) != 0)) {
        ok = 0;
    }
    if (fclose(out) != 0) ok = 0;

    if (!ok || as_renameat(parent_fd, tmp_name, parent_fd, leaf) != 0) {
        (void)as_unlinkat(parent_fd, tmp_name, 0);
        close(parent_fd);
        return -1;
    }
    (void)fsync(parent_fd);
    close(parent_fd);
    return 0;
}

int autosync_tar_extract_dir(
    const char *tar_path,
    const char *dest_dir,
    const char *resign_account_id_hex,
    size_t max_file_bytes
) {
    if (!tar_path || tar_path[0] == '\0' || !dest_dir || dest_dir[0] == '\0') return -1;

    int want_resign = (resign_account_id_hex != NULL && resign_account_id_hex[0] != '\0');
    if (want_resign) {
        uint8_t check_aid[8];
        if (autosync_hex_to_aid_le(resign_account_id_hex, check_aid) != 0) return -1;
    }

    /* Garante diretório pai de dest_dir sem seguir symlink em dest_dir. */
    char clean_dest[1024];
    int dn = snprintf(clean_dest, sizeof(clean_dest), "%s", dest_dir);
    if (dn < 0 || (size_t)dn >= sizeof(clean_dest)) return -1;
    size_t dlen = strlen(clean_dest);
    while (dlen > 1 && clean_dest[dlen - 1] == '/') {
        clean_dest[--dlen] = '\0';
    }
    if (dlen == 1 && clean_dest[0] == '/') return -1;

    char dest_parent[1024];
    snprintf(dest_parent, sizeof(dest_parent), "%s", clean_dest);
    char *pslash = strrchr(dest_parent, '/');
    if (pslash && pslash != dest_parent) {
        *pslash = '\0';
        if (mkdir_p(dest_parent) != 0) return -1;
    }

    int in_fd = open(tar_path, O_RDONLY | O_NOFOLLOW);
    if (in_fd < 0) return -1;
    struct stat ist;
    if (fstat(in_fd, &ist) != 0 || !S_ISREG(ist.st_mode)) {
        close(in_fd);
        return -1;
    }
    FILE *in = fdopen(in_fd, "rb");
    if (!in) {
        close(in_fd);
        return -1;
    }

    char staging_dir[1060];
    int sn = snprintf(staging_dir, sizeof(staging_dir), "%s.staging.XXXXXX", clean_dest);
    if (sn < 0 || (size_t)sn >= sizeof(staging_dir)) {
        fclose(in);
        return -1;
    }
    if (!mkdtemp(staging_dir)) {
        fclose(in);
        return -1;
    }

    int stage_fd = open(staging_dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (stage_fd < 0) {
        rm_rf_dir(staging_dir);
        fclose(in);
        return -1;
    }

    uint8_t *buf = (uint8_t *)malloc(TAR_BUF_SIZE);
    if (!buf) {
        close(stage_fd);
        rm_rf_dir(staging_dir);
        fclose(in);
        return -1;
    }

    int rc = 0;
    int patched = 0;
    int seen_sfo = 0;
    int saw_eof_marker = 0;
    unsigned int entry_count = 0;
    unsigned long long total_bytes = 0;
    unsigned long long archive_cap = (max_file_bytes > 0 && (unsigned long long)max_file_bytes > MAX_ARCHIVE_BYTES)
                                         ? (unsigned long long)max_file_bytes
                                         : MAX_ARCHIVE_BYTES;
    size_t file_cap = (max_file_bytes > 0) ? max_file_bytes : (size_t)MAX_ARCHIVE_BYTES;
    int saw_any_header = 0;
    uint8_t hdr[TAR_BLOCK_SIZE];

    for (;;) {
        size_t got = fread(hdr, 1, TAR_BLOCK_SIZE, in);
        if (got != TAR_BLOCK_SIZE) {
            rc = -1; /* truncado ou sem marcador EOF de 2 blocos zero */
            break;
        }

        if (is_zero_block(hdr)) {
            if (!saw_any_header) {
                rc = -1;
                break;
            }
            uint8_t hdr2[TAR_BLOCK_SIZE];
            if (fread(hdr2, 1, TAR_BLOCK_SIZE, in) != TAR_BLOCK_SIZE || !is_zero_block(hdr2)) {
                rc = -1; /* marcador EOF exige dois blocos zero consecutivos */
                break;
            }
            saw_eof_marker = 1;
            break;
        }
        saw_any_header = 1;

        entry_count++;
        if (entry_count > MAX_TAR_ENTRIES) {
            rc = -1;
            break;
        }

        unsigned long long stored_sum = 0;
        if (parse_octal(hdr + 148, 8, &stored_sum) != 0 ||
            stored_sum != (unsigned long long)tar_checksum(hdr)) {
            rc = -1;
            break;
        }

        char raw_name[257];
        char name_part[101];
        memcpy(name_part, hdr + 0, 100);
        name_part[100] = '\0';

        if (memcmp(hdr + 257, "ustar", 5) == 0 && hdr[345] != '\0') {
            char prefix_part[156];
            memcpy(prefix_part, hdr + 345, 155);
            prefix_part[155] = '\0';
            int pn = snprintf(raw_name, sizeof(raw_name), "%s/%s", prefix_part, name_part);
            if (pn < 0 || (size_t)pn >= sizeof(raw_name)) {
                rc = -1;
                break;
            }
        } else {
            snprintf(raw_name, sizeof(raw_name), "%s", name_part);
        }

        unsigned long long fsize = 0;
        if (parse_octal(hdr + 124, 12, &fsize) != 0) {
            rc = -1;
            break;
        }

        char typeflag = (char)hdr[156];
        /* Ignora entradas raiz benignas "." / "./" de tamanho 0. */
        if (typeflag == '5' && fsize == 0 &&
            (strcmp(raw_name, ".") == 0 || strcmp(raw_name, "./") == 0)) {
            continue;
        }

        char norm_name[257];
        if (normalize_relpath(raw_name, norm_name, sizeof(norm_name)) != 0) {
            rc = -1;
            break;
        }
        int depth = 0;
        for (const char *sp = norm_name; *sp; sp++) {
            if (*sp == '/') depth++;
        }
        if (depth > MAX_TAR_DEPTH) {
            rc = -1;
            break;
        }

        if (fsize > (unsigned long long)file_cap || fsize > archive_cap - total_bytes) {
            rc = -1;
            break;
        }
        total_bytes += fsize;

        if (typeflag == '5') {
            if (fsize != 0 || ensure_dir_nofollow(stage_fd, norm_name) != 0) {
                rc = -1;
                break;
            }
            continue;
        }
        if (typeflag != '0' && typeflag != '\0') {
            rc = -1;
            break;
        }

        size_t pad = (size_t)((TAR_BLOCK_SIZE - (fsize % TAR_BLOCK_SIZE)) % TAR_BLOCK_SIZE);

        if (is_param_sfo_path(norm_name)) {
            if (seen_sfo) {
                rc = -1; /* rejeita PARAM.SFO duplicado */
                break;
            }
            seen_sfo = 1;
            if (want_resign) {
                if (fsize == 0 || fsize > MAX_SFO_BYTES) {
                    rc = -1;
                    break;
                }
                uint8_t *sfo = (uint8_t *)malloc((size_t)fsize);
                if (!sfo) {
                    rc = -1;
                    break;
                }
                if (fread(sfo, 1, (size_t)fsize, in) != (size_t)fsize ||
                    autosync_sfo_patch_account_id(sfo, (size_t)fsize, resign_account_id_hex) != 0 ||
                    write_entry_stream_at(stage_fd, norm_name, NULL, fsize, sfo, NULL) != 0) {
                    free(sfo);
                    rc = -1;
                    break;
                }
                free(sfo);
                patched = 1;
                if (pad > 0 && skip_bytes(in, pad) != 0) {
                    rc = -1;
                    break;
                }
                continue;
            }
        }

        if (write_entry_stream_at(stage_fd, norm_name, in, fsize, NULL, buf) != 0) {
            rc = -1;
            break;
        }
        if (pad > 0 && skip_bytes(in, pad) != 0) {
            rc = -1;
            break;
        }
    }

    free(buf);
    fclose(in);
    (void)fsync(stage_fd);
    close(stage_fd);

    if (rc != 0 || !saw_eof_marker || (want_resign && !patched)) {
        rm_rf_dir(staging_dir);
        return -1;
    }

    /* Troca atômica staging -> dest_dir com backup e rollback em falha. */
    struct stat dst_st;
    if (lstat(clean_dest, &dst_st) == 0) {
        if (!S_ISDIR(dst_st.st_mode)) {
            rm_rf_dir(staging_dir);
            return -1;
        }
        char backup_dir[1060];
        int bn = snprintf(backup_dir, sizeof(backup_dir), "%s.bak.XXXXXX", clean_dest);
        if (bn < 0 || (size_t)bn >= sizeof(backup_dir) || !mkdtemp(backup_dir)) {
            rm_rf_dir(staging_dir);
            return -1;
        }
        (void)rmdir(backup_dir);
        if (rename(clean_dest, backup_dir) != 0) {
            rm_rf_dir(staging_dir);
            return -1;
        }
        if (rename(staging_dir, clean_dest) != 0) {
            (void)rename(backup_dir, clean_dest);
            rm_rf_dir(staging_dir);
            return -1;
        }
        fsync_parent_dir(clean_dest);
        rm_rf_dir(backup_dir);
        return 0;
    }

    if (rename(staging_dir, clean_dest) != 0) {
        rm_rf_dir(staging_dir);
        return -1;
    }
    fsync_parent_dir(clean_dest);
    return 0;
}
