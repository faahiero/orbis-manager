#include "http_server.h"
#include "assets.h"
#include "autosync.h"
#include "file_mgr.h"
#include "log.h"
#include "orbis_common.h"
#include "payloads.h"
#include "pkg_mgr.h"
#include "system_info.h"
#include "thermal.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <pthread.h>
#include <stdatomic.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#define BACKLOG         16
#define BUF_SIZE        8192
#define MAX_WORKERS     8
#define THREAD_STACK_SZ (512 * 1024)

#ifdef HOST_SIM
extern int orbis_shutdown_requested(void);
#else
static int orbis_shutdown_requested(void) { return 0; }
#endif

static int spawn_detached_thread(void *(*fn)(void *), void *arg) {
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) != 0) return -1;
    pthread_attr_setstacksize(&attr, THREAD_STACK_SZ);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t tid;
    int rc = pthread_create(&tid, &attr, fn, arg);
    pthread_attr_destroy(&attr);
    return rc;
}

static int parse_strict_int(const char *s, int min_v, int max_v, int *out) {
    if (!s || s[0] == '\0' || !out) return -1;
    for (const char *p = s; *p; p++) {
        if (*p < '0' || *p > '9') return -1;
    }
    errno = 0;
    char *endp = NULL;
    long v = strtol(s, &endp, 10);
    if (errno == ERANGE || !endp || *endp != '\0') return -1;
    if (v < min_v || v > max_v) return -1;
    *out = (int)v;
    return 0;
}

static int parse_strict_bool(const char *s, int *out) {
    if (!s || !out) return -1;
    if (s[0] == '0' && s[1] == '\0') { *out = 0; return 0; }
    if (s[0] == '1' && s[1] == '\0') { *out = 1; return 0; }
    return -1;
}

static int is_valid_fan_mode(const char *mode) {
    return mode && (strcmp(mode, "stock") == 0 || strcmp(mode, "silent") == 0 ||
                    strcmp(mode, "balanced") == 0 || strcmp(mode, "cool") == 0 ||
                    strcmp(mode, "manual") == 0);
}

static _Atomic int     g_running = 1;
static int             g_server_fd = -1;
static time_t          g_start_time = 0;
static struct timespec g_start_mono = { 0, 0 };
static int             g_start_mono_ok = 0;

static void reset_session_start(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        g_start_mono = ts;
        g_start_mono_ok = 1;
    } else {
        g_start_mono_ok = 0;
    }
    g_start_time = time(NULL);
}

static long get_session_uptime_s(void) {
    if (g_start_mono_ok) {
        struct timespec now;
        if (clock_gettime(CLOCK_MONOTONIC, &now) == 0 && now.tv_sec >= g_start_mono.tv_sec) {
            return (long)(now.tv_sec - g_start_mono.tv_sec);
        }
    }
    time_t now = time(NULL);
    if (g_start_time <= 0 || now < g_start_time) {
        g_start_time = now;
        return 0;
    }
    return (long)(now - g_start_time);
}
static pthread_mutex_t g_worker_lock = PTHREAD_MUTEX_INITIALIZER;
static int             g_active_workers = 0;

static int route_is(const char *req, const char *method, const char *path) {
    size_t mlen = strlen(method);
    if (strncmp(req, method, mlen) != 0 || req[mlen] != ' ') return 0;
    const char *p = req + mlen + 1;
    size_t plen = strlen(path);
    if (strncmp(p, path, plen) != 0) return 0;
    char next = p[plen];
    return next == ' ' || next == '?';
}

static int uri_path_is(const char *req, const char *path) {
    const char *eol = strstr(req, "\r\n");
    if (!eol) return 0;
    const char *sp1 = memchr(req, ' ', (size_t)(eol - req));
    if (!sp1) return 0;
    const char *p = sp1 + 1;
    size_t plen = strlen(path);
    if ((size_t)(eol - p) < plen || strncmp(p, path, plen) != 0) return 0;
    if ((size_t)(eol - p) == plen) return 1;
    char next = p[plen];
    return next == ' ' || next == '?';
}

/* Read bounded HTTP body for POST form endpoints (handles split TCP reads). */
static int read_form_body(int client_fd, const char *req, size_t req_len,
                          const char *hdr_end, char *out, size_t out_cap) {
    if (!out || out_cap == 0 || !req || !hdr_end || hdr_end < req) return -1;
    out[0] = '\0';

    size_t content_len = 0;
    int has_cl = 0;
    const char *p = strstr(req, "\r\n");
    if (!p || p > hdr_end) return -1;
    p += 2;

    while (p < hdr_end) {
        const char *eol = strstr(p, "\r\n");
        if (!eol || eol > hdr_end) eol = hdr_end;
        size_t line_len = (size_t)(eol - p);

        if (line_len >= 18 && strncasecmp(p, "Transfer-Encoding:", 18) == 0) {
            return -1;
        }
        if (line_len >= 15 && strncasecmp(p, "Content-Length:", 15) == 0) {
            if (has_cl) return -1; /* Duplicate Content-Length */
            const char *v = p + 15;
            while (v < eol && (*v == ' ' || *v == '\t')) v++;
            const char *vend = eol;
            while (vend > v && (vend[-1] == ' ' || vend[-1] == '\t')) vend--;
            char num[32];
            size_t nlen = (size_t)(vend - v);
            if (nlen == 0 || nlen >= sizeof(num)) return -1;
            memcpy(num, v, nlen);
            num[nlen] = '\0';
            for (size_t i = 0; i < nlen; i++) {
                if (num[i] < '0' || num[i] > '9') return -1;
            }
            errno = 0;
            char *endp = NULL;
            unsigned long parsed = strtoul(num, &endp, 10);
            if (errno == ERANGE || !endp || *endp != '\0') return -1;
            if (parsed >= out_cap) return -1;
            content_len = (size_t)parsed;
            has_cl = 1;
        }
        p = (eol < hdr_end) ? (eol + 2) : hdr_end;
    }

    const char *body_start = hdr_end + 4;
    size_t hdr_bytes = (size_t)(body_start - req);
    size_t avail = (req_len > hdr_bytes) ? (req_len - hdr_bytes) : 0;
    if (has_cl && avail > content_len) avail = content_len;
    if (avail >= out_cap) return -1;
    if (avail > 0) memcpy(out, body_start, avail);
    size_t got = avail;

    if (has_cl) {
        while (got < content_len) {
            ssize_t more = recv(client_fd, out + got, content_len - got, 0);
            if (more < 0) {
                if (errno == EINTR) continue;
                return -1;
            }
            if (more == 0) break;
            got += (size_t)more;
        }
        if (got < content_len) return -1;
    }
    out[got] = '\0';
    return 0;
}

