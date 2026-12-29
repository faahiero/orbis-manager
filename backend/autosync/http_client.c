#include "http_client.h"
#include "sfo.h"
#include "sha256.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#if defined(__ORBIS__) && !defined(MSG_NOSIGNAL) && !defined(SO_NOSIGPIPE)
#error "PS4 Orbis requer MSG_NOSIGNAL ou SO_NOSIGPIPE para evitar SIGPIPE fatal"
#endif

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#if defined(__ORBIS__) && !defined(O_NOFOLLOW)
#error "PS4 Orbis requer O_NOFOLLOW para leitura segura contra symlinks"
#endif

#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif

#define AUTOSYNC_STREAM_BUF_SIZE    (64u * 1024u)
#define AUTOSYNC_MAX_DOWNLOAD_BYTES (256LL * 1024LL * 1024LL)
#define AUTOSYNC_MAX_TIMEOUT_SEC    120
#define AUTOSYNC_MAX_TRANSFER_MS    900000LL
#define AUTOSYNC_MAX_ACTIVE_SOCKS   12

static pthread_mutex_t g_sock_mutex = PTHREAD_MUTEX_INITIALIZER;
static int g_active_socks[AUTOSYNC_MAX_ACTIVE_SOCKS] = {
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1
};
static atomic_bool g_abort_requested = false;

static bool is_abort_requested(void) {
    return atomic_load(&g_abort_requested);
}

static bool register_active_sock(int sock) {
    pthread_mutex_lock(&g_sock_mutex);
    if (atomic_load(&g_abort_requested)) {
        pthread_mutex_unlock(&g_sock_mutex);
        return false;
    }
    bool placed = false;
    for (size_t i = 0; i < AUTOSYNC_MAX_ACTIVE_SOCKS; i++) {
        if (g_active_socks[i] < 0) {
            g_active_socks[i] = sock;
            placed = true;
            break;
        }
    }
    pthread_mutex_unlock(&g_sock_mutex);
    return placed;
}

static void clear_and_close_sock(int sock) {
    pthread_mutex_lock(&g_sock_mutex);
    for (size_t i = 0; i < AUTOSYNC_MAX_ACTIVE_SOCKS; i++) {
        if (g_active_socks[i] == sock) {
            g_active_socks[i] = -1;
        }
    }
    close(sock);
    pthread_mutex_unlock(&g_sock_mutex);
}

void autosync_http_abort_active(void) {
    pthread_mutex_lock(&g_sock_mutex);
    atomic_store(&g_abort_requested, true);
    for (size_t i = 0; i < AUTOSYNC_MAX_ACTIVE_SOCKS; i++) {
        if (g_active_socks[i] >= 0) {
            (void)shutdown(g_active_socks[i], SHUT_RDWR);
        }
    }
    pthread_mutex_unlock(&g_sock_mutex);
}

void autosync_http_reset_abort(void) {
    pthread_mutex_lock(&g_sock_mutex);
    atomic_store(&g_abort_requested, false);
    pthread_mutex_unlock(&g_sock_mutex);
}

static bool is_ascii_upper(unsigned char c) {
    return c >= 'A' && c <= 'Z';
}

static bool is_ascii_digit(unsigned char c) {
    return c >= '0' && c <= '9';
}

static bool is_ascii_alnum(unsigned char c) {
    return is_ascii_digit(c) || is_ascii_upper(c) || (c >= 'a' && c <= 'z');
}

static char ascii_lower(char c) {
    if (c >= 'A' && c <= 'Z') return (char)(c + ('a' - 'A'));
    return c;
}

static bool has_whitespace_or_control(const char *s) {
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p <= 0x20u || *p == 0x7Fu) return true;
    }
    return false;
}

static int clamp_timeout_sec(int raw_timeout) {
    if (raw_timeout <= 0) return 15;
    if (raw_timeout > AUTOSYNC_MAX_TIMEOUT_SEC) return AUTOSYNC_MAX_TIMEOUT_SEC;
    return raw_timeout;
}

bool autosync_is_valid_title_id(const char *title_id) {
    if (!title_id) return false;
    for (size_t i = 0; i < 4; i++) {
        if (title_id[i] == '\0' || !is_ascii_upper((unsigned char)title_id[i])) return false;
    }
    for (size_t i = 4; i < 9; i++) {
        if (title_id[i] == '\0' || !is_ascii_digit((unsigned char)title_id[i])) return false;
    }
    return title_id[9] == '\0';
}

int autosync_url_encode(const char *src, char *dst, size_t dst_size) {
    if (!src || !dst || dst_size == 0) return -1;
    static const char hex[] = "0123456789ABCDEF";
    size_t pos = 0;

    for (const unsigned char *p = (const unsigned char *)src; *p; p++) {
        if (is_ascii_alnum(*p) || *p == '-' || *p == '_' || *p == '.' || *p == '~') {
            if (pos + 1 >= dst_size) return -1;
            dst[pos++] = (char)*p;
        } else {
            if (pos + 3 >= dst_size) return -1;
            dst[pos++] = '%';
            dst[pos++] = hex[(*p >> 4) & 0x0Fu];
            dst[pos++] = hex[*p & 0x0Fu];
        }
    }
    dst[pos] = '\0';
    return 0;
}

