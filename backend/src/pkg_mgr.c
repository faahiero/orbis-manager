#include "pkg_mgr.h"
#include "autosync.h"
#include "log.h"
#include "orbis_common.h"

#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define MAX_PKGS       96
#define MAX_PKG_QUEUE  16
#define PKG_PATH_CAP   512
#define THREAD_STACK_SZ (512 * 1024)
#define PC_DEFAULT_PORT 8000
#define PC_LIST_TIMEOUT_SEC 4
#define PC_DL_TIMEOUT_SEC   300
#define PC_STREAM_CHUNK     (128 * 1024)
#define PC_LIST_MAX_BODY    (256 * 1024)

typedef struct {
    char host[64];
    int  port;
    char name[256];
    char post[16];
    int  auto_install;
} PcPullTask;

static pthread_mutex_t g_pkg_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_job_state[16] = "idle";
static char g_job_path[PKG_PATH_CAP] = "";
static char g_job_post[16] = "none";
static int  g_job_code = 0;
static uint64_t g_job_done = 0;
static uint64_t g_job_total = 0;
static int  g_worker_active = 0;
static int  g_auto_delete = 0;
static char g_pkg_queue[MAX_PKG_QUEUE][PKG_PATH_CAP];
static int  g_q_count = 0;

/* PC pull-install state & queue (guarded by g_pkg_lock) */
static int      g_pc_pull_active = 0;
static char     g_pc_pull_state[16] = "idle";
static char     g_pc_pull_name[256] = "";
static uint64_t g_pc_pull_done = 0;
static uint64_t g_pc_pull_total = 0;
static int      g_pc_pull_auto_install = 1;
static char     g_pc_pull_error[192] = "";
static PcPullTask g_pc_queue[MAX_PKG_QUEUE];
static int      g_pc_q_count = 0;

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

#ifndef HOST_SIM
#define SCE_SYSMODULE_INTERNAL_APPINSTUTIL 0x80000014
#define BGFT_HEAP_SIZE (1024u * 1024u)
#define BGFT_OPT_INVISIBLE 0x2
#define BGFT_OPT_DISABLE_CDN_QUERY_PARAM 0x10000

extern int32_t sceSysmoduleLoadModuleInternal(uint32_t id);
extern int32_t sceAppInstUtilInitialize(void);
extern int32_t sceAppInstUtilAppInstallPkg(const char *filePath, void *reserved);
extern int32_t sceAppInstUtilAppUnInstall(const char *titleId);
extern int32_t sceKernelLoadStartModule(const char *path, size_t args, const void *argp,
                                        uint32_t flags, const void *opt, int32_t *res);
extern int32_t sceKernelDlsym(int32_t handle, const char *sym, void **addr);

typedef struct {
    void  *heap;
    size_t heapSize;
} BgftInitParams;

typedef struct {
    int32_t     userId;
    int32_t     entitlementType;
    const char *id;
    const char *contentUrl;
    const char *contentExUrl;
    const char *contentName;
    const char *iconPath;
    const char *skuId;
    int32_t     option;
    const char *playgoScenarioId;
    const char *releaseDate;
    const char *packageType;
    const char *packageSubType;
    uint64_t    packageSize;
} BgftDownloadParam;

typedef struct {
    BgftDownloadParam params;
    uint32_t          slot;
} BgftDownloadParamEx;

typedef struct {
    uint32_t bits;
    int32_t  errorResult;
    uint64_t length;
    uint64_t transferred;
    uint64_t lengthTotal;
    uint64_t transferredTotal;
    uint32_t numIndex;
    uint32_t numTotal;
    uint32_t restSec;
    uint32_t restSecTotal;
    int32_t  preparingPercent;
    int32_t  localCopyPercent;
    uint8_t  pad[64];
} BgftTaskProgress;

typedef int32_t (*fn_bgft_init_t)(BgftInitParams *);
typedef int32_t (*fn_bgft_term_t)(void);
typedef int32_t (*fn_bgft_reg_ex_t)(BgftDownloadParamEx *, int32_t *);
typedef int32_t (*fn_bgft_start_t)(int32_t);
typedef int32_t (*fn_bgft_prog_t)(int32_t, BgftTaskProgress *);

static pthread_mutex_t g_appinst_init_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_appinst_ready = 0;
static int32_t g_bgft_mod = -1;
static int g_bgft_ready = 0;
static BgftInitParams g_bgft_params;
static fn_bgft_init_t   g_bgft_init = NULL;
static fn_bgft_term_t   g_bgft_term = NULL;
static fn_bgft_reg_ex_t g_bgft_reg_ex = NULL;
static fn_bgft_start_t  g_bgft_start = NULL;
static fn_bgft_prog_t   g_bgft_prog = NULL;

static int ensure_appinst_init(void) {
    pthread_mutex_lock(&g_appinst_init_lock);
    if (g_appinst_ready) {
        pthread_mutex_unlock(&g_appinst_init_lock);
        return 0;
    }
    int srec = sceSysmoduleLoadModuleInternal(SCE_SYSMODULE_INTERNAL_APPINSTUTIL);
    orbis_log_add("PKG", "sceSysmoduleLoadModuleInternal(APPINSTUTIL) = 0x%08x", (unsigned int)srec);
    int rc = sceAppInstUtilInitialize();
    if (rc == 0 || (uint32_t)rc == 0x80a30001) {
        g_appinst_ready = 1;
        pthread_mutex_unlock(&g_appinst_init_lock);
        return 0;
    }
    pthread_mutex_unlock(&g_appinst_init_lock);
    return rc;
}

