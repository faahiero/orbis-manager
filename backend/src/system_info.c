#include "system_info.h"
#include "log.h"
#include "ps4_pfs.h"
#include "orbis_common.h"

#include <sys/types.h>
#include <sys/socket.h>
#include <sys/mount.h>
#include <sys/stat.h>
#ifdef __linux__
#include <sys/statvfs.h>
#include <mntent.h>
#else
#include <sys/sysctl.h>
#endif
#ifndef HOST_SIM
#include <sys/user.h>
#endif
#include <arpa/inet.h>
#include <net/if.h>
#include <netinet/in.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define MAX_PROCS  256
#define TOP_PROCS  20
#define MAX_DISKS  8
#define MAX_APPS   64
#define MAX_MEDIA  64
#define MAX_SAVES  64

#ifndef HOST_SIM
typedef struct app_info {
    uint32_t app_id;
    uint64_t unknown1;
    char     title_id[14];
    char     unknown2[0x3c];
} app_info_t;

int sceKernelGetAppInfo(pid_t pid, app_info_t *info);

static void *fetch_kinfo_procs(size_t *out_size) {
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0 };
    if (out_size) *out_size = 0;

    for (int attempt = 0; attempt < 4; attempt++) {
        size_t buf_size = 0;
        if (sysctl(mib, 4, NULL, &buf_size, NULL, 0) != 0 || buf_size == 0) {
            return NULL;
        }
        size_t alloc_size = buf_size + (buf_size / 4) + 4096;
        void *kbuf = malloc(alloc_size);
        if (!kbuf) return NULL;
        buf_size = alloc_size;
        if (sysctl(mib, 4, kbuf, &buf_size, NULL, 0) == 0) {
            if (out_size) *out_size = buf_size;
            return kbuf;
        }
        int err = errno;
        free(kbuf);
        if (err != ENOMEM) return NULL;
    }
    return NULL;
}

static void select_active_title_from_kbuf(const void *kbuf, size_t buf_size, char *out, size_t out_len) {
    snprintf(out, out_len, "Menu / XMB");
    if (!kbuf || buf_size == 0 || out_len == 0) return;

    for (size_t pos = 0; pos < buf_size; ) {
        const struct kinfo_proc *ki = (const struct kinfo_proc *)((const char *)kbuf + pos);
        if (ki->ki_structsize <= 0) break;
        pos += (size_t)ki->ki_structsize;
        app_info_t appinfo;
        memset(&appinfo, 0, sizeof(appinfo));
        if (sceKernelGetAppInfo(ki->ki_pid, &appinfo) == 0 &&
            strncmp(appinfo.title_id, "CUSA", 4) == 0) {
            snprintf(out, out_len, "%s", appinfo.title_id);
            break;
        }
    }
}

typedef struct {
    int    pid;
    double mem_mb;
    char   name[32];
    char   title_id[16];
} proc_entry_t;

static int cmp_proc_desc(const void *a, const void *b) {
    const proc_entry_t *pa = (const proc_entry_t *)a;
    const proc_entry_t *pb = (const proc_entry_t *)b;
    if (pb->mem_mb > pa->mem_mb) return 1;
    if (pb->mem_mb < pa->mem_mb) return -1;
    return 0;
}

static uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t rd_le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static void parse_param_sfo(const char *path, char *title_out, size_t title_len,
                            char *ver_out, size_t ver_len,
                            char *cat_out, size_t cat_len,
                            char *fw_out, size_t fw_len) {
    snprintf(title_out, title_len, "Unknown");
    snprintf(ver_out, ver_len, "1.00");
    if (cat_out && cat_len > 0) cat_out[0] = '\0';
    if (fw_out && fw_len > 0) fw_out[0] = '\0';

    FILE *fp = fopen(path, "rb");
    if (!fp) return;

    uint8_t buf[16384];
    size_t n = fread(buf, 1, sizeof(buf), fp);
    fclose(fp);
    if (n < 20) return;
    if (buf[0] != 0x00 || buf[1] != 'P' || buf[2] != 'S' || buf[3] != 'F') return;

    uint32_t key_off = rd_le32(buf + 8);
    uint32_t val_off = rd_le32(buf + 12);
    uint32_t count   = rd_le32(buf + 16);

    for (uint32_t i = 0; i < count; i++) {
        size_t ent = 20 + (size_t)i * 16;
        if (ent + 16 > n) break;
        uint16_t k_rel = rd_le16(buf + ent);
        uint16_t fmt   = rd_le16(buf + ent + 2);
        uint32_t v_len = rd_le32(buf + ent + 4);
        uint32_t v_rel = rd_le32(buf + ent + 12);

        size_t k_pos = (size_t)key_off + (size_t)k_rel;
        size_t v_pos = (size_t)val_off + (size_t)v_rel;
        if (k_pos >= n || v_pos >= n) continue;

        /* Ensure key string is null-terminated within buffer bounds */
        if (memchr(buf + k_pos, '\0', n - k_pos) == NULL) continue;
        const char *key = (const char *)(buf + k_pos);
        const char *val = (const char *)(buf + v_pos);

        if (fmt == 0x0204 && v_len > 0 && v_len <= n - v_pos) {
            if (strcmp(key, "TITLE") == 0) {
                snprintf(title_out, title_len, "%.*s", (int)v_len, val);
            } else if (strcmp(key, "APP_VER") == 0 || strcmp(key, "VERSION") == 0) {
                snprintf(ver_out, ver_len, "%.*s", (int)v_len, val);
            } else if (cat_out && cat_len > 0 && strcmp(key, "CATEGORY") == 0) {
                snprintf(cat_out, cat_len, "%.*s", (int)v_len, val);
            }
        } else if (fw_out && fw_len > 0 && fmt == 0x0404 && v_len >= 4 && v_pos + 4 <= n &&
                   strcmp(key, "SYSTEM_VER") == 0) {
            uint32_t raw = rd_le32(buf + v_pos);
            uint32_t maj = (raw >> 24) & 0xFFu;
            uint32_t min = (raw >> 16) & 0xFFu;
            if (raw > 0) {
                snprintf(fw_out, fw_len, "%x.%02x", maj, min);
            }
        }
    }
}
#endif

void sys_get_local_ip(char *out, size_t out_len) {
    struct ifaddrs *ifaddr = NULL;
    snprintf(out, out_len, "0.0.0.0");
    if (getifaddrs(&ifaddr) != 0) return;

    for (struct ifaddrs *ifa = ifaddr; ifa != NULL; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
        if (ifa->ifa_flags & IFF_LOOPBACK) continue;
        struct sockaddr_in *sa = (struct sockaddr_in *)ifa->ifa_addr;
        char ip_buf[INET_ADDRSTRLEN];
        if (inet_ntop(AF_INET, &sa->sin_addr, ip_buf, sizeof(ip_buf)) && strcmp(ip_buf, "0.0.0.0") != 0) {
            snprintf(out, out_len, "%s", ip_buf);
            break;
        }
    }
    freeifaddrs(ifaddr);
}

static pthread_mutex_t g_mnt_lock = PTHREAD_MUTEX_INITIALIZER;

void sys_append_disks_json(strbuf_t *sb) {
    pthread_mutex_lock(&g_mnt_lock);
    int added = 0;
    double div_gb = 1024.0 * 1024.0 * 1024.0;

    sb_appendf(sb, "[");
#ifdef __linux__
    FILE *mtab = setmntent("/proc/mounts", "r");
    if (mtab) {
        struct mntent *ent;
        while ((ent = getmntent(mtab)) != NULL && added < MAX_DISKS) {
            if (strcmp(ent->mnt_type, "proc") == 0 || strcmp(ent->mnt_type, "sysfs") == 0 ||
                strcmp(ent->mnt_type, "devtmpfs") == 0 || strcmp(ent->mnt_type, "tmpfs") == 0 ||
                strcmp(ent->mnt_type, "devpts") == 0 || strcmp(ent->mnt_type, "cgroup2") == 0 ||
                strcmp(ent->mnt_type, "overlay") == 0 || strcmp(ent->mnt_type, "squashfs") == 0) {
                continue;
            }
            struct statvfs vfs;
            if (statvfs(ent->mnt_dir, &vfs) != 0 || vfs.f_blocks == 0) continue;
            double total_gb = ((double)vfs.f_blocks * (double)vfs.f_frsize) / div_gb;
            double free_gb  = ((double)vfs.f_bavail * (double)vfs.f_frsize) / div_gb;
            if (total_gb < 0.05) continue;
            if (free_gb < 0.0) free_gb = 0.0;
            double used_pct = ((total_gb - free_gb) / total_gb) * 100.0;
            if (used_pct < 0.0) used_pct = 0.0;
            if (used_pct > 100.0) used_pct = 100.0;

            char esc_mount[128], esc_fs[32];
            json_escape(ent->mnt_dir, esc_mount, sizeof(esc_mount));
            json_escape(ent->mnt_type, esc_fs, sizeof(esc_fs));
            sb_appendf(
                sb,
                "%s{\"mount\":\"%s\",\"fs\":\"%s\",\"free_gb\":%.2f,\"total_gb\":%.2f,\"used_pct\":%.1f}",
                added > 0 ? "," : "",
                esc_mount, esc_fs, free_gb, total_gb, used_pct
            );
            added++;
        }
        endmntent(mtab);
    }
#else
    struct statfs *mnt = NULL;
    int nitems = getmntinfo(&mnt, MNT_WAIT);
    for (int i = 0; i < nitems && added < MAX_DISKS; i++) {
        if (mnt[i].f_blocks == 0) continue;
        if (strcmp(mnt[i].f_fstypename, "devfs") == 0 ||
            strcmp(mnt[i].f_fstypename, "procfs") == 0) continue;

        double total_gb = ((double)mnt[i].f_blocks * (double)mnt[i].f_bsize) / div_gb;
        double free_gb  = ((double)mnt[i].f_bavail * (double)mnt[i].f_bsize) / div_gb;
        if (total_gb < 0.05) continue;
        if (free_gb < 0.0) free_gb = 0.0;

        double used_pct = ((total_gb - free_gb) / total_gb) * 100.0;
        if (used_pct < 0.0) used_pct = 0.0;
        if (used_pct > 100.0) used_pct = 100.0;

        char esc_mount[128], esc_fs[32];
        json_escape(mnt[i].f_mntonname, esc_mount, sizeof(esc_mount));
        json_escape(mnt[i].f_fstypename, esc_fs, sizeof(esc_fs));

        sb_appendf(
            sb,
            "%s{\"mount\":\"%s\",\"fs\":\"%s\",\"free_gb\":%.2f,\"total_gb\":%.2f,\"used_pct\":%.1f}",
            added > 0 ? "," : "",
            esc_mount, esc_fs, free_gb, total_gb, used_pct
        );
        added++;
    }
#endif
    sb_appendf(sb, "]");
    pthread_mutex_unlock(&g_mnt_lock);
}