int autosync_json_escape(const char *src, char *dst, size_t dst_size) {
    if (!src || !dst || dst_size == 0) return -1;
    size_t pos = 0;

    for (const unsigned char *p = (const unsigned char *)src; *p; p++) {
        const char *esc = NULL;
        char ubuf[7];
        if (*p == '"') esc = "\\\"";
        else if (*p == '\\') esc = "\\\\";
        else if (*p == '\b') esc = "\\b";
        else if (*p == '\f') esc = "\\f";
        else if (*p == '\n') esc = "\\n";
        else if (*p == '\r') esc = "\\r";
        else if (*p == '\t') esc = "\\t";
        else if (*p < 0x20u || *p == 0x7Fu) {
            snprintf(ubuf, sizeof(ubuf), "\\u%04x", *p);
            esc = ubuf;
        }

        if (esc) {
            size_t elen = strlen(esc);
            if (pos + elen >= dst_size) return -1;
            memcpy(dst + pos, esc, elen);
            pos += elen;
        } else {
            if (pos + 1 >= dst_size) return -1;
            dst[pos++] = (char)*p;
        }
    }
    dst[pos] = '\0';
    return 0;
}

static long long monotonic_ms(void) {
#if defined(CLOCK_MONOTONIC)
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000L);
    }
#endif
    return (long long)time(NULL) * 1000LL;
}