static int read_form_body_or_400(int client_fd, const char *req, size_t req_len,
                                 const char *hdr_end, char *out, size_t out_cap) {
    if (read_form_body(client_fd, req, req_len, hdr_end, out, out_cap) != 0) {
        send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Corpo da requisicao invalido\"}");
        return -1;
    }
    return 0;
}

/* Parse authority (host[:port] or [ipv6][:port]) into host and effective port.
 * Returns 0 on success, -1 on malformed input. */
static int parse_authority(const char *auth, size_t auth_len,
                           char *host_out, size_t host_cap,
                           int *port_out, int default_port) {
    if (!auth || auth_len == 0 || !host_out || host_cap == 0 || !port_out) return -1;

    const char *host_start = auth;
    const char *host_end = NULL;
    const char *port_str = NULL;
    size_t port_len = 0;

    if (auth[0] == '[') {
        const char *rb = memchr(auth + 1, ']', auth_len - 1);
        if (!rb) return -1;
        host_start = auth + 1;
        host_end = rb;
        if (host_end == host_start) return -1;
        const char *after = rb + 1;
        size_t rem = (size_t)((auth + auth_len) - after);
        if (rem > 0) {
            if (*after != ':' || rem == 1) return -1;
            port_str = after + 1;
            port_len = rem - 1;
        }
    } else {
        const char *colon = memchr(auth, ':', auth_len);
        if (colon) {
            if (memchr(colon + 1, ':', (size_t)((auth + auth_len) - (colon + 1)))) return -1;
            host_end = colon;
            port_str = colon + 1;
            port_len = (size_t)((auth + auth_len) - port_str);
            if (port_len == 0) return -1;
        } else {
            host_end = auth + auth_len;
        }
        if (host_end == host_start) return -1;
    }

    size_t hlen = (size_t)(host_end - host_start);
    if (hlen == 0 || hlen >= host_cap) return -1;
    memcpy(host_out, host_start, hlen);
    host_out[hlen] = '\0';

    if (port_str) {
        if (port_len >= 8) return -1;
        char pbuf[8];
        memcpy(pbuf, port_str, port_len);
        pbuf[port_len] = '\0';
        for (size_t i = 0; i < port_len; i++) {
            if (pbuf[i] < '0' || pbuf[i] > '9') return -1;
        }
        errno = 0;
        char *endp = NULL;
        unsigned long pv = strtoul(pbuf, &endp, 10);
        if (errno == ERANGE || !endp || *endp != '\0' || pv == 0 || pv > 65535) return -1;
        *port_out = (int)pv;
    } else {
        *port_out = default_port;
    }
    return 0;
}

static int parse_url_authority(const char *url, int allow_path,
                               char *host_out, size_t host_cap, int *port_out) {
    /* Plain-HTTP-only server: reject https:// and any non-http scheme. */
    if (strncasecmp(url, "http://", 7) != 0) {
        return -1;
    }
    const int default_port = 80;
    const char *after_scheme = url + 7;

    const char *end = after_scheme;
    while (*end && *end != '/' && *end != '?' && *end != '#') end++;
    if (!allow_path && *end != '\0') return -1;
    if (memchr(after_scheme, '@', (size_t)(end - after_scheme))) return -1;
    return parse_authority(after_scheme, (size_t)(end - after_scheme), host_out, host_cap, port_out, default_port);
}

/* Validate Host header against allowlist (DNS-rebinding defense).
 * Returns 1 if valid, 0 if missing, malformed, duplicate, or disallowed. */
static int validate_host_header(const char *req, const char *hdr_end) {
    const char *p = strstr(req, "\r\n");
    if (!p || p > hdr_end) return 0;
    p += 2;

    int has_host = 0;
    char host_val[256] = {0};

    while (p < hdr_end) {
        const char *eol = strstr(p, "\r\n");
        if (!eol || eol > hdr_end) eol = hdr_end;
        size_t line_len = (size_t)(eol - p);

        if (line_len >= 5 && strncasecmp(p, "Host:", 5) == 0) {
            if (has_host) return 0;
            has_host = 1;
            const char *v = p + 5;
            while (v < eol && (*v == ' ' || *v == '\t')) v++;
            const char *vend = eol;
            while (vend > v && (vend[-1] == ' ' || vend[-1] == '\t')) vend--;
            size_t len = (size_t)(vend - v);
            if (len == 0 || len >= sizeof(host_val)) return 0;
            memcpy(host_val, v, len);
            host_val[len] = '\0';
        }
        p = (eol < hdr_end) ? (eol + 2) : hdr_end;
    }

    if (!has_host) return 0;

    char req_host[256] = {0};
    int req_port = 0;
    if (parse_authority(host_val, strlen(host_val), req_host, sizeof(req_host), &req_port, 80) != 0) {
        return 0;
    }

    if (strcasecmp(req_host, "localhost") == 0 ||
        strcmp(req_host, "127.0.0.1") == 0 ||
        strcmp(req_host, "::1") == 0) {
        return 1;
    }

    char local_ip[64] = {0};
    sys_get_local_ip(local_ip, sizeof(local_ip));
    if (local_ip[0] != '\0' && strcmp(local_ip, "0.0.0.0") != 0 &&
        strcmp(req_host, local_ip) == 0) {
        return 1;
    }

    return 0;
}

/* Same-origin CSRF check comparing Origin/Referer against Host (host + effective port).
 * Returns 1 if valid, 0 if rejected. */
