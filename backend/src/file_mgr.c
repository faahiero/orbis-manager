#include "file_mgr.h"
#include "log.h"
#include "orbis_common.h"

#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define MAX_ENTRIES   256
#define MAX_ZIP_ITEMS 512
#define MAX_ZIP_DEPTH 16

#ifdef HOST_SIM
#define DEFAULT_BROWSE_PATH "/data"
#else
#define DEFAULT_BROWSE_PATH "/data"
#endif

typedef struct {
    char   name[128];
    int    is_dir;
    size_t size;
} file_entry_t;

static int cmp_entry(const void *a, const void *b) {
    const file_entry_t *ea = (const file_entry_t *)a;
    const file_entry_t *eb = (const file_entry_t *)b;
    if (ea->is_dir != eb->is_dir) return eb->is_dir - ea->is_dir;
    return strcasecmp(ea->name, eb->name);
}

static int has_dotdot_segment(const char *path) {
    const char *p = path;
    while (*p) {
        if (p[0] == '.' && p[1] == '.' && (p == path || p[-1] == '/') && (p[2] == '/' || p[2] == '\0')) {
            return 1;
        }
        p++;
    }
    return 0;
}

#ifdef HOST_SIM
static pthread_mutex_t g_root_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_host_root[PATH_MAX] = "";

static const char *get_host_root(void) {
    pthread_mutex_lock(&g_root_lock);
    if (g_host_root[0] == '\0') {
        const char *env_root = getenv("ORBIS_ROOT");
        if (env_root && realpath(env_root, g_host_root)) {
            /* OK: use ORBIS_ROOT env var */
        } else {
            /* Fallback: directory of the binary */
            ssize_t len = readlink("/proc/self/exe", g_host_root, sizeof(g_host_root) - 1);
            if (len > 0) {
                g_host_root[len] = '\0';
                char *slash = strrchr(g_host_root, '/');
                if (slash) *slash = '\0';
            } else if (!getcwd(g_host_root, sizeof(g_host_root))) {
                snprintf(g_host_root, sizeof(g_host_root), "/tmp/orbismgr");
            }
        }
        /* Ensure data subdirectory exists as default browse path */
        char data_path[PATH_MAX];
        snprintf(data_path, sizeof(data_path), "%s/data", g_host_root);
        mkdir(data_path, 0755);
    }
    pthread_mutex_unlock(&g_root_lock);
    return g_host_root;
}

static int is_under_dir(const char *path, const char *root) {
    size_t rlen = strlen(root);
    if (rlen == 0) return 0;
    if (strncmp(path, root, rlen) != 0) return 0;
    /* Path must be exactly root, or root/... (with trailing slash separator) */
    /* If root already ends with '/', then path[rlen] can be anything (or \0) */
    if (root[rlen - 1] == '/') {
        return 1; /* prefix matches, and root ends with / so any continuation is under */
    }
    /* If root doesn't end with '/', path[rlen] must be '/' or '\0' */
    return path[rlen] == '\0' || path[rlen] == '/';
}

/* Ensure root ends with '/' for proper prefix comparison */
static void normalize_root_path(char *root) {
    size_t len = strlen(root);
    if (len > 0 && root[len - 1] != '/') {
        root[len] = '/';
        root[len + 1] = '\0';
    }
}
#endif

/* Convert virtual path to full filesystem path for HOST_SIM */
static void virtual_to_full_path(const char *path, char *out, size_t out_len) {
#ifdef HOST_SIM
    const char *root = get_host_root();
    if (path[0] == '/') {
        snprintf(out, out_len, "%s%s", root, path);
    } else {
        snprintf(out, out_len, "%s/%s", root, path);
    }
#else
    snprintf(out, out_len, "%s", path);
#endif
}

static int is_safe_path(const char *path) {
    if (!path || path[0] == '\0') return 0;
    if (has_dotdot_segment(path)) return 0;

    /* Resolve to canonical absolute path first to defeat symlink/.. tricks */
    char resolved[PATH_MAX];

#ifdef HOST_SIM
    const char *root = get_host_root();
    char full_path[PATH_MAX];

    /* For HOST_SIM, paths starting with '/' are virtual paths relative to host root */
    if (path[0] == '/') {
        /* Construct full path: root + path */
        if ((strlen(root) + strlen(path) + 1) >= sizeof(full_path)) {
            return 0;
        }
        snprintf(full_path, sizeof(full_path), "%s%s", root, path);
    } else {
        /* Relative paths - resolve relative to root */
        if ((strlen(root) + strlen(path) + 2) >= sizeof(full_path)) {
            return 0;
        }
        snprintf(full_path, sizeof(full_path), "%s/%s", root, path);
    }

    /* Now resolve the constructed full path */
    if (realpath(full_path, resolved) == NULL) {
        /* If path doesn't exist yet (e.g., for create), resolve parent */
        char parent[PATH_MAX];
        snprintf(parent, sizeof(parent), "%s", full_path);
        char *slash = strrchr(parent, '/');
        if (slash) {
            if (slash == parent) parent[1] = '\0';
            else *slash = '\0';
        } else {
            snprintf(parent, sizeof(parent), ".");
        }
        if (realpath(parent, resolved) == NULL) {
            return 0;  /* Parent doesn't exist or can't be resolved */
        }
    }

    /* Normalize root for proper prefix comparison (ensure trailing slash) */
    char root_norm[PATH_MAX];
    snprintf(root_norm, sizeof(root_norm), "%s", root);
    normalize_root_path(root_norm);

    return is_under_dir(resolved, root_norm);
#else
    /* On PS4, paths are absolute. Resolve with realpath first. */
    if (realpath(path, resolved) == NULL) {
        /* If path doesn't exist yet (e.g., for create), resolve parent */
        char parent[PATH_MAX];
        snprintf(parent, sizeof(parent), "%s", path);
        char *slash = strrchr(parent, '/');
        if (slash) {
            if (slash == parent) parent[1] = '\0';
            else *slash = '\0';
        } else {
            snprintf(parent, sizeof(parent), ".");
        }
        if (realpath(parent, resolved) == NULL) {
            return 0;  /* Parent doesn't exist or can't be resolved */
        }
    }

    /* On PS4, only allow under /data, /user, or /mnt/usbX */
    return (strncmp(resolved, "/data/", 6) == 0 && resolved[6] != '\0') ||
           (strcmp(resolved, "/data") == 0) ||
           (strncmp(resolved, "/user/", 6) == 0 && resolved[6] != '\0') ||
           (strcmp(resolved, "/user") == 0) ||
           (strncmp(resolved, "/mnt/usb", 8) == 0 && resolved[8] >= '0' && resolved[8] <= '7' &&
            (resolved[9] == '\0' || resolved[9] == '/'));
#endif
}

