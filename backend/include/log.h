#ifndef ORBIS_LOG_H
#define ORBIS_LOG_H

#include "orbis_common.h"

void orbis_log_add(const char *level, const char *fmt, ...);
void orbis_log_append_json(strbuf_t *sb);

#endif