static int wait_fd(int sock, short events, long long deadline_ms) {
    for (;;) {
        if (is_abort_requested()) return -1;
        long long rem = deadline_ms - monotonic_ms();
        if (rem <= 0) return -1;
        struct pollfd pfd;
        pfd.fd = sock;
        pfd.events = events;
        pfd.revents = 0;
        int wait_ms = (rem > (long long)INT_MAX) ? INT_MAX : (int)rem;
        int pr = poll(&pfd, 1, wait_ms);
        if (pr < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (pr == 0) return -1;
        return 0;
    }
}

static int connect_single_addr(const struct addrinfo *ai, long long deadline_ms) {
    if (is_abort_requested() || monotonic_ms() >= deadline_ms) return -1;
    int sock = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if (sock < 0) return -1;

#ifdef SO_NOSIGPIPE
    int one = 1;
    (void)setsockopt(sock, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif

    int flags = fcntl(sock, F_GETFL, 0);
    if (flags < 0 || fcntl(sock, F_SETFL, flags | O_NONBLOCK) < 0) {
        close(sock);
        return -1;
    }
    if (!register_active_sock(sock)) {
        close(sock);
        return -1;
    }

    int rc = connect(sock, ai->ai_addr, ai->ai_addrlen);
    if (rc < 0) {
        if (errno != EINPROGRESS) {
            clear_and_close_sock(sock);
            return -1;
        }
        if (wait_fd(sock, POLLOUT, deadline_ms) != 0) {
            clear_and_close_sock(sock);
            return -1;
        }
        int so_err = 0;
        socklen_t so_len = sizeof(so_err);
        if (getsockopt(sock, SOL_SOCKET, SO_ERROR, &so_err, &so_len) < 0 || so_err != 0) {
            clear_and_close_sock(sock);
            return -1;
        }
    }
    /* Mantém O_NONBLOCK ativo para que send/recv respeitem deadline_ms via poll(). */
    return sock;
}

static int connect_with_timeout(const AutoSyncConfig *cfg, long long *out_deadline_ms) {
    if (is_abort_requested()) return -1;
    if (!cfg || cfg->server_port <= 0 || cfg->server_port > 65535) return -1;
    if (cfg->server_ip[0] == '\0' || has_whitespace_or_control(cfg->server_ip)) return -1;

    int timeout_s = clamp_timeout_sec(cfg->socket_timeout_sec);
    long long deadline_ms = monotonic_ms() + (long long)timeout_s * 1000LL;
    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%d", cfg->server_port);

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_NUMERICHOST;

    struct addrinfo *res = NULL;
    if (getaddrinfo(cfg->server_ip, port_str, &hints, &res) != 0 || !res) {
        if (is_abort_requested()) return -1;
        hints.ai_flags = 0;
        if (getaddrinfo(cfg->server_ip, port_str, &hints, &res) != 0 || !res) {
            return -1;
        }
    }

    int sock = -1;
    for (struct addrinfo *ai = res; ai != NULL; ai = ai->ai_next) {
        if (is_abort_requested()) break;
        sock = connect_single_addr(ai, deadline_ms);
        if (sock >= 0) break;
    }
    freeaddrinfo(res);
    if (sock >= 0 && out_deadline_ms) {
        *out_deadline_ms = deadline_ms;
    }
    return sock;
}

static ssize_t recv_with_deadline(int sock, void *buf, size_t len, long long deadline_ms) {
    for (;;) {
        if (is_abort_requested()) return -1;
        if (wait_fd(sock, POLLIN, deadline_ms) != 0) return -1;
        ssize_t n = recv(sock, buf, len, 0);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            return -1;
        }
        if (n == 0 && is_abort_requested()) return -1;
        return n;
    }
}

static long long next_idle_deadline(int timeout_s, long long overall_deadline_ms) {
    long long idle = monotonic_ms() + (long long)timeout_s * 1000LL;
    return (idle < overall_deadline_ms) ? idle : overall_deadline_ms;
}

static int send_all(int sock, const void *buf, size_t len, long long deadline_ms) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0;
    while (sent < len) {
        if (is_abort_requested()) return -1;
        if (wait_fd(sock, POLLOUT, deadline_ms) != 0) return -1;
        ssize_t n = send(sock, p + sent, len - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            return -1;
        }
        if (n == 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

static int send_all_stream(int sock, const void *buf, size_t len,
                           int timeout_s, long long overall_deadline_ms) {
    const uint8_t *p = (const uint8_t *)buf;
    size_t sent = 0;
    long long deadline_ms = next_idle_deadline(timeout_s, overall_deadline_ms);
    while (sent < len) {
        if (is_abort_requested()) return -1;
        if (wait_fd(sock, POLLOUT, deadline_ms) != 0) return -1;
        ssize_t n = send(sock, p + sent, len - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            return -1;
        }
        if (n == 0) return -1;
        sent += (size_t)n;
        deadline_ms = next_idle_deadline(timeout_s, overall_deadline_ms);
    }
    return 0;
}

static int build_auth_header(const AutoSyncConfig *cfg, char *dst, size_t dst_size) {
    dst[0] = '\0';
    if (cfg->api_token[0] == '\0') return 0;
    if (has_whitespace_or_control(cfg->api_token)) return -1;
    int n = snprintf(dst, dst_size, "Authorization: Bearer %s\r\n", cfg->api_token);
    if (n < 0 || (size_t)n >= dst_size) return -1;
    return 0;
}

static int format_host_header(const AutoSyncConfig *cfg, char *dst, size_t dst_size) {
    if (cfg->server_ip[0] == '\0' || has_whitespace_or_control(cfg->server_ip)) return -1;
    int n;
    if (strchr(cfg->server_ip, ':') != NULL) {
        n = snprintf(dst, dst_size, "[%s]:%d", cfg->server_ip, cfg->server_port);
    } else {
        n = snprintf(dst, dst_size, "%s:%d", cfg->server_ip, cfg->server_port);
    }
    if (n < 0 || (size_t)n >= dst_size) return -1;
    return 0;
}

static bool header_name_eq(const char *line, const char *eol, const char *key_lower, size_t key_len) {
    if ((size_t)(eol - line) < key_len) return false;
    for (size_t i = 0; i < key_len; i++) {
        if (ascii_lower(line[i]) != key_lower[i]) return false;
    }
    return true;
}

static bool str_eq_ci_slice(const char *start, const char *end, const char *lit_lower) {
    size_t len = strlen(lit_lower);
    if ((size_t)(end - start) != len) return false;
    for (size_t i = 0; i < len; i++) {
        if (ascii_lower(start[i]) != lit_lower[i]) return false;
    }
    return true;
}

static long long parse_response_headers_meta(const char *hdr_start, const char *hdr_end) {
    const char *first_eol = strstr(hdr_start, "\r\n");
    if (!first_eol || first_eol >= hdr_end) return -1;
    const char *line = first_eol + 2;

    const char cl_key[] = "content-length:";
    const char te_key[] = "transfer-encoding:";
    const char ce_key[] = "content-encoding:";
    size_t cl_len = sizeof(cl_key) - 1;
    size_t te_len = sizeof(te_key) - 1;
    size_t ce_len = sizeof(ce_key) - 1;
    bool seen_cl = false;
    long long result = -1;

    while (line < hdr_end) {
        const char *eol = strstr(line, "\r\n");
        if (!eol || eol > hdr_end) eol = hdr_end;

        if (header_name_eq(line, eol, te_key, te_len)) {
            return -2;
        }
        if (header_name_eq(line, eol, ce_key, ce_len)) {
            const char *val = line + ce_len;
            const char *ve = eol;
            while (val < ve && (*val == ' ' || *val == '\t')) val++;
            while (ve > val && (ve[-1] == ' ' || ve[-1] == '\t')) ve--;
            if (!str_eq_ci_slice(val, ve, "identity")) {
                return -2;
            }
        }
        if (header_name_eq(line, eol, cl_key, cl_len)) {
            const char *val = line + cl_len;
            while (val < eol && (*val == ' ' || *val == '\t')) val++;
            if (val >= eol || !is_ascii_digit((unsigned char)*val)) {
                return -2;
            }
            errno = 0;
            char *end = NULL;
            long long parsed = strtoll(val, &end, 10);
            if (errno != 0 || end == val || parsed < 0) return -2;
            while (end < eol && (*end == ' ' || *end == '\t')) end++;
            if (end != eol) return -2;
            if (seen_cl && parsed != result) return -2;
            seen_cl = true;
            result = parsed;
        }
        if (eol >= hdr_end) break;
        line = eol + 2;
    }
    return result;
}

static int parse_http_status_line(const char *hdr_buf, const char *hdr_end) {
    const char *eol = strstr(hdr_buf, "\r\n");
    if (!eol || eol > hdr_end) eol = hdr_end;
    if ((size_t)(eol - hdr_buf) < 12) return -1;
    if (memcmp(hdr_buf, "HTTP/", 5) != 0) return -1;
    if (!is_ascii_digit((unsigned char)hdr_buf[5]) || hdr_buf[6] != '.' ||
        !is_ascii_digit((unsigned char)hdr_buf[7]) || hdr_buf[8] != ' ') {
        return -1;
    }
    if (!is_ascii_digit((unsigned char)hdr_buf[9]) ||
        !is_ascii_digit((unsigned char)hdr_buf[10]) ||
        !is_ascii_digit((unsigned char)hdr_buf[11])) {
        return -1;
    }
    if ((size_t)(eol - hdr_buf) > 12 && hdr_buf[12] != ' ') return -1;
    int code = (hdr_buf[9] - '0') * 100 + (hdr_buf[10] - '0') * 10 + (hdr_buf[11] - '0');
    if (code < 100 || code > 599) return -1;
    return code;
}

static const char *find_header_end(const char *buf, size_t len) {
    if (!buf || len < 4) return NULL;
    for (size_t i = 0; i + 3 < len; i++) {
        if (buf[i] == '\r' && buf[i + 1] == '\n' &&
            buf[i + 2] == '\r' && buf[i + 3] == '\n') {
            return buf + i;
        }
    }
    return NULL;
}

static int read_http_response_headers(
    int sock,
    char *hdr_buf,
    size_t hdr_size,
    long long deadline_ms,
    int *out_status,
    long long *out_content_length,
    const char **out_body_start,
    size_t *out_body_len
) {
    if (hdr_size < 2) return -1;
    size_t total = 0;
    hdr_buf[0] = '\0';
    const char *sep = NULL;

    while (total < hdr_size - 1) {
        ssize_t n = recv_with_deadline(sock, hdr_buf + total, hdr_size - 1 - total, deadline_ms);
        if (n <= 0) break;
        total += (size_t)n;
        hdr_buf[total] = '\0';
        sep = find_header_end(hdr_buf, total);
        if (sep) {
            if (memchr(hdr_buf, '\0', (size_t)(sep - hdr_buf)) != NULL) {
                return -1;
            }
            break;
        }
        if (memchr(hdr_buf, '\0', total) != NULL) {
            return -1;
        }
    }
    if (total == 0 || !sep) return -1;

    int code = parse_http_status_line(hdr_buf, sep);
    if (code < 0) return -1;
    *out_status = code;

    if (out_content_length) {
        *out_content_length = parse_response_headers_meta(hdr_buf, sep);
        if (*out_content_length == -2) return -1;
    }

    if (out_body_start && out_body_len) {
        *out_body_start = sep + 4;
        *out_body_len = total - (size_t)((sep + 4) - hdr_buf);
    }
    return 0;
}

static int parse_response_sha256_header(
    const char *hdr_start,
    const char *hdr_end,
    bool *out_found,
    char out_hex[65]
) {
    *out_found = false;
    out_hex[0] = '\0';

    const char *first_eol = strstr(hdr_start, "\r\n");
    if (!first_eol || first_eol >= hdr_end) return 0;
    const char *line = first_eol + 2;

    const char key[] = "x-content-sha256:";
    size_t key_len = sizeof(key) - 1;

    while (line < hdr_end) {
        const char *eol = strstr(line, "\r\n");
        if (!eol || eol > hdr_end) eol = hdr_end;

        if (header_name_eq(line, eol, key, key_len)) {
            const char *val = line + key_len;
            const char *ve = eol;
            while (val < ve && (*val == ' ' || *val == '\t')) val++;
            while (ve > val && (ve[-1] == ' ' || ve[-1] == '\t')) ve--;
            if ((size_t)(ve - val) != 64u) return -1;

            char candidate[65];
            memcpy(candidate, val, 64u);
            candidate[64] = '\0';
            if (!autosync_sha256_eq_ci(candidate, candidate)) return -1;
            for (size_t i = 0; i < 64u; i++) {
                candidate[i] = ascii_lower(candidate[i]);
            }
            if (*out_found && !autosync_sha256_eq_ci(out_hex, candidate)) {
                return -1;
            }
            memcpy(out_hex, candidate, 65u);
            *out_found = true;
        }
        if (eol >= hdr_end) break;
        line = eol + 2;
    }
    return 0;
}

static int read_http_status_code(int sock, long long deadline_ms) {
    char buf[4096];
    int code = -1;
    if (read_http_response_headers(sock, buf, sizeof(buf), deadline_ms, &code, NULL, NULL, NULL) != 0) {
        return -1;
    }
    return code;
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

int autosync_http_upload_file_v2(
    const AutoSyncConfig *cfg,
    const char *title_id,
    const char *game_name,
    const char *app_ver,
    const char *dir_name,
    const char *file_path,
    bool decrypted,
    const char *sha256_hex
) {
    if (!cfg || !autosync_is_valid_title_id(title_id) || !file_path) return -1;

    int ffd = open(file_path, O_RDONLY | O_NOFOLLOW);
    if (ffd < 0) return -1;
    struct stat st;
    if (fstat(ffd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
        close(ffd);
        return -1;
    }
    FILE *fp = fdopen(ffd, "rb");
    if (!fp) {
        close(ffd);
        return -1;
    }

    char enc_console[196];
    if (autosync_url_encode(cfg->console_name, enc_console, sizeof(enc_console)) != 0) {
        fclose(fp);
        return -1;
    }

    char game_query[404] = "";
    if (game_name && game_name[0] != '\0') {
        char enc_game[385];
        if (autosync_url_encode(game_name, enc_game, sizeof(enc_game)) != 0) {
            fclose(fp);
            return -1;
        }
        int glen = snprintf(game_query, sizeof(game_query), "&game_name=%s", enc_game);
        if (glen < 0 || (size_t)glen >= sizeof(game_query)) {
            fclose(fp);
            return -1;
        }
    }

    char app_ver_query[64] = "";
    if (app_ver && app_ver[0] != '\0') {
        if (strlen(app_ver) > 15u || has_whitespace_or_control(app_ver)) {
            fclose(fp);
            return -1;
        }
        char enc_app_ver[48];
        if (autosync_url_encode(app_ver, enc_app_ver, sizeof(enc_app_ver)) != 0) {
            fclose(fp);
            return -1;
        }
        int alen = snprintf(app_ver_query, sizeof(app_ver_query), "&app_ver=%s", enc_app_ver);
        if (alen < 0 || (size_t)alen >= sizeof(app_ver_query)) {
            fclose(fp);
            return -1;
        }
    }

    char dir_query[208] = "";
    if (dir_name && dir_name[0] != '\0') {
        if (strlen(dir_name) > 63u || has_whitespace_or_control(dir_name)) {
            fclose(fp);
            return -1;
        }
        char enc_dir[196];
        if (autosync_url_encode(dir_name, enc_dir, sizeof(enc_dir)) != 0) {
            fclose(fp);
            return -1;
        }
        int dlen = snprintf(dir_query, sizeof(dir_query), "&dir_name=%s", enc_dir);
        if (dlen < 0 || (size_t)dlen >= sizeof(dir_query)) {
            fclose(fp);
            return -1;
        }
    }

    char sha_hdr[96] = "";
    if (sha256_hex && sha256_hex[0] != '\0') {
        if (!autosync_sha256_eq_ci(sha256_hex, sha256_hex)) {
            fclose(fp);
            return -1;
        }
        char norm_sha[65];
        for (size_t i = 0; i < 64u; i++) {
            norm_sha[i] = ascii_lower(sha256_hex[i]);
        }
        norm_sha[64] = '\0';
        int slen = snprintf(sha_hdr, sizeof(sha_hdr), "X-Content-SHA256: %s\r\n", norm_sha);
        if (slen < 0 || (size_t)slen >= sizeof(sha_hdr)) {
            fclose(fp);
            return -1;
        }
    }

    char auth_hdr[200];
    char host_hdr[96];
    if (build_auth_header(cfg, auth_hdr, sizeof(auth_hdr)) != 0 ||
        format_host_header(cfg, host_hdr, sizeof(host_hdr)) != 0) {
        fclose(fp);
        return -1;
    }

    char header[1600];
    int hlen = snprintf(
        header, sizeof(header),
        "POST /api/saves/%s/upload?console=%s&decrypted=%d%s%s%s HTTP/1.1\r\n"
        "Host: %s\r\n"
        "%s"
        "%s"
        "Accept-Encoding: identity\r\n"
        "Content-Type: application/octet-stream\r\n"
        "Content-Length: %lld\r\n"
        "Connection: close\r\n\r\n",
        title_id, enc_console, decrypted ? 1 : 0, game_query, app_ver_query, dir_query,
        host_hdr, auth_hdr, sha_hdr, (long long)st.st_size);
    if (hlen < 0 || (size_t)hlen >= sizeof(header)) {
        fclose(fp);
        return -1;
    }

    int timeout_s = clamp_timeout_sec(cfg->socket_timeout_sec);
    long long overall_deadline_ms = monotonic_ms() + AUTOSYNC_MAX_TRANSFER_MS;
    long long deadline_ms = 0;
    int sock = connect_with_timeout(cfg, &deadline_ms);
    if (sock < 0) {
        fclose(fp);
        return -1;
    }

    if (send_all(sock, header, (size_t)hlen, deadline_ms) != 0) {
        clear_and_close_sock(sock);
        fclose(fp);
        return -1;
    }

    uint8_t *buf = (uint8_t *)malloc(AUTOSYNC_STREAM_BUF_SIZE);
    if (!buf) {
        clear_and_close_sock(sock);
        fclose(fp);
        return -1;
    }

    long long expected_size = (long long)st.st_size;
    long long remaining = expected_size;
    long long total_sent = 0;
    int upload_ok = 0;
    int send_failed = 0;

    while (remaining > 0) {
        size_t to_read = (remaining < (long long)AUTOSYNC_STREAM_BUF_SIZE)
                             ? (size_t)remaining
                             : AUTOSYNC_STREAM_BUF_SIZE;
        size_t nread = fread(buf, 1, to_read, fp);
        if (nread == 0) {
            upload_ok = -1;
            break;
        }
        if (send_all_stream(sock, buf, nread, timeout_s, overall_deadline_ms) != 0) {
            send_failed = 1;
            upload_ok = -1;
            break;
        }
        total_sent += (long long)nread;
        remaining -= (long long)nread;
    }
    if (ferror(fp) || (!send_failed && total_sent != expected_size)) {
        upload_ok = -1;
    }

    free(buf);
    fclose(fp);

    long long resp_deadline_ms = next_idle_deadline(timeout_s, overall_deadline_ms);
    if (upload_ok != 0) {
        if (send_failed && !is_abort_requested() && monotonic_ms() < overall_deadline_ms) {
            int early_status = read_http_status_code(sock, resp_deadline_ms);
            clear_and_close_sock(sock);
            if ((early_status == 200 && sha_hdr[0] != '\0') || early_status >= 400) {
                return early_status;
            }
            return -1;
        }
        clear_and_close_sock(sock);
        return -1;
    }

    int status = read_http_status_code(sock, resp_deadline_ms);
    clear_and_close_sock(sock);
    return status;
}

int autosync_http_upload_file_ex(
    const AutoSyncConfig *cfg,
    const char *title_id,
    const char *game_name,
    const char *file_path,
    bool decrypted,
    const char *sha256_hex
) {
    return autosync_http_upload_file_v2(
        cfg, title_id, game_name, NULL, NULL, file_path, decrypted, sha256_hex);
}

int autosync_http_upload_file(
    const AutoSyncConfig *cfg,
    const char *title_id,
    const char *game_name,
    const char *file_path,
    bool decrypted
) {
    return autosync_http_upload_file_ex(cfg, title_id, game_name, file_path, decrypted, NULL);
}

int autosync_http_publish_profile(const AutoSyncConfig *cfg, const char *account_id_hex) {
    if (!cfg || !account_id_hex) return -1;
    uint8_t check_aid[8];
    if (autosync_hex_to_aid_le(account_id_hex, check_aid) != 0) return -1;

    char norm_aid[17];
    autosync_aid_le_to_hex(check_aid, norm_aid);

    char esc_console[384];
    if (autosync_json_escape(cfg->console_name, esc_console, sizeof(esc_console)) != 0) {
        return -1;
    }

    char body[512];
    int blen = snprintf(
        body, sizeof(body),
        "{\"account_id\":\"%s\",\"console_name\":\"%s\"}",
        norm_aid, esc_console);
    if (blen < 0 || (size_t)blen >= sizeof(body)) return -1;

    char auth_hdr[200];
    char host_hdr[96];
    if (build_auth_header(cfg, auth_hdr, sizeof(auth_hdr)) != 0 ||
        format_host_header(cfg, host_hdr, sizeof(host_hdr)) != 0) {
        return -1;
    }

    char header[768];
    int hlen = snprintf(
        header, sizeof(header),
        "POST /api/profile HTTP/1.1\r\n"
        "Host: %s\r\n"
        "%s"
        "Accept-Encoding: identity\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: %d\r\n"
        "Connection: close\r\n\r\n",
        host_hdr, auth_hdr, blen);
    if (hlen < 0 || (size_t)hlen >= sizeof(header)) return -1;

    long long deadline_ms = 0;
    int sock = connect_with_timeout(cfg, &deadline_ms);
    if (sock < 0) return -1;

    int status = -1;
    if (send_all(sock, header, (size_t)hlen, deadline_ms) == 0 &&
        send_all(sock, body, (size_t)blen, deadline_ms) == 0) {
        status = read_http_status_code(sock, deadline_ms);
    }
    clear_and_close_sock(sock);
    return status;
}

static int http_get_json_path(
    const AutoSyncConfig *cfg,
    const char *path,
    char *out_json,
    size_t out_size
) {
    if (!cfg || !path || path[0] != '/' || has_whitespace_or_control(path) ||
        !out_json || out_size < 2) {
        return -1;
    }
    out_json[0] = '\0';

    char auth_hdr[200];
    char host_hdr[96];
    if (build_auth_header(cfg, auth_hdr, sizeof(auth_hdr)) != 0 ||
        format_host_header(cfg, host_hdr, sizeof(host_hdr)) != 0) {
        return -1;
    }

    char req[640];
    int rlen = snprintf(
        req, sizeof(req),
        "GET %s HTTP/1.1\r\n"
        "Host: %s\r\n"
        "%s"
        "Accept-Encoding: identity\r\n"
        "Connection: close\r\n\r\n",
        path, host_hdr, auth_hdr);
    if (rlen < 0 || (size_t)rlen >= sizeof(req)) return -1;

    long long deadline_ms = 0;
    int sock = connect_with_timeout(cfg, &deadline_ms);
    if (sock < 0) return -1;

    if (send_all(sock, req, (size_t)rlen, deadline_ms) != 0) {
        clear_and_close_sock(sock);
        return -1;
    }

    char hdr_buf[4096];
    int status = -1;
    long long expected_len = -1;
    const char *body_start = NULL;
    size_t body_len = 0;
    if (read_http_response_headers(sock, hdr_buf, sizeof(hdr_buf), deadline_ms,
                                   &status, &expected_len, &body_start, &body_len) != 0) {
        clear_and_close_sock(sock);
        return -1;
    }

    if (expected_len >= (long long)out_size) {
        clear_and_close_sock(sock);
        return -1;
    }

    size_t pos = 0;
    if (body_start && body_len > 0) {
        if (expected_len >= 0 && (long long)body_len > expected_len) {
            clear_and_close_sock(sock);
            return -1;
        }
        if (body_len >= out_size) {
            clear_and_close_sock(sock);
            return -1;
        }
        memcpy(out_json, body_start, body_len);
        pos += body_len;
    }

    while (pos < out_size - 1) {
        if (expected_len >= 0 && (long long)pos >= expected_len) {
            break;
        }
        size_t to_read = out_size - 1 - pos;
        if (expected_len >= 0) {
            size_t rem = (size_t)(expected_len - (long long)pos);
            if (rem < to_read) to_read = rem;
        }
        ssize_t n = recv_with_deadline(sock, out_json + pos, to_read, deadline_ms);
        if (n < 0) {
            out_json[0] = '\0';
            clear_and_close_sock(sock);
            return -1;
        }
        if (n == 0) break;
        pos += (size_t)n;
    }
    if (expected_len < 0 && pos == out_size - 1) {
        char extra = 0;
        ssize_t pn = recv_with_deadline(sock, &extra, 1, deadline_ms);
        if (pn != 0) {
            out_json[0] = '\0';
            clear_and_close_sock(sock);
            return -1;
        }
    }
    out_json[pos] = '\0';
    clear_and_close_sock(sock);

    if (expected_len >= 0 && (long long)pos != expected_len) {
        out_json[0] = '\0';
        return -1;
    }
    return status;
}

int autosync_http_get_profile(const AutoSyncConfig *cfg, char *out_json, size_t out_size) {
    return http_get_json_path(cfg, "/api/profile", out_json, out_size);
}

int autosync_http_health(const AutoSyncConfig *cfg, char *out_json, size_t out_size) {
    return http_get_json_path(cfg, "/api/health", out_json, out_size);
}

int autosync_http_list_saves(const AutoSyncConfig *cfg, char *out_json, size_t out_size) {
    return http_get_json_path(cfg, "/api/saves", out_json, out_size);
}

int autosync_http_list_versions(
    const AutoSyncConfig *cfg,
    const char *title_id,
    char *out_json,
    size_t out_size
) {
    if (!autosync_is_valid_title_id(title_id)) return -1;
    char path[64];
    int n = snprintf(path, sizeof(path), "/api/saves/%s", title_id);
    if (n < 0 || (size_t)n >= sizeof(path)) return -1;
    return http_get_json_path(cfg, path, out_json, out_size);
}

int autosync_http_download_file_ex(
    const AutoSyncConfig *cfg,
    const char *title_id,
    const char *version_id,
    const char *resign_account_id_hex,
    const char *dest_path,
    char out_sha256_hex[65]
) {
    if (out_sha256_hex) out_sha256_hex[0] = '\0';
    if (!cfg || !autosync_is_valid_title_id(title_id) || !dest_path) return -1;

    char query[448] = "";
    size_t qpos = 0;

    if (version_id && version_id[0] != '\0') {
        char enc_ver[385];
        if (autosync_url_encode(version_id, enc_ver, sizeof(enc_ver)) != 0) return -1;
        int vlen = snprintf(query + qpos, sizeof(query) - qpos, "?version=%s", enc_ver);
        if (vlen < 0 || (size_t)vlen >= sizeof(query) - qpos) return -1;
        qpos += (size_t)vlen;
    }

    if (resign_account_id_hex && resign_account_id_hex[0] != '\0') {
        uint8_t check_aid[8];
        if (autosync_hex_to_aid_le(resign_account_id_hex, check_aid) != 0) return -1;
        char norm_aid[17];
        autosync_aid_le_to_hex(check_aid, norm_aid);
        int alen = snprintf(
            query + qpos, sizeof(query) - qpos,
            "%sresign_account_id=%s", (qpos == 0) ? "?" : "&", norm_aid);
        if (alen < 0 || (size_t)alen >= sizeof(query) - qpos) return -1;
    }

    char auth_hdr[200];
    char host_hdr[96];
    if (build_auth_header(cfg, auth_hdr, sizeof(auth_hdr)) != 0 ||
        format_host_header(cfg, host_hdr, sizeof(host_hdr)) != 0) {
        return -1;
    }

    char req[1024];
    int rlen = snprintf(
        req, sizeof(req),
        "GET /api/saves/%s/download%s HTTP/1.1\r\n"
        "Host: %s\r\n"
        "%s"
        "Accept-Encoding: identity\r\n"
        "Connection: close\r\n\r\n",
        title_id, query, host_hdr, auth_hdr);
    if (rlen < 0 || (size_t)rlen >= sizeof(req)) return -1;

    int timeout_s = clamp_timeout_sec(cfg->socket_timeout_sec);
    long long overall_deadline_ms = monotonic_ms() + AUTOSYNC_MAX_TRANSFER_MS;
    long long deadline_ms = 0;
    int sock = connect_with_timeout(cfg, &deadline_ms);
    if (sock < 0) return -1;

    if (send_all(sock, req, (size_t)rlen, deadline_ms) != 0) {
        clear_and_close_sock(sock);
        return -1;
    }

    char hdr_buf[4096];
    int status = -1;
    long long expected_len = -1;
    const char *body_start = NULL;
    size_t body_len = 0;
    if (read_http_response_headers(sock, hdr_buf, sizeof(hdr_buf), deadline_ms,
                                   &status, &expected_len, &body_start, &body_len) != 0) {
        clear_and_close_sock(sock);
        return -1;
    }
    if (status != 200) {
        clear_and_close_sock(sock);
        return (status >= 200 && status < 300) ? -1 : status;
    }

    const char *hdr_end = strstr(hdr_buf, "\r\n\r\n");
    bool has_expected_sha256 = false;
    char expected_sha256[65];
    if (!hdr_end ||
        parse_response_sha256_header(hdr_buf, hdr_end, &has_expected_sha256, expected_sha256) != 0) {
        clear_and_close_sock(sock);
        return -1;
    }

    if (expected_len > AUTOSYNC_MAX_DOWNLOAD_BYTES || expected_len == 0) {
        clear_and_close_sock(sock);
        return -1;
    }
    if (expected_len >= 0 && (long long)body_len > expected_len) {
        clear_and_close_sock(sock);
        return -1;
    }
    if ((long long)body_len > AUTOSYNC_MAX_DOWNLOAD_BYTES) {
        clear_and_close_sock(sock);
        return -1;
    }

    char tmp_path[1040];
    int tlen = snprintf(tmp_path, sizeof(tmp_path), "%s.XXXXXX", dest_path);
    if (tlen < 0 || (size_t)tlen >= sizeof(tmp_path)) {
        clear_and_close_sock(sock);
        return -1;
    }

    int tmp_fd = mkstemp(tmp_path);
    if (tmp_fd < 0) {
        clear_and_close_sock(sock);
        return -1;
    }

    FILE *fp = fdopen(tmp_fd, "wb");
    if (!fp) {
        close(tmp_fd);
        unlink(tmp_path);
        clear_and_close_sock(sock);
        return -1;
    }

    AutoSyncSha256 sha_ctx;
    autosync_sha256_init(&sha_ctx);

    int io_ok = 1;
    long long total_written = 0;
    if (body_start && body_len > 0) {
        if (fwrite(body_start, 1, body_len, fp) != body_len) {
            io_ok = 0;
        } else {
            autosync_sha256_update(&sha_ctx, (const uint8_t *)body_start, body_len);
            total_written += (long long)body_len;
        }
    }

    uint8_t *buf = (uint8_t *)malloc(AUTOSYNC_STREAM_BUF_SIZE);
    if (!buf) {
        io_ok = 0;
    } else {
        while (io_ok) {
            if (expected_len >= 0 && total_written >= expected_len) {
                break;
            }
            size_t to_read = AUTOSYNC_STREAM_BUF_SIZE;
            if (expected_len >= 0) {
                long long rem = expected_len - total_written;
                if (rem < (long long)to_read) to_read = (size_t)rem;
            }
            long long io_deadline_ms = next_idle_deadline(timeout_s, overall_deadline_ms);
            ssize_t n = recv_with_deadline(sock, buf, to_read, io_deadline_ms);
            if (n < 0) {
                io_ok = 0;
                break;
            }
            if (n == 0) break;
            if (total_written + (long long)n > AUTOSYNC_MAX_DOWNLOAD_BYTES) {
                io_ok = 0;
                break;
            }
            if (fwrite(buf, 1, (size_t)n, fp) != (size_t)n) {
                io_ok = 0;
                break;
            }
            autosync_sha256_update(&sha_ctx, buf, (size_t)n);
            total_written += (long long)n;
        }
        free(buf);
    }

    if (total_written == 0) io_ok = 0;
    if (expected_len >= 0 && total_written != expected_len) io_ok = 0;
    if (io_ok && (fflush(fp) != 0 || fsync(fileno(fp)) != 0)) io_ok = 0;
    if (fclose(fp) != 0) io_ok = 0;
    clear_and_close_sock(sock);

    uint8_t digest[32];
    char actual_sha256[65];
    autosync_sha256_final(&sha_ctx, digest);
    autosync_sha256_hex(digest, actual_sha256);

    if (io_ok && has_expected_sha256 && !autosync_sha256_eq_ci(expected_sha256, actual_sha256)) {
        io_ok = 0;
    }

    if (!io_ok || rename(tmp_path, dest_path) != 0) {
        unlink(tmp_path);
        return -1;
    }
    fsync_parent_dir(dest_path);
    if (out_sha256_hex) {
        memcpy(out_sha256_hex, actual_sha256, 65u);
    }
    return status;
}

int autosync_http_download_file(
    const AutoSyncConfig *cfg,
    const char *title_id,
    const char *version_id,
    const char *dest_path
) {
    return autosync_http_download_file_ex(cfg, title_id, version_id, NULL, dest_path, NULL);
}

int autosync_http_delete_save(
    const AutoSyncConfig *cfg,
    const char *title_id,
    const char *version_id
) {
    if (!cfg || !autosync_is_valid_title_id(title_id)) return -1;

    char query[448];
    query[0] = '\0';
    if (version_id && version_id[0] != '\0') {
        if (has_whitespace_or_control(version_id)) return -1;
        char enc_ver[385];
        if (autosync_url_encode(version_id, enc_ver, sizeof(enc_ver)) != 0) return -1;
        int qn = snprintf(query, sizeof(query), "?version=%s", enc_ver);
        if (qn < 0 || (size_t)qn >= sizeof(query)) return -1;
    }

    char auth_hdr[200];
    char host_hdr[96];
    if (build_auth_header(cfg, auth_hdr, sizeof(auth_hdr)) != 0 ||
        format_host_header(cfg, host_hdr, sizeof(host_hdr)) != 0) {
        return -1;
    }

    char req[1024];
    int rlen = snprintf(
        req, sizeof(req),
        "POST /api/saves/%s/delete%s HTTP/1.1\r\n"
        "Host: %s\r\n"
        "%s"
        "Content-Length: 0\r\n"
        "Connection: close\r\n\r\n",
        title_id, query, host_hdr, auth_hdr);
    if (rlen < 0 || (size_t)rlen >= sizeof(req)) return -1;

    long long deadline_ms = 0;
    int sock = connect_with_timeout(cfg, &deadline_ms);
    if (sock < 0) return -1;

    int status = -1;
    if (send_all(sock, req, (size_t)rlen, deadline_ms) == 0) {
        status = read_http_status_code(sock, deadline_ms);
    }
    clear_and_close_sock(sock);
    return status;
}
