#include "autosync.h"
#include "http_server.h"
#include "log.h"
#include "orbis_common.h"
#include "thermal.h"

#include <sys/socket.h>
#include <ctype.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef HOST_SIM
static volatile sig_atomic_t g_shutdown_requested = 0;

static void handle_shutdown_signal(int sig) {
    (void)sig;
    g_shutdown_requested = 1;
}

int orbis_shutdown_requested(void) {
    return g_shutdown_requested != 0;
}
#endif

#ifdef HOST_SIM
void orbis_notify(const char *msg) {
    printf("[NOTIFY] %s\n", msg);
    fflush(stdout);
}

void orbis_buzzer(int mode) {
    printf("[BUZZER] mode=%d (simulado)\n", mode);
    fflush(stdout);
}

int orbis_reboot(void) {
    printf("[POWER] Reboot solicitado (simulado)\n");
    fflush(stdout);
    return 0;
}
#else
typedef struct notify_request {
    char useless1[45];
    char message[3075];
} notify_request_t;

int sceKernelSendNotificationRequest(int device, notify_request_t *req, size_t size, int blocking);
int sceKernelIccSetBuzzer(int mode);
extern int sceSystemStateMgrReboot(void);
extern int sceSystemServiceRequestReboot(void);

void orbis_notify(const char *msg) {
    notify_request_t req;
    memset(&req, 0, sizeof(req));
    snprintf(req.message, sizeof(req.message), "%s", msg);
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

void orbis_buzzer(int mode) {
    sceKernelIccSetBuzzer(mode);
}

int orbis_reboot(void) {
    /* Prefer high-level SceSystemService reboot so SceShellUI displays the
     * normal "Restarting PS4" screen and gracefully closes apps. Fall back
     * to SceSystemStateMgr only if the request API returns an error.
     * Never call sceKernelReboot() directly from a payload. */
    int rc = sceSystemServiceRequestReboot();
    if (rc == 0) {
        orbis_log_add("POWER", "sceSystemServiceRequestReboot() OK");
        return 0;
    }
    orbis_log_add("ERR", "sceSystemServiceRequestReboot() falhou: 0x%08x", (unsigned int)rc);

    rc = sceSystemStateMgrReboot();
    if (rc == 0) {
        orbis_log_add("POWER", "sceSystemStateMgrReboot() OK");
        return 0;
    }
    orbis_log_add("ERR", "sceSystemStateMgrReboot() falhou: 0x%08x", (unsigned int)rc);
    orbis_notify("Orbis Manager: falha ao reiniciar com seguranca.");
    return rc;
}
#endif

int sb_init(strbuf_t *sb, size_t initial_cap) {
    if (!sb) return -1;
    if (initial_cap < 256) initial_cap = 256;
    if (initial_cap > STRBUF_MAX_CAP) initial_cap = STRBUF_MAX_CAP;
    sb->data = malloc(initial_cap);
    if (!sb->data) {
        sb->len = 0;
        sb->cap = 0;
        sb->oom = 1;
        return -1;
    }
    sb->data[0] = '\0';
    sb->len = 0;
    sb->cap = initial_cap;
    sb->oom = 0;
    return 0;
}

void sb_free(strbuf_t *sb) {
    if (!sb) return;
    free(sb->data);
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
}

int sb_appendf(strbuf_t *sb, const char *fmt, ...) {
    if (!sb || sb->oom || !sb->data) return -1;

    va_list ap;
    va_start(ap, fmt);
    va_list ap_copy;
    va_copy(ap_copy, ap);

    size_t avail = sb->cap - sb->len;
    int w = vsnprintf(sb->data + sb->len, avail, fmt, ap);
    va_end(ap);

    if (w < 0) {
        va_end(ap_copy);
        sb->oom = 1;
        return -1;
    }

    if ((size_t)w < avail) {
        sb->len += (size_t)w;
        va_end(ap_copy);
        return 0;
    }

    size_t needed = sb->len + (size_t)w + 1;
    if (needed > STRBUF_MAX_CAP) {
        va_end(ap_copy);
        sb->oom = 1;
        return -1;
    }

    size_t new_cap = sb->cap;
    while (new_cap < needed) {
        if (new_cap >= STRBUF_MAX_CAP / 2) {
            new_cap = STRBUF_MAX_CAP;
            break;
        }
        new_cap *= 2;
    }

    char *grown = realloc(sb->data, new_cap);
    if (!grown) {
        va_end(ap_copy);
        sb->oom = 1;
        return -1;
    }
    sb->data = grown;
    sb->cap = new_cap;

    int w2 = vsnprintf(sb->data + sb->len, sb->cap - sb->len, fmt, ap_copy);
    va_end(ap_copy);
    if (w2 < 0 || sb->len + (size_t)w2 >= sb->cap) {
        sb->oom = 1;
        return -1;
    }
    sb->len += (size_t)w2;
    return 0;
}

int sb_check_oom(strbuf_t *sb) {
    return (sb && sb->oom) ? -1 : 0;
}

void send_sb_json(int client_fd, strbuf_t *sb) {
    if (!sb || sb->oom || !sb->data) {
        send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false,\"error\":\"Falha de memoria\"}");
    } else {
        send_http_bytes(client_fd, "200 OK", "application/json; charset=utf-8", NULL, sb->data, sb->len);
    }
    sb_free(sb);
}

