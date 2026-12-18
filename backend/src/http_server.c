#include "http_server.h"
#include "assets.h"
#include "file_mgr.h"
#include "log.h"
#include "orbis_common.h"
#include "payloads.h"
#include "pkg_mgr.h"
#include "system_info.h"
#include "thermal.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define BACKLOG     16
#define BUF_SIZE    8192
#define MAX_WORKERS 8

/* Streaming endpoints get 5min timeout instead of 30s */
#define STREAM_TIMEOUT_SEC  300
#define DEFAULT_TIMEOUT_SEC 30

static volatile int    g_running = 1;
static int             g_server_fd = -1;
static time_t          g_start_time = 0;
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

/* Validate Origin/Referer/Host headers to prevent CSRF and DNS rebinding.
 * Returns 1 if valid, 0 if suspicious. */
static int validate_origin_headers(const char *req, const char *hdr_end) {
    const char *p = req;
    int has_origin = 0, has_referer = 0, has_host = 0;
    char host_val[256] = {0};
    char origin_val[256] = {0};
    char referer_val[512] = {0};

    while (p < hdr_end) {
        const char *eol = strstr(p, "\r\n");
        if (!eol || eol > hdr_end) eol = hdr_end;

        if ((size_t)(eol - p) >= 6 && strncasecmp(p, "Host:", 5) == 0) {
            has_host = 1;
            const char *v = p + 5;
            while (v < eol && (*v == ' ' || *v == '\t')) v++;
            size_t len = (size_t)(eol - v);
            if (len < sizeof(host_val)) {
                memcpy(host_val, v, len);
                host_val[len] = '\0';
            }
        } else if ((size_t)(eol - p) >= 7 && strncasecmp(p, "Origin:", 7) == 0) {
            has_origin = 1;
            const char *v = p + 7;
            while (v < eol && (*v == ' ' || *v == '\t')) v++;
            size_t len = (size_t)(eol - v);
            if (len < sizeof(origin_val)) {
                memcpy(origin_val, v, len);
                origin_val[len] = '\0';
            }
        } else if ((size_t)(eol - p) >= 8 && strncasecmp(p, "Referer:", 8) == 0) {
            has_referer = 1;
            const char *v = p + 8;
            while (v < eol && (*v == ' ' || *v == '\t')) v++;
            size_t len = (size_t)(eol - v);
            if (len < sizeof(referer_val)) {
                memcpy(referer_val, v, len);
                referer_val[len] = '\0';
            }
        }
        p = (eol < hdr_end) ? (eol + 2) : hdr_end;
    }

    /* No Host header is invalid HTTP/1.1 */
    if (!has_host) return 0;

    /* Require either Origin or Referer header for CSRF protection */
    if (!has_origin && !has_referer) return 0;

    /* Extract host:port from Host header */
    char *host_colon = strchr(host_val, ':');
    char req_host[256] = {0};
    if (host_colon) {
        size_t hlen = (size_t)(host_colon - host_val);
        if (hlen < sizeof(req_host)) memcpy(req_host, host_val, hlen);
    } else {
        strncpy(req_host, host_val, sizeof(req_host) - 1);
    }

    /* If Origin present, it must match Host (same-origin) */
    if (has_origin) {
        /* Origin format: http://host:port or https://host:port */
        const char *origin_host = origin_val;
        if (strncmp(origin_val, "http://", 7) == 0) origin_host = origin_val + 7;
        else if (strncmp(origin_val, "https://", 8) == 0) origin_host = origin_val + 8;

        char *origin_colon = strchr(origin_host, ':');
        char origin_host_only[256] = {0};
        if (origin_colon) {
            size_t olen = (size_t)(origin_colon - origin_host);
            if (olen < sizeof(origin_host_only)) memcpy(origin_host_only, origin_host, olen);
        } else {
            strncpy(origin_host_only, origin_host, sizeof(origin_host_only) - 1);
        }

        if (strcmp(origin_host_only, req_host) != 0) return 0;
    }

    /* If Referer present, its host must match Host header */
    if (has_referer) {
        const char *referer_host = referer_val;
        if (strncmp(referer_val, "http://", 7) == 0) referer_host = referer_val + 7;
        else if (strncmp(referer_val, "https://", 8) == 0) referer_host = referer_val + 8;

        const char *path_start = strchr(referer_host, '/');
        char ref_host_only[256] = {0};
        if (path_start) {
            size_t rlen = (size_t)(path_start - referer_host);
            if (rlen < sizeof(ref_host_only)) memcpy(ref_host_only, referer_host, rlen);
        } else {
            strncpy(ref_host_only, referer_host, sizeof(ref_host_only) - 1);
        }

        char *ref_colon = strchr(ref_host_only, ':');
        if (ref_colon) *ref_colon = '\0';

        if (strcmp(ref_host_only, req_host) != 0) return 0;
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

    long uptime = (long)(time(NULL) - g_start_time);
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
    const char *line_end = NULL;
    while (!line_end && (size_t)n + 1 < BUF_SIZE) {
        ssize_t more = recv(client_fd, req + n, BUF_SIZE - 1 - (size_t)n, 0);
        if (more <= 0) break;
        n += more;
        req[n] = '\0';
        line_end = strstr(req, "\r\n");
    }
    if (n <= 0 || !line_end) {
        free(req);
        return;
    }

    const char *hdr_end = strstr(req, "\r\n\r\n");
    if (!hdr_end) {
        free(req);
        return;
    }

    /* Validate Origin/Referer/Host for state-changing POST endpoints */
    if (req[0] == 'P' && req[1] == 'O' && req[2] == 'S' && req[3] == 'T') {
        if (!validate_origin_headers(req, hdr_end)) {
            send_http_json(client_fd, "403 Forbidden", "{\"ok\":false,\"error\":\"Origem invalida\"}");
            free(req);
            return;
        }
    }

    if (route_is(req, "POST", "/api/files/upload") || route_is(req, "POST", "/api/files/save")) {
        int is_save = route_is(req, "POST", "/api/files/save");
        const char *hdr_end = strstr(req, "\r\n\r\n");
        while (!hdr_end && (size_t)n + 1 < BUF_SIZE) {
            ssize_t more = recv(client_fd, req + n, BUF_SIZE - 1 - (size_t)n, 0);
            if (more <= 0) break;
            n += more;
            req[n] = '\0';
            hdr_end = strstr(req, "\r\n\r\n");
        }
        if (!hdr_end) {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Cabecalho invalido\"}");
            free(req);
            return;
        }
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
        const char *body_start = strstr(req, "\r\n\r\n");
        if (body_start) body_start += 4;
        else body_start = req + strlen(req);
        if (route_is(req, "POST", "/api/files/mkdir"))
            file_mgr_handle_mkdir(client_fd, req, body_start);
        else if (route_is(req, "POST", "/api/files/delete"))
            file_mgr_handle_delete(client_fd, req, body_start);
        else if (route_is(req, "POST", "/api/files/rename"))
            file_mgr_handle_rename(client_fd, req, body_start);
        else
            file_mgr_handle_copy(client_fd, req, body_start);
        free(req);
        return;
    }
    if (route_is(req, "GET",  "/api/files"))          { file_mgr_handle_list(client_fd, req); free(req); return; }
    if (route_is(req, "GET",  "/api/cleanup/scan"))   { file_mgr_handle_cleanup_scan(client_fd); free(req); return; }

    if (route_is(req, "GET", "/api/status"))          { handle_api_status(client_fd); free(req); return; }
    if (route_is(req, "GET", "/api/library"))         { handle_api_library(client_fd); free(req); return; }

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
        char path[256] = {0}, post[16] = {0};
        const char *hdr_end = strstr(req, "\r\n\r\n");
        const char *body_start = hdr_end ? hdr_end + 4 : "";
        extract_form_param(body_start, "path", path, sizeof(path));
        if (path[0] == '\0') {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Caminho ausente\"}");
            free(req);
            return;
        }
        extract_form_param(body_start, "post", post, sizeof(post));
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
        char act[16] = {0};
        const char *hdr_end = strstr(req, "\r\n\r\n");
        const char *body_start = hdr_end ? hdr_end + 4 : "";
        extract_form_param(body_start, "action", act, sizeof(act));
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
        char en[8] = {0};
        const char *hdr_end = strstr(req, "\r\n\r\n");
        const char *body_start = hdr_end ? hdr_end + 4 : "";
        extract_form_param(body_start, "enabled", en, sizeof(en));
        pkg_mgr_set_auto_delete(en[0] == '1');
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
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
        char name[128] = {0}, en[8] = {0};
        const char *hdr_end = strstr(req, "\r\n\r\n");
        const char *body_start = hdr_end ? hdr_end + 4 : "";
        extract_form_param(body_start, "name", name, sizeof(name));
        extract_form_param(body_start, "enabled", en, sizeof(en));
        if (name[0] == '\0' || plugins_set_enabled(name, en[0] == '1') != 0) {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false}");
            free(req);
            return;
        }
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        free(req);
        return;
    }

    if (route_is(req, "POST", "/api/saves/autobackup")) {
        char en[8] = {0};
        const char *hdr_end = strstr(req, "\r\n\r\n");
        const char *body_start = hdr_end ? hdr_end + 4 : "";
        extract_form_param(body_start, "enabled", en, sizeof(en));
        thermal_set_auto_backup(en[0] == '1');
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        free(req);
        return;
    }

    if (route_is(req, "POST", "/api/usb/eject")) {
        char mp[64] = {0}, err[96] = {0};
        const char *hdr_end = strstr(req, "\r\n\r\n");
        const char *body_start = hdr_end ? hdr_end + 4 : "";
        if (extract_form_param(body_start, "mount", mp, sizeof(mp)) != 0 || sys_eject_usb(mp, err, sizeof(err)) != 0) {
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
        char tid[32] = {0};
        int err = 0;
        const char *hdr_end = strstr(req, "\r\n\r\n");
        const char *body_start = hdr_end ? hdr_end + 4 : "";
        extract_form_param(body_start, "title_id", tid, sizeof(tid));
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
        char tid[32] = {0};
        int err = 0;
        const char *hdr_end = strstr(req, "\r\n\r\n");
        const char *body_start = hdr_end ? hdr_end + 4 : "";
        extract_form_param(body_start, "title_id", tid, sizeof(tid));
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
        char tid[32] = {0}, mode[16] = {0};
        const char *hdr_end = strstr(req, "\r\n\r\n");
        const char *body_start = hdr_end ? hdr_end + 4 : "";
        extract_form_param(body_start, "title_id", tid, sizeof(tid));
        extract_form_param(body_start, "mode", mode, sizeof(mode));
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
        char tid[32] = {0};
        int err = 0;
        const char *hdr_end = strstr(req, "\r\n\r\n");
        const char *body_start = hdr_end ? hdr_end + 4 : "";
        extract_form_param(body_start, "title_id", tid, sizeof(tid));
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
        char mode[32] = {0}, target[16] = {0}, alert[16] = {0};
        const char *hdr_end = strstr(req, "\r\n\r\n");
        const char *body_start = hdr_end ? hdr_end + 4 : "";
        extract_form_param(body_start, "mode", mode, sizeof(mode));
        extract_form_param(body_start, "target", target, sizeof(target));
        extract_form_param(body_start, "alert", alert, sizeof(alert));
        thermal_set_profile(mode[0] ? mode : NULL, target[0] ? atoi(target) : 0, alert[0] ? atoi(alert) : 0);
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        free(req);
        return;
    }

    if (route_is(req, "POST", "/api/payload/run")) {
        char name[128] = {0};
        const char *hdr_end = strstr(req, "\r\n\r\n");
        const char *body_start = hdr_end ? hdr_end + 4 : "";
        extract_form_param(body_start, "name", name, sizeof(name));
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
        char list[1536] = {0};
        const char *hdr_end = strstr(req, "\r\n\r\n");
        const char *body_start = hdr_end ? hdr_end + 4 : "";
        extract_form_param(body_start, "list", list, sizeof(list));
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
        char act[32] = {0};
        const char *hdr_end = strstr(req, "\r\n\r\n");
        const char *body_start = hdr_end ? hdr_end + 4 : "";
        extract_form_param(body_start, "action", act, sizeof(act));
        if (strcmp(act, "buzzer") == 0) {
            orbis_buzzer(2);
            send_http_json(client_fd, "200 OK", "{\"ok\":true}");
            free(req);
            return;
        }
        if (strcmp(act, "reboot") == 0) {
            orbis_notify("Orbis Manager: sincronizando disco e reiniciando...");
            send_http_json(client_fd, "200 OK", "{\"ok\":true}");
            sync();
            sleep(1);
            orbis_reboot();
            free(req);
            return;
        }
        if (strcmp(act, "exit") == 0) {
            orbis_notify("Orbis Manager encerrado.");
            send_http_json(client_fd, "200 OK", "{\"ok\":true}");
            pthread_mutex_lock(&g_worker_lock);
            g_running = 0;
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
        char msg[256] = {0};
        const char *hdr_end = strstr(req, "\r\n\r\n");
        const char *body_start = hdr_end ? hdr_end + 4 : "";
        extract_form_param(body_start, "msg", msg, sizeof(msg));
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
        const char *path_end = strchr(path_start, ' ');
        if (!path_end) path_end = strchr(path_start, '?');
        if (!path_end) path_end = path_start + strlen(path_start);
        size_t path_len = path_end - path_start;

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
    g_start_time = time(NULL);

    g_server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (g_server_fd < 0) {
        orbis_notify("Orbis Manager: erro no socket");
        return 1;
    }

    int opt = 1;
    setsockopt(g_server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(ORBIS_HTTP_PORT);

    if (bind(g_server_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("[OrbisMgr] bind(7070)");
        orbis_notify("Orbis Manager: porta 7070 ocupada");
        close(g_server_fd);
        return 1;
    }

    if (listen(g_server_fd, BACKLOG) < 0) {
        perror("[OrbisMgr] listen(7070)");
        orbis_notify("Orbis Manager: erro no listen()");
        close(g_server_fd);
        return 1;
    }
    printf("[OrbisMgr] listening on :%d\n", ORBIS_HTTP_PORT); fflush(stdout);

    char ip[32];
    sys_get_local_ip(ip, sizeof(ip));
    orbis_log_add("BOOT", "Orbis Manager (PS4 Slim) iniciado em http://%s:%d", ip, ORBIS_HTTP_PORT);

    char msg[256];
    snprintf(msg, sizeof(msg), "Orbis Manager ativo!\nhttp://%s:%d\nPS4 Slim | APU: %u C",
             ip, ORBIS_HTTP_PORT, thermal_get_apu_temp());
    orbis_notify(msg);

    autoload_start_on_boot();

    while (g_running) {
        int client_fd = accept(g_server_fd, NULL, NULL);
        if (client_fd < 0) continue;

        pthread_mutex_lock(&g_worker_lock);
        if (g_active_workers >= MAX_WORKERS) {
            pthread_mutex_unlock(&g_worker_lock);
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

        pthread_t tid;
        if (pthread_create(&tid, NULL, client_worker_fn, fd_ptr) == 0) {
            pthread_detach(tid);
        } else {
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