static int is_writable_path(const char *path) {
    int safe = is_safe_path(path);
    if (!safe) {
        return 0;
    }

    /* Construct full path for HOST_SIM to check symlink and root dir */
#ifdef HOST_SIM
    const char *root = get_host_root();
    char full_path[PATH_MAX];

    if (path[0] == '/') {
        if ((strlen(root) + strlen(path) + 1) >= sizeof(full_path)) {
            return 0;
        }
        snprintf(full_path, sizeof(full_path), "%s%s", root, path);
    } else {
        if ((strlen(root) + strlen(path) + 2) >= sizeof(full_path)) {
            return 0;
        }
        snprintf(full_path, sizeof(full_path), "%s/%s", root, path);
    }

    /* Reject symlink target itself if it already exists */
    struct stat lst;
    if (lstat(full_path, &lst) == 0 && S_ISLNK(lst.st_mode)) {
        return 0;
    }

    /* Don't allow writing directly to root directories */
    char resolved[PATH_MAX];
    if (realpath(full_path, resolved) == 0) {
        /* Path may not exist yet - check parent */
        char parent[PATH_MAX];
        snprintf(parent, sizeof(parent), "%s", full_path);
        char *slash = strrchr(parent, '/');
        if (slash) {
            if (slash == parent) parent[1] = '\0';
            else *slash = '\0';
        } else {
            snprintf(parent, sizeof(parent), ".");
        }
        if (realpath(parent, resolved) != 0 && strcmp(resolved, root) == 0) {
            return 0;  /* Parent is root dir */
        }
    } else if (strcmp(resolved, root) == 0) {
        return 0;  /* Path itself is root dir */
    }
#else
    /* Reject symlink target itself if it already exists */
    struct stat lst;
    if (lstat(path, &lst) == 0 && S_ISLNK(lst.st_mode)) {
        return 0;
    }

    /* Don't allow writing directly to / deleting root directories */
    char resolved[PATH_MAX];
    if (realpath(path, resolved) != NULL) {
        if (strcmp(resolved, "/data") == 0 || strcmp(resolved, "/user") == 0 ||
            (strncmp(resolved, "/mnt/usb", 8) == 0 && resolved[8] >= '0' && resolved[8] <= '7' && resolved[9] == '\0')) {
            return 0;
        }
    }
#endif

    return 1;
}

static void sanitize_filename_hdr(const char *src, char *dst, size_t dst_len) {
    if (!dst || dst_len == 0) return;
    size_t j = 0;
    if (src) {
        for (size_t i = 0; src[i] != '\0' && j + 1 < dst_len; i++) {
            unsigned char c = (unsigned char)src[i];
            if (c < 0x20 || c == '"' || c == '\\' || c == ';') continue;
            dst[j++] = (char)c;
        }
    }
    if (j == 0) {
        snprintf(dst, dst_len, "download");
    } else {
        dst[j] = '\0';
    }
}

static const char *guess_mime(const char *path) {
    const char *ext = strrchr(path, '.');
    if (!ext) return "application/octet-stream";
    if (strcasecmp(ext, ".html") == 0 || strcasecmp(ext, ".htm") == 0) return "text/html; charset=utf-8";
    if (strcasecmp(ext, ".js") == 0 || strcasecmp(ext, ".mjs") == 0)  return "application/javascript; charset=utf-8";
    if (strcasecmp(ext, ".css") == 0)  return "text/css; charset=utf-8";
    if (strcasecmp(ext, ".svg") == 0)  return "image/svg+xml";
    if (strcasecmp(ext, ".manifest") == 0 || strcasecmp(ext, ".appcache") == 0) return "text/cache-manifest; charset=utf-8";
    if (strcasecmp(ext, ".png") == 0)  return "image/png";
    if (strcasecmp(ext, ".jpg") == 0 || strcasecmp(ext, ".jpeg") == 0) return "image/jpeg";
    if (strcasecmp(ext, ".gif") == 0)  return "image/gif";
    if (strcasecmp(ext, ".webp") == 0) return "image/webp";
    if (strcasecmp(ext, ".mp4") == 0)  return "video/mp4";
    if (strcasecmp(ext, ".webm") == 0) return "video/webm";
    if (strcasecmp(ext, ".txt") == 0 || strcasecmp(ext, ".log") == 0 ||
        strcasecmp(ext, ".ini") == 0 || strcasecmp(ext, ".json") == 0 ||
        strcasecmp(ext, ".md") == 0  || strcasecmp(ext, ".c") == 0 ||
        strcasecmp(ext, ".h") == 0) {
        return "text/plain; charset=utf-8";
    }
    return "application/octet-stream";
}

/* Strictly parse Content-Length header.
 * Returns >= 0 on success, -1 if absent, -2 if malformed/duplicate/Transfer-Encoding present. */
static int64_t parse_content_length(const char *req, const char *hdr_end) {
    if (!req || !hdr_end || hdr_end < req) return -2;
    const char *real_end = strstr(req, "\r\n\r\n");
    if (real_end && real_end < hdr_end) hdr_end = real_end;

    const char *p = strstr(req, "\r\n");
    if (!p || p > hdr_end) return -2;
    p += 2;

    int has_cl = 0;
    int64_t value = -1;
    while (p < hdr_end) {
        const char *eol = strstr(p, "\r\n");
        if (!eol || eol > hdr_end) eol = hdr_end;
        size_t line_len = (size_t)(eol - p);
        if (line_len >= 18 && strncasecmp(p, "Transfer-Encoding:", 18) == 0) {
            return -2;
        }
        if (line_len >= 15 && strncasecmp(p, "Content-Length:", 15) == 0) {
            if (has_cl) return -2;
            const char *v = p + 15;
            while (v < eol && (*v == ' ' || *v == '\t')) v++;
            const char *vend = eol;
            while (vend > v && (vend[-1] == ' ' || vend[-1] == '\t')) vend--;
            size_t nlen = (size_t)(vend - v);
            char num[32];
            if (nlen == 0 || nlen >= sizeof(num)) return -2;
            memcpy(num, v, nlen);
            num[nlen] = '\0';
            for (size_t i = 0; i < nlen; i++) {
                if (num[i] < '0' || num[i] > '9') return -2;
            }
            errno = 0;
            char *endp = NULL;
            unsigned long long parsed = strtoull(num, &endp, 10);
            if (errno == ERANGE || !endp || *endp != '\0' || parsed > (unsigned long long)INT64_MAX) {
                return -2;
            }
            value = (int64_t)parsed;
            has_cl = 1;
        }
        p = (eol < hdr_end) ? (eol + 2) : hdr_end;
    }
    return has_cl ? value : -1;
}