static int validate_origin_headers(const char *req, const char *hdr_end) {
    const char *p = strstr(req, "\r\n");
    if (!p || p > hdr_end) return 0;
    p += 2;

    int has_origin = 0, has_referer = 0, has_host = 0;
    char host_val[256] = {0};
    char origin_val[256] = {0};
    char referer_val[512] = {0};

    while (p < hdr_end) {
        const char *eol = strstr(p, "\r\n");
        if (!eol || eol > hdr_end) eol = hdr_end;
        size_t line_len = (size_t)(eol - p);

        if (line_len >= 5 && strncasecmp(p, "Host:", 5) == 0) {
            if (has_host) return 0;
            has_host = 1;
            const char *v = p + 5;
            while (v < eol && (*v == ' ' || *v == '\t')) v++;
            const char *vend = eol;
            while (vend > v && (vend[-1] == ' ' || vend[-1] == '\t')) vend--;
            size_t len = (size_t)(vend - v);
            if (len == 0 || len >= sizeof(host_val)) return 0;
            memcpy(host_val, v, len);
            host_val[len] = '\0';
        } else if (line_len >= 7 && strncasecmp(p, "Origin:", 7) == 0) {
            if (has_origin) return 0;
            has_origin = 1;
            const char *v = p + 7;
            while (v < eol && (*v == ' ' || *v == '\t')) v++;
            const char *vend = eol;
            while (vend > v && (vend[-1] == ' ' || vend[-1] == '\t')) vend--;
            size_t len = (size_t)(vend - v);
            if (len == 0 || len >= sizeof(origin_val)) return 0;
            memcpy(origin_val, v, len);
            origin_val[len] = '\0';
        } else if (line_len >= 8 && strncasecmp(p, "Referer:", 8) == 0) {
            if (has_referer) return 0;
            has_referer = 1;
            const char *v = p + 8;
            while (v < eol && (*v == ' ' || *v == '\t')) v++;
            const char *vend = eol;
            while (vend > v && (vend[-1] == ' ' || vend[-1] == '\t')) vend--;
            size_t len = (size_t)(vend - v);
            if (len == 0 || len >= sizeof(referer_val)) return 0;
            memcpy(referer_val, v, len);
            referer_val[len] = '\0';
        }
        p = (eol < hdr_end) ? (eol + 2) : hdr_end;
    }

    if (!has_host) return 0;
    if (!has_origin && !has_referer) return 0;

    char req_host[256] = {0};
    int req_port = 0;
    if (parse_authority(host_val, strlen(host_val), req_host, sizeof(req_host), &req_port, 80) != 0) {
        return 0;
    }

    if (has_origin) {
        char origin_host[256] = {0};
        int origin_port = 0;
        if (parse_url_authority(origin_val, 0, origin_host, sizeof(origin_host), &origin_port) != 0) {
            return 0;
        }
        if (strcasecmp(origin_host, req_host) != 0 || origin_port != req_port) return 0;
    }

    if (has_referer) {
        char ref_host[256] = {0};
        int ref_port = 0;
        if (parse_url_authority(referer_val, 1, ref_host, sizeof(ref_host), &ref_port) != 0) {
            return 0;
        }
        if (strcasecmp(ref_host, req_host) != 0 || ref_port != req_port) return 0;
    }

    return 1;
}

static void handle_api_status(int client_fd) {
    char ip[32];
    sys_get_local_ip(ip, sizeof(ip));
    uint32_t temp = thermal_get_apu_temp();

    const char *fan_mode = NULL;
    uint32_t target = 0, alert = 0, cur = 0;
    thermal_get_state(&fan_mode, &target, &alert, &cur);
    if (temp == 0) temp = cur;

    long uptime = get_session_uptime_s();
    strbuf_t sb;
    if (sb_init(&sb, 16384) != 0) {
        send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false}");
        return;
    }

    char active_title[48], esc_title[96];
    int proc_count = 0;
    double used_mem_mb = 0.0;

#ifdef HOST_SIM
    const char *host_sim_str = "true";
#else
    const char *host_sim_str = "false";
#endif

    if (sb_appendf(&sb,
               "{\"console\":\"PS4 Slim\",\"host_sim\":%s,\"ip\":\"%s\",\"port\":%d,\"temp_c\":%u,\"cpu_pct\":%d,\"uptime_s\":%ld,"
               "\"auto_backup_saves\":%s,"
               "\"fan\":{\"mode\":\"%s\",\"target_temp\":%u,\"alert_temp\":%u},\"temp_history\":",
               host_sim_str, ip, ORBIS_HTTP_PORT, temp, sys_get_cpu_pct(), uptime,
               thermal_get_auto_backup() ? "true" : "false", fan_mode, target, alert) != 0) {
        send_sb_json(client_fd, &sb);
        return;
    }
    thermal_append_history_json(&sb);
    if (sb_check_oom(&sb) != 0) { send_sb_json(client_fd, &sb); return; }

    if (sb_appendf(&sb, ",\"disks\":") != 0) { send_sb_json(client_fd, &sb); return; }
    sys_append_disks_json(&sb);
    if (sb_check_oom(&sb) != 0) { send_sb_json(client_fd, &sb); return; }

    if (sb_appendf(&sb, ",\"processes\":") != 0) { send_sb_json(client_fd, &sb); return; }
    sys_append_processes_json(&sb, active_title, sizeof(active_title), &proc_count, &used_mem_mb);
    if (sb_check_oom(&sb) != 0) { send_sb_json(client_fd, &sb); return; }

    double total_mem_mb = 8192.0;
    double free_mem_mb = total_mem_mb - used_mem_mb;
    if (free_mem_mb < 0.0) free_mem_mb = 0.0;
    double mem_pct = (used_mem_mb / total_mem_mb) * 100.0;
    if (mem_pct > 100.0) mem_pct = 100.0;
    if (sb_appendf(&sb,
               ",\"memory\":{\"total_mb\":%.0f,\"used_mb\":%.1f,\"free_mb\":%.1f,\"used_pct\":%.1f}",
               total_mem_mb, used_mem_mb, free_mem_mb, mem_pct) != 0) {
        send_sb_json(client_fd, &sb);
        return;
    }

    if (sb_appendf(&sb, ",\"payloads\":") != 0) { send_sb_json(client_fd, &sb); return; }
    payloads_append_json(&sb);
    if (sb_check_oom(&sb) != 0) { send_sb_json(client_fd, &sb); return; }

    if (sb_appendf(&sb, ",\"autoload\":") != 0) { send_sb_json(client_fd, &sb); return; }
    autoload_append_json(&sb);
    if (sb_check_oom(&sb) != 0) { send_sb_json(client_fd, &sb); return; }

    if (sb_appendf(&sb, ",\"pkg_job\":") != 0) { send_sb_json(client_fd, &sb); return; }
    pkg_mgr_append_job_json(&sb);
    if (sb_check_oom(&sb) != 0) { send_sb_json(client_fd, &sb); return; }

    json_escape(active_title, esc_title, sizeof(esc_title));
    if (sb_appendf(&sb, ",\"active_title\":\"%s\",\"process_count\":%d}", esc_title, proc_count) != 0) {
        send_sb_json(client_fd, &sb);
        return;
    }

    send_sb_json(client_fd, &sb);
}

