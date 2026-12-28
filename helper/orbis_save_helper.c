/*
 * orbis_save_helper.prx — Minimal GoldHEN save-mount bridge plugin.
 *
 * Runs inside SceShellUI (NPXS20001) or SceShellCore (NPXS20000) so OrbisMgr.elf
 * can mount/unmount decrypted saves via official libSceSaveData APIs with zero
 * Apollo Save Tool dependency and zero firmware-specific kernel offsets.
 *
 * Security / safety properties:
 *  - No hooks, no detours, no memory patches, no direct savedata.db edits.
 *  - Binds strictly to 127.0.0.1:7079 (loopback only — never exposed on LAN).
 *  - Serializes all SaveData operations behind a single mutex.
 *  - Lazily initializes libSceSaveData on first command (never in module_start).
 *  - Rejects invalid title IDs, user IDs, dir names, and mount modes.
 *  - Auto-unmounts an idle active mount after HELPER_IDLE_UMOUNT_SEC.
 */

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#ifdef __ORBIS__
#include <orbis/libkernel.h>
#include <orbis/SaveData.h>
#include <orbis/UserService.h>
#include <orbis/_types/save_data.h>
#ifndef attr_public
#define attr_public __attribute__((visibility("default")))
#endif
typedef int32_t module_ret_t;
typedef size_t  module_argc_t;
/* Exported by libkernel.so but omitted from OpenOrbis v0.5.4 libkernel.h */
int32_t sceKernelGetProcessName(int32_t pid, char *name);
#else
#ifndef attr_public
#define attr_public
#endif
typedef int64_t module_ret_t;
typedef int64_t module_argc_t;
#endif

#define HELPER_PORT             7079
#define HELPER_LOG_PATH         "/data/autosync/helper.log"
#define HELPER_STACK_SZ         (256u * 1024u)
#define HELPER_IDLE_UMOUNT_SEC  120
#define HELPER_MAX_LINE         512
#define HELPER_MAX_DIRS         128

#define SD_ERR_ALREADY_INITED   ((int32_t)0x809f0002)

#ifndef ORBIS_SAVE_DATA_MOUNT_MODE_RDONLY
#define ORBIS_SAVE_DATA_MOUNT_MODE_RDONLY   1u
#define ORBIS_SAVE_DATA_MOUNT_MODE_RDWR     2u
#define ORBIS_SAVE_DATA_MOUNT_MODE_CREATE   4u
#define ORBIS_SAVE_DATA_MOUNT_MODE_CREATE2  32u
#endif

static atomic_bool     g_running    = ATOMIC_VAR_INIT(false);
static atomic_int      g_listen_fd  = ATOMIC_VAR_INIT(-1);
static pthread_t       g_thread;
static pthread_mutex_t g_state_lock = PTHREAD_MUTEX_INITIALIZER;
static bool            g_started    = false;

static char            g_proc_name[64] = "unknown";
static char            g_sandbox_prefix[64] = "";

#ifdef __ORBIS__
static pthread_mutex_t g_sd_lock       = PTHREAD_MUTEX_INITIALIZER;
static bool            g_sd_init_tried = false;
static int32_t         g_sd_init_rc    = -1;
static char            g_active_mp[32] = "";
static time_t          g_active_ts     = 0;
#endif

static void hlog(const char *fmt, ...) {
    int fd = open(HELPER_LOG_PATH, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd < 0) return;
    char buf[384];
    int n = snprintf(buf, sizeof(buf), "[%ld] ", (long)time(NULL));
    if (n < 0) { close(fd); return; }
    va_list ap;
    va_start(ap, fmt);
    int m = vsnprintf(buf + n, sizeof(buf) - (size_t)n - 1, fmt, ap);
    va_end(ap);
    if (m < 0) { close(fd); return; }
    size_t total = (size_t)n + (size_t)m;
    if (total >= sizeof(buf) - 1) total = sizeof(buf) - 2;
    buf[total++] = '\n';
    (void)write(fd, buf, total);
    close(fd);
}

static void send_str(int fd, const char *s) {
    size_t len = strlen(s);
    size_t sent = 0;
    while (sent < len) {
        ssize_t w = send(fd, s + sent, len - sent, 0);
        if (w < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (w == 0) break;
        sent += (size_t)w;
    }
}

static void send_fmt(int fd, const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) send_str(fd, buf);
}