static int send_all(int fd, const void *data, size_t len) {
    const char *p = (const char *)data;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, p + sent, len - sent, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

void file_mgr_handle_list(int client_fd, const char *req) {
    char path[256];
    if (extract_query_param(req, "path", path, sizeof(path)) != 0 || path[0] == '\0') {
        snprintf(path, sizeof(path), "%s", DEFAULT_BROWSE_PATH);
    }
    if (!is_safe_path(path)) {
        send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Caminho invalido\"}");
        return;
    }

    char full_path[PATH_MAX];
    virtual_to_full_path(path, full_path, sizeof(full_path));

    DIR *dir = opendir(full_path);
    if (!dir) {
        send_http_json(client_fd, "404 Not Found", "{\"ok\":false,\"error\":\"Diretorio nao encontrado\"}");
        return;
    }

    file_entry_t *entries = calloc(MAX_ENTRIES, sizeof(file_entry_t));
    if (!entries) {
        closedir(dir);
        send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false,\"error\":\"Sem memoria\"}");
        return;
    }

    int count = 0;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL && count < MAX_ENTRIES) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char full[512];
        snprintf(full, sizeof(full), "%s/%s", full_path, ent->d_name);
        struct stat st;
        if (stat(full, &st) != 0) continue;

        snprintf(entries[count].name, sizeof(entries[count].name), "%s", ent->d_name);
        entries[count].is_dir = S_ISDIR(st.st_mode) ? 1 : 0;
        entries[count].size = entries[count].is_dir ? 0 : (size_t)st.st_size;
        count++;
    }
    closedir(dir);

    qsort(entries, (size_t)count, sizeof(file_entry_t), cmp_entry);

    strbuf_t sb;
    if (sb_init(&sb, 4096) != 0) {
        free(entries);
        send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false,\"error\":\"Sem memoria\"}");
        return;
    }

    char esc_path[512];
    json_escape(path, esc_path, sizeof(esc_path));
    if (sb_appendf(&sb, "{\"ok\":true,\"path\":\"%s\",\"entries\":[", esc_path) != 0) {
        send_sb_json(client_fd, &sb);
        free(entries);
        return;
    }
    size_t base_len = strlen(path);
    for (int i = 0; i < count; i++) {
        char entry_path[512];
        if (base_len > 0 && path[base_len - 1] == '/') {
            snprintf(entry_path, sizeof(entry_path), "%s%s", path, entries[i].name);
        } else {
            snprintf(entry_path, sizeof(entry_path), "%s/%s", path, entries[i].name);
        }
        char esc_name[256], esc_epath[1024];
        json_escape(entries[i].name, esc_name, sizeof(esc_name));
        json_escape(entry_path, esc_epath, sizeof(esc_epath));
        if (sb_appendf(&sb, "%s{\"name\":\"%s\",\"path\":\"%s\",\"is_dir\":%s,\"size\":%zu}",
                   i > 0 ? "," : "", esc_name, esc_epath,
                   entries[i].is_dir ? "true" : "false", entries[i].size) != 0) {
            send_sb_json(client_fd, &sb);
            free(entries);
            return;
        }
    }
    if (sb_appendf(&sb, "]}") != 0) {
        send_sb_json(client_fd, &sb);
        free(entries);
        return;
    }

    send_sb_json(client_fd, &sb);
    free(entries);
}

void file_mgr_handle_download(int client_fd, const char *req) {
    char path[256];
    char inline_flag[8] = {0};
    if (extract_query_param(req, "path", path, sizeof(path)) != 0 || !is_safe_path(path)) {
        send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Caminho invalido\"}");
        return;
    }
    extract_query_param(req, "inline", inline_flag, sizeof(inline_flag));

    char full_path[PATH_MAX];
    virtual_to_full_path(path, full_path, sizeof(full_path));

    struct stat st;
    if (stat(full_path, &st) != 0 || S_ISDIR(st.st_mode)) {
        send_http_json(client_fd, "404 Not Found", "{\"ok\":false,\"error\":\"Arquivo nao encontrado\"}");
        return;
    }

    FILE *fp = fopen(full_path, "rb");
    if (!fp) {
        send_http_json(client_fd, "403 Forbidden", "{\"ok\":false,\"error\":\"Erro ao abrir arquivo\"}");
        return;
    }

    /* Extend socket timeout for large file streaming (5 minutes) */
    struct timeval tv;
    tv.tv_sec = STREAM_TIMEOUT_SEC;
    tv.tv_usec = 0;
    setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(client_fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    const char *base = strrchr(path, '/');
    base = base ? (base + 1) : path;
    char safe_base[128];
    sanitize_filename_hdr(base, safe_base, sizeof(safe_base));

    const char *ctype = (inline_flag[0] == '1') ? guess_mime(path) : "application/octet-stream";
    const char *disp  = (inline_flag[0] == '1') ? "inline" : "attachment";

    char hdr[512];
    int hlen = snprintf(
        hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: %s\r\n"
        "Content-Disposition: %s; filename=\"%s\"\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n\r\n",
        ctype, disp, safe_base, (size_t)st.st_size
    );
    if (hlen > 0 && send_all(client_fd, hdr, (size_t)hlen) != 0) {
        fclose(fp);
        return;
    }

    char *buf = malloc(STREAM_CHUNK);
    if (buf) {
        size_t n;
        while ((n = fread(buf, 1, STREAM_CHUNK, fp)) > 0) {
            if (send_all(client_fd, buf, n) != 0) break;
        }
        free(buf);
    }
    fclose(fp);
}

static const char *find_bytes(const char *hay, size_t hay_len, const char *needle, size_t needle_len) {
    if (!hay || !needle || needle_len == 0 || hay_len < needle_len) return NULL;
    size_t limit = hay_len - needle_len;
    for (size_t i = 0; i <= limit; i++) {
        if (hay[i] == needle[0] && memcmp(hay + i, needle, needle_len) == 0) {
            return hay + i;
        }
    }
    return NULL;
}

