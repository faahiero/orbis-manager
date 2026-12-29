#include "autosync.h"
#include "log.h"
#include "orbis_common.h"
#include "ps4_pfs.h"
#include "system_info.h"

#include "../autosync/archive.h"
#include "../autosync/config.h"
#include "../autosync/http_client.h"
#include "../autosync/resign_rules.h"
#include "../autosync/sfo.h"
#include "../autosync/sha256.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif

#define AS_MAX_SFO_BYTES       (256u * 1024u)
#define AS_MAX_EXTRACT_FILE    (256u * 1024u * 1024u)
#define AS_REMOTE_JSON_CAP     (512u * 1024u)
#define AS_VERSIONS_JSON_CAP   (256u * 1024u)
#define AS_HEALTH_JSON_CAP     4096u
#define AS_PATH_MAX            1024
#define AS_COPY_DEPTH_MAX      16
#define AS_SPACE_MARGIN_BYTES  (4ULL * 1024ULL * 1024ULL)
#define AS_JSON_MAX_DEPTH      64
#define AS_HELPER_DEFAULT_PORT 7079
#define AS_HELPER_MAX_DIRS     64

/* Lock order: always acquire g_io_lock strictly OUTSIDE g_as_lock. */
static pthread_mutex_t g_io_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_cfg_write_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_as_lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned int    g_tmp_slot_seq = 0;
static AutoSyncConfig  g_cfg;
static int             g_cfg_inited = 0;
static time_t          g_last_sync_ts = 0;
static char            g_last_error[192] = "";
static char            g_last_status[32] = "idle";

/* ---------- Path resolution ---------- */

#ifdef HOST_SIM
static void as_get_root(char *out, size_t out_len) {
    const char *env = getenv("ORBIS_ROOT");
    if (env && env[0] != '\0') {
        size_t len = strlen(env);
        while (len > 1 && env[len - 1] == '/') len--;
        if (len < out_len) {
            memcpy(out, env, len);
            out[len] = '\0';
            return;
        }
    }
    snprintf(out, out_len, ".");
}

static void as_config_dir(char *out, size_t out_len) {
    char root[AS_PATH_MAX];
    as_get_root(root, sizeof(root));
    snprintf(out, out_len, "%s/data/autosync", root);
}

static void as_config_path(char *out, size_t out_len) {
    char dir[AS_PATH_MAX];
    as_config_dir(dir, sizeof(dir));
    snprintf(out, out_len, "%s/config.ini", dir);
}

static void as_temp_dir(char *out, size_t out_len) {
    char dir[AS_PATH_MAX];
    as_config_dir(dir, sizeof(dir));
    snprintf(out, out_len, "%s/tmp", dir);
}

static void as_home_root(char *out, size_t out_len) {
    char root[AS_PATH_MAX];
    as_get_root(root, sizeof(root));
    snprintf(out, out_len, "%s/user/home", root);
}

static void as_save_dir(const char *user, const char *title_id, char *out, size_t out_len) {
    char root[AS_PATH_MAX];
    as_get_root(root, sizeof(root));
    snprintf(out, out_len, "%s/user/home/%s/savedata/%s", root, user, title_id);
}

static void as_savedata_parent(const char *user, char *out, size_t out_len) {
    char root[AS_PATH_MAX];
    as_get_root(root, sizeof(root));
    snprintf(out, out_len, "%s/user/home/%s/savedata", root, user);
}
#else
static void as_config_dir(char *out, size_t out_len) {
    snprintf(out, out_len, "/data/autosync");
}

static void as_config_path(char *out, size_t out_len) {
    snprintf(out, out_len, "%s", AUTOSYNC_DEFAULT_CONFIG_PATH);
}

static void as_temp_dir(char *out, size_t out_len) {
    snprintf(out, out_len, "/data/autosync/tmp");
}

static void as_home_root(char *out, size_t out_len) {
    snprintf(out, out_len, "/user/home");
}

static void as_save_dir(const char *user, const char *title_id, char *out, size_t out_len) {
    snprintf(out, out_len, "/user/home/%s/savedata/%s", user, title_id);
}

static void as_savedata_parent(const char *user, char *out, size_t out_len) {
    snprintf(out, out_len, "/user/home/%s/savedata", user);
}
#endif

/* ---------- Filesystem helpers ---------- */

static int mkdir_p(const char *path, mode_t mode) {
    if (!path || path[0] == '\0') return -1;
    char tmp[AS_PATH_MAX];
    int n = snprintf(tmp, sizeof(tmp), "%s", path);
    if (n < 0 || (size_t)n >= sizeof(tmp)) return -1;
    size_t len = (size_t)n;
    while (len > 1 && tmp[len - 1] == '/') tmp[--len] = '\0';

    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (tmp[0] != '\0') {
                if (mkdir(tmp, mode) != 0 && errno != EEXIST) {
                    return -1;
                }
                struct stat cst;
                if (lstat(tmp, &cst) != 0 || !S_ISDIR(cst.st_mode)) {
                    return -1;
                }
            }
            *p = '/';
        }
    }
    if (mkdir(tmp, mode) != 0 && errno != EEXIST) {
        return -1;
    }
    struct stat st;
    if (lstat(tmp, &st) != 0 || !S_ISDIR(st.st_mode)) {
        return -1;
    }
    return 0;
}

static int fsync_dir_path(const char *dir_path) {
    int fd = open(dir_path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (fd < 0) return -1;
    int rc = fsync(fd);
    close(fd);
    return rc;
}

static DIR *open_dir_nofollow(const char *dir_path) {
    int fd = open(dir_path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (fd < 0) return NULL;
    DIR *d = fdopendir(fd);
    if (!d) {
        close(fd);
        return NULL;
    }
    return d;
}

static int rm_rf_contents(const char *dir_path, int depth) {
    if (depth > AS_COPY_DEPTH_MAX) return -1;
    DIR *d = open_dir_nofollow(dir_path);
    if (!d) return -1;
    int rc = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char child[AS_PATH_MAX];
        int n = snprintf(child, sizeof(child), "%s/%s", dir_path, ent->d_name);
        if (n < 0 || (size_t)n >= sizeof(child)) {
            rc = -1;
            continue;
        }
        struct stat st;
        if (lstat(child, &st) != 0) {
            rc = -1;
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            if (rm_rf_contents(child, depth + 1) != 0) rc = -1;
            if (rmdir(child) != 0) rc = -1;
        } else {
            if (unlink(child) != 0) rc = -1;
        }
    }
    closedir(d);
    return rc;
}

static void rm_rf_all(const char *path) {
    if (!path || path[0] == '\0') return;
    struct stat st;
    if (lstat(path, &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        (void)rm_rf_contents(path, 0);
        (void)rmdir(path);
    } else {
        (void)unlink(path);
    }
}

static int copy_file_checked(const char *src, const char *dst, mode_t mode) {
    int in_fd = open(src, O_RDONLY | O_NOFOLLOW);
    if (in_fd < 0) return -1;

    struct stat st;
    if (fstat(in_fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(in_fd);
        return -1;
    }

    int out_fd = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, mode);
    if (out_fd < 0) {
        close(in_fd);
        return -1;
    }

    uint8_t *buf = malloc(STREAM_CHUNK);
    if (!buf) {
        close(in_fd);
        close(out_fd);
        unlink(dst);
        return -1;
    }

    int ok = 1;
    off_t total = 0;
    for (;;) {
        ssize_t r = read(in_fd, buf, STREAM_CHUNK);
        if (r < 0) {
            if (errno == EINTR) continue;
            ok = 0;
            break;
        }
        if (r == 0) break;
        ssize_t off = 0;
        while (off < r) {
            ssize_t w = write(out_fd, buf + off, (size_t)(r - off));
            if (w < 0) {
                if (errno == EINTR) continue;
                ok = 0;
                break;
            }
            off += w;
        }
        if (!ok) break;
        total += r;
    }

    free(buf);
    close(in_fd);

    if (ok && total != st.st_size) ok = 0;
    if (ok && fsync(out_fd) != 0) ok = 0;
    if (close(out_fd) != 0) ok = 0;

    if (!ok) {
        unlink(dst);
        return -1;
    }
    return 0;
}

static int copy_dir_checked(const char *src_dir, const char *dst_dir, int depth) {
    if (depth > AS_COPY_DEPTH_MAX) return -1;
    DIR *d = open_dir_nofollow(src_dir);
    if (!d) return -1;
    if (mkdir_p(dst_dir, 0755) != 0) {
        closedir(d);
        return -1;
    }

    int rc = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char s_full[AS_PATH_MAX], d_full[AS_PATH_MAX];
        int sn = snprintf(s_full, sizeof(s_full), "%s/%s", src_dir, ent->d_name);
        int dn = snprintf(d_full, sizeof(d_full), "%s/%s", dst_dir, ent->d_name);
        if (sn < 0 || (size_t)sn >= sizeof(s_full) || dn < 0 || (size_t)dn >= sizeof(d_full)) {
            rc = -1;
            break;
        }
        struct stat st;
        if (lstat(s_full, &st) != 0 || S_ISLNK(st.st_mode)) {
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            if (copy_dir_checked(s_full, d_full, depth + 1) != 0) {
                rc = -1;
                break;
            }
        } else if (S_ISREG(st.st_mode)) {
            mode_t fmode = (strcmp(ent->d_name, "keystone") == 0) ? 0770 : 0775;
            if (copy_file_checked(s_full, d_full, fmode) != 0) {
                rc = -1;
                break;
            }
        }
    }
    closedir(d);
    (void)fsync_dir_path(dst_dir);
    return rc;
}

static int dir_total_bytes(const char *dir_path, int depth, unsigned long long *out_bytes) {
    if (depth > AS_COPY_DEPTH_MAX) return -1;
    DIR *d = open_dir_nofollow(dir_path);
    if (!d) return -1;

    int rc = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char child[AS_PATH_MAX];
        int n = snprintf(child, sizeof(child), "%s/%s", dir_path, ent->d_name);
        if (n < 0 || (size_t)n >= sizeof(child)) {
            rc = -1;
            break;
        }
        struct stat st;
        if (lstat(child, &st) != 0 || S_ISLNK(st.st_mode)) continue;
        if (S_ISDIR(st.st_mode)) {
            if (dir_total_bytes(child, depth + 1, out_bytes) != 0) {
                rc = -1;
                break;
            }
        } else if (S_ISREG(st.st_mode) && st.st_size > 0) {
            unsigned long long sz = (unsigned long long)st.st_size;
            if (sz > UINT64_MAX - *out_bytes) {
                rc = -1;
                break;
            }
            *out_bytes += sz;
        }
    }
    closedir(d);
    return rc;
}

static int has_free_space(const char *path, unsigned long long needed_bytes) {
    struct statvfs vfs;
    if (statvfs(path, &vfs) != 0) return 1; /* if statvfs unsupported, do not block restore */
    unsigned long long blk = vfs.f_frsize ? (unsigned long long)vfs.f_frsize
                                          : (unsigned long long)vfs.f_bsize;
    if (blk == 0) return 1;
    unsigned long long avail = 0;
    if ((unsigned long long)vfs.f_bavail > UINT64_MAX / blk) {
        avail = UINT64_MAX;
    } else {
        avail = (unsigned long long)vfs.f_bavail * blk;
    }
    unsigned long long extra = AS_SPACE_MARGIN_BYTES + (needed_bytes / 10ULL);
    if (needed_bytes > UINT64_MAX - extra) return 0;
    return (avail >= needed_bytes + extra) ? 1 : 0;
}

static int read_file_bounded(const char *path, uint8_t **out_buf, size_t *out_size, size_t max_bytes) {
    *out_buf = NULL;
    *out_size = 0;
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || (size_t)st.st_size > max_bytes) {
        close(fd);
        return -1;
    }
    size_t sz = (size_t)st.st_size;
    uint8_t *buf = malloc(sz);
    if (!buf) {
        close(fd);
        return -1;
    }
    size_t pos = 0;
    while (pos < sz) {
        ssize_t r = read(fd, buf + pos, sz - pos);
        if (r < 0) {
            if (errno == EINTR) continue;
            free(buf);
            close(fd);
            return -1;
        }
        if (r == 0) break;
        pos += (size_t)r;
    }
    close(fd);
    if (pos != sz) {
        free(buf);
        return -1;
    }
    *out_buf = buf;
    *out_size = sz;
    return 0;
}