void sys_append_processes_json(strbuf_t *sb, char *active_title, size_t title_len, int *proc_count, double *used_mem_mb) {
    snprintf(active_title, title_len, "Menu / XMB");
    *proc_count = 0;
    if (used_mem_mb) *used_mem_mb = 0.0;

#ifdef HOST_SIM
    static const struct { int pid; double mem; const char *name; const char *tid; } sim[] = {
        { 142, 1842.5, "eboot.bin", "CUSA00001" },
        {  38,  412.0, "SceShellCore", "NPXS20001" },
        {  54,  218.4, "SceShellUI", "NPXS20001" },
        { 210,   12.8, "OrbisMgr-host", "-" }
    };
    *proc_count = 4;
    if (used_mem_mb) *used_mem_mb = 2485.7;
    snprintf(active_title, title_len, "CUSA00001 (Simulado)");
    sb_appendf(sb, "[");
    for (int i = 0; i < 4; i++) {
        sb_appendf(sb, "%s{\"pid\":%d,\"name\":\"%s\",\"title_id\":\"%s\",\"mem_mb\":%.1f}",
                   i > 0 ? "," : "", sim[i].pid, sim[i].name, sim[i].tid, sim[i].mem);
    }
    sb_appendf(sb, "]");
#else
    size_t buf_size = 0;
    void *kbuf = fetch_kinfo_procs(&buf_size);
    if (!kbuf) {
        sb_appendf(sb, "[]");
        return;
    }

    proc_entry_t *list = calloc(MAX_PROCS, sizeof(proc_entry_t));
    if (!list) {
        free(kbuf);
        sb_appendf(sb, "[]");
        return;
    }

    select_active_title_from_kbuf(kbuf, buf_size, active_title, title_len);

    int count = 0;
    for (size_t pos = 0; pos < buf_size; ) {
        struct kinfo_proc *ki = (struct kinfo_proc *)((char *)kbuf + pos);
        if (ki->ki_structsize <= 0) break;
        pos += (size_t)ki->ki_structsize;
        (*proc_count)++;

        app_info_t appinfo;
        memset(&appinfo, 0, sizeof(appinfo));
        (void)sceKernelGetAppInfo(ki->ki_pid, &appinfo);

        double rss_mb = ((double)ki->ki_rssize * (double)PAGE_SIZE) / (1024.0 * 1024.0);
        if (used_mem_mb) *used_mem_mb += rss_mb;

        if (count < MAX_PROCS) {
            list[count].pid = (int)ki->ki_pid;
            list[count].mem_mb = rss_mb;
            snprintf(list[count].name, sizeof(list[count].name), "%s", ki->ki_comm);
            snprintf(list[count].title_id, sizeof(list[count].title_id), "%s",
                     appinfo.title_id[0] ? appinfo.title_id : "-");
            count++;
        }
    }

    qsort(list, (size_t)count, sizeof(proc_entry_t), cmp_proc_desc);
    int limit = count < TOP_PROCS ? count : TOP_PROCS;
    sb_appendf(sb, "[");
    for (int i = 0; i < limit; i++) {
        char esc_n[64], esc_t[32];
        json_escape(list[i].name, esc_n, sizeof(esc_n));
        json_escape(list[i].title_id, esc_t, sizeof(esc_t));
        sb_appendf(sb, "%s{\"pid\":%d,\"name\":\"%s\",\"title_id\":\"%s\",\"mem_mb\":%.1f}",
                   i > 0 ? "," : "", list[i].pid, esc_n, esc_t, list[i].mem_mb);
    }
    sb_appendf(sb, "]");

    free(list);
    free(kbuf);
#endif
}