/* Extract form field from multipart/form-data body using strictly bounded byte scans. */
static int extract_multipart_field(const char *body, size_t body_len, const char *field_name, char *out, size_t out_len) {
    if (!body || body_len < 4 || !field_name || field_name[0] == '\0' || !out || out_len == 0) return -1;
    out[0] = '\0';

    const char *boundary = body;
    const char *boundary_end = find_bytes(boundary, body_len, "\r\n", 2);
    if (!boundary_end) return -1;
    size_t boundary_len = (size_t)(boundary_end - boundary);
    if (boundary_len < 3 || boundary_len > 200) return -1;
    if (boundary[0] != '-' || boundary[1] != '-') return -1;
    if (memchr(boundary, '\0', boundary_len) != NULL ||
        memchr(boundary, '\r', boundary_len) != NULL ||
        memchr(boundary, '\n', boundary_len) != NULL) {
        return -1;
    }

    char name_pat[128];
    int np_len = snprintf(name_pat, sizeof(name_pat), "name=\"%s\"", field_name);
    if (np_len <= 0 || (size_t)np_len >= sizeof(name_pat)) return -1;

    const char *body_end = body + body_len;
    const char *part_start = body;
    while (part_start < body_end) {
        const char *found_boundary = find_bytes(part_start, (size_t)(body_end - part_start), boundary, boundary_len);
        if (!found_boundary) break;

        part_start = found_boundary + boundary_len;
        if (part_start + 2 <= body_end && part_start[0] == '-' && part_start[1] == '-') break;
        if (part_start + 2 > body_end || part_start[0] != '\r' || part_start[1] != '\n') break;
        part_start += 2;

        const char *headers_end = find_bytes(part_start, (size_t)(body_end - part_start), "\r\n\r\n", 4);
        if (!headers_end) break;

        const char *disp = part_start;
        int found_field = 0;
        while (disp < headers_end) {
            const char *line_end = find_bytes(disp, (size_t)(headers_end - disp), "\r\n", 2);
            if (!line_end || line_end > headers_end) line_end = headers_end;
            size_t llen = (size_t)(line_end - disp);
            if (llen >= 20 && strncasecmp(disp, "Content-Disposition:", 20) == 0 &&
                find_bytes(disp, llen, name_pat, (size_t)np_len) != NULL) {
                found_field = 1;
                break;
            }
            disp = (line_end < headers_end) ? (line_end + 2) : headers_end;
        }

        const char *value_start = headers_end + 4;
        if (value_start > body_end) break;
        const char *next_boundary = find_bytes(value_start, (size_t)(body_end - value_start), boundary, boundary_len);

        if (found_field) {
            size_t value_len = next_boundary ? (size_t)(next_boundary - value_start) : (size_t)(body_end - value_start);
            while (value_len > 0 && (value_start[value_len - 1] == '\r' || value_start[value_len - 1] == '\n')) {
                value_len--;
            }
            if (memchr(value_start, '\0', value_len) != NULL) return -1;
            if (value_len >= out_len) return -1;
            memcpy(out, value_start, value_len);
            out[value_len] = '\0';
            return 0;
        }

        if (!next_boundary) break;
        part_start = next_boundary;
    }
    return -1;
}

static int is_single_data_pkg_target(const char *path) {
    if (!path || strncmp(path, "/data/pkg/", 10) != 0) return 0;
    if (has_dotdot_segment(path)) return 0;
    const char *name = path + 10;
    if (name[0] == '\0' || strcmp(name, ".") == 0 || strchr(name, '/') != NULL) return 0;
    return 1;
}

void file_mgr_handle_upload(int client_fd, const char *req, const char *body_start, size_t body_avail) {
    char path[256];
    /* Try query string first (for backward compat) */
    if (extract_query_param(req, "path", path, sizeof(path)) != 0) {
        /* Try form body (application/x-www-form-urlencoded) */
        if (extract_form_param(body_start, "path", path, sizeof(path)) != 0) {
            /* Try multipart/form-data */
            if (extract_multipart_field(body_start, body_avail, "path", path, sizeof(path)) != 0) {
                orbis_log_add("ERR", "upload: path param not found, body_avail=%zu", body_avail);
                send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"path parameter required\"}");
                return;
            }
        }
    }

    int need_pkg_dir = is_single_data_pkg_target(path);
    if (need_pkg_dir) {
        /* Allow /data/pkg/<file> on a fresh PS4 before /data/pkg exists,
         * without weakening symlink/traversal checks on /data or /data/pkg. */
        if (!is_writable_path("/data/pkg")) {
            orbis_log_add("ERR", "upload: is_writable_path failed for /data/pkg");
            send_http_json(client_fd, "403 Forbidden", "{\"ok\":false,\"error\":\"Destino nao permitido\"}");
            return;
        }
    } else if (!is_writable_path(path)) {
        orbis_log_add("ERR", "upload: is_writable_path failed for path=%s", path);
        send_http_json(client_fd, "403 Forbidden", "{\"ok\":false,\"error\":\"Destino nao permitido\"}");
        return;
    }

    int64_t content_len = parse_content_length(req, body_start);
    if (content_len == -1) {
        send_http_json(client_fd, "411 Length Required", "{\"ok\":false,\"error\":\"Content-Length ausente\"}");
        return;
    }
    if (content_len < 0) {
        send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Content-Length invalido\"}");
        return;
    }

    char full_path[PATH_MAX];
    virtual_to_full_path(path, full_path, sizeof(full_path));

    if (need_pkg_dir) {
#ifndef HOST_SIM
        if (mkdir("/data/pkg", 0755) != 0 && errno != EEXIST) {
            orbis_log_add("ERR", "upload: falha ao criar /data/pkg (errno=%d)", errno);
            send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false,\"error\":\"Falha ao criar /data/pkg\"}");
            return;
        }
#else
        char pkg_path[PATH_MAX];
        const char *root = get_host_root();
        snprintf(pkg_path, sizeof(pkg_path), "%s/data/pkg", root);
        if (mkdir(pkg_path, 0755) != 0 && errno != EEXIST) {
            orbis_log_add("ERR", "upload: falha ao criar %s (errno=%d)", pkg_path, errno);
            send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false,\"error\":\"Falha ao criar /data/pkg\"}");
            return;
        }
#endif
        /* Re-validate target path now that /data/pkg exists (rejects symlink target). */
        if (!is_writable_path(path)) {
            orbis_log_add("ERR", "upload: is_writable_path failed for path=%s", path);
            send_http_json(client_fd, "403 Forbidden", "{\"ok\":false,\"error\":\"Destino nao permitido\"}");
            return;
        }
    }

    FILE *fp = fopen(full_path, "wb");
    if (!fp) {
        send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false,\"error\":\"Falha ao criar arquivo\"}");
        return;
    }

    /* Extend socket timeout for large file upload (5 minutes) */
    struct timeval tv;
    tv.tv_sec = STREAM_TIMEOUT_SEC;
    tv.tv_usec = 0;
    setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(client_fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    uint64_t remaining = (uint64_t)content_len;
    int write_err = 0;

    if (body_avail > 0 && remaining > 0) {
        size_t to_write = ((uint64_t)body_avail < remaining) ? body_avail : (size_t)remaining;
        if (fwrite(body_start, 1, to_write, fp) != to_write) {
            write_err = 1;
        } else {
            remaining -= (uint64_t)to_write;
        }
    }

    char *buf = malloc(STREAM_CHUNK);
    if (!buf) {
        fclose(fp);
        unlink(full_path);
        send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false,\"error\":\"Sem memoria\"}");
        return;
    }

    while (!write_err && remaining > 0) {
        size_t want = (remaining < (uint64_t)STREAM_CHUNK) ? (size_t)remaining : STREAM_CHUNK;
        ssize_t n = recv(client_fd, buf, want, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        if (fwrite(buf, 1, (size_t)n, fp) != (size_t)n) {
            write_err = 1;
            break;
        }
        remaining -= (uint64_t)n;
    }

    free(buf);
    if (fflush(fp) != 0) write_err = 1;
    if (fclose(fp) != 0) write_err = 1;

    if (write_err) {
        unlink(full_path);
        orbis_log_add("ERR", "Erro de escrita/disco cheio no upload: %s", path);
        send_http_json(client_fd, "507 Insufficient Storage", "{\"ok\":false,\"error\":\"Disco cheio ou erro de escrita\"}");
        return;
    }

    if (remaining > 0) {
        unlink(full_path);
        send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Upload incompleto ou cancelado\"}");
        return;
    }

    orbis_log_add("FILE", "Upload concluido: %s", path);
    send_http_json(client_fd, "200 OK", "{\"ok\":true}");
}