static int write_file_atomic(const char *path, const void *data, size_t len, mode_t mode) {
    char tmp[AS_PATH_MAX + 32];
    int n = snprintf(tmp, sizeof(tmp), "%s.tmp.XXXXXX", path);
    if (n < 0 || (size_t)n >= sizeof(tmp)) return -1;
    int fd = mkstemp(tmp);
    if (fd < 0) return -1;
    (void)fchmod(fd, mode);

    const uint8_t *p = (const uint8_t *)data;
    size_t written = 0;
    int ok = 1;
    while (written < len) {
        ssize_t w = write(fd, p + written, len - written);
        if (w < 0) {
            if (errno == EINTR) continue;
            ok = 0;
            break;
        }
        written += (size_t)w;
    }
    if (ok && fsync(fd) != 0) ok = 0;
    if (close(fd) != 0) ok = 0;
    if (!ok || rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    char parent[AS_PATH_MAX];
    snprintf(parent, sizeof(parent), "%s", path);
    char *sl = strrchr(parent, '/');
    if (sl) {
        if (sl == parent) parent[1] = '\0';
        else *sl = '\0';
        (void)fsync_dir_path(parent);
    }
    return 0;
}

static int ensure_temp_dir(char *out, size_t out_len) {
    char cfg_dir[AS_PATH_MAX];
    as_config_dir(cfg_dir, sizeof(cfg_dir));
    if (mkdir_p(cfg_dir, 0700) != 0) return -1;
    as_temp_dir(out, out_len);
    if (mkdir_p(out, 0700) != 0) return -1;
    return 0;
}

/* ---------- Validation helpers ---------- */

static int is_valid_user_id(const char *user) {
    if (!user || user[0] == '\0') return 0;
    size_t len = strlen(user);
    if (len > 16) return 0;
    for (size_t i = 0; i < len; i++) {
        if (!isxdigit((unsigned char)user[i])) return 0;
    }
    return 1;
}

static int is_valid_save_title_id(const char *tid) {
    if (!is_valid_title_id(tid, 9, 9)) return 0;
    if (strncasecmp(tid, "sce_", 4) == 0) return 0;
    return autosync_is_valid_title_id(tid) ? 1 : 0;
}

static int is_valid_version_id(const char *ver) {
    if (!ver || ver[0] == '\0') return 1;
    size_t len = strlen(ver);
    if (len >= 128) return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)ver[i];
        if (c < 0x20 || c == 0x7f || c == '/' || c == '\\') return 0;
    }
    if (strstr(ver, "..") != NULL) return 0;
    return 1;
}

static int has_control_chars(const char *s) {
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p < 0x20 || *p == 0x7f) return 1;
    }
    return 0;
}

static int has_ws_or_control(const char *s) {
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p <= 0x20 || *p == 0x7f) return 1;
    }
    return 0;
}

static int parse_strict_int(const char *s, int min_v, int max_v, int *out) {
    if (!s || s[0] == '\0') return 0;
    for (const char *p = s; *p; p++) {
        if (*p < '0' || *p > '9') return 0;
    }
    errno = 0;
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0' || v < min_v || v > max_v) return 0;
    *out = (int)v;
    return 1;
}

static int is_uniform_aid(const uint8_t aid[8], uint8_t val) {
    for (int i = 0; i < 8; i++) {
        if (aid[i] != val) return 0;
    }
    return 1;
}

static int parse_valid_aid_hex(const char *hex, uint8_t out_le[8], char out_norm[17]) {
    if (!hex || hex[0] == '\0') return -1;
    uint8_t aid[8];
    if (autosync_hex_to_aid_le(hex, aid) != 0) return -1;
    if (is_uniform_aid(aid, 0x00) || is_uniform_aid(aid, 0xFF)) return -1;
    if (out_le) memcpy(out_le, aid, 8);
    if (out_norm) autosync_aid_le_to_hex(aid, out_norm);
    return 0;
}

static int get_param_either(const char *req, const char *body, const char *key, char *out, size_t out_len) {
    if (body && body[0] != '\0' && extract_form_param(body, key, out, out_len) == 0) {
        return 0;
    }
    if (req && req[0] != '\0' && extract_query_param(req, key, out, out_len) == 0) {
        return 0;
    }
    out[0] = '\0';
    return -1;
}

static int is_title_running(const char *title_id) {
    char active[64] = "";
    sys_get_active_title(active, sizeof(active));
    size_t tlen = strlen(title_id);
    return (tlen > 0 && strncmp(active, title_id, tlen) == 0 &&
            (active[tlen] == '\0' || active[tlen] == ' '));
}

/* ---------- Strict JSON value validator ---------- */

typedef struct {
    const char *s;
    size_t len;
    size_t pos;
} JsonParser;

static void json_skip_ws(JsonParser *p) {
    while (p->pos < p->len) {
        char c = p->s[p->pos];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') p->pos++;
        else break;
    }
}

static bool json_parse_string(JsonParser *p) {
    if (p->pos >= p->len || p->s[p->pos] != '"') return false;
    p->pos++;
    while (p->pos < p->len) {
        unsigned char c = (unsigned char)p->s[p->pos++];
        if (c == '"') return true;
        if (c < 0x20u) return false;
        if (c == '\\') {
            if (p->pos >= p->len) return false;
            unsigned char e = (unsigned char)p->s[p->pos++];
            switch (e) {
                case '"': case '\\': case '/':
                case 'b': case 'f': case 'n': case 'r': case 't':
                    break;
                case 'u':
                    for (int i = 0; i < 4; i++) {
                        if (p->pos >= p->len || !isxdigit((unsigned char)p->s[p->pos])) {
                            return false;
                        }
                        p->pos++;
                    }
                    break;
                default:
                    return false;
            }
        }
    }
    return false;
}

static bool json_parse_number(JsonParser *p) {
    if (p->pos < p->len && p->s[p->pos] == '-') p->pos++;
    if (p->pos >= p->len) return false;
    if (p->s[p->pos] == '0') {
        p->pos++;
    } else if (p->s[p->pos] >= '1' && p->s[p->pos] <= '9') {
        while (p->pos < p->len && p->s[p->pos] >= '0' && p->s[p->pos] <= '9') p->pos++;
    } else {
        return false;
    }
    if (p->pos < p->len && p->s[p->pos] == '.') {
        p->pos++;
        if (p->pos >= p->len || p->s[p->pos] < '0' || p->s[p->pos] > '9') return false;
        while (p->pos < p->len && p->s[p->pos] >= '0' && p->s[p->pos] <= '9') p->pos++;
    }
    if (p->pos < p->len && (p->s[p->pos] == 'e' || p->s[p->pos] == 'E')) {
        p->pos++;
        if (p->pos < p->len && (p->s[p->pos] == '+' || p->s[p->pos] == '-')) p->pos++;
        if (p->pos >= p->len || p->s[p->pos] < '0' || p->s[p->pos] > '9') return false;
        while (p->pos < p->len && p->s[p->pos] >= '0' && p->s[p->pos] <= '9') p->pos++;
    }
    return true;
}

static bool json_parse_literal(JsonParser *p, const char *lit, size_t lit_len) {
    if (p->len - p->pos < lit_len) return false;
    if (memcmp(p->s + p->pos, lit, lit_len) != 0) return false;
    p->pos += lit_len;
    return true;
}

static bool json_parse_value(JsonParser *p, int depth) {
    if (depth > AS_JSON_MAX_DEPTH) return false;
    json_skip_ws(p);
    if (p->pos >= p->len) return false;
    char c = p->s[p->pos];
    if (c == '"') return json_parse_string(p);
    if (c == '{') {
        p->pos++;
        json_skip_ws(p);
        if (p->pos < p->len && p->s[p->pos] == '}') {
            p->pos++;
            return true;
        }
        for (;;) {
            json_skip_ws(p);
            if (!json_parse_string(p)) return false;
            json_skip_ws(p);
            if (p->pos >= p->len || p->s[p->pos] != ':') return false;
            p->pos++;
            if (!json_parse_value(p, depth + 1)) return false;
            json_skip_ws(p);
            if (p->pos >= p->len) return false;
            if (p->s[p->pos] == '}') {
                p->pos++;
                return true;
            }
            if (p->s[p->pos] != ',') return false;
            p->pos++;
        }
    }
    if (c == '[') {
        p->pos++;
        json_skip_ws(p);
        if (p->pos < p->len && p->s[p->pos] == ']') {
            p->pos++;
            return true;
        }
        for (;;) {
            if (!json_parse_value(p, depth + 1)) return false;
            json_skip_ws(p);
            if (p->pos >= p->len) return false;
            if (p->s[p->pos] == ']') {
                p->pos++;
                return true;
            }
            if (p->s[p->pos] != ',') return false;
            p->pos++;
        }
    }
    if (c == 't') return json_parse_literal(p, "true", 4);
    if (c == 'f') return json_parse_literal(p, "false", 5);
    if (c == 'n') return json_parse_literal(p, "null", 4);
    if (c == '-' || (c >= '0' && c <= '9')) return json_parse_number(p);
    return false;
}

static bool is_valid_json_value(const char *s, size_t len) {
    if (!s || len == 0) return false;
    if (memchr(s, '\0', len) != NULL) return false;
    JsonParser p = { s, len, 0 };
    if (!json_parse_value(&p, 0)) return false;
    json_skip_ws(&p);
    return p.pos == p.len;
}

/* ---------- Config state & persistence ---------- */

static void ensure_inited(void) {
    pthread_mutex_lock(&g_as_lock);
    if (!g_cfg_inited) {
        char path[AS_PATH_MAX];
        as_config_path(path, sizeof(path));
        autosync_config_load(&g_cfg, path);
        g_cfg_inited = 1;
    }
    pthread_mutex_unlock(&g_as_lock);
}

static void get_cfg_copy(AutoSyncConfig *out) {
    ensure_inited();
    pthread_mutex_lock(&g_as_lock);
    *out = g_cfg;
    pthread_mutex_unlock(&g_as_lock);
}

int autosync_get_server_ip(char *out, size_t out_len) {
    if (!out || out_len == 0) return -1;
    out[0] = '\0';
    AutoSyncConfig cfg;
    get_cfg_copy(&cfg);
    if (cfg.server_ip[0] == '\0' || strlen(cfg.server_ip) >= out_len) return -1;
    snprintf(out, out_len, "%s", cfg.server_ip);
    return 0;
}

static void set_sync_status(int ok, const char *status, const char *err_msg) {
    pthread_mutex_lock(&g_as_lock);
    if (ok) {
        g_last_sync_ts = time(NULL);
        g_last_error[0] = '\0';
    } else if (err_msg) {
        snprintf(g_last_error, sizeof(g_last_error), "%s", err_msg);
    }
    if (status) {
        snprintf(g_last_status, sizeof(g_last_status), "%s", status);
    }
    pthread_mutex_unlock(&g_as_lock);
}

static int save_config_atomic(const AutoSyncConfig *cfg) {
    char dir[AS_PATH_MAX], path[AS_PATH_MAX];
    as_config_dir(dir, sizeof(dir));
    if (mkdir_p(dir, 0700) != 0) return -1;
    as_config_path(path, sizeof(path));

    char buf[1024];
    int n = snprintf(
        buf, sizeof(buf),
        "server_ip=%s\n"
        "server_port=%d\n"
        "console_name=%s\n"
        "api_token=%s\n"
        "poll_interval_sec=%d\n"
        "socket_timeout_sec=%d\n"
        "enabled=%d\n",
        cfg->server_ip,
        cfg->server_port,
        cfg->console_name,
        cfg->api_token,
        cfg->poll_interval_sec,
        cfg->socket_timeout_sec,
        cfg->enabled ? 1 : 0);
    if (n < 0 || (size_t)n >= sizeof(buf)) return -1;
    return write_file_atomic(path, buf, (size_t)n, 0600);
}

static void send_config_json(int client_fd) {
    ensure_inited();
    AutoSyncConfig cfg;
    time_t last_ts;
    char last_err[192], last_st[32];

    pthread_mutex_lock(&g_as_lock);
    cfg = g_cfg;
    last_ts = g_last_sync_ts;
    snprintf(last_err, sizeof(last_err), "%s", g_last_error);
    snprintf(last_st, sizeof(last_st), "%s", g_last_status);
    pthread_mutex_unlock(&g_as_lock);

    char esc_ip[128], esc_name[128], esc_err[384], esc_st[64];
    json_escape(cfg.server_ip, esc_ip, sizeof(esc_ip));
    json_escape(cfg.console_name, esc_name, sizeof(esc_name));
    json_escape(last_err, esc_err, sizeof(esc_err));
    json_escape(last_st, esc_st, sizeof(esc_st));

    char resp[1280];
    snprintf(
        resp, sizeof(resp),
        "{\"ok\":true,\"enabled\":%s,\"server_ip\":\"%s\",\"server_port\":%d,"
        "\"console_name\":\"%s\",\"has_token\":%s,\"poll_interval_sec\":%d,"
        "\"socket_timeout_sec\":%d,\"last_sync_ts\":%ld,"
        "\"last_error\":\"%s\",\"last_status\":\"%s\"}",
        cfg.enabled ? "true" : "false",
        esc_ip,
        cfg.server_port,
        esc_name,
        cfg.api_token[0] != '\0' ? "true" : "false",
        cfg.poll_interval_sec,
        cfg.socket_timeout_sec,
        (long)last_ts,
        esc_err,
        esc_st);
    send_http_json(client_fd, "200 OK", resp);
}

static void send_error_json(int client_fd, const char *http_status, int code, const char *msg) {
    char esc[384], resp[512];
    json_escape(msg ? msg : "Erro interno", esc, sizeof(esc));
    if (code != 0) {
        snprintf(resp, sizeof(resp), "{\"ok\":false,\"code\":%d,\"error\":\"%s\"}", code, esc);
    } else {
        snprintf(resp, sizeof(resp), "{\"ok\":false,\"error\":\"%s\"}", esc);
    }
    send_http_json(client_fd, http_status, resp);
}

static const char *map_remote_http_status(int http_code) {
    if (http_code == 401) return "401 Unauthorized";
    if (http_code == 403) return "403 Forbidden";
    if (http_code == 404) return "404 Not Found";
    if (http_code == 409) return "409 Conflict";
    return "502 Bad Gateway";
}

/* ---------- SFO & Account ID helpers ---------- */

static int find_sfo_in_dir(const char *dir, char *out_path, size_t out_len) {
    char cand[AS_PATH_MAX];
    snprintf(cand, sizeof(cand), "%s/sce_sys/param.sfo", dir);
    struct stat st;
    if (lstat(cand, &st) == 0 && S_ISREG(st.st_mode)) {
        snprintf(out_path, out_len, "%s", cand);
        return 0;
    }
    snprintf(cand, sizeof(cand), "%s/param.sfo", dir);
    if (lstat(cand, &st) == 0 && S_ISREG(st.st_mode)) {
        snprintf(out_path, out_len, "%s", cand);
        return 0;
    }
    return -1;
}

