#ifndef ORBIS_COMMON_H
#define ORBIS_COMMON_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#define ORBIS_HTTP_PORT 7070
#define ELFLDR_PORT     9021
#define STREAM_CHUNK    (64 * 1024)

void orbis_notify(const char *msg);
void orbis_buzzer(int mode);
void orbis_reboot(void);

void appendf(char *buf, size_t cap, size_t *off, const char *fmt, ...);
void json_escape(const char *src, char *dst, size_t dst_len);
void url_decode(const char *src, char *dst, size_t dst_len);
int  extract_query_param(const char *req, const char *key, char *out, size_t out_len);

void send_http_bytes(int fd, const char *status, const char *ctype, const char *extra_hdrs, const void *body, size_t len);
void send_http_json(int fd, const char *status, const char *json);

#endif