static void handle_api_library(int client_fd) {
    strbuf_t sb;
    if (sb_init(&sb, 16384) != 0) {
        send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false}");
        return;
    }
    if (sb_appendf(&sb, "{\"apps\":") != 0) { send_sb_json(client_fd, &sb); return; }
    sys_append_apps_json(&sb);
    if (sb_check_oom(&sb) != 0) { send_sb_json(client_fd, &sb); return; }

    if (sb_appendf(&sb, ",\"media\":") != 0) { send_sb_json(client_fd, &sb); return; }
    sys_append_media_json(&sb);
    if (sb_check_oom(&sb) != 0) { send_sb_json(client_fd, &sb); return; }

    if (sb_appendf(&sb, ",\"users\":") != 0) { send_sb_json(client_fd, &sb); return; }
    sys_append_users_json(&sb);
    if (sb_check_oom(&sb) != 0) { send_sb_json(client_fd, &sb); return; }

    if (sb_appendf(&sb, ",\"saves\":") != 0) { send_sb_json(client_fd, &sb); return; }
    sys_append_saves_json(&sb);
    if (sb_check_oom(&sb) != 0) { send_sb_json(client_fd, &sb); return; }

    if (sb_appendf(&sb, ",\"logs\":") != 0) { send_sb_json(client_fd, &sb); return; }
    orbis_log_append_json(&sb);
    if (sb_check_oom(&sb) != 0) { send_sb_json(client_fd, &sb); return; }

    if (sb_appendf(&sb, "}") != 0) { send_sb_json(client_fd, &sb); return; }
    send_sb_json(client_fd, &sb);
}

