#include "file_mgr.h"
#include "log.h"
#include "orbis_common.h"

#include <sys/socket.h>
#include <sys/stat.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAX_ENTRIES 256

#ifdef HOST_SIM
#define DEFAULT_BROWSE_PATH "."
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

static int is_safe_path(const char *path) {
    if (!path || path[0] == '\0') return 0;
    if (has_dotdot_segment(path)) return 0;
#ifdef HOST_SIM
    if (path[0] == '/' && strncmp(path, "/Users/macbookpro/Downloads/orbis-manager", 41) != 0) {
        return 0;
    }
    return 1;
#else
    return path[0] == '/';
#endif
}

static int is_writable_path(const char *path) {
    if (!is_safe_path(path)) return 0;
#ifdef HOST_SIM
    if (path[0] == '.') return 1;
    return strncmp(path, "/Users/macbookpro/Downloads/orbis-manager/", 42) == 0;
#else
    return strncmp(path, "/data/", 6) == 0 ||
           strncmp(path, "/user/", 6) == 0 ||
           strncmp(path, "/mnt/usb", 8) == 0;
#endif
}

static const char *guess_mime(const char *path) {
    const char *ext = strrchr(path, '.');
    if (!ext) return "application/octet-stream";
    if (strcasecmp(ext, ".png") == 0)  return "image/png";
    if (strcasecmp(ext, ".jpg") == 0 || strcasecmp(ext, ".jpeg") == 0) return "image/jpeg";
    if (strcasecmp(ext, ".gif") == 0)  return "image/gif";
    if (strcasecmp(ext, ".webp") == 0) return "image/webp";
    if (strcasecmp(ext, ".mp4") == 0)  return "video/mp4";
    if (strcasecmp(ext, ".txt") == 0 || strcasecmp(ext, ".log") == 0 ||
        strcasecmp(ext, ".ini") == 0 || strcasecmp(ext, ".json") == 0) {
        return "text/plain; charset=utf-8";
    }
    return "application/octet-stream";
}

static int64_t parse_content_length(const char *req, const char *hdr_end) {
    const char *p = req;
    while (p < hdr_end) {
        const char *eol = strstr(p, "\r\n");
        if (!eol || eol > hdr_end) eol = hdr_end;
        if ((size_t)(eol - p) > 15 && strncasecmp(p, "Content-Length:", 15) == 0) {
            const char *v = p + 15;
            while (v < eol && (*v == ' ' || *v == '\t')) v++;
            return (int64_t)strtoll(v, NULL, 10);
        }
        p = (eol < hdr_end) ? (eol + 2) : hdr_end;
    }
    return -1;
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

    DIR *dir = opendir(path);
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
        snprintf(full, sizeof(full), "%s/%s", strcmp(path, "/") == 0 ? "" : path, ent->d_name);
        struct stat st;
        if (stat(full, &st) != 0) continue;

        snprintf(entries[count].name, sizeof(entries[count].name), "%s", ent->d_name);
        entries[count].is_dir = S_ISDIR(st.st_mode) ? 1 : 0;
        entries[count].size = entries[count].is_dir ? 0 : (size_t)st.st_size;
        count++;
    }
    closedir(dir);

    qsort(entries, (size_t)count, sizeof(file_entry_t), cmp_entry);

    size_t cap = 16384;
    char *json = malloc(cap);
    if (!json) {
        free(entries);
        send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false,\"error\":\"Sem memoria\"}");
        return;
    }

    char esc_path[512];
    json_escape(path, esc_path, sizeof(esc_path));
    size_t off = 0;
    appendf(json, cap, &off, "{\"ok\":true,\"path\":\"%s\",\"entries\":[", esc_path);
    for (int i = 0; i < count && off + 256 < cap; i++) {
        char esc_name[256];
        json_escape(entries[i].name, esc_name, sizeof(esc_name));
        appendf(json, cap, &off, "%s{\"name\":\"%s\",\"is_dir\":%s,\"size\":%zu}",
                i > 0 ? "," : "", esc_name, entries[i].is_dir ? "true" : "false", entries[i].size);
    }
    appendf(json, cap, &off, "]}");

    send_http_json(client_fd, "200 OK", json);
    free(json);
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

    struct stat st;
    if (stat(path, &st) != 0 || S_ISDIR(st.st_mode)) {
        send_http_json(client_fd, "404 Not Found", "{\"ok\":false,\"error\":\"Arquivo nao encontrado\"}");
        return;
    }

    FILE *fp = fopen(path, "rb");
    if (!fp) {
        send_http_json(client_fd, "403 Forbidden", "{\"ok\":false,\"error\":\"Erro ao abrir arquivo\"}");
        return;
    }

    const char *base = strrchr(path, '/');
    base = base ? (base + 1) : path;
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
        ctype, disp, base, (size_t)st.st_size
    );
    if (hlen > 0) send(client_fd, hdr, (size_t)hlen, 0);

    char *buf = malloc(STREAM_CHUNK);
    if (buf) {
        size_t n;
        while ((n = fread(buf, 1, STREAM_CHUNK, fp)) > 0) {
            size_t sent = 0;
            while (sent < n) {
                ssize_t w = send(client_fd, buf + sent, n - sent, 0);
                if (w <= 0) { n = 0; break; }
                sent += (size_t)w;
            }
            if (n == 0) break;
        }
        free(buf);
    }
    fclose(fp);
}