void file_mgr_handle_mkdir(int client_fd, const char *req, const char *body) {
    char path[256];
    if (extract_form_param(body, "path", path, sizeof(path)) != 0 || !is_writable_path(path)) {
        send_http_json(client_fd, "403 Forbidden", "{\"ok\":false,\"error\":\"Caminho nao permitido\"}");
        return;
    }
    char full_path[PATH_MAX];
    virtual_to_full_path(path, full_path, sizeof(full_path));
    if (mkdir(full_path, 0755) != 0) {
        send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Falha ao criar pasta\"}");
        return;
    }
    orbis_log_add("FILE", "Pasta criada: %s", path);
    send_http_json(client_fd, "200 OK", "{\"ok\":true}");
}

void file_mgr_handle_delete(int client_fd, const char *req, const char *body) {
    char path[256];
    if (extract_form_param(body, "path", path, sizeof(path)) != 0 || !is_writable_path(path)) {
        send_http_json(client_fd, "403 Forbidden", "{\"ok\":false,\"error\":\"Caminho protegido\"}");
        return;
    }
    char full_path[PATH_MAX];
    virtual_to_full_path(path, full_path, sizeof(full_path));
    struct stat st;
    if (lstat(full_path, &st) != 0) {
        send_http_json(client_fd, "404 Not Found", "{\"ok\":false,\"error\":\"Nao encontrado\"}");
        return;
    }
    int rc = S_ISDIR(st.st_mode) ? rmdir(full_path) : unlink(full_path);
    if (rc != 0) {
        send_http_json(client_fd, "400 Bad Request",
                       S_ISDIR(st.st_mode)
                           ? "{\"ok\":false,\"error\":\"Falha ao apagar (a pasta precisa estar vazia)\"}"
                           : "{\"ok\":false,\"error\":\"Falha ao apagar\"}");
        return;
    }
    orbis_log_add("FILE", "Removido: %s", path);
    send_http_json(client_fd, "200 OK", "{\"ok\":true}");
}

void file_mgr_handle_rename(int client_fd, const char *req, const char *body) {
    char from[256], to[256];
    if (extract_form_param(body, "from", from, sizeof(from)) != 0 ||
        extract_form_param(body, "to", to, sizeof(to)) != 0 ||
        !is_writable_path(from) || !is_writable_path(to)) {
        send_http_json(client_fd, "403 Forbidden", "{\"ok\":false,\"error\":\"Caminho nao permitido\"}");
        return;
    }
    char full_from[PATH_MAX], full_to[PATH_MAX];
    virtual_to_full_path(from, full_from, sizeof(full_from));
    virtual_to_full_path(to, full_to, sizeof(full_to));
    if (rename(full_from, full_to) != 0) {
        send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Falha ao renomear/mover\"}");
        return;
    }
    orbis_log_add("FILE", "Renomeado: %s -> %s", from, to);
    send_http_json(client_fd, "200 OK", "{\"ok\":true}");
}

void file_mgr_handle_copy(int client_fd, const char *req, const char *body) {
    char from[256], to[256];
    if (extract_form_param(body, "from", from, sizeof(from)) != 0 ||
        extract_form_param(body, "to", to, sizeof(to)) != 0 ||
        !is_safe_path(from) || !is_writable_path(to)) {
        send_http_json(client_fd, "403 Forbidden", "{\"ok\":false,\"error\":\"Caminho nao permitido\"}");
        return;
    }
    if (strcmp(from, to) == 0) {
        send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Origem e destino sao o mesmo arquivo\"}");
        return;
    }
    char full_from[PATH_MAX], full_to[PATH_MAX];
    virtual_to_full_path(from, full_from, sizeof(full_from));
    virtual_to_full_path(to, full_to, sizeof(full_to));
    struct stat st_from, st_to;
    if (stat(full_from, &st_from) != 0 || S_ISDIR(st_from.st_mode)) {
        send_http_json(client_fd, "404 Not Found", "{\"ok\":false,\"error\":\"Arquivo de origem invalido\"}");
        return;
    }
    if (stat(full_to, &st_to) == 0) {
        if (S_ISDIR(st_to.st_mode)) {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Destino e uma pasta\"}");
            return;
        }
        if (st_from.st_dev == st_to.st_dev && st_from.st_ino == st_to.st_ino) {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Origem e destino sao o mesmo arquivo\"}");
            return;
        }
    }
    FILE *src = fopen(full_from, "rb");
    if (!src) {
        send_http_json(client_fd, "404 Not Found", "{\"ok\":false,\"error\":\"Origem nao encontrada\"}");
        return;
    }
    FILE *dst = fopen(full_to, "wb");
    if (!dst) {
        fclose(src);
        send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false,\"error\":\"Falha ao criar destino\"}");
        return;
    }
    char *buf = malloc(STREAM_CHUNK);
    if (!buf) {
        fclose(src); fclose(dst); unlink(full_to);
        send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false,\"error\":\"Sem memoria\"}");
        return;
    }
    int write_err = 0;
    size_t n;
    while ((n = fread(buf, 1, STREAM_CHUNK, src)) > 0) {
        if (fwrite(buf, 1, n, dst) != n) { write_err = 1; break; }
    }
    free(buf);
    fclose(src);
    if (fflush(dst) != 0) write_err = 1;
    if (fclose(dst) != 0) write_err = 1;
    if (write_err) {
        unlink(full_to);
        send_http_json(client_fd, "507 Insufficient Storage", "{\"ok\":false,\"error\":\"Erro ao copiar\"}");
        return;
    }
    orbis_log_add("FILE", "Copiado: %s -> %s", from, to);
    send_http_json(client_fd, "200 OK", "{\"ok\":true}");
}

