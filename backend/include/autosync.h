#ifndef ORBIS_AUTOSYNC_H
#define ORBIS_AUTOSYNC_H

#include "orbis_common.h"

void autosync_init(void);
void autosync_stop(void);

void autosync_handle_get_config(int client_fd);
void autosync_handle_post_config(int client_fd, const char *body);
void autosync_handle_health(int client_fd);
void autosync_handle_remote(int client_fd);
void autosync_handle_versions(int client_fd, const char *req);
void autosync_handle_backup(int client_fd, const char *req, const char *body);
void autosync_handle_restore(int client_fd, const char *req, const char *body);
void autosync_handle_delete(int client_fd, const char *req, const char *body);

/* Triggered automatically when a game closes and auto-backup is enabled. */
int  autosync_backup_title_all_users(const char *title_id);

/* Copy configured PC server IP into out. Returns 0 if set and non-empty. */
int  autosync_get_server_ip(char *out, size_t out_len);

#endif