void file_mgr_handle_upload(int client_fd, const char *req, const char *body_start, size_t body_avail) {
    char path[256];
    if (extract_query_param(req, "path", path, sizeof(path)) != 0 || !is_writable_path(path)) {
        send_http_json(client_fd, "403 Forbidden", "{\"ok\":false,\"error\":\"Destino nao permitido\"}");
        return;
    }

    int64_t content_len = parse_content_length(req, body_start);
    if (content_len < 0) {
        send_http_json(client_fd, "411 Length Required", "{\"ok\":false,\"error\":\"Content-Length ausente\"}");
        return;
    }

    FILE *fp = fopen(path, "wb");
    if (!fp) {
        send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false,\"error\":\"Falha ao criar arquivo\"}");
        return;
    }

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
        unlink(path);
        send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false,\"error\":\"Sem memoria\"}");
        return;
    }

    while (!write_err && remaining > 0) {
        size_t want = (remaining < (uint64_t)STREAM_CHUNK) ? (size_t)remaining : STREAM_CHUNK;
        ssize_t n = recv(client_fd, buf, want, 0);
        if (n <= 0) break;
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
        unlink(path);
        orbis_log_add("ERR", "Erro de escrita/disco cheio no upload: %s", path);
        send_http_json(client_fd, "507 Insufficient Storage", "{\"ok\":false,\"error\":\"Disco cheio ou erro de escrita\"}");
        return;
    }

    if (remaining > 0) {
        unlink(path);
        send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Upload incompleto ou cancelado\"}");
        return;
    }

    orbis_log_add("FILE", "Upload concluido: %s", path);
    send_http_json(client_fd, "200 OK", "{\"ok\":true}");
}

void file_mgr_handle_mkdir(int client_fd, const char *req) {
    char path[256];
    if (extract_query_param(req, "path", path, sizeof(path)) != 0 || !is_writable_path(path)) {
        send_http_json(client_fd, "403 Forbidden", "{\"ok\":false,\"error\":\"Caminho nao permitido\"}");
        return;
    }
    if (mkdir(path, 0755) != 0) {
        send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Falha ao criar pasta\"}");
        return;
    }
    orbis_log_add("FILE", "Pasta criada: %s", path);
    send_http_json(client_fd, "200 OK", "{\"ok\":true}");
}

void file_mgr_handle_delete(int client_fd, const char *req) {
    char path[256];
    if (extract_query_param(req, "path", path, sizeof(path)) != 0 || !is_writable_path(path)) {
        send_http_json(client_fd, "403 Forbidden", "{\"ok\":false,\"error\":\"Caminho protegido\"}");
        return;
    }
    struct stat st;
    if (stat(path, &st) != 0) {
        send_http_json(client_fd, "404 Not Found", "{\"ok\":false,\"error\":\"Nao encontrado\"}");
        return;
    }
    int rc = S_ISDIR(st.st_mode) ? rmdir(path) : unlink(path);
    if (rc != 0) {
        send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Falha ao apagar\"}");
        return;
    }
    orbis_log_add("FILE", "Removido: %s", path);
    send_http_json(client_fd, "200 OK", "{\"ok\":true}");
}

void file_mgr_handle_rename(int client_fd, const char *req) {
    char from[256], to[256];
    if (extract_query_param(req, "from", from, sizeof(from)) != 0 ||
        extract_query_param(req, "to", to, sizeof(to)) != 0 ||
        !is_writable_path(from) || !is_writable_path(to)) {
        send_http_json(client_fd, "403 Forbidden", "{\"ok\":false,\"error\":\"Caminho nao permitido\"}");
        return;
    }
    if (rename(from, to) != 0) {
        send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Falha ao renomear/mover\"}");
        return;
    }
    orbis_log_add("FILE", "Renomeado: %s -> %s", from, to);
    send_http_json(client_fd, "200 OK", "{\"ok\":true}");
}