static int ensure_bgft_init(void) {
    pthread_mutex_lock(&g_appinst_init_lock);
    if (g_bgft_ready) {
        pthread_mutex_unlock(&g_appinst_init_lock);
        return 0;
    }
    if (g_bgft_mod < 0) {
        int32_t mod_res = 0;
        g_bgft_mod = sceKernelLoadStartModule("/system/common/lib/libSceBgft.sprx",
                                              0, NULL, 0, NULL, &mod_res);
        if (g_bgft_mod < 0) {
            orbis_log_add("ERR", "Falha ao carregar libSceBgft.sprx: 0x%08x", (unsigned int)g_bgft_mod);
            pthread_mutex_unlock(&g_appinst_init_lock);
            return g_bgft_mod;
        }
        (void)sceKernelDlsym(g_bgft_mod, "sceBgftServiceInit", (void **)&g_bgft_init);
        if (!g_bgft_init) (void)sceKernelDlsym(g_bgft_mod, "sceBgftServiceIntInit", (void **)&g_bgft_init);
        (void)sceKernelDlsym(g_bgft_mod, "sceBgftServiceTerm", (void **)&g_bgft_term);
        if (!g_bgft_term) (void)sceKernelDlsym(g_bgft_mod, "sceBgftServiceIntTerm", (void **)&g_bgft_term);
        (void)sceKernelDlsym(g_bgft_mod, "sceBgftServiceIntDownloadRegisterTaskByStorageEx", (void **)&g_bgft_reg_ex);
        (void)sceKernelDlsym(g_bgft_mod, "sceBgftServiceDownloadStartTask", (void **)&g_bgft_start);
        if (!g_bgft_start) (void)sceKernelDlsym(g_bgft_mod, "sceBgftServiceIntDownloadStartTask", (void **)&g_bgft_start);
        (void)sceKernelDlsym(g_bgft_mod, "sceBgftServiceDownloadGetProgress", (void **)&g_bgft_prog);
        if (!g_bgft_prog) (void)sceKernelDlsym(g_bgft_mod, "sceBgftServiceIntDownloadGetProgress", (void **)&g_bgft_prog);
    }

    if (!g_bgft_init || !g_bgft_reg_ex || !g_bgft_start || !g_bgft_prog) {
        orbis_log_add("ERR", "Simbolos ausentes em libSceBgft.sprx");
        pthread_mutex_unlock(&g_appinst_init_lock);
        return -1;
    }

    if (!g_bgft_params.heap) {
        g_bgft_params.heapSize = BGFT_HEAP_SIZE;
        g_bgft_params.heap = calloc(1, BGFT_HEAP_SIZE);
        if (!g_bgft_params.heap) {
            pthread_mutex_unlock(&g_appinst_init_lock);
            return -1;
        }
    }

    int rc = g_bgft_init(&g_bgft_params);
    if (rc != 0 && (uint32_t)rc != 0x80990001) {
        orbis_log_add("ERR", "sceBgftServiceInit falhou: 0x%08x", (unsigned int)rc);
        pthread_mutex_unlock(&g_appinst_init_lock);
        return rc;
    }

    g_bgft_ready = 1;
    pthread_mutex_unlock(&g_appinst_init_lock);
    return 0;
}

