#include "ps4_pfs.h"
#include "log.h"

#include "../vendor/sqlite3/sqlite3.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif

#define PFS_PATH_MAX          1024
#define PFS_ENC_SEALEDKEY_LEN 0x60u
#define PFS_DEC_SEALEDKEY_LEN 0x20u
#define PFS_IOCTL_SBL_DEC_KEY 0xc0845302UL
#define PFS_IOCTL_SBL_GEN_KEY 0x40845303UL
#define PFS_MIN_BLOCKS        96ULL
#define PFS_MAX_BLOCKS        32768ULL

/* ---------- Validation ---------- */

static int pfs_valid_user_hex(const char *u) {
    if (!u || u[0] == '\0') return 0;
    size_t len = strlen(u);
    if (len > 16) return 0;
    for (size_t i = 0; i < len; i++) {
        if (!isxdigit((unsigned char)u[i])) return 0;
    }
    return 1;
}

static int pfs_valid_title_id(const char *tid) {
    if (!tid || strlen(tid) != 9) return 0;
    if (strncasecmp(tid, "sce_", 4) == 0) return 0;
    for (int i = 0; i < 4; i++) {
        if (!isupper((unsigned char)tid[i])) return 0;
    }
    for (int i = 4; i < 9; i++) {
        if (!isdigit((unsigned char)tid[i])) return 0;
    }
    return 1;
}

static int pfs_valid_dir_name(const char *dn) {
    if (!dn || dn[0] == '\0') return 0;
    size_t len = strlen(dn);
    if (len > 31) return 0;
    if (strstr(dn, "..") != NULL) return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)dn[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            return 0;
        }
    }
    return 1;
}

/* ---------- Path helpers ---------- */

static void pfs_root_prefix(char *out, size_t out_len) {
#ifdef HOST_SIM
    const char *env = getenv("ORBIS_ROOT");
    if (env && env[0] != '\0') {
        size_t len = strlen(env);
        while (len > 1 && env[len - 1] == '/') len--;
        if (len < out_len) {
            memcpy(out, env, len);
            out[len] = '\0';
            return;
        }
    }
    snprintf(out, out_len, ".");
#else
    (void)out_len;
    out[0] = '\0';
#endif
}

static void pfs_save_dir(const char *user_hex, const char *title_id, char *out, size_t out_len) {
    char root[PFS_PATH_MAX];
    pfs_root_prefix(root, sizeof(root));
    snprintf(out, out_len, "%s/user/home/%s/savedata/%s", root, user_hex, title_id);
}

static void pfs_key_path(const char *user_hex, const char *title_id, const char *dir_name,
                         char *out, size_t out_len) {
    char sdir[PFS_PATH_MAX];
    pfs_save_dir(user_hex, title_id, sdir, sizeof(sdir));
    snprintf(out, out_len, "%s/%s.bin", sdir, dir_name);
}

static void pfs_volume_path_existing(const char *user_hex, const char *title_id,
                                     const char *dir_name, char *out, size_t out_len) {
    char sdir[PFS_PATH_MAX];
    pfs_save_dir(user_hex, title_id, sdir, sizeof(sdir));
    snprintf(out, out_len, "%s/sdimg_%s", sdir, dir_name);
    struct stat st;
    if (lstat(out, &st) == 0 && !S_ISLNK(st.st_mode)) {
        return;
    }
    snprintf(out, out_len, "%s/%s", sdir, dir_name);
}

static void pfs_db_path(const char *user_hex, char *out, size_t out_len) {
    char root[PFS_PATH_MAX];
    pfs_root_prefix(root, sizeof(root));
    snprintf(out, out_len, "%s/system_data/savedata/%s/db/user/savedata.db", root, user_hex);
}

static void pfs_mount_root(char *out, size_t out_len) {
    char root[PFS_PATH_MAX];
    pfs_root_prefix(root, sizeof(root));
    snprintf(out, out_len, "%s/data/autosync/mount", root);
}

static int pfs_mkdir_p(const char *path, mode_t mode) {
    if (!path || path[0] == '\0') return -1;
    char tmp[PFS_PATH_MAX];
    int n = snprintf(tmp, sizeof(tmp), "%s", path);
    if (n < 0 || (size_t)n >= sizeof(tmp)) return -1;
    size_t len = (size_t)n;
    while (len > 1 && tmp[len - 1] == '/') tmp[--len] = '\0';
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, mode) != 0 && errno != EEXIST) return -1;
            *p = '/';
        }
    }
    if (mkdir(tmp, mode) != 0 && errno != EEXIST) return -1;
    struct stat st;
    return (lstat(tmp, &st) == 0 && S_ISDIR(st.st_mode)) ? 0 : -1;
}

static int pfs_cmp_slot(const void *a, const void *b) {
    return strcmp((const char *)a, (const char *)b);
}

