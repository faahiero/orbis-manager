#include "sha256.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(__ORBIS__) && !defined(O_NOFOLLOW)
#error "PS4 Orbis requer O_NOFOLLOW para leitura segura contra symlinks"
#endif

#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif

#define AUTOSYNC_SHA256_BUF_SIZE (64u * 1024u)

static const uint32_t K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static uint32_t rotr32(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32u - n));
}

static uint32_t ch32(uint32_t x, uint32_t y, uint32_t z) {
    return (x & y) ^ ((~x) & z);
}

static uint32_t maj32(uint32_t x, uint32_t y, uint32_t z) {
    return (x & y) ^ (x & z) ^ (y & z);
}

static uint32_t ep0(uint32_t x) {
    return rotr32(x, 2u) ^ rotr32(x, 13u) ^ rotr32(x, 22u);
}

static uint32_t ep1(uint32_t x) {
    return rotr32(x, 6u) ^ rotr32(x, 11u) ^ rotr32(x, 25u);
}

static uint32_t sig0(uint32_t x) {
    return rotr32(x, 7u) ^ rotr32(x, 18u) ^ (x >> 3u);
}

static uint32_t sig1(uint32_t x) {
    return rotr32(x, 17u) ^ rotr32(x, 19u) ^ (x >> 10u);
}

static uint32_t load_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) |
           (uint32_t)p[3];
}

static void store_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)((v >> 24) & 0xFFu);
    p[1] = (uint8_t)((v >> 16) & 0xFFu);
    p[2] = (uint8_t)((v >> 8) & 0xFFu);
    p[3] = (uint8_t)(v & 0xFFu);
}

static void sha256_transform(AutoSyncSha256 *ctx, const uint8_t block[64]) {
    uint32_t w[64];
    for (size_t i = 0; i < 16; i++) {
        w[i] = load_be32(block + (i * 4u));
    }
    for (size_t i = 16; i < 64; i++) {
        w[i] = sig1(w[i - 2]) + w[i - 7] + sig0(w[i - 15]) + w[i - 16];
    }

    uint32_t a = ctx->state[0];
    uint32_t b = ctx->state[1];
    uint32_t c = ctx->state[2];
    uint32_t d = ctx->state[3];
    uint32_t e = ctx->state[4];
    uint32_t f = ctx->state[5];
    uint32_t g = ctx->state[6];
    uint32_t h = ctx->state[7];

    for (size_t i = 0; i < 64; i++) {
        uint32_t t1 = h + ep1(e) + ch32(e, f, g) + K[i] + w[i];
        uint32_t t2 = ep0(a) + maj32(a, b, c);
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }

    ctx->state[0] += a;
    ctx->state[1] += b;
    ctx->state[2] += c;
    ctx->state[3] += d;
    ctx->state[4] += e;
    ctx->state[5] += f;
    ctx->state[6] += g;
    ctx->state[7] += h;
}

void autosync_sha256_init(AutoSyncSha256 *ctx) {
    if (!ctx) return;
    ctx->datalen = 0;
    ctx->bitlen = 0;
    ctx->state[0] = 0x6a09e667u;
    ctx->state[1] = 0xbb67ae85u;
    ctx->state[2] = 0x3c6ef372u;
    ctx->state[3] = 0xa54ff53au;
    ctx->state[4] = 0x510e527fu;
    ctx->state[5] = 0x9b05688cu;
    ctx->state[6] = 0x1f83d9abu;
    ctx->state[7] = 0x5be0cd19u;
}

void autosync_sha256_update(AutoSyncSha256 *ctx, const uint8_t *data, size_t len) {
    if (!ctx || (!data && len > 0)) return;

    size_t offset = 0;
    if (ctx->datalen > 0) {
        size_t need = 64u - ctx->datalen;
        size_t take = (len < need) ? len : need;
        memcpy(ctx->data + ctx->datalen, data, take);
        ctx->datalen += take;
        offset += take;
        if (ctx->datalen == 64u) {
            sha256_transform(ctx, ctx->data);
            ctx->bitlen += 512u;
            ctx->datalen = 0;
        }
    }

    while (offset + 64u <= len) {
        sha256_transform(ctx, data + offset);
        ctx->bitlen += 512u;
        offset += 64u;
    }

    if (offset < len) {
        size_t rem = len - offset;
        memcpy(ctx->data, data + offset, rem);
        ctx->datalen = rem;
    }
}

