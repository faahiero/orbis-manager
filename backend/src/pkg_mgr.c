#include "pkg_mgr.h"
#include "log.h"
#include "orbis_common.h"

#include <sys/stat.h>
#include <dirent.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAX_PKGS      48
#define MAX_PKG_QUEUE 16

static pthread_mutex_t g_pkg_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_job_state[16] = "idle";
static char g_job_path[256] = "";
static char g_job_post[16] = "none";
static int  g_job_code = 0;
static int  g_worker_active = 0;
static int  g_auto_delete = 0;
static char g_pkg_queue[MAX_PKG_QUEUE][256];
static int  g_q_count = 0;

#ifndef HOST_SIM
#include <dlfcn.h>
#define SCE_SYSMODULE_INTERNAL_APPINSTUTIL 0x80000014

static int (*p_sceSysmoduleLoadModuleInternal)(uint32_t id) = NULL;
static int (*p_sceAppInstUtilInitialize)(void) = NULL;
static int (*p_sceAppInstUtilAppInstallPkg)(const char *filePath, void *reserved) = NULL;
static int (*p_sceAppInstUtilAppUnInstall)(const char *titleId) = NULL;

static pthread_mutex_t g_appinst_init_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_appinst_ready = 0;

static int ensure_appinst_init(void) {
    pthread_mutex_lock(&g_appinst_init_lock);
    if (g_appinst_ready) {
        pthread_mutex_unlock(&g_appinst_init_lock);
        return 0;
    }
    void *h_sys = dlopen("/system/common/lib/libSceSysmodule.sprx", RTLD_LAZY);
    if (h_sys) {
        p_sceSysmoduleLoadModuleInternal = dlsym(h_sys, "sceSysmoduleLoadModuleInternal");
        if (p_sceSysmoduleLoadModuleInternal) {
            p_sceSysmoduleLoadModuleInternal(SCE_SYSMODULE_INTERNAL_APPINSTUTIL);
        }
    }
    void *h_app = dlopen("/system/common/lib/libSceAppInstUtil.sprx", RTLD_LAZY);
    if (!h_app) {
        pthread_mutex_unlock(&g_appinst_init_lock);
        return -1;
    }
    p_sceAppInstUtilInitialize = dlsym(h_app, "sceAppInstUtilInitialize");
    p_sceAppInstUtilAppInstallPkg = dlsym(h_app, "sceAppInstUtilAppInstallPkg");
    p_sceAppInstUtilAppUnInstall = dlsym(h_app, "sceAppInstUtilAppUnInstall");
    if (!p_sceAppInstUtilInitialize) {
        pthread_mutex_unlock(&g_appinst_init_lock);
        return -1;
    }
    int rc = p_sceAppInstUtilInitialize();
    if (rc == 0 || (uint32_t)rc == 0x80a30001) {
        g_appinst_ready = 1;
        pthread_mutex_unlock(&g_appinst_init_lock);
        return 0;
    }
    pthread_mutex_unlock(&g_appinst_init_lock);
    return rc;
}
#endif

static int is_pkg_file(const char *name) {
    size_t n = strlen(name);
    if (n < 5) return 0;
    return strcasecmp(name + n - 4, ".pkg") == 0;
}

static void read_pkg_meta(const char *path, char *content_id, size_t cid_len, char *title_id, size_t tid_len) {
    snprintf(content_id, cid_len, "Desconhecido");
    snprintf(title_id, tid_len, "-");

    FILE *fp = fopen(path, "rb");
    if (!fp) return;

    uint8_t hdr[128];
    size_t n = fread(hdr, 1, sizeof(hdr), fp);
    fclose(fp);
    if (n < 0x64) return;
    if (hdr[0] != 0x7F || hdr[1] != 'C' || hdr[2] != 'N' || hdr[3] != 'T') return;

    char cid[37];
    memcpy(cid, hdr + 0x40, 36);
    cid[36] = '\0';
    snprintf(content_id, cid_len, "%s", cid);

    if (strlen(cid) >= 16 && cid[6] == '-') {
        snprintf(title_id, tid_len, "%.9s", cid + 7);
    }
}