/* ---------- Slot discovery ---------- */

int ps4_pfs_slot_exists(const char *user_hex, const char *title_id, const char *dir_name) {
    if (!pfs_valid_user_hex(user_hex) || !pfs_valid_title_id(title_id) ||
        !pfs_valid_dir_name(dir_name)) {
        return 0;
    }
    char kp[PFS_PATH_MAX], vp[PFS_PATH_MAX];
    pfs_key_path(user_hex, title_id, dir_name, kp, sizeof(kp));
    struct stat kst, vst;
    if (lstat(kp, &kst) != 0 || !S_ISREG(kst.st_mode) || kst.st_size != PFS_ENC_SEALEDKEY_LEN) {
        return 0;
    }
    pfs_volume_path_existing(user_hex, title_id, dir_name, vp, sizeof(vp));
    if (lstat(vp, &vst) != 0 || S_ISLNK(vst.st_mode)) {
        return 0;
    }
    return 1;
}

int ps4_pfs_list_slots(const char *user_hex, const char *title_id,
                       char out_slots[][32], int max_slots, int *out_count) {
    if (out_count) *out_count = 0;
    if (!pfs_valid_user_hex(user_hex) || !pfs_valid_title_id(title_id) ||
        !out_slots || max_slots <= 0 || !out_count) {
        return -1;
    }

    char sdir[PFS_PATH_MAX];
    pfs_save_dir(user_hex, title_id, sdir, sizeof(sdir));
    DIR *d = opendir(sdir);
    if (!d) return -1;

    int count = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && count < max_slots) {
        const char *name = ent->d_name;
        size_t len = strlen(name);
        if (len <= 4 || len > 35) continue;
        if (strcmp(name + len - 4, ".bin") != 0) continue;

        char slot[32];
        size_t slen = len - 4;
        if (slen >= sizeof(slot)) continue;
        memcpy(slot, name, slen);
        slot[slen] = '\0';
        if (!pfs_valid_dir_name(slot)) continue;
        if (!ps4_pfs_slot_exists(user_hex, title_id, slot)) continue;

        snprintf(out_slots[count], 32, "%s", slot);
        count++;
    }
    closedir(d);

    if (count > 1) {
        qsort(out_slots, (size_t)count, 32, pfs_cmp_slot);
    }
    *out_count = count;
    return 0;
}

/* ---------- SQLite savedata.db registration ---------- */

static const char *SAVEDATA_SCHEMA_SQL =
    "CREATE TABLE IF NOT EXISTS savedata ("
    "id INTEGER PRIMARY KEY AUTOINCREMENT NOT NULL,"
    "title_id NOT NULL,"
    "dir_name NOT NULL,"
    "main_title NOT NULL,"
    "sub_title,"
    "detail,"
    "tmp_dir_name,"
    "is_broken,"
    "user_param,"
    "blocks,"
    "free_blocks,"
    "size_kib,"
    "mtime NOT NULL,"
    "fake_broken,"
    "account_id,"
    "user_id,"
    "faked_owner,"
    "cloud_icon_url,"
    "cloud_revision,"
    "game_title_id NOT NULL,"
    "account_id_in_usb_path"
    ");"
    "CREATE INDEX IF NOT EXISTS savedata_index "
    "ON savedata(title_id, dir_name, user_param, size_kib, mtime, game_title_id);";