static int recv_line(int fd, char *out, size_t cap) {
    size_t pos = 0;
    while (pos + 1 < cap) {
        char c = 0;
        ssize_t r = recv(fd, &c, 1, 0);
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (r == 0) break;
        if (c == '\r') continue;
        if (c == '\n') {
            out[pos] = '\0';
            return (int)pos;
        }
        out[pos++] = c;
    }
    if (pos == 0) return -1;
    out[pos] = '\0';
    return (int)pos;
}

static bool is_hex_uid(const char *s, uint32_t *out_uid) {
    if (!s || s[0] == '\0') return false;
    size_t len = strlen(s);
    if (len > 8) return false;
    for (size_t i = 0; i < len; i++) {
        if (!isxdigit((unsigned char)s[i])) return false;
    }
    char *end = NULL;
    errno = 0;
    unsigned long v = strtoul(s, &end, 16);
    if (errno != 0 || !end || *end != '\0' || v == 0 || v > 0xFFFFFFFFul) return false;
    if (out_uid) *out_uid = (uint32_t)v;
    return true;
}

static bool is_valid_tid(const char *s) {
    if (!s || strlen(s) != 9) return false;
    for (int i = 0; i < 4; i++) {
        if (!(s[i] >= 'A' && s[i] <= 'Z')) return false;
    }
    for (int i = 4; i < 9; i++) {
        if (!(s[i] >= '0' && s[i] <= '9')) return false;
    }
    return true;
}

static bool is_valid_dir_name(const char *s) {
    if (!s || s[0] == '\0') return false;
    size_t len = strlen(s);
    if (len > 31) return false;
    if (strstr(s, "..") != NULL) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            return false;
        }
    }
    return true;
}

static bool is_valid_mp(const char *s) {
    if (!s || s[0] == '\0') return false;
    size_t len = strlen(s);
    if (len > 15) return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_')) {
            return false;
        }
    }
    return true;
}

#ifdef __ORBIS__
static int32_t sd_ensure_init(void) {
    if (g_sd_init_tried) return g_sd_init_rc;
    g_sd_init_tried = true;

    int32_t rc = sceSaveDataInitialize3(0);
    if (rc == 0 || rc == SD_ERR_ALREADY_INITED) {
        g_sd_init_rc = 0;
    } else {
        hlog("sceSaveDataInitialize3(0) rc=0x%08x", (unsigned)rc);
        g_sd_init_rc = rc;
    }
    return g_sd_init_rc;
}

static void sd_umount_active_locked(void) {
    if (g_active_mp[0] == '\0') return;
    OrbisSaveDataMountPoint mp;
    memset(&mp, 0, sizeof(mp));
    snprintf(mp.data, sizeof(mp.data), "%s", g_active_mp);
    int32_t urc = sceSaveDataUmount(&mp);
    hlog("umount '%s' rc=0x%08x", g_active_mp, (unsigned)urc);
    g_active_mp[0] = '\0';
    g_active_ts = 0;
}

static void sd_check_idle_umount(void) {
    pthread_mutex_lock(&g_sd_lock);
    if (g_active_mp[0] != '\0' && g_active_ts > 0) {
        if ((time(NULL) - g_active_ts) >= HELPER_IDLE_UMOUNT_SEC) {
            hlog("idle timeout reached, auto-unmounting %s", g_active_mp);
            sd_umount_active_locked();
        }
    }
    pthread_mutex_unlock(&g_sd_lock);
}

static void resolve_mount_fs_path(const char *mp, char *out, size_t cap) {
    char cand[128];
    struct stat st;
    if (g_sandbox_prefix[0] != '\0') {
        snprintf(cand, sizeof(cand), "%s/%s", g_sandbox_prefix, mp);
        if (stat(cand, &st) == 0 && S_ISDIR(st.st_mode)) {
            snprintf(out, cap, "%s", cand);
            return;
        }
    }
    snprintf(cand, sizeof(cand), "/%s", mp);
    if (stat(cand, &st) == 0 && S_ISDIR(st.st_mode)) {
        snprintf(out, cap, "%s", cand);
        return;
    }
    if (g_sandbox_prefix[0] != '\0') {
        snprintf(out, cap, "%s/%s", g_sandbox_prefix, mp);
    } else {
        snprintf(out, cap, "/%s", mp);
    }
}

