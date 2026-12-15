#ifndef ORBIS_SYSTEM_INFO_H
#define ORBIS_SYSTEM_INFO_H

#include <stddef.h>

void sys_get_local_ip(char *out, size_t out_len);
void sys_get_active_title(char *out, size_t out_len);
void sys_append_disks_json(char *buf, size_t cap, size_t *off);
void sys_append_processes_json(char *buf, size_t cap, size_t *off, char *active_title, size_t title_len, int *proc_count, double *used_mem_mb);
void sys_append_apps_json(char *buf, size_t cap, size_t *off);
void sys_append_media_json(char *buf, size_t cap, size_t *off);
void sys_append_saves_json(char *buf, size_t cap, size_t *off);
int  sys_launch_app(const char *title_id, int *err_code);
int  sys_kill_app(const char *title_id, int *err_code);
int  sys_get_cpu_pct(void);
int  sys_eject_usb(const char *mount_point, char *err_out, size_t err_len);
void sys_append_klog_json(char *buf, size_t cap, size_t *off);
int  sys_backup_save_title(const char *title_id);

#endif