int ps4_pfs_upsert_savedata_db(const char *user_hex, const char *title_id,
                               const char *dir_name, const char *main_title,
                               const char *sub_title, const char *detail,
                               uint64_t blocks, uint64_t free_blocks,
                               uint64_t account_id_u64) {
    if (!pfs_valid_user_hex(user_hex) || !pfs_valid_title_id(title_id) ||
        !pfs_valid_dir_name(dir_name)) {
        return -1;
    }

    if (blocks < PFS_MIN_BLOCKS) blocks = PFS_MIN_BLOCKS;
    if (blocks > PFS_MAX_BLOCKS) blocks = PFS_MAX_BLOCKS;
    if (free_blocks > blocks) free_blocks = blocks;
    uint64_t size_kib = blocks * 32ULL;

    char *end = NULL;
    errno = 0;
    unsigned long uid_ul = strtoul(user_hex, &end, 16);
    if (errno != 0 || !end || *end != '\0') return -1;
    int64_t user_id_num = (int64_t)(uint32_t)uid_ul;

    char db_path[PFS_PATH_MAX];
    pfs_db_path(user_hex, db_path, sizeof(db_path));

    char parent[PFS_PATH_MAX];
    snprintf(parent, sizeof(parent), "%s", db_path);
    char *sl = strrchr(parent, '/');
    if (sl) {
        *sl = '\0';
        if (pfs_mkdir_p(parent, 0755) != 0) {
            orbis_log_add("AUTOSYNC", "savedata.db: falha ao criar diretorio %s (errno=%d)", parent, errno);
            return -1;
        }
    }

    sqlite3 *db = NULL;
    int rc = sqlite3_open_v2(db_path, &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL);
    if (rc != SQLITE_OK || !db) {
        orbis_log_add("AUTOSYNC", "savedata.db: sqlite3_open falhou (%s): %s",
                      db_path, db ? sqlite3_errmsg(db) : "oom");
        if (db) sqlite3_close(db);
        return -1;
    }

    (void)sqlite3_busy_timeout(db, 5000);

    char *errmsg = NULL;
    rc = sqlite3_exec(db, SAVEDATA_SCHEMA_SQL, NULL, NULL, &errmsg);
    if (rc != SQLITE_OK) {
        orbis_log_add("AUTOSYNC", "savedata.db: erro ao garantir schema: %s", errmsg ? errmsg : "?");
        sqlite3_free(errmsg);
        sqlite3_close(db);
        return -1;
    }

    time_t now = time(NULL);
    struct tm gmt;
    if (!gmtime_r(&now, &gmt)) {
        sqlite3_close(db);
        return -1;
    }
    char mtime[32];
    strftime(mtime, sizeof(mtime), "%Y-%m-%dT%H:%M:%S.00Z", &gmt);

    char aid_hex[20];
    snprintf(aid_hex, sizeof(aid_hex), "%016llx", (unsigned long long)account_id_u64);

    const char *mt = (main_title && main_title[0]) ? main_title : title_id;
    const char *st = sub_title ? sub_title : "";
    const char *dt = detail ? detail : "";

    /* Check if row exists */
    sqlite3_stmt *stmt = NULL;
    int64_t existing_id = -1;
    rc = sqlite3_prepare_v2(
        db,
        "SELECT id FROM savedata WHERE title_id=?1 AND dir_name=?2 LIMIT 1;",
        -1, &stmt, NULL);
    if (rc == SQLITE_OK && stmt) {
        sqlite3_bind_text(stmt, 1, title_id, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 2, dir_name, -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            existing_id = sqlite3_column_int64(stmt, 0);
        }
        sqlite3_finalize(stmt);
        stmt = NULL;
    } else {
        if (stmt) sqlite3_finalize(stmt);
        orbis_log_add("AUTOSYNC", "savedata.db: prepare SELECT falhou: %s", sqlite3_errmsg(db));
        sqlite3_close(db);
        return -1;
    }

    if (existing_id >= 0) {
        rc = sqlite3_prepare_v2(
            db,
            "UPDATE savedata SET main_title=?1, sub_title=?2, detail=?3, tmp_dir_name='', "
            "is_broken=0, blocks=?4, free_blocks=?5, size_kib=?6, mtime=?7, fake_broken=0, "
            "account_id=?8, user_id=?9, faked_owner=0, game_title_id=?10, "
            "account_id_in_usb_path=?11 WHERE id=?12;",
            -1, &stmt, NULL);
        if (rc != SQLITE_OK || !stmt) {
            orbis_log_add("AUTOSYNC", "savedata.db: prepare UPDATE falhou: %s", sqlite3_errmsg(db));
            sqlite3_close(db);
            return -1;
        }
        sqlite3_bind_text(stmt, 1, mt, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 2, st, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 3, dt, -1, SQLITE_STATIC);
        sqlite3_bind_int64(stmt, 4, (sqlite3_int64)blocks);
        sqlite3_bind_int64(stmt, 5, (sqlite3_int64)free_blocks);
        sqlite3_bind_int64(stmt, 6, (sqlite3_int64)size_kib);
        sqlite3_bind_text(stmt, 7, mtime, -1, SQLITE_STATIC);
        sqlite3_bind_int64(stmt, 8, (sqlite3_int64)account_id_u64);
        sqlite3_bind_int64(stmt, 9, (sqlite3_int64)user_id_num);
        sqlite3_bind_text(stmt, 10, title_id, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 11, aid_hex, -1, SQLITE_STATIC);
        sqlite3_bind_int64(stmt, 12, (sqlite3_int64)existing_id);
    } else {
        rc = sqlite3_prepare_v2(
            db,
            "INSERT INTO savedata("
            "title_id, dir_name, main_title, sub_title, detail, tmp_dir_name, "
            "is_broken, user_param, blocks, free_blocks, size_kib, mtime, fake_broken, "
            "account_id, user_id, faked_owner, cloud_icon_url, cloud_revision, "
            "game_title_id, account_id_in_usb_path"
            ") VALUES(?1, ?2, ?3, ?4, ?5, '', 0, 0, ?6, ?7, ?8, ?9, 0, ?10, ?11, 0, '', 0, ?12, ?13);",
            -1, &stmt, NULL);
        if (rc != SQLITE_OK || !stmt) {
            orbis_log_add("AUTOSYNC", "savedata.db: prepare INSERT falhou: %s", sqlite3_errmsg(db));
            sqlite3_close(db);
            return -1;
        }
        sqlite3_bind_text(stmt, 1, title_id, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 2, dir_name, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 3, mt, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 4, st, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 5, dt, -1, SQLITE_STATIC);
        sqlite3_bind_int64(stmt, 6, (sqlite3_int64)blocks);
        sqlite3_bind_int64(stmt, 7, (sqlite3_int64)free_blocks);
        sqlite3_bind_int64(stmt, 8, (sqlite3_int64)size_kib);
        sqlite3_bind_text(stmt, 9, mtime, -1, SQLITE_STATIC);
        sqlite3_bind_int64(stmt, 10, (sqlite3_int64)account_id_u64);
        sqlite3_bind_int64(stmt, 11, (sqlite3_int64)user_id_num);
        sqlite3_bind_text(stmt, 12, title_id, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 13, aid_hex, -1, SQLITE_STATIC);
    }

    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        orbis_log_add("AUTOSYNC", "savedata.db: upsert falhou (%s/%s/%s): %s",
                      user_hex, title_id, dir_name, sqlite3_errmsg(db));
        sqlite3_close(db);
        return -1;
    }

    sqlite3_close(db);
    orbis_log_add("AUTOSYNC", "savedata.db %s: %s/%s/%s (blocks=%llu, aid=%s)",
                  existing_id >= 0 ? "UPDATE" : "INSERT",
                  user_hex, title_id, dir_name,
                  (unsigned long long)blocks, aid_hex);
    return 0;
}