void file_mgr_handle_copy(int client_fd, const char *req) {
    char from[256], to[256];
    if (extract_query_param(req, "from", from, sizeof(from)) != 0 ||
        extract_query_param(req, "to", to, sizeof(to)) != 0 ||
        !is_safe_path(from) || !is_writable_path(to)) {
        send_http_json(client_fd, "403 Forbidden", "{\"ok\":false,\"error\":\"Caminho nao permitido\"}");
        return;
    }
    if (strcmp(from, to) == 0) {
        send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Origem e destino sao o mesmo arquivo\"}");
        return;
    }
    struct stat st_from, st_to;
    if (stat(from, &st_from) != 0 || S_ISDIR(st_from.st_mode)) {
        send_http_json(client_fd, "404 Not Found", "{\"ok\":false,\"error\":\"Arquivo de origem invalido\"}");
        return;
    }
    if (stat(to, &st_to) == 0) {
        if (S_ISDIR(st_to.st_mode)) {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Destino e uma pasta\"}");
            return;
        }
        if (st_from.st_dev == st_to.st_dev && st_from.st_ino == st_to.st_ino) {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Origem e destino sao o mesmo arquivo\"}");
            return;
        }
    }
    FILE *src = fopen(from, "rb");
    if (!src) {
        send_http_json(client_fd, "404 Not Found", "{\"ok\":false,\"error\":\"Origem nao encontrada\"}");
        return;
    }
    FILE *dst = fopen(to, "wb");
    if (!dst) {
        fclose(src);
        send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false,\"error\":\"Falha ao criar destino\"}");
        return;
    }
    char *buf = malloc(STREAM_CHUNK);
    if (!buf) {
        fclose(src); fclose(dst); unlink(to);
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
        unlink(to);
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
    FILE *fp = fopen(path, "wb");
    if (!fp) {
        send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false,\"error\":\"Erro ao abrir arquivo\"}");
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
        if (n <= 0) break;
        if (fwrite(buf, 1, (size_t)n, fp) != (size_t)n) err = 1;
        remaining -= (size_t)n;
    }
    if (fflush(fp) != 0) err = 1;
    if (fclose(fp) != 0) err = 1;
    if (err || remaining > 0) {
        send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false,\"error\":\"Falha ao salvar\"}");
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

static void collect_zip_items(const char *dir_path, const char *rel_prefix, zip_item_t *items, int *count, int max_items) {
    DIR *d = opendir(dir_path);
    if (!d) return;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && *count < max_items) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char full[512], rel[256];
        snprintf(full, sizeof(full), "%s/%s", strcmp(dir_path, "/") == 0 ? "" : dir_path, ent->d_name);
        if (rel_prefix[0]) snprintf(rel, sizeof(rel), "%s/%s", rel_prefix, ent->d_name);
        else snprintf(rel, sizeof(rel), "%s", ent->d_name);

        struct stat st;
        if (stat(full, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            collect_zip_items(full, rel, items, count, max_items);
        } else if (S_ISREG(st.st_mode) && st.st_size <= 0x7FFFFFFF) {
            snprintf(items[*count].full_path, sizeof(items[*count].full_path), "%s", full);
            snprintf(items[*count].rel_path, sizeof(items[*count].rel_path), "%s", rel);
            items[*count].size = (uint32_t)st.st_size;
            items[*count].crc = 0;
            (*count)++;
        }
    }
    closedir(d);
}