void json_escape(const char *src, char *dst, size_t dst_len) {
    if (!dst || dst_len == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t j = 0;
    for (size_t i = 0; src[i] != '\0' && j + 2 < dst_len; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') {
            dst[j++] = '\\';
            dst[j++] = (char)c;
        } else if (c == '\n') {
            dst[j++] = '\\';
            dst[j++] = 'n';
        } else if (c == '\r') {
            dst[j++] = '\\';
            dst[j++] = 'r';
        } else if (c == '\t') {
            dst[j++] = '\\';
            dst[j++] = 't';
        } else if (c >= 0x20) {
            dst[j++] = (char)c;
        }
    }
    dst[j] = '\0';
}

int is_valid_title_id(const char *tid, size_t min_len, size_t max_len) {
    if (!tid) return 0;
    size_t len = strlen(tid);
    if (len < min_len || len > max_len) return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)tid[i];
        int ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
        if (!ok) return 0;
    }
    return 1;
}

static int hex_v(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

void url_decode(const char *src, char *dst, size_t dst_len) {
    size_t j = 0;
    for (size_t i = 0; src[i] != '\0' && j + 1 < dst_len; i++) {
        if (src[i] == '+') {
            dst[j++] = ' ';
        } else if (src[i] == '%' && isxdigit((unsigned char)src[i + 1]) && isxdigit((unsigned char)src[i + 2])) {
            dst[j++] = (char)((hex_v(src[i + 1]) << 4) | hex_v(src[i + 2]));
            i += 2;
        } else {
            dst[j++] = src[i];
        }
    }
    dst[j] = '\0';
}

int extract_query_param(const char *req, const char *key, char *out, size_t out_len) {
    if (!req || !key || !out || out_len == 0) return -1;
    out[0] = '\0';

    const char *line_end = strpbrk(req, "\r\n");
    size_t line_len = line_end ? (size_t)(line_end - req) : strlen(req);

    const char *sp1 = memchr(req, ' ', line_len);
    if (!sp1) return -1;
    const char *uri = sp1 + 1;
    size_t rem = line_len - (size_t)(uri - req);
    const char *sp2 = memchr(uri, ' ', rem);
    size_t uri_len = sp2 ? (size_t)(sp2 - uri) : rem;

    const char *q = memchr(uri, '?', uri_len);
    if (!q) return -1;
    const char *q_end = uri + uri_len;
    const char *p = q + 1;
    size_t klen = strlen(key);

    while (p < q_end) {
        const char *amp = memchr(p, '&', (size_t)(q_end - p));
        const char *seg_end = amp ? amp : q_end;
        size_t seg_len = (size_t)(seg_end - p);

        if (seg_len > klen && strncmp(p, key, klen) == 0 && p[klen] == '=') {
            const char *val = p + klen + 1;
            size_t vlen = (size_t)(seg_end - val);
            char raw[2048];
            if (vlen >= sizeof(raw)) vlen = sizeof(raw) - 1;
            memcpy(raw, val, vlen);
            raw[vlen] = '\0';
            url_decode(raw, out, out_len);
            return 0;
        }
        p = amp ? (amp + 1) : q_end;
    }
    return -1;
}

int extract_form_param(const char *body, const char *key, char *out, size_t out_len) {
    if (!body || !key || !out || out_len == 0) return -1;
    out[0] = '\0';

    const char *p = body;
    size_t klen = strlen(key);

    while (*p) {
        const char *amp = strchr(p, '&');
        const char *seg_end = amp ? amp : p + strlen(p);
        size_t seg_len = (size_t)(seg_end - p);

        if (seg_len > klen && strncmp(p, key, klen) == 0 && p[klen] == '=') {
            const char *val = p + klen + 1;
            size_t vlen = (size_t)(seg_end - val);
            char raw[2048];
            if (vlen >= sizeof(raw)) vlen = sizeof(raw) - 1;
            memcpy(raw, val, vlen);
            raw[vlen] = '\0';
            url_decode(raw, out, out_len);
            return 0;
        }
        if (!amp) break;
        p = amp + 1;
    }
    return -1;
}

void send_http_bytes(int fd, const char *status, const char *ctype, const char *extra_hdrs, const void *body, size_t len) {
    char hdr[512];
    int hlen = snprintf(
        hdr, sizeof(hdr),
        "HTTP/1.1 %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n"
        "Cache-Control: no-store\r\n"
        "%s\r\n",
        status, ctype, len, extra_hdrs ? extra_hdrs : ""
    );
    if (hlen <= 0 || (size_t)hlen >= sizeof(hdr)) return;
    size_t hsent = 0;
    size_t htot = (size_t)hlen;
    while (hsent < htot) {
        ssize_t n = send(fd, hdr + hsent, htot - hsent, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return;
        }
        if (n == 0) return;
        hsent += (size_t)n;
    }

    const char *ptr = (const char *)body;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, ptr + sent, len - sent, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        sent += (size_t)n;
    }
}

void send_http_json(int fd, const char *status, const char *json) {
    send_http_bytes(fd, status, "application/json; charset=utf-8", NULL, json, strlen(json));
}

int main(void) {
    printf("[OrbisMgr] main() start\n"); fflush(stdout);
    signal(SIGPIPE, SIG_IGN);
#ifdef HOST_SIM
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_shutdown_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
#endif
    autosync_init();
    thermal_init();
    printf("[OrbisMgr] autosync_init() and thermal_init() done, starting http_server_run()\n"); fflush(stdout);
    int rc = http_server_run();
    printf("[OrbisMgr] http_server_run() exited rc=%d\n", rc); fflush(stdout);
    autosync_stop();
    thermal_stop();
    return rc;
}
