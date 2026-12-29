#include "sfo.h"
#include "sha256.h"

#include <string.h>

static const uint8_t SFO_PSID_HMAC_KEY[16] = {
    0x13, 0xD1, 0xDF, 0x06, 0x75, 0xC9, 0xFD, 0x95,
    0x0A, 0x17, 0xE5, 0x64, 0xC2, 0x77, 0x7F, 0x2C
};

static void write_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void write_le64(uint8_t *p, uint64_t v) {
    write_le32(p, (uint32_t)(v & 0xFFFFFFFFULL));
    write_le32(p + 4, (uint32_t)((v >> 32) & 0xFFFFFFFFULL));
}

static void hmac_sha256(const uint8_t *key, size_t key_len,
                        const uint8_t *msg, size_t msg_len,
                        uint8_t out[32]) {
    uint8_t k_pad[64];
    memset(k_pad, 0, sizeof(k_pad));
    if (key_len > sizeof(k_pad)) {
        AutoSyncSha256 kctx;
        autosync_sha256_init(&kctx);
        autosync_sha256_update(&kctx, key, key_len);
        autosync_sha256_final(&kctx, k_pad);
    } else {
        memcpy(k_pad, key, key_len);
    }

    uint8_t ipad[64], opad[64];
    for (size_t i = 0; i < 64; i++) {
        ipad[i] = k_pad[i] ^ 0x36u;
        opad[i] = k_pad[i] ^ 0x5cu;
    }

    uint8_t inner[32];
    AutoSyncSha256 ctx;
    autosync_sha256_init(&ctx);
    autosync_sha256_update(&ctx, ipad, sizeof(ipad));
    autosync_sha256_update(&ctx, msg, msg_len);
    autosync_sha256_final(&ctx, inner);

    autosync_sha256_init(&ctx);
    autosync_sha256_update(&ctx, opad, sizeof(opad));
    autosync_sha256_update(&ctx, inner, sizeof(inner));
    autosync_sha256_final(&ctx, out);
}

