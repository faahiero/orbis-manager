#include "payloads.h"
#include "log.h"
#include "orbis_common.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define MAX_PAYLOADS    32
#define MAX_INI_LINES   1024
#define THREAD_STACK_SZ (512 * 1024)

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

static int is_safe_name_chars(const char *name) {
    if (!name || name[0] == '\0' || name[0] == '.') return 0;
    for (const unsigned char *p = (const unsigned char *)name; *p; p++) {
        unsigned char c = *p;
        int ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                 (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok) return 0;
    }
    return 1;
}

#ifdef HOST_SIM
#define PAYLOAD_DIR    "."
#define AUTOLOAD_FILE  "./autoload.txt"
#define AUTOLOAD_GUARD "./.autoload.done"
#else
#define PAYLOAD_DIR    "/data/payloads"
#define AUTOLOAD_DIR   "/data/orbismgr"
#define AUTOLOAD_FILE  "/data/orbismgr/autoload.txt"
#define AUTOLOAD_GUARD "/tmp/orbismgr_autoload.done"
#endif

static int has_payload_ext(const char *name) {
    size_t n = strlen(name);
    if (n < 5) return 0;
    return strcasecmp(name + n - 4, ".elf") == 0 || strcasecmp(name + n - 4, ".bin") == 0;
}

static int valid_payload_name(const char *name) {
    if (!is_safe_name_chars(name)) return 0;
    if (strstr(name, "..") != NULL) return 0;
    return has_payload_ext(name);
}

void payloads_append_json(strbuf_t *sb) {
    DIR *dir = opendir(PAYLOAD_DIR);
    sb_appendf(sb, "[");
    if (!dir) {
        sb_appendf(sb, "]");
        return;
    }
    int added = 0;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL && added < MAX_PAYLOADS) {
        if (!valid_payload_name(ent->d_name)) continue;
        char full[384];
        snprintf(full, sizeof(full), "%s/%s", PAYLOAD_DIR, ent->d_name);
        struct stat st;
        size_t sz = (stat(full, &st) == 0) ? (size_t)st.st_size : 0;
        char esc[128];
        json_escape(ent->d_name, esc, sizeof(esc));
        sb_appendf(sb, "%s{\"name\":\"%s\",\"size\":%zu}",
                   added > 0 ? "," : "", esc, sz);
        added++;
    }
    closedir(dir);
    sb_appendf(sb, "]");
}

int payloads_launch(const char *filename) {
    if (!valid_payload_name(filename)) return -1;

    char path[384];
    snprintf(path, sizeof(path), "%s/%s", PAYLOAD_DIR, filename);

#ifdef HOST_SIM
    if (access(path, R_OK) != 0) return -1;
    orbis_log_add("ELFLDR", "Payload injetado em 127.0.0.1:%d -> %s (simulado)", ELFLDR_PORT, filename);
    orbis_notify("Payload iniciado (simulado)");
    return 0;
#else
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > 16 * 1024 * 1024) {
        return -1;
    }

    FILE *fp = fopen(path, "rb");
    if (!fp) return -1;

    char *chunk = malloc(STREAM_CHUNK);
    if (!chunk) {
        fclose(fp);
        return -1;
    }

    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) {
        free(chunk);
        fclose(fp);
        return -1;
    }

    struct timeval tv;
    tv.tv_sec = 15;
    tv.tv_usec = 0;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(ELFLDR_PORT);
    inet_pton(AF_INET, "127.0.0.1", &sa.sin_addr);

    if (connect(sock, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        close(sock);
        free(chunk);
        fclose(fp);
        return -1;
    }

    int err = 0;
    size_t total_sent = 0;
    size_t n;
    while ((n = fread(chunk, 1, STREAM_CHUNK, fp)) > 0) {
        size_t sent = 0;
        while (sent < n) {
            ssize_t w = send(sock, chunk + sent, n - sent, 0);
            if (w < 0) {
                if (errno == EINTR) continue;
                err = 1;
                break;
            }
            if (w == 0) {
                err = 1;
                break;
            }
            sent += (size_t)w;
        }
        if (err) break;
        total_sent += sent;
    }

    close(sock);
    free(chunk);
    fclose(fp);

    if (!err && total_sent == (size_t)st.st_size) {
        orbis_log_add("ELFLDR", "Payload iniciado: %s", filename);
        char msg[128];
        snprintf(msg, sizeof(msg), "Payload iniciado: %s", filename);
        orbis_notify(msg);
        return 0;
    }
    return -1;
#endif
}

