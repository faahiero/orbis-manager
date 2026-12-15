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
#define BUF_SIZE    2048
#define MAX_WORKERS 8

static volatile int    g_running = 1;
static int             g_server_fd = -1;
static time_t          g_start_time = 0;
static pthread_mutex_t g_worker_lock = PTHREAD_MUTEX_INITIALIZER;
static int             g_active_workers = 0;

static void handle_api_status(int client_fd) {
    char ip[32];
    sys_get_local_ip(ip, sizeof(ip));
    uint32_t temp = thermal_get_apu_temp();

    const char *fan_mode = NULL;
    uint32_t target = 0, alert = 0, cur = 0;
    thermal_get_state(&fan_mode, &target, &alert, &cur);
    if (temp == 0) temp = cur;

    long uptime = (long)(time(NULL) - g_start_time);
    size_t cap = 65536;
    char *json = malloc(cap);
    if (!json) {
        send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false}");
        return;
    }

    size_t off = 0;
    char active_title[48], esc_title[96];
    int proc_count = 0;
    double used_mem_mb = 0.0;

    appendf(json, cap, &off,
            "{\"console\":\"PS4 Slim\",\"ip\":\"%s\",\"port\":%d,\"temp_c\":%u,\"cpu_pct\":%d,\"uptime_s\":%ld,"
            "\"auto_backup_saves\":%s,"
            "\"fan\":{\"mode\":\"%s\",\"target_temp\":%u,\"alert_temp\":%u},\"temp_history\":",
            ip, ORBIS_HTTP_PORT, temp, sys_get_cpu_pct(), uptime,
            thermal_get_auto_backup() ? "true" : "false", fan_mode, target, alert);
    thermal_append_history_json(json, cap, &off);

    appendf(json, cap, &off, ",\"disks\":");
    sys_append_disks_json(json, cap, &off);

    appendf(json, cap, &off, ",\"processes\":");
    sys_append_processes_json(json, cap, &off, active_title, sizeof(active_title), &proc_count, &used_mem_mb);

    double total_mem_mb = 8192.0;
    double free_mem_mb = total_mem_mb - used_mem_mb;
    if (free_mem_mb < 0.0) free_mem_mb = 0.0;
    double mem_pct = (used_mem_mb / total_mem_mb) * 100.0;
    if (mem_pct > 100.0) mem_pct = 100.0;
    appendf(json, cap, &off,
            ",\"memory\":{\"total_mb\":%.0f,\"used_mb\":%.1f,\"free_mb\":%.1f,\"used_pct\":%.1f}",
            total_mem_mb, used_mem_mb, free_mem_mb, mem_pct);

    appendf(json, cap, &off, ",\"payloads\":");
    payloads_append_json(json, cap, &off);

    appendf(json, cap, &off, ",\"autoload\":");
    autoload_append_json(json, cap, &off);

    appendf(json, cap, &off, ",\"pkg_job\":");
    pkg_mgr_append_job_json(json, cap, &off);

    json_escape(active_title, esc_title, sizeof(esc_title));
    appendf(json, cap, &off, ",\"active_title\":\"%s\",\"process_count\":%d}", esc_title, proc_count);

    send_http_json(client_fd, "200 OK", json);
    free(json);
}

static void handle_api_library(int client_fd) {
    size_t cap = 65536;
    char *json = malloc(cap);
    if (!json) {
        send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false}");
        return;
    }
    size_t off = 0;
    appendf(json, cap, &off, "{\"apps\":");
    sys_append_apps_json(json, cap, &off);
    appendf(json, cap, &off, ",\"media\":");
    sys_append_media_json(json, cap, &off);
    appendf(json, cap, &off, ",\"saves\":");
    sys_append_saves_json(json, cap, &off);
    appendf(json, cap, &off, ",\"logs\":");
    orbis_log_append_json(json, cap, &off);
    appendf(json, cap, &off, "}");
    send_http_json(client_fd, "200 OK", json);
    free(json);
}