#define SFO_HEADER_SIZE 20u
#define SFO_ENTRY_SIZE  16u
#define SFO_FMT_BINARY  0x0004u
#define SFO_FMT_UTF8    0x0204u
#define SFO_FMT_UINT32  0x0404u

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
    bool seen_subtitle = false;
    bool seen_detail = false;
    bool seen_savedata_dir = false;
    bool seen_savedata_blocks = false;
    bool seen_savedata_list_param = false;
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
        } else if (strcmp(ev.key, "SUBTITLE") == 0) {
            if (seen_subtitle) return -1;
            seen_subtitle = true;
            if (ev.data_fmt == SFO_FMT_UTF8) {
                copy_cstr_bounded(out->subtitle, sizeof(out->subtitle), val, ev.data_len);
            }
        } else if (strcmp(ev.key, "DETAIL") == 0) {
            if (seen_detail) return -1;
            seen_detail = true;
            if (ev.data_fmt == SFO_FMT_UTF8) {
                copy_cstr_bounded(out->detail, sizeof(out->detail), val, ev.data_len);
            }
        } else if (strcmp(ev.key, "SAVEDATA_DIRECTORY") == 0) {
            if (seen_savedata_dir) return -1;
            seen_savedata_dir = true;
            if (ev.data_fmt == SFO_FMT_UTF8) {
                copy_cstr_bounded(out->savedata_dir, sizeof(out->savedata_dir), val, ev.data_len);
            }
        } else if (strcmp(ev.key, "SAVEDATA_BLOCKS") == 0) {
            if (seen_savedata_blocks) return -1;
            seen_savedata_blocks = true;
            if (ev.data_fmt == SFO_FMT_BINARY || ev.data_fmt == SFO_FMT_UINT32) {
                if (ev.data_len == 8) {
                    uint64_t lo = (uint64_t)read_le32(val);
                    uint64_t hi = (uint64_t)read_le32(val + 4);
                    out->savedata_blocks = lo | (hi << 32);
                    out->has_savedata_blocks = true;
                } else if (ev.data_len == 4) {
                    out->savedata_blocks = (uint64_t)read_le32(val);
                    out->has_savedata_blocks = true;
                }
            }
        } else if (strcmp(ev.key, "SAVEDATA_LIST_PARAM") == 0) {
            if (seen_savedata_list_param) return -1;
            seen_savedata_list_param = true;
            if ((ev.data_fmt == SFO_FMT_BINARY || ev.data_fmt == SFO_FMT_UINT32) &&
                ev.data_len == 4) {
                out->savedata_list_param = read_le32(val);
                out->has_savedata_list_param = true;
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

static int entry_overlaps_any(
    const uint8_t *buf,
    size_t size,
    uint32_t key_start,
    uint32_t data_start,
    uint32_t entries,
    uint32_t target_idx,
    size_t target_off,
    size_t target_len
) {
    if (target_len > size - target_off) return 1;
    size_t target_end = target_off + target_len;
    for (uint32_t i = 0; i < entries; i++) {
        if (i == target_idx) continue;
        SfoEntryView ev;
        if (decode_entry(buf, size, key_start, data_start, i, &ev) != 0) return 1;
        size_t other_end = ev.abs_off + (size_t)ev.data_max;
        if (target_off < other_end && ev.abs_off < target_end) {
            return 1;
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

    if (entry_overlaps_any(buf, size, key_start, data_start, entries, target_idx, target_off, 8u)) {
        return -1; /* região ACCOUNT_ID sobrepõe outra entrada */
    }

    memcpy(buf + target_off, new_aid_le, 8u);
    return 0;
}

static int find_params_entry(const uint8_t *buf, size_t size, size_t *out_off, uint32_t *out_len) {
    uint32_t key_start = 0, data_start = 0, entries = 0;
    if (validate_header(buf, size, &key_start, &data_start, &entries) != 0) {
        return -1;
    }
    bool found = false;
    uint32_t target_idx = 0;
    SfoEntryView target_ev;
    memset(&target_ev, 0, sizeof(target_ev));

    for (uint32_t i = 0; i < entries; i++) {
        SfoEntryView ev;
        if (decode_entry(buf, size, key_start, data_start, i, &ev) != 0) return -1;
        if (strcmp(ev.key, "PARAMS") != 0) continue;
        if (found) return -1; /* duplicate PARAMS */
        if (ev.data_fmt != SFO_FMT_BINARY) return -1;
        if (ev.data_len < 0x74u || ev.data_max < 0x74u) return 1;
        found = true;
        target_idx = i;
        target_ev = ev;
    }
    if (!found) return 1;
    if (entry_overlaps_any(buf, size, key_start, data_start, entries,
                           target_idx, target_ev.abs_off, (size_t)target_ev.data_max)) {
        return -1;
    }
    *out_off = target_ev.abs_off;
    *out_len = target_ev.data_len;
    return 0;
}

int autosync_sfo_patch_params_user_id(uint8_t *buf, size_t size, uint32_t user_id) {
    size_t off = 0;
    uint32_t len = 0;
    int rc = find_params_entry(buf, size, &off, &len);
    if (rc != 0) return rc;
    uint8_t *p = buf + off;
    write_le32(p + 0x04, user_id);
    /* Ensure title_id_2 mirrors title_id_1 and clear fake_owner / corrupt_flag */
    memcpy(p + 0x3C, p + 0x2C, 0x10u);
    write_le32(p + 0x58, 0u);
    write_le32(p + 0x70, 0u);
    return 0;
}

int autosync_sfo_patch_params_psid(uint8_t *buf, size_t size, const uint8_t psid[16]) {
    if (!psid) return -1;
    size_t off = 0;
    uint32_t len = 0;
    int rc = find_params_entry(buf, size, &off, &len);
    if (rc != 0) return rc;
    uint8_t digest[32];
    hmac_sha256(SFO_PSID_HMAC_KEY, sizeof(SFO_PSID_HMAC_KEY), psid, 16u, digest);
    memcpy(buf + off + 0x08, digest, 32u);
    return 0;
}

int autosync_sfo_patch_savedata_dir(uint8_t *buf, size_t size, const char *dir_name) {
    if (!dir_name || dir_name[0] == '\0') return -1;
    size_t dlen = strlen(dir_name);
    if (dlen > 31u) return -1;
    for (size_t i = 0; i < dlen; i++) {
        unsigned char c = (unsigned char)dir_name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            return -1;
        }
    }

    uint32_t key_start = 0, data_start = 0, entries = 0;
    if (validate_header(buf, size, &key_start, &data_start, &entries) != 0) {
        return -1;
    }

    bool found = false;
    uint32_t target_idx = 0;
    SfoEntryView target_ev;
    memset(&target_ev, 0, sizeof(target_ev));

    for (uint32_t i = 0; i < entries; i++) {
        SfoEntryView ev;
        if (decode_entry(buf, size, key_start, data_start, i, &ev) != 0) return -1;
        if (strcmp(ev.key, "SAVEDATA_DIRECTORY") != 0) continue;
        if (found) return -1;
        if (ev.data_fmt != SFO_FMT_UTF8) return -1;
        found = true;
        target_idx = i;
        target_ev = ev;
    }
    if (!found) return 1;
    if (dlen + 1u > (size_t)target_ev.data_max) return -1;
    if (entry_overlaps_any(buf, size, key_start, data_start, entries,
                           target_idx, target_ev.abs_off, (size_t)target_ev.data_max)) {
        return -1;
    }

    memset(buf + target_ev.abs_off, 0, (size_t)target_ev.data_max);
    memcpy(buf + target_ev.abs_off, dir_name, dlen);
    uint8_t *e = buf + SFO_HEADER_SIZE + (size_t)target_idx * SFO_ENTRY_SIZE;
    write_le32(e + 0x04, (uint32_t)(dlen + 1u));
    return 0;
}

int autosync_sfo_patch_savedata_blocks(uint8_t *buf, size_t size, uint64_t blocks) {
    uint32_t key_start = 0, data_start = 0, entries = 0;
    if (validate_header(buf, size, &key_start, &data_start, &entries) != 0) {
        return -1;
    }

    bool found = false;
    uint32_t target_idx = 0;
    SfoEntryView target_ev;
    memset(&target_ev, 0, sizeof(target_ev));

    for (uint32_t i = 0; i < entries; i++) {
        SfoEntryView ev;
        if (decode_entry(buf, size, key_start, data_start, i, &ev) != 0) return -1;
        if (strcmp(ev.key, "SAVEDATA_BLOCKS") != 0) continue;
        if (found) return -1;
        if (ev.data_fmt != SFO_FMT_BINARY && ev.data_fmt != SFO_FMT_UINT32) return -1;
        found = true;
        target_idx = i;
        target_ev = ev;
    }
    if (!found) return 1;
    if (target_ev.data_len != 8u && target_ev.data_len != 4u) return -1;
    if (entry_overlaps_any(buf, size, key_start, data_start, entries,
                           target_idx, target_ev.abs_off, (size_t)target_ev.data_max)) {
        return -1;
    }

    if (target_ev.data_len == 8u) {
        write_le64(buf + target_ev.abs_off, blocks);
    } else {
        if (blocks > 0xFFFFFFFFULL) return -1;
        write_le32(buf + target_ev.abs_off, (uint32_t)blocks);
    }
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