void sys_append_apps_json(strbuf_t *sb) {
#ifdef HOST_SIM
    sb_appendf(sb,
               "[{\"title_id\":\"CUSA00001\",\"title\":\"Jogo Demo PS4 Slim\",\"version\":\"01.05\",\"category\":\"gd\",\"min_fw\":\"5.05\",\"path\":\"/user/app/CUSA00001\"},"
               "{\"title_id\":\"NPXS20001\",\"title\":\"Orbis Homebrew\",\"version\":\"01.00\",\"category\":\"gd\",\"min_fw\":\"5.05\",\"path\":\"/user/app/NPXS20001\"}]");
#else
    DIR *dir = opendir("/user/app");
    sb_appendf(sb, "[");
    if (!dir) {
        sb_appendf(sb, "]");
        return;
    }

    int added = 0;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL && added < MAX_APPS) {
        if (ent->d_name[0] == '.') continue;
        char sfo[256], title[128], ver[32], cat[16], min_fw[16], app_path[256];
        snprintf(app_path, sizeof(app_path), "/user/app/%s", ent->d_name);
        snprintf(sfo, sizeof(sfo), "/user/app/%s/sce_sys/param.sfo", ent->d_name);
        if (access(sfo, R_OK) != 0) {
            snprintf(sfo, sizeof(sfo), "/system_data/priv/appmeta/%s/param.sfo", ent->d_name);
        }
        parse_param_sfo(sfo, title, sizeof(title), ver, sizeof(ver), cat, sizeof(cat), min_fw, sizeof(min_fw));

        char esc_tid[32], esc_title[256], esc_ver[64], esc_cat[32], esc_fw[32], esc_path[512];
        json_escape(ent->d_name, esc_tid, sizeof(esc_tid));
        json_escape(title, esc_title, sizeof(esc_title));
        json_escape(ver, esc_ver, sizeof(esc_ver));
        json_escape(cat[0] ? cat : "gd", esc_cat, sizeof(esc_cat));
        json_escape(min_fw, esc_fw, sizeof(esc_fw));
        json_escape(app_path, esc_path, sizeof(esc_path));
        sb_appendf(sb,
                   "%s{\"title_id\":\"%s\",\"title\":\"%s\",\"version\":\"%s\",\"category\":\"%s\",\"min_fw\":\"%s\",\"path\":\"%s\"}",
                   added > 0 ? "," : "", esc_tid, esc_title, esc_ver, esc_cat, esc_fw, esc_path);
        added++;
    }
    closedir(dir);
    sb_appendf(sb, "]");
#endif
}

static void scan_media_dir(const char *dir_path, strbuf_t *sb, int *added, int depth) {
    if (depth > 8) return;
    DIR *d = opendir(dir_path);
    if (!d) return;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && *added < MAX_MEDIA) {
        if (ent->d_name[0] == '.') continue;
        char full[512];
        snprintf(full, sizeof(full), "%s/%s", dir_path, ent->d_name);
        struct stat st;
        if (lstat(full, &st) != 0) continue;
        if (S_ISLNK(st.st_mode)) continue;
        if (S_ISDIR(st.st_mode)) {
            scan_media_dir(full, sb, added, depth + 1);
            continue;
        }
        const char *ext = strrchr(ent->d_name, '.');
        if (!ext) continue;
        int is_img = (strcasecmp(ext, ".png") == 0 || strcasecmp(ext, ".jpg") == 0 || strcasecmp(ext, ".jpeg") == 0);
        int is_vid = (strcasecmp(ext, ".mp4") == 0 || strcasecmp(ext, ".webm") == 0);
        if (!is_img && !is_vid) continue;

        char esc_name[128], esc_path[512];
        json_escape(ent->d_name, esc_name, sizeof(esc_name));
        json_escape(full, esc_path, sizeof(esc_path));
        sb_appendf(sb,
                   "%s{\"name\":\"%s\",\"path\":\"%s\",\"type\":\"%s\",\"size\":%zu}",
                   *added > 0 ? "," : "", esc_name, esc_path, is_img ? "image" : "video", (size_t)st.st_size);
        (*added)++;
    }
    closedir(d);
}

