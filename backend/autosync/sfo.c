#include "sfo.h"

#include <string.h>

#define SFO_HEADER_SIZE 20u
#define SFO_ENTRY_SIZE  16u
#define SFO_FMT_BINARY  0x0004u
#define SFO_FMT_UTF8    0x0204u

static uint16_t read_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t read_le32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

int autosync_hex_to_aid_le(const char *hex, uint8_t out_le[8]) {
    if (!hex || !out_le) return -1;
    if (hex[0] == '0' && (hex[1] == 'x' || hex[1] == 'X')) {
        hex += 2;
    }
    if (strlen(hex) != 16) return -1;
    uint8_t tmp[8];
    for (size_t i = 0; i < 8; i++) {
        int hi = hex_nibble(hex[i * 2]);
        int lo = hex_nibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return -1;
        tmp[7 - i] = (uint8_t)((hi << 4) | lo);
    }
    memcpy(out_le, tmp, sizeof(tmp));
    return 0;
}

void autosync_aid_le_to_hex(const uint8_t in_le[8], char out_hex[17]) {
    static const char hex_digits[] = "0123456789abcdef";
    if (!in_le || !out_hex) return;
    for (size_t i = 0; i < 8; i++) {
        uint8_t b = in_le[7 - i];
        out_hex[i * 2] = hex_digits[(b >> 4) & 0x0Fu];
        out_hex[i * 2 + 1] = hex_digits[b & 0x0Fu];
    }
    out_hex[16] = '\0';
}

static int validate_header(
    const uint8_t *buf,
    size_t size,
    uint32_t *out_key_start,
    uint32_t *out_data_start,
    uint32_t *out_entries
) {
    if (!buf || size < SFO_HEADER_SIZE) return -1;
    if (buf[0] != 0x00 || buf[1] != 'P' || buf[2] != 'S' || buf[3] != 'F') {
        return -1;
    }
    uint32_t key_start = read_le32(buf + 0x08);
    uint32_t data_start = read_le32(buf + 0x0C);
    uint32_t entries = read_le32(buf + 0x10);

    if ((size_t)entries > (size - SFO_HEADER_SIZE) / SFO_ENTRY_SIZE) return -1;
    size_t index_end = SFO_HEADER_SIZE + (size_t)entries * SFO_ENTRY_SIZE;
    if ((size_t)key_start < index_end || (size_t)key_start > size) return -1;
    if ((size_t)data_start < (size_t)key_start || (size_t)data_start > size) return -1;

    *out_key_start = key_start;
    *out_data_start = data_start;
    *out_entries = entries;
    return 0;
}

static void copy_cstr_bounded(char *dst, size_t dst_size, const uint8_t *src, uint32_t len) {
    if (dst_size == 0) return;
    size_t limit = (len < dst_size - 1) ? (size_t)len : (dst_size - 1);
    size_t out_i = 0;
    for (size_t i = 0; i < limit && src[i] != '\0'; i++) {
        uint8_t c = src[i];
        if (c < 0x20u || c == 0x7Fu) continue;
        dst[out_i++] = (char)c;
    }
    /* Evita cortar uma sequência UTF-8 multibyte no meio. */
    if (out_i > 0 && ((unsigned char)dst[out_i - 1] & 0x80u) != 0) {
        size_t start = out_i - 1;
        while (start > 0 && ((unsigned char)dst[start] & 0xC0u) == 0x80u) {
            start--;
        }
        unsigned char lead = (unsigned char)dst[start];
        size_t expected = 1;
        if ((lead & 0xE0u) == 0xC0u) expected = 2;
        else if ((lead & 0xF0u) == 0xE0u) expected = 3;
        else if ((lead & 0xF8u) == 0xF0u) expected = 4;
        else if ((lead & 0xC0u) == 0x80u) expected = 99; /* continuação órfã */
        if (out_i - start < expected) {
            out_i = start;
        }
    }
    dst[out_i] = '\0';
}