static void handle_search(int fd, const char *user_s, const char *tid_s) {
    uint32_t uid = 0;
    if (!is_hex_uid(user_s, &uid) || !is_valid_tid(tid_s)) {
        send_str(fd, "ERR invalid_args\n");
        return;
    }

    pthread_mutex_lock(&g_sd_lock);
    int32_t irc = sd_ensure_init();
    if (irc != 0) {
        pthread_mutex_unlock(&g_sd_lock);
        send_fmt(fd, "ERR init_failed 0x%08x\n", (unsigned)irc);
        return;
    }

    OrbisSaveDataTitleId tid;
    memset(&tid, 0, sizeof(tid));
    memcpy(tid.data, tid_s, 9);

    OrbisSaveDataDirName dirs[HELPER_MAX_DIRS];
    memset(dirs, 0, sizeof(dirs));

    OrbisSaveDataDirNameSearchCond cond;
    memset(&cond, 0, sizeof(cond));
    cond.userId = (int32_t)uid;
    cond.titleId = &tid;

    OrbisSaveDataDirNameSearchResult res;
    memset(&res, 0, sizeof(res));
    res.dirNames = dirs;
    res.dirNamesNum = HELPER_MAX_DIRS;

    int32_t rc = sceSaveDataDirNameSearch(&cond, &res);
    pthread_mutex_unlock(&g_sd_lock);

    if (rc != 0) {
        hlog("search %s/%s rc=0x%08x", user_s, tid_s, (unsigned)rc);
        send_fmt(fd, "ERR search_failed 0x%08x\n", (unsigned)rc);
        return;
    }

    uint32_t count = res.setNum;
    if (count > HELPER_MAX_DIRS) count = HELPER_MAX_DIRS;
    send_fmt(fd, "OK %u\n", (unsigned)count);
    for (uint32_t i = 0; i < count; i++) {
        if (dirs[i].data[0] != '\0') {
            send_fmt(fd, "%s\n", dirs[i].data);
        }
    }
    send_str(fd, "END\n");
}

static void handle_mount(int fd, const char *user_s, const char *tid_s,
                         const char *dir_s, const char *mode_s, const char *blocks_s) {
    uint32_t uid = 0;
    if (!is_hex_uid(user_s, &uid) || !is_valid_tid(tid_s) || !is_valid_dir_name(dir_s)) {
        send_str(fd, "ERR invalid_args\n");
        return;
    }

    uint32_t mode = 0;
    if (strcmp(mode_s, "ro") == 0) {
        mode = ORBIS_SAVE_DATA_MOUNT_MODE_RDONLY;
    } else if (strcmp(mode_s, "rw") == 0) {
        mode = ORBIS_SAVE_DATA_MOUNT_MODE_RDWR;
    } else if (strcmp(mode_s, "create") == 0) {
        mode = ORBIS_SAVE_DATA_MOUNT_MODE_CREATE2 | ORBIS_SAVE_DATA_MOUNT_MODE_RDWR;
    } else {
        send_str(fd, "ERR invalid_mode\n");
        return;
    }

    uint64_t blocks = 0;
    if (blocks_s && blocks_s[0] != '\0') {
        char *end = NULL;
        errno = 0;
        unsigned long long b = strtoull(blocks_s, &end, 10);
        if (errno != 0 || !end || *end != '\0' || b > 32768ULL) {
            send_str(fd, "ERR invalid_blocks\n");
            return;
        }
        blocks = (uint64_t)b;
    }
    if ((mode & ORBIS_SAVE_DATA_MOUNT_MODE_CREATE2) != 0 && blocks < 96ULL) {
        blocks = 96ULL;
    }

    pthread_mutex_lock(&g_sd_lock);
    int32_t irc = sd_ensure_init();
    if (irc != 0) {
        pthread_mutex_unlock(&g_sd_lock);
        send_fmt(fd, "ERR init_failed 0x%08x\n", (unsigned)irc);
        return;
    }

    /* Keep at most one active mount to avoid leaking save slots. */
    if (g_active_mp[0] != '\0') {
        sd_umount_active_locked();
    }

    char fp_zero[65];
    memset(fp_zero, '0', 64);
    fp_zero[64] = '\0';

    OrbisSaveDataMount m;
    memset(&m, 0, sizeof(m));
    m.userId = (int32_t)uid;
    m.titleId = tid_s;
    m.dirName = dir_s;
    m.fingerprint = fp_zero;
    m.blocks = blocks;
    m.mountMode = mode;

    OrbisSaveDataMountResult mres;
    memset(&mres, 0, sizeof(mres));

    int32_t rc = sceSaveDataMount(&m, &mres);
    if (rc != 0 || mres.mountPathName[0] == '\0') {
        pthread_mutex_unlock(&g_sd_lock);
        hlog("mount %s/%s/%s mode=%s rc=0x%08x", user_s, tid_s, dir_s, mode_s, (unsigned)rc);
        send_fmt(fd, "ERR mount_failed 0x%08x\n", (unsigned)rc);
        return;
    }

    snprintf(g_active_mp, sizeof(g_active_mp), "%s", mres.mountPathName);
    g_active_ts = time(NULL);

    char full_path[160];
    resolve_mount_fs_path(g_active_mp, full_path, sizeof(full_path));
    hlog("mount OK %s/%s/%s mode=%s -> mp=%s path=%s",
         user_s, tid_s, dir_s, mode_s, g_active_mp, full_path);

    send_fmt(fd, "OK %s %s %llu\n", g_active_mp, full_path, (unsigned long long)mres.requiredBlocks);
    pthread_mutex_unlock(&g_sd_lock);
}

