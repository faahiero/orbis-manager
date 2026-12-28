#include "thermal.h"
#include "autosync.h"
#include "log.h"
#include "orbis_common.h"
#include "system_info.h"

#include <sys/ioctl.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define FAN_MIN_TEMP    55
#define FAN_MAX_TEMP    79
#define ALERT_MIN_TEMP  60
#define ALERT_MAX_TEMP  85
#define ALERT_COOLDOWN  60
#define HIST_LEN        60
#define MAX_FAN_RULES   32

#ifdef HOST_SIM
#define FAN_RULES_FILE  "./fan_rules.txt"
#define AUTOBACKUP_FILE "./autobackup.txt"
#else
#define FAN_RULES_DIR   "/data/orbismgr"
#define FAN_RULES_FILE  "/data/orbismgr/fan_rules.txt"
#define AUTOBACKUP_FILE "/data/orbismgr/autobackup.txt"
#endif

typedef struct {
    char title_id[16];
    char mode[16];
} fan_rule_t;

static fan_rule_t g_rules[MAX_FAN_RULES];
static int        g_rules_count = 0;
static char       g_last_auto_title[32] = "";
static int        g_auto_applied = 0;
static int        g_auto_backup_saves = 0;

static pthread_mutex_t g_backup_lock = PTHREAD_MUTEX_INITIALIZER;
static int             g_backup_busy = 0;

static pthread_mutex_t g_th_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile int    g_th_run = 0;
static fan_mode_t      g_mode = FAN_STOCK;
static uint32_t        g_target = 79;
static uint32_t        g_alert = 80;
static uint32_t        g_last_applied = 0;
static uint32_t        g_current = 0;
static time_t          g_last_alert = 0;
static uint32_t        g_hist[HIST_LEN];
static int             g_hist_head = 0;
static int             g_hist_count = 0;

#ifdef HOST_SIM
static int read_apu_temp(uint32_t *out) {
    if (!out) return -1;
    *out = 61 + (uint32_t)(time(NULL) % 8);
    return 0;
}

static int apply_fan_threshold(uint32_t temp_c) {
    if (temp_c < FAN_MIN_TEMP || temp_c > FAN_MAX_TEMP) {
        orbis_log_add("ERR", "Alvo termico fora da faixa segura (%u-%u C): %u C",
                      FAN_MIN_TEMP, FAN_MAX_TEMP, temp_c);
        return -1;
    }
    orbis_log_add("FAN", "Alvo PS4 Slim aplicado: %u C (simulado)", temp_c);
    return 0;
}
#else
int sceKernelGetCpuTemperature(uint32_t *temp);

static int read_apu_temp(uint32_t *out) {
    return sceKernelGetCpuTemperature(out);
}

static int apply_fan_threshold(uint32_t temp_c) {
    if (temp_c < FAN_MIN_TEMP || temp_c > FAN_MAX_TEMP) {
        orbis_log_add("ERR", "Alvo termico fora da faixa segura (%u-%u C): %u C",
                      FAN_MIN_TEMP, FAN_MAX_TEMP, temp_c);
        return -1;
    }
    int fd = open("/dev/icc_fan", O_RDWR);
    if (fd < 0) {
        fd = open("/dev/icc_fan", O_RDONLY);
    }
    if (fd < 0) {
        orbis_log_add("ERR", "Falha ao abrir /dev/icc_fan");
        return -1;
    }
    uint8_t data[0x1c];
    memset(data, 0, sizeof(data));
    data[5] = (uint8_t)temp_c;
    data[9] = 0x08;
    int rc = ioctl(fd, 0xC01C8F07, data);
    close(fd);
    if (rc == 0) {
        orbis_log_add("FAN", "Alvo PS4 Slim aplicado: %u C", temp_c);
    } else {
        orbis_log_add("ERR", "Falha ioctl SET /dev/icc_fan: %d", rc);
    }
    return rc;
}
#endif

static const char *mode_str(fan_mode_t m) {
    switch (m) {
        case FAN_STOCK:    return "stock";
        case FAN_SILENT:   return "silent";
        case FAN_BALANCED: return "balanced";
        case FAN_COOL:     return "cool";
        case FAN_MANUAL:   return "manual";
        default:           return "stock";
    }
}

static uint32_t clamp_t(int t) {
    if (t < FAN_MIN_TEMP) return FAN_MIN_TEMP;
    if (t > FAN_MAX_TEMP) return FAN_MAX_TEMP;
    return (uint32_t)t;
}