/* ---------- Platform implementation ---------- */

#ifdef HOST_SIM

static int mock_copy_file(const char *src, const char *dst) {
    int in = open(src, O_RDONLY | O_NOFOLLOW);
    if (in < 0) return -1;
    int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (out < 0) { close(in); return -1; }
    uint8_t buf[8192];
    ssize_t r;
    while ((r = read(in, buf, sizeof(buf))) > 0) {
        ssize_t off = 0;
        while (off < r) {
            ssize_t w = write(out, buf + off, (size_t)(r - off));
            if (w <= 0) { close(in); close(out); return -1; }
            off += w;
        }
    }
    close(in);
    close(out);
    return (r == 0) ? 0 : -1;
}

static int mock_copy_dir(const char *src, const char *dst) {
    DIR *d = opendir(src);
    if (!d) return -1;
    if (pfs_mkdir_p(dst, 0755) != 0) { closedir(d); return -1; }
    int rc = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char sp[PFS_PATH_MAX], dp[PFS_PATH_MAX];
        snprintf(sp, sizeof(sp), "%s/%s", src, ent->d_name);
        snprintf(dp, sizeof(dp), "%s/%s", dst, ent->d_name);
        struct stat st;
        if (lstat(sp, &st) != 0 || S_ISLNK(st.st_mode)) continue;
        if (S_ISDIR(st.st_mode)) {
            if (mock_copy_dir(sp, dp) != 0) { rc = -1; break; }
        } else if (S_ISREG(st.st_mode)) {
            if (mock_copy_file(sp, dp) != 0) { rc = -1; break; }
        }
    }
    closedir(d);
    return rc;
}

static void mock_rm_rf(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return;
    if (!S_ISDIR(st.st_mode)) { unlink(path); return; }
    DIR *d = opendir(path);
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) {
            if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
            char c[PFS_PATH_MAX];
            snprintf(c, sizeof(c), "%s/%s", path, ent->d_name);
            mock_rm_rf(c);
        }
        closedir(d);
    }
    rmdir(path);
}

static char g_mock_src[PFS_PATH_MAX] = "";
static char g_mock_mnt[PFS_PATH_MAX] = "";
static pthread_mutex_t g_mock_lock = PTHREAD_MUTEX_INITIALIZER;

int ps4_pfs_is_available(void) {
    const char *env = getenv("ORBIS_MOCK_PFS");
    return (env && strcmp(env, "1") == 0) ? 1 : 0;
}