static void read_sfo_metadata(const char *save_dir, const char *title_id,
                              bool *out_decrypted, char *game_name, size_t name_len,
                              char *app_ver, size_t ver_len) {
    *out_decrypted = false;
    game_name[0] = '\0';
    app_ver[0] = '\0';

    char sfo_path[AS_PATH_MAX];
    if (find_sfo_in_dir(save_dir, sfo_path, sizeof(sfo_path)) == 0) {
        *out_decrypted = true;
        uint8_t *buf = NULL;
        size_t sz = 0;
        if (read_file_bounded(sfo_path, &buf, &sz, AS_MAX_SFO_BYTES) == 0) {
            AutoSyncSfoInfo info;
            if (autosync_sfo_parse(buf, sz, &info) == 0) {
                if (info.maintitle[0] != '\0') snprintf(game_name, name_len, "%s", info.maintitle);
                else if (info.title[0] != '\0') snprintf(game_name, name_len, "%s", info.title);
                if (info.app_ver[0] != '\0') snprintf(app_ver, ver_len, "%s", info.app_ver);
            }
            free(buf);
        }
        if (game_name[0] == '\0') snprintf(game_name, name_len, "%s", title_id);
        return;
    }

    /* Raw PFS save (no sce_sys/param.sfo inside save dir): try installed app metadata. */
    const char *app_sfo_fmts[] = {
#ifdef HOST_SIM
        "%s/system_data/priv/appmeta/%s/param.sfo",
        "%s/user/appmeta/%s/param.sfo",
        "%s/user/app/%s/sce_sys/param.sfo",
#else
        "/system_data/priv/appmeta/%s/param.sfo",
        "/user/appmeta/%s/param.sfo",
        "/user/app/%s/sce_sys/param.sfo",
#endif
    };
#ifdef HOST_SIM
    char root[AS_PATH_MAX];
    as_get_root(root, sizeof(root));
#endif
    for (size_t i = 0; i < sizeof(app_sfo_fmts) / sizeof(app_sfo_fmts[0]); i++) {
        char app_sfo[AS_PATH_MAX];
#ifdef HOST_SIM
        snprintf(app_sfo, sizeof(app_sfo), app_sfo_fmts[i], root, title_id);
#else
        snprintf(app_sfo, sizeof(app_sfo), app_sfo_fmts[i], title_id);
#endif
        uint8_t *buf = NULL;
        size_t sz = 0;
        if (read_file_bounded(app_sfo, &buf, &sz, AS_MAX_SFO_BYTES) == 0) {
            AutoSyncSfoInfo info;
            if (autosync_sfo_parse(buf, sz, &info) == 0) {
                if (game_name[0] == '\0') {
                    if (info.title[0] != '\0') snprintf(game_name, name_len, "%s", info.title);
                    else if (info.maintitle[0] != '\0') snprintf(game_name, name_len, "%s", info.maintitle);
                }
                if (app_ver[0] == '\0' && info.app_ver[0] != '\0') {
                    snprintf(app_ver, ver_len, "%s", info.app_ver);
                }
            }
            free(buf);
            if (game_name[0] != '\0' && app_ver[0] != '\0') {
                return;
            }
        }
    }
    if (game_name[0] == '\0') {
        snprintf(game_name, name_len, "%s", title_id);
    }
}

#ifndef HOST_SIM
#define SCE_USER_SERVICE_ERR_ALREADY_INITED ((int32_t)0x80960003)

extern int32_t sceUserServiceInitialize(const void *initParams);
extern int32_t sceUserServiceGetNpAccountId(uint32_t userId, uint64_t *accountId);

static pthread_mutex_t g_us_lock = PTHREAD_MUTEX_INITIALIZER;
static int             g_us_inited = 0;

static int ensure_user_service_ready(void) {
    pthread_mutex_lock(&g_us_lock);
    if (!g_us_inited) {
        int32_t rc = sceUserServiceInitialize(NULL);
        if (rc == 0 || rc == SCE_USER_SERVICE_ERR_ALREADY_INITED) {
            g_us_inited = 1;
        } else {
            pthread_mutex_unlock(&g_us_lock);
            return -1;
        }
    }
    pthread_mutex_unlock(&g_us_lock);
    return 0;
}
#endif

static int resolve_target_account_id(const char *user_hex, const char *target_dir,
                                     uint8_t out_le[8], char out_hex[17], bool *out_is_offline) {
    if (out_is_offline) *out_is_offline = false;
    /* 1. Try existing local save's PARAM.SFO ACCOUNT_ID. */
    char sfo_path[AS_PATH_MAX];
    if (find_sfo_in_dir(target_dir, sfo_path, sizeof(sfo_path)) == 0) {
        uint8_t *buf = NULL;
        size_t sz = 0;
        if (read_file_bounded(sfo_path, &buf, &sz, AS_MAX_SFO_BYTES) == 0) {
            AutoSyncSfoInfo info;
            int ok = 0;
            if (autosync_sfo_parse(buf, sz, &info) == 0 && info.has_account_id) {
                if (parse_valid_aid_hex(info.account_id_hex, out_le, out_hex) == 0) {
                    ok = 1;
                } else if (strcmp(info.account_id_hex, "0000000000000000") == 0) {
                    if (out_le) memset(out_le, 0, 8);
                    if (out_hex) snprintf(out_hex, 17, "0000000000000000");
                    if (out_is_offline) *out_is_offline = true;
                    ok = 2;
                }
            }
            free(buf);
            if (ok == 1) return 1;
            if (ok == 2) return 0;
        }
    }

#ifndef HOST_SIM
    /* 2. On real PS4, query linked libSceUserService (-lSceUserService).
     *    NOTE: dlopen() of libSceUserService.sprx crashes inside elfldr payloads. */
    char *end = NULL;
    errno = 0;
    unsigned long uid = strtoul(user_hex, &end, 16);
    if (errno == 0 && end && *end == '\0' && uid <= 0xFFFFFFFFul &&
        ensure_user_service_ready() == 0) {
        uint64_t aid = 0;
        if (sceUserServiceGetNpAccountId((uint32_t)uid, &aid) == 0) {
            if (aid == 0) {
                if (out_le) memset(out_le, 0, 8);
                if (out_hex) snprintf(out_hex, 17, "0000000000000000");
                if (out_is_offline) *out_is_offline = true;
                return 0;
            }
            if (aid != ~0ULL) {
                uint8_t aid_le[8];
                for (int i = 0; i < 8; i++) {
                    aid_le[i] = (uint8_t)((aid >> (i * 8)) & 0xFFu);
                }
                if (!is_uniform_aid(aid_le, 0x00) && !is_uniform_aid(aid_le, 0xFF)) {
                    if (out_le) memcpy(out_le, aid_le, 8);
                    if (out_hex) autosync_aid_le_to_hex(aid_le, out_hex);
                    return 1;
                }
            }
        }
    }
#else
    (void)user_hex;
    const char *mock_off = getenv("ORBIS_MOCK_OFFLINE");
    if (mock_off && strcmp(mock_off, "1") == 0) {
        if (out_le) memset(out_le, 0, 8);
        if (out_hex) snprintf(out_hex, 17, "0000000000000000");
        if (out_is_offline) *out_is_offline = true;
        return 0;
    }
#endif
    return -1;
}

static uint64_t aid_le_to_u64(const uint8_t aid_le[8]) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) {
        v |= ((uint64_t)aid_le[i]) << (i * 8);
    }
    return v;
}

static int is_valid_save_dir_name(const char *s) {
    if (!s || s[0] == '\0') return 0;
    size_t len = strlen(s);
    if (len > 31) return 0;
    if (strstr(s, "..") != NULL) return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            return 0;
        }
    }
    return 1;
}

static int is_valid_server_host(const char *s) {
    if (!s || s[0] == '\0' || strlen(s) > 253 || has_ws_or_control(s)) return 0;

    struct in_addr v4;
    if (inet_pton(AF_INET, s, &v4) == 1) {
#ifndef HOST_SIM
        uint32_t h = ntohl(v4.s_addr);
        if ((h >> 24) == 127u || h == 0u) return 0;
#endif
        return 1;
    }

    struct in6_addr v6;
    if (inet_pton(AF_INET6, s, &v6) == 1) {
#ifndef HOST_SIM
        if (IN6_IS_ADDR_LOOPBACK(&v6) || IN6_IS_ADDR_UNSPECIFIED(&v6)) return 0;
        if (IN6_IS_ADDR_V4MAPPED(&v6) && v6.s6_addr[12] == 127u) return 0;
#endif
        return 1;
    }

    /* RFC 1123 hostname */
    size_t len = strlen(s);
    if (s[0] == '.' || s[len - 1] == '.') return 0;
#ifndef HOST_SIM
    if (strcasecmp(s, "localhost") == 0) return 0;
#endif
    size_t label_len = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '.') {
            if (label_len == 0 || label_len > 63 || s[i - 1] == '-') return 0;
            label_len = 0;
        } else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                   (c >= '0' && c <= '9') || c == '-') {
            if (label_len == 0 && c == '-') return 0;
            label_len++;
            if (label_len > 63) return 0;
        } else {
            return 0;
        }
    }
    if (label_len == 0 || s[len - 1] == '-') return 0;
    return 1;
}

/* ---------- Loopback save-mount helper client (orbis_save_helper.prx) ---------- */
#ifdef ORBIS_ENABLE_LEGACY_HELPER

static int as_helper_port(void) {
#ifdef HOST_SIM
    const char *env = getenv("AUTOSYNC_HELPER_PORT");
    if (env && env[0] != '\0') {
        int p = 0;
        if (parse_strict_int(env, 1, 65535, &p)) return p;
    }
#endif
    return AS_HELPER_DEFAULT_PORT;
}

static int is_valid_mp_name(const char *s) {
    if (!s || s[0] == '\0') return 0;
    size_t len = strlen(s);
    if (len > 15) return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_')) {
            return 0;
        }
    }
    return 1;
}

static int is_safe_helper_fs_path(const char *p) {
    if (!p || p[0] != '/') return 0;
    size_t len = strlen(p);
    if (len < 2 || len >= AS_PATH_MAX) return 0;
    if (strstr(p, "..") != NULL || strchr(p, '\\') != NULL) return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)p[i];
        if (c <= 0x20 || c == 0x7f) return 0;
    }
    return 1;
}

static int helper_exchange(const char *cmd, int timeout_sec, char *resp, size_t resp_cap) {
    if (!cmd || !resp || resp_cap < 2) return -1;
    resp[0] = '\0';

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;

    struct timeval tv = { .tv_sec = timeout_sec > 0 ? timeout_sec : 2, .tv_usec = 0 };
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)as_helper_port());
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }

    size_t clen = strlen(cmd);
    size_t sent = 0;
    while (sent < clen) {
        ssize_t w = send(fd, cmd + sent, clen - sent, 0);
        if (w < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        if (w == 0) {
            close(fd);
            return -1;
        }
        sent += (size_t)w;
    }

    size_t pos = 0;
    while (pos + 1 < resp_cap) {
        ssize_t r = recv(fd, resp + pos, resp_cap - 1 - pos, 0);
        if (r < 0) {
            if (errno == EINTR) continue;
            if (pos == 0) {
                close(fd);
                return -1;
            }
            break;
        }
        if (r == 0) break;
        pos += (size_t)r;
    }
    resp[pos] = '\0';
    close(fd);
    return (pos > 0) ? (int)pos : -1;
}

static int helper_ping(char *proc_out, size_t proc_cap) {
    if (proc_out && proc_cap > 0) proc_out[0] = '\0';
    char resp[256];
    if (helper_exchange("PING\n", 1, resp, sizeof(resp)) <= 0) return 0;
    if (strncmp(resp, "OK PONG", 7) != 0) return 0;
    if (proc_out && proc_cap > 0) {
        const char *p = strstr(resp, "proc=");
        if (p) {
            p += 5;
            size_t i = 0;
            while (p[i] && p[i] != ' ' && p[i] != '\r' && p[i] != '\n' && i + 1 < proc_cap) {
                proc_out[i] = p[i];
                i++;
            }
            proc_out[i] = '\0';
        }
    }
    return 1;
}

static int helper_search_dirs(const char *user, const char *title_id,
                              char out_dirs[][32], int max_dirs, int *out_count) {
    *out_count = 0;
    if (!is_valid_user_id(user) || !is_valid_save_title_id(title_id) || max_dirs <= 0) return -1;
    char cmd[96], resp[4096];
    snprintf(cmd, sizeof(cmd), "SEARCH %s %s\n", user, title_id);
    if (helper_exchange(cmd, 5, resp, sizeof(resp)) <= 0) return -1;
    if (strncmp(resp, "OK ", 3) != 0) return -1;

    char *saveptr = NULL;
    char *line = strtok_r(resp, "\r\n", &saveptr);
    if (!line) return -1;
    int count = 0;
    while ((line = strtok_r(NULL, "\r\n", &saveptr)) != NULL) {
        if (strcmp(line, "END") == 0) break;
        if (is_valid_save_dir_name(line) && count < max_dirs) {
            snprintf(out_dirs[count], 32, "%s", line);
            count++;
        }
    }
    *out_count = count;
    return 0;
}