static void handle_umount(int fd, const char *mp_s) {
    if (!is_valid_mp(mp_s)) {
        send_str(fd, "ERR invalid_mp\n");
        return;
    }
    pthread_mutex_lock(&g_sd_lock);
    OrbisSaveDataMountPoint mp;
    memset(&mp, 0, sizeof(mp));
    snprintf(mp.data, sizeof(mp.data), "%s", mp_s);
    int32_t rc = sceSaveDataUmount(&mp);
    if (strcmp(g_active_mp, mp_s) == 0) {
        g_active_mp[0] = '\0';
        g_active_ts = 0;
    }
    pthread_mutex_unlock(&g_sd_lock);
    if (rc != 0) {
        hlog("umount %s rc=0x%08x", mp_s, (unsigned)rc);
        send_fmt(fd, "ERR umount_failed 0x%08x\n", (unsigned)rc);
        return;
    }
    send_str(fd, "OK\n");
}
#endif

static void handle_client(int fd) {
    struct timeval tv = { .tv_sec = 5, .tv_usec = 0 };
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    char line[HELPER_MAX_LINE];
    if (recv_line(fd, line, sizeof(line)) < 0) return;

    char *tok[6] = {0};
    int nt = 0;
    char *p = line;
    while (*p && nt < 6) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        tok[nt++] = p;
        while (*p && *p != ' ' && *p != '\t') p++;
        if (*p) *p++ = '\0';
    }
    if (nt == 0) {
        send_str(fd, "ERR empty\n");
        return;
    }

    if (strcmp(tok[0], "PING") == 0) {
#ifdef __ORBIS__
        pthread_mutex_lock(&g_sd_lock);
        bool init_tried = g_sd_init_tried;
        int32_t init_rc = g_sd_init_rc;
        char active[32];
        snprintf(active, sizeof(active), "%s", g_active_mp[0] ? g_active_mp : "-");
        pthread_mutex_unlock(&g_sd_lock);
        send_fmt(fd, "OK PONG proc=%s pid=%ld init_tried=%d init_rc=0x%08x active=%s sandbox=%s\n",
                 g_proc_name, (long)getpid(), init_tried ? 1 : 0, (unsigned)init_rc,
                 active, g_sandbox_prefix[0] ? g_sandbox_prefix : "-");
#else
        send_fmt(fd, "OK PONG proc=%s pid=%ld host_sim=1\n", g_proc_name, (long)getpid());
#endif
        return;
    }

    if (strcmp(tok[0], "QUIT") == 0) {
#ifdef __ORBIS__
        pthread_mutex_lock(&g_sd_lock);
        sd_umount_active_locked();
        pthread_mutex_unlock(&g_sd_lock);
#endif
        atomic_store(&g_running, false);
        int lfd = atomic_exchange(&g_listen_fd, -1);
        if (lfd >= 0) close(lfd);
        send_str(fd, "OK BYE\n");
        return;
    }

#ifdef __ORBIS__
    if (strcmp(tok[0], "SEARCH") == 0 && nt >= 3) {
        handle_search(fd, tok[1], tok[2]);
        return;
    }
    if (strcmp(tok[0], "MOUNT") == 0 && nt >= 5) {
        handle_mount(fd, tok[1], tok[2], tok[3], tok[4], nt >= 6 ? tok[5] : "0");
        return;
    }
    if (strcmp(tok[0], "UMOUNT") == 0 && nt >= 2) {
        handle_umount(fd, tok[1]);
        return;
    }
    if (strcmp(tok[0], "UMOUNT_ALL") == 0) {
        pthread_mutex_lock(&g_sd_lock);
        sd_umount_active_locked();
        pthread_mutex_unlock(&g_sd_lock);
        send_str(fd, "OK\n");
        return;
    }
