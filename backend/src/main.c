#include "http_server.h"
#include "log.h"
#include "orbis_common.h"
#include "thermal.h"

#include <sys/socket.h>
#include <ctype.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef HOST_SIM
void orbis_notify(const char *msg) {
    printf("[NOTIFY] %s\n", msg);
    fflush(stdout);
}

void orbis_buzzer(int mode) {
    printf("[BUZZER] mode=%d (simulado)\n", mode);
    fflush(stdout);
}

void orbis_reboot(void) {
    printf("[POWER] Reboot solicitado (simulado)\n");
    fflush(stdout);
}
#else
typedef struct notify_request {
    char useless1[45];
    char message[3075];
} notify_request_t;

int sceKernelSendNotificationRequest(int device, notify_request_t *req, size_t size, int blocking);
int sceKernelIccSetBuzzer(int mode);
int sceKernelReboot(void);

void orbis_notify(const char *msg) {
    notify_request_t req;
    memset(&req, 0, sizeof(req));
    snprintf(req.message, sizeof(req.message), "%s", msg);
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

void orbis_buzzer(int mode) {
    sceKernelIccSetBuzzer(mode);
}

void orbis_reboot(void) {
    sceKernelReboot();
}
#endif

void appendf(char *buf, size_t cap, size_t *off, const char *fmt, ...) {
    if (*off >= cap) return;
    va_list ap;
    va_start(ap, fmt);
    int w = vsnprintf(buf + *off, cap - *off, fmt, ap);
    va_end(ap);
    if (w > 0) {
        size_t adv = (size_t)w;
        *off = (*off + adv < cap) ? (*off + adv) : (cap - 1);
    }
}

void json_escape(const char *src, char *dst, size_t dst_len) {
    size_t j = 0;
    for (size_t i = 0; src[i] != '\0' && j + 2 < dst_len; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') {
            dst[j++] = '\\';
            dst[j++] = (char)c;
        } else if (c >= 0x20) {
            dst[j++] = (char)c;
        }
    }
    dst[j] = '\0';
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
            char raw[512];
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
    if (hlen > 0) send(fd, hdr, (size_t)hlen, 0);

    const char *ptr = (const char *)body;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, ptr + sent, len - sent, 0);
        if (n <= 0) break;
        sent += (size_t)n;
    }
}

void send_http_json(int fd, const char *status, const char *json) {
    send_http_bytes(fd, status, "application/json; charset=utf-8", NULL, json, strlen(json));
}

int main(void) {
    printf("[OrbisMgr] main() start\n"); fflush(stdout);
    signal(SIGPIPE, SIG_IGN);
    thermal_init();
    printf("[OrbisMgr] thermal_init() done, starting http_server_run()\n"); fflush(stdout);
    int rc = http_server_run();
    printf("[OrbisMgr] http_server_run() exited rc=%d\n", rc); fflush(stdout);
    thermal_stop();
    return rc;
}
