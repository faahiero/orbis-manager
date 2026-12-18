#include "log.h"
#include "orbis_common.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <time.h>

#define MAX_LOGS 80

typedef struct {
    time_t ts;
    char   level[8];
    char   msg[192];
} log_entry_t;

static pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;
static log_entry_t g_logs[MAX_LOGS];
static int g_log_head = 0;
static int g_log_count = 0;

void orbis_log_add(const char *level, const char *fmt, ...) {
    char msg[192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    pthread_mutex_lock(&g_log_lock);
    g_logs[g_log_head].ts = time(NULL);
    snprintf(g_logs[g_log_head].level, sizeof(g_logs[g_log_head].level), "%s", level ? level : "INFO");
    snprintf(g_logs[g_log_head].msg, sizeof(g_logs[g_log_head].msg), "%s", msg);
    g_log_head = (g_log_head + 1) % MAX_LOGS;
    if (g_log_count < MAX_LOGS) {
        g_log_count++;
    }
    pthread_mutex_unlock(&g_log_lock);

#ifdef HOST_SIM
    printf("[%s] %s\n", level ? level : "INFO", msg);
    fflush(stdout);
#endif
}

void orbis_log_append_json(strbuf_t *sb) {
    pthread_mutex_lock(&g_log_lock);
    sb_appendf(sb, "[");
    int start = (g_log_head - g_log_count + MAX_LOGS) % MAX_LOGS;
    for (int i = 0; i < g_log_count; i++) {
        int idx = (start + i) % MAX_LOGS;
        char esc_msg[384], esc_lvl[16];
        json_escape(g_logs[idx].msg, esc_msg, sizeof(esc_msg));
        json_escape(g_logs[idx].level, esc_lvl, sizeof(esc_lvl));
        sb_appendf(
            sb,
            "%s{\"ts\":%ld,\"level\":\"%s\",\"msg\":\"%s\"}",
            i > 0 ? "," : "",
            (long)g_logs[idx].ts,
            esc_lvl,
            esc_msg
        );
    }
    sb_appendf(sb, "]");
    pthread_mutex_unlock(&g_log_lock);
}
