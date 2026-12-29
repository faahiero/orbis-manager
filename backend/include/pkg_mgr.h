#ifndef ORBIS_PKG_MGR_H
#define ORBIS_PKG_MGR_H

#include "orbis_common.h"

void pkg_mgr_append_json(strbuf_t *sb);
void pkg_mgr_append_job_json(strbuf_t *sb);
int  pkg_mgr_install_async(const char *path, const char *post_action);
int  pkg_mgr_set_post_action(const char *post_action);
void pkg_mgr_set_auto_delete(int enabled);
void pkg_mgr_clear_queue(void);
void pkg_mgr_pc_clear_queue(void);
int  pkg_mgr_uninstall(const char *title_id, int *err_code);

/* SuperPSX PC library integration (pull .pkg/.fpkg over LAN HTTP). */
int  pkg_mgr_pc_list(const char *host, int port, strbuf_t *out_json);
int  pkg_mgr_pc_install_async(const char *host, int port, const char *name, const char *post_action, int auto_install);

#endif