static uint32_t clamp_alert(int t) {
    if (t < ALERT_MIN_TEMP) return ALERT_MIN_TEMP;
    if (t > ALERT_MAX_TEMP) return ALERT_MAX_TEMP;
    return (uint32_t)t;
}

static int valid_rule_mode(const char *mode) {
    return mode && (strcmp(mode, "stock") == 0 || strcmp(mode, "silent") == 0 ||
                    strcmp(mode, "balanced") == 0 || strcmp(mode, "cool") == 0);
}

static void *save_backup_worker(void *arg) {
    char *tid = (char *)arg;
    if (tid) {
        sys_backup_save_title(tid);
        autosync_backup_title_all_users(tid);
        free(tid);
    }
    pthread_mutex_lock(&g_backup_lock);
    g_backup_busy = 0;
    pthread_mutex_unlock(&g_backup_lock);
    return NULL;
}

static void start_async_save_backup(const char *title_id) {
    if (!title_id || strncmp(title_id, "CUSA", 4) != 0) return;

    pthread_mutex_lock(&g_backup_lock);
    if (g_backup_busy) {
        pthread_mutex_unlock(&g_backup_lock);
        orbis_log_add("SAVE", "Backup ja em andamento; ignorando %s", title_id);
        return;
    }
    g_backup_busy = 1;
    pthread_mutex_unlock(&g_backup_lock);

    char *copy = malloc(32);
    if (!copy) {
        pthread_mutex_lock(&g_backup_lock);
        g_backup_busy = 0;
        pthread_mutex_unlock(&g_backup_lock);
        return;
    }
    snprintf(copy, 32, "%.9s", title_id);

    pthread_t tid;
    if (pthread_create(&tid, NULL, save_backup_worker, copy) == 0) {
        pthread_detach(tid);
    } else {
        free(copy);
        pthread_mutex_lock(&g_backup_lock);
        g_backup_busy = 0;
        pthread_mutex_unlock(&g_backup_lock);
    }
}

static void set_profile_internal(const char *mode, int target_temp, int alert_temp, int from_auto);

static void *thermal_worker(void *arg) {
    (void)arg;
    while (1) {
        pthread_mutex_lock(&g_th_lock);
        if (!g_th_run) {
            pthread_mutex_unlock(&g_th_lock);
            break;
        }
        fan_mode_t cur_mode = g_mode;
        uint32_t target = g_target;
        uint32_t alert = g_alert;
        uint32_t prev = g_last_applied;
        time_t last_alert = g_last_alert;
        pthread_mutex_unlock(&g_th_lock);

        uint32_t temp = 0;
        if (read_apu_temp(&temp) != 0) temp = 0;

        if (cur_mode != FAN_STOCK && target != prev && apply_fan_threshold(target) == 0) {
            pthread_mutex_lock(&g_th_lock);
            g_last_applied = target;
            pthread_mutex_unlock(&g_th_lock);
        }

        time_t now = time(NULL);
        int do_alert = (temp >= alert && (now - last_alert) >= ALERT_COOLDOWN);

        pthread_mutex_lock(&g_th_lock);
        g_current = temp;
        if (temp > 0) {
            g_hist[g_hist_head] = temp;
            g_hist_head = (g_hist_head + 1) % HIST_LEN;
            if (g_hist_count < HIST_LEN) g_hist_count++;
        }
        if (do_alert) g_last_alert = now;
        pthread_mutex_unlock(&g_th_lock);

        if (do_alert) {
            char msg[128];
            snprintf(msg, sizeof(msg), "ALERTA TERMICO PS4 Slim: APU a %u C (limite %u C)", temp, alert);
            orbis_log_add("WARN", "%s", msg);
            orbis_notify(msg);
            orbis_buzzer(2);
        }

        char cur_title[32];
        sys_get_active_title(cur_title, sizeof(cur_title));

        char matched_mode[16] = "";
        char backup_prev[32] = "";
        int restore_stock = 0;

        pthread_mutex_lock(&g_th_lock);
        if (strcmp(cur_title, g_last_auto_title) != 0) {
            if (g_auto_backup_saves && strncmp(g_last_auto_title, "CUSA", 4) == 0) {
                snprintf(backup_prev, sizeof(backup_prev), "%s", g_last_auto_title);
            }
            snprintf(g_last_auto_title, sizeof(g_last_auto_title), "%s", cur_title);
            for (int i = 0; i < g_rules_count; i++) {
                size_t rlen = strlen(g_rules[i].title_id);
                if (rlen > 0 && strncmp(cur_title, g_rules[i].title_id, rlen) == 0 &&
                    (cur_title[rlen] == '\0' || cur_title[rlen] == ' ')) {
                    snprintf(matched_mode, sizeof(matched_mode), "%s", g_rules[i].mode);
                    break;
                }
            }
            if (matched_mode[0] == '\0' && g_auto_applied) {
                restore_stock = 1;
            }
        }
        pthread_mutex_unlock(&g_th_lock);

        if (backup_prev[0] != '\0') {
            start_async_save_backup(backup_prev);
        }
        if (matched_mode[0] != '\0') {
            orbis_log_add("FAN", "Regra automatica para %s -> %s", cur_title, matched_mode);
            set_profile_internal(matched_mode, 0, 0, 1);
        } else if (restore_stock) {
            orbis_log_add("FAN", "Saindo do jogo com regra -> restaurando Stock");
            set_profile_internal("stock", 0, 0, 0);
        }

        sleep(2);
    }
    return NULL;
}

