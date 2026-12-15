#ifndef ORBIS_LOG_H
#define ORBIS_LOG_H

#include <stddef.h>

void orbis_log_add(const char *level, const char *fmt, ...);
void orbis_log_append_json(char *buf, size_t cap, size_t *off);

#endif