void sys_append_media_json(strbuf_t *sb) {
    sb_appendf(sb, "[");
    int added = 0;
#ifdef HOST_SIM
    scan_media_dir(".", sb, &added, 0);
#else
    scan_media_dir("/user/av_contents/photo", sb, &added, 0);
    scan_media_dir("/user/av_contents/video", sb, &added, 0);
#endif
    sb_appendf(sb, "]");
}

#ifndef HOST_SIM
static void resolve_user_name(const char *hex_id, char *out, size_t out_len);
static void resolve_title_name(const char *user_hex, const char *title_id, char *out, size_t out_len);

static int is_valid_home_user_id(const char *name) {
    if (!name || name[0] == '\0') return 0;
    size_t len = strlen(name);
    if (len > 16) return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)name[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
            return 0;
        }
    }
    return 1;
}

typedef struct {
    char id[24];
    char name[64];
} user_entry_t;

static int cmp_user_asc(const void *a, const void *b) {
    const user_entry_t *ua = (const user_entry_t *)a;
    const user_entry_t *ub = (const user_entry_t *)b;
    return strcmp(ua->id, ub->id);
}
#endif

void sys_append_users_json(strbuf_t *sb) {
    sb_appendf(sb, "[");
#ifdef HOST_SIM
    sb_appendf(sb, "{\"user\":\"10000000\",\"user_name\":\"Usuario1\"}");
#else
    DIR *hd = opendir("/user/home");
    if (!hd) {
        sb_appendf(sb, "]");
        return;
    }
    user_entry_t users[32];
    int count = 0;
    struct dirent *u;
    while ((u = readdir(hd)) != NULL && count < 32) {
        if (!is_valid_home_user_id(u->d_name)) continue;
        char full[256];
        struct stat st;
        snprintf(full, sizeof(full), "/user/home/%s", u->d_name);
        if (stat(full, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
        snprintf(users[count].id, sizeof(users[count].id), "%s", u->d_name);
        resolve_user_name(u->d_name, users[count].name, sizeof(users[count].name));
        count++;
    }
    closedir(hd);
    if (count > 1) {
        qsort(users, (size_t)count, sizeof(users[0]), cmp_user_asc);
    }
    for (int i = 0; i < count; i++) {
        char esc_u[64], esc_un[128];
        json_escape(users[i].id, esc_u, sizeof(esc_u));
        json_escape(users[i].name, esc_un, sizeof(esc_un));
        sb_appendf(sb, "%s{\"user\":\"%s\",\"user_name\":\"%s\"}",
                   i > 0 ? "," : "", esc_u, esc_un);
    }
#endif
    sb_appendf(sb, "]");
}

void sys_append_saves_json(strbuf_t *sb) {
    sb_appendf(sb, "[");
#ifdef HOST_SIM
    sb_appendf(sb,
               "{\"user\":\"10000000\",\"user_name\":\"Usuario1\",\"title_id\":\"CUSA00001\",\"title\":\"Jogo Demo PS4 Slim\",\"path\":\"/user/home/10000000/savedata/CUSA00001\"}");
#else
    DIR *hd = opendir("/user/home");
    if (!hd) {
        sb_appendf(sb, "]");
        return;
    }
    int added = 0;
    struct dirent *u;
    while ((u = readdir(hd)) != NULL && added < MAX_SAVES) {
        if (!is_valid_home_user_id(u->d_name)) continue;
        char sdir[256], uname[64];
        snprintf(sdir, sizeof(sdir), "/user/home/%s/savedata", u->d_name);
        DIR *sd = opendir(sdir);
        if (!sd) continue;
        resolve_user_name(u->d_name, uname, sizeof(uname));
        struct dirent *s;
        while ((s = readdir(sd)) != NULL && added < MAX_SAVES) {
            if (s->d_name[0] == '.') continue;
            char full[384], tname[128];
            char esc_u[64], esc_un[128], esc_t[64], esc_tn[256], esc_p[512];
            snprintf(full, sizeof(full), "%s/%s", sdir, s->d_name);
            resolve_title_name(u->d_name, s->d_name, tname, sizeof(tname));
            json_escape(u->d_name, esc_u, sizeof(esc_u));
            json_escape(uname, esc_un, sizeof(esc_un));
            json_escape(s->d_name, esc_t, sizeof(esc_t));
            json_escape(tname, esc_tn, sizeof(esc_tn));
            json_escape(full, esc_p, sizeof(esc_p));
            char slots[PS4_PFS_MAX_SLOTS][32];
            int scount = 0;
            (void)ps4_pfs_list_slots(u->d_name, s->d_name, slots, PS4_PFS_MAX_SLOTS, &scount);
            sb_appendf(sb,
                       "%s{\"user\":\"%s\",\"user_name\":\"%s\",\"title_id\":\"%s\",\"title\":\"%s\",\"path\":\"%s\",\"slots\":[",
                       added > 0 ? "," : "", esc_u, esc_un, esc_t, esc_tn, esc_p);
            for (int k = 0; k < scount; k++) {
                char esc_slot[64];
                json_escape(slots[k], esc_slot, sizeof(esc_slot));
                sb_appendf(sb, "%s\"%s\"", k > 0 ? "," : "", esc_slot);
            }
            sb_appendf(sb, "]}");
            added++;
        }
        closedir(sd);
    }
    closedir(hd);
#endif
    sb_appendf(sb, "]");
}

void sys_get_active_title(char *out, size_t out_len) {
    snprintf(out, out_len, "Menu / XMB");
#ifdef HOST_SIM
    (void)out_len;
#else
    size_t buf_size = 0;
    void *kbuf = fetch_kinfo_procs(&buf_size);
    if (!kbuf) return;
    select_active_title_from_kbuf(kbuf, buf_size, out, out_len);
    free(kbuf);
#endif
}

#ifndef HOST_SIM
typedef struct {
    uint32_t size;
    uint32_t user_id;
    uint32_t app_opt;
    uint64_t crash_report;
    uint32_t check_flag;
} lnc_app_param_t;

extern int32_t sceUserServiceInitialize(const void *initParams);
extern int32_t sceUserServiceGetForegroundUser(uint32_t *userId);
extern int32_t sceLncUtilInitialize(void);
extern int32_t sceLncUtilLaunchApp(const char *titleId, const char *args, lnc_app_param_t *param);
extern int32_t sceLncUtilKillApp(uint32_t appId);

static int (*p_sceLncUtilLaunchApp)(const char *titleId, const char *args, lnc_app_param_t *param) = sceLncUtilLaunchApp;
static int (*p_sceLncUtilKillApp)(uint32_t appId) = sceLncUtilKillApp;
static int (*p_sceUserServiceGetForegroundUser)(uint32_t *userId) = sceUserServiceGetForegroundUser;

static pthread_mutex_t g_svc_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_lnc_init = 0;

static void ensure_lnc_service(void) {
    pthread_mutex_lock(&g_svc_lock);
    if (!g_lnc_init) {
        (void)sceUserServiceInitialize(NULL);
        int rc = sceLncUtilInitialize();
        orbis_log_add("APP", "sceLncUtilInitialize() = 0x%08x", (unsigned int)rc);
        g_lnc_init = 1;
    }
    pthread_mutex_unlock(&g_svc_lock);
}

static void resolve_user_name(const char *hex_id, char *out, size_t out_len) {
    snprintf(out, out_len, "%s", hex_id);
    char path[256];
    snprintf(path, sizeof(path), "/user/home/%s/username.dat", hex_id);
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        snprintf(path, sizeof(path), "/system_data/priv/home/%s/username.dat", hex_id);
        fp = fopen(path, "rb");
    }
    if (!fp) return;
    char buf[64] = {0};
    size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
    fclose(fp);
    if (n > 0) {
        buf[n] = '\0';
        for (size_t i = 0; i < n; i++) {
            if ((unsigned char)buf[i] < 0x20) { buf[i] = '\0'; break; }
        }
        if (buf[0] != '\0') snprintf(out, out_len, "%s", buf);
    }
}

static void resolve_title_name(const char *user_hex, const char *title_id, char *out, size_t out_len) {
    char sfo[256], ver[32];
    const char *fmt[3] = {
        "/user/app/%s/sce_sys/param.sfo",
        "/system_data/priv/appmeta/%s/param.sfo",
        "/user/appmeta/%s/param.sfo"
    };
    for (int i = 0; i < 3; i++) {
        snprintf(sfo, sizeof(sfo), fmt[i], title_id);
        parse_param_sfo(sfo, out, out_len, ver, sizeof(ver), NULL, 0, NULL, 0);
        if (strcmp(out, "Unknown") != 0 && out[0] != '\0') return;
    }
    if (user_hex && user_hex[0] != '\0') {
        snprintf(sfo, sizeof(sfo), "/user/home/%s/savedata_meta/user/%s/param.sfo", user_hex, title_id);
        parse_param_sfo(sfo, out, out_len, ver, sizeof(ver), NULL, 0, NULL, 0);
        if (strcmp(out, "Unknown") != 0 && out[0] != '\0') return;
    }
    snprintf(out, out_len, "%s", title_id);
}
#endif

int sys_launch_app(const char *title_id, int *err_code) {
    if (err_code) *err_code = 0;
    if (!is_valid_title_id(title_id, 9, 9)) return -1;
#ifdef HOST_SIM
    orbis_log_add("APP", "Abrindo app (simulado): %s", title_id);
    return 0;
#else
    ensure_lnc_service();
    uint32_t uid = 0x10000000;
    if (p_sceUserServiceGetForegroundUser) {
        uint32_t fg = 0;
        if (p_sceUserServiceGetForegroundUser(&fg) == 0 && fg != 0) {
            uid = fg;
        }
    }
    lnc_app_param_t param;
    memset(&param, 0, sizeof(param));
    param.size = sizeof(param);
    param.user_id = uid;
    int rc = p_sceLncUtilLaunchApp ? p_sceLncUtilLaunchApp(title_id, NULL, &param) : -1;
    if (err_code) *err_code = rc;
    if (rc < 0) {
        orbis_log_add("ERR", "Falha ao abrir %s: 0x%08x", title_id, rc);
        return -1;
    }
    orbis_log_add("APP", "App iniciado: %s", title_id);
    return 0;
#endif
}

int sys_kill_app(const char *title_id, int *err_code) {
    if (err_code) *err_code = 0;
    if (!is_valid_title_id(title_id, 9, 9)) return -1;
#ifdef HOST_SIM
    orbis_log_add("APP", "Fechando app (simulado): %s", title_id);
    return 0;
#else
    size_t buf_size = 0;
    void *kbuf = fetch_kinfo_procs(&buf_size);
    if (!kbuf) return -1;
    uint32_t target_app_id = 0;
    for (size_t pos = 0; pos < buf_size; ) {
        struct kinfo_proc *ki = (struct kinfo_proc *)((char *)kbuf + pos);
        if (ki->ki_structsize <= 0) break;
        pos += (size_t)ki->ki_structsize;
        app_info_t appinfo;
        memset(&appinfo, 0, sizeof(appinfo));
        if (sceKernelGetAppInfo(ki->ki_pid, &appinfo) == 0 &&
            strcmp(appinfo.title_id, title_id) == 0 && appinfo.app_id != 0) {
            target_app_id = appinfo.app_id;
            break;
        }
    }
    free(kbuf);
    if (target_app_id == 0) return -1;
    ensure_lnc_service();
    int rc = p_sceLncUtilKillApp ? p_sceLncUtilKillApp(target_app_id) : -1;
    if (err_code) *err_code = rc;
    if (rc != 0) {
        orbis_log_add("ERR", "Falha ao fechar %s: 0x%08x", title_id, rc);
        return -1;
    }
    orbis_log_add("APP", "App fechado: %s", title_id);
    return 0;
#endif
}

static pthread_mutex_t g_cpu_lock = PTHREAD_MUTEX_INITIALIZER;
static long g_prev_cp[5] = {0};
static int  g_prev_cp_ok = 0;

int sys_get_cpu_pct(void) {
#ifdef HOST_SIM
    (void)g_cpu_lock;
    (void)g_prev_cp;
    (void)g_prev_cp_ok;
    return 14 + (int)(time(NULL) % 15);
#else
    long cur[5] = {0};
    size_t len = sizeof(cur);
    if (sysctlbyname("kern.cp_time", cur, &len, NULL, 0) != 0) {
        return -1;
    }

    int pct = 0;
    pthread_mutex_lock(&g_cpu_lock);
    if (g_prev_cp_ok) {
        long d_total = 0;
        for (int i = 0; i < 5; i++) d_total += (cur[i] - g_prev_cp[i]);
        long d_idle = cur[4] - g_prev_cp[4];
        if (d_total > 0 && d_idle >= 0 && d_idle <= d_total) {
            pct = (int)(((d_total - d_idle) * 100L) / d_total);
        }
    }
    memcpy(g_prev_cp, cur, sizeof(cur));
    g_prev_cp_ok = 1;
    pthread_mutex_unlock(&g_cpu_lock);
    return pct;
#endif
}

int sys_eject_usb(const char *mount_point, char *err_out, size_t err_len) {
    if (!mount_point || strncmp(mount_point, "/mnt/usb", 8) != 0 ||
        mount_point[8] < '0' || mount_point[8] > '7' || mount_point[9] != '\0') {
        snprintf(err_out, err_len, "Ponto de montagem USB invalido");
        return -1;
    }
#ifdef HOST_SIM
    orbis_log_add("USB", "USB ejetado com seguranca: %s (simulado)", mount_point);
    orbis_notify("USB pronto para remover");
    return 0;
#else
    sync();
    if (unmount(mount_point, 0) != 0) {
        int e = errno;
        if (e == EBUSY) snprintf(err_out, err_len, "USB em uso (EBUSY)");
        else snprintf(err_out, err_len, "Erro ao desmontar (errno %d)", e);
        return -1;
    }
    char msg[96];
    snprintf(msg, sizeof(msg), "%s pronto para remover", mount_point);
    orbis_notify(msg);
    orbis_log_add("USB", "%s", msg);
    return 0;
#endif
}

void sys_append_klog_json(strbuf_t *sb) {
#ifdef HOST_SIM
    sb_appendf(sb, "\"[klog simulado] OrbisOS kernel log ativo.\\n\"");
#else
    int fd = open("/dev/klog", O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        sb_appendf(sb, "\"/dev/klog indisponivel neste ambiente\"");
        return;
    }
    char raw[4096];
    ssize_t n = read(fd, raw, sizeof(raw) - 1);
    close(fd);
    if (n <= 0) {
        sb_appendf(sb, "\"Sem novas mensagens no /dev/klog\"");
        return;
    }
    raw[n] = '\0';
    char esc[8192];
    json_escape(raw, esc, sizeof(esc));
    sb_appendf(sb, "\"%s\"", esc);
#endif
}

#ifndef HOST_SIM
static int copy_dir_stream(const char *src_dir, const char *dst_dir, int depth) {
    if (depth > 8) return 0;
    mkdir(dst_dir, 0755);
    DIR *d = opendir(src_dir);
    if (!d) return -1;
    char *buf = malloc(STREAM_CHUNK);
    if (!buf) { closedir(d); return -1; }

    int copied = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        char s_full[512], d_full[512];
        snprintf(s_full, sizeof(s_full), "%s/%s", src_dir, ent->d_name);
        snprintf(d_full, sizeof(d_full), "%s/%s", dst_dir, ent->d_name);
        struct stat st;
        if (lstat(s_full, &st) != 0 || S_ISLNK(st.st_mode)) continue;
        if (S_ISDIR(st.st_mode)) {
            int sub = copy_dir_stream(s_full, d_full, depth + 1);
            if (sub > 0) copied += sub;
            continue;
        }
        FILE *in = fopen(s_full, "rb");
        FILE *out = fopen(d_full, "wb");
        if (in && out) {
            size_t n;
            while ((n = fread(buf, 1, STREAM_CHUNK, in)) > 0) {
                if (fwrite(buf, 1, n, out) != n) break;
            }
            copied++;
        }
        if (in) fclose(in);
        if (out) fclose(out);
    }
    free(buf);
    closedir(d);
    return copied;
}
#endif