int ps4_pfs_mount(const char *user_hex, const char *title_id, const char *dir_name,
                  bool read_only, char *out_mount_path, size_t mount_cap,
                  int *out_handle) {
    (void)read_only;
    if (!ps4_pfs_is_available()) return -1;
    if (!ps4_pfs_slot_exists(user_hex, title_id, dir_name)) return -1;

    char vp[PFS_PATH_MAX], mroot[PFS_PATH_MAX], mp[PFS_PATH_MAX];
    pfs_volume_path_existing(user_hex, title_id, dir_name, vp, sizeof(vp));
    struct stat vst;
    if (lstat(vp, &vst) != 0 || !S_ISDIR(vst.st_mode)) return -1;

    pfs_mount_root(mroot, sizeof(mroot));
    if (pfs_mkdir_p(mroot, 0700) != 0) return -1;
    snprintf(mp, sizeof(mp), "%s/%s_%s_%s", mroot, user_hex, title_id, dir_name);
    mock_rm_rf(mp);
    if (mock_copy_dir(vp, mp) != 0) {
        mock_rm_rf(mp);
        return -1;
    }

    pthread_mutex_lock(&g_mock_lock);
    snprintf(g_mock_src, sizeof(g_mock_src), "%s", vp);
    snprintf(g_mock_mnt, sizeof(g_mock_mnt), "%s", mp);
    pthread_mutex_unlock(&g_mock_lock);

    snprintf(out_mount_path, mount_cap, "%s", mp);
    if (out_handle) *out_handle = 1;
    return 0;
}

int ps4_pfs_umount(const char *mount_path, int handle, bool commit_changes) {
    (void)handle;
    if (!mount_path || mount_path[0] == '\0') return -1;
    int rc = 0;
    pthread_mutex_lock(&g_mock_lock);
    if (commit_changes && g_mock_src[0] != '\0' && strcmp(g_mock_mnt, mount_path) == 0) {
        mock_rm_rf(g_mock_src);
        rc = mock_copy_dir(mount_path, g_mock_src);
    }
    if (strcmp(g_mock_mnt, mount_path) == 0) {
        g_mock_src[0] = '\0';
        g_mock_mnt[0] = '\0';
    }
    pthread_mutex_unlock(&g_mock_lock);
    mock_rm_rf(mount_path);
    return rc;
}