static void load_rules_file(void) {
    FILE *fp = fopen(FAN_RULES_FILE, "r");
    if (!fp) return;
    char line[64];
    g_rules_count = 0;
    while (fgets(line, sizeof(line), fp) && g_rules_count < MAX_FAN_RULES) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *m = eq + 1;
        size_t ml = strlen(m);
        while (ml > 0 && (m[ml - 1] == '\n' || m[ml - 1] == '\r' || m[ml - 1] == ' ')) m[--ml] = '\0';
        if (is_valid_title_id(line, 4, 15) && valid_rule_mode(m)) {
            snprintf(g_rules[g_rules_count].title_id, sizeof(g_rules[g_rules_count].title_id), "%s", line);
            snprintf(g_rules[g_rules_count].mode, sizeof(g_rules[g_rules_count].mode), "%s", m);
            g_rules_count++;
        }
    }
    fclose(fp);
}

void thermal_init(void) {
    load_rules_file();
    FILE *ab = fopen(AUTOBACKUP_FILE, "r");
    if (ab) {
        int v = 0;
        if (fscanf(ab, "%d", &v) == 1) g_auto_backup_saves = (v != 0);
        fclose(ab);
    }
    g_th_run = 1;
    uint32_t temp = 0;
    if (read_apu_temp(&temp) == 0) {
        g_current = temp;
    }
    pthread_t tid;
    if (pthread_create(&tid, NULL, thermal_worker, NULL) == 0) {
        pthread_detach(tid);
    }
}

void thermal_stop(void) {
    pthread_mutex_lock(&g_th_lock);
    g_th_run = 0;
    pthread_mutex_unlock(&g_th_lock);
}

uint32_t thermal_get_apu_temp(void) {
    uint32_t t = 0;
    if (read_apu_temp(&t) == 0) return t;
    pthread_mutex_lock(&g_th_lock);
    t = g_current;
    pthread_mutex_unlock(&g_th_lock);
    return t;
}

static void set_profile_internal(const char *mode, int target_temp, int alert_temp, int from_auto) {
    int should_apply = 0;
    int mode_changed = 0;
    pthread_mutex_lock(&g_th_lock);
    if (mode && strcmp(mode, "stock") == 0) {
        g_mode = FAN_STOCK;
        g_target = 79;
        should_apply = (g_last_applied != 0);
        mode_changed = 1;
    } else if (mode && strcmp(mode, "silent") == 0) {
        g_mode = FAN_SILENT;
        g_target = 76;
        should_apply = 1;
        mode_changed = 1;
    } else if (mode && strcmp(mode, "balanced") == 0) {
        g_mode = FAN_BALANCED;
        g_target = 70;
        should_apply = 1;
        mode_changed = 1;
    } else if (mode && strcmp(mode, "cool") == 0) {
        g_mode = FAN_COOL;
        g_target = 62;
        should_apply = 1;
        mode_changed = 1;
    } else if ((mode && strcmp(mode, "manual") == 0) || target_temp > 0) {
        g_mode = FAN_MANUAL;
        if (target_temp > 0) g_target = clamp_t(target_temp);
        should_apply = 1;
        mode_changed = 1;
    }
    if (mode_changed) {
        g_auto_applied = from_auto ? 1 : 0;
    }
    if (alert_temp > 0) {
        g_alert = clamp_alert(alert_temp);
    }
    uint32_t t = g_target;
    pthread_mutex_unlock(&g_th_lock);

    if (should_apply && apply_fan_threshold(t) == 0) {
        pthread_mutex_lock(&g_th_lock);
        g_last_applied = (g_mode == FAN_STOCK) ? 0 : t;
        pthread_mutex_unlock(&g_th_lock);
    }
}

