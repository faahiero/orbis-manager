#ifndef ORBIS_THERMAL_H
#define ORBIS_THERMAL_H

#include "orbis_common.h"

typedef enum {
    FAN_STOCK = 0,
    FAN_SILENT = 1,
    FAN_BALANCED = 2,
    FAN_COOL = 3,
    FAN_MANUAL = 4
} fan_mode_t;

void     thermal_init(void);
void     thermal_stop(void);
uint32_t thermal_get_apu_temp(void);
void     thermal_set_profile(const char *mode, int target_temp, int alert_temp);
void     thermal_get_state(const char **mode_name, uint32_t *target, uint32_t *alert, uint32_t *current);
void     thermal_append_history_json(strbuf_t *sb);
void     thermal_append_rules_json(strbuf_t *sb);
int      thermal_save_rule(const char *title_id, const char *mode);
void     thermal_set_auto_backup(int enabled);
int      thermal_get_auto_backup(void);

#endif