static int install_pkg_bgft(const char *install_path, const char *display_name) {
    int bgft_rc = ensure_bgft_init();
    if (bgft_rc != 0) return bgft_rc;

    BgftDownloadParamEx dp;
    memset(&dp, 0, sizeof(dp));
    dp.params.entitlementType = 5;
    dp.params.id = "";
    dp.params.contentUrl = install_path;
    dp.params.contentName = (display_name && display_name[0]) ? display_name : install_path;
    dp.params.iconPath = "/update/fakepic.png";
    dp.params.playgoScenarioId = "0";
    dp.params.option = BGFT_OPT_DISABLE_CDN_QUERY_PARAM;
    dp.slot = 0;

    int32_t task_id = -1;
    int rc = g_bgft_reg_ex(&dp, &task_id);
    if (rc != 0) {
        orbis_log_add("ERR", "BGFT register falhou (%s): 0x%08x", install_path, (unsigned int)rc);
        return rc;
    }

    rc = g_bgft_start(task_id);
    if (rc != 0) {
        orbis_log_add("ERR", "BGFT start falhou (task=0x%x): 0x%08x", (unsigned int)task_id, (unsigned int)rc);
        return rc;
    }

    orbis_log_add("PKG", "BGFT iniciado (task=0x%x): %s", (unsigned int)task_id, install_path);

    /* Wait for native background installer to finish before returning/auto-deleting */
    int idle_ticks = 0;
    uint64_t last_xfer = 0;
    for (int i = 0; i < 36000; i++) { /* up to 1 hour @ 100ms */
        BgftTaskProgress prog;
        memset(&prog, 0, sizeof(prog));
        int prc = g_bgft_prog(task_id, &prog);
        if (prc != 0) {
            orbis_log_add("ERR", "BGFT GetProgress falhou: 0x%08x", (unsigned int)prc);
            return prc;
        }
        if (prog.errorResult != 0) {
            orbis_log_add("ERR", "BGFT instalacao erro: 0x%08x", (unsigned int)prog.errorResult);
            return prog.errorResult;
        }
        if (prog.length > 0) {
            pthread_mutex_lock(&g_pkg_lock);
            g_job_done = prog.transferred;
            g_job_total = prog.length;
            pthread_mutex_unlock(&g_pkg_lock);
        }
        if (prog.length > 0 && prog.transferred >= prog.length) {
            return 0;
        }
        if (prog.transferred != last_xfer) {
            last_xfer = prog.transferred;
            idle_ticks = 0;
        } else if (prog.length > 0) {
            idle_ticks++;
            if (idle_ticks > 1200) { /* 120s stalled */
                orbis_log_add("ERR", "BGFT timeout sem progresso (%llu/%llu)",
                              (unsigned long long)prog.transferred,
                              (unsigned long long)prog.length);
                return -1;
            }
        }
        usleep(100000);
    }
    return -1;
}
#else
static int get_sim_root(char *out, size_t out_len) {
    const char *env_root = getenv("ORBIS_ROOT");
    if (env_root && env_root[0] != '\0') {
        char tmp[PATH_MAX];
        if (realpath(env_root, tmp) != NULL && strlen(tmp) < out_len) {
            snprintf(out, out_len, "%s", tmp);
            return 0;
        }
        return -1;
    }
    char tmp[PATH_MAX];
    if (!getcwd(tmp, sizeof(tmp)) || strlen(tmp) >= out_len) return -1;
    snprintf(out, out_len, "%s", tmp);
    return 0;
}

static int is_under_sim_root(const char *resolved) {
    char root[PATH_MAX];
    if (get_sim_root(root, sizeof(root)) != 0) return 0;
    size_t rlen = strlen(root);
    if (rlen == 0) return 0;
    if (strncmp(resolved, root, rlen) != 0) return 0;
    return resolved[rlen] == '/' && resolved[rlen + 1] != '\0';
}
#endif

static int is_allowed_pkg_resolved(const char *resolved) {
#ifdef HOST_SIM
    return is_under_sim_root(resolved);
#else
    if (strncmp(resolved, "/data/", 6) == 0 && resolved[6] != '\0') return 1;
    if (strncmp(resolved, "/user/data/", 11) == 0 && resolved[11] != '\0') return 1;
    if (strncmp(resolved, "/mnt/usb", 8) == 0 &&
        resolved[8] >= '0' && resolved[8] <= '7' &&
        resolved[9] == '/' && resolved[10] != '\0') {
        return 1;
    }
    return 0;
#endif
}

