#include "payloads.h"
#include "log.h"
#include "orbis_common.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAX_PAYLOADS 32

#ifdef HOST_SIM
#define PAYLOAD_DIR "."
#define AUTOLOAD_FILE "./autoload.txt"
#define AUTOLOAD_GUARD "./.autoload.done"
#else
#define PAYLOAD_DIR "/data/payloads"
#define AUTOLOAD_DIR "/data/orbismgr"
#define AUTOLOAD_FILE "/data/orbismgr/autoload.txt"
#define AUTOLOAD_GUARD "/tmp/orbismgr_autoload.done"
#endif

static int has_payload_ext(const char *name) {
    size_t n = strlen(name);
    if (n < 5) return 0;
    return strcasecmp(name + n - 4, ".elf") == 0 || strcasecmp(name + n - 4, ".bin") == 0;
}

static int valid_payload_name(const char *name) {
    if (!name || name[0] == '\0') return 0;
    if (strstr(name, "..") != NULL || strchr(name, '/') != NULL) return 0;
    return has_payload_ext(name);
}

void payloads_append_json(char *buf, size_t cap, size_t *off) {
    DIR *dir = opendir(PAYLOAD_DIR);
    appendf(buf, cap, off, "[");
    if (!dir) {
        appendf(buf, cap, off, "]");
        return;
    }
    int added = 0;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL && added < MAX_PAYLOADS) {
        if (!has_payload_ext(ent->d_name)) continue;
        char full[384];
        snprintf(full, sizeof(full), "%s/%s", PAYLOAD_DIR, ent->d_name);
        struct stat st;
        size_t sz = (stat(full, &st) == 0) ? (size_t)st.st_size : 0;
        char esc[128];
        json_escape(ent->d_name, esc, sizeof(esc));
        appendf(buf, cap, off, "%s{\"name\":\"%s\",\"size\":%zu}",
                added > 0 ? "," : "", esc, sz);
        added++;
    }
    closedir(dir);
    appendf(buf, cap, off, "]");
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
    FILE *fp = fopen(path, "rb");
    if (!fp) return -1;

    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0 || sz > 16 * 1024 * 1024) {
        fclose(fp);
        return -1;
    }

    void *data = malloc((size_t)sz);
    if (!data) {
        fclose(fp);
        return -1;
    }
    if (fread(data, 1, (size_t)sz, fp) != (size_t)sz) {
        free(data);
        fclose(fp);
        return -1;
    }
    fclose(fp);

    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) {
        free(data);
        return -1;
    }

    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(ELFLDR_PORT);
    inet_pton(AF_INET, "127.0.0.1", &sa.sin_addr);

    if (connect(sock, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        close(sock);
        free(data);
        return -1;
    }

    size_t sent = 0;
    while (sent < (size_t)sz) {
        ssize_t n = send(sock, (const char *)data + sent, (size_t)sz - sent, 0);
        if (n <= 0) break;
        sent += (size_t)n;
    }

    close(sock);
    free(data);
    if (sent == (size_t)sz) {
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

void autoload_append_json(char *buf, size_t cap, size_t *off) {
    pthread_mutex_lock(&g_auto_lock);
    FILE *fp = fopen(AUTOLOAD_FILE, "r");
    appendf(buf, cap, off, "[");
    if (!fp) {
        appendf(buf, cap, off, "]");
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
        appendf(buf, cap, off, "%s\"%s\"", added > 0 ? "," : "", esc);
        added++;
    }
    fclose(fp);
    appendf(buf, cap, off, "]");
    pthread_mutex_unlock(&g_auto_lock);
}

int autoload_save_list(const char *csv_names) {
    pthread_mutex_lock(&g_auto_lock);
#ifndef HOST_SIM
    mkdir(AUTOLOAD_DIR, 0755);
#endif
    FILE *fp = fopen(AUTOLOAD_FILE, "w");
    if (!fp) {
        pthread_mutex_unlock(&g_auto_lock);
        return -1;
    }

    if (csv_names && csv_names[0] != '\0') {
        char copy[1024];
        snprintf(copy, sizeof(copy), "%s", csv_names);
        char *saveptr = NULL;
        char *tok = strtok_r(copy, ",", &saveptr);
        while (tok) {
            while (*tok == ' ') tok++;
            if (valid_payload_name(tok)) {
                fprintf(fp, "%s\n", tok);
            }
            tok = strtok_r(NULL, ",", &saveptr);
        }
    }
    fclose(fp);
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
    pthread_t tid;
    if (pthread_create(&tid, NULL, autoload_boot_worker, NULL) == 0) {
        pthread_detach(tid);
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
    if (!name || name[0] == '\0') return 0;
    if (strstr(name, "..") != NULL || strchr(name, '/') != NULL) return 0;
    return is_prx_file(name);
}

static int plugin_is_enabled_in_ini(const char *name) {
    FILE *fp = fopen(GH_PLUGINS_INI, "r");
    if (!fp) return 0;
    char line[256];
    int enabled = 0;
    while (fgets(line, sizeof(line), fp)) {
        char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        if (*s == ';' || *s == '#' || *s == '[' || *s == '\0' || *s == '\n') continue;
        if (strstr(s, name) != NULL) {
            enabled = 1;
            break;
        }
    }
    fclose(fp);
    return enabled;
}

void plugins_append_json(char *buf, size_t cap, size_t *off) {
    pthread_mutex_lock(&g_plug_lock);
    appendf(buf, cap, off, "[");
    DIR *d = opendir(GH_PLUGINS_DIR);
    int added = 0;
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL && added < 32) {
            if (!is_prx_file(ent->d_name)) continue;
            int en = plugin_is_enabled_in_ini(ent->d_name);
            char esc[128];
            json_escape(ent->d_name, esc, sizeof(esc));
            appendf(buf, cap, off, "%s{\"name\":\"%s\",\"enabled\":%s}",
                    added > 0 ? "," : "", esc, en ? "true" : "false");
            added++;
        }
        closedir(d);
    }
#ifdef HOST_SIM
    if (added == 0) {
        int en1 = plugin_is_enabled_in_ini("fps_counter.prx");
        int en2 = plugin_is_enabled_in_ini("game_patch.prx");
        appendf(buf, cap, off,
                "{\"name\":\"fps_counter.prx\",\"enabled\":%s},"
                "{\"name\":\"game_patch.prx\",\"enabled\":%s}",
                en1 ? "true" : "false", en2 ? "true" : "false");
    }
#endif
    appendf(buf, cap, off, "]");
    pthread_mutex_unlock(&g_plug_lock);
}

int plugins_set_enabled(const char *name, int enabled) {
    if (!valid_prx_name(name)) return -1;

    pthread_mutex_lock(&g_plug_lock);
#ifndef HOST_SIM
    mkdir("/data/GoldHEN", 0755);
    mkdir(GH_PLUGINS_DIR, 0755);
#endif
    char lines[64][256];
    int count = 0;
    int has_default = 0;

    FILE *fp = fopen(GH_PLUGINS_INI, "r");
    if (fp) {
        while (count < 63 && fgets(lines[count], sizeof(lines[count]), fp)) {
            if (strncmp(lines[count], "[default]", 9) == 0) has_default = 1;
            count++;
        }
        fclose(fp);
    }

    FILE *out = fopen(GH_PLUGINS_INI, "w");
    if (!out) {
        pthread_mutex_unlock(&g_plug_lock);
        return -1;
    }

    char target_line[256];
#ifdef HOST_SIM
    snprintf(target_line, sizeof(target_line), "/data/GoldHEN/plugins/%s\n", name);
#else
    snprintf(target_line, sizeof(target_line), "%s/%s\n", GH_PLUGINS_DIR, name);
#endif

    if (!has_default) {
        fprintf(out, "[default]\n");
        if (enabled) fprintf(out, "%s", target_line);
    }

    int wrote = 0;
    for (int i = 0; i < count; i++) {
        if (strstr(lines[i], name) != NULL) {
            if (enabled && !wrote) {
                fprintf(out, "%s", target_line);
                wrote = 1;
            }
            continue;
        }
        fprintf(out, "%s", lines[i]);
        if (strncmp(lines[i], "[default]", 9) == 0 && enabled && !wrote) {
            /* keep existing lines, will append if not found */
        }
    }
    if (has_default && enabled && !wrote) {
        fprintf(out, "%s", target_line);
    }
    fclose(out);
    pthread_mutex_unlock(&g_plug_lock);

    orbis_log_add("PLUGIN", "%s: %s", name, enabled ? "ativado" : "desativado");
    return 0;
}