static pthread_mutex_t g_auto_lock = PTHREAD_MUTEX_INITIALIZER;

void autoload_append_json(strbuf_t *sb) {
    pthread_mutex_lock(&g_auto_lock);
    FILE *fp = fopen(AUTOLOAD_FILE, "r");
    sb_appendf(sb, "[");
    if (!fp) {
        sb_appendf(sb, "]");
        pthread_mutex_unlock(&g_auto_lock);
        return;
    }
    char line[128];
    int added = 0;
    while (fgets(line, sizeof(line), fp) && added < MAX_PAYLOADS) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r' || line[len - 1] == ' ')) {
            line[--len] = '\0';
        }
        if (len == 0 || line[0] == '#') continue;
        char esc[128];
        json_escape(line, esc, sizeof(esc));
        sb_appendf(sb, "%s\"%s\"", added > 0 ? "," : "", esc);
        added++;
    }
    fclose(fp);
    sb_appendf(sb, "]");
    pthread_mutex_unlock(&g_auto_lock);
}

int autoload_save_list(const char *csv_names) {
    pthread_mutex_lock(&g_auto_lock);
#ifndef HOST_SIM
    mkdir(AUTOLOAD_DIR, 0755);
#endif
    char tmp_path[256];
    snprintf(tmp_path, sizeof(tmp_path), "%s.orbistmp", AUTOLOAD_FILE);
    FILE *fp = fopen(tmp_path, "w");
    if (!fp) {
        pthread_mutex_unlock(&g_auto_lock);
        return -1;
    }

    int write_err = 0;
    if (csv_names && csv_names[0] != '\0') {
        char copy[1536];
        snprintf(copy, sizeof(copy), "%s", csv_names);
        char *saveptr = NULL;
        char *tok = strtok_r(copy, ",", &saveptr);
        while (tok) {
            while (*tok == ' ' || *tok == '\t' || *tok == '\r' || *tok == '\n') tok++;
            size_t tlen = strlen(tok);
            while (tlen > 0 && (tok[tlen - 1] == ' ' || tok[tlen - 1] == '\t' ||
                                tok[tlen - 1] == '\r' || tok[tlen - 1] == '\n')) {
                tok[--tlen] = '\0';
            }
            if (valid_payload_name(tok)) {
                if (fprintf(fp, "%s\n", tok) < 0) {
                    write_err = 1;
                    break;
                }
            }
            tok = strtok_r(NULL, ",", &saveptr);
        }
    }
    if (fflush(fp) != 0) write_err = 1;
    if (fclose(fp) != 0) write_err = 1;
    if (write_err || rename(tmp_path, AUTOLOAD_FILE) != 0) {
        unlink(tmp_path);
        pthread_mutex_unlock(&g_auto_lock);
        return -1;
    }
    pthread_mutex_unlock(&g_auto_lock);
    orbis_log_add("AUTO", "Sequencia de Autoload salva");
    return 0;
}

int autoload_run_all(void) {
    char items[MAX_PAYLOADS][128];
    int count = 0;

    pthread_mutex_lock(&g_auto_lock);
    FILE *fp = fopen(AUTOLOAD_FILE, "r");
    if (!fp) {
        pthread_mutex_unlock(&g_auto_lock);
        return 0;
    }
    char line[128];
    while (fgets(line, sizeof(line), fp) && count < MAX_PAYLOADS) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r' || line[len - 1] == ' ')) {
            line[--len] = '\0';
        }
        if (len == 0 || line[0] == '#') continue;
        snprintf(items[count], sizeof(items[count]), "%s", line);
        count++;
    }
    fclose(fp);
    pthread_mutex_unlock(&g_auto_lock);

    int ran = 0;
    for (int i = 0; i < count; i++) {
        if (payloads_launch(items[i]) == 0) {
            ran++;
            usleep(300000);
        }
    }
    orbis_log_add("AUTO", "Autoloader executado (%d payloads)", ran);
    return ran;
}