static int helper_mount(const char *user, const char *title_id, const char *dir_name,
                        const char *mode, unsigned long long blocks,
                        char *out_mp, size_t mp_cap,
                        char *out_path, size_t path_cap) {
    out_mp[0] = '\0';
    out_path[0] = '\0';
    if (!is_valid_user_id(user) || !is_valid_save_title_id(title_id) ||
        !is_valid_save_dir_name(dir_name) || !mode) {
        return -1;
    }
    char cmd[160], resp[1024];
    snprintf(cmd, sizeof(cmd), "MOUNT %s %s %s %s %llu\n",
             user, title_id, dir_name, mode, blocks);
    if (helper_exchange(cmd, 10, resp, sizeof(resp)) <= 0) return -1;
    if (strncmp(resp, "OK ", 3) != 0) {
        orbis_log_add("AUTOSYNC", "Helper MOUNT %s/%s/%s (%s) falhou: %s",
                      user, title_id, dir_name, mode, resp);
        return -1;
    }

    char mp[32] = "", fpath[AS_PATH_MAX] = "";
    if (sscanf(resp, "OK %31s %1023s", mp, fpath) != 2 ||
        !is_valid_mp_name(mp) || !is_safe_helper_fs_path(fpath)) {
        return -1;
    }
    snprintf(out_mp, mp_cap, "%s", mp);
    snprintf(out_path, path_cap, "%s", fpath);
    return 0;
}

static void helper_umount(const char *mp) {
    if (!mp || !is_valid_mp_name(mp)) return;
    char cmd[64], resp[256];
    snprintf(cmd, sizeof(cmd), "UMOUNT %s\n", mp);
    if (helper_exchange(cmd, 5, resp, sizeof(resp)) <= 0 || strncmp(resp, "OK", 2) != 0) {
        orbis_log_add("AUTOSYNC", "Aviso: Helper UMOUNT %s retornou falha", mp);
    }
}
#endif /* ORBIS_ENABLE_LEGACY_HELPER */

/* ---------- Core backup logic ---------- */

static int do_backup_save(const char *user, const char *title_id,
                          const char *requested_dir,
                          char *out_sha256, size_t sha_len,
                          unsigned long long *out_bytes,
                          bool *out_decrypted,
                          int *out_http_status,
                          char *out_dir_name, size_t dir_name_len,
                          char *out_err, size_t err_len) {
    *out_bytes = 0;
    *out_decrypted = false;
    *out_http_status = 0;
    out_sha256[0] = '\0';
    if (out_dir_name && dir_name_len > 0) snprintf(out_dir_name, dir_name_len, "%s", title_id);
    out_err[0] = '\0';

    AutoSyncConfig cfg;
    get_cfg_copy(&cfg);

    char save_dir[AS_PATH_MAX];
    as_save_dir(user, title_id, save_dir, sizeof(save_dir));
    struct stat st;
    if (lstat(save_dir, &st) != 0) {
        snprintf(out_err, err_len, "Save local nao encontrado");
        return -1;
    }
    if (S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode)) {
        snprintf(out_err, err_len, "Caminho de save invalido (symlink ou nao-diretorio)");
        return -1;
    }

    char tmp_dir[AS_PATH_MAX];
    if (ensure_temp_dir(tmp_dir, sizeof(tmp_dir)) != 0) {
        snprintf(out_err, err_len, "Falha ao criar diretorio temporario");
        return -1;
    }

    char tar_path[AS_PATH_MAX + 64];
    snprintf(tar_path, sizeof(tar_path), "%s/bkp_%s_%s.tar.XXXXXX", tmp_dir, user, title_id);
    int tmp_fd = mkstemp(tar_path);
    if (tmp_fd < 0) {
        snprintf(out_err, err_len, "Falha ao criar arquivo temporario");
        return -1;
    }
    close(tmp_fd);

    int rc = -1;
    bool used_pfs = false;
    char pfs_mount_path[AS_PATH_MAX] = "";
    int pfs_handle = 0;
#ifdef ORBIS_ENABLE_LEGACY_HELPER
    bool used_helper = false;
    char helper_mp[32] = "";
    char helper_path[AS_PATH_MAX] = "";
#endif
    char chosen_dir[32] = "";
    snprintf(chosen_dir, sizeof(chosen_dir), "%s", title_id);

    /* 1. Prefer native PFS mount (/dev/sbl_srv + libSceFsInternalForVsh.sprx). */
    if (ps4_pfs_is_available()) {
        bool has_explicit_dir = (requested_dir && requested_dir[0] != '\0');
        char req_d[32] = "";
        if (has_explicit_dir) {
            if (!is_valid_save_dir_name(requested_dir)) {
                snprintf(out_err, err_len, "dir_name invalido");
                goto cleanup;
            }
            if (ps4_pfs_slot_exists(user, title_id, requested_dir)) {
                snprintf(req_d, sizeof(req_d), "%s", requested_dir);
            } else {
                orbis_log_add("AUTOSYNC", "Slot %s nao encontrado em %s/%s", requested_dir, user, title_id);
                snprintf(out_err, err_len, "Slot '%s' nao encontrado para %s", requested_dir, title_id);
                goto cleanup;
            }
        } else {
            char slots[PS4_PFS_MAX_SLOTS][32];
            int scount = 0;
            if (ps4_pfs_list_slots(user, title_id, slots, PS4_PFS_MAX_SLOTS, &scount) == 0) {
                if (scount == 1) {
                    snprintf(req_d, sizeof(req_d), "%s", slots[0]);
                } else if (scount > 1) {
                    orbis_log_add("AUTOSYNC",
                                  "Multiplos slots (%d) em %s/%s; selecione um slot (dir_name) ou use backup em lote",
                                  scount, user, title_id);
                    snprintf(req_d, sizeof(req_d), "%s", slots[0]);
                }
            }
        }
        if (req_d[0] != '\0') {
            if (ps4_pfs_mount(user, title_id, req_d, true,
                              pfs_mount_path, sizeof(pfs_mount_path), &pfs_handle) == 0) {
                struct stat m_st;
                if (lstat(pfs_mount_path, &m_st) == 0 && S_ISDIR(m_st.st_mode)) {
                    used_pfs = true;
                    snprintf(chosen_dir, sizeof(chosen_dir), "%s", req_d);
                } else {
                    (void)ps4_pfs_umount(pfs_mount_path, pfs_handle, false);
                    pfs_mount_path[0] = '\0';
                }
            }
            if (!used_pfs && has_explicit_dir) {
                orbis_log_add("AUTOSYNC", "Falha ao montar slot explicito %s/%s/%s via PFS nativo",
                              user, title_id, req_d);
                snprintf(out_err, err_len, "Falha ao montar slot '%s' via PFS nativo", req_d);
                goto cleanup;
            }
        }
    }

#ifdef ORBIS_ENABLE_LEGACY_HELPER
    /* 2. Legacy fallback: loopback save-mount helper when native PFS unavailable. */
    if (!used_pfs && helper_ping(NULL, 0)) {
        char req_d[32] = "";
        if (requested_dir && requested_dir[0] != '\0' && is_valid_save_dir_name(requested_dir)) {
            snprintf(req_d, sizeof(req_d), "%s", requested_dir);
        } else {
            char dirs[AS_HELPER_MAX_DIRS][32];
            int dcount = 0;
            if (helper_search_dirs(user, title_id, dirs, AS_HELPER_MAX_DIRS, &dcount) == 0) {
                if (dcount == 1) {
                    snprintf(req_d, sizeof(req_d), "%s", dirs[0]);
                } else if (dcount > 1) {
                    orbis_log_add("AUTOSYNC",
                                  "Multiplos slots (%d) em %s/%s; usando fallback Raw PFS (informe dir_name para slot especifico)",
                                  dcount, user, title_id);
                }
            }
        }
        if (req_d[0] != '\0') {
            if (helper_mount(user, title_id, req_d, "ro", 0,
                             helper_mp, sizeof(helper_mp),
                             helper_path, sizeof(helper_path)) == 0) {
                struct stat m_st;
                if (lstat(helper_path, &m_st) == 0 && S_ISDIR(m_st.st_mode)) {
                    used_helper = true;
                    snprintf(chosen_dir, sizeof(chosen_dir), "%s", req_d);
                } else {
                    helper_umount(helper_mp);
                    helper_mp[0] = '\0';
                }
            }
        }
    }

    const char *pack_src = used_pfs ? pfs_mount_path : (used_helper ? helper_path : save_dir);
#else
    const char *pack_src = used_pfs ? pfs_mount_path : save_dir;
#endif
    bool decrypted = false;
    char game_name[128], app_ver[16];
    read_sfo_metadata(pack_src, title_id, &decrypted, game_name, sizeof(game_name), app_ver, sizeof(app_ver));

    int pack_rc = autosync_tar_pack_dir(pack_src, tar_path);
    if (used_pfs && pfs_mount_path[0] != '\0') {
        /* Always unmount before network upload so the save is never left locked. */
        (void)ps4_pfs_umount(pfs_mount_path, pfs_handle, false);
        pfs_mount_path[0] = '\0';
    }
#ifdef ORBIS_ENABLE_LEGACY_HELPER
    if (used_helper && helper_mp[0] != '\0') {
        /* Always unmount before network upload so the save is never left locked. */
        helper_umount(helper_mp);
        helper_mp[0] = '\0';
    }
#endif
    if (pack_rc != 0) {
        snprintf(out_err, err_len, "Falha ao empacotar diretorio de save");
        goto cleanup;
    }

    struct stat tar_st;
    if (stat(tar_path, &tar_st) != 0 || tar_st.st_size <= 0) {
        snprintf(out_err, err_len, "Arquivo TAR gerado vazio ou invalido");
        goto cleanup;
    }
    *out_bytes = (unsigned long long)tar_st.st_size;

    char sha_hex[65];
    if (autosync_sha256_file(tar_path, sha_hex) != 0) {
        snprintf(out_err, err_len, "Falha ao calcular SHA-256 do save");
        goto cleanup;
    }
    snprintf(out_sha256, sha_len, "%s", sha_hex);

    *out_decrypted = decrypted;
    if (out_dir_name && dir_name_len > 0) snprintf(out_dir_name, dir_name_len, "%s", chosen_dir);

    int status = autosync_http_upload_file_v2(
        &cfg, title_id, game_name,
        app_ver[0] ? app_ver : NULL,
        chosen_dir,
        tar_path, decrypted, sha_hex);
    *out_http_status = status;

    if (status == 201) {
        set_sync_status(1, "stored", NULL);
        orbis_log_add("AUTOSYNC", "Backup enviado: %s (%s/%s) %llu B %s",
                      title_id, user, chosen_dir, *out_bytes, decrypted ? "dec" : "raw");
        char msg[128];
        snprintf(msg, sizeof(msg), "Auto-Sync: backup enviado (%s)", game_name[0] ? game_name : title_id);
        orbis_notify(msg);
        rc = 0;
    } else if (status == 200) {
        set_sync_status(1, "unchanged", NULL);
        orbis_log_add("AUTOSYNC", "Save sem alteracoes (dedup): %s (%s/%s)", title_id, user, chosen_dir);
        char msg[128];
        snprintf(msg, sizeof(msg), "Auto-Sync: save sem alteracoes (%s)", game_name[0] ? game_name : title_id);
        orbis_notify(msg);
        rc = 0;
    } else if (status < 0) {
        snprintf(out_err, err_len, "Falha de rede ao enviar para o servidor Auto-Sync");
        set_sync_status(0, "error", out_err);
    } else {
        snprintf(out_err, err_len, "Servidor Auto-Sync retornou HTTP %d", status);
        set_sync_status(0, "error", out_err);
    }

cleanup:
    unlink(tar_path);
    return rc;
}

/* ---------- Public lifecycle ---------- */

void autosync_init(void) {
    autosync_http_reset_abort();
    pthread_mutex_lock(&g_as_lock);
    char path[AS_PATH_MAX];
    as_config_path(path, sizeof(path));
    int loaded = autosync_config_load(&g_cfg, path);
    g_cfg_inited = 1;
    char ip[64];
    int port = g_cfg.server_port;
    bool en = g_cfg.enabled;
    snprintf(ip, sizeof(ip), "%s", g_cfg.server_ip);
    pthread_mutex_unlock(&g_as_lock);

    if (loaded == 0) {
        orbis_log_add("AUTOSYNC", "Config carregada: %s:%d (enabled=%d)", ip, port, en ? 1 : 0);
    } else {
        orbis_log_add("AUTOSYNC", "Sem config salva; usando padroes (%s:%d)", ip, port);
    }
}

void autosync_stop(void) {
    autosync_http_abort_active();
}

/* ---------- HTTP route handlers ---------- */

void autosync_handle_get_config(int client_fd) {
    send_config_json(client_fd);
}