static const char *read_entry_key(
    const uint8_t *buf,
    uint32_t key_start,
    uint32_t data_start,
    uint16_t key_offset
) {
    if ((size_t)key_offset >= (size_t)(data_start - key_start)) return NULL;
    size_t pos = (size_t)key_start + (size_t)key_offset;
    const void *nul = memchr(buf + pos, '\0', (size_t)data_start - pos);
    if (!nul) return NULL;
    return (const char *)(buf + pos);
}

typedef struct {
    const char *key;
    uint16_t data_fmt;
    uint32_t data_len;
    uint32_t data_max;
    size_t abs_off;
} SfoEntryView;

static int decode_entry(
    const uint8_t *buf,
    size_t size,
    uint32_t key_start,
    uint32_t data_start,
    uint32_t idx,
    SfoEntryView *out
) {
    const uint8_t *e = buf + SFO_HEADER_SIZE + (size_t)idx * SFO_ENTRY_SIZE;
    uint16_t key_off = read_le16(e + 0x00);
    uint16_t data_fmt = read_le16(e + 0x02);
    uint32_t data_len = read_le32(e + 0x04);
    uint32_t data_max = read_le32(e + 0x08);
    uint32_t data_off = read_le32(e + 0x0C);

    const char *key = read_entry_key(buf, key_start, data_start, key_off);
    if (!key) return -1;
    if (data_len > data_max) return -1;
    if ((size_t)data_off > size - (size_t)data_start) return -1;
    size_t abs_off = (size_t)data_start + (size_t)data_off;
    if ((size_t)data_max > size - abs_off) return -1;

    out->key = key;
    out->data_fmt = data_fmt;
    out->data_len = data_len;
    out->data_max = data_max;
    out->abs_off = abs_off;
    return 0;
}

int autosync_sfo_parse(const uint8_t *buf, size_t size, AutoSyncSfoInfo *out) {
    if (!out) return -1;
    memset(out, 0, sizeof(*out));

    uint32_t key_start = 0, data_start = 0, entries = 0;
    if (validate_header(buf, size, &key_start, &data_start, &entries) != 0) {
        return -1;
    }

    bool seen_title_id = false;
    bool seen_title = false;
    bool seen_maintitle = false;
    bool seen_savedata_dir = false;
    bool seen_app_ver = false;
    bool seen_category = false;
    bool seen_account_id = false;

    for (uint32_t i = 0; i < entries; i++) {
        SfoEntryView ev;
        if (decode_entry(buf, size, key_start, data_start, i, &ev) != 0) return -1;

        const uint8_t *val = buf + ev.abs_off;
        if (strcmp(ev.key, "TITLE_ID") == 0) {
            if (seen_title_id) return -1;
            seen_title_id = true;
            if (ev.data_fmt == SFO_FMT_UTF8) {
                copy_cstr_bounded(out->title_id, sizeof(out->title_id), val, ev.data_len);
            }
        } else if (strcmp(ev.key, "TITLE") == 0) {
            if (seen_title) return -1;
            seen_title = true;
            if (ev.data_fmt == SFO_FMT_UTF8) {
                copy_cstr_bounded(out->title, sizeof(out->title), val, ev.data_len);
            }
        } else if (strcmp(ev.key, "MAINTITLE") == 0) {
            if (seen_maintitle) return -1;
            seen_maintitle = true;
            if (ev.data_fmt == SFO_FMT_UTF8) {
                copy_cstr_bounded(out->maintitle, sizeof(out->maintitle), val, ev.data_len);
            }
        } else if (strcmp(ev.key, "SAVEDATA_DIRECTORY") == 0) {
            if (seen_savedata_dir) return -1;
            seen_savedata_dir = true;
            if (ev.data_fmt == SFO_FMT_UTF8) {
                copy_cstr_bounded(out->savedata_dir, sizeof(out->savedata_dir), val, ev.data_len);
            }
        } else if (strcmp(ev.key, "APP_VER") == 0) {
            if (seen_app_ver) return -1;
            seen_app_ver = true;
            if (ev.data_fmt == SFO_FMT_UTF8) {
                copy_cstr_bounded(out->app_ver, sizeof(out->app_ver), val, ev.data_len);
            }
        } else if (strcmp(ev.key, "CATEGORY") == 0) {
            if (seen_category) return -1;
            seen_category = true;
            if (ev.data_fmt == SFO_FMT_UTF8) {
                copy_cstr_bounded(out->category, sizeof(out->category), val, ev.data_len);
            }
        } else if (strcmp(ev.key, "ACCOUNT_ID") == 0) {
            if (seen_account_id) return -1;
            seen_account_id = true;
            if (ev.data_fmt == SFO_FMT_BINARY && ev.data_len == 8) {
                autosync_aid_le_to_hex(val, out->account_id_hex);
                out->has_account_id = true;
            }
        }
    }
    return 0;
}