static void *autoload_boot_worker(void *arg) {
    (void)arg;
    sleep(2);
    int ran = autoload_run_all();
    FILE *g = fopen(AUTOLOAD_GUARD, "w");
    if (g) {
        fprintf(g, "%d\n", ran);
        fclose(g);
    }
    return NULL;
}

void autoload_start_on_boot(void) {
    if (access(AUTOLOAD_GUARD, F_OK) == 0) {
        orbis_log_add("AUTO", "Guard de mesmo boot ativo (autoloader ja executado)");
        return;
    }
    if (access(AUTOLOAD_FILE, R_OK) != 0) {
        return;
    }
    if (spawn_detached_thread(autoload_boot_worker, NULL) != 0) {
        orbis_log_add("ERR", "Falha ao iniciar thread de autoload");
    }
}

#ifdef HOST_SIM
#define GH_PLUGINS_DIR "."
#define GH_PLUGINS_INI "./plugins.ini"
#else
#define GH_PLUGINS_DIR "/data/GoldHEN/plugins"
#define GH_PLUGINS_INI "/data/GoldHEN/plugins.ini"
#endif

static pthread_mutex_t g_plug_lock = PTHREAD_MUTEX_INITIALIZER;

static int is_prx_file(const char *name) {
    size_t n = strlen(name);
    return n > 4 && strcasecmp(name + n - 4, ".prx") == 0;
}

static int valid_prx_name(const char *name) {
    if (!is_safe_name_chars(name)) return 0;
    if (strstr(name, "..") != NULL) return 0;
    return is_prx_file(name);
}

static int is_default_section_line(const char *line) {
    const char *s = line;
    while (*s == ' ' || *s == '\t') s++;
    if (strncmp(s, "[default]", 9) != 0) return 0;
    s += 9;
    while (*s == ' ' || *s == '\t') s++;
    return *s == '\0' || *s == '\r' || *s == '\n';
}

/* Exact basename match on an active (non-commented) plugins.ini line */
static int ini_line_matches_plugin(const char *line, const char *name) {
    const char *s = line;
    while (*s == ' ' || *s == '\t') s++;
    if (*s == ';' || *s == '#' || *s == '[' || *s == '\0' || *s == '\n' || *s == '\r') {
        return 0;
    }
    char trimmed[256];
    snprintf(trimmed, sizeof(trimmed), "%s", s);
    size_t len = strlen(trimmed);
    while (len > 0 && (trimmed[len - 1] == '\n' || trimmed[len - 1] == '\r' ||
                       trimmed[len - 1] == ' '  || trimmed[len - 1] == '\t')) {
        trimmed[--len] = '\0';
    }
    const char *base = strrchr(trimmed, '/');
    base = base ? (base + 1) : trimmed;
    return strcmp(base, name) == 0;
}

static int plugin_is_enabled_in_ini(const char *name) {
    FILE *fp = fopen(GH_PLUGINS_INI, "r");
    if (!fp) return 0;
    char line[256];
    int enabled = 0;
    while (fgets(line, sizeof(line), fp)) {
        if (ini_line_matches_plugin(line, name)) {
            enabled = 1;
            break;
        }
    }
    fclose(fp);
    return enabled;
}

void plugins_append_json(strbuf_t *sb) {
    pthread_mutex_lock(&g_plug_lock);
    sb_appendf(sb, "[");
    DIR *d = opendir(GH_PLUGINS_DIR);
    int added = 0;
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL && added < 32) {
            if (!valid_prx_name(ent->d_name)) continue;
            int en = plugin_is_enabled_in_ini(ent->d_name);
            char esc[128];
            json_escape(ent->d_name, esc, sizeof(esc));
            sb_appendf(sb, "%s{\"name\":\"%s\",\"enabled\":%s}",
                       added > 0 ? "," : "", esc, en ? "true" : "false");
            added++;
        }
        closedir(d);
    }
#ifdef HOST_SIM
    if (added == 0) {
        int en1 = plugin_is_enabled_in_ini("fps_counter.prx");
        int en2 = plugin_is_enabled_in_ini("game_patch.prx");
        sb_appendf(sb,
                   "{\"name\":\"fps_counter.prx\",\"enabled\":%s},"
                   "{\"name\":\"game_patch.prx\",\"enabled\":%s}",
                   en1 ? "true" : "false", en2 ? "true" : "false");
    }