static void secure_zero(void *p, size_t n) {
    if (!p) return;
    volatile uint8_t *vp = (volatile uint8_t *)p;
    while (n--) {
        *vp++ = 0;
    }
}

void autosync_sha256_final(AutoSyncSha256 *ctx, uint8_t out_digest[32]) {
    if (!ctx || !out_digest) return;

    size_t i = ctx->datalen;
    ctx->data[i++] = 0x80u;
    if (i > 56u) {
        while (i < 64u) {
            ctx->data[i++] = 0x00u;
        }
        sha256_transform(ctx, ctx->data);
        i = 0;
    }
    while (i < 56u) {
        ctx->data[i++] = 0x00u;
    }

    ctx->bitlen += (uint64_t)ctx->datalen * 8u;
    store_be32(ctx->data + 56, (uint32_t)(ctx->bitlen >> 32));
    store_be32(ctx->data + 60, (uint32_t)(ctx->bitlen & 0xFFFFFFFFu));
    sha256_transform(ctx, ctx->data);

    for (size_t j = 0; j < 8; j++) {
        store_be32(out_digest + (j * 4u), ctx->state[j]);
    }
    secure_zero(ctx, sizeof(*ctx));
}

void autosync_sha256_hex(const uint8_t digest[32], char out_hex[65]) {
    static const char hex_digits[] = "0123456789abcdef";
    if (!digest || !out_hex) return;
    for (size_t i = 0; i < 32; i++) {
        out_hex[i * 2u] = hex_digits[(digest[i] >> 4) & 0x0Fu];
        out_hex[i * 2u + 1u] = hex_digits[digest[i] & 0x0Fu];
    }
    out_hex[64] = '\0';
}

int autosync_sha256_file(const char *path, char out_hex[65]) {
    if (!path || path[0] == '\0' || !out_hex) return -1;
    out_hex[0] = '\0';

    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return -1;

    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return -1;
    }

    uint8_t *buf = (uint8_t *)malloc(AUTOSYNC_SHA256_BUF_SIZE);
    if (!buf) {
        close(fd);
        return -1;
    }

    AutoSyncSha256 ctx;
    autosync_sha256_init(&ctx);

    int rc = 0;
    for (;;) {
        ssize_t n = read(fd, buf, AUTOSYNC_SHA256_BUF_SIZE);
        if (n < 0) {
            if (errno == EINTR) continue;
            rc = -1;
            break;
        }
        if (n == 0) break;
        autosync_sha256_update(&ctx, buf, (size_t)n);
    }

    free(buf);
    close(fd);

    if (rc != 0) {
        secure_zero(&ctx, sizeof(ctx));
        return -1;
    }

    uint8_t digest[32];
    autosync_sha256_final(&ctx, digest);
    autosync_sha256_hex(digest, out_hex);
    return 0;
}

static int hex_val_ct(unsigned char c, unsigned char *out_nib) {
    int is_dig = (c >= '0' && c <= '9');
    int is_lo = (c >= 'a' && c <= 'f');
    int is_hi = (c >= 'A' && c <= 'F');
    unsigned char v = 0;
    v |= (unsigned char)(is_dig * (int)(c - '0'));
    v |= (unsigned char)(is_lo * (int)(10 + (c - 'a')));
    v |= (unsigned char)(is_hi * (int)(10 + (c - 'A')));
    *out_nib = v;
    return is_dig | is_lo | is_hi;
}

bool autosync_sha256_eq_ci(const char *a, const char *b) {
    if (!a || !b) return false;
    size_t la = strnlen(a, 65u);
    size_t lb = strnlen(b, 65u);
    if (la != 64u || lb != 64u) return false;

    unsigned int diff = 0;
    int valid = 1;
    for (size_t i = 0; i < 64u; i++) {
        unsigned char na = 0;
        unsigned char nb = 0;
        valid &= hex_val_ct((unsigned char)a[i], &na);
        valid &= hex_val_ct((unsigned char)b[i], &nb);
        diff |= (unsigned int)(na ^ nb);
    }
    return (valid == 1) && (diff == 0);
}