int autosync_sfo_patch_account_id(uint8_t *buf, size_t size, const char *account_id_hex) {
    uint8_t new_aid_le[8];
    if (autosync_hex_to_aid_le(account_id_hex, new_aid_le) != 0) return -1;

    uint32_t key_start = 0, data_start = 0, entries = 0;
    if (validate_header(buf, size, &key_start, &data_start, &entries) != 0) {
        return -1;
    }

    size_t target_off = 0;
    uint32_t target_idx = 0;
    bool found = false;

    for (uint32_t i = 0; i < entries; i++) {
        SfoEntryView ev;
        if (decode_entry(buf, size, key_start, data_start, i, &ev) != 0) return -1;
        if (strcmp(ev.key, "ACCOUNT_ID") != 0) continue;

        if (found) return -1;
        if (ev.data_fmt != SFO_FMT_BINARY || ev.data_len != 8 || ev.data_max < 8) return -1;

        target_off = ev.abs_off;
        target_idx = i;
        found = true;
    }

    if (!found) return -1;

    size_t target_end = target_off + 8u;
    for (uint32_t i = 0; i < entries; i++) {
        if (i == target_idx) continue;
        SfoEntryView ev;
        if (decode_entry(buf, size, key_start, data_start, i, &ev) != 0) return -1;
        size_t other_end = ev.abs_off + (size_t)ev.data_max;
        if (target_off < other_end && ev.abs_off < target_end) {
            return -1; /* região ACCOUNT_ID sobrepõe outra entrada */
        }
    }

    memcpy(buf + target_off, new_aid_le, 8u);
    return 0;
}

static int parse_app_ver(const char *s, unsigned long *out_major, unsigned long *out_minor) {
    if (!s || !out_major || !out_minor) return -1;

    unsigned long major = 0;
    size_t maj_digits = 0;
    const char *p = s;
    while (*p >= '0' && *p <= '9') {
        if (maj_digits >= 4u) return -1;
        major = major * 10ul + (unsigned long)(*p - '0');
        maj_digits++;
        p++;
    }
    if (maj_digits == 0u || *p != '.') return -1;
    p++;

    unsigned long minor = 0;
    size_t min_digits = 0;
    while (*p >= '0' && *p <= '9') {
        if (min_digits >= 4u) return -1;
        minor = minor * 10ul + (unsigned long)(*p - '0');
        min_digits++;
        p++;
    }
    if (min_digits == 0u || *p != '\0') return -1;

    *out_major = major;
    *out_minor = minor;
    return 0;
}

int autosync_sfo_compare_app_ver(const char *a, const char *b) {
    unsigned long a_maj = 0, a_min = 0;
    unsigned long b_maj = 0, b_min = 0;
    if (parse_app_ver(a, &a_maj, &a_min) != 0 ||
        parse_app_ver(b, &b_maj, &b_min) != 0) {
        return -2;
    }
    if (a_maj < b_maj) return -1;
    if (a_maj > b_maj) return 1;
    if (a_min < b_min) return -1;
    if (a_min > b_min) return 1;
    return 0;
}