void thermal_set_profile(const char *mode, int target_temp, int alert_temp) {
    set_profile_internal(mode, target_temp, alert_temp, 0);
}

void thermal_get_state(const char **mode_name, uint32_t *target, uint32_t *alert, uint32_t *current) {
    pthread_mutex_lock(&g_th_lock);
    if (mode_name) *mode_name = mode_str(g_mode);
    if (target)    *target = g_target;
    if (alert)     *alert = g_alert;
    if (current)   *current = g_current;
    pthread_mutex_unlock(&g_th_lock);
}

void thermal_append_history_json(strbuf_t *sb) {
    pthread_mutex_lock(&g_th_lock);
    sb_appendf(sb, "[");
    int start = (g_hist_head - g_hist_count + HIST_LEN) % HIST_LEN;
    for (int i = 0; i < g_hist_count; i++) {
        int idx = (start + i) % HIST_LEN;
        sb_appendf(sb, "%s%u", i > 0 ? "," : "", g_hist[idx]);
    }
    sb_appendf(sb, "]");
    pthread_mutex_unlock(&g_th_lock);
}

void thermal_append_rules_json(strbuf_t *sb) {
    pthread_mutex_lock(&g_th_lock);
    sb_appendf(sb, "[");
    for (int i = 0; i < g_rules_count; i++) {
        char esc_tid[32], esc_mode[32];
        json_escape(g_rules[i].title_id, esc_tid, sizeof(esc_tid));
        json_escape(g_rules[i].mode, esc_mode, sizeof(esc_mode));
        sb_appendf(sb, "%s{\"title_id\":\"%s\",\"mode\":\"%s\"}",
                   i > 0 ? "," : "", esc_tid, esc_mode);
    }
    sb_appendf(sb, "]");
    pthread_mutex_unlock(&g_th_lock);
}

int thermal_save_rule(const char *title_id, const char *mode) {
    if (!is_valid_title_id(title_id, 4, 15) || !mode) return -1;

    pthread_mutex_lock(&g_th_lock);
    int found = -1;
    for (int i = 0; i < g_rules_count; i++) {
        if (strcmp(g_rules[i].title_id, title_id) == 0) {
            found = i;
            break;
        }
    }
    if (strcmp(mode, "delete") == 0) {
        if (found >= 0) {
            for (int j = found; j + 1 < g_rules_count; j++) g_rules[j] = g_rules[j + 1];
            g_rules_count--;
        }
    } else if (valid_rule_mode(mode)) {
        if (found >= 0) {
            snprintf(g_rules[found].mode, sizeof(g_rules[found].mode), "%s", mode);
        } else if (g_rules_count < MAX_FAN_RULES) {
            snprintf(g_rules[g_rules_count].title_id, sizeof(g_rules[g_rules_count].title_id), "%s", title_id);
            snprintf(g_rules[g_rules_count].mode, sizeof(g_rules[g_rules_count].mode), "%s", mode);
            g_rules_count++;
        } else {
            pthread_mutex_unlock(&g_th_lock);
            return -1;
        }
    } else {
        pthread_mutex_unlock(&g_th_lock);
        return -1;
    }

#ifndef HOST_SIM
    mkdir(FAN_RULES_DIR, 0755);
#endif
    FILE *fp = fopen(FAN_RULES_FILE, "w");
    if (fp) {
        for (int i = 0; i < g_rules_count; i++) {
            fprintf(fp, "%s=%s\n", g_rules[i].title_id, g_rules[i].mode);
        }
        fclose(fp);
    }
    pthread_mutex_unlock(&g_th_lock);
    orbis_log_add("FAN", "Regra salva: %s -> %s", title_id, mode);
    return 0;
}

void thermal_set_auto_backup(int enabled) {
    pthread_mutex_lock(&g_th_lock);
    g_auto_backup_saves = enabled ? 1 : 0;
#ifndef HOST_SIM
    mkdir(FAN_RULES_DIR, 0755);
#endif
    FILE *fp = fopen(AUTOBACKUP_FILE, "w");
    if (fp) {
        fprintf(fp, "%d\n", g_auto_backup_saves);
        fclose(fp);
    }
    pthread_mutex_unlock(&g_th_lock);
    orbis_log_add("SAVE", "Backup automatico ao fechar jogo: %s", enabled ? "ATIVADO" : "DESATIVADO");
}

int thermal_get_auto_backup(void) {
    pthread_mutex_lock(&g_th_lock);
    int v = g_auto_backup_saves;
    pthread_mutex_unlock(&g_th_lock);
    return v;
}