static void scan_pkg_dir(const char *dir_path, strbuf_t *sb, int *added) {
    DIR *d = opendir(dir_path);
    if (!d) return;

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && *added < MAX_PKGS) {
        if (ent->d_name[0] == '.' || !is_pkg_file(ent->d_name)) continue;

        char full[512];
        snprintf(full, sizeof(full), "%s/%s", strcmp(dir_path, "/") == 0 ? "" : dir_path, ent->d_name);

        struct stat st;
        if (stat(full, &st) != 0 || S_ISDIR(st.st_mode)) continue;

        char cid[48], tid[16];
        read_pkg_meta(full, cid, sizeof(cid), tid, sizeof(tid));

        char esc_name[128], esc_path[512], esc_cid[64], esc_tid[32];
        json_escape(ent->d_name, esc_name, sizeof(esc_name));
        json_escape(full, esc_path, sizeof(esc_path));
        json_escape(cid, esc_cid, sizeof(esc_cid));
        json_escape(tid, esc_tid, sizeof(esc_tid));

        sb_appendf(sb,
                   "%s{\"name\":\"%s\",\"path\":\"%s\",\"content_id\":\"%s\",\"title_id\":\"%s\",\"size\":%zu}",
                   *added > 0 ? "," : "",
                   esc_name, esc_path, esc_cid, esc_tid, (size_t)st.st_size);
        (*added)++;
    }
    closedir(d);
}

void pkg_mgr_append_json(strbuf_t *sb) {
    sb_appendf(sb, "[");
    int added = 0;
#ifdef HOST_SIM
    scan_pkg_dir(".", sb, &added);
#else
    scan_pkg_dir("/data", sb, &added);
    scan_pkg_dir("/data/pkg", sb, &added);
    scan_pkg_dir("/mnt/usb0", sb, &added);
    scan_pkg_dir("/mnt/usb1", sb, &added);
#endif
    sb_appendf(sb, "]");
}

void pkg_mgr_append_job_json(strbuf_t *sb) {
    pthread_mutex_lock(&g_pkg_lock);
    char esc_p[512];
    json_escape(g_job_path, esc_p, sizeof(esc_p));
    sb_appendf(sb, "{\"state\":\"%s\",\"path\":\"%s\",\"post\":\"%s\",\"auto_delete\":%s,\"code\":\"0x%08x\",\"queue\":[",
               g_job_state, esc_p, g_job_post, g_auto_delete ? "true" : "false", (unsigned int)g_job_code);
    for (int i = 0; i < g_q_count; i++) {
        char esc_q[512];
        json_escape(g_pkg_queue[i], esc_q, sizeof(esc_q));
        sb_appendf(sb, "%s\"%s\"", i > 0 ? "," : "", esc_q);
    }
    sb_appendf(sb, "]}");
    pthread_mutex_unlock(&g_pkg_lock);
}

static void *pkg_install_worker(void *arg) {
    (void)arg;
    while (1) {
        char path[256];
        pthread_mutex_lock(&g_pkg_lock);
        if (g_q_count == 0) {
            g_worker_active = 0;
            int do_buzzer = (strcmp(g_job_state, "done") == 0 && strcmp(g_job_post, "buzzer") == 0);
            pthread_mutex_unlock(&g_pkg_lock);
            if (do_buzzer) {
                orbis_buzzer(2);
            }
            break;
        }
        snprintf(path, sizeof(path), "%s", g_pkg_queue[0]);
        for (int i = 1; i < g_q_count; i++) {
            snprintf(g_pkg_queue[i - 1], sizeof(g_pkg_queue[i - 1]), "%s", g_pkg_queue[i]);
        }
        g_q_count--;
        snprintf(g_job_state, sizeof(g_job_state), "installing");
        snprintf(g_job_path, sizeof(g_job_path), "%s", path);
        g_job_code = 0;
        pthread_mutex_unlock(&g_pkg_lock);

        int rc = 0;
#ifdef HOST_SIM
        sleep(1);
        orbis_log_add("PKG", "Instalacao simulada concluida: %s", path);
        orbis_notify("PKG: instalacao simulada concluida");
#else
        int init_rc = ensure_appinst_init();
        if (init_rc != 0) {
            rc = init_rc;
            orbis_log_add("ERR", "Falha sceAppInstUtilInitialize: 0x%08x", rc);
        } else {
            const char *base = strrchr(path, '/');
            char msg[192];
            snprintf(msg, sizeof(msg), "Instalando PKG:\n%s", base ? base + 1 : path);
            orbis_notify(msg);

            char install_path[512];
            if (strncmp(path, "/data/", 6) == 0) {
                snprintf(install_path, sizeof(install_path), "/user%s", path);
            } else {
                snprintf(install_path, sizeof(install_path), "%s", path);
            }

            rc = p_sceAppInstUtilAppInstallPkg ? p_sceAppInstUtilAppInstallPkg(install_path, NULL) : -1;
            if (rc == 0) {
                orbis_log_add("PKG", "PKG instalado com sucesso: %s", install_path);
                snprintf(msg, sizeof(msg), "PKG instalado:\n%s", base ? base + 1 : install_path);
                orbis_notify(msg);
            } else {
                orbis_log_add("ERR", "Falha ao instalar PKG (%s): 0x%08x", install_path, rc);
            }
        }
#endif
        pthread_mutex_lock(&g_pkg_lock);
        snprintf(g_job_state, sizeof(g_job_state), "%s", rc == 0 ? "done" : "error");
        g_job_code = rc;
        int should_del = (rc == 0 && g_auto_delete);
        pthread_mutex_unlock(&g_pkg_lock);

        if (should_del) {
#ifdef HOST_SIM
            if (strncmp(path, "./", 2) == 0 && unlink(path) == 0) {
                orbis_log_add("PKG", "PKG removido apos instalacao: %s", path);
            }
#else
            if ((strncmp(path, "/data/", 6) == 0 || strncmp(path, "/user/data/", 11) == 0) &&
                unlink(path) == 0) {
                orbis_log_add("PKG", "PKG removido apos instalacao: %s", path);
            }
#endif
        }
    }
    return NULL;
}