static int is_pkg_file(const char *name) {
    size_t n = strlen(name);
    if (n >= 5 && strcasecmp(name + n - 4, ".pkg") == 0) return 1;
    if (n >= 6 && strcasecmp(name + n - 5, ".fpkg") == 0) return 1;
    return 0;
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

static void scan_pkg_dir(const char *dir_path, strbuf_t *sb, int *added, int max_depth) {
    if (max_depth < 0 || *added >= MAX_PKGS) return;
    DIR *d = opendir(dir_path);
    if (!d) return;

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && *added < MAX_PKGS) {
        if (ent->d_name[0] == '.') continue;

        char full[PKG_PATH_CAP];
        int n = snprintf(full, sizeof(full), "%s/%s",
                         strcmp(dir_path, "/") == 0 ? "" : dir_path, ent->d_name);
        if (n < 0 || (size_t)n >= sizeof(full)) continue;

        struct stat st;
        if (lstat(full, &st) != 0 || S_ISLNK(st.st_mode)) continue;

        if (S_ISDIR(st.st_mode)) {
            if (max_depth > 0) {
                scan_pkg_dir(full, sb, added, max_depth - 1);
            }
            continue;
        }
        if (!S_ISREG(st.st_mode) || !is_pkg_file(ent->d_name)) continue;

        char cid[48], tid[16];
        read_pkg_meta(full, cid, sizeof(cid), tid, sizeof(tid));

        char esc_name[256], esc_path[1024], esc_cid[64], esc_tid[32];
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
    scan_pkg_dir(".", sb, &added, 2);
#else
    scan_pkg_dir("/data", sb, &added, 0);
    scan_pkg_dir("/data/pkg", sb, &added, 2);
    for (int i = 0; i <= 7 && added < MAX_PKGS; i++) {
        char usb_dir[16];
        snprintf(usb_dir, sizeof(usb_dir), "/mnt/usb%d", i);
        scan_pkg_dir(usb_dir, sb, &added, 1);
    }
#endif
    sb_appendf(sb, "]");
}

void pkg_mgr_append_job_json(strbuf_t *sb) {
    pthread_mutex_lock(&g_pkg_lock);
    char esc_p[512], esc_pc_name[512], esc_pc_err[384];
    json_escape(g_job_path, esc_p, sizeof(esc_p));
    json_escape(g_pc_pull_name, esc_pc_name, sizeof(esc_pc_name));
    json_escape(g_pc_pull_error, esc_pc_err, sizeof(esc_pc_err));
    int pct = 0;
    if (g_pc_pull_total > 0) {
        pct = (int)((g_pc_pull_done * 100ULL) / g_pc_pull_total);
        if (pct > 100) pct = 100;
    }
    int job_pct = 0;
    if (g_job_total > 0) {
        job_pct = (int)((g_job_done * 100ULL) / g_job_total);
        if (job_pct > 100) job_pct = 100;
    }
    sb_appendf(sb,
               "{\"state\":\"%s\",\"path\":\"%s\",\"post\":\"%s\",\"auto_delete\":%s,\"code\":\"0x%08x\","
               "\"downloaded\":%llu,\"total\":%llu,\"percent\":%d,\"queue\":[",
               g_job_state, esc_p, g_job_post, g_auto_delete ? "true" : "false", (unsigned int)g_job_code,
               (unsigned long long)g_job_done, (unsigned long long)g_job_total, job_pct);
    for (int i = 0; i < g_q_count; i++) {
        char esc_q[512];
        json_escape(g_pkg_queue[i], esc_q, sizeof(esc_q));
        sb_appendf(sb, "%s\"%s\"", i > 0 ? "," : "", esc_q);
    }
    sb_appendf(sb,
               "],\"pc_pull\":{\"state\":\"%s\",\"name\":\"%s\",\"downloaded\":%llu,\"total\":%llu,"
               "\"percent\":%d,\"auto_install\":%s,\"error\":\"%s\",\"queue\":[",
               g_pc_pull_state, esc_pc_name,
               (unsigned long long)g_pc_pull_done,
               (unsigned long long)g_pc_pull_total,
               pct, g_pc_pull_auto_install ? "true" : "false", esc_pc_err);
    for (int i = 0; i < g_pc_q_count; i++) {
        char esc_pq[512];
        json_escape(g_pc_queue[i].name, esc_pq, sizeof(esc_pq));
        sb_appendf(sb, "%s{\"name\":\"%s\",\"auto_install\":%s}",
                   i > 0 ? "," : "", esc_pq, g_pc_queue[i].auto_install ? "true" : "false");
    }
    sb_appendf(sb, "]}}");
    pthread_mutex_unlock(&g_pkg_lock);
}

static void *pkg_install_worker(void *arg) {
    (void)arg;
    while (1) {
        char path[PKG_PATH_CAP];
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
        g_job_done = 0;
        g_job_total = 0;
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

            char install_path[PKG_PATH_CAP + 16];
            if (strncmp(path, "/data/", 6) == 0) {
                snprintf(install_path, sizeof(install_path), "/user%s", path);
            } else {
                snprintf(install_path, sizeof(install_path), "%s", path);
            }

            rc = install_pkg_bgft(install_path, base ? base + 1 : install_path);
            if (rc == 0) {
                orbis_log_add("PKG", "PKG instalado com sucesso (BGFT): %s", install_path);
                snprintf(msg, sizeof(msg), "PKG instalado:\n%s", base ? base + 1 : install_path);
                orbis_notify(msg);
            } else {
                orbis_log_add("ERR", "Falha ao instalar PKG (%s): 0x%08x", install_path, (unsigned int)rc);
            }
        }
#endif
        pthread_mutex_lock(&g_pkg_lock);
        snprintf(g_job_state, sizeof(g_job_state), "%s", rc == 0 ? "done" : "error");
        g_job_code = rc;
        if (rc == 0 && g_job_total > 0) g_job_done = g_job_total;
        int should_del = (rc == 0 && g_auto_delete);
        pthread_mutex_unlock(&g_pkg_lock);

        if (should_del) {
#ifdef HOST_SIM
            if (is_under_sim_root(path) && unlink(path) == 0) {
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
    if (!g_worker_active) {
        snprintf(g_job_state, sizeof(g_job_state), "idle");
        g_job_path[0] = '\0';
        g_job_code = 0;
        g_job_done = 0;
        g_job_total = 0;
    }
    pthread_mutex_unlock(&g_pkg_lock);
    orbis_log_add("PKG", "Fila/status de PKG limpo");
}

void pkg_mgr_pc_clear_queue(void) {
    pthread_mutex_lock(&g_pkg_lock);
    g_pc_q_count = 0;
    if (!g_pc_pull_active) {
        snprintf(g_pc_pull_state, sizeof(g_pc_pull_state), "idle");
        g_pc_pull_name[0] = '\0';
        g_pc_pull_done = 0;
        g_pc_pull_total = 0;
        g_pc_pull_error[0] = '\0';
    }
    pthread_mutex_unlock(&g_pkg_lock);
    orbis_log_add("PKG", "Fila/status de copia do PC limpo");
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
    char resolved[PATH_MAX];
#ifdef HOST_SIM
    const char *env_root = getenv("ORBIS_ROOT");
    if (env_root && env_root[0] != '\0' && path[0] == '/') {
        char candidate[PATH_MAX];
        if (realpath(path, resolved) == NULL) {
            int n = snprintf(candidate, sizeof(candidate), "%s%s", env_root, path);
            if (n < 0 || (size_t)n >= sizeof(candidate) || realpath(candidate, resolved) == NULL) {
                return -1;
            }
        }
    } else if (realpath(path, resolved) == NULL) {
        return -1;
    }
#else
    if (realpath(path, resolved) == NULL) return -1;
#endif
    if (!is_allowed_pkg_resolved(resolved) || !is_pkg_file(resolved)) return -1;
    if (strlen(resolved) >= PKG_PATH_CAP) return -1;

    struct stat st;
    if (stat(resolved, &st) != 0 || !S_ISREG(st.st_mode)) return -1;
    if (access(resolved, R_OK) != 0) return -1;

    pthread_mutex_lock(&g_pkg_lock);
    if (g_q_count >= MAX_PKG_QUEUE) {
        pthread_mutex_unlock(&g_pkg_lock);
        return -2;
    }
    snprintf(g_pkg_queue[g_q_count], sizeof(g_pkg_queue[g_q_count]), "%s", resolved);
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
        if (spawn_detached_thread(pkg_install_worker, NULL) != 0) {
            pthread_mutex_lock(&g_pkg_lock);
            g_worker_active = 0;
            snprintf(g_job_state, sizeof(g_job_state), "error");
            pthread_mutex_unlock(&g_pkg_lock);
            return -1;
        }
    } else {
        orbis_log_add("PKG", "PKG adicionado a fila: %s", resolved);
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
    int rc = sceAppInstUtilAppUnInstall(title_id);
    if (err_code) *err_code = rc;
    if (rc != 0) {
        orbis_log_add("ERR", "Falha ao desinstalar %s: 0x%08x", title_id, rc);
        return -1;
    }
    orbis_log_add("PKG", "App desinstalado: %s", title_id);
    return 0;
#endif
}

/* ======================================================================
 * SuperPSX PC library integration (list + HTTP pull-install)
 * ====================================================================== */

static int is_valid_pc_host(const char *host) {
    if (!host || host[0] == '\0' || host[0] == '-') return 0;
    size_t len = strlen(host);
    if (len >= 64) return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)host[i];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '.' || c == '-';
        if (!ok) return 0;
    }
    return 1;
}

static int is_valid_pc_filename(const char *name) {
    if (!name || name[0] == '\0') return 0;
    size_t len = strlen(name);
    if (len > 200 || !is_pkg_file(name)) return 0;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x20 || c == '/' || c == '\\') return 0;
    }
    return 1;
}

