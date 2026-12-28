#ifndef AUTOSYNC_CONFIG_H
#define AUTOSYNC_CONFIG_H

#include <stdbool.h>

#define AUTOSYNC_DEFAULT_CONFIG_PATH "/data/autosync/config.ini"

typedef struct {
    char server_ip[64];
    int server_port;
    char console_name[64];
    char api_token[128];
    int poll_interval_sec;
    int socket_timeout_sec;
    bool enabled;
} AutoSyncConfig;

void autosync_config_init_defaults(AutoSyncConfig *cfg);
int autosync_config_load(AutoSyncConfig *cfg, const char *path);

#endif /* AUTOSYNC_CONFIG_H */