static void handle_client(int client_fd) {
    char *req = malloc(BUF_SIZE);
    if (!req) return;

    ssize_t n = 0;
    const char *hdr_end = NULL;
    while (!hdr_end && (size_t)n + 1 < BUF_SIZE) {
        ssize_t more = recv(client_fd, req + n, BUF_SIZE - 1 - (size_t)n, 0);
        if (more < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (more == 0) break;
        n += more;
        req[n] = '\0';
        hdr_end = strstr(req, "\r\n\r\n");
    }
    if (n <= 0 || !hdr_end) {
        free(req);
        return;
    }

    /* Enforce Host header allowlist against DNS rebinding */
    if (!validate_host_header(req, hdr_end)) {
        send_http_json(client_fd, "403 Forbidden", "{\"ok\":false,\"error\":\"Host invalido\"}");
        free(req);
        return;
    }

    /* Validate Origin/Referer/Host for state-changing POST endpoints */
    if (strncmp(req, "POST ", 5) == 0) {
        if (!validate_origin_headers(req, hdr_end)) {
            send_http_json(client_fd, "403 Forbidden", "{\"ok\":false,\"error\":\"Origem invalida\"}");
            free(req);
            return;
        }
    }

    if (route_is(req, "POST", "/api/files/upload") || route_is(req, "POST", "/api/files/save")) {
        int is_save = route_is(req, "POST", "/api/files/save");
        const char *body_start = hdr_end + 4;
        size_t hdr_bytes = (size_t)(body_start - req);
        size_t body_avail = ((size_t)n > hdr_bytes) ? ((size_t)n - hdr_bytes) : 0;
        if (is_save) file_mgr_handle_save_text(client_fd, req, body_start, body_avail);
        else file_mgr_handle_upload(client_fd, req, body_start, body_avail);
        free(req);
        return;
    }

    if (route_is(req, "GET",  "/api/files/download")) { file_mgr_handle_download(client_fd, req); free(req); return; }
    if (route_is(req, "GET",  "/api/files/zip"))      { file_mgr_handle_zip(client_fd, req); free(req); return; }

    /* POST file operations with form body - extract body and pass to handlers */
    if (route_is(req, "POST", "/api/files/mkdir") ||
        route_is(req, "POST", "/api/files/delete") ||
        route_is(req, "POST", "/api/files/rename") ||
        route_is(req, "POST", "/api/files/copy")) {
        char body_buf[4096];
        if (read_form_body_or_400(client_fd, req, (size_t)n, hdr_end, body_buf, sizeof(body_buf)) != 0) {
            free(req);
            return;
        }
        if (route_is(req, "POST", "/api/files/mkdir"))
            file_mgr_handle_mkdir(client_fd, req, body_buf);
        else if (route_is(req, "POST", "/api/files/delete"))
            file_mgr_handle_delete(client_fd, req, body_buf);
        else if (route_is(req, "POST", "/api/files/rename"))
            file_mgr_handle_rename(client_fd, req, body_buf);
        else
            file_mgr_handle_copy(client_fd, req, body_buf);
        free(req);
        return;
    }
    if (route_is(req, "GET",  "/api/files"))          { file_mgr_handle_list(client_fd, req); free(req); return; }
    if (route_is(req, "GET",  "/api/cleanup/scan"))   { file_mgr_handle_cleanup_scan(client_fd); free(req); return; }

    if (route_is(req, "GET", "/api/status"))          { handle_api_status(client_fd); free(req); return; }
    if (route_is(req, "GET", "/api/library"))         { handle_api_library(client_fd); free(req); return; }

    /* Auto-Sync endpoints */
    if (route_is(req, "GET",  "/api/autosync/config"))   { autosync_handle_get_config(client_fd); free(req); return; }
    if (route_is(req, "GET",  "/api/autosync/health"))   { autosync_handle_health(client_fd); free(req); return; }
    if (route_is(req, "GET",  "/api/autosync/remote"))   { autosync_handle_remote(client_fd); free(req); return; }
    if (route_is(req, "GET",  "/api/autosync/versions")) { autosync_handle_versions(client_fd, req); free(req); return; }
    if (route_is(req, "POST", "/api/autosync/config") ||
        route_is(req, "POST", "/api/autosync/backup") ||
        route_is(req, "POST", "/api/autosync/restore") ||
        route_is(req, "POST", "/api/autosync/delete")) {
        char body_buf[4096];
        if (read_form_body_or_400(client_fd, req, (size_t)n, hdr_end, body_buf, sizeof(body_buf)) != 0) {
            free(req);
            return;
        }
        if (route_is(req, "POST", "/api/autosync/config"))
            autosync_handle_post_config(client_fd, body_buf);
        else if (route_is(req, "POST", "/api/autosync/backup"))
            autosync_handle_backup(client_fd, req, body_buf);
        else if (route_is(req, "POST", "/api/autosync/restore"))
            autosync_handle_restore(client_fd, req, body_buf);
        else
            autosync_handle_delete(client_fd, req, body_buf);
        free(req);
        return;
    }
    if (uri_path_is(req, "/api/autosync/config") ||
        uri_path_is(req, "/api/autosync/health") ||
        uri_path_is(req, "/api/autosync/remote") ||
        uri_path_is(req, "/api/autosync/versions") ||
        uri_path_is(req, "/api/autosync/backup") ||
        uri_path_is(req, "/api/autosync/restore") ||
        uri_path_is(req, "/api/autosync/delete")) {
        send_http_json(client_fd, "405 Method Not Allowed", "{\"ok\":false,\"error\":\"Metodo nao permitido para esta rota\"}");
        free(req);
        return;
    }

    if (route_is(req, "GET", "/api/pkg/list")) {
        strbuf_t sb;
        if (sb_init(&sb, 4096) != 0) {
            send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false}");
            free(req);
            return;
        }
        if (sb_appendf(&sb, "{\"ok\":true,\"pkgs\":") != 0) { send_sb_json(client_fd, &sb); free(req); return; }
        pkg_mgr_append_json(&sb);
        if (sb_check_oom(&sb) != 0) { send_sb_json(client_fd, &sb); free(req); return; }

        if (sb_appendf(&sb, ",\"job\":") != 0) { send_sb_json(client_fd, &sb); free(req); return; }
        pkg_mgr_append_job_json(&sb);
        if (sb_check_oom(&sb) != 0) { send_sb_json(client_fd, &sb); free(req); return; }

        if (sb_appendf(&sb, "}") != 0) { send_sb_json(client_fd, &sb); free(req); return; }
        send_sb_json(client_fd, &sb);
        free(req);
        return;
    }

    if (route_is(req, "POST", "/api/pkg/install")) {
        char body_buf[4096];
        if (read_form_body_or_400(client_fd, req, (size_t)n, hdr_end, body_buf, sizeof(body_buf)) != 0) {
            free(req);
            return;
        }
        char path[256] = {0}, post[16] = {0};
        extract_form_param(body_buf, "path", path, sizeof(path));
        if (path[0] == '\0') {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Caminho ausente\"}");
            free(req);
            return;
        }
        extract_form_param(body_buf, "post", post, sizeof(post));
        int rc = pkg_mgr_install_async(path, post);
        if (rc == -2) {
            send_http_json(client_fd, "409 Conflict", "{\"ok\":false,\"error\":\"Fila de instalacao cheia (max 16)\"}");
            free(req);
            return;
        }
        if (rc != 0) {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"PKG invalido ou inacessivel\"}");
            free(req);
            return;
        }
        send_http_json(client_fd, "202 Accepted", "{\"ok\":true,\"started\":true}");
        free(req);
        return;
    }

    if (route_is(req, "POST", "/api/pkg/post")) {
        char body_buf[4096];
        if (read_form_body_or_400(client_fd, req, (size_t)n, hdr_end, body_buf, sizeof(body_buf)) != 0) {
            free(req);
            return;
        }
        char act[16] = {0};
        extract_form_param(body_buf, "action", act, sizeof(act));
        if (act[0] == '\0' || pkg_mgr_set_post_action(act) != 0) {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false}");
            free(req);
            return;
        }
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        free(req);
        return;
    }

    if (route_is(req, "POST", "/api/pkg/queue/clear")) {
        pkg_mgr_clear_queue();
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        free(req);
        return;
    }

    if (route_is(req, "POST", "/api/pkg/autodelete")) {
        char body_buf[4096];
        if (read_form_body_or_400(client_fd, req, (size_t)n, hdr_end, body_buf, sizeof(body_buf)) != 0) {
            free(req);
            return;
        }
        char en[8] = {0};
        int en_val = 0;
        if (extract_form_param(body_buf, "enabled", en, sizeof(en)) != 0 ||
            parse_strict_bool(en, &en_val) != 0) {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Parametro enabled invalido (use 0 ou 1)\"}");
            free(req);
            return;
        }
        pkg_mgr_set_auto_delete(en_val);
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        free(req);
        return;
    }

    if (route_is(req, "GET", "/api/pkg/pc/list")) {
        char host[64] = {0}, port_str[16] = {0};
        int port = 0;
        extract_query_param(req, "host", host, sizeof(host));
        if (extract_query_param(req, "port", port_str, sizeof(port_str)) == 0 && port_str[0] != '\0') {
            port = (int)strtol(port_str, NULL, 10);
        }
        strbuf_t sb;
        if (sb_init(&sb, 4096) != 0) {
            send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false}");
            free(req);
            return;
        }
        pkg_mgr_pc_list(host, port, &sb);
        send_sb_json(client_fd, &sb);
        free(req);
        return;
    }

    if (route_is(req, "POST", "/api/pkg/pc/queue/clear")) {
        pkg_mgr_pc_clear_queue();
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        free(req);
        return;
    }

    if (route_is(req, "POST", "/api/pkg/pc/install")) {
        char body_buf[4096];
        if (read_form_body_or_400(client_fd, req, (size_t)n, hdr_end, body_buf, sizeof(body_buf)) != 0) {
            free(req);
            return;
        }
        char name[256] = {0}, host[64] = {0}, port_str[16] = {0}, post[16] = {0}, inst_str[8] = {0};
        extract_form_param(body_buf, "name", name, sizeof(name));
        extract_form_param(body_buf, "host", host, sizeof(host));
        extract_form_param(body_buf, "post", post, sizeof(post));
        int auto_install = 1;
        if (extract_form_param(body_buf, "install", inst_str, sizeof(inst_str)) == 0 && inst_str[0] != '\0') {
            if (parse_strict_bool(inst_str, &auto_install) != 0) {
                send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Parametro install invalido (use 0 ou 1)\"}");
                free(req);
                return;
            }
        }
        int port = 0;
        if (extract_form_param(body_buf, "port", port_str, sizeof(port_str)) == 0 && port_str[0] != '\0') {
            port = (int)strtol(port_str, NULL, 10);
        }
        int rc = pkg_mgr_pc_install_async(host, port, name, post, auto_install);
        if (rc == -2) {
            send_http_json(client_fd, "409 Conflict", "{\"ok\":false,\"error\":\"Fila de transferencia do PC cheia (max 16)\"}");
            free(req);
            return;
        }
        if (rc == -3) {
            send_http_json(client_fd, "409 Conflict", "{\"ok\":false,\"error\":\"Arquivo ja esta sendo copiado ou na fila\"}");
            free(req);
            return;
        }
        if (rc != 0) {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Nome ou host do PC invalido\"}");
            free(req);
            return;
        }
        send_http_json(client_fd, "202 Accepted", "{\"ok\":true,\"started\":true}");
        free(req);
        return;
    }

    if (route_is(req, "GET", "/api/plugins")) {
        strbuf_t sb;
        if (sb_init(&sb, 4096) != 0) {
            send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false}");
            free(req);
            return;
        }
        if (sb_appendf(&sb, "{\"ok\":true,\"plugins\":") != 0) { send_sb_json(client_fd, &sb); free(req); return; }
        plugins_append_json(&sb);
        if (sb_check_oom(&sb) != 0) { send_sb_json(client_fd, &sb); free(req); return; }

        if (sb_appendf(&sb, "}") != 0) { send_sb_json(client_fd, &sb); free(req); return; }
        send_sb_json(client_fd, &sb);
        free(req);
        return;
    }

    if (route_is(req, "POST", "/api/plugins/toggle")) {
        char body_buf[4096];
        if (read_form_body_or_400(client_fd, req, (size_t)n, hdr_end, body_buf, sizeof(body_buf)) != 0) {
            free(req);
            return;
        }
        char name[128] = {0}, en[8] = {0};
        int en_val = 0;
        if (extract_form_param(body_buf, "name", name, sizeof(name)) != 0 || name[0] == '\0' ||
            extract_form_param(body_buf, "enabled", en, sizeof(en)) != 0 ||
            parse_strict_bool(en, &en_val) != 0 ||
            plugins_set_enabled(name, en_val) != 0) {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Parametros invalidos\"}");
            free(req);
            return;
        }
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        free(req);
        return;
    }

    if (route_is(req, "POST", "/api/saves/autobackup")) {
        char body_buf[4096];
        if (read_form_body_or_400(client_fd, req, (size_t)n, hdr_end, body_buf, sizeof(body_buf)) != 0) {
            free(req);
            return;
        }
        char en[8] = {0};
        int en_val = 0;
        int got = extract_form_param(body_buf, "enabled", en, sizeof(en));
        if (got != 0) {
            got = extract_query_param(req, "enabled", en, sizeof(en));
        }
        if (got != 0 || parse_strict_bool(en, &en_val) != 0) {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Parametro enabled invalido (use 0 ou 1)\"}");
            free(req);
            return;
        }
        thermal_set_auto_backup(en_val);
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        free(req);
        return;
    }

    if (route_is(req, "POST", "/api/usb/eject")) {
        char body_buf[4096];
        if (read_form_body_or_400(client_fd, req, (size_t)n, hdr_end, body_buf, sizeof(body_buf)) != 0) {
            free(req);
            return;
        }
        char mp[64] = {0}, err[96] = {0};
        if (extract_form_param(body_buf, "mount", mp, sizeof(mp)) != 0 || sys_eject_usb(mp, err, sizeof(err)) != 0) {
            char esc[192], resp[256];
            json_escape(err[0] ? err : "Parametro invalido", esc, sizeof(esc));
            snprintf(resp, sizeof(resp), "{\"ok\":false,\"error\":\"%s\"}", esc);
            send_http_json(client_fd, "400 Bad Request", resp);
            free(req);
            return;
        }
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        free(req);
        return;
    }

    if (route_is(req, "GET", "/api/klog")) {
        strbuf_t sb;
        if (sb_init(&sb, 4096) != 0) {
            send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false}");
            free(req);
            return;
        }
        if (sb_appendf(&sb, "{\"ok\":true,\"klog\":") != 0) { send_sb_json(client_fd, &sb); free(req); return; }
        sys_append_klog_json(&sb);
        if (sb_check_oom(&sb) != 0) { send_sb_json(client_fd, &sb); free(req); return; }

        if (sb_appendf(&sb, "}") != 0) { send_sb_json(client_fd, &sb); free(req); return; }
        send_sb_json(client_fd, &sb);
        free(req);
        return;
    }

    if (route_is(req, "POST", "/api/app/launch")) {
        char body_buf[4096];
        if (read_form_body_or_400(client_fd, req, (size_t)n, hdr_end, body_buf, sizeof(body_buf)) != 0) {
            free(req);
            return;
        }
        char tid[32] = {0};
        int err = 0;
        extract_form_param(body_buf, "title_id", tid, sizeof(tid));
        if (tid[0] == '\0' || sys_launch_app(tid, &err) != 0) {
            char resp[96];
            snprintf(resp, sizeof(resp), "{\"ok\":false,\"code\":\"0x%08x\"}", (unsigned int)err);
            send_http_json(client_fd, "400 Bad Request", resp);
            free(req);
            return;
        }
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        free(req);
        return;
    }

    if (route_is(req, "POST", "/api/app/kill")) {
        char body_buf[4096];
        if (read_form_body_or_400(client_fd, req, (size_t)n, hdr_end, body_buf, sizeof(body_buf)) != 0) {
            free(req);
            return;
        }
        char tid[32] = {0};
        int err = 0;
        extract_form_param(body_buf, "title_id", tid, sizeof(tid));
        if (tid[0] == '\0' || sys_kill_app(tid, &err) != 0) {
            char resp[96];
            snprintf(resp, sizeof(resp), "{\"ok\":false,\"code\":\"0x%08x\"}", (unsigned int)err);
            send_http_json(client_fd, "400 Bad Request", resp);
            free(req);
            return;
        }
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        free(req);
        return;
    }

    if (route_is(req, "GET", "/api/fan/rules")) {
        strbuf_t sb;
        if (sb_init(&sb, 2048) != 0) {
            send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false}");
            free(req);
            return;
        }
        if (sb_appendf(&sb, "{\"ok\":true,\"rules\":") != 0) { send_sb_json(client_fd, &sb); free(req); return; }
        thermal_append_rules_json(&sb);
        if (sb_check_oom(&sb) != 0) { send_sb_json(client_fd, &sb); free(req); return; }

        if (sb_appendf(&sb, "}") != 0) { send_sb_json(client_fd, &sb); free(req); return; }
        send_sb_json(client_fd, &sb);
        free(req);
        return;
    }

    if (route_is(req, "POST", "/api/fan/rules")) {
        char body_buf[4096];
        if (read_form_body_or_400(client_fd, req, (size_t)n, hdr_end, body_buf, sizeof(body_buf)) != 0) {
            free(req);
            return;
        }
        char tid[32] = {0}, mode[16] = {0};
        extract_form_param(body_buf, "title_id", tid, sizeof(tid));
        extract_form_param(body_buf, "mode", mode, sizeof(mode));
        if (tid[0] == '\0' || thermal_save_rule(tid, mode) != 0) {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false}");
            free(req);
            return;
        }
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        free(req);
        return;
    }

    if (route_is(req, "POST", "/api/app/uninstall")) {
        char body_buf[4096];
        if (read_form_body_or_400(client_fd, req, (size_t)n, hdr_end, body_buf, sizeof(body_buf)) != 0) {
            free(req);
            return;
        }
        char tid[32] = {0};
        int err = 0;
        extract_form_param(body_buf, "title_id", tid, sizeof(tid));
        if (tid[0] == '\0' || pkg_mgr_uninstall(tid, &err) != 0) {
            char resp[128];
            snprintf(resp, sizeof(resp), "{\"ok\":false,\"code\":\"0x%08x\"}", (unsigned int)err);
            send_http_json(client_fd, "400 Bad Request", resp);
            free(req);
            return;
        }
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        free(req);
        return;
    }

    if (route_is(req, "GET", "/api/app/icon")) {
        file_mgr_handle_app_icon(client_fd, req);
        free(req);
        return;
    }

    if (route_is(req, "POST", "/api/fan")) {
        char body_buf[4096];
        if (read_form_body_or_400(client_fd, req, (size_t)n, hdr_end, body_buf, sizeof(body_buf)) != 0) {
            free(req);
            return;
        }
        char mode[32] = {0}, target[16] = {0}, alert[16] = {0};
        int has_mode = (extract_form_param(body_buf, "mode", mode, sizeof(mode)) == 0 && mode[0] != '\0');
        int has_target = (extract_form_param(body_buf, "target", target, sizeof(target)) == 0 && target[0] != '\0');
        int has_alert = (extract_form_param(body_buf, "alert", alert, sizeof(alert)) == 0 && alert[0] != '\0');
        if (!has_mode && !has_target && !has_alert) {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Informe mode, target ou alert\"}");
            free(req);
            return;
        }
        if (has_mode && !is_valid_fan_mode(mode)) {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Modo termico invalido\"}");
            free(req);
            return;
        }
        int t_val = 0, a_val = 0;
        if (has_target && parse_strict_int(target, 55, 79, &t_val) != 0) {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Alvo termico invalido (55-79)\"}");
            free(req);
            return;
        }
        if (has_alert && parse_strict_int(alert, 60, 85, &a_val) != 0) {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Alerta termico invalido (60-85)\"}");
            free(req);
            return;
        }
        thermal_set_profile(has_mode ? mode : NULL, t_val, a_val);
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        free(req);
        return;
    }

    if (route_is(req, "POST", "/api/payload/run")) {
        char body_buf[4096];
        if (read_form_body_or_400(client_fd, req, (size_t)n, hdr_end, body_buf, sizeof(body_buf)) != 0) {
            free(req);
            return;
        }
        char name[128] = {0};
        extract_form_param(body_buf, "name", name, sizeof(name));
        if (name[0] == '\0' || payloads_launch(name) != 0) {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Falha ao injetar no elfldr (9021)\"}");
            free(req);
            return;
        }
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        free(req);
        return;
    }

    if (route_is(req, "POST", "/api/autoload/save")) {
        char body_buf[4096];
        if (read_form_body_or_400(client_fd, req, (size_t)n, hdr_end, body_buf, sizeof(body_buf)) != 0) {
            free(req);
            return;
        }
        char list[1536] = {0};
        if (extract_form_param(body_buf, "list", list, sizeof(list)) != 0) {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Parametro list ausente\"}");
            free(req);
            return;
        }
        if (autoload_save_list(list) != 0) {
            send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false}");
            free(req);
            return;
        }
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        free(req);
        return;
    }

    if (route_is(req, "POST", "/api/autoload/run")) {
        int ran = autoload_run_all();
        char resp[64];
        snprintf(resp, sizeof(resp), "{\"ok\":true,\"ran\":%d}", ran);
        send_http_json(client_fd, "200 OK", resp);
        free(req);
        return;
    }

    if (route_is(req, "POST", "/api/power")) {
        char body_buf[4096];
        if (read_form_body_or_400(client_fd, req, (size_t)n, hdr_end, body_buf, sizeof(body_buf)) != 0) {
            free(req);
            return;
        }
        char act[32] = {0};
        extract_form_param(body_buf, "action", act, sizeof(act));
        if (strcmp(act, "buzzer") == 0) {
            orbis_buzzer(2);
            send_http_json(client_fd, "200 OK", "{\"ok\":true}");
            free(req);
            return;
        }
        if (strcmp(act, "reboot") == 0) {
            orbis_notify("Orbis Manager: sincronizando disco e reiniciando...");
            send_http_json(client_fd, "200 OK", "{\"ok\":true}");
            shutdown(client_fd, SHUT_WR);
            sync();
            sleep(1);
            orbis_reboot();
            free(req);
            return;
        }
        if (strcmp(act, "exit") == 0) {
            orbis_notify("Orbis Manager encerrado.");
            send_http_json(client_fd, "200 OK", "{\"ok\":true}");
            g_running = 0;
            pthread_mutex_lock(&g_worker_lock);
            int srv = g_server_fd;
            g_server_fd = -1;
            pthread_mutex_unlock(&g_worker_lock);
            if (srv >= 0) {
                shutdown(srv, SHUT_RDWR);
                close(srv);
            }
            free(req);
            return;
        }
        send_http_json(client_fd, "400 Bad Request", "{\"ok\":false}");
        free(req);
        return;
    }

    if (route_is(req, "POST", "/api/notify")) {
        char body_buf[4096];
        if (read_form_body_or_400(client_fd, req, (size_t)n, hdr_end, body_buf, sizeof(body_buf)) != 0) {
            free(req);
            return;
        }
        char msg[256] = {0};
        extract_form_param(body_buf, "msg", msg, sizeof(msg));
        if (msg[0] == '\0') {
            snprintf(msg, sizeof(msg), "Orbis Manager ativo (PS4 Slim): %u C", thermal_get_apu_temp());
        }
        orbis_notify(msg);
        orbis_log_add("NOTIFY", "%s", msg);
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        free(req);
        return;
    }

    if (route_is(req, "GET", "/api/power") || route_is(req, "GET", "/api/fan") || route_is(req, "GET", "/api/notify")) {
        send_http_json(client_fd, "405 Method Not Allowed", "{\"ok\":false,\"error\":\"Use POST para esta rota\"}");
        free(req);
        return;
    }

    /* Serve embedded assets from registry */
    if (strncmp(req, "GET ", 4) == 0) {
        const char *path_start = req + 4;
        const char *path_end = strpbrk(path_start, " ?\r\n");
        if (!path_end) path_end = path_start + strlen(path_start);
        size_t path_len = (size_t)(path_end - path_start);

        for (int i = 0; g_asset_registry[i].path != NULL; i++) {
            const char *asset_path = g_asset_registry[i].path;
            size_t asset_len = strlen(asset_path);
            if (path_len == asset_len && memcmp(path_start, asset_path, path_len) == 0) {
                if (g_asset_registry[i].len > 0) {
                    send_http_bytes(client_fd, "200 OK", g_asset_registry[i].mime,
                                    "Content-Encoding: gzip\r\n",
                                    g_asset_registry[i].data, g_asset_registry[i].len);
                } else {
                    send_http_bytes(client_fd, "404 Not Found", "text/plain; charset=utf-8", NULL, "Not Found\n", 10);
                }
                free(req);
                return;
            }
        }
    }

    if (strncmp(req, "GET /webkitty", 13) == 0 &&
        (req[13] == ' ' || req[13] == '/' || req[13] == '?')) {
        file_mgr_handle_webkitty(client_fd, req);
        free(req);
        return;
    }

    send_http_bytes(client_fd, "404 Not Found", "text/plain; charset=utf-8", NULL, "Not Found\n", 10);
    free(req);
}