static int resolve_pc_target(const char *host_in, int port_in, char *host_out, size_t host_len, int *port_out) {
    if (!host_out || host_len == 0 || !port_out) return -1;
    if (host_in && host_in[0] != '\0') {
        if (!is_valid_pc_host(host_in) || strlen(host_in) >= host_len) return -1;
        snprintf(host_out, host_len, "%s", host_in);
    } else if (autosync_get_server_ip(host_out, host_len) != 0 || !is_valid_pc_host(host_out)) {
        return -1;
    }
    int p = (port_in > 0 && port_in <= 65535) ? port_in : PC_DEFAULT_PORT;
    *port_out = p;
    return 0;
}

static int url_encode_query_val(const char *src, char *dst, size_t dst_len) {
    static const char hex[] = "0123456789ABCDEF";
    size_t j = 0;
    for (size_t i = 0; src[i] != '\0'; i++) {
        unsigned char c = (unsigned char)src[i];
        int unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                         (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
        if (unreserved) {
            if (j + 1 >= dst_len) return -1;
            dst[j++] = (char)c;
        } else {
            if (j + 3 >= dst_len) return -1;
            dst[j++] = '%';
            dst[j++] = hex[(c >> 4) & 0xF];
            dst[j++] = hex[c & 0xF];
        }
    }
    dst[j] = '\0';
    return 0;
}

static int pc_tcp_connect(const char *host, int port, int timeout_sec) {
    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%d", port);

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    struct addrinfo *res = NULL;
    if (getaddrinfo(host, port_str, &hints, &res) != 0 || !res) return -1;

    int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) {
        freeaddrinfo(res);
        return -1;
    }

    struct timeval tv;
    tv.tv_sec = timeout_sec;
    tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    if (connect(fd, res->ai_addr, res->ai_addrlen) != 0) {
        close(fd);
        freeaddrinfo(res);
        return -1;
    }
    freeaddrinfo(res);
    return fd;
}