void autosync_handle_post_config(int client_fd, const char *body) {
    if (!body) {
        send_error_json(client_fd, "400 Bad Request", 0, "Corpo invalido");
        return;
    }

    pthread_mutex_lock(&g_cfg_write_lock);

    AutoSyncConfig next;
    get_cfg_copy(&next);

    char val[256];
    if (extract_form_param(body, "server_ip", val, sizeof(val)) == 0) {
        if (strlen(val) >= sizeof(next.server_ip) || !is_valid_server_host(val)) {
            pthread_mutex_unlock(&g_cfg_write_lock);
            send_error_json(client_fd, "400 Bad Request", 0, "server_ip invalido");
            return;
        }
        snprintf(next.server_ip, sizeof(next.server_ip), "%s", val);
    }

    if (extract_form_param(body, "server_port", val, sizeof(val)) == 0) {
        int port = 0;
        if (!parse_strict_int(val, 1, 65535, &port)) {
            pthread_mutex_unlock(&g_cfg_write_lock);
            send_error_json(client_fd, "400 Bad Request", 0, "server_port deve estar entre 1 e 65535");
            return;
        }
        next.server_port = port;
    }

    if (extract_form_param(body, "console_name", val, sizeof(val)) == 0) {
        if (val[0] == '\0' || strlen(val) >= sizeof(next.console_name) || has_control_chars(val)) {
            pthread_mutex_unlock(&g_cfg_write_lock);
            send_error_json(client_fd, "400 Bad Request", 0, "console_name invalido");
            return;
        }
        snprintf(next.console_name, sizeof(next.console_name), "%s", val);
    }

    char keep_tok[16] = "1";
    extract_form_param(body, "keep_token", keep_tok, sizeof(keep_tok));

    if (extract_form_param(body, "api_token", val, sizeof(val)) == 0) {
        if (val[0] != '\0') {
            if (strlen(val) >= sizeof(next.api_token) || has_ws_or_control(val)) {
                pthread_mutex_unlock(&g_cfg_write_lock);
                send_error_json(client_fd, "400 Bad Request", 0, "api_token invalido");
                return;
            }
            snprintf(next.api_token, sizeof(next.api_token), "%s", val);
        } else if (strcmp(keep_tok, "0") == 0) {
            next.api_token[0] = '\0';
        }
    } else if (strcmp(keep_tok, "0") == 0) {
        next.api_token[0] = '\0';
    }

    if (extract_form_param(body, "poll_interval_sec", val, sizeof(val)) == 0) {
        int interval = 0;
        if (!parse_strict_int(val, 3, 3600, &interval)) {
            pthread_mutex_unlock(&g_cfg_write_lock);
            send_error_json(client_fd, "400 Bad Request", 0, "poll_interval_sec deve estar entre 3 e 3600");
            return;
        }
        next.poll_interval_sec = interval;
    }

    if (extract_form_param(body, "socket_timeout_sec", val, sizeof(val)) == 0) {
        int timeout_s = 0;
        if (!parse_strict_int(val, 2, 120, &timeout_s)) {
            pthread_mutex_unlock(&g_cfg_write_lock);
            send_error_json(client_fd, "400 Bad Request", 0, "socket_timeout_sec deve estar entre 2 e 120");
            return;
        }
        next.socket_timeout_sec = timeout_s;
    }

    if (extract_form_param(body, "enabled", val, sizeof(val)) == 0) {
        if (strcmp(val, "1") == 0 || strcasecmp(val, "true") == 0) {
            next.enabled = true;
        } else if (strcmp(val, "0") == 0 || strcasecmp(val, "false") == 0) {
            next.enabled = false;
        } else {
            pthread_mutex_unlock(&g_cfg_write_lock);
            send_error_json(client_fd, "400 Bad Request", 0, "enabled invalido");
            return;
        }
    }

    if (save_config_atomic(&next) != 0) {
        pthread_mutex_unlock(&g_cfg_write_lock);
        send_error_json(client_fd, "500 Internal Server Error", 0, "Falha ao salvar config.ini");
        return;
    }

    pthread_mutex_lock(&g_as_lock);
    g_cfg = next;
    g_cfg_inited = 1;
    pthread_mutex_unlock(&g_as_lock);
    pthread_mutex_unlock(&g_cfg_write_lock);

    orbis_log_add("AUTOSYNC", "Config salva: %s:%d (enabled=%d, token=%s)",
                  next.server_ip, next.server_port, next.enabled ? 1 : 0,
                  next.api_token[0] ? "set" : "none");
    send_config_json(client_fd);
}

void autosync_handle_health(int client_fd) {
    AutoSyncConfig cfg;
    get_cfg_copy(&cfg);

    char raw[AS_HEALTH_JSON_CAP];
    raw[0] = '\0';
    int status = autosync_http_health(&cfg, raw, sizeof(raw));
    bool reachable = (status == 200);

    bool pfs_native = ps4_pfs_is_available() ? true : false;
    char helper_proc[64] = "";
#ifdef ORBIS_ENABLE_LEGACY_HELPER
    bool helper_online = pfs_native ? true : (helper_ping(helper_proc, sizeof(helper_proc)) ? true : false);
#else
    bool helper_online = pfs_native;
#endif
    if (pfs_native) {
        snprintf(helper_proc, sizeof(helper_proc), "pfs_native");
    }

    char esc_ip[128], esc_proc[128], resp[704];
    json_escape(cfg.server_ip, esc_ip, sizeof(esc_ip));
    json_escape(helper_proc, esc_proc, sizeof(esc_proc));
    snprintf(
        resp, sizeof(resp),
        "{\"ok\":true,\"reachable\":%s,\"http_status\":%d,\"server_ip\":\"%s\","
        "\"server_port\":%d,\"pfs_native\":%s,\"helper_online\":%s,\"helper_proc\":\"%s\"}",
        reachable ? "true" : "false",
        status,
        esc_ip,
        cfg.server_port,
        pfs_native ? "true" : "false",
        helper_online ? "true" : "false",
        esc_proc);
    send_http_json(client_fd, "200 OK", resp);
}

void autosync_handle_remote(int client_fd) {
    AutoSyncConfig cfg;
    get_cfg_copy(&cfg);

    char *raw = malloc(AS_REMOTE_JSON_CAP);
    if (!raw) {
        send_error_json(client_fd, "500 Internal Server Error", 0, "Sem memoria");
        return;
    }
    raw[0] = '\0';
    int status = autosync_http_list_saves(&cfg, raw, AS_REMOTE_JSON_CAP);
    if (status != 200) {
        free(raw);
        char msg[96];
        if (status < 0) snprintf(msg, sizeof(msg), "Servidor Auto-Sync inacessivel");
        else snprintf(msg, sizeof(msg), "Servidor Auto-Sync retornou HTTP %d", status);
        send_error_json(client_fd, map_remote_http_status(status), status, msg);
        return;
    }

    const char *p = raw;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if ((*p != '[' && *p != '{') || !is_valid_json_value(p, strlen(p))) {
        free(raw);
        send_error_json(client_fd, "502 Bad Gateway", 0, "Resposta invalida do servidor Auto-Sync");
        return;
    }

    strbuf_t sb;
    if (sb_init(&sb, strlen(p) + 64) != 0) {
        free(raw);
        send_error_json(client_fd, "500 Internal Server Error", 0, "Sem memoria");
        return;
    }
    sb_appendf(&sb, "{\"ok\":true,\"saves\":%s}", p);
    free(raw);
    send_sb_json(client_fd, &sb);
}

void autosync_handle_versions(int client_fd, const char *req) {
    char tid[32] = "";
    if (extract_query_param(req, "title_id", tid, sizeof(tid)) != 0 || !is_valid_save_title_id(tid)) {
        send_error_json(client_fd, "400 Bad Request", 0, "title_id invalido");
        return;
    }

    AutoSyncConfig cfg;
    get_cfg_copy(&cfg);

    char *raw = malloc(AS_VERSIONS_JSON_CAP);
    if (!raw) {
        send_error_json(client_fd, "500 Internal Server Error", 0, "Sem memoria");
        return;
    }
    raw[0] = '\0';
    int status = autosync_http_list_versions(&cfg, tid, raw, AS_VERSIONS_JSON_CAP);
    if (status != 200) {
        free(raw);
        char msg[96];
        if (status < 0) snprintf(msg, sizeof(msg), "Servidor Auto-Sync inacessivel");
        else snprintf(msg, sizeof(msg), "Servidor Auto-Sync retornou HTTP %d", status);
        send_error_json(client_fd, map_remote_http_status(status), status, msg);
        return;
    }

    const char *p = raw;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if ((*p != '[' && *p != '{') || !is_valid_json_value(p, strlen(p))) {
        free(raw);
        send_error_json(client_fd, "502 Bad Gateway", 0, "Resposta invalida do servidor Auto-Sync");
        return;
    }

    strbuf_t sb;
    if (sb_init(&sb, strlen(p) + 64) != 0) {
        free(raw);
        send_error_json(client_fd, "500 Internal Server Error", 0, "Sem memoria");
        return;
    }
    sb_appendf(&sb, "{\"ok\":true,\"data\":%s}", p);
    free(raw);
    send_sb_json(client_fd, &sb);
}

void autosync_handle_backup(int client_fd, const char *req, const char *body) {
    char user[32] = "", tid[32] = "", dir_name[48] = "", force_s[8] = "";
    get_param_either(req, body, "user", user, sizeof(user));
    get_param_either(req, body, "title_id", tid, sizeof(tid));
    get_param_either(req, body, "dir_name", dir_name, sizeof(dir_name));
    get_param_either(req, body, "force", force_s, sizeof(force_s));

    if (!is_valid_user_id(user)) {
        send_error_json(client_fd, "400 Bad Request", 0, "user invalido");
        return;
    }
    if (!is_valid_save_title_id(tid)) {
        send_error_json(client_fd, "400 Bad Request", 0, "title_id invalido");
        return;
    }
    if (dir_name[0] != '\0' && !is_valid_save_dir_name(dir_name)) {
        send_error_json(client_fd, "400 Bad Request", 0, "dir_name invalido");
        return;
    }

    int force = (force_s[0] == '1');
    if (!force && is_title_running(tid)) {
        send_error_json(client_fd, "409 Conflict", -3, "Jogo em execucao");
        return;
    }

    if (pthread_mutex_trylock(&g_io_lock) != 0) {
        send_error_json(client_fd, "409 Conflict", -3, "Outra operacao de backup/restauracao em andamento.");
        return;
    }

    char sha_hex[65] = "", err[192] = "", used_dir[32] = "";
    unsigned long long bytes = 0;
    bool decrypted = false;
    int http_status = 0;
    int rc = do_backup_save(user, tid, dir_name[0] ? dir_name : NULL,
                            sha_hex, sizeof(sha_hex), &bytes, &decrypted,
                            &http_status, used_dir, sizeof(used_dir), err, sizeof(err));
    pthread_mutex_unlock(&g_io_lock);
    if (rc != 0) {
        const char *st = (http_status > 0) ? map_remote_http_status(http_status) : "500 Internal Server Error";
        if (strstr(err, "nao encontrado")) st = "404 Not Found";
        else if (strstr(err, "invalido")) st = "400 Bad Request";
        else if (http_status < 0) st = "502 Bad Gateway";
        send_error_json(client_fd, st, http_status, err[0] ? err : "Falha no backup");
        return;
    }

    const char *res_status = (http_status == 200) ? "unchanged" : "stored";
    char esc_tid[32], esc_user[32], esc_dir[64], resp[576];
    json_escape(tid, esc_tid, sizeof(esc_tid));
    json_escape(user, esc_user, sizeof(esc_user));
    json_escape(used_dir[0] ? used_dir : tid, esc_dir, sizeof(esc_dir));
    snprintf(
        resp, sizeof(resp),
        "{\"ok\":true,\"status\":\"%s\",\"http_status\":%d,\"title_id\":\"%s\",\"user\":\"%s\","
        "\"dir_name\":\"%s\",\"sha256\":\"%s\",\"bytes\":%llu,\"decrypted\":%s}",
        res_status, http_status, esc_tid, esc_user, esc_dir, sha_hex, bytes, decrypted ? "true" : "false");
    send_http_json(client_fd, "200 OK", resp);
}

typedef struct {
    char target_dir[AS_PATH_MAX];
    char tmp_root[AS_PATH_MAX];
    char work_dir[AS_PATH_MAX + 64];
    char tar_path[AS_PATH_MAX + 96];
    char stage_dir[AS_PATH_MAX + 96];
    char rollback_dir[AS_PATH_MAX + 96];
    char stage_sfo[AS_PATH_MAX + 128];
    char pfs_mount_path[AS_PATH_MAX];
    char local_ks[AS_PATH_MAX + 64];
    char stage_ks[AS_PATH_MAX + 128];
    char stage_sys[AS_PATH_MAX + 128];
    char parent_dir[AS_PATH_MAX];
    char helper_mount_path[AS_PATH_MAX];
    AutoSyncSfoInfo stage_sfo_info;
} RestoreWork;

static int preserve_local_keystone(const char *src_root, RestoreWork *w) {
    snprintf(w->local_ks, sizeof(w->local_ks), "%s/sce_sys/keystone", src_root);
    snprintf(w->stage_ks, sizeof(w->stage_ks), "%s/sce_sys/keystone", w->stage_dir);
    struct stat lks_st, sks_st;
    int lks_ok = (lstat(w->local_ks, &lks_st) == 0 && S_ISREG(lks_st.st_mode) && lks_st.st_size > 0);
    int sks_stat_rc = lstat(w->stage_ks, &sks_st);
    int sks_missing_or_empty = (sks_stat_rc != 0 || !S_ISREG(sks_st.st_mode) || sks_st.st_size == 0);
    if (lks_ok && sks_missing_or_empty) {
        snprintf(w->stage_sys, sizeof(w->stage_sys), "%s/sce_sys", w->stage_dir);
        if (mkdir_p(w->stage_sys, 0755) != 0) {
            return -1;
        }
        if (sks_stat_rc == 0 && !S_ISREG(sks_st.st_mode)) {
            rm_rf_all(w->stage_ks);
        }
        if (copy_file_checked(w->local_ks, w->stage_ks, 0644) != 0) {
            return -1;
        }
    }
    return 0;
}

