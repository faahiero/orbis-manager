#ifndef ORBIS_PKG_MGR_H
#define ORBIS_PKG_MGR_H

#include <stddef.h>

void pkg_mgr_append_json(char *buf, size_t cap, size_t *off);
void pkg_mgr_append_job_json(char *buf, size_t cap, size_t *off);
int  pkg_mgr_install_async(const char *path, const char *post_action);
int  pkg_mgr_set_post_action(const char *post_action);
void pkg_mgr_set_auto_delete(int enabled);
void pkg_mgr_clear_queue(void);
int  pkg_mgr_uninstall(const char *title_id, int *err_code);

#endif
