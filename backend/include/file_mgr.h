#ifndef ORBIS_FILE_MGR_H
#define ORBIS_FILE_MGR_H

#include <stddef.h>

void file_mgr_handle_list(int client_fd, const char *req);
void file_mgr_handle_download(int client_fd, const char *req);
void file_mgr_handle_upload(int client_fd, const char *req, const char *body_start, size_t body_avail);
void file_mgr_handle_save_text(int client_fd, const char *req, const char *body_start, size_t body_avail);
void file_mgr_handle_mkdir(int client_fd, const char *req, const char *body);
void file_mgr_handle_delete(int client_fd, const char *req, const char *body);
void file_mgr_handle_rename(int client_fd, const char *req, const char *body);
void file_mgr_handle_copy(int client_fd, const char *req, const char *body);
void file_mgr_handle_zip(int client_fd, const char *req);
void file_mgr_handle_cleanup_scan(int client_fd);
void file_mgr_handle_app_icon(int client_fd, const char *req);
void file_mgr_handle_webkitty(int client_fd, const char *req);

#endif