int sys_backup_save_title(const char *title_id) {
    if (!is_valid_title_id(title_id, 9, 9) || strncmp(title_id, "CUSA", 4) != 0) return -1;
#ifdef HOST_SIM
    orbis_log_add("SAVE", "Backup automatico de save (simulado): %s", title_id);
    orbis_notify("Backup automatico de save concluido");
    return 0;
#else
    mkdir("/data/orbismgr", 0755);
    mkdir("/data/orbismgr/backups", 0755);

    DIR *hd = opendir("/user/home");
    if (!hd) return -1;
    int total = 0;
    struct dirent *u;
    while ((u = readdir(hd)) != NULL) {
        if (!is_valid_home_user_id(u->d_name)) continue;
        char src[384], user_dst[384], dst[384];
        snprintf(src, sizeof(src), "/user/home/%s/savedata/%s", u->d_name, title_id);
        if (access(src, R_OK) != 0) continue;
        snprintf(user_dst, sizeof(user_dst), "/data/orbismgr/backups/%s", u->d_name);
        mkdir(user_dst, 0755);
        snprintf(dst, sizeof(dst), "%s/%s", user_dst, title_id);
        int c = copy_dir_stream(src, dst, 0);
        if (c > 0) total += c;
    }
    closedir(hd);
    if (total > 0) {
        orbis_log_add("SAVE", "Backup automatico salvo: %s (%d arquivos)", title_id, total);
        char msg[128];
        snprintf(msg, sizeof(msg), "Save salvo em /data/orbismgr/backups/*/%s", title_id);
        orbis_notify(msg);
    }
    return total > 0 ? 0 : -1;
#endif
}
