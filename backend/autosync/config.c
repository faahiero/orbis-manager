#include "config.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif

static bool is_ascii_space(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}

static char ascii_lower(char c) {
    if (c >= 'A' && c <= 'Z') return (char)(c + ('a' - 'A'));
    return c;
}

static bool str_eq_ci_ascii(const char *a, const char *b) {
    while (*a && *b) {
        if (ascii_lower(*a) != ascii_lower(*b)) return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static char *trim_inplace(char *s) {
    while (*s && is_ascii_space((unsigned char)*s)) {
        s++;
    }
    size_t len = strlen(s);
    while (len > 0 && is_ascii_space((unsigned char)s[len - 1])) {
        s[--len] = '\0';
    }
    return s;
}

static bool has_control_chars(const char *s) {
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p < 0x20 || *p == 0x7f) return true;
    }
    return false;
}

static bool has_whitespace_or_control(const char *s) {
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p <= 0x20 || *p == 0x7f) return true;
    }
    return false;
}

static void log_sanitized(int line_no, const char *label, const char *val) {
    char clean[64];
    size_t i = 0;
    if (val) {
        for (; val[i] && i < sizeof(clean) - 1; i++) {
            unsigned char c = (unsigned char)val[i];
            clean[i] = (c < 0x20 || c == 0x7f) ? '?' : (char)c;
        }
    }
    clean[i] = '\0';
    fprintf(stderr, "[AutoSync Config] Linha %d: %s (%s).\n", line_no, label, clean);
}

static bool parse_strict_int(const char *val, int min_v, int max_v, int *out) {
    if (!val || *val == '\0') return false;
    for (const char *p = val; *p; p++) {
        if (*p < '0' || *p > '9') return false;
    }
    errno = 0;
    char *end = NULL;
    long parsed = strtol(val, &end, 10);
    if (errno != 0 || end == val || *end != '\0') return false;
    if (parsed < min_v || parsed > max_v) return false;
    *out = (int)parsed;
    return true;
}

static void copy_field(char *dst, size_t dst_size, const char *val, const char *key, int line_no) {
    size_t vlen = strlen(val);
    if (vlen >= dst_size) {
        log_sanitized(line_no, "valor muito longo para chave", key);
        return;
    }
    memcpy(dst, val, vlen + 1);
}

void autosync_config_init_defaults(AutoSyncConfig *cfg) {
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    snprintf(cfg->server_ip, sizeof(cfg->server_ip), "%s", "192.168.1.100");
    cfg->server_port = 8095;
    snprintf(cfg->console_name, sizeof(cfg->console_name), "%s", "PS4-Principal");
    cfg->api_token[0] = '\0';
    cfg->poll_interval_sec = 10;
    cfg->socket_timeout_sec = 15;
    cfg->enabled = false;
}

int autosync_config_load(AutoSyncConfig *cfg, const char *path) {
    if (!cfg || !path) return -1;
    autosync_config_init_defaults(cfg);

    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) {
        return -1;
    }
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return -1;
    }
    FILE *fp = fdopen(fd, "r");
    if (!fp) {
        close(fd);
        return -1;
    }

    char line[512];
    int line_no = 0;
    while (fgets(line, sizeof(line), fp)) {
        line_no++;
        if (strchr(line, '\n') == NULL && !feof(fp)) {
            int ch;
            while ((ch = fgetc(fp)) != '\n' && ch != EOF) {
            }
            fprintf(stderr, "[AutoSync Config] Linha %d excede %zu bytes (ignorada).\n",
                    line_no, sizeof(line) - 1);
            continue;
        }

        char *start = line;
        if (line_no == 1 &&
            (unsigned char)start[0] == 0xEF &&
            (unsigned char)start[1] == 0xBB &&
            (unsigned char)start[2] == 0xBF) {
            start += 3;
        }

        char *trimmed = trim_inplace(start);
        if (trimmed[0] == '\0' || trimmed[0] == '#' || trimmed[0] == ';') {
            continue;
        }
        char *eq = strchr(trimmed, '=');
        if (!eq) {
            fprintf(stderr, "[AutoSync Config] Linha %d ignorada (sem '=').\n", line_no);
            continue;
        }
        *eq = '\0';

        char *key = trim_inplace(trimmed);
        char *val = trim_inplace(eq + 1);

        if (strcmp(key, "server_ip") == 0) {
            if (val[0] != '\0' && !has_whitespace_or_control(val)) {
                copy_field(cfg->server_ip, sizeof(cfg->server_ip), val, key, line_no);
            } else {
                fprintf(stderr, "[AutoSync Config] Linha %d: server_ip inválido.\n", line_no);
            }
        } else if (strcmp(key, "server_port") == 0) {
            int port = 0;
            if (parse_strict_int(val, 1, 65535, &port)) {
                cfg->server_port = port;
            } else {
                log_sanitized(line_no, "server_port inválido", val);
            }
        } else if (strcmp(key, "console_name") == 0) {
            if (val[0] != '\0' && !has_control_chars(val)) {
                copy_field(cfg->console_name, sizeof(cfg->console_name), val, key, line_no);
            } else {
                fprintf(stderr, "[AutoSync Config] Linha %d: console_name inválido.\n", line_no);
            }
        } else if (strcmp(key, "api_token") == 0) {
            if (has_whitespace_or_control(val)) {
                fprintf(stderr, "[AutoSync Config] Linha %d: api_token contém caractere inválido (ignorado).\n", line_no);
            } else {
                copy_field(cfg->api_token, sizeof(cfg->api_token), val, key, line_no);
            }
        } else if (strcmp(key, "poll_interval_sec") == 0) {
            int interval = 0;
            if (parse_strict_int(val, 3, 3600, &interval)) {
                cfg->poll_interval_sec = interval;
            } else {
                log_sanitized(line_no, "poll_interval_sec inválido", val);
            }
        } else if (strcmp(key, "socket_timeout_sec") == 0) {
            int timeout_s = 0;
            if (parse_strict_int(val, 2, 120, &timeout_s)) {
                cfg->socket_timeout_sec = timeout_s;
            } else {
                log_sanitized(line_no, "socket_timeout_sec inválido", val);
            }
        } else if (strcmp(key, "enabled") == 0) {
            if (strcmp(val, "1") == 0 || str_eq_ci_ascii(val, "true")) {
                cfg->enabled = true;
            } else if (strcmp(val, "0") == 0 || str_eq_ci_ascii(val, "false")) {
                cfg->enabled = false;
            } else {
                log_sanitized(line_no, "valor inválido para enabled", val);
            }
        } else {
            log_sanitized(line_no, "chave desconhecida", key);
        }
    }

    int read_err = ferror(fp);
    int saved_errno = read_err ? errno : 0;
    fclose(fp);
    if (read_err) {
        autosync_config_init_defaults(cfg);
        errno = saved_errno;
        return -1;
    }
    return 0;
}