#endif
    sb_appendf(sb, "]");
    pthread_mutex_unlock(&g_plug_lock);
}

int plugins_set_enabled(const char *name, int enabled) {
    if (!valid_prx_name(name)) return -1;

    pthread_mutex_lock(&g_plug_lock);
#ifndef HOST_SIM
    mkdir("/data/GoldHEN", 0755);
    mkdir(GH_PLUGINS_DIR, 0755);
#endif
    char **lines = NULL;
    int count = 0;
    int cap = 0;
    int has_default = 0;

    int read_err = 0;
    FILE *fp = fopen(GH_PLUGINS_INI, "r");
    if (fp) {
        char buf[256];
        while (fgets(buf, sizeof(buf), fp)) {
            if (count >= MAX_INI_LINES) {
                read_err = 1;
                break;
            }
            if (count >= cap) {
                int new_cap = cap ? cap * 2 : 64;
                if (new_cap > MAX_INI_LINES) new_cap = MAX_INI_LINES;
                char **grown = realloc(lines, (size_t)new_cap * sizeof(char *));
                if (!grown) {
                    read_err = 1;
                    break;
                }
                lines = grown;
                cap = new_cap;
            }
            lines[count] = strdup(buf);
            if (!lines[count]) {
                read_err = 1;
                break;
            }
            if (is_default_section_line(buf)) has_default = 1;
            count++;
        }
        fclose(fp);
    }
    if (read_err) {
        for (int i = 0; i < count; i++) free(lines[i]);
        free(lines);
        pthread_mutex_unlock(&g_plug_lock);
        orbis_log_add("ERR", "plugins.ini muito grande ou sem memoria; abortado sem truncar");
        return -1;
    }

    char tmp_ini[256];
    snprintf(tmp_ini, sizeof(tmp_ini), "%s.orbistmp", GH_PLUGINS_INI);
    FILE *out = fopen(tmp_ini, "w");
    if (!out) {
        for (int i = 0; i < count; i++) free(lines[i]);
        free(lines);
        pthread_mutex_unlock(&g_plug_lock);
        return -1;
    }

    char target_line[256];
#ifdef HOST_SIM
    snprintf(target_line, sizeof(target_line), "/data/GoldHEN/plugins/%s\n", name);
#else
    snprintf(target_line, sizeof(target_line), "%s/%s\n", GH_PLUGINS_DIR, name);
#endif

    int wrote = 0;
    int last_ended_nl = 1;
    if (!has_default) {
        if (fprintf(out, "[default]\n") < 0) read_err = 1;
        if (!read_err && enabled) {
            if (fprintf(out, "%s", target_line) < 0) read_err = 1;
            wrote = 1;
        }
    }

    for (int i = 0; i < count && !read_err; i++) {
        if (ini_line_matches_plugin(lines[i], name)) {
            continue;
        }
        if (fputs(lines[i], out) == EOF) {
            read_err = 1;
            break;
        }
        size_t l = strlen(lines[i]);
        last_ended_nl = (l > 0 && lines[i][l - 1] == '\n');

        if (has_default && enabled && !wrote && is_default_section_line(lines[i])) {
            if (!last_ended_nl && fputc('\n', out) == EOF) {
                read_err = 1;
                break;
            }
            if (fprintf(out, "%s", target_line) < 0) {
                read_err = 1;
                break;
            }
            wrote = 1;
            last_ended_nl = 1;
        }
    }

    int flush_err = read_err || (fflush(out) != 0);
    int close_err = (fclose(out) != 0);
    int io_err = flush_err || close_err;
    for (int i = 0; i < count; i++) free(lines[i]);
    free(lines);

    if (io_err || rename(tmp_ini, GH_PLUGINS_INI) != 0) {
        unlink(tmp_ini);
        pthread_mutex_unlock(&g_plug_lock);
        return -1;
    }
    pthread_mutex_unlock(&g_plug_lock);

    orbis_log_add("PLUGIN", "%s: %s", name, enabled ? "ativado" : "desativado");
    return 0;
}