void file_mgr_handle_save_text(int client_fd, const char *req, const char *body_start, size_t body_avail) {
    char path[256];
    if (extract_query_param(req, "path", path, sizeof(path)) != 0 || !is_writable_path(path)) {
        send_http_json(client_fd, "403 Forbidden", "{\"ok\":false,\"error\":\"Destino protegido\"}");
        return;
    }
    int64_t content_len = parse_content_length(req, body_start);
    if (content_len < 0 || content_len > 512 * 1024) {
        send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Tamanho invalido (max 512 KB)\"}");
        return;
    }

    char full_path[PATH_MAX];
    virtual_to_full_path(path, full_path, sizeof(full_path));

    /* Atomic write: write to temp file in same directory, then rename */
    char tmp_path[PATH_MAX + 16];
    int tn = snprintf(tmp_path, sizeof(tmp_path), "%s.orbistmp", full_path);
    if (tn < 0 || (size_t)tn >= sizeof(tmp_path)) {
        send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Caminho muito longo\"}");
        return;
    }
    FILE *fp = fopen(tmp_path, "wb");
    if (!fp) {
        send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false,\"error\":\"Erro ao criar arquivo temporario\"}");
        return;
    }
    size_t remaining = (size_t)content_len;
    int err = 0;
    if (body_avail > 0 && remaining > 0) {
        size_t w = body_avail < remaining ? body_avail : remaining;
        if (fwrite(body_start, 1, w, fp) != w) err = 1;
        remaining -= w;
    }
    char buf[4096];
    while (!err && remaining > 0) {
        size_t want = remaining < sizeof(buf) ? remaining : sizeof(buf);
        ssize_t n = recv(client_fd, buf, want, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        if (fwrite(buf, 1, (size_t)n, fp) != (size_t)n) err = 1;
        remaining -= (size_t)n;
    }
    if (fflush(fp) != 0) err = 1;
    if (fclose(fp) != 0) err = 1;
    if (err || remaining > 0) {
        unlink(tmp_path);
        send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false,\"error\":\"Falha ao salvar\"}");
        return;
    }
    if (rename(tmp_path, full_path) != 0) {
        unlink(tmp_path);
        send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false,\"error\":\"Falha ao substituir arquivo\"}");
        return;
    }
    orbis_log_add("FILE", "Texto salvo: %s", path);
    send_http_json(client_fd, "200 OK", "{\"ok\":true}");
}

/* ---- ZIP Store (Method 0) streaming builder ---- */
typedef struct {
    char     full_path[512];
    char     rel_path[256];
    uint32_t size;
    uint32_t crc;
    uint32_t local_off;
} zip_item_t;

static uint32_t crc32_update(uint32_t crc, const uint8_t *buf, size_t len) {
    crc = ~crc;
    for (size_t i = 0; i < len; i++) {
        crc ^= buf[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 1) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return ~crc;
}

static void wr_le16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static void collect_zip_items(const char *dir_path, const char *rel_prefix,
                              zip_item_t *items, int *count, int max_items,
                              int *truncated, int depth) {
    if (depth > MAX_ZIP_DEPTH) return;
    DIR *d = opendir(dir_path);
    if (!d) return;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char full[512], rel[256];
        snprintf(full, sizeof(full), "%s/%s", dir_path, ent->d_name);
        if (rel_prefix[0]) snprintf(rel, sizeof(rel), "%s/%s", rel_prefix, ent->d_name);
        else snprintf(rel, sizeof(rel), "%s", ent->d_name);

        struct stat st;
        if (lstat(full, &st) != 0 || S_ISLNK(st.st_mode)) continue;
        if (S_ISDIR(st.st_mode)) {
            collect_zip_items(full, rel, items, count, max_items, truncated, depth + 1);
            if (*truncated) break;
        } else if (S_ISREG(st.st_mode) && st.st_size <= 0x7FFFFFFF) {
            if (*count >= max_items) {
                *truncated = 1;
                break;
            }
            snprintf(items[*count].full_path, sizeof(items[*count].full_path), "%s", full);
            snprintf(items[*count].rel_path, sizeof(items[*count].rel_path), "%s", rel);
            items[*count].size = (uint32_t)st.st_size;
            items[*count].crc = 0;
            (*count)++;
        }
    }
    closedir(d);
}