void autosync_handle_restore(int client_fd, const char *req, const char *body) {
    char user[32] = "", tid[32] = "", ver[160] = "", dir_name[48] = "";
    char auto_resign_s[8] = "1", resign_aid_in[32] = "", force_s[8] = "0";
    get_param_either(req, body, "user", user, sizeof(user));
    get_param_either(req, body, "title_id", tid, sizeof(tid));
    get_param_either(req, body, "version", ver, sizeof(ver));
    get_param_either(req, body, "dir_name", dir_name, sizeof(dir_name));
    if (get_param_either(req, body, "auto_resign", auto_resign_s, sizeof(auto_resign_s)) != 0) {
        snprintf(auto_resign_s, sizeof(auto_resign_s), "1");
    }
    get_param_either(req, body, "resign_aid", resign_aid_in, sizeof(resign_aid_in));
    get_param_either(req, body, "force", force_s, sizeof(force_s));

    if (!is_valid_user_id(user)) {
        send_error_json(client_fd, "400 Bad Request", 0, "user invalido");
        return;
    }
    char *uend_chk = NULL;
    errno = 0;
    unsigned long target_uid_ul = strtoul(user, &uend_chk, 16);
    if (errno != 0 || !uend_chk || *uend_chk != '\0' ||
        target_uid_ul == 0 || target_uid_ul > 0xFFFFFFFFul) {
        send_error_json(client_fd, "400 Bad Request", 0, "user fora do intervalo valido (1..FFFFFFFF)");
        return;
    }
    if (!is_valid_save_title_id(tid)) {
        send_error_json(client_fd, "400 Bad Request", 0, "title_id invalido");
        return;
    }
    if (!is_valid_version_id(ver)) {
        send_error_json(client_fd, "400 Bad Request", 0, "version invalido");
        return;
    }
    if (dir_name[0] != '\0' && !is_valid_save_dir_name(dir_name)) {
        send_error_json(client_fd, "400 Bad Request", 0, "dir_name invalido");
        return;
    }

    uint8_t explicit_aid_le[8];
    char explicit_aid_hex[17] = "";
    int has_explicit_aid = 0;
    if (resign_aid_in[0] != '\0') {
        if (parse_valid_aid_hex(resign_aid_in, explicit_aid_le, explicit_aid_hex) != 0) {
            send_error_json(client_fd, "400 Bad Request", 0, "resign_aid invalido (use 16 hex != 0/F)");
            return;
        }
        has_explicit_aid = 1;
    }

    int force = (force_s[0] == '1');
    int auto_resign = (strcmp(auto_resign_s, "0") != 0 && strcasecmp(auto_resign_s, "false") != 0);

    if (!force && is_title_running(tid)) {
        send_error_json(client_fd, "409 Conflict", -3, "Jogo em execucao");
        return;
    }

    if (pthread_mutex_trylock(&g_io_lock) != 0) {
        send_error_json(client_fd, "409 Conflict", -3, "Outra operacao de backup/restauracao em andamento.");
        return;
    }

    RestoreWork *w = calloc(1, sizeof(*w));
    uint8_t *sfo_buf = NULL;
    size_t sfo_sz = 0;
    bool keep_rollback = false;
    int pfs_handle = 0;
    bool pfs_mounted = false;
    bool created_pfs_slot = false;
    char tmp_pfs_slot[32] = "";
    char effective_dir_name[32] = "";

    if (!w) {
        send_error_json(client_fd, "500 Internal Server Error", 0, "Sem memoria");
        goto done;
    }

    bool pfs_avail = ps4_pfs_is_available() ? true : false;
    as_save_dir(user, tid, w->target_dir, sizeof(w->target_dir));
    struct stat target_st;
    int target_exists = (lstat(w->target_dir, &target_st) == 0);
    if (target_exists && (S_ISLNK(target_st.st_mode) || !S_ISDIR(target_st.st_mode))) {
        send_error_json(client_fd, "400 Bad Request", 0, "Diretorio de destino invalido (symlink)");
        goto done;
    }

    /* Early overwrite check only when explicit dir_name is given (or non-PFS raw mode).
     * If PFS is available and dir_name is omitted, defer overwrite check until after SFO
     * extraction so we inspect the real SAVEDATA_DIRECTORY slot. */
    if (!force) {
        if (pfs_avail && dir_name[0] != '\0') {
            if (ps4_pfs_slot_exists(user, tid, dir_name)) {
                send_error_json(client_fd, "409 Conflict", -2, "Save local ja existe. Confirme para sobrescrever.");
                goto done;
            }
        } else if (!pfs_avail && target_exists) {
            send_error_json(client_fd, "409 Conflict", -2, "Save local ja existe. Confirme para sobrescrever.");
            goto done;
        }
    }

    if (ensure_temp_dir(w->tmp_root, sizeof(w->tmp_root)) != 0) {
        send_error_json(client_fd, "500 Internal Server Error", 0, "Falha ao criar diretorio temporario");
        goto done;
    }

    snprintf(w->work_dir, sizeof(w->work_dir), "%s/rst_%s_%s.XXXXXX", w->tmp_root, user, tid);
    if (!mkdtemp(w->work_dir)) {
        w->work_dir[0] = '\0';
        send_error_json(client_fd, "500 Internal Server Error", 0, "Falha ao criar workspace temporario");
        goto done;
    }

    snprintf(w->tar_path, sizeof(w->tar_path), "%s/download.tar", w->work_dir);
    snprintf(w->stage_dir, sizeof(w->stage_dir), "%s/stage", w->work_dir);
    snprintf(w->rollback_dir, sizeof(w->rollback_dir), "%s/rollback", w->work_dir);

    AutoSyncConfig cfg;
    get_cfg_copy(&cfg);

    char sha_hex[65] = "";
    int status = autosync_http_download_file_ex(
        &cfg, tid, ver[0] ? ver : NULL, NULL, w->tar_path, sha_hex);
    if (status != 200) {
        char msg[128];
        if (status < 0) snprintf(msg, sizeof(msg), "Falha ao baixar save ou checksum SHA-256 invalido");
        else snprintf(msg, sizeof(msg), "Servidor Auto-Sync retornou HTTP %d", status);
        set_sync_status(0, "error", msg);
        send_error_json(client_fd, map_remote_http_status(status), status, msg);
        goto done;
    }

    /* Extract verbatim first so both decrypted saves and raw PFS containers succeed. */
    if (autosync_tar_extract_dir(w->tar_path, w->stage_dir, NULL, AS_MAX_EXTRACT_FILE) != 0) {
        set_sync_status(0, "error", "Falha ao extrair arquivo TAR");
        send_error_json(client_fd, "500 Internal Server Error", 0, "Falha ao extrair arquivo TAR");
        goto done;
    }

    bool resigned = false;
    bool psid_patched = false;
    bool is_decrypted = false;
    bool target_is_offline = false;
    uint64_t target_aid_u64 = 0;
    bool has_stage_sfo_info = false;
    int sfo_dirty = 0;

    if (find_sfo_in_dir(w->stage_dir, w->stage_sfo, sizeof(w->stage_sfo)) == 0) {
        is_decrypted = true;
        if (read_file_bounded(w->stage_sfo, &sfo_buf, &sfo_sz, AS_MAX_SFO_BYTES) != 0) {
            send_error_json(client_fd, "500 Internal Server Error", 0, "Falha ao ler PARAM.SFO do save");
            goto done;
        }
        if (autosync_sfo_parse(sfo_buf, sfo_sz, &w->stage_sfo_info) == 0) {
            has_stage_sfo_info = true;
        }

        if (has_explicit_aid || auto_resign) {
            uint8_t old_aid_le[8];
            int has_old_aid = 0;
            if (has_stage_sfo_info && w->stage_sfo_info.has_account_id) {
                char norm_old[17];
                if (parse_valid_aid_hex(w->stage_sfo_info.account_id_hex, old_aid_le, norm_old) == 0) {
                    has_old_aid = 1;
                }
            }

            uint8_t new_aid_le[8];
            char new_aid_hex[17] = "";
            int have_new_aid = 0;
            if (has_explicit_aid) {
                memcpy(new_aid_le, explicit_aid_le, 8);
                snprintf(new_aid_hex, sizeof(new_aid_hex), "%s", explicit_aid_hex);
                have_new_aid = 1;
            } else {
                int aid_rc = resolve_target_account_id(user, w->target_dir, new_aid_le, new_aid_hex, &target_is_offline);
                if (aid_rc == 1 || aid_rc == 0) {
                    have_new_aid = 1;
                }
            }

            if (!have_new_aid) {
                set_sync_status(0, "error", "ACCOUNT_ID de destino indisponivel");
                send_error_json(client_fd, "400 Bad Request", 0,
                                "ACCOUNT_ID de destino indisponivel. Informe resign_aid ou desative auto_resign.");
                goto done;
            }

            target_aid_u64 = aid_le_to_u64(new_aid_le);
            if (autosync_sfo_patch_account_id(sfo_buf, sfo_sz, new_aid_hex) != 0) {
                set_sync_status(0, "error", "Falha ao aplicar resign no PARAM.SFO");
                send_error_json(client_fd, "500 Internal Server Error", 0, "Falha ao aplicar resign no PARAM.SFO");
                goto done;
            }
            resigned = true;
            sfo_dirty = 1;

            if (has_old_aid && !target_is_offline) {
                if (autosync_resign_apply_game_rules(w->stage_dir, tid, old_aid_le, new_aid_le) != 0) {
                    set_sync_status(0, "error", "Falha nas regras pos-resign do jogo");
                    send_error_json(client_fd, "500 Internal Server Error", 0, "Falha nas regras pos-resign do jogo");
                    goto done;
                }
            }

            /* Update PARAMS->user_id and PARAMS->psid_hmac only when resign is enabled
             * (cross-user restore requires auto_resign=1 or explicit resign_aid). */
            int prc = autosync_sfo_patch_params_user_id(sfo_buf, sfo_sz, (uint32_t)target_uid_ul);
            if (prc == 0) {
                sfo_dirty = 1;
                resigned = true;
            } else if (prc < 0) {
                set_sync_status(0, "error", "Falha ao atualizar user_id no PARAM.SFO");
                send_error_json(client_fd, "500 Internal Server Error", 0, "Falha ao atualizar user_id no PARAM.SFO");
                goto done;
            }

            uint8_t open_psid[16];
            if (ps4_pfs_get_open_psid(open_psid) == 0) {
                int psrc = autosync_sfo_patch_params_psid(sfo_buf, sfo_sz, open_psid);
                if (psrc == 0) {
                    sfo_dirty = 1;
                    psid_patched = true;
                } else if (psrc < 0) {
                    orbis_log_add("AUTOSYNC", "Aviso: falha ao aplicar PSID HMAC no PARAM.SFO de %s/%s", user, tid);
                }
            } else {
                orbis_log_add("AUTOSYNC", "Aviso: OpenPSID indisponivel; PARAMS->psid_hmac nao foi atualizado para %s/%s", user, tid);
            }
        } else if (has_stage_sfo_info && w->stage_sfo_info.has_account_id) {
            uint8_t cur_le[8];
            if (autosync_hex_to_aid_le(w->stage_sfo_info.account_id_hex, cur_le) == 0) {
                target_aid_u64 = aid_le_to_u64(cur_le);
                target_is_offline = (target_aid_u64 == 0);
            }
        }
    }

    const char *restore_mode = "raw";
    if (dir_name[0] != '\0') {
        snprintf(effective_dir_name, sizeof(effective_dir_name), "%s", dir_name);
    } else if (has_stage_sfo_info && w->stage_sfo_info.savedata_dir[0] != '\0' &&
               is_valid_save_dir_name(w->stage_sfo_info.savedata_dir)) {
        snprintf(effective_dir_name, sizeof(effective_dir_name), "%s", w->stage_sfo_info.savedata_dir);
    } else {
        snprintf(effective_dir_name, sizeof(effective_dir_name), "%s", tid);
    }

    /* Compute PFS sizing and patch SAVEDATA_DIRECTORY / SAVEDATA_BLOCKS in SFO if changed. */
    uint64_t pfs_blocks = 96ULL;
    uint64_t pfs_free_blocks = 0ULL;
    unsigned long long est_bytes = 0;
    if (is_decrypted) {
        (void)dir_total_bytes(w->stage_dir, 0, &est_bytes);
        unsigned long long calc_blocks = (est_bytes + 32767ULL) / 32768ULL + 16ULL;
        if (has_stage_sfo_info && w->stage_sfo_info.has_savedata_blocks &&
            w->stage_sfo_info.savedata_blocks > 0) {
            pfs_blocks = w->stage_sfo_info.savedata_blocks;
            if (pfs_blocks < calc_blocks) pfs_blocks = calc_blocks;
        } else {
            pfs_blocks = calc_blocks;
        }
        if (pfs_blocks < 96ULL) pfs_blocks = 96ULL;
        if (pfs_blocks > 32768ULL) pfs_blocks = 32768ULL;
        unsigned long long used_blocks = (est_bytes + 32767ULL) / 32768ULL;
        pfs_free_blocks = (pfs_blocks > used_blocks) ? (pfs_blocks - used_blocks) : 0ULL;

        if (sfo_buf && has_stage_sfo_info) {
            if (strcmp(w->stage_sfo_info.savedata_dir, effective_dir_name) != 0) {
                int drc = autosync_sfo_patch_savedata_dir(sfo_buf, sfo_sz, effective_dir_name);
                if (drc == 0) {
                    sfo_dirty = 1;
                } else if (drc < 0) {
                    orbis_log_add("AUTOSYNC", "Aviso: falha ao atualizar SAVEDATA_DIRECTORY para '%s'", effective_dir_name);
                }
            }
            if (w->stage_sfo_info.has_savedata_blocks && w->stage_sfo_info.savedata_blocks != pfs_blocks) {
                int brc = autosync_sfo_patch_savedata_blocks(sfo_buf, sfo_sz, pfs_blocks);
                if (brc == 0) {
                    sfo_dirty = 1;
                } else if (brc < 0) {
                    orbis_log_add("AUTOSYNC", "Aviso: falha ao atualizar SAVEDATA_BLOCKS para %llu",
                                  (unsigned long long)pfs_blocks);
                }
            }
        }
        if (sfo_buf && sfo_dirty) {
            if (write_file_atomic(w->stage_sfo, sfo_buf, sfo_sz, 0775) != 0) {
                set_sync_status(0, "error", "Falha ao gravar PARAM.SFO atualizado");
                send_error_json(client_fd, "500 Internal Server Error", 0, "Falha ao gravar PARAM.SFO atualizado");
                goto done;
            }
        }
    }
    free(sfo_buf);
    sfo_buf = NULL;

    /* Deferred overwrite check when dir_name was omitted or archive is raw under PFS host. */
    if (!force && pfs_avail) {
        if (is_decrypted) {
            if (ps4_pfs_slot_exists(user, tid, effective_dir_name)) {
                send_error_json(client_fd, "409 Conflict", -2, "Save local ja existe. Confirme para sobrescrever.");
                goto done;
            }
        } else if (target_exists) {
            send_error_json(client_fd, "409 Conflict", -2, "Save local ja existe. Confirme para sobrescrever.");
            goto done;
        }
    }

    /* Recheck active title right before mutating local saves/PFS. */
    if (!force && is_title_running(tid)) {
        send_error_json(client_fd, "409 Conflict", -3, "Jogo em execucao");
        goto done;
    }

    /* 1. Native PFS restore directly inside OrbisMgr.elf (no external helper needed). */
    bool used_pfs_restore = false;
    bool using_replace_slot = false;
    if (is_decrypted && pfs_avail) {
        int slot_exists = ps4_pfs_slot_exists(user, tid, effective_dir_name);
        if (slot_exists) {
            uint64_t existing_bytes = 0;
            uint64_t needed_bytes = pfs_blocks * 32768ULL;
            if (ps4_pfs_slot_size_bytes(user, tid, effective_dir_name, &existing_bytes) != 0 ||
                existing_bytes < needed_bytes) {
                /* Existing slot is too small: preserve keystone from old slot (ro),
                 * build a brand-new staging slot with required size, then atomically replace. */
                char ro_mnt[AS_PATH_MAX];
                int ro_handle = 0;
                if (ps4_pfs_mount(user, tid, effective_dir_name, true,
                                  ro_mnt, sizeof(ro_mnt), &ro_handle) == 0) {
                    int krc = preserve_local_keystone(ro_mnt, w);
                    (void)ps4_pfs_umount(ro_mnt, ro_handle, false);
                    if (krc != 0) {
                        set_sync_status(0, "error", "Falha ao preservar keystone local");
                        send_error_json(client_fd, "500 Internal Server Error", 0, "Falha ao preservar keystone local");
                        goto done;
                    }
                }

                unsigned int sseq = ++g_tmp_slot_seq;
                snprintf(tmp_pfs_slot, sizeof(tmp_pfs_slot), "__rb_%u_%u",
                         (unsigned)(getpid() & 0xFFFFu), sseq);
                if (ps4_pfs_create_save(user, tid, tmp_pfs_slot, pfs_blocks) != 0) {
                    tmp_pfs_slot[0] = '\0';
                    set_sync_status(0, "error", "Falha ao criar slot temporario PFS para redimensionamento");
                    send_error_json(client_fd, "500 Internal Server Error", 0,
                                    "Falha ao criar slot temporario PFS para redimensionamento.");
                    goto done;
                }
                using_replace_slot = true;
                if (ps4_pfs_mount(user, tid, tmp_pfs_slot, false,
                                  w->pfs_mount_path, sizeof(w->pfs_mount_path), &pfs_handle) != 0) {
                    (void)ps4_pfs_delete_slot(user, tid, tmp_pfs_slot);
                    tmp_pfs_slot[0] = '\0';
                    set_sync_status(0, "error", "Falha ao montar slot temporario PFS");
                    send_error_json(client_fd, "500 Internal Server Error", 0,
                                    "Falha ao montar slot temporario PFS.");
                    goto done;
                }
                pfs_mounted = true;
                used_pfs_restore = true;
                restore_mode = "decrypted";
            } else {
                if (ps4_pfs_mount(user, tid, effective_dir_name, false,
                                  w->pfs_mount_path, sizeof(w->pfs_mount_path), &pfs_handle) != 0) {
                    set_sync_status(0, "error", "Falha ao montar imagem PFS de destino (rw)");
                    send_error_json(client_fd, "500 Internal Server Error", 0,
                                    "Falha ao montar imagem PFS de destino para restauracao.");
                    goto done;
                }
                pfs_mounted = true;
                used_pfs_restore = true;
                restore_mode = "decrypted";
            }
        } else {
            if (ps4_pfs_create_save(user, tid, effective_dir_name, pfs_blocks) != 0) {
                set_sync_status(0, "error", "Falha ao criar imagem PFS do save no destino");
                send_error_json(client_fd, "500 Internal Server Error", 0,
                                "Falha ao criar imagem PFS do save no destino.");
                goto done;
            }
            created_pfs_slot = true;
            if (ps4_pfs_mount(user, tid, effective_dir_name, false,
                              w->pfs_mount_path, sizeof(w->pfs_mount_path), &pfs_handle) != 0) {
                (void)ps4_pfs_delete_slot(user, tid, effective_dir_name);
                created_pfs_slot = false;
                set_sync_status(0, "error", "Falha ao montar imagem PFS de destino (rw)");
                send_error_json(client_fd, "500 Internal Server Error", 0,
                                "Falha ao montar imagem PFS de destino para restauracao.");
                goto done;
            }
            pfs_mounted = true;
            used_pfs_restore = true;
            restore_mode = "decrypted";
        }
    }

    /* 2. Legacy fallback: if archive is decrypted and loopback helper is online. */
    bool used_helper_restore = false;
#ifdef ORBIS_ENABLE_LEGACY_HELPER
    char helper_mp[32] = "";
    if (!used_pfs_restore && is_decrypted && helper_ping(NULL, 0)) {
        unsigned long long blocks = (est_bytes + 32767ULL) / 32768ULL + 16ULL;
        if (blocks < 96ULL) blocks = 96ULL;
        if (blocks > 32768ULL) blocks = 32768ULL;

        if (helper_mount(user, tid, effective_dir_name, "create", blocks,
                         helper_mp, sizeof(helper_mp),
                         w->helper_mount_path, sizeof(w->helper_mount_path)) == 0) {
            used_helper_restore = true;
            restore_mode = "decrypted";
        } else {
            orbis_log_add("AUTOSYNC", "Helper MOUNT falhou no restore %s/%s/%s; abortando restore descriptografado",
                          user, tid, effective_dir_name);
            set_sync_status(0, "error", "Helper de saves falhou ao montar destino");
            send_error_json(client_fd, "500 Internal Server Error", 0,
                            "Helper de saves falhou ao montar destino para restauracao descriptografada.");
            goto done;
        }
    }
#endif

    const char *commit_target = used_pfs_restore ? w->pfs_mount_path
                                                 : (used_helper_restore ? w->helper_mount_path : w->target_dir);
    struct stat commit_st;
    int commit_exists = (lstat(commit_target, &commit_st) == 0 && S_ISDIR(commit_st.st_mode));

    if (commit_exists && !using_replace_slot) {
        if (preserve_local_keystone(commit_target, w) != 0) {
            if (pfs_mounted) {
                (void)ps4_pfs_umount(w->pfs_mount_path, pfs_handle, false);
                pfs_mounted = false;
            }
            if (created_pfs_slot) {
                (void)ps4_pfs_delete_slot(user, tid, effective_dir_name);
                created_pfs_slot = false;
            }
#ifdef ORBIS_ENABLE_LEGACY_HELPER
            if (used_helper_restore) helper_umount(helper_mp);
#endif
            set_sync_status(0, "error", "Falha ao preservar keystone local");
            send_error_json(client_fd, "500 Internal Server Error", 0, "Falha ao preservar keystone local");
            goto done;
        }
    }

    if (used_pfs_restore || used_helper_restore) {
        const char *dst_mount = used_pfs_restore ? w->pfs_mount_path : w->helper_mount_path;
        bool need_overwrite_rollback = (used_pfs_restore && !created_pfs_slot && !using_replace_slot);

        if (need_overwrite_rollback) {
            if (copy_dir_checked(dst_mount, w->rollback_dir, 0) != 0) {
                (void)ps4_pfs_umount(w->pfs_mount_path, pfs_handle, false);
                pfs_mounted = false;
                set_sync_status(0, "error", "Falha ao criar backup de rollback do slot PFS");
                send_error_json(client_fd, "500 Internal Server Error", 0,
                                "Falha ao criar backup de rollback do slot PFS");
                goto done;
            }
            if (rm_rf_contents(dst_mount, 0) != 0 || copy_dir_checked(w->stage_dir, dst_mount, 0) != 0) {
                int rb_rm = rm_rf_contents(dst_mount, 0);
                int rb_cp = copy_dir_checked(w->rollback_dir, dst_mount, 0);
                (void)fsync_dir_path(dst_mount);
                (void)ps4_pfs_umount(w->pfs_mount_path, pfs_handle, (rb_rm == 0 && rb_cp == 0));
                pfs_mounted = false;
                if (rb_rm != 0 || rb_cp != 0) {
                    keep_rollback = true;
                    char rb_msg[AS_PATH_MAX + 160];
                    snprintf(rb_msg, sizeof(rb_msg),
                             "ERRO CRITICO: rollback PFS falhou; backup preservado em %s", w->rollback_dir);
                    orbis_log_add("AUTOSYNC", "%s (rm=%d cp=%d)", rb_msg, rb_rm, rb_cp);
                    set_sync_status(0, "error", "Falha no rollback PFS; backup preservado");
                    send_error_json(client_fd, "500 Internal Server Error", 0, rb_msg);
                    goto done;
                }
                set_sync_status(0, "error", "Falha ao gravar save no slot PFS; rollback executado");
                send_error_json(client_fd, "500 Internal Server Error", 0,
                                "Falha ao gravar save no slot PFS; rollback executado");
                goto done;
            }
        } else {
            if (copy_dir_checked(w->stage_dir, dst_mount, 0) != 0) {
                if (pfs_mounted) {
                    (void)ps4_pfs_umount(w->pfs_mount_path, pfs_handle, false);
                    pfs_mounted = false;
                }
                if (using_replace_slot && tmp_pfs_slot[0] != '\0') {
                    (void)ps4_pfs_delete_slot(user, tid, tmp_pfs_slot);
                    tmp_pfs_slot[0] = '\0';
                }
                if (created_pfs_slot) {
                    (void)ps4_pfs_delete_slot(user, tid, effective_dir_name);
                    created_pfs_slot = false;
                }
#ifdef ORBIS_ENABLE_LEGACY_HELPER
                if (used_helper_restore) helper_umount(helper_mp);
#endif
                set_sync_status(0, "error", "Falha ao gravar arquivos no save montado");
                send_error_json(client_fd, "500 Internal Server Error", 0, "Falha ao gravar arquivos no save montado");
                goto done;
            }
        }

        (void)fsync_dir_path(dst_mount);
        if (used_pfs_restore) {
            if (ps4_pfs_umount(w->pfs_mount_path, pfs_handle, true) != 0) {
                pfs_mounted = false;
                if (using_replace_slot && tmp_pfs_slot[0] != '\0') {
                    (void)ps4_pfs_delete_slot(user, tid, tmp_pfs_slot);
                    tmp_pfs_slot[0] = '\0';
                }
                if (created_pfs_slot) {
                    (void)ps4_pfs_delete_slot(user, tid, effective_dir_name);
                    created_pfs_slot = false;
                }
                set_sync_status(0, "error", "Falha ao desmontar imagem PFS apos gravacao");
                send_error_json(client_fd, "500 Internal Server Error", 0,
                                "Falha ao desmontar imagem PFS apos gravacao");
                goto done;
            }
            pfs_mounted = false;

            if (using_replace_slot && tmp_pfs_slot[0] != '\0') {
                if (ps4_pfs_replace_slot(user, tid, tmp_pfs_slot, effective_dir_name) != 0) {
                    (void)ps4_pfs_delete_slot(user, tid, tmp_pfs_slot);
                    tmp_pfs_slot[0] = '\0';
                    set_sync_status(0, "error", "Falha ao substituir slot PFS redimensionado");
                    send_error_json(client_fd, "500 Internal Server Error", 0,
                                    "Falha ao substituir slot PFS redimensionado");
                    goto done;
                }
                tmp_pfs_slot[0] = '\0';
            }
        }
#ifdef ORBIS_ENABLE_LEGACY_HELPER
        if (used_helper_restore) helper_umount(helper_mp);
#endif

        bool db_updated = false;
        if (used_pfs_restore) {
            const char *mt = (has_stage_sfo_info && w->stage_sfo_info.maintitle[0]) ? w->stage_sfo_info.maintitle
                           : ((has_stage_sfo_info && w->stage_sfo_info.title[0]) ? w->stage_sfo_info.title : tid);
            const char *st = has_stage_sfo_info ? w->stage_sfo_info.subtitle : "";
            const char *dt = has_stage_sfo_info ? w->stage_sfo_info.detail : "";
            uint32_t user_param = (has_stage_sfo_info && w->stage_sfo_info.has_savedata_list_param)
                                      ? w->stage_sfo_info.savedata_list_param
                                      : 0u;
            if (ps4_pfs_upsert_savedata_db(user, tid, effective_dir_name,
                                           mt, st, dt, pfs_blocks, pfs_free_blocks,
                                           target_aid_u64, user_param) == 0) {
                db_updated = true;
            } else {
                orbis_log_add("AUTOSYNC", "Falha ao atualizar savedata.db para %s/%s/%s (created=%d)",
                              user, tid, effective_dir_name, created_pfs_slot ? 1 : 0);
                if (created_pfs_slot) {
                    (void)ps4_pfs_delete_slot(user, tid, effective_dir_name);
                    created_pfs_slot = false;
                    set_sync_status(0, "error", "Falha ao registrar save no savedata.db; slot removido");
                    send_error_json(client_fd, "500 Internal Server Error", 0,
                                    "Falha ao registrar save no savedata.db; slot temporario removido");
                    goto done;
                }
            }
        }

        created_pfs_slot = false;
        set_sync_status(1, "restored", NULL);
        orbis_log_add("AUTOSYNC",
                      "Restore descriptografado OK: %s (%s/%s) mode=%s resigned=%s psid_patched=%s offline=%s db=%s",
                      tid, user, effective_dir_name,
                      used_pfs_restore ? "pfs_native" : "helper",
                      resigned ? "true" : "false",
                      psid_patched ? "true" : "false",
                      target_is_offline ? "true" : "false",
                      db_updated ? "true" : "false");
        char hmsg[128];
        snprintf(hmsg, sizeof(hmsg), "Auto-Sync: save restaurado (%s)", tid);
        orbis_notify(hmsg);

        char esc_tid[32], esc_user[32], esc_dir[64], resp[672];
        json_escape(tid, esc_tid, sizeof(esc_tid));
        json_escape(user, esc_user, sizeof(esc_user));
        json_escape(effective_dir_name, esc_dir, sizeof(esc_dir));
        snprintf(
            resp, sizeof(resp),
            "{\"ok\":true,\"title_id\":\"%s\",\"user\":\"%s\",\"dir_name\":\"%s\","
            "\"mode\":\"%s\",\"sha256\":\"%s\",\"resigned\":%s,\"psid_patched\":%s,"
            "\"offline\":%s,\"db_updated\":%s}",
            esc_tid, esc_user, esc_dir, restore_mode, sha_hex,
            resigned ? "true" : "false",
            psid_patched ? "true" : "false",
            target_is_offline ? "true" : "false",
            db_updated ? "true" : "false");
        send_http_json(client_fd, "200 OK", resp);
        goto done;
    }

    /* Commit stage_dir -> target_dir with free-space check, backup & rollback. */
    as_savedata_parent(user, w->parent_dir, sizeof(w->parent_dir));
    if (mkdir_p(w->parent_dir, 0755) != 0) {
        send_error_json(client_fd, "500 Internal Server Error", 0, "Falha ao criar pasta savedata");
        goto done;
    }

    unsigned long long stage_bytes = 0;
    unsigned long long target_bytes = 0;
    if (dir_total_bytes(w->stage_dir, 0, &stage_bytes) != 0 ||
        (target_exists && dir_total_bytes(w->target_dir, 0, &target_bytes) != 0)) {
        set_sync_status(0, "error", "Falha ao calcular tamanho do save");
        send_error_json(client_fd, "500 Internal Server Error", 0, "Falha ao calcular tamanho do save");
        goto done;
    }

    struct stat work_st, parent_st;
    bool same_fs = (stat(w->work_dir, &work_st) == 0 && stat(w->parent_dir, &parent_st) == 0 &&
                    work_st.st_dev == parent_st.st_dev);
    bool space_ok = true;
    if (same_fs) {
        if (stage_bytes > UINT64_MAX - target_bytes ||
            !has_free_space(w->work_dir, stage_bytes + target_bytes)) {
            space_ok = false;
        }
    } else {
        if ((target_exists && !has_free_space(w->work_dir, target_bytes)) ||
            !has_free_space(w->parent_dir, stage_bytes)) {
            space_ok = false;
        }
    }
    if (!space_ok) {
        set_sync_status(0, "error", "Espaco em disco insuficiente para restaurar save");
        orbis_log_add("AUTOSYNC", "Restore abortado por falta de espaco: %s (%s) stage=%llu target=%llu",
                      tid, user, stage_bytes, target_bytes);
        send_error_json(client_fd, "507 Insufficient Storage", 0,
                        "Espaco em disco insuficiente para restaurar save");
        goto done;
    }

    if (target_exists) {
        if (copy_dir_checked(w->target_dir, w->rollback_dir, 0) != 0) {
            set_sync_status(0, "error", "Falha ao criar backup de rollback");
            send_error_json(client_fd, "500 Internal Server Error", 0, "Falha ao criar backup de rollback");
            goto done;
        }
        if (rm_rf_contents(w->target_dir, 0) != 0 || copy_dir_checked(w->stage_dir, w->target_dir, 0) != 0) {
            int rb_rm = rm_rf_contents(w->target_dir, 0);
            int rb_cp = copy_dir_checked(w->rollback_dir, w->target_dir, 0);
            if (rb_rm != 0 || rb_cp != 0) {
                keep_rollback = true;
                char rb_msg[AS_PATH_MAX + 160];
                snprintf(rb_msg, sizeof(rb_msg),
                         "ERRO CRITICO: rollback falhou; backup preservado em %s", w->rollback_dir);
                orbis_log_add("AUTOSYNC", "%s (rm=%d cp=%d)", rb_msg, rb_rm, rb_cp);
                char notify_msg[128];
                snprintf(notify_msg, sizeof(notify_msg),
                         "Auto-Sync: FALHA no rollback (%s). Backup preservado.", tid);
                orbis_notify(notify_msg);
                set_sync_status(0, "error", "Falha no rollback; backup preservado");

                strbuf_t sb;
                if (sb_init(&sb, sizeof(rb_msg) + 256) == 0) {
                    char esc_msg[AS_PATH_MAX + 256];
                    char esc_path[AS_PATH_MAX + 192];
                    json_escape(rb_msg, esc_msg, sizeof(esc_msg));
                    json_escape(w->rollback_dir, esc_path, sizeof(esc_path));
                    sb_appendf(&sb,
                               "{\"ok\":false,\"error\":\"%s\",\"rollback_path\":\"%s\"}",
                               esc_msg, esc_path);
                    if (!sb_check_oom(&sb) && sb.data) {
                        send_http_json(client_fd, "500 Internal Server Error", sb.data);
                    } else {
                        send_error_json(client_fd, "500 Internal Server Error", 0, rb_msg);
                    }
                    sb_free(&sb);
                } else {
                    send_error_json(client_fd, "500 Internal Server Error", 0, rb_msg);
                }
                goto done;
            }
            set_sync_status(0, "error", "Falha ao gravar save; rollback executado");
            send_error_json(client_fd, "500 Internal Server Error", 0, "Falha ao gravar save; rollback executado");
            goto done;
        }
    } else {
        if (mkdir_p(w->target_dir, 0755) != 0 || copy_dir_checked(w->stage_dir, w->target_dir, 0) != 0) {
            (void)rm_rf_contents(w->target_dir, 0);
            (void)rmdir(w->target_dir);
            set_sync_status(0, "error", "Falha ao gravar save restaurado");
            send_error_json(client_fd, "500 Internal Server Error", 0, "Falha ao gravar save restaurado");
            goto done;
        }
    }

    (void)fsync_dir_path(w->target_dir);

    set_sync_status(1, "restored", NULL);
    orbis_log_add("AUTOSYNC", "Restore OK: %s (%s) resigned=%s psid_patched=%s",
                  tid, user, resigned ? "true" : "false", psid_patched ? "true" : "false");
    char msg[128];
    snprintf(msg, sizeof(msg), "Auto-Sync: save restaurado (%s)", tid);
    orbis_notify(msg);

    char esc_tid[32], esc_user[32], resp[544];
    json_escape(tid, esc_tid, sizeof(esc_tid));
    json_escape(user, esc_user, sizeof(esc_user));
    snprintf(
        resp, sizeof(resp),
        "{\"ok\":true,\"title_id\":\"%s\",\"user\":\"%s\",\"sha256\":\"%s\","
        "\"resigned\":%s,\"psid_patched\":%s}",
        esc_tid, esc_user, sha_hex,
        resigned ? "true" : "false",
        psid_patched ? "true" : "false");
    send_http_json(client_fd, "200 OK", resp);

done:
    if (pfs_mounted && w) {
        (void)ps4_pfs_umount(w->pfs_mount_path, pfs_handle, false);
    }
    if (tmp_pfs_slot[0] != '\0') {
        (void)ps4_pfs_delete_slot(user, tid, tmp_pfs_slot);
    }
    if (created_pfs_slot) {
        (void)ps4_pfs_delete_slot(user, tid, effective_dir_name);
    }
    free(sfo_buf);
    if (w) {
        if (w->work_dir[0] != '\0' && !keep_rollback) {
            rm_rf_all(w->work_dir);
        }
        free(w);
    }
    pthread_mutex_unlock(&g_io_lock);
}