int ps4_pfs_create_save(const char *user_hex, const char *title_id,
                        const char *dir_name, uint64_t blocks) {
    (void)blocks;
    if (!ps4_pfs_is_available()) return -1;
    if (!pfs_valid_user_hex(user_hex) || !pfs_valid_title_id(title_id) ||
        !pfs_valid_dir_name(dir_name)) {
        return -1;
    }
    char sdir[PFS_PATH_MAX], kp[PFS_PATH_MAX], vp[PFS_PATH_MAX];
    pfs_save_dir(user_hex, title_id, sdir, sizeof(sdir));
    if (pfs_mkdir_p(sdir, 0700) != 0) return -1;

    pfs_key_path(user_hex, title_id, dir_name, kp, sizeof(kp));
    snprintf(vp, sizeof(vp), "%s/sdimg_%s", sdir, dir_name);
    if (pfs_mkdir_p(vp, 0755) != 0) return -1;

    uint8_t fake_key[PFS_ENC_SEALEDKEY_LEN];
    memset(fake_key, 0, sizeof(fake_key));
    memcpy(fake_key, "pfsSKKey", 8);
    int fd = open(kp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (fd < 0) return -1;
    ssize_t w = write(fd, fake_key, sizeof(fake_key));
    close(fd);
    return (w == (ssize_t)sizeof(fake_key)) ? 0 : -1;
}

int ps4_pfs_get_open_psid(uint8_t out_psid[16]) {
    (void)out_psid;
    return -1;
}

#else /* Real PS4 */

extern int32_t sceKernelLoadStartModule(const char *path, size_t args, const void *argp,
                                        uint32_t flags, const void *opt, int32_t *res);
extern int32_t sceKernelDlsym(int32_t handle, const char *sym, void **addr);

typedef struct {
    int32_t blockSize;
    uint8_t idk[2];
    uint8_t extra[58];
} PfsCreateOpt;

typedef struct {
    uint8_t readOnly;
    uint8_t pad[7];
    const char *budgetid;
    uint8_t extra[48];
} PfsMountOpt;

typedef struct {
    uint8_t dummy;
    uint8_t extra[63];
} PfsUmountOpt;

typedef int (*fn_init_create_t)(PfsCreateOpt *);
typedef int (*fn_create_img_t)(PfsCreateOpt *, const char *, int, uint64_t, uint8_t *);
typedef int (*fn_ufs_alloc_t)(int, uint64_t, uint64_t, int);
typedef int (*fn_init_mount_t)(PfsMountOpt *);
typedef int (*fn_mount_t)(PfsMountOpt *, const char *, const char *, uint8_t *);
typedef int (*fn_init_umount_t)(PfsUmountOpt *);
typedef int (*fn_umount_t)(PfsUmountOpt *, const char *, int, int);

static pthread_mutex_t  g_pfs_lock = PTHREAD_MUTEX_INITIALIZER;
static int              g_pfs_init_state = 0; /* 0=untested, 1=ok, -1=failed */
static fn_init_create_t g_init_create = NULL;
static fn_create_img_t  g_create_img  = NULL;
static fn_ufs_alloc_t   g_ufs_alloc   = NULL;
static fn_init_mount_t  g_init_mount  = NULL;
static fn_mount_t       g_mount       = NULL;
static fn_init_umount_t g_init_umount = NULL;
static fn_umount_t      g_umount      = NULL;

static int pfs_ensure_loaded(void) {
    pthread_mutex_lock(&g_pfs_lock);
    if (g_pfs_init_state != 0) {
        int st = g_pfs_init_state;
        pthread_mutex_unlock(&g_pfs_lock);
        return (st == 1) ? 0 : -1;
    }

    int sbl = open("/dev/sbl_srv", O_RDWR);
    if (sbl < 0) {
        orbis_log_add("AUTOSYNC", "PFS nativo indisponivel: open(/dev/sbl_srv) errno=%d", errno);
        g_pfs_init_state = -1;
        pthread_mutex_unlock(&g_pfs_lock);
        return -1;
    }
    close(sbl);

    int32_t mod_res = 0;
    int32_t mod = sceKernelLoadStartModule("/system/priv/lib/libSceFsInternalForVsh.sprx",
                                           0, NULL, 0, NULL, &mod_res);
    if (mod < 0) {
        orbis_log_add("AUTOSYNC", "PFS nativo: falha ao carregar libSceFsInternalForVsh.sprx (0x%x)", (unsigned)mod);
        g_pfs_init_state = -1;
        pthread_mutex_unlock(&g_pfs_lock);
        return -1;
    }

    (void)sceKernelDlsym(mod, "sceFsInitCreatePfsSaveDataOpt", (void **)&g_init_create);
    (void)sceKernelDlsym(mod, "sceFsCreatePfsSaveDataImage",   (void **)&g_create_img);
    (void)sceKernelDlsym(mod, "sceFsUfsAllocateSaveData",      (void **)&g_ufs_alloc);
    (void)sceKernelDlsym(mod, "sceFsInitMountSaveDataOpt",     (void **)&g_init_mount);
    (void)sceKernelDlsym(mod, "sceFsMountSaveData",            (void **)&g_mount);
    (void)sceKernelDlsym(mod, "sceFsInitUmountSaveDataOpt",    (void **)&g_init_umount);
    (void)sceKernelDlsym(mod, "sceFsUmountSaveData",           (void **)&g_umount);

    if (!g_init_create || !g_create_img || !g_ufs_alloc ||
        !g_init_mount || !g_mount || !g_init_umount || !g_umount) {
        orbis_log_add("AUTOSYNC", "PFS nativo: simbolos ausentes em libSceFsInternalForVsh.sprx");
        g_pfs_init_state = -1;
        pthread_mutex_unlock(&g_pfs_lock);
        return -1;
    }

    g_pfs_init_state = 1;
    orbis_log_add("AUTOSYNC", "PFS nativo inicializado (/dev/sbl_srv + libSceFsInternalForVsh.sprx)");
    pthread_mutex_unlock(&g_pfs_lock);
    return 0;
}

static int pfs_decrypt_sealed_key(const uint8_t enc_key[PFS_ENC_SEALEDKEY_LEN],
                                  uint8_t dec_key[PFS_DEC_SEALEDKEY_LEN]) {
    int fd = open("/dev/sbl_srv", O_RDWR);
    if (fd < 0) return -1;

    uint8_t data[0x100];
    memset(data, 0, sizeof(data));
    memcpy(data, enc_key, PFS_ENC_SEALEDKEY_LEN);

    int rc = ioctl(fd, PFS_IOCTL_SBL_DEC_KEY, data);
    close(fd);
    if (rc != 0) {
        orbis_log_add("AUTOSYNC", "PFS: ioctl DEC falhou (rc=%d errno=%d)", rc, errno);
        return -1;
    }

    int nonzero = 0;
    for (size_t i = 0; i < PFS_DEC_SEALEDKEY_LEN; i++) {
        if (data[PFS_ENC_SEALEDKEY_LEN + i] != 0) { nonzero = 1; break; }
    }
    if (!nonzero) return -1;

    memcpy(dec_key, data + PFS_ENC_SEALEDKEY_LEN, PFS_DEC_SEALEDKEY_LEN);
    return 0;
}

static int pfs_generate_sealed_key(uint8_t enc_key[PFS_ENC_SEALEDKEY_LEN]) {
    int fd = open("/dev/sbl_srv", O_RDWR);
    if (fd < 0) return -1;

    uint8_t data[0x100];
    memset(data, 0, sizeof(data));

    int rc = ioctl(fd, PFS_IOCTL_SBL_GEN_KEY, data);
    close(fd);
    if (rc != 0) {
        orbis_log_add("AUTOSYNC", "PFS: ioctl GEN falhou (rc=%d errno=%d)", rc, errno);
        return -1;
    }

    memcpy(enc_key, data, PFS_ENC_SEALEDKEY_LEN);
    return 0;
}

static int pfs_decrypt_key_file(const char *key_path, uint8_t dec_key[PFS_DEC_SEALEDKEY_LEN]) {
    int fd = open(key_path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return -1;
    uint8_t enc_key[PFS_ENC_SEALEDKEY_LEN];
    ssize_t r = read(fd, enc_key, sizeof(enc_key));
    close(fd);
    if (r != (ssize_t)sizeof(enc_key)) return -1;
    return pfs_decrypt_sealed_key(enc_key, dec_key);
}

int ps4_pfs_is_available(void) {
    return (pfs_ensure_loaded() == 0) ? 1 : 0;
}

int ps4_pfs_mount(const char *user_hex, const char *title_id, const char *dir_name,
                  bool read_only, char *out_mount_path, size_t mount_cap,
                  int *out_handle) {
    if (!out_mount_path || mount_cap < 64) return -1;
    out_mount_path[0] = '\0';
    if (out_handle) *out_handle = 0;

    if (!pfs_valid_user_hex(user_hex) || !pfs_valid_title_id(title_id) ||
        !pfs_valid_dir_name(dir_name)) {
        return -1;
    }
    if (pfs_ensure_loaded() != 0) return -1;

    char kp[PFS_PATH_MAX], vp[PFS_PATH_MAX];
    pfs_key_path(user_hex, title_id, dir_name, kp, sizeof(kp));
    pfs_volume_path_existing(user_hex, title_id, dir_name, vp, sizeof(vp));

    struct stat kst, vst;
    if (lstat(kp, &kst) != 0 || !S_ISREG(kst.st_mode) || kst.st_size != PFS_ENC_SEALEDKEY_LEN) {
        orbis_log_add("AUTOSYNC", "PFS mount: chave ausente/invalida %s", kp);
        return -1;
    }
    if (lstat(vp, &vst) != 0 || S_ISLNK(vst.st_mode)) {
        orbis_log_add("AUTOSYNC", "PFS mount: imagem ausente/invalida %s", vp);
        return -1;
    }

    uint8_t dec_key[PFS_DEC_SEALEDKEY_LEN];
    if (pfs_decrypt_key_file(kp, dec_key) != 0) {
        orbis_log_add("AUTOSYNC", "PFS mount: falha ao descriptografar %s", kp);
        return -1;
    }

    char mroot[PFS_PATH_MAX], mp[PFS_PATH_MAX];
    pfs_mount_root(mroot, sizeof(mroot));
    if (pfs_mkdir_p(mroot, 0700) != 0) return -1;
    int mn = snprintf(mp, sizeof(mp), "%s/%s_%s_%s", mroot, user_hex, title_id, dir_name);
    if (mn < 0 || (size_t)mn >= sizeof(mp)) return -1;

    (void)rmdir(mp);
    if (mkdir(mp, 0700) != 0 && errno != EEXIST) {
        orbis_log_add("AUTOSYNC", "PFS mount: mkdir(%s) errno=%d", mp, errno);
        return -1;
    }

    PfsMountOpt opt;
    memset(&opt, 0, sizeof(opt));
    g_init_mount(&opt);
    opt.readOnly = read_only ? 1 : 0;
    opt.budgetid = "system";

    int handle = g_mount(&opt, vp, mp, dec_key);
    memset(dec_key, 0, sizeof(dec_key));
    if (handle < 0) {
        orbis_log_add("AUTOSYNC", "PFS mount: sceFsMountSaveData(%s) falhou (0x%x)", vp, (unsigned)handle);
        (void)rmdir(mp);
        return -1;
    }

    snprintf(out_mount_path, mount_cap, "%s", mp);
    if (out_handle) *out_handle = handle;
    return 0;
}

int ps4_pfs_umount(const char *mount_path, int handle, bool commit_changes) {
    (void)commit_changes;
    if (!mount_path || mount_path[0] == '\0') return -1;
    if (pfs_ensure_loaded() != 0) return -1;

    PfsUmountOpt uopt;
    memset(&uopt, 0, sizeof(uopt));
    g_init_umount(&uopt);

    int ur = g_umount(&uopt, mount_path, handle, 0);
    if (ur < 0 && handle != 0) {
        ur = g_umount(&uopt, mount_path, 0, 0);
    }
    if (ur < 0) {
        orbis_log_add("AUTOSYNC", "PFS umount(%s, h=%d) falhou (0x%x)", mount_path, handle, (unsigned)ur);
    }
    (void)rmdir(mount_path);
    return (ur >= 0) ? 0 : -1;
}

int ps4_pfs_create_save(const char *user_hex, const char *title_id,
                        const char *dir_name, uint64_t blocks) {
    if (!pfs_valid_user_hex(user_hex) || !pfs_valid_title_id(title_id) ||
        !pfs_valid_dir_name(dir_name)) {
        return -1;
    }
    if (pfs_ensure_loaded() != 0) return -1;

    if (blocks < PFS_MIN_BLOCKS) blocks = PFS_MIN_BLOCKS;
    if (blocks > PFS_MAX_BLOCKS) blocks = PFS_MAX_BLOCKS;
    uint64_t volume_size = blocks << 15; /* 32 KiB per block */

    char sdir[PFS_PATH_MAX], kp[PFS_PATH_MAX], vp[PFS_PATH_MAX];
    pfs_save_dir(user_hex, title_id, sdir, sizeof(sdir));
    if (pfs_mkdir_p(sdir, 0700) != 0) {
        orbis_log_add("AUTOSYNC", "PFS create: falha mkdir_p(%s) errno=%d", sdir, errno);
        return -1;
    }

    pfs_key_path(user_hex, title_id, dir_name, kp, sizeof(kp));
    snprintf(vp, sizeof(vp), "%s/sdimg_%s", sdir, dir_name);

    uint8_t enc_key[PFS_ENC_SEALEDKEY_LEN];
    uint8_t dec_key[PFS_DEC_SEALEDKEY_LEN];
    if (pfs_generate_sealed_key(enc_key) != 0) return -1;
    if (pfs_decrypt_sealed_key(enc_key, dec_key) != 0) return -1;

    int kfd = open(kp, O_CREAT | O_TRUNC | O_WRONLY | O_NOFOLLOW, 0644);
    if (kfd < 0) {
        memset(dec_key, 0, sizeof(dec_key));
        return -1;
    }
    ssize_t kw = write(kfd, enc_key, sizeof(enc_key));
    int kfs = (kw == (ssize_t)sizeof(enc_key)) ? fsync(kfd) : -1;
    close(kfd);
    if (kw != (ssize_t)sizeof(enc_key) || kfs != 0) {
        memset(dec_key, 0, sizeof(dec_key));
        unlink(kp);
        return -1;
    }

    int vfd = open(vp, O_CREAT | O_TRUNC | O_WRONLY | O_NOFOLLOW, 0644);
    if (vfd < 0) {
        memset(dec_key, 0, sizeof(dec_key));
        unlink(kp);
        return -1;
    }
    int arc = g_ufs_alloc(vfd, volume_size, 0, 0);
    close(vfd);
    if (arc < 0) {
        orbis_log_add("AUTOSYNC", "PFS create: sceFsUfsAllocateSaveData falhou (0x%x)", (unsigned)arc);
        memset(dec_key, 0, sizeof(dec_key));
        unlink(vp);
        unlink(kp);
        return -1;
    }

    PfsCreateOpt copt;
    memset(&copt, 0, sizeof(copt));
    if (g_init_create(&copt) < 0) {
        memset(dec_key, 0, sizeof(dec_key));
        unlink(vp);
        unlink(kp);
        return -1;
    }

    int crc = g_create_img(&copt, vp, 0, volume_size, dec_key);
    memset(dec_key, 0, sizeof(dec_key));
    if (crc < 0) {
        orbis_log_add("AUTOSYNC", "PFS create: sceFsCreatePfsSaveDataImage falhou (0x%x)", (unsigned)crc);
        unlink(vp);
        unlink(kp);
        return -1;
    }

    int sfd = open(vp, O_RDONLY | O_NOFOLLOW);
    if (sfd >= 0) {
        (void)fsync(sfd);
        close(sfd);
    }

    orbis_log_add("AUTOSYNC", "PFS create OK: %s/%s/%s (blocks=%llu, bytes=%llu)",
                  user_hex, title_id, dir_name,
                  (unsigned long long)blocks, (unsigned long long)volume_size);
    return 0;
}

typedef int (*fn_get_open_psid_t)(uint8_t out[16]);

int ps4_pfs_get_open_psid(uint8_t out_psid[16]) {
    if (!out_psid) return -1;
    memset(out_psid, 0, 16);
    int32_t mod_res = 0;
    int32_t kmod = sceKernelLoadStartModule("/system/common/lib/libkernel.sprx",
                                            0, NULL, 0, NULL, &mod_res);
    if (kmod < 0) return -1;
    fn_get_open_psid_t fn = NULL;
    if (sceKernelDlsym(kmod, "sceKernelGetOpenPsId", (void **)&fn) != 0 || !fn) {
        return -1;
    }
    if (fn(out_psid) != 0) {
        return -1;
    }
    return 0;
}

#endif /* HOST_SIM */