void file_mgr_handle_zip(int client_fd, const char *req) {
    char path[256];
    if (extract_query_param(req, "path", path, sizeof(path)) != 0 || !is_safe_path(path)) {
        send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Caminho invalido\"}");
        return;
    }
    char full_path[PATH_MAX];
    virtual_to_full_path(path, full_path, sizeof(full_path));
    struct stat st;
    if (stat(full_path, &st) != 0 || !S_ISDIR(st.st_mode)) {
        send_http_json(client_fd, "404 Not Found", "{\"ok\":false,\"error\":\"Pasta nao encontrada\"}");
        return;
    }

    zip_item_t *items = calloc((size_t)MAX_ZIP_ITEMS, sizeof(zip_item_t));
    char *buf = malloc(STREAM_CHUNK);
    if (!items || !buf) {
        free(items); free(buf);
        send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false}");
        return;
    }

    int count = 0;
    int truncated = 0;
    collect_zip_items(full_path, "", items, &count, MAX_ZIP_ITEMS, &truncated, 0);
    if (truncated) {
        free(items);
        free(buf);
        send_http_json(client_fd, "413 Payload Too Large",
                       "{\"ok\":false,\"error\":\"Pasta excede 512 arquivos para ZIP direto\"}");
        return;
    }

    uint64_t raw_bytes = 0;
    for (int i = 0; i < count; i++) {
        raw_bytes += items[i].size;
    }
    if (raw_bytes > (512ULL * 1024ULL * 1024ULL)) {
        free(items);
        free(buf);
        send_http_json(client_fd, "413 Payload Too Large",
                       "{\"ok\":false,\"error\":\"Pasta excede 512 MB para ZIP direto; baixe arquivos individuais\"}");
        return;
    }

    uint64_t total_zip_size = 22;
    uint32_t cur_off = 0;
    for (int i = 0; i < count; i++) {
        FILE *fp = fopen(items[i].full_path, "rb");
        uint32_t crc = 0;
        uint32_t actual = 0;
        if (fp) {
            size_t n;
            while ((n = fread(buf, 1, STREAM_CHUNK, fp)) > 0) {
                crc = crc32_update(crc, (const uint8_t *)buf, n);
                actual += (uint32_t)n;
            }
            fclose(fp);
        }
        items[i].size = actual;
        items[i].crc = crc;
        items[i].local_off = cur_off;
        uint16_t nlen = (uint16_t)strlen(items[i].rel_path);
        uint32_t lsz = 30u + nlen + items[i].size;
        cur_off += lsz;
        total_zip_size += lsz + 46u + nlen;
    }

    const char *base = strrchr(path, '/');
    base = (base && base[1]) ? (base + 1) : "backup";
    char safe_base[128];
    sanitize_filename_hdr(base, safe_base, sizeof(safe_base));

    char hdr[512];
    int hlen = snprintf(
        hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: application/zip\r\n"
        "Content-Disposition: attachment; filename=\"%s.zip\"\r\n"
        "Content-Length: %llu\r\n"
        "Connection: close\r\n\r\n",
        safe_base, (unsigned long long)total_zip_size
    );
    if (hlen > 0 && send_all(client_fd, hdr, (size_t)hlen) != 0) {
        free(items); free(buf);
        return;
    }

    /* Extend socket timeout for ZIP streaming (5 minutes) */
    struct timeval tv;
    tv.tv_sec = STREAM_TIMEOUT_SEC;
    tv.tv_usec = 0;
    setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(client_fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    int send_err = 0;
    for (int i = 0; i < count && !send_err; i++) {
        uint16_t nlen = (uint16_t)strlen(items[i].rel_path);
        uint8_t lfh[30] = {0};
        wr_le32(lfh, 0x04034B50u);
        wr_le16(lfh + 4, 20);
        wr_le32(lfh + 14, items[i].crc);
        wr_le32(lfh + 18, items[i].size);
        wr_le32(lfh + 22, items[i].size);
        wr_le16(lfh + 26, nlen);
        if (send_all(client_fd, lfh, 30) != 0 || send_all(client_fd, items[i].rel_path, nlen) != 0) {
            send_err = 1;
            break;
        }

        uint32_t rem = items[i].size;
        FILE *fp = fopen(items[i].full_path, "rb");
        if (fp) {
            while (rem > 0) {
                size_t want = rem < STREAM_CHUNK ? (size_t)rem : STREAM_CHUNK;
                size_t n = fread(buf, 1, want, fp);
                if (n == 0) {
                    send_err = 1;
                    break;
                }
                if (send_all(client_fd, buf, n) != 0) {
                    send_err = 1;
                    break;
                }
                rem -= (uint32_t)n;
            }
            fclose(fp);
        } else if (rem > 0) {
            send_err = 1;
        }
    }

    if (!send_err) {
        uint32_t cd_off = cur_off;
        uint32_t cd_size = 0;
        for (int i = 0; i < count && !send_err; i++) {
            uint16_t nlen = (uint16_t)strlen(items[i].rel_path);
            uint8_t cdh[46] = {0};
            wr_le32(cdh, 0x02014B50u);
            wr_le16(cdh + 4, 20);
            wr_le16(cdh + 6, 20);
            wr_le32(cdh + 16, items[i].crc);
            wr_le32(cdh + 20, items[i].size);
            wr_le32(cdh + 24, items[i].size);
            wr_le16(cdh + 28, nlen);
            wr_le32(cdh + 42, items[i].local_off);
            if (send_all(client_fd, cdh, 46) != 0 || send_all(client_fd, items[i].rel_path, nlen) != 0) {
                send_err = 1;
                break;
            }
            cd_size += 46u + nlen;
        }

        if (!send_err) {
            uint8_t eocd[22] = {0};
            wr_le32(eocd, 0x06054B50u);
            wr_le16(eocd + 8, (uint16_t)count);
            wr_le16(eocd + 10, (uint16_t)count);
            wr_le32(eocd + 12, cd_size);
            wr_le32(eocd + 16, cd_off);
            if (send_all(client_fd, eocd, 22) == 0) {
                orbis_log_add("FILE", "Backup ZIP baixado: %s (%d arquivos)", path, count);
            }
        }
    }

    free(items);
    free(buf);
}

static int is_cleanup_candidate(const char *name) {
    const char *ext = strrchr(name, '.');
    if (!ext) return 0;
    return strcasecmp(ext, ".tmp") == 0 || strcasecmp(ext, ".part") == 0 ||
           strcasecmp(ext, ".log") == 0 || strcasecmp(ext, ".pkg") == 0;
}

static void scan_cleanup_dir(const char *scan_dir, strbuf_t *sb, int *added) {
    DIR *d = opendir(scan_dir);
    if (!d) return;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && *added < 64) {
        if (ent->d_name[0] == '.' || !is_cleanup_candidate(ent->d_name)) continue;
        char full[512];
        snprintf(full, sizeof(full), "%s/%s", scan_dir, ent->d_name);
        struct stat st;
        if (stat(full, &st) != 0 || S_ISDIR(st.st_mode)) continue;
        const char *ext = strrchr(ent->d_name, '.');
        const char *kind = (ext && strcasecmp(ext, ".pkg") == 0) ? "pkg" : "temp";
        char esc_n[128], esc_p[512];
        json_escape(ent->d_name, esc_n, sizeof(esc_n));
        json_escape(full, esc_p, sizeof(esc_p));
        if (sb_appendf(sb, "%s{\"name\":\"%s\",\"path\":\"%s\",\"kind\":\"%s\",\"size\":%zu}",
                   *added > 0 ? "," : "", esc_n, esc_p, kind, (size_t)st.st_size) != 0) {
            closedir(d);
            return;
        }
        (*added)++;
    }
    closedir(d);
}

void file_mgr_handle_cleanup_scan(int client_fd) {
    strbuf_t sb;
    if (sb_init(&sb, 4096) != 0) {
        send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false}");
        return;
    }
    if (sb_appendf(&sb, "{\"ok\":true,\"items\":[") != 0) {
        send_sb_json(client_fd, &sb);
        return;
    }
    int added = 0;
#ifdef HOST_SIM
    scan_cleanup_dir(".", &sb, &added);
#else
    scan_cleanup_dir("/data", &sb, &added);
    scan_cleanup_dir("/data/pkg", &sb, &added);
#endif
    if (sb_check_oom(&sb) != 0) { send_sb_json(client_fd, &sb); return; }
    if (sb_appendf(&sb, "]}") != 0) { send_sb_json(client_fd, &sb); return; }
    send_sb_json(client_fd, &sb);
}