int autosync_backup_title_all_users(const char *title_id) {
    if (!is_valid_save_title_id(title_id)) return -1;

    AutoSyncConfig cfg;
    get_cfg_copy(&cfg);
    if (!cfg.enabled) return 0;

    if (pthread_mutex_trylock(&g_io_lock) != 0) {
        orbis_log_add("AUTOSYNC",
                      "Auto-backup ignorado para %s: outra operacao de backup/restauracao em andamento",
                      title_id);
        return 0;
    }

    char home[AS_PATH_MAX];
    as_home_root(home, sizeof(home));
    DIR *hd = opendir(home);
    if (!hd) {
        pthread_mutex_unlock(&g_io_lock);
        return -1;
    }

    int uploaded = 0;
    struct dirent *ent;
    while ((ent = readdir(hd)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        if (!is_valid_user_id(ent->d_name)) continue;

        char save_dir[AS_PATH_MAX];
        as_save_dir(ent->d_name, title_id, save_dir, sizeof(save_dir));
        struct stat st;
        if (lstat(save_dir, &st) != 0 || S_ISLNK(st.st_mode) || !S_ISDIR(st.st_mode)) continue;

        char sha_hex[65], err[192], used_dir[32];
        unsigned long long bytes = 0;
        bool decrypted = false;
        int http_status = 0;

        if (ps4_pfs_is_available()) {
            char slots[PS4_PFS_MAX_SLOTS][32];
            int scount = 0;
            if (ps4_pfs_list_slots(ent->d_name, title_id, slots, PS4_PFS_MAX_SLOTS, &scount) == 0 &&
                scount > 0) {
                for (int i = 0; i < scount; i++) {
                    if (strncmp(slots[i], "sce_bu_", 7) == 0) continue;
                    if (do_backup_save(ent->d_name, title_id, slots[i], sha_hex, sizeof(sha_hex),
                                       &bytes, &decrypted, &http_status, used_dir, sizeof(used_dir),
                                       err, sizeof(err)) == 0) {
                        uploaded++;
                    } else if (err[0] != '\0') {
                        orbis_log_add("AUTOSYNC", "Auto-backup falhou %s (%s/%s): %s",
                                      title_id, ent->d_name, slots[i], err);
                    }
                }
                continue;
            }
        }

        if (do_backup_save(ent->d_name, title_id, NULL, sha_hex, sizeof(sha_hex),
                           &bytes, &decrypted, &http_status, used_dir, sizeof(used_dir),
                           err, sizeof(err)) == 0) {
            uploaded++;
        } else if (err[0] != '\0') {
            orbis_log_add("AUTOSYNC", "Auto-backup falhou %s (%s): %s",
                          title_id, ent->d_name, err);
        }
    }
    closedir(hd);
    pthread_mutex_unlock(&g_io_lock);
    return uploaded > 0 ? 0 : -1;
}

void autosync_handle_delete(int client_fd, const char *req, const char *body) {
    char tid[32] = "", ver[160] = "";
    get_param_either(req, body, "title_id", tid, sizeof(tid));
    get_param_either(req, body, "version", ver, sizeof(ver));

    if (!is_valid_save_title_id(tid)) {
        send_error_json(client_fd, "400 Bad Request", 0, "title_id invalido");
        return;
    }
    if (!is_valid_version_id(ver)) {
        send_error_json(client_fd, "400 Bad Request", 0, "version invalido");
        return;
    }

    AutoSyncConfig cfg;
    get_cfg_copy(&cfg);
    int http_status = autosync_http_delete_save(&cfg, tid, ver[0] ? ver : NULL);
    if (http_status != 200) {
        const char *st = (http_status > 0) ? map_remote_http_status(http_status) : "502 Bad Gateway";
        const char *msg = (http_status == 404)
                              ? "Backup remoto nao encontrado"
                              : (http_status < 0 ? "Servidor Auto-Sync inacessivel" : "Falha ao excluir backup remoto");
        send_error_json(client_fd, st, http_status, msg);
        return;
    }

    if (ver[0]) {
        orbis_log_add("AUTOSYNC", "Versao remota excluida: %s (%s)", tid, ver);
    } else {
        orbis_log_add("AUTOSYNC", "Backups remotos excluidos: %s", tid);
    }
    char esc_tid[32], esc_ver[256], resp[512];
    json_escape(tid, esc_tid, sizeof(esc_tid));
    json_escape(ver, esc_ver, sizeof(esc_ver));
    snprintf(
        resp, sizeof(resp),
        "{\"ok\":true,\"deleted\":true,\"title_id\":\"%s\",\"version\":\"%s\"}",
        esc_tid, esc_ver);
    send_http_json(client_fd, "200 OK", resp);
}
