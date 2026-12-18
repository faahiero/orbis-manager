#ifndef ORBIS_COMMON_H
#define ORBIS_COMMON_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#define ORBIS_HTTP_PORT 7070
#define ELFLDR_PORT     9021
#define STREAM_CHUNK    (64 * 1024)
#define STRBUF_MAX_CAP  (2 * 1024 * 1024)
#define STREAM_TIMEOUT_SEC 300
#define DEFAULT_TIMEOUT_SEC 30

typedef struct {
    char  *data;
    size_t len;
    size_t cap;
    int    oom;
} strbuf_t;

void orbis_notify(const char *msg);
void orbis_buzzer(int mode);
void orbis_reboot(void);

int  sb_init(strbuf_t *sb, size_t initial_cap);
void sb_free(strbuf_t *sb);
int  sb_appendf(strbuf_t *sb, const char *fmt, ...);
int  sb_check_oom(strbuf_t *sb);

void json_escape(const char *src, char *dst, size_t dst_len);
void url_decode(const char *src, char *dst, size_t dst_len);
int  extract_query_param(const char *req, const char *key, char *out, size_t out_len);
int  is_valid_title_id(const char *tid, size_t min_len, size_t max_len);

void send_http_bytes(int fd, const char *status, const char *ctype, const char *extra_hdrs, const void *body, size_t len);
void send_http_json(int fd, const char *status, const char *json);
void send_sb_json(int fd, strbuf_t *sb);

/* Extract form parameter from POST body (application/x-www-form-urlencoded) */
int extract_form_param(const char *body, const char *key, char *out, size_t out_len);

#endif