void file_mgr_handle_app_icon(int client_fd, const char *req) {
    char tid[32] = {0};
    if (extract_query_param(req, "tid", tid, sizeof(tid)) != 0 || !is_valid_title_id(tid, 4, 16)) {
        send_http_bytes(client_fd, "404 Not Found", "text/plain; charset=utf-8", NULL, "Not Found", 9);
        return;
    }

    FILE *fp = NULL;
#ifdef HOST_SIM
    fp = fopen("./icon0.png", "rb");
#else
    char path[256];
    const char *fmts[3] = {
        "/user/appmeta/%s/icon0.png",
        "/system_data/priv/appmeta/%s/icon0.png",
        "/user/app/%s/sce_sys/icon0.png"
    };
    for (int i = 0; i < 3 && !fp; i++) {
        snprintf(path, sizeof(path), fmts[i], tid);
        fp = fopen(path, "rb");
    }
#endif
    if (!fp) {
        send_http_bytes(client_fd, "404 Not Found", "text/plain; charset=utf-8", NULL, "Not Found", 9);
        return;
    }

    struct stat st;
    if (fstat(fileno(fp), &st) != 0 || st.st_size <= 0 || st.st_size > 2 * 1024 * 1024) {
        fclose(fp);
        send_http_bytes(client_fd, "404 Not Found", "text/plain; charset=utf-8", NULL, "Not Found", 9);
        return;
    }

    char hdr[256];
    int hlen = snprintf(hdr, sizeof(hdr),
                        "HTTP/1.1 200 OK\r\n"
                        "Content-Type: image/png\r\n"
                        "Content-Length: %zu\r\n"
                        "Cache-Control: max-age=86400\r\n"
                        "Connection: close\r\n\r\n",
                        (size_t)st.st_size);
    if (hlen > 0 && send_all(client_fd, hdr, (size_t)hlen) != 0) {
        fclose(fp);
        return;
    }

    char buf[16384];
    size_t nr;
    while ((nr = fread(buf, 1, sizeof(buf), fp)) > 0) {
        if (send_all(client_fd, buf, nr) != 0) {
            fclose(fp);
            return;
        }
    }
    fclose(fp);
}

#ifdef HOST_SIM
#define WEBKITTY_DIR "./webkitty"
#else
#define WEBKITTY_DIR "/data/webkitty"
#endif

void file_mgr_handle_webkitty(int client_fd, const char *req) {
    const char *sp1 = strchr(req, ' ');
    if (!sp1) {
        send_http_bytes(client_fd, "400 Bad Request", "text/plain; charset=utf-8", NULL, "Bad Request", 11);
        return;
    }
    const char *uri = sp1 + 1;
    const char *sp2 = strpbrk(uri, " \r\n");
    size_t uri_len = sp2 ? (size_t)(sp2 - uri) : strlen(uri);

    /* Strip query string if any */
    const char *q = memchr(uri, '?', uri_len);
    if (q) uri_len = (size_t)(q - uri);

    if (uri_len < 9 || strncmp(uri, "/webkitty", 9) != 0) {
        send_http_bytes(client_fd, "404 Not Found", "text/plain; charset=utf-8", NULL, "Not Found", 9);
        return;
    }

    if (uri_len == 9 && strncmp(uri, "/webkitty", 9) == 0) {
        const char *redir =
            "HTTP/1.1 302 Found\r\n"
            "Location: /webkitty/\r\n"
            "Content-Length: 0\r\n"
            "Connection: close\r\n\r\n";
        send_all(client_fd, redir, strlen(redir));
        return;
    }

    char rel[256] = "index.html";
    if (uri_len > 10 && uri[9] == '/') {
        size_t rlen = uri_len - 10;
        if (rlen >= sizeof(rel)) rlen = sizeof(rel) - 1;
        char raw[256];
        memcpy(raw, uri + 10, rlen);
        raw[rlen] = '\0';
        url_decode(raw, rel, sizeof(rel));
        if (rel[0] == '\0' || rel[strlen(rel) - 1] == '/') {
            snprintf(rel, sizeof(rel), "index.html");
        }
    }

    if (rel[0] == '/' || has_dotdot_segment(rel)) {
        send_http_bytes(client_fd, "403 Forbidden", "text/plain; charset=utf-8", NULL, "Forbidden", 9);
        return;
    }

    char full[PATH_MAX];
    int fn = snprintf(full, sizeof(full), "%s/%s", WEBKITTY_DIR, rel);
    if (fn < 0 || (size_t)fn >= sizeof(full)) {
        send_http_bytes(client_fd, "400 Bad Request", "text/plain; charset=utf-8", NULL, "Bad Request", 11);
        return;
    }

    char base_real[PATH_MAX], full_real[PATH_MAX];
    if (realpath(WEBKITTY_DIR, base_real) == NULL || realpath(full, full_real) == NULL) {
        if (strcmp(rel, "index.html") == 0) {
            const char *msg =
                "<!DOCTYPE html><html lang='pt-BR'><head><meta charset='utf-8'>"
                "<title>WebKitty Local</title></head><body style='font-family:sans-serif;padding:24px'>"
                "<h2>WebKitty Local nao encontrado</h2>"
                "<p>Copie os arquivos do <code>ArabPixel/WebKitty</code> para <code>" WEBKITTY_DIR "</code> "
                "(com <code>index.html</code> e <code>cache.manifest</code>).</p>"
                "</body></html>";
            send_http_bytes(client_fd, "404 Not Found", "text/html; charset=utf-8", NULL, msg, strlen(msg));
            return;
        }
        send_http_bytes(client_fd, "404 Not Found", "text/plain; charset=utf-8", NULL, "Not Found", 9);
        return;
    }
    size_t blen = strlen(base_real);
    if (strncmp(full_real, base_real, blen) != 0 || full_real[blen] != '/') {
        send_http_bytes(client_fd, "403 Forbidden", "text/plain; charset=utf-8", NULL, "Forbidden", 9);
        return;
    }

    struct stat st;
    if (lstat(full, &st) != 0 || S_ISLNK(st.st_mode) || stat(full_real, &st) != 0 || !S_ISREG(st.st_mode)) {
        send_http_bytes(client_fd, "404 Not Found", "text/plain; charset=utf-8", NULL, "Not Found", 9);
        return;
    }

    FILE *fp = fopen(full_real, "rb");
    if (!fp) {
        send_http_bytes(client_fd, "403 Forbidden", "text/plain; charset=utf-8", NULL, "Forbidden", 9);
        return;
    }

    const char *ctype = guess_mime(full_real);
    /* Allow PS4 ApplicationCache to store WebKitty offline */
    char hdr[384];
    int hlen = snprintf(
        hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Cache-Control: public, max-age=3600\r\n"
        "Connection: close\r\n\r\n",
        ctype, (size_t)st.st_size
    );
    if (hlen > 0 && send_all(client_fd, hdr, (size_t)hlen) != 0) {
        fclose(fp);
        return;
    }

    char *buf = malloc(STREAM_CHUNK);
    if (buf) {
        size_t nr;
        while ((nr = fread(buf, 1, STREAM_CHUNK, fp)) > 0) {
            if (send_all(client_fd, buf, nr) != 0) break;
        }
        free(buf);
    }
    fclose(fp);
}