void pkg_mgr_set_auto_delete(int enabled) {
    pthread_mutex_lock(&g_pkg_lock);
    g_auto_delete = enabled ? 1 : 0;
    pthread_mutex_unlock(&g_pkg_lock);
    orbis_log_add("PKG", "Auto-remover PKG: %s", enabled ? "ATIVADO" : "DESATIVADO");
}

void pkg_mgr_clear_queue(void) {
    pthread_mutex_lock(&g_pkg_lock);
    g_q_count = 0;
    pthread_mutex_unlock(&g_pkg_lock);
    orbis_log_add("PKG", "Fila de PKG limpa");
}

int pkg_mgr_set_post_action(const char *post_action) {
    if (!post_action) return -1;
    if (strcmp(post_action, "none") != 0 && strcmp(post_action, "buzzer") != 0) {
        return -1;
    }
    pthread_mutex_lock(&g_pkg_lock);
    snprintf(g_job_post, sizeof(g_job_post), "%s", post_action);
    pthread_mutex_unlock(&g_pkg_lock);
    return 0;
}

static int has_dotdot_seg(const char *path) {
    const char *p = path;
    while (*p) {
        if (p[0] == '.' && p[1] == '.' && (p == path || p[-1] == '/') && (p[2] == '/' || p[2] == '\0')) {
            return 1;
        }
        p++;
    }
    return 0;
}

int pkg_mgr_install_async(const char *path, const char *post_action) {
    if (!path || path[0] == '\0' || has_dotdot_seg(path) || !is_pkg_file(path)) return -1;
#ifndef HOST_SIM
    if (path[0] != '/') return -1;
#endif
    if (access(path, R_OK) != 0) return -1;

    pthread_mutex_lock(&g_pkg_lock);
    if (g_q_count >= MAX_PKG_QUEUE) {
        pthread_mutex_unlock(&g_pkg_lock);
        return -2;
    }
    snprintf(g_pkg_queue[g_q_count], sizeof(g_pkg_queue[g_q_count]), "%s", path);
    g_q_count++;
    if (post_action && strcmp(post_action, "buzzer") == 0) {
        snprintf(g_job_post, sizeof(g_job_post), "buzzer");
    } else if (post_action && strcmp(post_action, "none") == 0) {
        snprintf(g_job_post, sizeof(g_job_post), "none");
    }

    int need_start = !g_worker_active;
    if (need_start) g_worker_active = 1;
    pthread_mutex_unlock(&g_pkg_lock);

    if (need_start) {
        pthread_t tid;
        if (pthread_create(&tid, NULL, pkg_install_worker, NULL) != 0) {
            pthread_mutex_lock(&g_pkg_lock);
            g_worker_active = 0;
            snprintf(g_job_state, sizeof(g_job_state), "error");
            pthread_mutex_unlock(&g_pkg_lock);
            return -1;
        }
        pthread_detach(tid);
    } else {
        orbis_log_add("PKG", "PKG adicionado a fila: %s", path);
    }
    return 0;
}

int pkg_mgr_uninstall(const char *title_id, int *err_code) {
    if (err_code) *err_code = 0;
    if (!is_valid_title_id(title_id, 9, 9)) return -1;

#ifdef HOST_SIM
    orbis_log_add("PKG", "Desinstalacao simulada: %s", title_id);
    return 0;
#else
    int init_rc = ensure_appinst_init();
    if (init_rc != 0) {
        if (err_code) *err_code = init_rc;
        return -1;
    }
    int rc = p_sceAppInstUtilAppUnInstall ? p_sceAppInstUtilAppUnInstall(title_id) : -1;
    if (err_code) *err_code = rc;
    if (rc != 0) {
        orbis_log_add("ERR", "Falha ao desinstalar %s: 0x%08x", title_id, rc);
        return -1;
    }
    orbis_log_add("PKG", "App desinstalado: %s", title_id);
    return 0;
#endif
}