static int send_all(int fd, const char *buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, buf + sent, len - sent, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

static int parse_http_status(const char *hdr) {
    const char *sp = strchr(hdr, ' ');
    if (!sp) return -1;
    return (int)strtol(sp + 1, NULL, 10);
}

static int64_t parse_hdr_content_length(const char *hdr, const char *hdr_end) {
    const char *p = hdr;
    while (p < hdr_end) {
        if (strncasecmp(p, "Content-Length:", 15) == 0) {
            const char *v = p + 15;
            while (v < hdr_end && (*v == ' ' || *v == '\t')) v++;
            char *endp = NULL;
            long long cl = strtoll(v, &endp, 10);
            if (endp == v || cl < 0) return -1;
            return (int64_t)cl;
        }
        const char *nl = strstr(p, "\r\n");
        if (!nl || nl >= hdr_end) break;
        p = nl + 2;
    }
    return -1;
}

static int read_http_headers(int fd, char *hdr_buf, size_t hdr_cap, size_t *out_hdr_len,
                             char **out_body, size_t *out_body_len) {
    size_t used = 0;
    while (used + 1 < hdr_cap) {
        ssize_t n = recv(fd, hdr_buf + used, hdr_cap - 1 - used, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        used += (size_t)n;
        hdr_buf[used] = '\0';
        char *sep = strstr(hdr_buf, "\r\n\r\n");
        if (sep) {
            *out_hdr_len = (size_t)(sep - hdr_buf);
            *out_body = sep + 4;
            *out_body_len = used - (size_t)((sep + 4) - hdr_buf);
            return 0;
        }
    }
    return -1;
}

int pkg_mgr_pc_list(const char *host_in, int port_in, strbuf_t *out_json) {
    char host[64];
    int port = PC_DEFAULT_PORT;
    if (resolve_pc_target(host_in, port_in, host, sizeof(host), &port) != 0) {
        sb_appendf(out_json, "{\"ok\":false,\"offline\":true,\"host\":\"\",\"port\":%d,\"error\":\"IP do PC nao configurado (configure em Saves / Auto-Sync ou informe host)\",\"files\":[]}", PC_DEFAULT_PORT);
        return -1;
    }

    char esc_host[128];
    json_escape(host, esc_host, sizeof(esc_host));

    int fd = pc_tcp_connect(host, port, PC_LIST_TIMEOUT_SEC);
    if (fd < 0) {
        sb_appendf(out_json, "{\"ok\":false,\"offline\":true,\"host\":\"%s\",\"port\":%d,\"error\":\"SuperPSX offline ou porta %d bloqueada\",\"files\":[]}", esc_host, port, port);
        return -1;
    }

    char req[512];
    int req_len = snprintf(req, sizeof(req),
                           "GET /api/local/downloads HTTP/1.1\r\n"
                           "Host: %s:%d\r\n"
                           "Connection: close\r\n"
                           "Accept: application/json\r\n\r\n",
                           host, port);
    if (req_len < 0 || (size_t)req_len >= sizeof(req) || send_all(fd, req, (size_t)req_len) != 0) {
        close(fd);
        sb_appendf(out_json, "{\"ok\":false,\"offline\":true,\"host\":\"%s\",\"port\":%d,\"error\":\"Falha ao enviar requisicao ao PC\",\"files\":[]}", esc_host, port);
        return -1;
    }

    char hdr_buf[8192];
    size_t hdr_len = 0, body_init = 0;
    char *body_ptr = NULL;
    if (read_http_headers(fd, hdr_buf, sizeof(hdr_buf), &hdr_len, &body_ptr, &body_init) != 0) {
        close(fd);
        sb_appendf(out_json, "{\"ok\":false,\"offline\":true,\"host\":\"%s\",\"port\":%d,\"error\":\"Resposta invalida do SuperPSX\",\"files\":[]}", esc_host, port);
        return -1;
    }

    int status = parse_http_status(hdr_buf);
    if (status != 200) {
        close(fd);
        sb_appendf(out_json, "{\"ok\":false,\"offline\":true,\"host\":\"%s\",\"port\":%d,\"error\":\"SuperPSX retornou HTTP %d\",\"files\":[]}", esc_host, port, status);
        return -1;
    }

    char *raw = malloc(PC_LIST_MAX_BODY + 1);
    if (!raw) {
        close(fd);
        sb_appendf(out_json, "{\"ok\":false,\"offline\":true,\"host\":\"%s\",\"port\":%d,\"error\":\"Sem memoria\",\"files\":[]}", esc_host, port);
        return -1;
    }

    size_t total = 0;
    if (body_init > 0) {
        size_t copy = body_init < PC_LIST_MAX_BODY ? body_init : PC_LIST_MAX_BODY;
        memcpy(raw, body_ptr, copy);
        total = copy;
    }
    while (total < PC_LIST_MAX_BODY) {
        ssize_t n = recv(fd, raw + total, PC_LIST_MAX_BODY - total, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        total += (size_t)n;
    }
    raw[total] = '\0';
    close(fd);

    /* Extract the inner "files":[...] array safely, returning raw SuperPSX payload inside wrapper */
    const char *files_key = strstr(raw, "\"files\"");
    const char *arr_start = files_key ? strchr(files_key + 7, '[') : NULL;
    if (!arr_start) {
        free(raw);
        sb_appendf(out_json, "{\"ok\":false,\"offline\":false,\"host\":\"%s\",\"port\":%d,\"error\":\"Formato inesperado de /api/local/downloads\",\"files\":[]}", esc_host, port);
        return -1;
    }

    /* Find matching closing bracket respecting JSON strings */
    int depth = 0, in_str = 0, esc = 0;
    const char *arr_end = NULL;
    for (const char *p = arr_start; *p != '\0'; p++) {
        if (in_str) {
            if (esc) esc = 0;
            else if (*p == '\\') esc = 1;
            else if (*p == '"') in_str = 0;
        } else {
            if (*p == '"') in_str = 1;
            else if (*p == '[') depth++;
            else if (*p == ']') {
                depth--;
                if (depth == 0) { arr_end = p; break; }
            }
        }
    }
    if (!arr_end) {
        free(raw);
        sb_appendf(out_json, "{\"ok\":false,\"offline\":false,\"host\":\"%s\",\"port\":%d,\"error\":\"JSON truncado do SuperPSX\",\"files\":[]}", esc_host, port);
        return -1;
    }

    sb_appendf(out_json, "{\"ok\":true,\"offline\":false,\"host\":\"%s\",\"port\":%d,\"files\":", esc_host, port);
    sb_appendf(out_json, "%.*s", (int)(arr_end - arr_start + 1), arr_start);
    sb_appendf(out_json, "}");
    free(raw);
    return 0;
}

static void pc_pull_set_error(const char *msg) {
    pthread_mutex_lock(&g_pkg_lock);
    snprintf(g_pc_pull_state, sizeof(g_pc_pull_state), "error");
    snprintf(g_pc_pull_error, sizeof(g_pc_pull_error), "%s", msg ? msg : "Erro desconhecido");
    pthread_mutex_unlock(&g_pkg_lock);
    orbis_log_add("ERR", "PC PKG pull: %s", msg ? msg : "Erro desconhecido");
}

static void *pc_pull_worker(void *arg) {
    (void)arg;
    while (1) {
        PcPullTask task;
        pthread_mutex_lock(&g_pkg_lock);
        if (g_pc_q_count == 0) {
            g_pc_pull_active = 0;
            pthread_mutex_unlock(&g_pkg_lock);
            break;
        }
        task = g_pc_queue[0];
        for (int i = 1; i < g_pc_q_count; i++) {
            g_pc_queue[i - 1] = g_pc_queue[i];
        }
        g_pc_q_count--;
        snprintf(g_pc_pull_state, sizeof(g_pc_pull_state), "downloading");
        snprintf(g_pc_pull_name, sizeof(g_pc_pull_name), "%s", task.name);
        g_pc_pull_done = 0;
        g_pc_pull_total = 0;
        g_pc_pull_auto_install = task.auto_install;
        g_pc_pull_error[0] = '\0';
        pthread_mutex_unlock(&g_pkg_lock);

        char enc_name[1024];
        if (url_encode_query_val(task.name, enc_name, sizeof(enc_name)) != 0) {
            pc_pull_set_error("Nome de arquivo muito longo");
            continue;
        }

        int fd = pc_tcp_connect(task.host, task.port, PC_DL_TIMEOUT_SEC);
        if (fd < 0) {
            pc_pull_set_error("Nao foi possivel conectar ao SuperPSX no PC");
            continue;
        }

        char req[1536];
        int req_len = snprintf(req, sizeof(req),
                               "GET /api/local/downloads/file?name=%s HTTP/1.1\r\n"
                               "Host: %s:%d\r\n"
                               "Connection: close\r\n\r\n",
                               enc_name, task.host, task.port);
        if (req_len < 0 || (size_t)req_len >= sizeof(req) || send_all(fd, req, (size_t)req_len) != 0) {
            close(fd);
            pc_pull_set_error("Falha ao solicitar arquivo ao PC");
            continue;
        }

        char hdr_buf[8192];
        size_t hdr_len = 0, body_init = 0;
        char *body_ptr = NULL;
        if (read_http_headers(fd, hdr_buf, sizeof(hdr_buf), &hdr_len, &body_ptr, &body_init) != 0) {
            close(fd);
            pc_pull_set_error("Cabecalho HTTP invalido vindo do PC");
            continue;
        }

        int status = parse_http_status(hdr_buf);
        if (status != 200) {
            close(fd);
            char emsg[96];
            snprintf(emsg, sizeof(emsg), "SuperPSX retornou HTTP %d ao baixar arquivo", status);
            pc_pull_set_error(emsg);
            continue;
        }

        int64_t content_len = parse_hdr_content_length(hdr_buf, hdr_buf + hdr_len);
        pthread_mutex_lock(&g_pkg_lock);
        g_pc_pull_total = content_len > 0 ? (uint64_t)content_len : 0;
        g_pc_pull_done = 0;
        pthread_mutex_unlock(&g_pkg_lock);

        char pkg_dir[PATH_MAX], part_path[PATH_MAX], final_path[PATH_MAX];
#ifdef HOST_SIM
        char root[PATH_MAX];
        if (get_sim_root(root, sizeof(root)) != 0) {
            close(fd);
            pc_pull_set_error("ORBIS_ROOT invalido");
            continue;
        }
        snprintf(pkg_dir, sizeof(pkg_dir), "%s/data/pkg", root);
        char data_dir[PATH_MAX];
        snprintf(data_dir, sizeof(data_dir), "%s/data", root);
        mkdir(data_dir, 0755);
#else
        snprintf(pkg_dir, sizeof(pkg_dir), "/data/pkg");
#endif
        mkdir(pkg_dir, 0755);

        if (snprintf(final_path, sizeof(final_path), "%s/%s", pkg_dir, task.name) >= (int)sizeof(final_path) ||
            snprintf(part_path, sizeof(part_path), "%s/%s.part", pkg_dir, task.name) >= (int)sizeof(part_path)) {
            close(fd);
            pc_pull_set_error("Caminho de destino muito longo");
            continue;
        }

        FILE *fp = fopen(part_path, "wb");
        if (!fp) {
            close(fd);
            pc_pull_set_error("Falha ao criar arquivo temporario em /data/pkg");
            continue;
        }

        char *buf = malloc(PC_STREAM_CHUNK);
        if (!buf) {
            fclose(fp);
            unlink(part_path);
            close(fd);
            pc_pull_set_error("Sem memoria para download");
            continue;
        }

        uint64_t received = 0;
        int io_err = 0;
        if (body_init > 0) {
            if (fwrite(body_ptr, 1, body_init, fp) != body_init) io_err = 1;
            else received += (uint64_t)body_init;
        }
        if (!io_err) {
            pthread_mutex_lock(&g_pkg_lock);
            g_pc_pull_done = received;
            pthread_mutex_unlock(&g_pkg_lock);
        }

        while (!io_err && (content_len < 0 || received < (uint64_t)content_len)) {
            ssize_t n = recv(fd, buf, PC_STREAM_CHUNK, 0);
            if (n < 0) {
                if (errno == EINTR) continue;
                io_err = 1;
                break;
            }
            if (n == 0) break;
            if (fwrite(buf, 1, (size_t)n, fp) != (size_t)n) {
                io_err = 1;
                break;
            }
            received += (uint64_t)n;
            pthread_mutex_lock(&g_pkg_lock);
            g_pc_pull_done = received;
            pthread_mutex_unlock(&g_pkg_lock);
        }

        free(buf);
        close(fd);
        if (fflush(fp) != 0) io_err = 1;
        if (fclose(fp) != 0) io_err = 1;

        if (io_err || (content_len >= 0 && received != (uint64_t)content_len)) {
            unlink(part_path);
            pc_pull_set_error("Transferencia interrompida ou incompleta");
            continue;
        }

        if (rename(part_path, final_path) != 0) {
            unlink(part_path);
            pc_pull_set_error("Falha ao finalizar arquivo em /data/pkg");
            continue;
        }

        orbis_log_add("PKG", "PKG copiado do PC: %s (%llu bytes)", final_path, (unsigned long long)received);

        if (task.auto_install) {
            int q_rc = pkg_mgr_install_async(final_path, task.post);
            if (q_rc != 0) {
                pc_pull_set_error("Arquivo copiado, mas falhou ao enfileirar instalacao");
                continue;
            }
        }

        pthread_mutex_lock(&g_pkg_lock);
        snprintf(g_pc_pull_state, sizeof(g_pc_pull_state), "done");
        g_pc_pull_done = received;
        if (g_pc_pull_total == 0) g_pc_pull_total = received;
        g_pc_pull_error[0] = '\0';
        pthread_mutex_unlock(&g_pkg_lock);
    }
    return NULL;
}

int pkg_mgr_pc_install_async(const char *host_in, int port_in, const char *name, const char *post_action, int auto_install) {
    if (!is_valid_pc_filename(name)) return -1;

    PcPullTask task;
    memset(&task, 0, sizeof(task));
    if (resolve_pc_target(host_in, port_in, task.host, sizeof(task.host), &task.port) != 0) {
        return -1;
    }
    snprintf(task.name, sizeof(task.name), "%s", name);
    task.auto_install = auto_install ? 1 : 0;
    if (post_action && strcmp(post_action, "buzzer") == 0) {
        snprintf(task.post, sizeof(task.post), "buzzer");
    } else {
        snprintf(task.post, sizeof(task.post), "none");
    }

    pthread_mutex_lock(&g_pkg_lock);
    if (g_pc_pull_active && strcmp(g_pc_pull_name, name) == 0) {
        pthread_mutex_unlock(&g_pkg_lock);
        return -3;
    }
    for (int i = 0; i < g_pc_q_count; i++) {
        if (strcmp(g_pc_queue[i].name, name) == 0) {
            /* Upgrade copy-only queued item to auto_install if requested */
            if (task.auto_install) g_pc_queue[i].auto_install = 1;
            pthread_mutex_unlock(&g_pkg_lock);
            return -3;
        }
    }
    if (g_pc_q_count >= MAX_PKG_QUEUE) {
        pthread_mutex_unlock(&g_pkg_lock);
        return -2;
    }
    g_pc_queue[g_pc_q_count++] = task;
    int need_start = !g_pc_pull_active;
    if (need_start) g_pc_pull_active = 1;
    pthread_mutex_unlock(&g_pkg_lock);

    if (need_start) {
        if (spawn_detached_thread(pc_pull_worker, NULL) != 0) {
            pthread_mutex_lock(&g_pkg_lock);
            g_pc_pull_active = 0;
            g_pc_q_count = 0;
            snprintf(g_pc_pull_state, sizeof(g_pc_pull_state), "error");
            snprintf(g_pc_pull_error, sizeof(g_pc_pull_error), "Falha ao iniciar thread de copia");
            pthread_mutex_unlock(&g_pkg_lock);
            return -1;
        }
    }
    orbis_log_add("PKG", "Enfileirado do PC (%s:%d, instalar=%d): %s",
                  task.host, task.port, task.auto_install, name);
    return 0;
}