static int send_all(int fd, const void *data, size_t len) {
    const char *p = (const char *)data;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, p + sent, len - sent, 0);
        if (n <= 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

void file_mgr_handle_zip(int client_fd, const char *req) {
    char path[256];
    if (extract_query_param(req, "path", path, sizeof(path)) != 0 || !is_safe_path(path)) {
        send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Caminho invalido\"}");
        return;
    }
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) {
        send_http_json(client_fd, "404 Not Found", "{\"ok\":false,\"error\":\"Pasta nao encontrada\"}");
        return;
    }

    int max_items = 128;
    zip_item_t *items = calloc((size_t)max_items, sizeof(zip_item_t));
    char *buf = malloc(STREAM_CHUNK);
    if (!items || !buf) {
        free(items); free(buf);
        send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false}");
        return;
    }

    int count = 0;
    collect_zip_items(path, "", items, &count, max_items);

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
        if (fp) {
            size_t n;
            while ((n = fread(buf, 1, STREAM_CHUNK, fp)) > 0) {
                crc = crc32_update(crc, (const uint8_t *)buf, n);
            }
            fclose(fp);
        }
        items[i].crc = crc;
        items[i].local_off = cur_off;
        uint16_t nlen = (uint16_t)strlen(items[i].rel_path);
        uint32_t lsz = 30u + nlen + items[i].size;
        cur_off += lsz;
        total_zip_size += lsz + 46u + nlen;
    }

    const char *base = strrchr(path, '/');
    base = (base && base[1]) ? (base + 1) : "backup";
    char hdr[512];
    int hlen = snprintf(
        hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: application/zip\r\n"
        "Content-Disposition: attachment; filename=\"%s.zip\"\r\n"
        "Content-Length: %llu\r\n"
        "Connection: close\r\n\r\n",
        base, (unsigned long long)total_zip_size
    );
    if (hlen > 0 && send_all(client_fd, hdr, (size_t)hlen) != 0) {
        free(items); free(buf);
        return;
    }

    for (int i = 0; i < count; i++) {
        uint16_t nlen = (uint16_t)strlen(items[i].rel_path);
        uint8_t lfh[30] = {0};
        wr_le32(lfh, 0x04034B50u);
        wr_le16(lfh + 4, 20);
        wr_le32(lfh + 14, items[i].crc);
        wr_le32(lfh + 18, items[i].size);
        wr_le32(lfh + 22, items[i].size);
        wr_le16(lfh + 26, nlen);
        if (send_all(client_fd, lfh, 30) != 0 || send_all(client_fd, items[i].rel_path, nlen) != 0) break;

        FILE *fp = fopen(items[i].full_path, "rb");
        if (fp) {
            size_t n;
            while ((n = fread(buf, 1, STREAM_CHUNK, fp)) > 0) {
                if (send_all(client_fd, buf, n) != 0) break;
            }
            fclose(fp);
        }
    }

    uint32_t cd_off = cur_off;
    uint32_t cd_size = 0;
    for (int i = 0; i < count; i++) {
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
        send_all(client_fd, cdh, 46);
        send_all(client_fd, items[i].rel_path, nlen);
        cd_size += 46u + nlen;
    }

    uint8_t eocd[22] = {0};
    wr_le32(eocd, 0x06054B50u);
    wr_le16(eocd + 8, (uint16_t)count);
    wr_le16(eocd + 10, (uint16_t)count);
    wr_le32(eocd + 12, cd_size);
    wr_le32(eocd + 16, cd_off);
    send_all(client_fd, eocd, 22);

    orbis_log_add("FILE", "Backup ZIP baixado: %s (%d arquivos)", path, count);
    free(items);
    free(buf);
}

static int is_cleanup_candidate(const char *name) {
    const char *ext = strrchr(name, '.');
    if (!ext) return 0;
    return strcasecmp(ext, ".tmp") == 0 || strcasecmp(ext, ".part") == 0 ||
           strcasecmp(ext, ".log") == 0 || strcasecmp(ext, ".pkg") == 0;
}

void file_mgr_handle_cleanup_scan(int client_fd) {
    const char *scan_dir = DEFAULT_BROWSE_PATH;
    DIR *d = opendir(scan_dir);
    size_t cap = 16384;
    char *json = malloc(cap);
    if (!json) {
        if (d) closedir(d);
        send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false}");
        return;
    }

    size_t off = 0;
    appendf(json, cap, &off, "{\"ok\":true,\"items\":[");
    int added = 0;
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL && added < 64 && off + 300 < cap) {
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
            appendf(json, cap, &off, "%s{\"name\":\"%s\",\"path\":\"%s\",\"kind\":\"%s\",\"size\":%zu}",
                    added > 0 ? "," : "", esc_n, esc_p, kind, (size_t)st.st_size);
            added++;
        }
        closedir(d);
    }
    appendf(json, cap, &off, "]}");
    send_http_json(client_fd, "200 OK", json);
    free(json);
}

void file_mgr_handle_app_icon(int client_fd, const char *req) {
    char tid[32] = {0};
    if (extract_query_param(req, "tid", tid, sizeof(tid)) != 0 || strlen(tid) < 4 || strlen(tid) > 16) {
        send_http_bytes(client_fd, "404 Not Found", "text/plain; charset=utf-8", NULL, "Not Found", 9);
        return;
    }
    for (size_t i = 0; tid[i] != '\0'; i++) {
        unsigned char c = (unsigned char)tid[i];
        int ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
        if (!ok) {
            send_http_bytes(client_fd, "400 Bad Request", "text/plain; charset=utf-8", NULL, "Bad Request", 11);
            return;
        }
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
    if (hlen > 0) send(client_fd, hdr, (size_t)hlen, 0);

    char buf[16384];
    size_t nr;
    while ((nr = fread(buf, 1, sizeof(buf), fp)) > 0) {
        size_t sent = 0;
        while (sent < nr) {
            ssize_t w = send(client_fd, buf + sent, nr - sent, 0);
            if (w <= 0) { fclose(fp); return; }
            sent += (size_t)w;
        }
    }
    fclose(fp);
}
