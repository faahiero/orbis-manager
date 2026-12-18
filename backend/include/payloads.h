#ifndef ORBIS_PAYLOADS_H
#define ORBIS_PAYLOADS_H

#include "orbis_common.h"

void payloads_append_json(strbuf_t *sb);
int  payloads_launch(const char *filename);

void autoload_append_json(strbuf_t *sb);
int  autoload_save_list(const char *csv_names);
int  autoload_run_all(void);
void autoload_start_on_boot(void);

void plugins_append_json(strbuf_t *sb);
int  plugins_set_enabled(const char *name, int enabled);

#endif
