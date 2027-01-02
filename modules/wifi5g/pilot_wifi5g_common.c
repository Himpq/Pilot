/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 *
 * See pilot_wifi5g_common.h for what lives here and why.
 *
 * No camera dependency at all: this translation unit links into the host unit
 * test unchanged, so the maps parser and the hash the module relies on are
 * verified rather than assumed.
 */
#include "pilot_wifi5g_common.h"

#include <string.h>

/* ---- /proc/self/maps ---------------------------------------------------- */

static int is_hex_digit(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static int hex_value(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return c - 'A' + 10;
}

/* Parse a hex run starting at *p and advance past it.
 *
 * Returns 0 without advancing when there is no digit at all, which is what
 * separates "malformed line" from "a valid zero". */
static int parse_hex(const char **p, const char *end, uint64_t *out)
{
    const char *s = *p;
    uint64_t v = 0;
    int digits = 0;

    while (s < end && is_hex_digit(*s)) {
        /* Saturate rather than wrap: a maps file never contains a 16-digit
         * address, but a corrupt line must not silently alias onto a real one. */
        if (v > (UINT64_MAX >> 4))
            return 0;
        v = (v << 4) | (uint64_t)hex_value(*s);
        s++;
        digits++;
    }
    if (!digits || digits > 16)
        return 0;
    *p = s;
    *out = v;
    return 1;
}

int wifi5g_path_ends_with(const char *path, const char *suffix)
{
    size_t plen, slen;

    if (!path || !suffix)
        return 0;
    plen = strlen(path);
    slen = strlen(suffix);
    if (!slen || slen > plen)
        return 0;
    return memcmp(path + (plen - slen), suffix, slen) == 0;
}

uint32_t wifi5g_maps_parse(const char *text, size_t len, Wifi5gMaps *out)
{
    const char *p, *end;

    if (!text || !out || !len)
        return 0;
    out->count = 0;

    p = text;
    end = text + len;
    while (p < end && out->count < WIFI5G_MAPS_MAX) {
        const char *line = p;
        const char *line_end;
        const char *q;
        uint64_t lo = 0, hi = 0, off = 0;
        uint8_t prot = 0;
        Wifi5gMapEntry *e;

        while (p < end && *p != '\n')
            p++;
        line_end = p;
        if (p < end)
            p++;
        if (line_end > line && line_end[-1] == '\r')
            line_end--;

        q = line;
        if (!parse_hex(&q, line_end, &lo))
            continue;
        if (q >= line_end || *q != '-')
            continue;
        q++;
        if (!parse_hex(&q, line_end, &hi))
            continue;
        if (q >= line_end || *q != ' ')
            continue;
        q++;

        /* Permissions: exactly "rwx" with '-' for the denied bits. Anything
         * else is a format this parser does not understand, so the line is
         * skipped rather than given permissions we guessed at. */
        if ((size_t)(line_end - q) < 4u)
            continue;
        if (q[0] == 'r') prot |= WIFI5G_PROT_R;
        if (q[1] == 'w') prot |= WIFI5G_PROT_W;
        if (q[2] == 'x') prot |= WIFI5G_PROT_X;
        if (q[3] != 'p' && q[3] != 's')
            continue;
        q += 4;

        while (q < line_end && *q == ' ')
            q++;
        if (!parse_hex(&q, line_end, &off))
            continue;

        if (hi <= lo)
            continue;

        e = &out->entries[out->count++];
        e->lo = lo;
        e->hi = hi;
        e->file_off = off;
        e->prot = prot;
        e->path[0] = '\0';

        /* The path is whatever follows the last space on the line, and it is
         * absent for anonymous mappings. A device node is stored verbatim; the
         * caller's suffix match is what decides whether an entry is relevant. */
        {
            const char *s = line_end;
            while (s > line && s[-1] != ' ')
                s--;
            if (s < line_end && *s == '/') {
                size_t k = 0;
                for (; s < line_end && k + 1u < WIFI5G_PATH_MAX; s++)
                    e->path[k++] = *s;
                e->path[k] = '\0';
            }
        }
    }
    return out->count;
}

uint64_t wifi5g_maps_find(const Wifi5gMaps *maps,
                          const char *suffix,
                          uint64_t file_off,
                          uint64_t len,
                          uint8_t req_prot,
                          uint8_t *out_prot,
                          char *out_path,
                          size_t path_cap)
{
    uint32_t i;

    if (out_path && path_cap)
        out_path[0] = '\0';
    if (!maps || !suffix || !len)
        return 0;
    if (file_off > UINT64_MAX - len)
        return 0;

    for (i = 0; i < maps->count; ++i) {
        const Wifi5gMapEntry *e = &maps->entries[i];
        uint64_t span;
        uint64_t rel;

        if (!wifi5g_path_ends_with(e->path, suffix))
            continue;
        if ((e->prot & req_prot) != req_prot)
            continue;
        if (file_off < e->file_off)
            continue;
        rel = file_off - e->file_off;
        span = e->hi - e->lo;
        /* The whole slice must land inside this one mapping. */
        if (rel >= span || len > span - rel)
            continue;

        if (out_prot)
            *out_prot = e->prot;
        if (out_path && path_cap) {
            size_t k = 0;
            for (; e->path[k] && k + 1u < path_cap; ++k)
                out_path[k] = e->path[k];
            out_path[k] = '\0';
        }
        return e->lo + rel;
    }
    return 0;
}

int wifi5g_maps_addr_prot(const Wifi5gMaps *maps, uint64_t addr, uint8_t *out_prot)
{
    uint32_t i;

    if (!maps)
        return 0;
    for (i = 0; i < maps->count; ++i) {
        const Wifi5gMapEntry *e = &maps->entries[i];
        if (addr >= e->lo && addr < e->hi) {
            if (out_prot)
                *out_prot = e->prot;
            return 1;
        }
    }
    return 0;
}

/* ---- SHA-256 (FIPS 180-4) ----------------------------------------------- */

static const uint32_t k_sha256_k[64] = {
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

static uint32_t rotr32(uint32_t x, unsigned n)
{
    return (x >> n) | (x << (32u - n));
}

/* Kept out of line so the compiler does not inline it into every caller and
 * blow up the module's text section for no benefit. */
static void sha256_compress(Wifi5gSha256 *ctx, const uint8_t *p)
{
    uint32_t w[64];
    uint32_t a, b, c, d, e, f, g, h;
    unsigned i;

    for (i = 0; i < 16u; i++)
        w[i] = ((uint32_t)p[4u * i] << 24) | ((uint32_t)p[4u * i + 1u] << 16) |
               ((uint32_t)p[4u * i + 2u] << 8) | (uint32_t)p[4u * i + 3u];
    for (i = 16u; i < 64u; i++) {
        uint32_t s0 = rotr32(w[i - 15u], 7u) ^ rotr32(w[i - 15u], 18u) ^ (w[i - 15u] >> 3);
        uint32_t s1 = rotr32(w[i - 2u], 17u) ^ rotr32(w[i - 2u], 19u) ^ (w[i - 2u] >> 10);
        w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
    }

    a = ctx->h[0]; b = ctx->h[1]; c = ctx->h[2]; d = ctx->h[3];
    e = ctx->h[4]; f = ctx->h[5]; g = ctx->h[6]; h = ctx->h[7];

    for (i = 0; i < 64u; i++) {
        uint32_t t1 = h + (rotr32(e, 6u) ^ rotr32(e, 11u) ^ rotr32(e, 25u)) +
                      ((e & f) ^ (~e & g)) + k_sha256_k[i] + w[i];
        uint32_t t2 = (rotr32(a, 2u) ^ rotr32(a, 13u) ^ rotr32(a, 22u)) +
                      ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }

    ctx->h[0] += a; ctx->h[1] += b; ctx->h[2] += c; ctx->h[3] += d;
    ctx->h[4] += e; ctx->h[5] += f; ctx->h[6] += g; ctx->h[7] += h;
}

void wifi5g_sha256_init(Wifi5gSha256 *ctx)
{
    static const uint32_t iv[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };
    unsigned i;

    if (!ctx)
        return;
    for (i = 0; i < 8u; i++)
        ctx->h[i] = iv[i];
    memset(ctx->block, 0, sizeof(ctx->block));
    ctx->len = 0;
    ctx->fill = 0;
}

void wifi5g_sha256_update(Wifi5gSha256 *ctx, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;

    if (!ctx || (!data && len))
        return;
    ctx->len += (uint64_t)len;
    while (len) {
        size_t room = 64u - ctx->fill;
        size_t take = len < room ? len : room;
        memcpy(ctx->block + ctx->fill, p, take);
        ctx->fill += (uint32_t)take;
        p += take;
        len -= take;
        if (ctx->fill == 64u) {
            sha256_compress(ctx, ctx->block);
            ctx->fill = 0;
        }
    }
}

void wifi5g_sha256_final(Wifi5gSha256 *ctx, uint8_t digest[32])
{
    uint64_t bits;
    uint8_t pad = 0x80u;
    unsigned i;

    if (!ctx || !digest)
        return;

    bits = ctx->len * 8ULL;
    wifi5g_sha256_update(ctx, &pad, 1u);
    pad = 0u;
    /* Pad with zeros until exactly 8 bytes remain in the final block, then the
     * length goes there. 56 is the byte count that leaves that room. */
    while (ctx->fill != 56u)
        wifi5g_sha256_update(ctx, &pad, 1u);
    for (i = 0; i < 8u; i++) {
        uint8_t byte = (uint8_t)(bits >> (56u - 8u * i));
        wifi5g_sha256_update(ctx, &byte, 1u);
    }
    for (i = 0; i < 8u; i++) {
        digest[4u * i]      = (uint8_t)(ctx->h[i] >> 24);
        digest[4u * i + 1u] = (uint8_t)(ctx->h[i] >> 16);
        digest[4u * i + 2u] = (uint8_t)(ctx->h[i] >> 8);
        digest[4u * i + 3u] = (uint8_t)ctx->h[i];
    }
}

void wifi5g_sha256(const void *data, size_t len, uint8_t digest[32])
{
    Wifi5gSha256 ctx;
    wifi5g_sha256_init(&ctx);
    wifi5g_sha256_update(&ctx, data, len);
    wifi5g_sha256_final(&ctx, digest);
}