static void handle_client(int client_fd) {
    char req[BUF_SIZE];
    ssize_t n = recv(client_fd, req, sizeof(req) - 1, 0);
    if (n <= 0) return;
    req[n] = '\0';

    if (strncmp(req, "POST /api/files/upload", 22) == 0 || strncmp(req, "POST /api/files/save", 20) == 0) {
        int is_save = (strncmp(req, "POST /api/files/save", 20) == 0);
        const char *hdr_end = strstr(req, "\r\n\r\n");
        while (!hdr_end && (size_t)n + 1 < sizeof(req)) {
            ssize_t more = recv(client_fd, req + n, sizeof(req) - 1 - (size_t)n, 0);
            if (more <= 0) break;
            n += more;
            req[n] = '\0';
            hdr_end = strstr(req, "\r\n\r\n");
        }
        if (!hdr_end) {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Cabecalho invalido\"}");
            return;
        }
        const char *body_start = hdr_end + 4;
        size_t hdr_bytes = (size_t)(body_start - req);
        size_t body_avail = ((size_t)n > hdr_bytes) ? ((size_t)n - hdr_bytes) : 0;
        if (is_save) file_mgr_handle_save_text(client_fd, req, body_start, body_avail);
        else file_mgr_handle_upload(client_fd, req, body_start, body_avail);
        return;
    }

    if (strncmp(req, "GET /api/files/download", 23) == 0) { file_mgr_handle_download(client_fd, req); return; }
    if (strncmp(req, "GET /api/files/zip", 18) == 0)      { file_mgr_handle_zip(client_fd, req); return; }
    if (strncmp(req, "POST /api/files/mkdir", 21) == 0)   { file_mgr_handle_mkdir(client_fd, req); return; }
    if (strncmp(req, "POST /api/files/delete", 22) == 0)  { file_mgr_handle_delete(client_fd, req); return; }
    if (strncmp(req, "POST /api/files/rename", 22) == 0)  { file_mgr_handle_rename(client_fd, req); return; }
    if (strncmp(req, "POST /api/files/copy", 20) == 0)    { file_mgr_handle_copy(client_fd, req); return; }
    if (strncmp(req, "GET /api/files", 14) == 0)          { file_mgr_handle_list(client_fd, req); return; }
    if (strncmp(req, "GET /api/cleanup/scan", 21) == 0)   { file_mgr_handle_cleanup_scan(client_fd); return; }

    if (strncmp(req, "GET /api/status ", 16) == 0)         { handle_api_status(client_fd); return; }
    if (strncmp(req, "GET /api/library ", 17) == 0)        { handle_api_library(client_fd); return; }

    if (strncmp(req, "GET /api/pkg/list", 17) == 0) {
        size_t cap = 16384;
        char *json = malloc(cap);
        if (!json) { send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false}"); return; }
        size_t off = 0;
        appendf(json, cap, &off, "{\"ok\":true,\"pkgs\":");
        pkg_mgr_append_json(json, cap, &off);
        appendf(json, cap, &off, ",\"job\":");
        pkg_mgr_append_job_json(json, cap, &off);
        appendf(json, cap, &off, "}");
        send_http_json(client_fd, "200 OK", json);
        free(json);
        return;
    }

    if (strncmp(req, "POST /api/pkg/install", 21) == 0) {
        char path[256] = {0}, post[16] = {0};
        if (extract_query_param(req, "path", path, sizeof(path)) != 0) {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Caminho ausente\"}");
            return;
        }
        extract_query_param(req, "post", post, sizeof(post));
        int rc = pkg_mgr_install_async(path, post);
        if (rc == -2) {
            send_http_json(client_fd, "409 Conflict", "{\"ok\":false,\"error\":\"Ja existe uma instalacao em andamento\"}");
            return;
        }
        if (rc != 0) {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"PKG invalido ou inacessivel\"}");
            return;
        }
        send_http_json(client_fd, "202 Accepted", "{\"ok\":true,\"started\":true}");
        return;
    }

    if (strncmp(req, "POST /api/pkg/post", 18) == 0) {
        char act[16] = {0};
        if (extract_query_param(req, "action", act, sizeof(act)) != 0 || pkg_mgr_set_post_action(act) != 0) {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false}");
            return;
        }
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        return;
    }

    if (strncmp(req, "POST /api/pkg/queue/clear", 25) == 0) {
        pkg_mgr_clear_queue();
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        return;
    }

    if (strncmp(req, "POST /api/pkg/autodelete", 24) == 0) {
        char en[8] = {0};
        extract_query_param(req, "enabled", en, sizeof(en));
        pkg_mgr_set_auto_delete(en[0] == '1');
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        return;
    }

    if (strncmp(req, "GET /api/plugins ", 17) == 0) {
        size_t cap = 8192;
        char *json = malloc(cap);
        if (!json) { send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false}"); return; }
        size_t off = 0;
        appendf(json, cap, &off, "{\"ok\":true,\"plugins\":");
        plugins_append_json(json, cap, &off);
        appendf(json, cap, &off, "}");
        send_http_json(client_fd, "200 OK", json);
        free(json);
        return;
    }

    if (strncmp(req, "POST /api/plugins/toggle", 24) == 0) {
        char name[128] = {0}, en[8] = {0};
        if (extract_query_param(req, "name", name, sizeof(name)) != 0 ||
            extract_query_param(req, "enabled", en, sizeof(en)) != 0 ||
            plugins_set_enabled(name, en[0] == '1') != 0) {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false}");
            return;
        }
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        return;
    }

    if (strncmp(req, "POST /api/saves/autobackup", 26) == 0) {
        char en[8] = {0};
        extract_query_param(req, "enabled", en, sizeof(en));
        thermal_set_auto_backup(en[0] == '1');
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        return;
    }

    if (strncmp(req, "POST /api/usb/eject", 19) == 0) {
        char mp[64] = {0}, err[96] = {0};
        if (extract_query_param(req, "mount", mp, sizeof(mp)) != 0 || sys_eject_usb(mp, err, sizeof(err)) != 0) {
            char esc[192], resp[256];
            json_escape(err[0] ? err : "Parametro invalido", esc, sizeof(esc));
            snprintf(resp, sizeof(resp), "{\"ok\":false,\"error\":\"%s\"}", esc);
            send_http_json(client_fd, "400 Bad Request", resp);
            return;
        }
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        return;
    }

    if (strncmp(req, "GET /api/klog", 13) == 0) {
        size_t cap = 10240;
        char *json = malloc(cap);
        if (!json) { send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false}"); return; }
        size_t off = 0;
        appendf(json, cap, &off, "{\"ok\":true,\"klog\":");
        sys_append_klog_json(json, cap, &off);
        appendf(json, cap, &off, "}");
        send_http_json(client_fd, "200 OK", json);
        free(json);
        return;
    }

    if (strncmp(req, "POST /api/app/launch", 20) == 0) {
        char tid[32] = {0}; int err = 0;
        if (extract_query_param(req, "title_id", tid, sizeof(tid)) != 0 || sys_launch_app(tid, &err) != 0) {
            char resp[96]; snprintf(resp, sizeof(resp), "{\"ok\":false,\"code\":\"0x%08x\"}", (unsigned int)err);
            send_http_json(client_fd, "400 Bad Request", resp);
            return;
        }
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        return;
    }

    if (strncmp(req, "POST /api/app/kill", 18) == 0) {
        char tid[32] = {0}; int err = 0;
        if (extract_query_param(req, "title_id", tid, sizeof(tid)) != 0 || sys_kill_app(tid, &err) != 0) {
            char resp[96]; snprintf(resp, sizeof(resp), "{\"ok\":false,\"code\":\"0x%08x\"}", (unsigned int)err);
            send_http_json(client_fd, "400 Bad Request", resp);
            return;
        }
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        return;
    }

    if (strncmp(req, "GET /api/fan/rules", 18) == 0) {
        char json[4096]; size_t off = 0;
        appendf(json, sizeof(json), &off, "{\"ok\":true,\"rules\":");
        thermal_append_rules_json(json, sizeof(json), &off);
        appendf(json, sizeof(json), &off, "}");
        send_http_json(client_fd, "200 OK", json);
        return;
    }

    if (strncmp(req, "POST /api/fan/rules", 19) == 0) {
        char tid[32] = {0}, mode[16] = {0};
        if (extract_query_param(req, "title_id", tid, sizeof(tid)) != 0 ||
            extract_query_param(req, "mode", mode, sizeof(mode)) != 0 ||
            thermal_save_rule(tid, mode) != 0) {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false}");
            return;
        }
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        return;
    }

    if (strncmp(req, "POST /api/app/uninstall", 23) == 0) {
        char tid[32] = {0};
        int err = 0;
        if (extract_query_param(req, "title_id", tid, sizeof(tid)) != 0 || pkg_mgr_uninstall(tid, &err) != 0) {
            char resp[128];
            snprintf(resp, sizeof(resp), "{\"ok\":false,\"code\":\"0x%08x\"}", (unsigned int)err);
            send_http_json(client_fd, "400 Bad Request", resp);
            return;
        }
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        return;
    }

    if (strncmp(req, "GET /api/app/icon", 17) == 0) { file_mgr_handle_app_icon(client_fd, req); return; }

    if (strncmp(req, "POST /api/fan", 13) == 0 || strncmp(req, "GET /api/fan", 12) == 0) {
        char mode[32] = {0}, target[16] = {0}, alert[16] = {0};
        extract_query_param(req, "mode", mode, sizeof(mode));
        extract_query_param(req, "target", target, sizeof(target));
        extract_query_param(req, "alert", alert, sizeof(alert));
        thermal_set_profile(mode[0] ? mode : NULL, target[0] ? atoi(target) : 0, alert[0] ? atoi(alert) : 0);
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        return;
    }

    if (strncmp(req, "POST /api/payload/run", 21) == 0) {
        char name[128] = {0};
        if (extract_query_param(req, "name", name, sizeof(name)) != 0 || payloads_launch(name) != 0) {
            send_http_json(client_fd, "400 Bad Request", "{\"ok\":false,\"error\":\"Falha ao injetar no elfldr (9021)\"}");
            return;
        }
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        return;
    }

    if (strncmp(req, "POST /api/autoload/save", 23) == 0) {
        char list[1024] = {0};
        extract_query_param(req, "list", list, sizeof(list));
        if (autoload_save_list(list) != 0) {
            send_http_json(client_fd, "500 Internal Server Error", "{\"ok\":false}");
            return;
        }
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        return;
    }

    if (strncmp(req, "POST /api/autoload/run", 22) == 0) {
        int ran = autoload_run_all();
        char resp[64];
        snprintf(resp, sizeof(resp), "{\"ok\":true,\"ran\":%d}", ran);
        send_http_json(client_fd, "200 OK", resp);
        return;
    }

    if (strncmp(req, "POST /api/power", 15) == 0 || strncmp(req, "GET /api/power", 14) == 0) {
        char act[32] = {0};
        extract_query_param(req, "action", act, sizeof(act));
        if (strcmp(act, "buzzer") == 0) {
            orbis_buzzer(2);
            send_http_json(client_fd, "200 OK", "{\"ok\":true}");
            return;
        }
        if (strcmp(act, "reboot") == 0) {
            orbis_notify("Orbis Manager: sincronizando disco e reiniciando...");
            send_http_json(client_fd, "200 OK", "{\"ok\":true}");
            sync();
            sleep(1);
            orbis_reboot();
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
            return;
        }
        send_http_json(client_fd, "400 Bad Request", "{\"ok\":false}");
        return;
    }

    if (strncmp(req, "GET /api/notify", 15) == 0 || strncmp(req, "POST /api/notify", 16) == 0) {
        char msg[256] = {0};
        if (extract_query_param(req, "msg", msg, sizeof(msg)) != 0 || msg[0] == '\0') {
            snprintf(msg, sizeof(msg), "Orbis Manager ativo (PS4 Slim): %u C", thermal_get_apu_temp());
        }
        orbis_notify(msg);
        orbis_log_add("NOTIFY", "%s", msg);
        send_http_json(client_fd, "200 OK", "{\"ok\":true}");
        return;
    }

    if (strncmp(req, "GET /assets/app.js ", 19) == 0 && ASSET_APP_JS_GZ_LEN > 0) {
        send_http_bytes(client_fd, "200 OK", "application/javascript; charset=utf-8",
                        "Content-Encoding: gzip\r\n", ASSET_APP_JS_GZ, ASSET_APP_JS_GZ_LEN);
        return;
    }

    if (strncmp(req, "GET /assets/app.css ", 20) == 0 && ASSET_APP_CSS_GZ_LEN > 0) {
        send_http_bytes(client_fd, "200 OK", "text/css; charset=utf-8",
                        "Content-Encoding: gzip\r\n", ASSET_APP_CSS_GZ, ASSET_APP_CSS_GZ_LEN);
        return;
    }

    if (strncmp(req, "GET / ", 6) == 0) {
        send_http_bytes(client_fd, "200 OK", "text/html; charset=utf-8",
                        "Content-Encoding: gzip\r\n", ASSET_INDEX_HTML_GZ, ASSET_INDEX_HTML_GZ_LEN);
        return;
    }

    send_http_bytes(client_fd, "404 Not Found", "text/plain; charset=utf-8", NULL, "Not Found\n", 10);
}

static void *client_worker_fn(void *arg) {
    int client_fd = *(int *)arg;
    free(arg);

    struct timeval tv;
    tv.tv_sec = 30;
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
    return 0;
}