static void *client_worker_fn(void *arg) {
    int client_fd = *(int *)arg;
    free(arg);

    /* We need to peek at the request to determine timeout.
     * Since handle_client reads the request, we set a short initial timeout
     * for header reading, then handle_client will set appropriate timeout
     * for streaming endpoints via SO_RCVTIMEO/SO_SNDTIMEO in file operations. */
    struct timeval tv;
    tv.tv_sec = DEFAULT_TIMEOUT_SEC;
    tv.tv_usec = 0;
    setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(client_fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    handle_client(client_fd);
    close(client_fd);

    pthread_mutex_lock(&g_worker_lock);
    if (g_active_workers > 0) g_active_workers--;
    pthread_mutex_unlock(&g_worker_lock);
    return NULL;
}

int http_server_run(void) {
    reset_session_start();
    g_running = 1;

    int srv_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (srv_fd < 0) {
        orbis_notify("Orbis Manager: erro no socket");
        return 1;
    }

    int opt = 1;
    setsockopt(srv_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(ORBIS_HTTP_PORT);

    if (bind(srv_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("[OrbisMgr] bind(7070)");
        orbis_notify("Orbis Manager: porta 7070 ocupada");
        close(srv_fd);
        return 1;
    }

    if (listen(srv_fd, BACKLOG) < 0) {
        perror("[OrbisMgr] listen(7070)");
        orbis_notify("Orbis Manager: erro no listen()");
        close(srv_fd);
        return 1;
    }

    pthread_mutex_lock(&g_worker_lock);
    g_server_fd = srv_fd;
    pthread_mutex_unlock(&g_worker_lock);
    printf("[OrbisMgr] listening on :%d\n", ORBIS_HTTP_PORT); fflush(stdout);

    char ip[32];
    sys_get_local_ip(ip, sizeof(ip));
    orbis_log_add("BOOT", "Orbis Manager (PS4 Slim) iniciado em http://%s:%d", ip, ORBIS_HTTP_PORT);

    char msg[256];
    snprintf(msg, sizeof(msg), "Orbis Manager ativo!\nhttp://%s:%d\nPS4 Slim | APU: %u C",
             ip, ORBIS_HTTP_PORT, thermal_get_apu_temp());
    orbis_notify(msg);

    autoload_start_on_boot();

    while (g_running && !orbis_shutdown_requested()) {
        pthread_mutex_lock(&g_worker_lock);
        int listen_fd = g_server_fd;
        pthread_mutex_unlock(&g_worker_lock);
        if (listen_fd < 0) break;

        int client_fd = accept(listen_fd, NULL, NULL);
        if (client_fd < 0) {
            if (!g_running || orbis_shutdown_requested()) break;
            if (errno == EINTR) continue;
            continue;
        }

        pthread_mutex_lock(&g_worker_lock);
        if (g_active_workers >= MAX_WORKERS) {
            pthread_mutex_unlock(&g_worker_lock);
            struct timeval stv = { .tv_sec = 2, .tv_usec = 0 };
            setsockopt(client_fd, SOL_SOCKET, SO_SNDTIMEO, &stv, sizeof(stv));
            send_http_json(client_fd, "503 Service Unavailable", "{\"ok\":false,\"error\":\"Servidor ocupado\"}");
            close(client_fd);
            continue;
        }
        g_active_workers++;
        pthread_mutex_unlock(&g_worker_lock);

        int *fd_ptr = malloc(sizeof(int));
        if (!fd_ptr) {
            pthread_mutex_lock(&g_worker_lock);
            g_active_workers--;
            pthread_mutex_unlock(&g_worker_lock);
            close(client_fd);
            continue;
        }
        *fd_ptr = client_fd;

        if (spawn_detached_thread(client_worker_fn, fd_ptr) != 0) {
            free(fd_ptr);
            pthread_mutex_lock(&g_worker_lock);
            g_active_workers--;
            pthread_mutex_unlock(&g_worker_lock);
            close(client_fd);
        }
    }

    pthread_mutex_lock(&g_worker_lock);
    int srv = g_server_fd;
    g_server_fd = -1;
    pthread_mutex_unlock(&g_worker_lock);
    if (srv >= 0) close(srv);

    /* Wait briefly for active workers to finish before process exit */
    for (int i = 0; i < 30; i++) {
        pthread_mutex_lock(&g_worker_lock);
        int active = g_active_workers;
        pthread_mutex_unlock(&g_worker_lock);
        if (active <= 0) break;
        usleep(100000);
    }

    return 0;
}