#endif

    send_str(fd, "ERR unknown_cmd\n");
}

static void *server_thread(void *arg) {
    (void)arg;
    hlog("server_thread start proc=%s pid=%ld sandbox=%s",
         g_proc_name, (long)getpid(), g_sandbox_prefix);

    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) {
        hlog("socket() failed errno=%d", errno);
        atomic_store(&g_running, false);
        return NULL;
    }

    int yes = 1;
    (void)setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(HELPER_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if (bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        hlog("bind(127.0.0.1:%d) failed errno=%d", HELPER_PORT, errno);
        close(lfd);
        atomic_store(&g_running, false);
        return NULL;
    }
    if (listen(lfd, 4) != 0) {
        hlog("listen() failed errno=%d", errno);
        close(lfd);
        atomic_store(&g_running, false);
        return NULL;
    }

    atomic_store(&g_listen_fd, lfd);
    hlog("listening on 127.0.0.1:%d", HELPER_PORT);

    struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
    (void)setsockopt(lfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    while (atomic_load(&g_running)) {
        struct sockaddr_in cli;
        socklen_t clen = sizeof(cli);
        int cfd = accept(lfd, (struct sockaddr *)&cli, &clen);
        if (cfd < 0) {
            if (!atomic_load(&g_running)) break;
#ifdef __ORBIS__
            sd_check_idle_umount();
#endif
            continue;
        }
        handle_client(cfd);
        close(cfd);
    }

    int cur = atomic_exchange(&g_listen_fd, -1);
    if (cur >= 0) close(cur);
#ifdef __ORBIS__
    pthread_mutex_lock(&g_sd_lock);
    sd_umount_active_locked();
    pthread_mutex_unlock(&g_sd_lock);
#endif
    hlog("server_thread exit");
    return NULL;
}

static void detect_process_info(void) {
#ifdef __ORBIS__
    char name[64] = {0};
    if (sceKernelGetProcessName((int32_t)getpid(), name) == 0 && name[0] != '\0') {
        snprintf(g_proc_name, sizeof(g_proc_name), "%s", name);
    }
    if (strcmp(g_proc_name, "SceShellUI") == 0) {
        snprintf(g_sandbox_prefix, sizeof(g_sandbox_prefix), "/mnt/sandbox/NPXS20001_000");
    } else if (strcmp(g_proc_name, "SceShellCore") == 0) {
        snprintf(g_sandbox_prefix, sizeof(g_sandbox_prefix), "/mnt/sandbox/NPXS20000_000");
    }
#endif
}

attr_public module_ret_t module_start(module_argc_t argc, const void *args) {
    (void)argc;
    (void)args;

    pthread_mutex_lock(&g_state_lock);
    if (g_started) {
        pthread_mutex_unlock(&g_state_lock);
        return 0;
    }

    detect_process_info();
#ifdef __ORBIS__
    if (strcmp(g_proc_name, "SceShellUI") != 0 && strcmp(g_proc_name, "SceShellCore") != 0) {
        hlog("refusing to run in process '%s'", g_proc_name);
        pthread_mutex_unlock(&g_state_lock);
        return 0;
    }
#endif

    pthread_attr_t attr;
    bool have_attr = (pthread_attr_init(&attr) == 0);
    if (have_attr) {
        (void)pthread_attr_setstacksize(&attr, HELPER_STACK_SZ);
    }

    atomic_store(&g_running, true);
    int rc = pthread_create(&g_thread, have_attr ? &attr : NULL, server_thread, NULL);
    if (have_attr) pthread_attr_destroy(&attr);
    if (rc != 0) {
        atomic_store(&g_running, false);
        hlog("pthread_create failed rc=%d", rc);
        pthread_mutex_unlock(&g_state_lock);
        return -1;
    }

    g_started = true;
    pthread_mutex_unlock(&g_state_lock);
    return 0;
}

attr_public module_ret_t module_stop(module_argc_t argc, const void *args) {
    (void)argc;
    (void)args;

    pthread_mutex_lock(&g_state_lock);
    if (!g_started) {
        pthread_mutex_unlock(&g_state_lock);
        return 0;
    }
    atomic_store(&g_running, false);
    int lfd = atomic_exchange(&g_listen_fd, -1);
    if (lfd >= 0) close(lfd);
    pthread_mutex_unlock(&g_state_lock);

    pthread_join(g_thread, NULL);

    pthread_mutex_lock(&g_state_lock);
    g_started = false;
    pthread_mutex_unlock(&g_state_lock);
    return 0;
}
